#include "wb_weather_parse.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <math.h>
bool wb_weather_host_valid(const char *h) {
    if(!h)return false;
    size_t n=strlen(h),suffix=strlen(".qweatherapi.com");
    if(n<=suffix||n>=96||strcmp(h+n-suffix,".qweatherapi.com"))return false;
    size_t label=0;
    for(size_t i=0;i<n;i++) {
        char c=h[i];
        if(c=='.'){if(!label||h[i-1]=='-')return false;label=0;}
        else {if(!((c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='-')||(!label&&c=='-')||++label>63)return false;}
    }
    return label&&h[n-1]!='-';
}
bool wb_weather_key_valid(const char *key) {
    if(!key||strlen(key)<8||strlen(key)>128)return false;
    for(const char *p=key;*p;p++)if(!((*p>='a'&&*p<='z')||(*p>='A'&&*p<='Z')||(*p>='0'&&*p<='9')||*p=='_'||*p=='-'||*p=='.'))return false;
    return true;
}
bool wb_weather_config_valid(const wb_weather_config_t *c) {
    if(!c||c->magic!=WB_WEATHER_MAGIC||!memchr(c->city,0,sizeof(c->city)))return false;
    if((!c->auto_city&&!c->city[0])||c->lat100< -9000||c->lat100>9000||c->lon100< -18000||c->lon100>18000)return false;
    for(const unsigned char *p=(const unsigned char*)c->city;*p;p++)if(*p<32||*p==127)return false;
    return true;
}
static bool leap(int y){return y%4==0&&(y%100!=0||y%400==0);}
static int days(int y,int m){static const int d[]={31,28,31,30,31,30,31,31,30,31,30,31};return d[m-1]+(m==2&&leap(y));}
static int64_t timestamp(const char *s) {
    if(!s)return 0;
    size_t n=strlen(s);int y,m,d,h,minute,sec=0;
    if((n!=17&&n!=20)||s[4]!='-'||s[7]!='-'||s[10]!='T'||s[13]!=':'||s[n-1]!='Z'||(n==20&&s[16]!=':'))return 0;
    for(size_t i=0;i<n;i++)if(i!=4&&i!=7&&i!=10&&i!=13&&i!=n-1&&!(n==20&&i==16)&&!(s[i]>='0'&&s[i]<='9'))return 0;
    if(sscanf(s,"%4d-%2d-%2dT%2d:%2d",&y,&m,&d,&h,&minute)!=5)return 0;
    if(n==20)sec=(s[17]-'0')*10+s[18]-'0';
    if(y<2024||y>2099||m<1||m>12||d<1||d>days(y,m)||h>23||minute>59||sec>59)return 0;
    int64_t total=0;for(int i=1970;i<y;i++)total+=leap(i)?366:365;
    for(int i=1;i<m;i++)total+=days(y,i);
    return ((total+d-1)*24+h)*3600+minute*60+sec;
}
static const char *str(const cJSON *r,const char *k){const cJSON *v=cJSON_GetObjectItemCaseSensitive(r,k);return cJSON_IsString(v)?v->valuestring:NULL;}
static bool label_ok(const char *s,size_t cap) {
    if(!s||!s[0]||strlen(s)>=cap)return false;
    for(const unsigned char *p=(const unsigned char*)s;*p;p++)if(*p<32||*p==127)return false;
    return true;
}
static bool temperature_value(const cJSON *r,int *value) {
    const cJSON *v=cJSON_GetObjectItemCaseSensitive(r,"value");const char *unit=str(r,"unit");
    if(!cJSON_IsNumber(v)||!isfinite(v->valuedouble)||v->valuedouble< -100||v->valuedouble>70||!unit||strcmp(unit,"°C"))return false;
    *value=(int)lround(v->valuedouble);return true;
}
bool wb_weather_daily(const char *json,wb_weather_view_t *out,int64_t now) {
    cJSON *r=cJSON_ParseWithOpts(json,NULL,true);bool ok=false;
    const cJSON *days_list=cJSON_GetObjectItemCaseSensitive(r,"days"),*day=NULL;
    if(cJSON_IsArray(days_list))cJSON_ArrayForEach(day,days_list) {
        int64_t start=timestamp(str(day,"forecastStartTime")),end=timestamp(str(day,"forecastEndTime"));
        if(!start||end<=now||start>now+172800||end<=start)continue;
        const cJSON *daytime=cJSON_GetObjectItemCaseSensitive(day,"daytime");
        const char *text=str(cJSON_GetObjectItemCaseSensitive(daytime,"condition"),"text");int lo,hi;
        if(!label_ok(text,sizeof(out->forecast))||!temperature_value(cJSON_GetObjectItemCaseSensitive(day,"temperatureMin"),&lo)||
           !temperature_value(cJSON_GetObjectItemCaseSensitive(day,"temperatureMax"),&hi)||lo>hi)continue;
        out->low=lo;out->high=hi;strcpy(out->forecast,text);
        const char *condition_code=str(cJSON_GetObjectItemCaseSensitive(daytime,"condition"),"code");
        out->forecast_code=0;
        if(condition_code&&strlen(condition_code)<=4&&strlen(condition_code)>=3&&strspn(condition_code,"0123456789")==strlen(condition_code))out->forecast_code=atoi(condition_code);
        /* Date of forecast midpoint in local China time (existing clock TZ). */
        int64_t noon=(start+end)/2+8*3600;int y=1970,m=1,d=1;int64_t count=noon/86400;
        while(count>=(leap(y)?366:365)){count-=leap(y)?366:365;y++;}
        while(count>=days(y,m)){count-=days(y,m);m++;}d+=(int)count;
        if(y<2024||y>2099||m<1||m>12||d<1||d>31)continue;
        snprintf(out->forecast_date,sizeof(out->forecast_date),"%04u-%02u-%02u",(unsigned)y%10000,(unsigned)m%100,(unsigned)d%100);
        out->forecast_end=end;out->forecast_valid=true;ok=true;break;
    }
    cJSON_Delete(r);return ok;
}
bool wb_weather_air(const char *json,wb_weather_view_t *out) {
    cJSON *r=cJSON_ParseWithOpts(json,NULL,true);bool ok=false;
    const cJSON *indexes=cJSON_GetObjectItemCaseSensitive(r,"indexes"),*it=NULL,*best=NULL;
    if(cJSON_IsArray(indexes))cJSON_ArrayForEach(it,indexes) {
        const char *code=str(it,"code"),*name=str(it,"name"),*display=str(it,"aqiDisplay"),*category=str(it,"category");
        const cJSON *value=cJSON_GetObjectItemCaseSensitive(it,"aqi");
        if(!code||!label_ok(name,sizeof(out->air_name))||!label_ok(category,sizeof(out->air_category))||!label_ok(display,sizeof(out->aqi))||
          !cJSON_IsNumber(value)||!isfinite(value->valuedouble)||value->valuedouble<0||value->valuedouble>10000)continue;
        if(!best||!strcmp(code,"cn-mee")){best=it;if(!strcmp(code,"cn-mee"))break;}
    }
    if(best){
        strcpy(out->aqi,str(best,"aqiDisplay"));strcpy(out->air_name,str(best,"name"));strcpy(out->air_category,str(best,"category"));out->air_valid=true;ok=true;
        out->air_color_valid=false;out->air_color=0x3186;
        const cJSON *color=cJSON_GetObjectItemCaseSensitive(best,"color");
        const char *channels[]={"red","green","blue"};int rgb[3]={0};bool valid_color=cJSON_IsObject(color);
        for(int i=0;i<3;i++) {
            const cJSON *v=cJSON_GetObjectItemCaseSensitive(color,channels[i]);
            if(!cJSON_IsNumber(v)||v->valuedouble!=v->valueint||v->valueint<0||v->valueint>255)valid_color=false;
            else rgb[i]=v->valueint;
        }
        /* Never apply Chinese AQI breakpoints to another country's index. */
        if(!valid_color&&!strcmp(str(best,"code"),"cn-mee")) {
            double v=cJSON_GetObjectItemCaseSensitive(best,"aqi")->valuedouble;
            const int palette[6][3]={{0,228,0},{255,255,0},{255,126,0},{255,0,0},{153,0,76},{126,0,35}};
            int level=v<=50?0:v<=100?1:v<=150?2:v<=200?3:v<=300?4:5;
            memcpy(rgb,palette[level],sizeof(rgb));valid_color=true;
        }
        if(valid_color){out->air_color=(uint16_t)(((rgb[0]>>3)<<11)|((rgb[1]>>2)<<5)|(rgb[2]>>3));out->air_color_valid=true;}
    }
    cJSON_Delete(r);return ok;
}
bool wb_weather_geo(const char *json,wb_weather_config_t *location) {
    cJSON *r=cJSON_ParseWithOpts(json,NULL,true);bool ok=false;
    const cJSON *lat=cJSON_GetObjectItemCaseSensitive(r,"latitude"),*lon=cJSON_GetObjectItemCaseSensitive(r,"longitude");
    const char *city=str(r,"city");
    if(cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(r,"success"))&&label_ok(city,sizeof(location->city))&&cJSON_IsNumber(lat)&&cJSON_IsNumber(lon)&&
       isfinite(lat->valuedouble)&&isfinite(lon->valuedouble)&&lat->valuedouble>= -90&&lat->valuedouble<=90&&lon->valuedouble>= -180&&lon->valuedouble<=180) {
        strcpy(location->city,city);location->lat100=(int)lround(lat->valuedouble*100);location->lon100=(int)lround(lon->valuedouble*100);ok=true;
    }
    cJSON_Delete(r);return ok;
}
bool wb_weather_geoip_path(char *path,size_t capacity,unsigned language) {
    if(!path||!capacity)return false;
    path[0]=0;if(language>2)return false;
    /* ipwho.is supports zh-CN, not zh-hant. QWeather refines the city below. */
    int n=snprintf(path,capacity,"/?fields=success,city,latitude,longitude&lang=%s",language?"zh-CN":"en");
    if(n<0||(size_t)n>=capacity){path[0]=0;return false;}return true;
}
bool wb_weather_city_path(char *path,size_t capacity,int lat100,int lon100,unsigned language) {
    static const char *lang[]={"en","zh","zh-hant"};
    if(!path||!capacity)return false;
    path[0]=0;if(language>2||lat100< -9000||lat100>9000||lon100< -18000||lon100>18000)return false;
    /* GeoAPI expects longitude first. This resolves a name, not new coordinates. */
    int n=snprintf(path,capacity,"/geo/v2/city/lookup?number=1&lang=%s&location=%.2f,%.2f",lang[language],lon100/100.0,lat100/100.0);
    if(n<0||(size_t)n>=capacity){path[0]=0;return false;}return true;
}
bool wb_weather_city_name(const char *json,char city[64]) {
    if(!json||!city)return false;
    cJSON *r=cJSON_ParseWithOpts(json,NULL,true);bool ok=false;
    const char *code=str(r,"code");const cJSON *items=cJSON_GetObjectItemCaseSensitive(r,"location");
    if(code&&!strcmp(code,"200")&&cJSON_IsArray(items)) {
        const cJSON *first=cJSON_GetArrayItem(items,0);
        /* Coordinates can resolve to a district; show its city when available. */
        const char *name=str(first,"adm2");if(!label_ok(name,64))name=str(first,"name");
        if(label_ok(name,64)){strcpy(city,name);ok=true;}
    }
    cJSON_Delete(r);return ok;
}
bool wb_weather_parse(const char *json,wb_weather_view_t *out,int64_t *observed,char sources[641]) {
    cJSON *r=cJSON_ParseWithOpts(json,NULL,true);bool ok=false;
    if(!cJSON_IsObject(r))goto end;
    const cJSON *condition=cJSON_GetObjectItemCaseSensitive(r,"condition"),*temperature=cJSON_GetObjectItemCaseSensitive(r,"temperature");
    const cJSON *t=cJSON_GetObjectItemCaseSensitive(temperature,"value"),*h=cJSON_GetObjectItemCaseSensitive(r,"humidity");
    const char *text=str(condition,"text"),*code=str(condition,"code"),*unit=str(temperature,"unit");
    int64_t when=timestamp(str(r,"validTime"));
    if(!when||!text||!text[0]||strlen(text)>=sizeof(out->text)||!code||strlen(code)<3||strlen(code)>4||!unit||strcmp(unit,"°C")||!cJSON_IsNumber(t)||!cJSON_IsNumber(h))goto end;
    if(!isfinite(t->valuedouble)||t->valuedouble< -100||t->valuedouble>70||!isfinite(h->valuedouble)||h->valuedouble<0||h->valuedouble>1)goto end;
    for(const char *p=code;*p;p++)if(*p<'0'||*p>'9')goto end;
    for(const unsigned char *p=(const unsigned char*)text;*p;p++)if(*p<32||*p==127)goto end;
    const cJSON *meta=cJSON_GetObjectItemCaseSensitive(r,"metadata"),*refs=cJSON_GetObjectItemCaseSensitive(meta,"attributions"),*ref=NULL;
    sources[0]=0;size_t used=0;
    if(cJSON_IsArray(refs))cJSON_ArrayForEach(ref,refs) {
        if(!cJSON_IsString(ref))goto end;
        size_t len=strlen(ref->valuestring);
        if(len>160||used+len+1>640)goto end;
        for(const unsigned char *p=(const unsigned char*)ref->valuestring;*p;p++)if(*p<32||*p==127)goto end;
        memcpy(sources+used,ref->valuestring,len);used+=len;sources[used++]='\n';sources[used]=0;
    }
    out->temp=(int)lround(t->valuedouble);out->humidity=(int)lround(h->valuedouble*100);
    out->code=atoi(code);strcpy(out->text,text);out->valid=true;*observed=when;ok=true;
end:cJSON_Delete(r);return ok;
}
uint32_t wb_weather_crc32(const uint8_t *p,size_t n) {
    uint32_t crc=~0u;for(size_t i=0;i<n;i++){crc^=p[i];for(int b=0;b<8;b++)crc=(crc>>1)^((0u-(crc&1u))&0xedb88320u);}return ~crc;
}
static uint32_t little(const uint8_t *p){return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);}
bool wb_weather_gzip_bounds(const uint8_t *p,size_t n,size_t limit,size_t *start,size_t *end,size_t *unpacked) {
    if(n<18||p[0]!=31||p[1]!=139||p[2]!=8||(p[3]&0xe0))return false;
    size_t at=10,stop=n-8;
    if(p[3]&4){if(at+2>stop)return false;size_t len=p[at]|p[at+1]<<8;at+=2;if(len>stop-at)return false;at+=len;}
    for(unsigned flag=8;flag<=16;flag*=2)if(p[3]&flag){while(at<stop&&p[at])at++;if(at>=stop)return false;at++;}
    if(p[3]&2){if(at+2>stop||(wb_weather_crc32(p,at)&65535)!=(unsigned)(p[at]|p[at+1]<<8))return false;at+=2;}
    size_t size=little(p+n-4);if(at>=stop||!size||size>=limit)return false;
    *start=at;*end=stop;*unpacked=size;return true;
}
