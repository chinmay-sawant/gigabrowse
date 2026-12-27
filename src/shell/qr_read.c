#include "gfx.h"
#include "otp.h"
#include "sync.h"
#include <math.h>
#include <openssl/crypto.h>

enum { V_MOST = 20, SIDE = 17 + 4 * V_MOST, WORDS_MOST = 1085, EC_MOST = 30, CORNERS = 24 };

// clang-format off
static const u8 checks[4][V_MOST] = {
    {7, 10, 15, 20, 26, 18, 20, 24, 30, 18, 20, 24, 26, 30, 22, 24, 28, 30, 28, 28},
    {10, 16, 26, 18, 24, 16, 18, 22, 22, 26, 30, 22, 22, 24, 24, 28, 28, 26, 26, 26},
    {13, 22, 18, 26, 18, 24, 18, 22, 20, 24, 28, 26, 24, 20, 30, 24, 28, 28, 26, 30},
    {17, 28, 22, 16, 22, 28, 26, 26, 24, 28, 24, 28, 22, 24, 24, 30, 28, 28, 26, 28}};
static const u8 blocks[4][V_MOST] = {
    {1, 1, 1, 1, 1, 2, 2, 2, 2, 4, 4, 4, 4, 4, 6, 6, 6, 6, 7, 8},
    {1, 1, 1, 2, 2, 4, 4, 4, 5, 5, 5, 8, 9, 9, 10, 10, 11, 13, 14, 16},
    {1, 1, 2, 2, 4, 4, 6, 6, 8, 8, 8, 10, 12, 16, 12, 17, 16, 18, 21, 20},
    {1, 1, 2, 4, 4, 4, 5, 6, 8, 8, 11, 11, 16, 16, 18, 16, 19, 21, 25, 25}};
// clang-format on

typedef struct Corner {
    f32 x, y, size;
    int seen;
} Corner;

typedef struct Picture {
    const u8* dark;
    int w, h;
} Picture;

typedef struct Grid {
    int n;
    u8 dark[SIDE][SIDE];
} Grid;

/**
 * Tell whether five runs look like the middle of a corner: 1 1 3 1 1.
 * @param run (const int[5])
 * @param size (f32*) of a module
 * @return (bool)
 */
static bool is_corner(const int run[5], f32* size) {
    const int all  = run[0] + run[1] + run[2] + run[3] + run[4];
    const f32 unit = (f32)all / 7, slack = unit * .5f + .5f;
    *size = unit;
    return all >= 7 && run[0] && run[1] && run[3] && run[4] && fabsf((f32)run[0] - unit) < slack &&
           fabsf((f32)run[1] - unit) < slack && fabsf((f32)run[2] - 3 * unit) < 2 * slack &&
           fabsf((f32)run[3] - unit) < slack && fabsf((f32)run[4] - unit) < slack;
}

/**
 * Measure the five runs around a point of the dark middle.
 * @param p (const Picture*)
 * @param x (int)
 * @param y (int)
 * @param dx (int) the direction, 0 or 1
 * @param dy (int)
 * @param size (f32*)
 * @param mid (f32*) the middle, in that direction
 * @return (bool) they are those of a corner
 */
static bool cross(const Picture* p, int x, int y, int dx, int dy, f32* size, f32* mid) {
    int run[5] = {0}, ends[2];
    for (int side = 0; side < 2; side++) {
        const int sign = side ? 1 : -1;
        int k          = side;
        for (int i = 0; i < 3; i++) {
            const int at = side ? 2 + i : 2 - i;
            for (;; k++) {
                const int px = x + sign * k * dx, py = y + sign * k * dy;
                if (px < 0 || py < 0 || px >= p->w || py >= p->h ||
                    p->dark[(size_t)py * (size_t)p->w + (size_t)px] != (i != 1))
                    break;
                run[at]++;
            }
            if (!i)
                ends[side] = k;
        }
    }
    *mid = (f32)(dx ? x : y) + (f32)(ends[1] - ends[0]) / 2 + .5f;
    return is_corner(run, size);
}

/**
 * Note a corner, or see that it is one that is known.
 * @param out (Corner*)
 * @param n (int*)
 * @param x (f32)
 * @param y (f32)
 * @param size (f32)
 * @return (void)
 */
static void add_corner(Corner* out, int* n, f32 x, f32 y, f32 size) {
    for (int i = 0; i < *n; i++)
        if (fabsf(out[i].x - x) < 2 * size && fabsf(out[i].y - y) < 2 * size) {
            out[i].seen++;
            return;
        }
    if (*n < CORNERS)
        out[(*n)++] = (Corner){x, y, size, 1};
}

/**
 * Find what looks like the corners of a picture code.
 * @param p (const Picture*)
 * @param out (Corner*) CORNERS of them
 * @return (int)
 */
static int find_corners(const Picture* p, Corner* out) {
    int n = 0;
    for (int y = 0; y < p->h; y++) {
        const u8* row = p->dark + (size_t)y * (size_t)p->w;
        int run[5]    = {0};
        for (int x = 0; x <= p->w; x++) {
            if (x < p->w && x && row[x] == row[x - 1]) {
                run[4]++;
                continue;
            }
            f32 size, sx, sy, mx, my;
            if (x && row[x - 1] && is_corner(run, &size)) {
                const int cx = x - run[4] - run[3] - run[2] / 2 - 1;
                if (cross(p, cx, y, 0, 1, &sy, &my) && cross(p, cx, (int)my, 1, 0, &sx, &mx) &&
                    fabsf(sx - sy) < .5f * sx + .5f)
                    add_corner(out, &n, mx, my, (sx + sy) / 2);
            }
            memmove(run, run + 1, 4 * sizeof *run);
            run[4] = 1;
        }
    }
    return n;
}

/**
 * Look at the middle of each module.
 * @param p (const Picture*)
 * @param c (const Corner[3]) the corners: top left, top right, bottom left
 * @param n (int) modules on a side
 * @param g (Grid*)
 * @return (bool) false when it is not all in the picture
 */
static bool sample(const Picture* p, const Corner c[3], int n, Grid* g) {
    const f32 d  = (f32)(n - 7);
    const f32 ux = (c[1].x - c[0].x) / d, uy = (c[1].y - c[0].y) / d, vx = (c[2].x - c[0].x) / d,
              vy = (c[2].y - c[0].y) / d;
    g->n         = n;
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) {
            const f32 px = c[0].x + (f32)(x - 3) * ux + (f32)(y - 3) * vx,
                      py = c[0].y + (f32)(x - 3) * uy + (f32)(y - 3) * vy;
            if (px < 0 || py < 0 || px >= (f32)p->w || py >= (f32)p->h)
                return false;
            g->dark[y][x] = p->dark[(size_t)py * (size_t)p->w + (size_t)px];
        }
    int wrong = 0;
    for (int i = 8; i < n - 8; i++)
        wrong += (g->dark[6][i] != (i % 2 == 0)) + (g->dark[i][6] != (i % 2 == 0));
    return wrong * 5 < n;
}

/**
 * Read which mask and level of correction it has.
 * @param g (const Grid*)
 * @param level (int*) 0 to 3 for L, M, Q, H
 * @return (int) the mask, or -1
 */
static int read_format(const Grid* g, int* level) {
    static const u8 levels[] = {1, 0, 3, 2};
    const int n              = g->n;
    unsigned is[2]           = {0};
    for (int i = 0; i < 15; i++) {
        const int row = i < 6 ? i : i < 8 ? i + 1 : 8, col = i < 8 ? 8 : i == 8 ? 7 : 14 - i;
        is[0] |= (unsigned)g->dark[row][col] << i;
        is[1] |= (unsigned)(i < 8 ? g->dark[8][n - 1 - i] : g->dark[n - 15 + i][8]) << i;
    }
    int best = 4, mask = -1;
    for (unsigned v = 0; v < 32; v++) {
        const unsigned want = qr_with_check(v, 10, 0x537) ^ 0x5412;
        for (int k = 0; k < 2; k++) {
            const int off = __builtin_popcount(is[k] ^ want);
            if (off < best) {
                best   = off;
                mask   = (int)(v & 7);
                *level = levels[v >> 3];
            }
        }
    }
    return mask;
}

/**
 * Tell whether a module belongs to a corner, to a line of points or to what says the version.
 * @param v (int)
 * @param x (int)
 * @param y (int)
 * @return (bool)
 */
static bool in_frame(int v, int x, int y) {
    const int n = 17 + 4 * v;
    if (x == 6 || y == 6 || (x < 9 && y < 9) || (x >= n - 8 && y < 9) || (x < 9 && y >= n - 8))
        return true;
    return v >= 7 && ((y < 6 && x >= n - 11) || (x < 6 && y >= n - 11));
}

/**
 * Mark the modules that are the same in all codes of a version.
 * @param v (int)
 * @param fixed (Grid*)
 * @return (void)
 */
static void mark_fixed(int v, Grid* fixed) {
    const int n = 17 + 4 * v, marks = v > 1 ? v / 7 + 2 : 0,
              step = marks ? (v * 8 + marks * 3 + 5) / (marks * 4 - 4) * 2 : 0;
    memset(fixed, 0, sizeof *fixed);
    fixed->n = n;
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++)
            fixed->dark[y][x] = in_frame(v, x, y);
    for (int i = 0; i < marks; i++)
        for (int k = 0; k < marks; k++) {
            const int cx = i ? n - 7 - (marks - 1 - i) * step : 6,
                      cy = k ? n - 7 - (marks - 1 - k) * step : 6;
            if ((!i && !k) || (!i && k == marks - 1) || (!k && i == marks - 1))
                continue;
            for (int y = cy - 2; y <= cy + 2; y++)
                for (int x = cx - 2; x <= cx + 2; x++)
                    fixed->dark[y][x] = 1;
        }
}

/**
 * Read the codewords, in columns of two from the right, up and down.
 * @param g (const Grid*)
 * @param mask (int)
 * @param words (u8*) WORDS_MOST
 * @return (int) how many
 */
static int read_words(const Grid* g, int mask, u8* words) {
    Grid fixed;
    int at = 0;
    mark_fixed((g->n - 17) / 4, &fixed);
    memset(words, 0, WORDS_MOST);
    for (int right = g->n - 1; right >= 1; right -= 2) {
        right = right == 6 ? 5 : right;
        for (int k = 0; k < g->n; k++)
            for (int j = 0; j < 2; j++) {
                const int x = right - j, y = (right + 1) & 2 ? k : g->n - 1 - k;
                if (fixed.dark[y][x] || at >= WORDS_MOST * 8)
                    continue;
                words[at / 8] |= (u8)((g->dark[y][x] ^ qr_turns(mask, x, y)) << (7 - at % 8));
                at++;
            }
    }
    return at / 8;
}

/**
 * Return a power of 2 in the field of the codewords.
 * @param e (int)
 * @return (u8)
 */
static u8 power(int e) {
    static u8 all[255];
    if (!all[0]) {
        u8 v = 1;
        for (int i = 0; i < 255; i++, v = qr_times(v, 2))
            all[(i + 1) % 255] = qr_times(v, 2);
    }
    return all[(e % 255 + 255) % 255];
}

/**
 * Return what times a gives 1.
 * @param a (u8) not 0
 * @return (u8)
 */
static u8 inverse(u8 a) {
    u8 v = 1;
    for (int i = 0; i < 254; i++)
        v = qr_times(v, a);
    return v;
}

/**
 * Evaluate a polynomial.
 * @param p (const u8*) the constant first
 * @param n (int)
 * @param x (u8)
 * @return (u8)
 */
static u8 value_at(const u8* p, int n, u8 x) {
    u8 v = 0;
    for (int i = n; i-- > 0;)
        v = qr_times(v, x) ^ p[i];
    return v;
}

/**
 * Compute what is left of a block when its polynomial is divided: all 0 when nothing is wrong.
 * @param w (const u8*)
 * @param n (int)
 * @param m (int) check codewords
 * @param syn (u8*)
 * @return (bool) something is wrong
 */
static bool rests(const u8* w, int n, int m, u8* syn) {
    bool any = false;
    for (int i = 0; i < m; i++) {
        syn[i] = 0;
        for (int k = 0; k < n; k++)
            syn[i] = qr_times(syn[i], power(i)) ^ w[k];
        any |= syn[i] != 0;
    }
    return any;
}

/**
 * Correct a block (Reed-Solomon, with the method of Berlekamp and Massey).
 * @param w (u8*) data, then check codewords
 * @param n (int)
 * @param m (int) check codewords
 * @return (bool) false: too much of it is wrong
 */
static bool correct(u8* w, int n, int m) {
    u8 syn[EC_MOST], loc[EC_MOST + 1] = {1}, old[EC_MOST + 1] = {1}, was = 1;
    int errors = 0, gap = 1;
    if (!rests(w, n, m, syn))
        return true;
    for (int i = 0; i < m; i++) {
        u8 off = syn[i], now[EC_MOST + 1];
        for (int k = 1; k <= errors; k++)
            off ^= qr_times(loc[k], syn[i - k]);
        if (!off) {
            gap++;
            continue;
        }
        memcpy(now, loc, sizeof now);
        const u8 by = qr_times(off, inverse(was));
        for (int k = 0; k + gap <= m; k++)
            loc[k + gap] ^= qr_times(by, old[k]);
        if (2 * errors <= i) {
            errors = i + 1 - errors;
            memcpy(old, now, sizeof old);
            was = off;
            gap = 1;
        } else
            gap++;
    }
    if (errors * 2 > m)
        return false;
    u8 sum[EC_MOST] = {0};
    for (int i = 0; i < m; i++)
        for (int k = 0; k <= i && k <= errors; k++)
            sum[i] ^= qr_times(loc[k], syn[i - k]);
    int found = 0;
    for (int at = 0; at < n; at++) {
        const u8 back = power(-(n - 1 - at));
        if (value_at(loc, errors + 1, back))
            continue;
        u8 slope = 0;
        for (int k = 1; k <= errors; k += 2)
            slope ^= qr_times(loc[k], power(-(n - 1 - at) * (k - 1)));
        if (!slope)
            return false;
        w[at] ^= qr_times(qr_times(value_at(sum, m, back), inverse(slope)), power(n - 1 - at));
        found++;
    }
    return found == errors && !rests(w, n, m, syn);
}

/**
 * Put the blocks together again, corrected, without their check codewords.
 * @param words (const u8*)
 * @param total (int)
 * @param v (int)
 * @param level (int)
 * @param data (u8*) WORDS_MOST
 * @return (int) how many, 0: too much is wrong
 */
static int unweave(const u8* words, int total, int v, int level, u8* data) {
    const int m = checks[level][v - 1], count = blocks[level][v - 1], size = total / count,
              shorts = count - total % count, least = size - m;
    int out = 0;
    for (int b = 0; b < count; b++) {
        u8 w[256];
        const int n = least + (b >= shorts);
        if (n + m > (int)sizeof w || n <= 0)
            return 0;
        for (int i = 0; i < n; i++)
            w[i] = words[i < least ? i * count + b : least * count + b - shorts];
        for (int i = 0; i < m; i++)
            w[n + i] = words[total - m * count + i * count + b];
        if (!correct(w, n + m, m))
            return 0;
        memcpy(data + out, w, (size_t)n);
        out += n;
    }
    return out;
}

typedef struct Bits {
    const u8* p;
    int at, n;
} Bits;

/**
 * Take the next bits.
 * @param b (Bits*)
 * @param n (int)
 * @return (int) -1 when there are not so many
 */
static int take(Bits* b, int n) {
    int v = 0;
    if (b->n - b->at < n)
        return -1;
    for (; n-- > 0; b->at++)
        v = v << 1 | (b->p[b->at / 8] >> (7 - b->at % 8) & 1);
    return v;
}

/**
 * Read a run of digits, or of digits and capital letters.
 * @param b (Bits*)
 * @param left (int) characters
 * @param digits (bool)
 * @param out (Buf*)
 * @return (bool)
 */
static bool take_dense(Bits* b, int left, bool digits, Buf* out) {
    static const char set[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:";
    const int base = digits ? 10 : 45, group = digits ? 3 : 2;
    while (left > 0) {
        const int n = MIN(left, group);
        int v       = take(b, digits ? 3 * n + 1 : n == 2 ? 11 : 6);
        char c[3];
        for (int i = n; i-- > 0; v /= base) {
            if (v < 0)
                return false;
            c[i] = set[v % base];
        }
        if (v)
            return false;
        buf_put(out, c, (size_t)n);
        left -= n;
    }
    return true;
}

/**
 * Read the text.
 * @param data (const u8*)
 * @param n (int)
 * @param v (int) version
 * @param out (Buf*)
 * @return (bool)
 */
static bool read_text(const u8* data, int n, int v, Buf* out) {
    Bits b          = {data, 0, n * 8};
    const bool more = v >= 10;
    for (;;) {
        const int kind = take(&b, 4);
        if (kind <= 0)
            return out->n > 0;
        if (kind == 7) {
            const int first = take(&b, 8);
            take(&b, first < 0x80 ? 0 : first < 0xC0 ? 8 : 16);
            continue;
        }
        if (kind != 1 && kind != 2 && kind != 4)
            return false;
        const int count = take(&b, kind == 1   ? (more ? 12 : 10)
                                   : kind == 2 ? (more ? 11 : 9)
                                   : more      ? 16
                                               : 8);
        if (count < 0)
            return false;
        if (kind != 4 && !take_dense(&b, count, kind == 1, out))
            return false;
        for (int i = 0; kind == 4 && i < count; i++) {
            const int c = take(&b, 8);
            if (c < 0)
                return false;
            buf_putc(out, (char)c);
        }
    }
}

/**
 * Read a code whose corners are known.
 * @param p (const Picture*)
 * @param c (const Corner[3])
 * @param v (int) version
 * @param out (Buf*)
 * @return (bool)
 */
static bool read_at(const Picture* p, const Corner c[3], int v, Buf* out) {
    Grid g;
    u8 words[WORDS_MOST], data[WORDS_MOST];
    int level = 0, mask;
    if (v < 1 || v > V_MOST || !sample(p, c, 17 + 4 * v, &g) ||
        (mask = read_format(&g, &level)) < 0)
        return false;
    const int total = read_words(&g, mask, words), n = unweave(words, total, v, level, data);
    const size_t was = out->n;
    const bool ok    = n && read_text(data, n, v, out);
    if (!ok)
        out->n = was;
    OPENSSL_cleanse(&g, sizeof g);
    OPENSSL_cleanse(words, sizeof words);
    OPENSSL_cleanse(data, sizeof data);
    return ok;
}

/**
 * Tell whether three corners can be those of a code, a being the one at the top left.
 * @param a (const Corner*)
 * @param b (const Corner*) at the top right
 * @param c (const Corner*) at the bottom left
 * @return (bool)
 */
static bool square_with(const Corner* a, const Corner* b, const Corner* c) {
    const f32 ux = b->x - a->x, uy = b->y - a->y, vx = c->x - a->x, vy = c->y - a->y;
    const f32 u = hypotf(ux, uy), v = hypotf(vx, vy), most = MAX(u, v);
    return ux * vy - uy * vx > 0 && fabsf(u - v) < .1f * most &&
           fabsf(ux * vx + uy * vy) < .1f * most * most &&
           fabsf(a->size - b->size) < .5f * a->size && fabsf(a->size - c->size) < .5f * a->size;
}

/**
 * Read the first code of a picture.
 * @param dark (const u8*) w * h points, 1 or 0
 * @param w (int)
 * @param h (int)
 * @param out (Buf*)
 * @return (bool)
 */
bool qr_read(const u8* dark, int w, int h, Buf* out) {
    const Picture p = {dark, w, h};
    Corner all[CORNERS];
    const int n = find_corners(&p, all);
    for (int i = 0; i < n; i++)
        for (int k = 0; k < n; k++)
            for (int j = 0; j < n; j++) {
                if (i == k || i == j || k == j || !square_with(&all[i], &all[k], &all[j]))
                    continue;
                const Corner c[3] = {all[i], all[k], all[j]};
                const f32 size    = (c[0].size + c[1].size + c[2].size) / 3,
                          side    = hypotf(c[1].x - c[0].x, c[1].y - c[0].y) / size + 7;
                const int v       = (int)lroundf((side - 17) / 4);
                for (int off = 0; off < 5; off++)
                    if (read_at(&p, c, v + (off % 2 ? (off + 1) / 2 : -off / 2), out))
                        return true;
            }
    return false;
}

/**
 * Read the first code in the picture of a page.
 * @param s (const Surface*)
 * @param out (Buf*)
 * @return (bool)
 */
bool qr_find(const Surface* s, Buf* out) {
    const size_t n = (size_t)s->w * (size_t)s->h;
    u8* dark       = xmalloc(n + 1);
    bool found     = false;
    for (int turn = 0; turn < 2 && !found; turn++) {
        for (int y = 0; y < s->h; y++)
            for (int x = 0; x < s->w; x++) {
                const u32 c     = s->px[(size_t)y * (size_t)s->stride + (size_t)x];
                const u32 light = 2 * (c >> 16 & 255) + 5 * (c >> 8 & 255) + (c & 255);
                dark[(size_t)y * (size_t)s->w + (size_t)x] = (light < 8 * 128) != turn;
            }
        found = qr_read(dark, s->w, s->h, out);
    }
    OPENSSL_cleanse(dark, n);
    free(dark);
    return found;
}
