#include "bits.h"

/**
 * Return the canonical code after this one, both with their bits reversed.
 * @param code (u32)
 * @param len (int)
 * @return (u32)
 */
static u32 rev_inc(u32 code, int len) {
    u32 bit = 1u << (len - 1);
    while (code & bit) {
        code ^= bit;
        bit >>= 1;
    }
    return code | bit;
}

/**
 * Extend the pool by n entries and return them; earlier pointers become invalid.
 * @param pool (HuffPool*)
 * @param n (size_t)
 * @return (HuffEnt*)
 */
static HuffEnt* pool_add(HuffPool* pool, size_t n) {
    vec_reserve(pool, pool->n + n);
    HuffEnt* t = pool->p + pool->n;
    pool->n += n;
    return t;
}

/**
 * Append a table that yields sym without consuming a bit.
 * @param pool (HuffPool*)
 * @param sym (u16)
 * @param out (Huff*)
 * @return (void)
 */
void huff_single(HuffPool* pool, u16 sym, Huff* out) {
    *out               = (Huff){(u32)pool->n, 0};
    *pool_add(pool, 1) = (HuffEnt){sym, 0, 0};
}

/**
 * Append the table of a canonical code; false when over- or under-subscribed. See bits.h.
 * @param pool (HuffPool*)
 * @param lens (const u8*)
 * @param n (int)
 * @param root (int)
 * @param mode (int)
 * @param out (Huff*)
 * @return (bool)
 */
bool huff_build(HuffPool* pool, const u8* lens, int n, int root, int mode, Huff* out) {
    int count[16] = {0}, offs[16], maxlen = 15;
    for (int i = 0; i < n; i++)
        count[lens[i]]++;
    while (maxlen && !count[maxlen])
        maxlen--;
    if (!maxlen) {
        if (mode != HUFF_DEFLATE)
            return false;
        huff_single(pool, HUFF_BAD, out);
        return true;
    }
    int left = 1;
    for (int l = 1; l <= 15; l++) {
        left = (left << 1) - count[l];
        if (left < 0)
            return false;
    }
    if (left && !(mode == HUFF_DEFLATE && maxlen == 1))
        return false;

    u16 small[320], *sorted = n > 320 ? xmalloc((size_t)n * 2) : small;
    offs[1] = 0;
    for (int l = 1; l < 15; l++)
        offs[l + 1] = offs[l] + count[l];
    int used = offs[15] + count[15];
    for (int i = 0; i < n; i++)
        if (lens[i])
            sorted[offs[lens[i]]++] = (u16)i;

    if (root > maxlen)
        root = maxlen;
    size_t base = pool->n;
    *out        = (Huff){(u32)base, (u8)root};
    HuffEnt* t  = pool_add(pool, (size_t)1 << root);
    if (left)
        for (int i = 0; i < 1 << root; i++)
            t[i] = (HuffEnt){HUFF_BAD, 0, 0};

    u32 code = 0, prefix = ~0u, sub_at = 0;
    int sub = 0, len = 1;
    for (int k = 0; k < used; k++) {
        while (!count[len])
            len++;
        if (len <= root) {
            for (u32 c = code; c < 1u << root; c += 1u << len)
                t[c] = (HuffEnt){sorted[k], (u8)len, 0};
        } else {
            u32 pre = code & ((1u << root) - 1);
            if (pre != prefix) {
                prefix   = pre;
                sub      = len - root;
                int room = 1 << sub;
                while (sub + root < maxlen) {
                    room -= count[sub + root];
                    if (room <= 0)
                        break;
                    sub++;
                    room <<= 1;
                }
                pool_add(pool, (size_t)1 << sub);
                t      = pool->p + base;
                sub_at = (u32)(pool->n - base - ((size_t)1 << sub));
                t[pre] = (HuffEnt){(u16)sub_at, (u8)root, (u8)sub};
            }
            for (u32 c = code >> root; c < 1u << sub; c += 1u << (len - root))
                t[sub_at + c] = (HuffEnt){sorted[k], (u8)(len - root), 0};
        }
        count[len]--;
        code = rev_inc(code, len);
    }
    if (sorted != small)
        free(sorted);
    return true;
}
