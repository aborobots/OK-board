#pragma once
#include <stdbool.h>
/* A pending encryption/pairing link is a connection too. Never disrupt it. */
static inline bool wb_ble_adv_needed(bool synced,bool advertising,bool connected) {
    return synced && !advertising && !connected;
}
