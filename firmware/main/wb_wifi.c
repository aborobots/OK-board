#include "wb_wifi.h"
#include "wb_wifi_form.h"
#include "cJSON.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "nvs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GOT_IP BIT0
#define LOST_IP BIT1
#define SETUP_TIMEOUT_US (10LL*60*1000000)
typedef struct { int type; unsigned id; char ssid[33],pass[65]; } request_t;
static QueueHandle_t commands;
static SemaphoreHandle_t mutex;
static EventGroupHandle_t events;
static httpd_handle_t server;
static esp_netif_t *ap_netif;
static wb_wifi_state_t state;
static char token[33];
static bool initialized;
static bool join_reserved;
extern bool wb_transport_send(const char *json);
static void result(unsigned id,bool ok,bool reboot) {
    char json[100];snprintf(json,sizeof(json),"{\"t\":\"wifi_result\",\"id\":%u,\"ok\":%d,\"reboot\":%d}",id,ok,reboot);
    wb_transport_send(json);
}
static void status(int value) { xSemaphoreTake(mutex,portMAX_DELAY);state.status=value;xSemaphoreGive(mutex); }
void wb_wifi_snapshot(wb_wifi_state_t *out) {
    if(!mutex) {memset(out,0,sizeof(*out));return;}
    xSemaphoreTake(mutex,portMAX_DELAY);*out=state;xSemaphoreGive(mutex);
}
static void event(void *arg,esp_event_base_t base,int32_t id,void *data) {
    (void)arg;(void)data;
    if(base==IP_EVENT && id==IP_EVENT_STA_GOT_IP) xEventGroupSetBits(events,GOT_IP);
    if(base==WIFI_EVENT && id==WIFI_EVENT_STA_DISCONNECTED) xEventGroupSetBits(events,LOST_IP);
}
/* HTTP is reachable only through the explicitly opened setup AP, not the LAN. */
static bool ap_request(httpd_req_t *req) {
    struct sockaddr_in local={0};socklen_t len=sizeof(local);esp_netif_ip_info_t ip;
    if(getsockname(httpd_req_to_sockfd(req),(struct sockaddr *)&local,&len)==0 &&
       esp_netif_get_ip_info(ap_netif,&ip)==ESP_OK && local.sin_addr.s_addr==ip.ip.addr) return true;
    httpd_resp_set_status(req,"403 Forbidden");httpd_resp_sendstr(req,"Connect to the OK board setup hotspot.");return false;
}
static esp_err_t page(httpd_req_t *req) {
    if(!ap_request(req)) return ESP_OK;
    httpd_resp_set_type(req,"text/html; charset=utf-8");
    httpd_resp_set_hdr(req,"Cache-Control","no-store");
    httpd_resp_set_hdr(req,"X-Content-Type-Options","nosniff");
    httpd_resp_sendstr_chunk(req,
      "<!doctype html><html lang=zh-CN><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
      "<title>OK board · Wi-Fi</title><style>body{background:#101516;color:#e5f0ee;font:16px system-ui;max-width:460px;margin:32px auto;padding:22px}"
      "button,input{box-sizing:border-box;width:100%;padding:13px;margin:7px 0;border:1px solid #405451;border-radius:10px;font:inherit}"
      "button{background:#c7f46b;color:#182020}input{background:#202d2b;color:white}.ap{background:#283a36;color:#e5f0ee;text-align:left}small{color:#a8bcb8}</style>"
      "<h1>OK board</h1><h2>Wi-Fi 配网</h2><ol><li>保持连接设备热点；提示无互联网时选择保留连接。</li>"
      "<li>点击下方可用的 2.4GHz Wi-Fi，名称会自动填入。</li><li>输入密码并保存，等待显示连接成功。</li>"
      "<li>返回设备菜单，手机或电脑切回原网络。以后开机自动重连。</li></ol>"
      "<div id=list>正在扫描…</div><button type=button id=scan>重新扫描</button>"
      "<form id=form><input id=ssid name=ssid placeholder='Wi-Fi 名称' required><input name=pass type=password autocomplete=off placeholder='Wi-Fi 密码'>"
      "<input type=hidden name=token value='");
    httpd_resp_sendstr_chunk(req,token);
    httpd_resp_sendstr_chunk(req,
      "'><button id=save>保存并连接</button></form><p id=status></p><small>仅支持 2.4GHz；热点 10 分钟后关闭，或在设备上返回退出。</small>"
      "<script>let busy=false;const list=document.querySelector('#list'),st=document.querySelector('#status');"
      "async function scan(){list.textContent='正在扫描…';try{const r=await fetch('/scan');if(!r.ok)throw 0;const a=await r.json();list.textContent=a.length?'':'没有找到网络，可手动填写';"
      "a.forEach(x=>{const b=document.createElement('button');b.type='button';b.className='ap';b.textContent=x.ssid+'  '+x.rssi+' dBm';b.onclick=()=>document.querySelector('#ssid').value=x.ssid;list.appendChild(b)})}catch(e){list.textContent='暂时无法扫描，请等连接结束后重试'}}"
      "document.querySelector('#scan').onclick=scan;document.querySelector('#form').onsubmit=async e=>{e.preventDefault();if(busy)return;busy=true;document.querySelector('#save').disabled=true;"
      "try{const r=await fetch('/save',{method:'POST',body:new URLSearchParams(new FormData(e.target))});st.textContent=await r.text()}catch(e){st.textContent='请求未送达，请保持连接设备热点再重试'}finally{busy=false;document.querySelector('#save').disabled=false}};"
      "setInterval(async()=>{if(busy)return;try{const r=await fetch('/status');const x=await r.json();if(x.state===4)st.textContent='连接成功，已保存。请返回设备菜单并切回原网络。';"
      "else if(x.state===3)st.textContent='正在连接，请稍候…';else if(x.state===5)st.textContent='连接或保存失败。请检查密码、2.4GHz 网络后重试；旧配置未覆盖。'}catch(e){}},1800);scan()</script></html>");
    return httpd_resp_sendstr_chunk(req,NULL);
}
static esp_err_t scan(httpd_req_t *req) {
    if(!ap_request(req)) return ESP_OK;
    wb_wifi_state_t s;wb_wifi_snapshot(&s);
    if(s.status==WB_WIFI_CONNECTING) return httpd_resp_send_err(req,HTTPD_500_INTERNAL_SERVER_ERROR,"Connecting, retry later");
    wifi_scan_config_t config={.scan_type=WIFI_SCAN_TYPE_ACTIVE,.show_hidden=false};
    if(esp_wifi_scan_start(&config,true)!=ESP_OK) return httpd_resp_send_err(req,HTTPD_500_INTERNAL_SERVER_ERROR,"Scan busy");
    uint16_t count=32;wifi_ap_record_t *records=calloc(count,sizeof(*records));
    if(!records) {esp_wifi_clear_ap_list();return httpd_resp_send_err(req,HTTPD_500_INTERNAL_SERVER_ERROR,"No memory");}
    esp_err_t e=esp_wifi_scan_get_ap_records(&count,records);cJSON *array=cJSON_CreateArray();
    if(e==ESP_OK && array) for(unsigned i=0;i<count;i++) {
        if(!records[i].ssid[0] || records[i].primary>14) continue;
        bool duplicate=false;for(unsigned j=0;j<i;j++) if(!strcmp((char *)records[i].ssid,(char *)records[j].ssid)) duplicate=true;
        if(duplicate) continue;
        cJSON *o=cJSON_CreateObject();if(!o) continue;
        cJSON_AddStringToObject(o,"ssid",(char *)records[i].ssid);cJSON_AddNumberToObject(o,"rssi",records[i].rssi);cJSON_AddItemToArray(array,o);
    }
    free(records);char *json=array?cJSON_PrintUnformatted(array):NULL;cJSON_Delete(array);
    if(e!=ESP_OK || !json) {free(json);return httpd_resp_send_err(req,HTTPD_500_INTERNAL_SERVER_ERROR,"Scan failed");}
    httpd_resp_set_type(req,"application/json; charset=utf-8");httpd_resp_set_hdr(req,"Cache-Control","no-store");
    e=httpd_resp_sendstr(req,json);free(json);return e;
}
static esp_err_t save(httpd_req_t *req) {
    if(!ap_request(req)) return ESP_OK;
    char body[512],received_token[33];int total=0;
    if(req->content_len<=0 || req->content_len>=sizeof(body)) return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"Invalid form");
    while(total<req->content_len) {
        int n=httpd_req_recv(req,body+total,req->content_len-total);
        if(n<=0) return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"Incomplete form");
        total+=n;
    }
    body[total]=0;request_t command={.type=2};
    if(!wb_form_field(body,"token",received_token,sizeof(received_token)) || strcmp(token,received_token) ||
       !wb_form_field(body,"ssid",command.ssid,sizeof(command.ssid)) || !wb_form_field(body,"pass",command.pass,sizeof(command.pass)) ||
       !wb_wifi_credentials_valid(command.ssid,command.pass)) return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"Invalid SSID/password or expired session");
    wb_wifi_state_t s;wb_wifi_snapshot(&s);
    xSemaphoreTake(mutex,portMAX_DELAY);
    bool busy=join_reserved || state.reboot_pending;
    if(!busy) join_reserved=true;
    xSemaphoreGive(mutex);
    if(busy || xQueueSend(commands,&command,0)!=pdTRUE) {
        if(!busy){xSemaphoreTake(mutex,portMAX_DELAY);join_reserved=false;xSemaphoreGive(mutex);}
        return httpd_resp_send_err(req,HTTPD_500_INTERNAL_SERVER_ERROR,"Busy, retry later");
    }
    httpd_resp_set_type(req,"text/plain; charset=utf-8");return httpd_resp_sendstr(req,"正在连接，成功后才保存；请等待下方状态。");
}
static esp_err_t query(httpd_req_t *req) {
    if(!ap_request(req)) return ESP_OK;
    wb_wifi_state_t s;wb_wifi_snapshot(&s);char body[48];snprintf(body,sizeof(body),"{\"state\":%d}",s.status);
    httpd_resp_set_type(req,"application/json");httpd_resp_set_hdr(req,"Cache-Control","no-store");return httpd_resp_sendstr(req,body);
}
static esp_err_t start_server(void) {
    httpd_config_t c=HTTPD_DEFAULT_CONFIG();c.stack_size=6144;c.recv_wait_timeout=5;
    esp_err_t e=httpd_start(&server,&c);if(e!=ESP_OK) return e;
    const httpd_uri_t handlers[]={
        {.uri="/",.method=HTTP_GET,.handler=page},{.uri="/scan",.method=HTTP_GET,.handler=scan},
        {.uri="/save",.method=HTTP_POST,.handler=save},{.uri="/status",.method=HTTP_GET,.handler=query}};
    for(unsigned i=0;i<4 && e==ESP_OK;i++) e=httpd_register_uri_handler(server,&handlers[i]);
    if(e!=ESP_OK) {httpd_stop(server);server=NULL;}return e;
}
static esp_err_t connect_station(const char *ssid,const char *pass) {
    wifi_config_t c={0};memcpy(c.sta.ssid,ssid,strlen(ssid));memcpy(c.sta.password,pass,strlen(pass));
    esp_wifi_disconnect();xEventGroupClearBits(events,GOT_IP|LOST_IP);
    esp_err_t e=esp_wifi_set_config(WIFI_IF_STA,&c);return e==ESP_OK?esp_wifi_connect():e;
}
static bool persist(const request_t *c) {
    nvs_handle_t n;esp_err_t e=nvs_open("clock_wifi",NVS_READWRITE,&n);if(e!=ESP_OK) return false;
    e=nvs_set_str(n,"ssid",c->ssid);if(e==ESP_OK) e=nvs_set_str(n,"pass",c->pass);if(e==ESP_OK) e=nvs_commit(n);nvs_close(n);return e==ESP_OK;
}
static void worker(void *arg) {
    (void)arg;
    request_t saved={0},candidate={0};nvs_handle_t n;
    if(nvs_open("clock_wifi",NVS_READONLY,&n)==ESP_OK) {
        size_t a=sizeof(saved.ssid),b=sizeof(saved.pass);
        if(nvs_get_str(n,"ssid",saved.ssid,&a)!=ESP_OK) saved.ssid[0]=0;
        if(nvs_get_str(n,"pass",saved.pass,&b)!=ESP_OK) saved.pass[0]=0;
        nvs_close(n);
    }
    bool started=false,active=false,pending=false;int64_t opened=0,attempt=0,retry_at=0,reboot_at=0;
    if(saved.ssid[0] && esp_wifi_set_mode(WIFI_MODE_STA)==ESP_OK && esp_wifi_start()==ESP_OK) {
        started=true;connect_station(saved.ssid,saved.pass);retry_at=esp_timer_get_time()+15000000;
    }
    while(1) {
        request_t command={0};bool received=xQueueReceive(commands,&command,pdMS_TO_TICKS(100))==pdTRUE;
        int64_t now=esp_timer_get_time();
        if(received && command.type==1 && !active) {
            status(WB_WIFI_STARTING);
            uint8_t mac[6]={0};esp_read_mac(mac,ESP_MAC_WIFI_SOFTAP);wifi_config_t ap={0};char password[17];
            snprintf((char *)ap.ap.ssid,sizeof(ap.ap.ssid),"OK board-%02X%02X",mac[4],mac[5]);
            snprintf(password,sizeof(password),"%08lX",(unsigned long)esp_random());
            snprintf((char *)ap.ap.password,sizeof(ap.ap.password),"%s",password);
            snprintf(token,sizeof(token),"%08lX%08lX%08lX%08lX",(unsigned long)esp_random(),(unsigned long)esp_random(),(unsigned long)esp_random(),(unsigned long)esp_random());
            ap.ap.ssid_len=strlen((char *)ap.ap.ssid);ap.ap.channel=1;ap.ap.max_connection=2;ap.ap.authmode=WIFI_AUTH_WPA2_PSK;
            esp_err_t e=esp_wifi_set_mode(WIFI_MODE_APSTA);
            if(e==ESP_OK) e=esp_wifi_set_config(WIFI_IF_AP,&ap);
            if(e==ESP_OK && !started) {e=esp_wifi_start();if(e==ESP_OK) started=true;}
            if(e==ESP_OK) e=start_server();
            if(e==ESP_OK) {
                active=true;opened=now;
                xSemaphoreTake(mutex,portMAX_DELAY);state.active=true;state.status=WB_WIFI_AP;
                snprintf(state.ssid,sizeof(state.ssid),"%s",ap.ap.ssid);snprintf(state.password,sizeof(state.password),"%s",password);xSemaphoreGive(mutex);
            } else {esp_wifi_set_mode(WIFI_MODE_STA);status(WB_WIFI_FAILED);}
        }
        if(received && (command.type==2 || command.type==3) && !pending) {
            candidate=command;pending=true;attempt=now;status(WB_WIFI_CONNECTING);
            xSemaphoreTake(mutex,portMAX_DELAY);state.online=false;state.request_id=command.id;xSemaphoreGive(mutex);
            if(!started && esp_wifi_set_mode(WIFI_MODE_STA)==ESP_OK && esp_wifi_start()==ESP_OK) started=true;
            if(connect_station(candidate.ssid,candidate.pass)!=ESP_OK) attempt=now-20000000;
        }
        EventBits_t bits=xEventGroupClearBits(events,GOT_IP|LOST_IP);
        if(bits&LOST_IP) {
            xSemaphoreTake(mutex,portMAX_DELAY);state.online=false;xSemaphoreGive(mutex);retry_at=now+5000000;
        }
        if(bits&GOT_IP) {
            bool committed=true;
            if(pending) {
                wifi_ap_record_t joined={0};
                if(esp_wifi_sta_get_ap_info(&joined)==ESP_OK && !strcmp((char *)joined.ssid,candidate.ssid)) {
                    committed=persist(&candidate);if(committed) saved=candidate;pending=false;
                    xSemaphoreTake(mutex,portMAX_DELAY);join_reserved=false;state.reboot_pending=committed && candidate.type==3;xSemaphoreGive(mutex);
                    if(candidate.type==3) {result(candidate.id,committed,committed);if(committed) reboot_at=now+3000000;}
                } else committed=false;
            }
            xSemaphoreTake(mutex,portMAX_DELAY);state.online=true;
            state.status=committed?WB_WIFI_CONNECTED:WB_WIFI_FAILED;xSemaphoreGive(mutex);
        }
        if(pending && now-attempt>20000000) {
            pending=false;esp_wifi_disconnect();status(WB_WIFI_FAILED);retry_at=now+5000000;
            xSemaphoreTake(mutex,portMAX_DELAY);join_reserved=false;xSemaphoreGive(mutex);
            if(candidate.type==3) result(candidate.id,false,false);
        }
        /* No background reconnect during setup: it would interrupt Wi-Fi scans. */
        wb_wifi_state_t s;wb_wifi_snapshot(&s);
        if(!active && !pending && started && saved.ssid[0] && !s.online && now>=retry_at) {
            connect_station(saved.ssid,saved.pass);retry_at=now+15000000;
        }
        if(active && ((received && command.type==0) || now-opened>=SETUP_TIMEOUT_US)) {
            if(server) {httpd_stop(server);server=NULL;}
            esp_wifi_scan_stop();esp_wifi_set_mode(WIFI_MODE_STA);active=false;
            xSemaphoreTake(mutex,portMAX_DELAY);state.active=false;state.password[0]=0;
            state.status=now-opened>=SETUP_TIMEOUT_US?WB_WIFI_EXPIRED:state.online?WB_WIFI_CONNECTED:WB_WIFI_OFF;xSemaphoreGive(mutex);
        }
        if(reboot_at && now>=reboot_at) esp_restart();
    }
}
void wb_wifi_setup(bool open) {
    if(!commands) return;
    request_t r={.type=open?1:0};
    if(xQueueSend(commands,&r,0)!=pdTRUE) status(WB_WIFI_FAILED);
}
bool wb_wifi_join(const char *ssid,const char *pass,unsigned request_id) {
    if(!commands || !request_id || !wb_wifi_credentials_valid(ssid,pass)) return false;
    xSemaphoreTake(mutex,portMAX_DELAY);
    bool busy=join_reserved || state.reboot_pending;
    if(!busy) join_reserved=true;
    xSemaphoreGive(mutex);
    if(busy) return false;
    request_t r={.type=3,.id=request_id};
    snprintf(r.ssid,sizeof(r.ssid),"%s",ssid);snprintf(r.pass,sizeof(r.pass),"%s",pass);
    if(xQueueSend(commands,&r,0)==pdTRUE) return true;
    xSemaphoreTake(mutex,portMAX_DELAY);join_reserved=false;xSemaphoreGive(mutex);return false;
}
void wb_wifi_init(void) {
    if(initialized) return;
    mutex=xSemaphoreCreateMutex();commands=xQueueCreate(6,sizeof(request_t));events=xEventGroupCreate();
    assert(mutex && commands && events);
    ESP_ERROR_CHECK(esp_netif_init());ESP_ERROR_CHECK(esp_event_loop_create_default());
    ap_netif=esp_netif_create_default_wifi_ap();esp_netif_t *sta=esp_netif_create_default_wifi_sta();assert(ap_netif && sta);
    esp_netif_set_hostname(sta,"ok-board");
    wifi_init_config_t c=WIFI_INIT_CONFIG_DEFAULT();ESP_ERROR_CHECK(esp_wifi_init(&c));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM)); /* Persist only after connection succeeds. */
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT,WIFI_EVENT_STA_DISCONNECTED,event,NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT,IP_EVENT_STA_GOT_IP,event,NULL));
    initialized=true;assert(xTaskCreate(worker,"ok_wifi",4096,NULL,2,NULL)==pdPASS);
}
