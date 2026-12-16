#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "joystick_button.h"
#include "wb.h"
#include "wb_agent_input.h"
#include "wb_joystick.h"
#include "wb_led.h"
#include "wb_input_policy.h"
#include "wb_clock_logic.h"
#include "wb_standby_filter.h"
#include "wb_chat_expression.h"
#include <string.h>
static const int pins[] = {48, 21, 47, 42};
static adc_oneshot_unit_handle_t joy_adc;
static int centers[2] = {2048, 2048};
static portMUX_TYPE agent_tap_mux=portMUX_INITIALIZER_UNLOCKED;
static unsigned agent_pending_taps;
void wb_agent_key_tap(unsigned index) {
  if(!wb_agent_keycode(index))return;
  int page;wb_settings_t cfg;wb_controls(&page,&cfg);
  if(!wb_edit_page(page) || wb_touch_cal_active())return;
  portENTER_CRITICAL(&agent_tap_mux);
  agent_pending_taps |= 1u<<index;
  portEXIT_CRITICAL(&agent_tap_mux);
}

static void inputs(void *arg) {
  (void)arg;
  joystick_button_state_t keys[4] = {0};
  int last_page = WB_HOME;
  bool ptt = false;
  bool last_cal = false, cal_long = false;
  int64_t joy_held_at = 0;
  wb_joy_model_t joy_model={0};unsigned joy_revision=0;
  wb_joy_output_t last_joy={0};int last_connection=-1;
  unsigned touch_keys=0;
  int64_t touch_until=0;
  wb_clock_input_guard_t wake_guard={0};
  wb_standby_axis_filter_t standby_axis={0};
  unsigned delivered_joy_presses=0;
  while (1) {
    int page;
    wb_settings_t cfg;
    wb_input_controls(&page, &cfg);
    unsigned bits = 0, pressed=0;
    bool cal = wb_touch_cal_active();
    bool changed = page != last_page || cal != last_cal;
    int64_t now = esp_timer_get_time();
    wb_power_poll_fallback(now);
    wb_ota_input_ready();
    for (int i = 0; i < 4; i++) {
      bool before = keys[i].down;
      joystick_button_update(&keys[i], !gpio_get_level(pins[i]), now);
      if (keys[i].down)
        bits |= 1u << i;
      if (before != keys[i].down) {
        changed = true;
        if (i == 3 && keys[i].down && cal)
          wb_touch_cal_cancel();
        if(keys[i].down)pressed|=1u<<i;
      }
    }
    int raw[2]={centers[0],centers[1]};
    bool valid=joy_adc && adc_oneshot_read(joy_adc,ADC_CHANNEL_0,&raw[0])==ESP_OK &&
                         adc_oneshot_read(joy_adc,ADC_CHANNEL_1,&raw[1])==ESP_OK;
    int xp=wb_agent_axis_percent(raw[0],centers[0]),yp=wb_agent_axis_percent(raw[1],centers[1]);
    bool axis_active=wb_standby_axis_active(&standby_axis,valid,xp,yp,now);
    bool active=bits || axis_active;
    unsigned source=bits?WB_ACTIVITY_KEY:WB_ACTIVITY_JOY;
    if(active)wb_user_activity_from(source);
    bool woke=!cal && (page==WB_CLOCK_FACE||page==WB_AQUARIUM_FACE) && active && wb_clock_wake_reason(source);
    if(woke){wb_controls(&page,&cfg);changed=true;}
    bool blocked=wb_clock_consume_input(&wake_guard,woke,bits,valid,xp,yp) || page==WB_CLOCK_FACE || page==WB_AQUARIUM_FACE || wb_ota_busy();
    if(!blocked && !cal && wb_edit_page(page)) {
      if(pressed&1u)wb_event("backspace",1);
      if(pressed&4u){wb_event("confirm",1);if(page==WB_AGENT)wb_led_agent_confirm();}
    }
    if((pressed&8u) && !blocked)delivered_joy_presses++;
    if (keys[3].down && !blocked) {
      if (!joy_held_at)
        joy_held_at = now;
      if (!blocked && !cal_long && !cal && (page == WB_HOME || page == WB_SETTINGS) &&
          now - joy_held_at > 2000000) {
        wb_ptt(false, false);
        wb_touch_cal_start();
        cal_long = true;
        cal = true;
        changed = true;
      }
    } else {
      joy_held_at = 0;
      cal_long = false;
    }
    if(page==WB_AQUARIUM&&page==last_page&&!blocked&&!cal){
      wb_aquarium_key(pressed);
      if(pressed&1u){wake_guard.held=true;blocked=true;}
    }
    bool talk_page = page == WB_VOICE || page == WB_CHAT || page == WB_AGENT;
    bool want_ptt = !blocked && !cal && page!=WB_CHAT && talk_page && keys[1].down;
    if (ptt != want_ptt) {
      wb_ptt(want_ptt, page == WB_CHAT);
      ptt = want_ptt;
    }
    int visible_page;wb_settings_t visible_cfg;wb_controls(&visible_page,&visible_cfg);
    bool edit_active=!blocked && !cal && wb_edit_page(visible_page);
    wb_joy_config_t jc;unsigned jr=wb_joystick_config(&jc);
    if(jr!=joy_revision||page!=last_page||cfg.connection!=last_connection||cal!=last_cal) {
      memset(&joy_model,0,sizeof(joy_model));changed=true;joy_revision=jr;
      if(last_connection>=0)wb_transport_mouse(0,0,0,0,last_connection);
    }
    bool joy_active=!blocked && wb_input_joy_allowed(visible_page,cal,jc.agent_only);
    wb_joy_output_t jo=wb_joy_update(&joy_model,&jc,joy_active,valid,
        wb_agent_axis_percent(raw[0],centers[0]),wb_agent_axis_percent(raw[1],centers[1]),keys[3].down,now);
    unsigned old_touch=touch_keys,requested=0;
    portENTER_CRITICAL(&agent_tap_mux);
    if(!edit_active)agent_pending_taps=0;
    else if(now>=touch_until){requested=agent_pending_taps;agent_pending_taps=0;}
    portEXIT_CRITICAL(&agent_tap_mux);
    if(!edit_active || now>=touch_until)touch_keys=0;
    if(requested){touch_keys=requested;touch_until=now+20000;}
    if(requested&1u)wb_event("backspace",1);
    if(requested&4u){wb_event("confirm",1);if(visible_page==WB_AGENT)wb_led_agent_confirm();}
    changed |= old_touch!=touch_keys||memcmp(&jo.direction,&last_joy.direction,sizeof(jo.direction))||memcmp(&jo.centre,&last_joy.centre,sizeof(jo.centre));
    if(jo.dx||jo.dy||jo.wheel||jo.buttons!=last_joy.buttons)wb_transport_mouse(jo.dx,jo.dy,jo.wheel,jo.buttons,cfg.connection);
    last_joy=jo;last_connection=cfg.connection;
    if (changed) {
      uint8_t codes[6] = {0}, mod = 0;
      int count = 0;
      /* Page overrides are temporary; user mappings stay in NVS. */
      if (!blocked && !cal && page != WB_GAME && !talk_page) {
        for (int i = 0; i < 3; i++)
          if (keys[i].down) {
            mod |= cfg.keys[i].modifier;
            if (cfg.keys[i].key)
              codes[count++] = cfg.keys[i].key;
          }
      }
      if (!blocked && !cal && wb_edit_page(page)) {
        wb_agent_keys(codes,bits,touch_keys,0);
      }
      /* Merge without replacing the existing three-key / Agent bindings. */
      const wb_joy_key_t extra[]={jo.direction,jo.centre};
      for(int i=0;i<2;i++) {
        if(!extra[i].key)continue;
        mod|=extra[i].mod;
        bool found=false;for(int j=0;j<6;j++)if(codes[j]==extra[i].key)found=true;
        if(!found)for(int j=0;j<6;j++)if(!codes[j]){codes[j]=extra[i].key;break;}
      }
      wb_transport_report(mod, codes, cfg.connection);
    }
    last_page = page;
    last_cal = cal;
    wb_set_joystick(blocked?0:centers[0] - raw[0], blocked?0:centers[1] - raw[1], blocked?0:bits,
                    delivered_joy_presses);
    vTaskDelay(pdMS_TO_TICKS(5));
  }
}
void wb_input_start(void) {
  gpio_config_t io = {.pin_bit_mask = (1ULL << 48) | (1ULL << 21) |
                                      (1ULL << 47) | (1ULL << 42),
                      .mode = GPIO_MODE_INPUT,
                      .pull_up_en = true};
  gpio_config(&io);
  adc_oneshot_chan_cfg_t ch = {.atten = ADC_ATTEN_DB_12,
                               .bitwidth = ADC_BITWIDTH_12};
  adc_oneshot_unit_init_cfg_t unit = {.unit_id = ADC_UNIT_1};
  if (adc_oneshot_new_unit(&unit, &joy_adc) == ESP_OK) {
    adc_oneshot_config_channel(joy_adc, ADC_CHANNEL_0, &ch);
    adc_oneshot_config_channel(joy_adc, ADC_CHANNEL_1, &ch);
    int sums[2] = {0};
    bool ok = true;
    for (int n = 0; n < 32; n++) {
      for (int a = 0; a < 2; a++) {
        int v = 0;
        if (adc_oneshot_read(joy_adc, a, &v) != ESP_OK)
          ok = false;
        sums[a] += v;
      }
      vTaskDelay(pdMS_TO_TICKS(2));
    }
    if (ok) {
      centers[0] = sums[0] / 32;
      centers[1] = sums[1] / 32;
    }
  }
  xTaskCreate(inputs, "wb_input", 4096, NULL, 5, NULL);
}
