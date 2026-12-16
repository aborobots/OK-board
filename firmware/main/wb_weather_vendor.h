#pragma once
/* Optional vendor-only build input. Never include private/ in source releases.
 * API credentials are extractable from the resulting .bin: use quota limits. */
#if __has_include("../private/weather_credentials.h")
#include "../private/weather_credentials.h"
#else
#define WB_WEATHER_HOST ""
#define WB_WEATHER_KEY ""
#endif
