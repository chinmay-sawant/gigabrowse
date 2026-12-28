#ifndef PACK_H
#define PACK_H
#include "gfx.h"

typedef struct Pack {
    Buf* out;
    Str in;
    Arena* mem;
    bool bad;
} Pack;

void pack_raw(Pack* p, void* at, size_t n);
u32 pack_u32(Pack* p, u32 v, u32 most);
f32 pack_f32(Pack* p, f32 v);
void pack_rect(Pack* p, Rect* r);
void pack_bytes(Pack* p, Str* s);
void pack_text(Pack* p, Str* s);
void pack_z(Pack* p, const char** s);

#define PACK_NUM(p, field, most) field = (typeof(field))pack_u32(p, (u32)(field), most)
#define PACK_FLAG(p, field) field = pack_u32(p, field, 1) != 0
#endif
