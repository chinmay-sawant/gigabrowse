#ifndef POPULAR_H
#define POPULAR_H
#include "base.h"

enum { POPULAR_GROUPS = 1 << 12 };

extern const u32 popular_first[POPULAR_GROUPS + 1];
extern const u32 popular_rest[];

/**
 * Return the hash of a host, whose first 44 bits count.
 * @param host (Str) lower case ASCII
 * @return (u64)
 */
static inline u64 popular_hash(Str host) {
    u64 h = 14695981039346656037ull;
    for (size_t k = 0; k < host.n; k++)
        h = (h ^ (u8)host.p[k]) * 1099511628211ull;
    h = (h ^ h >> 32) * 0xd6e8feb86659fd93ull;
    return h ^ h >> 32;
}

/**
 * Tell whether many sites link to a host.
 * @param host (Str) lower case ASCII
 * @return (bool)
 */
static inline bool popular(Str host) {
    u64 h    = popular_hash(host);
    u32 want = (u32)(h >> 20), lo = popular_first[h >> 52], hi = popular_first[(h >> 52) + 1];
    while (lo < hi) {
        u32 mid = lo + (hi - lo) / 2;
        if (popular_rest[mid] < want)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo < popular_first[(h >> 52) + 1] && popular_rest[lo] == want;
}
#endif
