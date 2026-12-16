/* Compatibility shims for shared audio diagnostics, not a chat implementation.
 * No task, model, websocket, microphone ownership, storage or heap allocation. */
#include "wb_chat.h"
#include "wb_wake.h"
#include <string.h>
void wb_chat_init(void){}
void wb_chat_page(bool active){(void)active;}
void wb_chat_ptt(bool down){(void)down;}
void wb_chat_wake(void){}
bool wb_chat_continuous(void){return false;}
void wb_chat_auto_vad(unsigned epoch,bool speech){(void)epoch;(void)speech;}
void wb_chat_retry(void){}
void wb_chat_cancel(void){}
void wb_chat_action(unsigned action){(void)action;}
void wb_chat_fault(void){}
void wb_chat_snapshot(wb_chat_view_t *out){memset(out,0,sizeof(*out));}
bool wb_chat_capturing(void){return false;}
unsigned wb_chat_epoch(void){return 0;}
bool wb_chat_feed(const int16_t *pcm,size_t count,unsigned epoch){(void)pcm;(void)count;(void)epoch;return false;}
void wb_chat_stopped(unsigned epoch){(void)epoch;}
void wb_chat_status(void){}
void wb_wake_init(void){}
void wb_wake_enable(bool enabled){(void)enabled;}
bool wb_wake_listening(void){return false;}
void wb_wake_feed(const int16_t *pcm,size_t count){(void)pcm;(void)count;}
bool wb_wake_take_event(void){return false;}
void wb_wake_status(void){}
