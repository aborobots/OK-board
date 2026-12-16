#pragma once
#include <stdint.h>

typedef struct { int from; int64_t started; } wb_motion_t;
/* Fixed wall-clock duration: never depends on how often the loop happens
 * to run. Cubic ease-out ends exactly at zero, including the final repaint. */
static inline int wb_motion_at_duration(const wb_motion_t *m, int64_t now,int64_t duration) {
  int64_t elapsed = now - m->started;
  if (elapsed <= 0) return m->from;
  if (elapsed >= duration) return 0;
  int64_t remaining = (duration - elapsed) * 1024 / duration;
  return (int)((int64_t)m->from * remaining * remaining * remaining /
               (1024LL * 1024 * 1024));
}
static inline int wb_motion_at(const wb_motion_t *m,int64_t now) {
  return wb_motion_at_duration(m,now,240000);
}
static inline int wb_apps_motion_at(const wb_motion_t *m,int64_t now) {
  /* Only recover an overscrolled edge; interior releases have from == 0. */
  return wb_motion_at_duration(m,now,200000);
}
