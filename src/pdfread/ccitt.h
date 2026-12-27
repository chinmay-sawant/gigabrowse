#ifndef PDF_CCITT_H
#define PDF_CCITT_H
#include "base.h"

typedef struct Fax {
    const u8* p;
    u64 at, nbits;
    int cols;
    int *ref, *cur;
    int n;
    bool two_d;
} Fax;

void fax_init(Fax* f, Str in, int cols);
void fax_free(Fax* f);
bool fax_row_g4(Fax* f);
void fax_bits(const Fax* f, u8* row);
#endif
