#pragma once
#include <stdbool.h>
#include <stdint.h>
enum { WB_WX_UNCONFIGURED,WB_WX_OFFLINE,WB_WX_WAIT_TIME,WB_WX_LOADING,WB_WX_OK,WB_WX_ERROR,WB_WX_PAUSED };
typedef struct {
    bool configured,valid,stale;
    int status,temp,humidity,code;
    unsigned age_seconds,revision;
    char text[64],city[64];
    bool forecast_valid,air_valid;
    int low,high,forecast_code;
    uint16_t air_color;
    bool air_color_valid;
    char forecast[64],forecast_date[11],aqi[16],air_name[32],air_category[64];
    int64_t forecast_end;
} wb_weather_view_t;
typedef struct {
    uint32_t magic;
    char city[64];
    bool auto_city;
    int32_t lat100,lon100;
} wb_weather_config_t;
#define WB_WEATHER_MAGIC 0x32575851u
