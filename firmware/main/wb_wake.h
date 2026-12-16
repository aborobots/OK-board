#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
void wb_wake_init(void);
void wb_wake_enable(bool enabled);
bool wb_wake_listening(void);
void wb_wake_feed(const int16_t *pcm,size_t count);
bool wb_wake_take_event(void);
void wb_wake_status(void);
