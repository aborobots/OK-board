#pragma once
#include "wb.h"
/* Temporary page bindings; never replace the user's saved NVS mappings. */
static inline bool wb_edit_page(int page) { return page==WB_AGENT || page==WB_VOICE; }
static inline bool wb_input_joy_allowed(int page,bool calibration,bool editor_only) {
    return !calibration && page!=WB_GAME && page!=WB_CHAT && page!=WB_CLOCK_FACE && page!=WB_AQUARIUM_FACE &&
           (!editor_only || wb_edit_page(page));
}
static inline int wb_voice_hit(int x,int y) {
    if(y<77||y>=142)return -1;
    if(x>=12&&x<90)return 0;
    if(x>=102&&x<458)return 1;
    if(x>=470&&x<548)return 2;
    return -1;
}
