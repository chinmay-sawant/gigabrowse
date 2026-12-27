#include "internal.h"
#include <math.h>

typedef struct CffIndex {
    Tab t;
    u32 count, off_size, data, end;
} CffIndex;

/**
 * Open the INDEX at off; count is 0 when it is empty or malformed.
 * @param t (Tab)
 * @param off (u32)
 * @param v2 (bool)
 * @return (CffIndex)
 */
static CffIndex index_at(Tab t, u32 off, bool v2) {
    CffIndex x = {.t = t, .end = off + (v2 ? 4 : 2)};
    x.count    = v2 ? t32(t, off) : t16(t, off);
    if (!x.count)
        return x;
    u32 h      = off + (v2 ? 4 : 2);
    x.off_size = t8(t, h);
    u64 data   = (u64)h + 1 + ((u64)x.count + 1) * x.off_size - 1;
    if (x.off_size < 1 || x.off_size > 4 || data >= t.n) {
        x.count = 0;
        return x;
    }
    x.data   = (u32)data;
    u32 last = 0;
    for (u32 i = 0; i < x.off_size; i++)
        last = last << 8 | t8(t, (u64)h + 1 + (u64)x.count * x.off_size + i);
    x.end = (u32)MIN(data + last, t.n);
    return x;
}

/**
 * Return entry i of an INDEX, empty when absent.
 * @param x (const CffIndex*)
 * @param i (u32)
 * @return (Tab)
 */
static Tab index_get(const CffIndex* x, u32 i) {
    if (i >= x->count)
        return (Tab){0};
    u64 o = (u64)x->data + 1 - ((u64)x->count + 1) * x->off_size + (u64)i * x->off_size;
    u32 a = 0, b = 0;
    for (u32 k = 0; k < x->off_size; k++)
        a = a << 8 | t8(x->t, o + k), b = b << 8 | t8(x->t, o + x->off_size + k);
    return a && b > a ? tcut(x->t, (u64)x->data + a, b - a) : (Tab){0};
}

/**
 * v as an int within [lo, hi]; lo for NaN.
 * @param v (f64)
 * @param lo (int)
 * @param hi (int)
 * @return (int)
 */
static int toi(f64 v, int lo, int hi) { return v > lo ? v < hi ? (int)v : hi : lo; }

typedef struct Dict {
    f64 v[64];
    int n;
} Dict;

/**
 * Read a packed decimal real number and advance *o behind it.
 * @param t (Tab)
 * @param o (u32*)
 * @return (f64)
 */
static f64 dict_real(Tab t, u32* o) {
    char s[64];
    int n = 0;
    for (bool done = false; !done && *o < t.n;) {
        u8 b = t8(t, (*o)++);
        for (int k = 4; k >= 0 && !done; k -= 4) {
            int d = b >> k & 15;
            if (d == 15)
                done = true;
            else if (n < 60) {
                if (d < 10)
                    s[n++] = (char)('0' + d);
                else if (d == 10)
                    s[n++] = '.';
                else if (d == 11)
                    s[n++] = 'e';
                else if (d == 12) {
                    s[n++] = 'e';
                    s[n++] = '-';
                } else if (d == 14)
                    s[n++] = '-';
            }
        }
    }
    s[n] = 0;
    return strtod(s, NULL);
}

/**
 * Returns the next operator (12 xx -> 0x0C00|xx) with its operands in d, or -1 at the end.
 * @param t (Tab)
 * @param o (u32*)
 * @param d (Dict*)
 * @return (int)
 */
static int dict_next(Tab t, u32* o, Dict* d) {
    d->n = 0;
    while (*o < t.n) {
        u8 b = t8(t, (*o)++);
        f64 v;
        if (b <= 24 && b != 23)
            return b == 12 ? 0x0C00 | t8(t, (*o)++) : b;
        if (b == 23) {
            d->n = d->n ? toi(d->v[d->n - 1], 0, d->n) : 0;
            continue;
        }
        if (b == 28)
            v = ti16(t, *o), *o += 2;
        else if (b == 29)
            v = (i32)t32(t, *o), *o += 4;
        else if (b == 30)
            v = dict_real(t, o);
        else if (b >= 32 && b <= 246)
            v = b - 139;
        else if (b >= 247 && b <= 250)
            v = (b - 247) * 256 + t8(t, (*o)++) + 108;
        else if (b >= 251 && b <= 254)
            v = -(b - 251) * 256 - t8(t, (*o)++) - 108;
        else
            continue;
        if (d->n < 64)
            d->v[d->n++] = v;
    }
    return -1;
}

/**
 * Convert a DICT operand to an unsigned offset; 0 when negative or too large.
 * @param v (f64)
 * @return (u32)
 */
static u32 du32(f64 v) { return v > 0 && v < 4294967295.0 ? (u32)v : 0; }

/**
 * Read the local subroutines and variation index from a Private DICT.
 * @param c (CffInfo*)
 * @param fd (struct CffFd*)
 * @param off (u32)
 * @param size (u32)
 * @return (void)
 */
static void read_private(CffInfo* c, struct CffFd* fd, u32 off, u32 size) {
    Tab p = tcut(c->t, off, size);
    Dict d;
    u32 o = 0;
    for (int op; (op = dict_next(p, &o, &d)) >= 0;) {
        if (op == 19 && d.n)
            fd->subrs = off + du32(d.v[0]);
        else if (op == 22 && d.n)
            fd->vsindex = (u16)du32(d.v[0]);
    }
}

/**
 * Read the offsets in the Top DICT; true when it has a font matrix.
 * @param c (CffInfo*)
 * @param top (Tab)
 * @param fdarr (u32*)
 * @param vstore (u32*)
 * @param poff (u32*)
 * @param psize (u32*)
 * @return (bool)
 */
static bool read_top_dict(CffInfo* c, Tab top, u32* fdarr, u32* vstore, u32* poff, u32* psize) {
    Dict d;
    u32 o       = 0;
    bool matrix = false;
    for (int op; (op = dict_next(top, &o, &d)) >= 0;) {
        if (op == 17 && d.n)
            c->charstrings = du32(d.v[0]);
        else if (op == 18 && d.n >= 2)
            *psize = du32(d.v[0]), *poff = du32(d.v[1]);
        else if (op == 24 && d.n)
            *vstore = du32(d.v[0]);
        else if (op == 0x0C1E)
            c->cid = true;
        else if (op == 0x0C24 && d.n)
            *fdarr = du32(d.v[0]);
        else if (op == 0x0C25 && d.n)
            c->fdselect = du32(d.v[0]);
        else if (op == 0x0C07 && d.n >= 1 && d.v[0] > 1e-6 && d.v[0] < 1)
            c->scale = (f32)d.v[0], matrix = true;
    }
    return matrix;
}

/**
 * Read the Font DICTs with their Private DICTs; matrix says that the Top DICT has one too.
 * @param c (CffInfo*)
 * @param at (u32)
 * @param matrix (bool)
 * @return (void)
 */
static void read_font_dicts(CffInfo* c, u32 at, bool matrix) {
    CffIndex fa = index_at(c->t, at, c->v2);
    Dict d;
    c->nfd = (int)MIN(fa.count, 256);
    c->fd  = xcalloc((size_t)c->nfd + 1, sizeof *c->fd);
    for (int i = 0; i < c->nfd; i++) {
        Tab fd         = index_get(&fa, (u32)i);
        u32 q          = 0;
        c->fd[i].scale = 1;
        for (int op; (op = dict_next(fd, &q, &d)) >= 0;) {
            if (op == 18 && d.n >= 2)
                read_private(c, &c->fd[i], du32(d.v[1]), du32(d.v[0]));
            else if (op == 0x0C07 && d.n >= 1 && d.v[0] > 1e-6 && d.v[0] <= 1)
                c->fd[i].scale = matrix ? (f32)d.v[0] : (f32)d.v[0] / c->scale;
        }
    }
}

/**
 * Parse the CFF or CFF2 table on first use into f->cffi; false when it is unusable.
 * @param f (Font*)
 * @return (bool)
 */
bool cff_init(Font* f) {
    if (f->cffi)
        return f->cffi->ok;
    CffInfo* c = f->cffi = xcalloc(1, sizeof *c);
    c->v2                = f->cff2.n > 0;
    c->t                 = c->v2 ? f->cff2 : f->cff;
    c->scale             = 1.f / f->upem;
    u32 hdr = t8(c->t, 2), fdarr = 0, vstore = 0, poff = 0, psize = 0;
    Tab top;
    if (c->v2) {
        top       = tcut(c->t, hdr, t16(c->t, 3));
        c->gsubrs = hdr + t16(c->t, 3);
    } else {
        CffIndex names = index_at(c->t, hdr, false), tops = index_at(c->t, names.end, false),
                 strs = index_at(c->t, tops.end, false);
        top           = index_get(&tops, 0);
        c->gsubrs     = strs.end;
    }
    bool matrix = read_top_dict(c, top, &fdarr, &vstore, &poff, &psize);
    if (!c->charstrings)
        return false;
    if (fdarr)
        read_font_dicts(c, fdarr, matrix);
    if (!c->nfd) {
        free(c->fd);
        c->fd          = xcalloc(1, sizeof *c->fd);
        c->nfd         = 1;
        c->fdselect    = 0;
        c->fd[0].scale = 1;
        read_private(c, &c->fd[0], poff, psize);
    }
    if (c->v2 && vstore)
        vs_init(&c->vs, tsub(c->t, (u64)vstore + 2), f->coords, f->naxes);
    return c->ok = true;
}

/**
 * Free the parsed CFF data of a font.
 * @param f (Font*)
 * @return (void)
 */
void cff_free(Font* f) {
    if (!f->cffi)
        return;
    vs_free(&f->cffi->vs);
    free(f->cffi->fd);
    free(f->cffi);
    f->cffi = NULL;
}

/**
 * Return the Font DICT index of a glyph; 0 when unknown.
 * @param c (const CffInfo*)
 * @param gid (u32)
 * @return (int)
 */
static int fd_select(const CffInfo* c, u32 gid) {
    if (!c->fdselect)
        return 0;
    Tab t   = tsub(c->t, c->fdselect);
    int fmt = t8(t, 0), fd = 0;
    if (fmt == 0)
        fd = t8(t, 1 + gid);
    else if (fmt == 3 || fmt == 4) {
        bool w  = fmt == 4;
        u32 rec = w ? 6 : 3, base = w ? 5 : 3, n = w ? t32(t, 1) : t16(t, 1), lo = 0,
            hi = MIN(n, t.n / rec);
        while (lo + 1 < hi) {
            u32 mid   = (lo + hi) / 2,
                first = w ? t32(t, base + (u64)mid * rec) : t16(t, base + (u64)mid * rec);
            if (first <= gid)
                lo = mid;
            else
                hi = mid;
        }
        fd = w ? t16(t, base + (u64)lo * rec + 4) : t8(t, base + (u64)lo * rec + 2);
    }
    return fd < c->nfd ? fd : 0;
}

typedef struct T2 {
    const CffInfo* c;
    CffIndex lsub, gsub;
    Path* out;
    f32 s, x, y;
    f32 st[513];
    int n;
    int stems, ops;
    bool open, width, done, fail;
    f32 reg[32];
    f32 blend[128];
    int nblend;
    bool blend_ready;
    u32 vsindex;
} T2;

/**
 * Close the open contour and start one at the pen moved by (dx, dy).
 * @param t (T2*)
 * @param dx (f32)
 * @param dy (f32)
 * @return (void)
 */
static void t2_move(T2* t, f32 dx, f32 dy) {
    if (t->open)
        path_close(t->out);
    t->open = true;
    t->x += dx, t->y += dy;
    path_move(t->out, t->x * t->s, -t->y * t->s);
}

/**
 * Draw a line to the pen moved by (dx, dy).
 * @param t (T2*)
 * @param dx (f32)
 * @param dy (f32)
 * @return (void)
 */
static void t2_line(T2* t, f32 dx, f32 dy) {
    if (!t->open)
        t2_move(t, 0, 0);
    t->x += dx, t->y += dy;
    path_line(t->out, t->x * t->s, -t->y * t->s);
}

/**
 * Draw a cubic curve given by three relative steps.
 * @param t (T2*)
 * @param a (f32)
 * @param b (f32)
 * @param c (f32)
 * @param d (f32)
 * @param e (f32)
 * @param f (f32)
 * @return (void)
 */
static void t2_curve(T2* t, f32 a, f32 b, f32 c, f32 d, f32 e, f32 f) {
    if (!t->open)
        t2_move(t, 0, 0);
    f32 x1 = t->x + a, y1 = t->y + b, x2 = x1 + c, y2 = y1 + d;
    t->x = x2 + e, t->y = y2 + f;
    path_cubic(t->out, x1 * t->s, -y1 * t->s, x2 * t->s, -y2 * t->s, t->x * t->s, -t->y * t->s);
}

/**
 * The first stack-clearing operator may carry the glyph width as an extra first operand (CFF1
 * only).
 * @param t (T2*)
 * @param expect (int)
 * @return (void)
 */
static void t2_width(T2* t, int expect) {
    if (!t->width && !t->c->v2) {
        bool extra = expect < 0 ? t->n & 1 : t->n > expect;
        if (extra) {
            memmove(t->st, t->st + 1, sizeof(f32) * (size_t)(t->n - 1));
            t->n--;
        }
    }
    t->width = true;
}

static void t2_run(T2* t, Tab cs, int depth);
static bool seac(T2* t, u32 base, u32 accent, f32 dx, f32 dy);

/**
 * Draw curves that start horizontal and vertical by turns (hvcurveto, vhcurveto).
 * @param t (T2*)
 * @param horiz (bool)
 * @return (void)
 */
static void t2_alternating(T2* t, bool horiz) {
    f32* s = t->st;
    int n = t->n, i = 0;
    while (i + 4 <= n) {
        f32 last = n - i == 5 ? s[i + 4] : 0;
        if (horiz)
            t2_curve(t, s[i], 0, s[i + 1], s[i + 2], last, s[i + 3]);
        else
            t2_curve(t, 0, s[i], s[i + 1], s[i + 2], s[i + 3], last);
        horiz = !horiz;
        i += 4;
    }
}

/**
 * Run a two-byte operator: flexes, arithmetic and storage.
 * @param t (T2*)
 * @param op (u8)
 * @return (void)
 */
static void t2_escape(T2* t, u8 op) {
    f32* s = t->st;
#define NEED(k)                                                                                    \
    do {                                                                                           \
        if (t->n < (k)) {                                                                          \
            t->fail = true;                                                                        \
            return;                                                                                \
        }                                                                                          \
    } while (0)
    switch (op) {
    case 34:
        NEED(7);
        t2_curve(t, s[0], 0, s[1], s[2], s[3], 0);
        t2_curve(t, s[4], 0, s[5], -s[2], s[6], 0);
        t->n = 0;
        break;
    case 35:
        NEED(12);
        t2_curve(t, s[0], s[1], s[2], s[3], s[4], s[5]);
        t2_curve(t, s[6], s[7], s[8], s[9], s[10], s[11]);
        t->n = 0;
        break;
    case 36:
        NEED(9);
        t2_curve(t, s[0], s[1], s[2], s[3], s[4], 0);
        t2_curve(t, s[5], 0, s[6], s[7], s[8], -(s[1] + s[3] + s[7]));
        t->n = 0;
        break;
    case 37: {
        NEED(11);
        f32 dx = s[0] + s[2] + s[4] + s[6] + s[8], dy = s[1] + s[3] + s[5] + s[7] + s[9];
        bool h = fabsf(dx) > fabsf(dy);
        t2_curve(t, s[0], s[1], s[2], s[3], s[4], s[5]);
        t2_curve(t, s[6], s[7], s[8], s[9], h ? s[10] : -dx, h ? -dy : s[10]);
        t->n = 0;
        break;
    }
    case 3:
        NEED(2);
        t->n--;
        s[t->n - 1] = s[t->n - 1] != 0 && s[t->n] != 0;
        break;
    case 4:
        NEED(2);
        t->n--;
        s[t->n - 1] = s[t->n - 1] != 0 || s[t->n] != 0;
        break;
    case 5:
        NEED(1);
        s[t->n - 1] = s[t->n - 1] == 0;
        break;
    case 9:
        NEED(1);
        s[t->n - 1] = fabsf(s[t->n - 1]);
        break;
    case 10:
        NEED(2);
        t->n--;
        s[t->n - 1] += s[t->n];
        break;
    case 11:
        NEED(2);
        t->n--;
        s[t->n - 1] -= s[t->n];
        break;
    case 12:
        NEED(2);
        t->n--;
        s[t->n - 1] = s[t->n] != 0 ? s[t->n - 1] / s[t->n] : 0;
        break;
    case 14:
        NEED(1);
        s[t->n - 1] = -s[t->n - 1];
        break;
    case 15:
        NEED(2);
        t->n--;
        s[t->n - 1] = s[t->n - 1] == s[t->n];
        break;
    case 18:
        NEED(1);
        t->n--;
        break;
    case 20: {
        NEED(2);
        t->n -= 2;
        int i = toi(s[t->n + 1], -1, 32);
        if (i >= 0 && i < 32)
            t->reg[i] = s[t->n];
        break;
    }
    case 21: {
        NEED(1);
        int i       = toi(s[t->n - 1], -1, 32);
        s[t->n - 1] = i >= 0 && i < 32 ? t->reg[i] : 0;
        break;
    }
    case 22:
        NEED(4);
        t->n -= 3;
        if (s[t->n + 1] > s[t->n + 2])
            s[t->n - 1] = s[t->n];
        break;
    case 23:
        if (t->n < 512)
            s[t->n++] = 0.5f;
        break;
    case 24:
        NEED(2);
        t->n--;
        s[t->n - 1] *= s[t->n];
        break;
    case 26:
        NEED(1);
        s[t->n - 1] = s[t->n - 1] > 0 ? sqrtf(s[t->n - 1]) : 0;
        break;
    case 27:
        NEED(1);
        if (t->n < 512) {
            s[t->n] = s[t->n - 1];
            t->n++;
        }
        break;
    case 28: {
        NEED(2);
        f32 v       = s[t->n - 1];
        s[t->n - 1] = s[t->n - 2];
        s[t->n - 2] = v;
        break;
    }
    case 29: {
        NEED(2);
        int i = toi(s[t->n - 1], 0, 600);
        t->n--;
        s[t->n] = i < t->n ? s[t->n - 1 - i] : 0;
        t->n++;
        break;
    }
    case 30: {
        NEED(2);
        int j = toi(s[t->n - 1], -100000, 100000), k = toi(s[t->n - 2], 0, 600);
        t->n -= 2;
        if (k < 1 || k > t->n) {
            if (k > t->n)
                t->fail = true;
            break;
        }
        f32 tmp[513], *b = s + t->n - k;
        j = ((j % k) + k) % k;
        for (int i = 0; i < k; i++)
            tmp[(i + j) % k] = b[i];
        memcpy(b, tmp, sizeof(f32) * (size_t)k);
        break;
    }
    default:
        t->n = 0;
        break;
    }
#undef NEED
}

/**
 * Interpret a charstring; sets done at endchar and fail on errors or too much work.
 * @param t (T2*)
 * @param cs (Tab)
 * @param depth (int)
 * @return (void)
 */
static void t2_run(T2* t, Tab cs, int depth) {
    f32* s = t->st;
    for (u32 o = 0; o < cs.n && !t->done && !t->fail;) {
        u8 b = cs.p[o++];
        if (++t->ops > 500000) {
            t->fail = true;
            return;
        }
        if (b >= 32 || b == 28) {
            f32 v;
            if (b == 28)
                v = ti16(cs, o), o += 2;
            else if (b <= 246)
                v = b - 139;
            else if (b <= 250)
                v = (b - 247) * 256 + t8(cs, o++) + 108;
            else if (b <= 254)
                v = -(b - 251) * 256 - t8(cs, o++) - 108;
            else
                v = (f32)(i32)t32(cs, o) / 65536.f, o += 4;
            if (t->n >= 512) {
                t->fail = true;
                return;
            }
            s[t->n++] = v;
            continue;
        }
        int i = 0;
        switch (b) {
        case 1:
        case 3:
        case 18:
        case 23:
            t2_width(t, -1);
            t->stems += t->n / 2;
            t->n = 0;
            break;
        case 19:
        case 20:
            t2_width(t, -1);
            t->stems += t->n / 2;
            t->n = 0;
            o += (u32)(t->stems + 7) / 8;
            break;
        case 21:
            t2_width(t, 2);
            if (t->n >= 2)
                t2_move(t, s[t->n - 2], s[t->n - 1]);
            t->n = 0;
            break;
        case 22:
            t2_width(t, 1);
            if (t->n >= 1)
                t2_move(t, s[t->n - 1], 0);
            t->n = 0;
            break;
        case 4:
            t2_width(t, 1);
            if (t->n >= 1)
                t2_move(t, 0, s[t->n - 1]);
            t->n = 0;
            break;
        case 5:
            for (; i + 2 <= t->n; i += 2)
                t2_line(t, s[i], s[i + 1]);
            t->n = 0;
            break;
        case 6:
        case 7: {
            bool h = b == 6;
            for (; i < t->n; i++, h = !h)
                t2_line(t, h ? s[i] : 0, h ? 0 : s[i]);
            t->n = 0;
            break;
        }
        case 8:
            for (; i + 6 <= t->n; i += 6)
                t2_curve(t, s[i], s[i + 1], s[i + 2], s[i + 3], s[i + 4], s[i + 5]);
            t->n = 0;
            break;
        case 24:
            for (; i + 8 <= t->n; i += 6)
                t2_curve(t, s[i], s[i + 1], s[i + 2], s[i + 3], s[i + 4], s[i + 5]);
            if (i + 2 <= t->n)
                t2_line(t, s[i], s[i + 1]);
            t->n = 0;
            break;
        case 25:
            for (; i + 8 <= t->n; i += 2)
                t2_line(t, s[i], s[i + 1]);
            if (i + 6 <= t->n)
                t2_curve(t, s[i], s[i + 1], s[i + 2], s[i + 3], s[i + 4], s[i + 5]);
            t->n = 0;
            break;
        case 26: {
            f32 dx = 0;
            if (t->n & 1)
                dx = s[i++];
            for (; i + 4 <= t->n; i += 4) {
                t2_curve(t, dx, s[i], s[i + 1], s[i + 2], 0, s[i + 3]);
                dx = 0;
            }
            t->n = 0;
            break;
        }
        case 27: {
            f32 dy = 0;
            if (t->n & 1)
                dy = s[i++];
            for (; i + 4 <= t->n; i += 4) {
                t2_curve(t, s[i], dy, s[i + 1], s[i + 2], s[i + 3], 0);
                dy = 0;
            }
            t->n = 0;
            break;
        }
        case 30:
            t2_alternating(t, false);
            t->n = 0;
            break;
        case 31:
            t2_alternating(t, true);
            t->n = 0;
            break;
        case 10:
        case 29: {
            const CffIndex* x = b == 10 ? &t->lsub : &t->gsub;
            if (t->n < 1 || depth >= 10) {
                t->fail = true;
                return;
            }
            int bias = x->count < 1240 ? 107 : x->count < 33900 ? 1131 : 32768;
            f32 v    = s[--t->n] + (f32)bias;
            if (!(v >= 0 && v < (f32)x->count)) {
                t->fail = true;
                return;
            }
            t2_run(t, index_get(x, (u32)v), depth + 1);
            break;
        }
        case 11:
            return;
        case 14:
            if (!t->c->v2) {
                t2_width(t, t->n >= 4 ? 4 : 0);
                if (t->n >= 4 && depth < 10) {
                    f32 dx = s[t->n - 4], dy = s[t->n - 3], bc = s[t->n - 2], ac = s[t->n - 1];
                    if (!seac(t, (u32)toi(bc, 0, 255), (u32)toi(ac, 0, 255), dx, dy))
                        t->fail = true;
                }
            }
            t->done = true;
            break;
        case 15:
            if (t->c->v2 && t->n) {
                t->vsindex     = (u32)toi(s[t->n - 1], 0, 65535);
                t->blend_ready = false;
            }
            t->n = 0;
            break;
        case 16: {
            if (!t->c->v2 || t->n < 1) {
                t->n = 0;
                break;
            }
            if (!t->blend_ready) {
                vs_region_scalars(&t->c->vs, t->vsindex, t->blend, 128, &t->nblend);
                t->blend_ready = true;
            }
            int n = toi(s[t->n - 1], 0, 512), k = t->nblend, need = n * (k + 1);
            t->n--;
            if (need > t->n) {
                t->fail = true;
                return;
            }
            f32 *base = s + t->n - need, *dl = base + n;
            for (int a = 0; a < n; a++)
                for (int r = 0; r < k; r++)
                    base[a] += dl[a * k + r] * t->blend[r];
            t->n -= n * k;
            break;
        }
        case 12:
            t2_escape(t, t8(cs, o++));
            break;
        default:
            t->n = 0;
            break;
        }
    }
}

/**
 * Adobe StandardEncoding code -> SID.
 * @param c (u32)
 * @return (u32)
 */
static u32 std_encoding(u32 c) {
    if (c >= 32 && c <= 126)
        return c - 31;
    static const u8 hi[] = {96,  97,  98,  99,  100, 101, 102, 103, 104, 105, 106, 107, 108,
                            109, 110, 0,   111, 112, 113, 114, 0,   115, 116, 117, 118, 119,
                            120, 121, 122, 0,   123, 0,   124, 125, 126, 127, 128, 129, 130,
                            131, 0,   132, 133, 0,   134, 135, 136, 137, 0,   0,   0,   0,
                            0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   138,
                            0,   139, 0,   0,   0,   0,   140, 141, 142, 143, 0,   0,   0,
                            0,   0,   144, 0,   0,   0,   145, 0,   0,   146, 147, 148, 149};
    return c >= 161 && c - 161 < sizeof hi ? hi[c - 161] : 0;
}

/**
 * Return the glyph with a string id in the font's charset, or 0.
 * @param f (Font*)
 * @param c (const CffInfo*)
 * @param sid (u32)
 * @return (u32)
 */
static u32 sid_to_gid(Font* f, const CffInfo* c, u32 sid) {
    CffIndex names = index_at(c->t, t8(c->t, 2), false), tops = index_at(c->t, names.end, false);
    Tab top = index_get(&tops, 0);
    Dict d;
    u32 o = 0, cs = 0;
    for (int op; (op = dict_next(top, &o, &d)) >= 0;)
        if (op == 15 && d.n)
            cs = du32(d.v[0]);
    if (cs <= 2)
        return sid;
    int fmt = t8(c->t, cs);
    u64 p   = (u64)cs + 1;
    for (u32 g = 1; g < (u32)f->nglyphs && p < c->t.n;) {
        u32 first = t16(c->t, p), left = fmt == 1   ? t8(c->t, p + 2)
                                         : fmt == 2 ? t16(c->t, p + 2)
                                                    : 0;
        if (sid >= first && sid <= first + left)
            return g + sid - first;
        g += left + 1;
        p += fmt == 0 ? 2 : fmt == 1 ? 3 : 4;
    }
    return 0;
}

/**
 * Draw a glyph with its origin at (ox, oy) in font units; false when it is invalid.
 * @param f (Font*)
 * @param gid (u32)
 * @param out (Path*)
 * @param ox (f32)
 * @param oy (f32)
 * @param sub (bool)
 * @return (bool)
 */
static bool cff_draw(Font* f, u32 gid, Path* out, f32 ox, f32 oy, bool sub) {
    const CffInfo* c = f->cffi;
    CffIndex chars   = index_at(c->t, c->charstrings, c->v2);
    if (gid >= chars.count)
        return false;
    const struct CffFd* fd = &c->fd[fd_select(c, gid)];
    T2* t                  = xcalloc(1, sizeof *t);
    t->c                   = c;
    t->out                 = out;
    t->s                   = c->scale * fd->scale;
    t->x = ox, t->y = oy;
    t->vsindex = fd->vsindex;
    t->gsub    = index_at(c->t, c->gsubrs, c->v2);
    if (fd->subrs)
        t->lsub = index_at(c->t, fd->subrs, c->v2);
    if (sub)
        t->ops = 100000;
    t2_run(t, index_get(&chars, gid), sub ? 9 : 0);
    if (t->open)
        path_close(out);
    bool ok = !t->fail;
    free(t);
    return ok;
}

static _Thread_local Font* seac_font;

/**
 * Draw an accented character from two StandardEncoding codes (deprecated endchar form).
 * @param t (T2*)
 * @param base (u32)
 * @param accent (u32)
 * @param dx (f32)
 * @param dy (f32)
 * @return (bool)
 */
static bool seac(T2* t, u32 base, u32 accent, f32 dx, f32 dy) {
    Font* f = seac_font;
    if (!f)
        return false;
    seac_font = NULL;
    bool ok   = cff_draw(f, sid_to_gid(f, t->c, std_encoding(base)), t->out, 0, 0, false) &&
              cff_draw(f, sid_to_gid(f, t->c, std_encoding(accent)), t->out, dx, dy, false);
    seac_font = f;
    return ok;
}

/**
 * Append the outline of a glyph in em units, y down; false on failure.
 * @param f (Font*)
 * @param gid (u32)
 * @param out (Path*)
 * @return (bool)
 */
bool cff_outline(Font* f, u32 gid, Path* out) {
    if (!cff_init(f))
        return false;
    seac_font = f;
    bool ok   = cff_draw(f, gid, out, 0, 0, false);
    seac_font = NULL;
    return ok;
}
