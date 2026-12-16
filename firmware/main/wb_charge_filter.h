#pragma once
#include <stdint.h>
#include "wb_status.h"

/* Board owner confirmed: LED blinks while charging, steady when full.
 * Detect blinking without assuming HIGH or LOW is the active LED level.
 * These are input-filter limits, not an ETA6093 timing specification. */
#define WB_CHARGE_SAMPLE_US 20000
#define WB_CHARGE_DEBOUNCE_US 40000
#define WB_CHARGE_MIN_PHASE_US 80000
#define WB_CHARGE_MAX_PHASE_US 3000000
#define WB_CHARGE_STEADY_US 3500000
/* Still longer than the longest accepted blink phase + debounce. Do not
 * mistake a charging HIGH half-cycle for full; remove the extra 4.5s hold. */
#define WB_CHARGE_FULL_HOLD_US 3500000
#define WB_CHARGE_MAX_GAP_US 250000
#define WB_CHARGE_INTERVALS 4
typedef struct {
    bool started,stable_valid,has_edge;
    int raw,stable;
    unsigned state,intervals,edges;
    int64_t sampled_at,candidate_at,stable_since,last_edge,high_us,low_us;
} wb_charge_filter_t;

static inline unsigned wb_charge_sample(wb_charge_filter_t *f,int level,int64_t now) {
    if(level<0||level>1||now<0) {
        *f=(wb_charge_filter_t){.raw=-1,.stable=-1};
        return WB_CHARGE_UNKNOWN;
    }
    if(!f->started||now<f->sampled_at||now-f->sampled_at>WB_CHARGE_MAX_GAP_US) {
        *f=(wb_charge_filter_t){.started=true,.raw=level,.stable=-1,
            .sampled_at=now,.candidate_at=now};
        return WB_CHARGE_UNKNOWN;
    }
    f->sampled_at=now;
    if(level!=f->raw){f->raw=level;f->candidate_at=now;}
    if(now-f->candidate_at>=WB_CHARGE_DEBOUNCE_US) {
        if(!f->stable_valid) {
            f->stable=level;f->stable_valid=true;f->stable_since=now;
        } else if(f->stable!=level) {
            int64_t duration=now-f->stable_since;
            if(f->stable)f->high_us=duration;else f->low_us=duration;
            f->stable=level;f->stable_since=now;f->edges++;
            if(f->has_edge&&duration>=WB_CHARGE_MIN_PHASE_US&&duration<=WB_CHARGE_MAX_PHASE_US) {
                if(f->intervals<WB_CHARGE_INTERVALS)f->intervals++;
            } else {f->intervals=0;f->state=WB_CHARGE_UNKNOWN;}
            f->has_edge=true;f->last_edge=now;
            if(f->intervals>=WB_CHARGE_INTERVALS)f->state=WB_CHARGE_ACTIVE;
        }
    }
    if(f->stable_valid&&now-f->stable_since>=WB_CHARGE_STEADY_US) {
        /* This revised board was observed HIGH with the full LED steady.
         * A candidate still needs VBAT validation in core, even at boot. */
        f->state=f->stable==1&&now-f->stable_since>=WB_CHARGE_FULL_HOLD_US?
            WB_CHARGE_FULL:WB_CHARGE_IDLE;
        f->intervals=0;f->has_edge=false;
    }
    return f->state;
}
