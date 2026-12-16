#include "driver/ledc.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "wb.h"
#include "wb_blow.h"
#include "wb_connection_ui.h"
#include "wb_agent_view.h"
#include "wb_gesture.h"
#include "wb_motion.h"
#include "wb_contact.h"
#include "wb_aquarium_touch.h"
#include "wb_clock_logic.h"
#include "wb_standby_filter.h"
#include "wb_flip_logic.h"
#include "wb_weather.h"
#include "wb_levels.h"
#include "wb_wake.h"
#include "wb_wake_logic.h"
#include "wb_chat_logic.h"
#include "wb_led.h"
#include "wb_input_policy.h"
#include "wb_sfx.h"
#include <stdlib.h>
#include <string.h>
typedef struct {
  int x, y, page, swipe, dx, moved;
  unsigned sequence;
  unsigned app_generation;
  int app_base;
  bool intentional_touch;
} tap_t;
static QueueHandle_t taps;
static bool (*read_touch)(int *, int *);
static portMUX_TYPE drag_mux = portMUX_INITIALIZER_UNLOCKED;
static int drag_offset;
static bool dragging;
static int shown_offset;
static int shown_apps_offset, shown_apps_count;
static unsigned shown_apps_generation;
static bool shown_apps_settled=true;
static unsigned contact_sequence;
static bool contact_down;
static unsigned contact_presence(bool down, bool new_stroke) {
  portENTER_CRITICAL(&drag_mux);
  if(new_stroke) contact_sequence++;
  contact_down=down;
  unsigned sequence=contact_sequence;
  portEXIT_CRITICAL(&drag_mux);
  return sequence;
}
static void drag(int offset, bool active) {
  portENTER_CRITICAL(&drag_mux);
  drag_offset = offset;
  dragging = active;
  portEXIT_CRITICAL(&drag_mux);
}
void wb_game_tick(int x, int y, bool start, int64_t now);
void wb_game_reset(void);
bool wb_game_done(void);
static void touch_task(void *arg) {
  (void)arg;
  bool was = false, talk = false;
  bool tap_blocked = false;
  bool menu_horizontal=false;
  int64_t tap_inhibit_until = 0;
  unsigned sequence = 0;
  unsigned app_generation=0;
  int app_count=0;
  bool app_settled=true;
  int slider=-1,slider_value=0;
  wb_contact_t contact = {0};
  int stable = 0, up = 0, sx = 0, sy = 0, ex = 0, ey = 0, start_page = -1,
      moved = 0, drag_base = 0;
  while (1) {
    int x = 0, y = 0, rx = 0, ry = 0;
    bool calibrating = wb_touch_cal_active();
    bool raw_down = read_touch(&rx, &ry);
    bool down = wb_touch_process(raw_down, rx, ry, &x, &y);
    if (calibrating || wb_touch_cal_active() || wb_ota_busy()) {
      if(slider>=0){wb_level_set(slider,slider_value,true);slider=-1;}
      if (talk)
        wb_ptt(false, false);
      was = talk = false;
      stable = up = 0;
      contact_presence(false,false);
      drag(0, false);
      vTaskDelay(pdMS_TO_TICKS(8));
      continue;
    }
    int page;
    wb_settings_t cfg;
    wb_controls(&page, &cfg);
    int64_t touch_now=esp_timer_get_time();
    if (down) {
      up = 0;
      if (!was && !stable) {
        wb_contact_begin(&contact,x,y,touch_now);
        sequence=contact_presence(true,true);
        tap_blocked=touch_now<tap_inhibit_until;
      }
      else wb_contact_update(&contact,x,y,touch_now);
      if(wb_standby_touch_confirmed(contact.samples,contact.started,contact.last_down))
        wb_user_activity_from(WB_ACTIVITY_TOUCH);
      if (!was) {
        if (!stable) {
          slider=-1;
          sx = x;
          sy = y;
          start_page = page;
          menu_horizontal=false;
          moved = 0;
          drag_base = 0;
          ex = x;
          ey = y;
        }
        // Two valid reports debounce a press; a single empty read between
        // them is allowed. Do not demand consecutive reports or a pause.
        if (++stable >= 2) {
          was = true;
          ex = x;
          ey = y;
          moved = abs(x - sx) > 20 || abs(y - sy) > 20;
          if(page==WB_SETTINGS && start_page==WB_SETTINGS) {
            slider=wb_slider_hit(sx,sy);
            if(slider>=0){slider_value=wb_slider_value(slider,x);wb_level_set(slider,slider_value,false);}
          }
          if (page == WB_HOME || page == WB_PC) {
            portENTER_CRITICAL(&drag_mux);
            drag_base = page==WB_PC?shown_apps_offset:shown_offset;
            app_generation=shown_apps_generation;app_count=shown_apps_count;
            app_settled=shown_apps_settled;
            portEXIT_CRITICAL(&drag_mux);
            int first_offset=drag_base;
            if(page==WB_PC && sy>=30 && abs(x-sx)*10>abs(y-sy)*12)
              first_offset=wb_apps_drag(drag_base,x-sx,app_count);
            drag(first_offset, true);
          }
          talk = (page == WB_VOICE)
                     ? wb_voice_hit(x,y)==1 && wb_voice_hit(sx,sy)==1
                     : page == WB_AGENT && wb_agent_hit(x,y)==1 && wb_agent_hit(sx,sy)==1;
          talk = talk && !moved;
          if (talk)
            wb_ptt(true, page == WB_CHAT);
        }
      } else {
        ex = x;
        ey = y;
        if(talk && start_page==WB_AGENT && wb_agent_hit(x,y)!=1) {
          wb_ptt(false,false);talk=false;moved=1;
        }
        if(slider>=0 && page==WB_SETTINGS && start_page==WB_SETTINGS) {
          slider_value=wb_slider_value(slider,x);wb_level_set(slider,slider_value,false);
        }
        if (page == WB_HOME && start_page == WB_HOME) {
          int dx = drag_base;
          if(abs(x-sx)>=8 && abs(x-sx)*10>abs(y-sy)*12)menu_horizontal=true;
          if (menu_horizontal)
            dx += x - sx;
          if (dx > WB_MENU_STRIDE)
            dx = WB_MENU_STRIDE;
          if (dx < -WB_MENU_STRIDE)
            dx = -WB_MENU_STRIDE;
          drag(dx, true);
        } else if(page==WB_PC && start_page==WB_PC) {
          int dx=0;
          if(sy>=30 && abs(x-sx)*10>abs(y-sy)*12) dx=x-sx;
          drag(wb_apps_drag(drag_base,dx,app_count),true);
        }
        if (abs(x - sx) > 20 || abs(y - sy) > 20) {
          moved = 1;
          if (talk) {
            wb_ptt(false, start_page == WB_CHAT);
            talk = false;
          }
        }
      }
    } else if (stable || was) {
      if(up<1000000) up++;
      if(!wb_contact_release_ready(&contact,up,touch_now)) {
        vTaskDelay(pdMS_TO_TICKS(8));
        continue;
      }
      // Confirm release only after a sustained quiet interval. A resumed
      // report before that keeps the original start/moved state intact.
      contact_presence(false,false);
      if(contact.moved || tap_blocked)
        tap_inhibit_until=touch_now+WB_TOUCH_REARM_US;
      bool preview_tap=!tap_blocked &&
        ((page==WB_CLOCK && start_page==WB_CLOCK &&
          wb_clock_preview_stroke(sx,sy,ex,ey,contact.max_distance2)) ||
         (page==WB_CLOCK_FACE && start_page==WB_CLOCK_FACE &&
          wb_clock_preview_exit_stroke(sx,sy,ex,ey,contact.max_distance2)));
      if (was || preview_tap) {
        if(slider>=0) {
          // A captured slider owns the entire stroke, including its release.
          // It can never become a menu click or calibration/Wi-Fi button tap.
          wb_level_set(slider,slider_value,true);
        } else if (talk)
          wb_ptt(false, start_page == WB_CHAT);
        else if (page == start_page) {
          int swipe = (page == WB_HOME || (page==WB_PC && sy>=30)) ? wb_swipe_delta(ex - sx, ey - sy) : 0;
          bool tap_ok=(wb_contact_is_tap(&contact) || preview_tap) && !tap_blocked &&
            (page!=WB_HOME || abs(drag_base)<=6) && (page!=WB_PC || app_settled);
          /* Clock wake is intentional touch, not one/two noisy controller
           * packets. Menu gestures and the forgiving preview exit are intact. */
          if(page==WB_CLOCK_FACE && !preview_tap &&
             !wb_standby_touch_confirmed(contact.samples,contact.started,contact.last_down))
            tap_ok=false;
          if(page==WB_HOME && wb_carousel_hit(sx,sy)!=wb_carousel_hit(ex,ey))
            tap_ok=false;
          if(page==WB_AGENT && wb_agent_hit(sx,sy)!=wb_agent_hit(ex,ey))
            tap_ok=false;
          if(page==WB_VOICE && wb_voice_hit(sx,sy)!=wb_voice_hit(ex,ey))
            tap_ok=false;
          if(page==WB_AQUARIUM_FACE){
            int action=wb_fish_touch_action(true,tap_ok,
              wb_standby_touch_confirmed(contact.samples,contact.started,contact.last_down),ex-sx,ey-sy);
            swipe=action==WB_FISH_TOUCH_WAKE;
            tap_ok=action==WB_FISH_TOUCH_TAP;
          }
          if (page == WB_HOME || page==WB_PC || (page==WB_AQUARIUM_FACE&&swipe) || tap_ok) {
            int dx = abs(ex - sx) * 10 > abs(ey - sy) * 12 ? ex - sx : 0;
            if(page==WB_HOME&&menu_horizontal)dx=ex-sx;
            if(page==WB_PC && sy<30) dx=0;
            tap_t t = {sx, sy, start_page, swipe, dx + drag_base,
                       !tap_ok, sequence, app_generation, drag_base,
                       wb_standby_touch_confirmed(contact.samples,contact.started,contact.last_down)};
            if(page==WB_PC) t.dx=dx;
            xQueueSend(taps, &t, 0);
          }
        }
      }
      drag(0, false);
      was = false;
      slider=-1;
      talk = false;
      stable = up = 0;
    }
    // Never reset the first valid report just because an empty read occurred.
    // The v7 two-valid-report press rule is unchanged, even across gaps.
    vTaskDelay(pdMS_TO_TICKS(8));
  }
}
void wb_run(void (*present)(uint16_t *,bool), bool (*touch)(int *, int *),
            void (*brightness)(int)) {
  wb_init();
  read_touch = touch;
  taps = xQueueCreate(8, sizeof(tap_t));
  assert(taps);
  xTaskCreate(touch_task, "wb_touch", 4096, NULL, 4, NULL);
  uint16_t *fb =
      heap_caps_malloc(560 * 170 * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  assert(fb);
  wb_state_t *s =
      heap_caps_malloc(sizeof(*s), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  assert(s);
  wb_app_view_t *app_visible=heap_caps_calloc(1,sizeof(wb_app_view_t),MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
  assert(app_visible);
  unsigned revision = ~0u;
  int old_brightness = -1;
  int64_t last_frame = 0;
  unsigned game_press = 0;
  static wb_games_t games;
  wb_sfx_policy_t sound={0};
  bool game_visible=false;
  int selected = 0, animation_offset = 0;
  int drawn_selected = -1, drawn_offset = 0;
  int drawn_clock_second = -1;
  wb_flip_t flip={0};unsigned drawn_flip_to=~0u,drawn_flip_ms=~0u;
  int64_t preview_entered_at=0;
  bool was_dragging = false;
  wb_motion_t motion = {0};
  wb_motion_t apps_motion={0};
  int apps_offset=0,apps_target=0,drawn_apps_offset=-1;
  int apps_count=-1;
  bool apps_was_dragging=false;
  while (1) {
    wb_snapshot(s);
    if(s->page==WB_GAME&&!game_visible){games.phase=WB_G_PICK;game_press=s->joy_presses;}
    game_visible=s->page==WB_GAME;
    if(apps_count!=s->app_count) {
      if(apps_count<=0)apps_offset=wb_apps_min(s->app_count);
      apps_offset=wb_apps_frame_clamp(apps_offset,s->app_count);
      apps_target=wb_apps_clamp(apps_offset,s->app_count);
      apps_motion=(wb_motion_t){apps_offset-apps_target,esp_timer_get_time()};
      apps_count=s->app_count;
    }
    tap_t t;
    bool game_start = false;
    while (xQueueReceive(taps, &t, 0) == pdTRUE) {
      // A queued action must still belong to the page currently displayed.
      wb_snapshot(s);
      if (s->calibration_step >= 0 || wb_ota_busy())
        continue;
      if (t.page != s->page)
        continue;
      if((!t.swipe && !t.moved) || s->page==WB_AQUARIUM_FACE) {
        portENTER_CRITICAL(&drag_mux);
        bool valid=wb_contact_queued_tap_valid(t.sequence,contact_sequence,contact_down);
        portEXIT_CRITICAL(&drag_mux);
        if(!valid) continue;
      }
      if(s->page==WB_AQUARIUM||s->page==WB_AQUARIUM_FACE){
        if(s->page==WB_AQUARIUM_FACE&&t.swipe&&t.intentional_touch)
          wb_clock_wake_reason(WB_ACTIVITY_TOUCH);
        else if(!t.moved&&!t.swipe&&t.intentional_touch)
          wb_aquarium_tap(t.x,t.y,s->page==WB_AQUARIUM_FACE);
        continue;
      }
      if(s->page==WB_CLOCK_FACE) {
        if(!s->clock_preview && !t.intentional_touch)continue;
        // Preview exits via its button; idle clock returns to its source page.
        // Consume the gesture; NEVER pass its coordinates to an underlying item.
        if(!wb_clock_preview_exit_ready(s->clock_preview,esp_timer_get_time(),preview_entered_at) ||
           !wb_clock_touch_exits(s->clock_preview,t.x,t.y,t.moved || t.swipe)) continue;
        if(s->clock_preview)wb_page(WB_CLOCK);
        else wb_clock_wake_reason(WB_ACTIVITY_TOUCH);
        animation_offset=0;motion=(wb_motion_t){0};was_dragging=false;
        drag(0,false);
        continue;
      }
      if (s->page != WB_HOME && !t.moved && !t.swipe && t.y < 30 && t.x < 145) {
        if(s->page==WB_GAME&&games.phase!=WB_G_PICK){games.phase=WB_G_PICK;wb_blow_enable(false);continue;}
        wb_page(s->page==WB_WIFI?WB_SETTINGS:WB_HOME);
        continue;
      }
      if (s->page == WB_HOME) {
        int connection_hit=wb_connection_hit(t.x,t.y,t.moved||t.swipe);
        if(connection_hit) {
          wb_connection_set(connection_hit);
          continue;
        }
        int hit = wb_carousel_hit(t.x, t.y);
        int delta = t.swipe ? t.swipe : t.moved ? 0 : hit == 0 ? -1 : hit == 2 ? 1 : 0;
        int released_dx = t.dx > WB_MENU_STRIDE ? WB_MENU_STRIDE :
                          t.dx < -WB_MENU_STRIDE ? -WB_MENU_STRIDE : t.dx;
        if (delta) {
          selected = (selected + delta + WB_FUNCTION_COUNT) % WB_FUNCTION_COUNT;
          animation_offset = t.swipe ? released_dx + delta * WB_MENU_STRIDE : delta * WB_MENU_STRIDE;
        } else if (t.moved) {
          animation_offset = released_dx;
        } else if (hit == 1) {
          wb_page(wb_menu_page(selected));
          animation_offset = 0;
        }
        motion = (wb_motion_t){animation_offset, esp_timer_get_time()};
        was_dragging = false;
      } else if(s->page==WB_LED) {
        int hit=wb_led_hit(t.x,t.y);if(hit!=99)wb_led_control(hit);
      } else if(s->page==WB_CLOCK) {
        if(t.moved||t.swipe)continue;
        int hit=wb_clock_setting_hit(t.x,t.y);
        if(hit==3) {preview_entered_at=esp_timer_get_time();wb_clock_show(true);}
        else wb_clock_setting(hit);
      } else if (s->page == WB_SETTINGS && t.x >= 12 && t.x < 274 &&
                 t.y >= 136) {
        wb_touch_cal_start();
      } else if (s->page==WB_SETTINGS && t.x>=286 && t.x<548 && t.y>=136) {
        wb_page(WB_WIFI);
      } else if(s->page==WB_WIFI) {
        if(t.x>=436 && t.y>=141 && !s->wifi.active) wb_wifi_setup(true);
      } else if (s->page == WB_SETTINGS) {
        int choice=wb_settings_choice(t.x,t.y);
        if(choice>=0)wb_setting(choice);
      } else if (s->page == WB_PC) {
        if(t.app_generation!=s->app_generation) continue;
        if(t.moved || t.swipe) {
          int release=wb_apps_drag(t.app_base,t.dx,s->app_count);
          /* No card-grid snapping or forced extra step. Interior releases stay
           * exactly here; only blank overscroll outside the ends recovers. */
          apps_target=wb_apps_clamp(release,s->app_count);
          apps_motion=(wb_motion_t){release-apps_target,esp_timer_get_time()};
          apps_offset=release;apps_was_dragging=false;
        } else {
          int i=wb_apps_hit(t.x,t.y,t.app_base,s->app_count);
          if(i>=0) wb_app_activate(t.app_generation,i);
        }
      } else if (s->page == WB_AGENT) {
        int agent_hit=wb_agent_hit(t.x,t.y);
        if(agent_hit==0 || agent_hit==2)wb_agent_key_tap((unsigned)agent_hit);
      } else if (s->page == WB_VOICE) {
        int voice_hit=wb_voice_hit(t.x,t.y);
        if(voice_hit==0 || voice_hit==2)wb_agent_key_tap((unsigned)voice_hit);
      } else if (s->page == WB_GAME && !t.moved && !t.swipe) {
        int before=games.phase;
        wb_games_tap(&games,t.x,t.y,esp_timer_get_time());
        game_start=before!=WB_G_PLAY&&games.phase==WB_G_PLAY;
      }
    }
    wb_snapshot(s);
    portENTER_CRITICAL(&drag_mux);
    int drag_x = drag_offset;
    bool drag_now = dragging;
    bool touching = contact_down;
    portEXIT_CRITICAL(&drag_mux);
    int64_t now = esp_timer_get_time();
    if(!wb_ota_busy() && s->page!=WB_CLOCK_FACE && s->page!=WB_AQUARIUM_FACE && s->page!=WB_AQUARIUM && s->page!=WB_WIFI && wb_clock_due(s->clock_enabled||s->aquarium_enabled,s->clock_idle_seconds,
        s->idle_us,touching || s->recording || s->chat.continuous || s->calibration_step>=0 || s->pairing_pin>=0 || (s->page==WB_GAME&&wb_games_running(&games)))) {
      wb_clock_show(false);
      animation_offset=0;motion=(wb_motion_t){0};was_dragging=false;
      wb_snapshot(s);
    }
    if(s->page==WB_PC) {
      if(drag_now) apps_offset=wb_apps_frame_clamp(drag_x,s->app_count);
      else {
        if(apps_was_dragging) {
          apps_target=wb_apps_clamp(apps_offset,s->app_count);
          apps_motion=(wb_motion_t){apps_offset-apps_target,now};
        }
        apps_target=wb_apps_clamp(apps_target,s->app_count);
        apps_offset=wb_apps_frame_clamp(apps_target+wb_apps_motion_at(&apps_motion,now),s->app_count);
      }
      apps_was_dragging=drag_now;
    }
    if (drag_now && s->page==WB_HOME) {
      animation_offset = drag_x;
    } else {
      if (was_dragging)
        motion = (wb_motion_t){animation_offset, now};
      animation_offset = wb_motion_at(&motion, now);
    }
    was_dragging = drag_now && s->page==WB_HOME;
    portENTER_CRITICAL(&drag_mux);
    shown_offset = animation_offset;
    if(s->page==WB_PC) shown_apps_settled=shown_apps_offset==apps_target && !drag_now;
    portEXIT_CRITICAL(&drag_mux);
    s->menu_index = selected;
    s->menu_offset = animation_offset;
    if(brightness)brightness(s->config.brightness);
    else if (s->config.brightness != old_brightness) {
      old_brightness = s->config.brightness;
      ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0,
                    old_brightness * 255 / 100);
      ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
    }
    if (s->page == WB_GAME) {
      wb_blow_view_t blow=wb_blow_snapshot();int phase=games.phase;
      wb_games_update(&games,s->joy_x,s->joy_y,s->joy_presses!=game_press,
                      blow.level,blow.ready,blow.signal,now);
      if(games.selected==3&&games.phase==WB_G_PLAY) {
        bool start=game_start||phase!=WB_G_PLAY;if(start)wb_game_reset();
        wb_game_tick(s->joy_x,s->joy_y,start,now);
        if(wb_game_done())games.phase=WB_G_OVER;
      }
      s->games=&games;
      game_press = s->joy_presses;
    } else
      game_press = s->joy_presses;
    if (s->recording && s->page != WB_CHAT && !s->helper)
      wb_ptt(false, false);
    wb_led_agent_state(s->page==WB_AGENT && s->calibration_step<0 && s->pairing_pin<0,
                       s->helper,s->agent,s->recording);
    bool fish_visible=s->page==WB_AQUARIUM||s->page==WB_AQUARIUM_FACE;
    wb_aquarium_tick(fish_visible&&!wb_ota_busy()&&!s->recording&&s->calibration_step<0&&s->pairing_pin<0&&
      (wb_audio_play_idle()||wb_aquarium_splash_active()));
    wb_aquarium_snapshot(&s->aquarium);
    int context=s->page==WB_AGENT?1:s->page==WB_GAME?2:fish_visible?3:0;
    extern int wb_game_score(void);
    unsigned effect=wb_sfx_observe(&sound,context,s->helper?s->agent:0,games.phase,games.selected,
      games.selected==3?wb_game_score():games.score,games.lives,(uint32_t)(now/1000));
    bool sound_allowed=context&&!s->recording&&!s->chat.continuous&&s->chat.state!=XZ_SPEAKING&&
      s->chat.state!=XZ_LISTENING&&!wb_ota_busy()&&s->calibration_step<0&&s->pairing_pin<0&&s->volume>0&&
      !(context==2&&wb_games_microphone(&games));
    if(wb_aquarium_take_splash(context==3&&sound_allowed))effect=WB_SFX_SPLASH;
    wb_audio_sfx(effect,sound_allowed,context==1&&s->helper&&s->agent==2,(uint32_t)(now/1000));
    wb_weather_ui(!wb_ota_busy() && s->page!=WB_CHAT && !s->recording && s->calibration_step<0 && s->pairing_pin<0,s->config.language);
    wb_weather_snapshot(&s->weather);
    bool menu_changed = s->page == WB_HOME &&
                        (selected != drawn_selected || animation_offset != drawn_offset);
    bool apps_changed=s->page==WB_PC && apps_offset!=drawn_apps_offset;
    bool apps_moving=s->page==WB_PC && (drag_now || apps_offset!=apps_target);
    bool home_moving=s->page==WB_HOME&&(drag_now||animation_offset);
    bool due = now - last_frame >= (apps_moving||home_moving?25000:33333);
    bool music_visible=s->page==WB_CLOCK_FACE && s->standby_kind==1;
    bool flip_visible=s->page==WB_CLOCK_FACE && !music_visible && s->clock_theme==WB_CLOCK_C3_THEME;
    wb_flip_update(&flip,flip_visible,s->clock_preview,s->clock_valid,
      (unsigned)(s->clock_hour*3600+s->clock_minute*60+s->clock_second),(uint32_t)(now/1000));
    s->clock_flip_from=flip.from;s->clock_flip_to=flip.to;
    s->clock_flip_ms=wb_flip_elapsed(&flip,(uint32_t)(now/1000));
    bool flip_changed=flip_visible && (s->clock_flip_to!=drawn_flip_to || s->clock_flip_ms!=drawn_flip_ms);
    bool clock_tick=s->page==WB_CLOCK_FACE && s->clock_second!=drawn_clock_second;
    int64_t periodic=s->page==WB_CLOCK_FACE?1000000:s->page==WB_LED?100000:s->calibration_step>=0?150000:500000;
    if(music_visible)periodic=50000; /* cap full-frame spectrum to 20fps */
    if(wb_ota_busy())periodic=200000;
    if(fish_visible)periodic=50000; /* 20 fps, same proven synchronous full-frame path */
    if(s->page==WB_AGENT && s->calibration_step<0 && s->pairing_pin<0 &&
       wb_agent_animated(s->helper,s->agent)) periodic=125000;
    if (due && (s->revision != revision || now - last_frame >= periodic ||
        s->page == WB_GAME || menu_changed || apps_changed || clock_tick || flip_changed)) {
      int64_t render_start = esp_timer_get_time();
      s->ui_time_ms=(uint32_t)(now/1000);
      if(s->page==WB_HOME){
        portENTER_CRITICAL(&drag_mux);
        if(dragging){animation_offset=drag_offset;s->menu_offset=animation_offset;}
        shown_offset=s->menu_offset;
        portEXIT_CRITICAL(&drag_mux);
      }
      if(s->page==WB_PC) {
        /* Sample again immediately before composing, not before other UI work. */
        portENTER_CRITICAL(&drag_mux);
        if(dragging)apps_offset=wb_apps_frame_clamp(drag_offset,s->app_count);
        portEXIT_CRITICAL(&drag_mux);
        wb_apps_snapshot(s,apps_offset,app_visible);
      }
      bool native=wb_render_pc_native(fb,s);
      if(!native)wb_render(fb, s);
      int64_t present_start = esp_timer_get_time();
      present(fb,native);
      wb_perf_frame(present_start - render_start,
                    esp_timer_get_time() - present_start,s->page,s->app_offset,drag_now);
      revision = s->revision;
      last_frame = now;
      drawn_selected = selected;
      drawn_offset = animation_offset;
      drawn_clock_second=s->page==WB_CLOCK_FACE?s->clock_second:-1;
      drawn_flip_to=s->clock_flip_to;drawn_flip_ms=s->clock_flip_ms;
      if(s->page==WB_PC) {
        drawn_apps_offset=s->app_offset;
        portENTER_CRITICAL(&drag_mux);
        shown_apps_offset=s->app_offset;shown_apps_count=s->app_count;
        shown_apps_generation=s->app_generation;
        shown_apps_settled=apps_offset==apps_target && !drag_now;
        portEXIT_CRITICAL(&drag_mux);
      }
    }
    wb_snapshot(s);
    wb_music_enable(!wb_ota_busy()&&s->page==WB_CLOCK_FACE&&s->standby_kind==1&&!s->recording&&
                    s->calibration_step<0&&s->pairing_pin<0&&wb_audio_play_idle());
    wb_blow_enable(!wb_ota_busy()&&s->page==WB_GAME&&wb_games_microphone(&games)&&
                   !s->recording&&s->calibration_step<0&&s->pairing_pin<0&&wb_audio_play_idle());
    wb_levels_flush();
    wb_ota_ui_ready();
    vTaskDelay(pdMS_TO_TICKS(drag_now || animation_offset ||
        (s->page==WB_PC && apps_offset!=apps_target) ? 2 : 8));
  }
}
