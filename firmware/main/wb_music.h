#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#define WB_MUSIC_STYLE_COUNT 2
#define WB_MUSIC_DROPS 96
typedef struct {uint16_t x;uint8_t height,alpha;int8_t tail;} wb_music_drop_view_t;
typedef struct {uint8_t crest[64],echo[64],count;wb_music_drop_view_t drops[WB_MUSIC_DROPS];} wb_music_water_view_t;
typedef struct {uint8_t level[64],peak[64];bool ready,active;unsigned revision;wb_music_water_view_t water;} wb_music_view_t;
void wb_music_init(void);
void wb_music_enable(bool on);
bool wb_music_listening(void);
void wb_music_feed(const int16_t *pcm,size_t n);
void wb_music_snapshot(wb_music_view_t *out);
