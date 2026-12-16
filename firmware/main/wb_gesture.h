#pragma once
#include <stdlib.h>
#include "wb_agent_layout.h"
static inline int wb_swipe_delta(int dx, int dy) {
  return abs(dx) >= 36 && abs(dx) * 10 > abs(dy) * 14 ? (dx < 0 ? 1 : -1) : 0;
}
static inline int wb_carousel_hit(int x, int y) {
  if(x>=118 && x<442 && y>=28 && y<152) return 1;
  if(y>=60 && y<156) {
    if(x>=12 && x<104) return 0;
    if(x>=456 && x<548) return 2;
  }
  return -1;
}
static inline int wb_agent_hit(int x,int y) {
  if(y<WB_AGENT_BUTTON_Y || y>=WB_AGENT_BUTTON_Y+WB_AGENT_BUTTON_H) return -1;
  for(int i=0;i<3;i++)
    if(x>=wb_agent_button_x(i) && x<wb_agent_button_x(i)+WB_AGENT_BUTTON_W)return i;
  return -1;
}
