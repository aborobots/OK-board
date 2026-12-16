#include "wb_amp.h"
#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "hal/gpio_ll.h"
#include "soc/gpio_struct.h"

static portMUX_TYPE amp_mux = portMUX_INITIALIZER_UNLOCKED;
static bool initialized, registered, stream_ready, enabled;
static volatile bool stopped;

static void off_locked(void) {
    gpio_ll_set_level(&GPIO, WB_AMP_CTRL_GPIO, 0);
    enabled = false;
}

static void shutdown_amp(void) {
    portENTER_CRITICAL(&amp_mux);
    stopped = true;
    stream_ready = false;
    off_locked();
    portEXIT_CRITICAL(&amp_mux);
}

void IRAM_ATTR wb_amp_emergency_off(void) {
    /* The panic handler has already stopped the other core. Never try to
     * acquire a possibly interrupted lock here. */
    stopped = true;
    gpio_ll_set_level(&GPIO, WB_AMP_CTRL_GPIO, 0);
}

esp_err_t wb_amp_init(void) {
    portENTER_CRITICAL(&amp_mux);
    initialized = false;
    stream_ready = false;
    off_locked(); /* Preload LOW before switching the pad to output. */
    portEXIT_CRITICAL(&amp_mux);
    gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << WB_AMP_CTRL_GPIO,
        .mode = GPIO_MODE_OUTPUT,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t e = gpio_config(&cfg);
    if (e == ESP_OK && !registered) {
        e = esp_register_shutdown_handler(shutdown_amp);
        if (e == ESP_OK) registered = true;
    }
    portENTER_CRITICAL(&amp_mux);
    initialized = e == ESP_OK && !stopped;
    off_locked();
    portEXIT_CRITICAL(&amp_mux);
    return e;
}

void wb_amp_stream_ready(bool ready) {
    portENTER_CRITICAL(&amp_mux);
    stream_ready = ready && initialized && !stopped;
    if (!stream_ready) off_locked();
    portEXIT_CRITICAL(&amp_mux);
}

esp_err_t wb_amp_output(bool audible) {
    portENTER_CRITICAL(&amp_mux);
    if (!audible) {
        off_locked();
        portEXIT_CRITICAL(&amp_mux);
        return ESP_OK;
    }
    bool already_on = enabled;
    portEXIT_CRITICAL(&amp_mux);
    /* NS4168 needs at least 100us LOW for shutdown. No short CTRL pulses.
     * Only the audio worker requests ON; no lock is held during this delay. */
    if (!already_on) esp_rom_delay_us(120);
    portENTER_CRITICAL(&amp_mux);
    esp_err_t e = initialized && stream_ready && !stopped ? ESP_OK : ESP_ERR_INVALID_STATE;
    if (e == ESP_OK) {
        gpio_ll_set_level(&GPIO, WB_AMP_CTRL_GPIO, 1);
        enabled = true;
    } else off_locked();
    portEXIT_CRITICAL(&amp_mux);
    return e;
}
