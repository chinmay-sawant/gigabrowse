#include "checksum.h"
#include <pthread.h>
#if defined(__ARM_FEATURE_CRC32)
#include <arm_acle.h>
#endif

static u32 crc_tab[8][256];
static pthread_once_t crc_once = PTHREAD_ONCE_INIT;

/**
 * Build the eight tables for eight bytes at a time; run through pthread_once.
 * @return (void)
 */
static void crc_init(void) {
    for (u32 i = 0; i < 256; i++) {
        u32 c = i;
        for (int k = 0; k < 8; k++)
            c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        crc_tab[0][i] = c;
    }
    for (int t = 1; t < 8; t++)
        for (int i = 0; i < 256; i++)
            crc_tab[t][i] = crc_tab[0][crc_tab[t - 1][i] & 255] ^ (crc_tab[t - 1][i] >> 8);
}

/**
 * Continue the CRC-32 of PNG and gzip over n bytes; start with crc 0.
 * @param crc (u32)
 * @param data (const void*)
 * @param n (size_t)
 * @return (u32)
 */
u32 crc32_ieee(u32 crc, const void* data, size_t n) {
    pthread_once(&crc_once, crc_init);
    const u8* p = data;
    crc         = ~crc;
#if defined(__ARM_FEATURE_CRC32)
    for (u64 v; n >= 8; n -= 8, p += 8) {
        memcpy(&v, p, 8);
        crc = __crc32d(crc, v);
    }
#endif
    for (; n >= 8; n -= 8, p += 8) {
        u64 v;
        memcpy(&v, p, 8);
        v ^= crc;
        crc = crc_tab[7][v & 255] ^ crc_tab[6][v >> 8 & 255] ^ crc_tab[5][v >> 16 & 255] ^
              crc_tab[4][v >> 24 & 255] ^ crc_tab[3][v >> 32 & 255] ^ crc_tab[2][v >> 40 & 255] ^
              crc_tab[1][v >> 48 & 255] ^ crc_tab[0][v >> 56];
    }
    while (n--)
        crc = crc_tab[0][(crc ^ *p++) & 255] ^ (crc >> 8);
    return ~crc;
}

/**
 * Go on with an Adler-32 checksum; it starts with 1.
 * @param sum (u32) of what came before
 * @param data (const void*)
 * @param n (size_t)
 * @return (u32)
 */
u32 adler32_more(u32 sum, const void* data, size_t n) {
    const u8* p = data;
    u32 a = sum & 0xFFFF, b = sum >> 16;
    while (n) {
        size_t k = MIN(n, 5552);
        n -= k;
        while (k--) {
            a += *p++;
            b += a;
        }
        a %= 65521;
        b %= 65521;
    }
    return b << 16 | a;
}

/**
 * Return the Adler-32 checksum of n bytes.
 * @param data (const void*)
 * @param n (size_t)
 * @return (u32)
 */
u32 adler32_of(const void* data, size_t n) { return adler32_more(1, data, n); }

#define P1 0x9E3779B185EBCA87ull
#define P2 0xC2B2AE3D27D4EB4Full
#define P3 0x165667B19E3779F9ull
#define P4 0x85EBCA77C2B2AE63ull
#define P5 0x27D4EB2F165667C5ull

/**
 * Rotate left by r bits, 1..63.
 * @param x (u64)
 * @param r (int)
 * @return (u64)
 */
static u64 rotl(u64 x, int r) { return x << r | x >> (64 - r); }

/**
 * Read an unaligned 64-bit word in host order.
 * @param p (const u8*)
 * @return (u64)
 */
static u64 rd64(const u8* p) {
    u64 v;
    memcpy(&v, p, 8);
    return v;
}

/**
 * Mix one 64-bit lane into an XXH64 accumulator.
 * @param acc (u64)
 * @param v (u64)
 * @return (u64)
 */
static u64 xx_round(u64 acc, u64 v) { return rotl(acc + v * P2, 31) * P1; }

/**
 * Return the XXH64 hash of n bytes with seed 0.
 * @param data (const void*)
 * @param n (size_t)
 * @return (u64)
 */
u64 xxh64_of(const void* data, size_t n) {
    const u8* p  = data;
    size_t total = n;
    u64 h;
    if (n >= 32) {
        u64 a[4] = {P1 + P2, P2, 0, 0 - P1};
        for (; n >= 32; n -= 32, p += 32)
            for (int i = 0; i < 4; i++)
                a[i] = xx_round(a[i], rd64(p + 8 * i));
        h = rotl(a[0], 1) + rotl(a[1], 7) + rotl(a[2], 12) + rotl(a[3], 18);
        for (int i = 0; i < 4; i++)
            h = (h ^ xx_round(0, a[i])) * P1 + P4;
    } else
        h = P5;
    h += total;
    for (; n >= 8; n -= 8, p += 8)
        h = rotl(h ^ xx_round(0, rd64(p)), 27) * P1 + P4;
    if (n >= 4) {
        u32 v;
        memcpy(&v, p, 4);
        h = rotl(h ^ v * P1, 23) * P2 + P3;
        n -= 4;
        p += 4;
    }
    while (n--)
        h = rotl(h ^ *p++ * P5, 11) * P1;
    h = (h ^ h >> 33) * P2;
    h = (h ^ h >> 29) * P3;
    return h ^ h >> 32;
}
