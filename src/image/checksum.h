#ifndef IMAGE_CHECKSUM_H
#define IMAGE_CHECKSUM_H
#include "base.h"
u32 crc32_ieee(u32 crc, const void* p, size_t n);
u32 adler32_of(const void* p, size_t n);
u32 adler32_more(u32 sum, const void* p, size_t n);
u64 xxh64_of(const void* p, size_t n);
#endif
