#include "wb.h"
#include "wb_battery.h"
#include "wb_charge.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static adc_oneshot_unit_handle_t bat_adc;
static adc_cali_handle_t bat_cal;
static bool background;
static int64_t started,last_battery=-1;

void wb_battery_poll(void) {
    if(!bat_adc||!bat_cal){wb_set_battery(-1,-1,false);return;}
    int sum=0;
    for(int i=0;i<16;i++) {
        int raw;
        if(adc_oneshot_read(bat_adc,ADC_CHANNEL_0,&raw)!=ESP_OK){wb_set_battery(-1,-1,false);return;}
        sum+=raw;
    }
    int mv;
    if(adc_cali_raw_to_voltage(bat_cal,sum/16,&mv)!=ESP_OK){wb_set_battery(-1,-1,false);return;}
    mv*=2;
    bool valid=mv>=2800&&mv<=4400;
    wb_set_battery(mv,valid?wb_battery_percent(mv):-1,valid);
}
static void power_tick(int64_t now) {
    wb_charge_poll(now);
    // Quickly supply the first voltage and revalidate it during boot. Keep the
    // normal five-second rate afterwards; CHAR sampling is independent of ADC.
    int64_t interval=now-started<10000000?1000000:5000000;
    if(last_battery<0||now<last_battery||now-last_battery>=interval) {
        wb_battery_poll();last_battery=now;
    }
}
static void power_worker(void *unused) {
    (void)unused;
    while(1){power_tick(esp_timer_get_time());vTaskDelay(pdMS_TO_TICKS(20));}
}
void wb_power_poll_fallback(int64_t now) {
    if(!background)power_tick(now); // No second sampler if the worker exists.
}
void wb_power_start(void) {
    started=esp_timer_get_time();last_battery=-1;
    wb_charge_init();
    adc_oneshot_unit_init_cfg_t unit={.unit_id=ADC_UNIT_2};
    adc_oneshot_chan_cfg_t ch={.atten=ADC_ATTEN_DB_12,.bitwidth=ADC_BITWIDTH_12};
    if(adc_oneshot_new_unit(&unit,&bat_adc)==ESP_OK &&
       adc_oneshot_config_channel(bat_adc,ADC_CHANNEL_0,&ch)==ESP_OK) {
        adc_cali_curve_fitting_config_t c={.unit_id=ADC_UNIT_2,.chan=ADC_CHANNEL_0,
            .atten=ADC_ATTEN_DB_12,.bitwidth=ADC_BITWIDTH_12};
        if(adc_cali_create_scheme_curve_fitting(&c,&bat_cal)!=ESP_OK)bat_cal=NULL;
    }
    power_tick(started);
    background=xTaskCreate(power_worker,"wb_power",3072,NULL,3,NULL)==pdPASS;
}
