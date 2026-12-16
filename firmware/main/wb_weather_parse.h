#pragma once
#include "wb_weather_types.h"
#include "cJSON.h"
#include <stddef.h>
bool wb_weather_host_valid(const char *host);
bool wb_weather_key_valid(const char *key);
bool wb_weather_config_valid(const wb_weather_config_t *c);
bool wb_weather_parse(const char *json,wb_weather_view_t *out,int64_t *observed,char sources[641]);
bool wb_weather_daily(const char *json,wb_weather_view_t *out,int64_t now);
bool wb_weather_air(const char *json,wb_weather_view_t *out);
bool wb_weather_geo(const char *json,wb_weather_config_t *location);
bool wb_weather_geoip_path(char *path,size_t capacity,unsigned language);
bool wb_weather_city_path(char *path,size_t capacity,int lat100,int lon100,unsigned language);
bool wb_weather_city_name(const char *json,char city[64]);
uint32_t wb_weather_crc32(const uint8_t *data,size_t n);
bool wb_weather_gzip_bounds(const uint8_t *data,size_t n,size_t limit,size_t *start,size_t *end,size_t *unpacked);
