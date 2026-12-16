#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef struct {unsigned stage,percent,received,size,request;char error[40],version[32];bool available,online,pending;} wb_ota_view_t;
enum {WB_OTA_IDLE,WB_OTA_CHECKING,WB_OTA_RECEIVING,WB_OTA_VERIFYING,WB_OTA_REBOOTING,WB_OTA_FAILED};
void wb_ota_init(void);
bool wb_ota_busy(void);
bool wb_ota_command(const char *json);
void wb_ota_snapshot(wb_ota_view_t *out);
void wb_ota_display_ready(void);
void wb_ota_ui_ready(void);
void wb_ota_input_ready(void);
