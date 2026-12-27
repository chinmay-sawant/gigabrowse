#ifndef BROTLI_TABLES_H
#define BROTLI_TABLES_H
#include "base.h"

typedef struct BrotliTransform {
    char prefix[8], suffix[12];
    u8 npre, nsuf, op;
} BrotliTransform;

extern const u8 brotli_lut0[256], brotli_lut1[256], brotli_lut2[256];
extern const BrotliTransform brotli_transforms[121];
extern const u8 brotli_dict[122784];
#endif
