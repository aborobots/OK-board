/* Signed, user-requested application updates only. No partition/bootloader
 * writes at runtime, no generic URL proxy, no credentials in messages. */
#ifdef WB_OTA_HOST_TEST
#include "ota_runtime_stubs.h"
#else
#include "wb_ota.h"
#include "wb_ota_policy.h"
#include "wb.h"
#include "wb_wake.h"
#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_heap_caps.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "mbedtls/pk.h"
#include "mbedtls/base64.h"
#include "mbedtls/sha256.h"
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char ota_contract[] __attribute__((used))=WB_OTA_CONTRACT;
extern const unsigned char ota_public_start[] asm("_binary_ota_public_pem_start");
extern const unsigned char ota_public_end[] asm("_binary_ota_public_pem_end");
static portMUX_TYPE mux=portMUX_INITIALIZER_UNLOCKED;
static wb_ota_view_t view;
static bool running,display_ok;
static volatile bool cancelled;
static int64_t input_at,ui_at;
static QueueHandle_t queue;
static SemaphoreHandle_t command_gate;
static bool accepting;
typedef struct {char *json;uint32_t generation;} job_t;
typedef struct {char version[32],entry[33],url[160],hash[65],channel[12];unsigned size,sequence;} manifest_t;
static unsigned request_id,received;
static uint32_t generation;
static esp_ota_handle_t handle;
static const esp_partition_t *destination;
static mbedtls_sha256_context hash_ctx;
static manifest_t selected;
static bool contract_seen;
static char tail[sizeof(ota_contract)];
static unsigned tail_used;

static const char *str(cJSON *j,const char *k){cJSON *v=cJSON_GetObjectItemCaseSensitive(j,k);return cJSON_IsString(v)?v->valuestring:"";}
static bool number(cJSON *j,const char *k,unsigned *out){cJSON*v=cJSON_GetObjectItemCaseSensitive(j,k);if(!cJSON_IsNumber(v)||v->valuedouble<0||v->valuedouble>2147483647||v->valuedouble!=(double)(unsigned)v->valuedouble)return false;*out=(unsigned)v->valuedouble;return true;}
static void state(unsigned stage,const char *error){portENTER_CRITICAL(&mux);view.stage=stage;view.request=request_id;view.received=received;view.size=selected.size;view.percent=selected.size?(unsigned)((uint64_t)received*100/selected.size):0;snprintf(view.error,sizeof(view.error),"%s",error?error:"");snprintf(view.version,sizeof(view.version),"%s",selected.version);portEXIT_CRITICAL(&mux);}
bool wb_ota_busy(void){portENTER_CRITICAL(&mux);bool b=running;portEXIT_CRITICAL(&mux);return b;}
void wb_ota_snapshot(wb_ota_view_t *out){portENTER_CRITICAL(&mux);*out=view;portEXIT_CRITICAL(&mux);wb_wifi_state_t wifi;wb_wifi_snapshot(&wifi);out->online=wifi.online;}
static void reply(unsigned id,bool ok,const char *error){char s[300];snprintf(s,sizeof(s),"{\"t\":\"ota_ack\",\"id\":%u,\"ok\":%d,\"offset\":%u,\"error\":\"%s\"}",id,ok,received,error?error:"");wb_transport_send_generation(s,generation);}
static void status_send(void){
    wb_ota_view_t s;wb_ota_snapshot(&s);
    const esp_partition_t *run=esp_ota_get_running_partition();
    char j[512];
    snprintf(j,sizeof(j),"{\"t\":\"ota_state\",\"ota_v\":1,\"layout\":\"%s\",\"running_slot\":%u,\"available\":%d,\"online\":%d,\"pending\":%d,\"busy\":%d,\"stage\":%u,\"id\":%u,\"offset\":%u,\"size\":%u,\"percent\":%u,\"error\":\"%s\",\"version\":\"%s\"}",
        WB_OTA_LAYOUT,(unsigned)(run?run->address:0),s.available,s.online,s.pending,wb_ota_busy(),
        s.stage,s.request,s.received,s.size,s.percent,s.error,s.version);
    wb_transport_send(j);
}
static bool verify_manifest(cJSON *j,manifest_t *m){
    if(!cJSON_IsObject(j)||strcmp(str(j,"board"),WB_OTA_BOARD)||strcmp(str(j,"layout"),WB_OTA_LAYOUT))return false;
    const char *entry=str(j,"entry"),*version=str(j,"version"),*sha=str(j,"sha256"),*channel=str(j,"channel");
    if(!wb_ota_id_valid(entry)||!wb_ota_version_valid(version)||strlen(sha)!=64||
       (strcmp(channel,"official")&&strcmp(channel,"community"))||!number(j,"size",&m->size)||m->size<288||m->size>WB_OTA_MAX||!number(j,"sequence",&m->sequence))return false;
    if((!strcmp(channel,"official")&&m->sequence==0)||(!strcmp(channel,"community")&&m->sequence!=0))return false;
    for(int i=0;i<64;i++)if(!((sha[i]>='0'&&sha[i]<='9')||(sha[i]>='a'&&sha[i]<='f')))return false;
    snprintf(m->url,sizeof(m->url),WB_OTA_ORIGIN "/api/firmware/%s",entry);
    if(strcmp(m->url,str(j,"url")))return false;
    snprintf(m->entry,sizeof(m->entry),"%s",entry);snprintf(m->version,sizeof(m->version),"%s",version);
    snprintf(m->hash,sizeof(m->hash),"%s",sha);snprintf(m->channel,sizeof(m->channel),"%s",channel);
    char canonical[640];int n=snprintf(canonical,sizeof(canonical),"OKBOARD-OTA-2\n%s\n%s\n%s\n%s\n%u\n%s\n%u\n%s\n%s\n",WB_OTA_BOARD,WB_OTA_LAYOUT,channel,entry,m->sequence,version,m->size,sha,m->url);
    unsigned char digest[32],signature[256];size_t siglen=0;
    if(n<=0||n>=(int)sizeof(canonical)||mbedtls_sha256((unsigned char*)canonical,n,digest,0)||
       mbedtls_base64_decode(signature,sizeof(signature),&siglen,(unsigned char*)str(j,"signature"),strlen(str(j,"signature")))||siglen!=256)return false;
    mbedtls_pk_context pk;mbedtls_pk_init(&pk);
    int e=mbedtls_pk_parse_public_key(&pk,ota_public_start,ota_public_end-ota_public_start);
    if(!e)e=mbedtls_pk_verify(&pk,MBEDTLS_MD_SHA256,digest,sizeof(digest),signature,siglen);
    mbedtls_pk_free(&pk);return e==0;
}
static esp_http_client_handle_t open_https(const char *url,int64_t *length){
    esp_http_client_config_t cfg={.url=url,.crt_bundle_attach=esp_crt_bundle_attach,.timeout_ms=12000,.buffer_size=2048,.buffer_size_tx=1024,.disable_auto_redirect=true};
    esp_http_client_handle_t http=esp_http_client_init(&cfg);if(!http)return NULL;
    esp_http_client_set_header(http,"Accept-Encoding","identity");
    if(esp_http_client_open(http,0)!=ESP_OK){esp_http_client_cleanup(http);return NULL;}
    *length=esp_http_client_fetch_headers(http);
    if(*length<0||esp_http_client_get_status_code(http)!=200){esp_http_client_cleanup(http);return NULL;}
    return http;
}
static cJSON *fetch_manifest(const char *entry){
    char url[160];if(entry[0])snprintf(url,sizeof(url),WB_OTA_ORIGIN "/api/install/%s",entry);else snprintf(url,sizeof(url),WB_OTA_ORIGIN "/api/ota/latest");
    int64_t length;esp_http_client_handle_t http=open_https(url,&length);if(!http)return NULL;
    char *buffer=heap_caps_malloc(4096,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);int used=0;bool good=buffer&&length<4096;
    while(good&&used<4095){int n=esp_http_client_read(http,buffer+used,4095-used);if(n<0){good=false;break;}if(!n)break;used+=n;}
    good=good&&esp_http_client_is_complete_data_received(http);esp_http_client_cleanup(http);
    cJSON *j=NULL;if(good){buffer[used]=0;j=cJSON_Parse(buffer);}free(buffer);return j;
}
static const char *begin_image(void){
    esp_ota_img_states_t current;const esp_partition_t *run=esp_ota_get_running_partition();
    if(!run||!view.available)return "migration_required";
    if(esp_ota_get_state_partition(run,&current)==ESP_OK&&current==ESP_OTA_IMG_PENDING_VERIFY)return "boot_not_confirmed";
    destination=esp_ota_get_next_update_partition(NULL);
    if(!destination||destination->address==run->address||destination->size<selected.size)return "no_inactive_slot";
    received=0;tail_used=0;contract_seen=false;handle=0;
    mbedtls_sha256_init(&hash_ctx);mbedtls_sha256_starts(&hash_ctx,0);
    if(esp_ota_begin(destination,OTA_WITH_SEQUENTIAL_WRITES,&handle)!=ESP_OK)return "flash_begin_failed";
    state(WB_OTA_RECEIVING,NULL);return NULL;
}
static const char *write_image(const unsigned char *data,unsigned len,unsigned offset){
    if(!handle||!wb_ota_chunk_valid(selected.size,offset,received,len))return "chunk_order_or_size";
    if(!offset){
        if(len<288||data[0]!=0xe9||data[12]!=9||data[13]!=0||memcmp(data+32,"\x32\x54\xcd\xab",4)||data[23]!=1)return "not_s3_application";
        char version[33];memcpy(version,data+48,32);version[32]=0;if(strcmp(version,selected.version))return "version_mismatch";
    }
    /* Find the public compatibility marker even across a chunk boundary. */
    const size_t marker=sizeof(ota_contract)-1;
    for(unsigned i=0;i<len;i++){if(tail_used==marker){memmove(tail,tail+1,marker-1);tail_used--;}tail[tail_used++]=(char)data[i];if(tail_used==marker&&!memcmp(tail,ota_contract,marker))contract_seen=true;}
    if(esp_ota_write(handle,data,len)!=ESP_OK)return "flash_write_failed";
    if(mbedtls_sha256_update(&hash_ctx,data,len))return "hash_failed";
    received+=len;state(WB_OTA_RECEIVING,NULL);return NULL;
}
static const char *finish_image(void){
    xSemaphoreTake(command_gate,portMAX_DELAY);
    accepting=false;bool stopped=cancelled;
    xSemaphoreGive(command_gate);
    if(stopped)return "cancelled";
    state(WB_OTA_VERIFYING,NULL);
    if(!handle||received!=selected.size||!contract_seen)return "incomplete_or_incompatible";
    unsigned char digest[32];char hex[65];if(mbedtls_sha256_finish(&hash_ctx,digest))return "hash_failed";
    for(int i=0;i<32;i++)snprintf(hex+i*2,3,"%02x",digest[i]);
    if(strcmp(hex,selected.hash))return "sha256_mismatch";
    esp_ota_handle_t ended=handle;handle=0;if(esp_ota_end(ended)!=ESP_OK)return "image_verification_failed";
    esp_app_desc_t desc;if(esp_ota_get_partition_description(destination,&desc)!=ESP_OK||strcmp(desc.version,selected.version))return "app_description_failed";
    if(esp_ota_set_boot_partition(destination)!=ESP_OK)return "boot_selection_failed";
    state(WB_OTA_REBOOTING,NULL);return NULL;
}
static const char *download_image(void){
    int64_t length;esp_http_client_handle_t http=open_https(selected.url,&length);if(!http)return "download_unavailable";
    if(length!=(int64_t)selected.size){esp_http_client_cleanup(http);return "download_size_mismatch";}
    unsigned char *buf=heap_caps_malloc(3072,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);const char *error=buf?NULL:"no_memory";
    unsigned used=0;int64_t started=esp_timer_get_time();
    while(!error&&received<selected.size){
        if(cancelled){error="cancelled";break;}
        if(esp_timer_get_time()-started>300000000){error="download_timeout";break;}
        unsigned want=selected.size-received;if(want>3072)want=3072;
        int n=esp_http_client_read(http,(char*)buf+used,want-used);
        if(n<=0){error="download_interrupted";break;}used+=n;
        if(used==want){error=write_image(buf,used,received);used=0;vTaskDelay(pdMS_TO_TICKS(1));}
    }
    if(!error&&!esp_http_client_is_complete_data_received(http))error="download_incomplete";
    free(buf);esp_http_client_cleanup(http);return error;
}
static void worker(void *unused){
    (void)unused;job_t job={0};const char *error=NULL;bool complete=false;received=0;selected=(manifest_t){0};
    if(xQueueReceive(queue,&job,pdMS_TO_TICKS(1000))!=pdTRUE){error="request_missing";goto done;}
    generation=job.generation;cJSON *j=cJSON_Parse(job.json);free(job.json);job.json=NULL;
    bool wifi=!strcmp(str(j,"t"),"ota_install");
    if(!number(j,"id",&request_id)||!request_id){cJSON_Delete(j);error="bad_request";goto done;}
    state(WB_OTA_CHECKING,NULL);
    /* Update session owns the device: stop audio before TLS/flash allocation. */
    wb_ptt(false,false);wb_chat_page(false);wb_wake_enable(false);wb_music_enable(false);wb_transport_release();
    vTaskDelay(pdMS_TO_TICKS(400));
    cJSON *manifest=cJSON_GetObjectItemCaseSensitive(j,"manifest"),*fetched=NULL;
    if(wifi){const char *entry=str(j,"entry");wb_wifi_state_t w;wb_wifi_snapshot(&w);
        if(!w.online){cJSON_Delete(j);error="wifi_required";goto done;}
        if(entry[0]&&!wb_ota_id_valid(entry)){cJSON_Delete(j);error="invalid_entry";goto done;}
        fetched=fetch_manifest(entry);manifest=fetched;
        if(fetched&&entry[0]&&strcmp(entry,str(fetched,"entry"))){cJSON_Delete(fetched);cJSON_Delete(j);error="entry_mismatch";goto done;}
    }
    bool verified=verify_manifest(manifest,&selected);cJSON_Delete(fetched);cJSON_Delete(j);
    if(!verified){error="manifest_invalid_or_unavailable";goto done;}
    if((error=begin_image()))goto done;
    reply(request_id,true,NULL);
    if(wifi){if(!(error=download_image()))error=finish_image();complete=!error;goto done;}
    while(!error&&!complete){
        if(xQueueReceive(queue,&job,pdMS_TO_TICKS(30000))!=pdTRUE){error="upload_timeout";break;}
        j=cJSON_Parse(job.json);free(job.json);job.json=NULL;unsigned id=0,offset=0;
        if(job.generation!=generation||!number(j,"id",&id)||id!=request_id){cJSON_Delete(j);error="session_changed";break;}
        const char *t=str(j,"t");
        if(!strcmp(t,"ota_abort"))error="cancelled";
        else if(!strcmp(t,"ota_data")){
            size_t used=0;unsigned char *buf=heap_caps_malloc(3072,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
            if(!buf)error="no_memory";
            else if(!number(j,"offset",&offset)||strlen(str(j,"data"))>4096||mbedtls_base64_decode(buf,3072,&used,(unsigned char*)str(j,"data"),strlen(str(j,"data"))))error="bad_chunk";
            else error=write_image(buf,(unsigned)used,offset);
            free(buf);if(!error)reply(id,true,NULL);
        }else if(!strcmp(t,"ota_commit")){error=finish_image();complete=!error;}
        else error="unexpected_command";
        cJSON_Delete(j);
    }
done:
    if(job.json)free(job.json);
    if(handle){esp_ota_abort(handle);handle=0;}mbedtls_sha256_free(&hash_ctx);
    if(complete){reply(request_id,true,NULL);status_send();vTaskDelay(pdMS_TO_TICKS(1800));esp_restart();}
    state(WB_OTA_FAILED,error?error:"failed");reply(request_id,false,error?error:"failed");
    /* Synchronize queue drain with senders, so no accepted request is lost. */
    xSemaphoreTake(command_gate,portMAX_DELAY);
    accepting=false;
    while(xQueueReceive(queue,&job,0)==pdTRUE)free(job.json);
    portENTER_CRITICAL(&mux);running=false;portEXIT_CRITICAL(&mux);
    xSemaphoreGive(command_gate);
    vTaskDelete(NULL);
}
bool wb_ota_command(const char *json){
    cJSON *j=cJSON_Parse(json);const char *type=str(j,"t");
    if(strncmp(type,"ota_",4)){cJSON_Delete(j);return false;}
    if(!strcmp(type,"ota_status")){cJSON_Delete(j);status_send();return true;}
    bool start=!strcmp(type,"ota_begin")||!strcmp(type,"ota_install");unsigned id=0;number(j,"id",&id);
    bool allowed=start||!strcmp(type,"ota_data")||!strcmp(type,"ota_commit")||!strcmp(type,"ota_abort");
    bool abort=!strcmp(type,"ota_abort");cJSON_Delete(j);const char *error=NULL;
    if(!queue||!command_gate||!view.available)error="migration_required";
    if(error){char s[180];snprintf(s,sizeof(s),"{\"t\":\"ota_ack\",\"id\":%u,\"ok\":0,\"error\":\"%s\"}",id,error);wb_transport_send(s);return true;}
    xSemaphoreTake(command_gate,portMAX_DELAY);
    if(!allowed||!id)error="bad_request";
    else if(start&&view.pending)error="boot_not_confirmed";
    else if(start&&wb_ota_busy())error="busy";
    else if(!start&&!wb_ota_busy())error="no_update_session";
    else if(!start&&(!accepting||id!=request_id||wb_transport_generation()!=generation))error="session_or_phase_mismatch";
    if(error){xSemaphoreGive(command_gate);char s[180];snprintf(s,sizeof(s),"{\"t\":\"ota_ack\",\"id\":%u,\"ok\":0,\"error\":\"%s\"}",id,error);wb_transport_send(s);return true;}
    if(abort&&id==request_id&&wb_transport_generation()==generation)cancelled=true;
    job_t job={.json=heap_caps_malloc(strlen(json)+1,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT),.generation=wb_transport_generation()};
    if(!job.json)error="no_memory";
    else {
        strcpy(job.json,json);
        if(start){cancelled=false;accepting=true;request_id=id;generation=job.generation;portENTER_CRITICAL(&mux);running=true;view.stage=WB_OTA_CHECKING;portEXIT_CRITICAL(&mux);}
        if(xQueueSend(queue,&job,0)!=pdTRUE){free(job.json);error="queue_full";}
    }
    if(!error&&start&&xTaskCreate(worker,"ok_ota",8192,NULL,2,NULL)!=pdPASS)error="no_worker_memory";
    if(error&&start){
        while(xQueueReceive(queue,&job,0)==pdTRUE)free(job.json);
        accepting=false;portENTER_CRITICAL(&mux);running=false;view.stage=WB_OTA_FAILED;snprintf(view.error,sizeof(view.error),"%s",error);portEXIT_CRITICAL(&mux);
    }
    xSemaphoreGive(command_gate);
    if(error){char s[180];snprintf(s,sizeof(s),"{\"t\":\"ota_ack\",\"id\":%u,\"ok\":0,\"error\":\"%s\"}",id,error);wb_transport_send(s);}
    return true;
}
void wb_ota_display_ready(void){portENTER_CRITICAL(&mux);display_ok=true;portEXIT_CRITICAL(&mux);}
void wb_ota_input_ready(void){portENTER_CRITICAL(&mux);input_at=esp_timer_get_time();portEXIT_CRITICAL(&mux);}
void wb_ota_ui_ready(void){portENTER_CRITICAL(&mux);ui_at=esp_timer_get_time();portEXIT_CRITICAL(&mux);}
static void health(void *arg){
    (void)arg;int64_t start=esp_timer_get_time();
    while(esp_timer_get_time()-start<30000000){
        vTaskDelay(pdMS_TO_TICKS(1000));portENTER_CRITICAL(&mux);int64_t now=esp_timer_get_time();bool good=display_ok&&input_at>start&&now-input_at<500000&&ui_at>start&&now-ui_at<1000000;portEXIT_CRITICAL(&mux);
        if(good&&esp_timer_get_time()-start>=10000000){
            if(esp_ota_mark_app_valid_cancel_rollback()==ESP_OK){portENTER_CRITICAL(&mux);view.pending=false;portEXIT_CRITICAL(&mux);vTaskDelete(NULL);}
        }
    }
    esp_ota_mark_app_invalid_rollback_and_reboot();esp_restart();
}
void wb_ota_init(void){
    const esp_partition_t *a=esp_partition_find_first(ESP_PARTITION_TYPE_APP,ESP_PARTITION_SUBTYPE_APP_OTA_0,NULL);
    const esp_partition_t *b=esp_partition_find_first(ESP_PARTITION_TYPE_APP,ESP_PARTITION_SUBTYPE_APP_OTA_1,NULL);
    const esp_partition_t *d=esp_partition_find_first(ESP_PARTITION_TYPE_DATA,ESP_PARTITION_SUBTYPE_DATA_OTA,NULL);
    view.available=a&&b&&d&&wb_ota_layout_valid(a->address,a->size,b->address,b->size,d->address,d->size);
    queue=xQueueCreate(4,sizeof(job_t));command_gate=xSemaphoreCreateMutex();view.available=view.available&&queue&&command_gate;
    esp_ota_img_states_t s;const esp_partition_t *run=esp_ota_get_running_partition();
    view.pending=run&&esp_ota_get_state_partition(run,&s)==ESP_OK&&s==ESP_OTA_IMG_PENDING_VERIFY;
    if(view.pending&&xTaskCreate(health,"ota_health",3072,NULL,2,NULL)!=pdPASS)esp_restart();
}
