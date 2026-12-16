#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
typedef struct {bool active,ready,signal;int level;} wb_blow_view_t;
void wb_blow_enable(bool on);
bool wb_blow_listening(void);
void wb_blow_feed(const int16_t *pcm,size_t n);
wb_blow_view_t wb_blow_snapshot(void);
