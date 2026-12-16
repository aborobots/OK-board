#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
bool wb_voice_wire_start(void);
bool wb_voice_wire_feed(const int16_t *pcm,size_t samples);
bool wb_voice_wire_finish(void);
void wb_voice_wire_abort(void);
bool wb_voice_wire_alive(void);
void wb_voice_wire_cancel(unsigned id);
