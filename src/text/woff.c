#include "internal.h"
#include "image.h"

#define MAX_SFNT (128u << 20)

/**
 * Append a big-endian u16.
 * @param b (Buf*)
 * @param v (u32)
 * @return (void)
 */
static void put16(Buf* b, u32 v) {
    u8 c[2] = {(u8)(v >> 8), (u8)v};
    buf_put(b, c, 2);
}

/**
 * Append a big-endian u32.
 * @param b (Buf*)
 * @param v (u32)
 * @return (void)
 */
static void put32(Buf* b, u32 v) {
    put16(b, v >> 16);
    put16(b, v & 0xFFFF);
}

/**
 * Overwrite four bytes at an offset with a big-endian u32.
 * @param b (Buf*)
 * @param at (size_t)
 * @param v (u32)
 * @return (void)
 */
static void set32(Buf* b, size_t at, u32 v) {
    u8 c[4] = {(u8)(v >> 24), (u8)(v >> 16), (u8)(v >> 8), (u8)v};
    memcpy(b->p + at, c, 4);
}

/**
 * Pad with zeros to a multiple of four bytes.
 * @param b (Buf*)
 * @return (void)
 */
static void pad4(Buf* b) {
    while (b->n & 3)
        buf_putc(b, 0);
}

/**
 * Append an sfnt header for n tables.
 * @param out (Buf*)
 * @param flavor (u32)
 * @param n (u32)
 * @return (void)
 */
static void put_header(Buf* out, u32 flavor, u32 n) {
    put32(out, flavor);
    put16(out, n);
    u32 e = 0;
    while ((2u << e) <= n)
        e++;
    put16(out, 16u << e), put16(out, e), put16(out, n * 16 - (16u << e));
}

/**
 * Append the sfnt in a WOFF 1.0 file; false when it is invalid.
 * @param t (Tab)
 * @param out (Buf*)
 * @return (bool)
 */
static bool woff1(Tab t, Buf* out) {
    u32 n = t16(t, 12);
    if (!n || 44 + 20 * (u64)n > t.n)
        return false;
    put_header(out, t32(t, 4), n);
    size_t dir = out->n;
    for (u32 i = 0; i < n * 4; i++)
        put32(out, 0);
    for (u32 i = 0; i < n; i++) {
        u64 e   = 44 + 20 * (u64)i;
        u32 off = t32(t, e + 4), comp = t32(t, e + 8), orig = t32(t, e + 12);
        Tab d = tcut(t, off, comp);
        if ((comp && !d.p) || comp > orig || out->n + (u64)orig > MAX_SFNT)
            return false;
        pad4(out);
        size_t at = out->n;
        if (comp == orig)
            buf_put(out, d.p, d.n);
        else {
            Buf tmp = {0};
            bool ok = inflate_zlib(str_n((const char*)d.p, d.n), &tmp, orig) && tmp.n == orig;
            if (ok)
                buf_put(out, tmp.p, tmp.n);
            buf_free(&tmp);
            if (!ok)
                return false;
        }
        set32(out, dir + 16 * i, t32(t, e));
        set32(out, dir + 16 * i + 4, t32(t, e + 16));
        set32(out, dir + 16 * i + 8, (u32)at);
        set32(out, dir + 16 * i + 12, orig);
    }
    pad4(out);
    return true;
}

typedef struct Rd {
    Tab t;
    u32 o;
    bool bad;
} Rd;

/**
 * Read a byte; past the end it returns 0 and sets bad.
 * @param r (Rd*)
 * @return (u8)
 */
static u8 r8(Rd* r) {
    if (r->o >= r->t.n) {
        r->bad = true;
        return 0;
    }
    return r->t.p[r->o++];
}

/**
 * Read a big-endian u16.
 * @param r (Rd*)
 * @return (u16)
 */
static u16 r16(Rd* r) {
    u16 a = r8(r);
    return (u16)(a << 8 | r8(r));
}

/**
 * Read a big-endian u32.
 * @param r (Rd*)
 * @return (u32)
 */
static u32 r32(Rd* r) {
    u32 a = r16(r);
    return a << 16 | r16(r);
}

/**
 * Read a UIntBase128 number; sets bad when malformed.
 * @param r (Rd*)
 * @return (u32)
 */
static u32 r128(Rd* r) {
    u32 v = 0;
    for (int i = 0; i < 5; i++) {
        u8 b = r8(r);
        if ((i == 0 && b == 0x80) || v & 0xFE000000) {
            r->bad = true;
            return 0;
        }
        v = v << 7 | (b & 0x7F);
        if (!(b & 0x80))
            return v;
    }
    r->bad = true;
    return 0;
}

/**
 * Read a 255UInt16 number.
 * @param r (Rd*)
 * @return (u32)
 */
static u32 r255(Rd* r) {
    u8 c = r8(r);
    if (c == 253)
        return r16(r);
    if (c == 255)
        return r8(r) + 253u;
    if (c == 254)
        return r8(r) + 506u;
    return c;
}

static const char known_tags[63][5] = {
    "cmap", "head", "hhea", "hmtx", "maxp", "name", "OS/2", "post", "cvt ", "fpgm", "glyf",
    "loca", "prep", "CFF ", "VORG", "EBDT", "EBLC", "gasp", "hdmx", "kern", "LTSH", "PCLT",
    "VDMX", "vhea", "vmtx", "BASE", "GDEF", "GPOS", "GSUB", "EBSC", "JSTF", "MATH", "CBDT",
    "CBLC", "COLR", "CPAL", "SVG ", "sbix", "acnt", "avar", "bdat", "bloc", "bsln", "cvar",
    "fdsc", "feat", "fmtx", "fvar", "gvar", "hsty", "just", "lcar", "mort", "morx", "opbd",
    "prop", "trak", "Zapf", "Silf", "Glat", "Gloc", "Feat", "Sill"};

typedef struct W2Tab {
    u32 tag, orig, len, off;
    bool xform;
    u32 out_off, out_len;
    bool done;
} W2Tab;

/**
 * One coordinate pair of a transformed simple glyph (WOFF2 section 5.2).
 * @param flag (u8)
 * @param g (Rd*)
 * @param dx (int*)
 * @param dy (int*)
 * @return (void)
 */
static void triplet(u8 flag, Rd* g, int* dx, int* dy) {
    u32 f = flag & 0x7F;
#define SGN(bit, v) ((flag & (bit)) ? (int)(v) : -(int)(v))
    if (f < 10) {
        *dx = 0;
        *dy = SGN(1, ((f & 14) << 7) + r8(g));
    } else if (f < 20) {
        *dx = SGN(1, (((f - 10) & 14) << 7) + r8(g));
        *dy = 0;
    } else if (f < 84) {
        u32 b0 = f - 20, b = r8(g);
        *dx = SGN(1, 1 + (b0 & 0x30) + (b >> 4));
        *dy = SGN(2, 1 + ((b0 & 0x0C) << 2) + (b & 15));
    } else if (f < 120) {
        u32 b0 = f - 84, a = r8(g), b = r8(g);
        *dx = SGN(1, 1 + ((b0 / 12) << 8) + a);
        *dy = SGN(2, 1 + (((b0 % 12) >> 2) << 8) + b);
    } else if (f < 124) {
        u32 a = r8(g), b = r8(g), c = r8(g);
        *dx = SGN(1, (a << 4) + (b >> 4));
        *dy = SGN(2, ((b & 15) << 8) + c);
    } else {
        u32 a = r8(g), b = r8(g), c = r8(g), d = r8(g);
        *dx = SGN(1, (a << 8) + b);
        *dy = SGN(2, (c << 8) + d);
    }
#undef SGN
}

typedef struct GlyfIn {
    Rd contours, points, flags, glyphs, composites, boxes, instructions;
    Tab overlaps;
    VEC(int) xs, ys;
    VEC(u8) on;
} GlyfIn;

/**
 * Append the instructions of a glyph with their length; false when they are cut off.
 * @param in (GlyfIn*)
 * @param glyf (Buf*)
 * @return (bool)
 */
static bool put_instructions(GlyfIn* in, Buf* glyf) {
    u32 k  = r255(&in->glyphs);
    Rd* rd = &in->instructions;
    if (in->glyphs.bad || rd->o + (u64)k > rd->t.n)
        return false;
    put16(glyf, k);
    buf_put(glyf, rd->t.p + rd->o, k);
    rd->o += k;
    return true;
}

/**
 * Append the components of a composite glyph; false when they are malformed.
 * @param in (GlyfIn*)
 * @param glyf (Buf*)
 * @return (bool)
 */
static bool put_composite(GlyfIn* in, Buf* glyf) {
    Rd* co     = &in->composites;
    bool instr = false;
    u16 f;
    do {
        u32 from = co->o;
        f        = r16(co);
        r16(co);
        co->o += (f & 1 ? 4 : 2) + (f & 8 ? 2 : f & 0x40 ? 4 : f & 0x80 ? 8 : 0);
        if (co->bad || co->o > co->t.n)
            return false;
        buf_put(glyf, co->t.p + from, co->o - from);
        instr |= (f & 0x100) != 0;
    } while (f & 0x20);
    return !instr || put_instructions(in, glyf);
}

/**
 * Append coordinate deltas in their short or long form, nothing for zero.
 * @param glyf (Buf*)
 * @param d (const int*)
 * @param n (u32)
 * @return (void)
 */
static void put_deltas(Buf* glyf, const int* d, u32 n) {
    for (u32 i = 0; i < n; i++) {
        if (d[i] == 0)
            continue;
        if (d[i] > -256 && d[i] < 256)
            buf_putc(glyf, (char)abs(d[i]));
        else
            put16(glyf, (u32)d[i]);
    }
}

/**
 * Read the points of a simple glyph into in and their bounds into box (x0, y0, x1, y1).
 * @param in (GlyfIn*)
 * @param total (u32)
 * @param box (int*)
 * @return (void)
 */
static void read_points(GlyfIn* in, u32 total, int* box) {
    in->xs.n = in->ys.n = in->on.n = 0;
    vec_reserve(&in->xs, total);
    vec_reserve(&in->ys, total);
    vec_reserve(&in->on, total);
    int x = 0, y = 0;
    for (u32 i = 0; i < total; i++) {
        u8 f = r8(&in->flags);
        int dx, dy;
        triplet(f, &in->glyphs, &dx, &dy);
        x += dx, y += dy;
        if (!i)
            box[0] = box[2] = x, box[1] = box[3] = y;
        box[0] = MIN(box[0], x), box[2] = MAX(box[2], x);
        box[1] = MIN(box[1], y), box[3] = MAX(box[3], y);
        in->xs.p[i] = dx, in->ys.p[i] = dy, in->on.p[i] = !(f & 0x80);
    }
}

/**
 * Append a simple glyph with c contours and compute its bounds; false when it is malformed.
 * @param in (GlyfIn*)
 * @param c (int)
 * @param overlap (bool)
 * @param box (int*)
 * @param glyf (Buf*)
 * @return (bool)
 */
static bool put_simple(GlyfIn* in, int c, bool overlap, int* box, Buf* glyf) {
    u32 total = 0;
    for (int i = 0; i < c; i++) {
        total += r255(&in->points);
        if (total > 65535 || total == 0)
            return false;
        put16(glyf, total - 1);
    }
    if (in->flags.o + (u64)total > in->flags.t.n)
        return false;
    read_points(in, total, box);
    if (!put_instructions(in, glyf))
        return false;
    for (u32 i = 0; i < total; i++) {
        int dx = in->xs.p[i], dy = in->ys.p[i];
        u8 f = in->on.p[i] | (i == 0 && overlap ? 0x40 : 0);
        if (dx == 0)
            f |= 16;
        else if (dx > -256 && dx < 256)
            f |= 2 | (dx > 0 ? 16 : 0);
        if (dy == 0)
            f |= 32;
        else if (dy > -256 && dy < 256)
            f |= 4 | (dy > 0 ? 32 : 0);
        buf_putc(glyf, (char)f);
    }
    put_deltas(glyf, in->xs.p, total);
    put_deltas(glyf, in->ys.p, total);
    return true;
}

/**
 * Append glyph g, nothing when it is empty, and set its left bound; false when malformed.
 * @param in (GlyfIn*)
 * @param g (u32)
 * @param glyf (Buf*)
 * @param xmin (i16*)
 * @return (bool)
 */
static bool put_glyph(GlyfIn* in, u32 g, Buf* glyf, i16* xmin) {
    int c         = (i16)r16(&in->contours);
    bool has_bbox = t8(in->boxes.t, g >> 3) & (0x80 >> (g & 7));
    if (c == 0)
        return !has_bbox;
    if (glyf->n > MAX_SFNT || (c < 0 && !has_bbox))
        return false;
    size_t start = glyf->n;
    int box[4]   = {0};
    put16(glyf, (u32)c);
    for (int i = 0; i < 4; i++)
        put16(glyf, 0);
    bool overlap = t8(in->overlaps, g >> 3) & (0x80 >> (g & 7));
    if (!(c < 0 ? put_composite(in, glyf) : put_simple(in, c, overlap, box, glyf)))
        return false;
    for (int i = 0; i < 4; i++) {
        u16 v                              = has_bbox ? r16(&in->boxes) : (u16)box[i];
        glyf->p[start + 2 + 2 * (size_t)i] = (char)(v >> 8);
        glyf->p[start + 3 + 2 * (size_t)i] = (char)v;
    }
    if (in->contours.bad || in->points.bad || in->flags.bad || in->glyphs.bad ||
        in->composites.bad || in->boxes.bad)
        return false;
    *xmin = (i16)((u8)glyf->p[start + 2] << 8 | (u8)glyf->p[start + 3]);
    pad4(glyf);
    return true;
}

/**
 * Rebuild glyf and long loca from the transform; *xmins is malloc'd even on failure.
 * @param t (Tab)
 * @param glyf (Buf*)
 * @param loca (Buf*)
 * @param xmins (i16**)
 * @param nglyphs (u32*)
 * @return (bool)
 */
static bool glyf_rebuild(Tab t, Buf* glyf, Buf* loca, i16** xmins, u32* nglyphs) {
    Rd h = {.t = t};
    r16(&h);
    u16 opts = r16(&h);
    u32 n    = r16(&h), sz[7];
    r16(&h);
    for (int i = 0; i < 7; i++)
        sz[i] = r32(&h);
    GlyfIn in = {0};
    Rd* s[7]  = {&in.contours,   &in.points, &in.flags,       &in.glyphs,
                 &in.composites, &in.boxes,  &in.instructions};
    u64 at    = 36;
    for (int i = 0; i < 7; i++) {
        s[i]->t = tcut(t, at, sz[i]);
        if (sz[i] && !s[i]->t.p)
            return false;
        at += sz[i];
    }
    u32 bmap = 4 * ((n + 31) / 32);
    if (h.bad || in.boxes.t.n < bmap)
        return false;
    if (opts & 1)
        in.overlaps = tcut(t, at, (n + 7) / 8);
    in.boxes.o = bmap;
    *nglyphs   = n;
    *xmins     = xcalloc((size_t)n + 1, sizeof(i16));
    bool ok    = true;
    for (u32 g = 0; g < n && ok; g++) {
        put32(loca, (u32)glyf->n);
        ok = put_glyph(&in, g, glyf, &(*xmins)[g]);
    }
    put32(loca, (u32)glyf->n);
    vec_free(&in.xs);
    vec_free(&in.ys);
    vec_free(&in.on);
    return ok;
}

/**
 * Rebuild hmtx, taking omitted side bearings from xmins; false when invalid.
 * @param t (Tab)
 * @param nhm (u32)
 * @param ng (u32)
 * @param xmins (const i16*)
 * @param nx (u32)
 * @param out (Buf*)
 * @return (bool)
 */
static bool hmtx_rebuild(Tab t, u32 nhm, u32 ng, const i16* xmins, u32 nx, Buf* out) {
    Rd r  = {.t = t};
    u8 fl = r8(&r);
    if (fl & ~3 || !(fl & 3) || !nhm || nhm > ng)
        return false;
    u32 adv = r.o;
    r.o += 2 * nhm;
    if (r.o > t.n)
        return false;
    for (u32 i = 0; i < ng; i++) {
        if (i < nhm)
            put16(out, t16(t, adv + 2 * (u64)i));
        bool omitted = i < nhm ? fl & 1 : fl & 2;
        put16(out, omitted ? (u32)(i < nx ? xmins[i] : 0) : r16(&r));
    }
    return !r.bad;
}

typedef struct W2Font {
    u32 flavor, n;
    u16* idx;
} W2Font;

typedef struct Woff2 {
    u32 flavor, n, nf;
    W2Tab* tabs;
    W2Font* fonts;
    u64 off, size;
    Tab all;
} Woff2;

/**
 * Read the table directory; false when it is malformed.
 * @param w2 (Woff2*)
 * @param r (Rd*)
 * @return (bool)
 */
static bool read_tables(Woff2* w2, Rd* r) {
    for (u32 i = 0; i < w2->n; i++) {
        u8 f     = r8(r);
        W2Tab* w = &w2->tabs[i];
        if ((f & 63) == 63)
            w->tag = r32(r);
        else {
            const char* k = known_tags[f & 63];
            w->tag        = TAG((u8)k[0], (u8)k[1], (u8)k[2], (u8)k[3]);
        }
        w->orig = r128(r);
        bool gl = w->tag == TAG('g', 'l', 'y', 'f') || w->tag == TAG('l', 'o', 'c', 'a');
        if (gl ? (f >> 6) == 1 || (f >> 6) == 2
               : f >> 6 && !(w->tag == TAG('h', 'm', 't', 'x') && f >> 6 == 1))
            return false;
        w->xform = gl ? (f >> 6) != 3 : (f >> 6) != 0;
        w->len   = w->xform ? r128(r) : w->orig;
        w->off   = (u32)w2->off;
        w2->off += w->len;
        w2->size += 16 + (w->tag == TAG('g', 'l', 'y', 'f') ? 0 : ((u64)w->orig + 3) & ~3ull);
        if (w->xform && w->tag == TAG('l', 'o', 'c', 'a') && w->len)
            return false;
        if (r->bad || w2->off > MAX_SFNT)
            return false;
    }
    return true;
}

/**
 * Read the fonts of a collection, or make one font of all tables; false when malformed.
 * @param w2 (Woff2*)
 * @param r (Rd*)
 * @return (bool)
 */
static bool read_fonts(Woff2* w2, Rd* r) {
    bool ttc = w2->flavor == TAG('t', 't', 'c', 'f');
    u32 nf   = 1;
    if (ttc) {
        r32(r);
        nf = r255(r);
        if (!nf || nf > 256 || r->bad)
            return false;
    }
    w2->nf    = nf;
    w2->fonts = xcalloc(nf, sizeof *w2->fonts);
    for (u32 i = 0; i < nf; i++) {
        W2Font* fo = &w2->fonts[i];
        fo->n      = ttc ? r255(r) : w2->n;
        fo->flavor = ttc ? r32(r) : w2->flavor;
        if (r->bad || fo->n > w2->n)
            return false;
        fo->idx = xcalloc((size_t)fo->n + 1, sizeof(u16));
        for (u32 k = 0; k < fo->n; k++)
            if ((fo->idx[k] = (u16)(ttc ? r255(r) : k)) >= w2->n)
                return false;
    }
    return true;
}

/**
 * Tell whether the parts of the file follow each other without gaps, padded to four bytes.
 * @param t (Tab)
 * @param end (u64)
 * @return (bool)
 */
static bool parts_adjoin(Tab t, u64 end) {
    u32 meta = t32(t, 28), meta_len = t32(t, 32), priv = t32(t, 40), priv_len = t32(t, 44);
    end = (end + 3) & ~3ull;
    if (meta && meta != end)
        return false;
    if (meta)
        end = ((u64)meta + meta_len + 3) & ~3ull;
    if (priv && priv != end)
        return false;
    if (priv)
        end = (u64)priv + priv_len;
    return ((end + 3) & ~3ull) == (((u64)t.n + 3) & ~3ull);
}

/**
 * Return the table of a font with this tag, or NULL.
 * @param w2 (const Woff2*)
 * @param fo (const W2Font*)
 * @param tag (u32)
 * @return (W2Tab*)
 */
static W2Tab* font_table(const Woff2* w2, const W2Font* fo, u32 tag) {
    for (u32 k = fo->n; k-- > 0;)
        if (w2->tabs[fo->idx[k]].tag == tag)
            return &w2->tabs[fo->idx[k]];
    return NULL;
}

/**
 * Append data at a multiple of four and record it as the output of a table.
 * @param w (W2Tab*)
 * @param data (const Buf*)
 * @param out (Buf*)
 * @return (void)
 */
static void put_table(W2Tab* w, const Buf* data, Buf* out) {
    pad4(out);
    w->out_off = (u32)out->n, w->out_len = (u32)data->n, w->done = true;
    buf_put(out, data->p, data->n);
}

/**
 * Append the transformed glyf and loca of a font, unless done, and get the left bounds for hmtx.
 * @param w2 (Woff2*)
 * @param fo (const W2Font*)
 * @param xmins (i16**)
 * @param nx (u32*)
 * @param out (Buf*)
 * @return (bool)
 */
static bool put_outlines(Woff2* w2, const W2Font* fo, i16** xmins, u32* nx, Buf* out) {
    W2Tab* glyf = font_table(w2, fo, TAG('g', 'l', 'y', 'f'));
    W2Tab* loca = font_table(w2, fo, TAG('l', 'o', 'c', 'a'));
    W2Tab* hmtx = font_table(w2, fo, TAG('h', 'm', 't', 'x'));
    if ((glyf && glyf->xform) != (loca && loca->xform))
        return false;
    if (w2->nf > 1 && glyf && loca && loca != glyf + 1)
        return false;
    if (!glyf || !glyf->xform || (glyf->done && !(hmtx && hmtx->xform && !hmtx->done)))
        return true;
    Buf g = {0}, l = {0};
    bool good = glyf_rebuild(tcut(w2->all, glyf->off, glyf->len), &g, &l, xmins, nx);
    if (good && l.n != (u64)loca->orig * (t16(w2->all, (u64)glyf->off + 6) ? 1 : 2))
        good = false;
    if (good && !glyf->done) {
        put_table(glyf, &g, out);
        put_table(loca, &l, out);
    }
    buf_free(&g), buf_free(&l);
    return good;
}

/**
 * Append one font: its header, directory and the tables that no earlier font has written.
 * @param w2 (Woff2*)
 * @param fo (const W2Font*)
 * @param out (Buf*)
 * @return (bool)
 */
static bool put_font(Woff2* w2, const W2Font* fo, Buf* out) {
    put_header(out, fo->flavor, fo->n);
    size_t dir = out->n;
    for (u32 k = 0; k < fo->n * 4; k++)
        put32(out, 0);
    const W2Tab* glyf = font_table(w2, fo, TAG('g', 'l', 'y', 'f'));
    const W2Tab* hhea = font_table(w2, fo, TAG('h', 'h', 'e', 'a'));
    const W2Tab* maxp = font_table(w2, fo, TAG('m', 'a', 'x', 'p'));
    const W2Tab* hmtx = font_table(w2, fo, TAG('h', 'm', 't', 'x'));
    i16* xmins        = NULL;
    u32 nx            = 0;
    bool ok           = put_outlines(w2, fo, &xmins, &nx, out);
    for (u32 k = 0; k < fo->n && ok; k++) {
        W2Tab* w = &w2->tabs[fo->idx[k]];
        if (!w->done) {
            pad4(out);
            w->out_off = (u32)out->n;
            Tab src    = tcut(w2->all, w->off, w->len);
            if (out->n > MAX_SFNT) {
                ok = false;
            } else if (w == hmtx && w->xform) {
                u32 nhm = hhea ? t16(tcut(w2->all, hhea->off, hhea->len), 34) : 0,
                    ng  = maxp ? t16(tcut(w2->all, maxp->off, maxp->len), 4) : 0;
                ok      = hmtx_rebuild(src, nhm, ng, xmins, nx, out);
            } else if (w->xform) {
                ok = false;
            } else {
                buf_put(out, src.p, src.n);
            }
            w->out_len = (u32)out->n - w->out_off;
            if (w->tag == TAG('h', 'e', 'a', 'd') && glyf && glyf->xform && w->out_len >= 52)
                out->p[w->out_off + 50] = 0, out->p[w->out_off + 51] = 1;
            w->done = true;
        }
        set32(out, dir + 16 * k, w->tag);
        set32(out, dir + 16 * k + 8, w->out_off);
        set32(out, dir + 16 * k + 12, w->out_len);
    }
    free(xmins);
    return ok;
}

/**
 * Unpack the tables and append the font or collection they make; false when malformed.
 * @param w2 (Woff2*)
 * @param packed (Tab)
 * @param out (Buf*)
 * @return (bool)
 */
static bool put_fonts(Woff2* w2, Tab packed, Buf* out) {
    Buf raw = {0};
    bool ok = packed.n &&
              brotli_decode(str_n((const char*)packed.p, packed.n), &raw, (size_t)w2->off) &&
              raw.n == w2->off;
    w2->all  = (Tab){(const u8*)raw.p, (u32)raw.n};
    bool ttc = w2->flavor == TAG('t', 't', 'c', 'f');
    if (ttc) {
        put32(out, w2->flavor), put32(out, 0x00010000), put32(out, w2->nf);
        for (u32 i = 0; i < w2->nf; i++)
            put32(out, 0);
    }
    for (u32 i = 0; i < w2->nf && ok; i++) {
        if (ttc)
            set32(out, 12 + 4 * i, (u32)out->n);
        ok = put_font(w2, &w2->fonts[i], out);
    }
    pad4(out);
    buf_free(&raw);
    return ok;
}

/**
 * Append the sfnt or collection in a WOFF 2.0 file; false when it is invalid.
 * @param t (Tab)
 * @param out (Buf*)
 * @return (bool)
 */
static bool woff2(Tab t, Buf* out) {
    Rd r       = {.t = t, .o = 4};
    u32 flavor = r32(&r), length = r32(&r), n = r16(&r);
    r16(&r);
    u32 total = r32(&r), comp = r32(&r);
    if (!n || t.n < 48 || length != t.n)
        return false;
    r.o      = 48;
    Woff2 w2 = {.flavor = flavor, .n = n, .size = 12, .tabs = xcalloc(n, sizeof *w2.tabs)};
    bool ok  = read_tables(&w2, &r) && read_fonts(&w2, &r) && !r.bad &&
              parts_adjoin(t, (u64)r.o + comp) &&
              (flavor == TAG('t', 't', 'c', 'f') || total >= w2.size) &&
              put_fonts(&w2, tcut(t, r.o, comp), out);
    if (w2.fonts)
        for (u32 i = 0; i < w2.nf; i++)
            free(w2.fonts[i].idx);
    free(w2.fonts);
    free(w2.tabs);
    return ok;
}

/**
 * Return the malloc'd sfnt of a WOFF file and its size, or NULL.
 * @param in (Str)
 * @param n (size_t*)
 * @return (u8*)
 */
u8* woff_decode(Str in, size_t* n) {
    Tab t   = {(const u8*)in.p, (u32)in.n};
    Buf out = {0};
    if (!(t32(t, 0) == TAG('w', 'O', 'F', 'F') ? woff1(t, &out) : woff2(t, &out))) {
        buf_free(&out);
        return NULL;
    }
    *n = out.n;
    return (u8*)out.p;
}
