#pragma once

/* Numeric-only crash breadcrumbs. No audio, text, credentials or flash writes. */
enum {
    WB_DIAG_IDLE = 1,
    WB_DIAG_CHAT_ENTER = 10,
    WB_DIAG_CHAT_CLEANUP = 11,
    WB_DIAG_CHAT_WIFI = 12,
    WB_DIAG_HTTPS_INIT = 20,
    WB_DIAG_HTTPS_OPEN = 21,
    WB_DIAG_HTTPS_WRITE = 22,
    WB_DIAG_HTTPS_HEADERS = 23,
    WB_DIAG_HTTPS_READ = 24,
    WB_DIAG_HTTPS_CLOSE = 25,
    WB_DIAG_OTA_PARSE = 26,
    WB_DIAG_ACTIVATION = 27,
    WB_DIAG_MQTT_START = 30,
    WB_DIAG_WS_START = 31,
    WB_DIAG_HELLO = 32,
    WB_DIAG_DECODER = 33,
    WB_DIAG_READY = 34,
    WB_DIAG_ENCODER = 40,
    WB_DIAG_CAPTURE = 41,
    WB_DIAG_ENCODE = 42,
    WB_DIAG_DECODE = 43,
    WB_DIAG_LED_OPEN = 100,
    WB_DIAG_LED_WRITE = 101,
    WB_DIAG_LED_COMMIT = 102,
    WB_DIAG_LED_SAVED = 103,
    WB_DIAG_LED_OUTPUT = 104,
    WB_DIAG_LED_DONE = 105,
    WB_DIAG_LED_OUTPUT_FAILED = 106,
};
void wb_diag_init(void);
void wb_diag_stage(unsigned stage);
void wb_diag_send(void);
void wb_diag_display_error(unsigned error);
