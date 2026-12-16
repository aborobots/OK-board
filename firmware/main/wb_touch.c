#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "wb.h"
#include "wb_touch_math.h"
#include <stdlib.h>
#include <string.h>

typedef struct {
  unsigned magic;
  wb_affine_t map;
} calibration_t;
static calibration_t saved = {.magic = 0x57424332,
                              .map = {0, 1, 0, -1, 0, 169}};
static wb_affine_t candidate;
static SemaphoreHandle_t mutex;
static int step = -1, error_code, points, release_count;
static bool require_release, held, moved;
static float raw[3][2];
static int sx, sy, sumx, sumy;
static int64_t done_at;
static void reset(void) {
  step = 0;
  error_code = 0;
  points = 0;
  held = false;
  require_release = true;
  release_count = 0;
}
void wb_touch_cal_init(void) {
  mutex = xSemaphoreCreateMutex();
  assert(mutex);
  nvs_handle_t n;
  bool valid = false;
  if (nvs_open("workbench", NVS_READONLY, &n) == ESP_OK) {
    calibration_t v;
    size_t len = sizeof(v);
    if (nvs_get_blob(n, "touch_v2", &v, &len) == ESP_OK && len == sizeof(v) &&
        v.magic == saved.magic && wb_affine_valid(&v.map)) {
      saved = v;
      valid = true;
    }
    nvs_close(n);
  }
  if (!valid)
    reset();
}
void wb_touch_cal_start(void) {
  xSemaphoreTake(mutex, portMAX_DELAY);
  reset();
  xSemaphoreGive(mutex);
}
void wb_touch_cal_cancel(void) {
  xSemaphoreTake(mutex, portMAX_DELAY);
  step = -1;
  held = false;
  require_release = true;
  xSemaphoreGive(mutex);
}
bool wb_touch_cal_active(void) {
  if (!mutex)
    return false;
  xSemaphoreTake(mutex, portMAX_DELAY);
  bool on = step >= 0;
  xSemaphoreGive(mutex);
  return on;
}
void wb_touch_cal_snapshot(wb_state_t *s) {
  xSemaphoreTake(mutex, portMAX_DELAY);
  s->calibration_step = step;
  s->calibration_error = error_code;
  xSemaphoreGive(mutex);
}
bool wb_touch_process(bool down, int rx, int ry, int *x, int *y) {
  xSemaphoreTake(mutex, portMAX_DELAY);
  if (step == 5) {
    if (esp_timer_get_time() - done_at > 1000000) {
      step = -1;
      require_release = true;
    }
    xSemaphoreGive(mutex);
    return false;
  }
  if (require_release) {
    if (!down) {
      if (++release_count >= 3) {
        require_release = false;
        release_count = 0;
      }
    } else
      release_count = 0;
    xSemaphoreGive(mutex);
    return false;
  }
  if (step >= 0) {
    if (down) {
      release_count = 0;
      if (!held) {
        held = true;
        sx = rx;
        sy = ry;
        points = sumx = sumy = 0;
        moved = false;
      }
      if (abs(rx - sx) > 18 || abs(ry - sy) > 18)
        moved = true;
      if (points < 128) {
        points++;
        sumx += rx;
        sumy += ry;
      }
    } else if (held && ++release_count >= 3) {
      held = false;
      release_count = 0;
      if (points >= 4 && !moved) {
        float mx = (float)sumx / points, my = (float)sumy / points;
        bool ok = true;
        if (step < 3) {
          raw[step][0] = mx;
          raw[step][1] = my;
          if (step == 2)
            ok = wb_affine_fit(raw, wb_cal_targets, &candidate);
        } else {
          float vx, vy;
          wb_affine_point(&candidate, mx, my, &vx, &vy);
          ok = fabsf(vx - wb_cal_targets[step][0]) <= 16 &&
               fabsf(vy - wb_cal_targets[step][1]) <= 16;
        }
        if (!ok) {
          reset();
          error_code = 1;
        } else if (++step == 5) {
          calibration_t next = {saved.magic, candidate};
          nvs_handle_t n;
          esp_err_t e = nvs_open("workbench", NVS_READWRITE, &n);
          if (e == ESP_OK) {
            e = nvs_set_blob(n, "touch_v2", &next, sizeof(next));
            if (e == ESP_OK)
              e = nvs_commit(n);
            nvs_close(n);
          }
          if (e == ESP_OK) {
            saved = next;
            done_at = esp_timer_get_time();
            error_code = 0;
          } else {
            reset();
            error_code = 2;
          }
        }
      } else
        error_code = 1;
    }
    xSemaphoreGive(mutex);
    return false;
  }
  float fx, fy;
  wb_affine_point(&saved.map, rx, ry, &fx, &fy);
  *x = (int)lroundf(fx);
  *y = (int)lroundf(fy);
  xSemaphoreGive(mutex);
  // Small edge tolerance only, after the complete affine mapping.
  if (*x < -20 || *x > 579 || *y < -20 || *y > 189)
    return false;
  if (*x < 0)
    *x = 0;
  if (*x > 559)
    *x = 559;
  if (*y < 0)
    *y = 0;
  if (*y > 169)
    *y = 169;
  return down;
}
