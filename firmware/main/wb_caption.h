#pragma once
#include <stddef.h>
#include <stdint.h>
/* Strict bounded UTF-8 decoder: malformed/truncated input consumes one byte. */
static inline uint32_t wb_caption_cp(const char **cursor){
    const unsigned char *p=(const unsigned char *)*cursor;
    uint32_t c=p[0];unsigned n=1;
    if(c>=0xc2&&c<=0xdf){c&=31;n=2;}
    else if(c>=0xe0&&c<=0xef){c&=15;n=3;}
    else if(c>=0xf0&&c<=0xf4){c&=7;n=4;}
    else if(c>=128){(*cursor)++;return 0xfffd;}
    for(unsigned i=1;i<n;i++){
        if(!p[i]||(p[i]&0xc0)!=0x80){(*cursor)++;return 0xfffd;}
        c=(c<<6)|(p[i]&63);
    }
    if((n==2&&c<128)||(n==3&&c<2048)||(n==4&&c<65536)||
       c>0x10ffff||(c>=0xd800&&c<=0xdfff)){(*cursor)++;return 0xfffd;}
    *cursor+=n;return c;
}
/* Never split a UTF-8 character or let a server control code affect layout. */
static inline void wb_caption_copy(char *out,size_t cap,const char *text){
    if(!cap)return;
    size_t used=0;
    while(text&&*text){
        const char *first=text;uint32_t c=wb_caption_cp(&text);
        size_t n=(size_t)(text-first);
        if(c<32||c==127){if(used+1>=cap)break;out[used++]=' ';}
        else if(c==0xfffd){if(used+1>=cap)break;out[used++]='?';}
        else {if(used+n>=cap)break;for(size_t i=0;i<n;i++)out[used++]=first[i];}
    }
    out[used]=0;
}
