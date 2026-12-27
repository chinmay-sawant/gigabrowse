#include "webp.h"
#include "bits.h"

enum { MAX_POOL = 64 << 20, NLEN = 24, NDIST = 40 };

typedef struct Group {
    Huff c[5];
} Group;

typedef struct Dec {
    Bits r;
    u8* lens;
} Dec;

/**
 * Return a / 2^bits, rounded up.
 * @param a (int)
 * @param bits (int)
 * @return (int)
 */
static int div_up(int a, int bits) { return (int)(((i64)a + (1 << bits) - 1) >> bits); }

/**
 * Read a code with one or two symbols.
 * @param d (Dec*)
 * @param pool (HuffPool*)
 * @param alphabet (int)
 * @param out (Huff*)
 * @return (bool)
 */
static bool simple_code(Dec* d, HuffPool* pool, int alphabet, Huff* out) {
    Bits* r = &d->r;
    int two = (int)bits_take(r, 1), s0 = (int)bits_take(r, bits_take(r, 1) ? 8 : 1),
        s1 = two ? (int)bits_take(r, 8) : s0;
    if (s0 >= alphabet || s1 >= alphabet)
        return false;
    if (s0 == s1) {
        huff_single(pool, (u16)s0, out);
        return true;
    }
    u8 lens[256] = {0};
    lens[s0] = lens[s1] = 1;
    return huff_build(pool, lens, MAX(s0, s1) + 1, 8, HUFF_STRICT, out);
}

/**
 * Read a prefix code and append its table; false when invalid.
 * @param d (Dec*)
 * @param pool (HuffPool*)
 * @param alphabet (int)
 * @param out (Huff*)
 * @return (bool)
 */
static bool read_code(Dec* d, HuffPool* pool, int alphabet, Huff* out) {
    static const u8 order[19] = {17, 18, 0, 1, 2, 3, 4, 5, 16, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    Bits* r                   = &d->r;
    if (pool->n > MAX_POOL)
        return false;
    bits_fill(r);
    if (bits_take(r, 1))
        return simple_code(d, pool, alphabet, out);
    u8 cl[19] = {0};
    int n = 4 + (int)bits_take(r, 4), used = 0, only = 0;
    for (int i = 0; i < n; i++)
        if ((cl[order[i]] = (u8)bits_get(r, 3))) {
            used++;
            only = order[i];
        }
    int reads = alphabet;
    bits_fill(r);
    if (bits_take(r, 1)) {
        int nb = 2 + 2 * (int)bits_take(r, 3);
        reads  = 2 + (int)bits_take(r, nb);
        if (reads > alphabet)
            return false;
    }
    Huff h;
    size_t mark = pool->n;
    if (used == 1)
        huff_single(pool, (u16)only, &h);
    else if (!huff_build(pool, cl, 19, 7, HUFF_STRICT, &h))
        return false;
    u8 *lens = d->lens, prev = 8;
    memset(lens, 0, (size_t)alphabet);
    for (int i = 0; i < alphabet && reads-- > 0;) {
        bits_fill(r);
        u32 s = huff_get(r, pool, h);
        if (s < 16) {
            lens[i++] = (u8)s;
            if (s)
                prev = (u8)s;
            continue;
        }
        int rep = s == 16   ? 3 + (int)bits_take(r, 2)
                  : s == 17 ? 3 + (int)bits_take(r, 3)
                            : 11 + (int)bits_take(r, 7);
        if (rep > alphabet - i)
            return false;
        if (s == 16)
            memset(lens + i, prev, (size_t)rep);
        i += rep;
    }
    pool->n = mark;
    if (bits_over(r))
        return false;
    used = 0;
    for (int i = 0; i < alphabet; i++)
        if (lens[i]) {
            used++;
            only = i;
        }
    if (used == 1) {
        huff_single(pool, (u16)only, out);
        return true;
    }
    return huff_build(pool, lens, alphabet, 8, HUFF_STRICT, out);
}

/**
 * Read the extra bits of a length or distance code; needs 24 buffered bits.
 * @param r (Bits*)
 * @param code (u32)
 * @return (u32)
 */
static u32 prefix_value(Bits* r, u32 code) {
    if (code < 4)
        return code + 1;
    int extra = (int)(code - 2) >> 1;
    return ((2 + (code & 1)) << extra) + bits_take(r, extra) + 1;
}

static const i8 near[120][2] = {
    {0, 1},  {1, 0},  {1, 1},  {-1, 1}, {0, 2},  {2, 0},  {1, 2},  {-1, 2}, {2, 1},  {-2, 1},
    {2, 2},  {-2, 2}, {0, 3},  {3, 0},  {1, 3},  {-1, 3}, {3, 1},  {-3, 1}, {2, 3},  {-2, 3},
    {3, 2},  {-3, 2}, {0, 4},  {4, 0},  {1, 4},  {-1, 4}, {4, 1},  {-4, 1}, {3, 3},  {-3, 3},
    {2, 4},  {-2, 4}, {4, 2},  {-4, 2}, {0, 5},  {3, 4},  {-3, 4}, {4, 3},  {-4, 3}, {5, 0},
    {1, 5},  {-1, 5}, {5, 1},  {-5, 1}, {2, 5},  {-2, 5}, {5, 2},  {-5, 2}, {4, 4},  {-4, 4},
    {3, 5},  {-3, 5}, {5, 3},  {-5, 3}, {0, 6},  {6, 0},  {1, 6},  {-1, 6}, {6, 1},  {-6, 1},
    {2, 6},  {-2, 6}, {6, 2},  {-6, 2}, {4, 5},  {-4, 5}, {5, 4},  {-5, 4}, {3, 6},  {-3, 6},
    {6, 3},  {-6, 3}, {0, 7},  {7, 0},  {1, 7},  {-1, 7}, {5, 5},  {-5, 5}, {7, 1},  {-7, 1},
    {4, 6},  {-4, 6}, {6, 4},  {-6, 4}, {2, 7},  {-2, 7}, {7, 2},  {-7, 2}, {3, 7},  {-3, 7},
    {7, 3},  {-7, 3}, {5, 6},  {-5, 6}, {6, 5},  {-6, 5}, {8, 0},  {4, 7},  {-4, 7}, {7, 4},
    {-7, 4}, {8, 1},  {8, 2},  {6, 6},  {-6, 6}, {8, 3},  {5, 7},  {-5, 7}, {7, 5},  {-7, 5},
    {8, 4},  {6, 7},  {-6, 7}, {7, 6},  {-7, 6}, {8, 5},  {7, 7},  {-7, 7}, {8, 6},  {8, 7}};

/**
 * Reads an entropy-coded w x h image. Returns NULL on error; with *got given, damage in the pixel
 * data instead reports how many leading pixels are good. Only the main image may use several prefix
 * code groups.
 * @param d (Dec*)
 * @param w (int)
 * @param h (int)
 * @param main (bool)
 * @param got (size_t*)
 * @return (u32*)
 */
static u32* read_image(Dec* d, int w, int h, bool main, size_t* got) {
    Bits* r      = &d->r;
    size_t total = (size_t)w * (size_t)h, n = 0;
    int cbits = 0;
    if (bits_get(r, 1)) {
        cbits = (int)bits_get(r, 4);
        if (cbits < 1 || cbits > 11)
            return NULL;
    }
    u32 *groups_of = NULL, ngroups = 1;
    int gbits = 0, gw = 0;
    if (main && bits_get(r, 1)) {
        gbits     = (int)bits_get(r, 3) + 2;
        gw        = div_up(w, gbits);
        int gh    = div_up(h, gbits);
        groups_of = read_image(d, gw, gh, false, NULL);
        if (!groups_of)
            return NULL;
        for (size_t i = 0; i < (size_t)gw * (size_t)gh; i++) {
            groups_of[i] = groups_of[i] >> 8 & 0xFFFF;
            ngroups      = MAX(ngroups, groups_of[i] + 1);
        }
    }
    int csize          = cbits ? 1 << cbits : 0;
    const int alpha[5] = {256 + NLEN + csize, 256, 256, 256, NDIST};
    HuffPool pool      = {0};
    Group* g           = xcalloc(ngroups, sizeof *g);
    u32 *cache = csize ? xcalloc((size_t)csize, 4) : NULL, *px = NULL;
    bool ok = true;
    for (u32 i = 0; ok && i < ngroups; i++)
        for (int k = 0; ok && k < 5; k++)
            ok = read_code(d, &pool, alpha[k], &g[i].c[k]);
    if (!ok)
        goto done;

    px    = xmalloc(total * 4);
    int x = 0, y = 0;
    const Group* cur = g;
    int gmask        = groups_of ? (1 << gbits) - 1 : 0;
#define REMEMBER(v)                                                                                \
    do {                                                                                           \
        if (csize)                                                                                 \
            cache[((v) * 0x1E35A7BDu) >> (32 - cbits)] = (v);                                      \
    } while (0)
    while (n < total) {
        if (groups_of && !(x & gmask))
            cur = &g[groups_of[(size_t)(y >> gbits) * (size_t)gw + (size_t)(x >> gbits)]];
        bits_fill(r);
        u32 s = huff_get(r, &pool, cur->c[0]);
        if (UNLIKELY(r->fake) && bits_over(r)) {
            ok = false;
            break;
        }
        if (s < 256) {
            u32 red = huff_get(r, &pool, cur->c[1]), blue = huff_get(r, &pool, cur->c[2]);
            if (r->n < 15)
                bits_fill(r);
            u32 v   = huff_get(r, &pool, cur->c[3]) << 24 | red << 16 | s << 8 | blue;
            px[n++] = v;
            REMEMBER(v);
            if (++x == w) {
                x = 0;
                y++;
            }
        } else if (s < 256 + NLEN) {
            size_t len = prefix_value(r, s - 256);
            bits_fill(r);
            u32 dc = prefix_value(r, huff_get(r, &pool, cur->c[4]));
            i64 dist =
                dc > 120 ? (i64)dc - 120 : MAX(1, near[dc - 1][0] + (i64)near[dc - 1][1] * w);
            if ((u64)dist > n || len > total - n || bits_over(r)) {
                ok = false;
                break;
            }
            const u32* src = px + n - dist;
            u32* dst       = px + n;
            for (size_t i = 0; i < len; i++) {
                u32 v  = src[i];
                dst[i] = v;
                REMEMBER(v);
            }
            n += len;
            size_t nx = (size_t)x + len;
            y += (int)(nx / (size_t)w);
            x = (int)(nx % (size_t)w);
            if (groups_of && x & gmask && n < total)
                cur = &g[groups_of[(size_t)(y >> gbits) * (size_t)gw + (size_t)(x >> gbits)]];
        } else {
            u32 v   = cache[s - 256 - NLEN];
            px[n++] = v;
            REMEMBER(v);
            if (++x == w) {
                x = 0;
                y++;
            }
        }
    }
#undef REMEMBER
done:
    if (got)
        *got = n;
    if (!ok && (!got || !n)) {
        free(px);
        px = NULL;
    }
    free(cache);
    free(g);
    free(groups_of);
    vec_free(&pool);
    return px;
}

/**
 * Add two pixels per channel, modulo 256.
 * @param a (u32)
 * @param b (u32)
 * @return (u32)
 */
static inline u32 add4(u32 a, u32 b) {
    return (((a & 0xFF00FF00u) + (b & 0xFF00FF00u)) & 0xFF00FF00u) |
           (((a & 0x00FF00FFu) + (b & 0x00FF00FFu)) & 0x00FF00FFu);
}

/**
 * Average two pixels per channel, rounded down.
 * @param a (u32)
 * @param b (u32)
 * @return (u32)
 */
static inline u32 avg2(u32 a, u32 b) { return (((a ^ b) & 0xFEFEFEFEu) >> 1) + (a & b); }

/**
 * Return the left or the top pixel, whichever is closer to the gradient prediction.
 * @param l (u32)
 * @param t (u32)
 * @param tl (u32)
 * @return (u32)
 */
static inline u32 select_lt(u32 l, u32 t, u32 tl) {
    int d = 0;
    for (int s = 0; s < 32; s += 8) {
        int c = (int)(tl >> s & 255);
        d += abs((int)(t >> s & 255) - c) - abs((int)(l >> s & 255) - c);
    }
    return d < 0 ? l : t;
}

/**
 * Return a + b - c per channel, clamped.
 * @param a (u32)
 * @param b (u32)
 * @param c (u32)
 * @return (u32)
 */
static inline u32 clamp_full(u32 a, u32 b, u32 c) {
    u32 v = 0;
    for (int s = 0; s < 32; s += 8) {
        int k = (int)(a >> s & 255) + (int)(b >> s & 255) - (int)(c >> s & 255);
        v |= (u32)CLAMP(k, 0, 255) << s;
    }
    return v;
}

/**
 * Return a + (a - b) / 2 per channel, clamped.
 * @param a (u32)
 * @param b (u32)
 * @return (u32)
 */
static inline u32 clamp_half(u32 a, u32 b) {
    u32 v = 0;
    for (int s = 0; s < 32; s += 8) {
        int p = (int)(a >> s & 255), k = p + (p - (int)(b >> s & 255)) / 2;
        v |= (u32)CLAMP(k, 0, 255) << s;
    }
    return v;
}

/**
 * Add the prediction of a mode to n pixels; t points at the pixel above o.
 * @param mode (int)
 * @param o (u32*)
 * @param t (const u32*)
 * @param n (int)
 * @return (void)
 */
static void predict_run(int mode, u32* o, const u32* t, int n) {
#define RUN(expr)                                                                                  \
    for (int i = 0; i < n; i++) {                                                                  \
        u32 l = o[i - 1];                                                                          \
        (void)l;                                                                                   \
        o[i] = add4(o[i], (expr));                                                                 \
    }                                                                                              \
    break
    switch (mode) {
    case 1:
        RUN(l);
    case 2:
        RUN(t[i]);
    case 3:
        RUN(t[i + 1]);
    case 4:
        RUN(t[i - 1]);
    case 5:
        RUN(avg2(avg2(l, t[i + 1]), t[i]));
    case 6:
        RUN(avg2(l, t[i - 1]));
    case 7:
        RUN(avg2(l, t[i]));
    case 8:
        RUN(avg2(t[i - 1], t[i]));
    case 9:
        RUN(avg2(t[i], t[i + 1]));
    case 10:
        RUN(avg2(avg2(l, t[i - 1]), avg2(t[i], t[i + 1])));
    case 11:
        RUN(select_lt(l, t[i], t[i - 1]));
    case 12:
        RUN(clamp_full(l, t[i], t[i - 1]));
    case 13:
        RUN(clamp_half(avg2(l, t[i]), t[i - 1]));
    default:
        RUN(0xFF000000u);
    }
#undef RUN
}

typedef struct Xform {
    int type, bits, w;
    u32* data;
    int ncolors;
} Xform;

/**
 * Undo the predictor transform in place.
 * @param t (const Xform*)
 * @param px (u32*)
 * @param rows (int)
 * @return (void)
 */
static void undo_predictor(const Xform* t, u32* px, int rows) {
    int w = t->w, bw = div_up(w, t->bits);
    px[0] = add4(px[0], 0xFF000000u);
    for (int x = 1; x < w; x++)
        px[x] = add4(px[x], px[x - 1]);
    for (int y = 1; y < rows; y++) {
        u32* o        = px + (size_t)y * (size_t)w;
        const u32 *up = o - w, *m = t->data + (size_t)(y >> t->bits) * (size_t)bw;
        o[0] = add4(o[0], up[0]);

        for (int x = 1; x < w;) {
            int end = MIN(w, ((x >> t->bits) + 1) << t->bits);
            predict_run((int)(m[x >> t->bits] >> 8 & 15), o + x, up + x, end - x);
            x = end;
        }
    }
}

/**
 * Return the product of two signed 3.5 fixed point colour values.
 * @param t (u32)
 * @param c (u32)
 * @return (u32)
 */
static inline u32 cdelta(u32 t, u32 c) { return (u32)((i8)t * (i8)c >> 5); }

/**
 * Undo the cross-colour transform in place.
 * @param t (const Xform*)
 * @param px (u32*)
 * @param rows (int)
 * @return (void)
 */
static void undo_color(const Xform* t, u32* px, int rows) {
    int w = t->w, bw = div_up(w, t->bits);
    for (int y = 0; y < rows; y++) {
        const u32* m = t->data + (size_t)(y >> t->bits) * (size_t)bw;
        for (int x = 0; x < w; x++, px++) {
            u32 e = m[x >> t->bits], v = *px, g = v >> 8;
            u32 r = ((v >> 16) + cdelta(e, g)) & 255;
            u32 b = (v + cdelta(e >> 8, g) + cdelta(e >> 16, r)) & 255;
            *px   = (v & 0xFF00FF00u) | r << 16 | b;
        }
    }
}

/**
 * Replace palette indexes by colours; consumes px when it has to unpack pixels.
 * @param t (const Xform*)
 * @param px (u32*)
 * @param rows (int)
 * @return (u32*)
 */
static u32* undo_indexing(const Xform* t, u32* px, int rows) {
    int w = t->w, per = 1 << t->bits, cb = 8 >> t->bits, pw = div_up(w, t->bits);
    if (!t->bits) {
        for (size_t i = 0; i < (size_t)w * (size_t)rows; i++)
            px[i] = t->data[px[i] >> 8 & 255];
        return px;
    }
    u32* out = xmalloc((size_t)w * (size_t)rows * 4);
    for (int y = 0; y < rows; y++) {
        const u32* s = px + (size_t)y * (size_t)pw;
        u32* o       = out + (size_t)y * (size_t)w;
        for (int x = 0; x < w; x++)
            o[x] = t->data[s[x >> t->bits] >> (8 + (x & (per - 1)) * cb) & ((1u << cb) - 1)];
    }
    free(px);
    return out;
}

/**
 * Decode a headerless image to malloc'd ARGB, with *rows good rows; NULL when none.
 * @param p (const u8*)
 * @param n (size_t)
 * @param w (int)
 * @param h (int)
 * @param rows (int*)
 * @return (u32*)
 */
u32* vp8l_stream(const u8* p, size_t n, int w, int h, int* rows) {
    Dec d = {0};
    Xform xf[4];
    int nx = 0, cw = w, seen = 0;
    u32* px    = NULL;
    size_t got = 0;
    bits_init(&d.r, p, n);
    d.lens = xmalloc(256 + NLEN + 2048);
    *rows  = 0;
    while (bits_get(&d.r, 1)) {
        int type = (int)bits_get(&d.r, 2);
        if (seen >> type & 1 || bits_over(&d.r))
            goto done;
        seen |= 1 << type;
        Xform* t = &xf[nx];
        *t       = (Xform){.type = type, .w = cw};
        if (type < 2) {
            t->bits = (int)bits_get(&d.r, 3) + 2;
            t->data = read_image(&d, div_up(cw, t->bits), div_up(h, t->bits), false, NULL);
            if (!t->data)
                goto done;
        } else if (type == 3) {
            t->ncolors = (int)bits_get(&d.r, 8) + 1;
            u32* pal   = read_image(&d, t->ncolors, 1, false, NULL);
            if (!pal)
                goto done;
            t->data = xcalloc(256, 4);
            u32 acc = 0;
            for (int i = 0; i < t->ncolors; i++)
                t->data[i] = acc = add4(acc, pal[i]);
            free(pal);
            t->bits = t->ncolors <= 2 ? 3 : t->ncolors <= 4 ? 2 : t->ncolors <= 16 ? 1 : 0;
            cw      = div_up(cw, t->bits);
        }
        nx++;
    }
    px = read_image(&d, cw, h, true, &got);
    if (px)
        *rows = (int)(got / (size_t)cw);
    if (!*rows) {
        free(px);
        px = NULL;
    }
    for (int i = nx - 1; px && i >= 0; i--) {
        const Xform* t = &xf[i];
        if (t->type == 0)
            undo_predictor(t, px, *rows);
        else if (t->type == 1)
            undo_color(t, px, *rows);
        else if (t->type == 2)
            for (size_t k = 0; k < (size_t)t->w * (size_t)*rows; k++) {
                u32 v = px[k], g = v >> 8 & 255;
                px[k] = add4(v, g << 16 | g);
            }
        else
            px = undo_indexing(t, px, *rows);
    }
done:
    for (int i = 0; i < nx; i++)
        free(xf[i].data);
    free(d.lens);
    return px;
}

/**
 * Check the signature and read the size.
 * @param p (const u8*)
 * @param n (size_t)
 * @param w (int*)
 * @param h (int*)
 * @return (bool)
 */
bool vp8l_size(const u8* p, size_t n, int* w, int* h) {
    if (n < 5 || p[0] != 0x2F || p[4] >> 5)
        return false;
    u32 v = rd32le(p + 1);
    *w    = (int)(v & 0x3FFF) + 1;
    *h    = (int)(v >> 14 & 0x3FFF) + 1;
    return true;
}

/**
 * Decode a VP8L chunk to a surface; rows lost to damage are transparent, NULL on failure.
 * @param p (const u8*)
 * @param n (size_t)
 * @return (Surface*)
 */
Surface* vp8l_decode(const u8* p, size_t n) {
    int w, h, rows;
    if (!vp8l_size(p, n, &w, &h) || !image_plausible((u64)w, (u64)h, n))
        return NULL;
    const bool alpha = p[4] >> 4 & 1, straight = image_straight;
    u32* px = vp8l_stream(p + 5, n - 5, w, h, &rows);
    if (!px)
        return NULL;
    Surface* s = surface_new(w, h);
    for (int y = 0; s && y < rows; y++) {
        const u32* i = px + (size_t)y * (size_t)w;
        u32* o       = s->px + (size_t)y * (size_t)s->stride;
        if (alpha)
            for (int x = 0; x < w; x++)
                o[x] =
                    pack_rgba(i[x] >> 16 & 255, i[x] >> 8 & 255, i[x] & 255, i[x] >> 24, straight);
        else
            for (int x = 0; x < w; x++)
                o[x] = i[x] | 0xFF000000u;
    }
    free(px);
    return s;
}
