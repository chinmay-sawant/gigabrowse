#ifndef MEDIA_MUX_H
#define MEDIA_MUX_H
#include "livemedia.h"

typedef struct Sample {
    f64 at;
    f64 dur;
    bool key;
    char* data;
    size_t n;
} Sample;

typedef VEC(Sample) Samples;

typedef struct Muxer {
    RecordType type;
    MediaFormat* fmt[MEDIA_KINDS];
    u32 fragments;
} Muxer;

void mux_header(const Muxer* m, Buf* out);
void mux_samples(Muxer* m, const Samples s[MEDIA_KINDS], Buf* out);
#endif
