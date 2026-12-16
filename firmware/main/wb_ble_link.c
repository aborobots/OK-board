#include "wb_ble_link.h"
#include "wb.h"
#include "wb_status.h"
#include "wb_link_frame.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "host/ble_hs.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_uuid.h"
#include <stdlib.h>
#include <string.h>

#define UUID(n) BLE_UUID128_INIT(0x91,0x3b,0x65,0x0e,0x76,0x2b,0x43,0x8c,0x74,0x4f,0xc7,0x6a,n,0x00,0x7a,0x9e)
static const ble_uuid128_t service_uuid=UUID(1),rx_uuid=UUID(2),tx_uuid=UUID(3);
static uint16_t tx_handle;
static volatile uint16_t peer=BLE_HS_CONN_HANDLE_NONE;
static volatile bool subscribed,secure;
static volatile uint32_t epoch=1;
static wb_link_frame_t *assembling;
static QueueHandle_t incoming;
typedef struct {char *line;uint32_t epoch;} command_t;
static struct ble_gap_event_listener listener;

bool wb_ble_link_ready(void) {return peer!=BLE_HS_CONN_HANDLE_NONE && secure && subscribed;}
uint32_t wb_ble_link_epoch(void) {return epoch;}
static void reset_stream(void) {wb_link_frame_reset(assembling);if(++epoch==0)epoch=1;}
static bool authenticated(uint16_t conn) {
  struct ble_gap_conn_desc d;
  return !ble_gap_conn_find(conn,&d) && d.sec_state.encrypted && d.sec_state.authenticated;
}
static int access(uint16_t conn,uint16_t attr,struct ble_gatt_access_ctxt *ctx,void *arg) {
  (void)attr;(void)arg;
  if(!authenticated(conn))return BLE_ATT_ERR_INSUFFICIENT_AUTHEN;
  if(peer!=BLE_HS_CONN_HANDLE_NONE && conn!=peer)return BLE_ATT_ERR_INSUFFICIENT_RES;
  if(ctx->op==BLE_GATT_ACCESS_OP_READ_CHR) {
    const char info[]="OK board Link/1";
    return os_mbuf_append(ctx->om,info,sizeof(info)-1)?BLE_ATT_ERR_INSUFFICIENT_RES:0;
  }
  if(ctx->op!=BLE_GATT_ACCESS_OP_WRITE_CHR)return BLE_ATT_ERR_UNLIKELY;
  if(!wb_ble_link_ready())return BLE_ATT_ERR_INSUFFICIENT_AUTHOR;
  size_t count=OS_MBUF_PKTLEN(ctx->om);
  if(!count || count>512)return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
  uint8_t bytes[512];
  if(os_mbuf_copydata(ctx->om,0,count,bytes))return BLE_ATT_ERR_UNLIKELY;
  for(size_t i=0;i<count;i++) {
    int result=wb_link_frame_push(assembling,bytes[i]);
    if(result<0)return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    if(result==1) {
      if(assembling->used) {
        char *copy=heap_caps_malloc(assembling->used+1,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
        if(!copy){assembling->rejected=true;return BLE_ATT_ERR_INSUFFICIENT_RES;}
        memcpy(copy,assembling->bytes,assembling->used+1);
        command_t cmd={copy,epoch};
        if(xQueueSend(incoming,&cmd,0)!=pdTRUE){memset(copy,0,assembling->used);free(copy);assembling->rejected=true;return BLE_ATT_ERR_INSUFFICIENT_RES;}
      }
      wb_link_frame_reset(assembling);
    }
  }
  return 0;
}
static const struct ble_gatt_svc_def services[]={
  {.type=BLE_GATT_SVC_TYPE_PRIMARY,.uuid=&service_uuid.u,
   .characteristics=(struct ble_gatt_chr_def[]){
    {.uuid=&rx_uuid.u,.access_cb=access,
     .flags=BLE_GATT_CHR_F_WRITE|BLE_GATT_CHR_F_WRITE_ENC|BLE_GATT_CHR_F_WRITE_AUTHEN,.min_key_size=16},
    {.uuid=&tx_uuid.u,.access_cb=access,.val_handle=&tx_handle,
     .flags=BLE_GATT_CHR_F_READ|BLE_GATT_CHR_F_NOTIFY|BLE_GATT_CHR_F_READ_ENC|BLE_GATT_CHR_F_READ_AUTHEN,.min_key_size=16},
    {0}}},
  {0}
};
static int events(struct ble_gap_event *e,void *arg) {
  (void)arg;
  switch(e->type) {
    case BLE_GAP_EVENT_SUBSCRIBE:
      if(e->subscribe.attr_handle==tx_handle) {
        if(!authenticated(e->subscribe.conn_handle))break;
        if(peer!=BLE_HS_CONN_HANDLE_NONE && peer!=e->subscribe.conn_handle)break;
        peer=e->subscribe.conn_handle;subscribed=e->subscribe.cur_notify;
        secure=authenticated(peer);reset_stream();
        if(!subscribed){peer=BLE_HS_CONN_HANDLE_NONE;secure=false;}
      }
      break;
    case BLE_GAP_EVENT_ENC_CHANGE:
      if(peer==e->enc_change.conn_handle) {
        secure=!e->enc_change.status && authenticated(peer);
        if(!secure)reset_stream();
      }
      break;
    case BLE_GAP_EVENT_DISCONNECT:
      if(peer==e->disconnect.conn.conn_handle) {
        peer=BLE_HS_CONN_HANDLE_NONE;subscribed=secure=false;reset_stream();
      }
      break;
  }
  return 0;
}
void wb_ble_link_close(void) {
  uint16_t conn=peer;
  if(conn!=BLE_HS_CONN_HANDLE_NONE)ble_gap_terminate(conn,BLE_ERR_REM_USER_CONN_TERM);
}
/* Runs only on the transport TX task. Retrying resource exhaustion is bounded;
 * abandoning half a JSON line closes the link rather than reusing its tail. */
bool wb_ble_link_send(const char *line,uint32_t wanted) {
  uint16_t conn=peer;
  size_t len=strlen(line),at=0;
  int64_t deadline=esp_timer_get_time()+2000000;
  while(at<len) {
    if(!wb_ble_link_ready() || epoch!=wanted || peer!=conn)return false;
    unsigned mtu=ble_att_mtu(conn),chunk=mtu>3?mtu-3:20;
    if(chunk>244)chunk=244;
    if(chunk>len-at)chunk=len-at;
    struct os_mbuf *m=ble_hs_mbuf_from_flat(line+at,chunk);
    int rc=m?ble_gatts_notify_custom(conn,tx_handle,m):BLE_HS_ENOMEM;
    if(!rc)at+=chunk;
    else if(rc!=BLE_HS_ENOMEM && rc!=BLE_HS_EAGAIN && rc!=BLE_HS_EBUSY)return false;
    else if(esp_timer_get_time()>deadline)return false;
    else vTaskDelay(pdMS_TO_TICKS(2));
  }
  return true;
}
static void receive_task(void *arg) {
  (void)arg;command_t c;
  while(1)if(xQueueReceive(incoming,&c,portMAX_DELAY)==pdTRUE) {
    if(c.epoch==epoch && wb_ble_link_ready())wb_transport_receive(c.line,WB_LINK_BLE,c.epoch);
    memset(c.line,0,strlen(c.line));free(c.line);
  }
}
esp_err_t wb_ble_link_init(void) {
  incoming=xQueueCreate(16,sizeof(command_t));
  assembling=heap_caps_calloc(1,sizeof(*assembling),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
  if(!incoming || !assembling)return ESP_ERR_NO_MEM;
  if(ble_gatts_count_cfg(services) || ble_gatts_add_svcs(services) ||
     ble_gap_event_listener_register(&listener,events,NULL))return ESP_FAIL;
  if(xTaskCreate(receive_task,"wb_ble_rx",6144,NULL,4,NULL)!=pdPASS)return ESP_ERR_NO_MEM;
  return ESP_OK;
}
