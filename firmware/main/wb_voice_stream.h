#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
enum { WB_VOICE_SAMPLES=960, WB_VOICE_LIMIT=16000*60 };
typedef struct {unsigned id,seq,total,used;int16_t pcm[WB_VOICE_SAMPLES];bool failed;} wb_voice_stream_t;
typedef bool (*wb_voice_packet_fn)(const int16_t *pcm,unsigned samples,unsigned seq,void *ctx);
static inline bool wb_voice_stream_emit(wb_voice_stream_t *s,wb_voice_packet_fn send,void *ctx) {
  if(s->failed)return false;
  if(!s->used)return true;
  unsigned n=s->used;
  memset(s->pcm+n,0,(WB_VOICE_SAMPLES-n)*sizeof(int16_t));
  if(!send(s->pcm,n,s->seq,ctx)){s->failed=true;return false;}
  s->seq++;s->total+=n;s->used=0;memset(s->pcm,0,sizeof(s->pcm));return true;
}
static inline bool wb_voice_stream_feed(wb_voice_stream_t *s,const int16_t *p,size_t n,wb_voice_packet_fn send,void *ctx) {
  if(s->failed || !p || n>WB_VOICE_SAMPLES || s->total+s->used+n>WB_VOICE_LIMIT){s->failed=true;return false;}
  for(size_t i=0;i<n;i++){
    s->pcm[s->used++]=p[i];
    if(s->used==WB_VOICE_SAMPLES&&!wb_voice_stream_emit(s,send,ctx))return false;
  }
  return true;
}
