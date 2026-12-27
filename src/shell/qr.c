#include "sync.h"
#include <limits.h>

enum { VERSIONS = 10, CODEWORDS = 346, EC_MOST = 26, FREE = 2 };

static const struct {
    u8 check, blocks, data, blocks2, data2, mark, mark2;
} versions[VERSIONS + 1] = {{0},
                            {10, 1, 16, 0, 0, 0, 0},
                            {16, 1, 28, 0, 0, 18, 0},
                            {26, 1, 44, 0, 0, 22, 0},
                            {18, 2, 32, 0, 0, 26, 0},
                            {24, 2, 43, 0, 0, 30, 0},
                            {16, 4, 27, 0, 0, 34, 0},
                            {18, 4, 31, 0, 0, 22, 38},
                            {22, 2, 38, 2, 39, 24, 42},
                            {22, 3, 36, 2, 37, 26, 46},
                            {26, 4, 43, 1, 44, 28, 50}};

/**
 * Multiply in the field of 256 elements that the check codewords are computed in.
 * @param a (u8)
 * @param b (u8)
 * @return (u8)
 */
u8 qr_times(u8 a, u8 b) {
    unsigned v = 0;
    for (int i = 7; i >= 0; i--) {
        v = v << 1 ^ (v >> 7) * 0x11D;
        v ^= (unsigned)(b >> i & 1) * a;
    }
    return (u8)v;
}

/**
 * Compute the check codewords of a block: the remainder of its division by a polynomial.
 * @param data (const u8*)
 * @param n (int)
 * @param check (u8*)
 * @param m (int) how many
 * @return (void)
 */
static void check_words(const u8* data, int n, u8* check, int m) {
    u8 poly[EC_MOST] = {0}, root = 1;
    poly[m - 1] = 1;
    for (int i = 0; i < m; i++) {
        for (int k = 0; k < m; k++)
            poly[k] = qr_times(poly[k], root) ^ (k + 1 < m ? poly[k + 1] : 0);
        root = qr_times(root, 2);
    }
    memset(check, 0, (size_t)m);
    for (int i = 0; i < n; i++) {
        const u8 lead = data[i] ^ check[0];
        for (int k = 0; k < m; k++)
            check[k] = (k + 1 < m ? check[k + 1] : 0) ^ qr_times(poly[k], lead);
    }
}

/**
 * Return how many data codewords a version has.
 * @param v (int)
 * @return (int)
 */
static int data_words(int v) {
    return versions[v].blocks * versions[v].data + versions[v].blocks2 * versions[v].data2;
}

/**
 * Put bits into codewords.
 * @param out (u8*)
 * @param at (int*) moves on
 * @param v (unsigned)
 * @param n (int)
 * @return (void)
 */
static void put_bits(u8* out, int* at, unsigned v, int n) {
    for (int i = n - 1; i >= 0; i--, ++*at)
        out[*at / 8] |= (u8)((v >> i & 1) << (7 - *at % 8));
}

/**
 * Make all codewords, those of the blocks in turn.
 * @param v (int)
 * @param text (Str)
 * @param out (u8*) CODEWORDS bytes
 * @return (int) how many
 */
static int make_words(int v, Str text, u8* out) {
    u8 data[CODEWORDS + 4] = {0}, check[8][EC_MOST];
    const int all = data_words(v), m = versions[v].check,
              blocks = versions[v].blocks + versions[v].blocks2;
    int at = 0, n = 0, start[9] = {0};
    put_bits(data, &at, 4, 4);
    put_bits(data, &at, (unsigned)text.n, v < 10 ? 8 : 16);
    for (size_t i = 0; i < text.n; i++)
        put_bits(data, &at, (u8)text.p[i], 8);
    for (int i = (at + MIN(4, all * 8 - at) + 7) / 8, k = 0; i < all; i++, k++)
        data[i] = k % 2 ? 0x11 : 0xEC;
    for (int b = 0; b < blocks; b++) {
        const int len = b < versions[v].blocks ? versions[v].data : versions[v].data2;
        start[b + 1]  = start[b] + len;
        check_words(data + start[b], len, check[b], m);
    }
    for (int i = 0; i < MAX(versions[v].data, versions[v].data2); i++)
        for (int b = 0; b < blocks; b++)
            if (start[b] + i < start[b + 1])
                out[n++] = data[start[b] + i];
    for (int i = 0; i < m; i++)
        for (int b = 0; b < blocks; b++)
            out[n++] = check[b][i];
    return n;
}

/**
 * Draw squares in each other around a point, as far as they are in the picture.
 * @param q (QrCode*)
 * @param x (int)
 * @param y (int)
 * @param r (int) 4: for a corner, with its white edge; 2: a small one
 * @return (void)
 */
static void square(QrCode* q, int x, int y, int r) {
    for (int dy = -r; dy <= r; dy++)
        for (int dx = -r; dx <= r; dx++) {
            const int d = MAX(abs(dx), abs(dy)), px = x + dx, py = y + dy;
            if (px >= 0 && py >= 0 && px < q->n && py < q->n)
                q->dark[py][px] = d != 4 && d != (r == 4 ? 2 : 1);
        }
}

/**
 * Compute the check bits of the format or the version.
 * @param v (unsigned)
 * @param n (int) check bits
 * @param poly (unsigned)
 * @return (unsigned) v with them behind it
 */
unsigned qr_with_check(unsigned v, int n, unsigned poly) {
    unsigned r = v;
    for (int i = 0; i < n; i++)
        r = r << 1 ^ (r >> (n - 1) & 1) * poly;
    return v << n | (r & ((1u << n) - 1));
}

/**
 * Write which mask and level of correction the picture has.
 * @param q (QrCode*)
 * @param mask (int)
 * @return (void)
 */
static void put_format(QrCode* q, int mask) {
    const unsigned bits = qr_with_check((unsigned)mask, 10, 0x537) ^ 0x5412;
    const int n         = q->n;
    for (int i = 0; i < 15; i++) {
        const u8 on = bits >> i & 1;
        if (i < 6)
            q->dark[i][8] = on;
        else if (i < 8)
            q->dark[i + 1][8] = on;
        else if (i == 8)
            q->dark[8][7] = on;
        else
            q->dark[8][14 - i] = on;
        if (i < 8)
            q->dark[8][n - 1 - i] = on;
        else
            q->dark[n - 15 + i][8] = on;
    }
    q->dark[n - 8][8] = 1;
}

/**
 * Draw what is the same in all pictures of a version; the rest is left FREE.
 * @param q (QrCode*)
 * @param v (int)
 * @return (void)
 */
static void draw_frame(QrCode* q, int v) {
    const int n = q->n = 17 + 4 * v;
    const int at[3]    = {6, versions[v].mark, versions[v].mark2};
    memset(q->dark, FREE, sizeof q->dark);
    for (int i = 0; i < n; i++)
        q->dark[6][i] = q->dark[i][6] = i % 2 == 0;
    square(q, 3, 3, 4);
    square(q, n - 4, 3, 4);
    square(q, 3, n - 4, 4);
    for (int i = 0; i < 3; i++)
        for (int k = 0; k < 3; k++) {
            const bool corner = (!i && !k) || (!i && at[k] == n - 7) || (!k && at[i] == n - 7);
            if (at[i] && at[k] && !corner)
                square(q, at[k], at[i], 2);
        }
    put_format(q, 0);
    const unsigned bits = qr_with_check((unsigned)v, 12, 0x1F25);
    for (int i = 0; v >= 7 && i < 18; i++)
        q->dark[n - 11 + i % 3][i / 3] = q->dark[i / 3][n - 11 + i % 3] = bits >> i & 1;
}

/**
 * Tell whether a mask turns a module over.
 * @param mask (int)
 * @param x (int)
 * @param y (int)
 * @return (bool)
 */
bool qr_turns(int mask, int x, int y) {
    switch (mask) {
    case 0:
        return (x + y) % 2 == 0;
    case 1:
        return y % 2 == 0;
    case 2:
        return x % 3 == 0;
    case 3:
        return (x + y) % 3 == 0;
    case 4:
        return (x / 3 + y / 2) % 2 == 0;
    case 5:
        return x * y % 2 + x * y % 3 == 0;
    case 6:
        return (x * y % 2 + x * y % 3) % 2 == 0;
    default:
        return ((x + y) % 2 + x * y % 3) % 2 == 0;
    }
}

/**
 * Put the codewords into the free modules, in columns of two from the right, up and down.
 * @param q (QrCode*)
 * @param words (const u8*)
 * @param n (int)
 * @param mask (int)
 * @return (void)
 */
static void put_words(QrCode* q, const u8* words, int n, int mask) {
    int at = 0;
    for (int right = q->n - 1; right >= 1; right -= 2) {
        right = right == 6 ? 5 : right;
        for (int k = 0; k < q->n; k++)
            for (int j = 0; j < 2; j++) {
                const int x = right - j, y = (right + 1) & 2 ? k : q->n - 1 - k;
                if (q->dark[y][x] != FREE)
                    continue;
                const bool on = at < n * 8 && (words[at / 8] >> (7 - at % 8) & 1);
                q->dark[y][x] = on ^ qr_turns(mask, x, y);
                at++;
            }
    }
}

/**
 * Rate a row or column: long runs of one color, and what looks like a corner.
 * @param q (const QrCode*)
 * @param i (int)
 * @param row (bool)
 * @return (int)
 */
static int rate_line(const QrCode* q, int i, bool row) {
    int bad = 0, run = 0, last = -1;
    unsigned seen = 0;
    for (int k = 0; k < q->n; k++) {
        const int on = row ? q->dark[i][k] : q->dark[k][i];
        run          = on == last ? run + 1 : 1;
        last         = on;
        bad += run == 5 ? 3 : run > 5;
        seen = (seen << 1 | (unsigned)on) & 0x7FF;
        bad += k >= 10 && (seen == 0x5D0 || seen == 0x05D) ? 40 : 0;
    }
    return bad;
}

/**
 * Rate a picture: the lower, the easier it is to read.
 * @param q (const QrCode*)
 * @return (int)
 */
static int rate(const QrCode* q) {
    int bad = 0, dark = 0;
    for (int i = 0; i < q->n; i++) {
        bad += rate_line(q, i, true) + rate_line(q, i, false);
        for (int k = 0; k < q->n; k++) {
            dark += q->dark[i][k];
            if (i && k && q->dark[i][k] == q->dark[i - 1][k] &&
                q->dark[i][k] == q->dark[i][k - 1] && q->dark[i][k] == q->dark[i - 1][k - 1])
                bad += 3;
        }
    }
    return bad + abs(dark * 20 - q->n * q->n * 10) / (q->n * q->n) * 10;
}

/**
 * Make the picture code of a text.
 * @param text (Str)
 * @param out (QrCode*)
 * @return (bool) false when it is too long
 */
bool qr_make(Str text, QrCode* out) {
    u8 words[CODEWORDS];
    int v = 1, best = INT_MAX;
    while (v <= VERSIONS && text.n + (v < 10 ? 2 : 3) > (size_t)data_words(v))
        v++;
    if (v > VERSIONS)
        return false;
    const int n = make_words(v, text, words);
    for (int mask = 0; mask < 8; mask++) {
        QrCode q;
        draw_frame(&q, v);
        put_words(&q, words, n, mask);
        put_format(&q, mask);
        const int bad = rate(&q);
        if (bad < best) {
            best = bad;
            *out = q;
        }
    }
    return true;
}
