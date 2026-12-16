#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef struct {bool ready;int64_t ready_at;} wb_display_start_t;
static inline void wb_display_first_frame(wb_display_start_t *s,bool success,int64_t now) {
    if(success&&!s->ready){s->ready=true;s->ready_at=now;}
}
static inline int wb_display_start_level(const wb_display_start_t *s,int desired,int64_t now) {
    /* Let the panel scan the complete first UI frame while the LEDs stay off. */
    if(!s->ready||now-s->ready_at<100000)return 0;
    return desired<0?0:desired>100?100:desired;
}
