#include "wb_led.h"
#include "wb_led_presets.h"
#include "wb_led_agent.h"
#include "wb.h"
#include "wb_diag.h"
#include "driver/rmt_tx.h"
#include "driver/rmt_encoder.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mbedtls/base64.h"
#include "nvs.h"
#include "nvs_flash.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static rmt_channel_handle_t channel;
static rmt_encoder_handle_t encoder;
static rmt_symbol_word_t *symbols;
static SemaphoreHandle_t gate;
static bool ready,storage,save_error,manual,wire_valid;
static uint8_t matrix[480],key_effects[9],last_wire[489];
static unsigned brightness=25,frame_index;
static uint8_t matrix_level=100;
static bool matrix_level_dirty,matrix_save_error;
static int64_t matrix_save_at;
static uint32_t started;
static wb_led_power_t power={.estimate_ma=WB_LED_IDLE_MA};
static wb_fx_t *slots[WB_FX_SLOTS],*staging;
static unsigned upload,upload_slot,received;
static int64_t upload_deadline;
typedef struct {uint32_t magic;uint8_t selected,enabled,gamma;wb_key_light_t keys;} preferences_t;
static preferences_t prefs={.magic=0x33505846,.gamma=0,.keys={.brightness=10,.period_ms=1600,.colors={255,64,96,30,150,255,255,160,30}}};
static portMUX_TYPE button_mux=portMUX_INITIALIZER_UNLOCKED;
static unsigned last_buttons;
static uint32_t press_time;
static int press_key;
static bool pressed_once;
static portMUX_TYPE agent_mux=portMUX_INITIALIZER_UNLOCKED;
static bool agent_active,agent_helper,agent_recording;
static unsigned agent_state;
static int64_t agent_confirm_until;
static uint8_t agent_matrix[WB_LED_RGB_BYTES];
void wb_led_agent_state(bool active,bool helper,unsigned state,bool recording) {
  portENTER_CRITICAL(&agent_mux);
  agent_active=active;agent_helper=helper;agent_state=state;agent_recording=recording;
  if(!active)agent_confirm_until=0;
  portEXIT_CRITICAL(&agent_mux);
}
void wb_led_agent_confirm(void) {
  portENTER_CRITICAL(&agent_mux);
  agent_confirm_until=esp_timer_get_time()+900000;
  portEXIT_CRITICAL(&agent_mux);
}
bool wb_led_ready(void){return ready;}
void wb_led_buttons(unsigned buttons) {
  portENTER_CRITICAL(&button_mux);
  unsigned edge=(buttons&7)&~last_buttons;last_buttons=buttons&7;
  for(int i=0;i<3;i++)if(edge&(1u<<i)){press_key=i;press_time=(uint32_t)(esp_timer_get_time()/1000);pressed_once=true;}
  portEXIT_CRITICAL(&button_mux);
}
static bool exists(unsigned selection){return selection<WB_FX_BUILTINS||(selection<WB_FX_TOTAL&&slots[selection-WB_FX_BUILTINS]);}
static unsigned frames(unsigned selection){return selection<5?wb_presets[selection].count:slots[selection-5]->count;}
static unsigned interval(unsigned selection){return selection<5?wb_presets[selection].interval:slots[selection-5]->interval_ms;}
static unsigned level(unsigned selection){return selection<5?10:slots[selection-5]->brightness;}
static const uint8_t *pixels(unsigned selection,unsigned index){return selection<5?wb_presets[selection].rgb+index*480:slots[selection-5]->rgb[index];}
static const char *name(unsigned selection){return selection<5?wb_presets[selection].name:slots[selection-5]->name;}
static esp_err_t transmit(const uint8_t *rgb,unsigned intensity,wb_led_power_t *out) {
  // All runtime callers hold gate. Initialization runs before the worker and
  // command transport are started. RMT reads symbols, never this scratch space.
  static uint8_t wire[489],corrected[480];
  for(int i=0;i<480;i++){
    unsigned value=prefs.gamma?wb_led_gamma(rgb[i]):rgb[i];
    corrected[i]=(uint8_t)((value*matrix_level+50)/100);
  }
  *out=wb_led_compose(corrected,key_effects,intensity,wire);
  if(wire_valid&&!memcmp(last_wire,wire,sizeof(wire)))return ESP_OK;
  for(unsigned i=0;i<163;i++) {
    uint32_t grb=((uint32_t)wire[i*3+1]<<16)|((uint32_t)wire[i*3]<<8)|wire[i*3+2];
    for(unsigned bit=0;bit<24;bit++) {
      bool one=grb&(1u<<(23-bit));
      symbols[i*24+bit]=(rmt_symbol_word_t){.level0=1,.duration0=one?14:7,.level1=0,.duration1=one?11:18};
    }
  }
  symbols[163*24]=(rmt_symbol_word_t){.level0=0,.duration0=4000,.level1=0,.duration1=4000};
  rmt_transmit_config_t config={.loop_count=0};
  esp_err_t e=rmt_transmit(channel,encoder,symbols,(163*24+1)*sizeof(*symbols),&config);
  if(e==ESP_OK)e=rmt_tx_wait_all_done(channel,100);
  if(e!=ESP_OK){ready=false;rmt_disable(channel);wire_valid=false;}
  else {memcpy(last_wire,wire,sizeof(wire));wire_valid=true;}
  return e;
}
static esp_err_t save_blob(const char *key,const void *value,size_t size) {
  if(!storage){save_error=true;return ESP_ERR_INVALID_STATE;}
  wb_diag_stage(WB_DIAG_LED_OPEN);
  nvs_handle_t n;esp_err_t e=nvs_open_from_partition("ledfx","effects",NVS_READWRITE,&n);
  if(e==ESP_OK){
    wb_diag_stage(WB_DIAG_LED_WRITE);e=nvs_set_blob(n,key,value,size);
    if(e==ESP_OK){wb_diag_stage(WB_DIAG_LED_COMMIT);e=nvs_commit(n);}
    nvs_close(n);
  }
  if(e==ESP_OK)wb_diag_stage(WB_DIAG_LED_SAVED);
  save_error=e!=ESP_OK;return e;
}
static void load_storage(void) {
  /* Never erase the legacy NVS or an unrecognized lighting partition. */
  storage=nvs_flash_init_partition("ledfx")==ESP_OK;if(!storage)return;
  nvs_handle_t n;if(nvs_open_from_partition("ledfx","effects",NVS_READONLY,&n)!=ESP_OK)return;
  for(int i=0;i<WB_FX_SLOTS;i++){
    char key[8];snprintf(key,sizeof(key),"slot%d",i);size_t size=0;
    if(nvs_get_blob(n,key,NULL,&size)!=ESP_OK||size>sizeof(wb_fx_t)||size<offsetof(wb_fx_t,rgb))continue;
    wb_fx_t *f=heap_caps_calloc(1,sizeof(*f),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if(f&&nvs_get_blob(n,key,f,&size)==ESP_OK&&wb_fx_valid(f,size))slots[i]=f;else free(f);
  }
  preferences_t read={0};size_t size=sizeof(read);
  if(nvs_get_blob(n,"prefs",&read,&size)==ESP_OK&&size==sizeof(read)&&read.magic==prefs.magic&&
     read.enabled<=1&&read.gamma<=1&&exists(read.selected)&&wb_keys_valid(&read.keys))prefs=read;
  uint8_t level_read=100;size=sizeof(level_read);
  if(nvs_get_blob(n,"matrix_lvl",&level_read,&size)==ESP_OK&&size==sizeof(level_read)&&level_read<=100)matrix_level=level_read;
  nvs_close(n);
}
static void refresh_locked(uint32_t now) {
  uint32_t trigger;int key;bool once;
  portENTER_CRITICAL(&button_mux);trigger=press_time;key=press_key;once=pressed_once;portEXIT_CRITICAL(&button_mux);
  wb_keys_frame(&prefs.keys,now,trigger,key,once,prefs.gamma,key_effects);
  if(!manual){
    if(prefs.enabled&&exists(prefs.selected)){
      frame_index=((uint32_t)(now-started)/interval(prefs.selected))%frames(prefs.selected);
      memcpy(matrix,pixels(prefs.selected,frame_index),480);brightness=level(prefs.selected);
    }else memset(matrix,0,480);
  }
  bool active,helper,recording,confirm;unsigned state;
  portENTER_CRITICAL(&agent_mux);
  active=agent_active;helper=agent_helper;recording=agent_recording;state=agent_state;
  confirm=esp_timer_get_time()<agent_confirm_until;
  portEXIT_CRITICAL(&agent_mux);
  if(ready && active) {
    wb_led_agent_frame(prefs.enabled,helper,state,recording,confirm,now,agent_matrix);
    unsigned intensity=level(prefs.selected);if(intensity>10)intensity=10;
    transmit(agent_matrix,intensity,&power);
  } else if(ready)transmit(matrix,brightness,&power);
}
static void matrix_level_flush_locked(int64_t now) {
  if(!matrix_level_dirty||!matrix_save_at||now<matrix_save_at)return;
  esp_err_t e=save_blob("matrix_lvl",&matrix_level,sizeof(matrix_level));
  matrix_save_error=e!=ESP_OK;
  if(e==ESP_OK){matrix_level_dirty=false;matrix_save_at=0;}
  else matrix_save_at=now+2000000;
}
void wb_led_matrix_level_set(int value,bool released) {
  if(!gate)return;
  if(value<0)value=0;else if(value>100)value=100;
  xSemaphoreTake(gate,portMAX_DELAY);
  if(matrix_level!=value){matrix_level=(uint8_t)value;matrix_level_dirty=true;}
  // Existing worker previews at 30ms. Persist only after release/inactivity.
  if(matrix_level_dirty)matrix_save_at=esp_timer_get_time()+(released?250000:1500000);
  xSemaphoreGive(gate);
}
static void worker(void *unused) {
  (void)unused;
  while(1){xSemaphoreTake(gate,portMAX_DELAY);
    matrix_level_flush_locked(esp_timer_get_time());
    if(staging&&esp_timer_get_time()>upload_deadline){free(staging);staging=NULL;upload=0;}
    refresh_locked((uint32_t)(esp_timer_get_time()/1000));xSemaphoreGive(gate);vTaskDelay(pdMS_TO_TICKS(30));}
}
static void refresh_saved(uint32_t now) {
  wb_diag_stage(WB_DIAG_LED_OUTPUT);
  refresh_locked(now);
  wb_diag_stage(ready?WB_DIAG_LED_DONE:WB_DIAG_LED_OUTPUT_FAILED);
}
esp_err_t wb_led_init(void) {
  gate=xSemaphoreCreateMutex();symbols=heap_caps_calloc(163*24+1,sizeof(*symbols),MALLOC_CAP_INTERNAL|MALLOC_CAP_DMA);
  if(!gate||!symbols)return ESP_ERR_NO_MEM;
  rmt_tx_channel_config_t config={.gpio_num=45,.clk_src=RMT_CLK_SRC_DEFAULT,.resolution_hz=20000000,
    .mem_block_symbols=64,.trans_queue_depth=1,.flags.with_dma=true};
  esp_err_t e=rmt_new_tx_channel(&config,&channel);if(e!=ESP_OK)return e;
  rmt_copy_encoder_config_t ec={};e=rmt_new_copy_encoder(&ec,&encoder);if(e!=ESP_OK)return e;
  e=rmt_enable(channel);if(e!=ESP_OK)return e;
  e=transmit(matrix,0,&power);if(e!=ESP_OK)return e;
  load_storage();started=esp_timer_get_time()/1000;ready=true;
  if(xTaskCreate(worker,"wb_led_fx",4096,NULL,2,NULL)!=pdPASS){ready=false;return ESP_ERR_NO_MEM;}
  return ESP_OK;
}
static bool integer(const cJSON *root,const char *key,int low,int high,int *out) {
  const cJSON *v=cJSON_GetObjectItemCaseSensitive(root,key);
  if(!cJSON_IsNumber(v)||!isfinite(v->valuedouble)||v->valuedouble<low||v->valuedouble>high||v->valuedouble!=v->valueint)return false;
  *out=v->valueint;return true;
}
static bool rgb_decode(const cJSON *root,uint8_t *rgb) {
  const cJSON *d=cJSON_GetObjectItemCaseSensitive(root,"rgb");size_t count=0;
  return cJSON_IsString(d)&&strlen(d->valuestring)==640&&mbedtls_base64_decode(rgb,480,&count,(const uint8_t*)d->valuestring,640)==0&&count==480;
}
static void ack(const char *type,int id,const char *error) {
  char reply[160];snprintf(reply,sizeof(reply),"{\"t\":\"%s\",\"id\":%d,\"ok\":%d,\"error\":\"%s\"}",type,id,error?0:1,error?error:"");wb_transport_send(reply);
}
static esp_err_t selection(unsigned selected,bool enabled) {
  preferences_t next=prefs;next.selected=selected;next.enabled=enabled;
  esp_err_t e=save_blob("prefs",&next,sizeof(next));if(e!=ESP_OK)return e;
  prefs=next;manual=false;started=esp_timer_get_time()/1000;refresh_saved(started);return ready?ESP_OK:ESP_FAIL;
}
void wb_led_control(int action) {
  if(!gate||!ready)return;
  xSemaphoreTake(gate,portMAX_DELAY);unsigned selected=prefs.selected;
  if(action){do{selected=(selected+WB_FX_TOTAL+(action<0?-1:1))%WB_FX_TOTAL;}while(!exists(selected));}
  selection(selected,action?prefs.enabled:manual?true:!prefs.enabled);xSemaphoreGive(gate);
}
void wb_led_snapshot(wb_led_view_t *out) {
  memset(out,0,sizeof(*out));if(!gate)return;
  xSemaphoreTake(gate,portMAX_DELAY);
  out->ready=ready;out->storage=storage;out->error=save_error||matrix_save_error;out->enabled=prefs.enabled;out->manual=manual;
  out->matrix_level=matrix_level;
  out->selected=prefs.selected;out->frame=frame_index;out->count=frames(prefs.selected);out->brightness=level(prefs.selected);
  for(unsigned i=0;i<WB_FX_TOTAL;i++)if(exists(i)){out->total++;if(i<=prefs.selected)out->ordinal++;}
  snprintf(out->name,sizeof(out->name),"%s",name(prefs.selected));
  memcpy(out->preview,pixels(prefs.selected,manual||!prefs.enabled?0:frame_index),480);
  xSemaphoreGive(gate);
}
static void library_reply(int id) {
  cJSON *r=cJSON_CreateObject();if(!r){ack("led_fx_ack",id,"no_memory");return;}
  cJSON_AddStringToObject(r,"t","led_fx_state");cJSON_AddNumberToObject(r,"id",id);cJSON_AddNumberToObject(r,"ok",1);
  cJSON_AddNumberToObject(r,"enabled",prefs.enabled);cJSON_AddNumberToObject(r,"selected",prefs.selected);
  cJSON_AddNumberToObject(r,"matrix_level",matrix_level);
  cJSON_AddNumberToObject(r,"storage",storage);cJSON_AddNumberToObject(r,"manual",manual);cJSON_AddNumberToObject(r,"gamma",prefs.gamma);
  cJSON *items=cJSON_AddArrayToObject(r,"items");
  cJSON_AddNumberToObject(r,"custom_slots",WB_FX_SLOTS);cJSON_AddNumberToObject(r,"max_frames",WB_FX_EDIT_MAX_FRAMES);
  for(unsigned i=0;i<WB_FX_TOTAL;i++)if(exists(i)){
    cJSON *item=cJSON_CreateObject();cJSON_AddItemToArray(items,item);cJSON_AddNumberToObject(item,"index",i);
    cJSON_AddStringToObject(item,"name",name(i));cJSON_AddNumberToObject(item,"count",frames(i));
    cJSON_AddNumberToObject(item,"interval_ms",interval(i));cJSON_AddNumberToObject(item,"brightness",level(i));
    if(i>=5)cJSON_AddNumberToObject(item,"hash",slots[i-5]->hash);
  }
  cJSON *k=cJSON_AddObjectToObject(r,"keys");cJSON_AddNumberToObject(k,"enabled",prefs.keys.enabled);
  cJSON_AddNumberToObject(k,"mode",prefs.keys.mode);cJSON_AddNumberToObject(k,"brightness",prefs.keys.brightness);cJSON_AddNumberToObject(k,"period_ms",prefs.keys.period_ms);
  cJSON *colors=cJSON_AddArrayToObject(k,"colors");for(int i=0;i<3;i++)cJSON_AddItemToArray(colors,cJSON_CreateNumber((prefs.keys.colors[i*3]<<16)|(prefs.keys.colors[i*3+1]<<8)|prefs.keys.colors[i*3+2]));
  char *json=cJSON_PrintUnformatted(r);if(json){wb_transport_send(json);free(json);}cJSON_Delete(r);
}
static __attribute__((noinline)) const char *effect_command(const cJSON *r,const char *t,int id) {
  int slot=0,token=0,count=0,duration=0,intensity=0,index=0,enabled=0;
  if(!strcmp(t,"led_fx_list")){library_reply(id);return "replied";}
  if(!strcmp(t,"led_fx_select")){
    if(!integer(r,"index",0,WB_FX_TOTAL-1,&index)||!exists(index))return "invalid_index";
    return selection(index,prefs.enabled)==ESP_OK?NULL:"save_or_output_failed";
  }
  if(!strcmp(t,"led_fx_enable")){
    if(!integer(r,"enabled",0,1,&enabled))return "invalid_enabled";
    return selection(prefs.selected,enabled)==ESP_OK?NULL:"save_or_output_failed";
  }
  if(!strcmp(t,"led_color_set")){
    if(!integer(r,"gamma",0,1,&enabled))return "invalid_gamma";
    preferences_t next=prefs;next.gamma=enabled;
    if(save_blob("prefs",&next,sizeof(next))!=ESP_OK)return "save_failed";
    prefs=next;refresh_saved(esp_timer_get_time()/1000);return ready?NULL:"output_failed";
  }
  if(!strcmp(t,"led_keys_set")){
    int mode=0,period=0;const cJSON *colors=cJSON_GetObjectItemCaseSensitive(r,"colors");
    if(!integer(r,"enabled",0,1,&enabled)||!integer(r,"mode",0,4,&mode)||!integer(r,"brightness",0,100,&intensity)||
      !integer(r,"period_ms",400,5000,&period)||!cJSON_IsArray(colors)||cJSON_GetArraySize(colors)!=3)return "invalid_keys";
    preferences_t next=prefs;next.keys.enabled=enabled;next.keys.mode=mode;next.keys.brightness=intensity;next.keys.period_ms=period;
    for(int i=0;i<3;i++){const cJSON *v=cJSON_GetArrayItem(colors,i);if(!cJSON_IsNumber(v)||!isfinite(v->valuedouble)||v->valuedouble<0||v->valuedouble>16777215||v->valuedouble!=v->valueint)return "invalid_keys";
      for(int c=0;c<3;c++)next.keys.colors[i*3+c]=(v->valueint>>(16-c*8))&255;}
    if(save_blob("prefs",&next,sizeof(next))!=ESP_OK)return "save_failed";
    prefs=next;refresh_saved(esp_timer_get_time()/1000);return ready?NULL:"output_failed";
  }
  if(!integer(r,"upload",1,2147483647,&token))return "invalid_upload";
  if(!strcmp(t,"led_fx_begin")){
    const cJSON *n=cJSON_GetObjectItemCaseSensitive(r,"name");
    if(!storage)return "storage_unavailable";
    if(staging&&esp_timer_get_time()<=upload_deadline)return "upload_busy";
    if(!integer(r,"slot",0,WB_FX_SLOTS-1,&slot)||!integer(r,"count",1,WB_FX_EDIT_MAX_FRAMES,&count)||!integer(r,"interval_ms",80,2000,&duration)||
       !integer(r,"brightness",0,100,&intensity)||!cJSON_IsString(n)||!n->valuestring[0]||strlen(n->valuestring)>48)return "invalid_animation";
    for(const unsigned char *p=(const unsigned char*)n->valuestring;*p;p++)if(*p<32)return "invalid_name";
    free(staging);staging=heap_caps_calloc(1,sizeof(wb_fx_t),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);if(!staging)return "no_memory";
    staging->magic=WB_FX_MAGIC;staging->count=count;staging->interval_ms=duration;staging->brightness=intensity;
    strcpy(staging->name,n->valuestring);upload=token;upload_slot=slot;received=0;upload_deadline=esp_timer_get_time()+30000000;return NULL;
  }
  if(!staging||upload!=(unsigned)token||esp_timer_get_time()>upload_deadline)return "stale_upload";
  if(!strcmp(t,"led_fx_abort")){free(staging);staging=NULL;upload=0;return NULL;}
  if(!strcmp(t,"led_fx_frame")){
    // Protected by gate, including USB/BLE commands and the animation worker.
    static uint8_t frame[480];if(!integer(r,"index",0,staging->count-1,&index)||!rgb_decode(r,frame))return "invalid_frame";
    if((received&(1u<<index))&&memcmp(frame,staging->rgb[index],480))return "conflicting_frame";
    memcpy(staging->rgb[index],frame,480);received|=1u<<index;upload_deadline=esp_timer_get_time()+30000000;return NULL;
  }
  if(!strcmp(t,"led_fx_commit")){
    if(received!=(staging->count==32?UINT32_MAX:(1u<<staging->count)-1))return "incomplete_upload";
    const cJSON *h=cJSON_GetObjectItemCaseSensitive(r,"hash");uint32_t hash=wb_fx_hash(staging);
    if(!cJSON_IsNumber(h)||!isfinite(h->valuedouble)||h->valuedouble<0||h->valuedouble>UINT32_MAX||h->valuedouble!=hash)return "hash_mismatch";
    staging->hash=hash;char key[8];snprintf(key,sizeof(key),"slot%u",upload_slot);
    if(save_blob(key,staging,offsetof(wb_fx_t,rgb)+staging->count*480)!=ESP_OK)return "save_failed";
    free(slots[upload_slot]);slots[upload_slot]=staging;staging=NULL;upload=0;
    if(prefs.selected==upload_slot+5){started=esp_timer_get_time()/1000;frame_index=0;}
    return NULL;
  }
  return "unknown_command";
}
static __attribute__((noinline)) void manual_command(const cJSON *root,const char *type,int id);
void wb_led_command(const cJSON *root) {
  const cJSON *t=cJSON_GetObjectItemCaseSensitive(root,"t");if(!cJSON_IsString(t))return;
  bool effects=!strncmp(t->valuestring,"led_fx_",7)||!strcmp(t->valuestring,"led_keys_set")||!strcmp(t->valuestring,"led_color_set");
  const char *reply=effects?"led_fx_ack":"led_ack";
  int id=0;if(!integer(root,"id",1,2147483647,&id)){ack(reply,0,"invalid_id");return;}
  if(!ready||!gate){ack(reply,id,"driver_unavailable");return;}
  if(effects){xSemaphoreTake(gate,portMAX_DELAY);const char *error=effect_command(root,t->valuestring,id);xSemaphoreGive(gate);
    if(!error||strcmp(error,"replied"))ack(reply,id,error);
    return;}
  manual_command(root,t->valuestring,id);
}
// Keep the large legacy matrix response out of the key-light save call chain.
static __attribute__((noinline)) void manual_command(const cJSON *root,const char *type,int id) {
  const char *reply="led_ack";int v=0,intensity=0;
  bool get=!strcmp(type,"led_get");uint8_t next[480];
  if(!get&&(!integer(root,"v",1,1,&v)||!integer(root,"brightness",0,100,&intensity)||!rgb_decode(root,next))){ack(reply,id,"invalid_frame");return;}
  xSemaphoreTake(gate,portMAX_DELAY);
  if(!ready){xSemaphoreGive(gate);ack(reply,id,"driver_unavailable");return;}
  if(!get){manual=true;memcpy(matrix,next,480);brightness=intensity;
    refresh_locked((uint32_t)(esp_timer_get_time()/1000));
    if(!ready){xSemaphoreGive(gate);ack(reply,id,"rmt_failed");return;}}
  char response[1100],encoded[641]={0};size_t size=0;if(get)mbedtls_base64_encode((uint8_t*)encoded,sizeof(encoded),&size,matrix,480);
  snprintf(response,sizeof(response),"{\"t\":\"%s\",\"id\":%d,\"ok\":1,\"v\":1,\"width\":10,\"height\":16,\"brightness\":%u,\"hash\":%lu,\"estimate_ma\":%u,\"budget_ma\":350,\"pwm_cap\":63,\"limited\":%d,\"rgb\":\"%s\"}",
    get?"led_state":"led_ack",id,brightness,(unsigned long)wb_led_hash(matrix,brightness),power.estimate_ma,power.limited,encoded);
  xSemaphoreGive(gate);wb_transport_send(response);
}
