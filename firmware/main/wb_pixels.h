#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* Logical landscape rows map to physical columns. Always transmit all 560
 * physical rows starting at zero, retaining the driver's known-good RAMWR
 * path. Unchanged logical rows (status bar etc.) need not go over SPI. */
static inline bool wb_dirty_rows(const uint16_t *frame, const uint16_t *old,
                                 int *first, int *end) {
  int a = 0, b = 170;
  while (a < b && !memcmp(frame + a * 560, old + a * 560, 1120)) a++;
  if (a == b) return false;
  while (b > a && !memcmp(frame + (b - 1) * 560,
                          old + (b - 1) * 560, 1120)) b--;
  *first = a;
  *end = b;
  return true;
}

static inline void wb_pack_rows(uint16_t *packed, const uint16_t *logical,
                                int first, int end) {
  const int height = end - first;
  /* Tiled transpose avoids a full-screen strided PSRAM write, and folds
   * rotation + RGB565 byte order into one pass. No in-place reverse passes. */
  uint16_t tile[16][16];
  for (int bx = 0; bx < 560; bx += 16) {
    int nw = 560 - bx < 16 ? 560 - bx : 16;
    for (int by = 0; by < height; by += 16) {
      int nh = height - by < 16 ? height - by : 16;
      for (int r = 0; r < nh; r++) {
        const uint16_t *src = logical + (end - 1 - by - r) * 560 + bx;
        for (int c = 0; c < nw; c++) {
          uint16_t v = src[c];
          tile[c][r] = (uint16_t)((v >> 8) | (v << 8));
        }
      }
      for (int c = 0; c < nw; c++)
        memcpy(packed + (bx + c) * height + by, tile[c], nh * 2);
    }
  }
}
