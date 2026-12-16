#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
/* One UTF-8 JSON line, bounded in BYTES. An invalid write poisons this session
 * until unsubscribe/reconnect, so a trailing fragment can never be a command. */
typedef struct {char bytes[6000];size_t used;bool rejected;} wb_link_frame_t;
static inline void wb_link_frame_reset(wb_link_frame_t *f){memset(f,0,sizeof(*f));}
static inline int wb_link_frame_push(wb_link_frame_t *f,unsigned char b){
  if(f->rejected)return -1;
  if(b=='\n'){f->bytes[f->used]=0;return 1;}
  if(!b || f->used>=sizeof(f->bytes)-1){f->rejected=true;return -1;}
  f->bytes[f->used++]=(char)b;return 0;
}
