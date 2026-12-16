#pragma once
#include <stdint.h>
#include <string.h>

#define WB_BOOT_LOGO_SIZE 112
#define WB_BOOT_LOGO_HOLD_US 650000
#define WB_BOOT_LOGO_X ((560-WB_BOOT_LOGO_SIZE)/2)
#define WB_BOOT_LOGO_Y ((170-WB_BOOT_LOGO_SIZE)/2)
/* Reuse the existing full-frame DMA source. Asset is little-endian RGB565;
 * layout and byte order exactly match wb_pack_rows(..., 0, 170). */
static inline void wb_boot_logo_frame(uint16_t *packed,const uint8_t *asset) {
    memset(packed,0,560*170*sizeof(*packed));
    for(int y=0;y<WB_BOOT_LOGO_SIZE;y++)for(int x=0;x<WB_BOOT_LOGO_SIZE;x++) {
        unsigned at=2*(y*WB_BOOT_LOGO_SIZE+x);
        uint16_t pixel=(uint16_t)(asset[at]|((uint16_t)asset[at+1]<<8));
        packed[(WB_BOOT_LOGO_X+x)*170+169-WB_BOOT_LOGO_Y-y]=(pixel>>8)|(pixel<<8);
    }
}
