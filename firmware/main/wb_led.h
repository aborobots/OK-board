#pragma once
#include <stdbool.h>
#include "esp_err.h"
#include "cJSON.h"
#include "wb_led_fx.h"
esp_err_t wb_led_init(void);
bool wb_led_ready(void);
void wb_led_command(const cJSON *root);
void wb_led_snapshot(wb_led_view_t *out);
void wb_led_matrix_level_set(int value,bool released);
void wb_led_control(int action);
void wb_led_buttons(unsigned buttons);
void wb_led_agent_state(bool active,bool helper,unsigned state,bool recording);
void wb_led_agent_confirm(void);
