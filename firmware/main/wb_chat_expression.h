#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
enum { WB_EMO_NEUTRAL,WB_EMO_HAPPY,WB_EMO_LAUGH,WB_EMO_SAD,WB_EMO_CRY,
       WB_EMO_ANGRY,WB_EMO_SURPRISE,WB_EMO_LOVE,WB_EMO_WINK,WB_EMO_THINK,
       WB_EMO_SLEEP,WB_EMO_SILLY,WB_EMO_COUNT };
static inline unsigned wb_chat_emotion(const char *name) {
  static const struct {const char *name;unsigned value;} map[]={
    {"neutral",WB_EMO_NEUTRAL},{"happy",WB_EMO_HAPPY},{"laughing",WB_EMO_LAUGH},
    {"funny",WB_EMO_LAUGH},{"sad",WB_EMO_SAD},{"crying",WB_EMO_CRY},
    {"angry",WB_EMO_ANGRY},{"surprised",WB_EMO_SURPRISE},{"shocked",WB_EMO_SURPRISE},
    {"loving",WB_EMO_LOVE},{"kissy",WB_EMO_LOVE},{"winking",WB_EMO_WINK},
    {"cool",WB_EMO_WINK},{"thinking",WB_EMO_THINK},{"confused",WB_EMO_THINK},
    {"embarrassed",WB_EMO_SAD},{"sleepy",WB_EMO_SLEEP},{"relaxed",WB_EMO_SLEEP},
    {"silly",WB_EMO_SILLY},{"delicious",WB_EMO_HAPPY},{"confident",WB_EMO_HAPPY}};
  if(name)for(unsigned i=0;i<sizeof(map)/sizeof(map[0]);i++)if(!strcmp(name,map[i].name))return map[i].value;
  return WB_EMO_NEUTRAL;
}
/* One action on a debounced press, not repeated while held or when entering
 * the page with a key already held. No HID or PTT event is generated here. */
static inline int wb_chat_physical_action(bool chat,bool same_page,bool blocked,bool calibration,unsigned pressed) {
  if(!chat||!same_page||blocked||calibration)return -1;
  if(pressed&1u)return 0; /* Stop has priority if several keys change together. */
  if(pressed&4u)return 2;
  if(pressed&2u)return 1;
  return -1;
}
