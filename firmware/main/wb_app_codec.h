#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
/* Lossless RGB565-word PackBits; bounded and allocation free. Not an image resize. */
static inline bool wb_app_unpack(const uint8_t *src,size_t n,uint8_t *dst,size_t want) {
  size_t at=0,out=0;
  while(at<n) {
    unsigned tag=src[at++],words=(tag&127)+1,bytes=words*2;
    if(bytes>want-out)return false;
    if(tag&128) {
      if(n-at<2)return false;
      for(unsigned i=0;i<words;i++){dst[out++]=src[at];dst[out++]=src[at+1];}
      at+=2;
    } else {
      if(n-at<bytes)return false;
      for(unsigned i=0;i<bytes;i++)dst[out++]=src[at++];
    }
  }
  return out==want;
}
static inline uint32_t wb_app_hash_bytes(uint32_t hash,const uint8_t *p,size_t n) {
  while(n--){hash^=*p++;hash*=16777619u;}return hash;
}
