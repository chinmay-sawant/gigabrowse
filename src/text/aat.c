#include "internal.h"
#include <math.h>

#define DELETED 0xFFFFu

/**
 * Lookup table value for a glyph, or -1. size is the byte width of the value (2 or 4).
 * @param t (Tab)
 * @param g (u32)
 * @param size (int)
 * @param off (u32*)
 * @return (i64)
 */
static i64 aat_lookup(Tab t, u32 g, int size, u32* off) {
    int fmt = t16(t, 0);
    u32 us = t16(t, 2), n = t16(t, 4), lo = 0, hi = n;
    u64 o = 0;
    switch (fmt) {
    case 0:
        o = 2 + (u64)g * (u32)size;
        break;
    case 2:
    case 4:
    case 6:
        if (us < (fmt == 6 ? 2u : 4u))
            return -1;
        while (lo < hi) {
            u32 m    = (lo + hi) / 2;
            u64 e    = 12 + (u64)m * us;
            u32 last = t16(t, e), first = fmt == 6 ? last : t16(t, e + 2);
            if (g > last)
                lo = m + 1;
            else if (g < first)
                hi = m;
            else {
                if (last == 0xFFFF)
                    return -1;
                o = fmt == 2   ? e + 4
                    : fmt == 4 ? (u64)t16(t, e + 4) + (u64)(g - first) * (u32)size
                               : e + 2;
                break;
            }
        }
        if (!o)
            return -1;
        break;
    case 8: {
        u32 first = t16(t, 2);
        if (g < first || g - first >= n)
            return -1;
        o = 6 + (u64)(g - first) * (u32)size;
        break;
    }
    case 10: {
        u32 first = t16(t, 4), cnt = t16(t, 6);
        if (g < first || g - first >= cnt)
            return -1;
        o    = 8 + (u64)(g - first) * us;
        size = (int)us;
        break;
    }
    default:
        return -1;
    }
    if (o + (u32)size > t.n)
        return -1;
    if (off)
        *off = (u32)o;
    return size == 1 ? t8(t, o) : size == 2 ? t16(t, o) : t32(t, o);
}

typedef struct Stx {
    Tab t, classes, states, entries;
    u32 nclass, esize;
    bool old;
} Stx;

typedef struct Entry {
    u16 state, flags;
    u32 off;
} Entry;

enum { CLS_END = 0, CLS_OOB = 1, CLS_DEL = 2 };

/**
 * Open a state table with extra bytes per entry; old is the 16-bit form of the kern table.
 * @param t (Tab)
 * @param extra (u32)
 * @param old (bool)
 * @return (Stx)
 */
static Stx stx_new(Tab t, u32 extra, bool old) {
    if (old)
        return (Stx){
            t,   tsub(t, t16(t, 2)), tsub(t, t16(t, 4)), tsub(t, t16(t, 6)), t16(t, 0), 4 + extra,
            true};
    return (Stx){
        t,    tsub(t, t32(t, 4)), tsub(t, t32(t, 8)), tsub(t, t32(t, 12)), t32(t, 0), 4 + extra,
        false};
}

/**
 * Return the state machine class of a glyph; CLS_OOB when it has none.
 * @param s (const Stx*)
 * @param gid (u32)
 * @return (u32)
 */
static u32 stx_class(const Stx* s, u32 gid) {
    if (gid == DELETED)
        return CLS_DEL;
    i64 c;
    if (s->old) {
        u32 first = t16(s->classes, 0);
        c = gid >= first && gid - first < t16(s->classes, 2) ? t8(s->classes, 4 + gid - first) : -1;
    } else
        c = aat_lookup(s->classes, gid, 2, NULL);
    return c < 0 || c >= s->nclass ? CLS_OOB : (u32)c;
}

/**
 * Return the transition for a class in a state.
 * @param s (const Stx*)
 * @param state (u32)
 * @param cls (u32)
 * @return (Entry)
 */
static Entry stx_entry(const Stx* s, u32 state, u32 cls) {
    u32 e   = s->old ? t8(s->states, (u64)state * s->nclass + cls)
                     : t16(s->states, 2 * ((u64)state * s->nclass + cls));
    u32 o   = e * s->esize;
    Entry r = {t16(s->entries, o), t16(s->entries, (u64)o + 2), o + 4};
    if (s->old) {
        int d   = (int)r.state - (int)t16(s->t, 4);
        r.state = s->nclass && d > 0 ? (u16)(d / (int)s->nclass) : 0;
    }
    return r;
}

/**
 * Substitute glyph i; the glyph DELETED leaves an invisible one. No-op out of range.
 * @param b (GBuf*)
 * @param i (int)
 * @param gid (u32)
 * @return (void)
 */
static void put_glyph(GBuf* b, int i, u32 gid) {
    if (i < 0 || i >= b->n)
        return;
    b->g[i].gid = gid;
    if (gid == DELETED)
        b->g[i].flags = GF_IGNORABLE;
    if (ot_has_glyph_classes(b->f))
        ot_set_props(b, i, i + 1);
}

/**
 * Run a rearrangement subtable (morx type 0).
 * @param b (GBuf*)
 * @param t (Tab)
 * @return (void)
 */
static void rearrange(GBuf* b, Tab t) {
    static const u8 map[16] = {0x00, 0x10, 0x01, 0x11, 0x20, 0x30, 0x02, 0x03,
                               0x12, 0x13, 0x21, 0x31, 0x22, 0x32, 0x23, 0x33};
    Stx s                   = stx_new(t, 0, false);
    int first = 0, last = 0;
    for (int i = 0, st = 0;;) {
        Entry e = stx_entry(&s, (u32)st, i < b->n ? stx_class(&s, b->g[i].gid) : CLS_END);
        if (e.flags & 0x8000)
            first = i;
        if (e.flags & 0x2000)
            last = MIN(i + 1, b->n);
        u8 verb = e.flags & 15;
        if (verb && first < last) {
            int l = map[verb] >> 4, r = map[verb] & 15, ln = MIN(l, 2), rn = MIN(r, 2);
            if (last - first >= ln + rn && last - first <= 256) {
                GInfo a[2], z[2];
                gbuf_merge(b, first, MIN(i + 1, b->n));
                gbuf_merge(b, first, last);
                memcpy(a, b->g + first, sizeof(GInfo) * (size_t)ln);
                memcpy(z, b->g + last - rn, sizeof(GInfo) * (size_t)rn);
                memmove(b->g + first + rn, b->g + first + ln,
                        sizeof(GInfo) * (size_t)(last - first - ln - rn));
                if (l == 3) {
                    GInfo x = a[0];
                    a[0]    = a[1];
                    a[1]    = x;
                }
                if (r == 3) {
                    GInfo x = z[0];
                    z[0]    = z[1];
                    z[1]    = x;
                }
                memcpy(b->g + first, z, sizeof(GInfo) * (size_t)rn);
                memcpy(b->g + last - ln, a, sizeof(GInfo) * (size_t)ln);
            }
        }
        st = e.state;
        if (i >= b->n)
            break;
        if (!(e.flags & 0x4000) || --b->ops <= 0)
            i++;
    }
}

/**
 * Run a contextual substitution subtable (morx type 1).
 * @param b (GBuf*)
 * @param t (Tab)
 * @return (void)
 */
static void contextual(GBuf* b, Tab t) {
    Stx s    = stx_new(t, 4, false);
    Tab subs = tsub(t, t32(t, 16));
    int mark = 0;
    bool set = false;
    for (int i = 0, st = 0;;) {
        Entry e = stx_entry(&s, (u32)st, i < b->n ? stx_class(&s, b->g[i].gid) : CLS_END);
        u16 mi = t16(s.entries, e.off), ci = t16(s.entries, (u64)e.off + 2);
        if (b->n && (i < b->n || set)) {
            i64 r;
            if (mi != 0xFFFF && mark < b->n &&
                (r = aat_lookup(tsub(subs, t32(subs, 4 * (u64)mi)), b->g[mark].gid, 2, NULL)) >= 0)
                put_glyph(b, mark, (u32)r);
            int cur = MIN(i, b->n - 1);
            if (ci != 0xFFFF &&
                (r = aat_lookup(tsub(subs, t32(subs, 4 * (u64)ci)), b->g[cur].gid, 2, NULL)) >= 0)
                put_glyph(b, cur, (u32)r);
            if (e.flags & 0x8000)
                mark = i, set = true;
        }
        st = e.state;
        if (i >= b->n)
            break;
        if (!(e.flags & 0x4000) || --b->ops <= 0)
            i++;
    }
}

/**
 * Run a ligature subtable (morx type 2); merged components stay as DELETED glyphs.
 * @param b (GBuf*)
 * @param t (Tab)
 * @return (void)
 */
static void ligature(GBuf* b, Tab t) {
    Stx s    = stx_new(t, 2, false);
    Tab acts = tsub(t, t32(t, 16)), comps = tsub(t, t32(t, 20)), ligs = tsub(t, t32(t, 24));
    int stack[64], n = 0;
    for (int i = 0, st = 0;;) {
        Entry e = stx_entry(&s, (u32)st, i < b->n ? stx_class(&s, b->g[i].gid) : CLS_END);
        if (e.flags & 0x8000) {
            if (n && stack[(n - 1) & 63] == i)
                n--;
            stack[n++ & 63] = i;
        }
        if (e.flags & 0x2000 && n && i < b->n) {
            u32 ai = t16(s.entries, e.off), idx = 0, act;
            int cur = n;
            do {
                if (!cur || n - cur >= 64) {
                    n = 0;
                    break;
                }
                if (4 * (u64)ai + 4 > acts.n)
                    break;
                act     = t32(acts, 4 * (u64)ai++);
                i32 off = (i32)(act << 2) >> 2;
                int p   = stack[--cur & 63];
                idx += t16(comps, 2 * (u64)(u32)((i32)b->g[p].gid + off));
                if (act & 0xC0000000) {
                    if (2 * (u64)idx + 2 > ligs.n)
                        break;
                    int end = stack[(n - 1) & 63];
                    put_glyph(b, p, t16(ligs, 2 * (u64)idx));
                    b->g[p].flags |= GF_LIGATED;
                    while (n - 1 > cur)
                        put_glyph(b, stack[--n & 63], DELETED);
                    if (end >= p)
                        gbuf_merge(b, p, end + 1);
                }
            } while (!(act & 0x80000000) && --b->ops > 0);
        }
        st = e.state;
        if (i >= b->n)
            break;
        if (!(e.flags & 0x4000) || --b->ops <= 0)
            i++;
    }
}

/**
 * Insert count glyphs of list gl before or after at, with the attributes of glyph ref.
 * @param b (GBuf*)
 * @param at (int)
 * @param before (bool)
 * @param gl (Tab)
 * @param idx (u32)
 * @param count (int)
 * @param ref (int)
 * @return (void)
 */
static void insert_glyphs(GBuf* b, int at, bool before, Tab gl, u32 idx, int count, int ref) {
    int to = before ? at : MIN(at + 1, b->n);
    if (b->n + count > b->max_len || !b->n)
        return;
    GInfo proto = b->g[CLAMP(ref, 0, b->n - 1)];
    gbuf_insert(b, to, count);
    for (int k = 0; k < count; k++) {
        b->g[to + k] = proto;
        b->g[to + k].flags &= (u8) ~(GF_IGNORABLE | GF_ZWJ | GF_ZWNJ);
        put_glyph(b, to + k, t16(gl, 2 * ((u64)idx + (u32)k)));
    }
}

/**
 * Run a glyph insertion subtable (morx type 5).
 * @param b (GBuf*)
 * @param t (Tab)
 * @return (void)
 */
static void insertion(GBuf* b, Tab t) {
    Stx s    = stx_new(t, 4, false);
    Tab gl   = tsub(t, t32(t, 16));
    int mark = 0;
    for (int i = 0, st = 0;;) {
        Entry e = stx_entry(&s, (u32)st, i < b->n ? stx_class(&s, b->g[i].gid) : CLS_END);
        u16 ci = t16(s.entries, e.off), mi = t16(s.entries, (u64)e.off + 2);
        int cc = e.flags >> 5 & 31, mc = e.flags & 31, here = i;
        if (mi != 0xFFFF && mc && b->n + mc <= b->max_len && b->n) {
            insert_glyphs(b, mark, e.flags & 0x0400, gl, mi, mc, mark);
            i += mc;
        }
        if (e.flags & 0x8000)
            mark = here;
        if (ci != 0xFFFF && cc && b->n + cc <= b->max_len && b->n) {
            insert_glyphs(b, i, e.flags & 0x0800, gl, ci, cc, i);
            if (!(e.flags & 0x4000))
                i += cc;
            b->ops -= cc;
        }
        st = e.state;
        if (i >= b->n)
            break;
        if (!(e.flags & 0x4000) || --b->ops <= 0)
            i++;
    }
}

/**
 * Whether default-on substitution state machines treat the glyph specially.
 * @param f (Font*)
 * @param gid (u32)
 * @return (bool)
 */
bool aat_morx_touches(Font* f, u32 gid) {
    Tab m  = f->morx;
    u64 co = 8;
    for (u32 c = 0, nc = MIN(t32(m, 4), 64); c < nc && co < m.n; c++) {
        Tab ch = tsub(m, co);
        u64 so = 16 + 12 * (u64)MIN(t32(ch, 8), ch.n / 12);
        for (u32 i = 0, ns = MIN(t32(ch, 12), 1024); i < ns && so + 12 <= ch.n; i++) {
            u32 len = t32(ch, so), kind = t32(ch, so + 4) & 0xFF;
            Tab st = tsub(ch, so + 12);
            if (t32(ch, 0) & t32(ch, so + 8)) {
                if (kind == 4) {
                    i64 r = aat_lookup(st, gid, 2, NULL);
                    if (r >= 0 && r != (i64)gid)
                        return true;
                } else {
                    Stx s = stx_new(st, 0, false);
                    if (stx_class(&s, gid) >= 4)
                        return true;
                }
            }
            if (len < 12)
                break;
            so += len;
        }
        if (t32(ch, 4) < 16)
            break;
        co += t32(ch, 4);
    }
    return false;
}

/**
 * Apply a morx subtable in the direction that its coverage flags ask for.
 * @param b (GBuf*)
 * @param st (Tab)
 * @param cov (u32)
 * @return (void)
 */
static void morx_subtable(GBuf* b, Tab st, u32 cov) {
    bool rev = cov & 0x10000000 ? (cov & 0x40000000) != 0 : ((cov & 0x40000000) != 0) != b->rtl;
    if (rev)
        gbuf_reverse(b, 0, b->n);
    switch (cov & 0xFF) {
    case 0:
        rearrange(b, st);
        break;
    case 1:
        contextual(b, st);
        break;
    case 2:
        ligature(b, st);
        break;
    case 4:
        for (int k = 0; k < b->n; k++) {
            i64 r = b->g[k].gid == DELETED ? -1 : aat_lookup(st, b->g[k].gid, 2, NULL);
            if (r >= 0)
                put_glyph(b, k, (u32)r);
        }
        break;
    case 5:
        insertion(b, st);
        break;
    }
    if (rev)
        gbuf_reverse(b, 0, b->n);
}

/**
 * Run the morx subtables that the font defaults and the given settings turn on.
 * @param b (GBuf*)
 * @param set (const AatSetting*)
 * @param nset (int)
 * @return (void)
 */
void aat_morx(GBuf* b, const AatSetting* set, int nset) {
    Tab m      = b->f->morx;
    u32 nchain = MIN(t32(m, 4), 64);
    u64 co     = 8;
    for (u32 c = 0; c < nchain; c++) {
        Tab ch    = tsub(m, co);
        u32 flags = t32(ch, 0), len = t32(ch, 4), nf = MIN(t32(ch, 8), ch.n / 12),
            ns = MIN(t32(ch, 12), 1024);
        for (u32 i = 0; i < nf; i++) {
            u64 o    = 16 + 12 * (u64)i;
            u16 type = t16(ch, o), sel = t16(ch, o + 2);
            for (int k = 0; k < nset; k++)
                if (set[k].type == type && set[k].sel == sel)
                    flags = (flags & t32(ch, o + 8)) | t32(ch, o + 4);
        }
        u64 so = 16 + 12 * (u64)nf;
        for (u32 i = 0; i < ns && so + 12 <= ch.n && b->ops > 0; i++) {
            u32 sl = t32(ch, so), cov = t32(ch, so + 4), sf = t32(ch, so + 8);
            if (sl < 12)
                break;
            Tab st = tcut(ch, so + 12, MIN(sl - 12, ch.n - so - 12));
            so += sl;
            if (!(flags & sf) || ((cov & 0x80000000) && !(cov & 0x20000000)))
                continue;
            morx_subtable(b, st, cov);
        }
        if (len < 16)
            break;
        co += len;
        if (co >= m.n)
            break;
    }
    for (int i = 1, k = 0; i < b->n; i++)
        if (b->g[i].gid != DELETED)
            k = i;
        else if (!b->rtl && b->g[k].cluster > b->g[i].cluster)
            b->g[k].cluster = b->g[i].cluster;
}

/**
 * Return the next glyph after i that takes part in kerning, or -1.
 * @param b (const GBuf*)
 * @param i (int)
 * @return (int)
 */
static int next_nonmark(const GBuf* b, int i) {
    for (i++; i < b->n; i++) {
        const GInfo* g = &b->g[i];
        if (!(g->props & GP_MARK) &&
            (g->gid == DELETED || (g->flags & (GF_IGNORABLE | GF_SUBST)) != GF_IGNORABLE))
            return i;
    }
    return -1;
}

/**
 * Look up a glyph pair in a sorted format 0 list; 0 when absent.
 * @param t (Tab)
 * @param off (u32)
 * @param n (u32)
 * @param l (u32)
 * @param r (u32)
 * @return (int)
 */
static int pairs0(Tab t, u32 off, u32 n, u32 l, u32 r) {
    u32 lo = 0, hi = MIN(n, t.n / 6), key = l << 16 | r;
    while (lo < hi) {
        u32 m = (lo + hi) / 2, k = t32(t, off + 6 * (u64)m);
        if (key < k)
            hi = m;
        else if (key > k)
            lo = m + 1;
        else
            return ti16(t, off + 6 * (u64)m + 4);
    }
    return 0;
}

/**
 * Return the format 2 class offset of a glyph; 0 when it has none.
 * @param t (Tab)
 * @param off (u32)
 * @param g (u32)
 * @return (int)
 */
static int kern2_class(Tab t, u32 off, u32 g) {
    Tab c     = tsub(t, off);
    u32 first = t16(c, 0);
    return g >= first && g - first < t16(c, 2) ? t16(c, 4 + 2 * (u64)(g - first)) : 0;
}

/**
 * t starts right after the subtable header; hdr is the size of that header, for offsets counted
 * from the subtable.
 * @param sub (Tab)
 * @param hdr (u32)
 * @param fmt (int)
 * @param kerx (bool)
 * @param l (u32)
 * @param r (u32)
 * @return (int)
 */
static int kern_value(Tab sub, u32 hdr, int fmt, bool kerx, u32 l, u32 r) {
    if (fmt == 0)
        return kerx ? pairs0(sub, hdr + 16, t32(sub, hdr), l, r)
                    : pairs0(sub, hdr + 8, t16(sub, hdr), l, r);
    if (fmt == 2 && !kerx) {
        int a = kern2_class(sub, t16(sub, hdr + 2), l), b = kern2_class(sub, t16(sub, hdr + 4), r),
            arr = t16(sub, hdr + 6);
        if (a < arr)
            return 0;
        return ti16(sub, (u64)a + (u32)b);
    }
    if (fmt == 2) {
        i64 a   = aat_lookup(tsub(sub, t32(sub, hdr + 4)), l, 2, NULL),
            b   = aat_lookup(tsub(sub, t32(sub, hdr + 8)), r, 2, NULL);
        u32 arr = t32(sub, hdr + 12);
        return ti16(sub, (u64)arr + (u64)(MAX(a, 0) + MAX(b, 0)));
    }
    if (fmt == 3) {
        u32 ng = t16(sub, hdr), nv = t8(sub, hdr + 2), nl = t8(sub, hdr + 3), nr = t8(sub, hdr + 4);
        if (l >= ng || r >= ng)
            return 0;
        u64 v = hdr + 6, lc = v + 2 * nv, rc = lc + ng, ix = rc + ng;
        u32 a = t8(sub, lc + l), b = t8(sub, rc + r);
        if (a >= nl || b >= nr)
            return 0;
        u32 i = t8(sub, ix + (u64)a * nr + b);
        return i < nv ? ti16(sub, v + 2 * (u64)i) : 0;
    }
    if (fmt == 6 && kerx) {
        bool lng = t32(sub, hdr) & 1;
        Tab rt = tsub(sub, t32(sub, hdr + 8)), ct = tsub(sub, t32(sub, hdr + 12));
        i64 a = aat_lookup(rt, l, lng ? 4 : 2, NULL), b = aat_lookup(ct, r, lng ? 4 : 2, NULL);
        u64 i   = (u64)(MAX(a, 0) + MAX(b, 0));
        u32 arr = t32(sub, hdr + 16);
        return lng ? (i32)t32(sub, arr + 4 * i) : ti16(sub, arr + 2 * i);
    }
    return 0;
}

/**
 * Vertical kerning carries over to the glyphs that follow until it is reset.
 * @param b (GBuf*)
 * @return (void)
 */
static void chain_glyphs(GBuf* b) {
    for (int j = 0; j < b->n; j++)
        if (!b->pos[j].attach)
            b->pos[j].attach = b->rtl ? 1 : -1, b->pos[j].attach_kind = 2;
}

/**
 * Kern adjacent glyphs with a pair subtable; cross shifts across the line instead.
 * @param b (GBuf*)
 * @param sub (Tab)
 * @param hdr (u32)
 * @param fmt (int)
 * @param kerx (bool)
 * @param cross (bool)
 * @return (void)
 */
static void kern_pairs(GBuf* b, Tab sub, u32 hdr, int fmt, bool kerx, bool cross) {
    for (int i = 0; i < b->n && b->ops > 0;) {
        b->ops--;
        if (!(b->g[i].mask & 1)) {
            i++;
            continue;
        }
        int j = next_nonmark(b, i);
        if (j < 0)
            break;
        f32 k = (f32)kern_value(sub, hdr, fmt, kerx, b->g[i].gid, b->g[j].gid);
        if (k != 0) {
            if (cross)
                b->pos[j].yo = k;
            else {
                f32 h = floorf(k / 2);
                b->pos[i].xa += h, b->pos[j].xa += k - h, b->pos[j].xo += k - h;
            }
        }
        i = j;
    }
}

/**
 * Run a kerning state machine (format 1).
 * @param b (GBuf*)
 * @param sub (Tab)
 * @param hdr (u32)
 * @param kerx (bool)
 * @param cross (bool)
 * @return (void)
 */
static void kern_state(GBuf* b, Tab sub, u32 hdr, bool kerx, bool cross) {
    Tab t    = tsub(sub, hdr);
    Stx s    = stx_new(t, kerx ? 2 : 0, !kerx);
    Tab acts = kerx ? tsub(t, t32(t, 16)) : t;
    int stack[8], n = 0;
    for (int i = 0, st = 0;;) {
        Entry e = stx_entry(&s, (u32)st, i < b->n ? stx_class(&s, b->g[i].gid) : CLS_END);
        if (kerx && e.flags & 0x2000)
            n = 0;
        if (e.flags & 0x8000) {
            if (n < 8)
                stack[n++] = i;
            else
                n = 0;
        }
        u32 ai = kerx ? t16(s.entries, e.off) : e.flags & 0x3FFF;
        if (n && (kerx ? ai != 0xFFFF : ai != 0)) {
            u64 o     = kerx ? 2 * (u64)ai : ai;
            bool last = false;
            while (!last && n) {
                int p = stack[--n];
                i32 v = ti16(acts, o);
                o += 2;
                last = v & 1;
                v &= ~1;
                if (p >= b->n || !(b->g[p].mask & 1))
                    continue;
                GPosn* q = &b->pos[p];
                if (cross) {
                    if (v == -0x8000)
                        q->yo = 0, q->attach = 0;
                    else if (q->attach)
                        q->yo += (f32)v;
                } else {
                    q->xa += (f32)v;
                    if (b->rtl)
                        q->xo += (f32)v;
                }
            }
        }
        st = e.state;
        if (i >= b->n)
            break;
        if (!(e.flags & 0x4000) || --b->ops <= 0)
            i++;
    }
}

/**
 * Read anchor point idx of a glyph from the ankr table; false when absent.
 * @param f (Font*)
 * @param gid (u32)
 * @param idx (u32)
 * @param x (f32*)
 * @param y (f32*)
 * @return (bool)
 */
static bool ankr_point(Font* f, u32 gid, u32 idx, f32* x, f32* y) {
    i64 o = aat_lookup(tsub(f->ankr, t32(f->ankr, 4)), gid, 2, NULL);
    if (o < 0)
        return false;
    Tab g = tsub(f->ankr, (u64)t32(f->ankr, 8) + (u64)o);
    if (idx >= t32(g, 0))
        return false;
    *x = ti16(g, 4 + 4 * (u64)idx), *y = ti16(g, 6 + 4 * (u64)idx);
    return true;
}

/**
 * Run a control or anchor point attachment subtable (kerx format 4).
 * @param b (GBuf*)
 * @param sub (Tab)
 * @param hdr (u32)
 * @return (void)
 */
static void kern_attach(GBuf* b, Tab sub, u32 hdr) {
    Tab t  = tsub(sub, hdr);
    Stx s  = stx_new(t, 2, false);
    u32 fl = t32(t, 16), kind = fl >> 30;
    Tab acts = tsub(t, fl & 0x00FFFFFF);
    int mark = -1;
    for (int i = 0, st = 0;;) {
        Entry e = stx_entry(&s, (u32)st, i < b->n ? stx_class(&s, b->g[i].gid) : CLS_END);
        u32 ai  = t16(s.entries, e.off);
        if (mark >= 0 && ai != 0xFFFF && i < b->n && mark < b->n) {
            GPosn* p = &b->pos[i];
            f32 mx, my, cx, cy;
            bool ok = false;
            if (kind == 1) {
                u64 o = 4 * (u64)ai;
                ok    = ankr_point(b->f, b->g[mark].gid, t16(acts, o), &mx, &my) &&
                     ankr_point(b->f, b->g[i].gid, t16(acts, o + 2), &cx, &cy);
            } else if (kind == 2) {
                u64 o = 8 * (u64)ai;
                mx = ti16(acts, o), my = ti16(acts, o + 2), cx = ti16(acts, o + 4),
                cy = ti16(acts, o + 6);
                ok = o + 8 <= acts.n;
            }
            if (ok)
                p->xo = mx - cx, p->yo = my - cy, p->attach = mark - i, p->attach_kind = 1;
        }
        if (e.flags & 0x8000)
            mark = i;
        st = e.state;
        if (i >= b->n)
            break;
        if (!(e.flags & 0x4000) || --b->ops <= 0)
            i++;
    }
}

/**
 * Attachments are stored relative to glyph order at hand; undo the sense when the buffer gets
 * flipped back.
 * @param b (GBuf*)
 * @return (void)
 */
static void flip(GBuf* b) {
    gbuf_reverse(b, 0, b->n);
    for (int i = 0; i < b->n; i++)
        b->pos[i].attach = -b->pos[i].attach;
}

/**
 * Apply the horizontal subtables of kerx to b->pos; false when there was none.
 * @param b (GBuf*)
 * @return (bool)
 */
bool aat_kerx(GBuf* b) {
    Tab k    = b->f->kerx;
    u32 n    = MIN(t32(k, 4), 4096);
    u64 o    = 8;
    bool any = false, chained = false;
    for (u32 i = 0; i < n && o + 12 <= k.n && b->ops > 0; i++) {
        u32 len = t32(k, o), cov = t32(k, o + 4);
        Tab sub = tsub(k, o);
        if (len < 12)
            break;
        o += len;
        if (cov & 0x80000000 || cov & 0x20000000)
            continue;
        int fmt    = cov & 0xFF;
        bool cross = cov & 0x40000000, rev = ((cov & 0x10000000) != 0) != b->rtl;
        if (cross && !chained)
            chain_glyphs(b), chained = true;
        if (rev)
            flip(b);
        if (fmt == 1)
            kern_state(b, sub, 12, true, cross);
        else if (fmt == 4)
            kern_attach(b, sub, 12);
        else
            kern_pairs(b, sub, 12, fmt, true, cross);
        if (rev)
            flip(b);
        any = true;
    }
    return any;
}

typedef struct KernSub {
    Tab t;
    u32 hdr;
    int fmt;
    bool cross;
} KernSub;

/**
 * List up to max usable horizontal subtables of the kern table and return their number.
 * @param f (Font*)
 * @param out (KernSub*)
 * @param max (int)
 * @return (int)
 */
static int kern_subs(Font* f, KernSub* out, int max) {
    Tab k      = f->kern;
    bool apple = t32(k, 0) == 0x00010000;
    u32 n      = apple ? t32(k, 4) : t16(k, 2);
    u64 o      = apple ? 8 : 4;
    int c      = 0;
    for (u32 i = 0; i < n && c < max && o + 8 <= k.n; i++) {
        u32 len = apple ? t32(k, o) : t16(k, o + 2), cov = t16(k, o + 4);
        KernSub s = {.t = tsub(k, o), .hdr = apple ? 8 : 6};
        bool ok;
        if (apple)
            s.fmt = cov & 0xFF, s.cross = cov & 0x4000, ok = !(cov & 0xA000);
        else
            s.fmt = cov >> 8, s.cross = cov & 4, ok = (cov & 1) && !(cov & 2);
        if (ok && s.fmt <= 3)
            out[c++] = s;
        if (!apple && n == 1)
            break;
        if (len < 6)
            break;
        o += len;
    }
    return c;
}

/**
 * Apply the kern table, Apple or OpenType dialect, to b->pos; false when none is usable.
 * @param b (GBuf*)
 * @return (bool)
 */
bool aat_kern(GBuf* b) {
    KernSub s[32];
    int n        = kern_subs(b->f, s, 32);
    bool chained = false;
    for (int i = 0; i < n; i++) {
        if (s[i].cross && !chained)
            chain_glyphs(b), chained = true;
        if (b->rtl)
            flip(b);
        if (s[i].fmt == 1)
            kern_state(b, s[i].t, s[i].hdr, false, s[i].cross);
        else
            kern_pairs(b, s[i].t, s[i].hdr, s[i].fmt, false, s[i].cross);
        if (b->rtl)
            flip(b);
    }
    return n > 0;
}

/**
 * Tell whether kern has cross-stream subtables, or else state machines.
 * @param f (Font*)
 * @param cross (bool)
 * @return (bool)
 */
bool aat_kern_has(Font* f, bool cross) {
    KernSub s[32];
    for (int i = 0, n = kern_subs(f, s, 32); i < n; i++)
        if (cross ? s[i].cross : s[i].fmt == 1)
            return true;
    return false;
}

/**
 * Tell whether gid takes part in kerning; sets *complex when a state machine is involved.
 * @param f (Font*)
 * @param gid (u32)
 * @param complex (bool*)
 * @return (bool)
 */
bool aat_kern_touches(Font* f, u32 gid, bool* complex) {
    KernSub s[32];
    int n = kern_subs(f, s, 32);
    for (int i = 0; i < n; i++) {
        if (s[i].fmt == 1) {
            Stx x = stx_new(tsub(s[i].t, s[i].hdr), 0, true);
            if (stx_class(&x, gid) >= 4)
                return *complex = true;
            continue;
        }
        if (s[i].fmt == 0) {
            u32 m = MIN(t16(s[i].t, s[i].hdr), s[i].t.n / 6);
            for (u32 k = 0; k < m; k++) {
                u64 o = s[i].hdr + 8 + 6 * (u64)k;
                if (t16(s[i].t, o) == gid || t16(s[i].t, o + 2) == gid)
                    return true;
            }
            continue;
        }
        for (u32 g = 0; g < (u32)f->nglyphs; g++)
            if (kern_value(s[i].t, s[i].hdr, s[i].fmt, false, gid, g) ||
                kern_value(s[i].t, s[i].hdr, s[i].fmt, false, g, gid))
                return true;
    }
    return false;
}

/**
 * Return the normal tracking for a size, interpolated, in font units per glyph.
 * @param f (Font*)
 * @param size (f32)
 * @return (f32)
 */
f32 aat_trak(Font* f, f32 size) {
    Tab t = f->trak;
    u32 h = t16(t, 6);
    if (!h || size <= 0)
        return 0;
    int nt = t16(t, h), ns = t16(t, h + 2);
    u32 st   = t32(t, h + 4);
    int best = 0;
    for (int i = 1; i < nt; i++)
        if (fabsf((f32)(i32)t32(t, h + 8 + 8 * (u64)i)) <
            fabsf((f32)(i32)t32(t, h + 8 + 8 * (u64)best)))
            best = i;
    if (nt && ns) {
        u64 e  = h + 8 + 8 * (u64)best;
        u32 vo = t16(t, e + 6);
        f32 ps = 0, pv = 0;
        for (int k = 0; k < ns; k++) {
            f32 s = (f32)(i32)t32(t, st + 4 * (u64)k) / 65536.f, v = ti16(t, vo + 2 * (u64)k);
            if (size <= s)
                return k && s > ps ? pv + (v - pv) * (size - ps) / (s - ps) : v;
            ps = s, pv = v;
        }
        return pv;
    }
    return 0;
}
