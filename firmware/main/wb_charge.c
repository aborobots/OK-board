#include "wb_charge.h"
#include "wb_charge_filter.h"
#include "wb.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include <stdio.h>

static portMUX_TYPE charge_mux=portMUX_INITIALIZER_UNLOCKED;
static wb_charge_filter_t filter={.raw=-1,.stable=-1};
static esp_err_t input_error=ESP_ERR_INVALID_STATE;
static int64_t last_poll=-WB_CHARGE_SAMPLE_US;
void wb_charge_init(void) {
    /* 2026-11-30 board CHAR input. Never drive this pin, and never enable an
     * internal pull-up/down. INPUT mode is NOT over-voltage protection. */
    gpio_config_t cfg={.pin_bit_mask=1ULL<<WB_CHARGE_GPIO,.mode=GPIO_MODE_INPUT,
        .pull_up_en=GPIO_PULLUP_DISABLE,.pull_down_en=GPIO_PULLDOWN_DISABLE,
        .intr_type=GPIO_INTR_DISABLE};
    esp_err_t e=gpio_config(&cfg);
    portENTER_CRITICAL(&charge_mux);
    input_error=e;filter=(wb_charge_filter_t){.raw=-1,.stable=-1};
    last_poll=-WB_CHARGE_SAMPLE_US;
    portEXIT_CRITICAL(&charge_mux);
    wb_set_charge_state(WB_CHARGE_UNKNOWN);
}
void wb_charge_poll(int64_t now) {
    /* Sole sampler: early power worker, or input fallback if task creation failed. */
    if(now>=last_poll&&now-last_poll<WB_CHARGE_SAMPLE_US)return;
    last_poll=now;
    int level=input_error==ESP_OK?gpio_get_level(WB_CHARGE_GPIO):-1;
    portENTER_CRITICAL(&charge_mux);
    unsigned before=filter.state,state=wb_charge_sample(&filter,level,now);
    portEXIT_CRITICAL(&charge_mux);
    if(before!=state)wb_set_charge_state(state);
}
void wb_charge_diag_send(void) {
    wb_charge_filter_t f;esp_err_t e;
    portENTER_CRITICAL(&charge_mux);f=filter;e=input_error;portEXIT_CRITICAL(&charge_mux);
    char json[384];
    snprintf(json,sizeof(json),
        "{\"t\":\"charge_diag\",\"gpio\":39,\"input_only\":true,\"pulls\":false,\"error\":%d,"
        "\"raw\":%d,\"stable\":%d,\"state\":%u,\"edges\":%u,\"intervals\":%u,"
        "\"high_ms\":%lld,\"low_ms\":%lld,\"sample_ms\":%lld}",
        e,f.raw,f.stable,f.state,f.edges,f.intervals,
        (long long)(f.high_us/1000),(long long)(f.low_us/1000),(long long)(f.sampled_at/1000));
    wb_transport_send(json);
}
