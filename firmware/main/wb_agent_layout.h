#pragma once
enum {
    WB_AGENT_BUTTON_X=28, WB_AGENT_BUTTON_Y=126,
    WB_AGENT_BUTTON_W=152, WB_AGENT_BUTTON_H=36, WB_AGENT_BUTTON_STRIDE=176
};
static inline int wb_agent_button_x(int index) {
    return WB_AGENT_BUTTON_X+index*WB_AGENT_BUTTON_STRIDE;
}
