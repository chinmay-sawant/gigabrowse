#include "internal.h"
#include <math.h>

/**
 * Read the axes of fvar into f->axes; none when the table is malformed.
 * @param f (Font*)
 * @return (void)
 */
void var_init_axes(Font* f) {
    Tab t = f->fvar;
    int n = t16(t, 8), size = t16(t, 10);
    if (!n || n > MAX_AXES || size < 20)
        return;
    Tab ax = tsub(t, t16(t, 4));
    if (ax.n < (u32)(n * size))
        return;
    f->axes  = xcalloc((size_t)n, sizeof(Axis));
    f->naxes = n;
    for (int i = 0; i < n; i++) {
        u64 o   = (u64)i * size;
        Axis* a = &f->axes[i];
        a->tag  = t32(ax, o);
        a->min = (f32)(i32)t32(ax, o + 4) / 65536.f, a->def = (f32)(i32)t32(ax, o + 8) / 65536.f,
        a->max = (f32)(i32)t32(ax, o + 12) / 65536.f;
        a->min = MIN(a->min, a->def), a->max = MAX(a->max, a->def);
    }
}

/**
 * Map a normalized axis value through avar.
 * @param t (Tab)
 * @param axis (int)
 * @param v (f32)
 * @return (f32)
 */
static f32 avar_map(Tab t, int axis, f32 v) {
    if (t16(t, 0) != 1 || axis >= t16(t, 6))
        return v;
    u64 o = 8;
    for (int i = 0; i < axis; i++)
        o += 2 + 4 * (u64)t16(t, o);
    int n = t16(t, o);
    o += 2;
    if (o + 4 * (u64)n > t.n || !n)
        return v;
    f32 pf = 0, pt = 0;
    for (int i = 0; i < n; i++) {
        f32 from = ti16(t, o + 4 * (u64)i) / 16384.f, to = ti16(t, o + 4 * (u64)i + 2) / 16384.f;
        if (i == 0 && v <= from)
            return to + (v - from);
        if (v == from)
            return to;
        if (v < from)
            return pt + (to - pt) * (v - pf) / (from - pf);
        pf = from, pt = to;
    }
    return pt + (v - pf);
}

/**
 * Copy a font with its own caches and `coords` (taken); it is listed at, and keeps, f as its base.
 * @param f (Font*)
 * @param coords (i16*)
 * @return (Font*)
 */
static Font* derive(Font* f, i16* coords) {
    Font* g = xcalloc(1, sizeof *g);
    *g      = *f;
    g->refs = 1;
    g->uid  = font_next_uid();
    g->base = f;
    font_ref(f);
    f->data->refs++;
    g->instances.p = NULL, g->instances.n = g->instances.cap = 0;
    g->adv = g->vadv = NULL;
    g->coords        = coords;
    g->axes          = xreallocarray(NULL, (size_t)f->naxes, sizeof(Axis));
    if (f->naxes)
        memcpy(g->axes, f->axes, sizeof(Axis) * (size_t)f->naxes);
    g->hvar_vs = g->mvar_vs = g->gdef_vs = (VarStore){0};
    g->cffi                              = NULL;
    g->family                            = str_dupz(str_c(f->family));
    memset(g->accel, 0, sizeof g->accel);
    memset(g->naccel, 0, sizeof g->naccel);
    memset(&g->plans, 0, sizeof g->plans);
    g->gprops     = NULL;
    g->vars_ready = g->measured = false;
    g->space_kind               = SPACE_UNKNOWN;
    memset(&g->bitmaps, 0, sizeof g->bitmaps);
    vec_push(&f->instances, g);
    return g;
}

/**
 * Return a new reference to f with size-adjust and metric overrides, or to f when there are none.
 * @param f (Font*)
 * @param a (FontAdjust)
 * @return (Font*)
 */
Font* font_adjusted(Font* f, FontAdjust a) {
    if (a.size == 1 && isnan(a.ascent) && isnan(a.descent) && isnan(a.line_gap)) {
        font_ref(f);
        return f;
    }
    for (size_t i = 0; i < f->instances.n; i++) {
        Font* g = f->instances.p[i];
        if (g->adjusted && !memcmp(&g->adjust, &a, sizeof a)) {
            font_ref(g);
            return g;
        }
    }
    i16* coords  = NULL;
    size_t bytes = sizeof *coords * (size_t)f->naxes;
    if (f->coords) {
        coords = xmalloc(bytes);
        memcpy(coords, f->coords, bytes);
    }
    Font* g     = derive(f, coords);
    g->adjusted = true;
    g->adjust   = a;
    g->upem     = f->upem / MAX(a.size, 1e-4f);
    for (size_t k = 0; k < ARRAY_LEN(g->baselines); k++)
        g->baselines[k] *= a.size;
    return g;
}

/**
 * Return a new reference to the instance at these axis values. See internal.h.
 * @param f (Font*)
 * @param tags (const u32*)
 * @param vals (const f32*)
 * @param n (int)
 * @return (Font*)
 */
Font* font_instance(Font* f, const u32* tags, const f32* vals, int n) {
    if (f->base)
        f = f->base;
    i16 co[MAX_AXES] = {0};
    bool any         = false;
    f32 opsz         = -1;
    for (int i = 0; i < f->naxes; i++) {
        const Axis* a = &f->axes[i];
        f32 v         = a->def;
        for (int k = 0; k < n; k++)
            if (tags[k] == a->tag && isfinite(vals[k]))
                v = vals[k];
        v = CLAMP(v, a->min, a->max);
        if (a->tag == TAG('o', 'p', 's', 'z'))
            opsz = v;
        f32 c = v < a->def   ? (v - a->def) / (a->def - a->min)
                : v > a->def ? (v - a->def) / (a->max - a->def)
                             : 0;
        c     = CLAMP(avar_map(f->avar, i, c), -1, 1);
        co[i] = (i16)lroundf(c * 16384);
        any |= co[i] != 0;
    }
    if (!any) {
        font_ref(f);
        return f;
    }
    size_t bytes = sizeof(i16) * (size_t)f->naxes;
    for (size_t i = 0; i < f->instances.n; i++)
        if (!f->instances.p[i]->adjusted && !memcmp(f->instances.p[i]->coords, co, bytes)) {
            font_ref(f->instances.p[i]);
            return f->instances.p[i];
        }
    i16* own = xmalloc(bytes);
    memcpy(own, co, bytes);
    Font* g = derive(f, own);
    g->opsz = opsz;
    for (int i = 0; i < f->naxes; i++) {
        if (f->axes[i].tag == TAG('w', 'g', 'h', 't'))
            for (int k = 0; k < n; k++)
                if (tags[k] == f->axes[i].tag)
                    g->weight = (int)CLAMP(vals[k], 1, 1000);
    }
    return g;
}

/**
 * Open an item variation store and compute its region scalars at the coordinates.
 * @param vs (VarStore*)
 * @param t (Tab)
 * @param coords (const i16*)
 * @param naxes (int)
 * @return (void)
 */
void vs_init(VarStore* vs, Tab t, const i16* coords, int naxes) {
    vs->t = t;
    if (t16(t, 0) != 1 || !coords)
        return;
    Tab rl = tsub(t, t32(t, 2));
    int na = t16(rl, 0), nr = t16(rl, 2);
    if (!na || (u64)nr * na * 6 + 4 > rl.n)
        return;
    vs->nregions = nr;
    vs->scalar   = xcalloc((size_t)nr + 1, sizeof(f32));
    for (int r = 0; r < nr; r++) {
        f32 s = 1;
        for (int a = 0; a < na && s != 0; a++) {
            u64 o  = 4 + 6 * ((u64)r * na + a);
            int st = ti16(rl, o), pk = ti16(rl, o + 2), en = ti16(rl, o + 4),
                c = a < naxes ? coords[a] : 0;
            if (st > pk || pk > en || pk == 0 || (st < 0 && en > 0) || c == pk)
                continue;
            if (c <= st || c >= en)
                s = 0;
            else
                s *= c < pk ? (f32)(c - st) / (f32)(pk - st) : (f32)(en - c) / (f32)(en - pk);
        }
        vs->scalar[r] = s;
    }
}

/**
 * Free the scalars of a variation store.
 * @param vs (VarStore*)
 * @return (void)
 */
void vs_free(VarStore* vs) {
    free(vs->scalar);
    vs->scalar   = NULL;
    vs->nregions = 0;
}

/**
 * Return the delta of an item, unrounded; 0 when absent.
 * @param vs (const VarStore*)
 * @param outer (u32)
 * @param inner (u32)
 * @return (f32)
 */
f32 vs_delta(const VarStore* vs, u32 outer, u32 inner) {
    if (!vs->scalar || outer >= t16(vs->t, 6))
        return 0;
    Tab d = tsub(vs->t, t32(vs->t, 8 + 4 * (u64)outer));
    if (inner >= t16(d, 0))
        return 0;
    int wc = t16(d, 2), nr = t16(d, 4);
    bool lw = wc & 0x8000;
    wc &= 0x7FFF;
    if (wc > nr)
        return 0;
    u32 big = lw ? 4 : 2, small = lw ? 2 : 1;
    u64 row = 6 + 2 * (u64)nr + (u64)inner * ((u64)wc * big + (u64)(nr - wc) * small);
    f32 sum = 0;
    for (int i = 0; i < nr; i++) {
        u32 r = t16(d, 6 + 2 * (u64)i);
        f32 s = r < (u32)vs->nregions ? vs->scalar[r] : 0;
        u64 o = i < wc ? row + (u64)i * big : row + (u64)wc * big + (u64)(i - wc) * small;
        if (s == 0)
            continue;
        i32 v = i < wc ? (lw ? (i32)t32(d, o) : ti16(d, o)) : (lw ? ti16(d, o) : (i8)t8(d, o));
        sum += s * (f32)v;
    }
    return sum;
}

/**
 * Copy the region scalars of one ItemVariationData to out, *n of them; returns 0.
 * @param vs (const VarStore*)
 * @param outer (u32)
 * @param out (f32*)
 * @param max (int)
 * @param n (int*)
 * @return (f32)
 */
f32 vs_region_scalars(const VarStore* vs, u32 outer, f32* out, int max, int* n) {
    *n = 0;
    if (outer >= t16(vs->t, 6))
        return 0;
    Tab d  = tsub(vs->t, t32(vs->t, 8 + 4 * (u64)outer));
    int nr = MIN(t16(d, 4), max);
    for (int i = 0; i < nr; i++) {
        u32 r  = t16(d, 6 + 2 * (u64)i);
        out[i] = vs->scalar && r < (u32)vs->nregions ? vs->scalar[r] : 0;
    }
    *n = nr;
    return 0;
}

/**
 * Open the HVAR, MVAR and GDEF variation stores of an instance, once.
 * @param f (Font*)
 * @return (void)
 */
void var_prepare(Font* f) {
    if (f->vars_ready)
        return;
    f->vars_ready = true;
    if (!f->coords)
        return;
    if (f->hvar.n)
        vs_init(&f->hvar_vs, tsub(f->hvar, t32(f->hvar, 4)), f->coords, f->naxes);
    if (f->mvar.n && t16(f->mvar, 10))
        vs_init(&f->mvar_vs, tsub(f->mvar, t16(f->mvar, 10)), f->coords, f->naxes);
    if (f->gdef.n && t32(f->gdef, 0) >= 0x00010003 && t32(f->gdef, 14))
        vs_init(&f->gdef_vs, tsub(f->gdef, t32(f->gdef, 14)), f->coords, f->naxes);
}

/**
 * Return the advance delta of a glyph from HVAR; sets *ok when the table exists.
 * @param f (Font*)
 * @param gid (u32)
 * @param ok (bool*)
 * @return (f32)
 */
f32 var_hadvance(Font* f, u32 gid, bool* ok) {
    var_prepare(f);
    if (!f->hvar.n || t16(f->hvar, 0) != 1)
        return 0;
    *ok       = true;
    u32 outer = 0, inner = gid, mo = t32(f->hvar, 8);
    if (mo) {
        Tab m   = tsub(f->hvar, mo);
        int fmt = t8(m, 0), ef = t8(m, 1), sz = ((ef >> 4) & 3) + 1, ib = (ef & 15) + 1;
        u32 cnt = fmt ? t32(m, 2) : t16(m, 2), hdr = fmt ? 6 : 4;
        if (!cnt)
            return 0;
        u64 o = hdr + (u64)MIN(gid, cnt - 1) * (u32)sz;
        u32 v = 0;
        for (int i = 0; i < sz; i++)
            v = v << 8 | t8(m, o + (u32)i);
        outer = v >> ib, inner = v & ((1u << ib) - 1);
    }
    return roundf(vs_delta(&f->hvar_vs, outer, inner));
}

/**
 * Return the MVAR delta of a metric in font units, or 0.
 * @param f (Font*)
 * @param tag (u32)
 * @return (f32)
 */
f32 var_metric(Font* f, u32 tag) {
    var_prepare(f);
    int size = t16(f->mvar, 6), n = t16(f->mvar, 8);
    if (size < 8)
        return 0;
    for (int i = 0; i < n; i++) {
        u64 o = 12 + (u64)i * size;
        if (t32(f->mvar, o) == tag)
            return vs_delta(&f->mvar_vs, t16(f->mvar, o + 4), t16(f->mvar, o + 6));
    }
    return 0;
}

/**
 * Read packed point numbers into malloc'd *pts, *npts = -1 for all; return the next offset.
 * @param t (Tab)
 * @param o (u32)
 * @param pts (u16**)
 * @param npts (int*)
 * @return (u32)
 */
static u32 read_points(Tab t, u32 o, u16** pts, int* npts) {
    u32 n = t8(t, o++);
    if (n & 0x80)
        n = (n & 0x7F) << 8 | t8(t, o++);
    if (n == 0) {
        *npts = -1;
        *pts  = NULL;
        return o;
    }
    u16* p = xreallocarray(NULL, n, sizeof(u16));
    u32 i = 0, cur = 0;
    while (i < n && o < t.n) {
        u8 c = t8(t, o++);
        for (int run = (c & 0x7F) + 1; run > 0 && i < n; run--) {
            if (c & 0x80) {
                cur += t16(t, o);
                o += 2;
            } else
                cur += t8(t, o++);
            p[i++] = (u16)MIN(cur, 0xFFFF);
        }
    }
    *pts  = p;
    *npts = (int)i;
    return o;
}

/**
 * Read n packed deltas, 0 where data is missing, and return the next offset.
 * @param t (Tab)
 * @param o (u32)
 * @param d (i16*)
 * @param n (int)
 * @return (u32)
 */
static u32 read_deltas(Tab t, u32 o, i16* d, int n) {
    int i = 0;
    while (i < n && o < t.n) {
        u8 c    = t8(t, o++);
        int run = (c & 0x3F) + 1;
        for (; run > 0 && i < n; run--) {
            if (c & 0x80)
                d[i++] = 0;
            else if (c & 0x40) {
                d[i++] = ti16(t, o);
                o += 2;
            } else
                d[i++] = (i8)t8(t, o++);
        }
    }
    while (i < n)
        d[i++] = 0;
    return o;
}

/**
 * Interpolate the delta of coordinate c between two touched points.
 * @param c (f32)
 * @param c1 (f32)
 * @param c2 (f32)
 * @param d1 (f32)
 * @param d2 (f32)
 * @return (f32)
 */
static f32 iup1(f32 c, f32 c1, f32 c2, f32 d1, f32 d2) {
    if (c1 == c2)
        return d1 == d2 ? d1 : 0;
    if (c1 > c2) {
        f32 x = c1;
        c1    = c2;
        c2    = x;
        x     = d1;
        d1    = d2;
        d2    = x;
    }
    if (c <= c1)
        return d1;
    if (c >= c2)
        return d2;
    return d1 + (d2 - d1) * (c - c1) / (c2 - c1);
}

/**
 * Fill untouched points of one contour [a,b] by interpolation from its touched ones.
 * @param ox (const f32*)
 * @param oy (const f32*)
 * @param dx (f32*)
 * @param dy (f32*)
 * @param touched (const bool*)
 * @param a (int)
 * @param b (int)
 * @return (void)
 */
static void iup_contour(const f32* ox, const f32* oy, f32* dx, f32* dy, const bool* touched, int a,
                        int b) {
    int first = a;
    while (first <= b && !touched[first])
        first++;
    if (first > b)
        return;
    int cur = first;
    do {
        int nx = cur;
        do
            nx = nx == b ? a : nx + 1;
        while (!touched[nx]);
        for (int k = cur == b ? a : cur + 1; k != nx; k = k == b ? a : k + 1) {
            dx[k] = iup1(ox[k], ox[cur], ox[nx], dx[cur], dx[nx]);
            dy[k] = iup1(oy[k], oy[cur], oy[nx], dy[cur], dy[nx]);
        }
        cur = nx;
    } while (cur != first);
}

/**
 * Return the factor of a tuple at the font's coordinates; inter is NULL without a region.
 * @param f (const Font*)
 * @param peak (Tab)
 * @param inter (const Tab*)
 * @return (f32)
 */
static f32 tuple_scalar(const Font* f, Tab peak, const Tab* inter) {
    int nax = f->naxes;
    f32 s   = 1;
    for (int k = 0; k < nax && s != 0; k++) {
        int pk = ti16(peak, 2 * (u64)k), c = f->coords[k];
        if (pk == 0 || pk == c)
            continue;
        if (inter) {
            int st = ti16(*inter, 2 * (u64)k), en = ti16(*inter, 2 * (u64)(nax + k));
            if (st > pk || pk > en || (st < 0 && en > 0))
                continue;
            if (c <= st || c >= en)
                s = 0;
            else
                s *= c < pk ? (f32)(c - st) / (f32)(pk - st) : (f32)(en - c) / (f32)(en - pk);
        } else {
            if (c == 0 || (c < 0) != (pk < 0) || abs(c) > abs(pk))
                s = 0;
            else
                s *= (f32)c / (f32)pk;
        }
    }
    return s;
}

/**
 * Add the gvar deltas of a glyph to dx and dy; false when there is no gvar data at all.
 * @param f (Font*)
 * @param gid (u32)
 * @param ox (const f32*)
 * @param oy (const f32*)
 * @param n (int)
 * @param ends (const u16*)
 * @param ncont (int)
 * @param dx (f32*)
 * @param dy (f32*)
 * @return (bool)
 */
bool gvar_apply(Font* f, u32 gid, const f32* ox, const f32* oy, int n, const u16* ends, int ncont,
                f32* dx, f32* dy) {
    Tab g = f->gvar;
    if (!g.n || !f->coords || gid >= t16(g, 12) || t16(g, 4) != f->naxes)
        return false;
    int nax = f->naxes, nshared = t16(g, 6);
    bool lng   = t16(g, 14) & 1;
    Tab shared = tsub(g, t32(g, 8));
    u32 base   = t32(g, 16);
    u64 a      = lng ? t32(g, 20 + 4 * (u64)gid) : 2 * (u64)t16(g, 20 + 2 * (u64)gid);
    u64 b      = lng ? t32(g, 24 + 4 * (u64)gid) : 2 * (u64)t16(g, 22 + 2 * (u64)gid);
    if (b <= a)
        return true;
    Tab t = tcut(g, base + a, b - a);
    if (t.n < 4)
        return true;
    int ntup = t16(t, 0) & 0x0FFF;
    u32 data = t16(t, 2), hdr = 4;
    u16* shpts = NULL;
    int nsh    = -1;
    if (t16(t, 0) & 0x8000)
        data = read_points(t, data, &shpts, &nsh);
    i16* dl = xreallocarray(NULL, (size_t)n * 2, sizeof(i16));
    f32 *tx = xreallocarray(NULL, (size_t)n * 2, sizeof(f32)), *ty = tx + n;
    bool* touched = xmalloc((size_t)n);
    i64 budget    = 4000000;
    for (int i = 0; i < ntup && hdr < t.n && budget > 0; i++) {
        u16 size = t16(t, hdr), ti = t16(t, hdr + 2);
        hdr += 4;
        Tab peak = ti & 0x8000              ? tsub(t, hdr)
                   : (ti & 0xFFF) < nshared ? tsub(shared, 2 * (u64)(ti & 0xFFF) * nax)
                                            : (Tab){0};
        if (ti & 0x8000)
            hdr += 2 * (u32)nax;
        Tab inter = {0};
        if (ti & 0x4000) {
            inter = tsub(t, hdr);
            hdr += 4 * (u32)nax;
        }
        f32 s     = tuple_scalar(f, peak, ti & 0x4000 ? &inter : NULL);
        u32 start = data;
        data += size;
        if (s == 0)
            continue;
        u16* pts = shpts;
        int np   = nsh;
        bool own = ti & 0x2000;
        if (own)
            start = read_points(t, start, &pts, &np);
        int nd = np < 0 ? n : np;
        budget -= n + nd;
        if (nd > n) {
            dl = xreallocarray(dl, (size_t)nd * 2, sizeof(i16));
        }
        start = read_deltas(t, start, dl, nd);
        read_deltas(t, start, dl + nd, nd);
        if (np < 0) {
            for (int k = 0; k < n; k++)
                dx[k] += s * dl[k], dy[k] += s * dl[nd + k];
        } else {
            memset(tx, 0, sizeof(f32) * 2 * (size_t)n);
            memset(touched, 0, (size_t)n);
            for (int k = 0; k < nd; k++)
                if (pts[k] < n)
                    tx[pts[k]] += dl[k], ty[pts[k]] += dl[nd + k], touched[pts[k]] = true;
            if (ends) {
                int c0 = 0;
                for (int c = 0; c < ncont; c++) {
                    if (ends[c] >= c0)
                        iup_contour(ox, oy, tx, ty, touched, c0, ends[c]);
                    c0 = ends[c] + 1;
                }
            }
            for (int k = 0; k < n; k++)
                dx[k] += s * tx[k], dy[k] += s * ty[k];
        }
        if (own)
            free(pts);
        if (nd > n)
            dl = xreallocarray(dl, (size_t)n * 2, sizeof(i16));
    }
    free(shpts);
    free(dl);
    free(tx);
    free(touched);
    return true;
}
