#pragma once
#include <stdbool.h>
#include <stdint.h>

/* A navigation click is a stationary stroke, not merely a stroke
 * that failed to reach the swipe threshold. Once moved, NEVER become a tap
 * again even if the finger returns to its starting point. */
typedef struct {
  int sx, sy, x, y, samples, max_distance2;
  int64_t started, last_down;
  bool moved;
} wb_contact_t;
static inline void wb_contact_begin(wb_contact_t *c,int x,int y,int64_t now) {
  *c=(wb_contact_t){.sx=x,.sy=y,.x=x,.y=y,.samples=1,
                    .started=now,.last_down=now};
}
static inline void wb_contact_update(wb_contact_t *c,int x,int y,int64_t now) {
  c->x=x;c->y=y;c->last_down=now;
  if(c->samples<1000000)c->samples++;
  int dx=x-c->sx,dy=y-c->sy;
  if(dx*dx+dy*dy>c->max_distance2)c->max_distance2=dx*dx+dy*dy;
  if(dx*dx+dy*dy>8*8)c->moved=true;
}
static inline bool wb_contact_is_tap(const wb_contact_t *c) {
  /* Press/release debounce belongs to the v5 sampling loop. Do not demand
   * a minimum duration/sample count here: sparse controller reports must
   * still be accepted. Movement remains latched for the entire stroke. */
  return !c->moved;
}
/* Missing reports are not necessarily finger-up. Keep the SAME stroke
 * through short I2C/controller gaps, without changing press acceptance. */
#define WB_TOUCH_RELEASE_US 120000
#define WB_TOUCH_REARM_US 220000
static inline bool wb_contact_release_ready(const wb_contact_t *c,
                                           int missing, int64_t now) {
  return missing>=2 && now-c->last_down>=WB_TOUCH_RELEASE_US;
}
static inline bool wb_contact_queued_tap_valid(unsigned event_sequence,
                                              unsigned current_sequence,
                                              bool finger_down) {
  return !finger_down && event_sequence==current_sequence;
}
