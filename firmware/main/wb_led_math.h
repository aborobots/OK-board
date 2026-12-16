#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#define WB_LED_WIDTH 10
#define WB_LED_HEIGHT 16
#define WB_LED_PIXELS 160
#define WB_LED_KEYS 3
#define WB_LED_COUNT 163
#define WB_LED_RGB_BYTES 480
/* Firmware-owned safety policy, not writable through USB/BLE commands.
 * Conservative average-current model: 20mA/channel + 1mA/LED idle.
 * NOT a measured rail current or a hardware over-current guarantee. */
#define WB_LED_PWM_CAP 63
#define WB_LED_BUDGET_MA 350
#define WB_LED_IDLE_MA WB_LED_COUNT
#define WB_LED_CHANNEL_MA 20
typedef struct {unsigned estimate_ma;bool limited;} wb_led_power_t;
static inline int wb_led_index(int x,int y) {
  if(x<0||x>=WB_LED_WIDTH||y<0||y>=WB_LED_HEIGHT)return -1;
  return WB_LED_KEYS+y*WB_LED_WIDTH+((y&1)?WB_LED_WIDTH-1-x:x);
}
static inline uint32_t wb_led_hash(const uint8_t *rgb,unsigned brightness) {
  uint32_t h=2166136261u;
  for(int i=0;i<WB_LED_RGB_BYTES;i++)h=(h^rgb[i])*16777619u;
  return (h^(uint8_t)brightness)*16777619u;
}
static inline unsigned wb_led_estimate(const uint8_t *rgb) {
  unsigned sum=0;for(int i=0;i<WB_LED_COUNT*3;i++)sum+=rgb[i];
  return WB_LED_IDLE_MA+(sum*WB_LED_CHANNEL_MA+254)/255;
}
static inline wb_led_power_t wb_led_compose(const uint8_t *matrix,const uint8_t *keys,
                                            unsigned brightness,uint8_t *wire_rgb) {
  if(brightness>100)brightness=100;
  /* Reserved key slots never consume matrix pixels. Separate effects may fill
   * keys; they pass through the same final limiter and cannot bypass it. */
  for(int i=0;i<9;i++)wire_rgb[i]=(unsigned)keys[i]*WB_LED_PWM_CAP/255;
  for(int y=0;y<WB_LED_HEIGHT;y++)for(int x=0;x<WB_LED_WIDTH;x++)
    for(int c=0;c<3;c++)wire_rgb[wb_led_index(x,y)*3+c]=
      (uint32_t)matrix[(y*WB_LED_WIDTH+x)*3+c]*brightness*WB_LED_PWM_CAP/(100*255);
  unsigned sum=0;for(int i=0;i<WB_LED_COUNT*3;i++)sum+=wire_rgb[i];
  const unsigned allowance=(WB_LED_BUDGET_MA-WB_LED_IDLE_MA)*255/WB_LED_CHANNEL_MA;
  bool limited=sum>allowance;
  if(limited)for(int i=0;i<WB_LED_COUNT*3;i++)wire_rgb[i]=(uint32_t)wire_rgb[i]*allowance/sum;
  return (wb_led_power_t){wb_led_estimate(wire_rgb),limited};
}
