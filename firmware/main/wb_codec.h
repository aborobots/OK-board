#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
bool wb_codec_init(void);
bool wb_codec_open_encoder(void);
bool wb_codec_open_voice(void);
void wb_codec_close_voice(void);
bool wb_codec_encode_voice(const int16_t *pcm,size_t samples,uint8_t *out,size_t capacity,size_t *written);
bool wb_codec_open_decoder(int rate);
void wb_codec_close(void);
bool wb_codec_encode(const int16_t *pcm,size_t samples,uint8_t *out,size_t capacity,size_t *written);
bool wb_codec_decode(const uint8_t *packet,size_t bytes,int16_t *out,size_t capacity,size_t *samples);
unsigned wb_codec_stack_min(void);
int wb_codec_last_error(void);
