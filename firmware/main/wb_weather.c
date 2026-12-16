#include "wb_weather.h"
#include "wb_weather_parse.h"
#include "wb_weather_vendor.h"
#include "wb.h"
#include "esp_http_client.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "miniz.h"
#include "nvs.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <time.h>
#define WX_CAP 16384
static SemaphoreHandle_t gate;
static wb_weather_config_t settings;
static wb_weather_view_t view;
static char sources[641],error_name[32],search_query[97];
static unsigned generation,language,search_id;
static bool allowed,worker_ready,vendor_ready;
static int64_t observed,next_fetch,last_attempt,last_search;
static StaticTask_t control;
static const char *langs[]={"en","zh","zh-hant"};
static void status(int value,const char *error) {
    xSemaphoreTake(gate,portMAX_DELAY);
    if(view.status!=value){view.status=value;view.revision++;}
    snprintf(error_name,sizeof(error_name),"%s",error?error:"");xSemaphoreGive(gate);
}
void wb_weather_ui(bool active,unsigned lang) {
    if(!gate)return;
    xSemaphoreTake(gate,portMAX_DELAY);allowed=active;
    if(lang<3&&language!=lang){language=lang;generation++;next_fetch=0;
        if(settings.auto_city){view.city[0]=0;view.revision++;}}
    xSemaphoreGive(gate);
}
void wb_weather_snapshot(wb_weather_view_t *out) {
    memset(out,0,sizeof(*out));if(!gate)return;
    xSemaphoreTake(gate,portMAX_DELAY);*out=view;int64_t age=(int64_t)time(NULL)-observed;
    out->age_seconds=age>0?(unsigned)age:0;
    out->stale=out->valid&&(age>1800||out->status!=WB_WX_OK);
    if(age>7200||age< -300)out->valid=out->forecast_valid=out->air_valid=false;
    if((int64_t)time(NULL)>=out->forecast_end)out->forecast_valid=false;
    xSemaphoreGive(gate);
}
static bool can_fetch(unsigned epoch) {
    if(wb_ota_busy())return false;
    xSemaphoreTake(gate,portMAX_DELAY);bool active=allowed&&epoch==generation;xSemaphoreGive(gate);return active;
}
static bool decode(uint8_t *raw,size_t n,char *json) {
    if(n && raw[0]=='{'){memcpy(json,raw,n);json[n]=0;return true;}
    size_t start,end,expected;
    if(!wb_weather_gzip_bounds(raw,n,WX_CAP,&start,&end,&expected))return false;
    tinfl_decompressor *state=heap_caps_calloc(1,sizeof(*state),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if(!state)return false;
    tinfl_init(state);size_t in=end-start,out=WX_CAP-1;
    tinfl_status result=tinfl_decompress(state,raw+start,&in,(uint8_t*)json,(uint8_t*)json,&out,TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    free(state);
    uint32_t crc=(uint32_t)raw[end]|((uint32_t)raw[end+1]<<8)|((uint32_t)raw[end+2]<<16)|((uint32_t)raw[end+3]<<24);
    if(result!=TINFL_STATUS_DONE||in!=end-start||out!=expected||wb_weather_crc32((uint8_t*)json,out)!=crc)return false;
    json[out]=0;return true;
}
/* Bounded HTTPS, no redirects, no credentials in URLs. GeoIP never gets the key. */
static int request(const char *path,bool qweather,unsigned epoch,char *json) {
    char url[512];snprintf(url,sizeof(url),"https://%s%s",qweather?WB_WEATHER_HOST:"ipwho.is",path);
    uint8_t *raw=heap_caps_malloc(WX_CAP,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);if(!raw)return -2;
    esp_http_client_config_t cfg={.url=url,.crt_bundle_attach=esp_crt_bundle_attach,.timeout_ms=4000,
      .disable_auto_redirect=true,.buffer_size=1024,.buffer_size_tx=512,.keep_alive_enable=false};
    esp_http_client_handle_t client=esp_http_client_init(&cfg);int result=-1;
    if(!client)goto done;
    if(qweather)esp_http_client_set_header(client,"X-QW-Api-Key",WB_WEATHER_KEY);
    esp_http_client_set_header(client,"Accept-Encoding","gzip");
    if(!can_fetch(epoch)||esp_http_client_open(client,0)!=ESP_OK)goto clean;
    int64_t content=esp_http_client_fetch_headers(client);int http=esp_http_client_get_status_code(client);
    if(http!=200){result=http>0?http:-1;goto clean;}
    if(content>=WX_CAP) {result=-3;goto clean;}
    size_t used=0;int64_t deadline=esp_timer_get_time()+7000000;
    while(used<WX_CAP-1 && can_fetch(epoch) && esp_timer_get_time()<deadline) {
        int got=esp_http_client_read(client,(char*)raw+used,WX_CAP-1-used);
        if(got<0)goto clean;
        if(!got)break;
        used+=(size_t)got;
    }
    if(!can_fetch(epoch)||!esp_http_client_is_complete_data_received(client)){result=-3;goto clean;}
    result=decode(raw,used,json)?0:-4;
clean:esp_http_client_close(client);esp_http_client_cleanup(client);
done:free(raw);return result;
}
static void send_json(cJSON *reply) {
    if(!reply)return;
    char *json=cJSON_PrintUnformatted(reply);if(json){wb_transport_send(json);free(json);}cJSON_Delete(reply);
}
static void city_reply(unsigned id,const char *query,unsigned lang,unsigned epoch,char *json,const char *error) {
    cJSON *reply=cJSON_CreateObject(),*root=NULL;if(!reply)return;
    cJSON_AddStringToObject(reply,"t","weather_cities");cJSON_AddNumberToObject(reply,"id",id);
    if(!error) {
        char escaped[289],path[400];size_t at=0;
        for(const unsigned char *p=(const unsigned char*)query;*p;p++){snprintf(escaped+at,sizeof(escaped)-at,"%%%02X",*p);at+=3;}
        escaped[at]=0;snprintf(path,sizeof(path),"/geo/v2/city/lookup?number=5&lang=%s&location=%s",langs[lang],escaped);
        if(request(path,true,epoch,json))error="search_failed";
        else {
            root=cJSON_ParseWithOpts(json,NULL,true);const cJSON *code=cJSON_GetObjectItemCaseSensitive(root,"code");
            if(!cJSON_IsString(code)||strcmp(code->valuestring,"200"))error="city_not_found";
        }
    }
    cJSON_AddNumberToObject(reply,"ok",error?0:1);cJSON_AddStringToObject(reply,"error",error?error:"");
    cJSON *list=cJSON_AddArrayToObject(reply,"location");
    const cJSON *item=NULL,*items=cJSON_GetObjectItemCaseSensitive(root,"location");
    if(!error&&cJSON_IsArray(items))cJSON_ArrayForEach(item,items) {
        if(cJSON_GetArraySize(list)>=5)break;
        cJSON *entry=cJSON_CreateObject();if(!entry)break;
        const char *fields[]={"name","lat","lon","adm1","adm2","country"};
        for(unsigned i=0;i<6;i++) {
            const cJSON *v=cJSON_GetObjectItemCaseSensitive(item,fields[i]);
            if(cJSON_IsString(v)&&strlen(v->valuestring)<=63)cJSON_AddStringToObject(entry,fields[i],v->valuestring);
        }
        cJSON_AddItemToArray(list,entry);
    }
    cJSON_Delete(root);send_json(reply);
}
static void append_sources(const char *json,char refs[641]) {
    cJSON *r=cJSON_ParseWithOpts(json,NULL,true);const cJSON *m=cJSON_GetObjectItemCaseSensitive(r,"metadata"),*items=cJSON_GetObjectItemCaseSensitive(m,"attributions"),*v=NULL;
    if(cJSON_IsArray(items))cJSON_ArrayForEach(v,items) {
        if(!cJSON_IsString(v)||strlen(v->valuestring)>160||strstr(refs,v->valuestring))continue;
        size_t used=strlen(refs),n=strlen(v->valuestring);bool safe=true;
        for(size_t i=0;i<n;i++)if((unsigned char)v->valuestring[i]<32||(unsigned char)v->valuestring[i]==127)safe=false;
        if(safe&&used+n+1<641){memcpy(refs+used,v->valuestring,n);refs[used+n]='\n';refs[used+n+1]=0;}
    }
    cJSON_Delete(r);
}
static void worker(void *unused) {
    (void)unused;unsigned last_generation=~0u;bool was_online=false;
    wb_weather_config_t automatic={0};int64_t geo_until=0,city_until=0,daily_until=0,air_until=0;
    while(1) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        wb_weather_config_t config;unsigned epoch,lang,id;bool active;int64_t due,previous;char query[97];
        xSemaphoreTake(gate,portMAX_DELAY);config=settings;epoch=generation;lang=language;active=allowed;due=next_fetch;previous=last_attempt;
        id=search_id;memcpy(query,search_query,sizeof(query));search_id=0;xSemaphoreGive(gate);
        wb_wifi_state_t wifi;wb_wifi_snapshot(&wifi);bool online=wifi.online&&!wifi.active;
        if(epoch!=last_generation){geo_until=city_until=daily_until=air_until=0;last_generation=epoch;}
        if(online&&!was_online){geo_until=city_until=0;due=0;}was_online=online;
        bool memory_ok=heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)>=49152&&heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)>=16384;
        if(id) {
            const char *err=!vendor_ready?"service_unavailable":!online?"offline":time(NULL)<1704067200?"clock_not_set":!active||!memory_ok?"device_busy":NULL;
            char *json=err?NULL:heap_caps_malloc(WX_CAP,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
            city_reply(id,query,lang,epoch,json,err?err:json?NULL:"memory_busy");free(json);continue;
        }
        if(!vendor_ready||!wb_weather_config_valid(&config))continue;
        if(!online){status(WB_WX_OFFLINE,"offline");continue;}
        if(time(NULL)<1704067200){status(WB_WX_WAIT_TIME,"clock_not_set");continue;}
        int64_t now=esp_timer_get_time();
        if(!active||now<due||(previous&&now-previous<30000000))continue;
        if(!memory_ok){status(WB_WX_PAUSED,"memory_busy");continue;}
        xSemaphoreTake(gate,portMAX_DELAY);last_attempt=now;wb_weather_view_t incoming=view;xSemaphoreGive(gate);
        char *json=heap_caps_malloc(WX_CAP,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
        if(!json){status(WB_WX_PAUSED,"memory_busy");continue;}
        status(WB_WX_LOADING,"");int result=0;int64_t when=0;char path[256],refs[641]={0};
        if(config.auto_city) {
            if(now>=geo_until) {
                result=wb_weather_geoip_path(path,sizeof(path),lang)?request(path,false,epoch,json):-6;
                if(!result&&!wb_weather_geo(json,&automatic))result=-6;
                if(!result){geo_until=now+21600000000LL;city_until=daily_until=air_until=0;incoming.forecast_valid=incoming.air_valid=false;}
            }
            if(!result&&now>=city_until&&can_fetch(epoch)) {
                /* Optional name localization. Failure must not suppress weather.
                 * Keep the GeoIP Chinese/English fallback, retry after ten minutes. */
                bool named=wb_weather_city_path(path,sizeof(path),automatic.lat100,automatic.lon100,lang)&&
                    !request(path,true,epoch,json)&&wb_weather_city_name(json,automatic.city);
                city_until=now+(named?21600000000LL:600000000LL);
            }
            if(!result){strcpy(config.city,automatic.city);config.lat100=automatic.lat100;config.lon100=automatic.lon100;}
        }
        if(!result) {
            snprintf(path,sizeof(path),"/weather/v1/current/%.2f/%.2f?lang=%s",config.lat100/100.0,config.lon100/100.0,langs[lang]);
            result=request(path,true,epoch,json);
            if(!result&&!wb_weather_parse(json,&incoming,&when,refs))result=-4;
            if(!result&&(when>(int64_t)time(NULL)+300||(int64_t)time(NULL)-when>7200))result=-5;
        }
        bool partial=false;
        if(incoming.forecast_valid&&(int64_t)time(NULL)>=incoming.forecast_end)daily_until=0;
        if(!result&&can_fetch(epoch)&&now>=daily_until) {
            incoming.forecast_valid=false;
            snprintf(path,sizeof(path),"/weather/v1/daily/%.2f/%.2f?days=1&lang=%s",config.lat100/100.0,config.lon100/100.0,langs[lang]);
            int rc=request(path,true,epoch,json);
            if(!rc&&wb_weather_daily(json,&incoming,(int64_t)time(NULL))){daily_until=now+3600000000LL;append_sources(json,refs);}else{partial=true;daily_until=now+(rc==401||rc==403?86400000000LL:1800000000LL);}
        }
        if(!result&&can_fetch(epoch)&&now>=air_until) {
            incoming.air_valid=false;
            snprintf(path,sizeof(path),"/airquality/v1/current/%.2f/%.2f?lang=%s",config.lat100/100.0,config.lon100/100.0,langs[lang]);
            int rc=request(path,true,epoch,json);
            if(!rc&&wb_weather_air(json,&incoming)){air_until=now+1800000000LL;append_sources(json,refs);}else{partial=true;air_until=now+(rc==401||rc==403?86400000000LL:1800000000LL);}
        }
        free(json);
        xSemaphoreTake(gate,portMAX_DELAY);
        if(epoch==generation) {
            next_fetch=esp_timer_get_time()+(result==429?1800000000LL:result?300000000LL:600000000LL);
            if(result==401||result==403)next_fetch=INT64_MAX; /* Stop until config change/reboot. */
            if(!result) {incoming.configured=true;incoming.status=WB_WX_OK;incoming.revision=view.revision+1;
                snprintf(incoming.city,sizeof(incoming.city),"%s",config.city);view=incoming;observed=when;strcpy(sources,refs);
                snprintf(error_name,sizeof(error_name),"%s",partial?"partial_data":"");}
            else {view.status=WB_WX_ERROR;view.revision++;snprintf(error_name,sizeof(error_name),result>0?"http_%d":"fetch_%d",result);}
        }
        xSemaphoreGive(gate);
    }
}
void wb_weather_init(void) {
    gate=xSemaphoreCreateMutex();if(!gate)return;
    settings.magic=WB_WEATHER_MAGIC;settings.auto_city=true;
    nvs_handle_t n;if(nvs_open("weather",NVS_READONLY,&n)==ESP_OK) {
        wb_weather_config_t saved;size_t size=sizeof(saved);
        if(nvs_get_blob(n,"location",&saved,&size)==ESP_OK&&size==sizeof(saved)&&wb_weather_config_valid(&saved))settings=saved;
        nvs_close(n);
    }
    vendor_ready=wb_weather_host_valid(WB_WEATHER_HOST)&&wb_weather_key_valid(WB_WEATHER_KEY);
    view.configured=vendor_ready;snprintf(view.city,sizeof(view.city),"%s",settings.city);
    StackType_t *stack=heap_caps_malloc(8192,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if(stack)worker_ready=xTaskCreateStatic(worker,"weather",8192,NULL,2,stack,&control)!=NULL;
    if(!worker_ready){free(stack);status(WB_WX_ERROR,"worker_unavailable");}
}
static bool integer(const cJSON *r,const char *key,int lo,int hi,int *out) {
    const cJSON *v=cJSON_GetObjectItemCaseSensitive(r,key);
    if(!cJSON_IsNumber(v)||!isfinite(v->valuedouble)||v->valuedouble<lo||v->valuedouble>hi||v->valuedouble!=v->valueint)return false;
    *out=v->valueint;return true;
}
void wb_weather_command(const cJSON *root) {
    int id=0;if(!integer(root,"id",1,2147483647,&id)||!gate)return;
    const cJSON *type=cJSON_GetObjectItemCaseSensitive(root,"t");if(!cJSON_IsString(type))return;
    if(!strcmp(type->valuestring,"weather_search")) {
        const cJSON *q=cJSON_GetObjectItemCaseSensitive(root,"query");const char *err=NULL;int64_t now=esp_timer_get_time();
        if(!cJSON_IsString(q)||!q->valuestring[0]||strlen(q->valuestring)>96)err="invalid_query";
        xSemaphoreTake(gate,portMAX_DELAY);
        if(!err&&(search_id||(last_search&&now-last_search<5000000)))err="search_busy";
        if(!err){search_id=id;last_search=now;strcpy(search_query,q->valuestring);}
        xSemaphoreGive(gate);if(err)city_reply(id,"",0,0,NULL,err);return;
    }
    bool set=!strcmp(type->valuestring,"weather_set"),clear=!strcmp(type->valuestring,"weather_clear");
    const char *error=NULL;
    if(set||clear) {
        wb_weather_config_t next={.magic=WB_WEATHER_MAGIC,.auto_city=true};int lat=0,lon=0,automatic=1;
        if(set) {
            const cJSON *city=cJSON_GetObjectItemCaseSensitive(root,"city");
            if(!integer(root,"auto_city",0,1,&automatic))error="invalid_config";
            else if(!automatic) {
                if(!cJSON_IsString(city)||strlen(city->valuestring)>=64||!integer(root,"lat100",-9000,9000,&lat)||!integer(root,"lon100",-18000,18000,&lon))error="invalid_config";
                else{next.auto_city=false;strcpy(next.city,city->valuestring);next.lat100=lat;next.lon100=lon;}
            }
            if(!error&&!wb_weather_config_valid(&next))error="invalid_config";
        }
        if(!worker_ready)error="worker_unavailable";
        if(!error) {
            xSemaphoreTake(gate,portMAX_DELAY);nvs_handle_t n;esp_err_t e=nvs_open("weather",NVS_READWRITE,&n);
            if(e==ESP_OK){e=nvs_set_blob(n,"location",&next,sizeof(next));if(e==ESP_OK)e=nvs_commit(n);nvs_close(n);}
            if(e==ESP_OK){settings=next;generation++;next_fetch=0;memset(&view,0,sizeof(view));view.configured=vendor_ready;view.revision=generation;
                view.status=WB_WX_OFFLINE;strcpy(view.city,next.city);observed=0;sources[0]=0;error_name[0]=0;}
            else error="save_failed";
            xSemaphoreGive(gate);
        }
    }
    wb_weather_view_t w;wb_weather_snapshot(&w);
    cJSON *reply=cJSON_CreateObject();if(!reply)return;
    cJSON_AddStringToObject(reply,"t","weather_state");cJSON_AddNumberToObject(reply,"id",id);cJSON_AddNumberToObject(reply,"ok",error?0:1);
    cJSON_AddNumberToObject(reply,"configured",w.configured);cJSON_AddNumberToObject(reply,"valid",w.valid);cJSON_AddNumberToObject(reply,"stale",w.stale);
    cJSON_AddNumberToObject(reply,"status",w.status);cJSON_AddNumberToObject(reply,"temp",w.temp);cJSON_AddNumberToObject(reply,"humidity",w.humidity);
    cJSON_AddStringToObject(reply,"text",w.text);cJSON_AddStringToObject(reply,"city",w.city);cJSON_AddNumberToObject(reply,"age_s",w.age_seconds);
    cJSON_AddNumberToObject(reply,"forecast_valid",w.forecast_valid);cJSON_AddStringToObject(reply,"forecast",w.forecast);cJSON_AddStringToObject(reply,"forecast_date",w.forecast_date);
    cJSON_AddNumberToObject(reply,"low",w.low);cJSON_AddNumberToObject(reply,"high",w.high);cJSON_AddNumberToObject(reply,"air_valid",w.air_valid);
    cJSON_AddStringToObject(reply,"aqi",w.aqi);cJSON_AddStringToObject(reply,"air_name",w.air_name);cJSON_AddStringToObject(reply,"air_category",w.air_category);
    xSemaphoreTake(gate,portMAX_DELAY);
    cJSON_AddNumberToObject(reply,"auto_city",settings.auto_city);cJSON_AddStringToObject(reply,"selected_city",settings.city);
    cJSON_AddNumberToObject(reply,"lat100",settings.lat100);cJSON_AddNumberToObject(reply,"lon100",settings.lon100);
    cJSON_AddStringToObject(reply,"error",error?error:error_name);cJSON_AddStringToObject(reply,"sources",sources);xSemaphoreGive(gate);
    send_json(reply);
}
