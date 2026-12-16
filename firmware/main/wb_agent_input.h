#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
enum { WB_AGENT_BACKSPACE=0x2a, WB_AGENT_ENTER=0x28,
       WB_AGENT_RIGHT=0x4f, WB_AGENT_LEFT=0x50, WB_AGENT_DOWN=0x51, WB_AGENT_UP=0x52 };
static inline uint8_t wb_agent_keycode(unsigned key) {
    return key==0?WB_AGENT_BACKSPACE:key==2?WB_AGENT_ENTER:0;
}
static inline void wb_agent_keys(uint8_t keys[6],unsigned physical,unsigned tapped,uint8_t arrow) {
    memset(keys,0,6);unsigned n=0,bits=physical|tapped;
    if(bits&1u)keys[n++]=WB_AGENT_BACKSPACE;
    if(bits&4u)keys[n++]=WB_AGENT_ENTER;
    if(arrow>=WB_AGENT_RIGHT && arrow<=WB_AGENT_UP)keys[n++]=arrow;
}
/* The existing corrected axis convention is retained: x+ right, y+ down. */
static inline int wb_agent_axis_percent(int raw,int center) {
    int d=center-raw,span=d>=0?center:4095-center;
    if(span<256 || raw<0 || raw>4095)return 0;
    int p=d*100/span;return p>100?100:p< -100?-100:p;
}
typedef struct {
    bool armed,fast;
    uint8_t direction,candidate,pulse;
    int64_t candidate_since,fast_since,last_repeat,pulse_until;
} wb_agent_nav_t;
static inline int wb_agent_abs(int n){return n<0?-n:n;}
static inline uint8_t wb_agent_direction(uint8_t old,int x,int y) {
    int ax=wb_agent_abs(x),ay=wb_agent_abs(y);
    uint8_t horizontal=x<0?WB_AGENT_LEFT:WB_AGENT_RIGHT;
    uint8_t vertical=y<0?WB_AGENT_UP:WB_AGENT_DOWN;
    if(old==horizontal && ax>20 && !(ay>=35 && ay>ax+12))return horizontal;
    if(old==vertical && ay>20 && !(ax>=35 && ax>ay+12))return vertical;
    if(ax<35 && ay<35)return 0;
    return ax>=ay?horizontal:vertical;
}
/* Short nudges generate one 20 ms key pulse, independent of OS typematic.
 * Holding an engaged direction for 450 ms starts 60 ms pulses. Do not assume
 * a mechanical joystick reaches 85% of the ADC's theoretical full range.
 * Centre <=20% rearms; 35% engages, with 10 ms direction debounce. */
static inline uint8_t wb_agent_nav_update(wb_agent_nav_t *s,bool enabled,bool valid,int x,int y,int64_t now) {
    if(!enabled || !valid){memset(s,0,sizeof(*s));return 0;}
    if(!s->armed) {
        if(wb_agent_abs(x)<=20 && wb_agent_abs(y)<=20)s->armed=true;
        return 0;
    }
    if(now>=s->pulse_until)s->pulse=0;
    uint8_t next=wb_agent_direction(s->direction,x,y);
    if(!next) {
        s->direction=s->candidate=s->pulse=0;s->fast=false;
        return 0;
    }
    if(next!=s->candidate){s->candidate=next;s->candidate_since=now;}
    if(next!=s->direction) {
        s->fast=false;
        if(now-s->candidate_since<10000)return s->pulse;
        s->direction=next;s->pulse=next;s->pulse_until=now+20000;s->last_repeat=now;
    }
    if(!s->fast){s->fast=true;s->fast_since=now;}
    if(s->fast && now-s->fast_since>=450000 && now-s->last_repeat>=60000) {
        s->pulse=next;s->pulse_until=now+20000;s->last_repeat=now;
    }
    return s->pulse;
}
