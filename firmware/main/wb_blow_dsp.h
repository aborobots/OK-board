#pragma once
#include <stdint.h>
#include <stddef.h>
#include <math.h>
#include <string.h>
typedef struct {float dc,energy,noise;unsigned samples,windows;int level,held;} wb_blow_dsp_t;
static inline void wb_blow_reset(wb_blow_dsp_t *d){memset(d,0,sizeof(*d));}
/* 16 kHz PCM, DC rejection, one-second ambient calibration, sustained envelope.
 * This controls blow strength locally; it is not a speech classifier. */
static inline void wb_blow_process(wb_blow_dsp_t *d,const int16_t *p,size_t n) {
  for(size_t i=0;i<n;i++) {
    d->dc+=(p[i]-d->dc)*0.008f;float v=p[i]-d->dc;d->energy+=v*v;
    if(++d->samples<320)continue;
    float rms=sqrtf(d->energy/320);d->energy=0;d->samples=0;d->windows++;
    if(d->windows<=50){if(d->windows>5)d->noise+=rms/45;d->level=0;continue;}
    float floor=fmaxf(60,d->noise*3.0f+25),span=fmaxf(240,d->noise*7);
    int target=(int)((rms-floor)*100/span);if(target<0)target=0;if(target>100)target=100;
    if(target>8)d->held++;else d->held=0;
    if(d->held<3)target=0;
    d->level=(d->level*2+target)/3;
  }
}
