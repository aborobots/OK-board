#pragma once
#include "wb_led_math.h"
/* Two materials: cool blue glass/frame, warm amber sand. One complete
 * transfer, a pause, then a 180-degree turn; no change to the power limiter. */
static inline void wb_led_hourglass(uint32_t ms,uint8_t out[WB_LED_RGB_BYTES]) {
    static const char frame[]=
      ".........." ".########." ".#......#." "..#....#.." "..#....#.." "...#..#..." "...#..#..." "...#..#..."
      "...#..#..." "...#..#..." "..#....#.." "..#....#.." ".#......#." ".#......#." ".########." "..........";
    static const uint8_t top[][2]={{3,3},{6,3},{4,3},{5,3},{3,4},{6,4},{4,4},{5,4},{4,5},{5,5},{4,6},{5,6}};
    uint8_t pixels[WB_LED_RGB_BYTES]={0};unsigned phase=ms%4400,fallen=phase>=3400?12:phase*12/3400;
    for(int i=0;i<160;i++)if(frame[i]=='#'){pixels[i*3]=8;pixels[i*3+1]=120;pixels[i*3+2]=220;}
    for(unsigned i=fallen;i<12;i++){unsigned p=(top[i][1]*10+top[i][0])*3;pixels[p]=255;pixels[p+1]=140;pixels[p+2]=8;}
    for(unsigned i=0;i<fallen;i++){unsigned p=((15-top[i][1])*10+top[i][0])*3;pixels[p]=255;pixels[p+1]=140;pixels[p+2]=8;}
    if(phase<3400){unsigned p=((7+(phase/100)%2)*10+4+(phase/160)%2)*3;pixels[p]=255;pixels[p+1]=205;pixels[p+2]=32;}
    if(phase<3800){memcpy(out,pixels,sizeof(pixels));return;}
    /* Fixed-point inverse rotation avoids holes; shrink during the turn so
     * the long frame fits the 10-column matrix at ninety degrees. */
    static const int cosine[]={1024,974,828,602,316,0,-316,-602,-828,-974,-1024};
    static const int sine[]={0,316,602,828,974,1024,974,828,602,316,0};
    unsigned step=(phase-3800)*10/600;int c=cosine[step],sn=sine[step],scale=1024-sn*2/5;
    memset(out,0,WB_LED_RGB_BYTES);
    for(int y=0;y<16;y++)for(int x=0;x<10;x++) {
      int dx=x*2-9,dy=y*2-15;
      int sx=(dx*c+dy*sn)*1024/scale,sy=(-dx*sn+dy*c)*1024/scale;
      int px=(sx+9*1024+1024)/2048,py=(sy+15*1024+1024)/2048;
      if(sx< -10*1024||sy< -16*1024||px<0||px>=10||py<0||py>=16)continue;
      memcpy(out+(y*10+x)*3,pixels+(py*10+px)*3,3);
    }
}
/* Logical 10x16 pixels only. Physical key slots are composed separately. */
static inline unsigned wb_led_agent_pattern(bool helper,unsigned state,bool recording,bool confirm) {
    if(recording)return 5;
    if(confirm)return 4;
    return helper && state>=1 && state<=4?state:0;
}
static inline void wb_led_agent_frame(bool enabled,bool helper,unsigned state,bool recording,bool confirm,
                                      uint32_t ms,uint8_t out[WB_LED_RGB_BYTES]) {
    static const char *const shapes[6]={
      ".........." ".........." "..###....." ".#...#...." ".#...#...." "..#.#....." "...#......" ".........."
      "......#..." ".....#.#.." "....#...#." "....#...#." ".....###.." ".........." ".........." "..........",
      ".........." ".........." "..##..##.." "..##..##.." "..##..##.." "..##..##.." "..##..##.." "..##..##.."
      "..##..##.." "..##..##.." "..##..##.." "..##..##.." "..##..##.." ".........." ".........." "..........",
      ".........." ".########." "..#....#.." "..##..##.." "...####..." "....##...." "....##...." "....##...."
      "....##...." "....##...." "...#..#..." "..#....#.." "..######.." ".########." ".........." "..........",
      ".........." ".........." "...####..." "..##..##.." "......##.." ".....##..." "....##...." "...##....."
      "...##....." ".........." "...##....." "...##....." ".........." ".........." ".........." "..........",
      ".........." ".........." ".........." ".........." "........#." ".......##." "......##.." ".....##..."
      ".#..##...." ".####....." "..##......" ".........." ".........." ".........." ".........." "..........",
      ".........." ".........." ".........." "....##...." "...####..." "...####..." "...####..." "...####..."
      "..#.##.#.." "..#....#.." "...####..." "....##...." "...####..." ".........." ".........." ".........."
    };
    static const uint8_t colors[6][3]={{180,35,30},{40,90,255},{0,225,210},{255,115,0},{20,255,60},{255,20,75}};
    memset(out,0,WB_LED_RGB_BYTES);if(!enabled)return;
    unsigned mode=wb_led_agent_pattern(helper,state,recording,confirm);
    unsigned gain=mode==2||mode==5?150+(ms/80%8)*15:255;
    for(int i=0;i<160;i++)if(shapes[mode][i]=='#')
      for(int c=0;c<3;c++)out[i*3+c]=(unsigned)colors[mode][c]*gain/255;
    if(mode==5) {
      /* Compact 6x10 cyan -> electric blue -> violet mic, no white flare. */
      static const uint8_t palette[3][3]={{0,240,220},{24,90,255},{150,20,255}};
      unsigned phase=ms/60%32,glow=phase<16?phase:31-phase;
      for(int y=3;y<=12;y++)for(int x=2;x<=7;x++)if(shapes[mode][y*10+x]=='#') {
        unsigned band=(y-3)*2/10,mix=((y-3)*2%10)*25;
        for(int c=0;c<3;c++) {
          unsigned color=(palette[band][c]*(255-mix)+palette[band+1][c]*mix)/255;
          out[(y*10+x)*3+c]=color*(190+glow*4)/255;
        }
      }
    }
    if(mode==2) {
      wb_led_hourglass(ms,out);
    }
}
