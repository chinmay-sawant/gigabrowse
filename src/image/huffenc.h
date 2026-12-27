#ifndef IMAGE_HUFFENC_H
#define IMAGE_HUFFENC_H
#include "base.h"
void huff_lengths(const u32* freq, int n, int maxlen, u8* lens);
void huff_codes(const u8* lens, int n, u16* codes, bool lsb_first);
#endif
