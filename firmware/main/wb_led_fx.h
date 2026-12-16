#pragma once
#include "wb_led_math.h"
#include <stddef.h>
#define WB_FX_BUILTINS 5
#define WB_FX_SLOTS 10
#define WB_FX_TOTAL (WB_FX_BUILTINS+WB_FX_SLOTS)
// Keep the on-flash format and legacy 32-frame playback compatible.
#define WB_FX_EDIT_MAX_FRAMES 20
#define WB_FX_MAX_FRAMES 32
#define WB_FX_NAME 49
#define WB_FX_MAGIC 0x3146584fU
typedef struct {
  uint32_t magic,hash;
  uint16_t count,interval_ms;
  uint8_t brightness;
  char name[WB_FX_NAME];
  uint8_t rgb[WB_FX_MAX_FRAMES][WB_LED_RGB_BYTES];
} wb_fx_t;
typedef struct {uint8_t enabled,mode,brightness,reserved;uint16_t period_ms;uint8_t colors[9];} wb_key_light_t;
typedef struct {
  bool ready,storage,enabled,manual,error;
  int selected,total,ordinal,frame,count,brightness,matrix_level;
  char name[WB_FX_NAME];uint8_t preview[480];
} wb_led_view_t;
static inline uint32_t wb_fx_hash(const wb_fx_t *f) {
  uint32_t h=2166136261u;
  const uint8_t *p=&f->rgb[0][0];
  for(unsigned i=0;i<f->count*480u;i++)h=(h^p[i])*16777619u;
  h=(h^f->brightness)*16777619u;
  h=(h^(f->interval_ms&255))*16777619u;h=(h^(f->interval_ms>>8))*16777619u;
  for(unsigned i=0;i<sizeof(f->name)&&f->name[i];i++)h=(h^(uint8_t)f->name[i])*16777619u;
  return h;
}
static inline bool wb_fx_valid(const wb_fx_t *f,size_t size) {
  return f&&size>=offsetof(wb_fx_t,rgb)&&f->magic==WB_FX_MAGIC&&f->count>=1&&f->count<=32&&
    f->interval_ms>=80&&f->interval_ms<=2000&&f->brightness<=100&&f->name[0]&&
    memchr(f->name,0,sizeof(f->name))&&size==offsetof(wb_fx_t,rgb)+f->count*480u&&f->hash==wb_fx_hash(f);
}
static inline bool wb_keys_valid(const wb_key_light_t *k) {
  return k->enabled<=1&&k->mode<=4&&k->brightness<=100&&k->period_ms>=400&&k->period_ms<=5000;
}
static inline void wb_wheel(unsigned hue,uint8_t *rgb) {
  hue%=768;unsigned region=hue/256,v=hue%256;
  rgb[0]=region==0?255-v:region==2?v:0;
  rgb[1]=region==0?v:region==1?255-v:0;
  rgb[2]=region==1?v:region==2?255-v:0;
}
static inline uint8_t wb_led_gamma(uint8_t value) {
  static const uint8_t gamma22[256]={0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,1,1,1,1,1,1,1,1,1,2,2,2,2,2,2,2,3,3,3,3,3,4,4,4,4,5,5,5,5,6,6,6,6,7,7,7,8,8,8,9,9,9,10,10,11,11,11,12,12,13,13,13,14,14,15,15,16,16,17,17,18,18,19,19,20,20,21,22,22,23,23,24,25,25,26,26,27,28,28,29,30,30,31,32,33,33,34,35,35,36,37,38,39,39,40,41,42,43,43,44,45,46,47,48,49,49,50,51,52,53,54,55,56,57,58,59,60,61,62,63,64,65,66,67,68,69,70,71,73,74,75,76,77,78,79,81,82,83,84,85,87,88,89,90,91,93,94,95,97,98,99,100,102,103,105,106,107,109,110,111,113,114,116,117,119,120,121,123,124,126,127,129,130,132,133,135,137,138,140,141,143,145,146,148,149,151,153,154,156,158,159,161,163,165,166,168,170,172,173,175,177,179,181,182,184,186,188,190,192,194,196,197,199,201,203,205,207,209,211,213,215,217,219,221,223,225,227,229,231,234,236,238,240,242,244,246,248,251,253,255};return gamma22[value];
}
static inline void wb_keys_frame(const wb_key_light_t *k,uint32_t now,uint32_t trigger,int key,bool triggered,bool gamma,uint8_t *rgb) {
  memset(rgb,0,9);if(!k->enabled||!wb_keys_valid(k))return;
  for(int i=0;i<3;i++) {
    unsigned gain=255;uint8_t color[3];memcpy(color,k->colors+i*3,3);
    if(k->mode==1){unsigned t=(now%k->period_ms)*510/k->period_ms;unsigned wave=t<255?t:510-t;gain=12+wave*wave*243/(255*255);}
    if(k->mode==2)wb_wheel((now%k->period_ms)*768/k->period_ms+i*256,color);
    if(k->mode>=3){unsigned distance=i>key?i-key:key-i;uint32_t age=now-trigger,delay=k->mode==3?distance*90:0;
      unsigned duration=k->period_ms/2;gain=!triggered||age<delay||age-delay>=duration?0:(duration-(age-delay))*255/duration;}
    for(int c=0;c<3;c++)rgb[i*3+c]=(unsigned)(gamma?wb_led_gamma(color[c]):color[c])*gain*k->brightness/(255*100);
  }
}
static inline int wb_led_hit(int x,int y) {
  if(x>=380&&x<548&&y>=34&&y<67)return 0;
  if(x>=166&&x<270&&y>=111&&y<149)return -1;
  if(x>=424&&x<548&&y>=111&&y<149)return 1;
  return 99;
}
