#pragma once
/* Audio-driven water motion. Fixed 32ms FFT cadence, no allocation or I/O. */
#include "wb_music.h"
#include <math.h>
#include <string.h>
typedef struct {float x,height,vx,vy;unsigned age,life;} wb_music_drop_t;
typedef struct {
    float crest[64],speed[64],echo[64];
    uint8_t previous[64],cooldown[64];
    wb_music_drop_t drops[WB_MUSIC_DROPS];
    unsigned seed,cursor,band_cursor;
} wb_music_water_t;
static inline void wb_music_water_reset(wb_music_water_t *w){memset(w,0,sizeof(*w));w->seed=0x4f4b4244u;}
static inline unsigned wb_music_water_random(wb_music_water_t *w){w->seed=w->seed*1664525u+1013904223u;return w->seed;}
static inline void wb_music_water_step(wb_music_water_t *w,const uint8_t levels[64],wb_music_water_view_t *out){
    memset(out,0,sizeof(*out));
    for(unsigned i=0;i<64;i++){
        float level=levels[i]>100?100:levels[i];
        float rise=fmaxf(0,level-w->previous[i]);
        float target=level+fminf(12,rise*.55f);
        /* A damped crest lifts above a transient, then falls back into the body. */
        w->speed[i]=(w->speed[i]+(target-w->crest[i])*.13f)*.76f;
        w->crest[i]+=w->speed[i];
        if(w->crest[i]<level){w->crest[i]=level;w->speed[i]=fmaxf(0,w->speed[i]);}
        if(w->crest[i]>118){w->crest[i]=118;w->speed[i]=fminf(0,w->speed[i]);}
        w->echo[i]+=(w->crest[i]-w->echo[i])*.22f;
        if(w->echo[i]<level)w->echo[i]=level;
        if(level==0&&w->crest[i]<.6f&&fabsf(w->speed[i])<.6f)w->crest[i]=w->speed[i]=0;
        if(level==0&&w->echo[i]<.6f)w->echo[i]=0;
        out->crest[i]=(uint8_t)w->crest[i];out->echo[i]=(uint8_t)w->echo[i];
        if(w->cooldown[i])w->cooldown[i]--;
    }
    /* Advance existing droplets before emitting new ones. Upward velocity is
     * positive: unlike a peak hold, droplets really rise, slow and fall. */
    for(unsigned i=0;i<WB_MUSIC_DROPS;i++){
        wb_music_drop_t *d=&w->drops[i];if(!d->life)continue;
        d->x+=d->vx*.032f;d->height+=d->vy*.032f;d->vy-=150*.032f;d->age++;
        unsigned band=(unsigned)fmaxf(0,fminf(63,d->x));
        if(d->age>=d->life||d->x<0||d->x>63||d->height<=0||(d->vy<0&&d->height<=levels[band]))d->life=0;
    }
    unsigned emitted=0;
    for(unsigned k=0;k<64&&emitted<10;k++){
        unsigned i=(k+w->band_cursor)%64;
        int rise=(int)levels[i]-w->previous[i];
        if(levels[i]<10||rise<4||w->cooldown[i])continue;
        w->cooldown[i]=3;
        unsigned count=rise>14?2:1;
        for(unsigned n=0;n<count&&emitted<10;n++){
            unsigned r=wb_music_water_random(w);wb_music_drop_t *d=&w->drops[w->cursor++%WB_MUSIC_DROPS];
            float spread=((int)(r&255)-128)/256.0f;
            d->x=fmaxf(0,fminf(63,i+spread));d->height=fminf(100,levels[i])+1;
            d->vx=spread*2.8f;d->vy=24+fminf(52,rise*1.5f)+((r>>8)&15);
            d->age=0;d->life=28+((r>>16)&15);emitted++;
        }
    }
    w->band_cursor=(w->band_cursor+13)%64;
    for(unsigned i=0;i<64;i++)w->previous[i]=levels[i]>100?100:levels[i];
    for(unsigned i=0;i<WB_MUSIC_DROPS;i++){
        const wb_music_drop_t *d=&w->drops[i];if(!d->life)continue;
        wb_music_drop_view_t *p=&out->drops[out->count++];p->x=(uint16_t)(d->x*1023/63);
        p->height=(uint8_t)fminf(180,fmaxf(0,d->height));
        p->tail=(int8_t)fminf(5,1+fabsf(d->vy)*.035f);if(d->vy<0)p->tail=-p->tail;
        /* Keep the head readable on a small LCD, fade only near splash end. */
        unsigned remaining=d->life-d->age;
        p->alpha=(uint8_t)(remaining*3>=d->life?255:255*remaining*3/d->life);
    }
}
