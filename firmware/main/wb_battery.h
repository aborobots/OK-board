#pragma once
#include <stdbool.h>
/* -1 means do not publish a new BAS value, not an empty battery. */
static inline int wb_battery_ble_level(int percent,bool valid,bool usb) {
    return valid&&!usb&&percent>=0&&percent<=100?percent:-1;
}
/* Approximate unloaded 1S Li-ion state of charge; not a fuel gauge. */
static inline int wb_battery_percent(int mv)
{
    const int voltage[]={3300,3500,3650,3750,3850,4000,4150,4200};
    const int percent[]={0,5,15,35,55,80,95,100};
    if(mv<=voltage[0])return 0;
    for(int i=1;i<8;i++)if(mv<voltage[i])
        return percent[i-1]+(mv-voltage[i-1])*(percent[i]-percent[i-1])/(voltage[i]-voltage[i-1]);
    return 100;
}
