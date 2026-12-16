#pragma once
#include "wb_agent_input.h"
#include <stdint.h>
enum { WB_JOY_ARROWS,WB_JOY_MOUSE,WB_JOY_CUSTOM,WB_JOY_SCROLL,WB_JOY_DISABLED };
typedef struct {uint8_t mod,key;} wb_joy_key_t;
typedef struct {
    uint8_t version,mode,speed,agent_only,click;
    wb_joy_key_t keys[5]; /* up,down,left,right,centre */
} wb_joy_config_t;
static inline wb_joy_config_t wb_joy_default(void) {
    return (wb_joy_config_t){.version=2,.speed=4,.agent_only=0,.click=1,.keys={{0,0x52},{0,0x51},{0,0x50},{0,0x4f},{0,0}}};
}
static inline bool wb_joy_valid(const wb_joy_config_t *c) {
    if((c->version!=1&&c->version!=2)||c->mode>WB_JOY_DISABLED||c->speed<1||c->speed>10||c->agent_only>1||c->click>3)return false;
    for(int i=0;i<5;i++)if(c->keys[i].key>0xe7)return false;
    return true;
}
typedef struct {wb_agent_nav_t nav;bool armed,button_armed;int64_t last_mouse;} wb_joy_model_t;
typedef struct {wb_joy_key_t direction,centre;int8_t dx,dy,wheel;uint8_t buttons;} wb_joy_output_t;
static inline int wb_joy_delta(int v,int speed) {
    int n=wb_agent_abs(v)-20;if(n<=0)return 0;if(n>80)n=80;
    int step=1+n*n*speed/4800;return v<0?-step:step;
}
static inline wb_joy_output_t wb_joy_update(wb_joy_model_t *m,const wb_joy_config_t *c,bool enabled,bool valid,int x,int y,bool pressed,int64_t now) {
    wb_joy_output_t o={0};
    if(!enabled||!valid||c->mode==WB_JOY_DISABLED){memset(m,0,sizeof(*m));return o;}
    if(!pressed)m->button_armed=true;
    uint8_t key=wb_agent_nav_update(&m->nav,true,true,x,y,now);
    if(wb_agent_abs(x)<=20&&wb_agent_abs(y)<=20)m->armed=true;
    if(!m->armed)return o; /* entry/mode changes must first return to centre */
    if(c->mode==WB_JOY_ARROWS||c->mode==WB_JOY_CUSTOM) {
        int slot=key==WB_AGENT_UP?0:key==WB_AGENT_DOWN?1:key==WB_AGENT_LEFT?2:key==WB_AGENT_RIGHT?3:-1;
        if(slot>=0)o.direction=c->mode==WB_JOY_ARROWS?(wb_joy_key_t){0,key}:c->keys[slot];
        if(pressed&&m->button_armed)o.centre=c->keys[4];
    } else {
        if(pressed&&m->button_armed)o.buttons=c->click==1?1:c->click==2?2:c->click==3?4:0;
        if(now-m->last_mouse>=(c->mode==WB_JOY_SCROLL?90000:20000)) {
            m->last_mouse=now;
            if(c->mode==WB_JOY_MOUSE){o.dx=wb_joy_delta(x,c->speed);o.dy=wb_joy_delta(y,c->speed);}
            else if(wb_agent_abs(y)>35)o.wheel=y<0?1:-1;
        }
    }
    return o;
}
void wb_joystick_init(void);
unsigned wb_joystick_config(wb_joy_config_t *out);
struct cJSON;
void wb_joystick_command(const struct cJSON *root);
