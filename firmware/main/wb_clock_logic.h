#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#define WB_CLOCK_THEME_COUNT 6
#define WB_CLOCK_C3_THEME 5 /* Append only: keep all five existing theme IDs. */
/* One eight-theme picker, with the existing persisted fields left intact.
 * Old clock/music selections therefore survive an application-only upgrade. */
#define WB_CLOCK_CHOICE_COUNT (WB_CLOCK_THEME_COUNT+2)
typedef struct {unsigned theme,kind,style;} wb_clock_choice_t;
static inline unsigned wb_clock_choice_index(wb_clock_choice_t c) {
  return c.kind==1?WB_CLOCK_THEME_COUNT+(c.style<2?c.style:0):
      (c.theme<WB_CLOCK_THEME_COUNT?c.theme:0);
}
static inline wb_clock_choice_t wb_clock_choice_select(wb_clock_choice_t c,unsigned choice) {
  if(c.theme>=WB_CLOCK_THEME_COUNT)c.theme=0;
  if(c.style>=2)c.style=0;
  if(choice>=WB_CLOCK_CHOICE_COUNT)choice=0;
  if(choice<WB_CLOCK_THEME_COUNT){c.kind=0;c.theme=choice;}
  else {c.kind=1;c.style=choice-WB_CLOCK_THEME_COUNT;}
  return c;
}
static inline wb_clock_choice_t wb_clock_choice_next(wb_clock_choice_t c) {
  return wb_clock_choice_select(c,(wb_clock_choice_index(c)+1)%WB_CLOCK_CHOICE_COUNT);
}
#define WB_CLOCK_MATTE_BG 0x0000 /* Black background shared by page and digit compositor. */
#define WB_CLOCK_EXIT_X 400
#define WB_CLOCK_EXIT_Y 132
#define WB_CLOCK_EXIT_W 148
#define WB_CLOCK_EXIT_H 38
#define WB_CLOCK_PREVIEW_X 420
#define WB_CLOCK_PREVIEW_Y 138
#define WB_CLOCK_PREVIEW_W 128
#define WB_CLOCK_PREVIEW_H 32
static inline bool wb_clock_preview_hit(int x,int y) {
  return x>=WB_CLOCK_PREVIEW_X&&x<WB_CLOCK_PREVIEW_X+WB_CLOCK_PREVIEW_W&&
      y>=WB_CLOCK_PREVIEW_Y&&y<WB_CLOCK_PREVIEW_Y+WB_CLOCK_PREVIEW_H;
}
static inline bool wb_clock_preview_stroke(int sx,int sy,int ex,int ey,int distance2) {
  /* A safe preview button tolerates jitter, but a dragged-out-and-back stroke
   * cannot become a tap. The stricter home/app anti-confirm rule is unchanged. */
  return distance2<=18*18&&wb_clock_preview_hit(sx,sy)&&wb_clock_preview_hit(ex,ey);
}
static inline bool wb_clock_preview_exit_ready(bool preview,int64_t now,int64_t entered) {
  return !preview||now-entered>=250000;
}
static inline bool wb_clock_preview_exit_hit(int x,int y) {
  return x>=WB_CLOCK_EXIT_X && x<WB_CLOCK_EXIT_X+WB_CLOCK_EXIT_W &&
         y>=WB_CLOCK_EXIT_Y && y<WB_CLOCK_EXIT_Y+WB_CLOCK_EXIT_H;
}
static inline bool wb_clock_preview_exit_stroke(int sx,int sy,int ex,int ey,int distance2) {
  return distance2<=22*22&&wb_clock_preview_exit_hit(sx,sy)&&wb_clock_preview_exit_hit(ex,ey);
}
static inline bool wb_clock_touch_exits(bool preview,int x,int y,bool moved) {
  return !moved && (!preview || wb_clock_preview_exit_hit(x,y));
}
static inline uint16_t wb_clock_matte_pixel(uint16_t src,unsigned alpha) {
  if(!alpha) return src;
  if(alpha>=15) return WB_CLOCK_MATTE_BG;
  int a=(int)alpha;
  /* Remove the original white matte before compositing black; retain highlights. */
  int r=(src>>11)-(31*a+7)/15;
  int g=((src>>5)&63)-(63*a+7)/15;
  int b=(src&31)-(31*a+7)/15;
  if(r<0)r=0;
  if(g<0)g=0;
  if(b<0)b=0;
  return (uint16_t)((r<<11)|(g<<5)|b);
}
static inline bool wb_clock_timeout_valid(unsigned seconds) {
  return seconds==30 || seconds==60 || seconds==120 || seconds==300;
}
static inline unsigned wb_clock_next_timeout(unsigned seconds) {
  return seconds==30?60:seconds==60?120:seconds==120?300:30;
}
static inline bool wb_clock_due(bool enabled,unsigned seconds,int64_t idle_us,bool busy) {
  return enabled && wb_clock_timeout_valid(seconds) && !busy &&
         idle_us>=(int64_t)seconds*1000000;
}
static inline bool wb_clock_hardware_active(int x,int y,unsigned buttons,unsigned old_buttons) {
  return buttons || buttons!=old_buttons || abs(x)>700 || abs(y)>700;
}
static inline bool wb_clock_wake_input(unsigned buttons,bool valid,int x_percent,int y_percent) {
  return buttons || (valid && (abs(x_percent)>=25 || abs(y_percent)>=25));
}
typedef struct {bool held;} wb_clock_input_guard_t;
static inline bool wb_clock_consume_input(wb_clock_input_guard_t *s,bool woke,
                                        unsigned buttons,bool valid,int x,int y) {
  if(woke)s->held=true;
  if(!s->held)return false;
  // Consume the whole wake stroke, including its release. A missing ADC read
  // is not proof that the stick has returned to centre.
  if(!buttons && valid && abs(x)<=20 && abs(y)<=20)s->held=false;
  return true;
}
static inline int wb_clock_setting_hit(int x,int y) {
  if(wb_clock_preview_hit(x,y))return 3;
  if(x<12 || x>=548) return -1;
  if(y>=34 && y<64) return 0;
  if(y>=70 && y<100) return 1;
  if(y>=106 && y<136) return 2;
  return -1;
}
