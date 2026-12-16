#pragma once
#include <stdbool.h>
#include <stdint.h>
/* Both queued PCM and detection results are invalid after a page/session
 * transition, even if the standby detector has already been re-enabled. */
static inline bool wb_wake_accept(bool ready,bool enabled,bool latched,
                                  unsigned queued_epoch,unsigned current_epoch){
    return ready&&enabled&&!latched&&queued_epoch==current_epoch;
}
/* Reset recurrent history through ordinary silent inference, not the ESP-SR
 * 2.4.7 WN9 clean callback (it walks 9 entries in a 6-entry queue array). */
static inline bool wb_wake_warm_step(unsigned *remaining,unsigned samples){
    if(!*remaining)return false;
    *remaining=*remaining>samples?*remaining-samples:0;
    return true;
}
/* Page constants are supplied by wb.h before including this pure policy. */
static inline bool wb_wake_page_allowed(int page,bool preview,bool calibration,
                                      bool recording,bool pairing,int64_t idle_us){
    return !calibration&&!recording&&!pairing&&idle_us>=500000&&
           (page==WB_HOME||page==WB_CHAT||(page==WB_CLOCK_FACE&&!preview));
}
typedef struct {unsigned frames,voice_frames,silent_frames;bool heard;} wb_turn_vad_t;
/* Each decision represents exactly 20 ms. Require 60 ms of voice, then 1 s
 * silence. End an empty turn at 12 s; never record a single turn over 30 s. */
static inline int wb_turn_vad_step(wb_turn_vad_t *v,bool speech){
    v->frames++;
    if(speech){v->voice_frames++;v->silent_frames=0;}else v->silent_frames++;
    if(v->voice_frames>=3)v->heard=true;
    if(v->heard&&(v->silent_frames>=50||v->frames>=1500))return 1;
    if(!v->heard&&v->frames>=600)return -1;
    return 0;
}
