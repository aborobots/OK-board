#pragma once
#include <stdint.h>
#define WB_CHARGE_GPIO 39
void wb_charge_init(void);
void wb_charge_poll(int64_t now);
void wb_charge_diag_send(void);
