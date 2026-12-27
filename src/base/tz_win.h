#ifndef BASE_TZ_WIN_H
#define BASE_TZ_WIN_H
#include "base.h"

typedef struct TzZone {
    const char* name;
    u32 at, size;
} TzZone;

typedef struct TzWindows {
    const char *windows, *iana;
} TzWindows;

extern const u64 tz_data[];
extern const TzZone tz_zones[];
extern const TzWindows tz_windows[];
#endif
