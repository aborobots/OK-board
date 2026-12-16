#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Agent protocol is unchanged: 0=no current session, 1=idle, 2=working,
 * 3=needs confirmation, 4=turn finished. A live PC link is independent. */
enum {
    WB_AGENT_NO_PC, WB_AGENT_NO_EVENT, WB_AGENT_IDLE,
    WB_AGENT_WORKING, WB_AGENT_APPROVAL, WB_AGENT_DONE, WB_AGENT_VIEW_COUNT
};
static inline unsigned wb_agent_view(bool helper, unsigned state) {
    if (!helper) return WB_AGENT_NO_PC;
    if (!state || state > 4) return WB_AGENT_NO_EVENT;
    return state + 1;
}
static inline uint16_t wb_agent_color(unsigned view) {
    static const uint16_t colors[] = {0x8c71, 0x8c71, 0x647f, 0x2e9c, 0xfd46, 0x6eaf};
    return colors[view < WB_AGENT_VIEW_COUNT ? view : WB_AGENT_NO_EVENT];
}
static inline unsigned wb_agent_lamp(unsigned view) {
    return view > WB_AGENT_NO_EVENT && view < WB_AGENT_VIEW_COUNT ? view - 1 : 0;
}
static inline bool wb_agent_animated(bool helper, unsigned state) {
    return helper && (state == 2 || state == 3);
}
/* Small status highlights only, 8 Hz maximum periodic redraw. No frame-sized
 * animation buffers, extra tasks, fabricated percentages or WS2812 writes. */
static inline unsigned wb_agent_phase(uint32_t ms) { return (ms / 125u) % 16u; }
