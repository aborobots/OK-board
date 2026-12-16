#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

/* 2026-11-30 board: GPIO38 -> NS4168 CTRL, R9 = 10k to GND.
 * The external pull-down, not application code, provides ROM/BOOT shutdown. */
#define WB_AMP_CTRL_GPIO 38
#define WB_AMP_DRAIN_US 80000
static inline bool wb_amp_should_mute(bool recording,bool local_mic,int volume,int64_t now,int64_t last_audio) {
    return recording || local_mic || volume<=0 || now-last_audio>WB_AMP_DRAIN_US;
}
esp_err_t wb_amp_init(void);
void wb_amp_stream_ready(bool ready);
esp_err_t wb_amp_output(bool audible);
/* Panic context: no locks, heap, GPIO driver or flash-resident code. */
void wb_amp_emergency_off(void);
