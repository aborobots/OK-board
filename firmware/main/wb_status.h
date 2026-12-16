#pragma once
#include <stdbool.h>

enum { WB_LINK_NONE, WB_LINK_USB, WB_LINK_BLE };
enum { WB_CHARGE_UNKNOWN, WB_CHARGE_IDLE, WB_CHARGE_ACTIVE, WB_CHARGE_FULL };
/* Matches HID routing: AUTO prefers enumerated USB; forced modes do not
 * claim a different link merely because a cable/radio is present. */
static inline int wb_active_link(int mode,bool usb,bool ble) {
  if(mode!=2 && usb)return WB_LINK_USB;
  if(mode!=1 && ble)return WB_LINK_BLE;
  return WB_LINK_NONE;
}
/* Original board: ETA6093 LED pin only drives LED161/162, not an MCU pin.
 * Revised board wires CHAR to GPIO39. The owner confirmed charging blinks,
 * full is steady; qualified blink input now overrides bars with a bolt.
 * GPIO11 samples VBAT/2. It cannot confirm charging, DONE, or battery presence.
 * USB enumeration is a DATA connection, not proof of charging. Under that
 * known external-power condition show a neutral outline, not false SOC.
 * Charge detection works independently of USB enumeration. FULL is accepted
 * only after sustained HIGH from CHAR AND a valid near-full VBAT sample.
 * The 4150mV guard is a board-level plausibility check, not a fuel gauge. */
static inline unsigned wb_charge_confirmed_state(unsigned signal,int mv,bool valid) {
  if(signal>WB_CHARGE_FULL)return WB_CHARGE_UNKNOWN;
  if(signal==WB_CHARGE_FULL && (!valid || mv<4150 || mv>4400))return WB_CHARGE_UNKNOWN;
  return signal;
}
static inline int wb_battery_bars(int percent,bool valid,bool usb) {
  if(!valid || usb || percent<0 || percent>100)return -1;
  if(!percent)return 0;
  /* Four bars represent the high range, not exactly 100%. VBAT relaxes under
   * load after unplugging; a 99% estimate must not immediately lose a bar. */
  if(percent>=90)return 4;
  if(percent>=75)return 3;
  if(percent>=50)return 2;
  return 1;
}
static inline int wb_battery_style(int percent,bool valid,bool usb) {
  int bars=wb_battery_bars(percent,valid,usb);
  return bars<0?-1:bars+(percent<=15?8:0);
}
static inline int wb_battery_charge_bars(int percent,bool valid,bool usb,unsigned charge) {
  return charge==WB_CHARGE_FULL?4:wb_battery_bars(percent,valid,usb);
}
static inline int wb_battery_display(int percent,bool valid,bool usb,unsigned charge) {
  if(charge==WB_CHARGE_FULL)return 100;
  return wb_battery_bars(percent,valid,usb)<0?-1:percent;
}
static inline int wb_battery_charge_style(int percent,bool valid,bool usb,unsigned charge) {
  if(charge==WB_CHARGE_ACTIVE)return 32;
  return charge==WB_CHARGE_FULL?33:wb_battery_style(percent,valid,usb);
}
#define WB_STATUS_LEFT 508
#define WB_STATUS_RIGHT 552
#define WB_BATTERY_X 528
#define WB_BATTERY_Y 10
#define WB_BATTERY_W 22
#define WB_BATTERY_H 10
