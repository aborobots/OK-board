#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
enum { XZ_OFF, XZ_WIFI, XZ_CONNECTING, XZ_ACTIVATE, XZ_READY, XZ_LISTENING,
       XZ_THINKING, XZ_SPEAKING, XZ_ERROR };
typedef struct {
    int state, error;
    unsigned tx_frames, rx_frames;
    bool continuous;
    char code[24];
    unsigned subtitle_revision, subtitle_age_ms;
    char user_text[256], assistant_text[512];
    unsigned emotion, emotion_revision, fun_kind, fun_age_ms;
    bool fun_active;
} wb_chat_view_t;
void wb_chat_init(void);
void wb_chat_page(bool active);
void wb_chat_ptt(bool down);
void wb_chat_wake(void);
bool wb_chat_continuous(void);
void wb_chat_auto_vad(unsigned epoch,bool speech);
void wb_chat_retry(void);
void wb_chat_cancel(void);
void wb_chat_action(unsigned action); /* 0=end, 1=play expression, 2=interrupt/wake */
void wb_chat_fault(void);
void wb_chat_snapshot(wb_chat_view_t *out);
bool wb_chat_capturing(void);
unsigned wb_chat_epoch(void);
bool wb_chat_feed(const int16_t *pcm,size_t count,unsigned epoch);
void wb_chat_stopped(unsigned epoch);
void wb_chat_status(void);
