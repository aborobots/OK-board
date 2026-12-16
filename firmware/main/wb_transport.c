// clang-format off
#include "tinyusb.h" // Must precede ESP HID's overlapping usage macros.
// clang-format on

#include "esp_heap_caps.h"
#include "esp_hid_gap.h"
#include "esp_hidd.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "host/ble_gap.h"
#include "services/gap/ble_svc_gap.h"
#include "services/bas/ble_svc_bas.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "tinyusb.h" /* Before ESP HID: their HID usage macros overlap. */
#include "tinyusb_default_config.h"
#include "wb.h"
#include "wb_status.h"
#include "wb_battery.h"
#include "wb_ble_link.h"
#include "cJSON.h"
#include "esp_timer.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const uint8_t reports[] = {
    TUD_HID_REPORT_DESC_KEYBOARD(HID_REPORT_ID(1)),
    TUD_HID_REPORT_DESC_MOUSE(HID_REPORT_ID(2))};
static const uint8_t config[] = {
    TUD_CONFIG_DESCRIPTOR(
        1, 3, 0, TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN + TUD_HID_DESC_LEN, 0,
        250),
    TUD_CDC_DESCRIPTOR(0, 4, 0x81, 8, 0x02, 0x82, 64),
    TUD_HID_DESCRIPTOR(2, 5, HID_ITF_PROTOCOL_NONE, sizeof(reports), 0x83,
                       16, 5)};
static char serial[20];
static const char *strings[] = {
    "\x09\x04", "OK board",    "OK board",
    serial,     "OK board Link", "OK board HID"};
static QueueHandle_t tx_queue, hid_queue;
static SemaphoreHandle_t receive_lock;
typedef struct {char *line;int route;unsigned generation,epoch;} tx_message_t;
static portMUX_TYPE owner_mux=portMUX_INITIALIZER_UNLOCKED;
static int owner;
static volatile int selected_mode;
static volatile unsigned usb_epoch=1;
static unsigned owner_generation=1,owner_epoch;
static int owner_voice_version;
static int64_t owner_seen;
static esp_hidd_dev_t *ble_dev;
static volatile bool ble_connected;
static esp_err_t ble_init_error=ESP_ERR_INVALID_STATE;
static volatile bool audio_aborted;
void wb_transport_audio_abort(void) { audio_aborted = true; }
/* The IDF sample starts its demo here. Our input task is already running;
 * only permit reports after the link has completed pairing/encryption. */
void ble_hid_task_start_up(void) { ble_connected = true; }
typedef struct {
  uint8_t modifier, keys[6];
  uint8_t kind,buttons;
  int8_t dx,dy,wheel;
  int connection;
} hid_frame_t;
static void hid_resync(void) {
  xQueueReset(hid_queue);
  for(int kind=0;kind<=2;kind+=2)for(int route=1;route<=2;route++) {
    hid_frame_t release={.kind=kind,.connection=route};xQueueSend(hid_queue,&release,0);
  }
}
bool wb_transport_usb(void) { return tud_mounted(); }
bool wb_transport_ble(void) { return ble_connected; }
void wb_transport_mode(int mode) {
  if(receive_lock)xSemaphoreTake(receive_lock,portMAX_DELAY);
  selected_mode=mode;
  portENTER_CRITICAL(&owner_mux);owner=0;owner_seen=0;owner_voice_version=0;if(++owner_generation==0)owner_generation=1;portEXIT_CRITICAL(&owner_mux);
  if(receive_lock)xSemaphoreGive(receive_lock);
  if(mode==2)esp_hid_ble_gap_adv_kick();
}
static bool route_alive(int route,unsigned epoch) {
  return route==WB_LINK_USB?(tud_cdc_connected() && epoch==usb_epoch):
      route==WB_LINK_BLE && wb_ble_link_ready() && epoch==wb_ble_link_epoch();
}
int wb_transport_data_link(void) {
  portENTER_CRITICAL(&owner_mux);
  int link=owner;unsigned epoch=owner_epoch;int64_t seen=owner_seen;
  portEXIT_CRITICAL(&owner_mux);
  return route_alive(link,epoch) && esp_timer_get_time()-seen<8000000?link:WB_LINK_NONE;
}
bool wb_transport_data_connected(void) {return wb_transport_data_link()!=WB_LINK_NONE;}
uint32_t wb_transport_generation(void) {
  if(!wb_transport_data_connected())return 0;
  portENTER_CRITICAL(&owner_mux);uint32_t generation=owner_generation;portEXIT_CRITICAL(&owner_mux);return generation;
}
bool wb_transport_voice_supported(void) {
  return wb_transport_voice_generation()!=0;
}
uint32_t wb_transport_voice_generation(void) {
  portENTER_CRITICAL(&owner_mux);
  int version=owner_voice_version,route=owner;unsigned epoch=owner_epoch,generation=owner_generation;int64_t seen=owner_seen;
  portEXIT_CRITICAL(&owner_mux);
  return version==2&&route==WB_LINK_BLE&&route_alive(route,epoch)&&esp_timer_get_time()-seen<8000000?generation:0;
}
void wb_transport_battery(int percent,bool valid) {
  /* BAS is independent from our JSON protocol and must be updated even without
   * the companion. Never turn an invalid / USB-biased voltage into 0% or 100%.
   * The IDF HID wrapper does nothing while disconnected; use BAS directly so
   * the next Windows read sees the last valid battery-only estimate. */
  int value=wb_battery_ble_level(percent,valid,tud_mounted());
  if(value<0||!ble_dev||!ble_hs_synced())return;
  ble_svc_bas_battery_level_set((uint8_t)value);
}
static bool enqueue_to(const char *json,int route,unsigned epoch,unsigned generation) {
  if(!tx_queue)return false;
  size_t n=strlen(json);if(n>4000)return false;
  char *line=heap_caps_malloc(n+2,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
  if(!line)return false;
  memcpy(line,json,n);line[n]='\n';line[n+1]=0;
  tx_message_t message={line,route,generation,epoch};
  if(xQueueSend(tx_queue,&message,pdMS_TO_TICKS(10))==pdTRUE)return true;
  free(line);return false;
}
void wb_transport_receive(const char *json,int source,uint32_t epoch) {
  if(source!=WB_LINK_USB && source!=WB_LINK_BLE)return;
  cJSON *root=cJSON_Parse(json);if(!cJSON_IsObject(root)){cJSON_Delete(root);return;}
  cJSON *type=cJSON_GetObjectItemCaseSensitive(root,"t");
  bool valid=cJSON_IsString(type),hello=valid && (!strcmp(type->valuestring,"ping") || !strcmp(type->valuestring,"hello"));
  bool audio=valid && !strcmp(type->valuestring,"audio_out");
  bool ble_status=valid && !strcmp(type->valuestring,"ble_status");
  cJSON *voice_version=cJSON_GetObjectItemCaseSensitive(root,"voice_v");
  int voice_v=cJSON_IsNumber(voice_version)&&voice_version->valuedouble==2?2:0;
  cJSON_Delete(root);if(!valid)return;
  xSemaphoreTake(receive_lock,portMAX_DELAY);
  if(!route_alive(source,epoch)){xSemaphoreGive(receive_lock);return;}
  /* Physical USB diagnostics remain readable even when BLE is selected.
   * This does not claim ownership, change mode, pair, or expose credentials. */
  if(ble_status) {
    unsigned attempts=0;int error=0;bool connected=false;
    if(ble_dev)esp_hid_ble_gap_adv_diagnostic(&attempts,&error,&connected);
    char diagnostic[256];
    snprintf(diagnostic,sizeof(diagnostic),
        "{\"t\":\"ble_state\",\"init\":%d,\"synced\":%d,\"advertising\":%d,\"connected\":%d,\"encrypted\":%d,\"mode\":%d,\"attempts\":%u,\"adv_error\":%d}",
        (int)ble_init_error,ble_hs_synced(),ble_dev&&ble_gap_adv_active(),connected,
        ble_connected,selected_mode,attempts,error);
    enqueue_to(diagnostic,source,epoch,0);xSemaphoreGive(receive_lock);return;
  }
  if((selected_mode==1&&source!=WB_LINK_USB)||(selected_mode==2&&source!=WB_LINK_BLE)) {
    if(hello)enqueue_to("{\"t\":\"link_mode\"}",source,epoch,0);
    xSemaphoreGive(receive_lock);return;
  }
  int active=wb_transport_data_link();
  if(!active && !hello){xSemaphoreGive(receive_lock);return;} /* handshake first */
  if(active && active!=source) {
    if(hello)enqueue_to("{\"t\":\"link_busy\"}",source,epoch,0);
    xSemaphoreGive(receive_lock);
    return; /* no settings, audio, or key mutations from a second host */
  }
  portENTER_CRITICAL(&owner_mux);
  if(!active){owner=source;owner_epoch=epoch;owner_voice_version=0;if(++owner_generation==0)owner_generation=1;}
  if(hello)owner_voice_version=voice_v;
  owner_seen=esp_timer_get_time();
  portEXIT_CRITICAL(&owner_mux);
  if(source==WB_LINK_BLE && audio)wb_transport_send("{\"t\":\"audio_error\"}");
  else wb_command(json);
  xSemaphoreGive(receive_lock);
}
uint8_t const *tud_hid_descriptor_report_cb(uint8_t instance) {
  (void)instance;
  return reports;
}
uint16_t tud_hid_get_report_cb(uint8_t i, uint8_t r, hid_report_type_t t,
                               uint8_t *b, uint16_t n) {
  (void)i;
  (void)r;
  (void)t;
  (void)b;
  (void)n;
  return 0;
}
void tud_hid_set_report_cb(uint8_t i, uint8_t r, hid_report_type_t t,
                           uint8_t const *b, uint16_t n) {
  (void)i;
  (void)r;
  (void)t;
  (void)b;
  (void)n;
}
static void ble_event(void *arg, esp_event_base_t base, int32_t id,
                      void *event) {
  (void)arg;
  (void)base;
  (void)event;
  if (id == ESP_HIDD_DISCONNECT_EVENT) {
    ble_connected = false;
    wb_pairing_pin(-1);
    esp_hid_ble_gap_adv_kick();
  }
  if (id == ESP_HIDD_START_EVENT)
    esp_hid_ble_gap_adv_kick();
}
static void ble_task(void *arg) {
  (void)arg;
  nimble_port_run();
  nimble_port_freertos_deinit();
}
void ble_store_config_init(void);
static esp_err_t ble_init(void) {
  esp_err_t e = esp_hid_gap_init(HIDD_BLE_MODE);
  if (e != ESP_OK)
    return e;
  e = esp_hid_ble_gap_adv_init(ESP_HID_APPEARANCE_KEYBOARD, "OK board");
  if (e != ESP_OK)
    return e;
  static esp_hid_raw_report_map_t map = {.data = reports,
                                         .len = sizeof(reports)};
  static esp_hid_device_config_t device = {.vendor_id = 0x303a,
                                           .product_id = 0x4005,
                                           .version = 0x0100,
                                           .device_name = "OK board",
                                           .manufacturer_name = "OK board",
                                           .serial_number = serial,
                                           .report_maps = &map,
                                           .report_maps_len = 1};
  e = esp_hidd_dev_init(&device, ESP_HID_TRANSPORT_BLE, ble_event, &ble_dev);
  if (e != ESP_OK)
    return e;
  if(ble_svc_gap_device_name_set("OK board")!=0)return ESP_FAIL;
  e=wb_ble_link_init();
  if(e!=ESP_OK)return e;
  ble_store_config_init();
  ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
  return esp_nimble_enable(ble_task);
}
bool wb_transport_send_generation(const char *json,uint32_t wanted) {
  portENTER_CRITICAL(&owner_mux);
  int route=owner;unsigned epoch=owner_epoch,generation=owner_generation;int64_t seen=owner_seen;
  portEXIT_CRITICAL(&owner_mux);
  if((wanted&&wanted!=generation)||!route_alive(route,epoch) || esp_timer_get_time()-seen>=8000000)return false;
  return enqueue_to(json,route,epoch,generation);
}
bool wb_transport_send(const char *json) {return wb_transport_send_generation(json,0);}
void wb_transport_report(uint8_t modifier, const uint8_t keys[6],
                         int connection) {
  if (!hid_queue)
    return;
  hid_frame_t f = {.modifier = modifier, .connection = connection};
  memcpy(f.keys, keys, 6);
  /* Keep transitions in order; do not overwrite a short press with release. */
  if (xQueueSend(hid_queue, &f, pdMS_TO_TICKS(10)) != pdTRUE) {
    hid_resync();
  }
}
void wb_transport_key(uint8_t modifier, uint8_t key, bool down) {
  uint8_t keys[6] = {down ? key : 0};
  int page;
  wb_settings_t cfg;
  wb_controls(&page, &cfg);
  wb_transport_report(down ? modifier : 0, keys, cfg.connection);
}
void wb_transport_mouse(int8_t dx,int8_t dy,int8_t wheel,uint8_t buttons,int connection) {
  if(!hid_queue)return;
  hid_frame_t f={.kind=2,.dx=dx,.dy=dy,.wheel=wheel,.buttons=buttons,.connection=connection};
  if(xQueueSend(hid_queue,&f,pdMS_TO_TICKS(10))!=pdTRUE) {
    hid_resync(); /* fail closed without recursion: release BOTH report types */
  }
}
void wb_transport_release(void) {
  const uint8_t keys[6] = {0};
  wb_transport_report(0, keys, 1);
  wb_transport_report(0, keys, 2);
  wb_transport_mouse(0,0,0,0,1);
  wb_transport_mouse(0,0,0,0,2);
}
static void usb_worker(void *arg) {
  (void)arg;
  char *line = heap_caps_malloc(6000, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  assert(line);
  size_t used = 0;
  bool discard = false;
  bool was_connected=false;
  while (1) {
    bool connected=tud_cdc_connected();
    if(connected!=was_connected) {
      was_connected=connected;used=0;discard=false;memset(line,0,6000);
      if(++usb_epoch==0)usb_epoch=1;
    }
    uint8_t buf[512];
    unsigned n = tud_cdc_available() ? tud_cdc_read(buf, sizeof(buf)) : 0;
    if(!connected){vTaskDelay(pdMS_TO_TICKS(2));continue;}
    for (unsigned i = 0; i < n; i++) {
      if (buf[i] == '\n') {
        if (!discard && used) {
          line[used] = 0;
          wb_transport_receive(line,WB_LINK_USB,usb_epoch);
        }
        used = 0;
        discard = false;
      } else if (used < 5999 && !discard)
        line[used++] = buf[i];
      else
        discard = true;
    }
    vTaskDelay(pdMS_TO_TICKS(2));
  }
}
static void tx_worker(void *arg) {
  (void)arg;tx_message_t m;
  while(1) {
    if(audio_aborted && wb_transport_data_connected()) {
      audio_aborted=false;wb_transport_send("{\"t\":\"audio_error\"}");
    }
    if(xQueueReceive(tx_queue,&m,pdMS_TO_TICKS(10))!=pdTRUE)continue;
    portENTER_CRITICAL(&owner_mux);unsigned generation=owner_generation;portEXIT_CRITICAL(&owner_mux);
    bool valid=route_alive(m.route,m.epoch) &&
        (!m.generation || (m.generation==generation && m.route==wb_transport_data_link()));
    if(valid && m.route==WB_LINK_BLE) {
      if(!wb_ble_link_send(m.line,m.epoch))wb_ble_link_close();
    } else if(valid) {
      size_t at=0,len=strlen(m.line);int retries=0;
      while(at<len && tud_cdc_connected() && retries++<200) {
        at+=tud_cdc_write(m.line+at,len-at);tud_cdc_write_flush();
        if(at<len)vTaskDelay(pdMS_TO_TICKS(2));
      }
    }
    memset(m.line,0,strlen(m.line));free(m.line);
  }
}
static void hid_worker(void *arg) {
  (void)arg;
  hid_frame_t f;
  while (1) {
    if (xQueueReceive(hid_queue, &f, portMAX_DELAY) != pdTRUE)
      continue;
    bool release=f.kind==2?!(f.buttons||f.dx||f.dy||f.wheel):!f.modifier;
    if(f.kind!=2)for(int j=0;j<6;j++)if(f.keys[j])release=false;
    if(!release&&selected_mode&&f.connection!=selected_mode)continue;
    bool usb = (f.connection != 2) && tud_mounted();
    if (usb) {
      for (int i = 0; i < 20 && !tud_hid_ready(); i++)
        vTaskDelay(pdMS_TO_TICKS(2));
      if (tud_hid_ready()) {
        if(f.kind==2)tud_hid_mouse_report(2,f.buttons,f.dx,f.dy,f.wheel,0);
        else tud_hid_keyboard_report(1, f.modifier, f.keys);
      }
    } else if (f.connection != 1 && ble_connected && ble_dev) {
      uint8_t b[8] = {f.modifier, 0};
      memcpy(b + 2, f.keys, 6);
      if(f.kind==2){uint8_t m[]={f.buttons,(uint8_t)f.dx,(uint8_t)f.dy,(uint8_t)f.wheel,0};esp_hidd_dev_input_set(ble_dev,0,2,m,sizeof(m));}
      else esp_hidd_dev_input_set(ble_dev, 0, 1, b, sizeof(b));
    }
  }
}
esp_err_t wb_transport_init(void) {
  uint8_t mac[6];
  esp_read_mac(mac, ESP_MAC_WIFI_STA);
  snprintf(serial, sizeof(serial), "%02X%02X%02X%02X%02X%02X", mac[0], mac[1],
           mac[2], mac[3], mac[4], mac[5]);
  tx_queue = xQueueCreate(24, sizeof(tx_message_t));
  hid_queue = xQueueCreate(24, sizeof(hid_frame_t));
  receive_lock=xSemaphoreCreateMutex();
  if (!tx_queue || !hid_queue || !receive_lock)
    return ESP_ERR_NO_MEM;
  tinyusb_config_t usb = TINYUSB_DEFAULT_CONFIG();
  usb.descriptor.full_speed_config = config;
  usb.descriptor.string = strings;
  usb.descriptor.string_count = 6;
  esp_err_t e = tinyusb_driver_install(&usb);
  if (e != ESP_OK)
    return e;
  xTaskCreate(usb_worker, "wb_usb", 6144, NULL, 5, NULL);
  xTaskCreate(tx_worker,"wb_link_tx",4096,NULL,5,NULL);
  xTaskCreate(hid_worker, "wb_hid", 3072, NULL, 6, NULL);
  e = ble_init();
  ble_init_error=e;
  ESP_LOGI("wb", "BLE init: %s", esp_err_to_name(e));
  return ESP_OK;
}
