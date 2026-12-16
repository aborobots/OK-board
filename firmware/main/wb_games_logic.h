#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <stdlib.h>
enum {WB_G_PICK,WB_G_READY,WB_G_CAL,WB_G_PLAY,WB_G_OVER,WB_G_MIC_ERROR};
typedef struct {float x,y,speed;bool live,scored;} wb_game_object_t;
typedef struct {
  int selected,phase,score,best[3],lives,blow;
  unsigned rng,elapsed,spawn,invulnerable;
  int64_t last,cal_at;
  float x,y,velocity;
  bool nav_held;
  wb_game_object_t objects[16];
} wb_games_t;
static inline bool wb_games_microphone(const wb_games_t *g){return g->selected==0&&(g->phase==WB_G_CAL||g->phase==WB_G_PLAY);}
static inline bool wb_games_running(const wb_games_t *g){return g->phase==WB_G_CAL||g->phase==WB_G_PLAY;}
static inline unsigned wb_games_random(wb_games_t *g){g->rng=g->rng*1664525u+1013904223u;return g->rng>>8;}
static inline float wb_games_axis(int v){return v>300?fminf(1,(v-300)/1200.0f):v<-300?fmaxf(-1,(v+300)/1200.0f):0;}
static inline void wb_games_finish(wb_games_t *g){g->phase=WB_G_OVER;if(g->selected<3&&g->score>g->best[g->selected])g->best[g->selected]=g->score;}
static inline void wb_games_start(wb_games_t *g,int64_t now){
  int selected=g->selected,best[3];memcpy(best,g->best,sizeof(best));unsigned seed=g->rng;
  memset(g,0,sizeof(*g));g->selected=selected;memcpy(g->best,best,sizeof(best));
  g->rng=seed?seed:0x91231u;g->phase=selected==0?WB_G_CAL:WB_G_PLAY;
  g->x=selected==0?60:260;g->y=selected==1?92:52;g->lives=3;g->last=now;g->cal_at=now;g->nav_held=true;
}
/* Fixed 20 ms simulation; UI delays cannot cause unbounded catch-up. */
static inline void wb_games_step(wb_games_t *g,int jx,int jy,int blow){
  g->elapsed+=20;g->spawn+=20;if(g->invulnerable)g->invulnerable-=20;
  if(g->selected==0) {
    g->velocity+=(32-blow*0.95f)*0.02f;g->velocity=fmaxf(-48,fminf(48,g->velocity));g->y+=g->velocity*0.02f;
    if(g->y<6||g->y>98){wb_games_finish(g);return;}
  }else{g->x+=wb_games_axis(jx)*4.6f;g->x=fmaxf(8,fminf(512,g->x));
    if(g->selected==2){g->y+=wb_games_axis(jy)*3;g->y=fmaxf(8,fminf(96,g->y));}}
  unsigned interval=g->selected==0?2200:g->selected==1?550:430;
  if(g->spawn>=interval){g->spawn=0;for(int i=0;i<16;i++)if(!g->objects[i].live){
    wb_game_object_t *o=&g->objects[i];*o=(wb_game_object_t){.live=true};
    if(g->selected==0){o->x=530;o->y=30+wb_games_random(g)%45;o->speed=65;}
    else{o->x=12+wb_games_random(g)%496;o->y=-6;o->speed=26+wb_games_random(g)%30;}break;}}
  for(int i=0;i<16;i++){wb_game_object_t *o=&g->objects[i];if(!o->live)continue;
    if(g->selected==0){o->x-=o->speed*0.02f;
      if(fabsf(o->x-g->x)<13&&fabsf(g->y-o->y)>20){wb_games_finish(g);return;}
      if(!o->scored&&o->x<g->x-13){o->scored=true;g->score+=10;}if(o->x<-20)o->live=false;
    }else{o->y+=o->speed*0.02f;
      if(fabsf(o->x-g->x)<(g->selected==1?20:13)&&fabsf(o->y-g->y)<10){
        o->live=false;if(g->selected==1)g->score+=10;
        else if(!g->invulnerable){g->lives--;g->invulnerable=800;if(!g->lives){wb_games_finish(g);return;}}
      }if(o->y>112)o->live=false;}
  }
  if(g->selected==2)g->score=(int)(g->elapsed/100);
  if(g->elapsed>=(g->selected==1?60000u:45000u))wb_games_finish(g);
}
static inline void wb_games_update(wb_games_t *g,int x,int y,bool press,int blow,bool mic_ready,bool signal,int64_t now){
  if(g->phase==WB_G_PICK){
    bool moved=x>700||x<-700||y>700||y<-700;
    if(moved&&!g->nav_held){int n=g->selected+(abs(x)>abs(y)?(x>0?1:-1):(y>0?2:-2));g->selected=(n+4)%4;}
    g->nav_held=moved;if(press)g->phase=WB_G_READY;return;
  }
  if(g->phase==WB_G_READY||g->phase==WB_G_OVER||g->phase==WB_G_MIC_ERROR){if(press)wb_games_start(g,now);return;}
  if(g->selected==3)return; /* original snake engine is preserved */
  g->blow=blow;
  if(g->phase==WB_G_CAL){if(mic_ready&&signal){g->phase=WB_G_PLAY;g->last=now;}else if(now-g->cal_at>4000000)g->phase=WB_G_MIC_ERROR;return;}
  if(g->selected==0&&!signal){g->phase=WB_G_MIC_ERROR;return;}
  if(now<g->last){g->last=now;return;}
  if(now-g->last>100000)g->last=now-100000;
  while(g->phase==WB_G_PLAY&&now-g->last>=20000){g->last+=20000;wb_games_step(g,x,y,blow);}
}
static inline void wb_games_tap(wb_games_t *g,int x,int y,int64_t now){
  if(y<30&&x<145){g->phase=WB_G_PICK;return;}
  if(g->phase==WB_G_PICK&&x>=12&&x<548&&y>=38&&y<162){g->selected=(y>=102?2:0)+(x>=280?1:0);g->phase=WB_G_READY;return;}
  if((g->phase==WB_G_READY||g->phase==WB_G_OVER||g->phase==WB_G_MIC_ERROR)&&x>=185&&x<=375&&y>=120&&y<166)wb_games_start(g,now);
}
