#pragma once
#include <stdbool.h>
/* Shared geometry: large enough to tap, separate from the central card. */
enum { WB_MODE_X=8, WB_MODE_GAP=50, WB_MODE_W=44, WB_MODE_Y=2, WB_MODE_H=28 };
static inline int wb_connection_hit(int x,int y,bool moved) {
  if(moved || y<0 || y>=32)return 0;
  if(x>=4 && x<54)return 1;
  if(x>=54 && x<106)return 2;
  return 0;
}
