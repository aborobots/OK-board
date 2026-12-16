#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
static inline int wb_hex(char c) {
    return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:c>='A'&&c<='F'?c-'A'+10:-1;
}
/* Reject malformed, duplicate, truncated and NUL-containing fields. */
static inline bool wb_form_field(const char *body,const char *name,char *out,size_t size) {
    bool found=false;size_t key=strlen(name);
    for(const char *p=body;*p;) {
        const char *end=strchr(p,'&');if(!end) end=p+strlen(p);
        if((size_t)(end-p)>key && !memcmp(p,name,key) && p[key]=='=') {
            if(found) return false;
            found=true;size_t n=0;
            for(const char *q=p+key+1;q<end;q++) {
                unsigned char c=*q;
                if(c=='+') c=' ';
                else if(c=='%') {
                    if(end-q<3 || wb_hex(q[1])<0 || wb_hex(q[2])<0) return false;
                    c=(wb_hex(q[1])<<4)|wb_hex(q[2]);q+=2;
                }
                if(!c || n+1>=size) return false;
                out[n++]=(char)c;
            }
            out[n]=0;
        }
        p=*end?end+1:end;
    }
    return found;
}
static inline bool wb_wifi_credentials_valid(const char *ssid,const char *pass) {
    size_t s=strlen(ssid),p=strlen(pass);
    if(!s || s>32 || p>64 || (p>0 && p<8)) return false;
    if(p==64) for(size_t i=0;i<p;i++) if(wb_hex(pass[i])<0) return false;
    return true;
}
