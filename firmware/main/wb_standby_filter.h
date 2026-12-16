#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
typedef struct {int direction;unsigned samples;int64_t since;} wb_standby_axis_filter_t;
/* ADC samples arrive every ~5ms. A single spike must neither reset the idle
 * timer nor wake the clock. A deliberate short nudge still wakes in 40ms. */
static inline bool wb_standby_axis_active(wb_standby_axis_filter_t *f,
                                         bool valid,int x,int y,int64_t now) {
    int direction=0;
    if(valid && (abs(x)>=30 || abs(y)>=30))
        direction=abs(x)>=abs(y)?(x>0?1:2):(y>0?3:4);
    if(!direction){*f=(wb_standby_axis_filter_t){0};return false;}
    if(f->direction!=direction){*f=(wb_standby_axis_filter_t){direction,1,now};return false;}
    if(f->samples<100)f->samples++;
    return f->samples>=5 && now-f->since>=40000;
}
static inline bool wb_standby_touch_confirmed(unsigned samples,int64_t started,int64_t last) {
    return samples>=3 && last-started>=24000;
}
#define WB_CLOCK_DIGIT_TOP 36
static inline int wb_clock_digit_height(bool preview) {
    /* Preview keeps its existing 38px exit strip; standby fills to y=165. */
    return preview?94:130;
}
