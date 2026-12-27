#ifndef WEBP_H
#define WEBP_H
#include "imgutil.h"
Surface* vp8_decode(const u8* p, size_t n);
bool vp8_size(const u8* p, size_t n, int* w, int* h);
typedef struct Vp8 Vp8;
Vp8* vp8_new(void);
void vp8_free(Vp8* d);
bool vp8_next(Vp8* d, const u8* p, size_t n, Surface** out);
u32* vp8l_stream(const u8* p, size_t n, int w, int h, int* rows);
Surface* vp8l_decode(const u8* p, size_t n);
bool vp8l_size(const u8* p, size_t n, int* w, int* h);
#endif
