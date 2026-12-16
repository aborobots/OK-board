#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
/* OK board Link v1 UUIDs: 9e7a0001/2/3-6ac7-4f74-8c43-2b760e653b91.
 * Service, RX write-with-response, TX notifications. UTF-8 JSON lines,5999B max.
 * Both directions require an authenticated, encrypted existing HID bond. */
esp_err_t wb_ble_link_init(void);
bool wb_ble_link_ready(void);
uint32_t wb_ble_link_epoch(void);
bool wb_ble_link_send(const char *line,uint32_t epoch);
void wb_ble_link_close(void);
