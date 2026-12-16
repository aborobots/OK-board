#pragma once
/* Bounded 512-point real-input spectrum, 16kHz. No allocation or network. */
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#define WB_MUSIC_N 512
#define WB_MUSIC_BANDS 64
typedef struct {float b0,b1,b2,a1,a2,z1,z2;} wb_music_filter_t;
static inline void wb_music_filter_init(wb_music_filter_t *f,float hz,float q,bool highpass){
  float w=6.28318530718f*hz/16000,cs=cosf(w),alpha=sinf(w)/(2*q),a0=1+alpha;
  f->b0=(highpass?(1+cs)*.5f:1)/a0;f->b1=(highpass?-(1+cs):-2*cs)/a0;f->b2=f->b0;
  f->a1=-2*cs/a0;f->a2=(1-alpha)/a0;f->z1=f->z2=0;
}
static inline float wb_music_filter(wb_music_filter_t *f,float x){
  float y=f->b0*x+f->z1;f->z1=f->b1*x-f->a1*y+f->z2;f->z2=f->b2*x-f->a2*y;return y;
}
typedef struct {
  float re[512],im[512],window[512],cs[256],sn[256];
  float smooth[64],peak[64];
  unsigned used;float dc,energy;
  uint8_t level[64],crest[64];
  wb_music_filter_t filters[3];
  float noise[64],minimum[64];unsigned noise_frames;
} wb_music_dsp_t;
static inline void wb_music_dsp_init(wb_music_dsp_t *s){
  memset(s,0,sizeof(*s));
  for(int i=0;i<512;i++)s->window[i]=0.5f-0.5f*cosf(6.28318530718f*i/511);
  for(int i=0;i<256;i++){s->cs[i]=cosf(6.28318530718f*i/512);s->sn[i]=-sinf(6.28318530718f*i/512);}
  /* Visualization only: reject sub-bass rumble and mains hum, not speech PCM. */
  wb_music_filter_init(&s->filters[0],130,.70710678f,true);
  wb_music_filter_init(&s->filters[1],50,6,false);
  wb_music_filter_init(&s->filters[2],60,6,false);
  for(int i=0;i<64;i++)s->minimum[i]=1e9f;
}
static inline void wb_music_dsp_reset(wb_music_dsp_t *s){s->used=0;s->dc=0;s->energy=0;s->noise_frames=0;memset(s->smooth,0,sizeof(s->smooth));memset(s->peak,0,sizeof(s->peak));memset(s->level,0,64);memset(s->crest,0,64);memset(s->noise,0,sizeof(s->noise));for(int i=0;i<64;i++)s->minimum[i]=1e9f;for(int i=0;i<3;i++)s->filters[i].z1=s->filters[i].z2=0;}
static inline void wb_music_fft(wb_music_dsp_t *s){
  for(unsigned i=0,j=0;i<512;i++){
    if(i<j){float t=s->re[i];s->re[i]=s->re[j];s->re[j]=t;}
    unsigned b=256;while(j&b){j^=b;b>>=1;}j^=b;s->im[i]=0;
  }
  for(unsigned len=2;len<=512;len<<=1)for(unsigned base=0;base<512;base+=len)for(unsigned j=0;j<len/2;j++){
    unsigned a=base+j,b=a+len/2,k=j*(512/len);float r=s->re[b]*s->cs[k]-s->im[b]*s->sn[k],im=s->re[b]*s->sn[k]+s->im[b]*s->cs[k];
    s->re[b]=s->re[a]-r;s->im[b]=s->im[a]-im;s->re[a]+=r;s->im[a]+=im;
  }
  float rms=sqrtf(s->energy/512);s->energy=0;
  bool learn=++s->noise_frames>=32;if(learn)s->noise_frames=0;
  for(int band=0;band<64;band++){
    /* Log-frequency positions, 62.5Hz..7.5kHz; interpolate small low bands. */
    float bin=2*powf(120.0f,band/63.0f);int a=(int)bin;float frac=bin-a;
    float m0=sqrtf(s->re[a]*s->re[a]+s->im[a]*s->im[a]);
    float m1=sqrtf(s->re[a+1]*s->re[a+1]+s->im[a+1]*s->im[a+1]);
    float magnitude=(m0+(m1-m0)*frac)/128;
    /* Minimum over~1s follows continuous background, not brief drum attacks.
     * The ceiling prevents a held musical note being learned away entirely. */
    s->minimum[band]=fminf(s->minimum[band],magnitude);
    if(magnitude<s->noise[band])s->noise[band]+=(magnitude-s->noise[band])*.2f;
    if(learn){float floor=fminf(s->minimum[band],bin<=6?256:12);s->noise[band]+=(floor-s->noise[band])*.75f;s->minimum[band]=1e9f;}
    magnitude=fmaxf(0,magnitude-s->noise[band]*1.6f);
    /* Reject the microphone's low-level room hiss and low-frequency hum. */
    /* Quiet-room low-band energy must not be expanded into tall bars. The
     * first 12 bands have a higher floor, tapering into the normal spectrum.
     * This only affects the visualizer, never chat/wake/voice-keyboard PCM. */
    float floor_db=band<12?30.0f:band<20?30.0f-(band-11)*1.75f:16.0f;
    float target=rms<72?0:(20*log10f(magnitude+0.001f)-floor_db)*2.15f;
    if(target<0)target=0;
    if(target>100)target=100;
    float old=s->smooth[band];s->smooth[band]=target>old?old+(target-old)*.82f:old+(target-old)*.22f;
    if(s->smooth[band]<.6f)s->smooth[band]=0;
    s->peak[band]=fmaxf(s->smooth[band],s->peak[band]-1.8f);
    s->level[band]=(uint8_t)s->smooth[band];s->crest[band]=(uint8_t)s->peak[band];
  }
}
static inline bool wb_music_dsp_feed(wb_music_dsp_t *s,const int16_t *pcm,size_t n){
  bool updated=false;
  for(size_t i=0;i<n;i++){float x=pcm[i];s->dc+=.003f*(x-s->dc);x-=s->dc;for(int k=0;k<3;k++)x=wb_music_filter(&s->filters[k],x);s->energy+=x*x;s->re[s->used]=x*s->window[s->used];
    if(++s->used==512){wb_music_fft(s);s->used=0;updated=true;}}
  return updated;
}
