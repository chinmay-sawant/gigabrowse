#ifndef MEDIA_MP4_H
#define MEDIA_MP4_H
#include "demux.h"

#define BOX(a, b, c, d) ((u32)(a) << 24 | (u32)(b) << 16 | (u32)(c) << 8 | (u32)(d))

typedef struct Mp4Box {
    u32 type;
    Str b;
} Mp4Box;

bool mp4_box(Str* c, Mp4Box* out);
bool mp4_find(Str s, u32 type, Str* out);
MediaFormat* mp4_format(Str stsd, bool video);
#endif
