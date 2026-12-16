#pragma once
#include <stdbool.h>
#include <stdint.h>
enum { WB_WIFI_OFF, WB_WIFI_STARTING, WB_WIFI_AP, WB_WIFI_CONNECTING,
       WB_WIFI_CONNECTED, WB_WIFI_FAILED, WB_WIFI_EXPIRED };
typedef struct {
    int status;
    bool active, online;
    unsigned request_id;
    bool reboot_pending;
    char ssid[33], password[17]; /* Setup hotspot only; never the home password. */
} wb_wifi_state_t;
void wb_wifi_init(void);
void wb_wifi_setup(bool open);
bool wb_wifi_join(const char *ssid,const char *pass,unsigned request_id);
void wb_wifi_snapshot(wb_wifi_state_t *out);
