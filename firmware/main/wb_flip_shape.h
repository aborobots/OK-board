#pragma once
#include <stdbool.h>
/* Pixel coverage of a 12px quarter-circle, projected with the moving flap.
 * Four-by-four subpixel samples give 16 levels instead of staircase cut-outs.
 * Integer-only, bounded corner work; no buffers, allocations or square roots. */
static inline unsigned wb_flip_corner_alpha(int col,int row,int height,bool bottom) {
    int x=col<37?col:73-col;
    int edge=bottom?height-1-row:row;
    if(height<=0||x<0||edge<0)return 0;
    if(x>=12||edge*64>=12*height)return 15;
    int far_x=96-x*8,far_y=96-edge*512/height;
    if(far_x*far_x+far_y*far_y<=96*96)return 15;
    unsigned inside=0;
    for(int sy=0;sy<4;sy++)for(int sx=0;sx<4;sx++) {
        int dx=96-(x*8+sx*2+1);
        int dy=96-(edge*8+sy*2+1)*64/height;
        if(dx<=0||dy<=0||dx*dx+dy*dy<=96*96)inside++;
    }
    return (inside*15+8)/16;
}
