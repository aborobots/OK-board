/* Speech-model scratch is CPU-only, not DMA. Use ESP-SR's matching PSRAM
 * allocator/free format without changing system malloc or LCD/I2S allocators. */
#include <stddef.h>
#include <stdint.h>
#include <limits.h>
#ifndef WB_WAKE_MEM_TEST
#include "dl_lib.h"
#endif
void *__wrap_dl_lib_calloc(int count,int size,int align){
    if(count<=0||size<=0||align<0||
       (align&&(align&(align-1)))||
       (size_t)count>((size_t)INT_MAX-(size_t)align-4)/(size_t)size)return NULL;
    return dl_lib_calloc_psram(count,size,align);
}
