#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include "wb_app_codec.h"

#define WB_APPS_MAX 64
#define WB_APPS_VISIBLE 6
#define WB_APP_STRIDE 108
#define WB_APP_EDGE_PAD 24
#define WB_APP_OVERSCROLL 64
#define WB_APP_EDGE_RESISTANCE 3
#define WB_APP_DRAG_GAIN_NUM 3
#define WB_APP_DRAG_GAIN_DEN 2
#define WB_APP_ICON_BYTES (64*64*2)
#define WB_APP_LABEL_BYTES (96*24/2)
typedef struct {
  char id[24], name[48];
  uint16_t icon[64*64];
  uint8_t label[WB_APP_LABEL_BYTES];
  uint8_t parts;
  uint32_t image_hash; /* v3 cache identity; zero means legacy upload. */
  unsigned windows;
} wb_app_t;
typedef struct {
  wb_app_t items[WB_APPS_VISIBLE];
  unsigned generation;
  int first, count;
  bool valid;
} wb_app_view_t;
typedef struct {
  wb_app_t *active, *stage;
  unsigned generation, pending;
  int count, pending_count;
  bool receiving;
} wb_app_cache_t;
static inline int wb_apps_max_scroll(int count) {
  int n=count*WB_APP_STRIDE-548; return n>0?n:0;
}
/* Resting content includes blank space at both ends. A short list stays
 * left-aligned with the same leading margin, rather than scrolling offscreen. */
static inline int wb_apps_min(int count) {return count>0?-WB_APP_EDGE_PAD:0;}
static inline int wb_apps_max(int count) {
  if(count<=0)return 0;
  int n=count*WB_APP_STRIDE-548+WB_APP_EDGE_PAD;
  return n>wb_apps_min(count)?n:wb_apps_min(count);
}
static inline int wb_apps_clamp(int x,int count) {
  int lo=wb_apps_min(count),hi=wb_apps_max(count);
  return x<lo?lo:x>hi?hi:x;
}
/* Rendering/hit-testing must preserve overscroll, not clamp it back to rest. */
static inline int wb_apps_frame_clamp(int x,int count) {
  if(count<=0)return 0;
  int lo=wb_apps_min(count)-WB_APP_OVERSCROLL;
  int hi=wb_apps_max(count)+WB_APP_OVERSCROLL;
  return x<lo?lo:x>hi?hi:x;
}
static inline int wb_apps_drag(int base,int dx,int count) {
  if(count<=0)return 0;
  int lo=wb_apps_min(count),hi=wb_apps_max(count);
  /* Undo resistance at re-grab so a zero-delta touch cannot jump the row. */
  base=wb_apps_frame_clamp(base,count);
  if(base<lo)base=lo+(base-lo)*WB_APP_EDGE_RESISTANCE;
  if(base>hi)base=hi+(base-hi)*WB_APP_EDGE_RESISTANCE;
  /* Direct 1.5x tracking; never interpolate toward an older touch position. */
  int x=base-dx*WB_APP_DRAG_GAIN_NUM/WB_APP_DRAG_GAIN_DEN;
  if(x<lo)x=lo+(x-lo)/WB_APP_EDGE_RESISTANCE;
  if(x>hi)x=hi+(x-hi)/WB_APP_EDGE_RESISTANCE;
  return wb_apps_frame_clamp(x,count);
}
static inline int wb_apps_first(int offset,int count) {
  if(count<=0)return 0;
  int first=wb_apps_frame_clamp(offset,count)/WB_APP_STRIDE;
  return first<0?0:first>=count?count-1:first;
}
static inline int wb_apps_scroll_range(int count) {return wb_apps_max(count)-wb_apps_min(count);}
static inline int wb_apps_scroll_pos(int offset,int count,int width) {
  int range=wb_apps_scroll_range(count);
  return range?(160-width)*(wb_apps_clamp(offset,count)-wb_apps_min(count))/range:0;
}
static inline int wb_apps_hit(int x,int y,int offset,int count) {
  if(x<10 || x>=550 || y<36 || y>=140) return -1;
  int p=x-10+wb_apps_frame_clamp(offset,count);
  if(p<0)return -1;
  int i=p/WB_APP_STRIDE;
  return i<count && p%WB_APP_STRIDE<100?i:-1;
}
static inline bool wb_apps_begin(wb_app_cache_t *c,unsigned seq,int count) {
  if(!c->active || !c->stage || !seq || count<0 || count>WB_APPS_MAX) return false;
  c->pending=seq;c->pending_count=count;c->receiving=true;
  memset(c->stage,0,sizeof(wb_app_t)*(size_t)count);
  return true;
}
static inline bool wb_apps_id_valid(const char *id) {
  size_t n=strlen(id);if(!n || n>=24) return false;
  for(size_t i=0;i<n;i++) if(!((id[i]>='a'&&id[i]<='z') ||
      (id[i]>='0'&&id[i]<='9') || id[i]=='-')) return false;
  return true;
}
static inline bool wb_apps_metadata(wb_app_cache_t *c,unsigned seq,int i,
                                    const char *id,const char *name,int windows) {
  if(!c->receiving || seq!=c->pending || i<0 || i>=c->pending_count ||
      !wb_apps_id_valid(id) || windows<1 || windows>10000) return false;
  for(int j=0;j<c->pending_count;j++)
    if(j!=i && !strcmp(c->stage[j].id,id)) return false;
  wb_app_t *a=&c->stage[i];
  strncpy(a->id,id,sizeof(a->id)-1);
  strncpy(a->name,name,sizeof(a->name)-1);
  a->windows=(unsigned)windows;a->parts|=32;
  return true;
}
static inline bool wb_apps_part(wb_app_cache_t *c,unsigned seq,int i,int part,
                                const uint8_t *bytes,size_t n) {
  if(!c->receiving || seq!=c->pending || i<0 || i>=c->pending_count ||
      part<0 || part>4 || n!=(size_t)(part==4?WB_APP_LABEL_BYTES:2048)) return false;
  wb_app_t *a=&c->stage[i];
  memcpy(part==4?a->label:((uint8_t *)a->icon+part*2048),bytes,n);
  a->parts|=1u<<part;return true;
}
static inline bool wb_apps_image(wb_app_cache_t *c,unsigned seq,int i,uint32_t hash,bool reuse) {
  if(!c->receiving||seq!=c->pending||i<0||i>=c->pending_count||!hash)return false;
  wb_app_t *a=&c->stage[i];a->image_hash=hash;
  if(!reuse)return true;
  for(int j=0;j<c->count;j++)if(!strcmp(a->id,c->active[j].id)&&hash==c->active[j].image_hash) {
    memcpy(a->icon,c->active[j].icon,sizeof(a->icon));
    memcpy(a->label,c->active[j].label,sizeof(a->label));a->parts|=31;return true;
  }
  return false; /* incomplete stage cannot replace visible icons */
}
static inline bool wb_apps_commit(wb_app_cache_t *c,unsigned seq) {
  if(!c->receiving || seq!=c->pending) return false;
  for(int i=0;i<c->pending_count;i++) if(c->stage[i].parts!=63) return false;
  for(int i=0;i<c->pending_count;i++)if(c->stage[i].image_hash) {
    wb_app_t *a=&c->stage[i];
    uint32_t h=wb_app_hash_bytes(2166136261u,(const uint8_t *)a->icon,sizeof(a->icon));
    h=wb_app_hash_bytes(h,a->label,sizeof(a->label));if(!h)h=1;
    if(h!=a->image_hash)return false;
  }
  wb_app_t *old=c->active;c->active=c->stage;c->stage=old;
  c->count=c->pending_count;
  /* Host sequence IDs restart on reconnect. Use a local monotonic generation
   * for immutable graphics caches and stale-touch checks. */
  if(++c->generation==0) c->generation=1;
  c->receiving=false;return true;
}
