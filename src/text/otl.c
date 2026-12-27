#include "internal.h"
#include "unicode.h"
#include <math.h>

#define MAX_CONTEXT 64
#define MAX_NESTING 6

/**
 * Open a gap of count zeroed glyphs at at; b->g may move. Positions are not shifted.
 * @param b (GBuf*)
 * @param at (int)
 * @param count (int)
 * @return (void)
 */
void gbuf_insert(GBuf* b, int at, int count) {
    if (count <= 0)
        return;
    if (b->n + count > b->cap) {
        b->cap = MAX(b->cap * 2, b->n + count);
        b->g   = xreallocarray(b->g, (size_t)b->cap, sizeof(GInfo));
    }
    memmove(b->g + at + count, b->g + at, sizeof(GInfo) * (size_t)(b->n - at));
    memset(b->g + at, 0, sizeof(GInfo) * (size_t)count);
    b->n += count;
}

/**
 * Remove count glyphs, with their positions if there are any.
 * @param b (GBuf*)
 * @param at (int)
 * @param count (int)
 * @return (void)
 */
void gbuf_delete(GBuf* b, int at, int count) {
    memmove(b->g + at, b->g + at + count, sizeof(GInfo) * (size_t)(b->n - at - count));
    if (b->pos)
        memmove(b->pos + at, b->pos + at + count, sizeof(GPosn) * (size_t)(b->n - at - count));
    b->n -= count;
}

/**
 * Reverse the glyphs in [from, to), with their positions if there are any.
 * @param b (GBuf*)
 * @param from (int)
 * @param to (int)
 * @return (void)
 */
void gbuf_reverse(GBuf* b, int from, int to) {
    for (int i = from, j = to - 1; i < j; i++, j--) {
        GInfo t = b->g[i];
        b->g[i] = b->g[j];
        b->g[j] = t;
        if (b->pos) {
            GPosn p   = b->pos[i];
            b->pos[i] = b->pos[j];
            b->pos[j] = p;
        }
    }
}

/**
 * Give the glyphs in [from, to) their lowest cluster number; see internal.h.
 * @param b (GBuf*)
 * @param from (int)
 * @param to (int)
 * @return (void)
 */
void gbuf_merge(GBuf* b, int from, int to) {
    if (to - from < 2)
        return;
    u32 c = b->g[from].cluster;
    for (int i = from + 1; i < to; i++)
        c = MIN(c, b->g[i].cluster);

    u32 last = b->g[to - 1].cluster, first = b->g[from].cluster;
    while (to < b->n && b->g[to].cluster == last && last != c)
        to++;
    while (from > 0 && b->g[from - 1].cluster == first && first != c)
        from--;
    for (int i = from; i < to; i++)
        b->g[i].cluster = c;
}

/**
 * Return the coverage index of a glyph, or -1.
 * @param t (Tab)
 * @param g (u32)
 * @return (int)
 */
static int coverage(Tab t, u32 g) {
    int fmt = t16(t, 0), lo = 0, hi = t16(t, 2);
    if (fmt == 1) {
        while (lo < hi) {
            int m = (lo + hi) / 2;
            u32 v = t16(t, 4 + 2 * (u64)m);
            if (g < v)
                hi = m;
            else if (g > v)
                lo = m + 1;
            else
                return m;
        }
    } else if (fmt == 2) {
        while (lo < hi) {
            int m = (lo + hi) / 2;
            u64 o = 4 + 6 * (u64)m;
            if (g < t16(t, o))
                hi = m;
            else if (g > t16(t, o + 2))
                lo = m + 1;
            else
                return t16(t, o + 4) + (int)(g - t16(t, o));
        }
    }
    return -1;
}

/**
 * Return the class of a glyph in a ClassDef table; 0 when it has none.
 * @param t (Tab)
 * @param g (u32)
 * @return (int)
 */
static int class_of(Tab t, u32 g) {
    int fmt = t16(t, 0);
    if (fmt == 1) {
        u32 s = t16(t, 2);
        return g >= s && g - s < t16(t, 4) ? t16(t, 6 + 2 * (u64)(g - s)) : 0;
    }
    if (fmt != 2)
        return 0;
    int lo = 0, hi = t16(t, 2);
    while (lo < hi) {
        int m = (lo + hi) / 2;
        u64 o = 4 + 6 * (u64)m;
        if (g < t16(t, o))
            hi = m;
        else if (g > t16(t, o + 2))
            lo = m + 1;
        else
            return t16(t, o + 4);
    }
    return 0;
}

/**
 * Tell whether the font has a GDEF glyph class table.
 * @param f (Font*)
 * @return (bool)
 */
bool ot_has_glyph_classes(Font* f) { return f->gdef.n && t16(f->gdef, 4); }

/**
 * Return the GP_* bits and mark attachment class of a glyph, cached per font.
 * @param f (Font*)
 * @param gid (u32)
 * @return (u16)
 */
static u16 gdef_props(Font* f, u32 gid) {
    if (gid >= (u32)f->nglyphs)
        return 0;
    if (!f->gprops) {
        f->gprops = xreallocarray(NULL, (size_t)f->nglyphs, sizeof(u16));
        memset(f->gprops, 0xFF, sizeof(u16) * (size_t)f->nglyphs);
    }
    if (f->gprops[gid] != 0xFFFF)
        return f->gprops[gid];
    static const u16 bits[5] = {0, GP_BASE, GP_LIG, GP_MARK, 0};
    int k                    = class_of(tsub(f->gdef, t16(f->gdef, 4)), gid);
    u16 p                    = k < 5 ? bits[k] : 0;
    if (p == GP_MARK && t16(f->gdef, 10))
        p |= (u16)((class_of(tsub(f->gdef, t16(f->gdef, 10)), gid) & 0xFF) << 8);
    return f->gprops[gid] = p;
}

/**
 * Set the glyph class of the glyphs in [from, to) from GDEF, else from Unicode.
 * @param b (GBuf*)
 * @param from (int)
 * @param to (int)
 * @return (void)
 */
void ot_set_props(GBuf* b, int from, int to) {
    bool has = ot_has_glyph_classes(b->f);
    for (int i = from; i < to; i++) {
        GInfo* g = &b->g[i];
        if (has)
            g->props = gdef_props(b->f, g->gid);
        else
            g->props = g->cp >= 0x300 && uc_joining_type(g->cp) == 'T' && uc_is_combining(g->cp) &&
                               !(g->flags & GF_IGNORABLE)
                           ? GP_MARK
                           : GP_BASE;
    }
}

/**
 * Return the GPOS table for which = 1, else GSUB.
 * @param f (Font*)
 * @param which (int)
 * @return (Tab)
 */
static Tab ot_table(Font* f, int which) { return which ? f->gpos : f->gsub; }

/**
 * Return the offset of the LangSys for the first script found, or 0. See internal.h.
 * @param f (Font*)
 * @param which (int)
 * @param scripts (const u32*)
 * @param ns (int)
 * @param lang (u32)
 * @param chosen (u32*)
 * @return (u32)
 */
u32 ot_select_langsys(Font* f, int which, const u32* scripts, int ns, u32 lang, u32* chosen) {
    Tab t  = ot_table(f, which);
    u32 sl = t16(t, 4);
    if (!t.n || !sl)
        return 0;
    Tab list                    = tsub(t, sl);
    int n                       = t16(list, 0);
    static const u32 fallback[] = {TAG('D', 'F', 'L', 'T'), TAG('d', 'f', 'l', 't'),
                                   TAG('l', 'a', 't', 'n')};
    for (int k = 0; k < ns + 3; k++) {
        u32 want = k < ns ? scripts[k] : fallback[k - ns];
        for (int i = 0; i < n; i++) {
            if (t32(list, 2 + 6 * (u64)i) != want)
                continue;
            u32 so = sl + t16(list, 6 + 6 * (u64)i);
            Tab s  = tsub(t, so);
            if (chosen)
                *chosen = want;
            if (lang)
                for (int j = 0, m = t16(s, 2); j < m; j++)
                    if (t32(s, 4 + 6 * (u64)j) == lang)
                        return so + t16(s, 8 + 6 * (u64)j);
            return t16(s, 0) ? so + t16(s, 0) : 0;
        }
    }
    return 0;
}

/**
 * FeatureVariations: the replacement for feature `index` at the current coordinates, or 0.
 * @param f (Font*)
 * @param t (Tab)
 * @param index (u32)
 * @return (u32)
 */
static u32 feature_variation(Font* f, Tab t, u32 index) {
    if (!f->naxes || t32(t, 0) < 0x00010001 || !t32(t, 10))
        return 0;
    u32 fvo = t32(t, 10);
    Tab fv  = tsub(t, fvo);
    u32 n   = MIN(t32(fv, 4), fv.n / 8);
    for (u32 i = 0; i < n; i++) {
        u32 cso = t32(fv, 8 + 8 * (u64)i), so = t32(fv, 12 + 8 * (u64)i);
        Tab cs  = tsub(fv, cso);
        bool ok = true;
        for (int k = 0, m = cso ? t16(cs, 0) : 0; k < m && ok; k++) {
            Tab c  = tsub(cs, t32(cs, 2 + 4 * (u64)k));
            int ax = t16(c, 2), v = f->coords && ax < f->naxes ? f->coords[ax] : 0;
            ok = t16(c, 0) == 1 && v >= ti16(c, 4) && v <= ti16(c, 6);
        }
        if (!ok)
            continue;
        Tab s = tsub(fv, so);
        for (int k = 0, m = t16(s, 4); k < m; k++)
            if (t16(s, 6 + 6 * (u64)k) == index)
                return fvo + so + t32(s, 8 + 6 * (u64)k);
        return 0;
    }
    return 0;
}

/**
 * Return the offset of feature index, varied for the instance, or 0; sets *tag.
 * @param f (Font*)
 * @param t (Tab)
 * @param index (u32)
 * @param tag (u32*)
 * @return (u32)
 */
static u32 feature_at(Font* f, Tab t, u32 index, u32* tag) {
    u32 fl   = t16(t, 6);
    Tab list = tsub(t, fl);
    if (!fl || index >= t16(list, 0))
        return 0;
    if (tag)
        *tag = t32(list, 2 + 6 * (u64)index);
    u32 v = feature_variation(f, t, index);
    return v ? v : fl + t16(list, 6 + 6 * (u64)index);
}

/**
 * Find a feature by tag in a LangSys and set its offset; false when absent.
 * @param f (Font*)
 * @param which (int)
 * @param langsys (u32)
 * @param tag (u32)
 * @param off (u32*)
 * @return (bool)
 */
bool ot_find_feature(Font* f, int which, u32 langsys, u32 tag, u32* off) {
    if (!langsys)
        return false;
    Tab t = ot_table(f, which), ls = tsub(t, langsys), list = tsub(t, t16(t, 6));
    for (int i = 0, n = t16(ls, 4); i < n; i++) {
        u32 idx = t16(ls, 6 + 2 * (u64)i);
        if (idx >= t16(list, 0) || t32(list, 2 + 6 * (u64)idx) != tag)
            continue;
        *off = feature_at(f, t, idx, NULL);
        return *off != 0;
    }
    return false;
}

/**
 * Return the offset of the required feature and set its tag; 0 when none.
 * @param f (Font*)
 * @param which (int)
 * @param langsys (u32)
 * @param tag (u32*)
 * @return (u32)
 */
u32 ot_required_feature(Font* f, int which, u32 langsys, u32* tag) {
    Tab t   = ot_table(f, which);
    u32 idx = langsys ? t16(tsub(t, langsys), 2) : 0xFFFF;
    return idx == 0xFFFF ? 0 : feature_at(f, t, idx, tag);
}

/**
 * Add the lookups of a feature to a plan.
 * @param f (Font*)
 * @param which (int)
 * @param feat (u32)
 * @param mask (u32)
 * @param value (u16)
 * @param stage (u8)
 * @param flags (int)
 * @param out (OtLookups*)
 * @return (void)
 */
void ot_collect(Font* f, int which, u32 feat, u32 mask, u16 value, u8 stage, int flags,
                OtLookups* out) {
    Tab t = tsub(ot_table(f, which), feat);
    for (int i = 0, n = t16(t, 2); i < n && out->l.n < 8192; i++)
        vec_push(&out->l, (PlanLookup){.index     = t16(t, 4 + 2 * (u64)i),
                                       .value     = value,
                                       .stage     = stage,
                                       .mask      = mask,
                                       .auto_zwnj = !(flags & FEAT_MANUAL_ZWNJ),
                                       .auto_zwj  = !(flags & FEAT_MANUAL_ZWJ),
                                       .per_syl   = flags & FEAT_PER_SYL});
}

/**
 * Order lookups by stage, then by index, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int cmp_lookup(const void* a, const void* b) {
    const PlanLookup *x = a, *y = b;
    return x->stage != y->stage ? x->stage - y->stage : (int)x->index - (int)y->index;
}

/**
 * Sort the lookups by stage and index and merge duplicates.
 * @param l (OtLookups*)
 * @return (void)
 */
void ot_finish(OtLookups* l) {
    if (l->l.n < 2)
        return;
    qsort(l->l.p, l->l.n, sizeof *l->l.p, cmp_lookup);
    size_t k = 0;
    for (size_t i = 1; i < l->l.n; i++) {
        PlanLookup *a = &l->l.p[k], *b = &l->l.p[i];
        if (a->stage == b->stage && a->index == b->index) {
            a->mask |= b->mask, a->auto_zwj &= b->auto_zwj, a->auto_zwnj &= b->auto_zwnj,
                a->value = MAX(a->value, b->value);
        } else
            l->l.p[++k] = *b;
    }
    l->l.n = k + 1;
}

typedef struct Ctx {
    GBuf* b;
    Font* f;
    Tab table;
    int which, depth;
    u32 mask;
    u16 value, flag, set;
    bool auto_zwnj, auto_zwj, per_syl;
} Ctx;

/**
 * Tell whether the lookup flags let a glyph take part.
 * @param c (const Ctx*)
 * @param g (const GInfo*)
 * @param flag (u16)
 * @return (bool)
 */
static bool props_ok(const Ctx* c, const GInfo* g, u16 flag) {
    if (g->props & flag & 0x0E)
        return false;
    if (g->props & GP_MARK) {
        if (flag & 0x10) {
            Tab sets = tsub(c->f->gdef, t16(c->f->gdef, 12));
            return c->f->gdef.n >= 14 && t16(c->f->gdef, 12) && c->set < t16(sets, 2) &&
                   coverage(tsub(sets, t32(sets, 4 + 4 * (u64)c->set)), g->gid) >= 0;
        }
        if (flag & 0xFF00)
            return (g->props & 0xFF00) == (flag & 0xFF00);
    }
    return true;
}

typedef enum { M_GID, M_CLASS, M_COVER, M_ANY } MatchKind;

typedef struct Seq {
    MatchKind kind;
    Tab arr, base;
    int n;
} Seq;

/**
 * Tell whether a glyph matches position k of a sequence.
 * @param s (const Seq*)
 * @param k (int)
 * @param gid (u32)
 * @return (bool)
 */
static bool seq_match(const Seq* s, int k, u32 gid) {
    u32 v = t16(s->arr, 2 * (u64)k);
    switch (s->kind) {
    case M_GID:
        return gid == v;
    case M_CLASS:
        return class_of(s->base, gid) == (int)v;
    case M_COVER:
        return coverage(tsub(s->base, v), gid) >= 0;
    case M_ANY:
        return true;
    }
    return false;
}

/**
 * The next glyph (dir = 1 or -1) that the lookup does not skip, when it matches s[k]; else -1.
 * @param c (Ctx*)
 * @param i (int)
 * @param dir (int)
 * @param flag (u16)
 * @param context (bool)
 * @param s (const Seq*)
 * @param k (int)
 * @return (int)
 */
static int seek(Ctx* c, int i, int dir, u16 flag, bool context, const Seq* s, int k) {
    GBuf* b    = c->b;
    bool izwnj = c->which || (context && c->auto_zwnj), izwj = c->which || context || c->auto_zwj;
    u8 syl = context ? 0 : b->g[i].syl;
    for (i += dir; i >= 0 && i < b->n; i += dir) {
        const GInfo* g = &b->g[i];
        b->ops--;
        if (!props_ok(c, g, flag))
            continue;
        bool maybe = (g->flags & (GF_IGNORABLE | GF_HIDDEN | GF_SUBST)) == GF_IGNORABLE &&
                     (izwnj || !(g->flags & GF_ZWNJ)) && (izwj || !(g->flags & GF_ZWJ));
        bool ok = (context || g->mask & c->mask) && (!c->per_syl || !syl || g->syl == syl);
        if (ok && s && seq_match(s, k, g->gid) && !(maybe && s->kind == M_ANY))
            return i;
        if (!maybe)
            return -1;
    }
    return -1;
}

/**
 * Return the number of components of a glyph, 1 unless it is a ligature.
 * @param g (const GInfo*)
 * @return (int)
 */
static int num_comps(const GInfo* g) {
    return g->props & GP_LIG && g->lig_n > 1 && !g->lig_comp ? g->lig_n : 1;
}

/**
 * Match count glyphs from i on and store their indexes in pos.
 * @param c (Ctx*)
 * @param i (int)
 * @param s (const Seq*)
 * @param count (int)
 * @param pos (int*)
 * @return (bool)
 */
static bool match_input(Ctx* c, int i, const Seq* s, int count, int* pos) {
    if (count > MAX_CONTEXT)
        return false;
    GInfo* g = c->b->g;
    pos[0]   = i;
    u8 id0 = g[i].lig_id, comp0 = g[i].lig_comp;
    for (int k = 1; k < count; k++) {
        int j = seek(c, pos[k - 1], 1, c->flag, false, s, k - 1);
        if (j < 0)
            return false;
        if (id0 && comp0) {
            if (g[j].lig_id != id0 || g[j].lig_comp != comp0)
                return false;
        } else if (g[j].lig_id && g[j].lig_comp && g[j].lig_id != id0)
            return false;
        pos[k] = j;
    }
    return true;
}

/**
 * Substitute the glyph id and update its class, to guess when GDEF has none.
 * @param c (Ctx*)
 * @param g (GInfo*)
 * @param gid (u32)
 * @param guess (u16)
 * @return (void)
 */
static void set_glyph(Ctx* c, GInfo* g, u32 gid, u16 guess) {
    g->gid = gid;
    g->flags |= GF_SUBST;
    if (ot_has_glyph_classes(c->f))
        g->props = gdef_props(c->f, gid);
    else if (guess)
        g->props = guess;
}

static bool apply_at(Ctx* c, int lookup, int* i);

/**
 * Apply the nested lookups of a context match, tracking glyphs that come and go.
 * @param c (Ctx*)
 * @param pos (int*)
 * @param count (int)
 * @param end (int*)
 * @param recs (Tab)
 * @param nrec (int)
 * @return (void)
 */
static void run_records(Ctx* c, int* pos, int count, int* end, Tab recs, int nrec) {
    GBuf* b = c->b;
    int p[MAX_CONTEXT * 2];
    memcpy(p, pos, sizeof(int) * (size_t)count);
    for (int r = 0; r < nrec && b->ops > 0; r++) {
        int idx = t16(recs, 4 * (u64)r), before = b->n;
        if (idx >= count || p[idx] >= b->n)
            continue;
        int at = p[idx];
        b->ops--;
        if (!apply_at(c, t16(recs, 4 * (u64)r + 2), &at))
            continue;
        int d = b->n - before;
        if (!d)
            continue;
        *end += d;
        if (*end < p[idx]) {
            d += p[idx] - *end;
            *end = p[idx];
        }
        int next = idx + 1;
        if (d > 0) {
            if (d + count > (int)ARRAY_LEN(p))
                break;
            memmove(p + next + d, p + next, sizeof(int) * (size_t)(count - next));
        } else {
            d = MAX(d, next - count);
            memmove(p + next, p + next - d, sizeof(int) * (size_t)(count - next + d));
        }
        count += d;
        int fresh = d > 0 ? next + d : next;
        for (int j = next; j < fresh; j++)
            p[j] = p[j - 1] + 1;
        for (int j = fresh; j < count; j++)
            p[j] += d;
    }
    *end = CLAMP(*end, 0, b->n);
}

/**
 * Match a rule with its backtrack and lookahead, then run its lookups and advance *i.
 * @param c (Ctx*)
 * @param i (int*)
 * @param in (const Seq*)
 * @param count (int)
 * @param bt (const Seq*)
 * @param la (const Seq*)
 * @param recs (Tab)
 * @param nrec (int)
 * @return (bool)
 */
static bool context_rule(Ctx* c, int* i, const Seq* in, int count, const Seq* bt, const Seq* la,
                         Tab recs, int nrec) {
    int pos[MAX_CONTEXT];
    if (count < 1 || !match_input(c, *i, in, count, pos))
        return false;
    for (int k = 0, j = *i; k < bt->n; k++)
        if ((j = seek(c, j, -1, c->flag, true, bt, k)) < 0)
            return false;
    for (int k = 0, j = pos[count - 1]; k < la->n; k++)
        if ((j = seek(c, j, 1, c->flag, true, la, k)) < 0)
            return false;
    int end = pos[count - 1] + 1, start = *i;
    run_records(c, pos, count, &end, recs, nrec);
    *i = MAX(end, c->which ? start + 1 : start);
    return true;
}

/**
 * Apply a context or chained context subtable at *i.
 * @param c (Ctx*)
 * @param t (Tab)
 * @param i (int*)
 * @param chain (bool)
 * @return (bool)
 */
static bool apply_context(Ctx* c, Tab t, int* i, bool chain) {
    u32 gid  = c->b->g[*i].gid;
    int fmt  = t16(t, 0);
    Seq none = {.kind = M_ANY};
    if (fmt == 3) {
        u32 o  = 2;
        Seq bt = none, in = none, la = none;
        int count, nrec;
        if (chain) {
            bt = (Seq){M_COVER, tsub(t, o + 2), t, t16(t, o)};
            o += 2 + 2 * (u32)bt.n;
            count = t16(t, o);
            in    = (Seq){M_COVER, tsub(t, o + 4), t, count};
            o += 2 + 2 * (u32)count;
            if (coverage(tsub(t, t16(t, (u64)o - 2 * (u64)count)), gid) < 0)
                return false;
            la = (Seq){M_COVER, tsub(t, o + 2), t, t16(t, o)};
            o += 2 + 2 * (u32)la.n;
            nrec = t16(t, o);
            o += 2;
        } else {
            count = t16(t, 2), nrec = t16(t, 4);
            if (coverage(tsub(t, t16(t, 6)), gid) < 0)
                return false;
            in = (Seq){M_COVER, tsub(t, 8), t, count};
            o  = 6 + 2 * (u32)count;
        }
        return context_rule(c, i, &in, count, &bt, &la, tsub(t, o), nrec);
    }
    if (fmt != 1 && fmt != 2)
        return false;
    int cov = coverage(tsub(t, t16(t, 2)), gid);
    if (cov < 0)
        return false;
    Tab cb = {0}, ci = {0}, cl = {0};
    u32 sets = 4;
    if (fmt == 2) {
        if (chain)
            cb = tsub(t, t16(t, 4)), ci = tsub(t, t16(t, 6)), cl = tsub(t, t16(t, 8)), sets = 10;
        else
            ci = tsub(t, t16(t, 4)), sets = 6;
        cov = class_of(ci, gid);
    }
    if (cov >= t16(t, sets) || !t16(t, sets + 2 + 2 * (u64)cov))
        return false;
    Tab rs         = tsub(t, t16(t, sets + 2 + 2 * (u64)cov));
    MatchKind kind = fmt == 2 ? M_CLASS : M_GID;
    for (int k = 0, n = t16(rs, 0); k < n && c->b->ops > 0; k++) {
        Tab r = tsub(rs, t16(rs, 2 + 2 * (u64)k));
        c->b->ops--;
        Seq bt = none, la = none, in;
        int count, nrec;
        u32 o = 0;
        if (chain) {
            bt    = (Seq){kind, tsub(r, 2), cb, t16(r, 0)};
            o     = 2 + 2 * (u32)bt.n;
            count = t16(r, o);
            if (!count)
                continue;
            in = (Seq){kind, tsub(r, o + 2), ci, count};
            o += 2 + 2 * (u32)(count - 1);
            la = (Seq){kind, tsub(r, o + 2), cl, t16(r, o)};
            o += 2 + 2 * (u32)la.n;
            nrec = t16(r, o);
            o += 2;
        } else {
            count = t16(r, 0), nrec = t16(r, 2);
            if (!count)
                continue;
            in = (Seq){kind, tsub(r, 4), ci, count};
            o  = 4 + 2 * (u32)(count - 1);
        }
        if (context_rule(c, i, &in, count, &bt, &la, tsub(r, o), nrec))
            return true;
    }
    return false;
}

/**
 * Replace the matched glyphs by a ligature and renumber the marks attached to them.
 * @param c (Ctx*)
 * @param pos (int*)
 * @param count (int)
 * @param lig (u32)
 * @return (void)
 */
static void ligate(Ctx* c, int* pos, int count, u32 lig) {
    GBuf* b = c->b;
    gbuf_merge(b, pos[0], pos[count - 1] + 1);
    GInfo* g = b->g;

    bool is_lig = !(g[pos[0]].props & (GP_BASE | GP_MARK));
    int total   = num_comps(&g[pos[0]]);
    for (int k = 1; k < count; k++) {
        if (!(g[pos[k]].props & GP_MARK))
            is_lig = true;
        total += num_comps(&g[pos[k]]);
    }
    u8 id = 0;
    if (is_lig) {
        if (++b->lig_serial == 0)
            b->lig_serial = 1;
        id = b->lig_serial;
    }
    u8 last_id = g[pos[0]].lig_id;
    int last_n = num_comps(&g[pos[0]]), sofar = last_n;
    GInfo* first = &g[pos[0]];
    if (is_lig)
        first->lig_id = id, first->lig_comp = 0, first->lig_n = (u8)MIN(total, 255);
    set_glyph(c, first, lig, is_lig ? GP_LIG : 0);
    first->flags |= GF_LIGATED;
    first->flags &= (u8)~GF_MULT;
    int removed = 0;
    for (int k = 1; k < count; k++) {
        if (is_lig)
            for (int j = pos[k - 1] + 1; j < pos[k]; j++) {
                GInfo* m  = &g[j - removed];
                int comp  = m->lig_comp ? m->lig_comp : last_n;
                m->lig_id = id, m->lig_comp = (u8)MIN(sofar - last_n + MIN(comp, last_n), 255);
            }
        GInfo* del = &g[pos[k] - removed];
        last_id = del->lig_id, last_n = num_comps(del);
        sofar += last_n;
        gbuf_delete(b, pos[k] - removed, 1);
        removed++;
    }
    if (last_id && is_lig)
        for (int j = pos[count - 1] - removed + 1;
             j < b->n && g[j].lig_id == last_id && g[j].lig_comp; j++)
            g[j].lig_id   = id,
            g[j].lig_comp = (u8)MIN(sofar - last_n + MIN(g[j].lig_comp, last_n), 255);
}

/**
 * Replace a glyph by several, or by none (lookup type 2).
 * @param c (Ctx*)
 * @param t (Tab)
 * @param cov (int)
 * @param i (int*)
 * @return (bool)
 */
static bool multiple_subst(Ctx* c, Tab t, int cov, int* i) {
    GBuf* b  = c->b;
    GInfo* g = &b->g[*i];
    if (t16(t, 0) != 1 || cov >= t16(t, 4))
        return false;
    Tab s = tsub(t, t16(t, 6 + 2 * (u64)cov));
    int n = t16(s, 0);
    if (n == 0) {
        if (*i + 1 < b->n)
            gbuf_merge(b, *i, *i + 2);
        else if (*i > 0)
            gbuf_merge(b, *i - 1, *i + 1);
        gbuf_delete(b, *i, 1);
        return true;
    }
    if (n == 1) {
        set_glyph(c, g, t16(s, 2), 0);
        ++*i;
        return true;
    }
    if (b->n + n > b->max_len)
        return false;
    gbuf_insert(b, *i + 1, n - 1);
    g           = &b->g[*i];
    u16 guess   = g->props & GP_LIG ? GP_BASE : 0;
    bool in_lig = g->lig_id && g->lig_comp;
    for (int k = 1; k < n; k++)
        g[k] = g[0];
    for (int k = 0; k < n; k++) {
        set_glyph(c, &g[k], t16(s, 2 + 2 * (u64)k), guess);
        g[k].flags |= GF_MULT;
        if (!in_lig)
            g[k].lig_id = 0, g[k].lig_comp = (u8)MIN(k, 255), g[k].lig_n = 0;
    }
    *i += n;
    return true;
}

/**
 * Replace a sequence of glyphs by the first ligature that matches (lookup type 4).
 * @param c (Ctx*)
 * @param t (Tab)
 * @param cov (int)
 * @param i (int*)
 * @return (bool)
 */
static bool ligature_subst(Ctx* c, Tab t, int cov, int* i) {
    GBuf* b  = c->b;
    GInfo* g = &b->g[*i];
    if (t16(t, 0) != 1 || cov >= t16(t, 4))
        return false;
    Tab s = tsub(t, t16(t, 6 + 2 * (u64)cov));
    for (int k = 0, n = t16(s, 0); k < n && b->ops > 0; k++) {
        Tab l     = tsub(s, t16(s, 2 + 2 * (u64)k));
        int count = t16(l, 2), pos[MAX_CONTEXT];
        b->ops--;
        if (count < 1)
            continue;
        if (count == 1) {
            set_glyph(c, g, t16(l, 0), 0);
            ++*i;
            return true;
        }
        Seq in = {M_GID, tsub(l, 4), {0}, count - 1};
        if (!match_input(c, *i, &in, count, pos))
            continue;
        ligate(c, pos, count, t16(l, 0));
        *i = pos[count - 1] - (count - 1) + 1;
        return true;
    }
    return false;
}

/**
 * Replace a glyph by its context while the caller walks backwards (lookup type 8).
 * @param c (Ctx*)
 * @param t (Tab)
 * @param cov (int)
 * @param at (int)
 * @return (bool)
 */
static bool reverse_chain_subst(Ctx* c, Tab t, int cov, int at) {
    int nb = t16(t, 4);
    Seq bt = {M_COVER, tsub(t, 6), t, nb};
    u32 o  = 6 + 2 * (u32)nb;
    Seq la = {M_COVER, tsub(t, o + 2), t, t16(t, o)};
    o += 2 + 2 * (u32)la.n;
    if (cov >= t16(t, o))
        return false;
    for (int k = 0, j = at; k < bt.n; k++)
        if ((j = seek(c, j, -1, c->flag, true, &bt, k)) < 0)
            return false;
    for (int k = 0, j = at; k < la.n; k++)
        if ((j = seek(c, j, 1, c->flag, true, &la, k)) < 0)
            return false;
    set_glyph(c, &c->b->g[at], t16(t, o + 2 + 2 * (u64)cov), 0);
    return true;
}

/**
 * Apply a GSUB subtable at *i and advance it; false when it does not match.
 * @param c (Ctx*)
 * @param type (int)
 * @param t (Tab)
 * @param i (int*)
 * @return (bool)
 */
static bool apply_gsub(Ctx* c, int type, Tab t, int* i) {
    GInfo* g = &c->b->g[*i];
    int fmt  = t16(t, 0);
    if (type == 5)
        return apply_context(c, t, i, false);
    if (type == 6)
        return apply_context(c, t, i, true);
    int cov = coverage(tsub(t, t16(t, 2)), g->gid);
    if (cov < 0)
        return false;
    switch (type) {
    case 1:
        if (fmt == 1)
            set_glyph(c, g, (g->gid + t16(t, 4)) & 0xFFFF, 0);
        else if (fmt == 2 && cov < t16(t, 4))
            set_glyph(c, g, t16(t, 6 + 2 * (u64)cov), 0);
        else
            return false;
        ++*i;
        return true;
    case 2:
        return multiple_subst(c, t, cov, i);
    case 3: {
        if (fmt != 1 || cov >= t16(t, 4))
            return false;
        Tab s   = tsub(t, t16(t, 6 + 2 * (u64)cov));
        int alt = c->value;
        if (alt < 1 || alt > t16(s, 0))
            return false;
        set_glyph(c, g, t16(s, 2 * (u64)alt), 0);
        ++*i;
        return true;
    }
    case 4:
        return ligature_subst(c, t, cov, i);
    case 8:
        return reverse_chain_subst(c, t, cov, *i);
    }
    return false;
}

/**
 * Return the variation delta of a value; 0 for hinting devices and default instances.
 * @param c (Ctx*)
 * @param base (Tab)
 * @param off (u32)
 * @return (f32)
 */
static f32 device(Ctx* c, Tab base, u32 off) {
    if (!off || !c->f->coords)
        return 0;
    Tab d = tsub(base, off);
    if (t16(d, 4) != 0x8000)
        return 0;
    var_prepare(c->f);
    return vs_delta(&c->f->gdef_vs, t16(d, 0), t16(d, 2));
}

/**
 * Return the size in bytes of a ValueRecord.
 * @param fmt (u32)
 * @return (int)
 */
static int value_size(u32 fmt) { return 2 * __builtin_popcount(fmt & 0xFF); }

/**
 * Add a ValueRecord to a glyph position; vertical advances are ignored.
 * @param c (Ctx*)
 * @param p (GPosn*)
 * @param fmt (u32)
 * @param base (Tab)
 * @param o (u32)
 * @return (void)
 */
static void add_value(Ctx* c, GPosn* p, u32 fmt, Tab base, u32 o) {
    f32 v[4] = {0};
    for (int i = 0; i < 4; i++)
        if (fmt & (1u << i))
            v[i] = ti16(base, o), o += 2;
    for (int i = 0; i < 4; i++)
        if (fmt & (0x10u << i))
            v[i] += device(c, base, t16(base, o)), o += 2;
    p->xo += v[0], p->yo += v[1], p->xa += v[2];
}

/**
 * Read an anchor point with its variation deltas.
 * @param c (Ctx*)
 * @param t (Tab)
 * @param x (f32*)
 * @param y (f32*)
 * @return (void)
 */
static void anchor(Ctx* c, Tab t, f32* x, f32* y) {
    *x = ti16(t, 2), *y = ti16(t, 4);
    if (t16(t, 0) == 3)
        *x += device(c, t, t16(t, 6)), *y += device(c, t, t16(t, 8));
}

/**
 * Attach mark glyph i to glyph j by their anchors; false when either anchor is missing.
 * @param c (Ctx*)
 * @param marks (Tab)
 * @param mi (int)
 * @param base (Tab)
 * @param row_off (u32)
 * @param row (int)
 * @param nclass (int)
 * @param i (int)
 * @param j (int)
 * @return (bool)
 */
static bool attach_mark(Ctx* c, Tab marks, int mi, Tab base, u32 row_off, int row, int nclass,
                        int i, int j) {
    if (mi >= t16(marks, 0))
        return false;
    int cls = t16(marks, 2 + 4 * (u64)mi);
    if (cls >= nclass)
        return false;
    u32 ao = t16(base, row_off + 2 * ((u64)row * (u64)nclass + (u64)cls));
    if (!ao)
        return false;
    f32 mx, my, bx, by;
    anchor(c, tsub(marks, t16(marks, 4 + 4 * (u64)mi)), &mx, &my);
    anchor(c, tsub(base, ao), &bx, &by);
    GPosn* p = &c->b->pos[i];
    p->xo = bx - mx, p->yo = by - my;
    p->attach = j - i, p->attach_kind = 1;
    return true;
}

/**
 * The child is being re-parented: turn its old chain around so that the chain hangs off the child.
 * @param p (GPosn*)
 * @param n (int)
 * @param i (int)
 * @param parent (int)
 * @return (void)
 */
static void unlink_cursive(GPosn* p, int n, int i, int parent) {
    if (p[i].attach_kind != 2)
        return;
    int chain   = p[i].attach;
    f32 yo      = p[i].yo;
    p[i].attach = 0;
    for (int guard = 0; chain && guard < n; guard++) {
        int j = i + chain;
        if (j < 0 || j >= n || j == parent)
            return;
        int next = p[j].attach_kind == 2 ? p[j].attach : 0;
        f32 nyo  = p[j].yo;
        p[j].yo = -yo, p[j].attach = -chain, p[j].attach_kind = 2;
        i = j, chain = next, yo = nyo;
    }
}

/**
 * Kern a pair of glyphs (lookup type 2).
 * @param c (Ctx*)
 * @param t (Tab)
 * @param cov (int)
 * @param i (int*)
 * @return (bool)
 */
static bool pair_pos(Ctx* c, Tab t, int cov, int* i) {
    GInfo* g   = c->b->g;
    GPosn* pos = c->b->pos;
    Seq any    = {.kind = M_ANY};
    int fmt = t16(t, 0), at = *i;
    int j = seek(c, at, 1, c->flag, false, &any, 0);
    if (j < 0)
        return false;
    u32 v1 = t16(t, 4), v2 = t16(t, 6);
    u32 s1 = (u32)value_size(v1), s2 = (u32)value_size(v2);
    if (fmt == 1) {
        if (cov >= t16(t, 8))
            return false;
        Tab ps  = tsub(t, t16(t, 10 + 2 * (u64)cov));
        u32 rec = 2 + s1 + s2, lo = 0, hi = t16(ps, 0), gid = g[j].gid;
        while (lo < hi) {
            u32 m = (lo + hi) / 2, v = t16(ps, 2 + (u64)m * rec);
            if (gid < v) {
                hi = m;
                continue;
            }
            if (gid > v) {
                lo = m + 1;
                continue;
            }
            u32 o = 2 + m * rec + 2;
            add_value(c, &pos[at], v1, ps, o);
            add_value(c, &pos[j], v2, ps, o + s1);
            *i = v2 ? j + 1 : j;
            return true;
        }
        return false;
    }
    if (fmt != 2)
        return false;
    int k1 = class_of(tsub(t, t16(t, 8)), g[at].gid), k2 = class_of(tsub(t, t16(t, 10)), g[j].gid),
        n1 = t16(t, 12), n2 = t16(t, 14);
    if (k1 >= n1 || k2 >= n2)
        return false;
    u32 o = 16 + (u32)(k1 * n2 + k2) * (s1 + s2);
    add_value(c, &pos[at], v1, t, o);
    add_value(c, &pos[j], v2, t, o + s1);
    *i = v2 ? j + 1 : j;
    return true;
}

/**
 * Join the exit of the glyph before to the entry of this one (lookup type 3).
 * @param c (Ctx*)
 * @param t (Tab)
 * @param cov (int)
 * @param i (int*)
 * @return (bool)
 */
static bool cursive_pos(Ctx* c, Tab t, int cov, int* i) {
    GBuf* b    = c->b;
    GInfo* g   = b->g;
    GPosn* pos = b->pos;
    Seq any    = {.kind = M_ANY};
    int fmt = t16(t, 0), at = *i;
    if (fmt != 1 || cov >= t16(t, 4) || !t16(t, 6 + 4 * (u64)cov))
        return false;
    int p = seek(c, at, -1, c->flag, false, &any, 0);
    if (p < 0)
        return false;
    int pc = coverage(tsub(t, t16(t, 2)), g[p].gid);
    if (pc < 0 || pc >= t16(t, 4) || !t16(t, 8 + 4 * (u64)pc))
        return false;
    f32 ex, ey, nx, ny;
    anchor(c, tsub(t, t16(t, 8 + 4 * (u64)pc)), &ex, &ey);
    anchor(c, tsub(t, t16(t, 6 + 4 * (u64)cov)), &nx, &ny);
    if (!b->rtl) {
        pos[p].xa = ex + pos[p].xo;
        f32 d     = nx + pos[at].xo;
        pos[at].xa -= d, pos[at].xo -= d;
    } else {
        f32 d = ex + pos[p].xo;
        pos[p].xa -= d, pos[p].xo -= d;
        pos[at].xa = nx + pos[at].xo;
    }
    int child = p, parent = at;
    f32 yo = ny - ey;
    if (!(c->flag & 1))
        child = at, parent = p, yo = -yo;
    unlink_cursive(pos, b->n, child, parent);
    pos[child].attach_kind = 2, pos[child].attach = parent - child, pos[child].yo = yo;
    if (pos[parent].attach == child - parent)
        pos[parent].attach = 0, pos[parent].yo = 0;
    ++*i;
    return true;
}

/**
 * Attach a mark to a base glyph (lookup type 4) or a ligature component (type 5).
 * @param c (Ctx*)
 * @param type (int)
 * @param t (Tab)
 * @param cov (int)
 * @param i (int*)
 * @return (bool)
 */
static bool mark_to_base(Ctx* c, int type, Tab t, int cov, int* i) {
    GInfo* g = c->b->g;
    Seq any  = {.kind = M_ANY};
    int at   = *i;
    int j    = at;
    for (;;) {
        j = seek(c, j, -1, 8, false, &any, 0);
        if (j < 0)
            return false;
        const GInfo* q = &g[j];
        if (type == 5 || !(q->flags & GF_MULT) || q->lig_comp == 0 || j == 0 ||
            g[j - 1].props & GP_MARK || !(g[j - 1].flags & GF_MULT) ||
            q->lig_id != g[j - 1].lig_id || q->lig_comp != g[j - 1].lig_comp + 1 ||
            coverage(tsub(t, t16(t, 4)), q->gid) >= 0)
            break;
    }
    int bc = coverage(tsub(t, t16(t, 4)), g[j].gid), nclass = t16(t, 6);
    if (bc < 0)
        return false;
    Tab marks = tsub(t, t16(t, 8)), arr = tsub(t, t16(t, 10));
    if (bc >= t16(arr, 0))
        return false;
    bool ok;
    if (type == 4)
        ok = attach_mark(c, marks, cov, arr, 2, bc, nclass, at, j);
    else {
        Tab la = tsub(arr, t16(arr, 2 + 2 * (u64)bc));
        int n = t16(la, 0), comp = n - 1;
        if (!n)
            return false;
        if (g[j].lig_id && g[j].lig_id == g[at].lig_id && g[at].lig_comp)
            comp = MIN(n, g[at].lig_comp) - 1;
        ok = attach_mark(c, marks, cov, la, 2, comp, nclass, at, j);
    }
    if (ok)
        ++*i;
    return ok;
}

/**
 * Attach a mark to the mark before it (lookup type 6).
 * @param c (Ctx*)
 * @param t (Tab)
 * @param cov (int)
 * @param i (int*)
 * @return (bool)
 */
static bool mark_to_mark(Ctx* c, Tab t, int cov, int* i) {
    GInfo* g = c->b->g;
    Seq any  = {.kind = M_ANY};
    int at   = *i;
    int j    = seek(c, at, -1, c->flag & (u16)~0x0E, false, &any, 0);
    if (j < 0 || !(g[j].props & GP_MARK))
        return false;
    u8 id1 = g[at].lig_id, id2 = g[j].lig_id, c1 = g[at].lig_comp, c2 = g[j].lig_comp;
    if (g[at].flags & GF_MULT && !id1)
        c1 = 0;
    if (g[j].flags & GF_MULT && !id2)
        c2 = 0;
    if (id1 == id2 ? id1 && c1 != c2 : !((id1 && !c1) || (id2 && !c2)))
        return false;
    int bc  = coverage(tsub(t, t16(t, 4)), g[j].gid);
    Tab arr = tsub(t, t16(t, 10));
    if (bc < 0 || bc >= t16(arr, 0) ||
        !attach_mark(c, tsub(t, t16(t, 8)), cov, arr, 2, bc, t16(t, 6), at, j))
        return false;
    ++*i;
    return true;
}

/**
 * Apply a GPOS subtable at *i and advance it; false when it does not match.
 * @param c (Ctx*)
 * @param type (int)
 * @param t (Tab)
 * @param i (int*)
 * @return (bool)
 */
static bool apply_gpos(Ctx* c, int type, Tab t, int* i) {
    if (type == 7)
        return apply_context(c, t, i, false);
    if (type == 8)
        return apply_context(c, t, i, true);
    int cov = coverage(tsub(t, t16(t, 2)), c->b->g[*i].gid);
    if (cov < 0)
        return false;
    switch (type) {
    case 1: {
        GPosn* pos = &c->b->pos[*i];
        u32 vf = t16(t, 4), fmt = t16(t, 0);
        if (fmt == 1)
            add_value(c, pos, vf, t, 6);
        else if (fmt == 2 && cov < t16(t, 6))
            add_value(c, pos, vf, t, 8 + (u32)cov * (u32)value_size(vf));
        else
            return false;
        ++*i;
        return true;
    }
    case 2:
        return pair_pos(c, t, cov, i);
    case 3:
        return cursive_pos(c, t, cov, i);
    case 4:
    case 5:
        return mark_to_base(c, type, t, cov, i);
    case 6:
        return mark_to_mark(c, t, cov, i);
    }
    return false;
}

/**
 * Return the lookup table at an index; empty when absent.
 * @param table (Tab)
 * @param index (int)
 * @return (Tab)
 */
static Tab lookup_at(Tab table, int index) {
    Tab list = tsub(table, t16(table, 8));
    return t16(table, 8) && index < t16(list, 0) ? tsub(list, t16(list, 2 + 2 * (u64)index))
                                                 : (Tab){0};
}

/**
 * Resolves subtable k through extension lookups.
 * @param lk (Tab)
 * @param which (int)
 * @param k (int)
 * @param type (int*)
 * @return (Tab)
 */
static Tab subtable(Tab lk, int which, int k, int* type) {
    *type = t16(lk, 0);
    Tab s = tsub(lk, t16(lk, 6 + 2 * (u64)k));
    if (*type == (which ? 9 : 7)) {
        *type = t16(s, 2);
        if (*type == (which ? 9 : 7) || t16(s, 0) != 1)
            return (Tab){0};
        s = tsub(s, t32(s, 4));
    }
    return s;
}

/**
 * Apply the first subtable of a lookup that matches at *i.
 * @param c (Ctx*)
 * @param lk (Tab)
 * @param i (int*)
 * @return (bool)
 */
static bool apply_subtables(Ctx* c, Tab lk, int* i) {
    for (int k = 0, n = t16(lk, 4); k < n && c->b->ops > 0; k++) {
        int type;
        Tab s = subtable(lk, c->which, k, &type);
        c->b->ops--;
        if (s.n && (c->which ? apply_gpos(c, type, s, i) : apply_gsub(c, type, s, i)))
            return true;
    }
    return false;
}

/**
 * Load the flag and mark filtering set of a lookup into c.
 * @param c (Ctx*)
 * @param lk (Tab)
 * @return (void)
 */
static void set_lookup_flags(Ctx* c, Tab lk) {
    c->flag = t16(lk, 2);
    c->set  = c->flag & 0x10 ? t16(lk, 6 + 2 * (u64)t16(lk, 4)) : 0;
}

/**
 * Apply a lookup at *i as a nested one; false when it does not match or is too deep.
 * @param c (Ctx*)
 * @param lookup (int)
 * @param i (int*)
 * @return (bool)
 */
static bool apply_at(Ctx* c, int lookup, int* i) {
    if (c->depth >= MAX_NESTING)
        return false;
    Tab lk = lookup_at(c->table, lookup);
    if (!lk.n)
        return false;
    u16 flag = c->flag, set = c->set;
    set_lookup_flags(c, lk);
    c->depth++;
    bool ok = props_ok(c, &c->b->g[*i], c->flag) && apply_subtables(c, lk, i);
    c->depth--;
    c->flag = flag, c->set = set;
    return ok;
}

/**
 * Return the coverage table of the first glyph that a subtable matches.
 * @param s (Tab)
 * @param which (int)
 * @param type (int)
 * @return (Tab)
 */
static Tab first_coverage(Tab s, int which, int type) {
    int fmt = t16(s, 0), chain = which ? 8 : 6;
    if (type == chain && fmt == 3)
        return tsub(s, t16(s, 6 + 2 * (u64)t16(s, 2)));
    if (type == chain - 1 && fmt == 3)
        return tsub(s, t16(s, 6));
    return tsub(s, t16(s, 2));
}

/**
 * Return a bit set of the glyphs a lookup can start with, cached; NULL for a bad index.
 * @param f (Font*)
 * @param which (int)
 * @param index (int)
 * @return (const u64*)
 */
static const u64* lookup_cover(Font* f, int which, int index) {
    Tab table = ot_table(f, which);
    if (!f->accel[which]) {
        f->naccel[which] = t16(tsub(table, t16(table, 8)), 0);
        f->accel[which]  = xcalloc((size_t)f->naccel[which] + 1, sizeof(LookupAccel));
    }
    if (index >= f->naccel[which])
        return NULL;
    LookupAccel* a = &f->accel[which][index];
    if (a->cover)
        return a->cover;
    size_t words = ((size_t)f->nglyphs + 63) / 64;
    a->cover     = xcalloc(words + 1, sizeof(u64));
    Tab lk       = lookup_at(table, index);
    i64 budget   = 4 * (i64)f->nglyphs + 200000;
    for (int k = 0, n = t16(lk, 4); k < n; k++) {
        int type;
        Tab s = subtable(lk, which, k, &type), cv = s.n ? first_coverage(s, which, type) : (Tab){0};
        int fmt = t16(cv, 0), m = t16(cv, 2);
        for (int j = 0; j < m; j++) {
            u32 lo = t16(cv, 4 + (fmt == 2 ? 6 : 2) * (u64)j),
                hi = fmt == 2 ? t16(cv, 6 + 6 * (u64)j) : lo;
            budget -= 1 + (hi >= lo ? hi - lo : 0);
            if (budget < 0) {
                memset(a->cover, 0xFF, words * sizeof(u64));
                return a->cover;
            }
            for (u32 g = lo; g <= hi && g < (u32)f->nglyphs; g++)
                a->cover[g / 64] |= 1ull << (g % 64);
        }
    }
    return a->cover;
}

/**
 * Apply a lookup of a plan to the whole buffer, within the budget b->ops.
 * @param b (GBuf*)
 * @param which (int)
 * @param l (const PlanLookup*)
 * @return (void)
 */
void ot_apply(GBuf* b, int which, const PlanLookup* l) {
    Tab table = ot_table(b->f, which), lk = lookup_at(table, l->index);
    const u64* cover = lookup_cover(b->f, which, l->index);
    if (!lk.n || !cover)
        return;
    Ctx c = {.b         = b,
             .f         = b->f,
             .table     = table,
             .which     = which,
             .mask      = l->mask,
             .value     = l->value,
             .auto_zwnj = l->auto_zwnj,
             .auto_zwj  = l->auto_zwj,
             .per_syl   = l->per_syl};
    set_lookup_flags(&c, lk);
    u32 ng = (u32)b->f->nglyphs;
#define CAN(g)                                                                                     \
    ((g)->gid < ng && cover[(g)->gid / 64] >> ((g)->gid % 64) & 1 && (g)->mask & l->mask &&        \
     props_ok(&c, (g), c.flag))
    int type = t16(lk, 0);
    if (!which && type == 7)
        subtable(lk, 0, 0, &type);
    if (!which && type == 8) {
        for (int i = b->n - 1; i >= 0; i--) {
            int j = i;
            if (CAN(&b->g[i]))
                apply_subtables(&c, lk, &j);
        }
        return;
    }
    for (int i = 0; i < b->n && b->ops > 0;) {
        int start = i, n = b->n;
        if (!CAN(&b->g[i]) || !apply_subtables(&c, lk, &i)) {
            i = start + 1;
            continue;
        }
        if (i <= start && b->n >= n)
            i = start + 1;
    }
#undef CAN
}

/**
 * Tell whether a ligature set has a ligature of exactly these glyphs.
 * @param ls (Tab)
 * @param gids (const u32*)
 * @param n (int)
 * @return (bool)
 */
static bool would_ligate(Tab ls, const u32* gids, int n) {
    for (int j = 0, c = t16(ls, 0); j < c; j++) {
        Tab lg = tsub(ls, t16(ls, 2 + 2 * (u64)j));
        if (t16(lg, 2) != n)
            continue;
        int e = 1;
        while (e < n && t16(lg, 4 + 2 * (u64)(e - 1)) == gids[e])
            e++;
        if (e == n)
            return true;
    }
    return false;
}

/**
 * Tell whether a context given by coverage tables (format 3) matches exactly these glyphs.
 * @param s (Tab)
 * @param chained (bool)
 * @param gids (const u32*)
 * @param n (int)
 * @param zero_context (bool)
 * @return (bool)
 */
static bool would_match_coverage(Tab s, bool chained, const u32* gids, int n, bool zero_context) {
    u32 o = chained ? 4 + 2 * (u32)t16(s, 2) : 2;
    if (t16(s, o) != n || (chained && zero_context && (t16(s, 2) || t16(s, o + 2 + 2 * (u64)n))))
        return false;
    int e     = 1;
    u32 first = chained ? o + 2 : 6;
    while (e < n && coverage(tsub(s, t16(s, first + 2 * (u64)e)), gids[e]) >= 0)
        e++;
    return e == n;
}

/**
 * Tell whether a context rule by glyph or class (formats 1 and 2) matches exactly these glyphs.
 * @param s (Tab)
 * @param ch (bool)
 * @param cov (int)
 * @param gids (const u32*)
 * @param n (int)
 * @param zero_context (bool)
 * @return (bool)
 */
static bool would_match_rules(Tab s, bool ch, int cov, const u32* gids, int n, bool zero_context) {
    int fmt  = t16(s, 0);
    Tab ci   = fmt == 2 ? tsub(s, t16(s, ch ? 6 : 4)) : (Tab){0};
    u32 sets = fmt == 1 ? 4 : ch ? 10 : 6;
    int row  = fmt == 2 ? class_of(ci, gids[0]) : cov;
    if (row >= t16(s, sets) || !t16(s, sets + 2 + 2 * (u64)row))
        return false;
    Tab rs = tsub(s, t16(s, sets + 2 + 2 * (u64)row));
    for (int j = 0, c = t16(rs, 0); j < c; j++) {
        Tab r  = tsub(rs, t16(rs, 2 + 2 * (u64)j));
        u32 nb = ch ? t16(r, 0) : 0, o = ch ? 2 + 2 * nb : 0;
        if (t16(r, o) != n)
            continue;
        u32 vals = o + (ch ? 2 : 4);
        if (ch && zero_context && (nb || t16(r, vals + 2 * (u64)(n - 1))))
            continue;
        int e = 1;
        while (e < n &&
               t16(r, vals + 2 * (u64)(e - 1)) == (fmt == 2 ? (u32)class_of(ci, gids[e]) : gids[e]))
            e++;
        if (e == n)
            return true;
    }
    return false;
}

/**
 * Tell whether a GSUB lookup of l with a mask in mask matches exactly these n glyphs.
 * @param f (Font*)
 * @param l (const OtLookups*)
 * @param mask (u32)
 * @param gids (const u32*)
 * @param n (int)
 * @param zero_context (bool)
 * @return (bool)
 */
bool ot_would_substitute(Font* f, const OtLookups* l, u32 mask, const u32* gids, int n,
                         bool zero_context) {
    for (size_t q = 0; q < l->l.n; q++) {
        if (!(l->l.p[q].mask & mask))
            continue;
        Tab lk = lookup_at(f->gsub, l->l.p[q].index);
        for (int k = 0, m = t16(lk, 4); k < m; k++) {
            int type;
            Tab s   = subtable(lk, 0, k, &type);
            int fmt = t16(s, 0), cov = coverage(first_coverage(s, 0, type), gids[0]);
            if (cov < 0)
                continue;
            if (type >= 1 && type <= 3) {
                if (n == 1)
                    return true;
                continue;
            }
            if (type == 4) {
                if (would_ligate(tsub(s, t16(s, 6 + 2 * (u64)cov)), gids, n))
                    return true;
            } else if ((type == 5 || type == 6) && fmt == 3) {
                if (would_match_coverage(s, type == 6, gids, n, zero_context))
                    return true;
            } else if ((type == 5 || type == 6) && (fmt == 1 || fmt == 2)) {
                if (would_match_rules(s, type == 6, cov, gids, n, zero_context))
                    return true;
            }
        }
    }
    return false;
}

/**
 * Tell whether one of n coverage tables, given by offsets in arr, has the glyph.
 * @param s (Tab)
 * @param arr (Tab)
 * @param n (int)
 * @param gid (u32)
 * @return (bool)
 */
static bool cov_list(Tab s, Tab arr, int n, u32 gid) {
    for (int i = 0; i < n; i++)
        if (coverage(tsub(s, t16(arr, 2 * (u64)i)), gid) >= 0)
            return true;
    return false;
}

/**
 * Tell whether a glyph occurs in a context subtable; true when ops runs out.
 * @param s (Tab)
 * @param chain (bool)
 * @param gid (u32)
 * @param ops (i64*)
 * @return (bool)
 */
static bool ctx_touches(Tab s, bool chain, u32 gid, i64* ops) {
    int fmt = t16(s, 0);
    if (fmt == 3) {
        if (!chain)
            return cov_list(s, tsub(s, 6), t16(s, 2), gid);
        u32 o = 2;
        for (int k = 0; k < 3; k++) {
            int n = t16(s, o);
            if (cov_list(s, tsub(s, o + 2), n, gid))
                return true;
            o += 2 + 2 * (u32)n;
        }
        return false;
    }
    if (fmt == 2) {
        for (int k = 0; k < (chain ? 3 : 1); k++)
            if (class_of(tsub(s, t16(s, 4 + 2 * (u64)k)), gid))
                return true;
        return false;
    }
    if (coverage(tsub(s, t16(s, 2)), gid) >= 0)
        return true;
    for (int k = 0, n = t16(s, 4); k < n; k++) {
        Tab rs = tsub(s, t16(s, 6 + 2 * (u64)k));
        for (int j = 0, m = t16(rs, 0); j < m; j++) {
            Tab r = tsub(rs, t16(rs, 2 + 2 * (u64)j));
            u32 o = 0;
            for (int p = 0; p < (chain ? 3 : 1); p++) {
                int c = t16(r, o), used = p == (chain ? 1 : 0) ? MAX(c - 1, 0) : c;
                o += chain ? 2 : 4;
                for (int q = 0; q < used; q++)
                    if (--*ops < 0 || t16(r, o + 2 * (u64)q) == gid)
                        return true;
                o += 2 * (u32)used;
            }
        }
    }
    return false;
}

/**
 * Tell whether a glyph starts or continues a ligature of a subtable.
 * @param s (Tab)
 * @param gid (u32)
 * @param ops (i64*)
 * @return (bool)
 */
static bool ligature_touches(Tab s, u32 gid, i64* ops) {
    bool h = coverage(tsub(s, t16(s, 2)), gid) >= 0;
    for (int j = 0, m = t16(s, 4); j < m && !h; j++) {
        Tab ls = tsub(s, t16(s, 6 + 2 * (u64)j));
        for (int q = 0, c = t16(ls, 0); q < c && !h; q++) {
            Tab lg = tsub(ls, t16(ls, 2 + 2 * (u64)q));
            for (int e = 1, z = t16(lg, 2); e < z && !h; e++)
                h = --*ops < 0 || t16(lg, 2 + 2 * (u64)e) == gid;
        }
    }
    return h;
}

/**
 * Tell whether a glyph can be moved by a pair subtable, on either side.
 * @param s (Tab)
 * @param gid (u32)
 * @param ops (i64*)
 * @return (bool)
 */
static bool pair_touches(Tab s, u32 gid, i64* ops) {
    int fmt = t16(s, 0);
    bool h  = false;
    u32 v1 = t16(s, 4), v2 = t16(s, 6), rec = (u32)(value_size(v1) + value_size(v2));
    bool left = coverage(tsub(s, t16(s, 2)), gid) >= 0;
    if (fmt == 1) {
        h = left;
        for (int j = 0, m = t16(s, 8); j < m && !h; j++) {
            Tab ps = tsub(s, t16(s, 10 + 2 * (u64)j));
            for (int q = 0, c = t16(ps, 0); q < c && !h; q++)
                h = --*ops < 0 || t16(ps, 2 + (u64)q * (rec + 2)) == gid;
        }
    } else if (fmt == 2) {
        int c1 = left ? class_of(tsub(s, t16(s, 8)), gid) : -1,
            c2 = class_of(tsub(s, t16(s, 10)), gid), n1 = t16(s, 12), n2 = t16(s, 14);
        for (int j = 0; j < n2 && c1 >= 0 && !h; j++)
            for (u32 q = 0; q < rec && !h; q += 2)
                h = t16(s, 16 + (u64)(c1 * n2 + j) * rec + q) != 0;
        for (int j = 0; j < n1 && !h; j++)
            for (u32 q = 0; q < rec && !h; q += 2)
                h = t16(s, 16 + (u64)((u32)(j * n2) + (u32)c2) * rec + q) != 0;
    }
    return h;
}

/**
 * Tell whether gid takes part in a lookup; *complex is set unless it only kerns pairs.
 * @param f (Font*)
 * @param which (int)
 * @param lookup (int)
 * @param gid (u32)
 * @param complex (bool*)
 * @return (bool)
 */
bool ot_lookup_touches(Font* f, int which, int lookup, u32 gid, bool* complex) {
    Tab lk   = lookup_at(ot_table(f, which), lookup);
    bool hit = false;
    i64 ops  = 2000000;
    for (int k = 0, n = t16(lk, 4); k < n; k++) {
        int type;
        Tab s  = subtable(lk, which, k, &type);
        bool h = false;
        if ((!which && (type == 5 || type == 6)) || (which && (type == 7 || type == 8)))
            h = ctx_touches(s, type == (which ? 8 : 6), gid, &ops);
        else if (!which && type == 8)
            h = coverage(tsub(s, t16(s, 2)), gid) >= 0;
        else if (!which && type == 4) {
            h = ligature_touches(s, gid, &ops);
        } else if (which && type == 2) {
            hit |= pair_touches(s, gid, &ops);
            continue;
        } else
            h = coverage(tsub(s, t16(s, 2)), gid) >= 0;
        if (h) {
            *complex = true;
            return true;
        }
    }
    return hit;
}

/**
 * Tell whether GSUB or GPOS lists the feature, for any script.
 * @param f (Font*)
 * @param tag (const char[4])
 * @return (bool)
 */
bool font_has_feature(Font* f, const char tag[4]) {
    const u32 want    = TAG((u8)tag[0], (u8)tag[1], (u8)tag[2], (u8)tag[3]);
    const Tab both[2] = {f->gsub, f->gpos};
    for (int k = 0; k < 2; k++) {
        if (!t16(both[k], 6))
            continue;
        const Tab fl = tsub(both[k], t16(both[k], 6));
        for (u32 i = 0, n = t16(fl, 0); i < n; i++)
            if (t32(fl, 2 + 6 * (u64)i) == want)
                return true;
    }
    return false;
}
