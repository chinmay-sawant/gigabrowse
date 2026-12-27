#include "huffenc.h"

typedef struct Leaf {
    u32 f;
    int sym;
} Leaf;

/**
 * Order leaves by frequency, then symbol, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int leaf_cmp(const void* a, const void* b) {
    const Leaf *x = a, *y = b;
    return x->f != y->f ? (x->f < y->f ? -1 : 1) : x->sym - y->sym;
}

/**
 * Compute code lengths of at most maxlen bits for the frequencies; 0 for unused symbols.
 * @param freq (const u32*)
 * @param n (int)
 * @param maxlen (int)
 * @param lens (u8*)
 * @return (void)
 */
void huff_lengths(const u32* freq, int n, int maxlen, u8* lens) {
    Leaf leaf[288];
    int k = 0;
    memset(lens, 0, (size_t)n);
    for (int i = 0; i < n; i++)
        if (freq[i])
            leaf[k++] = (Leaf){freq[i], i};
    if (k == 0)
        return;
    if (k == 1) {
        lens[leaf[0].sym] = 1;
        return;
    }
    qsort(leaf, (size_t)k, sizeof *leaf, leaf_cmp);

    u64 w[576];
    int parent[576], a = 0, b = k;
    for (int i = 0; i < k; i++)
        w[i] = leaf[i].f;
    for (int t = k; t < 2 * k - 1; t++) {
        int pick[2];
        for (int j = 0; j < 2; j++)
            pick[j] = b >= t || (a < k && w[a] <= w[b]) ? a++ : b++;
        w[t]            = w[pick[0]] + w[pick[1]];
        parent[pick[0]] = parent[pick[1]] = t;
    }
    int depth[576], count[64] = {0};
    depth[2 * k - 2] = 0;
    for (int i = 2 * k - 3; i >= 0; i--)
        depth[i] = depth[parent[i]] + 1;
    for (int i = 0; i < k; i++)
        count[MIN(depth[i], maxlen)]++;

    i64 kraft = 0;
    for (int l = 1; l <= maxlen; l++)
        kraft += (i64)count[l] << (maxlen - l);
    while (kraft > (i64)1 << maxlen) {
        int l = maxlen - 1;
        while (!count[l])
            l--;
        count[l]--;
        count[l + 1] += 2;
        count[maxlen]--;
        kraft--;
    }
    int i = 0;
    for (int l = maxlen; l >= 1; l--)
        for (int c = count[l]; c--;)
            lens[leaf[i++].sym] = (u8)l;
}

/**
 * Assign canonical codes to the lengths, bit-reversed when lsb_first.
 * @param lens (const u8*)
 * @param n (int)
 * @param codes (u16*)
 * @param lsb_first (bool)
 * @return (void)
 */
void huff_codes(const u8* lens, int n, u16* codes, bool lsb_first) {
    u32 next[17] = {0}, count[17] = {0}, code = 0;
    for (int i = 0; i < n; i++)
        count[lens[i]]++;
    count[0] = 0;
    for (int l = 1; l <= 16; l++)
        next[l] = code = (code + count[l - 1]) << 1;
    for (int i = 0; i < n; i++) {
        codes[i] = 0;
        if (!lens[i])
            continue;
        u32 c = next[lens[i]]++;
        if (lsb_first) {
            u32 r = 0;
            for (int b = 0; b < lens[i]; b++)
                r |= (c >> b & 1) << (lens[i] - 1 - b);
            c = r;
        }
        codes[i] = (u16)c;
    }
}
