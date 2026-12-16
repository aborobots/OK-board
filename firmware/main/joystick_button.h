#ifndef JOYSTICK_BUTTON_H
#define JOYSTICK_BUTTON_H

#include <stdbool.h>
#include <stdint.h>

#define JOYSTICK_BUTTON_POLL_US 5000
#define JOYSTICK_BUTTON_PRESS_US 10000
#define JOYSTICK_BUTTON_RELEASE_US 15000

/* Pure state machine: caller owns synchronization and the GPIO/time source. */
typedef struct {
    bool candidate_down;
    bool down;
    int64_t changed_at;
    int64_t last_press_at;
    unsigned presses;
} joystick_button_state_t;

static inline void joystick_button_reset(joystick_button_state_t *state,
                                         bool raw_down, int64_t now)
{
    *state = (joystick_button_state_t){.candidate_down=raw_down, .changed_at=now};
}

static inline void joystick_button_update(joystick_button_state_t *state,
                                          bool raw_down, int64_t now)
{
    if (raw_down != state->candidate_down) {
        state->candidate_down = raw_down;
        state->changed_at = now;
    }
    const int64_t debounce = raw_down ? JOYSTICK_BUTTON_PRESS_US
                                     : JOYSTICK_BUTTON_RELEASE_US;
    if (state->down != raw_down && now - state->changed_at >= debounce) {
        state->down = raw_down;
        if (raw_down) {
            state->presses++;
            state->last_press_at = now;
        }
    }
}

#endif
