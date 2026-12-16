#pragma once
#include <stddef.h>
#include "wb_aquarium_logic.h"
void wb_aquarium_init(void);
void wb_aquarium_tick(bool active);
void wb_aquarium_snapshot(wb_fish_t *out);
void wb_aquarium_tap(int x,int y,bool standby);
void wb_aquarium_key(unsigned pressed);
void wb_aquarium_reset_panel(void);
bool wb_aquarium_listening(void);
bool wb_aquarium_take_splash(bool enabled);
bool wb_aquarium_splash_active(void);
void wb_aquarium_pcm(const int16_t *pcm,size_t count);
void wb_aquarium_standby(bool enabled);
void wb_aquarium_standby_toggle(void);
void wb_aquarium_exit(void);
