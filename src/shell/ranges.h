#ifndef RANGES_H
#define RANGES_H
#include "shell.h"

enum { MAP_SPANS = 32, MAP_TAG = 208, MAP_SLOT = 4096 };

typedef struct MapSpan {
    i64 from, at;
} MapSpan;

typedef struct PartsMap {
    char magic[8];
    u64 sum;
    i64 total;
    u32 turn, n;
    char tag[MAP_TAG];
    MapSpan spans[MAP_SPANS];
} PartsMap;

void map_begin(PartsMap* m, i64 total, const char* tag);
bool map_write(int fd, PartsMap* m);
bool map_read(int fd, i64 total, const char* tag, PartsMap* out);
i64 map_got(const PartsMap* m);

typedef struct MapSync MapSync;
MapSync* map_sync(const char* part);
bool map_synced(MapSync* s, bool* ok);
void map_sync_leave(MapSync* s);
#endif
