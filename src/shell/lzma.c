#include "archive.h"

enum { TOP = 1 << 24, HALF = 1 << 10, FIRST_LEN = 2, LITERAL = 0x300, STATES = 12, POS_MAX = 16 };

typedef struct Range {
    const u8 *p, *end;
    u32 range, code;
    bool cut;
} Range;

typedef struct Lengths {
    u16 longer, longest, low[POS_MAX][8], mid[POS_MAX][8], high[256];
} Lengths;

typedef struct Lzma {
    Range r;
    int lc, lp, pb;
    u16 match[STATES][POS_MAX], rep[STATES], rep0[STATES], rep1[STATES], rep2[STATES],
        one[STATES][POS_MAX];
    u16 slot[4][64], dist[128], align[16];
    Lengths len, again;
    u16* literal;
} Lzma;

/**
 * Read a byte; zeros after the end.
 * @param r (Range*)
 * @return (u32)
 */
static u32 next_byte(Range* r) {
    if (r->p < r->end)
        return *r->p++;
    r->cut = true;
    return 0;
}

/**
 * Read a bit whose chance is known.
 * @param r (Range*)
 * @param chance (u16*) of a zero, in 2048ths; learns from it
 * @return (u32)
 */
static u32 bit(Range* r, u16* chance) {
    if (r->range < TOP) {
        r->range <<= 8;
        r->code = r->code << 8 | next_byte(r);
    }
    u32 bound = (r->range >> 11) * *chance;
    if (r->code < bound) {
        r->range = bound;
        *chance  = (u16)(*chance + ((2048 - *chance) >> 5));
        return 0;
    }
    r->range -= bound;
    r->code -= bound;
    *chance = (u16)(*chance - (*chance >> 5));
    return 1;
}

/**
 * Read a number whose bits have even chances.
 * @param r (Range*)
 * @param n (int) bits
 * @return (u32)
 */
static u32 even_bits(Range* r, int n) {
    u32 v = 0;
    while (n-- > 0) {
        if (r->range < TOP) {
            r->range <<= 8;
            r->code = r->code << 8 | next_byte(r);
        }
        r->range >>= 1;
        u32 one = r->code >= r->range;
        r->code -= one ? r->range : 0;
        v = v << 1 | one;
    }
    return v;
}

/**
 * Read a number, the highest bit first.
 * @param r (Range*)
 * @param chances (u16*) 1 << n of them
 * @param n (int) bits
 * @return (u32)
 */
static u32 tree(Range* r, u16* chances, int n) {
    u32 m = 1;
    for (int i = 0; i < n; i++)
        m = m << 1 | bit(r, &chances[m]);
    return m - (1u << n);
}

/**
 * Read a number, the lowest bit first.
 * @param r (Range*)
 * @param chances (u16*) 1 << n of them
 * @param n (int) bits
 * @return (u32)
 */
static u32 tree_back(Range* r, u16* chances, int n) {
    u32 m = 1, v = 0;
    for (int i = 0; i < n; i++) {
        u32 b = bit(r, &chances[m]);
        m     = m << 1 | b;
        v |= b << i;
    }
    return v;
}

/**
 * Read the length of a match.
 * @param r (Range*)
 * @param l (Lengths*)
 * @param pos (u32)
 * @return (u32)
 */
static u32 read_length(Range* r, Lengths* l, u32 pos) {
    if (!bit(r, &l->longer))
        return FIRST_LEN + tree(r, l->low[pos], 3);
    if (!bit(r, &l->longest))
        return FIRST_LEN + 8 + tree(r, l->mid[pos], 3);
    return FIRST_LEN + 16 + tree(r, l->high, 8);
}

/**
 * Read the distance of a match.
 * @param z (Lzma*)
 * @param len (u32) of it
 * @return (u32) less one; UINT32_MAX for the mark of the end
 */
static u32 read_distance(Lzma* z, u32 len) {
    u32 slot = tree(&z->r, z->slot[MIN(len - FIRST_LEN, 3u)], 6);
    if (slot < 4)
        return slot;
    int bits = (int)(slot >> 1) - 1;
    u32 d    = (2 | (slot & 1)) << bits;
    if (slot < 14)
        return d + tree_back(&z->r, z->dist + d - slot, bits);
    d += even_bits(&z->r, bits - 4) << 4;
    return d + tree_back(&z->r, z->align, 4);
}

/**
 * Read a byte that is no part of a match.
 * @param z (Lzma*)
 * @param out (const Buf*) what came before it
 * @param state (int)
 * @param back (u32) the last distance less one
 * @return (char)
 */
static char read_literal(Lzma* z, const Buf* out, int state, u32 back) {
    u32 before = out->n ? (u8)out->p[out->n - 1] : 0;
    u32 at     = ((u32)out->n & ((1u << z->lp) - 1)) << z->lc | before >> (8 - z->lc);
    u16* p     = z->literal + LITERAL * (size_t)at;
    u32 m      = 1;
    if (state >= 7) {
        u32 other = (u8)out->p[out->n - 1 - back];
        while (m < 0x100) {
            u32 want = other >> 7 & 1, b = bit(&z->r, &p[((1 + want) << 8) + m]);
            other <<= 1;
            m = m << 1 | b;
            if (b != want)
                break;
        }
    }
    while (m < 0x100)
        m = m << 1 | bit(&z->r, &p[m]);
    return (char)m;
}

/**
 * Set chances to even.
 * @param p (u16*)
 * @param n (size_t)
 * @return (void)
 */
static void even(u16* p, size_t n) {
    for (size_t i = 0; i < n; i++)
        p[i] = HALF;
}

/**
 * Read which match comes and how long it is.
 * @param z (Lzma*)
 * @param rep (u32[4]) the last distances, each less one
 * @param state (int*)
 * @param pos (u32)
 * @return (u32)
 */
static u32 read_match(Lzma* z, u32 rep[4], int* state, u32 pos) {
    int s = *state;
    if (!bit(&z->r, &z->rep[s])) {
        u32 len = read_length(&z->r, &z->len, pos);
        memmove(rep + 1, rep, 3 * sizeof *rep);
        rep[0] = read_distance(z, len);
        *state = s < 7 ? 7 : 10;
        return len;
    }
    int which = 0;
    if (!bit(&z->r, &z->rep0[s])) {
        if (!bit(&z->r, &z->one[s][pos])) {
            *state = s < 7 ? 9 : 11;
            return 1;
        }
    } else
        which = !bit(&z->r, &z->rep1[s]) ? 1 : 2 + (int)bit(&z->r, &z->rep2[s]);
    u32 d = rep[which];
    memmove(rep + 1, rep, (size_t)which * sizeof *rep);
    rep[0] = d;
    *state = s < 7 ? 8 : 11;
    return read_length(&z->r, &z->again, pos);
}

/**
 * Unpack until there are so many bytes.
 * @param z (Lzma*)
 * @param size (size_t)
 * @param out (Buf*)
 * @return (bool) false when the data make no sense
 */
static bool unpack(Lzma* z, size_t size, Buf* out) {
    u32 rep[4] = {0};
    int state  = 0;
    while (out->n < size && !z->r.cut) {
        u32 pos = (u32)out->n & ((1u << z->pb) - 1);
        if (!bit(&z->r, &z->match[state][pos])) {
            if (state >= 7 && rep[0] >= out->n)
                return false;
            buf_putc(out, read_literal(z, out, state, rep[0]));
            state = state < 4 ? 0 : state < 10 ? state - 3 : state - 6;
            continue;
        }
        size_t len = read_match(z, rep, &state, pos);
        if (rep[0] >= out->n)
            return false;
        for (len = MIN(len, size - out->n); len > 0; len--)
            buf_putc(out, out->p[out->n - 1 - rep[0]]);
    }
    return out->n == size;
}

/**
 * Unpack LZMA data.
 * @param in (Str)
 * @param props (Str) its five bytes
 * @param size (size_t) of what comes out
 * @param out (Buf*) empty
 * @return (bool)
 */
bool lzma_unpack(Str in, Str props, size_t size, Buf* out) {
    if (in.n < 5 || props.n < 5 || (u8)props.p[0] >= 9 * 5 * 5)
        return false;
    Lzma* z = xcalloc(1, sizeof *z);
    int p   = (u8)props.p[0];
    z->lc   = p % 9;
    z->lp   = p / 9 % 5;
    z->pb   = p / 45;
    z->r    = (Range){.p = (const u8*)in.p + 1, .end = (const u8*)in.p + in.n, .range = UINT32_MAX};
    for (int i = 0; i < 4; i++)
        z->r.code = z->r.code << 8 | next_byte(&z->r);
    size_t literals = (size_t)LITERAL << (z->lc + z->lp);
    z->literal      = xcalloc(literals, sizeof *z->literal);
    even(z->literal, literals);
    even(z->match[0], (offsetof(Lzma, literal) - offsetof(Lzma, match)) / sizeof(u16));
    bool ok = unpack(z, size, out);
    free(z->literal);
    free(z);
    return ok;
}
