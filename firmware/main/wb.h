#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "wb_apps.h"
#include "wb_wifi.h"
#include "wb_led_fx.h"
#include "wb_chat.h"
#include "wb_weather_types.h"
#include "wb_music.h"
#include "wb_ota.h"
#include "wb_games_logic.h"
#include "wb_aquarium.h"
#ifdef ESP_PLATFORM
#include "esp_err.h"
#else
typedef int esp_err_t;
#endif

enum { WB_HOME=-1, WB_PC, WB_VOICE, WB_CHAT, WB_GAME, WB_AGENT, WB_SETTINGS,
       WB_CLOCK, WB_LED, WB_FUNCTION_COUNT, WB_CLOCK_FACE=WB_FUNCTION_COUNT, WB_WIFI, WB_AQUARIUM_FACE };
#define WB_AQUARIUM WB_CHAT /* Keep all existing wire page IDs stable. */
#define WB_MENU_STRIDE 320
/* Menu positions are not protocol page IDs. Keep wire/NVS page IDs stable. */
static inline int wb_menu_page(int position){
  const int order[]={WB_VOICE,WB_AGENT,WB_PC,WB_CHAT,WB_CLOCK,WB_LED,WB_GAME,WB_SETTINGS};
  return order[(position%WB_FUNCTION_COUNT+WB_FUNCTION_COUNT)%WB_FUNCTION_COUNT];
}
enum { WB_EN, WB_ZH_CN, WB_ZH_TW, WB_LANG_COUNT };
enum { WB_IDLE, WB_RECORDING, WB_PROCESSING, WB_READY, WB_ERROR, WB_UNCONFIGURED };
typedef struct { uint8_t modifier, key; } wb_keymap_t;
typedef struct {
    uint8_t version, language, icon_size, brightness, connection;
    wb_keymap_t keys[3];
} wb_settings_t;
typedef struct {
    wb_settings_t config;
    wb_wifi_state_t wifi;
    wb_led_view_t led;
    wb_chat_view_t chat;
    wb_weather_view_t weather;
    wb_ota_view_t ota;
    int volume;
    bool levels_save_error;
    int page, battery_mv, battery_percent, joy_x, joy_y, pairing_pin;
    int menu_index, menu_offset, calibration_step, calibration_error;
    bool clock_enabled, clock_valid, clock_save_error, clock_preview;
    bool aquarium_enabled;
    wb_fish_t aquarium;
    unsigned clock_idle_seconds, clock_theme;
    unsigned standby_kind, music_style; /* 0=existing clock, 1=local music spectrum */
    wb_music_view_t music;
    int clock_year, clock_month, clock_day, clock_weekday, clock_hour, clock_minute, clock_second;
    unsigned clock_flip_from, clock_flip_to, clock_flip_ms; /* UI only; no NVS schema change. */
    int64_t idle_us;
    bool usb, ble, helper, recording, battery_valid;
    unsigned charge_state; /* Runtime only; UNKNOWN until input pattern is qualified. */
    uint8_t service, agent, agent_source;
    uint32_t ui_time_ms; /* UI-only animation timestamp, not persisted/transmitted. */
    unsigned buttons, joy_presses, revision;
    char message[96];
    const wb_app_t *apps; /* UI-owned visible copy, never a live cache pointer. */
    int app_count, app_first, app_visible, app_offset;
    unsigned app_generation;
    const wb_games_t *games; /* UI-owned view, never persisted. */
} wb_state_t;

void wb_init(void);
void wb_snapshot(wb_state_t *out);
void wb_apps_snapshot(wb_state_t *out,int offset,wb_app_view_t *visible);
void wb_app_activate(unsigned generation,int index);
void wb_controls(int *page,wb_settings_t *settings);
void wb_input_controls(int *page,wb_settings_t *settings);
void wb_set_battery(int mv,int percent,bool valid);
void wb_set_charge_state(unsigned charge);
void wb_perf_frame(int render_us,int present_us,int page,int app_offset,bool dragging);
void wb_page(int page);
void wb_setting(int field);
void wb_connection_set(int mode);
void wb_transport_mode(int mode);
void wb_level_set(int kind,int value,bool released);
void wb_levels_flush(void);
int wb_volume(void);
void wb_clock_setting(int field);
void wb_clock_show(bool preview);
bool wb_clock_wake(void);
bool wb_clock_wake_reason(unsigned reason);
void wb_user_activity(void);
enum {WB_ACTIVITY_OTHER,WB_ACTIVITY_TOUCH,WB_ACTIVITY_KEY,WB_ACTIVITY_JOY};
void wb_user_activity_from(unsigned source);
void wb_command(const char *json);
void wb_event(const char *type, int value);
void wb_ptt(bool down, bool chat);
void wb_game_direction(int *x, int *y, bool *pressed);
void wb_input_start(void);
void wb_agent_key_tap(unsigned index);
void wb_battery_poll(void);
void wb_power_start(void);
void wb_power_poll_fallback(int64_t now);
void wb_set_joystick(int x,int y,unsigned buttons,unsigned count);
void wb_transport_flags(bool usb,bool ble);
bool wb_transport_usb(void);
bool wb_transport_data_connected(void);
int wb_transport_data_link(void);
void wb_transport_receive(const char *json,int source,uint32_t epoch);
bool wb_transport_ble(void);
esp_err_t wb_transport_init(void);
bool wb_transport_send(const char *json);
uint32_t wb_transport_generation(void);
uint32_t wb_transport_voice_generation(void);
bool wb_transport_send_generation(const char *json,uint32_t generation);
bool wb_transport_voice_supported(void);
void wb_transport_battery(int percent,bool valid);
void wb_pairing_pin(int pin);
void wb_transport_audio_abort(void);
void wb_transport_key(uint8_t modifier,uint8_t key,bool down);
void wb_transport_release(void);
void wb_transport_report(uint8_t modifier,const uint8_t keys[6],int connection);
void wb_transport_mouse(int8_t dx,int8_t dy,int8_t wheel,uint8_t buttons,int connection);
void wb_audio_init(void);
void wb_audio_record(bool start,bool chat);
void wb_audio_receive(const char *base64);
void wb_audio_failed(void);
void wb_chat_record_state(bool recording);
bool wb_audio_play_pcm(const int16_t *pcm,size_t count);
void wb_audio_flush(void);
bool wb_audio_play_idle(void);
extern const int wb_cal_targets[5][2];
void wb_touch_cal_init(void);
void wb_touch_cal_start(void);
void wb_touch_cal_cancel(void);
bool wb_touch_cal_active(void);
void wb_touch_cal_snapshot(wb_state_t*s);
bool wb_touch_process(bool down,int rx,int ry,int*x,int*y);
void wb_run(void (*present)(uint16_t *,bool),bool (*touch)(int *,int *),void (*brightness)(int));

/* UI renderer is deliberately independent of LCD driver and transport. */
void wb_render(uint16_t *fb,const wb_state_t *s);
bool wb_render_pc_native(uint16_t *fb,const wb_state_t *s);
int wb_home_hit(int x,int y);
const char *wb_tr(unsigned language,unsigned key);
enum { T_PC,T_VOICE,T_CHAT,T_GAME,T_AGENT,T_SETTINGS,T_BACK,T_OFFLINE,T_ONLINE,
       T_HOLD,T_RECORDING,T_PROCESSING,T_READY,T_NEED_CONFIG,T_ERROR,T_CANCEL,
       T_CONFIRM,T_LANGUAGE,T_SIZE,T_BRIGHTNESS,T_CONNECTION,T_KEYS,T_HELPER,
       T_WAIT,T_WORKING,T_DONE,T_START,T_SCORE,T_GAMEOVER,T_RETRY,T_PREV,T_NEXT,
       T_BATTERY,T_SMALL,T_LARGE,T_AUTO,T_USB,T_BLE,T_PRESS,T_HOME,T_CALIBRATE,
       T_CAL_TAP,T_CAL_RETRY,T_CAL_SAVED,T_SWIPE,T_TAP_OPEN,T_SWIPE_SHORT,T_PREV_ITEM,T_NEXT_ITEM,
       T_CLOCK,T_CLOCK_ENABLE,T_IDLE_DELAY,T_ON,T_OFF,T_SECONDS,T_CLOCK_INFO,
       T_CLOCK_WAIT,T_CLOCK_SYNCED,T_CLOCK_EXIT,T_SAVE_FAILED,T_CLOCK_THEME,T_PREVIEW,
       T_NIXIE,T_FLIP_CARD,T_PINK_DREAM,T_BLUE_SPACE,T_BLACK_GOLD,T_CLOCK_HINT,T_EXIT_PREVIEW,T_WIFI,T_WIFI_STEP1,T_WIFI_STEP2,T_WIFI_STEP3,T_WIFI_STEP4,
       T_WIFI_STARTING,T_WIFI_ACTIVE,T_WIFI_JOINING,T_WIFI_OK,T_WIFI_FAIL,T_WIFI_EXPIRED,T_WIFI_RESTART,
       T_VOLUME,T_SUN,T_MON,T_TUE,T_WED,T_THU,T_FRI,T_SAT,
       T_LED,T_LIGHT_ENABLE,T_HEART,T_CAT,T_SPACE,T_RAINBOW,T_METEOR,T_CUSTOM_FX,
       T_FX_SAVED,T_FX_MANUAL,T_FX_STORAGE,T_FX_HINT,T_C3_FLIP,T_RAINBOW_RHYTHM,T_GREEN_GOLD_RHYTHM,T_COUNT };
