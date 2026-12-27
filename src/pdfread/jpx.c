#include "mq.h"
#include "internal.h"

#define MAX_COMPS 5
#define MAX_LEVELS 32
#define MAX_TILES 16384
#define MAX_BLOCKS (1u << 20)

typedef struct Coding {
    int order, layers, mct;
    int levels, cbw, cbh, cbstyle, transform;
    bool sop, eph;
    u8 prec[MAX_LEVELS + 1];
} Coding;

typedef struct Quant {
    int style, guard, n;
    u16 step[3 * MAX_LEVELS + 1];
} Quant;

typedef struct Block {
    int x0, y0, x1, y1;
    bool included;
    int zero_planes, lblock, passes;
    VEC(u32) segs;
    Buf data;
} Block;

typedef struct TagNode {
    i32 parent;
    int value, low;
    bool known;
} TagNode;

typedef struct TagTree {
    int w, h, n;
    TagNode* node;
} TagTree;

typedef struct Precinct {
    int cw, ch;
    Block* blocks;
    TagTree incl, zeros;
} Precinct;

typedef struct Band {
    int kind;
    int x0, y0, x1, y1;
    int exponent, mantissa;
    Precinct* prec;
} Band;

typedef struct Resolution {
    int x0, y0, x1, y1;
    int pw, ph;
    int ppx, ppy;
    int nbands;
    Band band[3];
} Resolution;

typedef struct TileComp {
    int x0, y0, x1, y1;
    Coding cod;
    Quant qnt;
    Resolution* res;
    f32* px;
} TileComp;

typedef struct Tile {
    bool seen;
    Coding cod;
    bool has_coc[MAX_COMPS], has_qcc[MAX_COMPS];
    Coding coc[MAX_COMPS];
    Quant qcd, qcc[MAX_COMPS];
    Buf data;
} Tile;

typedef struct Jpx {
    const u8 *p, *end;
    int x1, y1, x0, y0, tw, th, tx0, ty0, ntx, nty;
    int ncomp;

    struct {
        int bits, dx, dy;
        bool sign;
    } comp[MAX_COMPS];

    Tile def;
    Tile* tile;
    int w, h;
    i32* plane[MAX_COMPS];
    int cw[MAX_COMPS], ch[MAX_COMPS];
    u64 blocks;
    f64 stop;
} Jpx;

/**
 * Read a big-endian number of n bytes; zeros follow the end.
 * @param p (const u8**)
 * @param end (const u8*)
 * @param n (int)
 * @return (u32)
 */
static u32 rd(const u8** p, const u8* end, int n) {
    u32 v = 0;
    while (n-- > 0)
        v = v << 8 | (*p < end ? *(*p)++ : 0u);
    return v;
}

/**
 * Divide, rounding up.
 * @param a (i64)
 * @param b (i64)
 * @return (i64)
 */
static i64 ceil_div(i64 a, i64 b) { return a >= 0 ? (a + b - 1) / b : -(-a / b); }

/**
 * Divide by a power of two, rounding up.
 * @param a (i64)
 * @param n (int)
 * @return (int)
 */
static int ceil_shift(i64 a, int n) { return n > 31 ? a > 0 : (int)((a + ((i64)1 << n) - 1) >> n); }

/**
 * Read SIZ: the sizes of the picture, of its tiles and components (A.5.1).
 * @param j (Jpx*)
 * @param p (const u8*)
 * @param end (const u8*)
 * @return (bool)
 */
static bool read_siz(Jpx* j, const u8* p, const u8* end) {
    rd(&p, end, 2);
    u32 v[8];
    for (int i = 0; i < 8; i++) {
        v[i] = rd(&p, end, 4);
        if (v[i] > 1u << 30)
            return false;
    }
    j->x1    = (int)v[0];
    j->y1    = (int)v[1];
    j->x0    = (int)v[2];
    j->y0    = (int)v[3];
    j->tw    = (int)v[4];
    j->th    = (int)v[5];
    j->tx0   = (int)v[6];
    j->ty0   = (int)v[7];
    j->ncomp = (int)rd(&p, end, 2);
    if (j->x1 <= j->x0 || j->y1 <= j->y0 || !j->tw || !j->th || j->tx0 > j->x0 || j->ty0 > j->y0 ||
        j->ncomp < 1 || j->tx0 + (i64)j->tw <= j->x0 || j->ty0 + (i64)j->th <= j->y0 ||
        j->ncomp > 64)
        return false;
    j->w = j->x1 - j->x0;
    j->h = j->y1 - j->y0;
    if ((u64)j->w * (u64)j->h > MAX_PIXELS)
        return false;
    j->ncomp = MIN(j->ncomp, MAX_COMPS);
    for (int c = 0; c < j->ncomp; c++) {
        int s           = (int)rd(&p, end, 1);
        j->comp[c].bits = (s & 127) + 1;
        j->comp[c].sign = s >> 7;
        j->comp[c].dx   = (int)rd(&p, end, 1);
        j->comp[c].dy   = (int)rd(&p, end, 1);
        if (!j->comp[c].dx || !j->comp[c].dy || j->comp[c].bits > 31)
            return false;
        j->cw[c]    = (int)(ceil_div(j->x1, j->comp[c].dx) - ceil_div(j->x0, j->comp[c].dx));
        j->ch[c]    = (int)(ceil_div(j->y1, j->comp[c].dy) - ceil_div(j->y0, j->comp[c].dy));
        j->plane[c] = xcalloc((size_t)MAX(j->cw[c], 1) * (size_t)MAX(j->ch[c], 1), sizeof(i32));
    }
    j->ntx = (int)ceil_div(j->x1 - j->tx0, j->tw);
    j->nty = (int)ceil_div(j->y1 - j->ty0, j->th);
    if ((i64)j->ntx * j->nty > MAX_TILES)
        return false;
    j->tile = xcalloc((size_t)j->ntx * (size_t)j->nty, sizeof *j->tile);
    return true;
}

/**
 * Read the part of COD and COC that is alike (A.6.1, SPcod).
 * @param to (Coding*) stays as it was when this fails: a tile goes on without the rest of its head
 * @param p (const u8*)
 * @param end (const u8*)
 * @param precincts (bool)
 * @return (bool)
 */
static bool read_coding(Coding* to, const u8* p, const u8* end, bool precincts) {
    Coding read = *to, *c = &read;
    c->levels    = (int)rd(&p, end, 1);
    c->cbw       = (int)(rd(&p, end, 1) & 15) + 2;
    c->cbh       = (int)(rd(&p, end, 1) & 15) + 2;
    c->cbstyle   = (int)rd(&p, end, 1);
    c->transform = (int)rd(&p, end, 1);
    if (c->levels > MAX_LEVELS || c->cbw > 10 || c->cbh > 10 || c->cbw + c->cbh > 12)
        return false;
    for (int i = 0; i <= c->levels; i++)
        c->prec[i] = precincts ? (u8)rd(&p, end, 1) : 0xFF;
    *to = read;
    return true;
}

/**
 * Read COD (A.6.1).
 * @param t (Tile*)
 * @param p (const u8*)
 * @param end (const u8*)
 * @return (bool)
 */
static bool read_cod(Tile* t, const u8* p, const u8* end) {
    int style     = (int)rd(&p, end, 1);
    t->cod.order  = (int)rd(&p, end, 1);
    t->cod.layers = (int)rd(&p, end, 2);
    t->cod.mct    = (int)rd(&p, end, 1);
    t->cod.sop    = style & 2;
    t->cod.eph    = style & 4;
    return read_coding(&t->cod, p, end, style & 1);
}

/**
 * Read the steps of QCD and QCC (A.6.4).
 * @param q (Quant*)
 * @param p (const u8*)
 * @param end (const u8*)
 * @return (void)
 */
static void read_quant(Quant* q, const u8* p, const u8* end) {
    int s    = (int)rd(&p, end, 1);
    q->style = s & 31;
    q->guard = s >> 5;
    for (q->n = 0; p < end && q->n < (int)ARRAY_LEN(q->step); q->n++)
        q->step[q->n] = (u16)(q->style ? rd(&p, end, 2) : (rd(&p, end, 1) >> 3) << 11);
}

/**
 * Take a marker segment of the main header or of a tile. False: the picture cannot be decoded.
 * @param j (Jpx*)
 * @param t (Tile*)
 * @param m (int)
 * @param p (const u8*)
 * @param end (const u8*)
 * @return (bool)
 */
static bool read_marker(Jpx* j, Tile* t, int m, const u8* p, const u8* end) {
    int c, wide = j->ncomp < 257 ? 1 : 2;
    switch (m) {
    case 0x52:
        return read_cod(t, p, end);
    case 0x53:
        c = (int)rd(&p, end, wide);
        if (c >= j->ncomp)
            return true;
        t->has_coc[c] = true;
        t->coc[c]     = t->cod;
        return read_coding(&t->coc[c], p + 1, end, p < end && *p & 1);
    case 0x5C:
        read_quant(&t->qcd, p, end);
        return true;
    case 0x5D:
        c = (int)rd(&p, end, wide);
        if (c < j->ncomp) {
            t->has_qcc[c] = true;
            read_quant(&t->qcc[c], p, end);
        }
        return true;
    default:
        return true;
    }
}

typedef struct Stuffed {
    const u8 *p, *end;
    int left;
    u8 cur;
    bool over;
} Stuffed;

/**
 * Read one bit of a packet head.
 * @param s (Stuffed*)
 * @return (int)
 */
static int head_bit(Stuffed* s) {
    if (!s->left) {
        s->left = s->cur == 0xFF ? 7 : 8;
        if (s->p < s->end)
            s->cur = *s->p++;
        else {
            s->cur  = 0;
            s->over = true;
        }
    }
    return s->cur >> --s->left & 1;
}

/**
 * Read n bits of a packet head.
 * @param s (Stuffed*)
 * @param n (int)
 * @return (u32)
 */
static u32 head_bits(Stuffed* s, int n) {
    u32 v = 0;
    while (n-- > 0)
        v = v << 1 | (u32)head_bit(s);
    return v;
}

/**
 * Make a tag tree over w times h leaves (B.10.2).
 * @param t (TagTree*)
 * @param w (int)
 * @param h (int)
 * @return (void)
 */
static void tagtree_init(TagTree* t, int w, int h) {
    int n = 0, lw = w, lh = h;
    for (;;) {
        n += lw * lh;
        if (lw * lh <= 1)
            break;
        lw = (lw + 1) / 2;
        lh = (lh + 1) / 2;
    }
    *t     = (TagTree){.w = w, .h = h, .n = n, .node = xcalloc((size_t)n + 1, sizeof *t->node)};
    int at = 0;
    for (lw = w, lh = h; lw * lh > 1; at += lw * lh, lw = (lw + 1) / 2, lh = (lh + 1) / 2)
        for (int y = 0; y < lh; y++)
            for (int x = 0; x < lw; x++)
                t->node[at + y * lw + x].parent = at + lw * lh + y / 2 * ((lw + 1) / 2) + x / 2;
    if (n)
        t->node[n - 1].parent = -1;
}

/**
 * Refine the value of a leaf until it is known or at least below. True: it is less than below.
 * @param t (TagTree*)
 * @param s (Stuffed*)
 * @param leaf (int)
 * @param below (int)
 * @param value (int*)
 * @return (bool)
 */
static bool tagtree_read(TagTree* t, Stuffed* s, int leaf, int below, int* value) {
    int path[32], n = 0, low = 0;
    for (int i = leaf; i >= 0 && n < 32; i = t->node[i].parent)
        path[n++] = i;
    while (n-- > 0) {
        TagNode* k = &t->node[path[n]];
        k->low     = MAX(k->low, low);
        while (!k->known && k->low < below) {
            if (head_bit(s))
                k->known = true;
            else
                k->low++;
        }
        low = k->low;
    }
    *value = low;
    return t->node[leaf].known && low < below;
}

/**
 * Read how many passes a block gets (table B.4).
 * @param s (Stuffed*)
 * @return (int)
 */
static int read_passes(Stuffed* s) {
    if (!head_bit(s))
        return 1;
    if (!head_bit(s))
        return 2;
    u32 v = head_bits(s, 2);
    if (v < 3)
        return 3 + (int)v;
    v = head_bits(s, 5);
    return v < 31 ? 6 + (int)v : 37 + (int)head_bits(s, 7);
}

/**
 * Tell how many of the next passes go into one codeword segment (D.4.2, D.6).
 * @param style (int)
 * @param done (int)
 * @param left (int)
 * @return (int)
 */
static int segment_passes(int style, int done, int left) {
    if (style & 4)
        return 1;
    if (style & 1) {
        if (done < 10)
            return MIN(left, 10 - done);
        return MIN(left, (done - 10) % 3 == 0 ? 2 : 1);
    }
    return left;
}

/**
 * Tell whether a codeword segment starts at this pass.
 * @param style (int)
 * @param done (int)
 * @return (bool)
 */
static bool segment_starts(int style, int done) {
    if (style & 4 || !done)
        return true;
    return style & 1 && done >= 10 && (done - 10) % 3 != 1;
}

typedef struct Piece {
    Block* b;
    u32 passes, bytes;
    bool fresh;
} Piece;

typedef VEC(Piece) Pieces;

/**
 * Read the head of a packet for the blocks of one band.
 * @param s (Stuffed*)
 * @param pr (Precinct*)
 * @param style (int)
 * @param layer (int)
 * @param out (Pieces*)
 * @return (void)
 */
static void packet_band(Stuffed* s, Precinct* pr, int style, int layer, Pieces* out) {
    for (int i = 0; i < pr->cw * pr->ch && !s->over; i++) {
        Block* b = &pr->blocks[i];
        int v;
        if (b->included) {
            if (!head_bit(s))
                continue;
        } else {
            if (!tagtree_read(&pr->incl, s, i, layer + 1, &v))
                continue;
            for (int z = 1; !tagtree_read(&pr->zeros, s, i, z, &v) && z < 40 && !s->over;)
                z++;
            b->included    = true;
            b->zero_planes = v;
            b->lblock      = 3;
        }
        int n = read_passes(s);
        while (head_bit(s) && !s->over)
            b->lblock++;
        while (n > 0 && !s->over) {
            int k = segment_passes(style, b->passes, n), width = b->lblock;
            for (int q = k; q > 1; q >>= 1)
                width++;
            if (width > 31)
                return;
            vec_push(out,
                     (Piece){b, (u32)k, head_bits(s, width), segment_starts(style, b->passes)});
            b->passes += k;
            n -= k;
        }
    }
}

/**
 * Read one packet: its head, then the bytes for the blocks. False at the end of the data.
 * @param p (const u8**)
 * @param end (const u8*)
 * @param cod (const Coding*)
 * @param style (int)
 * @param r (Resolution*)
 * @param prec (int)
 * @param layer (int)
 * @return (bool)
 */
static bool read_packet(const u8** p, const u8* end, const Coding* cod, int style, Resolution* r,
                        int prec, int layer) {
    if (*p >= end)
        return false;
    if (cod->sop && end - *p >= 6 && (*p)[0] == 0xFF && (*p)[1] == 0x91)
        *p += 6;
    Stuffed s  = {.p = *p, .end = end};
    Pieces out = {0};
    if (head_bit(&s))
        for (int b = 0; b < r->nbands; b++)
            packet_band(&s, &r->band[b].prec[prec], style, layer, &out);
    if (s.cur == 0xFF && s.p < end)
        s.p++;
    *p = s.p;
    if (cod->eph && end - *p >= 2 && (*p)[0] == 0xFF && (*p)[1] == 0x92)
        *p += 2;
    for (size_t i = 0; i < out.n; i++) {
        Piece q  = out.p[i];
        size_t n = MIN(q.bytes, (size_t)(end - *p));
        buf_put(&q.b->data, *p, n);
        *p += n;

        if (!q.fresh && q.b->segs.n) {
            q.b->segs.p[q.b->segs.n - 2] += q.passes;
            q.b->segs.p[q.b->segs.n - 1] += (u32)n;
        } else {
            vec_push(&q.b->segs, q.passes);
            vec_push(&q.b->segs, (u32)n);
        }
    }
    bool more = !s.over;
    vec_free(&out);
    return more;
}

/**
 * Cut a band into precincts and code blocks (B.6, B.7). False: absurdly many.
 * @param j (Jpx*)
 * @param cod (const Coding*)
 * @param r (const Resolution*)
 * @param b (Band*)
 * @param lowest (bool)
 * @return (bool)
 */
static bool make_precincts(Jpx* j, const Coding* cod, const Resolution* r, Band* b, bool lowest) {
    int shift = lowest ? 0 : 1, px = r->ppx - shift, py = r->ppy - shift;
    int cbw = MIN(cod->cbw, MAX(px, 0)), cbh = MIN(cod->cbh, MAX(py, 0));
    size_t n = (size_t)r->pw * (size_t)r->ph;
    j->blocks += n;
    if (j->blocks > MAX_BLOCKS)
        return false;
    b->prec = xcalloc(n + 1, sizeof *b->prec);
    int ox = r->x0 >> r->ppx, oy = r->y0 >> r->ppy;
    for (size_t i = 0; i < n; i++) {
        Precinct* pr = &b->prec[i];
        i64 cx = ox + (i64)(i % (size_t)r->pw), cy = oy + (i64)(i / (size_t)r->pw);
        int x0 = (int)MAX(cx << MAX(px, 0), b->x0), x1 = (int)MIN((cx + 1) << MAX(px, 0), b->x1),
            y0 = (int)MAX(cy << MAX(py, 0), b->y0), y1 = (int)MIN((cy + 1) << MAX(py, 0), b->y1);
        if (x1 <= x0 || y1 <= y0)
            continue;
        int bx0 = x0 >> cbw, bx1 = ceil_shift(x1, cbw), by0 = y0 >> cbh, by1 = ceil_shift(y1, cbh);
        pr->cw = bx1 - bx0;
        pr->ch = by1 - by0;
        j->blocks += (u64)pr->cw * (u64)pr->ch;
        if (j->blocks > MAX_BLOCKS) {
            pr->cw = pr->ch = 0;
            return false;
        }
        pr->blocks = xcalloc((size_t)pr->cw * (size_t)pr->ch, sizeof *pr->blocks);
        for (int y = 0; y < pr->ch; y++)
            for (int x = 0; x < pr->cw; x++) {
                Block* k = &pr->blocks[y * pr->cw + x];
                k->x0    = MAX((bx0 + x) << cbw, x0);
                k->x1    = MIN((bx0 + x + 1) << cbw, x1);
                k->y0    = MAX((by0 + y) << cbh, y0);
                k->y1    = MIN((by0 + y + 1) << cbh, y1);
            }
        tagtree_init(&pr->incl, pr->cw, pr->ch);
        tagtree_init(&pr->zeros, pr->cw, pr->ch);
    }
    return true;
}

/**
 * Lay out the resolutions and bands of a tile component (B.5).
 * @param j (Jpx*)
 * @param t (TileComp*)
 * @return (bool)
 */
static bool make_resolutions(Jpx* j, TileComp* t) {
    const Coding* c = &t->cod;
    const Quant* q  = &t->qnt;
    t->res          = xcalloc((size_t)c->levels + 1, sizeof *t->res);
    for (int i = 0; i <= c->levels; i++) {
        Resolution* r = &t->res[i];
        int down      = c->levels - i;
        r->x0         = ceil_shift(t->x0, down);
        r->x1         = ceil_shift(t->x1, down);
        r->y0         = ceil_shift(t->y0, down);
        r->y1         = ceil_shift(t->y1, down);
        r->ppx        = c->prec[i] & 15;
        r->ppy        = c->prec[i] >> 4;
        if (i && (!r->ppx || !r->ppy))
            return false;
        r->pw     = r->x1 > r->x0 ? ceil_shift(r->x1, r->ppx) - (r->x0 >> r->ppx) : 0;
        r->ph     = r->y1 > r->y0 ? ceil_shift(r->y1, r->ppy) - (r->y0 >> r->ppy) : 0;
        r->nbands = i ? 3 : 1;
        for (int b = 0; b < r->nbands; b++) {
            Band* n     = &r->band[b];
            n->kind     = i ? b + 1 : 0;
            int nb      = i ? down + 1 : down;
            i64 xo      = n->kind & 1 && nb ? (i64)1 << (nb - 1) : 0,
                yo      = n->kind & 2 && nb ? (i64)1 << (nb - 1) : 0;
            n->x0       = ceil_shift(t->x0 - xo, nb);
            n->x1       = ceil_shift(t->x1 - xo, nb);
            n->y0       = ceil_shift(t->y0 - yo, nb);
            n->y1       = ceil_shift(t->y1 - yo, nb);
            int k       = i ? 3 * (i - 1) + b + 1 : 0;
            u16 step    = q->style == 1 ? q->step[0] : k < q->n ? q->step[k] : 0;
            n->exponent = step >> 11;
            n->mantissa = step & 2047;
            if (q->style == 1)
                n->exponent -= i ? i - 1 : 0;
            if (!make_precincts(j, c, r, n, !i))
                return false;
        }
    }
    return true;
}

/**
 * Free what a tile component holds.
 * @param t (TileComp*)
 * @return (void)
 */
static void tilecomp_free(TileComp* t) {
    for (int i = 0; t->res && i <= t->cod.levels; i++)
        for (int b = 0; b < t->res[i].nbands; b++) {
            Precinct* p = t->res[i].band[b].prec;
            for (int k = 0; p && k < t->res[i].pw * t->res[i].ph; k++) {
                for (int m = 0; p[k].blocks && m < p[k].cw * p[k].ch; m++) {
                    vec_free(&p[k].blocks[m].segs);
                    buf_free(&p[k].blocks[m].data);
                }
                free(p[k].blocks);
                free(p[k].incl.node);
                free(p[k].zeros.node);
            }
            free(p);
        }
    free(t->res);
    free(t->px);
}

typedef struct Walk {
    Jpx* j;
    TileComp* tc;
    const Coding* cod;
    const u8 *p, *end;
    int max_res;
} Walk;

/**
 * Read the packet of a layer, resolution, component and precinct. False: stop.
 * @param w (Walk*)
 * @param layer (int)
 * @param res (int)
 * @param comp (int)
 * @param prec (int)
 * @return (bool)
 */
static bool walk_packet(Walk* w, int layer, int res, int comp, int prec) {
    TileComp* t = &w->tc[comp];
    if (res > t->cod.levels || prec >= t->res[res].pw * t->res[res].ph)
        return true;
    return read_packet(&w->p, w->end, w->cod, t->cod.cbstyle, &t->res[res], prec, layer);
}

/**
 * Walk by layer and resolution, in either order.
 * @param w (Walk*)
 * @param layer_first (bool)
 * @return (void)
 */
static void walk_lr(Walk* w, bool layer_first) {
    int na = layer_first ? w->cod->layers : w->max_res + 1,
        nb = layer_first ? w->max_res + 1 : w->cod->layers;
    for (int a = 0; a < na; a++)
        for (int b = 0; b < nb; b++)
            for (int c = 0; c < w->j->ncomp; c++) {
                int res = layer_first ? b : a, layer = layer_first ? a : b;
                TileComp* t = &w->tc[c];
                int n       = res <= t->cod.levels ? t->res[res].pw * t->res[res].ph : 0;
                for (int k = 0; k < n; k++)
                    if (!walk_packet(w, layer, res, c, k))
                        return;
            }
}

/**
 * Read all layers of the precinct whose corner is at x, y in the grid of the picture, if any.
 * @param w (Walk*)
 * @param c (int)
 * @param res (int)
 * @param x (i64)
 * @param y (i64)
 * @param first (const TileComp*)
 * @return (bool)
 */
static bool walk_position(Walk* w, int c, int res, i64 x, i64 y, const TileComp* first) {
    TileComp* t = &w->tc[c];
    if (res > t->cod.levels)
        return true;
    const Resolution* r = &t->res[res];
    int down            = t->cod.levels - res;
    i64 dx = (i64)w->j->comp[c].dx << MIN(down, 31), dy = (i64)w->j->comp[c].dy << MIN(down, 31);
    if (!r->pw || !r->ph)
        return true;
    bool at_x = x % (dx << r->ppx) == 0 ||
                (x == first->x0 && ((i64)r->x0 << down) % ((i64)1 << (r->ppx + down))),
         at_y = y % (dy << r->ppy) == 0 ||
                (y == first->y0 && ((i64)r->y0 << down) % ((i64)1 << (r->ppy + down)));
    if (!at_x || !at_y)
        return true;
    int px = (int)(ceil_div(x, dx) >> r->ppx) - (r->x0 >> r->ppx),
        py = (int)(ceil_div(y, dy) >> r->ppy) - (r->y0 >> r->ppy);
    if (px < 0 || py < 0 || px >= r->pw || py >= r->ph)
        return true;
    for (int l = 0; l < w->cod->layers; l++)
        if (!walk_packet(w, l, res, c, py * r->pw + px))
            return false;
    return true;
}

/**
 * Return the next multiple of step after v.
 * @param v (i64)
 * @param step (i64)
 * @return (i64)
 */
static i64 next_multiple(i64 v, i64 step) { return (v / step + 1) * step; }

/**
 * Find the finest grid of precinct corners among components [c0, c1) and resolutions [r0, r1).
 * @param w (const Walk*)
 * @param c0 (int)
 * @param c1 (int)
 * @param r0 (int)
 * @param r1 (int)
 * @param sx (i64*)
 * @param sy (i64*)
 * @return (void)
 */
static void position_step(const Walk* w, int c0, int c1, int r0, int r1, i64* sx, i64* sy) {
    *sx = *sy = (i64)1 << 40;
    for (int c = c0; c < c1; c++)
        for (int r = r0; r < r1 && r <= w->tc[c].cod.levels; r++) {
            int down = w->tc[c].cod.levels - r;
            *sx      = MIN(*sx, (i64)w->j->comp[c].dx << (w->tc[c].res[r].ppx + down));
            *sy      = MIN(*sy, (i64)w->j->comp[c].dy << (w->tc[c].res[r].ppy + down));
        }
}

/**
 * Walk by position. order 2: resolution first, 3: position first, 4: component first.
 * @param w (Walk*)
 * @param order (int)
 * @param area (const TileComp*)
 * @return (void)
 */
static void walk_position_orders(Walk* w, int order, const TileComp* area) {
    int nc = w->j->ncomp, nr = w->max_res + 1;
    int outer = order == 2 ? nr : order == 4 ? nc : 1;
    for (int o = 0; o < outer; o++) {
        int c0 = order == 4 ? o : 0, c1 = order == 4 ? o + 1 : nc, r0 = order == 2 ? o : 0,
            r1 = order == 2 ? o + 1 : nr;
        i64 sx, sy;
        position_step(w, c0, c1, r0, r1, &sx, &sy);
        for (i64 y = area->y0; y < area->y1; y = next_multiple(y, sy))
            for (i64 x = area->x0; x < area->x1; x = next_multiple(x, sx)) {
                if (now_ms() > w->j->stop)
                    return;
                for (int c = c0; c < c1; c++)
                    for (int r = r0; r < r1; r++)
                        if (!walk_position(w, c, r, x, y, area))
                            return;
            }
    }
}

enum { SIG = 1, VISITED = 2, REFINED = 4, NEGATIVE = 8 };

enum { CX_RUN = 17, CX_UNIFORM = 18 };

typedef struct Tier1 {
    Mq m;
    Stuffed raw;
    bool bypass, causal;
    MqCx cx[19];
    int w, h, kind;
    u8* f;
    u32* v;
} Tier1;

/**
 * Choose the context for significance (table D.1).
 * @param kind (int)
 * @param h (int)
 * @param v (int)
 * @param d (int)
 * @return (int)
 */
static int sig_context(int kind, int h, int v, int d) {
    if (kind == 1) {
        int t = h;
        h     = v;
        v     = t;
    }
    if (kind == 3) {
        int hv = h + v;
        if (d >= 3)
            return 8;
        if (d == 2)
            return hv ? 7 : 6;
        if (d == 1)
            return hv >= 2 ? 5 : hv ? 4 : 3;
        return MIN(hv, 2);
    }
    if (h == 2)
        return 8;
    if (h == 1)
        return v ? 7 : d ? 6 : 5;
    if (v)
        return v == 2 ? 4 : 3;
    return MIN(d, 2);
}

#define BELOW(t, f, y, k) ((t)->causal && ((y) & 3) == 3 ? 0 : (f)[(t)->w + 2 + (k)])

/**
 * Get the context of significance at f, row y of the block.
 * @param t (const Tier1*)
 * @param f (const u8*)
 * @param y (int)
 * @return (int)
 */
static int neighbours(const Tier1* t, const u8* f, int y) {
    int s = t->w + 2;
    int h = (f[-1] & SIG) + (f[1] & SIG), v = (f[-s] & SIG) + (BELOW(t, f, y, 0) & SIG),
        d = (f[-s - 1] & SIG) + (f[-s + 1] & SIG) + (BELOW(t, f, y, -1) & SIG) +
            (BELOW(t, f, y, 1) & SIG);
    return sig_context(t->kind, h, v, d);
}

/**
 * Get what a neighbour adds to the sign: 1, -1 or 0.
 * @param f (int)
 * @return (int)
 */
static int sign_of(int f) { return !(f & SIG) ? 0 : f & NEGATIVE ? -1 : 1; }

/**
 * Decode the sign of a coefficient that became significant (D.3.2).
 * @param t (Tier1*)
 * @param f (u8*)
 * @param y (int)
 * @return (void)
 */
static void read_sign(Tier1* t, u8* f, int y) {
    static const u8 cx[3][3] = {{13, 12, 11}, {10, 9, 10}, {11, 12, 13}};
    int s                    = t->w + 2, neg;
    int h                    = CLAMP(sign_of(f[-1]) + sign_of(f[1]), -1, 1),
        v                    = CLAMP(sign_of(f[-s]) + sign_of(BELOW(t, f, y, 0)), -1, 1);
    if (t->bypass)
        neg = head_bit(&t->raw);
    else
        neg = mq_bit(&t->m, &t->cx[cx[h + 1][v + 1]]) ^ (h < 0 || (!h && v < 0));
    *f |= (u8)(SIG | (neg ? NEGATIVE : 0));
}

/**
 * Significance propagation pass (D.3.1).
 * @param t (Tier1*)
 * @param bit (u32)
 * @return (void)
 */
static void pass_significance(Tier1* t, u32 bit) {
    for (int y0 = 0; y0 < t->h; y0 += 4)
        for (int x = 0; x < t->w; x++)
            for (int y = y0; y < MIN(y0 + 4, t->h); y++) {
                u8* f = t->f + (y + 1) * (t->w + 2) + x + 1;
                int c = *f & SIG ? 0 : neighbours(t, f, y);
                if (!c)
                    continue;
                if (t->bypass ? head_bit(&t->raw) : mq_bit(&t->m, &t->cx[c])) {
                    read_sign(t, f, y);
                    t->v[y * t->w + x] = bit | bit >> 1;
                }
                *f |= VISITED;
            }
}

/**
 * Magnitude refinement pass (D.3.3).
 * @param t (Tier1*)
 * @param bit (u32)
 * @return (void)
 */
static void pass_refinement(Tier1* t, u32 bit) {
    for (int y0 = 0; y0 < t->h; y0 += 4)
        for (int x = 0; x < t->w; x++)
            for (int y = y0; y < MIN(y0 + 4, t->h); y++) {
                u8* f = t->f + (y + 1) * (t->w + 2) + x + 1;
                if ((*f & (SIG | VISITED)) != SIG)
                    continue;
                int one;
                if (t->bypass)
                    one = head_bit(&t->raw);
                else
                    one = mq_bit(&t->m, &t->cx[*f & REFINED ? 16 : neighbours(t, f, y) ? 15 : 14]);
                u32* v = &t->v[y * t->w + x];
                *v     = (*v & ~(bit | (bit - 1))) | (one ? bit : 0) | bit >> 1;
                *f |= REFINED;
            }
}

/**
 * Cleanup pass (D.3.4).
 * @param t (Tier1*)
 * @param bit (u32)
 * @return (void)
 */
static void pass_cleanup(Tier1* t, u32 bit) {
    int s = t->w + 2;
    for (int y0 = 0; y0 < t->h; y0 += 4)
        for (int x = 0; x < t->w; x++) {
            int y = y0, end = MIN(y0 + 4, t->h);
            bool hit = false;
            u8* f    = t->f + (y + 1) * s + x + 1;
            if (end - y0 == 4) {
                bool quiet = true;
                for (int k = 0; k < 4 && quiet; k++)
                    quiet = !(f[k * s] & (SIG | VISITED)) && !neighbours(t, f + k * s, y0 + k);
                if (quiet) {
                    if (!mq_bit(&t->m, &t->cx[CX_RUN]))
                        continue;
                    y = mq_bit(&t->m, &t->cx[CX_UNIFORM]) << 1;
                    y |= mq_bit(&t->m, &t->cx[CX_UNIFORM]);
                    y += y0;
                    hit = true;
                }
            }
            for (; y < end; y++) {
                f = t->f + (y + 1) * s + x + 1;
                if (!hit && (*f & (SIG | VISITED)))
                    continue;
                if (hit || mq_bit(&t->m, &t->cx[neighbours(t, f, y)])) {
                    read_sign(t, f, y);
                    t->v[y * t->w + x] = bit | bit >> 1;
                }
                hit = false;
            }
        }
    for (int i = 0; i < s * (t->h + 2); i++)
        t->f[i] &= (u8)~VISITED;
}

/**
 * Set the contexts to where every block starts (table D.7).
 * @param t (Tier1*)
 * @return (void)
 */
static void reset_contexts(Tier1* t) {
    memset(t->cx, 0, sizeof t->cx);
    t->cx[0]          = 4 << 1;
    t->cx[CX_RUN]     = 3 << 1;
    t->cx[CX_UNIFORM] = 46 << 1;
}

/**
 * Decode the passes of a block into magnitudes, with one more bit for the half.
 * @param t (Tier1*)
 * @param b (const Block*)
 * @param planes (int)
 * @param style (int)
 * @return (void)
 */
static void decode_block(Tier1* t, const Block* b, int planes, int style) {
    int bp = planes - 1 - b->zero_planes, pass = 2, done = 0;
    size_t at = 0;
    reset_contexts(t);
    if (bp > 30)
        return;
    for (size_t i = 0; i + 1 < b->segs.n; i += 2) {
        size_t n    = MIN(b->segs.p[i + 1], b->data.n - at);
        const u8* p = (const u8*)b->data.p + at;
        t->bypass   = style & 1 && done >= 10 && pass != 2;
        if (t->bypass)
            t->raw = (Stuffed){.p = p, .end = p + n};
        else
            mq_init(&t->m, p, n);
        for (u32 k = 0; k < b->segs.p[i] && bp >= 0; k++, done++) {
            u32 bit = 2u << bp;
            if (bp >= 30)
                return;
            if (pass == 0)
                pass_significance(t, bit);
            else if (pass == 1)
                pass_refinement(t, bit);
            else {
                pass_cleanup(t, bit);
                if (style & 32 && t->m.p)
                    for (int q = 0; q < 4; q++)
                        mq_bit(&t->m, &t->cx[CX_UNIFORM]);
            }
            if (style & 2)
                reset_contexts(t);
            if (++pass == 3) {
                pass = 0;
                bp--;
            }
        }
        at += n;
    }
}

/**
 * Decode a block and put its coefficients at their place in the component.
 * @param j (const Jpx*)
 * @param t (const TileComp*)
 * @param r (const Resolution*)
 * @param n (const Band*)
 * @param b (const Block*)
 * @param bits (int)
 * @param c (Tier1*)
 * @return (void)
 */
static void place_block(const Jpx* j, const TileComp* t, const Resolution* r, const Band* n,
                        const Block* b, int bits, Tier1* c) {
    int w = b->x1 - b->x0, h = b->y1 - b->y0;
    if (!b->segs.n || now_ms() > j->stop)
        return;
    c->w      = w;
    c->h      = h;
    c->kind   = n->kind;
    c->causal = t->cod.cbstyle & 8;
    memset(c->f, 0, (size_t)(w + 2) * (size_t)(h + 2));
    memset(c->v, 0, (size_t)w * (size_t)h * sizeof *c->v);
    decode_block(c, b, t->qnt.guard + n->exponent - 1, t->cod.cbstyle);
    f32 step = 0.5f;
    if (t->cod.transform == 0) {
        static const int gain[] = {0, 1, 1, 2};
        step = 0.5f * ldexpf(1.f + (f32)n->mantissa / 2048.f, bits + gain[n->kind] - n->exponent);
    }

    const Resolution* lower = n->kind ? r - 1 : NULL;
    int ox = n->kind & 1 ? lower->x1 - lower->x0 : 0, oy = n->kind & 2 ? lower->y1 - lower->y0 : 0,
        stride = t->x1 - t->x0;
    for (int y = 0; y < h; y++) {
        f32* o = t->px + (size_t)(oy + b->y0 - n->y0 + y) * (size_t)stride + ox + b->x0 - n->x0;
        const u8* f  = c->f + (y + 1) * (w + 2) + 1;
        const u32* v = c->v + (size_t)y * (size_t)w;
        for (int x = 0; x < w; x++) {
            f32 m = t->cod.transform ? (f32)(v[x] >> 1) : (f32)v[x] * step;
            o[x]  = f[x] & NEGATIVE ? -m : m;
        }
    }
}

/**
 * Return the first place from i on that is even (high: odd) on a line that starts at an odd one.
 * @param i (int)
 * @param odd (bool)
 * @param high (bool)
 * @return (int)
 */
static int first(int i, bool odd, bool high) { return i + ((i + odd + high) & 1); }

/**
 * Take away a multiple of the two neighbours from every second sample.
 * @param x (f32*)
 * @param from (int)
 * @param to (int)
 * @param by (f32)
 * @return (void)
 */
static void lift(f32* x, int from, int to, f32 by) {
    for (int i = from; i <= to; i += 2)
        x[i] -= by * (x[i - 1] + x[i + 1]);
}

/**
 * Undo one level along a line of n samples that starts at an odd place when odd. tmp: n + 8.
 * @param line (f32*)
 * @param tmp (f32*)
 * @param n (int)
 * @param odd (bool)
 * @param reversible (bool)
 * @return (void)
 */
static void unlift(f32* line, f32* tmp, int n, bool odd, bool reversible) {
    int nl = (n + !odd) / 2;
    f32* x = tmp + 4;
    if (n == 1) {
        if (odd)
            line[0] = reversible ? floorf(line[0] / 2) : line[0] / 2;
        return;
    }
    for (int i = 0; i < nl; i++)
        x[2 * i + odd] = line[i];
    for (int i = 0; i < n - nl; i++)
        x[2 * i + !odd] = line[nl + i];
#define MIRROR()                                                                                   \
    for (int i = 1; i <= 4; i++) {                                                                 \
        int l = i % (2 * (n - 1)), r = (n - 1 - i) % (2 * (n - 1));                                \
        r            = r < 0 ? -r : r;                                                             \
        x[-i]        = x[l > n - 1 ? 2 * (n - 1) - l : l];                                         \
        x[n - 1 + i] = x[r > n - 1 ? 2 * (n - 1) - r : r];                                         \
    }
    MIRROR()
    if (reversible) {
        for (int i = first(-1, odd, 0); i <= n; i += 2)
            x[i] -= floorf((x[i - 1] + x[i + 1] + 2) / 4);
        for (int i = first(0, odd, 1); i < n; i += 2)
            x[i] += floorf((x[i - 1] + x[i + 1]) / 2);
    } else {
        const f32 k = 1.230174104914001f;
        for (int i = first(-4, odd, 0); i < n + 4; i += 2)
            x[i] *= k;
        for (int i = first(-4, odd, 1); i < n + 4; i += 2)
            x[i] /= k;
        lift(x, first(-3, odd, 0), n + 2, 0.443506852043971f);
        lift(x, first(-2, odd, 1), n + 1, 0.882911075530934f);
        lift(x, first(-1, odd, 0), n, -0.052980118572961f);
        lift(x, first(0, odd, 1), n - 1, -1.586134342059924f);
    }
#undef MIRROR
    memcpy(line, x, (size_t)n * sizeof *line);
}

enum { COLUMNS = 16 };

/**
 * Undo all levels of a tile component in place.
 * @param j (const Jpx*)
 * @param t (TileComp*)
 * @return (void)
 */
static void inverse_wavelet(const Jpx* j, TileComp* t) {
    int stride = t->x1 - t->x0, most = MAX(stride, t->y1 - t->y0);
    f32 *tmp = xcalloc((size_t)most + 16, sizeof *tmp),
        *col = xcalloc((size_t)most * COLUMNS + 16, sizeof *col);
    bool rev = t->cod.transform;
    for (int i = 1; i <= t->cod.levels && now_ms() < j->stop; i++) {
        const Resolution* r = &t->res[i];
        int w = r->x1 - r->x0, h = r->y1 - r->y0;
        if (w <= 0 || h <= 0)
            continue;
        for (int y = 0; y < h; y++)
            unlift(t->px + (size_t)y * (size_t)stride, tmp, w, r->x0 & 1, rev);
        for (int x = 0; x < w; x += COLUMNS) {
            int n = MIN(COLUMNS, w - x);
            for (int y = 0; y < h; y++)
                for (int k = 0; k < n; k++)
                    col[k * h + y] = t->px[(size_t)y * (size_t)stride + (size_t)(x + k)];
            for (int k = 0; k < n; k++)
                unlift(col + k * h, tmp, h, r->y0 & 1, rev);
            for (int y = 0; y < h; y++)
                for (int k = 0; k < n; k++)
                    t->px[(size_t)y * (size_t)stride + (size_t)(x + k)] = col[k * h + y];
        }
    }
    free(tmp);
    free(col);
}

/**
 * Undo the colour transform of the first three components (annex G).
 * @param t (TileComp*)
 * @return (void)
 */
static void inverse_colors(TileComp* t) {
    size_t n = (size_t)(t[0].x1 - t[0].x0) * (size_t)(t[0].y1 - t[0].y0);
    for (size_t i = 0; i < n; i++) {
        f32 y = t[0].px[i], u = t[1].px[i], v = t[2].px[i];
        if (t[0].cod.transform) {
            f32 g      = y - floorf((u + v) / 4);
            t[0].px[i] = v + g;
            t[1].px[i] = g;
            t[2].px[i] = u + g;
        } else {
            t[0].px[i] = y + 1.402f * v;
            t[1].px[i] = y - 0.344136f * u - 0.714136f * v;
            t[2].px[i] = y + 1.772f * u;
        }
    }
}

/**
 * Decode the blocks of a component and join its bands.
 * @param j (const Jpx*)
 * @param t (TileComp*)
 * @param bits (int)
 * @return (void)
 */
static void reconstruct(const Jpx* j, TileComp* t, int bits) {
    t->px   = xcalloc((size_t)(t->x1 - t->x0) * (size_t)(t->y1 - t->y0) + 1, sizeof *t->px);
    Tier1 c = {.f = xcalloc(8192, 1), .v = xcalloc(4096, sizeof *c.v)};
    for (int i = 0; i <= t->cod.levels; i++) {
        const Resolution* r = &t->res[i];
        for (int b = 0; b < r->nbands; b++)
            for (int k = 0; k < r->pw * r->ph; k++) {
                const Precinct* p = &r->band[b].prec[k];
                for (int m = 0; m < p->cw * p->ch; m++)
                    place_block(j, t, r, &r->band[b], &p->blocks[m], bits, &c);
            }
    }
    free(c.f);
    free(c.v);
    inverse_wavelet(j, t);
}

/**
 * Copy a finished tile component into the plane of the picture.
 * @param j (Jpx*)
 * @param t (const TileComp*)
 * @param c (int)
 * @return (void)
 */
static void store(Jpx* j, const TileComp* t, int c) {
    int px0 = (int)ceil_div(j->x0, j->comp[c].dx), py0 = (int)ceil_div(j->y0, j->comp[c].dy),
        w     = t->x1 - t->x0;
    f32 shift = j->comp[c].sign ? 0 : ldexpf(1, j->comp[c].bits - 1);
    for (int y = t->y0; y < t->y1; y++)
        for (int x = t->x0; x < t->x1; x++)
            j->plane[c][(size_t)(y - py0) * (size_t)j->cw[c] + (size_t)(x - px0)] = (i32)lrintf(
                CLAMP(t->px[(size_t)(y - t->y0) * (size_t)w + (size_t)(x - t->x0)] + shift, -2e9f,
                      2e9f));
}

/**
 * Decode one tile from the bytes collected for it.
 * @param j (Jpx*)
 * @param index (int)
 * @return (void)
 */
static void decode_tile(Jpx* j, int index) {
    Tile* t = &j->tile[index];
    int p = index % j->ntx, q = index / j->ntx;
    TileComp area          = {.x0 = MAX(j->tx0 + p * j->tw, j->x0),
                              .y0 = MAX(j->ty0 + q * j->th, j->y0),
                              .x1 = (int)MIN(j->tx0 + (i64)(p + 1) * j->tw, j->x1),
                              .y1 = (int)MIN(j->ty0 + (i64)(q + 1) * j->th, j->y1)},
             tc[MAX_COMPS] = {0};
    Walk w                 = {

        .j = j, .tc = tc, .cod = &t->cod, .p = (u8*)t->data.p, .end = (u8*)t->data.p + t->data.n};
    bool ok   = true;
    j->blocks = 0;
    for (int c = 0; c < j->ncomp; c++) {
        tc[c].x0  = (int)ceil_div(area.x0, j->comp[c].dx);
        tc[c].x1  = (int)ceil_div(area.x1, j->comp[c].dx);
        tc[c].y0  = (int)ceil_div(area.y0, j->comp[c].dy);
        tc[c].y1  = (int)ceil_div(area.y1, j->comp[c].dy);
        tc[c].cod = t->has_coc[c] ? t->coc[c] : t->cod;
        tc[c].qnt = t->has_qcc[c] ? t->qcc[c] : t->qcd;
        w.max_res = MAX(w.max_res, tc[c].cod.levels);
        ok        = ok && make_resolutions(j, &tc[c]);
    }
    if (ok) {
        if (t->cod.order <= 1)
            walk_lr(&w, t->cod.order == 0);
        else
            walk_position_orders(&w, t->cod.order, &area);
        for (int c = 0; c < j->ncomp; c++)
            reconstruct(j, &tc[c], j->comp[c].bits);
        if (t->cod.mct && j->ncomp >= 3 && tc[0].x1 - tc[0].x0 == tc[1].x1 - tc[1].x0 &&
            tc[0].x1 - tc[0].x0 == tc[2].x1 - tc[2].x0 &&
            tc[0].y1 - tc[0].y0 == tc[1].y1 - tc[1].y0 &&
            tc[0].y1 - tc[0].y0 == tc[2].y1 - tc[2].y0)
            inverse_colors(tc);
        for (int c = 0; c < j->ncomp; c++)
            store(j, &tc[c], c);
    }
    for (int c = 0; c < j->ncomp; c++)
        tilecomp_free(&tc[c]);
}

/**
 * Read a tile part from its SOT on; false at the end or when damaged.
 * @param j (Jpx*)
 * @return (bool)
 */
static bool read_tile_part(Jpx* j) {
    const u8* start = j->p - 2;
    const u8* p     = j->p;
    rd(&p, j->end, 2);
    u32 index = rd(&p, j->end, 2), length = rd(&p, j->end, 4);
    rd(&p, j->end, 2);
    const u8* stop = length >= 12 && length <= (size_t)(j->end - start) ? start + length : j->end;
    if (index >= (u32)(j->ntx * j->nty))
        return false;
    Tile* t = &j->tile[index];
    if (!t->seen) {
        *t      = j->def;
        t->seen = true;
    }
    while (stop - p >= 4) {
        int m = (int)rd(&p, stop, 2);
        if (m == 0xFF93) {
            buf_put(&t->data, p, (size_t)(stop - p));
            break;
        }
        const u8* q = p;
        u32 n       = rd(&q, stop, 2);
        if (m >> 8 != 0xFF || n < 2 || n > (size_t)(stop - p) ||
            !read_marker(j, t, m & 255, q, p + n))
            return false;
        p += n;
    }
    j->p = stop;
    return true;
}

/**
 * Decode a codestream into the planes.
 * @param j (Jpx*)
 * @return (bool)
 */
static bool read_codestream(Jpx* j) {
    if (rd(&j->p, j->end, 2) != 0xFF4F)
        return false;
    bool sized = false;
    while (j->end - j->p >= 4) {
        int m = (int)rd(&j->p, j->end, 2);
        if (m == 0xFFD9)
            break;
        if (m == 0xFF90) {
            if (!sized || !read_tile_part(j))
                break;
            continue;
        }
        const u8* q = j->p;
        u32 n       = rd(&q, j->end, 2);
        if (m >> 8 != 0xFF || n < 2 || n > (size_t)(j->end - j->p))
            break;
        if (m == 0xFF51) {
            if (sized || !(sized = read_siz(j, q, j->p + n)))
                return false;
        } else if (!read_marker(j, &j->def, m & 255, q, j->p + n))
            return false;
        j->p += n;
    }
    for (int i = 0; sized && i < j->ntx * j->nty; i++)
        if (j->tile[i].seen)
            decode_tile(j, i);
    return sized;
}

typedef struct Palette {
    int n, cols;
    u8 v[1024][4];
} Palette;

/**
 * Read a palette box; one with numbers of more than 32 bits is ignored.
 * @param p (const u8*)
 * @param end (const u8*)
 * @param pal (Palette*)
 * @return (void)
 */
static void read_palette(const u8* p, const u8* end, Palette* pal) {
    int n = (int)rd(&p, end, 2), cols = (int)rd(&p, end, 1), bits[256];
    pal->cols = MIN(cols, 4);
    pal->n    = MIN(n, 1024);
    for (int i = 0; i < cols; i++) {
        bits[i] = (int)(rd(&p, end, 1) & 127) + 1;
        if (bits[i] > 32)
            pal->n = 0;
    }
    for (int i = 0; i < pal->n; i++)
        for (int c = 0; c < cols; c++) {
            u32 v = rd(&p, end, (bits[c] + 7) / 8);
            if (c < 4)
                pal->v[i][c] =
                    (u8)(bits[c] > 8 ? v >> (bits[c] - 8) : v * 255 / ((1u << bits[c]) - 1));
        }
}

/**
 * Find the codestream in the boxes from p on, noting colour space and palette.
 * @param j (Jpx*)
 * @param p (const u8*)
 * @param end (const u8*)
 * @param depth (int)
 * @param space (int*)
 * @param pal (Palette*)
 * @return (void)
 */
static void read_boxes(Jpx* j, const u8* p, const u8* end, int depth, int* space, Palette* pal) {
    while (end - p >= 8) {
        const u8* start = p;
        u64 n           = rd(&p, end, 4);
        u32 type        = rd(&p, end, 4);
        if (n == 1) {
            n = (u64)rd(&p, end, 4) << 32;
            n |= rd(&p, end, 4);
        }
        const u8* stop = !n || n > (u64)(end - start) ? end : start + n;
        if (stop < p)
            return;
        if (type == 0x6A703263) {
            j->p   = p;
            j->end = stop;
            return;
        }
        if (type == 0x6A703268 && !depth)
            read_boxes(j, p, stop, 1, space, pal);
        else if (type == 0x636F6C72 && !*space && stop - p >= 7 && p[0] == 1)
            *space = (int)((u32)p[3] << 24 | (u32)p[4] << 16 | (u32)p[5] << 8 | p[6]);
        else if (type == 0x70636C72)
            read_palette(p, stop, pal);
        p = stop;
    }
}

/**
 * Turn the planes into bytes, stretching smaller components over the picture.
 * @param j (const Jpx*)
 * @param pal (const Palette*)
 * @param out (JpxImage*)
 * @return (void)
 */
static void interleave(const Jpx* j, const Palette* pal, JpxImage* out) {
    bool mapped = pal->n && j->ncomp == 1;
    out->w      = j->w;
    out->h      = j->h;
    out->n      = mapped ? pal->cols : j->ncomp;
    out->px     = xmalloc((size_t)j->w * (size_t)j->h * (size_t)out->n + 1);
    u8* o       = out->px;
    for (int y = 0; y < j->h; y++)
        for (int x = 0; x < j->w; x++)
            for (int c = 0; c < j->ncomp; c++) {
                int sx = MIN(x / j->comp[c].dx, j->cw[c] - 1),
                    sy = MIN(y / j->comp[c].dy, j->ch[c] - 1), b = j->comp[c].bits;
                i64 v = j->cw[c] > 0 && j->ch[c] > 0
                            ? j->plane[c][(size_t)sy * (size_t)j->cw[c] + (size_t)sx]
                            : 0;
                if (j->comp[c].sign)
                    v += (i64)1 << (b - 1);
                if (mapped) {
                    memcpy(o, pal->v[CLAMP(v, 0, pal->n - 1)], (size_t)pal->cols);
                    o += pal->cols;
                    continue;
                }
                v    = CLAMP(v, 0, ((i64)1 << b) - 1);
                *o++ = (u8)(b > 8 ? v >> (b - 8) : b == 8 ? v : v * 255 / ((1 << b) - 1));
            }
}

/**
 * Decode a JP2 file or a bare codestream; the caller frees out->px.
 * @param in (Str)
 * @param out (JpxImage*)
 * @return (bool)
 */
bool jpx_decode(Str in, JpxImage* out) {
    *out         = (JpxImage){0};
    Jpx* j       = xcalloc(1, sizeof *j);
    Palette* pal = xcalloc(1, sizeof *pal);
    j->p         = (const u8*)in.p;
    j->end       = j->p + in.n;
    j->stop      = now_ms() + PAGE_LIMIT_MS / 2;
    if (in.n > 12 && j->p[0] == 0)
        read_boxes(j, j->p, j->end, 0, &out->space, pal);
    bool ok = read_codestream(j);
    if (ok)
        interleave(j, pal, out);
    for (int c = 0; c < MAX_COMPS; c++)
        free(j->plane[c]);
    for (int i = 0; j->tile && i < j->ntx * j->nty; i++)
        buf_free(&j->tile[i].data);
    free(j->tile);
    free(pal);
    free(j);
    return ok;
}
