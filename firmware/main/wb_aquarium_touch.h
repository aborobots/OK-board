#pragma once
#include <stdbool.h>
#include <stdlib.h>
enum {WB_FISH_TOUCH_NONE,WB_FISH_TOUCH_TAP,WB_FISH_TOUCH_WAKE};
/* Use confirmed press + the existing sustained-release debounce. A swipe is
   consumed here; it must never become food or activate the restored page. */
static inline int wb_fish_touch_action(bool standby,bool tap_ok,bool intentional,int dx,int dy){
  if(!intentional)return WB_FISH_TOUCH_NONE;
  if(standby&&(abs(dx)>=36||abs(dy)>=36))return WB_FISH_TOUCH_WAKE;
  return tap_ok?WB_FISH_TOUCH_TAP:WB_FISH_TOUCH_NONE;
}
