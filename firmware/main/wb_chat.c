/* OK board direct XiaoZhi client. See licenses/xiaozhi-MIT.txt.
 * Own worker for HTTPS activation, MQTT/UDP or WSS and Opus. Never downloads OTA
 * firmware, changes GPIO, starts capture on page entry, or exports credentials.
 */
#include "wb.h"
#include "wb_chat.h"
#include "wb_diag.h"
#include "wb_xiao_wire.h"
#include "cJSON.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_websocket_client.h"
#include "mqtt_client.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "wb_codec.h"
#include "wb_wake_logic.h"
#include "wb_chat_logic.h"
#include "wb_chat_expression.h"
#include "wb_caption.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "mbedtls/aes.h"
#include "nvs.h"
#include "lwip/sockets.h"
#include "lwip/netdb.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define XZ_OTA "https://api.tenclass.net/xiaozhi/ota/"
#define XZ_MAX_JSON 8192
#define XZ_PCM 960 /* 60 ms @ 16 kHz */
typedef struct {int type;size_t len;uint8_t data[];} message_t;
typedef struct {unsigned epoch;size_t n;int16_t pcm[320];} capture_t;
typedef struct {
    bool mqtt;int version;
    char endpoint[512],token[2048],client[256],user[512],password[1024],topic[256],subscribe[256];
} server_t;
static portMUX_TYPE mux=portMUX_INITIALIZER_UNLOCKED;
static wb_chat_view_t view;
static bool active,held,retry,cancel_requested,failed,capturing,stopped;
static bool empty_turn;
static wb_turn_vad_t auto_vad;
static int64_t auto_next;
static int64_t subtitle_at,reply_event_at;
static int64_t fun_at;
static unsigned fun_serial;
static unsigned turn_starts,turn_stops,tts_starts,tts_stops,stt_count;
static unsigned epoch;
static QueueHandle_t incoming,capture;
static StaticQueue_t capture_control;
static uint8_t *capture_storage;
static esp_mqtt_client_handle_t mq;
static esp_websocket_client_handle_t ws;
static server_t *server;
static char mac[18],uuid[37],session[128];
static uint8_t nonce[16],aes_key[16];
static uint32_t tx_seq,rx_seq;
static int udp=-1,rate=24000;
static bool connected,hello,answer,tts_done;
static bool decoder_ready;
static int16_t *encode_pcm,*decoded,*resampled;
static uint8_t *wire;
static size_t pcm_used;
static int64_t listening_since,last_network,stop_at;
/* Used only by the one active protocol's callback; destroyed before reuse. */
static uint8_t *assembly;
static size_t assembly_used,assembly_total;
static int assembly_type;
static xz_assembly_t ws_assembly;
static void status(int state,int error){portENTER_CRITICAL(&mux);view.state=state;view.error=error;portEXIT_CRITICAL(&mux);}
void wb_chat_snapshot(wb_chat_view_t*out){
    int64_t now=esp_timer_get_time();
    portENTER_CRITICAL(&mux);*out=view;
    out->subtitle_age_ms=subtitle_at&&now>subtitle_at?(unsigned)((now-subtitle_at)/1000):0;
    out->fun_age_ms=fun_at&&now>=fun_at?(unsigned)((now-fun_at)/1000):1200;
    out->fun_active=active&&fun_at&&out->fun_age_ms<1200;
    portEXIT_CRITICAL(&mux);
}
static void subtitle(bool assistant,const char *text){
    char safe[512];wb_caption_copy(safe,assistant?sizeof(view.assistant_text):sizeof(view.user_text),text);
    int64_t now=esp_timer_get_time();
    portENTER_CRITICAL(&mux);
    if(active){
        strcpy(assistant?view.assistant_text:view.user_text,safe);
        if(!assistant)view.assistant_text[0]=0;
        view.subtitle_revision++;subtitle_at=now;
        if(!assistant)stt_count++;
    }
    portEXIT_CRITICAL(&mux);
}
bool wb_chat_capturing(void){portENTER_CRITICAL(&mux);bool v=capturing;portEXIT_CRITICAL(&mux);return v;}
unsigned wb_chat_epoch(void){portENTER_CRITICAL(&mux);unsigned v=epoch;portEXIT_CRITICAL(&mux);return v;}
void wb_chat_page(bool on){
    portENTER_CRITICAL(&mux);
    if(active==on){portEXIT_CRITICAL(&mux);return;}
    active=on;held=false;cancel_requested=true;if(on)retry=true;
    view.continuous=false;empty_turn=false;
    view.user_text[0]=view.assistant_text[0]=0;view.subtitle_revision++;subtitle_at=0;
    view.emotion=WB_EMO_NEUTRAL;view.emotion_revision++;fun_at=0;
    if(!on){capturing=false;epoch++;}portEXIT_CRITICAL(&mux);
    if(!on){wb_audio_record(false,true);wb_audio_flush();wb_chat_record_state(false);}
}
void wb_chat_ptt(bool down){
    portENTER_CRITICAL(&mux);
    if(wb_chat_manual_allowed(active,view.continuous)){held=down;if(down)empty_turn=false;}
    portEXIT_CRITICAL(&mux);
}
void wb_chat_wake(void){portENTER_CRITICAL(&mux);if(active){view.continuous=true;held=false;retry=true;empty_turn=false;}portEXIT_CRITICAL(&mux);}
bool wb_chat_continuous(void){portENTER_CRITICAL(&mux);bool on=active&&view.continuous;portEXIT_CRITICAL(&mux);return on;}
void wb_chat_auto_vad(unsigned e,bool speech){
    portENTER_CRITICAL(&mux);
    if(active&&view.continuous&&capturing&&epoch==e&&held){
        int end=wb_turn_vad_step(&auto_vad,speech);
        if(end){held=false;empty_turn=end<0;}
    }
    portEXIT_CRITICAL(&mux);
}
void wb_chat_retry(void){portENTER_CRITICAL(&mux);retry=true;portEXIT_CRITICAL(&mux);}
void wb_chat_cancel(void){portENTER_CRITICAL(&mux);held=false;capturing=false;view.continuous=false;empty_turn=false;epoch++;cancel_requested=true;portEXIT_CRITICAL(&mux);wb_audio_record(false,true);wb_audio_flush();wb_chat_record_state(false);}
void wb_chat_action(unsigned action){
    if(action>2)return;
    portENTER_CRITICAL(&mux);
    if(!active){portEXIT_CRITICAL(&mux);return;}
    if(action==1){
        fun_at=esp_timer_get_time();view.fun_kind=fun_serial++%3;view.emotion_revision++;
        portEXIT_CRITICAL(&mux);return;
    }
    /* The protocol worker sends abort and starts the next turn; never do
     * socket work on the physical input or UI task. Invalidate queued PCM. */
    held=false;capturing=false;empty_turn=false;epoch++;cancel_requested=true;
    view.continuous=action==2;if(action==2)retry=true;
    view.emotion=WB_EMO_NEUTRAL;view.emotion_revision++;
    portEXIT_CRITICAL(&mux);
    wb_audio_record(false,true);wb_audio_flush();wb_chat_record_state(false);
}
void wb_chat_fault(void){portENTER_CRITICAL(&mux);failed=true;held=false;portEXIT_CRITICAL(&mux);}
void wb_chat_stopped(unsigned e){portENTER_CRITICAL(&mux);if(e==epoch)stopped=true;portEXIT_CRITICAL(&mux);}
bool wb_chat_feed(const int16_t*p,size_t n,unsigned e){
    if(!capture||n>320)return false;
    portENTER_CRITICAL(&mux);bool accept=capturing&&e==epoch;portEXIT_CRITICAL(&mux);
    if(!accept)return true;
    capture_t c={.epoch=e,.n=n};memcpy(c.pcm,p,n*2);
    if(xQueueSend(capture,&c,0)!=pdTRUE){wb_chat_fault();return false;}return true;
}
void wb_chat_status(void){
    /* Only numeric state and binding code go to the host, never subtitles. */
    char json[512];
    struct {int state,error;bool continuous,capturing;char code[24];
        unsigned tx,rx,starts,stops,tts_start,tts_stop,stt,subtitle;} v;
    portENTER_CRITICAL(&mux);
    v.state=view.state;v.error=view.error;v.continuous=view.continuous;v.capturing=capturing;
    memcpy(v.code,view.code,sizeof(v.code));v.tx=view.tx_frames;v.rx=view.rx_frames;
    v.starts=turn_starts;v.stops=turn_stops;v.tts_start=tts_starts;v.tts_stop=tts_stops;
    v.stt=stt_count;v.subtitle=view.subtitle_revision;
    portEXIT_CRITICAL(&mux);
    snprintf(json,sizeof(json),"{\"t\":\"xz_state\",\"state\":%d,\"error\":%d,\"code\":\"%s\",\"tx\":%u,\"rx\":%u,\"continuous\":%d,\"capturing\":%d,\"turn_starts\":%u,\"turn_stops\":%u,\"tts_starts\":%u,\"tts_stops\":%u,\"stt_count\":%u,\"subtitle_revision\":%u}",v.state,v.error,v.code,v.tx,v.rx,v.continuous,v.capturing,v.starts,v.stops,v.tts_start,v.tts_stop,v.stt,v.subtitle);
    wb_transport_send(json);
}
static const char *str(const cJSON*r,const char*k){const cJSON*v=cJSON_GetObjectItemCaseSensitive(r,k);return cJSON_IsString(v)?v->valuestring:"";}
static int num(const cJSON*r,const char*k,int fallback){const cJSON*v=cJSON_GetObjectItemCaseSensitive(r,k);return cJSON_IsNumber(v)?v->valueint:fallback;}
static bool copy(char*out,size_t n,const char*value){size_t len=strlen(value);if(len>=n||!xz_header_value(value))return false;memcpy(out,value,len+1);return true;}
#define COPY(obj,field,root,key) copy((obj)->field,sizeof((obj)->field),str(root,key))
static void post(int type,const void*p,size_t n){
    if(n>XZ_MAX_JSON){wb_chat_fault();return;}
    message_t*m=heap_caps_malloc(sizeof(*m)+n+1,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if(!m){wb_chat_fault();return;}m->type=type;m->len=n;if(n)memcpy(m->data,p,n);m->data[n]=0;
    if(xQueueSend(incoming,&m,0)!=pdTRUE){free(m);wb_chat_fault();}
}
static void fragment(int type,const void*data,int n,int off,int total){
    if(n<0||off<0||total<=0||total>XZ_MAX_JSON||n>total-off){wb_chat_fault();return;}
    if(off==0){assembly_used=0;assembly_total=total;assembly_type=type;}
    if(assembly_total!=(size_t)total||assembly_used!=(size_t)off){wb_chat_fault();return;}
    memcpy(assembly+off,data,n);assembly_used+=n;
    if(assembly_used==assembly_total){post(assembly_type,assembly,assembly_total);assembly_used=assembly_total=0;}
}
static void mqtt_event(void*arg,esp_event_base_t base,int32_t id,void*data){
    (void)arg;(void)base;esp_mqtt_event_handle_t e=data;
    if(id==MQTT_EVENT_CONNECTED)post(1,NULL,0);
    else if(id==MQTT_EVENT_DISCONNECTED||id==MQTT_EVENT_ERROR)post(-1,NULL,0);
    else if(id==MQTT_EVENT_DATA)fragment(2,e->data,e->data_len,e->current_data_offset,e->total_data_len);
}
static void ws_event(void*arg,esp_event_base_t base,int32_t id,void*data){
    (void)arg;(void)base;esp_websocket_event_data_t*e=data;
    if(id==WEBSOCKET_EVENT_CONNECTED)post(1,NULL,0);
    else if(id==WEBSOCKET_EVENT_DISCONNECTED||id==WEBSOCKET_EVENT_ERROR)post(-1,NULL,0);
    else if(id==WEBSOCKET_EVENT_DATA&&(e->op_code==1||e->op_code==2||e->op_code==0)) {
        int done=xz_assemble(&ws_assembly,assembly,XZ_MAX_JSON,e->op_code,e->fin,e->data_ptr,e->data_len,e->payload_offset,e->payload_len);
        if(done<0){ws_assembly=(xz_assembly_t){0};wb_chat_fault();}
        else if(done==1)post(ws_assembly.type==2?3:2,assembly,ws_assembly.used);
    }
}
static bool send_text(const char*s){
    if(!connected)return false;
    if(mq)return esp_mqtt_client_publish(mq,server->topic,s,0,0,0)>=0;
    return ws&&esp_websocket_client_send_text(ws,s,strlen(s),pdMS_TO_TICKS(2000))==(int)strlen(s);
}
static bool control(const char*type,const char*state){
    cJSON*r=cJSON_CreateObject();if(!r)return false;
    cJSON_AddStringToObject(r,"session_id",session);cJSON_AddStringToObject(r,"type",type);
    if(state){cJSON_AddStringToObject(r,"state",state);if(!strcmp(state,"start"))cJSON_AddStringToObject(r,"mode",wb_chat_continuous()?"auto":"manual");}
    char*s=cJSON_PrintUnformatted(r);bool ok=s&&send_text(s);cJSON_free(s);cJSON_Delete(r);return ok;
}
static bool xz_crypt(const uint8_t*in,size_t n,const uint8_t*iv,uint8_t*out){
    uint8_t ctr[16],stream[16]={0};size_t off=0;memcpy(ctr,iv,16);
    mbedtls_aes_context a;mbedtls_aes_init(&a);
    bool ok=mbedtls_aes_setkey_enc(&a,aes_key,128)==0&&mbedtls_aes_crypt_ctr(&a,n,&off,ctr,stream,in,out)==0;
    mbedtls_aes_free(&a);return ok;
}
static bool server_hello(const cJSON*r){
    if(strcmp(str(r,"transport"),mq?"udp":"websocket")||!copy(session,sizeof(session),str(r,"session_id"))||!session[0])return false;
    const cJSON*a=cJSON_GetObjectItemCaseSensitive(r,"audio_params");rate=num(a,"sample_rate",24000);
    if(!xz_rate(rate)||num(a,"channels",1)!=1)return false;
    if(mq){
        const cJSON*u=cJSON_GetObjectItemCaseSensitive(r,"udp");int port=num(u,"port",0);
        if(port<1||port>65535||!xz_hex16(str(u,"key"),aes_key)||!xz_hex16(str(u,"nonce"),nonce))return false;
        struct addrinfo hints={.ai_socktype=SOCK_DGRAM,.ai_family=AF_INET},*addr=NULL;char port_s[8];snprintf(port_s,sizeof(port_s),"%d",port);
        if(getaddrinfo(str(u,"server"),port_s,&hints,&addr)||!addr)return false;
        udp=socket(addr->ai_family,SOCK_DGRAM,IPPROTO_UDP);
        bool ok=udp>=0&&connect(udp,addr->ai_addr,addr->ai_addrlen)==0;freeaddrinfo(addr);
        if(!ok){if(udp>=0)close(udp);udp=-1;return false;}fcntl(udp,F_SETFL,O_NONBLOCK);tx_seq=rx_seq=0;
    }
    wb_diag_stage(WB_DIAG_DECODER);
    decoder_ready=wb_codec_open_decoder(rate);
    if(!decoder_ready)return false;
    return true;
}
static bool decode(const uint8_t*p,size_t n){
    if(!answer||!decoder_ready)return true; /* discard late audio after cancel/interrupt */
    wb_diag_stage(WB_DIAG_DECODE);
    size_t samples=0;
    if(!wb_codec_decode(p,n,decoded,5760,&samples))return false;
    if(!samples)return true;
    size_t count=samples*24000/rate;if(count>2880)return false;
    for(size_t i=0;i<count;i++){size_t at=i*(size_t)rate,j=at/24000;int fract=at%24000;size_t next=j+1<samples?j+1:j;
        resampled[i]=(int16_t)(decoded[j]+((int32_t)decoded[next]-decoded[j])*fract/24000);}
    for(size_t i=0;i<count;i+=960){size_t n=count-i;if(n>960)n=960;if(!wb_audio_play_pcm(resampled+i,n))return false;}
    portENTER_CRITICAL(&mux);view.rx_frames++;portEXIT_CRITICAL(&mux);
    last_network=reply_event_at=esp_timer_get_time();return true;
}
static void stop_capture(void);
static void process(message_t*m){
    if(m->type<0){connected=false;wb_chat_fault();return;}
    if(m->type==1){connected=true;return;}
    last_network=esp_timer_get_time();
    if(m->type==3){const uint8_t*p=m->data;size_t n=m->len;if(hello&&xz_ws_payload(server->version,&p,&n)&&!decode(p,n))wb_chat_fault();return;}
    cJSON*r=cJSON_ParseWithLength((char*)m->data,m->len);if(!r)return;
    const char*t=str(r,"type"),*s=str(r,"state");
    if(!strcmp(t,"hello")&&!hello){hello=server_hello(r);if(!hello)wb_chat_fault();}
    else if(!strcmp(t,"tts")&&hello&&(answer||wb_chat_capturing())){
        reply_event_at=esp_timer_get_time();
        if(!strcmp(s,"start")){
            /* Auto-mode server can finish listening before local VAD. Stop RX
             * immediately, and never let a cached held=true abort this reply. */
            stop_capture();stop_at=0;xQueueReset(capture);pcm_used=0;
            answer=true;tts_done=false;
            portENTER_CRITICAL(&mux);epoch++;tts_starts++;portEXIT_CRITICAL(&mux);
            status(XZ_SPEAKING,0);
        }else if(!strcmp(s,"stop")){
            tts_done=true;portENTER_CRITICAL(&mux);tts_stops++;portEXIT_CRITICAL(&mux);
        }else if(!strcmp(s,"sentence_start")&&*str(r,"text"))subtitle(true,str(r,"text"));
    }
    else if(!strcmp(t,"stt")&&hello&&(answer||wb_chat_capturing())&&*str(r,"text"))subtitle(false,str(r,"text"));
    else if(!strcmp(t,"llm")&&hello&&(answer||wb_chat_capturing())){
        const char *emotion=str(r,"emotion");
        if(*emotion){portENTER_CRITICAL(&mux);view.emotion=wb_chat_emotion(emotion);view.emotion_revision++;portEXIT_CRITICAL(&mux);}
        if(*str(r,"text"))subtitle(true,str(r,"text"));
    }
    /* Text remains only in the device's transient display buffer. */
    else if(!strcmp(t,"error")||!strcmp(t,"goodbye"))wb_chat_fault();
    cJSON_Delete(r);
}
static void drain_network(void){message_t*m;for(int i=0;i<16&&xQueueReceive(incoming,&m,0)==pdTRUE;i++){process(m);free(m);}}
static bool current_active(void){portENTER_CRITICAL(&mux);bool on=active;portEXIT_CRITICAL(&mux);return on;}
static bool wait_flag(bool*flag,int ms){
    int64_t end=esp_timer_get_time()+(int64_t)ms*1000;
    while(!*flag&&esp_timer_get_time()<end&&current_active()){
        message_t*m;if(xQueueReceive(incoming,&m,pdMS_TO_TICKS(25))==pdTRUE){process(m);free(m);}
        portENTER_CRITICAL(&mux);bool bad=failed;portEXIT_CRITICAL(&mux);if(bad)return false;
    }return *flag;
}
static bool start_transport(void){
    status(XZ_CONNECTING,0);
    if(server->mqtt){
        wb_diag_stage(WB_DIAG_MQTT_START);
        char uri[544];if(strstr(server->endpoint,"://"))return false;
        snprintf(uri,sizeof(uri),"mqtts://%s",server->endpoint);
        esp_mqtt_client_config_t cfg={.broker.address.uri=uri,.broker.verification.crt_bundle_attach=esp_crt_bundle_attach,
            .credentials.client_id=server->client,.credentials.username=server->user,.credentials.authentication.password=server->password,
            .session.keepalive=60,.network.disable_auto_reconnect=true,.network.timeout_ms=5000,.buffer.size=4096,.task.stack_size=6144};
        mq=esp_mqtt_client_init(&cfg);if(!mq)return false;
        esp_mqtt_client_register_event(mq,ESP_EVENT_ANY_ID,mqtt_event,NULL);
        if(esp_mqtt_client_start(mq)!=ESP_OK||!wait_flag(&connected,10000))return false;
        if(server->subscribe[0])esp_mqtt_client_subscribe(mq,server->subscribe,0);
    }else{
        wb_diag_stage(WB_DIAG_WS_START);
        char*headers=heap_caps_malloc(2500,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);if(!headers)return false;
        snprintf(headers,2500,"Protocol-Version: %d\r\nDevice-Id: %s\r\nClient-Id: %s\r\n%s%s%s%s",server->version,mac,uuid,
            server->token[0]?"Authorization: ":"",server->token[0]&&!strchr(server->token,' ')?"Bearer ":"",server->token,server->token[0]?"\r\n":"");
        esp_websocket_client_config_t cfg={.uri=server->endpoint,.headers=headers,.crt_bundle_attach=esp_crt_bundle_attach,
            .disable_auto_reconnect=true,.network_timeout_ms=5000,.buffer_size=4096,.task_stack=6144};
        ws=esp_websocket_client_init(&cfg);free(headers);if(!ws)return false;
        esp_websocket_register_events(ws,WEBSOCKET_EVENT_ANY,ws_event,NULL);
        if(esp_websocket_client_start(ws)!=ESP_OK||!wait_flag(&connected,10000))return false;
    }
    char msg[300];snprintf(msg,sizeof(msg),"{\"type\":\"hello\",\"version\":%d,\"transport\":\"%s\",\"features\":{\"mcp\":false,\"aec\":false},\"audio_params\":{\"format\":\"opus\",\"sample_rate\":16000,\"channels\":1,\"frame_duration\":60}}",mq?3:server->version,mq?"udp":"websocket");
    wb_diag_stage(WB_DIAG_HELLO);
    if(!send_text(msg)||!wait_flag(&hello,10000))return false;
    wb_diag_stage(WB_DIAG_READY);status(XZ_READY,0);return true;
}
static void stop_capture(void){
    portENTER_CRITICAL(&mux);bool was=capturing;capturing=false;held=false;portEXIT_CRITICAL(&mux);
    if(was)wb_audio_record(false,true);
    wb_chat_record_state(false);
}
static void close_session(void){
    wb_diag_stage(WB_DIAG_CHAT_CLEANUP);
    stop_capture();answer=false;tts_done=false;stop_at=0;wb_audio_flush();
    if(connected&&hello)control("goodbye",NULL);
    if(ws){esp_websocket_client_stop(ws);esp_websocket_client_destroy(ws);ws=NULL;}
    if(mq){esp_mqtt_client_stop(mq);esp_mqtt_client_destroy(mq);mq=NULL;}
    if(udp>=0){close(udp);udp=-1;}
    connected=hello=false;session[0]=0;memset(aes_key,0,sizeof(aes_key));
    wb_codec_close();decoder_ready=false;
    message_t*m;while(xQueueReceive(incoming,&m,0)==pdTRUE)free(m);xQueueReset(capture);pcm_used=0;
    assembly_used=assembly_total=0;
    ws_assembly=(xz_assembly_t){0};
}
/* HTTPS, certificate checked, response capped, redirects disabled. */
static int http(const char*url,const char*body,char*response,size_t cap){
    wb_diag_stage(WB_DIAG_HTTPS_INIT);
    esp_http_client_config_t cfg={.url=url,.crt_bundle_attach=esp_crt_bundle_attach,.timeout_ms=5000,.disable_auto_redirect=true,.buffer_size=2048};
    esp_http_client_handle_t c=esp_http_client_init(&cfg);if(!c)return -1;
    esp_http_client_set_method(c,HTTP_METHOD_POST);esp_http_client_set_header(c,"Activation-Version","1");
    esp_http_client_set_header(c,"Device-Id",mac);esp_http_client_set_header(c,"Client-Id",uuid);
    esp_http_client_set_header(c,"User-Agent","ok-board/21.0.0");esp_http_client_set_header(c,"Accept-Language","zh-CN");
    esp_http_client_set_header(c,"Content-Type","application/json");int code=-1;size_t used=0;
    int len=strlen(body);
    wb_diag_stage(WB_DIAG_HTTPS_OPEN);
    if(esp_http_client_open(c,len)==ESP_OK){
        wb_diag_stage(WB_DIAG_HTTPS_WRITE);
        if(esp_http_client_write(c,body,len)!=len)goto cleanup;
        wb_diag_stage(WB_DIAG_HTTPS_HEADERS);
        if(esp_http_client_fetch_headers(c)>=0){code=esp_http_client_get_status_code(c);
            wb_diag_stage(WB_DIAG_HTTPS_READ);
            while(used<cap-1){int n=esp_http_client_read(c,response+used,cap-1-used);if(n<0){code=-1;break;}if(n==0)break;used+=n;}
            if(used==cap-1||!esp_http_client_is_complete_data_received(c))code=-1;
        }
    }
cleanup:
    wb_diag_stage(WB_DIAG_HTTPS_CLOSE);
    response[used]=0;esp_http_client_close(c);esp_http_client_cleanup(c);return code;
}
static bool identity(void){
    uint8_t bytes[6];if(esp_read_mac(bytes,ESP_MAC_WIFI_STA)!=ESP_OK)return false;
    snprintf(mac,sizeof(mac),"%02x:%02x:%02x:%02x:%02x:%02x",bytes[0],bytes[1],bytes[2],bytes[3],bytes[4],bytes[5]);
    nvs_handle_t n;if(nvs_open("xiaozhi",NVS_READWRITE,&n)!=ESP_OK)return false;size_t len=sizeof(uuid);
    if(nvs_get_str(n,"uuid",uuid,&len)==ESP_OK&&strlen(uuid)==36){nvs_close(n);return true;}
    uint8_t b[16];esp_fill_random(b,16);b[6]=(b[6]&15)|64;b[8]=(b[8]&63)|128;
    snprintf(uuid,sizeof(uuid),"%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",b[0],b[1],b[2],b[3],b[4],b[5],b[6],b[7],b[8],b[9],b[10],b[11],b[12],b[13],b[14],b[15]);
    bool ok=nvs_set_str(n,"uuid",uuid)==ESP_OK&&nvs_commit(n)==ESP_OK;nvs_close(n);return ok;
}
/* 1 credentials, 0 waiting for binding, -1 failure. No OTA from reference board. */
static int provision(void){
    char body[700];snprintf(body,sizeof(body),"{\"version\":2,\"language\":\"zh-CN\",\"flash_size\":16777216,\"mac_address\":\"%s\",\"uuid\":\"%s\",\"chip_model_name\":\"esp32s3\",\"application\":{\"name\":\"ok_board\",\"version\":\"21.0.0\",\"idf_version\":\"%s\"},\"board\":{\"type\":\"ok-board\",\"name\":\"OK board\",\"mac\":\"%s\"}}",mac,uuid,esp_app_get_description()->idf_ver,mac);
    char*response=heap_caps_malloc(XZ_MAX_JSON+1,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);if(!response)return -1;
    portENTER_CRITICAL(&mux);bool has_code=view.code[0]!=0;portEXIT_CRITICAL(&mux);
    /* Standard activation-v1 polling: no eFuse writes and no manufactured SN. */
    if(has_code)http(XZ_OTA "activate","{}",response,XZ_MAX_JSON+1);
    int code=http(XZ_OTA,body,response,XZ_MAX_JSON+1);
    wb_diag_stage(WB_DIAG_OTA_PARSE);
    cJSON*r=code==200?cJSON_Parse(response):NULL;free(response);if(!r)return -1;
    const cJSON*a=cJSON_GetObjectItemCaseSensitive(r,"activation");const char*ac=str(a,"code");
    if(*ac||*str(a,"challenge")){
        char safe[24]={0};size_t n=strlen(ac);if(n<sizeof(safe))for(size_t i=0;i<n;i++){if(ac[i]<'0'||ac[i]>'9'){n=0;break;}safe[i]=ac[i];}
        portENTER_CRITICAL(&mux);snprintf(view.code,sizeof(view.code),"%s",n?safe:"");portEXIT_CRITICAL(&mux);
        cJSON_Delete(r);wb_diag_stage(WB_DIAG_ACTIVATION);status(XZ_ACTIVATE,0);return 0;
    }
    portENTER_CRITICAL(&mux);view.code[0]=0;portEXIT_CRITICAL(&mux);
    memset(server,0,sizeof(*server));const cJSON*m=cJSON_GetObjectItemCaseSensitive(r,"mqtt"),*w=cJSON_GetObjectItemCaseSensitive(r,"websocket");
    bool ok=false;
    if(*str(m,"endpoint")){
        server->mqtt=true;ok=COPY(server,endpoint,m,"endpoint")&&COPY(server,client,m,"client_id")&&COPY(server,user,m,"username")&&COPY(server,password,m,"password")&&COPY(server,topic,m,"publish_topic")&&COPY(server,subscribe,m,"subscribe_topic")&&server->client[0]&&server->topic[0];
    }else if(!strncmp(str(w,"url"),"wss://",6)){
        server->version=num(w,"version",1);if(!server->version)server->version=1;
        ok=server->version>=1&&server->version<=3&&COPY(server,endpoint,w,"url")&&COPY(server,token,w,"token");
    }
    cJSON_Delete(r);return ok?1:-1;
}
static bool send_audio(void){
    wb_diag_stage(WB_DIAG_ENCODE);
    size_t encoded=0;
    if(!wb_codec_encode(encode_pcm,XZ_PCM,wire+16,1500,&encoded))return false;
    unsigned n=encoded;bool ok=false;
    if(mq){
        memcpy(wire,nonce,16);xz_put16(wire+2,n);xz_put32(wire+8,0);xz_put32(wire+12,++tx_seq);
        if(xz_crypt(wire+16,n,wire,wire+16))ok=send(udp,wire,n+16,0)==(int)n+16;
    }else if(server->version==2){
        memset(wire,0,16);xz_put16(wire,2);xz_put32(wire+12,n);ok=esp_websocket_client_send_bin(ws,(char*)wire,n+16,pdMS_TO_TICKS(2000))==(int)n+16;
    }else if(server->version==3){
        memset(wire+12,0,4);xz_put16(wire+14,n);ok=esp_websocket_client_send_bin(ws,(char*)wire+12,n+4,pdMS_TO_TICKS(2000))==(int)n+4;
    }else ok=esp_websocket_client_send_bin(ws,(char*)wire+16,n,pdMS_TO_TICKS(2000))==(int)n;
    if(ok){portENTER_CRITICAL(&mux);view.tx_frames++;portEXIT_CRITICAL(&mux);}return ok;
}
static bool begin_capture(void){
    wb_diag_stage(WB_DIAG_ENCODER);
    wb_audio_flush();answer=false;tts_done=false;
    if(!wb_codec_open_encoder()||!control("listen","start"))return false;
    xQueueReset(capture);pcm_used=0;stop_at=0;
    portENTER_CRITICAL(&mux);bool wanted=active&&held&&!cancel_requested;
    if(wanted){epoch++;capturing=true;stopped=false;auto_vad=(wb_turn_vad_t){0};empty_turn=false;turn_starts++;}portEXIT_CRITICAL(&mux);
    if(!wanted){control("abort",NULL);status(XZ_READY,0);return true;}
    wb_diag_stage(WB_DIAG_CAPTURE);
    listening_since=esp_timer_get_time();wb_chat_record_state(true);wb_audio_record(true,true);status(XZ_LISTENING,0);return true;
}
static void worker(void*arg){
    (void)arg;
    if(!identity()){status(XZ_ERROR,1);vTaskDelete(NULL);return;}
    int64_t next_attempt=0;bool was=false;
    while(1){
        int64_t now=esp_timer_get_time();bool on,down,again,stop,bad;
        portENTER_CRITICAL(&mux);on=active;down=held;again=retry;retry=false;stop=cancel_requested;cancel_requested=false;bad=failed;failed=false;portEXIT_CRITICAL(&mux);
        if(!on){if(was)close_session();was=false;wb_diag_stage(WB_DIAG_IDLE);status(XZ_OFF,0);vTaskDelay(pdMS_TO_TICKS(30));continue;}
        if(!was)wb_diag_stage(WB_DIAG_CHAT_ENTER);
        was=true;
        if(stop&&hello){control("abort",NULL);stop_capture();wb_audio_flush();xQueueReset(capture);answer=false;tts_done=false;stop_at=0;pcm_used=0;auto_next=now+200000;status(XZ_READY,0);}
        if(bad){close_session();status(XZ_ERROR,5);next_attempt=now+10000000;}
        if(again){next_attempt=0;if(!hello)close_session();}
        if(!hello)wb_diag_stage(WB_DIAG_CHAT_WIFI);
        wb_wifi_state_t wifi;wb_wifi_snapshot(&wifi);
        if(!wifi.online){if(hello||connected)close_session();status(XZ_WIFI,0);next_attempt=0;vTaskDelay(pdMS_TO_TICKS(50));continue;}
        if(!hello&&now>=next_attempt){
            status(XZ_CONNECTING,0);
            /* TLS requires clock sync; the existing SNTP service does it. */
            if(time(NULL)<1704067200){status(XZ_ERROR,2);next_attempt=now+3000000;}
            else{
                int p=provision();
                if(p==0){next_attempt=esp_timer_get_time()+5000000;}
                else if(p<0){status(XZ_ERROR,3);next_attempt=esp_timer_get_time()+10000000;}
                else if(!current_active()||!start_transport()){close_session();status(XZ_ERROR,4);next_attempt=esp_timer_get_time()+10000000;}
                /* Do not start recording from a stale press during handshake. */
                portENTER_CRITICAL(&mux);held=false;portEXIT_CRITICAL(&mux);down=false;
            }
        }
        if(hello){
            drain_network();
            /* Only a real local wake event enables hands-free turns. Page entry
             * alone never records. Quiet turns abort instead of requesting an
             * empty answer. A reply is fully drained before listening resumes. */
            portENTER_CRITICAL(&mux);bool quiet=empty_turn;empty_turn=false;bool automatic=active&&view.continuous;portEXIT_CRITICAL(&mux);
            if(quiet&&automatic){
                control("abort",NULL);stop_capture();
                /* A producer may have passed its acceptance check just before
                 * stop_capture. Invalidate that queued PCM before a new turn. */
                portENTER_CRITICAL(&mux);epoch++;portEXIT_CRITICAL(&mux);
                xQueueReset(capture);pcm_used=0;stop_at=0;answer=false;
                auto_next=now+300000;status(XZ_READY,0);down=false;
            }
            portENTER_CRITICAL(&mux);on=active;down=held;automatic=active&&view.continuous;portEXIT_CRITICAL(&mux);
            if(wb_chat_start_due(on,automatic,down,wb_chat_capturing(),stop_at!=0,answer,wb_audio_play_idle(),now,auto_next)){
                portENTER_CRITICAL(&mux);if(active&&view.continuous)held=true;down=held;portEXIT_CRITICAL(&mux);
                if(down&&!begin_capture())wb_chat_fault();
            }
            if(wb_chat_capturing()&&(!down||now-listening_since>60000000)&&!stop_at){wb_audio_record(false,true);stop_at=now;}
            capture_t c;for(int batch=0;batch<16&&xQueueReceive(capture,&c,0)==pdTRUE;batch++){
                if(c.epoch!=wb_chat_epoch())continue;
                size_t at=0;while(at<c.n){size_t n=XZ_PCM-pcm_used;if(n>c.n-at)n=c.n-at;memcpy(encode_pcm+pcm_used,c.pcm+at,n*2);pcm_used+=n;at+=n;
                    if(pcm_used==XZ_PCM){if(!send_audio())wb_chat_fault();pcm_used=0;}}
            }
            if(stop_at){portENTER_CRITICAL(&mux);bool ended=stopped;portEXIT_CRITICAL(&mux);
                if(ended||now-stop_at>250000){if(pcm_used){memset(encode_pcm+pcm_used,0,(XZ_PCM-pcm_used)*2);if(!send_audio())wb_chat_fault();pcm_used=0;}
                    stop_capture();stop_at=0;answer=true;tts_done=false;
                    portENTER_CRITICAL(&mux);turn_stops++;portEXIT_CRITICAL(&mux);
                    if(!control("listen","stop"))wb_chat_fault();
                    status(XZ_THINKING,0);last_network=now;}}
            if(udp>=0){int n;for(int i=0;i<8&&(n=recv(udp,wire,1517,0))>0;i++){
                if(xz_udp_packet(wire,n,rx_seq)&&xz_crypt(wire+16,n-16,wire,wire+16)){rx_seq=xz_be32(wire+12);if(!decode(wire+16,n-16))wb_chat_fault();}}}
            if(tts_done&&now-reply_event_at>250000&&wb_audio_play_idle()){answer=false;tts_done=false;auto_next=now+750000;status(XZ_READY,0);}
            if(answer&&now-last_network>45000000){control("abort",NULL);answer=false;wb_audio_flush();status(XZ_ERROR,6);}
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
void wb_chat_init(void){
    wb_diag_init();
    incoming=xQueueCreate(32,sizeof(message_t*));
    capture_storage=heap_caps_malloc(16*sizeof(capture_t),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if(capture_storage)capture=xQueueCreateStatic(16,sizeof(capture_t),capture_storage,&capture_control);
    server=heap_caps_calloc(1,sizeof(*server),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    assembly=heap_caps_malloc(XZ_MAX_JSON,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    encode_pcm=heap_caps_malloc(XZ_PCM*2,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    decoded=heap_caps_malloc(11520,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);resampled=heap_caps_malloc(5760,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    wire=heap_caps_malloc(1517,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if(!incoming||!capture||!server||!assembly||!encode_pcm||!decoded||!resampled||!wire||!wb_codec_init()||xTaskCreate(worker,"xiaozhi",12288,NULL,4,NULL)!=pdPASS)status(XZ_ERROR,1);
}
