#include "wb.h"
#include "wb_connection_ui.h"
#include "wb_font.h"
#include "wb_v18_font.h"
#include "wb_clock_logic.h"
#include "wb_standby_filter.h"
#include "wb_clock_assets.h"
#include "wb_flip_logic.h"
#include "wb_flip_font.h"
#include "wb_flip_shape.h"
#include "wb_levels.h"
#include "wb_pixels.h"
#include "wb_status.h"
#include "wb_agent_view.h"
#include "wb_agent_source.h"
#include "wb_agent_layout.h"
#include "wb_agent_text.h"
#include "wb_agent_font.h"
#include "wb_caption.h"
#include "wb_caption_font.h"
#include "wb_weather_icons.h"
#include "wb_music_clock_font.h"
#include "wb_chat_expression.h"
#include "wb_chat_logic.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif
#define BG 0x0841
#define CARD 0x18e3
#define TEXT 0xef7d
#define MUTED 0x8c71
#define ACCENT 0x4e1f
const int wb_cal_targets[5][2] = {
    {42, 38}, {518, 38}, {280, 136}, {85, 127}, {475, 127}};
static struct {
  int x[320], y[320], length, dx, dy, food_x, food_y, score;
  bool active, dead;
  int64_t last;
} game;
void wb_game_reset(void){memset(&game,0,sizeof(game));}
bool wb_game_done(void){return game.active&&game.dead;}
int wb_game_score(void){return game.score;}
static unsigned rng = 0x91a5;
static void food(void) {
  for (int tries = 0; tries < 1000; tries++) {
    rng = rng * 1664525u + 1013904223u;
    game.food_x = (rng >> 16) % 40;
    rng = rng * 1664525u + 1013904223u;
    game.food_y = (rng >> 16) % 8;
    bool occupied = false;
    for (int i = 0; i < game.length; i++)
      if (game.x[i] == game.food_x && game.y[i] == game.food_y)
        occupied = true;
    if (!occupied)
      return;
  }
}
void wb_game_tick(int x, int y, bool start, int64_t now) {
  if (start && (!game.active || game.dead)) {
    memset(&game, 0, sizeof(game));
    game.active = true;
    game.length = 4;
    game.dx = 1;
    for (int i = 0; i < 4; i++) {
      game.x[i] = 10 - i;
      game.y[i] = 4;
    }
    game.last = now;
    food();
    return;
  }
  if (!game.active || game.dead || now - game.last < 180000)
    return;
  int dx = game.dx, dy = game.dy;
  if (x > 700 && game.dx != -1) {
    dx = 1;
    dy = 0;
  } else if (x < -700 && game.dx != 1) {
    dx = -1;
    dy = 0;
  } else if (y > 700 && game.dy != -1) {
    dx = 0;
    dy = 1;
  } else if (y < -700 && game.dy != 1) {
    dx = 0;
    dy = -1;
  }
  game.dx = dx;
  game.dy = dy;
  game.last = now;
  int nx = game.x[0] + dx, ny = game.y[0] + dy;
  bool eat = nx == game.food_x && ny == game.food_y;
  if (nx < 0 || nx >= 40 || ny < 0 || ny >= 8) {
    game.dead = true;
    return;
  }
  for (int i = 0; i < game.length - (eat ? 0 : 1); i++)
    if (game.x[i] == nx && game.y[i] == ny) {
      game.dead = true;
      return;
    }
  if (eat) {
    if (game.length >= 319) {
      game.dead = true;
      return;
    }
    game.length++;
    game.score++;
  }
  for (int i = game.length - 1; i > 0; i--) {
    game.x[i] = game.x[i - 1];
    game.y[i] = game.y[i - 1];
  }
  game.x[0] = nx;
  game.y[0] = ny;
  if (eat)
    food();
}
static int clip_left=0,clip_top=0,clip_right=560,clip_bottom=170;
static int render_stride=560;
static void box(uint16_t *f, int x, int y, int w, int h, uint16_t c) {
  int right = x + w, bottom = y + h;
  if (x < clip_left) x = clip_left;
  if (y < clip_top) y = clip_top;
  if (right > clip_right) right = clip_right;
  if (bottom > clip_bottom) bottom = clip_bottom;
  if (right <= x || bottom <= y) return;
  for (int j = y; j < bottom; j++) {
    uint16_t *row = f + j * render_stride;
    for (int i = x; i < right; i++) row[i] = c;
  }
}
static void frame(uint16_t *f, int x, int y, int w, int h, uint16_t c) {
  box(f, x, y, w, 1, c);
  box(f, x, y + h - 1, w, 1, c);
  box(f, x, y, 1, h, c);
  box(f, x + w - 1, y, 1, h, c);
}
static unsigned cp(const unsigned char **p) {
  unsigned c = *(*p)++;
  if (c < 128)
    return c;
  int n = (c & 0xe0) == 0xc0 ? 1 : (c & 0xf0) == 0xe0 ? 2 : 3;
  c &= (1u << (6 - n)) - 1;
  for (int i = 0; i < n && **p; i++)
    c = (c << 6) | (*(*p)++ & 63);
  return c;
}
static void rounded(uint16_t *f, int x, int y, int w, int h, uint16_t c) {
  const int inset[] = {8, 5, 3, 2, 1, 1, 0, 0};
  for (int j = 0; j < h; j++) {
    int edge = j < 8 ? inset[j] : j >= h - 8 ? inset[h - 1 - j] : 0;
    box(f, x + edge, y + j, w - 2 * edge, 1, c);
  }
}
static const wb_glyph_t *glyph(unsigned c, bool menu) {
  const wb_glyph_t *table=menu?wb_menu_glyphs:wb_glyphs;
  int lo = 0, hi = (int)WB_GLYPHS - 1;
  while (lo <= hi) {
    int m = (lo + hi) / 2;
    if (table[m].cp == c)
      return &table[m];
    if (table[m].cp < c)
      lo = m + 1;
    else
      hi = m - 1;
  }
  return NULL;
}
static int width(const char *s) {
  int w = 0;
  const unsigned char *p = (const unsigned char *)s;
  while (*p) {
    const wb_glyph_t *g = glyph(cp(&p),false);
    w += (g ? g->width : 12) + 1;
  }
  return w;
}
static void alpha_pixel(uint16_t *f,int x,int y,uint16_t color,unsigned alpha) {
  if(!alpha || x<clip_left || x>=clip_right || y<clip_top || y>=clip_bottom) return;
  if(alpha==15) { f[y*render_stride+x]=color;return; }
  unsigned bg=f[y*render_stride+x], inv=15-alpha;
  unsigned r=(((bg>>11)&31)*inv+((color>>11)&31)*alpha+7)/15;
  unsigned g=(((bg>>5)&63)*inv+((color>>5)&63)*alpha+7)/15;
  unsigned b=((bg&31)*inv+(color&31)*alpha+7)/15;
  f[y*render_stride+x]=(r<<11)|(g<<5)|b;
}
static void font_text(uint16_t *f, int x, int y, const char *s, uint16_t color,
                 int max, bool menu) {
  const unsigned char *p = (const unsigned char *)s;
  int end = x + max;
  while (*p) {
    const wb_glyph_t *g = glyph(cp(&p),menu);
    int w = g ? g->width : 12;
    if (x + w > end)
      break;
    if (g) {
      const uint8_t *atlas=(menu?wb_menu_alpha:wb_alpha)+g->offset;
      for (int j = 0; j < g->height; j++)
        for (int i = 0; i < w; i++) {
          unsigned a=(atlas[j*((w+1)/2)+i/2]>>((i%2)*4))&15;
          alpha_pixel(f,x+i,y+j,color,a);
        }
    } else
      frame(f, x, y + 4, 10, 14, color);
    x += w + 1;
  }
}
static void text(uint16_t *f,int x,int y,const char *s,uint16_t c,int max) {
  font_text(f,x,y,s,c,max,false);
}
static void centered(uint16_t *f, int x, int y, int w, const char *s,
                     uint16_t c) {
  int n = width(s);
  text(f, x + (n < w ? (w - n) / 2 : 0), y, s, c, w);
}
static int caption_glyph(uint32_t c){
  int lo=0,hi=WB_CAPTION_GLYPHS-1;
  while(lo<=hi){int mid=(lo+hi)/2;if(wb_caption_codes[mid]==c)return mid;
    if(wb_caption_codes[mid]<c)lo=mid+1;else hi=mid-1;}
  return -1;
}
static const char *caption_line(uint16_t *f,int x,int y,const char *s,int max,uint16_t color){
  int end=x+max;
  while(*s){
    const char *first=s;uint32_t c=wb_caption_cp(&s);int g=caption_glyph(c);
    int w=g<0?16:wb_caption_widths[g];
    if(x+w>end)return first;
    if(f){
      if(g<0)frame(f,x+1,y+3,13,14,color);
      else for(int row=0;row<20;row++){
        unsigned bits=wb_caption_rows[g*20+row];
        for(int col=0;col<16&&x+col<end;col++)if(bits&(1u<<col))box(f,x+col,y+row,1,1,color);
      }
    }
    x+=w+1;
  }
  return s;
}
static void caption_paged(uint16_t *f,int x,int y,const char *s,int max,int lines,
                          unsigned age,uint16_t color){
  if(!*s)return;
  const char *p=s;int count=0;
  while(*p){const char *next=caption_line(NULL,0,0,p,max,color);if(next==p)break;p=next;count++;}
  int pages=(count+lines-1)/lines;
  int page=pages>1?(int)((age/4000)%(unsigned)pages):0;
  p=s;for(int i=0;i<page*lines;i++)p=caption_line(NULL,0,0,p,max,color);
  for(int i=0;i<lines&&*p;i++)p=caption_line(f,x,y+i*21,p,max,color);
}
static void icon(uint16_t *f, int x, int y, int n, int kind, uint16_t c) {
  int mid = x + n / 2;
  if (kind == WB_PC) {
    frame(f, x, y, n, n * 2 / 3, c);
    box(f, mid - 1, y + n * 2 / 3, 3, n / 5, c);
    box(f, x + n / 4, y + n * 4 / 5, n / 2, 2, c);
  } else if (kind == WB_VOICE) {
    frame(f, mid - n / 6, y, n / 3, n * 3 / 5, c);
    frame(f, mid - n / 3, y + n / 3, n * 2 / 3, n / 3, c);
    box(f, mid, y + n * 2 / 3, 2, n / 4, c);
    box(f, mid - n / 5, y + n - 3, n * 2 / 5, 2, c);
  } else if (kind == WB_CHAT) {
    for(int row=0;row<n*3/5;row++){
      int distance=abs(row-n*3/10),inset=distance*distance/(n/3+1);
      box(f,x+n/4+inset,y+n/5+row,n*3/4-inset*2,2,c);
      if(row%2==0)box(f,x,y+n/5+row,n/5-distance/4,2,c);
    }
    box(f,x+n*3/4,y+n*2/5,3,3,BG);
    frame(f,x+n*4/5,y+2,n/8,n/8,c);
  } else if (kind == WB_GAME) {
    frame(f, x, y + n / 5, n, n * 3 / 5, c);
    box(f, x + n / 4 - 1, y + n / 3, 3, n / 3, c);
    box(f, x + n / 8, y + n / 2, n / 4, 3, c);
    box(f, x + n * 3 / 4, y + n / 3, 3, 3, c);
    box(f, x + n * 2 / 3, y + n * 3 / 5, 3, 3, c);
  } else if (kind == WB_AGENT) {
    frame(f, x, y, n, n, c);
    box(f, x + n / 5, y + n / 4, n / 2, 2, c);
    box(f, x + n / 5, y + n / 2, n * 3 / 5, 2, c);
    box(f, x + n / 5, y + n * 3 / 4, n / 3, 2, c);
  } else if(kind==WB_LED) {
    for(int row=0;row<4;row++)for(int col=0;col<4;col++)
      frame(f,x+col*n/4,y+row*n/4,n/5,n/5,c);
  } else if(kind==WB_CLOCK) {
    frame(f,x,y,n,n,c);
    box(f,mid,y+n/5,2,n/3,c);
    box(f,mid,y+n/2,n/4,2,c);
    box(f,mid-2,y+3,4,2,c);
    box(f,mid-2,y+n-5,4,2,c);
  } else {
    frame(f, x + n / 4, y + n / 4, n / 2, n / 2, c);
    frame(f, x + n / 3, y + n / 3, n / 3, n / 3, c);
    box(f, mid - 2, y, 4, n / 4, c);
    box(f, mid - 2, y + n * 3 / 4, 4, n / 4, c);
    box(f, x, y + n / 2 - 2, n / 4, 4, c);
    box(f, x + n * 3 / 4, y + n / 2 - 2, n / 4, 4, c);
  }
}
static uint16_t blend565(uint16_t a, uint16_t b, int weight) {
  int r = (((a >> 11) & 31) * (280 - weight) + ((b >> 11) & 31) * weight) / 280;
  int g = (((a >> 5) & 63) * (280 - weight) + ((b >> 5) & 63) * weight) / 280;
  int bl = ((a & 31) * (280 - weight) + (b & 31) * weight) / 280;
  return (uint16_t)((r << 11) | (g << 5) | bl);
}
static void pixel_text(uint16_t *f, int x, int y, const char *s, int scale, uint16_t c, int max) {
  int end = x + max;
  while (*s) {
    if (x + 5*scale > end) break;
    unsigned char ch = (unsigned char)*s++;
    if (ch >= 'a' && ch <= 'z') ch -= 'a' - 'A';
    if (ch >= 'A' && ch <= 'Z')
      for (int col=0; col<5; col++) for (int row=0; row<7; row++)
        if (wb_v18_letters[ch-'A'][col] & (1 << row))
          box(f,x+col*scale,y+row*scale,scale,scale,c);
    x += 6*scale;
  }
}
static void v18_pill(uint16_t *f, int x, int y, int w, int h, uint16_t c) {
  box(f,x+4,y,w-8,h,c);
  box(f,x,y+4,4,h-8,c);
  box(f,x+w-4,y+4,4,h-8,c);
}
int wb_home_hit(int x, int y) {
  if (y < 35 || y >= 140 || x < 10 || x >= 550)
    return -1;
  int i = (x - 10) / 90;
  return (x - 10) % 90 < 84 ? i : -1;
}
static void battery(uint16_t *f, const wb_state_t *s) {
  bool charging=s->charge_state==WB_CHARGE_ACTIVE;
  int bars=wb_battery_charge_bars(s->battery_percent,s->battery_valid,s->usb,s->charge_state);
  bool low=s->charge_state!=WB_CHARGE_FULL && bars>=0 && s->battery_percent<=15;
  uint16_t c=bars<0?MUTED:low?0xf9a5:0xaef5;
  if(s->page==WB_CLOCK_FACE && s->clock_theme>=2)
    c=bars<0?MUTED:low?0xf9a5:0xef7d;
  if(charging)c=0xaef5;
  /* Keep a neutral outline while qualifying CHAR/VBAT. Unknown is not an
   * empty/full battery, and USB enumeration alone is not charging evidence. */
  frame(f,WB_BATTERY_X,WB_BATTERY_Y,WB_BATTERY_W,WB_BATTERY_H,c);
  box(f,550,13,2,4,c);
  if(charging) {
    /* A compact amber bolt replaces SOC bars, never a false full battery.
     * Charge-only USB supplies can use this too once detection is verified. */
    const unsigned char bolt[]={6,12,24,63,6,12,24,16};
    for(int y=0;y<8;y++)for(int x=0;x<6;x++)
      if(bolt[y]&(32u>>x))box(f,536+x,11+y,1,1,0xff09);
  } else if(bars==4) {
    box(f,530,12,18,6,c); /* Full interior, no misleading missing last segment. */
  } else if(bars>=0) {
    for(int i=0;i<bars;i++)box(f,531+i*4,12,3,6,c);
  } else {
    box(f,535,14,8,2,c); /* Neutral dash, not a question mark or SOC bars. */
  }
  int link=wb_active_link(s->config.connection,s->usb,s->ble);
  if(link==WB_LINK_BLE) {
    /* Pixel Bluetooth rune, distinct from an enabled-but-unpaired radio. */
    const unsigned short rune[]={16,24,20,146,81,50,20,50,81,146,20,24,16};
    for(int y=0;y<13;y++)for(int x=0;x<8;x++)
      if(rune[y]&(128u>>x))box(f,511+x,8+y,1,1,0x4e1f);
  } else if(link==WB_LINK_USB) {
    frame(f,509,10,10,7,0x9e79);
    box(f,511,7,2,3,0x9e79);box(f,515,7,2,3,0x9e79);
    box(f,513,17,2,4,0x9e79);box(f,515,20,7,2,0x9e79);
    box(f,520,17,2,3,0x9e79);
  }
}
static void agent_dot(uint16_t *f,int cx,int cy,int radius,uint16_t color) {
  /* Integer circles with an antialiased one-pixel rim; no trig or allocations. */
  for(int y=-radius;y<=radius;y++)for(int x=-radius;x<=radius;x++) {
    int d=x*x+y*y;
    if(d<=(radius-1)*(radius-1))box(f,cx+x,cy+y,1,1,color);
    else if(d<=radius*radius)alpha_pixel(f,cx+x,cy+y,color,7);
  }
}
static const wb_agent_glyph_t *agent_glyph(unsigned c,bool large) {
  const wb_agent_glyph_t *table=large?wb_agent_title_glyphs:wb_agent_button_glyphs;
  int lo=0,hi=WB_AGENT_GLYPHS-1;
  while(lo<=hi) {
    int mid=(lo+hi)/2;
    if(table[mid].cp==c)return &table[mid];
    if(table[mid].cp<c)lo=mid+1;else hi=mid-1;
  }
  return NULL;
}
static int agent_text_width(const char *s,bool large) {
  int n=0;const unsigned char *p=(const unsigned char *)s;
  while(*p){const wb_agent_glyph_t *g=agent_glyph(cp(&p),large);n+=(g?g->width:12)+(large?1:0);}
  return n;
}
static void agent_text(uint16_t *f,int x,int y,const char *s,int max,bool large,uint16_t color) {
  const unsigned char *p=(const unsigned char *)s;int end=x+max;
  while(*p) {
    const wb_agent_glyph_t *g=agent_glyph(cp(&p),large);int w=g?g->width:12;
    if(x+w>end)break;
    if(g) {
      const uint8_t *atlas=(large?wb_agent_title_alpha:wb_agent_button_alpha)+g->offset;
      for(int j=0;j<g->height;j++)for(int i=0;i<w;i++)
        alpha_pixel(f,x+i,y+j,color,(atlas[j*((w+1)/2)+i/2]>>((i%2)*4))&15);
    } else frame(f,x,y+4,10,14,color);
    x+=w+(large?1:0);
  }
}
static void agent_panel(uint16_t *f,const wb_state_t *s) {
  unsigned l=s->config.language<WB_LANG_COUNT?s->config.language:WB_EN;
  unsigned view=wb_agent_view(s->helper,s->agent),lamp=wb_agent_lamp(view);
  uint16_t color=wb_agent_color(view);
  unsigned phase=wb_agent_phase(s->ui_time_ms);
  bool animated=wb_agent_animated(s->helper,s->agent);
  unsigned glow=animated?70+(phase<8?phase:15-phase)*12:105;
  /* Independent PC-heartbeat and Codex-event indicators. USB/BLE/battery
   * remains unchanged. Button drawing and touch share wb_agent_layout.h. */
  agent_dot(f,299,14,4,s->helper?0x2e9c:0x528a);
  pixel_text(f,310,8,"PC",2,s->helper?TEXT:MUTED,28);
  agent_dot(f,350,14,4,view>WB_AGENT_NO_EVENT?color:0x528a);
  pixel_text(f,361,8,wb_agent_source_label(s->agent_source),2,view>WB_AGENT_NO_EVENT?TEXT:MUTED,128);
  rounded(f,12,36,536,82,0x18e4);
  /* A solid status strip with a moving light only while work is reported. */
  box(f,24,36,512,6,blend565(0x18e4,color,100));
  if(view==WB_AGENT_WORKING) {
    int highlight=24+(int)phase*30;
    box(f,highlight,36,60,6,color);
  } else box(f,24,36,512,6,blend565(0x18e4,color,180));
  agent_dot(f,42,76,20,blend565(0x18e4,color,(int)glow/2));
  agent_dot(f,42,76,13,blend565(0x18e4,color,(int)glow+65));
  agent_dot(f,42,76,7,color);
  agent_text(f,76,50,wb_agent_titles[l][view],238,true,TEXT);
  /* Each lamp has a label as well as a color; don't rely on color alone. */
  static const char *const labels[]={"OFF","RDY","RUN","ASK","END"};
  for(unsigned i=0;i<5;i++) {
    int x=336+(int)i*42;
    uint16_t own=wb_agent_color(i?i+1:0);
    bool active=i==lamp;
    agent_dot(f,x,69,14,active?blend565(0x18e4,own,90):0x2105);
    agent_dot(f,x,69,8,active?own:0x4208);
    pixel_text(f,x-17,94,labels[i],2,active?TEXT:0x7bef,36);
  }
  static const uint16_t accents[]={0xf2ac,0x9b5f,0x6eaf};
  for(int i=0;i<3;i++) {
    int x=wb_agent_button_x(i),y=WB_AGENT_BUTTON_Y,w=WB_AGENT_BUTTON_W,h=WB_AGENT_BUTTON_H;
    bool pressed=(s->buttons&(1u<<i))!=0 || (i==1 && s->recording);
    uint16_t fill=pressed?blend565(0x18e4,accents[i],48):0x18e4;
    rounded(f,x,y,w,h,pressed?accents[i]:0x3186);
    rounded(f,x+1,y+1,w-2,h-2,fill);
    box(f,x+5,y+10,3,16,pressed?accents[i]:blend565(fill,accents[i],165));
    const char *label=i==1 && s->recording?wb_agent_recording[l]:wb_agent_buttons[l][i];
    int label_width=agent_text_width(label,false);
    agent_text(f,x+(w-label_width)/2,y+6,label,w-20,false,TEXT);
    if(i==1 && s->recording)agent_dot(f,x+w-7,y+7,2,0xf2ac);
  }
}
/* Small vector robot: no GIF decoder, per-frame allocation or extra image RAM. */
static void chat_heart(uint16_t *f,int x,int y,int size,uint16_t c) {
  agent_dot(f,x-size/3,y,size/3,c);agent_dot(f,x+size/3,y,size/3,c);
  for(int row=0;row<size;row++)box(f,x-size+row,y+row,2*(size-row)+1,1,c);
}
#if 0 /* XiaoZhi expression UI removed from this binary. */
static void chat_face(uint16_t *f,const wb_state_t *s) {
  int old_left=clip_left,old_right=clip_right,old_top=clip_top,old_bottom=clip_bottom;
  clip_left=402;clip_right=548;clip_top=34;clip_bottom=137;
  unsigned mood=s->chat.emotion<WB_EMO_COUNT?s->chat.emotion:WB_EMO_NEUTRAL;
  bool speak=s->chat.state==XZ_SPEAKING,listen=s->chat.state==XZ_LISTENING;
  if(mood==WB_EMO_NEUTRAL&&s->chat.state==XZ_THINKING)mood=WB_EMO_THINK;
  uint16_t colors[WB_EMO_COUNT]={0x4e9f,0xff27,0xff27,0x5b9f,0x5b9f,0xfa6b,
    0xfdb0,0xfb77,0x5f9b,0xbd7f,0x7c99,0xaf2b};
  uint16_t c=colors[mood];int cx=475,cy=84,w=102,h=64;
  bool wink=mood==WB_EMO_WINK;
  if(s->chat.fun_active){
    float p=(float)s->chat.fun_age_ms/1200.0f;
    if(p>1)p=1;
    if(s->chat.fun_kind==0){float pop=sinf(p*3.141593f);w+=(int)(pop*18);h+=(int)(pop*12);cy-=(int)(pop*4);}
    else if(s->chat.fun_kind==1){cx+=(int)(sinf(p*25.13274f)*(1-p)*7);cy+=(int)(sinf(p*12.56637f)*3);}
    else {wink=true;c=0xfb77;chat_heart(f,526,47,5,c);chat_heart(f,420,119,4,c);}
  }
  int x=cx-w/2,y=cy-h/2;
  box(f,cx-1,y-10,3,9,c);agent_dot(f,cx,y-11,3,c);
  rounded(f,x-7,cy-11,6,22,listen?c:blend565(BG,c,80));
  rounded(f,x+w+1,cy-11,6,22,listen?c:blend565(BG,c,80));
  rounded(f,x,y,w,h,blend565(BG,c,105));rounded(f,x+2,y+2,w-4,h-4,0x1083);
  box(f,x+12,y+5,w-24,1,blend565(BG,c,80));
  int ey=cy-10,ex[2]={cx-23,cx+23};
  bool blink=(s->ui_time_ms%3400)<140 || mood==WB_EMO_SLEEP;
  for(int i=0;i<2;i++){
    int e=ex[i];
    if(mood==WB_EMO_LOVE)chat_heart(f,e,ey-3,8,c);
    else if(blink || (wink&&i==1))rounded(f,e-9,ey,18,4,c);
    else if(mood==WB_EMO_HAPPY || mood==WB_EMO_LAUGH){
      box(f,e-10,ey-1,4,8,c);box(f,e-6,ey-5,12,4,c);box(f,e+6,ey-1,4,8,c);
    }else if(mood==WB_EMO_ANGRY){
      for(int j=0;j<17;j++)box(f,e-8+j,ey-10+(i?16-j:j)/4,1,3,c);
      rounded(f,e-6,ey-1,12,11,c);
    }else{
      int eh=mood==WB_EMO_SURPRISE?21:16;
      rounded(f,e-7,ey-eh/2,14,eh,c);
      if(mood==WB_EMO_SAD||mood==WB_EMO_CRY)box(f,e-8,ey-10,17,5,0x1083);
    }
    if(mood==WB_EMO_CRY){int drop=(s->ui_time_ms/70)%12;agent_dot(f,e,ey+15+drop,3,c);}
  }
  int my=cy+16;
  if(mood==WB_EMO_SURPRISE || (speak&&(s->ui_time_ms/160)%3==0)){
    agent_dot(f,cx,my,8,c);agent_dot(f,cx,my,4,0x1083);
  }else if(mood==WB_EMO_LAUGH){
    rounded(f,cx-13,my-7,26,15,c);box(f,cx-10,my-5,20,4,0x1083);
  }else if(mood==WB_EMO_ANGRY){
    box(f,cx-9,my,18,3,c);
  }else if(mood==WB_EMO_SAD||mood==WB_EMO_CRY){
    box(f,cx-8,my-3,16,3,c);box(f,cx-11,my,3,4,c);box(f,cx+8,my,3,4,c);
  }else if(mood==WB_EMO_SILLY){
    box(f,cx-13,my-3,26,3,c);rounded(f,cx+2,my,9,9,0xfb77);
  }else if(mood==WB_EMO_THINK || mood==WB_EMO_SLEEP){
    box(f,cx-6,my,12,3,c);
  }else{
    box(f,cx-12,my-4,3,5,c);box(f,cx+9,my-4,3,5,c);box(f,cx-9,my+1,18,3,c);
  }
  if(mood==WB_EMO_THINK){for(int i=0;i<3;i++)agent_dot(f,460+i*15,126,2,(s->ui_time_ms/250)%3==(unsigned)i?c:0x3186);}
  else if(listen || speak){for(int i=0;i<5;i++){int bh=2+(int)((s->ui_time_ms/100+i*3)%7);box(f,459+i*7,130-bh,4,bh,c);}}
  clip_left=old_left;clip_right=old_right;clip_top=old_top;clip_bottom=old_bottom;
}
#endif
static unsigned clock_theme(unsigned value) {
  return value<WB_CLOCK_THEME_COUNT?value:0;
}
static unsigned clock_theme_title(unsigned theme) {
  static const unsigned titles[]={T_NIXIE,T_FLIP_CARD,T_PINK_DREAM,T_BLUE_SPACE,T_BLACK_GOLD,T_C3_FLIP};
  return titles[clock_theme(theme)];
}
static unsigned clock_choice_title(const wb_state_t *s) {
  unsigned choice=wb_clock_choice_index((wb_clock_choice_t){s->clock_theme,s->standby_kind,s->music_style});
  return choice<WB_CLOCK_THEME_COUNT?clock_theme_title(choice):
      choice==WB_CLOCK_THEME_COUNT?T_RAINBOW_RHYTHM:T_GREEN_GOLD_RHYTHM;
}
static void clock_digit(uint16_t *f,int x,int y,int height,int digit,unsigned theme,uint16_t accent) {
  if(digit<0 || digit>9) {box(f,x+18,y+height/2-3,28,6,accent);return;}
  const uint16_t *src=wb_clock_digits[clock_theme(theme)][digit];
  if(theme>=2 && theme<WB_CLOCK_THEME_COUNT) {
    const uint8_t *matte=wb_clock_matte[theme-2][digit];
    for(int row=0;row<height;row++) for(int col=0;col<WB_DIGIT_W;col++) {
      int i=(row*WB_DIGIT_H/height)*WB_DIGIT_W+col;
      unsigned a=(i&1)?matte[i/2]&15:matte[i/2]>>4;
      f[(y+row)*560+x+col]=wb_clock_matte_pixel(src[i],a);
    }
    return;
  }
  for(int row=0;row<height;row++)
    memcpy(f+(y+row)*560+x,src+(row*WB_DIGIT_H/height)*WB_DIGIT_W,WB_DIGIT_W*sizeof(uint16_t));
}
static void clock_chip(uint16_t *f,int x,int w,const char *label,uint16_t bg,uint16_t fg) {
  rounded(f,x,4,w,28,bg);
  const char *p=label;int total=0;
  while(*p){int g=caption_glyph(wb_caption_cp(&p));total+=(g<0?16:wb_caption_widths[g])+1;}
  caption_line(f,x+(total<w-8?(w-total)/2:4),8,label,w-8,fg);
}
static void weather_icon_chip(uint16_t *f,int x,int w,int code,bool valid) {
  const wb_weather_icon_t *im=NULL;
  if(valid)for(unsigned i=0;i<WB_WEATHER_ICON_COUNT;i++)if(wb_weather_icons[i].code==code){im=&wb_weather_icons[i];break;}
  if(!im){caption_line(f,x+w/2-8,8,"--",24,0x9cf3);return;}
  int n=WB_WEATHER_ICON_SIZE,left=x+(w-n)/2;
  for(int y=0;y<n;y++)for(int col=0;col<n;col++){
    unsigned at=y*n+col;int index=y*560+left+col;
    f[index]=blend565(f[index],im->rgb[at],im->alpha[at]*280/255);
  }
}
static void measurement_chip(uint16_t *f,int x,int w,const char *label,uint16_t bg,bool humidity) {
  rounded(f,x,4,w,28,bg);int cx=x+9;
  if(humidity){
    for(int row=0;row<10;row++){int half=row/2;box(f,cx-half,8+row,half*2+1,1,0xffff);}
    agent_dot(f,cx,19,5,0xffff);box(f,cx-2,17,1,3,bg);
  }else{
    box(f,cx-2,8,5,13,0xffff);box(f,cx-1,10,3,8,bg);agent_dot(f,cx,21,4,0xffff);box(f,cx,13,1,8,0xffff);
  }
  caption_line(f,x+19,8,label,w-22,0xffff);
}
static uint16_t color_ink(uint16_t c) {
  unsigned r=(c>>11)*255/31,g=((c>>5)&63)*255/63,b=(c&31)*255/31;
  return r*299+g*587+b*114>=130000?0:0xffff;
}
static int clock_label_width(const char *label) {
  const char *p=label;int width=0;
  while(*p){int g=caption_glyph(wb_caption_cp(&p));width+=(g<0?16:wb_caption_widths[g])+1;}
  return width;
}
static void clock_chrome(uint16_t *f,const wb_state_t *s) {
  unsigned l=s->config.language;bool valid=s->clock_valid;
  static const char *week[]={"Sun","Mon","Tue","Wed","Thu","Fri","Sat"};
  static const char *waiting[]={"NO DATA","暂无数据","暫無資料"};
  const wb_weather_view_t *w=&s->weather;
  unsigned panel=s->ui_time_ms/5000%3;
  const char *city=w->city[0]?w->city:"--";
  int city_w=clock_label_width(city);if(city_w<24)city_w=24;if(city_w>72)city_w=72;
  // Centre the entire date + weather row, rather than reserving the right end
  // for connection/battery badges. City is adjacent to each weather image.
  int weather_w=panel==0?city_w+184:panel==1?city_w+226:260;
  int x=(560-(180+8+weather_w))/2;
  char label[160];snprintf(label,sizeof(label),valid?"%04d":"----",s->clock_year);
  clock_chip(f,x,52,label,0x24b9,0xffff);
  snprintf(label,sizeof(label),valid?"%02d":"--",s->clock_month);clock_chip(f,x+56,28,label,0xeaa9,0xffff);
  snprintf(label,sizeof(label),valid?"%02d":"--",s->clock_day);clock_chip(f,x+88,28,label,0xef5d,0x0000);
  unsigned day=s->clock_weekday>=0&&s->clock_weekday<7?s->clock_weekday:0;
  clock_chip(f,x+120,60,valid?(l?wb_tr(l,T_SUN+day):week[day]):"--",0x754a,0xffff);
  int wx=x+188;
  if(panel==0) {
    caption_line(f,wx,8,city,city_w,0xffff);
    weather_icon_chip(f,wx+city_w+4,36,w->code,w->valid);
    snprintf(label,sizeof(label),w->valid?"%d°C":"--°C",w->temp);measurement_chip(f,wx+city_w+44,72,label,0x7b29,false);
    snprintf(label,sizeof(label),w->valid?"%d%%":"--%%",w->humidity);measurement_chip(f,wx+city_w+120,64,label,0x2bd6,true);
  } else if(panel==1) {
    clock_chip(f,wx,50,l==WB_EN?"FCST":l==WB_ZH_CN?"预报":"預報",0x49d0,0xffff);
    caption_line(f,wx+54,8,city,city_w,0xffff);
    weather_icon_chip(f,wx+city_w+58,36,w->forecast_code,w->forecast_valid);
    snprintf(label,sizeof(label),w->forecast_valid?"%d~%d°C":"--°C",w->low,w->high);clock_chip(f,wx+city_w+98,128,label,0x7b29,0xffff);
  } else {
    clock_chip(f,wx,56,l==WB_EN?"AIR":l==WB_ZH_CN?"空气":"空氣",0x234c,0xffff);
    uint16_t air=w->air_valid&&w->air_color_valid?w->air_color:0x3186;
    clock_chip(f,wx+60,116,w->air_valid?w->air_category:waiting[l],air,color_ink(air));
    clock_chip(f,wx+180,80,w->air_valid?w->aqi:"--",air,color_ink(air));
  }
  if(s->clock_preview) {
    frame(f,WB_CLOCK_EXIT_X+4,WB_CLOCK_EXIT_Y,WB_CLOCK_EXIT_W-8,WB_CLOCK_EXIT_H,0xbdf7);
    centered(f,WB_CLOCK_EXIT_X,WB_CLOCK_EXIT_Y+7,WB_CLOCK_EXIT_W,wb_tr(l,T_EXIT_PREVIEW),0xffff);
  }
}
static uint16_t flip_gray(unsigned c) {return (uint16_t)(((c>>3)<<11)|((c>>2)<<5)|(c>>3));}
static void flip_half(uint16_t *f,int x,int y,int height,int digit,bool bottom,unsigned light) {
  if(height<=0)return;
  for(int row=0;row<height;row++)for(int col=0;col<WB_FLIP_W;col++) {
    int src_y=(bottom?64:0)+row*64/height,index=src_y*WB_FLIP_W+col;
    unsigned a=digit<0?((src_y>=61&&src_y<67&&col>=23&&col<51)?15:0):
      (wb_flip_alpha[digit][index/2]>>((index&1)*4))&15;
    unsigned color=(light*(15-a)+18*a)/15;
    unsigned coverage=wb_flip_corner_alpha(col,row,height,bottom);
    if(coverage==15)f[(y+row)*560+x+col]=flip_gray(color);
    else if(coverage)alpha_pixel(f,x+col,y+row,flip_gray(color),coverage);
  }
}
static void flip_card(uint16_t *f,int x,int y,int height,int before,int after,unsigned elapsed) {
  int half=height/2,middle=y+half;
  bool moving=before!=after && elapsed<WB_FLIP_DURATION_MS && before>=0 && after>=0;
  flip_half(f,x,y,half,after,false,250);
  flip_half(f,x,middle,half,moving?before:after,true,242);
  if(moving) {
    unsigned phase=elapsed<260?elapsed:elapsed-260;
    float progress=(float)phase/260.0f;
    int h=(int)(half*(elapsed<260?cosf(progress*1.57079632679f):sinf(progress*1.57079632679f))+0.5f);
    unsigned light=elapsed<260?250-(unsigned)(progress*80):170+(unsigned)(progress*72);
    if(elapsed<260) {
      box(f,x,middle,WB_FLIP_W,2+(half-h)/8,0x3186);
      flip_half(f,x,middle-h,h,before,false,light);
    } else flip_half(f,x,middle,h,after,true,light);
  }
  box(f,x,middle-1,WB_FLIP_W,2,0x0000);
  box(f,x,middle-3,2,6,0x4208);box(f,x+WB_FLIP_W-2,middle-3,2,6,0x4208);
}
static void flip_clock_face(uint16_t *f,const wb_state_t *s) {
  box(f,0,0,560,170,0);clock_chrome(f,s);bool valid=s->clock_valid;
  int old[6],next[6];wb_flip_digits(s->clock_flip_from,old);wb_flip_digits(s->clock_flip_to,next);
  const int positions[]={12,90,202,280,392,470};
  int h=wb_clock_digit_height(s->clock_preview);
  for(int i=0;i<6;i++)flip_card(f,positions[i],WB_CLOCK_DIGIT_TOP,h,
      valid||s->clock_preview?old[i]:-1,valid||s->clock_preview?next[i]:-1,s->clock_flip_ms);
  for(int i=0;i<2;i++) {
    int x=178+i*190;box(f,x,WB_CLOCK_DIGIT_TOP+h*3/8,6,6,0xffff);box(f,x,WB_CLOCK_DIGIT_TOP+h*5/8,6,6,0xffff);
  }
}
static uint16_t music_color(int x,int h,unsigned style){
  if(h<0)h=0;
  if(h>100)h=100;
  int r,g,b;
  if(style){r=h<50?h*5:255;g=h<55?255:255-(h-55)*5;b=20;}
  else { /* frequency-dependent rainbow matching the reference's colour sweep */
    float hue=x/544.0f*5.0f;int sector=(int)hue;int t=(int)((hue-sector)*255);
    switch(sector){case 0:r=255;g=0;b=255-t;break;case 1:r=255;g=t;b=0;break;case 2:r=255-t;g=255;b=0;break;case 3:r=0;g=255;b=t;break;default:r=0;g=255-t;b=255;break;}
  }
  if(g<0)g=0;
  return (uint16_t)(((r>>3)<<11)|((g>>2)<<5)|(b>>3));
}
static uint16_t music_dim(uint16_t c,unsigned brightness){
  return (uint16_t)((((c>>11)*brightness/255)<<11)|(((((c>>5)&63)*brightness/255))<<5)|((c&31)*brightness/255));
}
static float music_curve(const uint8_t values[64],int x){
  float t=x*63.0f/543;int b=(int)t;t-=b;
  float p0=values[b>0?b-1:0],p1=values[b],p2=values[b<63?b+1:63],p3=values[b<62?b+2:63];
  float v=.5f*((2*p1)+(-p0+p2)*t+(2*p0-5*p1+4*p2-p3)*t*t+(-p0+3*p1-3*p2+p3)*t*t*t);
  /* Monotonic envelope bound: no spline overshoot inventing a new sound peak. */
  return fmaxf(fminf(p1,p2),fminf(fmaxf(p1,p2),v));
}
static void music_crest(uint16_t *f,int x,int previous,int height,int body,unsigned style,unsigned opacity){
  if(height<=0)return;
  int low=height<previous?height:previous,high=height>previous?height:previous;
  if(low<body+1)low=body+1;
  if(high>162)high=162;
  for(int h=low;h<=high;h++){
    uint16_t color=music_color(x,h*100/162,style);
    f[(167-h)*560+8+x]=music_dim(color,opacity);
  }
}
static void music_clock(uint16_t *f,const wb_state_t *s){
  /* Glyph alpha only: no rectangle, dimming, shadow or matte behind the text. */
  bool valid=s->clock_valid&&s->clock_hour>=0&&s->clock_hour<24&&s->clock_minute>=0&&s->clock_minute<60&&
      s->clock_year>=2024&&s->clock_year<2100&&s->clock_month>=1&&s->clock_month<=12&&s->clock_day>=1&&s->clock_day<=31;
  char time[8],date[64];
  if(valid)snprintf(time,sizeof(time),"%02u:%02u",(unsigned)s->clock_hour,(unsigned)s->clock_minute);
  else strcpy(time,"--:--");
  int total=0;for(const char *p=time;*p;p++){int index=*p==':'?10:*p=='-'?11:*p-'0';total+=wb_music_digits[index].width+2;}total-=2;
  int x=(560-total)/2;uint16_t ink=blend565(0xffff,music_color(272,55,s->music_style),24);
  for(const char *p=time;*p;p++){
    int index=*p==':'?10:*p=='-'?11:*p-'0';const wb_music_digit_t *g=&wb_music_digits[index];
    for(int y=0;y<WB_MUSIC_DIGIT_HEIGHT;y++)for(int col=0;col<g->width;col++){
      unsigned alpha=(wb_music_digit_alpha[g->offset+y*((g->width+1)/2)+col/2]>>((col&1)*4))&15;
      alpha_pixel(f,x+col,24+y,ink,alpha);
    }
    x+=g->width+2;
  }
  static const char *week[]={"SUN","MON","TUE","WED","THU","FRI","SAT"};
  unsigned language=s->config.language<3?s->config.language:0,day=s->clock_weekday>=0&&s->clock_weekday<7?(unsigned)s->clock_weekday:0;
  if(valid)snprintf(date,sizeof(date),"%04u.%02u.%02u  %s",(unsigned)s->clock_year,(unsigned)s->clock_month,(unsigned)s->clock_day,language?wb_tr(language,T_SUN+day):week[day]);
  else strcpy(date,"----.--.--");
  int width=0;const unsigned char *p=(const unsigned char *)date;
  while(*p){unsigned c=cp(&p);for(unsigned i=0;i<WB_MUSIC_DATE_COUNT;i++)if(wb_music_date_glyphs[i].cp==c){width+=wb_music_date_glyphs[i].width+1;break;}}
  x=(560-width)/2;p=(const unsigned char *)date;
  while(*p){
    unsigned c=cp(&p);
    for(unsigned i=0;i<WB_MUSIC_DATE_COUNT;i++)if(wb_music_date_glyphs[i].cp==c){
      const wb_music_date_glyph_t *g=&wb_music_date_glyphs[i];
      for(int y=0;y<WB_MUSIC_DATE_HEIGHT;y++)for(int col=0;col<g->width;col++){
        unsigned alpha=(wb_music_date_alpha[g->offset+y*((g->width+1)/2)+col/2]>>((col&1)*4))&15;
        alpha_pixel(f,x+col,104+y,ink,alpha);
      }
      x+=g->width+1;break;
    }
  }
}
static void music_face(uint16_t *f,const wb_state_t *s){
  box(f,0,0,560,170,0);unsigned l=s->config.language;
  const int bottom=167,height=162;uint16_t gradient[163];
  for(int h=0;h<=height;h++)gradient[h]=music_color(0,h*100/height,1);
  int old_crest=(int)(music_curve(s->music.water.crest,0)*height/100);
  int old_echo=(int)(music_curve(s->music.water.echo,0)*height/100);
  for(int x=0;x<544;x++){
    int pixels=(int)(fminf(100,music_curve(s->music.level,x))*height/100);
    uint16_t column=music_color(x,0,0);
    for(int h=0;h<=pixels;h++)f[(bottom-h)*560+8+x]=s->music_style?gradient[h]:column;
    int crest=(int)(music_curve(s->music.water.crest,x)*height/100);
    int echo=(int)(music_curve(s->music.water.echo,x)*height/100);
    if(echo>pixels+1)music_crest(f,x,old_echo,echo,pixels,s->music_style,115);
    if(crest>pixels+1)music_crest(f,x,old_crest,crest,pixels,s->music_style,220);
    old_crest=crest;old_echo=echo;
  }
  /* Larger rounded 3x5px drops with 2px fading tails. Keep the same motion,
   * bounded particle count and matching spectrum colour; no added particles. */
  unsigned count=s->music.water.count;if(count>WB_MUSIC_DROPS)count=WB_MUSIC_DROPS;
  for(unsigned i=0;i<count;i++){
    const wb_music_drop_view_t *p=&s->music.water.drops[i];
    int x=p->x*543/1023;if(x>543)x=543;
    int head=p->height*height/100,len=abs((int)p->tail)*2+2;if(len>10)len=10;
    for(int t=0;t<len;t++){
      int h=head+(p->tail<0?t:-t);
      for(int dx=0;dx<2;dx++){
        int xx=x+dx;if(xx>543||h<1||h>height)continue;
        int body=(int)(fminf(100,music_curve(s->music.level,xx))*height/100);
        if(h<=body)continue;
        unsigned alpha=p->alpha*(unsigned)(len-t)/(unsigned)len*(dx?120:180)/255;
        f[(bottom-h)*560+8+xx]=music_dim(music_color(xx,h*100/height,s->music_style),alpha);
      }
    }
    for(int dy=-2;dy<=2;dy++)for(int dx=-1;dx<=1;dx++){
      int xx=x+dx,h=head+dy;
      if(dx*dx*4+dy*dy>5||xx<0||xx>543||h<1||h>height)continue;
      int body=(int)(fminf(100,music_curve(s->music.level,xx))*height/100);
      if(h<=body)continue;
      unsigned alpha=p->alpha*(unsigned)((dx||abs(dy)==2)?185:255)/255;
      f[(bottom-h)*560+8+xx]=music_dim(music_color(xx,h*100/height,s->music_style),alpha);
    }
  }
  music_clock(f,s);
  if(!s->music.ready||!s->music.active)caption_line(f,170,132,!s->music.ready?(l==WB_EN?"MIC NOT READY":l==WB_ZH_CN?"拾音未就绪":"拾音未就緒"):(l==WB_EN?"STARTING...":l==WB_ZH_CN?"正在开启拾音":"正在開啟拾音"),260,MUTED);
  if(s->clock_preview){rounded(f,WB_CLOCK_EXIT_X,WB_CLOCK_EXIT_Y,WB_CLOCK_EXIT_W,WB_CLOCK_EXIT_H,0x19aa);centered(f,WB_CLOCK_EXIT_X,WB_CLOCK_EXIT_Y+7,WB_CLOCK_EXIT_W,wb_tr(l,T_EXIT_PREVIEW),TEXT);}
}
static void clock_face(uint16_t *f,const wb_state_t *s) {
  if(s->standby_kind==1){music_face(f,s);return;}
  unsigned theme=clock_theme(s->clock_theme);
  if(theme==WB_CLOCK_C3_THEME){flip_clock_face(f,s);return;}
  static const uint16_t accents[]={0xfd20,0xdefb,0xfcb8,0x8f9f,0xf64b};
  uint16_t accent=accents[theme];
  box(f,0,0,560,170,WB_CLOCK_MATTE_BG);clock_chrome(f,s);
  int hour=s->clock_preview?12:s->clock_hour,minute=s->clock_preview?34:s->clock_minute,
      second=s->clock_preview?56:s->clock_second;
  int digits[6]={hour/10,hour%10,minute/10,minute%10,second/10,second%10};
  const int positions[]={32,104,212,284,392,464};
  int height=wb_clock_digit_height(s->clock_preview);
  for(int i=0;i<6;i++) clock_digit(f,positions[i],WB_CLOCK_DIGIT_TOP,height,s->clock_valid || s->clock_preview?digits[i]:-1,theme,accent);
  for(int i=0;i<2;i++) {
    int x=186+i*180;
    box(f,x,WB_CLOCK_DIGIT_TOP+height*3/8,5,5,accent);box(f,x,WB_CLOCK_DIGIT_TOP+height*5/8,5,5,accent);
  }
}
/* The UI task owns both this cache and its immutable visible app snapshot.
 * Cache one composed card per visible slot, not individual pixels per frame. */
static uint16_t *app_cards;
static struct { bool valid; unsigned generation; int index,size; } app_card_keys[WB_APPS_VISIBLE];
static uint16_t *native_pc_base,*native_pc_cards,*native_pc_scratch;
static struct { bool valid; int language,battery,link; } native_pc_key;
static struct { bool valid; unsigned generation; int index,size; } native_card_keys[WB_APPS_VISIBLE];
static void app_card(uint16_t *f,const wb_app_t *a,int size) {
  render_stride=100;clip_left=clip_top=0;clip_right=100;clip_bottom=104;
  box(f,0,0,100,104,CARD);
  if(a->parts==63) {
    int n=size?64:48, left=(100-n)/2, top=4+(64-n)/2;
    for(int y=0;y<n;y++) {
      if(n==64) memcpy(f+(top+y)*100+left,a->icon+y*64,64*sizeof(uint16_t));
      else for(int x=0;x<n;x++)f[(top+y)*100+left+x]=a->icon[(y*64/n)*64+x*64/n];
    }
    uint16_t palette[16];
    for(unsigned alpha=0;alpha<16;alpha++) {
      unsigned r=(((TEXT>>11)&31)*alpha+((CARD>>11)&31)*(15-alpha)+7)/15;
      unsigned g=(((TEXT>>5)&63)*alpha+((CARD>>5)&63)*(15-alpha)+7)/15;
      unsigned b=((TEXT&31)*alpha+(CARD&31)*(15-alpha)+7)/15;
      palette[alpha]=(r<<11)|(g<<5)|b;
    }
    for(int y=0;y<24;y++)for(int x=0;x<96;x++) {
      int p=y*96+x,alpha=(a->label[p/2]>>((p&1)*4))&15;
      f[(73+y)*100+2+x]=palette[alpha];
    }
  } else {icon(f,26,10,48,WB_PC,ACCENT);centered(f,0,73,100,a->name,TEXT);}
  if(a->windows>1) {
    char count[16];snprintf(count,sizeof(count),"%u",a->windows);
    box(f,77,3,20,18,BG);text(f,79,2,count,MUTED,19);
  }
  render_stride=560;clip_left=clip_top=0;clip_right=560;clip_bottom=170;
}
#include "wb_games_art.h"
static bool games_panel(uint16_t *f,const wb_state_t *s){
  const wb_games_t *g=s->games;if(!g)return false;
  int l=s->config.language<3?s->config.language:0,at=g->selected;
  static const char *const titles[3][4]={{"BALLOON FLIGHT","CATCH THE STARS","QUICK DODGE","SNAKE"},{"气球飞行","接星星","极速闪避","贪吃蛇"},{"氣球飛行","接星星","極速閃避","貪吃蛇"}};
  static const char *const rules[3][4]={{"Blow gently to rise. Release to fall.","Move the stick left / right to catch stars.","Move the stick in any direction. 3 lives.","Steer the snake. Avoid walls and yourself."},{"轻吹上升，停止吹气下落，穿过缺口得分。","左右移动摇杆接星星，每颗加10分。","上下左右躲避陨石，每局3次机会。","摇杆控制方向，吃豆得分，避开边缘和自己。"},{"輕吹上升，停止吹氣下落，穿過缺口得分。","左右移動搖桿接星星，每顆加10分。","上下左右躲避隕石，每局3次機會。","搖桿控制方向，吃豆得分，避開邊緣和自己。"}};
  static const uint16_t colors[]={0xfbb6,0xff04,0x4edf,0x5e8c};
  char b[90];uint16_t color=colors[at];
  if(g->phase==WB_G_PICK){
    box(f,150,0,340,28,BG);pixel_text(f,194,7,"POCKET ARCADE",2,0xa61f,290);
    for(int i=0;i<4;i++) {
      int x=12+(i%2)*274,y=38+(i/2)*64;
      rounded(f,x,y+2,262,57,0x0001);rounded(f,x,y,262,57,i==at?colors[i]:0x2948);rounded(f,x+1,y+1,260,55,blend565(0x10a4,colors[i],24));
      arcade_emblem(f,x+34,y+27,i);
      caption_line(f,x+68,y+5,titles[l][i],184,TEXT);
      caption_line(f,x+68,y+29,l==0?(i==0?"BLOW / 45s":i==1?"STICK / 60s":i==2?"STICK / 45s":"STICK / SCORE"):(i==0?"吹气 · 单局计分":"摇杆 · 单局计分"),184,colors[i]);
    }return true;
  }
  if(g->phase!=WB_G_PLAY){
    box(f,150,0,340,28,BG);pixel_text(f,194,7,"POCKET ARCADE",2,0xa61f,290);
    rounded(f,12,38,146,124,blend565(0x10a4,color,16));arcade_emblem(f,85,91,at);
    pixel_text(f,40,137,at==0?"BLOW":"JOYSTICK",1,color,108);
    caption_line(f,178,34,titles[l][at],360,color);
    if(g->phase==WB_G_READY){
      caption_paged(f,178,62,rules[l][at],365,2,0,TEXT);
      caption_line(f,178,102,l==0?"ONE ROUND / YOUR BEST SCORE":l==1?"单局计分 · 挑战自己的纪录":"單局計分 · 挑戰自己的紀錄",365,MUTED);
    }else if(g->phase==WB_G_CAL){
      caption_paged(f,178,65,l==0?"Keep quiet for 1 second. Calibrating microphone...":l==1?"请保持安静1秒，正在校准麦克风…":"請保持安靜1秒，正在校準麥克風…",365,2,0,TEXT);
      rounded(f,182,117,345,8,0x394b);for(int i=0;i<6;i++)box(f,186+i*56,119,36,4,color);
      caption_line(f,178,135,l==0?"LOCAL AUDIO ONLY":l==1?"仅本机拾音 · 不上传录音":"僅本機拾音 · 不上傳錄音",365,MUTED);return true;
    }else if(g->phase==WB_G_MIC_ERROR){
      caption_paged(f,178,68,l==0?"No microphone data. Check microphone and retry.":l==1?"未收到麦克风数据，请检查后重试。":"未收到麥克風資料，請檢查後重試。",365,2,0,0xfaa8);
    }else{
      snprintf(b,sizeof(b),"SCORE  %04d",at==3?game.score:g->score);font_text(f,184,62,b,TEXT,350,true);
      if(at<3){snprintf(b,sizeof(b),"BEST  %04d",g->best[at]);caption_line(f,184,99,b,300,color);}
      else caption_line(f,184,99,l==0?"NICE RUN!":l==1?"再来一局，刷新纪录":"再來一局，刷新紀錄",300,color);
    }
    rounded(f,185,124,190,40,color);caption_line(f,226,134,l==0?(g->phase==WB_G_READY?"START":"PLAY AGAIN"):l==1?(g->phase==WB_G_READY?"开始游戏":"再来一局"):(g->phase==WB_G_READY?"開始遊戲":"再來一局"),140,BG);return true;
  }
  box(f,150,0,340,28,BG);
  unsigned duration=at==1?60000:45000,remaining=g->elapsed<duration?(duration-g->elapsed+999)/1000:0;
  rounded(f,158,2,142,24,0x18e6);snprintf(b,sizeof(b),"%04d PTS",at==3?game.score:g->score);text(f,174,3,b,color,130);
  rounded(f,320,2,130,24,0x18e6);if(at==3)snprintf(b,sizeof(b),"SNAKE");else snprintf(b,sizeof(b),"%02u SEC",remaining);text(f,338,3,b,TEXT,112);
  if(at==3){arcade_snake(f);caption_line(f,180,150,l==0?"STICK TO STEER":l==1?"摇杆控制 · 吃豆得分":"搖桿控制 · 吃豆得分",360,color);return true;}
  clip_left=12;clip_right=548;clip_top=38;clip_bottom=150;
  arcade_sky(f,at,g->elapsed);
  for(int i=0;i<16;i++)if(g->objects[i].live){
    const wb_game_object_t *o=&g->objects[i];int x=20+(int)o->x,y=40+(int)o->y;
    if(at==0){box(f,x-7,38,14,y-38-27,0x298c);box(f,x-7,y+27,14,151-y-27,0x298c);box(f,x-5,38,2,y-38-27,0x4b36);box(f,x-5,y+27,2,151-y-27,0x4b36);box(f,x-9,y-31,18,4,color);box(f,x-9,y+27,18,4,color);box(f,x-6,y-30,12,1,0xff9e);box(f,x-6,y+28,12,1,0xff9e);}
    else if(at==1)arcade_star(f,x,y,6);
    else{box(f,x-2,y-15,4,11,0x72ab);box(f,x-1,y-12,2,10,0xcae8);agent_dot(f,x,y,6,0xcaae);agent_dot(f,x-1,y-2,4,0xfd8f);box(f,x,y-3,2,2,0xff9c);}
  }
  int x=20+(int)g->x,y=40+(int)g->y;
  if(at==0)arcade_balloon(f,x,y,7);
  else if(at==1){rounded(f,x-18,y,36,11,0x9aeb);box(f,x-17,y,34,3,0xff8b);box(f,x-12,y+4,24,2,0xecc7);box(f,x-9,y+10,18,2,0x5a2b);}
  else if(!g->invulnerable||g->elapsed%160<80)arcade_ship(f,x,y,8,g->elapsed/80);
  clip_left=clip_top=0;clip_right=560;clip_bottom=170;
  if(at==0){pixel_text(f,14,156,"BLOW",1,MUTED,40);box(f,52,156,120,5,CARD);box(f,52,156,g->blow*120/100,5,color);}
  else if(at==2){for(int i=0;i<3;i++)chat_heart(f,20+i*22,154,12,i<g->lives?0xfaf4:0x3187);}
  caption_line(f,210,150,l==0?"BACK: END ROUND":l==1?"点左上角返回结束本局":"點左上角返回結束本局",330,MUTED);
  return true;
}
#include "wb_aquarium_art.h"
void wb_render(uint16_t *f, const wb_state_t *s) {
  render_stride=560;
  clip_left=clip_top=0;clip_right=560;clip_bottom=170;
  box(f, 0, 0, 560, 170, BG);
  unsigned l = s->config.language;
  char line[64];
  if(s->ota.stage>=WB_OTA_CHECKING&&s->ota.stage<=WB_OTA_REBOOTING){
    centered(f,0,16,560,"OK board / UPDATE",ACCENT);
    snprintf(line,sizeof(line),"%s   %u%%",s->ota.version,s->ota.percent);centered(f,0,53,560,line,TEXT);
    rounded(f,40,94,480,16,CARD);if(s->ota.percent)rounded(f,40,94,480*(s->ota.percent>100?100:s->ota.percent)/100,16,ACCENT);
    centered(f,0,130,560,s->ota.stage==WB_OTA_REBOOTING?"RESTARTING...":"KEEP POWER CONNECTED",MUTED);return;
  }
  text(f, 12, 3, s->page < 0 ? wb_tr(l, T_HOME) : wb_tr(l, T_BACK), TEXT, 145);
  if(s->page!=WB_AGENT&&s->page!=WB_CHAT)
    text(f, 354, 3, s->helper ? wb_tr(l, T_ONLINE) : wb_tr(l, T_OFFLINE),
         s->helper ? ACCENT : MUTED, 154);
  battery(f, s);
  box(f, 10, 29, 540, 1, 0x2945);
  if (s->calibration_step >= 0) {
    box(f, 0, 0, 560, 170, BG);
    if (s->calibration_step == 5) {
      centered(f, 0, 73, 560, wb_tr(l, T_CAL_SAVED), ACCENT);
      return;
    }
    int k = s->calibration_step < 5 ? s->calibration_step : 0;
    int x = wb_cal_targets[k][0], y = wb_cal_targets[k][1];
    frame(f, x - 12, y - 12, 25, 25, ACCENT);
    box(f, x - 18, y, 37, 1, TEXT);
    box(f, x, y - 18, 1, 37, TEXT);
    box(f, x - 2, y - 2, 5, 5, ACCENT);
    snprintf(line, sizeof(line), "%d / 5", k + 1);
    centered(f, 0, 48, 560, wb_tr(l, T_CALIBRATE), TEXT);
    centered(f, 0, 74, 560,
             wb_tr(l, s->calibration_error ? T_CAL_RETRY : T_CAL_TAP),
             s->calibration_error ? 0xf9a5 : MUTED);
    centered(f, 0, 3, 560, line, ACCENT);
    return;
  }
  if (s->pairing_pin >= 0) {
    centered(f, 0, 45, 560, wb_tr(l, T_BLE), ACCENT);
    snprintf(line, sizeof(line), "%06d", s->pairing_pin);
    centered(f, 0, 88, 560, line, TEXT);
    return;
  }
  if(s->page==WB_AQUARIUM||s->page==WB_AQUARIUM_FACE){aquarium_scene(f,s);return;}
  if(s->page==WB_CLOCK_FACE) {clock_face(f,s);return;}
  if (s->page == WB_HOME) {
    // No title/status bar: only compact battery and actual connection icons.
    box(f,0,0,560,170,0x0841);
    battery(f,s);
    for(int mode=1;mode<=2;mode++) {
      int x=WB_MODE_X+(mode-1)*WB_MODE_GAP;bool active=s->config.connection==mode;
      uint16_t ink=active?0x07ff:0x9cf3;
      rounded(f,x,WB_MODE_Y,WB_MODE_W,WB_MODE_H,active?0x19ca:0x1082);
      if(mode==1) {
        frame(f,x+13,9,16,11,ink);frame(f,x+14,10,14,9,ink);
        box(f,x+16,5,3,5,ink);box(f,x+23,5,3,5,ink);
        box(f,x+19,20,4,6,ink);box(f,x+19,25,12,3,ink);
      }else{
        const unsigned short rune[]={16,24,20,146,81,50,20,50,81,146,20,24,16};
        for(int y=0;y<13;y++)for(int col=0;col<8;col++)if(rune[y]&(128u>>col))box(f,x+14+col*2,3+y*2,2,2,ink);
      }
    }
    int selected = (s->menu_index % WB_FUNCTION_COUNT + WB_FUNCTION_COUNT) % WB_FUNCTION_COUNT;
    static const uint16_t accents[WB_FUNCTION_COUNT] = {0x07ff,0xffe0,0xfbb6,0x07e0,0xfd20,0xb3ff,0x4c9f,0xfc90};
    static const char *names[WB_FUNCTION_COUNT] = {"DESKTOP","VOICE","AQUARIUM","GAMES","AGENT","SETTINGS","CLOCK","LED ART"};
    // Full small V18-style previews, never clipped at the screen edges.
    for(int side=0;side<2;side++) {
      int x=side?456:12, i=wb_menu_page(selected+(side?1:-1));
      int n=s->config.icon_size?38:30;
      int ix=x+(92-n)/2, iy=72;
      uint16_t c=blend565(0x7bef,accents[i],150);
      v18_pill(f,x,60,92,66,0x2104);
      icon(f,ix,iy,n,i,c);icon(f,ix+1,iy,n,i,c);icon(f,ix,iy+1,n,i,c);
      if(l==WB_EN) pixel_text(f,x+22,136,side?"NEXT":"PREV",2,0x8c71,70);
      else centered(f,x,130,92,wb_tr(l,side?T_NEXT_ITEM:T_PREV_ITEM),0x8c71);
    }
    v18_pill(f,118,28,324,124,0x3186);
    v18_pill(f,124,34,312,112,0x1082);
    box(f,124,34,6,112,accents[wb_menu_page(selected)]);
    // Move the content inside a stationary enlarged card. Side previews and
    // the battery never move or overlap the central content.
    clip_left=134;clip_top=38;clip_right=432;clip_bottom=142;
    for(int k=-2;k<=2;k++) {
      int shift=k*WB_MENU_STRIDE+s->menu_offset, i=wb_menu_page(selected+k);
      /* Skip wholly invisible cards before rasterizing their antialiased glyphs. */
      if(156+shift>=clip_right||432+shift<=clip_left)continue;
      int n=s->config.icon_size?56:44;
      int ix=156+(56-n)/2+shift, iy=66+(56-n)/2;
      icon(f,ix,iy,n,i,accents[i]);
      icon(f,ix+1,iy,n,i,accents[i]);icon(f,ix,iy+1,n,i,accents[i]);
      if(l==WB_EN) {
        pixel_text(f,236+shift,77,names[i],4,0xffff,196);
      } else {
        font_text(f,236+shift,72,wb_tr(l,i==WB_CLOCK?T_CLOCK:i==WB_LED?T_LED:i),0xffff,196,true);
      }
    }
    clip_left=clip_top=0;clip_right=560;clip_bottom=170;
    for (int i = 0; i < WB_FUNCTION_COUNT; i++)
      box(f,221+i*18,158,10,5,i==selected?accents[wb_menu_page(selected)]:0x4208);
    return;
  }
  /* The longer Agent title must finish before the PC/event lamps at x=299. */
  centered(f, s->page==WB_AGENT?90:145, 3, s->page==WB_AGENT?196:200,
           wb_tr(l, s->page==WB_CLOCK?T_CLOCK:s->page==WB_WIFI?T_WIFI:s->page==WB_LED?T_LED:s->page), TEXT);
  if(s->page==WB_LED) {
    const wb_led_view_t *led=&s->led;
    rounded(f,12,34,140,120,CARD);
    for(int y=0;y<16;y++)for(int x=0;x<10;x++){
      const uint8_t *rgb=led->preview+(y*10+x)*3;uint16_t c=((rgb[0]>>3)<<11)|((rgb[1]>>2)<<5)|(rgb[2]>>3);
      box(f,47+x*7,38+y*7,6,6,c?c:0x2104);
    }
    text(f,166,36,wb_tr(l,T_LIGHT_ENABLE),TEXT,210);
    rounded(f,380,34,168,33,CARD);
    text(f,390,39,wb_tr(l,led->enabled&&!led->manual?T_ON:T_OFF),led->enabled&&!led->manual?0xfc90:MUTED,86);
    rounded(f,488,41,48,19,led->enabled&&!led->manual?0x81aa:0x4208);
    rounded(f,led->enabled&&!led->manual?518:491,44,15,13,led->enabled&&!led->manual?0xfc90:MUTED);
    if(led->selected<5)snprintf(line,sizeof(line),"%s",wb_tr(l,T_HEART+led->selected));
    else snprintf(line,sizeof(line),"%s %02d",wb_tr(l,T_CUSTOM_FX),led->selected-4);
    centered(f,166,76,382,line,TEXT);
    rounded(f,166,111,104,38,CARD);centered(f,166,119,104,wb_tr(l,T_PREV_ITEM),0xfc90);
    rounded(f,424,111,124,38,CARD);centered(f,424,119,124,wb_tr(l,T_NEXT_ITEM),0xfc90);
    snprintf(line,sizeof(line),"%d / %d",led->ordinal,led->total);centered(f,276,119,142,line,MUTED);
    if(led->error||!led->storage||led->manual)text(f,12,151,wb_tr(l,led->error?T_SAVE_FAILED:!led->storage?T_FX_STORAGE:T_FX_MANUAL),led->error?0xf9a5:MUTED,536);
    return;
  }
  if(s->page==WB_CLOCK) {
    rounded(f,12,34,536,30,CARD);
    text(f,24,37,wb_tr(l,T_CLOCK_ENABLE),TEXT,350);
    text(f,390,37,wb_tr(l,s->clock_enabled?T_ON:T_OFF),s->clock_enabled?0x4c9f:MUTED,70);
    rounded(f,468,37,64,24,s->clock_enabled?0x3355:0x4208);
    rounded(f,s->clock_enabled?508:472,41,20,16,s->clock_enabled?0x4c9f:MUTED);
    rounded(f,12,70,536,30,CARD);
    text(f,24,73,wb_tr(l,T_IDLE_DELAY),TEXT,340);
    snprintf(line,sizeof(line),"%u %s  >",s->clock_idle_seconds,wb_tr(l,T_SECONDS));
    text(f,400,73,line,0x4c9f,140);
    rounded(f,12,106,536,30,CARD);
    text(f,24,109,wb_tr(l,T_CLOCK_THEME),TEXT,190);
    unsigned choice=wb_clock_choice_index((wb_clock_choice_t){s->clock_theme,s->standby_kind,s->music_style});
    snprintf(line,sizeof(line),"%u / %u",choice+1,WB_CLOCK_CHOICE_COUNT);
    caption_line(f,230,112,line,64,MUTED);
    snprintf(line,sizeof(line),"%s  >",wb_tr(l,clock_choice_title(s)));
    caption_line(f,306,112,line,232,0x4c9f);
    if(s->clock_save_error)caption_line(f,12,147,wb_tr(l,T_SAVE_FAILED),400,0xf9a5);
    rounded(f,WB_CLOCK_PREVIEW_X,WB_CLOCK_PREVIEW_Y,WB_CLOCK_PREVIEW_W,WB_CLOCK_PREVIEW_H,0x19aa);
    centered(f,WB_CLOCK_PREVIEW_X,142,WB_CLOCK_PREVIEW_W,wb_tr(l,T_PREVIEW),TEXT);
    return;
  }
  if(s->page==WB_WIFI) {
    box(f,348,0,164,28,BG);
    text(f,354,3,"OK board",ACCENT,158);
    snprintf(line,sizeof(line),"%s%s",wb_tr(l,T_WIFI_STEP1),s->wifi.ssid[0]?s->wifi.ssid:"OK board-...");
    text(f,16,34,line,TEXT,532);
    snprintf(line,sizeof(line),"%s%s",wb_tr(l,T_WIFI_STEP2),s->wifi.active?s->wifi.password:"--------");
    text(f,16,59,line,ACCENT,532);
    text(f,16,84,wb_tr(l,T_WIFI_STEP3),TEXT,532);
    text(f,16,109,wb_tr(l,T_WIFI_STEP4),TEXT,532);
    int label=s->wifi.status==WB_WIFI_CONNECTED?T_WIFI_OK:
      s->wifi.status==WB_WIFI_CONNECTING?T_WIFI_JOINING:s->wifi.status==WB_WIFI_FAILED?T_WIFI_FAIL:
      s->wifi.status==WB_WIFI_EXPIRED?T_WIFI_EXPIRED:s->wifi.active?T_WIFI_ACTIVE:T_WIFI_STARTING;
    text(f,16,143,wb_tr(l,label),s->wifi.status==WB_WIFI_FAILED?0xf9a5:MUTED,s->wifi.active?532:414);
    if(!s->wifi.active) {
      rounded(f,436,141,112,28,CARD);
      centered(f,436,143,112,wb_tr(l,T_WIFI_RESTART),ACCENT);
    }
    return;
  }
  if (s->page == WB_SETTINGS) {
    const unsigned ids[] = {T_LANGUAGE, T_SIZE, T_CONNECTION};
    const char *langs[] = {"English", "简体中文", "繁體中文"};
    for (int i = 0; i < 3; i++) {
      int x=12+i*183,y=34;
      box(f,x,y,170,44,CARD);
      text(f,x+8,y,wb_tr(l,ids[i]),MUTED,154);
      const char *v = "";
      if (i == 0)
        v = langs[l];
      if (i == 1)
        v = wb_tr(l, s->config.icon_size ? T_LARGE : T_SMALL);
      if (i == 2)
        v = wb_tr(l, s->config.connection == 1   ? T_USB
                     : s->config.connection == 2 ? T_BLE
                                                 : T_AUTO);
      text(f,x+8,y+20,v,TEXT,154);
    }
    for(int kind=0;kind<WB_LEVEL_COUNT;kind++) {
      int x=12+kind*183,value=kind==WB_LEVEL_MATRIX?s->led.matrix_level:kind==WB_LEVEL_VOLUME?s->volume:s->config.brightness;
      uint16_t c=kind==WB_LEVEL_MATRIX?0x87ef:kind==WB_LEVEL_VOLUME?0xfd20:ACCENT;
      rounded(f,x,82,170,50,CARD);
      const char *label=kind==WB_LEVEL_MATRIX?(l==WB_EN?"LED":l==WB_ZH_CN?"矩阵亮度":"矩陣亮度"):
        kind==WB_LEVEL_BRIGHTNESS&&l==WB_EN?"Screen":wb_tr(l,kind==WB_LEVEL_VOLUME?T_VOLUME:T_BRIGHTNESS);
      text(f,x+8,83,label,TEXT,96);
      snprintf(line,sizeof(line),"%d%%",value);text(f,x+112,83,line,c,54);
      int left=wb_slider_left(kind),thumb=wb_slider_thumb(kind,value);
      box(f,left,117,WB_SLIDER_SPAN+1,5,0x4208);box(f,left,117,thumb-left+1,5,c);
      rounded(f,thumb-6,111,12,17,c);
    }
    if(s->levels_save_error||s->led.error) {
      box(f,348,0,164,28,BG);text(f,354,3,wb_tr(l,T_SAVE_FAILED),0xf9a5,158);
    }
    rounded(f,12,136,262,32,CARD);
    centered(f,12,140,262,wb_tr(l,T_CALIBRATE),ACCENT);
    rounded(f,286,136,262,32,CARD);
    centered(f,286,140,262,wb_tr(l,T_WIFI),0x87ef);
    return;
  }
  if (s->page == WB_PC) {
    if (!s->helper) {
      centered(f, 0, 75, 560, wb_tr(l, T_HELPER), MUTED);
      return;
    }
    if(!app_cards) {
#ifdef ESP_PLATFORM
      app_cards=heap_caps_malloc(WB_APPS_VISIBLE*100*104*sizeof(uint16_t),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
#else
      app_cards=malloc(WB_APPS_VISIBLE*100*104*sizeof(uint16_t));
#endif
    }
    if(!app_cards) {centered(f,0,75,560,wb_tr(l,T_ERROR),MUTED);return;}
    for (int i = 0; s->apps && i < s->app_visible; i++) {
      int x = 10 + (s->app_first+i) * WB_APP_STRIDE - s->app_offset;
      const wb_app_t *a = &s->apps[i];
      int index=s->app_first+i,slot=index%WB_APPS_VISIBLE;
      uint16_t *card=app_cards+slot*100*104;
      if(!app_card_keys[slot].valid || app_card_keys[slot].generation!=s->app_generation ||
         app_card_keys[slot].index!=index || app_card_keys[slot].size!=s->config.icon_size) {
        app_card(card,a,s->config.icon_size);
        app_card_keys[slot].valid=true;app_card_keys[slot].generation=s->app_generation;
        app_card_keys[slot].index=index;app_card_keys[slot].size=s->config.icon_size;
      }
      int left=x<10?10:x,right=x+100>550?550:x+100;
      if(right>left)for(int y=0;y<104;y++)
        memcpy(f+(36+y)*560+left,card+y*100+left-x,(size_t)(right-left)*sizeof(uint16_t));
    }
    /* Fixed viewport edges hide the partially visible end cards cleanly. */
    box(f,0,36,10,104,BG);box(f,550,36,10,104,BG);
    int range=wb_apps_scroll_range(s->app_count);
    if(range) {
      int width=160*540/(range+540);
      int pos=wb_apps_scroll_pos(s->app_offset,s->app_count,width);
      box(f,200,151,160,3,CARD);box(f,200+pos,151,width,3,ACCENT);
    }
    return;
  }
  if (s->page == WB_GAME) {
    if(games_panel(f,s))return;
    if (!game.active) {
      centered(f, 0, 67, 560, wb_tr(l, T_PRESS), ACCENT);
      return;
    }
    frame(f, 39, 36, 482, 98, MUTED);
    for (int i = 0; i < game.length; i++)
      box(f, 40 + game.x[i] * 12, 37 + game.y[i] * 12, 10, 10,
          i ? 0x4bd2 : ACCENT);
    box(f, 40 + game.food_x * 12, 37 + game.food_y * 12, 10, 10, 0xf9a5);
    snprintf(line, sizeof(line), "%s %d", wb_tr(l, T_SCORE), game.score);
    text(f, 12, 143, line, TEXT, 200);
    if (game.dead) {
      box(f, 148, 62, 264, 45, CARD);
      centered(f, 148, 72, 264, wb_tr(l, T_GAMEOVER), 0xf9a5);
      text(f, 330, 143, wb_tr(l, T_RETRY), ACCENT, 220);
    }
    return;
  }
  if (s->page == WB_AGENT) {
    agent_panel(f,s);
    return;
  }
#if 0
  if(s->page==WB_CHAT) {
    const char*labels[3][9]={
      {"XiaoZhi Wi-Fi","Connect Wi-Fi in Settings","Connecting to XiaoZhi","Bind at xiaozhi.me","Ready","Listening","Thinking","Speaking","Connection failed - retry"},
      {"小智无线对话","请先在设置中连接网络","正在连接小智服务器","请在 xiaozhi.me 绑定设备","已就绪","正在聆听","正在思考","正在回复","连接失败，请重试"},
      {"小智無線對話","請先在設定中連接網路","正在連接小智伺服器","請在 xiaozhi.me 綁定裝置","已就緒","正在聆聽","正在思考","正在回覆","連接失敗，請重試"}};
    int st=s->chat.state>=0&&s->chat.state<=XZ_ERROR?s->chat.state:XZ_ERROR;
    const char *automatic=l==0?"AUTO CONVERSATION":l==1?"自动对话":"自動對話";
    caption_line(f,12,34,s->chat.continuous&&st==XZ_READY?automatic:labels[l][st],378,st==XZ_ERROR?0xf9a5:ACCENT);
    box(f,395,38,1,96,0x2945);
    chat_face(f,s);
    if(st==XZ_ACTIVATE) {
      centered(f,12,66,378,s->chat.code[0]?s->chat.code:"xiaozhi.me",ACCENT);
      caption_paged(f,12,101,l==0?"Bind this device, then wait":l==1?"输入上方验证码，绑定后自动连接":"輸入上方驗證碼，綁定後自動連接",378,1,0,TEXT);
    } else {
      if(s->chat.user_text[0]||s->chat.assistant_text[0]){
        caption_line(f,12,61,l==0?"YOU":"你",36,ACCENT);
        caption_paged(f,48,61,s->chat.user_text,342,1,s->chat.subtitle_age_ms,MUTED);
        caption_line(f,12,87,"AI",36,ACCENT);
        caption_paged(f,48,87,s->chat.assistant_text,342,2,s->chat.subtitle_age_ms,TEXT);
      }else{
        caption_line(f,12,69,l==0?"Say Ni Hao Xiao Zhi or press WAKE":
          l==1?"说“你好小智”，或按右键唤醒":"說「你好小智」，或按右鍵喚醒",378,TEXT);
      }
    }
    const char *buttons[3][WB_CHAT_BUTTON_COUNT]={{"END","PLAY","WAKE / CUT"},
      {"结束对话","逗一下","打断 / 唤醒"},
      {"結束對話","逗一下","打斷 / 喚醒"}};
    for(int i=0;i<WB_CHAT_BUTTON_COUNT;i++){
      int bx=wb_chat_button_x(i),bw=wb_chat_button_w(i);
      rounded(f,bx,WB_CHAT_BUTTON_Y,bw,WB_CHAT_BUTTON_H,i==0&&s->chat.continuous?0x8024:CARD);
      int tw=clock_label_width(buttons[l][i]);
      caption_line(f,bx+(bw-tw)/2,WB_CHAT_BUTTON_Y+4,buttons[l][i],bw,i==0?0xfbd3:i==1?0xbd7f:ACCENT);
    }
    return;
  }
#endif
  unsigned service[] = {T_READY, T_RECORDING, T_PROCESSING,
                        T_READY, T_ERROR,     T_NEED_CONFIG};
  centered(f, 0, 39, 560,
           wb_tr(l, s->helper ? service[s->service <= 5 ? s->service : 4]
                              : T_HELPER),
           MUTED);
  box(f, 102, 77, 356, 65, s->recording ? 0x8024 : CARD);
  icon(f, 124, 90, 36, WB_VOICE, s->recording ? 0xf9a5 : ACCENT);
  centered(f, 174, 96, 260, wb_tr(l, s->recording ? T_RECORDING : T_HOLD),
           TEXT);
  rounded(f,12,77,78,65,CARD);
  const char *delete_label=wb_agent_buttons[l][0],*send_label=wb_agent_buttons[l][2];
  agent_text(f,12+(78-agent_text_width(delete_label,false))/2,96,delete_label,78,false,TEXT);
  rounded(f,470,77,78,65,CARD);
  agent_text(f,470+(78-agent_text_width(send_label,false))/2,96,send_label,78,false,TEXT);
}
/* PC scrolling is composed in the panel's existing physical RGB565 byte order.
 * Only cached graphics are rotated, on cache miss. LCD window/commands and the
 * synchronous full-frame DMA ownership are unchanged. */
static uint16_t *pc_allocate(size_t bytes) {
#ifdef ESP_PLATFORM
  return heap_caps_malloc(bytes,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
#else
  return malloc(bytes);
#endif
}
static void packed_box(uint16_t *f,int x,int y,int w,int h,uint16_t color) {
  uint16_t c=(uint16_t)((color>>8)|(color<<8));
  for(int row=x;row<x+w;row++)
    for(int col=170-y-h;col<170-y;col++)f[row*170+col]=c;
}
bool wb_render_pc_native(uint16_t *f,const wb_state_t *s) {
  if(s->ota.stage>=WB_OTA_CHECKING&&s->ota.stage<=WB_OTA_REBOOTING)return false;
  if(s->page!=WB_PC || !s->helper || s->calibration_step>=0 || s->pairing_pin>=0)return false;
  if(!native_pc_base)native_pc_base=pc_allocate(560*170*2);
  if(!native_pc_cards)native_pc_cards=pc_allocate(WB_APPS_VISIBLE*100*104*2);
  if(!native_pc_scratch)native_pc_scratch=pc_allocate(100*104*2);
  if(!native_pc_base || !native_pc_cards || !native_pc_scratch)return false;
  int battery_style=wb_battery_charge_style(s->battery_percent,s->battery_valid,s->usb,s->charge_state);
  int link=wb_active_link(s->config.connection,s->usb,s->ble);
  if(!native_pc_key.valid || native_pc_key.language!=s->config.language ||
     native_pc_key.battery!=battery_style || native_pc_key.link!=link) {
    wb_state_t empty=*s;empty.apps=NULL;empty.app_count=empty.app_visible=empty.app_first=empty.app_offset=0;
    wb_render(f,&empty);
    wb_pack_rows(native_pc_base,f,0,170);
    native_pc_key.valid=true;native_pc_key.language=s->config.language;
    native_pc_key.battery=battery_style;native_pc_key.link=link;
  }
  memcpy(f,native_pc_base,560*170*2);
  for(int i=0;s->apps && i<s->app_visible;i++) {
    int index=s->app_first+i,slot=index%WB_APPS_VISIBLE;
    uint16_t *card=native_pc_cards+slot*100*104;
    if(!native_card_keys[slot].valid || native_card_keys[slot].generation!=s->app_generation ||
       native_card_keys[slot].index!=index || native_card_keys[slot].size!=s->config.icon_size) {
      app_card(native_pc_scratch,&s->apps[i],s->config.icon_size);
      for(int x=0;x<100;x++)for(int y=0;y<104;y++) {
        uint16_t c=native_pc_scratch[y*100+x];
        card[x*104+103-y]=(uint16_t)((c>>8)|(c<<8));
      }
      native_card_keys[slot].valid=true;native_card_keys[slot].generation=s->app_generation;
      native_card_keys[slot].index=index;native_card_keys[slot].size=s->config.icon_size;
    }
    int x=10+index*WB_APP_STRIDE-s->app_offset;
    int left=x<10?10:x,right=x+100>550?550:x+100;
    for(int row=left;row<right;row++)
      memcpy(f+row*170+30,card+(row-x)*104,104*2);
  }
  int range=wb_apps_scroll_range(s->app_count);
  if(range) {
    packed_box(f,0,141,560,29,BG); /* Remove base's static TAP TO OPEN footer. */
    int width=160*540/(range+540),pos=wb_apps_scroll_pos(s->app_offset,s->app_count,width);
    packed_box(f,200,151,160,3,CARD);packed_box(f,200+pos,151,width,3,ACCENT);
  }
  return true;
}

