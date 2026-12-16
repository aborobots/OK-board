#pragma once
#include "wb_weather_types.h"
#include "cJSON.h"
void wb_weather_init(void);
void wb_weather_ui(bool allowed,unsigned language);
void wb_weather_snapshot(wb_weather_view_t *out);
void wb_weather_command(const cJSON *root);
