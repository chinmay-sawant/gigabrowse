#ifndef AVIF_H
#define AVIF_H
#include "av1.h"

typedef struct AvifColor {
    u8 primaries, transfer, matrix;
    bool full_range;
    const u8* icc;
    size_t icc_n;
} AvifColor;

typedef struct AvifAlpha {
    const Av1Frame* f;
    bool full_range, premultiplied;
} AvifAlpha;

typedef struct AvifPainter AvifPainter;
AvifPainter* avif_painter_new(const AvifColor* c, int depth);
void avif_painter_free(AvifPainter* p);
Surface* avif_paint(const AvifPainter* p, const Av1Frame* f, const AvifAlpha* alpha, int w, int h);
#endif
