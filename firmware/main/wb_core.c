#include "cJSON.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "mbedtls/base64.h"
#include "nvs.h"
#include "wb.h"
#include "wb_agent_source.h"
#include "wb_blow.h"
#include "wb_clock_logic.h"
#include "wb_levels.h"
#include "wb_status.h"
#include "wb_charge.h"
#include "wb_led.h"
#include "wb_weather.h"
#include "wb_diag.h"
#include "wb_joystick.h"
#include "wb_wake.h"
#include "wb_voice_wire.h"
#include "wb_codec.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static SemaphoreHandle_t lock;
static unsigned charge_signal; /* Qualified GPIO pattern; FULL still needs VBAT. */
static wb_app_cache_t app_cache;
static wb_state_t state = {
    .config = {.version = 1,
               .language = WB_ZH_CN,
               .icon_size = 1,
               .brightness = 80,
               .keys = {{0, 0x29}, {0, 0x2c}, {0, 0x28}}},
    .page = WB_HOME,
    .volume = 25,
    .clock_idle_seconds = 60,
    .pairing_pin = -1,
    .service = WB_UNCONFIGURED,
    .battery_percent = -1,
    .battery_mv = -1};
static int64_t last_helper;
static int64_t last_user_activity;
static int clock_source_page=WB_HOME;
static unsigned activity_counts[4],clock_wake_count,clock_wake_reason;
static int64_t clock_woke_at;
static unsigned levels_revision;
static bool levels_dirty;
static int64_t levels_save_at;
int wb_volume(void) {
  xSemaphoreTake(lock,portMAX_DELAY);int value=state.volume;xSemaphoreGive(lock);return value;
}
void wb_level_set(int kind,int value,bool released) {
  if(kind==WB_LEVEL_MATRIX){
    wb_led_matrix_level_set(wb_level_clamp(kind,value),released);
    xSemaphoreTake(lock,portMAX_DELAY);
    state.revision++;last_user_activity=esp_timer_get_time();
    xSemaphoreGive(lock);return;
  }
  if(kind!=WB_LEVEL_BRIGHTNESS && kind!=WB_LEVEL_VOLUME)return;
  value=wb_level_clamp(kind,value);
  xSemaphoreTake(lock,portMAX_DELAY);
  int old=kind==WB_LEVEL_BRIGHTNESS?state.config.brightness:state.volume;
  if(value!=old) {
    if(kind==WB_LEVEL_BRIGHTNESS)state.config.brightness=value;else state.volume=value;
    state.revision++;levels_revision++;levels_dirty=true;
  }
  levels_save_at=released && levels_dirty?esp_timer_get_time()+250000:0;
  last_user_activity=esp_timer_get_time();
  xSemaphoreGive(lock);
}
void wb_levels_flush(void) {
  xSemaphoreTake(lock,portMAX_DELAY);
  if(!levels_dirty || !levels_save_at || esp_timer_get_time()<levels_save_at) {xSemaphoreGive(lock);return;}
  unsigned revision=levels_revision;int brightness=state.config.brightness,volume=state.volume;
  xSemaphoreGive(lock);
  nvs_handle_t n;esp_err_t e=nvs_open("workbench",NVS_READWRITE,&n);
  if(e==ESP_OK) {
    e=nvs_set_u8(n,"brightness",brightness);
    if(e==ESP_OK)e=nvs_set_u8(n,"volume",volume);
    if(e==ESP_OK)e=nvs_commit(n);
    nvs_close(n);
  }
  xSemaphoreTake(lock,portMAX_DELAY);
  if(state.levels_save_error!=(e!=ESP_OK)){state.levels_save_error=e!=ESP_OK;state.revision++;}
  if(revision==levels_revision) {
    if(e==ESP_OK){levels_dirty=false;levels_save_at=0;}
    else levels_save_at=esp_timer_get_time()+2000000;
  }
  xSemaphoreGive(lock);
}
void wb_user_activity(void) {
  wb_user_activity_from(WB_ACTIVITY_OTHER);
}
void wb_user_activity_from(unsigned source) {
  xSemaphoreTake(lock,portMAX_DELAY);
  last_user_activity=esp_timer_get_time();
  if(source<4)activity_counts[source]++;
  xSemaphoreGive(lock);
}
static bool recording_chat;
static unsigned perf_frames;
static int perf_render_us, perf_present_us;
static int perf_page=-99,perf_app_offset;
static bool perf_dragging;
void wb_perf_frame(int render_us,int present_us,int page,int app_offset,bool dragging) {
  xSemaphoreTake(lock, portMAX_DELAY);
  perf_frames++;
  perf_render_us = render_us;
  perf_present_us = present_us;
  perf_page=page;perf_app_offset=app_offset;perf_dragging=dragging;
  xSemaphoreGive(lock);
}
void wb_pairing_pin(int pin) {
  xSemaphoreTake(lock, portMAX_DELAY);
  state.pairing_pin = pin;
  state.revision++;
  xSemaphoreGive(lock);
}
void wb_audio_failed(void) {
  xSemaphoreTake(lock, portMAX_DELAY);
  state.recording = false;
  state.service = WB_ERROR;
  state.revision++;
  xSemaphoreGive(lock);
}
void wb_chat_record_state(bool recording) {
  xSemaphoreTake(lock,portMAX_DELAY);
  if(state.page==WB_CHAT){state.recording=recording;state.revision++;}
  xSemaphoreGive(lock);
}
void wb_controls(int *page, wb_settings_t *settings) {
  xSemaphoreTake(lock, portMAX_DELAY);
  *page = state.page;
  *settings = state.config;
  xSemaphoreGive(lock);
}
void wb_input_controls(int *page,wb_settings_t *settings) {
  xSemaphoreTake(lock,portMAX_DELAY);
  *page=state.page; // Idle clock consumes its wake gesture before restoring input.
  *settings=state.config;
  xSemaphoreGive(lock);
}
void wb_clock_show(bool preview) {
  if(wb_ota_busy())return;
  wb_wake_enable(false);
  wb_music_enable(false);
  xSemaphoreTake(lock,portMAX_DELAY);
  // Recheck under the activity lock: a key/touch may have arrived after the
  // UI's snapshot. Never cover a newly started interaction or recording.
  if(!preview && !wb_clock_due(state.clock_enabled||state.aquarium_enabled,state.clock_idle_seconds,
       esp_timer_get_time()-last_user_activity,state.recording || state.pairing_pin>=0)) {
    xSemaphoreGive(lock);
    return;
  }
  if(state.page!=WB_CLOCK_FACE&&state.page!=WB_AQUARIUM_FACE) clock_source_page=state.page;
  state.page=!preview&&state.aquarium_enabled?WB_AQUARIUM_FACE:WB_CLOCK_FACE;
  state.clock_preview=preview;
  last_user_activity=esp_timer_get_time();
  state.revision++;
  xSemaphoreGive(lock);
  wb_chat_page(false);
  wb_aquarium_reset_panel();
  int current;wb_settings_t config;wb_controls(&current,&config);wb_event("page",current);
}
bool wb_clock_wake(void) {
  return wb_clock_wake_reason(WB_ACTIVITY_OTHER);
}
bool wb_clock_wake_reason(unsigned reason) {
  xSemaphoreTake(lock,portMAX_DELAY);
  if((state.page!=WB_CLOCK_FACE&&state.page!=WB_AQUARIUM_FACE) || state.clock_preview) {xSemaphoreGive(lock);return false;}
  int page=clock_source_page;
  if(page<WB_HOME || page>WB_WIFI || page==WB_CLOCK_FACE)page=WB_HOME;
  state.page=page;state.clock_preview=false;
  clock_wake_count++;clock_wake_reason=reason;clock_woke_at=esp_timer_get_time();
  last_user_activity=esp_timer_get_time();state.revision++;
  xSemaphoreGive(lock);
  wb_aquarium_reset_panel();
  wb_wake_enable(false);
  wb_music_enable(false);
  wb_transport_release();
  wb_chat_page(page==WB_CHAT);
  wb_event("page",page);
  return true;
}
static void save(void) {
  wb_settings_t value;
  xSemaphoreTake(lock, portMAX_DELAY);
  value = state.config;
  // Keep the legacy 11-byte blob valid even if rolling back to older firmware.
  if(value.brightness<20)value.brightness=20;
  xSemaphoreGive(lock);
  nvs_handle_t n;
  if (nvs_open("workbench", NVS_READWRITE, &n) == ESP_OK) {
    nvs_set_blob(n, "settings", &value, sizeof(value));
    nvs_commit(n);
    nvs_close(n);
  }
}
void wb_snapshot(wb_state_t *out) {
  xSemaphoreTake(lock, portMAX_DELAY);
  *out = state;
  out->app_count=app_cache.count;out->app_generation=app_cache.generation;
  out->helper = last_helper && esp_timer_get_time() - last_helper < 6000000;
  out->idle_us=esp_timer_get_time()-last_user_activity;
  xSemaphoreGive(lock);
  out->usb = wb_transport_usb();
  out->ble = wb_transport_ble();
  wb_touch_cal_snapshot(out);
  wb_wifi_snapshot(&out->wifi);
  wb_ota_snapshot(&out->ota);
  if(out->page==WB_LED||out->page==WB_SETTINGS)wb_led_snapshot(&out->led);
  wb_chat_snapshot(&out->chat);
  wb_aquarium_snapshot(&out->aquarium);
  wb_music_snapshot(&out->music);
  time_t now=time(NULL);
  struct tm ti={0};
  out->clock_valid=localtime_r(&now,&ti) && ti.tm_year>=124 && ti.tm_year<200;
  out->clock_year=ti.tm_year+1900;out->clock_month=ti.tm_mon+1;out->clock_day=ti.tm_mday;
  out->clock_weekday=ti.tm_wday;
  out->clock_hour=ti.tm_hour;out->clock_minute=ti.tm_min;out->clock_second=ti.tm_sec;
}
void wb_apps_snapshot(wb_state_t *out,int offset,wb_app_view_t *visible) {
  xSemaphoreTake(lock,portMAX_DELAY);
  out->app_count=app_cache.count;out->app_generation=app_cache.generation;
  out->app_offset=wb_apps_frame_clamp(offset,app_cache.count);
  out->app_first=wb_apps_first(out->app_offset,app_cache.count);
  out->app_visible=app_cache.count-out->app_first;
  if(out->app_visible>WB_APPS_VISIBLE) out->app_visible=WB_APPS_VISIBLE;
  if(!visible->valid || visible->generation!=app_cache.generation ||
     visible->first!=out->app_first || visible->count!=out->app_visible) {
    if(out->app_visible) memcpy(visible->items,app_cache.active+out->app_first,
        (size_t)out->app_visible*sizeof(wb_app_t));
    visible->generation=app_cache.generation;visible->first=out->app_first;
    visible->count=out->app_visible;visible->valid=true;
  }
  out->apps=visible->items;
  xSemaphoreGive(lock);
}
void wb_app_activate(unsigned generation,int index) {
  char json[96]={0};
  xSemaphoreTake(lock,portMAX_DELAY);
  if(generation==app_cache.generation && index>=0 && index<app_cache.count)
    snprintf(json,sizeof(json),"{\"t\":\"activate_app\",\"id\":\"%s\"}",app_cache.active[index].id);
  xSemaphoreGive(lock);
  if(json[0]) wb_transport_send(json);
}
void wb_init(void) {
  lock = xSemaphoreCreateMutex();
  assert(lock);
  app_cache.active=heap_caps_calloc(WB_APPS_MAX,sizeof(wb_app_t),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
  app_cache.stage=heap_caps_calloc(WB_APPS_MAX,sizeof(wb_app_t),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
  assert(app_cache.active && app_cache.stage);
  last_user_activity=esp_timer_get_time();
  wb_touch_cal_init();
  nvs_handle_t n;
  if (nvs_open("workbench", NVS_READONLY, &n) == ESP_OK) {
    wb_settings_t s;
    size_t len = sizeof(s);
    if (nvs_get_blob(n, "settings", &s, &len) == ESP_OK && len == sizeof(s) &&
        s.version == 1 && s.language < 3 && s.icon_size < 2 &&
        s.brightness >= 20 && s.brightness <= 100 && s.connection <= 2)
      state.config = s;
    uint8_t enabled=0;
    uint16_t delay=60;
    if(nvs_get_u8(n,"clock_on",&enabled)==ESP_OK && enabled<=1)
      state.clock_enabled=enabled!=0;
    uint8_t aquarium=0;
    if(nvs_get_u8(n,"aquarium_on",&aquarium)==ESP_OK&&aquarium==1){state.aquarium_enabled=true;state.clock_enabled=false;}
    if(nvs_get_u16(n,"clock_idle",&delay)==ESP_OK && wb_clock_timeout_valid(delay))
      state.clock_idle_seconds=delay;
    uint8_t theme=0;
    if(nvs_get_u8(n,"clock_theme",&theme)==ESP_OK && theme<WB_CLOCK_THEME_COUNT)
      state.clock_theme=theme;
    uint8_t kind=0,style=0;
    if(nvs_get_u8(n,"standby_kind",&kind)==ESP_OK&&kind<=1)state.standby_kind=kind;
    if(nvs_get_u8(n,"music_style",&style)==ESP_OK&&style<WB_MUSIC_STYLE_COUNT)state.music_style=style;
    uint8_t brightness=80,volume=25;
    if(nvs_get_u8(n,"brightness",&brightness)==ESP_OK && brightness>=WB_BRIGHTNESS_MIN && brightness<=100)
      state.config.brightness=brightness;
    if(nvs_get_u8(n,"volume",&volume)==ESP_OK && volume<=100)state.volume=volume;
    nvs_close(n);
  }
  wb_power_start(); // Before LED storage, Bluetooth and audio initialization.
  wb_aquarium_init();
  wb_led_init(); /* independent RMT output; never changes the proven LCD pipeline */
  wb_joystick_init();
  wb_ota_init();
  esp_err_t e = wb_transport_init();
  wb_transport_mode(state.config.connection);
  if (e != ESP_OK)
    snprintf(state.message, sizeof(state.message), "USB: %s",
             esp_err_to_name(e));
  wb_music_init();
  wb_codec_init(); /* BLE voice keyboard still needs its independent Opus encoder. */
  wb_audio_init();
  wb_input_start();
  wb_weather_init();
}
void wb_event(const char *type, int value) {
  char json[160];
  snprintf(json, sizeof(json), "{\"t\":\"%s\",\"v\":%d}", type, value);
  wb_transport_send(json);
}
void wb_page(int page) {
  wb_blow_enable(false);
  if(wb_ota_busy())return;
  if (page < WB_HOME || page > WB_AQUARIUM_FACE)
    return;
  wb_wake_enable(false);
  wb_music_enable(false);
  wb_ptt(false, false);
  wb_chat_page(page==WB_CHAT);
  wb_transport_release();
  wb_aquarium_reset_panel();
  xSemaphoreTake(lock, portMAX_DELAY);
  bool leaving_wifi=state.page==WB_WIFI && page!=WB_WIFI;
  state.page = page;
  state.clock_preview=false;
  last_user_activity=esp_timer_get_time();
  state.revision++;
  xSemaphoreGive(lock);
  if(leaving_wifi) wb_wifi_setup(false);
  if(page==WB_WIFI) wb_wifi_setup(true);
  wb_event("page", page);
}
void wb_setting(int field) {
  if(field!=0 && field!=1 && field!=3)return;
  if(field==3){int page;wb_settings_t cfg;wb_controls(&page,&cfg);wb_connection_set(cfg.connection==1?2:1);return;}
  if (field == 3)
    wb_transport_release();
  xSemaphoreTake(lock, portMAX_DELAY);
  if (field == 0)
    state.config.language = (state.config.language + 1) % 3;
  if (field == 1)
    state.config.icon_size ^= 1;
  if (field == 3)
    state.config.connection = (state.config.connection + 1) % 3;
  state.revision++;
  xSemaphoreGive(lock);
  save();
  wb_event("settings_changed", field);
}
void wb_connection_set(int mode) {
  if(mode!=1&&mode!=2)return;
  wb_transport_release();
  xSemaphoreTake(lock,portMAX_DELAY);state.config.connection=mode;state.revision++;xSemaphoreGive(lock);
  wb_transport_mode(mode);save();wb_user_activity();
}
void wb_clock_setting(int field) {
  if(field<0 || field>2) return;
  xSemaphoreTake(lock,portMAX_DELAY);
  bool enabled=state.clock_enabled;
  unsigned delay=state.clock_idle_seconds;
  unsigned theme=state.clock_theme;
  unsigned kind=state.standby_kind,style=state.music_style;
  xSemaphoreGive(lock);
  if(field==0) enabled=!enabled;
  else if(field==1) delay=wb_clock_next_timeout(delay);
  else {
    wb_clock_choice_t next=wb_clock_choice_next((wb_clock_choice_t){theme,kind,style});
    theme=next.theme;kind=next.kind;style=next.style;
  }
  nvs_handle_t n;
  esp_err_t e=nvs_open("workbench",NVS_READWRITE,&n);
  if(e==ESP_OK) {
    e=nvs_set_u8(n,"clock_on",enabled?1:0);
    if(e==ESP_OK&&enabled)e=nvs_set_u8(n,"aquarium_on",0);
    if(e==ESP_OK) e=nvs_set_u16(n,"clock_idle",delay);
    if(e==ESP_OK) e=nvs_set_u8(n,"clock_theme",theme);
    if(e==ESP_OK) e=nvs_set_u8(n,"standby_kind",kind);
    if(e==ESP_OK) e=nvs_set_u8(n,"music_style",style);
    if(e==ESP_OK) e=nvs_commit(n);
    nvs_close(n);
  }
  xSemaphoreTake(lock,portMAX_DELAY);
  state.clock_save_error=e!=ESP_OK;
  if(e==ESP_OK) {state.clock_enabled=enabled;if(enabled)state.aquarium_enabled=false;state.clock_idle_seconds=delay;state.clock_theme=theme;state.standby_kind=kind;state.music_style=style;}
  last_user_activity=esp_timer_get_time();
  state.revision++;
  xSemaphoreGive(lock);
}
void wb_aquarium_standby(bool enabled) {
  if(wb_ota_busy())return;
  xSemaphoreTake(lock,portMAX_DELAY);
  bool clock=enabled?false:state.clock_enabled;
  xSemaphoreGive(lock);
  nvs_handle_t n;esp_err_t e=nvs_open("workbench",NVS_READWRITE,&n);
  if(e==ESP_OK){e=nvs_set_u8(n,"aquarium_on",enabled?1:0);if(e==ESP_OK)e=nvs_set_u8(n,"clock_on",clock?1:0);if(e==ESP_OK)e=nvs_commit(n);nvs_close(n);}
  xSemaphoreTake(lock,portMAX_DELAY);
  state.clock_save_error=e!=ESP_OK;
  if(e==ESP_OK){state.aquarium_enabled=enabled;state.clock_enabled=clock;}
  last_user_activity=esp_timer_get_time();state.revision++;xSemaphoreGive(lock);
}
void wb_aquarium_standby_toggle(void) {
  xSemaphoreTake(lock,portMAX_DELAY);bool enabled=state.aquarium_enabled;xSemaphoreGive(lock);
  wb_aquarium_standby(!enabled);
}
void wb_aquarium_exit(void) {
  if(wb_clock_wake_reason(WB_ACTIVITY_TOUCH))return;
  wb_page(WB_HOME);
}
void wb_ptt(bool down, bool chat) {
  if(down && wb_ota_busy())return;
  xSemaphoreTake(lock, portMAX_DELAY);
  if(chat || state.page==WB_CHAT) {
    xSemaphoreGive(lock);
    wb_chat_ptt(down);
    return;
  }
  const bool change = state.recording != down;
  if (down && (!last_helper || esp_timer_get_time() - last_helper > 6000000)) {
    state.service = WB_ERROR;
    state.revision++;
    xSemaphoreGive(lock);
    return;
  }
  if (change) {
    if (down)
      recording_chat = chat;
    chat = recording_chat;
    state.recording = down;
    state.service = down ? WB_RECORDING : WB_PROCESSING;
    state.revision++;
  }
  xSemaphoreGive(lock);
  if (change)
    wb_audio_record(down, chat);
}
void wb_set_joystick(int x, int y, unsigned buttons, unsigned count) {
  wb_led_buttons(buttons); /* observe debounced keys; never inject HID input */
  xSemaphoreTake(lock, portMAX_DELAY);
  /* Idle activity is confirmed by wb_input.c; do not re-introduce raw ADC
   * spikes here after that filter. This function updates display state only. */
  state.joy_x = x;
  state.joy_y = y;
  state.buttons = buttons;
  state.joy_presses = count;
  xSemaphoreGive(lock);
}
void wb_game_direction(int *x, int *y, bool *pressed) {
  xSemaphoreTake(lock, portMAX_DELAY);
  *x = state.joy_x;
  *y = state.joy_y;
  *pressed = (state.buttons & 8) != 0;
  xSemaphoreGive(lock);
}
void wb_set_battery(int mv, int percent, bool valid) {
  xSemaphoreTake(lock, portMAX_DELAY);
  state.battery_mv = mv;
  state.battery_percent = percent;
  state.battery_valid = valid;
  state.charge_state=wb_charge_confirmed_state(charge_signal,mv,valid);
  state.revision++;
  xSemaphoreGive(lock);
  wb_transport_battery(percent,valid);
}
void wb_set_charge_state(unsigned charge) {
  if(charge>WB_CHARGE_FULL)charge=WB_CHARGE_UNKNOWN;
  xSemaphoreTake(lock,portMAX_DELAY);
  charge_signal=charge;
  charge=wb_charge_confirmed_state(charge_signal,state.battery_mv,state.battery_valid);
  if(state.charge_state!=charge){state.charge_state=charge;state.revision++;}
  xSemaphoreGive(lock);
}
static int number(cJSON *o, const char *name, int fallback) {
  cJSON *v = cJSON_GetObjectItemCaseSensitive(o, name);
  return cJSON_IsNumber(v) ? v->valueint : fallback;
}
static const char *string(cJSON *o, const char *name) {
  cJSON *v = cJSON_GetObjectItemCaseSensitive(o, name);
  return cJSON_IsString(v) ? v->valuestring : "";
}
static __attribute__((noinline)) void standard_command(cJSON *root,const char *t);
void wb_command(const char *json) {
  if(wb_ota_command(json))return;
  cJSON *root = cJSON_Parse(json);
  if (!cJSON_IsObject(root)) {
    cJSON_Delete(root);
    return;
  }
  const char *t = string(root, "t");
  if(wb_ota_busy() && strcmp(t,"ping") && strcmp(t,"hello") && strcmp(t,"xz_status") && strcmp(t,"perf")) {
    cJSON_Delete(root);wb_transport_send("{\"t\":\"update_busy\"}");return;
  }
  if(!strcmp(t,"clock_diag")) {
    char reply[320];
    xSemaphoreTake(lock,portMAX_DELAY);
    snprintf(reply,sizeof(reply),"{\"t\":\"clock_diag\",\"wake_count\":%u,\"wake_reason\":%u,\"wake_age_ms\":%lld,\"touch\":%u,\"key\":%u,\"joystick\":%u,\"other\":%u}",
      clock_wake_count,clock_wake_reason,clock_woke_at?(long long)((esp_timer_get_time()-clock_woke_at)/1000):-1LL,
      activity_counts[1],activity_counts[2],activity_counts[3],activity_counts[0]);
    xSemaphoreGive(lock);cJSON_Delete(root);wb_transport_send(reply);return;
  }
  if(!strcmp(t,"joy_get")||!strcmp(t,"joy_set")){wb_joystick_command(root);cJSON_Delete(root);return;}
  if(!strcmp(t,"weather_set")||!strcmp(t,"weather_get")||!strcmp(t,"weather_clear")||!strcmp(t,"weather_search")) {
    wb_weather_command(root);cJSON *secret=cJSON_GetObjectItemCaseSensitive(root,"key");
    if(cJSON_IsString(secret))memset(secret->valuestring,0,strlen(secret->valuestring));
    cJSON_Delete(root);return;
  }
  if(!strcmp(t,"wake_status")){wb_transport_send("{\"t\":\"error\",\"code\":\"feature_removed\"}");cJSON_Delete(root);return;}
  if(!strcmp(t,"xz_diag")) {wb_diag_send();cJSON_Delete(root);return;}
  if(!strcmp(t,"charge_diag")) {wb_charge_diag_send();cJSON_Delete(root);return;}
  if(!strcmp(t,"xz_status")||!strcmp(t,"xz_retry")||!strcmp(t,"xz_cancel")) {
    wb_transport_send("{\"t\":\"error\",\"code\":\"feature_removed\"}");cJSON_Delete(root);return;
  }
  if(!strncmp(t,"led_",4)) {
    wb_led_command(root);cJSON_Delete(root);return;
  }
  standard_command(root,t);
}
// Only ordinary commands reserve the large device/status reply buffer.
// Ownership of root transfers here; every existing exit still deletes it once.
static __attribute__((noinline)) void standard_command(cJSON *root,const char *t) {
  char response[768] = {0};
  bool persist = false;
  bool changed = false;
  if (!strcmp(t, "audio_out")) {
    int page;wb_settings_t config;wb_controls(&page,&config);
    if(page!=WB_CHAT)wb_audio_receive(string(root, "data"));
    cJSON_Delete(root);
    return;
  }
  if(!strcmp(t,"wifi_join") || !strcmp(t,"wifi_status")) {
    if(!strcmp(t,"wifi_join")) {
      int id=number(root,"id",0);
      bool ok=id>0 && wb_wifi_join(string(root,"ssid"),string(root,"password"),(unsigned)id);
      snprintf(response,sizeof(response),"{\"t\":\"wifi_ack\",\"id\":%d,\"ok\":%d}",id,ok);
    } else {
      wb_wifi_state_t w;wb_wifi_snapshot(&w);
      snprintf(response,sizeof(response),"{\"t\":\"wifi_state\",\"id\":%u,\"state\":%d,\"online\":%d,\"reboot\":%d}",w.request_id,w.status,w.online,w.reboot_pending);
    }
    cJSON_Delete(root);wb_transport_send(response);return;
  }
  if(!strcmp(t,"wifi_setup")) {
    wb_page(WB_WIFI);cJSON_Delete(root);return;
  }
  if(!strcmp(t,"voice_cancel")) {
    int id=number(root,"id",0);if(id>0)wb_voice_wire_cancel((unsigned)id);
    cJSON_Delete(root);return;
  }
  xSemaphoreTake(lock, portMAX_DELAY);
  last_helper = esp_timer_get_time();
  if (!strcmp(t, "hello")) {
    state.service = number(root, "voice", WB_UNCONFIGURED);
    changed=true;
  } else if (!strcmp(t, "status")) {
    int v = number(root, "state", WB_IDLE);
    if (v >= 0 && v <= WB_UNCONFIGURED)
      state.service = v;
    snprintf(state.message, sizeof(state.message), "%s",
             string(root, "message"));
    changed=true;
  } else if (!strcmp(t, "agent")) {
    int v = number(root, "state", 0);
    state.agent = v >= 0 && v < 5 ? v : 0;
    state.agent_source=wb_agent_source(string(root,"source"));
    changed=true;
  } else if (!strcmp(t, "keys")) {
    cJSON *keys = cJSON_GetObjectItemCaseSensitive(root, "keys");
    if (cJSON_IsArray(keys) && cJSON_GetArraySize(keys) == 3) {
      wb_keymap_t next[3];
      bool ok = true;
      for (int i = 0; i < 3; i++) {
        cJSON *k = cJSON_GetArrayItem(keys, i);
        int m = number(k, "mod", -1), v = number(k, "key", -1);
        if (m < 0 || m > 255 || v < 0 || v > 0xe7)
          ok = false;
        next[i] = (wb_keymap_t){m, v};
      }
      if (ok) {
        memcpy(state.config.keys, next, sizeof(next));
        persist = true;
      }
    }
  } else if (!strcmp(t,"apps_begin")) {
    wb_apps_begin(&app_cache,(unsigned)number(root,"seq",0),number(root,"count",-1));
  } else if (!strcmp(t,"app_meta")) {
    unsigned seq=(unsigned)number(root,"seq",0);int i=number(root,"index",-1);
    if(wb_apps_metadata(&app_cache,seq,i,string(root,"id"),string(root,"name"),number(root,"windows",1))) {
      const char *hash=string(root,"image");
      if(strlen(hash)==8)wb_apps_image(&app_cache,seq,i,(uint32_t)strtoul(hash,NULL,16),number(root,"reuse",0)==1);
    }
  } else if (!strcmp(t,"app_part")) {
    uint8_t *bytes=malloc(2048);size_t n=0;
    const char *data=string(root,"data");
    if(bytes && !mbedtls_base64_decode(bytes,2048,&n,(const uint8_t *)data,strlen(data))) {
      int part=number(root,"part",-1);const char *codec=string(root,"codec");
      uint8_t *raw=NULL;size_t want=part==4?WB_APP_LABEL_BYTES:2048;
      if(!strcmp(codec,"rle16")) {
        raw=malloc(want);
        if(raw&&wb_app_unpack(bytes,n,raw,want))wb_apps_part(&app_cache,(unsigned)number(root,"seq",0),number(root,"index",-1),part,raw,want);
      } else if(!*codec)wb_apps_part(&app_cache,(unsigned)number(root,"seq",0),number(root,"index",-1),part,bytes,n);
      free(raw);
    }
    free(bytes);
  } else if (!strcmp(t,"apps_commit")) {
    int seq=number(root,"seq",0);changed=wb_apps_commit(&app_cache,(unsigned)seq);
    snprintf(response,sizeof(response),"{\"t\":\"apps_ack\",\"seq\":%d,\"ok\":%d}",seq,changed?1:0);
  }
  if (!strcmp(t, "ping") || !strcmp(t, "hello") || persist) {
    bool usb=wb_transport_usb(),ble=wb_transport_ble();
    int shown_battery=wb_battery_display(state.battery_percent,state.battery_valid,usb,state.charge_state);
    snprintf(response, sizeof(response),
             "{\"t\":\"device\",\"fw\":\"OK board v23.1.9\",\"aquarium_v\":1,\"agent_v\":1,\"ota_v\":1,\"voice_v\":2,\"joy_v\":1,\"apps_v\":3,\"ble_link_v\":1,\"led_v\":1,\"fx_v\":1,\"xz_v\":0,\"led_ready\":%d,\"page\":%d,"
             "\"battery\":%d,\"mv\":%d,\"lang\":%d,\"keys\":[{\"mod\":%d,"
             "\"key\":%d},{\"mod\":%d,\"key\":%d},{\"mod\":%d,\"key\":%d}],"
             "\"brightness\":%d,\"volume\":%d,\"clock\":{\"enabled\":%d,\"idle_s\":%u,\"theme\":%u,\"valid\":%d},"
             "\"usb\":%d,\"ble\":%d,\"link\":%d,\"battery_display\":%d,\"charge_detect\":%d,\"charging\":%s,\"charge_full\":%d,\"data_link\":%d}",
             wb_led_ready(),state.page, state.battery_valid ? state.battery_percent : -1,
             state.battery_mv, state.config.language,
             state.config.keys[0].modifier, state.config.keys[0].key,
             state.config.keys[1].modifier, state.config.keys[1].key,
             state.config.keys[2].modifier, state.config.keys[2].key,
             state.config.brightness,state.volume,state.clock_enabled,state.clock_idle_seconds,state.clock_theme,time(NULL)>=1704067200,
             usb,ble,wb_active_link(state.config.connection,usb,ble),shown_battery,
             state.charge_state!=WB_CHARGE_UNKNOWN,state.charge_state==WB_CHARGE_UNKNOWN?"null":state.charge_state==WB_CHARGE_ACTIVE?"true":"false",state.charge_state==WB_CHARGE_FULL,wb_transport_data_link());
  }
  if (!strcmp(t, "perf")) {
    snprintf(response, sizeof(response),
             "{\"t\":\"perf\",\"frames\":%u,\"render_us\":%d,\"present_us\":%d,\"page\":%d,\"app_offset\":%d,\"dragging\":%d,"
             "\"idle_ms\":%lld,\"clock_on\":%d,\"idle_s\":%u,\"preview\":%d,\"recording\":%d,\"pairing\":%d,\"buttons\":%u,\"joy_x\":%d,\"joy_y\":%d}",
             perf_frames,perf_render_us,perf_present_us,perf_page,perf_app_offset,perf_dragging,
             (long long)((esp_timer_get_time()-last_user_activity)/1000),state.clock_enabled,state.clock_idle_seconds,
             state.clock_preview,state.recording,state.pairing_pin>=0,state.buttons,state.joy_x,state.joy_y);
  }
  if(changed || persist) state.revision++;
  xSemaphoreGive(lock);
  cJSON_Delete(root);
  if (response[0])
    wb_transport_send(response);
  if (persist)
    save();
}
