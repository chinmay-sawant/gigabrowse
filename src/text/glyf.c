#include "internal.h"
#include <math.h>

typedef struct GPt {
    f32 x, y;
    bool on, end;
} GPt;

typedef VEC(GPt) GPts;

typedef struct GlyfCtx {
    Font* f;
    GPts pts;
    int comps;
} GlyfCtx;

#define MAX_COMPONENTS 512
#define MAX_POINTS 200000

/**
 * Return the glyf entry of a glyph; empty for a blank or invalid one.
 * @param f (Font*)
 * @param gid (u32)
 * @return (Tab)
 */
static Tab glyph_data(Font* f, u32 gid) {
    u64 a = f->loca32 ? t32(f->loca, 4 * (u64)gid) : 2 * (u64)t16(f->loca, 2 * (u64)gid);
    u64 b = f->loca32 ? t32(f->loca, 4 * (u64)gid + 4) : 2 * (u64)t16(f->loca, 2 * (u64)gid + 2);
    if ((f->loca32 ? 4 : 2) * ((u64)gid + 2) > f->loca.n || b <= a)
        return (Tab){0};
    return a < f->glyf.n ? tcut(f->glyf, a, MIN(b, f->glyf.n) - a) : (Tab){0};
}

/**
 * Phantom points 1 and 2: glyph origin and advance point.
 * @param f (Font*)
 * @param gid (u32)
 * @param t (Tab)
 * @param x (f32*)
 * @return (void)
 */
static void phantoms(Font* f, u32 gid, Tab t, f32* x) {
    f32 xmin = t.n ? ti16(t, 2) : 0;
    f32 adv  = f->nhm ? t16(f->hmtx, 4 * (u64)MIN(gid, (u32)f->nhm - 1)) : 0;
    f32 lsb  = gid < (u32)f->nhm ? ti16(f->hmtx, 4 * (u64)gid + 2)
                                 : ti16(f->hmtx, 4 * (u64)f->nhm + 2 * (u64)(gid - (u32)f->nhm));
    if (gid >= (u32)f->nhm && 4 * (u64)f->nhm + 2 * (u64)(gid - (u32)f->nhm) + 2 > f->hmtx.n)
        lsb = xmin;
    x[0] = xmin - lsb, x[1] = x[0] + adv, x[2] = x[3] = 0;
}

static bool load(GlyfCtx* c, u32 gid, int depth, f32* ph);

/**
 * Read the x or y values of np points; the flag bits say short, and same or positive.
 * @param t (Tab)
 * @param o (u64*)
 * @param flags (const u8*)
 * @param np (int)
 * @param is_short (int)
 * @param same (int)
 * @param out (f32*)
 * @return (void)
 */
static void read_coords(Tab t, u64* o, const u8* flags, int np, int is_short, int same, f32* out) {
    int v = 0;
    for (int i = 0; i < np; i++) {
        if (flags[i] & is_short) {
            int d = t8(t, (*o)++);
            v += flags[i] & same ? d : -d;
        } else if (!(flags[i] & same)) {
            v += ti16(t, *o);
            *o += 2;
        }
        out[i] = (f32)v;
    }
}

/**
 * Append the points of a simple glyph with variations applied; false when malformed.
 * @param c (GlyfCtx*)
 * @param gid (u32)
 * @param t (Tab)
 * @param nc (int)
 * @param ph (f32*)
 * @return (bool)
 */
static bool load_simple(GlyfCtx* c, u32 gid, Tab t, int nc, f32* ph) {
    Font* f = c->f;
    if (nc == 0)
        return true;
    int np = t16(t, 10 + 2 * (u64)(nc - 1)) + 1, prev = -1;
    if (np > MAX_POINTS || c->pts.n + (size_t)np > MAX_POINTS || 10 + 2 * (u64)nc > t.n)
        return false;
    u16* ends = xreallocarray(NULL, (size_t)nc, sizeof(u16));
    for (int i = 0; i < nc; i++) {
        ends[i] = t16(t, 10 + 2 * (u64)i);
        if ((int)ends[i] < prev || ends[i] >= np) {
            free(ends);
            return false;
        }
        prev = ends[i];
    }
    u64 o = 10 + 2 * (u64)nc;
    o += 2 + t16(t, o);
    if (o + (u64)np / 256 > t.n) {
        free(ends);
        return false;
    }
    u8* flags = xmalloc((size_t)np);
    for (int i = 0; i < np;) {
        u8 fl   = t8(t, o++);
        int rep = fl & 8 ? t8(t, o++) : 0;
        for (; rep >= 0 && i < np; rep--)
            flags[i++] = fl;
    }
    int n    = np + 4;
    f32 *buf = xcalloc((size_t)n * 4, sizeof(f32)), *x = buf, *y = buf + n, *dx = buf + 2 * n,
        *dy = buf + 3 * n;
    read_coords(t, &o, flags, np, 2, 16, x);
    read_coords(t, &o, flags, np, 4, 32, y);
    memcpy(x + np, ph, 4 * sizeof(f32));
    if (f->coords && gvar_apply(f, gid, x, y, n, ends, nc, dx, dy))
        for (int i = 0; i < n; i++)
            x[i] += dx[i], y[i] += dy[i];
    memcpy(ph, x + np, 4 * sizeof(f32));
    vec_reserve(&c->pts, c->pts.n + (size_t)np);
    int k = 0;
    for (int i = 0; i < np; i++) {
        bool end = false;
        while (k < nc && ends[k] == i)
            end = true, k++;
        vec_push(&c->pts, (GPt){x[i], y[i], flags[i] & 1, end});
    }
    free(ends);
    free(flags);
    free(buf);
    return true;
}

enum {
    WORDS      = 1,
    XY         = 2,
    SCALE      = 8,
    MORE       = 0x20,
    XYSCALE    = 0x40,
    TWO        = 0x80,
    METRICS    = 0x200,
    SCALED_OFF = 0x800
};

typedef struct Comp {
    u16 flags, gid;
    i32 a1, a2;
    f32 m[4];
} Comp;

/**
 * Read a component record and move *o behind it.
 * @param t (Tab)
 * @param o (u64*)
 * @return (Comp)
 */
static Comp read_component(Tab t, u64* o) {
    u16 fl = t16(t, *o);
    Comp k = {.flags = fl, .gid = t16(t, *o + 2), .m = {1, 0, 0, 1}};
    *o += 4;
    if (fl & WORDS) {
        k.a1 = fl & XY ? ti16(t, *o) : t16(t, *o);
        k.a2 = fl & XY ? ti16(t, *o + 2) : t16(t, *o + 2);
        *o += 4;
    } else {
        k.a1 = fl & XY ? (i8)t8(t, *o) : t8(t, *o);
        k.a2 = fl & XY ? (i8)t8(t, *o + 1) : t8(t, *o + 1);
        *o += 2;
    }
    if (fl & SCALE) {
        k.m[0] = k.m[3] = ti16(t, *o) / 16384.f;
        *o += 2;
    } else if (fl & XYSCALE) {
        k.m[0] = ti16(t, *o) / 16384.f, k.m[3] = ti16(t, *o + 2) / 16384.f;
        *o += 4;
    } else if (fl & TWO) {
        for (int i = 0; i < 4; i++)
            k.m[i] = ti16(t, *o + 2 * (u32)i) / 16384.f;
        *o += 8;
    }
    return k;
}

/**
 * Append the points of all components, placed and scaled; false when one is invalid.
 * @param c (GlyfCtx*)
 * @param gid (u32)
 * @param t (Tab)
 * @param depth (int)
 * @param ph (f32*)
 * @return (bool)
 */
static bool load_composite(GlyfCtx* c, u32 gid, Tab t, int depth, f32* ph) {
    VEC(Comp) cs = {0};
    u64 o        = 10;
    u16 fl;
    do {
        if (o + 6 > t.n || cs.n >= MAX_COMPONENTS)
            break;
        Comp k = read_component(t, &o);
        fl     = k.flags;
        vec_push(&cs, k);
    } while (fl & MORE);
    int n    = (int)cs.n + 4;
    f32 *buf = xcalloc((size_t)n * 4, sizeof(f32)), *x = buf, *y = buf + n, *dx = buf + 2 * n,
        *dy = buf + 3 * n;
    for (size_t i = 0; i < cs.n; i++)
        if (cs.p[i].flags & XY)
            x[i] = (f32)cs.p[i].a1, y[i] = (f32)cs.p[i].a2;
    memcpy(x + cs.n, ph, 4 * sizeof(f32));
    if (c->f->coords && gvar_apply(c->f, gid, x, y, n, NULL, 0, dx, dy))
        for (int i = 0; i < n; i++)
            x[i] += dx[i], y[i] += dy[i];
    memcpy(ph, x + cs.n, 4 * sizeof(f32));
    size_t start = c->pts.n;
    bool ok      = true;
    for (size_t i = 0; i < cs.n && ok; i++) {
        const Comp* k = &cs.p[i];
        size_t at     = c->pts.n;
        f32 sub[4];
        if (++c->comps > MAX_COMPONENTS) {
            ok = false;
            break;
        }
        if (!load(c, k->gid, depth + 1, sub)) {
            ok = false;
            break;
        }
        if (k->flags & METRICS)
            memcpy(ph, sub, sizeof sub);
        const f32* m = k->m;
        for (size_t j = at; j < c->pts.n; j++) {
            GPt* p = &c->pts.p[j];
            f32 px = p->x;
            p->x = px * m[0] + p->y * m[2], p->y = px * m[1] + p->y * m[3];
        }
        f32 ex = x[i], ey = y[i];
        if (k->flags & XY) {
            if (k->flags & SCALED_OFF)
                ex *= hypotf(m[0], m[1]), ey *= hypotf(m[2], m[3]);
        } else {
            size_t pa = start + (size_t)k->a1, pb = at + (size_t)k->a2;
            ex = ey = 0;
            if (pa < at && pb < c->pts.n)
                ex = c->pts.p[pa].x - c->pts.p[pb].x, ey = c->pts.p[pa].y - c->pts.p[pb].y;
        }
        for (size_t j = at; j < c->pts.n; j++)
            c->pts.p[j].x += ex, c->pts.p[j].y += ey;
    }
    vec_free(&cs);
    free(buf);
    return ok;
}

/**
 * Append the points of a glyph and set its phantom points; false when it is invalid.
 * @param c (GlyfCtx*)
 * @param gid (u32)
 * @param depth (int)
 * @param ph (f32*)
 * @return (bool)
 */
static bool load(GlyfCtx* c, u32 gid, int depth, f32* ph) {
    if (gid >= (u32)c->f->nglyphs || depth > 8)
        return false;
    Tab t = glyph_data(c->f, gid);
    phantoms(c->f, gid, t, ph);
    if (t.n < 10) {
        f32 zero[4] = {0}, dx[4] = {0}, dy[4] = {0};
        if (c->f->coords && gvar_apply(c->f, gid, ph, zero, 4, NULL, 0, dx, dy))
            for (int i = 0; i < 4; i++)
                ph[i] += dx[i];
        return true;
    }
    int nc = ti16(t, 0);
    return nc >= 0 ? load_simple(c, gid, t, nc, ph) : load_composite(c, gid, t, depth, ph);
}

/**
 * Append a contour of n points as quadratic curves, scaled, y down.
 * @param p (const GPt*)
 * @param n (int)
 * @param s (f32)
 * @param ox (f32)
 * @param out (Path*)
 * @return (void)
 */
static void emit(const GPt* p, int n, f32 s, f32 ox, Path* out) {
#define PX(q) (((q).x - ox) * s)
#define PY(q) (-(q).y * s)
    if (n < 2)
        return;
    int st = 0;
    while (st < n && !p[st].on)
        st++;
    GPt first;
    int count = n;
    if (st == n) {
        first = (GPt){(p[0].x + p[n - 1].x) / 2, (p[0].y + p[n - 1].y) / 2, true, false};
        st    = 0;
    } else {
        first = p[st];
        st    = (st + 1) % n;
        count = n - 1;
    }
    path_move(out, PX(first), PY(first));
    bool have = false;
    GPt q     = {0};
    for (int i = 0; i < count; i++) {
        GPt c = p[(st + i) % n];
        if (c.on) {
            if (have)
                path_quad(out, PX(q), PY(q), PX(c), PY(c));
            else
                path_line(out, PX(c), PY(c));
            have = false;
        } else {
            if (have) {
                GPt m = {(q.x + c.x) / 2, (q.y + c.y) / 2, true, false};
                path_quad(out, PX(q), PY(q), PX(m), PY(m));
            }
            q = c, have = true;
        }
    }
    if (have)
        path_quad(out, PX(q), PY(q), PX(first), PY(first));
    path_close(out);
#undef PX
#undef PY
}

/**
 * Append the outline of a glyph in em units, y down; false when it is invalid.
 * @param f (Font*)
 * @param gid (u32)
 * @param out (Path*)
 * @return (bool)
 */
bool glyf_outline(Font* f, u32 gid, Path* out) {
    if (!f->loca.n)
        return false;
    GlyfCtx c = {.f = f};
    f32 ph[4];
    bool ok = load(&c, gid, 0, ph);
    if (ok) {
        size_t s = 0;
        for (size_t i = 0; i < c.pts.n; i++)
            if (c.pts.p[i].end) {
                emit(c.pts.p + s, (int)(i + 1 - s), 1.f / f->upem, ph[0], out);
                s = i + 1;
            }
    }
    vec_free(&c.pts);
    return ok;
}

/**
 * Get the varied advance in font units from the phantom points; false on failure.
 * @param f (Font*)
 * @param gid (u32)
 * @param adv (f32*)
 * @return (bool)
 */
bool glyf_phantom_adv(Font* f, u32 gid, f32* adv) {
    if (!f->loca.n)
        return false;
    GlyfCtx c = {.f = f};
    f32 ph[4];
    bool ok = load(&c, gid, 0, ph);
    if (ok)
        *adv = roundf(ph[1] - ph[0]);
    vec_free(&c.pts);
    return ok;
}
