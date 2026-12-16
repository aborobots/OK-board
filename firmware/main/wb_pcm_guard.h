#pragma once
#include <stdint.h>
#include <string.h>
/* Volume 0..100 maps to unity gain 0..1. No extra 25% attenuation.
 * PCM range saturation is retained; this is NOT a speaker power limiter. */
#define WB_AUDIO_MAX_GAIN_Q15 32768
#define WB_AUDIO_RAMP_SAMPLES 192
typedef struct {int32_t x,y;int gain,target,remaining;} wb_pcm_guard_t;
static inline void wb_pcm_guard_reset(wb_pcm_guard_t *s){memset(s,0,sizeof(*s));}
static inline int16_t wb_pcm_guard_sample(wb_pcm_guard_t *s,int16_t x,int volume){
    if(volume<0)volume=0;
    if(volume>100)volume=100;
    int target=volume*WB_AUDIO_MAX_GAIN_Q15/100;
    if(target!=s->target){s->target=target;s->remaining=WB_AUDIO_RAMP_SAMPLES;}
    if(s->remaining){s->gain+=(target-s->gain)/s->remaining;s->remaining--;}
    else s->gain=target;
    /* ~20 Hz DC blocker at 24 kHz; no unbounded accumulation on biased PCM. */
    int32_t y=(int32_t)x-s->x+(int32_t)((int64_t)s->y*32597/32768);
    s->x=x;s->y=y;
    if(y>32767)y=32767;
    if(y<-32768)y=-32768;
    return (int16_t)(y*s->gain/32768);
}
