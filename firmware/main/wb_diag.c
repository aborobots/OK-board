#include "wb_diag.h"
#include "wb.h"
#include "wb_codec.h"
#include "wb_audio_safety.h"
#include "wb_amp.h"
#include "esp_app_desc.h"
#include "esp_attr.h"
#include "esp_system.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_memory_utils.h"
#include "esp_debug_helpers.h"
#include "esp_cpu_utils.h"
#include "esp_private/panic_internal.h"
#include "xtensa_context.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <inttypes.h>
#include <stdio.h>

#define DIAG_MAGIC 0x58443232u
#define DIAG_PANIC 0x50414e49u
typedef struct {
    uint32_t magic, stage, heap, largest, stack;
    uint32_t panic, core, exception, cause, fault_addr, pc, caller, sp;
    uint32_t check_error, check_line;
    uint32_t trace[8];
} diag_t;
static RTC_NOINIT_ATTR volatile diag_t rtc;
static diag_t previous;
static unsigned reset_reason;
static bool initialized;
static volatile unsigned lcd_errors,lcd_last_error;
void wb_diag_display_error(unsigned error){lcd_last_error=error;lcd_errors++;}

void wb_diag_init(void) {
    if(initialized)return;
    reset_reason = esp_reset_reason();
    previous = (diag_t){0};
    if (reset_reason != ESP_RST_POWERON && rtc.magic == DIAG_MAGIC)
        previous = rtc;
    rtc = (diag_t){.magic = DIAG_MAGIC};
    initialized = true;
}

/* Numeric breadcrumbs only. LED callers are serialized by their own gate;
 * never call from an ISR or a scheduler critical section. */
void wb_diag_stage(unsigned stage) {
    rtc.heap = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    rtc.largest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    rtc.stack = uxTaskGetStackHighWaterMark(NULL);
    rtc.stage = stage;
}

/* Keep the original IDF panic handler. Only retain registers/PCs in RTC RAM.
 * No heap allocation, strings, transport, mutexes or NVS in panic context. */
extern void __real_esp_panic_handler(panic_info_t *info);
extern void __real__esp_error_check_failed(esp_err_t rc, const char *file, int line,
                                         const char *function, const char *expression)
    __attribute__((noreturn));
void IRAM_ATTR __wrap__esp_error_check_failed(esp_err_t rc, const char *file, int line,
                                             const char *function, const char *expression) {
    if (rtc.magic == DIAG_MAGIC) {
        rtc.check_error = rc;
        rtc.check_line = line;
    }
    __real__esp_error_check_failed(rc, file, line, function, expression);
}
void IRAM_ATTR __wrap_esp_panic_handler(panic_info_t *info) {
    wb_amp_emergency_off();
    if (rtc.magic == DIAG_MAGIC && rtc.panic != DIAG_PANIC && info) {
        rtc.panic = DIAG_PANIC;
        rtc.core = info->core;
        rtc.exception = info->exception;
        rtc.pc = (uint32_t)info->addr;
        const XtExcFrame *frame = info->frame;
        if (frame && esp_ptr_internal(frame)) {
            rtc.pc = frame->pc;
            rtc.caller = frame->a0;
            rtc.sp = frame->a1;
            rtc.cause = frame->exccause;
            rtc.fault_addr = frame->excvaddr;
            esp_backtrace_frame_t bt = {
                .pc = frame->pc, .sp = frame->a1, .next_pc = frame->a0,
                .exc_frame = frame};
            rtc.trace[0] = esp_cpu_process_stack_pc(bt.pc);
            for (unsigned i = 1; i < 8 && bt.next_pc && esp_stack_ptr_is_sane(bt.sp); ++i) {
                if (!esp_backtrace_get_next_frame(&bt)) break;
                rtc.trace[i] = esp_cpu_process_stack_pc(bt.pc);
            }
        }
    }
    __real_esp_panic_handler(info);
}

void wb_diag_send(void) {
    char json[1024],elf_sha[17];
    const esp_app_desc_t *app=esp_app_get_description();
    for(unsigned i=0;i<8;i++)snprintf(elf_sha+i*2,3,"%02x",app->app_elf_sha256[i]);
    const diag_t *p = &previous;
    snprintf(json, sizeof(json),
        "{\"t\":\"xz_diag\",\"diag_v\":3,\"reset\":%u,\"uptime_ms\":%" PRIi64
        ",\"stage\":%" PRIu32 ",\"heap\":%" PRIu32 ",\"largest\":%" PRIu32 ",\"stack\":%" PRIu32
        ",\"previous_stage\":%" PRIu32 ",\"previous_heap\":%" PRIu32
        ",\"previous_largest\":%" PRIu32 ",\"previous_stack\":%" PRIu32
        ",\"panic\":%d,\"core\":%" PRIu32 ",\"exception\":%" PRIu32
        ",\"cause\":%" PRIu32 ",\"fault_addr\":%" PRIu32 ",\"pc\":%" PRIu32
        ",\"caller\":%" PRIu32 ",\"sp\":%" PRIu32
        ",\"check_error\":%" PRIu32 ",\"check_line\":%" PRIu32
        ",\"heap_now\":%u,\"largest_now\":%u,\"dma_free\":%u,\"dma_largest\":%u,\"internal_min\":%u,\"psram_free\":%u"
        ",\"codec_stack_min\":%u,\"codec_error\":%d,\"audio_error\":%d,\"lcd_errors\":%u,\"lcd_error\":%u,\"elf\":\"%s\",\"app_ver\":\"%s\""
        ",\"trace\":[%" PRIu32 ",%" PRIu32 ",%" PRIu32 ",%" PRIu32 ",%" PRIu32 ",%" PRIu32 ",%" PRIu32 ",%" PRIu32 "]}",
        reset_reason, esp_timer_get_time() / 1000,
        rtc.stage, rtc.heap, rtc.largest, rtc.stack,
        p->stage, p->heap, p->largest, p->stack,
        p->panic == DIAG_PANIC, p->core, p->exception, p->cause, p->fault_addr,
        p->pc, p->caller, p->sp, p->check_error, p->check_line,
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA),
        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA),
        (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
        wb_codec_stack_min(),wb_codec_last_error(),wb_audio_last_error(),lcd_errors,lcd_last_error,elf_sha,app->version,
        p->trace[0], p->trace[1], p->trace[2], p->trace[3],
        p->trace[4], p->trace[5], p->trace[6], p->trace[7]);
    wb_transport_send(json);
}
