#pragma once
#include "wb_chat.h"
/* Manual hold events cannot silently change an already latched conversation. */
static inline bool wb_chat_manual_allowed(bool active,bool continuous){
    return active&&!continuous;
}
static inline bool wb_chat_start_due(bool active,bool continuous,bool held,
        bool capturing,bool stopping,bool answer,bool playback_idle,
        int64_t now,int64_t next){
    return active&&!capturing&&!stopping&&!answer&&playback_idle&&
           (continuous?now>=next:held);
}
static inline bool wb_chat_idle_wake(const wb_chat_view_t *v){
    return !v->continuous&&v->state!=XZ_LISTENING&&v->state!=XZ_THINKING&&
           v->state!=XZ_SPEAKING;
}
/* Only these three controls are drawn. Keep the former Wi-Fi/retry region
 * inert; networking remains available in Settings. */
#define WB_CHAT_BUTTON_COUNT 3
#define WB_CHAT_BUTTON_Y 141
#define WB_CHAT_BUTTON_H 29
static inline int wb_chat_button_x(unsigned i){
    const int xs[WB_CHAT_BUTTON_COUNT]={12,140,264};return i<WB_CHAT_BUTTON_COUNT?xs[i]:-1;
}
static inline int wb_chat_button_w(unsigned i){
    const int widths[WB_CHAT_BUTTON_COUNT]={120,116,126};return i<WB_CHAT_BUTTON_COUNT?widths[i]:0;
}
/* Shared by renderer and input. The transcript itself never starts a mic. */
static inline int wb_chat_button_at(int x,int y){
    if(x>=402&&x<548&&y>=34&&y<137)return 1; /* Touch the face to play. */
    if(y<WB_CHAT_BUTTON_Y||y>=WB_CHAT_BUTTON_Y+WB_CHAT_BUTTON_H)return -1;
    for(unsigned i=0;i<WB_CHAT_BUTTON_COUNT;i++)
        if(x>=wb_chat_button_x(i)&&x<wb_chat_button_x(i)+wb_chat_button_w(i))return (int)i;
    return -1;
}
