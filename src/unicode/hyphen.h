#ifndef HYPHEN_H
#define HYPHEN_H
#include "unicode.h"

typedef struct HyphenSource {
    const char* tag;
    u8 before, after;
    const char* patterns;
} HyphenSource;

extern const HyphenSource hyphen_sources[];
extern const int nhyphen_sources;
#endif
