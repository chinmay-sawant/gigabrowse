#include "ccitt.h"
#include "mq.h"
#include "internal.h"

const MqState mq_states[47] = {
    {0x5601, 1, 1, 1},   {0x3401, 2, 6, 0},   {0x1801, 3, 9, 0},   {0x0AC1, 4, 12, 0},
    {0x0521, 5, 29, 0},  {0x0221, 38, 33, 0}, {0x5601, 7, 6, 1},   {0x5401, 8, 14, 0},
    {0x4801, 9, 14, 0},  {0x3801, 10, 14, 0}, {0x3001, 11, 17, 0}, {0x2401, 12, 18, 0},
    {0x1C01, 13, 20, 0}, {0x1601, 29, 21, 0}, {0x5601, 15, 14, 1}, {0x5401, 16, 14, 0},
    {0x5101, 17, 15, 0}, {0x4801, 18, 16, 0}, {0x3801, 19, 17, 0}, {0x3401, 20, 18, 0},
    {0x3001, 21, 19, 0}, {0x2801, 22, 19, 0}, {0x2401, 23, 20, 0}, {0x2201, 24, 21, 0},
    {0x1C01, 25, 22, 0}, {0x1801, 26, 23, 0}, {0x1601, 27, 24, 0}, {0x1401, 28, 25, 0},
    {0x1201, 29, 26, 0}, {0x1101, 30, 27, 0}, {0x0AC1, 31, 28, 0}, {0x09C1, 32, 29, 0},
    {0x08A1, 33, 30, 0}, {0x0521, 34, 31, 0}, {0x0441, 35, 32, 0}, {0x02A1, 36, 33, 0},
    {0x0221, 37, 34, 0}, {0x0141, 38, 35, 0}, {0x0111, 39, 36, 0}, {0x0085, 40, 37, 0},
    {0x0049, 41, 38, 0}, {0x0025, 42, 39, 0}, {0x0015, 43, 40, 0}, {0x0009, 44, 41, 0},
    {0x0005, 45, 42, 0}, {0x0001, 45, 43, 0}, {0x5601, 46, 46, 0}};

#define MAX_SYMBOLS (1 << 18)
#define MAX_WORK 4000000000u
#define MAX_BYTES (256u << 20)
#define MAX_SIDE (1 << 24)
#define OOB INT32_MAX

typedef struct Bitmap {
    int w, h;
    u8* px;
} Bitmap;

typedef struct SymbolDict {
    Bitmap** sym;
    int n;
} SymbolDict;

typedef struct HuffLine {
    i32 low;
    u8 prefix, range;
    u8 kind;
} HuffLine;

enum { HUFF_RANGE, HUFF_LOW, HUFF_HIGH, HUFF_OOB };

typedef struct HuffTable {
    HuffLine* l;
    int n;
    int first[34];
    u32 code[33];
} HuffTable;

typedef struct Segment {
    u32 number;
    int type;
    u32 refs[256];
    int nrefs;
    const u8* p;
    size_t n;
    SymbolDict* dict;
    HuffTable* table;
    Bitmap** patterns;
    int npatterns;
    Bitmap* region;
} Segment;

typedef struct Bits2 {
    const u8* p;
    u64 at, n;
} Bits2;

typedef struct IntCx {
    MqCx cx[512];
} IntCx;

typedef struct Jbig2 {
    Bitmap* page;
    VEC(Segment) seg;
    u64 work, bytes;
    f64 stop;
    bool bad;
} Jbig2;

/**
 * Note work on so many pixels; false, for good, once there was too much of it or no time is left.
 * @param j (Jbig2*)
 * @param n (u64)
 * @return (bool)
 */
static bool spend(Jbig2* j, u64 n) {
    j->work += n;
    if (j->work > MAX_WORK || now_ms() > j->stop)
        j->bad = true;
    return !j->bad;
}

/**
 * Make a white bitmap; NULL when its size, or that of all together, is unreasonable.
 * @param j (Jbig2*)
 * @param w (int)
 * @param h (int)
 * @return (Bitmap*)
 */
static Bitmap* bitmap_new(Jbig2* j, int w, int h) {
    if (w < 0 || h < 0 || w > MAX_SIDE || h > MAX_SIDE || (u64)w * (u64)h > MAX_PIXELS)
        return NULL;
    j->bytes += (u64)w * (u64)h + 64;
    if (j->bytes > MAX_BYTES) {
        j->bad = true;
        return NULL;
    }
    Bitmap* b = xcalloc(1, sizeof *b);
    b->w      = w;
    b->h      = h;
    b->px     = xcalloc((size_t)w * (size_t)h + 1, 1);
    return b;
}

/**
 * Free a bitmap; NULL is allowed.
 * @param b (Bitmap*)
 * @return (void)
 */
static void bitmap_free(Bitmap* b) {
    if (b)
        free(b->px);
    free(b);
}

/**
 * Read a pixel; outside it is white.
 * @param b (const Bitmap*)
 * @param x (int)
 * @param y (int)
 * @return (int)
 */
static inline int get(const Bitmap* b, int x, int y) {
    return (u32)x < (u32)b->w && (u32)y < (u32)b->h ? b->px[(size_t)y * (size_t)b->w + (size_t)x]
                                                    : 0;
}

/**
 * Combine a bitmap into another at a place. op: 0 or, 1 and, 2 xor, 3 xnor, 4 replace.
 * @param j (Jbig2*)
 * @param d (Bitmap*)
 * @param s (const Bitmap*)
 * @param x (i64)
 * @param y (i64)
 * @param op (int)
 * @return (void)
 */
static void compose(Jbig2* j, Bitmap* d, const Bitmap* s, i64 x, i64 y, int op) {
    i64 x0 = MAX(x, 0), x1 = MIN(x + s->w, d->w), y0 = MAX(y, 0), y1 = MIN(y + s->h, d->h);
    if (x0 >= x1 || y0 >= y1)
        return;
    if (!spend(j, (u64)(x1 - x0) * (u64)(y1 - y0)))
        return;
    for (i64 v = y0; v < y1; v++) {
        u8* o       = d->px + (size_t)v * (size_t)d->w;
        const u8* i = s->px + (size_t)(v - y) * (size_t)s->w - x;
        for (i64 u = x0; u < x1; u++)
            o[u] = (u8)(op == 0   ? o[u] | i[u]
                        : op == 1 ? o[u] & i[u]
                        : op == 2 ? o[u] ^ i[u]
                        : op == 3 ? !(o[u] ^ i[u])
                                  : i[u]);
    }
}

/**
 * Read n bits, at most 32; zeros follow the end.
 * @param b (Bits2*)
 * @param n (int)
 * @return (u32)
 */
static u32 bits(Bits2* b, int n) {
    u32 v = 0;
    while (n-- > 0) {
        v = v << 1 | (b->at < b->n ? b->p[b->at >> 3] >> (7 - (b->at & 7)) & 1 : 0u);
        b->at++;
    }
    return v;
}

/**
 * Go to the next whole byte.
 * @param b (Bits2*)
 * @return (void)
 */
static void align(Bits2* b) { b->at = (b->at + 7) & ~(u64)7; }

/**
 * Read n bytes, highest first, and step over them; zeros follow the end.
 * @param s (Segment*)
 * @param n (int)
 * @return (u32)
 */
static u32 take(Segment* s, int n) {
    u32 v = 0;
    while (n-- > 0) {
        v = v << 8 | (s->n ? *s->p : 0u);
        s->p += s->n > 0;
        s->n -= s->n > 0;
    }
    return v;
}

/**
 * Read a size of four bytes.
 * @param s (Segment*)
 * @return (int)
 */
static int take_size(Segment* s) {
    u32 v = take(s, 4);
    return (int)MIN(v, INT32_MAX);
}

#define END_TABLE {0, 0, 0, 0}
static const HuffLine standard_lines[] = {
    // clang-format off
    {0,1,4,0},{16,2,8,0},{272,3,16,0},{65808,3,32,HUFF_HIGH},END_TABLE,
    {0,1,0,0},{1,2,0,0},{2,3,0,0},{3,4,3,0},{11,5,6,0},{75,6,32,HUFF_HIGH},{0,6,0,HUFF_OOB},END_TABLE,
    {-256,8,8,0},{0,1,0,0},{1,2,0,0},{2,3,0,0},{3,4,3,0},{11,5,6,0},{-257,8,32,HUFF_LOW},{75,7,32,HUFF_HIGH},{0,6,0,HUFF_OOB},END_TABLE,
    {1,1,0,0},{2,2,0,0},{3,3,0,0},{4,4,3,0},{12,5,6,0},{76,5,32,HUFF_HIGH},END_TABLE,
    {-255,7,8,0},{1,1,0,0},{2,2,0,0},{3,3,0,0},{4,4,3,0},{12,5,6,0},{-256,7,32,HUFF_LOW},{76,6,32,HUFF_HIGH},END_TABLE,
    {-2048,5,10,0},{-1024,4,9,0},{-512,4,8,0},{-256,4,7,0},{-128,5,6,0},{-64,5,5,0},{-32,4,5,0},{0,2,7,0},{128,3,7,0},{256,3,8,0},{512,4,9,0},{1024,4,10,0},{-2049,6,32,HUFF_LOW},{2048,6,32,HUFF_HIGH},END_TABLE,
    {-1024,4,9,0},{-512,3,8,0},{-256,4,7,0},{-128,5,6,0},{-64,5,5,0},{-32,4,5,0},{0,4,5,0},{32,5,5,0},{64,5,6,0},{128,4,7,0},{256,3,8,0},{512,3,9,0},{1024,3,10,0},{-1025,5,32,HUFF_LOW},{2048,5,32,HUFF_HIGH},END_TABLE,
    {-15,8,3,0},{-7,9,1,0},{-5,8,1,0},{-3,9,0,0},{-2,7,0,0},{-1,4,0,0},{0,2,1,0},{2,5,0,0},{3,6,0,0},{4,3,4,0},{20,6,1,0},{22,4,4,0},{38,4,5,0},{70,5,6,0},{134,5,7,0},{262,6,7,0},{390,7,8,0},{646,6,10,0},{-16,9,32,HUFF_LOW},{1670,9,32,HUFF_HIGH},{0,2,0,HUFF_OOB},END_TABLE,
    {-31,8,4,0},{-15,9,2,0},{-11,8,2,0},{-7,9,1,0},{-5,7,1,0},{-3,4,1,0},{-1,3,1,0},{1,3,1,0},{3,5,1,0},{5,6,1,0},{7,3,5,0},{39,6,2,0},{43,4,5,0},{75,4,6,0},{139,5,7,0},{267,5,8,0},{523,6,8,0},{779,7,9,0},{1291,6,11,0},{-32,9,32,HUFF_LOW},{3339,9,32,HUFF_HIGH},{0,2,0,HUFF_OOB},END_TABLE,
    {-21,7,4,0},{-5,8,0,0},{-4,7,0,0},{-3,5,0,0},{-2,2,2,0},{2,5,0,0},{3,6,0,0},{4,7,0,0},{5,8,0,0},{6,2,6,0},{70,5,5,0},{102,6,5,0},{134,6,6,0},{198,6,7,0},{326,6,8,0},{582,6,9,0},{1094,6,10,0},{2118,7,11,0},{-22,8,32,HUFF_LOW},{4166,8,32,HUFF_HIGH},{0,2,0,HUFF_OOB},END_TABLE,
    {1,1,0,0},{2,2,1,0},{4,4,0,0},{5,4,1,0},{7,5,1,0},{9,5,2,0},{13,6,2,0},{17,7,2,0},{21,7,3,0},{29,7,4,0},{45,7,5,0},{77,7,6,0},{141,7,32,HUFF_HIGH},END_TABLE,
    {1,1,0,0},{2,2,0,0},{3,3,1,0},{5,5,0,0},{6,5,1,0},{8,6,1,0},{10,7,0,0},{11,7,1,0},{13,7,2,0},{17,7,3,0},{25,7,4,0},{41,8,5,0},{73,8,32,HUFF_HIGH},END_TABLE,
    {1,1,0,0},{2,3,0,0},{3,4,0,0},{4,5,0,0},{5,4,1,0},{7,3,3,0},{15,6,1,0},{17,6,2,0},{21,6,3,0},{29,6,4,0},{45,6,5,0},{77,7,6,0},{141,7,32,HUFF_HIGH},END_TABLE,
    {-2,3,0,0},{-1,3,0,0},{0,1,0,0},{1,3,0,0},{2,3,0,0},END_TABLE,
    {-24,7,4,0},{-8,6,2,0},{-4,5,1,0},{-2,4,0,0},{-1,3,0,0},{0,1,0,0},{1,3,0,0},{2,4,0,0},{3,5,1,0},{5,6,2,0},{9,7,4,0},{-25,7,32,HUFF_LOW},{25,7,32,HUFF_HIGH},END_TABLE,
    // clang-format on
};

/**
 * Sort the lines by prefix length and give them their codes (B.3).
 * @param t (HuffTable*)
 * @return (void)
 */
static void assign_codes(HuffTable* t) {
    HuffLine* l = xreallocarray(NULL, (size_t)t->n + 1, sizeof *l);
    int at[34]  = {0};
    for (int i = 0; i < t->n; i++)
        at[MIN(t->l[i].prefix, 32) + 1]++;
    for (int len = 1; len < 34; len++)
        at[len] += at[len - 1];
    memcpy(t->first, at, sizeof at);
    for (int i = 0; i < t->n; i++)
        l[at[MIN(t->l[i].prefix, 32)]++] = t->l[i];
    free(t->l);
    t->l     = l;
    u32 code = 0;
    for (int len = 1; len <= 32; len++) {
        code         = code << 1;
        t->code[len] = code;
        code += (u32)(t->first[len + 1] - t->first[len]);
    }
}

/**
 * Return a copy of a standard table, 1 to 15.
 * @param which (int)
 * @return (HuffTable*)
 */
static HuffTable* standard_table(int which) {
    const HuffLine* l = standard_lines;
    for (; which > 1; which--) {
        while (l->prefix)
            l++;
        l++;
    }
    HuffTable* t = xcalloc(1, sizeof *t);
    while (l[t->n].prefix)
        t->n++;
    t->l = xreallocarray(NULL, (size_t)t->n, sizeof *t->l);
    memcpy(t->l, l, (size_t)t->n * sizeof *t->l);
    assign_codes(t);
    return t;
}

/**
 * Free a table; NULL is allowed.
 * @param t (HuffTable*)
 * @return (void)
 */
static void table_free(HuffTable* t) {
    if (t)
        free(t->l);
    free(t);
}

/**
 * Decode a value, or OOB; also OOB when no code fits.
 * @param b (Bits2*)
 * @param t (const HuffTable*)
 * @return (i32)
 */
static i32 huff_value(Bits2* b, const HuffTable* t) {
    u32 code = 0;
    for (int len = 1; len <= 32; len++) {
        code = code << 1 | bits(b, 1);
        if (code < t->code[len] || code - t->code[len] >= (u32)(t->first[len + 1] - t->first[len]))
            continue;
        const HuffLine* l = &t->l[(u32)t->first[len] + code - t->code[len]];
        if (l->kind == HUFF_OOB)
            return OOB;
        u32 more = bits(b, l->range);
        i64 v    = l->kind == HUFF_LOW ? (i64)l->low - more : (i64)l->low + more;
        return (i32)CLAMP(v, INT32_MIN, INT32_MAX - 1);
    }
    return OOB;
}

/**
 * Read a table segment (B.2).
 * @param s (Segment*)
 * @return (HuffTable*)
 */
static HuffTable* read_table_segment(Segment* s) {
    int flags = (int)take(s, 1), ps = (flags >> 1 & 7) + 1, rs = (flags >> 4 & 7) + 1;
    i32 low = (i32)take(s, 4), high = (i32)take(s, 4);
    Bits2 b         = {.p = s->p, .n = (u64)s->n * 8};
    VEC(HuffLine) v = {0};
    for (i64 at = low; at < high && b.at < b.n && v.n < 65536;) {
        HuffLine l = {.low = (i32)at, .prefix = (u8)bits(&b, ps)};
        l.range    = (u8)bits(&b, rs);
        l.range    = MIN(l.range, 32);
        vec_push(&v, l);
        at += (i64)1 << l.range;
    }
    vec_push(&v, (HuffLine){.low    = (i32)MAX((i64)low - 1, INT32_MIN),
                            .prefix = (u8)bits(&b, ps),
                            .range  = 32,
                            .kind   = HUFF_LOW});
    vec_push(&v,
             (HuffLine){.low = high, .prefix = (u8)bits(&b, ps), .range = 32, .kind = HUFF_HIGH});
    if (flags & 1)
        vec_push(&v, (HuffLine){.prefix = (u8)bits(&b, ps), .kind = HUFF_OOB});
    HuffTable* t = xcalloc(1, sizeof *t);
    t->l         = v.p;
    t->n         = (int)v.n;
    assign_codes(t);
    return t;
}

/**
 * Decode an integer, or OOB (A.2).
 * @param m (Mq*)
 * @param c (IntCx*)
 * @return (i32)
 */
static i32 mq_int(Mq* m, IntCx* c) {
    static const struct {
        u8 bits;
        i32 add;
    } ranges[] = {{2, 0}, {4, 4}, {6, 20}, {8, 84}, {12, 340}, {32, 4436}};

    u32 prev = 1;
#define NEXT_BIT(var)                                                                              \
    do {                                                                                           \
        (var) = mq_bit(m, &c->cx[prev]);                                                           \
        prev  = prev < 256 ? prev << 1 | (u32)(var) : ((prev << 1 | (u32)(var)) & 511) | 256;      \
    } while (0)
    int sign, bit = 1, k = 0;
    NEXT_BIT(sign);
    for (; k < 5; k++) {
        NEXT_BIT(bit);
        if (!bit)
            break;
    }
    u32 v = 0;
    for (int i = 0; i < ranges[k].bits; i++) {
        NEXT_BIT(bit);
        v = v << 1 | (u32)bit;
    }
#undef NEXT_BIT
    i64 r = (i64)v + ranges[k].add;
    if (sign && !r)
        return OOB;
    return (i32)(sign ? MAX(-r, INT32_MIN) : MIN(r, INT32_MAX - 1));
}

/**
 * Decode a symbol number of len bits (A.3).
 * @param m (Mq*)
 * @param cx (MqCx*)
 * @param len (int)
 * @return (u32)
 */
static u32 mq_symbol(Mq* m, MqCx* cx, int len) {
    u32 prev = 1;
    for (int i = 0; i < len; i++)
        prev = prev << 1 | (u32)mq_bit(m, &cx[prev]);
    return prev - (1u << len);
}

typedef struct Generic {
    int w, h, template;
    bool typical;
    i8 at[8];
    const Bitmap* skip;
} Generic;

/**
 * Get the context of the pixel at x, y (6.2.5.3).
 * @param g (const Generic*)
 * @param b (const Bitmap*)
 * @param x (int)
 * @param y (int)
 * @return (u32)
 */
static u32 generic_context(const Generic* g, const Bitmap* b, int x, int y) {
    static const struct {
        i8 x, y;
        i8 at;
    } t0[] = {{-1, 0, -1}, {-2, 0, -1}, {-3, 0, -1},  {-4, 0, -1},  {0, 0, 0}, {2, -1, -1},
              {1, -1, -1}, {0, -1, -1}, {-1, -1, -1}, {-2, -1, -1}, {0, 0, 1}, {0, 0, 2},
              {1, -2, -1}, {0, -2, -1}, {-1, -2, -1}, {0, 0, 3}},
      t1[] = {{-1, 0, -1}, {-2, 0, -1}, {-3, 0, -1},  {0, 0, 0},    {2, -1, -1},
              {1, -1, -1}, {0, -1, -1}, {-1, -1, -1}, {-2, -1, -1}, {2, -2, -1},
              {1, -2, -1}, {0, -2, -1}, {-1, -2, -1}},
      t2[] = {{-1, 0, -1},  {-2, 0, -1},  {0, 0, 0},   {1, -1, -1}, {0, -1, -1},
              {-1, -1, -1}, {-2, -1, -1}, {1, -2, -1}, {0, -2, -1}, {-1, -2, -1}},
      t3[] = {{-1, 0, -1}, {-2, 0, -1}, {-3, 0, -1},  {-4, 0, -1},  {0, 0, 0},
              {1, -1, -1}, {0, -1, -1}, {-1, -1, -1}, {-2, -1, -1}, {-3, -1, -1}};

    static const struct {
        const void* t;
        int n;
    } templates[] = {{t0, 16}, {t1, 13}, {t2, 10}, {t3, 10}};

    const __typeof__(t0[0])* t = templates[g->template].t;
    u32 cx                     = 0;
    for (int i = 0; i < templates[g->template].n; i++) {
        int dx = t[i].at < 0 ? t[i].x : g->at[2 * t[i].at],
            dy = t[i].at < 0 ? t[i].y : g->at[2 * t[i].at + 1];
        cx |= (u32)get(b, x + dx, y + dy) << i;
    }
    return cx;
}

/**
 * Decode a generic region with arithmetic coding; NULL when it is too large.
 * @param j (Jbig2*)
 * @param g (const Generic*)
 * @param m (Mq*)
 * @param cx (MqCx*)
 * @return (Bitmap*)
 */
static Bitmap* generic_region(Jbig2* j, const Generic* g, Mq* m, MqCx* cx) {
    static const u16 typical_cx[] = {0x9B25, 0x0795, 0x00E5, 0x0195};
    Bitmap* b                     = bitmap_new(j, g->w, g->h);
    if (!b)
        return NULL;
    bool same = false;
    for (int y = 0; y < g->h && spend(j, (u64)g->w * 8); y++) {
        u8* row = b->px + (size_t)y * (size_t)g->w;
        if (g->typical && mq_bit(m, &cx[typical_cx[g->template]]))
            same = !same;
        if (same) {
            if (y)
                memcpy(row, row - g->w, (size_t)g->w);
            continue;
        }
        for (int x = 0; x < g->w; x++)
            if (!g->skip || !get(g->skip, x, y))
                row[x] = (u8)mq_bit(m, &cx[generic_context(g, b, x, y)]);
    }
    return b;
}

/**
 * Decode a region coded as T.6 fax data; *used: the bytes it took.
 * @param j (Jbig2*)
 * @param w (int)
 * @param h (int)
 * @param p (const u8*)
 * @param n (size_t)
 * @param used (size_t*)
 * @return (Bitmap*)
 */
static Bitmap* mmr_region(Jbig2* j, int w, int h, const u8* p, size_t n, size_t* used) {
    Bitmap* b = bitmap_new(j, w, h);
    if (!b)
        return NULL;
    Fax f;
    size_t stride = ((size_t)w + 7) / 8;
    u8* row       = xmalloc(stride + 1);
    fax_init(&f, str_n((const char*)p, n), w);
    for (int y = 0; y < h && fax_row_g4(&f); y++) {
        memset(row, 0, stride);
        fax_bits(&f, row);
        for (int x = 0; x < w; x++)
            b->px[(size_t)y * (size_t)w + (size_t)x] = row[x >> 3] >> (7 - (x & 7)) & 1;
    }
    if (used) {
        Bits2 t = {.p = p, .at = f.at, .n = (u64)n * 8};
        if (bits(&t, 24) == 0x001001)
            f.at += 24;
        *used = MIN((size_t)((f.at + 7) / 8), n);
    }
    fax_free(&f);
    free(row);
    return b;
}

typedef struct Refine {
    int w, h, template;
    const Bitmap* ref;
    int dx, dy;
    bool typical;
    i8 at[4];
} Refine;

/**
 * Get the context of a refined pixel (6.3.5.3).
 * @param r (const Refine*)
 * @param b (const Bitmap*)
 * @param x (int)
 * @param y (int)
 * @return (u32)
 */
static u32 refine_context(const Refine* r, const Bitmap* b, int x, int y) {
    const Bitmap* f = r->ref;
    int u = x - r->dx, v = y - r->dy;
    u32 c;
    if (r->template) {
        c = (u32)get(b, x - 1, y) | (u32)get(b, x + 1, y - 1) << 1 | (u32)get(b, x, y - 1) << 2 |
            (u32)get(b, x - 1, y - 1) << 3;
        c |= (u32)get(f, u + 1, v + 1) << 4 | (u32)get(f, u, v + 1) << 5 |
             (u32)get(f, u + 1, v) << 6 | (u32)get(f, u, v) << 7 | (u32)get(f, u - 1, v) << 8 |
             (u32)get(f, u, v - 1) << 9;
        return c;
    }
    c = (u32)get(b, x - 1, y) | (u32)get(b, x + 1, y - 1) << 1 | (u32)get(b, x, y - 1) << 2 |
        (u32)get(b, x + r->at[0], y + r->at[1]) << 3;
    c |= (u32)get(f, u + 1, v + 1) << 4 | (u32)get(f, u, v + 1) << 5 |
         (u32)get(f, u - 1, v + 1) << 6 | (u32)get(f, u + 1, v) << 7 | (u32)get(f, u, v) << 8 |
         (u32)get(f, u - 1, v) << 9 | (u32)get(f, u + 1, v - 1) << 10 |
         (u32)get(f, u, v - 1) << 11 | (u32)get(f, u + r->at[2], v + r->at[3]) << 12;
    return c;
}

/**
 * Tell whether the nine reference pixels around one are alike; *v is their value.
 * @param f (const Bitmap*)
 * @param u (int)
 * @param v (int)
 * @param value (int*)
 * @return (bool)
 */
static bool all_alike(const Bitmap* f, int u, int v, int* value) {
    *value = get(f, u, v);
    for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++)
            if (get(f, u + dx, v + dy) != *value)
                return false;
    return true;
}

/**
 * Decode a bitmap as a refinement of another; NULL when it is too large.
 * @param j (Jbig2*)
 * @param r (const Refine*)
 * @param m (Mq*)
 * @param cx (MqCx*)
 * @return (Bitmap*)
 */
static Bitmap* refine_region(Jbig2* j, const Refine* r, Mq* m, MqCx* cx) {
    Bitmap* b = bitmap_new(j, r->w, r->h);
    if (!b)
        return NULL;
    bool typical = false;
    for (int y = 0; y < r->h && spend(j, (u64)r->w * 8); y++) {
        if (r->typical && mq_bit(m, &cx[r->template ? 0x080 : 0x100]))
            typical = !typical;
        for (int x = 0; x < r->w; x++) {
            int v;
            if (!typical || !all_alike(r->ref, x - r->dx, y - r->dy, &v))
                v = mq_bit(m, &cx[refine_context(r, b, x, y)]);
            b->px[(size_t)y * (size_t)r->w + (size_t)x] = (u8)v;
        }
    }
    return b;
}

typedef struct TextCx {
    IntCx dt, fs, ds, it, ri, rdw, rdh, rdx, rdy;
    MqCx* id;
    MqCx* gr;
} TextCx;

typedef struct TextRegion {
    int w, h;
    u32 instances;
    bool huffman, refine, transposed;
    int strip_log, corner, op, def_pixel, ds_offset, rtemplate;
    i8 rat[4];
    Bitmap** sym;
    int nsym, id_bits;
    const HuffTable *fs, *ds, *dt, *rdw, *rdh, *rdx, *rdy, *rsize, *ids;
} TextRegion;

/**
 * Read a value of a text region in the coding it uses.
 * @param t (const TextRegion*)
 * @param m (Mq*)
 * @param b (Bits2*)
 * @param cx (IntCx*)
 * @param h (const HuffTable*)
 * @return (i32)
 */
static i32 text_value(const TextRegion* t, Mq* m, Bits2* b, IntCx* cx, const HuffTable* h) {
    return t->huffman ? huff_value(b, h) : mq_int(m, cx);
}

/**
 * Tell whether a decoded value can be a distance or a difference of sizes; OOB is none.
 * @param v (i32)
 * @return (bool)
 */
static bool is_near(i32 v) { return v >= -65535 && v <= 65535; }

/**
 * Refine an instance of a symbol (6.4.11).
 * @param j (Jbig2*)
 * @param t (const TextRegion*)
 * @param s (const Bitmap*)
 * @param m (Mq*)
 * @param b (Bits2*)
 * @param cx (TextCx*)
 * @return (Bitmap*)
 */
static Bitmap* refined_symbol(Jbig2* j, const TextRegion* t, const Bitmap* s, Mq* m, Bits2* b,
                              TextCx* cx) {
    i32 dw = text_value(t, m, b, &cx->rdw, t->rdw), dh = text_value(t, m, b, &cx->rdh, t->rdh),
        dx = text_value(t, m, b, &cx->rdx, t->rdx), dy = text_value(t, m, b, &cx->rdy, t->rdy);
    if (!is_near(dw) || !is_near(dh) || !is_near(dx) || !is_near(dy))
        return NULL;
    Refine r = {.w        = s->w + dw,
                .h        = s->h + dh,
                .template = t->rtemplate,
                .ref      = s,
                .dx       = (dw >> 1) + dx,
                .dy       = (dh >> 1) + dy};
    memcpy(r.at, t->rat, 4);
    if (!t->huffman)
        return refine_region(j, &r, m, cx->gr);
    i32 size = huff_value(b, t->rsize);
    align(b);
    Mq own;
    size_t at = (size_t)MIN(b->at, b->n) / 8;
    mq_init(&own, b->p + at, (size_t)(b->n / 8) - at);
    Bitmap* o = refine_region(j, &r, &own, cx->gr);
    b->at += (u64)CLAMP(size, 0, 1 << 24) * 8;
    return o;
}

/**
 * Place one symbol on the region and move the pen past it (6.4.5, 3c).
 * @param j (Jbig2*)
 * @param t (const TextRegion*)
 * @param out (Bitmap*)
 * @param s (const Bitmap*)
 * @param pen (i64*)
 * @param line (i64)
 * @return (void)
 */
static void place_symbol(Jbig2* j, const TextRegion* t, Bitmap* out, const Bitmap* s, i64* pen,
                         i64 line) {
    bool right = t->corner >= 2, top = t->corner & 1;
    if (!t->transposed && right)
        *pen += s->w - 1;
    if (t->transposed && !top)
        *pen += s->h - 1;
    i64 x = t->transposed ? line : *pen, y = t->transposed ? *pen : line;
    if (right)
        x -= s->w - 1;
    if (!top)
        y -= s->h - 1;
    compose(j, out, s, x, y, t->op);
    if (!t->transposed && !right)
        *pen += s->w - 1;
    if (t->transposed && top)
        *pen += s->h - 1;
}

/**
 * Decode one instance after the pen was moved to it. False: the data is damaged.
 * @param j (Jbig2*)
 * @param t (const TextRegion*)
 * @param out (Bitmap*)
 * @param m (Mq*)
 * @param b (Bits2*)
 * @param cx (TextCx*)
 * @param pen (i64*)
 * @param strip (i64)
 * @return (bool)
 */
static bool text_instance(Jbig2* j, const TextRegion* t, Bitmap* out, Mq* m, Bits2* b, TextCx* cx,
                          i64* pen, i64 strip) {
    i32 cur = 0;
    if (t->strip_log)
        cur = t->huffman ? (i32)bits(b, t->strip_log) : mq_int(m, &cx->it);
    u32 id = t->huffman ? (u32)huff_value(b, t->ids) : mq_symbol(m, cx->id, t->id_bits);
    if (cur == OOB || id >= (u32)t->nsym || !t->sym[id])
        return false;
    const Bitmap* s = t->sym[id];
    Bitmap* own     = NULL;
    i32 ri          = 0;
    if (t->refine)
        ri = t->huffman ? (i32)bits(b, 1) : mq_int(m, &cx->ri);
    if (ri && !(s = own = refined_symbol(j, t, s, m, b, cx)))
        return false;
    place_symbol(j, t, out, s, pen, strip + cur);
    bitmap_free(own);
    return true;
}

/**
 * Decode a text region: strips of symbols (6.4.5).
 * @param j (Jbig2*)
 * @param t (const TextRegion*)
 * @param m (Mq*)
 * @param b (Bits2*)
 * @param cx (TextCx*)
 * @return (Bitmap*)
 */
static Bitmap* text_region(Jbig2* j, const TextRegion* t, Mq* m, Bits2* b, TextCx* cx) {
    Bitmap* out = bitmap_new(j, t->w, t->h);
    if (!out)
        return NULL;
    if (t->def_pixel)
        memset(out->px, 1, (size_t)t->w * (size_t)t->h);
    i32 dt    = text_value(t, m, b, &cx->dt, t->dt);
    i64 strip = dt == OOB ? 0 : -(i64)dt * (1 << t->strip_log), first = 0;
    for (u32 n = 0; n < t->instances && !j->bad;) {
        dt     = text_value(t, m, b, &cx->dt, t->dt);
        i32 fs = text_value(t, m, b, &cx->fs, t->fs);
        if (dt == OOB || fs == OOB)
            break;
        strip += (i64)dt * (1 << t->strip_log);
        first += fs;
        i64 pen = first;
        for (;;) {
            if (n >= t->instances || !spend(j, 1) || (!t->huffman && m->over > 64) ||
                !text_instance(j, t, out, m, b, cx, &pen, strip))
                return out;
            n++;
            i32 ds = text_value(t, m, b, &cx->ds, t->ds);
            if (ds == OOB)
                break;
            pen += (i64)ds + t->ds_offset;
        }
    }
    return out;
}

/**
 * Find a segment that this one refers to; NULL when it is missing.
 * @param j (Jbig2*)
 * @param s (const Segment*)
 * @param i (int)
 * @return (Segment*)
 */
static Segment* referred(Jbig2* j, const Segment* s, int i) {
    for (size_t k = 0; k < j->seg.n; k++)
        if (j->seg.p[k].number == s->refs[i])
            return &j->seg.p[k];
    return NULL;
}

/**
 * Collect the symbols of all dictionaries a segment refers to; the caller frees the list.
 * @param j (Jbig2*)
 * @param s (const Segment*)
 * @param n (int*)
 * @return (Bitmap**)
 */
static Bitmap** input_symbols(Jbig2* j, const Segment* s, int* n) {
    VEC(Bitmap*) v = {0};
    for (int i = 0; i < s->nrefs; i++) {
        const Segment* r = referred(j, s, i);
        for (int k = 0; r && r->dict && k < r->dict->n && v.n < MAX_SYMBOLS; k++)
            vec_push(&v, r->dict->sym[k]);
    }
    *n = (int)v.n;
    return v.p;
}

/**
 * Find the next custom table a segment refers to.
 * @param j (Jbig2*)
 * @param s (const Segment*)
 * @param at (int*)
 * @return (const HuffTable*)
 */
static const HuffTable* custom_table(Jbig2* j, const Segment* s, int* at) {
    for (; *at < s->nrefs; ++*at) {
        const Segment* r = referred(j, s, *at);
        if (r && r->table) {
            ++*at;
            return r->table;
        }
    }
    return NULL;
}

typedef struct TableSet {
    HuffTable* own[12];
    int n;
    int next_custom;
} TableSet;

/**
 * Choose a table by the selector in the flags: standard ones by number, 0 for a custom one.
 * @param j (Jbig2*)
 * @param s (const Segment*)
 * @param ts (TableSet*)
 * @param standard (int)
 * @return (const HuffTable*)
 */
static const HuffTable* choose_table(Jbig2* j, const Segment* s, TableSet* ts, int standard) {
    if (!standard) {
        const HuffTable* t = custom_table(j, s, &ts->next_custom);
        if (t)
            return t;
        standard = 1;
    }
    return ts->own[ts->n++] = standard_table(standard);
}

/**
 * Free the tables of a set.
 * @param ts (TableSet*)
 * @return (void)
 */
static void tables_free(TableSet* ts) {
    for (int i = 0; i < ts->n; i++)
        table_free(ts->own[i]);
}

/**
 * Return the number of bits that tell n symbols apart.
 * @param n (u32)
 * @return (int)
 */
static int bits_for(u32 n) {
    int b = 0;
    while (b < 30 && 1u << b < n)
        b++;
    return b;
}

/**
 * Make the contexts of a text region for symbol numbers of so many bits.
 * @param id_bits (int)
 * @return (TextCx*)
 */
static TextCx* text_cx_new(int id_bits) {
    TextCx* c = xcalloc(1, sizeof *c);
    c->id     = xcalloc((size_t)1 << (id_bits + 1), 1);
    c->gr     = xcalloc(1 << 13, 1);
    return c;
}

/**
 * Free the contexts of a text region.
 * @param c (TextCx*)
 * @return (void)
 */
static void text_cx_free(TextCx* c) {
    free(c->id);
    free(c->gr);
    free(c);
}

/**
 * Read the adaptive pixels of a template.
 * @param s (Segment*)
 * @param at (i8*)
 * @param n (int)
 * @return (void)
 */
static void read_at(Segment* s, i8* at, int n) {
    for (int i = 0; i < n; i++)
        at[i] = (i8)take(s, 1);
}

typedef struct DictJob {
    Jbig2* j;
    bool huffman, refagg;
    int template, rtemplate;
    i8 at[8], rat[4];
    u32 nnew, nexport;
    Bitmap** sym;
    int nin, nsym;
    int id_bits;
    Mq m;
    Bits2 b;
    MqCx* gb;
    TextCx* tcx;
    IntCx dh, dw, ex, ai;
    const HuffTable *tdh, *tdw, *tsize, *tagg;
    TableSet ts;
} DictJob;

/**
 * Decode a symbol made by refining others (6.5.8.2).
 * @param k (DictJob*)
 * @param w (int)
 * @param h (int)
 * @return (Bitmap*)
 */
static Bitmap* aggregate_symbol(DictJob* k, int w, int h) {
    i32 n = k->huffman ? huff_value(&k->b, k->tagg) : mq_int(&k->m, &k->ai);
    if (n == OOB || n < 1)
        return NULL;
    HuffTable ids = {0};
    TextRegion t  = {.w         = w,
                     .h         = h,
                     .instances = (u32)n,
                     .huffman   = k->huffman,
                     .refine    = true,
                     .corner    = 1,
                     .rtemplate = k->rtemplate,
                     .sym       = k->sym,
                     .nsym      = k->nsym,
                     .id_bits   = k->id_bits};
    memcpy(t.rat, k->rat, 4);
    if (n == 1) {
        u32 id = k->huffman ? bits(&k->b, k->id_bits) : mq_symbol(&k->m, k->tcx->id, k->id_bits);
        i32 dx, dy, size = 0;
        HuffTable *t15 = NULL, *t1 = NULL;
        if (k->huffman) {
            t15  = standard_table(15);
            t1   = standard_table(1);
            dx   = huff_value(&k->b, t15);
            dy   = huff_value(&k->b, t15);
            size = huff_value(&k->b, t1);
            align(&k->b);
            table_free(t15);
            table_free(t1);
        } else {
            dx = mq_int(&k->m, &k->tcx->rdx);
            dy = mq_int(&k->m, &k->tcx->rdy);
        }
        if (id >= (u32)k->nsym || !k->sym[id] || !is_near(dx) || !is_near(dy))
            return NULL;
        Refine r = {
            .w = w, .h = h, .template = k->rtemplate, .ref = k->sym[id], .dx = dx, .dy = dy};
        memcpy(r.at, k->rat, 4);
        if (!k->huffman)
            return refine_region(k->j, &r, &k->m, k->tcx->gr);
        Mq own;
        size_t at = (size_t)MIN(k->b.at, k->b.n) / 8;
        mq_init(&own, k->b.p + at, (size_t)(k->b.n / 8) - at);
        Bitmap* o = refine_region(k->j, &r, &own, k->tcx->gr);
        k->b.at += (u64)CLAMP(size, 0, 1 << 24) * 8;
        return o;
    }
    if (k->huffman) {
        ids.n = k->nsym;
        ids.l = xcalloc((size_t)k->nsym + 1, sizeof *ids.l);
        for (int i = 0; i < k->nsym; i++)
            ids.l[i] = (HuffLine){.low = i, .prefix = (u8)k->id_bits};
        assign_codes(&ids);
        t.ids = &ids;
        t.fs  = standard_table(6);
        t.ds  = standard_table(8);
        t.dt  = standard_table(11);
        t.rdw = t.rdh = t.rdx = t.rdy = standard_table(15);
        t.rsize                       = standard_table(1);
    }
    Bitmap* o = text_region(k->j, &t, &k->m, &k->b, k->tcx);
    if (k->huffman) {
        free(ids.l);
        table_free((HuffTable*)t.fs);
        table_free((HuffTable*)t.ds);
        table_free((HuffTable*)t.dt);
        table_free((HuffTable*)t.rdw);
        table_free((HuffTable*)t.rsize);
    }
    return o;
}

/**
 * Read a height class kept as one picture and cut it into its symbols (6.5.9).
 * @param k (DictJob*)
 * @param first (int)
 * @param widths (const int*)
 * @param n (int)
 * @param total (int)
 * @param h (int)
 * @return (bool)
 */
static bool collective_symbols(DictJob* k, int first, const int* widths, int n, int total, int h) {
    i32 size = huff_value(&k->b, k->tsize);
    align(&k->b);
    size_t at = (size_t)MIN(k->b.at, k->b.n) / 8, left = (size_t)(k->b.n / 8) - at;
    if (size == OOB || size < 0)
        return false;
    Bitmap* all;
    if (size)
        all = mmr_region(k->j, total, h, k->b.p + at, MIN((size_t)size, left), NULL);
    else {
        all = bitmap_new(k->j, total, h);
        for (int y = 0; all && y < h; y++) {
            for (int x = 0; x < total; x++)
                all->px[(size_t)y * (size_t)total + (size_t)x] = (u8)bits(&k->b, 1);
            align(&k->b);
        }
    }
    if (!all)
        return false;
    k->b.at += (u64)size * 8;
    for (int i = 0, x = 0; i < n; x += widths[i++]) {
        Bitmap* s = bitmap_new(k->j, widths[i], h);
        if (s)
            compose(k->j, s, all, -x, 0, 4);
        k->sym[first + i] = s;
    }
    bitmap_free(all);
    return true;
}

/**
 * Decode the new symbols, one height class after the other (6.5.5).
 * @param k (DictJob*)
 * @return (bool)
 */
static bool new_symbols(DictJob* k) {
    int h = 0;
    while (k->nsym < k->nin + (int)k->nnew && !k->j->bad) {
        i32 dh = k->huffman ? huff_value(&k->b, k->tdh) : mq_int(&k->m, &k->dh);
        if (dh == OOB || dh < -65535 || dh > 65535 || (h += dh) < 0 || h > 65535)
            return false;
        int w = 0, total = 0, first = k->nsym;
        VEC(int) widths = {0};
        for (;;) {
            i32 dw = k->huffman ? huff_value(&k->b, k->tdw) : mq_int(&k->m, &k->dw);
            if (dw == OOB)
                break;
            if (k->nsym >= k->nin + (int)k->nnew || dw < -65535 || dw > 65535 || (w += dw) < 0 ||
                w > 65535 || (total += w) > 1 << 24) {
                vec_free(&widths);
                return false;
            }
            Bitmap* s = NULL;
            if (k->huffman && !k->refagg)
                vec_push(&widths, w);
            else if (k->refagg)
                s = aggregate_symbol(k, w, h);
            else {
                Generic g = {.w = w, .h = h, .template = k->template};
                memcpy(g.at, k->at, 8);
                s = generic_region(k->j, &g, &k->m, k->gb);
            }
            k->sym[k->nsym++] = s;
        }
        bool ok = !(k->huffman && !k->refagg) ||
                  collective_symbols(k, first, widths.p, (int)widths.n, total, h);
        vec_free(&widths);
        if (!ok)
            return false;
    }
    return true;
}

/**
 * Choose which symbols the dictionary exports (6.5.10); it gets copies.
 * @param k (DictJob*)
 * @return (SymbolDict*)
 */
static SymbolDict* export_symbols(DictJob* k) {
    SymbolDict* d = xcalloc(1, sizeof *d);
    d->sym        = xcalloc((size_t)k->nsym + 1, sizeof *d->sym);
    HuffTable* t1 = standard_table(1);
    bool on       = false;
    for (int i = 0, idle = 0; i < k->nsym && idle < 5;) {
        i32 run = k->huffman ? huff_value(&k->b, t1) : mq_int(&k->m, &k->ex);
        if (run == OOB || run < 0)
            break;
        idle = run ? 0 : idle + 1;
        for (; run > 0 && i < k->nsym; run--, i++)
            if (on) {
                const Bitmap* s = k->sym[i];
                Bitmap* c       = s ? bitmap_new(k->j, s->w, s->h) : NULL;
                if (c)
                    memcpy(c->px, s->px, (size_t)s->w * (size_t)s->h);
                d->sym[d->n++] = c;
            }
        on = !on;
    }
    table_free(t1);
    return d;
}

/**
 * Decode a symbol dictionary segment (7.4.2).
 * @param j (Jbig2*)
 * @param s (Segment*)
 * @return (void)
 */
static void read_symbol_dict(Jbig2* j, Segment* s) {
    static const u8 height_tables[] = {4, 5, 4, 0}, width_tables[] = {2, 3, 2, 0};
    int flags    = (int)take(s, 2);
    DictJob* k   = xcalloc(1, sizeof *k);
    k->j         = j;
    k->huffman   = flags & 1;
    k->refagg    = flags & 2;
    k->template  = flags >> 10 & 3;
    k->rtemplate = flags >> 12 & 1;
    if (!k->huffman)
        read_at(s, k->at, k->template ? 2 : 8);
    if (k->refagg && !k->rtemplate)
        read_at(s, k->rat, 4);
    k->nexport  = take(s, 4);
    k->nnew     = take(s, 4);
    Bitmap** in = input_symbols(j, s, &k->nin);
    if (k->nnew <= MAX_SYMBOLS && (size_t)k->nnew <= s->n * 64 + 64) {
        k->sym = xcalloc((size_t)k->nin + k->nnew + 1, sizeof *k->sym);
        if (k->nin)
            memcpy(k->sym, in, (size_t)k->nin * sizeof *in);
        k->nsym    = k->nin;
        k->id_bits = bits_for((u32)k->nin + k->nnew);
        if (k->huffman)
            k->id_bits = MAX(k->id_bits, 1);
        k->gb  = xcalloc(1 << 16, 1);
        k->tcx = text_cx_new(k->id_bits);
        if (k->huffman) {
            k->tdh   = choose_table(j, s, &k->ts, height_tables[flags >> 2 & 3]);
            k->tdw   = choose_table(j, s, &k->ts, width_tables[flags >> 4 & 3]);
            k->tsize = choose_table(j, s, &k->ts, flags & 64 ? 0 : 1);
            k->tagg  = choose_table(j, s, &k->ts, flags & 128 ? 0 : 1);
        }
        k->b = (Bits2){.p = s->p, .n = (u64)s->n * 8};
        mq_init(&k->m, s->p, s->n);
        new_symbols(k);
        s->dict = export_symbols(k);
        for (int i = k->nin; i < k->nsym; i++)
            bitmap_free(k->sym[i]);
        text_cx_free(k->tcx);
        free(k->gb);
        free(k->sym);
        tables_free(&k->ts);
    }
    free(in);
    free(k);
}

typedef struct RegionInfo {
    int w, h;
    i64 x, y;
    int op;
} RegionInfo;

/**
 * Read the head that all regions have (7.4.1).
 * @param s (Segment*)
 * @return (RegionInfo)
 */
static RegionInfo read_region_info(Segment* s) {
    RegionInfo r;
    r.w  = take_size(s);
    r.h  = take_size(s);
    r.x  = (i32)take(s, 4);
    r.y  = (i32)take(s, 4);
    r.op = (int)take(s, 1) & 7;
    return r;
}

/**
 * Read the lengths of the symbol codes of a Huffman text region (7.4.3.1.7).
 * @param b (Bits2*)
 * @param nsym (int)
 * @return (HuffTable*)
 */
static HuffTable* read_symbol_codes(Bits2* b, int nsym) {
    HuffTable run = {.n = 35};
    run.l         = xcalloc(35, sizeof *run.l);
    for (int i = 0; i < 35; i++)
        run.l[i] = (HuffLine){.low = i, .prefix = (u8)bits(b, 4)};
    assign_codes(&run);
    HuffTable* t = xcalloc(1, sizeof *t);
    t->n         = nsym;
    t->l         = xcalloc((size_t)nsym + 1, sizeof *t->l);
    for (int i = 0; i < nsym;) {
        i32 v     = huff_value(b, &run);
        int times = 1, len = v;
        if (v == OOB)
            break;
        if (v >= 32) {
            len   = v == 32 && i ? t->l[i - 1].prefix : 0;
            times = v == 32   ? 3 + (int)bits(b, 2)
                    : v == 33 ? 3 + (int)bits(b, 3)
                              : 11 + (int)bits(b, 7);
        }
        for (; times-- > 0 && i < nsym; i++)
            t->l[i] = (HuffLine){.low = i, .prefix = (u8)len};
    }
    align(b);
    free(run.l);
    assign_codes(t);
    return t;
}

/**
 * Choose the tables of a Huffman text region by its flags (7.4.3.1.2).
 * @param j (Jbig2*)
 * @param s (const Segment*)
 * @param t (TextRegion*)
 * @param ts (TableSet*)
 * @param f (u32)
 * @return (void)
 */
static void text_tables(Jbig2* j, const Segment* s, TextRegion* t, TableSet* ts, u32 f) {
    static const u8 fs[] = {6, 7, 6, 0}, ds[] = {8, 9, 10, 0}, dt[] = {11, 12, 13, 0},
                    rd[] = {14, 15, 14, 0};
    t->fs                = choose_table(j, s, ts, fs[f & 3]);
    t->ds                = choose_table(j, s, ts, ds[f >> 2 & 3]);
    t->dt                = choose_table(j, s, ts, dt[f >> 4 & 3]);
    t->rdw               = choose_table(j, s, ts, rd[f >> 6 & 3]);
    t->rdh               = choose_table(j, s, ts, rd[f >> 8 & 3]);
    t->rdx               = choose_table(j, s, ts, rd[f >> 10 & 3]);
    t->rdy               = choose_table(j, s, ts, rd[f >> 12 & 3]);
    t->rsize             = choose_table(j, s, ts, f >> 14 & 1 ? 0 : 1);
}

/**
 * Decode a text region segment (7.4.3).
 * @param j (Jbig2*)
 * @param s (Segment*)
 * @param r (RegionInfo*)
 * @return (Bitmap*)
 */
static Bitmap* read_text_region(Jbig2* j, Segment* s, RegionInfo* r) {
    *r           = read_region_info(s);
    u32 f        = take(s, 2);
    TextRegion t = {.w          = r->w,
                    .h          = r->h,
                    .huffman    = f & 1,
                    .refine     = f & 2,
                    .strip_log  = f >> 2 & 3,
                    .corner     = f >> 4 & 3,
                    .transposed = f >> 6 & 1,
                    .op         = f >> 7 & 3,
                    .def_pixel  = f >> 9 & 1,
                    .ds_offset  = (int)(f >> 10 & 31),
                    .rtemplate  = f >> 15 & 1};
    if (t.ds_offset > 15)
        t.ds_offset -= 32;
    u32 hf = t.huffman ? take(s, 2) : 0;
    if (t.refine && !t.rtemplate)
        read_at(s, t.rat, 4);
    t.instances    = take(s, 4);
    t.sym          = input_symbols(j, s, &t.nsym);
    t.id_bits      = bits_for((u32)t.nsym);
    TableSet ts    = {0};
    Bits2 b        = {.p = s->p, .n = (u64)s->n * 8};
    HuffTable* ids = NULL;
    if (t.huffman) {
        text_tables(j, s, &t, &ts, hf);
        t.ids = ids = read_symbol_codes(&b, t.nsym);
    }
    TextCx* cx = text_cx_new(t.id_bits);
    Mq m;
    mq_init(&m, s->p, s->n);
    Bitmap* out = text_region(j, &t, &m, &b, cx);
    text_cx_free(cx);
    table_free(ids);
    tables_free(&ts);
    free(t.sym);
    return out;
}

/**
 * Decode a generic region segment (7.4.6).
 * @param j (Jbig2*)
 * @param s (Segment*)
 * @param r (RegionInfo*)
 * @return (Bitmap*)
 */
static Bitmap* read_generic_region(Jbig2* j, Segment* s, RegionInfo* r) {
    *r        = read_region_info(s);
    int f     = (int)take(s, 1);
    Generic g = {.w = r->w, .h = r->h, .template = f >> 1 & 3, .typical = f >> 3 & 1};
    if (f & 1)
        return mmr_region(j, r->w, r->h, s->p, s->n, NULL);
    read_at(s, g.at, g.template ? 2 : 8);
    Mq m;
    mq_init(&m, s->p, s->n);
    MqCx* cx  = xcalloc(1 << 16, 1);
    Bitmap* b = generic_region(j, &g, &m, cx);
    free(cx);
    return b;
}

/**
 * Decode a refinement region segment (7.4.7), of an intermediate region or of the page.
 * @param j (Jbig2*)
 * @param s (Segment*)
 * @param r (RegionInfo*)
 * @return (Bitmap*)
 */
static Bitmap* read_refinement_region(Jbig2* j, Segment* s, RegionInfo* r) {
    *r       = read_region_info(s);
    int f    = (int)take(s, 1);
    Refine t = {.w = r->w, .h = r->h, .template = f & 1, .typical = f >> 1 & 1};
    if (!t.template)
        read_at(s, t.at, 4);
    Segment* of = s->nrefs ? referred(j, s, s->nrefs - 1) : NULL;
    t.ref       = of && of->region ? of->region : j->page;
    if (t.ref == j->page) {
        t.dx = (int)CLAMP(-r->x, -MAX_SIDE, MAX_SIDE);
        t.dy = (int)CLAMP(-r->y, -MAX_SIDE, MAX_SIDE);
    }
    if (!t.ref)
        return NULL;
    Mq m;
    mq_init(&m, s->p, s->n);
    MqCx* cx  = xcalloc(1 << 13, 1);
    Bitmap* b = refine_region(j, &t, &m, cx);
    free(cx);
    return b;
}

/**
 * Decode a pattern dictionary: one picture cut into equal parts (7.4.4).
 * @param j (Jbig2*)
 * @param s (Segment*)
 * @return (void)
 */
static void read_patterns(Jbig2* j, Segment* s) {
    int f = (int)take(s, 1), w = (int)take(s, 1), h = (int)take(s, 1);
    u32 last = take(s, 4);
    if (!w || !h || last >= MAX_SYMBOLS || (u64)(last + 1) * (u64)w > 1 << 24)
        return;
    int n = (int)last + 1;
    Bitmap* all;
    if (f & 1)
        all = mmr_region(j, n * w, h, s->p, s->n, NULL);
    else {
        Generic g = {
            .w = n * w, .h = h, .template = f >> 1 & 3, .at = {(i8)-w, 0, -3, -1, 2, -2, -2, -2}};
        Mq m;
        mq_init(&m, s->p, s->n);
        MqCx* cx = xcalloc(1 << 16, 1);
        all      = generic_region(j, &g, &m, cx);
        free(cx);
    }
    if (!all)
        return;
    s->patterns  = xcalloc((size_t)n, sizeof *s->patterns);
    s->npatterns = n;
    for (int i = 0; i < n; i++)
        if ((s->patterns[i] = bitmap_new(j, w, h)))
            compose(j, s->patterns[i], all, -(i64)i * w, 0, 4);
    bitmap_free(all);
}

typedef struct Grid {
    i32 x, y;
    int rx, ry, w, h;
} Grid;

/**
 * Return the left end of the pattern in row m, column n.
 * @param g (const Grid*)
 * @param m (int)
 * @param n (int)
 * @return (i64)
 */
static i64 grid_x(const Grid* g, int m, int n) {
    return ((i64)g->x + (i64)m * g->ry + (i64)n * g->rx) >> 8;
}

/**
 * Return the top of the pattern in row m, column n.
 * @param g (const Grid*)
 * @param m (int)
 * @param n (int)
 * @return (i64)
 */
static i64 grid_y(const Grid* g, int m, int n) {
    return ((i64)g->y + (i64)m * g->rx - (i64)n * g->ry) >> 8;
}

/**
 * Mark the places of a grid whose patterns lie outside the region; the file leaves them out.
 * @param j (Jbig2*)
 * @param r (const RegionInfo*)
 * @param pattern (const Bitmap*)
 * @param g (const Grid*)
 * @return (Bitmap*)
 */
static Bitmap* outside(Jbig2* j, const RegionInfo* r, const Bitmap* pattern, const Grid* g) {
    Bitmap* skip = bitmap_new(j, g->w, g->h);
    int pw = pattern ? pattern->w : 0, ph = pattern ? pattern->h : 0;
    for (int m = 0; skip && m < g->h; m++)
        for (int n = 0; n < g->w; n++) {
            i64 x = grid_x(g, m, n), y = grid_y(g, m, n);
            skip->px[(size_t)m * (size_t)g->w + (size_t)n] =
                x + pw <= 0 || x >= r->w || y + ph <= 0 || y >= r->h;
        }
    return skip;
}

/**
 * Decode the gray values of a halftone, one bit plane after the other (annex C.5).
 * @param j (Jbig2*)
 * @param s (Segment*)
 * @param g (Generic*)
 * @param planes (int)
 * @param mmr (bool)
 * @return (u32*)
 */
static u32* read_gray(Jbig2* j, Segment* s, Generic* g, int planes, bool mmr) {
    Mq m;
    mq_init(&m, s->p, s->n);
    MqCx* cx    = xcalloc(1 << 16, 1);
    u32* gray   = xcalloc((size_t)g->w * (size_t)g->h + 1, sizeof *gray);
    Bitmap* old = NULL;
    for (int p = planes - 1; p >= 0 && !j->bad; p--) {
        size_t used = 0;
        Bitmap* b =
            mmr ? mmr_region(j, g->w, g->h, s->p, s->n, &used) : generic_region(j, g, &m, cx);
        s->p += used;
        s->n -= used;
        if (!b)
            break;
        for (size_t i = 0; i < (size_t)g->w * (size_t)g->h; i++) {
            b->px[i] ^= old ? old->px[i] : 0;
            gray[i] |= (u32)b->px[i] << p;
        }
        bitmap_free(old);
        old = b;
    }
    bitmap_free(old);
    free(cx);
    return gray;
}

/**
 * Decode a halftone region: gray values that choose patterns (7.4.5, annex C).
 * @param j (Jbig2*)
 * @param s (Segment*)
 * @param r (RegionInfo*)
 * @return (Bitmap*)
 */
static Bitmap* read_halftone(Jbig2* j, Segment* s, RegionInfo* r) {
    *r     = read_region_info(s);
    int f  = (int)take(s, 1);
    int gw = take_size(s), gh = take_size(s);
    i32 gx = (i32)take(s, 4), gy = (i32)take(s, 4);
    int rx = (int)take(s, 2), ry = (int)take(s, 2);
    const Segment* d = s->nrefs ? referred(j, s, 0) : NULL;
    Bitmap* out      = bitmap_new(j, r->w, r->h);
    if (!out || !d || !d->npatterns || (u64)gw * (u64)gh > MAX_PIXELS / 4)
        return out;
    if (f >> 7)
        memset(out->px, 1, (size_t)r->w * (size_t)r->h);
    int template = f >> 1 & 3, planes = bits_for((u32)d->npatterns);
    bool mmr     = f & 1;
    Generic g    = {.w        = gw,
                    .h        = gh,
                    .template = template,
                    .at       = {(i8)(template <= 1 ? 3 : 2), -1, -3, -1, 2, -2, -2, -2}};
    Bitmap* skip = NULL;
    Grid grid    = {gx, gy, rx, ry, gw, gh};
    if (f >> 3 & 1)
        skip = outside(j, r, d->patterns[0], &grid);
    g.skip    = skip;
    u32* gray = read_gray(j, s, &g, planes, mmr);
    for (int y = 0; y < gh && !j->bad; y++)
        for (int x = 0; x < gw; x++) {
            const Bitmap* p =
                d->patterns[MIN(gray[(size_t)y * (size_t)gw + (size_t)x], (u32)d->npatterns - 1)];
            if (p)
                compose(j, out, p, grid_x(&grid, y, x), grid_y(&grid, y, x), f >> 4 & 7);
        }
    free(gray);
    bitmap_free(skip);
    return out;
}

/**
 * Read a segment head (7.2) and step over it. False at the end.
 * @param in (Segment*)
 * @param s (Segment*)
 * @param page (int*)
 * @return (bool)
 */
static bool read_head(Segment* in, Segment* s, int* page) {
    if (in->n < 11)
        return false;
    *s        = (Segment){.number = take(in, 4)};
    int flags = (int)take(in, 1);
    s->type   = flags & 63;
    u32 count = take(in, 1) >> 5;
    if (count == 7) {
        in->p--;
        in->n++;
        count = take(in, 4) & 0x1FFFFFFF;
        for (u32 i = 0; i < (count + 8) / 8 && in->n; i++)
            take(in, 1);
    }
    int size = s->number <= 256 ? 1 : s->number <= 65536 ? 2 : 4;
    if (count > in->n)
        return false;
    for (u32 i = 0; i < count; i++) {
        u32 r = take(in, size);
        if (s->nrefs < (int)ARRAY_LEN(s->refs))
            s->refs[s->nrefs++] = r;
    }
    *page   = (int)take(in, flags & 64 ? 4 : 1);
    u32 len = take(in, 4);
    s->p    = in->p;
    s->n    = MIN(len, in->n);
    in->p += s->n;
    in->n -= s->n;
    return true;
}

/**
 * Decode one segment.
 * @param j (Jbig2*)
 * @param s (Segment*)
 * @return (void)
 */
static void run_segment(Jbig2* j, Segment* s) {
    RegionInfo r = {0};
    Bitmap* b    = NULL;
    switch (s->type) {
    case 0:
        read_symbol_dict(j, s);
        return;
    case 16:
        read_patterns(j, s);
        return;
    case 53:
        s->table = read_table_segment(s);
        return;
    case 48:
        take(s, 16);
        if (j->page && take(s, 1) & 4)
            memset(j->page->px, 1, (size_t)j->page->w * (size_t)j->page->h);
        return;
    case 4:
    case 6:
    case 7:
        b = read_text_region(j, s, &r);
        break;
    case 20:
    case 22:
    case 23:
        b = read_halftone(j, s, &r);
        break;
    case 36:
    case 38:
    case 39:
        b = read_generic_region(j, s, &r);
        break;
    case 40:
    case 42:
    case 43:
        b = read_refinement_region(j, s, &r);
        break;
    default:
        return;
    }
    if (!b)
        return;
    if (s->type == 4 || s->type == 20 || s->type == 36 || s->type == 40)
        s->region = b;
    else {
        compose(j, j->page, b, r.x, r.y, r.op);
        bitmap_free(b);
    }
}

/**
 * Run all segments of a part of the data.
 * @param j (Jbig2*)
 * @param in (Str)
 * @return (void)
 */
static void run_part(Jbig2* j, Str in) {
    Segment all = {.p = (const u8*)in.p, .n = in.n}, s;
    int page;
    while (!j->bad && j->seg.n < 65536 && read_head(&all, &s, &page)) {
        vec_push(&j->seg, s);
        run_segment(j, &s);
        j->seg.p[j->seg.n - 1] = s;
    }
}

/**
 * Free what a segment holds.
 * @param s (Segment*)
 * @return (void)
 */
static void segment_free(Segment* s) {
    for (int i = 0; s->dict && i < s->dict->n; i++)
        bitmap_free(s->dict->sym[i]);
    if (s->dict)
        free(s->dict->sym);
    free(s->dict);
    for (int i = 0; i < s->npatterns; i++)
        bitmap_free(s->patterns[i]);
    free(s->patterns);
    table_free(s->table);
    bitmap_free(s->region);
}

/**
 * Decode an embedded JBIG2 stream to rows of bits, 1 for black; false when the size is absurd.
 * @param globals (Str)
 * @param in (Str)
 * @param w (int)
 * @param h (int)
 * @param out (Buf*)
 * @return (bool)
 */
bool jbig2_decode(Str globals, Str in, int w, int h, Buf* out) {
    Jbig2 j = {.stop = now_ms() + PAGE_LIMIT_MS / 2};
    if (w < 1 || h < 1 || !(j.page = bitmap_new(&j, w, h)))
        return false;
    run_part(&j, globals);
    run_part(&j, in);
    size_t stride = ((size_t)w + 7) / 8;
    buf_reserve(out, stride * (size_t)h);
    u8* o = (u8*)out->p + out->n;
    memset(o, 0, stride * (size_t)h);
    for (int y = 0; y < h; y++, o += stride)
        for (int x = 0; x < w; x++)
            o[x >> 3] |= (u8)(j.page->px[(size_t)y * (size_t)w + (size_t)x] << (7 - (x & 7)));
    out->n += stride * (size_t)h;
    for (size_t i = 0; i < j.seg.n; i++)
        segment_free(&j.seg.p[i]);
    vec_free(&j.seg);
    bitmap_free(j.page);
    return true;
}
