/*
 * SPDX-FileCopyrightText: Copyright 2026 OSPTEK
 * SPDX-License-Identifier: CC-BY-4.0
 *
 * https://github.com/osptek
 */

#include <stdio.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/spi_master.h"
#include "driver/ledc.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_timer.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_panel_ops.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "nvs_flash.h"
#include "nvs.h"
#include <time.h>

#include "lvgl.h"
#include "lv_demos.h"

#include "esp_lcd_axs15231b.h"
#include "joystick_button.h"
#include "wb.h"
#include "wb_pixels.h"
#include "wb_wifi.h"
#include "wb_lcd_io.h"
#include "wb_diag.h"
#include "wb_audio_safety.h"
#include "wb_display_start.h"
#include "wb_boot_logo.h"

static const char *TAG = "example";
static SemaphoreHandle_t lvgl_mux = NULL;
static lv_color_t *landscape_rotate_buf = NULL;
static esp_lcd_panel_handle_t native_panel;
static uint16_t *native_frame;
static SemaphoreHandle_t native_lcd_done;
static wb_display_start_t native_display_start;
static int64_t native_logo_visible_at;
static void native_brightness(int level) {
    static int applied=-1;
    int safe=wb_display_start_level(&native_display_start,level,esp_timer_get_time());
    if(safe==applied)return;
    if(ledc_set_duty(LEDC_LOW_SPEED_MODE,LEDC_CHANNEL_0,safe*255/100)==ESP_OK &&
       ledc_update_duty(LEDC_LOW_SPEED_MODE,LEDC_CHANNEL_0)==ESP_OK)applied=safe;
}

static bool native_lcd_transfer_done(esp_lcd_panel_io_handle_t panel_io,
                                     esp_lcd_panel_io_event_data_t *edata,
                                     void *user_ctx)
{
    BaseType_t task_woken = pdFALSE;
    if (native_lcd_done) {
        xSemaphoreGiveFromISR(native_lcd_done, &task_woken);
    }
    return task_woken == pdTRUE;
}

static void native_reveal_boot_logo(void)
{
    wb_display_first_frame(&native_display_start,true,esp_timer_get_time());
    // A tick-based 100ms sleep can end before 100000us has actually elapsed.
    // Poll the same guard used by the backlight, rather than lighting it once
    // at that boundary and accidentally leaving the whole startup dark.
    while(!wb_display_start_level(&native_display_start,40,esp_timer_get_time()))
        vTaskDelay(pdMS_TO_TICKS(10));
    native_brightness(40);
    native_logo_visible_at=esp_timer_get_time();
}
static void native_finish_boot_logo(void)
{
    // Startup work runs while the logo is visible. Wait only its remainder,
    // never add a full splash delay after network/BLE/audio initialization.
    while(native_logo_visible_at && esp_timer_get_time()-native_logo_visible_at<WB_BOOT_LOGO_HOLD_US)
        vTaskDelay(pdMS_TO_TICKS(10));
    native_logo_visible_at=0;
}

static bool native_send_frame(const uint16_t *frame)
{
    /* The IO owns persistent DMA buffers and drains submitted transactions
     * before return. No retry can reuse a live DMA source or wait for a callback
     * that was never queued. Timeout poisons the IO until reboot, not the heap. */
    esp_err_t e=ESP_OK;
    for(unsigned attempt=0;attempt<2;attempt++){
        while(xSemaphoreTake(native_lcd_done,0)==pdTRUE){}
        e=esp_lcd_panel_draw_bitmap(native_panel,0,0,170,560,frame);
        if(e==ESP_OK && xSemaphoreTake(native_lcd_done,pdMS_TO_TICKS(2000))!=pdTRUE)e=ESP_ERR_TIMEOUT;
        if(e==ESP_OK)return true;
        wb_diag_display_error(e);
        if(e!=ESP_ERR_NO_MEM)break;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    static int64_t last_log;
    int64_t now=esp_timer_get_time();
    if(!last_log||now-last_log>5000000){ESP_LOGE(TAG,"LCD frame deferred: %s",esp_err_to_name(e));last_log=now;}
    return false;
}

static void native_reverse_frame(void)
{
    for (int i = 0, j = 170 * 560 - 1; i < j; ++i, --j) {
        uint16_t v = native_frame[i];
        native_frame[i] = native_frame[j];
        native_frame[j] = v;
    }
}

static void native_flush_frame(void)
{
    // Remove a stale completion token before queuing a new DMA transfer.
    while (xSemaphoreTake(native_lcd_done, 0) == pdTRUE) {}
    // Rotate all output, including the startup clear, without changing LCD registers.
    native_reverse_frame();
    (void)native_send_frame(native_frame);
    // DMA has finished. Restore logical backing data for the next draw.
    native_reverse_frame();
}

/* LCD size */
#define EXAMPLE_LCD_H_RES   (170)
#define EXAMPLE_LCD_V_RES   (560)

#if LV_COLOR_DEPTH == 16
#define LV_COLOR_FORMAT (LV_COLOR_FORMAT_RGB565)
#define LCD_COLOR_DEPTH (16)
#elif LV_COLOR_DEPTH >= 24
#define LV_COLOR_FORMAT (LV_COLOR_FORMAT_RGB888)
#define LCD_COLOR_DEPTH (24)
#endif

/* LCD settings */
#define EXAMPLE_LCD_SPI_NUM         (SPI2_HOST)
#define EXAMPLE_LCD_PIXEL_CLK_HZ    (40 * 1000 * 1000)
#define EXAMPLE_LCD_DRAW_BUFF_HEIGHT (EXAMPLE_LCD_V_RES)

/* LCD pins */
#define EXAMPLE_LCD_BK_LIGHT_ON_LEVEL 1
#define EXAMPLE_LCD_BK_LIGHT_OFF_LEVEL !EXAMPLE_LCD_BK_LIGHT_ON_LEVEL
#define EXAMPLE_PIN_NUM_LCD_CS (GPIO_NUM_16)
#define EXAMPLE_PIN_NUM_LCD_DC (GPIO_NUM_17)
#define EXAMPLE_PIN_NUM_LCD_SCLK (GPIO_NUM_18)
#define EXAMPLE_PIN_NUM_LCD_MOSI (GPIO_NUM_15)
#define EXAMPLE_PIN_NUM_LCD_RST (GPIO_NUM_8)
#define EXAMPLE_PIN_NUM_BK_LIGHT (GPIO_NUM_3)

/* Touch settings */
#define EXAMPLE_TOUCH_I2C_NUM       (0)
#define EXAMPLE_TOUCH_I2C_CLK_HZ    (400000)

/* LCD touch pins */
#define EXAMPLE_TOUCH_I2C_SCL       (GPIO_NUM_5)
#define EXAMPLE_TOUCH_I2C_SDA       (GPIO_NUM_6)
#define EXAMPLE_TOUCH_RST           (GPIO_NUM_4)
#define EXAMPLE_TOUCH_INT           (GPIO_NUM_7)

static const gpio_num_t board_keys[] = {GPIO_NUM_48, GPIO_NUM_21, GPIO_NUM_47};

static void board_keys_init(void)
{
    const gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << GPIO_NUM_48) | (1ULL << GPIO_NUM_21) | (1ULL << GPIO_NUM_47),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&cfg));
}

static int board_key_pressed(void)
{
    static uint8_t previous, stable;
    uint8_t raw = 0;
    for (unsigned i = 0; i < sizeof(board_keys) / sizeof(board_keys[0]); ++i) {
        if (!gpio_get_level(board_keys[i])) raw |= 1U << i;
    }
    const uint8_t presses = raw == previous ? raw & ~stable : 0;
    if (raw == previous) stable = raw;
    previous = raw;
    switch (presses) {
    case 1: return 0;
    case 2: return 1;
    case 4: return 2;
    default: return -1;
    }
}

esp_lcd_touch_handle_t tp = NULL;

#define EXAMPLE_LVGL_TICK_PERIOD_MS 2
#define EXAMPLE_LVGL_TASK_MAX_DELAY_MS 500
#define EXAMPLE_LVGL_TASK_MIN_DELAY_MS 1
#define EXAMPLE_LVGL_TASK_STACK_SIZE (4 * 1024)
#define EXAMPLE_LVGL_TASK_PRIORITY 2

static bool example_notify_lvgl_flush_ready(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_io_event_data_t *edata, void *user_ctx)
{
    lv_disp_drv_t *disp_driver = (lv_disp_drv_t *)user_ctx;
    lv_disp_flush_ready(disp_driver);
    return false;
}

static void example_lvgl_flush_cb(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *color_map)
{
    esp_lcd_panel_handle_t panel_handle = (esp_lcd_panel_handle_t)drv->user_data;
    // LVGL renders a logical 560x170 landscape frame. The SPI variant of
    // this panel does not reliably support MADCTL swap_xy, so rotate the
    // complete frame into its native 170x560 memory layout before DMA.
    if (landscape_rotate_buf && area->x1 == 0 && area->y1 == 0 &&
        area->x2 == 559 && area->y2 == 169) {
        for (int y = 0; y < 170; y++) {
            for (int x = 0; x < 560; x++) {
                landscape_rotate_buf[x * 170 + (169 - y)] = color_map[y * 560 + x];
            }
        }
        esp_lcd_panel_draw_bitmap(panel_handle, 0, 0, 170, 560, landscape_rotate_buf);
    } else {
        // Fallback retained for startup/diagnostic partial refreshes.
        esp_lcd_panel_draw_bitmap(panel_handle, area->x1, area->y1,
                                  area->x2 + 1, area->y2 + 1, color_map);
    }
}

static SemaphoreHandle_t touch_mux = NULL;

static void example_lvgl_touch_cb(lv_indev_drv_t *drv, lv_indev_data_t *lv_data)
{
    esp_lcd_touch_handle_t tp = (esp_lcd_touch_handle_t)drv->user_data;
    assert(tp);

    // 创建结构体用于存储触点信息
    esp_lcd_touch_point_data_t point;
    uint8_t tp_cnt = 0;

    /* 1. 读取硬件原始数据 */
    if (xSemaphoreTake(touch_mux, 0) == pdTRUE) {
        esp_lcd_touch_read_data(tp);
        xSemaphoreGive(touch_mux); // 必须释放，防止死锁
    }

    /* 2. 获取解析后的触点数据 */
    // 这里我们只请求 1 个点 (max_point_cnt = 1)
    esp_err_t err = esp_lcd_touch_get_data(tp, &point, &tp_cnt, 1);

    /* 3. 反馈给 LVGL */
    if (err == ESP_OK && tp_cnt > 0) {
        lv_data->point.x = point.x;
        lv_data->point.y = point.y;
        lv_data->state = LV_INDEV_STATE_PRESSED;
        
        // printf("x:%d,y:%d\n", point.x, point.y);
    } else {
        lv_data->state = LV_INDEV_STATE_RELEASED;
    }
}

static void example_touch_isr_cb(esp_lcd_touch_handle_t tp)
{
    BaseType_t xHigherPriorityTaskWoken = pdFALSE;
    xSemaphoreGiveFromISR(touch_mux, &xHigherPriorityTaskWoken);

    if (xHigherPriorityTaskWoken) {
        portYIELD_FROM_ISR();
    }
}

static void example_increase_lvgl_tick(void *arg)
{
    /* 告诉 LVGL 已经过去了多少毫秒*/
    lv_tick_inc(EXAMPLE_LVGL_TICK_PERIOD_MS);
}

static bool example_lvgl_lock(int timeout_ms)
{
    assert(lvgl_mux && "bsp_display_start must be called first");

    const TickType_t timeout_ticks = (timeout_ms == -1) ? portMAX_DELAY : pdMS_TO_TICKS(timeout_ms);
    return xSemaphoreTake(lvgl_mux, timeout_ticks) == pdTRUE;
}

static void example_lvgl_unlock(void)
{
    assert(lvgl_mux && "bsp_display_start must be called first");
    xSemaphoreGive(lvgl_mux);
}

static void example_lvgl_port_task(void *arg)
{
    ESP_LOGI(TAG, "Starting LVGL task");
    uint32_t task_delay_ms = EXAMPLE_LVGL_TASK_MAX_DELAY_MS;
    while (1)
    {
        // 由于 LVGL API 不是线程安全的，因此锁定互斥体
        if (example_lvgl_lock(-1))
        {
            task_delay_ms = lv_timer_handler();
            // 释放互斥锁
            example_lvgl_unlock();
        }
        if (task_delay_ms > EXAMPLE_LVGL_TASK_MAX_DELAY_MS)
        {
            task_delay_ms = EXAMPLE_LVGL_TASK_MAX_DELAY_MS;
        }
        else if (task_delay_ms < EXAMPLE_LVGL_TASK_MIN_DELAY_MS)
        {
            task_delay_ms = EXAMPLE_LVGL_TASK_MIN_DELAY_MS;
        }
        vTaskDelay(pdMS_TO_TICKS(task_delay_ms));
    }
}

typedef struct {
    lv_obj_t *front;
    lv_obj_t *next;
    int16_t resting_y;
} flip_unit_t;

static flip_unit_t hour_unit;
static flip_unit_t minute_unit;
static lv_obj_t *seconds_label;
static lv_obj_t *date_label;
static uint32_t clock_seconds = 12 * 3600 + 59 * 60 + 50;

static void anim_set_y(void *obj, int32_t value)
{
    lv_obj_set_y((lv_obj_t *)obj, value);
}

static void anim_set_text_opa(void *obj, int32_t value)
{
    lv_obj_set_style_text_opa((lv_obj_t *)obj, (lv_opa_t)value, 0);
}

static void flip_ready_cb(lv_anim_t *anim)
{
    flip_unit_t *unit = (flip_unit_t *)anim->user_data;
    lv_obj_t *old = unit->front;
    unit->front = unit->next;
    unit->next = old;
    lv_obj_add_flag(unit->next, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_y(unit->front, unit->resting_y);
    lv_obj_set_style_text_opa(unit->front, LV_OPA_COVER, 0);
}

static void flip_to(flip_unit_t *unit, int value)
{
    char text[3];
    snprintf(text, sizeof(text), "%02d", value);
    lv_label_set_text(unit->next, text);
    lv_obj_clear_flag(unit->next, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_y(unit->next, unit->resting_y + 86);
    lv_obj_set_style_text_opa(unit->next, LV_OPA_20, 0);

    lv_anim_t out;
    lv_anim_init(&out);
    lv_anim_set_var(&out, unit->front);
    lv_anim_set_exec_cb(&out, anim_set_y);
    lv_anim_set_values(&out, unit->resting_y, unit->resting_y - 72);
    lv_anim_set_time(&out, 420);
    lv_anim_set_path_cb(&out, lv_anim_path_ease_in);
    lv_anim_start(&out);

    lv_anim_t fade_out;
    lv_anim_init(&fade_out);
    lv_anim_set_var(&fade_out, unit->front);
    lv_anim_set_exec_cb(&fade_out, anim_set_text_opa);
    lv_anim_set_values(&fade_out, LV_OPA_COVER, LV_OPA_10);
    lv_anim_set_time(&fade_out, 300);
    lv_anim_start(&fade_out);

    lv_anim_t in;
    lv_anim_init(&in);
    lv_anim_set_var(&in, unit->next);
    lv_anim_set_exec_cb(&in, anim_set_y);
    lv_anim_set_values(&in, unit->resting_y + 86, unit->resting_y);
    lv_anim_set_time(&in, 520);
    lv_anim_set_path_cb(&in, lv_anim_path_overshoot);
    lv_anim_set_user_data(&in, unit);
    lv_anim_set_ready_cb(&in, flip_ready_cb);
    lv_anim_start(&in);

    lv_anim_t fade_in;
    lv_anim_init(&fade_in);
    lv_anim_set_var(&fade_in, unit->next);
    lv_anim_set_exec_cb(&fade_in, anim_set_text_opa);
    lv_anim_set_values(&fade_in, LV_OPA_20, LV_OPA_COVER);
    lv_anim_set_time(&fade_in, 420);
    lv_anim_start(&fade_in);
}

static lv_obj_t *make_flip_card(lv_obj_t *parent, int y, const char *caption,
                                const char *initial, flip_unit_t *unit)
{
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_set_size(card, 146, 178);
    lv_obj_set_pos(card, 12, y);
    lv_obj_set_style_radius(card, 22, 0);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x17191F), 0);
    lv_obj_set_style_bg_grad_color(card, lv_color_hex(0x272A33), 0);
    lv_obj_set_style_bg_grad_dir(card, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(0x3D414C), 0);
    lv_obj_set_style_shadow_width(card, 20, 0);
    lv_obj_set_style_shadow_opa(card, LV_OPA_30, 0);
    lv_obj_set_style_pad_all(card, 0, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *cap = lv_label_create(card);
    lv_label_set_text(cap, caption);
    lv_obj_set_style_text_font(cap, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(cap, lv_color_hex(0xA7ACB8), 0);
    lv_obj_align(cap, LV_ALIGN_TOP_MID, 0, 18);

    unit->resting_y = 55;
    unit->front = lv_label_create(card);
    lv_label_set_text(unit->front, initial);
    lv_obj_set_width(unit->front, 146);
    lv_obj_set_style_text_align(unit->front, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(unit->front, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(unit->front, lv_color_hex(0xFFF5DD), 0);
    lv_obj_set_y(unit->front, unit->resting_y);

    unit->next = lv_label_create(card);
    lv_obj_set_width(unit->next, 146);
    lv_obj_set_style_text_align(unit->next, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(unit->next, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(unit->next, lv_color_hex(0xFFF5DD), 0);
    lv_obj_add_flag(unit->next, LV_OBJ_FLAG_HIDDEN);
    return card;
}

static void clock_tick_cb(lv_timer_t *timer)
{
    (void)timer;
    clock_seconds = (clock_seconds + 1) % (24 * 3600);
    int hour = clock_seconds / 3600;
    int minute = (clock_seconds / 60) % 60;
    int second = clock_seconds % 60;

    char sec_text[16];
    snprintf(sec_text, sizeof(sec_text), ": %02d", second);
    lv_label_set_text(seconds_label, sec_text);

    if (second == 0) {
        flip_to(&minute_unit, minute);
        if (minute == 0) {
            flip_to(&hour_unit, hour);
        }
    }
}

static void create_flip_clock(void)
{
    lv_obj_t *screen = lv_scr_act();
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x090A0D), 0);
    lv_obj_set_style_bg_grad_color(screen, lv_color_hex(0x12151B), 0);
    lv_obj_set_style_bg_grad_dir(screen, LV_GRAD_DIR_VER, 0);

    date_label = lv_label_create(screen);
    lv_label_set_text(date_label, "FLIP CLOCK  /  DESK MODE");
    lv_obj_set_style_text_font(date_label, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(date_label, lv_color_hex(0xD5A85A), 0);
    lv_obj_align(date_label, LV_ALIGN_TOP_MID, 0, 23);

    make_flip_card(screen, 62, "HOUR", "12", &hour_unit);
    make_flip_card(screen, 260, "MINUTE", "59", &minute_unit);

    seconds_label = lv_label_create(screen);
    lv_label_set_text(seconds_label, ": 50");
    lv_obj_set_style_text_font(seconds_label, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(seconds_label, lv_color_hex(0xD5A85A), 0);
    lv_obj_align(seconds_label, LV_ALIGN_BOTTOM_MID, 0, -76);

    lv_obj_t *hint = lv_label_create(screen);
    lv_label_set_text(hint, "SMOOTH  /  QUIET  /  ALWAYS ON");
    lv_obj_set_style_text_font(hint, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(0x6F7480), 0);
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -34);

    lv_timer_create(clock_tick_cb, 1000, NULL);
}

typedef struct {
    lv_obj_t *top;
    lv_obj_t *bottom;
    char value;
} mech_digit_t;

typedef struct {
    mech_digit_t *digit;
    lv_obj_t *flap;
    lv_obj_t *label;
    char next;
    bool lower_phase;
} mech_anim_ctx_t;

static mech_digit_t mech_digits[6];
static mech_anim_ctx_t mech_ctx[6];
static lv_obj_t *mech_status;
static uint32_t mech_seconds = 9 * 3600 + 59 * 60 + 56;

static void set_flap_height(void *var, int32_t h)
{
    mech_anim_ctx_t *ctx = (mech_anim_ctx_t *)var;
    h = h < 1 ? 1 : h;
    lv_obj_set_height(ctx->flap, h);
    if (ctx->lower_phase) {
        lv_obj_set_y(ctx->flap, 59);
        lv_obj_set_y(ctx->label, -25);
        lv_obj_set_style_bg_color(ctx->flap,
            lv_color_mix(lv_color_hex(0xE5E5E3), lv_color_hex(0x33353A),
                         (lv_opa_t)(55 + h * 3)), 0);
    } else {
        // Keep the lower edge locked to the center hinge while folding up.
        lv_obj_set_y(ctx->flap, 59 - h);
        lv_obj_set_y(ctx->label, h - 24);
        lv_obj_set_style_bg_color(ctx->flap,
            lv_color_mix(lv_color_hex(0xFAFAF7), lv_color_hex(0x2A2C31),
                         (lv_opa_t)(45 + h * 3)), 0);
    }
}

static void lower_flap_done(lv_anim_t *a)
{
    mech_anim_ctx_t *ctx = (mech_anim_ctx_t *)a->user_data;
    char text[2] = {ctx->next, 0};
    lv_label_set_text(ctx->digit->bottom, text);
    lv_obj_del(ctx->flap);
    ctx->flap = NULL;
    ctx->digit->value = ctx->next;
}

static void upper_flap_done(lv_anim_t *a)
{
    mech_anim_ctx_t *ctx = (mech_anim_ctx_t *)a->user_data;
    char text[2] = {ctx->next, 0};
    lv_label_set_text(ctx->digit->top, text);
    lv_obj_del(ctx->flap);

    lv_obj_t *card = lv_obj_get_parent(lv_obj_get_parent(ctx->digit->bottom));
    ctx->flap = lv_obj_create(card);
    ctx->lower_phase = true;
    lv_obj_set_size(ctx->flap, 72, 1);
    lv_obj_set_pos(ctx->flap, 0, 59);
    lv_obj_set_style_radius(ctx->flap, 5, 0);
    lv_obj_set_style_bg_color(ctx->flap, lv_color_hex(0xE5E5E3), 0);
    lv_obj_set_style_border_width(ctx->flap, 0, 0);
    lv_obj_set_style_pad_all(ctx->flap, 0, 0);
    lv_obj_clear_flag(ctx->flap, LV_OBJ_FLAG_SCROLLABLE);
    ctx->label = lv_label_create(ctx->flap);
    lv_label_set_text(ctx->label, text);
    lv_obj_set_style_text_font(ctx->label, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(ctx->label, lv_color_black(), 0);
    lv_obj_set_pos(ctx->label, 20, -25);

    lv_anim_t down;
    lv_anim_init(&down);
    lv_anim_set_var(&down, ctx);
    lv_anim_set_exec_cb(&down, set_flap_height);
    lv_anim_set_values(&down, 1, 57);
    lv_anim_set_time(&down, 360);
    lv_anim_set_path_cb(&down, lv_anim_path_ease_out);
    lv_anim_set_user_data(&down, ctx);
    lv_anim_set_ready_cb(&down, lower_flap_done);
    lv_anim_start(&down);
}

static void mechanical_flip(mech_digit_t *digit, mech_anim_ctx_t *ctx, char next)
{
    if (digit->value == next || ctx->flap != NULL) return;
    ctx->digit = digit;
    ctx->next = next;
    ctx->lower_phase = false;

    lv_obj_t *card = lv_obj_get_parent(lv_obj_get_parent(digit->top));
    ctx->flap = lv_obj_create(card);
    lv_obj_set_size(ctx->flap, 72, 57);
    lv_obj_set_pos(ctx->flap, 0, 1);
    lv_obj_set_style_radius(ctx->flap, 5, 0);
    lv_obj_set_style_bg_color(ctx->flap, lv_color_hex(0xFAFAF7), 0);
    lv_obj_set_style_border_width(ctx->flap, 0, 0);
    lv_obj_set_style_pad_all(ctx->flap, 0, 0);
    lv_obj_set_style_shadow_width(ctx->flap, 8, 0);
    lv_obj_set_style_shadow_opa(ctx->flap, LV_OPA_40, 0);
    lv_obj_clear_flag(ctx->flap, LV_OBJ_FLAG_SCROLLABLE);
    ctx->label = lv_label_create(ctx->flap);
    char old[2] = {digit->value, 0};
    lv_label_set_text(ctx->label, old);
    lv_obj_set_style_text_font(ctx->label, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(ctx->label, lv_color_black(), 0);
    lv_obj_set_pos(ctx->label, 20, 34);

    lv_anim_t up;
    lv_anim_init(&up);
    lv_anim_set_var(&up, ctx);
    lv_anim_set_exec_cb(&up, set_flap_height);
    lv_anim_set_values(&up, 57, 1);
    lv_anim_set_time(&up, 320);
    lv_anim_set_path_cb(&up, lv_anim_path_ease_in);
    lv_anim_set_user_data(&up, ctx);
    lv_anim_set_ready_cb(&up, upper_flap_done);
    lv_anim_start(&up);
}

static lv_obj_t *make_half(lv_obj_t *card, bool lower, char value)
{
    lv_obj_t *half = lv_obj_create(card);
    lv_obj_set_size(half, 72, 57);
    lv_obj_set_pos(half, 0, lower ? 60 : 1);
    lv_obj_set_style_radius(half, 5, 0);
    lv_obj_set_style_bg_color(half, lv_color_hex(lower ? 0xE5E5E3 : 0xFAFAF7), 0);
    lv_obj_set_style_border_width(half, 0, 0);
    lv_obj_set_style_pad_all(half, 0, 0);
    lv_obj_clear_flag(half, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *label = lv_label_create(half);
    char text[2] = {value, 0};
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(label, lv_color_black(), 0);
    lv_obj_set_pos(label, 20, lower ? -25 : 34);
    return label;
}

static void make_mech_digit(lv_obj_t *screen, int x, char value, int index)
{
    lv_obj_t *card = lv_obj_create(screen);
    lv_obj_set_size(card, 72, 119);
    lv_obj_set_pos(card, x, 4);
    lv_obj_set_style_bg_opa(card, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_pad_all(card, 0, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    mech_digits[index].top = make_half(card, false, value);
    mech_digits[index].bottom = make_half(card, true, value);
    mech_digits[index].value = value;

    // Dark hinge and two small axle caps make the split-flap motion readable.
    lv_obj_t *hinge = lv_obj_create(card);
    lv_obj_set_size(hinge, 72, 3);
    lv_obj_set_pos(hinge, 0, 58);
    lv_obj_set_style_bg_color(hinge, lv_color_hex(0x1A1B1F), 0);
    lv_obj_set_style_border_width(hinge, 0, 0);
    lv_obj_set_style_radius(hinge, 0, 0);
    lv_obj_set_style_pad_all(hinge, 0, 0);
    lv_obj_clear_flag(hinge, LV_OBJ_FLAG_SCROLLABLE);
}

static void mech_tick_cb(lv_timer_t *timer)
{
    (void)timer;
    mech_seconds = (mech_seconds + 1) % 86400;
    int h = mech_seconds / 3600;
    int m = (mech_seconds / 60) % 60;
    int s = mech_seconds % 60;
    char digits[7];
    snprintf(digits, sizeof(digits), "%02d%02d%02d", h, m, s);
    for (int i = 0; i < 6; i++) mechanical_flip(&mech_digits[i], &mech_ctx[i], digits[i]);
    char status[32];
    snprintf(status, sizeof(status), "2026  08  19");
    lv_label_set_text(mech_status, status);
}

static void create_mechanical_flip_clock(void)
{
    lv_obj_t *screen = lv_scr_act();
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x090A0C), 0);
    int xs[6] = {10, 83, 196, 269, 382, 455};
    const char initial[7] = "095956";
    for (int i = 0; i < 6; i++) make_mech_digit(screen, xs[i], initial[i], i);

    mech_status = lv_label_create(screen);
    lv_label_set_text(mech_status, "2026  08  19");
    lv_obj_set_style_text_font(mech_status, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(mech_status, lv_color_hex(0xD8D8D8), 0);
    lv_obj_set_pos(mech_status, 23, 143);

    lv_obj_t *date_badge = lv_label_create(screen);
    lv_label_set_text(date_badge, "FRI   26 C");
    lv_obj_set_style_text_font(date_badge, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(date_badge, lv_color_hex(0x45D096), 0);
    lv_obj_set_pos(date_badge, 233, 143);

    lv_obj_t *power_badge = lv_label_create(screen);
    lv_label_set_text(power_badge, "64%");
    lv_obj_set_style_text_font(power_badge, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(power_badge, lv_color_hex(0x8DA7FF), 0);
    lv_obj_set_pos(power_badge, 474, 143);
    lv_timer_create(mech_tick_cb, 1000, NULL);
}

static void native_fill(uint16_t color)
{
    uint16_t out = (color >> 8) | (color << 8);
    for (int i = 0; i < 170 * 560; i++) native_frame[i] = out;
}

static void native_sync_time_if_online(bool online)
{
    setenv("TZ", "CST-8", 1);
    tzset();
    esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG("ntp.aliyun.com");
    ESP_ERROR_CHECK(esp_netif_sntp_init(&config));
    // Start in the background even if Wi-Fi was slow at boot. SNTP retries
    // after networking becomes available; never block the menu awaiting time.
    ESP_LOGI(TAG, "Background time sync started, network ready=%d", online);
}

static void rect565(uint16_t *fb, int x, int y, int w, int h, uint16_t c)
{
    for (int yy = y; yy < y + h; yy++)
        for (int xx = x; xx < x + w; xx++)
            if ((unsigned)xx < 560 && (unsigned)yy < 170) fb[yy * 560 + xx] = c;
}

static void digit7(uint16_t *fb, int x, int y, int d, uint16_t c)
{
    static const uint8_t map[10] = {0x3F,0x06,0x5B,0x4F,0x66,0x6D,0x7D,0x07,0x7F,0x6F};
    uint8_t m = map[d]; int t = 8, w = 50, h = 94;
    if (m&1) rect565(fb,x+t,y,w-2*t,t,c);
    if (m&2) rect565(fb,x+w-t,y+t,t,h/2-t,c);
    if (m&4) rect565(fb,x+w-t,y+h/2,t,h/2-t,c);
    if (m&8) rect565(fb,x+t,y+h-t,w-2*t,t,c);
    if (m&16) rect565(fb,x,y+h/2,t,h/2-t,c);
    if (m&32) rect565(fb,x,y+t,t,h/2-t,c);
    if (m&64) rect565(fb,x+t,y+h/2-t/2,w-2*t,t,c);
}

static void native_clock_loop(void)
{
    uint16_t *logical = heap_caps_malloc(560 * 170 * 2, MALLOC_CAP_SPIRAM);
    assert(logical);
    while (1) {
        for (int i = 0; i < 560 * 170; i++) logical[i] = 0x0000;
        time_t now; struct tm ti; time(&now); localtime_r(&now, &ti);
        int v[6] = {ti.tm_hour/10,ti.tm_hour%10,ti.tm_min/10,ti.tm_min%10,ti.tm_sec/10,ti.tm_sec%10};
        int x[6] = {18,78,204,264,390,450};
        for (int i = 0; i < 6; i++) digit7(logical, x[i], 28, v[i], 0xFFFF);
        rect565(logical,164,58,8,8,0x07E0); rect565(logical,164,88,8,8,0x07E0);
        rect565(logical,350,58,8,8,0x07E0); rect565(logical,350,88,8,8,0x07E0);
        for (int y = 0; y < 170; y++)
            for (int xx = 0; xx < 560; xx++)
                native_frame[xx * 170 + (169-y)] = logical[y * 560 + xx];
        native_flush_frame();
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

typedef struct {
    uint8_t key[3];
    uint8_t clock_style;
    uint8_t sleep_enabled;
    uint8_t volume;
    uint8_t brightness;
    uint8_t city;
} native_settings_t;

static native_settings_t ui_cfg = {{0, 1, 2}, 0, 1, 60, 80, 0};
static const char *menu_names[] = {"KEYBOARD", "CLOCK", "XIAOZHI", "WEATHER", "JOYSTICK"};

static adc_oneshot_unit_handle_t joystick_adc;
static adc_channel_t joystick_channels[2];
static struct {
    int raw[2], center[2], minimum[2], maximum[2];
    bool down;
    int64_t last_press_at;
    unsigned presses;
    esp_err_t error;
} joystick = {.center={2048,2048}, .minimum={4095,4095}};

static esp_timer_handle_t joystick_button_timer;
static portMUX_TYPE joystick_button_mux = portMUX_INITIALIZER_UNLOCKED;
static joystick_button_state_t joystick_button_state;
static esp_err_t joystick_button_status = ESP_ERR_INVALID_STATE;

static void joystick_button_tick(void *arg)
{
    (void)arg;
    const bool down = !gpio_get_level(GPIO_NUM_42);
    const int64_t now = esp_timer_get_time();
    // No LCD/ADC, logging, allocation or blocking calls in this timer callback.
    portENTER_CRITICAL(&joystick_button_mux);
    joystick_button_update(&joystick_button_state, down, now);
    portEXIT_CRITICAL(&joystick_button_mux);
}

static esp_err_t joystick_button_init(void)
{
    const gpio_config_t sw = {.pin_bit_mask=1ULL<<GPIO_NUM_42, .mode=GPIO_MODE_INPUT,
        .pull_up_en=GPIO_PULLUP_ENABLE};
    esp_err_t err = gpio_config(&sw);
    if (err != ESP_OK) return err;
    joystick_button_reset(&joystick_button_state, !gpio_get_level(GPIO_NUM_42),
                          esp_timer_get_time());
    const esp_timer_create_args_t timer = {
        .callback=joystick_button_tick, .dispatch_method=ESP_TIMER_TASK,
        .name="joystick_sw", .skip_unhandled_events=true,
    };
    err = esp_timer_create(&timer, &joystick_button_timer);
    if (err != ESP_OK) return err;
    err = esp_timer_start_periodic(joystick_button_timer, JOYSTICK_BUTTON_POLL_US);
    if (err != ESP_OK) {
        esp_timer_delete(joystick_button_timer);
        joystick_button_timer = NULL;
    }
    return err;
}

static void joystick_button_snapshot(void)
{
    // The UI only reads a snapshot; the cumulative count survives a slow frame.
    portENTER_CRITICAL(&joystick_button_mux);
    joystick.down = joystick_button_state.down;
    joystick.presses = joystick_button_state.presses;
    joystick.last_press_at = joystick_button_state.last_press_at;
    portEXIT_CRITICAL(&joystick_button_mux);
}

static void joystick_sample(void)
{
    if (!joystick_adc) return;
    int sum[2] = {0};
    for (int n = 0; n < 4; ++n) {
        for (int axis = 0; axis < 2; ++axis) {
            int value;
            esp_err_t err = adc_oneshot_read(joystick_adc, joystick_channels[axis], &value);
            if (err != ESP_OK) { joystick.error = err; return; }
            sum[axis] += value;
        }
    }
    joystick.error = ESP_OK;
    for (int axis = 0; axis < 2; ++axis) {
        joystick.raw[axis] = sum[axis] / 4;
        if (joystick.raw[axis] < joystick.minimum[axis]) joystick.minimum[axis] = joystick.raw[axis];
        if (joystick.raw[axis] > joystick.maximum[axis]) joystick.maximum[axis] = joystick.raw[axis];
    }
}

static void joystick_zero(void)
{
    if (joystick.error != ESP_OK) return;
    for (int axis = 0; axis < 2; ++axis) {
        joystick.center[axis] = joystick.raw[axis];
        joystick.minimum[axis] = joystick.raw[axis];
        joystick.maximum[axis] = joystick.raw[axis];
    }
    ESP_LOGI("joystick", "center CH1=%d CH2=%d", joystick.center[0], joystick.center[1]);
}

static esp_err_t joystick_init(void)
{
    adc_unit_t unit_x, unit_y;
    esp_err_t err = adc_oneshot_io_to_channel(GPIO_NUM_2, &unit_x, &joystick_channels[0]);
    if (err != ESP_OK) return err;
    err = adc_oneshot_io_to_channel(GPIO_NUM_1, &unit_y, &joystick_channels[1]);
    if (err != ESP_OK) return err;
    if (unit_x != unit_y) return ESP_ERR_INVALID_ARG;
    adc_oneshot_unit_init_cfg_t unit = {.unit_id=unit_x};
    err = adc_oneshot_new_unit(&unit, &joystick_adc);
    if (err != ESP_OK) return err;
    adc_oneshot_chan_cfg_t chan = {.atten=ADC_ATTEN_DB_12, .bitwidth=ADC_BITWIDTH_12};
    for (int axis = 0; axis < 2; ++axis) {
        err = adc_oneshot_config_channel(joystick_adc, joystick_channels[axis], &chan);
        if (err != ESP_OK) goto fail;
    }
    int sum[2] = {0};
    for (int n = 0; n < 32; ++n) {
        joystick_sample();
        if (joystick.error != ESP_OK) { err=joystick.error; goto fail; }
        sum[0] += joystick.raw[0]; sum[1] += joystick.raw[1];
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    joystick.raw[0]=sum[0]/32; joystick.raw[1]=sum[1]/32;
    joystick_zero();
    return ESP_OK;
fail:
    adc_oneshot_del_unit(joystick_adc); joystick_adc=NULL;
    return err;
}
static const char *key_names[] = {"ENTER", "SPACE", "MUTE", "AI", "CLOCK", "HOME"};
static const char *city_names[] = {"BEIJING", "SHANGHAI", "GUANGZHOU", "SHENZHEN", "CHENGDU", "HANGZHOU"};

static const uint8_t *glyph5(char c)
{
    static const uint8_t digits[10][5] = {
        {0x3e,0x51,0x49,0x45,0x3e},{0,0x42,0x7f,0x40,0},{0x62,0x51,0x49,0x49,0x46},
        {0x22,0x49,0x49,0x49,0x36},{0x18,0x14,0x12,0x7f,0x10},{0x2f,0x49,0x49,0x49,0x31},
        {0x3e,0x49,0x49,0x49,0x32},{1,0x71,9,5,3},{0x36,0x49,0x49,0x49,0x36},{0x26,0x49,0x49,0x49,0x3e}};
    static const uint8_t letters[26][5] = {
        {0x7e,0x11,0x11,0x11,0x7e},{0x7f,0x49,0x49,0x49,0x36},{0x3e,0x41,0x41,0x41,0x22},
        {0x7f,0x41,0x41,0x22,0x1c},{0x7f,0x49,0x49,0x49,0x41},{0x7f,9,9,9,1},
        {0x3e,0x41,0x49,0x49,0x7a},{0x7f,8,8,8,0x7f},{0,0x41,0x7f,0x41,0},
        {0x20,0x40,0x41,0x3f,1},{0x7f,8,0x14,0x22,0x41},{0x7f,0x40,0x40,0x40,0x40},
        {0x7f,2,0x0c,2,0x7f},{0x7f,4,8,0x10,0x7f},{0x3e,0x41,0x41,0x41,0x3e},
        {0x7f,9,9,9,6},{0x3e,0x41,0x51,0x21,0x5e},{0x7f,9,0x19,0x29,0x46},
        {0x46,0x49,0x49,0x49,0x31},{1,1,0x7f,1,1},{0x3f,0x40,0x40,0x40,0x3f},
        {0x1f,0x20,0x40,0x20,0x1f},{0x3f,0x40,0x38,0x40,0x3f},{0x63,0x14,8,0x14,0x63},
        {7,8,0x70,8,7},{0x61,0x51,0x49,0x45,0x43}};
    static const uint8_t blank[5] = {0};
    if (c >= '0' && c <= '9') return digits[c-'0'];
    if (c >= 'A' && c <= 'Z') return letters[c-'A'];
    return blank;
}

static void text565(uint16_t *fb, int x, int y, const char *s, int scale, uint16_t color)
{
    while (*s) {
        const uint8_t *g = glyph5(*s++);
        for (int cx=0; cx<5; cx++) for (int cy=0; cy<7; cy++)
            if (g[cx] & (1U<<cy)) rect565(fb,x+cx*scale,y+cy*scale,scale,scale,color);
        x += 6*scale;
    }
}

static void native_present(uint16_t *logical,bool packed)
{
    native_finish_boot_logo();
    static uint16_t *previous;
    static bool valid;
    static bool previous_packed;
    if (!previous) {
        previous = heap_caps_malloc(560 * 170 * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        assert(previous);
    }
    if (valid && packed==previous_packed && !memcmp(logical, previous, 560 * 170 * 2)) return;
    if(!packed)wb_pack_rows(native_frame, logical, 0, 170);
    while (xSemaphoreTake(native_lcd_done, 0) == pdTRUE) {}
    // FULL FRAME ONLY. v4's nonzero column-window updates produced visible
    // streaks/ghosting on the user's panel. Retain the exact baseline window
    // and complete 190400-byte RAMWR payload; do not use dirty-row windows.
    // Tiled packing is byte-for-byte equivalent to v2's final full frame.
    if(!native_send_frame(packed?logical:native_frame)){valid=false;return;}
    wb_display_first_frame(&native_display_start,true,esp_timer_get_time());
    wb_ota_display_ready();
    memcpy(previous, logical, 560 * 170 * 2);
    valid = true;
    previous_packed=packed;
}

static void settings_save(void)
{
    nvs_handle_t h;
    if (nvs_open("ui", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_blob(h, "cfg", &ui_cfg, sizeof(ui_cfg)); nvs_commit(h); nvs_close(h);
    }
}

static void settings_load(void)
{
    nvs_handle_t h; size_t n=sizeof(ui_cfg);
    if (nvs_open("ui", NVS_READONLY, &h) == ESP_OK) {
        nvs_get_blob(h, "cfg", &ui_cfg, &n); nvs_close(h);
    }
}

static void brightness_apply(void)
{
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, ui_cfg.brightness * 255 / 100);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

static void native_touch_init(void)
{
    const i2c_master_bus_config_t bus_cfg = {.clk_source=I2C_CLK_SRC_DEFAULT,.i2c_port=EXAMPLE_TOUCH_I2C_NUM,
        .scl_io_num=EXAMPLE_TOUCH_I2C_SCL,.sda_io_num=EXAMPLE_TOUCH_I2C_SDA,.glitch_ignore_cnt=7,
        .flags.enable_internal_pullup=true};
    i2c_master_bus_handle_t bus;
    ESP_ERROR_CHECK(i2c_new_master_bus(&bus_cfg, &bus));
    esp_lcd_panel_io_handle_t touch_io=NULL;
    esp_lcd_panel_io_i2c_config_t io_cfg=ESP_LCD_TOUCH_IO_I2C_AXS15231B_CONFIG();
    io_cfg.scl_speed_hz=EXAMPLE_TOUCH_I2C_CLK_HZ;
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_i2c(bus,&io_cfg,&touch_io));
    const esp_lcd_touch_config_t cfg={.x_max=170,.y_max=560,.rst_gpio_num=EXAMPLE_TOUCH_RST,
        .int_gpio_num=EXAMPLE_TOUCH_INT,.levels={.reset=0,.interrupt=0},
        .flags={.swap_xy=0,.mirror_x=0,.mirror_y=0}};
    ESP_ERROR_CHECK(esp_lcd_touch_new_i2c_axs15231b(touch_io,&cfg,&tp));
}

static bool native_touch_point(int *x, int *y)
{
    esp_lcd_touch_point_data_t p; uint8_t count=0;
    if (esp_lcd_touch_read_data(tp) != ESP_OK) return false;
    if (esp_lcd_touch_get_data(tp,&p,&count,1)==ESP_OK && count) {
        // Raw controller coordinates only. The workbench applies one saved
        // affine transform; never switch coordinate systems based on location.
        *x=p.x; *y=p.y; return true;
    }
    return false;
}

static void frame565(uint16_t *fb, int x, int y, int w, int h, uint16_t c)
{
    rect565(fb,x,y,w,2,c); rect565(fb,x,y+h-2,w,2,c);
    rect565(fb,x,y,2,h,c); rect565(fb,x+w-2,y,2,h,c);
}

static void pill565(uint16_t *fb, int x, int y, int w, int h, uint16_t c)
{
    rect565(fb,x+4,y,w-8,h,c);
    rect565(fb,x,y+4,4,h-8,c);
    rect565(fb,x+w-4,y+4,4,h-8,c);
}

static void bar565(uint16_t *fb, int x, int y, int w, int value, uint16_t fill)
{
    frame565(fb,x,y,w,12,0x4208);
    int fw = (w - 4) * value / 100;
    if (fw > 0) rect565(fb,x+2,y+2,fw,8,fill);
}

static void small_colon565(uint16_t *fb, int x, int y, uint16_t c)
{
    rect565(fb,x,y,6,6,c);
    rect565(fb,x,y+26,6,6,c);
}

static void flip_digit565(uint16_t *fb, int x, int y, int d, uint16_t card, uint16_t top, uint16_t edge, uint16_t num)
{
    pill565(fb,x+4,y+5,74,112,0x0000);
    pill565(fb,x,y,74,108,card);
    rect565(fb,x+2,y+2,70,52,top);
    rect565(fb,x+3,y+54,68,2,edge);
    rect565(fb,x+3,y+56,68,1,0x0000);
    digit7(fb,x+11,y+7,d,num);
}

static void rect565_clip(uint16_t *fb, int x, int y, int w, int h, uint16_t c, int cx, int cy, int cw, int ch)
{
    int x1=x, y1=y, x2=x+w, y2=y+h;
    if (x1 < cx) x1 = cx;
    if (y1 < cy) y1 = cy;
    if (x2 > cx+cw) x2 = cx+cw;
    if (y2 > cy+ch) y2 = cy+ch;
    if (x2 > x1 && y2 > y1) rect565(fb,x1,y1,x2-x1,y2-y1,c);
}

static void digit7_clip(uint16_t *fb, int x, int y, int d, uint16_t c, int cx, int cy, int cw, int ch)
{
    static const uint8_t map[10] = {0x3F,0x06,0x5B,0x4F,0x66,0x6D,0x7D,0x07,0x7F,0x6F};
    uint8_t m = map[d]; int t = 6, w = 42, h = 78;
    if (m&1) rect565_clip(fb,x+t,y,w-2*t,t,c,cx,cy,cw,ch);
    if (m&2) rect565_clip(fb,x+w-t,y+t,t,h/2-t,c,cx,cy,cw,ch);
    if (m&4) rect565_clip(fb,x+w-t,y+h/2,t,h/2-t,c,cx,cy,cw,ch);
    if (m&8) rect565_clip(fb,x+t,y+h-t,w-2*t,t,c,cx,cy,cw,ch);
    if (m&16) rect565_clip(fb,x,y+h/2,t,h/2-t,c,cx,cy,cw,ch);
    if (m&32) rect565_clip(fb,x,y+t,t,h/2-t,c,cx,cy,cw,ch);
    if (m&64) rect565_clip(fb,x+t,y+h/2-t/2,w-2*t,t,c,cx,cy,cw,ch);
}

static void digit7_scaled_clip(uint16_t *fb, int x, int y, int d, uint16_t c,
                               int cx, int cy, int cw, int ch,
                               int src_y1, int src_y2, int dst_y1, int dst_y2)
{
    if (dst_y2 <= dst_y1 || src_y2 <= src_y1) return;
    static const uint8_t map[10] = {0x3F,0x06,0x5B,0x4F,0x66,0x6D,0x7D,0x07,0x7F,0x6F};
    uint8_t m = map[d]; int t = 6, w = 42, h = 78;
    struct seg { int x,y,w,h,bit; } segs[7] = {
        {t,0,w-2*t,t,1},{w-t,t,t,h/2-t,2},{w-t,h/2,t,h/2-t,4},
        {t,h-t,w-2*t,t,8},{0,h/2,t,h/2-t,16},{0,t,t,h/2-t,32},
        {t,h/2-t/2,w-2*t,t,64}
    };
    for (int i=0;i<7;i++) {
        if (!(m & segs[i].bit)) continue;
        int sy1 = segs[i].y, sy2 = segs[i].y + segs[i].h;
        if (sy1 < src_y1) sy1 = src_y1;
        if (sy2 > src_y2) sy2 = src_y2;
        if (sy2 <= sy1) continue;
        int dy1 = dst_y1 + (sy1 - src_y1) * (dst_y2 - dst_y1) / (src_y2 - src_y1);
        int dy2 = dst_y1 + (sy2 - src_y1) * (dst_y2 - dst_y1) / (src_y2 - src_y1);
        rect565_clip(fb, x + segs[i].x, y + dy1, segs[i].w, dy2 - dy1, c, cx, cy, cw, ch);
    }
}

static void flip_digit_anim565(uint16_t *fb, int x, int y, int old_d, int new_d, int phase,
                               uint16_t card, uint16_t top, uint16_t edge, uint16_t num)
{
    rect565(fb,x+2,y+3,60,92,0x0000);
    rect565(fb,x,y,60,90,card);
    frame565(fb,x,y,60,90,0x2104);
    rect565(fb,x+1,y+45,58,1,edge);

    if (old_d == new_d || phase >= 8) {
        digit7_clip(fb,x+9,y+6,new_d,num,x,y,60,90);
        return;
    }

    digit7_clip(fb,x+9,y+6,old_d,num,x,y,60,45);
    digit7_clip(fb,x+9,y+6,new_d,num,x,y+47,60,43);

    if (phase < 4) {
        int h = 42 - phase * 10;
        if (h < 4) h = 4;
        int fy = y + 45 - h;
        uint16_t shade = phase < 2 ? top : card;
        rect565(fb,x+1,fy,58,h,shade);
        rect565(fb,x+1,fy+h-2,58,2,0x0000);
        frame565(fb,x+1,fy,58,h,edge);
        digit7_scaled_clip(fb,x+9,y+6,old_d,num,x+1,fy,58,h,0,39,fy-y-6,fy-y-6+h);
    } else {
        int h = (phase - 3) * 10;
        if (h > 42) h = 42;
        rect565(fb,x+1,y+47,58,h,top);
        rect565(fb,x+1,y+47,58,2,0x0000);
        frame565(fb,x+1,y+47,58,h,edge);
        digit7_scaled_clip(fb,x+9,y+6,new_d,num,x+1,y+47,58,h,39,78,41,41+h);
    }
}

static void draw_clock_theme_anim(uint16_t *fb, int style, const int *oldv, const int *newv, int phase)
{
    uint16_t page_bg = 0x18e3, shell = 0x2124, border = 0x5aeb, card = 0x18e3, top = 0x18e3, edge = 0x738e, num = 0x738e, accent = 0x738e;
    if (style == 1) { page_bg=0xef7d; shell=0xffff; border=0xad55; card=0xef7d; top=0xffff; edge=0x8410; num=0x4208; accent=0x8410; }
    if (style == 2) { page_bg=0x0841; shell=0x1082; border=0x07ff; card=0x18e3; top=0x2104; edge=0x07ff; num=0x07ff; accent=0xf81f; }
    rect565(fb,0,0,560,170,page_bg);
    rect565(fb,12,38,536,120,border);
    rect565(fb,17,43,526,110,shell);
    int xs[6] = {34,98,186,250,338,402};
    for (int i=0;i<6;i++) flip_digit_anim565(fb,xs[i],58,oldv[i],newv[i],phase,card,top,edge,num);
    small_colon565(fb,166,88,accent);
    small_colon565(fb,318,88,accent);
}

static void icon565(uint16_t *fb, int x, int y, int id, uint16_t c)
{
    if (id == 0) { // keyboard
        frame565(fb,x,y,42,28,c);
        for (int r=0;r<3;r++) for (int col=0;col<5;col++) rect565(fb,x+5+col*7,y+5+r*7,4,3,c);
    } else if (id == 1) { // clock
        frame565(fb,x+7,y,28,28,c); rect565(fb,x+20,y+6,3,10,c); rect565(fb,x+20,y+15,9,3,c);
    } else if (id == 2) { // voice
        rect565(fb,x+6,y+6,10,16,c); rect565(fb,x+16,y+2,12,24,c); frame565(fb,x+31,y+5,8,18,c);
    } else if (id == 3) { // weather
        rect565(fb,x+4,y+16,34,10,c); rect565(fb,x+12,y+8,18,10,c); rect565(fb,x+33,y+5,6,6,0xffe0);
    } else { // game
        frame565(fb,x+2,y+8,40,20,c); rect565(fb,x+10,y+14,10,3,c); rect565(fb,x+14,y+10,3,10,c); rect565(fb,x+29,y+13,5,5,c);
    }
}

static void draw_back(uint16_t *fb)
{
    pill565(fb,10,10,70,24,0x2104);
    text565(fb,22,16,"BACK",1,0xbdf7);
}

static void draw_menu(uint16_t *fb, int selected)
{
    for (int y=0; y<170; y++) {
        uint16_t c = y < 42 ? 0x18e3 : (y < 124 ? 0x0841 : 0x10a2);
        rect565(fb,0,y,560,1,c);
    }
    text565(fb,20,14,"OK board",2,0xffff);
    text565(fb,430,18,"SWIPE",1,0x8410);

    int prev = (selected + 4) % 5;
    int next = (selected + 1) % 5;
    pill565(fb,26,72,86,54,0x2104);
    icon565(fb,48,83,prev,0x7bef);
    text565(fb,44,132,"PREV",1,0x8410);
    pill565(fb,448,72,86,54,0x2104);
    icon565(fb,470,83,next,0x7bef);
    text565(fb,466,132,"NEXT",1,0x8410);

    uint16_t accent[5] = {0x07ff,0xffe0,0xf81f,0x07e0,0xfd20};
    pill565(fb,142,48,276,92,0x3186);
    pill565(fb,148,54,264,80,0x1082);
    rect565(fb,148,54,6,80,accent[selected]);
    icon565(fb,184,78,selected,accent[selected]);
    text565(fb,250,66,menu_names[selected],3,0xffff);
    text565(fb,252,104,"TAP TO OPEN",1,0xbdf7);

    for (int i=0;i<5;i++) {
        uint16_t d = i==selected ? accent[selected] : 0x4208;
        pill565(fb,240+i*18,150,10,10,d);
    }
}

static void draw_settings_page(uint16_t *fb, int page)
{
    if (page == 4) {
        rect565(fb,0,0,560,170,0x0841);
        text565(fb,12,12,"BACK",2,0xffff);
        text565(fb,142,12,"JOYSTICK TEST",2,0x07ff);
        text565(fb,12,151,"TAP CENTER TO ZERO",1,0xbdf7);
        frame565(fb,416,43,128,104,0x8410);
        rect565(fb,479,44,1,102,0x4208);
        rect565(fb,417,94,126,1,0x4208);
        if (joystick.error != ESP_OK) {
            text565(fb,16,62,"ADC ERROR",3,0xf800);
            text565(fb,16,100,esp_err_to_name(joystick.error),1,0xffff);
            return;
        }
        char line[48];
        snprintf(line,sizeof(line),"Y CH1 GPIO2 %04d",joystick.raw[0]);
        text565(fb,16,45,line,2,0xffff);
        snprintf(line,sizeof(line),"MIN %04d  MAX %04d",joystick.minimum[0],joystick.maximum[0]);
        text565(fb,16,65,line,1,0xbdf7);
        snprintf(line,sizeof(line),"X CH2 GPIO1 %04d",joystick.raw[1]);
        text565(fb,16,85,line,2,0xffff);
        snprintf(line,sizeof(line),"MIN %04d  MAX %04d",joystick.minimum[1],joystick.maximum[1]);
        text565(fb,16,105,line,1,0xbdf7);
        const bool click_flash = joystick.presses != 0 &&
            esp_timer_get_time() - joystick.last_press_at < 180000;
        if (joystick_button_status != ESP_OK) {
            text565(fb,16,125,"SW INIT ERROR",2,0xf800);
        } else {
            snprintf(line,sizeof(line),"SW %s  COUNT %u",
                joystick.down?"DOWN":click_flash?"CLICK":"UP",joystick.presses);
            text565(fb,16,125,line,2,(joystick.down||click_flash)?0xffe0:0x07e0);
        }
        // Installed stick: CH2 is horizontal, CH1 is vertical; invert both signs.
        int dx=(joystick.center[1]-joystick.raw[1])*55/2048;
        int dy=(joystick.center[0]-joystick.raw[0])*43/2048;
        if(dx < -55) dx=-55;
        if(dx > 55) dx=55;
        if(dy < -43) dy=-43;
        if(dy > 43) dy=43;
        rect565(fb,476+dx,91+dy,7,7,0xffe0);
        return;
    }
    if(page==1) {
        time_t now; struct tm ti; time(&now); localtime_r(&now,&ti);
        int nv[6] = {ti.tm_hour/10,ti.tm_hour%10,ti.tm_min/10,ti.tm_min%10,ti.tm_sec/10,ti.tm_sec%10};
        char v[12]; snprintf(v,sizeof(v),"THEME%d",ui_cfg.clock_style+1);
        draw_clock_theme_anim(fb, ui_cfg.clock_style, nv, nv, 8);
        text565(fb,18,14,"BACK",1,0x738e);
        text565(fb,466,14,v,1,0x738e);
        return;
    }

    for (int y=0; y<170; y++) rect565(fb,0,y,560,1,y<38?0x18e3:0x0841);
    draw_back(fb);
    text565(fb,108,13,menu_names[page],2,0xffff);
    text565(fb,430,15,"PAGE",1,0x8410);
    icon565(fb,506,8,page,0x7bef);
    uint16_t accent[5] = {0x07ff,0xffe0,0xf81f,0x07e0,0xfd20};
    rect565(fb,0,38,560,2,accent[page]);
    text565(fb,14,148,"PREV",1,0x8410);
    text565(fb,500,148,"NEXT",1,0x8410);

    if(page==0) {
        for(int i=0;i<3;i++) {
            int y=50+i*38; char k[8]; snprintf(k,sizeof(k),"KEY%d",i+1);
            pill565(fb,26,y,508,30,0x2104);
            text565(fb,46,y+9,k,2,0xffff);
            text565(fb,238,y+9,key_names[ui_cfg.key[i]%6],2,accent[page]);
            text565(fb,478,y+11,"NEXT",1,0x8410);
        }
    } else if(page==2) {
        char v[16];
        pill565(fb,28,48,504,32,0x2104); text565(fb,48,58,"SLEEP",2,0xffff); text565(fb,270,58,ui_cfg.sleep_enabled?"ON":"OFF",2,accent[page]);
        pill565(fb,28,86,504,32,0x2104); text565(fb,48,96,"VOLUME",2,0xffff); snprintf(v,sizeof(v),"%d",ui_cfg.volume); text565(fb,270,96,v,2,accent[page]); bar565(fb,360,96,130,ui_cfg.volume,accent[page]);
        pill565(fb,28,124,504,32,0x2104); text565(fb,48,134,"BRIGHT",2,0xffff); snprintf(v,sizeof(v),"%d",ui_cfg.brightness); text565(fb,270,134,v,2,accent[page]); bar565(fb,360,134,130,ui_cfg.brightness,accent[page]);
    } else if(page==3) {
        pill565(fb,42,58,476,76,0x2104);
        text565(fb,70,72,"CITY",2,0xffff);
        text565(fb,210,70,city_names[ui_cfg.city%6],2,accent[page]);
        text565(fb,70,112,"TAP TO CHANGE",1,0xbdf7);
    }
}

static void native_ui_loop(void)
{
    uint16_t *fb=heap_caps_malloc(560*170*2,MALLOC_CAP_SPIRAM); assert(fb);
    int page=4,selected=4,down_x=0,down_y=0,last_x=0,last_y=0; bool was=false,dirty=true; time_t last=0;
    int stable_x=0, stable_y=0, stable_count=0;
    int64_t last_action_ms = 0;
    int prev_clock[6] = {0}, curr_clock[6] = {0}, next_clock[6] = {0}, anim_phase = 8;
    time_t init_now = time(NULL);
    struct tm init_ti;
    localtime_r(&init_now, &init_ti);
    curr_clock[0]=next_clock[0]=prev_clock[0]=init_ti.tm_hour/10;
    curr_clock[1]=next_clock[1]=prev_clock[1]=init_ti.tm_hour%10;
    curr_clock[2]=next_clock[2]=prev_clock[2]=init_ti.tm_min/10;
    curr_clock[3]=next_clock[3]=prev_clock[3]=init_ti.tm_min%10;
    curr_clock[4]=next_clock[4]=prev_clock[4]=init_ti.tm_sec/10;
    curr_clock[5]=next_clock[5]=prev_clock[5]=init_ti.tm_sec%10;
    last = init_now;
    board_keys_init();
    joystick_button_status = joystick_button_init();
    joystick.error = joystick_init();
    ESP_LOGI("joystick", "init=%s Y=-CH1/GPIO2 X=-CH2/GPIO1 SW=GPIO42 sw-fast v4",
        esp_err_to_name(joystick.error));
    ESP_LOGI("joystick", "button=%s poll=%dus press=%dus release=%dus",
        esp_err_to_name(joystick_button_status), JOYSTICK_BUTTON_POLL_US,
        JOYSTICK_BUTTON_PRESS_US, JOYSTICK_BUTTON_RELEASE_US);
    int64_t last_joy_render = 0, last_joy_log = 0;
    while(1) {
        const bool previous_down = joystick.down;
        const unsigned previous_presses = joystick.presses;
        joystick_button_snapshot();
        joystick_sample();
        const int64_t joy_now = esp_timer_get_time();
        if (joystick.presses != previous_presses) {
            ESP_LOGI("joystick", "SW press count=%u last_event_age=%lldms",
                joystick.presses, (long long)((joy_now-joystick.last_press_at)/1000));
        }
        if (page == 4 && (joy_now-last_joy_render >= 100000 ||
                         joystick.down != previous_down || joystick.presses != previous_presses)) {
            dirty=true; last_joy_render=joy_now;
        }
        if (page == 4 && joy_now-last_joy_log >= 1000000) {
            ESP_LOGI("joystick", "CH1=%d CH2=%d SW=%d COUNT=%u error=%s",
                joystick.raw[0],joystick.raw[1],joystick.down,joystick.presses,esp_err_to_name(joystick.error));
            last_joy_log=joy_now;
        }
        const int key = board_key_pressed();
        if (key == 1) {
            page = page < 0 ? selected : -1;
            dirty = true;
        } else if (key >= 0) {
            selected = (selected + (key == 0 ? 4 : 1)) % 5;
            if (page >= 0) page = selected;
            dirty = true;
        }
        int x=0,y=0; bool pressed=native_touch_point(&x,&y);
        if(pressed&&!was){
            down_x=x; down_y=y; last_x=x; last_y=y;
            stable_x=x; stable_y=y; stable_count=1;
        }
        if(pressed){
            if (x > stable_x-12 && x < stable_x+12 && y > stable_y-12 && y < stable_y+12) {
                stable_count++;
            } else {
                stable_x=x; stable_y=y; stable_count=1;
            }
            last_x=x; last_y=y;
        }
        if(!pressed&&was){
            int64_t now_ms = esp_timer_get_time() / 1000;
            int dx=last_x-down_x, dy=last_y-down_y;
            bool swipe = (dx > 95 || dx < -95) && dy < 38 && dy > -38;
            bool tap = dx < 30 && dx > -30 && dy < 30 && dy > -30 && stable_count >= 2;
            if (now_ms - last_action_ms > 180) {
                if(page<0){
                    if(swipe && dx>0){selected=(selected+4)%5;dirty=true;}
                    else if(swipe && dx<0){selected=(selected+1)%5;dirty=true;}
                    else if(tap && down_x<135 && down_y>45){selected=(selected+4)%5;dirty=true;}
                    else if(tap && down_x>425 && down_y>45){selected=(selected+1)%5;dirty=true;}
                    else if(tap && down_x>=135 && down_x<=425 && down_y>42){page=selected;dirty=true;}
                } else if(tap && down_x<92&&down_y<44) { page=-1; dirty=true; }
                else if(tap && down_x<110&&down_y>44) { page=(page+4)%5; selected=page; dirty=true; }
                else if(tap && down_x>450&&down_y>44) { page=(page+1)%5; selected=page; dirty=true; }
                else if(swipe && dx>0) { page=(page+4)%5; selected=page; dirty=true; }
                else if(swipe && dx<0) { page=(page+1)%5; selected=page; dirty=true; }
                else if(tap) {
                    if(page==0){int row=(down_y-45)/38;if(row>=0&&row<3)ui_cfg.key[row]=(ui_cfg.key[row]+1)%6;}
                    else if(page==1){ui_cfg.clock_style=(ui_cfg.clock_style+1)%3;anim_phase=8;}
                    else if(page==2){if(down_y>=48&&down_y<84)ui_cfg.sleep_enabled=!ui_cfg.sleep_enabled;else if(down_y>=86&&down_y<122)ui_cfg.volume=(ui_cfg.volume+10)%110;else if(down_y>=124){ui_cfg.brightness=(ui_cfg.brightness%100)+20;if(ui_cfg.brightness>100)ui_cfg.brightness=20;brightness_apply();}}
                    else if(page==3)ui_cfg.city=(ui_cfg.city+1)%6;
                    else if(page==4)joystick_zero();
                    if(page!=4) settings_save();
                    dirty=true;
                }
                if (dirty) {
                    ESP_LOGI(TAG, "touch action page=%d selected=%d down=%d,%d last=%d,%d dx=%d dy=%d",
                             page, selected, down_x, down_y, last_x, last_y, dx, dy);
                    last_action_ms = now_ms;
                }
            }
        }
        was=pressed;
        time_t now=time(NULL);
        if(page==1 && now!=last){
            struct tm ti; localtime_r(&now,&ti);
            int nv[6] = {ti.tm_hour/10,ti.tm_hour%10,ti.tm_min/10,ti.tm_min%10,ti.tm_sec/10,ti.tm_sec%10};
            for(int i=0;i<6;i++){prev_clock[i]=curr_clock[i]; next_clock[i]=nv[i]; curr_clock[i]=nv[i];}
            anim_phase=0; dirty=true; last=now;
        } else if(page==1 && anim_phase<8) {
            anim_phase++; dirty=true;
        }
        if(dirty){
            if(page<0)draw_menu(fb,selected);else draw_settings_page(fb,page);
            if(page==1 && anim_phase<8){
                draw_settings_page(fb,page);
                draw_clock_theme_anim(fb, ui_cfg.clock_style, prev_clock, next_clock, anim_phase);
            }
            native_present(fb,false);dirty=false;
        }
        vTaskDelay(pdMS_TO_TICKS(page==1 && anim_phase<8 ? 38 : 30));
    }
}

static const axs15231b_lcd_init_cmd_t lcd_init_cmds[] = {
//  {cmd, { data }, data_size, delay_ms}
    {0xBB, (uint8_t[]){0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x5A, 0xA5}, 8, 0},
    {0xA0, (uint8_t[]){0x00, 0x10, 0x00, 0x02, 0x00, 0x00, 0x64, 0x3F, 0x20, 0x05, 0x3F, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x00}, 17, 0},
    {0xA2, (uint8_t[]){0x30, 0x04, 0x0A, 0x3C, 0xEC, 0x54, 0xC4, 0x30, 0xAC, 0x28, 0x7F, 0x7F, 0x7F, 0x20, 0xF8, 0x10, 0x02, 0xFF, 0xFF, 0xF0, 0x90, 0x01, 0x32, 0xA0, 0x91, 0xC0, 0x20, 0x7F, 0xFF, 0x00, 0x54}, 31, 0},
    {0xD0, (uint8_t[]){0x30, 0xAC, 0x21, 0x24, 0x08, 0x09, 0x10, 0x01, 0xAA, 0x14, 0xC2, 0x00, 0x22, 0x22, 0xAA, 0x03, 0x10, 0x12, 0x40, 0x14, 0x1E, 0x51, 0x15, 0x00, 0x40, 0x10, 0x00, 0x03, 0x3D, 0x12}, 30, 0},
    {0xA3, (uint8_t[]){0xA0, 0x06, 0xAA, 0x08, 0x08, 0x02, 0x0A, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x55, 0x55}, 22, 0},
    {0xC1, (uint8_t[]){0x33, 0x04, 0x02, 0x02, 0x71, 0x05, 0x24, 0x55, 0x02, 0x00, 0x41, 0x00, 0x53, 0xFF, 0xFF, 0xFF, 0x4F, 0x52, 0x00, 0x4F, 0x52, 0x00, 0x45, 0x3B, 0x0B, 0x02, 0x0D, 0x00, 0xFF, 0x40}, 30, 0},
    {0xC3, (uint8_t[]){0x00, 0x00, 0x00, 0x50, 0x03, 0x00, 0x00, 0x00, 0x01, 0x80, 0x01}, 11, 0},
    {0xC4, (uint8_t[]){0x00, 0x24, 0x33, 0x90, 0x50, 0xea, 0x64, 0x32, 0xC8, 0x64, 0xC8, 0x32, 0x90, 0x90, 0x11, 0x06, 0xDC, 0xFA, 0x04, 0x03, 0x80, 0xFE, 0x10, 0x10, 0x00, 0x0A, 0x0A, 0x44, 0x50}, 29, 0},
    {0xC5, (uint8_t[]){0x18, 0x00, 0x00, 0x03, 0xFE, 0x78, 0x33, 0x20, 0x30, 0x10, 0x88, 0xDE, 0x0D, 0x08, 0x0F, 0x0F, 0x01, 0x78, 0x33, 0x20, 0x10, 0x10, 0x80}, 23, 0},
    {0xC6, (uint8_t[]){0x05, 0x0A, 0x05, 0x0A, 0x00, 0xE0, 0x2E, 0x0B, 0x12, 0x22, 0x12, 0x22, 0x01, 0x00, 0x00, 0x3F, 0x6A, 0x18, 0xC8, 0x22}, 20, 0},
    {0xC7, (uint8_t[]){0x50, 0x32, 0x28, 0x00, 0xa2, 0x80, 0x8f, 0x00, 0x80, 0xff, 0x07, 0x11, 0x9F, 0x6f, 0xff, 0x26, 0x0c, 0x0d, 0x0e, 0x0f}, 20, 0},
    {0xC9, (uint8_t[]){0x33, 0x44, 0x44, 0x01}, 4, 0},
    {0xCF, (uint8_t[]){0x34, 0x1E, 0x88, 0x58, 0x13, 0x18, 0x56, 0x18, 0x1E, 0x68, 0xF7, 0x00, 0x65, 0x0C, 0x22, 0xC4, 0x0C, 0x77, 0x22, 0x44, 0xAA, 0x55, 0x04, 0x04, 0x12, 0xA0, 0x08}, 27, 0},
    {0xD5, (uint8_t[]){0x3E, 0x3E, 0x88, 0x00, 0x44, 0x04, 0x78, 0x33, 0x20, 0x78, 0x33, 0x20, 0x04, 0x28, 0xD3, 0x47, 0x03, 0x03, 0x03, 0x03, 0x86, 0x00, 0x00, 0x00, 0x30, 0x52, 0x3f, 0x40, 0x40, 0x96}, 30, 0},
    {0xD6, (uint8_t[]){0x10, 0x32, 0x54, 0x76, 0x98, 0xBA, 0xDC, 0xFE, 0x95, 0x00, 0x01, 0x83, 0x75, 0x36, 0x20, 0x75, 0x36, 0x20, 0x3F, 0x03, 0x03, 0x03, 0x10, 0x10, 0x00, 0x04, 0x51, 0x20, 0x01, 0x00}, 30, 0},
    {0xD7, (uint8_t[]){0x0a, 0x08, 0x0e, 0x0c, 0x1E, 0x18, 0x19, 0x1F, 0x00, 0x1F, 0x1A, 0x1F, 0x3E, 0x3E, 0x04, 0x00, 0x1F, 0x1F, 0x1F}, 19, 0},
    {0xD8, (uint8_t[]){0x0B, 0x09, 0x0F, 0x0D, 0x1E, 0x18, 0x19, 0x1F, 0x01, 0x1F, 0x1A, 0x1F}, 12, 0},
    {0xD9, (uint8_t[]){0x00, 0x0D, 0x0F, 0x09, 0x0B, 0x1F, 0x18, 0x19, 0x1F, 0x01, 0x1E, 0x1A, 0x1F}, 13, 0},
    {0xDD, (uint8_t[]){0x0C, 0x0E, 0x08, 0x0A, 0x1F, 0x18, 0x19, 0x1F, 0x00, 0x1E, 0x1A, 0x1F}, 12, 0},
    {0xDF, (uint8_t[]){0x44, 0x73, 0x4B, 0x69, 0x00, 0x0A, 0x02, 0x90}, 8, 0},
    {0xE0, (uint8_t[]){0x19, 0x20, 0x0A, 0x13, 0x0E, 0x09, 0x12, 0x28, 0xD4, 0x24, 0x0C, 0x35, 0x13, 0x31, 0x36, 0x2f, 0x03}, 17, 0},
    {0xE1, (uint8_t[]){0x38, 0x20, 0x09, 0x12, 0x0E, 0x08, 0x12, 0x28, 0xC5, 0x24, 0x0C, 0x34, 0x12, 0x31, 0x36, 0x2f, 0x27}, 17, 0},
    {0xE2, (uint8_t[]){0x19, 0x20, 0x0A, 0x11, 0x09, 0x06, 0x11, 0x25, 0xD4, 0x22, 0x0B, 0x33, 0x12, 0x2D, 0x32, 0x2f, 0x03}, 17, 0},
    {0xE3, (uint8_t[]){0x38, 0x20, 0x0A, 0x11, 0x09, 0x06, 0x11, 0x25, 0xC4, 0x21, 0x0A, 0x32, 0x11, 0x2C, 0x32, 0x2f, 0x27}, 17, 0},
    {0xE4, (uint8_t[]){0x19, 0x20, 0x0D, 0x14, 0x0D, 0x08, 0x12, 0x2A, 0xD4, 0x26, 0x0E, 0x35, 0x13, 0x34, 0x39, 0x2f, 0x03}, 17, 0},
    {0xE5, (uint8_t[]){0x38, 0x20, 0x0D, 0x13, 0x0D, 0x07, 0x12, 0x29, 0xC4, 0x25, 0x0D, 0x35, 0x12, 0x33, 0x39, 0x2f, 0x27}, 17, 0},
    {0xBB, (uint8_t[]){0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, 8, 0},
    {0x13, (uint8_t[]){0x00}, 0, 0},
    {0x11, (uint8_t[]){0x00}, 0, 200},
    {0x29, (uint8_t[]){0x00}, 0, 200},
    {0x2C, (uint8_t[]){0x00, 0x00, 0x00, 0x00}, 4, 0},
    {0x13, (uint8_t[]){0x00}, 0, 20}, // Normal display mode (cancel All Pixels Off)
};

void app_main(void)
{
    wb_audio_prepare_gpio();
    wb_diag_init(); // Also required by the aquarium build, without XiaoZhi.
    static lv_disp_draw_buf_t disp_buf; // 包含称为绘制缓冲区的内部图形缓冲区
    static lv_disp_drv_t disp_drv;      // 包含回调函数

#if (EXAMPLE_PIN_NUM_BK_LIGHT !=-1)
    /* LCD backlight */
    ESP_LOGI(TAG, "Turn off LCD backlight");
    gpio_config_t bk_gpio_config = {
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = 1ULL << EXAMPLE_PIN_NUM_BK_LIGHT};
    ESP_ERROR_CHECK(gpio_config(&bk_gpio_config));
    gpio_set_level(EXAMPLE_PIN_NUM_BK_LIGHT, EXAMPLE_LCD_BK_LIGHT_OFF_LEVEL);
#endif

    ESP_LOGI(TAG, "Initialize SPI bus");
    const spi_bus_config_t buscfg = AXS15231B_PANEL_BUS_SPI_CONFIG(EXAMPLE_PIN_NUM_LCD_SCLK,
                                                                    EXAMPLE_PIN_NUM_LCD_MOSI,
                                                                    WB_LCD_DMA_BYTES);
    // Bound internal DMA bounce buffers: PSRAM frames must not require a
    // contiguous 190400-byte internal allocation on every refresh.
    // esp_lcd keeps CS active across chunks and signals only the final chunk.

    ESP_ERROR_CHECK(spi_bus_initialize((esp_lcd_spi_bus_handle_t)EXAMPLE_LCD_SPI_NUM, &buscfg, SPI_DMA_CH_AUTO));

    ESP_LOGI(TAG, "Install panel IO");
    esp_lcd_panel_io_handle_t io_handle = NULL;
    const esp_lcd_panel_io_spi_config_t io_config = {
        .dc_gpio_num = EXAMPLE_PIN_NUM_LCD_DC,
        .cs_gpio_num = EXAMPLE_PIN_NUM_LCD_CS,
        .pclk_hz = EXAMPLE_LCD_PIXEL_CLK_HZ,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        // Vendor bit-banged reference idles SCL high and samples on the
        // rising edge, which corresponds to SPI mode 3 on ESP32-S3.
        .spi_mode = 3,
        .trans_queue_depth = 2,
        .on_color_trans_done = native_lcd_transfer_done,
        .user_ctx = NULL,
    };

    // 将 LCD 连接到 SPI 总线
    ESP_ERROR_CHECK(wb_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)EXAMPLE_LCD_SPI_NUM, &io_config, &io_handle));

    esp_lcd_panel_handle_t panel_handle = NULL;
    axs15231b_vendor_config_t vendor_config = {
        .init_cmds = lcd_init_cmds,         
        .init_cmds_size = sizeof(lcd_init_cmds) / sizeof(axs15231b_lcd_init_cmd_t),
        .flags = {
            .use_qspi_interface = 0,
        },
    };
    const esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = EXAMPLE_PIN_NUM_LCD_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = LCD_COLOR_DEPTH,
        .vendor_config = &vendor_config,
    };

    ESP_LOGI(TAG, "Install AXS15231B panel driver");
    ESP_ERROR_CHECK(esp_lcd_new_panel_axs15231b(io_handle, &panel_config, &panel_handle));

    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel_handle));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel_handle));
    // 在打开屏幕或背光之前，用户可以将预定义的图案刷新到屏幕上
    // esp_lcd_axs15231b v2.1.0 still implements the legacy `disp_off`
    // boolean semantics: false sends DISPON, true sends DISPOFF.
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel_handle, false));

    // Native renderer: no LVGL task, no continuous refresh.
    native_panel = panel_handle;
    native_lcd_done = xSemaphoreCreateBinary();
    assert(native_lcd_done);
    native_frame = heap_caps_malloc(EXAMPLE_LCD_H_RES * EXAMPLE_LCD_V_RES * sizeof(uint16_t), MALLOC_CAP_SPIRAM);
    assert(native_frame);
    ESP_LOGI(TAG, "Native renderer: LCD ready");
    // PWM starts dark. Only a completed full-frame logo transfer may light it.
    ledc_timer_config_t bl_timer = {.speed_mode=LEDC_LOW_SPEED_MODE,.duty_resolution=LEDC_TIMER_8_BIT,
        .timer_num=LEDC_TIMER_0,.freq_hz=5000,.clk_cfg=LEDC_AUTO_CLK};
    ledc_channel_config_t bl_channel = {.gpio_num=EXAMPLE_PIN_NUM_BK_LIGHT,.speed_mode=LEDC_LOW_SPEED_MODE,
        .channel=LEDC_CHANNEL_0,.intr_type=LEDC_INTR_DISABLE,.timer_sel=LEDC_TIMER_0,.duty=0,.hpoint=0};
    ESP_ERROR_CHECK(ledc_timer_config(&bl_timer));
    ESP_ERROR_CHECK(ledc_channel_config(&bl_channel));
    extern const uint8_t boot_logo[] asm("_binary_boot_logo_rgb565_start");
    wb_boot_logo_frame(native_frame,boot_logo);
    if(native_send_frame(native_frame)) {
        native_reveal_boot_logo();
        ESP_LOGI(TAG,"Boot logo visible at %lld ms",(long long)(esp_timer_get_time()/1000));
    }
    // No QR/network wait or premature OTA health success.
    // Remaining initialization runs with the logo already visible.
    ESP_ERROR_CHECK(nvs_flash_init());
    wb_wifi_init();
    native_sync_time_if_online(false);
    native_touch_init();
    settings_load();
    wb_run(native_present,native_touch_point,native_brightness);
    return;

    ESP_LOGI(TAG, "Initialize I2C bus");
    const i2c_master_bus_config_t i2c_bus_config = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .i2c_port = EXAMPLE_TOUCH_I2C_NUM,
        .scl_io_num = EXAMPLE_TOUCH_I2C_SCL,
        .sda_io_num = EXAMPLE_TOUCH_I2C_SDA,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t i2c_bus;
    ESP_ERROR_CHECK(i2c_new_master_bus(&i2c_bus_config, &i2c_bus));

    esp_lcd_panel_io_handle_t tp_io_handle = NULL;
    esp_lcd_panel_io_i2c_config_t tp_io_config = ESP_LCD_TOUCH_IO_I2C_AXS15231B_CONFIG();
    tp_io_config.scl_speed_hz = EXAMPLE_TOUCH_I2C_CLK_HZ;

    //Attach the TOUCH to the I2C bus
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_i2c(i2c_bus, &tp_io_config, &tp_io_handle));

    touch_mux = xSemaphoreCreateBinary();
    assert(touch_mux);

    const esp_lcd_touch_config_t tp_cfg = {
        .x_max = EXAMPLE_LCD_V_RES,
        .y_max = EXAMPLE_LCD_H_RES,
        .rst_gpio_num = EXAMPLE_TOUCH_RST,
        .int_gpio_num = EXAMPLE_TOUCH_INT,
        .levels = {
            .reset = 0,
            .interrupt = 0,
        },
        .flags = {
            .swap_xy = 1,
            .mirror_x = 1,
            .mirror_y = 0,
        },
        .interrupt_callback = example_touch_isr_cb,
    };

    ESP_LOGI(TAG, "Initialize touch controller AXS15231B");
    ESP_ERROR_CHECK(esp_lcd_touch_new_i2c_axs15231b(tp_io_handle, &tp_cfg, &tp));

#if (EXAMPLE_PIN_NUM_BK_LIGHT !=-1)
    /* LCD backlight on */
    ESP_LOGI(TAG, "Turn on LCD backlight");
    gpio_set_level(EXAMPLE_PIN_NUM_BK_LIGHT, EXAMPLE_LCD_BK_LIGHT_ON_LEVEL);
#endif

    ESP_LOGI(TAG, "Initialize LVGL library");
    lv_init();
    // 分配 LVGL 使用的绘制缓冲区
    // 建议选择绘制缓冲区的大小至少为屏幕大小的 1/10
    lv_color_t *buf1 = heap_caps_malloc(EXAMPLE_LCD_H_RES * EXAMPLE_LCD_DRAW_BUFF_HEIGHT * sizeof(lv_color_t), MALLOC_CAP_SPIRAM);
    assert(buf1);
    lv_color_t *buf2 = heap_caps_malloc(EXAMPLE_LCD_H_RES * EXAMPLE_LCD_DRAW_BUFF_HEIGHT * sizeof(lv_color_t), MALLOC_CAP_SPIRAM);
    assert(buf2);
    landscape_rotate_buf = heap_caps_malloc(EXAMPLE_LCD_H_RES * EXAMPLE_LCD_V_RES * sizeof(lv_color_t), MALLOC_CAP_SPIRAM);
    assert(landscape_rotate_buf);
    // 初始化 LVGL 绘制缓冲区
    lv_disp_draw_buf_init(&disp_buf, buf1, buf2, EXAMPLE_LCD_H_RES * EXAMPLE_LCD_DRAW_BUFF_HEIGHT);

    ESP_LOGI(TAG, "Register display driver to LVGL");
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = EXAMPLE_LCD_V_RES;
    disp_drv.ver_res = EXAMPLE_LCD_H_RES;
    disp_drv.flush_cb = example_lvgl_flush_cb;
    disp_drv.draw_buf = &disp_buf;
    disp_drv.user_data = panel_handle;
    disp_drv.full_refresh = 1;
    lv_disp_t *disp = lv_disp_drv_register(&disp_drv);

    ESP_LOGI(TAG, "Install LVGL tick timer");
    // LVGL 的 Tick 接口（使用 esp_timer 生成 2ms 周期性事件）
    const esp_timer_create_args_t lvgl_tick_timer_args = {
        .callback = &example_increase_lvgl_tick,
        .name = "lvgl_tick"};
    esp_timer_handle_t lvgl_tick_timer = NULL;
    ESP_ERROR_CHECK(esp_timer_create(&lvgl_tick_timer_args, &lvgl_tick_timer));
    ESP_ERROR_CHECK(esp_timer_start_periodic(lvgl_tick_timer, EXAMPLE_LVGL_TICK_PERIOD_MS * 1000));

    static lv_indev_drv_t indev_drv;    // 输入设备驱动程序（触摸）
    lv_indev_drv_init(&indev_drv);
    indev_drv.type = LV_INDEV_TYPE_POINTER;
    indev_drv.disp = disp;
    indev_drv.read_cb = example_lvgl_touch_cb;
    indev_drv.user_data = tp;

    lv_indev_drv_register(&indev_drv);

    lvgl_mux = xSemaphoreCreateMutex();
    assert(lvgl_mux);
    xTaskCreate(example_lvgl_port_task, "LVGL", EXAMPLE_LVGL_TASK_STACK_SIZE, NULL, EXAMPLE_LVGL_TASK_PRIORITY, NULL);

    ESP_LOGI(TAG, "Display LVGL demos");
    // 由于 LVGL API 不是线程安全的，因此锁定互斥体
    if (example_lvgl_lock(-1))
    {
        create_mechanical_flip_clock();
        // lv_demo_music();        /* 类似智能手机的现代音乐播放器演示 */
        // lv_demo_stress();       /* LVGL 压力测试 */
        // lv_demo_benchmark();    /* 用于测量 LVGL 性能或比较不同设置的演示 */

        // 释放互斥锁
        example_lvgl_unlock();
    }
}
