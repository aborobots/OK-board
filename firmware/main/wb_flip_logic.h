#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#define WB_FLIP_DURATION_MS 520u
typedef struct {
    bool visible,preview,valid;
    unsigned from,to;
    uint32_t preview_start,started;
} wb_flip_t;
/* No animation on entry, clock sync jumps or invalid time. Only consecutive
 * seconds flip. Preview has its own clock and never changes system time. */
static inline void wb_flip_update(wb_flip_t *f,bool visible,bool preview,bool valid,
                                  unsigned seconds,uint32_t ms) {
    if(!visible){memset(f,0,sizeof(*f));return;}
    bool entering=!f->visible || f->preview!=preview;
    if(entering)f->preview_start=ms;
    seconds=preview?(45296u+(uint32_t)(ms-f->preview_start)/1000)%86400:seconds%86400;
    valid=preview||valid;
    if(entering || !valid || !f->valid) {
        f->from=f->to=seconds;f->started=ms;
    } else if(seconds!=f->to) {
        f->from=seconds==(f->to+1)%86400?f->to:seconds;
        f->to=seconds;f->started=ms;
    }
    f->visible=true;f->preview=preview;f->valid=valid;
}
static inline unsigned wb_flip_elapsed(const wb_flip_t *f,uint32_t ms) {
    unsigned elapsed=(uint32_t)(ms-f->started);
    return !f->valid || f->from==f->to || elapsed>=WB_FLIP_DURATION_MS?WB_FLIP_DURATION_MS:elapsed;
}
static inline void wb_flip_digits(unsigned seconds,int digits[6]) {
    unsigned hour=seconds/3600%24,minute=seconds/60%60,second=seconds%60;
    digits[0]=hour/10;digits[1]=hour%10;digits[2]=minute/10;
    digits[3]=minute%10;digits[4]=second/10;digits[5]=second%10;
}
