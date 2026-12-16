#pragma once
#include <stdbool.h>
#include <stdint.h>
enum { WB_LEVEL_BRIGHTNESS, WB_LEVEL_VOLUME, WB_LEVEL_MATRIX, WB_LEVEL_COUNT };
#define WB_BRIGHTNESS_MIN 5
#define WB_SLIDER_SPAN 140
static inline int wb_level_clamp(int kind,int value) {
    int min=kind==WB_LEVEL_BRIGHTNESS?WB_BRIGHTNESS_MIN:0;
    return value<min?min:value>100?100:value;
}
static inline int wb_slider_hit(int x,int y) {
    if(y<82 || y>=132)return -1;
    for(int kind=0;kind<WB_LEVEL_COUNT;kind++)if(x>=12+kind*183&&x<182+kind*183)return kind;
    return -1;
}
static inline int wb_slider_left(int kind) {return 26+kind*183;}
static inline int wb_slider_value(int kind,int x) {
    int min=kind==WB_LEVEL_BRIGHTNESS?WB_BRIGHTNESS_MIN:0;
    int pos=x-wb_slider_left(kind);if(pos<0)pos=0;if(pos>WB_SLIDER_SPAN)pos=WB_SLIDER_SPAN;
    return min+(pos*(100-min)+WB_SLIDER_SPAN/2)/WB_SLIDER_SPAN;
}
static inline int wb_slider_thumb(int kind,int value) {
    int min=kind==WB_LEVEL_BRIGHTNESS?WB_BRIGHTNESS_MIN:0;
    return wb_slider_left(kind)+(wb_level_clamp(kind,value)-min)*WB_SLIDER_SPAN/(100-min);
}
static inline int wb_settings_choice(int x,int y) {
    if(y<34 || y>=78)return -1;
    if(x>=12 && x<182)return 0;
    if(x>=195 && x<365)return 1;
    if(x>=378 && x<548)return 3;
    return -1;
}
static inline int16_t wb_pcm_gain(int16_t sample,int gain_q15) {
    if(gain_q15<0)gain_q15=0;
    if(gain_q15>32768)gain_q15=32768;
    return (int16_t)((int32_t)sample*gain_q15/32768);
}
