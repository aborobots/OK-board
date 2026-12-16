#pragma once
#include <string.h>
static inline unsigned wb_agent_source(const char *source) {
  if(!source||!*source||!strcmp(source,"codex"))return 0;
  return !strcmp(source,"workbuddy")?1:2;
}
static inline const char *wb_agent_source_label(unsigned source) {
  return source==0?"CODEX":source==1?"WORKBUDDY":"AGENT";
}
