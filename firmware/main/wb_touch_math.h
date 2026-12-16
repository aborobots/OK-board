#pragma once
#include <math.h>
#include <stdbool.h>
typedef struct {
  float a, b, c, d, e, f;
} wb_affine_t;
static inline bool wb_affine_valid(const wb_affine_t *m) {
  return isfinite(m->a) && isfinite(m->b) && isfinite(m->c) && isfinite(m->d) &&
         isfinite(m->e) && isfinite(m->f) && fabsf(m->a) < 20 &&
         fabsf(m->b) < 20 && fabsf(m->d) < 20 && fabsf(m->e) < 20 &&
         fabsf(m->c) < 20000 && fabsf(m->f) < 20000 &&
         fabsf(m->a * m->e - m->b * m->d) > 0.00001f;
}
static inline void wb_affine_point(const wb_affine_t *m, float rx, float ry,
                                   float *x, float *y) {
  *x = m->a * rx + m->b * ry + m->c;
  *y = m->d * rx + m->e * ry + m->f;
}
static inline bool wb_affine_fit(const float raw[3][2], const int target[3][2],
                                 wb_affine_t *m) {
  double x0 = raw[0][0], x1 = raw[1][0], x2 = raw[2][0], y0 = raw[0][1],
         y1 = raw[1][1], y2 = raw[2][1];
  double det = x0 * (y1 - y2) + x1 * (y2 - y0) + x2 * (y0 - y1);
  if (fabs(det) < 100)
    return false;
  float v[6];
  for (int k = 0; k < 2; k++) {
    double z0 = target[0][k], z1 = target[1][k], z2 = target[2][k];
    v[k * 3] = (z0 * (y1 - y2) + z1 * (y2 - y0) + z2 * (y0 - y1)) / det;
    v[k * 3 + 1] = (z0 * (x2 - x1) + z1 * (x0 - x2) + z2 * (x1 - x0)) / det;
    v[k * 3 + 2] = (z0 * (x1 * y2 - x2 * y1) + z1 * (x2 * y0 - x0 * y2) +
                    z2 * (x0 * y1 - x1 * y0)) /
                   det;
  }
  *m = (wb_affine_t){v[0], v[1], v[2], v[3], v[4], v[5]};
  return wb_affine_valid(m);
}
