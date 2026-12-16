#pragma once
#include <stdbool.h>
#include <string.h>
#include <stdint.h>
#define WB_OTA_BOARD "okboard-rev20261114"
#define WB_OTA_LAYOUT "ota-v1-16m"
#define WB_OTA_ORIGIN "https://okboard.aibozhineng.com"
#define WB_OTA_CONTRACT "OKBOARD_OTA_CONTRACT_V1:rev20261114:s3:16m:6m"
#define WB_OTA_MAX 0x600000u
static inline bool wb_ota_id_valid(const char *s){if(!s||strlen(s)!=32)return false;for(;*s;s++)if(!((*s>='0'&&*s<='9')||(*s>='a'&&*s<='f')))return false;return true;}
static inline bool wb_ota_version_valid(const char *s){if(!s||!s[0]||strlen(s)>31)return false;for(;*s;s++)if(!((*s>='0'&&*s<='9')||(*s>='A'&&*s<='Z')||(*s>='a'&&*s<='z')||*s=='.'||*s=='_'||*s=='-'))return false;return true;}
static inline bool wb_ota_chunk_valid(unsigned total,unsigned offset,unsigned expected,unsigned length){return total>=288&&total<=WB_OTA_MAX&&offset==expected&&length>0&&length<=3072&&offset<=total&&length<=total-offset;}
static inline bool wb_ota_layout_valid(uint32_t a,uint32_t az,uint32_t b,uint32_t bz,uint32_t d,uint32_t dz){return a==0x10000&&az==WB_OTA_MAX&&b==0x660000&&bz==WB_OTA_MAX&&d==0x650000&&dz==0x2000;}
