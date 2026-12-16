/* Bounded wire helpers. Protocol reference: xiaozhi-esp32 (MIT), see licenses. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
static inline unsigned xz_be16(const uint8_t*p){return ((unsigned)p[0]<<8)|p[1];}
static inline uint32_t xz_be32(const uint8_t*p){return ((uint32_t)p[0]<<24)|((uint32_t)p[1]<<16)|((uint32_t)p[2]<<8)|p[3];}
static inline void xz_put16(uint8_t*p,unsigned v){p[0]=v>>8;p[1]=v;}
static inline void xz_put32(uint8_t*p,uint32_t v){p[0]=v>>24;p[1]=v>>16;p[2]=v>>8;p[3]=v;}
static inline int xz_hexchar(char c){return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1;}
static inline bool xz_hex16(const char*s,uint8_t*out){
    if(!s||strlen(s)!=32)return false;
    for(int i=0;i<16;i++){int a=xz_hexchar(s[i*2]),b=xz_hexchar(s[i*2+1]);if(a<0||b<0)return false;out[i]=(a<<4)|b;}return true;
}
static inline bool xz_rate(int rate){return rate==8000||rate==12000||rate==16000||rate==24000||rate==48000;}
static inline bool xz_header_value(const char*s){
    if(!s)return false;
    for(;*s;s++)if((unsigned char)*s<32||*s==127)return false;
    return true;
}
static inline bool xz_ws_payload(int version,const uint8_t**p,size_t*n){
    size_t header=version==2?16:version==3?4:0;
    if(*n<header)return false;
    if(version==2&&(xz_be16(*p)!=2||xz_be16(*p+2)!=0||xz_be32(*p+12)!=*n-header))return false;
    if(version==3&&((*p)[0]!=0||xz_be16(*p+2)!=*n-header))return false;
    *p+=header;*n-=header;return *n>0&&*n<=1500;
}
static inline bool xz_udp_packet(const uint8_t*p,size_t n,uint32_t previous){
    return n>16&&n<=1516&&p[0]==1&&xz_be16(p+2)==n-16&&xz_be32(p+12)>previous;
}
typedef struct {size_t used,frame_size,frame_seen;int type;bool message,frame;} xz_assembly_t;
/* WebSocket frames may be split both at the wire level and by the SDK buffer. */
static inline int xz_assemble(xz_assembly_t*s,uint8_t*out,size_t cap,int opcode,bool fin,
                             const void*data,int len,int offset,int total){
    if(len<0||offset<0||total<0||offset>total||len>total-offset)return -1;
    if(offset==0){
        if(s->frame)return -1;
        if(opcode==1||opcode==2){if(s->message)return -1;s->used=0;s->type=opcode;s->message=true;}
        else if(opcode!=0||!s->message)return -1;
        if((size_t)total>cap-s->used)return -1;
        s->frame=true;s->frame_size=total;s->frame_seen=0;
    }
    if(!s->frame||s->frame_size!=(size_t)total||s->frame_seen!=(size_t)offset||(size_t)len>cap-s->used)return -1;
    if(len)memcpy(out+s->used,data,len);
    s->used+=len;s->frame_seen+=len;
    if(s->frame_seen==s->frame_size){s->frame=false;if(fin){s->message=false;return s->used?1:-1;}}
    return 0;
}
/* Preserve UTF-8 boundary when truncating server transcripts. */
static inline void xz_text_copy(char*out,size_t cap,const char*in){
    if(!cap)return;
    size_t n=strlen(in);if(n>=cap){n=cap-1;while(n&&((unsigned char)in[n]&0xc0)==0x80)n--;}
    memcpy(out,in,n);out[n]=0;
}
