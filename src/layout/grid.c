#include "internal.h"

enum { MAX_LINE = 10000 };

enum { T_FIXED, T_AUTO, T_MINC, T_MAXC, T_FLEX, T_FIT };

typedef struct Track {
    u8 mn, mx;
    f32 mnv, mxv;
    f32 base, limit, plan, pos;
    bool growable, touched, dead;
} Track;

typedef struct LineName {
    Atom name;
    int line;
    Atom area;
    int side;
} LineName;

typedef struct SubAxis {
    int on, n, nnames;
    f32 gap;
} SubAxis;

typedef struct SubGrid {
    size_t bytes;
    SubAxis ax[2];
    LineName names[];
} SubGrid;
struct Grid;
struct GItem;

typedef struct GAxis {
    const GridTemplate* t;
    const GridTrack* autos;
    int nautos;
    int reps, ntpl, nexp, neg, n;
    VEC(LineName) names;
    Track* tr;
    int* live;
    f32 gap, total;
    bool has_pct, has_fr;
    bool by_content;
    bool sub, rev;
    struct Grid* up;
    struct GItem* upit;
    int upk;
    f32 mbp[2];
} GAxis;

typedef struct GItem {
    LBox* c;
    int a[2], e[2];
    bool def[2];
    Align as[2];
    bool stretch[2], fixed[2];
    f32 min, minc, maxc;
    f32 shim[2], room;
    struct Grid* sub;
    bool subk[2];
    f32 at, end;
    Align stack;
    bool first, last;
} GItem;

typedef struct Entry {
    GItem* it;
    struct Grid* own;
    int k, a, e;
    bool rev;
    f32 min, minc, maxc, x0, x1;
    bool flexes, done;
} Entry;

enum { M_LAYOUT, M_MIN, M_MAX };

typedef struct Grid {
    Layout* L;
    LBox* b;
    GAxis ax[2];
    GItem* it;
    int n;
    VEC(Entry) sz[2];
    f32 cw, ch;
    bool known[2];
    SubGrid* given;
    bool dense, bycol;
    bool lanes, placed, fill_rev, track_rev;
    int gk, reps;
    f32 basis_h;
    bool trial;
} Grid;

typedef struct GridExt {
    int ncols, nrows, lead[2], reps[2], sub[2];
    f32 v[];
} GridExt;

/**
 * Give a line the names from..to of a list.
 * @param a (GAxis*)
 * @param n (const Atom*)
 * @param from (int)
 * @param to (int)
 * @param line (int)
 * @return (void)
 */
static void add_names(GAxis* a, const Atom* n, int from, int to, int line) {
    for (int i = from; i < to; i++)
        vec_push(&a->names, (LineName){.name = n[i], .line = line});
}

/**
 * Order line names by line, then by name, for qsort().
 * @param x (const void*)
 * @param y (const void*)
 * @return (int)
 */
static int by_line(const void* x, const void* y) {
    const LineName *a = x, *b = y;
    return a->line != b->line ? (a->line > b->line) - (a->line < b->line)
                              : (a->name > b->name) - (a->name < b->name);
}

/**
 * Return the atom of name plus suffix; without make, 0 when no such atom exists yet.
 * @param name (Atom)
 * @param suffix (const char*)
 * @param make (bool)
 * @return (Atom)
 */
static Atom suffixed(Atom name, const char* suffix, bool make) {
    Buf b = {0};
    buf_puts(&b, atom_str(name));
    buf_puts(&b, str_c(suffix));
    Atom r = make ? atom(buf_str(&b)) : atom_find(buf_str(&b));
    buf_free(&b);
    return r;
}

/**
 * css-grid-2 9: names on the lines of a subgrid are its own and those of the parent.
 * @param a (GAxis*)
 * @param given (const LineName*)
 * @param ngiven (int)
 * @return (void)
 */
static void subgrid_names(GAxis* a, const LineName* given, int ngiven) {
    const GridTemplate* t = a->t;
    int other = t->n - t->auto_n, reps = t->auto_n ? MAX(0, (a->ntpl + 1 - other) / t->auto_n) : 0,
        line = 0;
    for (int i = 0; i < t->n && line <= a->ntpl; i++) {
        if (t->auto_n && i == t->auto_at) {
            for (int r = 0; r < reps; r++)
                for (int j = 0; j < t->auto_n && line <= a->ntpl; j++, line++)
                    add_names(a, t->tracks[i + j].names, 0, t->tracks[i + j].nnames, line);
            i += t->auto_n - 1;
            continue;
        }
        add_names(a, t->tracks[i].names, 0, t->tracks[i].nnames, line++);
    }
    for (int i = 0; i < ngiven; i++)
        vec_push(&a->names, given[i]);
}

/**
 * Collect the names of all lines of an axis: from tracks, repeats, areas and the parent grid.
 * @param G (Grid*)
 * @param k (int)
 * @param g (const SubGrid*)
 * @return (void)
 */
static void collect_names(Grid* G, int k, const SubGrid* g) {
    GAxis* a              = &G->ax[k];
    const GridTemplate* t = a->t;
    if (a->sub)
        subgrid_names(a, g->names + (k ? g->ax[0].nnames : 0), g->ax[k].nnames);
    if (t && !t->subgrid) {
        for (int i = 0, line = 0; i <= t->n; i++) {
            const Atom* nm = i < t->n ? t->tracks[i].names : t->end_names;
            int nn         = i < t->n ? t->tracks[i].nnames : t->nend;
            if (t->auto_n && i == t->auto_at) {
                const Atom* after =
                    i + t->auto_n < t->n ? t->tracks[i + t->auto_n].names : t->end_names;
                for (int r = 0; r < a->reps; r++)
                    for (int j = 0; j < t->auto_n; j++, line++) {
                        const GridTrack* x = &t->tracks[i + j];
                        if (j == 0 && r > 0) {
                            add_names(a, after, 0, t->auto_trail, line);
                            add_names(a, x->names, t->auto_lead, x->nnames, line);
                        } else
                            add_names(a, x->names, 0, x->nnames, line);
                    }
                i += t->auto_n - 1;
                continue;
            }
            add_names(a, nm, 0, nn, line);
            line++;
        }
    }
    const ComputedStyle* s = G->b->ls;
    for (int i = 0; i < s->nareas; i++) {
        const GridArea* r = &s->areas[i];
        int from = k ? r->r0 : r->c0, to = k ? r->r1 : r->c1;
        if (a->sub) {
            to = MIN(to, a->ntpl);
            if (from >= to)
                continue;
        }
        vec_push(&a->names, (LineName){suffixed(r->name, "-start", true), from, r->name, 1});
        vec_push(&a->names, (LineName){suffixed(r->name, "-end", true), to, r->name, 2});
    }
    if (a->names.n)
        qsort(a->names.p, a->names.n, sizeof *a->names.p, by_line);
}

/**
 * Return the nth line of a name, from the end for n < 0; implicit lines count as having it.
 * @param a (const GAxis*)
 * @param name (Atom)
 * @param n (int)
 * @return (int)
 */
static int named_line(const GAxis* a, Atom name, int n) {
    int seen = 0, last = -1;
    if (n > 0) {
        for (size_t i = 0; i < a->names.n; i++)
            if (a->names.p[i].name == name && a->names.p[i].line != last) {
                last = a->names.p[i].line;
                if (++seen == n)
                    return last;
            }
        return a->nexp + n - seen;
    }
    for (size_t i = a->names.n; i-- > 0;)
        if (a->names.p[i].name == name && a->names.p[i].line != last) {
            last = a->names.p[i].line;
            if (++seen == -n)
                return last;
        }
    return n + seen;
}

/**
 * Tell whether some explicit line has this name.
 * @param a (const GAxis*)
 * @param name (Atom)
 * @return (bool)
 */
static bool has_name(const GAxis* a, Atom name) {
    if (name)
        for (size_t i = 0; i < a->names.n; i++)
            if (a->names.p[i].name == name)
                return true;
    return false;
}

/**
 * Return the line that a grid-*-start or -end value with a number or a name refers to (8.3).
 * @param a (const GAxis*)
 * @param l (GridLine)
 * @param end (bool)
 * @return (int)
 */
static int line_of(const GAxis* a, GridLine l, bool end) {
    if (l.name && !l.n) {
        Atom s = suffixed(l.name, end ? "-end" : "-start", false);
        return has_name(a, s) ? named_line(a, s, 1) : named_line(a, l.name, 1);
    }
    if (l.name)
        return named_line(a, l.name, l.n);
    return l.n > 0 ? l.n - 1 : a->nexp + 1 + l.n;
}

/**
 * The line `n` lines called `name` after (dir 1) or before (dir -1) `from`.
 * @param a (const GAxis*)
 * @param from (int)
 * @param n (int)
 * @param name (Atom)
 * @param dir (int)
 * @return (int)
 */
static int span_from(const GAxis* a, int from, int n, Atom name, int dir) {
    n = MAX(n, 1);
    if (!name)
        return from + dir * n;
    int last = from;
    if (dir > 0) {
        for (size_t i = 0; i < a->names.n; i++)
            if (a->names.p[i].name == name && a->names.p[i].line > last) {
                last = a->names.p[i].line;
                if (!--n)
                    return last;
            }
        return MAX(from, a->nexp) + n;
    }
    for (size_t i = a->names.n; i-- > 0;)
        if (a->names.p[i].name == name && a->names.p[i].line < last) {
            last = a->names.p[i].line;
            if (!--n)
                return last;
        }
    return MIN(from, 0) - n;
}

/**
 * Fills in the lines and returns true, or only the span as [0, span).
 * @param a (const GAxis*)
 * @param s (GridLine)
 * @param e (GridLine)
 * @param from (int*)
 * @param to (int*)
 * @return (bool)
 */
static bool resolve_lines(const GAxis* a, GridLine s, GridLine e, int* from, int* to) {
    if (s.kind == 2 && e.kind == 2)
        e = (GridLine){0};
    if (s.kind != 1 && e.kind != 1) {
        GridLine x = s.kind == 2 ? s : e;
        *from      = 0;
        *to        = x.kind == 2 && !x.name ? CLAMP(x.n, 1, MAX_LINE) : 1;
        return false;
    }
    int f, t;
    if (s.kind == 1) {
        f = line_of(a, s, false);
        t = e.kind == 1 ? line_of(a, e, true)
                        : span_from(a, f, e.kind ? e.n : 1, e.kind ? e.name : 0, 1);
    } else {
        t = line_of(a, e, true);
        f = span_from(a, t, s.kind ? s.n : 1, s.kind ? s.name : 0, -1);
    }
    if (f > t) {
        int x = f;
        f     = t;
        t     = x;
    }
    if (f == t)
        t = f + 1;
    *from = CLAMP(f, -MAX_LINE, MAX_LINE - 1);
    *to   = CLAMP(t, *from + 1, MAX_LINE);
    return true;
}

typedef struct Occ {
    VEC(u64*) rows;
    VEC(int) words;
} Occ;

/**
 * Mark the cells of rows r0..r1 and columns c0..c1 as occupied.
 * @param o (Occ*)
 * @param r0 (int)
 * @param r1 (int)
 * @param c0 (int)
 * @param c1 (int)
 * @return (void)
 */
static void occ_fill(Occ* o, int r0, int r1, int c0, int c1) {
    for (int r = r0; r < r1; r++) {
        while ((int)o->rows.n <= r) {
            vec_push(&o->rows, NULL);
            vec_push(&o->words, 0);
        }
        int need = (c1 + 63) / 64;
        if (o->words.p[r] < need) {
            int cap      = MAX(need, o->words.p[r] * 2);
            o->rows.p[r] = xreallocarray(o->rows.p[r], (size_t)cap, 8);
            memset(o->rows.p[r] + o->words.p[r], 0, (size_t)(cap - o->words.p[r]) * 8);
            o->words.p[r] = cap;
        }
        for (int c = c0; c < c1;) {
            int w = c / 64, hi = MIN(c1, (w + 1) * 64), nb = hi - c;
            o->rows.p[r][w] |= (nb == 64 ? ~0ull : ((1ull << nb) - 1)) << (c % 64);
            c = hi;
        }
    }
}

/**
 * The last occupied column in [c0, c1) of these rows, -1 when all are free.
 * @param o (const Occ*)
 * @param r0 (int)
 * @param r1 (int)
 * @param c0 (int)
 * @param c1 (int)
 * @return (int)
 */
static int occ_last(const Occ* o, int r0, int r1, int c0, int c1) {
    int last = -1;
    for (int r = r0; r < r1 && r < (int)o->rows.n; r++)
        for (int w = MIN(o->words.p[r], (c1 + 63) / 64) - 1; w >= c0 / 64; w--) {
            u64 v = o->rows.p[r][w];
            if (w == c0 / 64)
                v &= ~0ull << (c0 % 64);
            if (w == (c1 - 1) / 64 && c1 % 64)
                v &= (1ull << (c1 % 64)) - 1;
            if (!v)
                continue;
            last = MAX(last, w * 64 + 63 - __builtin_clzll(v));
            break;
        }
    return last;
}

/**
 * Free the map of occupied cells.
 * @param o (Occ*)
 * @return (void)
 */
static void occ_free(Occ* o) {
    for (size_t i = 0; i < o->rows.n; i++)
        free(o->rows.p[i]);
    vec_free(&o->rows);
    vec_free(&o->words);
}

/**
 * Resolve the tracks of items in a lanes container; items without a place start at 0 for now.
 * @param G (Grid*)
 * @return (void)
 */
static void place_in_lanes(Grid* G) {
    const int k = G->gk;
    GAxis* a    = &G->ax[k];
    int neg = 0, end = a->nexp;
    for (int i = 0; i < G->n; i++) {
        GItem* it              = &G->it[i];
        const ComputedStyle* s = it->c->b.anonymous ? NULL : it->c->ps;
        const GridLine z       = {0},
                       g0      = !s  ? z
                                 : k ? s->row_start
                                     : s->col_start,
                       g1      = !s  ? z
                                 : k ? s->row_end
                                     : s->col_end;
        it->def[k]             = resolve_lines(a, g0, g1, &it->a[k], &it->e[k]);
        if (!it->def[k] && it->subk[k] && g0.kind != 2 && g1.kind != 2) {
            const GridTemplate* t =
                (k == 0) != (bool)it->c->orth ? it->c->ls->grid_cols : it->c->ls->grid_rows;
            it->e[k] = CLAMP(t->n - 1, 1, MAX_LINE);
        }
        if (G->trial && it->def[k]) {
            it->e[k] -= it->a[k];
            it->def[k] = false;
        }
        if (a->sub) {
            if (it->def[k]) {
                it->a[k] = CLAMP(it->a[k], 0, a->ntpl - 1);
                it->e[k] = CLAMP(it->e[k], it->a[k] + 1, a->ntpl);
            } else
                it->e[k] = MIN(it->e[k], a->ntpl);
        }
        if (it->def[k])
            neg = MAX(neg, -it->a[k]);
        it->a[!k]   = 0;
        it->e[!k]   = 1;
        it->def[!k] = true;
    }
    a->neg = neg;
    end += neg;
    for (int i = 0; i < G->n; i++) {
        GItem* it = &G->it[i];
        if (it->def[k]) {
            it->a[k] += neg;
            it->e[k] += neg;
        } else
            it->a[k] = 0;
        end = MAX(end, it->e[k]);
    }
    a->n        = MAX(end, G->n ? 1 : 0);
    G->ax[!k].n = 1;
}

typedef struct LineSpan {
    int from, to;
} LineSpan;

/**
 * Resolve the lines an item names in axis k, or how many tracks it spans.
 * @param G (const Grid*)
 * @param it (GItem*)
 * @param k (int)
 * @return (void)
 */
static void read_lines(const Grid* G, GItem* it, int k) {
    const LBox* c          = it->c;
    const ComputedStyle* s = c->ps;
    const GAxis* a         = &G->ax[k];
    GridLine from = k ? s->row_start : s->col_start, to = k ? s->row_end : s->col_end;
    if (c->b.anonymous)
        from = to = (GridLine){0};
    it->def[k] = resolve_lines(a, from, to, &it->a[k], &it->e[k]);
    if (!it->def[k] && it->subk[k] && from.kind != 2 && to.kind != 2) {
        const GridTemplate* t = (k == 0) != (bool)c->orth ? c->ls->grid_cols : c->ls->grid_rows;
        it->e[k]              = CLAMP(t->n - 1, 1, MAX_LINE);
    }
    if (a->sub) {
        it->a[k] = CLAMP(it->a[k], 0, a->ntpl - 1);
        it->e[k] = CLAMP(it->e[k], it->a[k] + 1, a->ntpl);
    }
}

/**
 * Place an item between the lines f of the flow axis and s of the other one, and take the cells.
 * @param G (const Grid*)
 * @param occ (Occ*)
 * @param it (GItem*)
 * @param f (LineSpan)
 * @param s (LineSpan)
 * @return (void)
 */
static void settle(const Grid* G, Occ* occ, GItem* it, LineSpan f, LineSpan s) {
    const int M = G->bycol ? 0 : 1;
    it->a[M]    = f.from;
    it->e[M]    = f.to;
    it->a[!M]   = s.from;
    it->e[!M]   = s.to;
    occ_fill(occ, f.from, f.to, s.from, s.to);
}

/**
 * Place the items locked to a track of the flow axis (step 2); returns minor grown to hold them.
 * @param G (Grid*)
 * @param occ (Occ*)
 * @param minor (int)
 * @return (int)
 */
static int place_locked(Grid* G, Occ* occ, int minor) {
    const int M = G->bycol ? 0 : 1, m = !M;
    int* cursor = G->dense ? NULL : xcalloc((size_t)MAX_LINE * 2 + 2, sizeof *cursor);
    for (int i = 0; i < G->n; i++) {
        GItem* it = &G->it[i];
        if (!it->def[M] || it->def[m])
            continue;
        const int span = it->e[m];
        int at         = cursor ? cursor[it->a[M]] : 0, hit;
        while ((hit = occ_last(occ, it->a[M], it->e[M], at, at + span)) >= 0)
            at = hit + 1;
        if (G->ax[m].sub)
            at = CLAMP(at, 0, G->ax[m].ntpl - span);
        if (cursor)
            cursor[it->a[M]] = at + span;
        minor = MAX(minor, at + span);
        settle(G, occ, it, (LineSpan){it->a[M], it->e[M]}, (LineSpan){at, at + span});
    }
    free(cursor);
    return minor;
}

/**
 * Place the items without a track in the flow axis one after the other (step 4).
 * @param G (Grid*)
 * @param occ (Occ*)
 * @param minor (int)
 * @return (void)
 */
static void place_auto(Grid* G, Occ* occ, int minor) {
    const int M = G->bycol ? 0 : 1, m = !M;
    int cM = 0, cm = 0;
    for (int i = 0; i < G->n; i++) {
        GItem* it = &G->it[i];
        if (it->def[M])
            continue;
        const int sM = it->e[M], sm = it->def[m] ? it->e[m] - it->a[m] : it->e[m];
        if (G->dense)
            cM = cm = 0;
        if (it->def[m]) {
            if (it->a[m] < cm)
                cM++;
            cm = it->a[m];
            while (occ_last(occ, cM, cM + sM, cm, cm + sm) >= 0)
                cM++;
        } else
            for (int hit;;) {
                if (cm + sm > minor) {
                    cM++;
                    cm = 0;
                    continue;
                }
                if ((hit = occ_last(occ, cM, cM + sM, cm, cm + sm)) < 0)
                    break;
                cm = hit + 1;
            }
        if (G->ax[M].sub)
            cM = CLAMP(cM, 0, G->ax[M].ntpl - sM);
        settle(G, occ, it, (LineSpan){cM, cM + sM}, (LineSpan){cm, cm + sm});
    }
}

/**
 * Give every item its cells by the auto-placement algorithm (8.5) and count the tracks.
 * @param G (Grid*)
 * @return (void)
 */
static void place_items(Grid* G) {
    const int M = G->bycol ? 0 : 1, m = !M;
    int neg[2] = {0, 0}, end[2] = {G->ax[0].nexp, G->ax[1].nexp};
    for (int i = 0; i < G->n; i++)
        for (int k = 0; k < 2; k++) {
            GItem* it = &G->it[i];
            read_lines(G, it, k);
            if (it->def[k])
                neg[k] = MAX(neg[k], -it->a[k]);
        }
    for (int k = 0; k < 2; k++) {
        G->ax[k].neg = neg[k];
        end[k] += neg[k];
    }
    Occ occ   = {0};
    int minor = end[m], span_max = 0;
    for (int i = 0; i < G->n; i++) {
        GItem* it = &G->it[i];
        for (int k = 0; k < 2; k++)
            if (it->def[k]) {
                it->a[k] += neg[k];
                it->e[k] += neg[k];
            }
        if (it->def[m])
            minor = MAX(minor, it->e[m]);
        else
            span_max = MAX(span_max, it->e[m]);
        if (it->def[0] && it->def[1])
            occ_fill(&occ, it->a[M], it->e[M], it->a[m], it->e[m]);
    }
    minor = place_locked(G, &occ, minor);
    minor = MAX(MAX(minor, span_max), 1);
    place_auto(G, &occ, minor);
    occ_free(&occ);
    end[m] = G->n ? MAX(end[m], minor) : G->ax[m].nexp;
    for (int i = 0; i < G->n; i++)
        for (int k = 0; k < 2; k++)
            end[k] = MAX(end[k], G->it[i].e[k]);
    for (int k = 0; k < 2; k++)
        G->ax[k].n = end[k];
}

/**
 * Tell whether a length depends on a percentage basis.
 * @param v (Len)
 * @return (bool)
 */
static bool is_pct(Len v) {
    return v.kind == LEN_PCT || (v.kind == LEN_CALC && (v.calc || v.pct != 0));
}

/**
 * Turn a track size into a T_* kind and a value; percentages of an unknown basis are auto.
 * @param kind (u8*)
 * @param v (f32*)
 * @param l (Len)
 * @param basis (f32)
 * @return (void)
 */
static void set_side(u8* kind, f32* v, Len l, f32 basis) {
    *v = 0;
    switch (l.kind) {
    case LEN_PX:
        *kind = T_FIXED;
        *v    = MAX(0, l.v);
        break;
    case LEN_PCT:
    case LEN_CALC:
        if (is_pct(l) && !is_def(basis))
            *kind = T_AUTO;
        else {
            *kind = T_FIXED;
            *v    = MAX(0, len_resolve(l, is_def(basis) ? basis : 0));
        }
        break;
    case LEN_MIN_CONTENT:
        *kind = T_MINC;
        break;
    case LEN_MAX_CONTENT:
        *kind = T_MAXC;
        break;
    case LEN_FR:
        *kind = T_FLEX;
        *v    = MAX(0, l.v);
        break;
    case LEN_FIT_CONTENT:
        *kind = T_FIT;
        *v    = l.pct != 0 && !is_def(basis) ? INFINITY
                                             : MAX(0, len_resolve(l, is_def(basis) ? basis : 0));
        break;
    default:
        *kind = T_AUTO;
        break;
    }
}

/**
 * Return the definition of track i, counted from the first implicit one.
 * @param a (const GAxis*)
 * @param i (int)
 * @return (const GridTrack*)
 */
static const GridTrack* track_def(const GAxis* a, int i) {
    static const GridTrack aut = {0};
    i -= a->neg;
    if (a->sub)
        return &aut;
    if (i >= 0 && i < a->ntpl) {
        const GridTemplate* t = a->t;
        if (!t->auto_n || i < t->auto_at)
            return &t->tracks[i];
        i -= t->auto_at;
        if (i < a->reps * t->auto_n)
            return &t->tracks[t->auto_at + i % t->auto_n];
        return &t->tracks[t->auto_at + t->auto_n + i - a->reps * t->auto_n];
    }
    if (!a->nautos)
        return &aut;
    if (i < 0)
        return &a->autos[a->nautos - 1 - (-i - 1) % a->nautos];
    return &a->autos[(i - a->ntpl) % a->nautos];
}

/**
 * Allocate the tracks of an axis and collapse the empty ones of auto-fit.
 * @param G (Grid*)
 * @param k (int)
 * @return (void)
 */
static void make_tracks(Grid* G, int k) {
    GAxis* a = &G->ax[k];
    a->tr    = xcalloc((size_t)MAX(a->n, 1), sizeof *a->tr);
    a->live  = xcalloc((size_t)a->n + 1, sizeof *a->live);
    if (a->t && a->t->auto_n && a->t->auto_fit && !a->t->subgrid) {
        int f = a->neg + a->t->auto_at, e = f + a->reps * a->t->auto_n;
        for (int i = f; i < e && i < a->n; i++)
            a->tr[i].dead = true;
        if (G->lanes) {
            int more = 0;
            for (int i = 0; i < G->n; i++)
                if (!G->it[i].def[k])
                    more += G->it[i].e[k] - G->it[i].a[k];
            bool* used = xcalloc((size_t)a->n + 1, sizeof *used);
            for (int i = 0; i < G->n; i++)
                if (G->it[i].def[k])
                    for (int j = G->it[i].a[k]; j < G->it[i].e[k]; j++)
                        used[j] = true;
            for (int q = 0; q < a->n; q++) {
                const int i = G->track_rev ? a->n - 1 - q : q;
                if (used[i] || q < more)
                    a->tr[i].dead = false;
            }
            free(used);
        } else
            for (int i = 0; i < G->n; i++)
                for (int j = MAX(f, G->it[i].a[k]); j < MIN(e, G->it[i].e[k]); j++)
                    a->tr[j].dead = false;
    }
    for (int i = 0; i < a->n; i++) {
        a->live[i + 1]     = a->live[i] + !a->tr[i].dead;
        const GridTrack* d = track_def(a, i);
        a->has_pct |=
            is_pct(d->min) || is_pct(d->max) || (d->max.kind == LEN_FIT_CONTENT && d->max.pct != 0);
        a->has_fr |= d->max.kind == LEN_FR;
    }
}

/**
 * Return the gaps inside the tracks f..e, collapsed tracks not counted.
 * @param a (const GAxis*)
 * @param f (int)
 * @param e (int)
 * @return (f32)
 */
static f32 span_gaps(const GAxis* a, int f, int e) {
    return a->gap * (f32)MAX(0, a->live[e] - a->live[f] - 1);
}

/**
 * Tell whether some track has no size without its items (7.2.3.2).
 * @param t (const GridTemplate*)
 * @param basis (f32)
 * @return (bool)
 */
static bool to_measure(const GridTemplate* t, f32 basis) {
    for (int i = 0; i < t->n; i++) {
        u8 k0, k1;
        f32 v;
        set_side(&k0, &v, t->tracks[i].min, basis);
        set_side(&k1, &v, t->tracks[i].max, basis);
        if (k0 != T_FIXED && k1 != T_FIXED)
            return true;
    }
    return false;
}

/**
 * known: the sizes that such tracks were measured to have, if any.
 * @param t (const GridTemplate*)
 * @param size (f32)
 * @param lo (f32)
 * @param gap (f32)
 * @param basis (f32)
 * @param known (const f32*)
 * @return (int)
 */
static int repetitions(const GridTemplate* t, f32 size, f32 lo, f32 gap, f32 basis,
                       const f32* known) {
    f32 rep = 0, other = 0, room = is_def(size) ? size : lo;
    int nother = 0;
    if (!is_def(room))
        return 1;
    for (int i = 0; i < t->n; i++) {
        u8 k0, k1;
        f32 v0, v1, v;
        set_side(&k1, &v1, t->tracks[i].max, basis);
        set_side(&k0, &v0, t->tracks[i].min, basis);
        if (k0 != T_FIXED && k1 != T_FIXED) {
            if (!known)
                return 1;
            v1 = known[i];
            k1 = T_FIXED;
        }
        v = k1 == T_FIXED ? k0 == T_FIXED ? MAX(v0, v1) : v1 : k0 == T_FIXED ? v0 : 0;
        if (i >= t->auto_at && i < t->auto_at + t->auto_n)
            rep += v;
        else {
            other += v;
            nother++;
        }
    }
    rep      = MAX(rep + gap * (f32)t->auto_n, 1);
    f32 n    = (room - other - gap * (f32)nother + gap) / rep;
    n        = is_def(size) ? floorf(n + 0.001f) : ceilf(n - 0.001f);
    int most = MAX(1, (MAX_LINE - (t->n - t->auto_n)) / t->auto_n);
    return n >= (f32)most ? most : n >= 1 ? (int)n : 1;
}

enum { P_MIN, P_MINC, P_MAXC, P_LMIN, P_LMAX };

/**
 * Tell whether a sizing function depends on the content.
 * @param k (u8)
 * @return (bool)
 */
static bool intrinsic(u8 k) { return k == T_AUTO || k == T_MINC || k == T_MAXC || k == T_FIT; }

/**
 * Tell whether a track grows in a phase of intrinsic sizing (12.5). Automatic minimums stay what
 * they are when the grid itself goes by its content: 0fr tracks can shut a box
 * sideways.
 * @param t (const Track*)
 * @param phase (int)
 * @param flexing (bool)
 * @return (bool)
 */
static bool affected(const Track* t, int phase, bool flexing) {
    if (t->dead || flexing != (t->mx == T_FLEX))
        return false;
    switch (phase) {
    case P_MIN:
        return intrinsic(t->mn);
    case P_MINC:
        return t->mn == T_MINC || t->mn == T_MAXC;
    case P_MAXC:
        return t->mn == T_MAXC;
    case P_LMIN:
        return intrinsic(t->mx);
    default:
        return t->mx == T_AUTO || t->mx == T_MAXC || t->mx == T_FIT;
    }
}

typedef struct Share {
    int i;
    f32 head, w, got;
    bool full;
} Share;

/**
 * Share room by weight, freezing tracks at their headroom; returns what nobody could take.
 * @param s (Share*)
 * @param n (int)
 * @param room (f32)
 * @return (f32)
 */
static f32 hand_out(Share* s, int n, f32 room) {
    f64 left = room;
    for (int guard = 0; guard <= n && left > 1e-4; guard++) {
        f64 w = 0, used = 0;
        for (int i = 0; i < n; i++)
            if (!s[i].full)
                w += s[i].w;
        if (w <= 0)
            break;
        bool capped = false;
        for (int i = 0; i < n; i++) {
            if (s[i].full)
                continue;
            f64 part = left * (s[i].w / w), head = (f64)s[i].head - s[i].got;
            if (part >= head) {
                part      = MAX(head, 0);
                s[i].full = true;
                capped    = true;
            }
            s[i].got += (f32)part;
            used += part;
        }
        left -= used;
        if (!capped)
            return 0;
    }
    return (f32)left;
}

/**
 * Tell whether a track may grow beyond its growth limit in a phase before others do (12.5.1).
 * @param mx (u8)
 * @param phase (int)
 * @return (bool)
 */
static bool grows_beyond(u8 mx, int phase) {
    return phase == P_MAXC ? mx == T_AUTO || mx == T_MAXC || mx == T_FIT : intrinsic(mx);
}

/**
 * Return the room that a fit-content() track has below its limit.
 * @param t (const Track*)
 * @return (f32)
 */
static f32 fit_room(const Track* t) { return t->mxv - (isfinite(t->limit) ? t->limit : t->base); }

/**
 * Share the room that is left once all tracks have reached their limits.
 * @param a (const GAxis*)
 * @param phase (int)
 * @param sh (Share*)
 * @param n (int)
 * @param room (f32)
 * @return (void)
 */
static void share_beyond(const GAxis* a, int phase, Share* sh, int n, f32 room) {
    const bool lim = phase >= P_LMIN;
    bool some      = false;
    for (int j = 0; j < n && !lim; j++)
        some |= grows_beyond(a->tr[sh[j].i].mx, phase);
    for (int j = 0; j < n; j++) {
        const Track* t = &a->tr[sh[j].i];
        sh[j].full     = !lim && some && !grows_beyond(t->mx, phase);
        sh[j].head     = lim && t->mx == T_FIT ? MAX(sh[j].got, fit_room(t)) : INFINITY;
    }
    hand_out(sh, n, room);
}

/**
 * Return the least width of an entry for a grid that is as wide as its content. One across several
 * tracks counts with its content, although flexible ones take the automatic minimum away: but
 * tracks with a fixed maximum need not hold more than that, and an item that may shrink still may.
 * @param a (const GAxis*)
 * @param it (const Entry*)
 * @return (f32)
 */
static f32 least_content(const GAxis* a, const Entry* it) {
    const LBox* c = it->it ? it->it->c : NULL;
    if (it->e - it->a < 2 || !c || c->ps->min_w.kind != LEN_AUTO || ly_scrolls_axis(c, true))
        return it->min;
    f32 most = span_gaps(a, it->a, it->e);
    for (int i = it->a; i < it->e; i++)
        most += a->tr[i].mx == T_FIXED || a->tr[i].mx == T_FIT ? a->tr[i].mxv : INFINITY;
    return MAX(it->min, MIN(it->minc, most));
}

/**
 * Plan how the tracks of one entry grow to hold its contribution in a phase.
 * @param a (GAxis*)
 * @param it (const Entry*)
 * @param phase (int)
 * @param flexing (bool)
 * @param sh (Share*)
 * @return (void)
 */
static void plan_growth(GAxis* a, const Entry* it, int phase, bool flexing, Share* sh) {
    const bool lim = phase >= P_LMIN;
    f32 want       = phase == P_MINC || phase == P_LMIN ? it->minc : it->maxc;
    if (phase == P_MIN)
        want = a->by_content ? least_content(a, it) : it->min;
    f32 have = span_gaps(a, it->a, it->e), flexsum = 0;
    int n = 0;
    for (int i = it->a; i < it->e; i++) {
        const Track* t = &a->tr[i];
        have += lim && isfinite(t->limit) ? t->limit : t->base;
        if (!affected(t, phase, flexing))
            continue;
        sh[n++] = (Share){.i = i};
        if (flexing)
            flexsum += t->mxv;
    }
    if (!n)
        return;
    for (int j = 0; j < n; j++) {
        Track* t   = &a->tr[sh[j].i];
        t->touched = true;
        sh[j].w    = flexsum > 0 ? t->mxv : 1;
        sh[j].head = !lim ? t->limit - t->base : !isfinite(t->limit) || t->growable ? INFINITY : 0;
        if (lim && t->mx == T_FIT)
            sh[j].head = MIN(sh[j].head, MAX(0, fit_room(t)));
    }
    f32 room = want - have;
    if (room <= 0)
        return;
    room = hand_out(sh, n, room);
    if (room > 1e-3f)
        share_beyond(a, phase, sh, n, room);
    for (int j = 0; j < n; j++) {
        Track* t = &a->tr[sh[j].i];
        t->plan  = MAX(t->plan, sh[j].got);
    }
}

/**
 * Add the planned growth to the base size or, in the later phases, the limit of a track.
 * @param t (Track*)
 * @param phase (int)
 * @return (void)
 */
static void apply_plan(Track* t, int phase) {
    if (!t->touched)
        return;
    if (phase < P_LMIN) {
        t->base += t->plan;
        if (t->limit < t->base)
            t->limit = t->base;
    } else if (isfinite(t->limit)) {
        t->limit += t->plan;
        if (phase == P_LMAX)
            t->growable = false;
    } else {
        t->limit = t->base + t->plan;
        if (phase == P_LMIN)
            t->growable = true;
    }
    t->plan    = 0;
    t->touched = false;
}

/**
 * Run one phase of 12.5 for the entries order[from..to), growing base sizes or growth limits.
 * @param G (Grid*)
 * @param k (int)
 * @param phase (int)
 * @param order (const int*)
 * @param from (int)
 * @param to (int)
 * @param flexing (bool)
 * @param sh (Share*)
 * @return (void)
 */
static void spread(Grid* G, int k, int phase, const int* order, int from, int to, bool flexing,
                   Share* sh) {
    GAxis* a = &G->ax[k];
    for (int q = from; q < to; q++)
        plan_growth(a, &G->sz[k].p[order[q]], phase, flexing, sh);
    for (int q = from; q < to; q++) {
        const Entry* it = &G->sz[k].p[order[q]];
        for (int i = it->a; i < it->e; i++)
            apply_plan(&a->tr[i], phase);
    }
}

static const Grid* cmp_grid;
static int cmp_axis;

/**
 * Order entries by flexible or not, then span, then position; reads cmp_grid and cmp_axis.
 * @param x (const void*)
 * @param y (const void*)
 * @return (int)
 */
static int by_span(const void* x, const void* y) {
    const Entry *a = &cmp_grid->sz[cmp_axis].p[*(const int*)x],
                *b = &cmp_grid->sz[cmp_axis].p[*(const int*)y];
    if (a->flexes != b->flexes)
        return a->flexes - b->flexes;
    int sa = a->e - a->a, sb = b->e - b->a;
    return sa != sb ? sa - sb : *(const int*)x - *(const int*)y;
}

/**
 * Return the size of an fr for the tracks f..e in this space (12.7.1); out: the inflexible ones.
 * @param a (const GAxis*)
 * @param f (int)
 * @param e (int)
 * @param space (f32)
 * @param out (bool*)
 * @return (f32)
 */
static f32 find_fr(const GAxis* a, int f, int e, f32 space, bool* out) {
    f64 left = space - span_gaps(a, f, e), sum = 0;
    for (int i = f; i < e; i++) {
        const Track* t = &a->tr[i];
        out[i]         = t->mx != T_FLEX;
        if (out[i])
            left -= t->base;
        else
            sum += t->mxv;
    }
    for (;;) {
        f64 fr     = MAX(left, 0) / MAX(sum, 1);
        bool again = false;
        for (int i = f; i < e; i++) {
            const Track* t = &a->tr[i];
            if (out[i] || fr * t->mxv >= t->base - 1e-4)
                continue;
            out[i] = again = true;
            left -= t->base;
            sum -= t->mxv;
        }
        if (!again)
            return (f32)fr;
    }
}

typedef struct Avail {
    f32 size, basis, lo, hi;
    int mode;
    bool stretch;
} Avail;

/**
 * Return the size of all tracks and gaps.
 * @param a (const GAxis*)
 * @return (f32)
 */
static f32 sum_tracks(const GAxis* a) {
    f32 s = span_gaps(a, 0, a->n);
    for (int i = 0; i < a->n; i++)
        s += a->tr[i].base;
    return s;
}

/**
 * Set base sizes and growth limits of all tracks from their definitions (12.4).
 * @param G (Grid*)
 * @param k (int)
 * @param basis (f32)
 * @return (void)
 */
static void init_tracks(Grid* G, int k, f32 basis) {
    GAxis* a = &G->ax[k];
    for (int i = 0; i < a->n; i++) {
        Track* t           = &a->tr[i];
        const GridTrack* d = track_def(a, i);
        set_side(&t->mn, &t->mnv, d->min, basis);
        set_side(&t->mx, &t->mxv, d->max, basis);
        if (t->mn == T_FLEX || t->mn == T_FIT)
            t->mn = T_AUTO;
        if (t->dead) {
            t->mn = t->mx = T_FIXED;
            t->mnv = t->mxv = 0;
        }
        t->base     = t->mn == T_FIXED ? t->mnv : 0;
        t->limit    = t->mx == T_FIXED ? MAX(t->mxv, t->base) : INFINITY;
        t->plan     = 0;
        t->growable = t->touched = false;
    }
}

/**
 * Find the entries that intrinsic tracks depend on; order gets them, the result is their number.
 * @param G (Grid*)
 * @param k (int)
 * @param order (int*)
 * @param widest (int*)
 * @return (int)
 */
static int intrinsic_entries(Grid* G, int k, int* order, int* widest) {
    const GAxis* a = &G->ax[k];
    int m          = 0;
    for (int i = 0; i < (int)G->sz[k].n; i++) {
        Entry* it  = &G->sz[k].p[i];
        bool any   = false;
        it->flexes = false;
        for (int j = it->a; j < it->e; j++) {
            const Track* t = &a->tr[j];
            it->flexes |= t->mx == T_FLEX;
            any |= intrinsic(t->mn) || intrinsic(t->mx);
        }
        if (any)
            order[m++] = i;
        *widest = MAX(*widest, it->e - it->a);
    }
    return m;
}

/**
 * Resolve the intrinsic track sizes, for spans of 1, 2, ... tracks and then flexible ones (12.5).
 * @param G (Grid*)
 * @param k (int)
 * @return (void)
 */
static void size_intrinsic(Grid* G, int k) {
    int *order = xcalloc((size_t)MAX(G->sz[k].n, 1), sizeof *order), widest = 1;
    const int m = intrinsic_entries(G, k, order, &widest);
    cmp_grid    = G;
    cmp_axis    = k;
    if (m > 1)
        qsort(order, (size_t)m, sizeof *order, by_span);
    Share* sh = xcalloc((size_t)widest, sizeof *sh);
    for (int i = 0, j; i < m; i = j) {
        const Entry* f = &G->sz[k].p[order[i]];
        const int span = f->e - f->a;
        for (j = i + 1; j < m; j++) {
            const Entry* g = &G->sz[k].p[order[j]];
            if (g->flexes != f->flexes || (!f->flexes && g->e - g->a != span))
                break;
        }
        for (int p = P_MIN; p <= P_LMAX; p++)
            spread(G, k, p, order, i, j, f->flexes, sh);
    }
    free(sh);
    free(order);
}

/**
 * Give room to the tracks up to their growth limits (12.6).
 * @param a (GAxis*)
 * @param room (f32)
 * @return (void)
 */
static void maximize_tracks(GAxis* a, f32 room) {
    if (room <= 0 || !a->n)
        return;
    Share* s = xcalloc((size_t)a->n, sizeof *s);
    for (int i = 0; i < a->n; i++)
        s[i] = (Share){.i    = i,
                       .w    = 1,
                       .head = a->tr[i].limit - a->tr[i].base,
                       .full = a->tr[i].limit <= a->tr[i].base};
    hand_out(s, a->n, room);
    for (int i = 0; i < a->n; i++)
        a->tr[i].base += s[i].got;
    free(s);
}

/**
 * Size the flexible tracks of an axis (12.7).
 * @param G (Grid*)
 * @param k (int)
 * @param av (const Avail*)
 * @return (void)
 */
static void expand_flexible(Grid* G, int k, const Avail* av) {
    GAxis* a    = &G->ax[k];
    const int n = a->n;
    bool* out   = xcalloc((size_t)MAX(n, 1), sizeof *out);
    f32 fr      = 0;
    if (av->mode == M_LAYOUT && is_def(av->size))
        fr = find_fr(a, 0, n, av->size, out);
    else {
        for (int i = 0; i < n; i++)
            if (a->tr[i].mx == T_FLEX)
                fr = MAX(fr, a->tr[i].base / MAX(1, a->tr[i].mxv));
        for (size_t i = 0; i < G->sz[k].n; i++) {
            const Entry* it = &G->sz[k].p[i];
            if (it->flexes)
                fr = MAX(fr, find_fr(a, it->a, it->e, it->maxc, out));
        }
        f32 total = span_gaps(a, 0, n);
        for (int i = 0; i < n; i++)
            total += a->tr[i].mx == T_FLEX ? MAX(a->tr[i].base, fr * a->tr[i].mxv) : a->tr[i].base;
        if (total > av->hi)
            fr = find_fr(a, 0, n, av->hi, out);
        else if (total < av->lo)
            fr = find_fr(a, 0, n, av->lo, out);
    }
    for (int i = 0; i < n; i++)
        if (a->tr[i].mx == T_FLEX)
            a->tr[i].base = MAX(a->tr[i].base, fr * a->tr[i].mxv);
    free(out);
}

/**
 * Share what is left of full among the auto tracks (12.8).
 * @param a (GAxis*)
 * @param full (f32)
 * @return (void)
 */
static void stretch_auto(GAxis* a, f32 full) {
    const f32 room = full - sum_tracks(a);
    int na         = 0;
    for (int i = 0; i < a->n; i++)
        na += a->tr[i].mx == T_AUTO && !a->tr[i].dead;
    for (int i = 0; i < a->n && room > 0; i++)
        if (a->tr[i].mx == T_AUTO && !a->tr[i].dead)
            a->tr[i].base += room / (f32)na;
}

/**
 * Run the track sizing algorithm (12.3) on the gathered contributions of an axis.
 * @param G (Grid*)
 * @param k (int)
 * @param av (Avail)
 * @return (void)
 */
static void size_tracks(Grid* G, int k, Avail av) {
    GAxis* a = &G->ax[k];
    init_tracks(G, k, av.basis);
    a->by_content = k == 0 && av.mode != M_LAYOUT;
    size_intrinsic(G, k);
    for (int i = 0; i < a->n; i++)
        if (!isfinite(a->tr[i].limit))
            a->tr[i].limit = a->tr[i].base;
    if (av.mode == M_LAYOUT && is_def(av.size))
        maximize_tracks(a, av.size - sum_tracks(a));
    else if (av.mode != M_MIN)
        for (int i = 0; i < a->n; i++)
            a->tr[i].base = a->tr[i].limit;
    if (a->has_fr && av.mode != M_MIN)
        expand_flexible(G, k, &av);
    const f32 full = is_def(av.size) ? av.size : av.lo;
    if (av.stretch && av.mode == M_LAYOUT && full > 0)
        stretch_auto(a, full);
    a->total = sum_tracks(a);
}

/**
 * Lines [*from, *to) of *g in the grid whose tracks they are; true when the direction differs.
 * @param g (const Grid**)
 * @param k (int*)
 * @param from (int*)
 * @param to (int*)
 * @return (bool)
 */
static bool to_root(const Grid** g, int* k, int* from, int* to) {
    bool rev = false;
    while ((*g)->ax[*k].up) {
        const GAxis* a = &(*g)->ax[*k];
        int f = *from, t = *to, f0 = a->upit->a[a->upk], t0 = a->upit->e[a->upk];
        *from = a->rev ? t0 - t : f0 + f;
        *to   = a->rev ? t0 - f : f0 + t;
        rev ^= a->rev;
        *k = a->upk;
        *g = a->up;
    }
    return rev;
}

/**
 * What lies between a track edge of the root and that of the subgrid: margins, borders and
 * paddings, and half of the difference of the gaps.
 * @param g (const Grid*)
 * @param k (int)
 * @param line (int)
 * @param end (bool)
 * @return (f32)
 */
static f32 line_extra(const Grid* g, int k, int line, bool end) {
    f32 v = 0;
    for (; g->ax[k].up;) {
        const GAxis* a = &g->ax[k];
        v += line == (end ? a->n : 0) ? a->mbp[end] : (a->gap - a->up->ax[a->upk].gap) / 2;
        line = a->rev ? a->upit->e[a->upk] - line : a->upit->a[a->upk] + line;
        end ^= a->rev;
        k = a->upk;
        g = a->up;
    }
    return v;
}

/**
 * Return the size of an item's area along an axis whose tracks are placed.
 * @param a (const GAxis*)
 * @param it (const GItem*)
 * @param k (int)
 * @return (f32)
 */
static f32 area_size(const GAxis* a, const GItem* it, int k) {
    const Track* l = &a->tr[it->e[k] - 1];
    return MAX(0, l->pos + l->base - a->tr[it->a[k]].pos);
}

/**
 * Return the size of an area when all its tracks have fixed sizes, else INDEF.
 * @param G (const Grid*)
 * @param it (const GItem*)
 * @param k (int)
 * @param basis (f32)
 * @return (f32)
 */
static f32 area_fixed(const Grid* G, const GItem* it, int k, f32 basis) {
    if (G->lanes && k != G->gk)
        return k ? G->ch : G->cw;
    if (G->ax[k].sub && G->known[k])
        return area_size(&G->ax[k], it, k);
    int from = it->a[k], to = it->e[k];
    f32 v = G->ax[k].up ? -line_extra(G, k, from, false) - line_extra(G, k, to, true) : 0;
    to_root(&G, &k, &from, &to);
    const GAxis* a = &G->ax[k];
    if (it->c->b.parent != &G->b->b)
        basis = k ? G->ch : G->cw;
    v += span_gaps(a, from, to);
    for (int i = from; i < to; i++) {
        const GridTrack* d = track_def(a, i);
        u8 k0, k1;
        f32 v0, v1;
        set_side(&k0, &v0, d->min, basis);
        set_side(&k1, &v1, d->max, basis);
        if (a->tr[i].dead)
            continue;
        if (k0 != T_FIXED || k1 != T_FIXED)
            return INDEF;
        v += MAX(v0, v1);
    }
    return MAX(v, 0);
}

/**
 * 12.1: the room for an orthogonal item while the rows are not known: what their fixed maximums add
 * up to.
 * @param G (const Grid*)
 * @param it (const GItem*)
 * @return (f32)
 */
static f32 area_guess(const Grid* G, const GItem* it) {
    const GAxis* a = &G->ax[1];
    if (a->sub || (G->lanes && G->gk == 0))
        return area_fixed(G, it, 1, INDEF);
    f32 v    = span_gaps(a, it->a[1], it->e[1]);
    bool all = is_def(G->ch);
    for (int i = it->a[1]; i < it->e[1]; i++) {
        u8 kd;
        f32 q, lo;
        set_side(&kd, &q, track_def(a, i)->max, G->ch);
        if (kd != T_FIXED)
            return INDEF;
        set_side(&kd, &lo, track_def(a, i)->min, G->ch);
        v += MAX(q, kd == T_FIXED ? lo : 0);
    }
    f32 total = span_gaps(a, 0, a->n);
    for (int i = 0; i < a->n && all; i++) {
        u8 k0, k1;
        f32 q, lo;
        set_side(&k0, &lo, track_def(a, i)->min, G->ch);
        set_side(&k1, &q, track_def(a, i)->max, G->ch);
        all = k0 == T_FIXED && k1 == T_FIXED;
        total += MAX(lo, q);
    }
    if (all) {
        f32 at, between;
        ly_distribute(G->b->ls->align_content, G->ch - total, a->n, &at, &between);
        v += between * (f32)(it->e[1] - it->a[1] - 1);
    }
    return v;
}

/**
 * *room: the size of the area when all its tracks have fixed maximums, else INFINITY.
 * @param G (const Grid*)
 * @param it (const GItem*)
 * @param k (int)
 * @param room (f32*)
 * @return (bool)
 */
static bool auto_min_applies(const Grid* G, const GItem* it, int k, f32* room) {
    bool aut = false, flex = false;
    int from = it->a[k], to = it->e[k];
    *room = G->ax[k].up ? -line_extra(G, k, from, false) - line_extra(G, k, to, true) : 0;
    to_root(&G, &k, &from, &to);
    const GAxis* a = &G->ax[k];
    *room += span_gaps(a, from, to);
    for (int i = from; i < to; i++) {
        const Track* t = &a->tr[i];
        aut |= t->mn == T_AUTO;
        flex |= t->mx == T_FLEX;
        *room += t->mx == T_FIXED ? t->mxv : INFINITY;
    }
    return aut && !(flex && to - from > 1);
}

/**
 * The minimum contribution, from the size the content asks for (`content`, a border box) when the
 * item's own minimum is auto.
 * @param G (Grid*)
 * @param it (GItem*)
 * @param k (int)
 * @param sp (const Space*)
 * @param minc (f32)
 * @param margins (f32)
 * @return (f32)
 */
static f32 min_contribution(Grid* G, GItem* it, int k, const Space* sp, f32 minc, f32 margins) {
    LBox* c                = it->c;
    const ComputedStyle* s = c->ps;
    bool x                 = k == 0;
    it->room               = INFINITY;
    Len size = x ? s->width : s->height, lo = x ? s->min_w : s->min_h, hi = x ? s->max_w : s->max_h;
    if (!(len_is_auto(size) || is_pct(size) || (size.kind == LEN_STRETCH && !len_has_arg(size))))
        return minc;
    f32 edge = ly_edge_axis(c, x), v;
    if (lo.kind == LEN_AUTO) {
        f32 room;
        if (ly_scrolls_axis(c, x) || !auto_min_applies(G, it, k, &room))
            return edge + margins;
        v = minc - margins;
        if (x && !len_is_auto(size))
            v = ly_outer_minmax(G->L, c, sp).min;
        f32 h = hi.kind == LEN_NONE ? INDEF : ly_len_axis(G->L, c, x, hi, sp, INDEF);
        if (is_def(h))
            v = MIN(v, h);
        it->room = MAX(room, edge + margins) - margins;
        v        = MIN(v, MAX(0, room - margins));
    } else {
        v = ly_len_axis(G->L, c, x, lo, sp, minc - margins - edge);
        if (!is_def(v))
            v = 0;
    }
    return MAX(v, edge) + margins;
}

/**
 * Tell whether a box has an aspect ratio.
 * @param c (const LBox*)
 * @return (bool)
 */
static bool has_ratio(const LBox* c) { return ly_box_ratio(c) > 0; }

/**
 * Return the constraints of an item in an area of this size, INDEF where unknown.
 * @param w (f32)
 * @param h (f32)
 * @return (Space)
 */
static Space area_space(f32 w, f32 h) {
    Space s = ly_space(w, h);
    s.flags = SP_SHRINK;
    if (is_def(h))
        s.avail_h = h;
    return s;
}

/**
 * Fills the area in this axis (6.2).
 * @param it (const GItem*)
 * @param k (int)
 * @return (bool)
 */
static bool fills(const GItem* it, int k) {
    const LBox* c          = it->c;
    const ComputedStyle* s = c->ps;
    if (it->subk[k])
        return true;
    if (k ? !len_is_auto(s->height) || len_is_auto(s->margin[SIDE_TOP]) ||
                len_is_auto(s->margin[SIDE_BOTTOM])
          : !len_is_auto(s->width) || len_is_auto(s->margin[SIDE_LEFT]) ||
                len_is_auto(s->margin[SIDE_RIGHT]))
        return false;
    if (it->as[k].kind == AL_STRETCH)
        return true;
    if (it->as[k].kind != AL_NORMAL)
        return false;
    if (c->b.is_replaced)
        return false;
    if (!has_ratio(c))
        return true;
    return k == 0 && len_is_auto(s->height) && it->as[1].kind != AL_STRETCH;
}

/**
 * Return the border box size of an item that fills its area, limited by its min and max.
 * @param G (Grid*)
 * @param it (GItem*)
 * @param k (int)
 * @param area (f32)
 * @param sp (const Space*)
 * @param content (f32)
 * @return (f32)
 */
static f32 fill_size(Grid* G, GItem* it, int k, f32 area, const Space* sp, f32 content) {
    LBox* c = it->c;
    f32 mg  = k ? c->m.t + c->m.b : c->m.l + c->m.r;
    if (it->subk[k])
        return MAX(area - mg, 0);
    return ly_clamp_axis(G->L, c, k == 0, MAX(area - mg, 0), sp, content);
}

/**
 * Compute the width contributions of an item, margins included.
 * @param G (Grid*)
 * @param it (GItem*)
 * @return (void)
 */
static void col_contrib(Grid* G, GItem* it) {
    LBox* c         = it->c;
    bool rows_known = G->known[1];
    f32 h           = rows_known ? area_size(&G->ax[1], it, 1) : area_fixed(G, it, 1, G->ch);
    MinMax m;
    Space sp = area_space(INDEF, h);
    sp.edge  = 0;
    ly_margins(c, 0);
    ly_edges(G->L, c, 0);
    f32 mg = c->m.l + c->m.r;
    if (is_def(h) && has_ratio(c) && fills(it, 1)) {
        Space t = sp;
        t.fix_h = fill_size(G, it, 1, h, &sp, INDEF);
        f32 w   = ly_clamp_axis(G->L, c, true, ly_ratio_size(c, true, t.fix_h), &sp, INDEF);
        m       = (MinMax){w + mg, w + mg};
    } else if (c->orth) {
        f32 room   = rows_known ? h : area_guess(G, it);
        sp.avail_h = room;
        if (is_def(h) && fills(it, 1))
            sp.fix_h = fill_size(G, it, 1, h, &sp, INDEF);
        ly_try(G->L, c, &sp);
        ly_margins(c, 0);
        ly_edges(G->L, c, 0);
        m.min = m.max = ly_pw(c) + mg;
    } else
        m = ly_contrib_h(G->L, c, h,
                         is_def(h) && fills(it, 1) ? fill_size(G, it, 1, h, &sp, INDEF) : INDEF);
    it->minc = m.min;
    it->maxc = m.max;
    it->min  = MIN(min_contribution(G, it, 0, &sp, m.min, mg), MAX(m.min, 0));
}

/**
 * Tell whether an item takes part in baseline alignment along an axis.
 * @param it (const GItem*)
 * @param k (int)
 * @return (bool)
 */
static bool on_baseline(const GItem* it, int k) {
    const Len* m = it->c->ps->margin;
    return (it->as[k].kind == AL_BASELINE || it->as[k].kind == AL_LAST_BASELINE) &&
           !len_is_auto(m[k ? SIDE_TOP : SIDE_LEFT]) &&
           !len_is_auto(m[k ? SIDE_BOTTOM : SIDE_RIGHT]);
}

/**
 * From the margin edge on the alignment side to the baseline; *low: that side is the low one.
 * @param G (const Grid*)
 * @param it (const GItem*)
 * @param k (int)
 * @param low (bool*)
 * @return (f32)
 */
static f32 baseline_up(const Grid* G, const GItem* it, int k, bool* low) {
    const LBox* c = it->c;
    f32 p;
    *low = ly_item_baseline(G->b, c, k == 0, it->as[k].kind == AL_LAST_BASELINE, &p);
    return *low ? (k ? c->m.t : c->m.l) + p : (k ? c->m.b + ly_ph(c) : c->m.r + ly_pw(c)) - p;
}

/**
 * 11.6: what keeps the baselines of one row (column) together, those in subgrids included.
 * @param G (Grid*)
 * @param k (int)
 * @return (bool)
 */
static bool baseline_shims(Grid* G, int k) {
    int n = G->ax[k].n, ne = (int)G->sz[k].n;
    Entry* en = G->sz[k].p;
    bool any  = false;
    for (int i = 0; i < ne; i++)
        if (en[i].it) {
            en[i].it->shim[en[i].k] = 0;
            any |= on_baseline(en[i].it, en[i].k);
        }
    if (!any)
        return false;
    f32* up = xcalloc((size_t)n * 2 + 1, sizeof *up);
    for (int i = 0; i < 2 * n; i++)
        up[i] = -INFINITY;
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < ne; i++) {
            const Entry* e = &en[i];
            if (!e->it || !on_baseline(e->it, e->k))
                continue;
            bool low, start;
            f32 v = baseline_up(e->own, e->it, e->k, &low);
            start = (low != (e->k == 0 && ly_rtl(e->own->b))) != e->rev;
            v += start ? e->x0 : e->x1;
            f32* g = &up[2 * (start ? e->a : e->e - 1) + start];
            if (!pass)
                *g = MAX(*g, v);
            else
                e->it->shim[e->k] = *g - v;
        }
    free(up);
    return true;
}

/**
 * Compute the height contributions of an item, margins included, by laying it out.
 * @param G (Grid*)
 * @param it (GItem*)
 * @return (void)
 */
static void row_contrib(Grid* G, GItem* it) {
    LBox* c = it->c;
    f32 w = G->known[0] ? area_size(&G->ax[0], it, 0) : INDEF, h = area_fixed(G, it, 1, G->ch),
        edge = is_def(w) ? w : 0;
    Space sp = area_space(w, h);
    ly_margins(c, edge);
    ly_edges(G->L, c, edge);
    if (is_def(w) && fills(it, 0))
        sp.fix_w = fill_size(G, it, 0, w, &sp, INDEF);
    ly_try(G->L, c, &sp);
    ly_edges(G->L, c, edge);
    f32 mg = c->m.t + c->m.b, v = ly_ph(c);
    it->minc = it->maxc = v + mg;
    if (c->orth && len_is_auto(c->ps->height)) {
        MinMax q  = ly_minmax(G->L, c, INDEF);
        f32 e     = ly_edge_w(c) + c->sb.l + c->sb.r;
        Space own = ly_own_space(c, &sp);
        it->minc  = ly_clamp_w(G->L, c, &own, q.min + e) + mg;
        it->maxc  = ly_clamp_w(G->L, c, &own, q.max + e) + mg;
    }
    it->min = MIN(min_contribution(G, it, 1, &sp, it->minc, mg), MAX(it->minc, 0));
}

/**
 * Margins, borders and paddings of the subgrids along the axes they share.
 * @param G (Grid*)
 * @return (void)
 */
static void edges_of_subgrids(Grid* G) {
    for (int i = 0; i < G->n; i++) {
        GItem* it = &G->it[i];
        Grid* S   = it->sub;
        if (!S)
            continue;
        LBox* c = it->c;
        f32 w   = G->known[0] ? area_size(&G->ax[0], it, 0) : 0;
        ly_margins(c, w);
        ly_edges(G->L, c, w);
        for (int k = 0; k < 2; k++) {
            GAxis* a = &S->ax[k];
            if (!a->sub)
                continue;
            f32 m0 = a->upk ? c->m.t : c->m.l, m1 = a->upk ? c->m.b : c->m.r;
            bool swap = (a->upk == 0 && ly_rtl(G->b)) != a->rev;
            f32 l = c->pad.l + c->bor.l + c->sb.l, r = c->pad.r + c->bor.r + c->sb.r;
            a->mbp[0] = (swap ? m1 : m0) + (k ? c->pad.t + c->bor.t + c->sb.t : ly_rtl(c) ? r : l);
            a->mbp[1] = (swap ? m0 : m1) + (k ? c->pad.b + c->bor.b + c->sb.b : ly_rtl(c) ? l : r);
        }
    }
}

/**
 * Update the edges of all subgrids at any depth.
 * @param G (Grid*)
 * @return (void)
 */
static void subgrid_edges(Grid* G) {
    edges_of_subgrids(G);
    for (int i = 0; i < G->n; i++)
        if (G->it[i].sub)
            subgrid_edges(G->it[i].sub);
}

/**
 * Set what the subgrids around an entry add to it at both ends.
 * @param G (const Grid*)
 * @param e (Entry*)
 * @return (void)
 */
static void entry_edges(const Grid* G, Entry* e) {
    const GItem* it = e->it;
    int n = e->own->ax[e->k].n, from = 0, to = n;
    if (it) {
        from = it->a[e->k];
        to   = it->e[e->k];
    }
    e->x0 = e->x1 = 0;
    if (e->own == G)
        return;
    f32 x0 = line_extra(e->own, e->k, from, false), x1 = line_extra(e->own, e->k, to, true);
    if (!it) {
        const Grid* g = e->own;
        int q = e->k, f = 0, t = 1;
        to_root(&g, &q, &f, &t);
        const bool first = f == e->a;
        f                = n - 1;
        t                = n;
        q                = e->k;
        g                = e->own;
        to_root(&g, &q, &f, &t);
        e->min = e->minc = e->maxc = (first ? x0 : 0) + (f == e->a ? x1 : 0);
        return;
    }
    e->x0 = e->rev ? x1 : x0;
    e->x1 = e->rev ? x0 : x1;
}

/**
 * Compute the contributions of one entry, with the edges of the subgrids around it.
 * @param G (const Grid*)
 * @param e (Entry*)
 * @return (void)
 */
static void contribute(const Grid* G, Entry* e) {
    const GItem* it = e->it;
    entry_edges(G, e);
    if (!it)
        return;
    if (e->k)
        row_contrib(e->own, e->it);
    else {
        col_contrib(e->own, e->it);
        if (on_baseline(it, 0)) {
            ly_margins(it->c, 0);
            if (!it->c->orth) {
                it->c->w     = it->maxc;
                it->c->valid = false;
                G->L->laid++;
            }
        }
    }
    for (const Grid* S = e->own; S != G; S = S->ax[S->ax[0].up ? 0 : 1].up)
        ly_spoil(S->b);
    f32 x   = e->x0 + e->x1;
    e->min  = it->min + x;
    e->minc = it->minc + x;
    e->maxc = it->maxc + x;
}

/**
 * Tell whether two lengths are specified identically.
 * @param a (Len)
 * @param b (Len)
 * @return (bool)
 */
static bool same_len(Len a, Len b) {
    return a.kind == b.kind && a.v == b.v && a.pct == b.pct && a.calc == b.calc;
}

/**
 * Tell whether the span tracks from i on have the same definitions as those from j on.
 * @param a (const GAxis*)
 * @param i (int)
 * @param j (int)
 * @param span (int)
 * @return (bool)
 */
static bool same_tracks(const GAxis* a, int i, int j, int span) {
    for (int q = 0; q < span; q++) {
        const GridTrack *x = track_def(a, i + q), *y = track_def(a, j + q);
        if (a->tr[i + q].dead != a->tr[j + q].dead ||
            (x != y && !(same_len(x->min, y->min) && same_len(x->max, y->max))))
            return false;
    }
    return true;
}

/**
 * Tell whether one of the tracks from..to is collapsed.
 * @param a (const GAxis*)
 * @param from (int)
 * @param to (int)
 * @return (bool)
 */
static bool has_dead(const GAxis* a, int from, int to) {
    return a->live[to] - a->live[from] != to - from;
}

/**
 * css-grid-3 3.4.2: items that can go anywhere, as one item for each span and each place that they
 * could take.
 * @param G (Grid*)
 * @param k (int)
 * @return (void)
 */
static void gather_floating(Grid* G, int k) {
    const GAxis* a = &G->ax[k];
    const int n    = a->n;

    typedef struct Sum {
        f32 min, minc, maxc, up;
    } Sum;

    Sum* val   = xcalloc((size_t)G->n + 1, sizeof *val);
    bool *done = xcalloc((size_t)G->n + 1, sizeof *done),
         *seen = xcalloc((size_t)n + 1, sizeof *seen);
    for (int i = 0; i < G->n; i++) {
        const GItem* head = &G->it[i];
        if (done[i] || head->def[k] || head->subk[k])
            continue;
        const int span = head->e[k] - head->a[k];
        const u8 group = on_baseline(head, k) ? head->as[k].kind : 0;
        memset(seen, 0, (size_t)n + 1);
        for (int p = 0; p + span <= n; p++) {
            if (seen[p] || has_dead(a, p, p + span))
                continue;
            Sum top = {.up = -INFINITY}, max = {0};
            for (int pass = 0; pass < 2; pass++)
                for (int j = i; j < G->n; j++) {
                    GItem* it = &G->it[j];
                    if (it->def[k] || it->subk[k] || it->e[k] - it->a[k] != span ||
                        (on_baseline(it, k) ? it->as[k].kind : 0) != group)
                        continue;
                    if (!pass) {
                        it->a[k] = p;
                        it->e[k] = p + span;
                        Entry e  = {.it = it, .own = G, .k = k, .a = p, .e = p + span};
                        contribute(G, &e);
                        bool low;
                        val[j] =
                            (Sum){e.min, e.minc, e.maxc, group ? baseline_up(G, it, k, &low) : 0};
                        top.up   = MAX(top.up, val[j].up);
                        it->a[k] = 0;
                        it->e[k] = span;
                        done[j]  = true;
                        if (!group) {
                            max.min  = MAX(max.min, e.min);
                            max.minc = MAX(max.minc, e.minc);
                            max.maxc = MAX(max.maxc, e.maxc);
                        }
                    } else if (group) {
                        const f32 v  = top.up - val[j].up,
                                  mg = k ? it->c->m.t + it->c->m.b : it->c->m.l + it->c->m.r;
                        max.min = MAX(max.min, MIN(val[j].min + v, MAX(val[j].min, it->room + mg)));
                        max.minc = MAX(max.minc, val[j].minc + v);
                        max.maxc = MAX(max.maxc, val[j].maxc + v);
                    }
                }
            for (int q = p; q + span <= n; q++) {
                if (seen[q] || (q != p && !same_tracks(a, p, q, span)))
                    continue;
                seen[q] = true;
                vec_push(&G->sz[k], ((Entry){.own  = G,
                                             .k    = k,
                                             .a    = q,
                                             .e    = q + span,
                                             .min  = max.min,
                                             .minc = max.minc,
                                             .maxc = max.maxc,
                                             .done = true}));
            }
        }
    }
    free(val);
    free(done);
    free(seen);
}

/**
 * Add an entry for lines from..to of S to grid R; a loose one is measured at once.
 * @param R (Grid*)
 * @param rk (int)
 * @param S (Grid*)
 * @param k (int)
 * @param it (GItem*)
 * @param from (int)
 * @param to (int)
 * @param loose (bool)
 * @return (void)
 */
static void add_entry(Grid* R, int rk, Grid* S, int k, GItem* it, int from, int to, bool loose) {
    const Grid* g = S;
    Entry e       = {.it = it, .own = S, .k = k, .a = from, .e = to};
    e.rev         = to_root(&g, &k, &e.a, &e.e);
    if (loose) {
        contribute(R, &e);
        e.done = true;
        e.it   = NULL;
    }
    vec_push(&R->sz[rk], e);
}

enum { MAX_LOOSE = 100000 };

static void gather_into(Grid* R, int rk, Grid* S, int k, bool loose);

/**
 * Add the entries of an item, or those of everything inside it when it is a subgrid here.
 * @param R (Grid*)
 * @param rk (int)
 * @param S (Grid*)
 * @param k (int)
 * @param it (GItem*)
 * @param loose (bool)
 * @return (void)
 */
static void gather_item(Grid* R, int rk, Grid* S, int k, GItem* it, bool loose) {
    if (!it->subk[k]) {
        add_entry(R, rk, S, k, it, it->a[k], it->e[k], loose);
        return;
    }
    int sk = it->c->orth ? !k : k, n = it->sub->ax[sk].n;
    gather_into(R, rk, it->sub, sk, loose);
    add_entry(R, rk, it->sub, sk, NULL, 0, 1, loose);
    if (n > 1)
        add_entry(R, rk, it->sub, sk, NULL, n - 1, n, loose);
}

/**
 * Add the entries of all items of S, a grid inside R or R itself, along one axis.
 * @param R (Grid*)
 * @param rk (int)
 * @param S (Grid*)
 * @param k (int)
 * @param loose (bool)
 * @return (void)
 */
static void gather_into(Grid* R, int rk, Grid* S, int k, bool loose) {
    const bool lanes = S->lanes && !S->placed && k == S->gk;
    if (lanes && S == R)
        gather_floating(S, k);
    for (int i = 0; i < S->n; i++) {
        GItem* it = &S->it[i];
        if (!lanes || it->def[k]) {
            gather_item(R, rk, S, k, it, loose);
            continue;
        }
        if (S == R && !it->subk[k])
            continue;
        const int span = it->e[k] - it->a[k];
        for (int p = 0; p + span <= S->ax[k].n && R->sz[rk].n < MAX_LOOSE; p++) {
            if (has_dead(&S->ax[k], p, p + span))
                continue;
            it->a[k] = p;
            it->e[k] = p + span;
            gather_item(R, rk, S, k, it, true);
        }
        it->a[k] = 0;
        it->e[k] = span;
    }
}

/**
 * Collect all entries that take part in sizing an axis of G; none when the axis is a subgrid.
 * @param G (Grid*)
 * @param k (int)
 * @return (void)
 */
static void gather(Grid* G, int k) {
    G->sz[k].n = 0;
    if (!G->ax[k].sub)
        gather_into(G, k, G, k, false);
}

/**
 * Gather the entries of an axis and compute their contributions, baseline shims included.
 * @param G (Grid*)
 * @param k (int)
 * @return (void)
 */
static void contributions(Grid* G, int k) {
    subgrid_edges(G);
    gather(G, k);
    bool any = false;
    for (size_t i = 0; i < G->sz[k].n; i++) {
        Entry* e = &G->sz[k].p[i];
        if (e->done)
            continue;
        contribute(G, e);
        any |= e->it && on_baseline(e->it, e->k);
    }
    if (any && baseline_shims(G, k))
        for (size_t i = 0; i < G->sz[k].n; i++) {
            Entry* e = &G->sz[k].p[i];
            if (!e->it)
                continue;
            f32 v  = e->it->shim[e->k],
                mg = e->k ? e->it->c->m.t + e->it->c->m.b : e->it->c->m.l + e->it->c->m.r;
            e->min = MIN(e->min + v, MAX(e->min, e->it->room + mg + e->x0 + e->x1));
            e->minc += v;
            e->maxc += v;
        }
}

static void size_columns(Grid* G, bool again);

/**
 * Set up template, gap, explicit track count and line names of an axis.
 * @param G (Grid*)
 * @param k (int)
 * @param size (f32)
 * @param lo (f32)
 * @param gap (Len)
 * @param g (const SubGrid*)
 * @return (void)
 */
static void axis_init(Grid* G, int k, f32 size, f32 lo, Len gap, const SubGrid* g) {
    const ComputedStyle* s = G->b->ls;
    GAxis* a               = &G->ax[k];
    a->t                   = k ? s->grid_rows : s->grid_cols;
    a->autos               = k ? s->auto_rows : s->auto_cols;
    a->nautos              = k ? s->nauto_rows : s->nauto_cols;
    a->gap                 = ly_gap(gap, size);
    if (G->lanes && k != G->gk) {
        a->t      = NULL;
        a->nautos = 0;
        a->nexp   = 1;
        return;
    }
    a->sub = g && g->ax[k].on;
    if (a->sub) {
        if (gap.kind == LEN_NORMAL)
            a->gap = g->ax[k].gap;
        a->ntpl = a->nexp = g->ax[k].n;
        collect_names(G, k, g);
        return;
    }
    if (!G->lanes && a->t && a->t->auto_n && !a->t->subgrid && to_measure(a->t, 0))
        a->t = NULL;
    if (a->t && !a->t->subgrid) {
        a->reps =
            a->t->auto_n ? G->reps ? G->reps : repetitions(a->t, size, lo, a->gap, size, NULL) : 0;
        a->ntpl = MIN(a->t->n - a->t->auto_n + a->reps * a->t->auto_n, MAX_LINE);
    }
    a->nexp = MIN(MAX(a->ntpl, k ? s->area_rows : s->area_cols), MAX_LINE);
    collect_names(G, k, NULL);
}

/**
 * Return the number of line names stored for both axes of a subgrid.
 * @param g (const SubGrid*)
 * @return (size_t)
 */
static size_t sub_names(const SubGrid* g) { return (size_t)(g->ax[0].nnames + g->ax[1].nnames); }

/**
 * Return where the position and size pairs of a subgrid axis are stored.
 * @param g (SubGrid*)
 * @param k (int)
 * @return (f32*)
 */
static f32* sub_tracks(SubGrid* g, int k) {
    return (f32*)(g->names + sub_names(g)) + (k ? 2 * g->ax[0].n : 0);
}

/**
 * The names that a subgrid inherits; an area that lies partly in it is cut to what does.
 * @param a (const GAxis*)
 * @param from (int)
 * @param to (int)
 * @param rev (bool)
 * @param out (GAxis*)
 * @return (void)
 */
static void inherit_names(const GAxis* a, int from, int to, bool rev, GAxis* out) {
    for (size_t i = 0; i < a->names.n; i++) {
        LineName v = a->names.p[i];
        int l      = v.line + a->neg;
        if (v.side == 1) {
            int m = -1;
            for (size_t j = 0; j < a->names.n && m < 0; j++)
                if (a->names.p[j].side == 2 && a->names.p[j].area == v.area &&
                    a->names.p[j].line > v.line)
                    m = a->names.p[j].line + a->neg;
            l = MAX(l, from);
            m = MIN(m, to);
            if (l >= m)
                continue;
            v.line = rev ? to - m : l - from;
            vec_push(&out->names, v);
            v = (LineName){suffixed(v.area, "-end", true), rev ? to - l : m - from, v.area, 2};
            vec_push(&out->names, v);
        } else if (!v.side && l >= from && l <= to) {
            v.line = rev ? to - l : l - from;
            vec_push(&out->names, v);
        }
    }
}

/**
 * Tell whether an axis runs right to left or bottom to top.
 * @param b (const LBox*)
 * @param k (int)
 * @return (bool)
 */
static bool turned(const LBox* b, int k) { return k ? b->wm == 1 : ly_rtl(b); }

/**
 * Return the axis of a lanes container that has tracks, -1 for an ordinary grid.
 * @param b (const LBox*)
 * @return (int)
 */
static int lanes_axis(const LBox* b) {
    const ComputedStyle* s = b->ls;
    if (!s->lanes)
        return -1;
    return (s->lanes_dir & 3) ? (s->lanes_dir & 3) == 1 : !s->grid_cols && s->grid_rows;
}

/**
 * Tell whether a box may share its parent's tracks: a grid, not contained, at most 32 deep.
 * @param c (const LBox*)
 * @return (bool)
 */
static bool can_subgrid(const LBox* c) {
    if (c->b.kind != BOX_GRID)
        return false;
    int deep = 0;
    for (const Box* p = c->b.parent; p && p->kind == BOX_GRID; p = p->parent)
        if (++deep > 32)
            return false;
    return !(c->ls->contain & (4 | 16)) && !c->ls->container_type && !c->ls->content_visibility;
}

static void grid_open(Grid* G, Layout* L, LBox* b, f32 w, f32 wlo, f32 h, f32 hlo,
                      const SubGrid* given);
static int measure_reps(Layout* L, LBox* b, f32 w, f32 wlo, f32 h, f32 hlo, const SubGrid* given);

/**
 * Store a copy of the inherited tracks and names with a subgrid and drop its cached sizes.
 * @param c (LBox*)
 * @param g (const SubGrid*)
 * @return (void)
 */
static void keep_sub(LBox* c, const SubGrid* g) {
    free(c->sub);
    c->sub = xmalloc(g->bytes);
    memcpy(c->sub, g, g->bytes);
    c->valid = c->mm_valid = false;
    c->nmeasured           = 0;
}

/**
 * Open the grid of a subgrid item of content width w (or INDEF) with inherited line names.
 * @param G (Grid*)
 * @param it (GItem*)
 * @param w (f32)
 * @return (void)
 */
static void open_sub(Grid* G, GItem* it, f32 w) {
    LBox* c      = it->c;
    GAxis tmp[2] = {0};
    SubGrid *g, head = {0};
    size_t nn = 0, nt = 0;
    for (int k = 0; k < 2; k++) {
        int pk = c->orth ? !k : k;
        if (!it->subk[pk])
            continue;
        const GAxis* a = &G->ax[pk];
        tmp[k].rev     = turned(G->b, pk) != turned(c, k);
        if (!G->lanes || it->def[pk])
            inherit_names(a, it->a[pk], it->e[pk], tmp[k].rev, &tmp[k]);
        head.ax[k] = (SubAxis){1, it->e[pk] - it->a[pk], (int)tmp[k].names.n, a->gap};
        nn += tmp[k].names.n;
        nt += (size_t)head.ax[k].n;
    }
    head.bytes = sizeof *g + nn * sizeof(LineName) + nt * 2 * sizeof(f32);
    g          = xcalloc(1, head.bytes);
    *g         = head;
    for (int k = 0; k < 2; k++) {
        if (tmp[k].names.n)
            memcpy(g->names + (k ? head.ax[0].nnames : 0), tmp[k].names.p,
                   tmp[k].names.n * sizeof(LineName));
        vec_free(&tmp[k].names);
    }
    size_t fixed = sizeof *g + nn * sizeof(LineName);
    if (c->sub && c->sub->bytes == g->bytes && !memcmp(c->sub, g, fixed))
        memcpy((char*)g + fixed, (char*)c->sub + fixed, g->bytes - fixed);
    else
        keep_sub(c, g);
    Grid* S = it->sub = xcalloc(1, sizeof *S);
    f32 pw            = c->ls->width.kind == LEN_PX
                            ? MAX(0, c->ls->width.v - (c->ls->box_sizing == 1 ? ly_edge_w(c) : 0))
                            : INDEF;
    f32 ph            = c->ls->height.kind == LEN_PX
                            ? MAX(0, c->ls->height.v - (c->ls->box_sizing == 1 ? ly_edge_h(c) : 0))
                            : INDEF;
    grid_open(S, G->L, c, is_def(w) ? w : pw, INDEF, ph, INDEF, g);
    S->given = g;
    S->cw    = is_def(w) ? w : pw;
    S->ch    = ph;
    for (int k = 0; k < 2; k++)
        if (S->ax[k].sub) {
            S->ax[k].up   = G;
            S->ax[k].upit = it;
            S->ax[k].upk  = c->orth ? !k : k;
            S->ax[k].rev  = tmp[k].rev;
        }
}

/**
 * Set up a grid: axes, items in their cells, tracks and subgrids; end it with grid_close().
 * @param G (Grid*)
 * @param L (Layout*)
 * @param b (LBox*)
 * @param w (f32)
 * @param wlo (f32)
 * @param h (f32)
 * @param hlo (f32)
 * @param given (const SubGrid*)
 * @return (void)
 */
static void grid_open(Grid* G, Layout* L, LBox* b, f32 w, f32 wlo, f32 h, f32 hlo,
                      const SubGrid* given) {
    const ComputedStyle* s = b->ls;
    G->L                   = L;
    G->b                   = b;
    G->bycol               = s->grid_flow & 1;
    G->dense               = s->grid_flow & 2;
    G->gk                  = lanes_axis(b);
    if ((G->lanes = G->gk >= 0)) {
        G->dense              = s->lanes_pack;
        G->fill_rev           = s->lanes_dir & 4;
        G->track_rev          = s->lanes_dir & 8;
        const GridTemplate* t = G->gk ? s->grid_rows : s->grid_cols;
        if (t && t->auto_n && !t->subgrid && !G->reps && !(given && given->ax[G->gk].on) &&
            to_measure(t, G->gk ? h : w))
            G->reps = measure_reps(L, b, w, wlo, h, hlo, given);
    }
    axis_init(G, 0, w, wlo, s->col_gap, given);
    axis_init(G, 1, h, hlo, s->row_gap, given);
    LBox** kids;
    G->n  = ly_items(b, &kids);
    G->it = xcalloc((size_t)MAX(G->n, 1), sizeof *G->it);
    for (int i = 0; i < G->n; i++) {
        GItem* it = &G->it[i];
        it->c     = kids[i];
        bool anon = kids[i]->b.anonymous;
        it->as[0] = anon || kids[i]->ps->justify_self.kind == AL_AUTO ? s->justify_items
                                                                      : kids[i]->ps->justify_self;
        it->as[1] = anon || kids[i]->ps->align_self.kind == AL_AUTO ? s->align_items
                                                                    : kids[i]->ps->align_self;
        for (int k = 0; k < 2; k++)
            if (it->as[k].kind == AL_AUTO)
                it->as[k].kind = AL_NORMAL;
        if (can_subgrid(it->c))
            for (int k = 0; k < 2; k++) {
                const GridTemplate* t =
                    (k == 0) != (bool)it->c->orth ? it->c->ls->grid_cols : it->c->ls->grid_rows;
                const int own = lanes_axis(it->c), ck = it->c->orth ? !k : k;
                it->subk[k] =
                    t && t->subgrid && (own < 0 || own == ck) && (!G->lanes || k == G->gk);
            }
        if (G->lanes) {
            it->stack      = it->as[!G->gk];
            it->as[!G->gk] = (Align){.kind = AL_START};
        }
    }
    free(kids);
    if (G->lanes)
        place_in_lanes(G);
    else
        place_items(G);
    make_tracks(G, 0);
    make_tracks(G, 1);
    for (int i = 0; i < G->n; i++) {
        GItem* it = &G->it[i];
        if (it->subk[0] || it->subk[1])
            open_sub(G, it, INDEF);
        else if (it->c->sub) {
            free(it->c->sub);
            it->c->sub = NULL;
        }
    }
}

static void grid_close(Grid* G);

/**
 * css-grid-3 3.1.1: how often a repeat(auto-fill) goes whose tracks have to be measured: by the
 * largest of each in a trial run.
 * @param L (Layout*)
 * @param b (LBox*)
 * @param w (f32)
 * @param wlo (f32)
 * @param h (f32)
 * @param hlo (f32)
 * @param given (const SubGrid*)
 * @return (int)
 */
static int measure_reps(Layout* L, LBox* b, f32 w, f32 wlo, f32 h, f32 hlo, const SubGrid* given) {
    const int k           = lanes_axis(b);
    const GridTemplate* t = k ? b->ls->grid_rows : b->ls->grid_cols;
    LBox** kids;
    int n = ly_items(b, &kids), widest = 1;
    for (int i = 0; i < n; i++) {
        if (kids[i]->b.anonymous)
            continue;
        const ComputedStyle* s = kids[i]->ps;
        const GridLine g0 = k ? s->row_start : s->col_start, g1 = k ? s->row_end : s->col_end;
        const int span =
            g0.kind == 2   ? g0.n
            : g1.kind == 2 ? g1.n
            : g0.kind == 1 && g1.kind == 1 && !g0.name && !g1.name && (g0.n > 0) == (g1.n > 0)
                ? abs(g1.n - g0.n)
                : 1;
        widest = MAX(widest, span);
    }
    free(kids);
    Grid T = {.trial = true,
              .cw    = w,
              .ch    = h,
              .reps  = CLAMP(2 + MAX(0, widest - 2) / t->auto_n, 1, MAX(1, MAX_LINE / t->n))};
    grid_open(&T, L, b, w, wlo, h, hlo, given);
    GAxis* a = &T.ax[k];
    for (int i = 0; i < a->n; i++)
        a->tr[i].dead = false;
    for (int i = 0; i < a->n; i++)
        a->live[i + 1] = i + 1;
    f32* size      = xcalloc((size_t)t->n, sizeof *size);
    const f32 room = k ? h : w;
    if (T.n) {
        if (k && is_def(w)) {
            T.ax[0].tr[0].base = w;
            T.known[0]         = true;
        }
        init_tracks(&T, k, room);
        contributions(&T, k);
        a->has_fr = false;
        size_tracks(&T, k, (Avail){.size = INDEF, .basis = room, .hi = INFINITY});
        for (int i = 0; i < a->ntpl && i < a->n; i++) {
            const int j = i < t->auto_at ? i
                          : i < t->auto_at + a->reps * t->auto_n
                              ? t->auto_at + (i - t->auto_at) % t->auto_n
                              : i - (a->reps - 1) * t->auto_n;
            size[j]     = MAX(size[j], a->tr[i].base);
        }
    }
    const int reps = repetitions(t, room, k ? hlo : wlo, a->gap, room, size);
    free(size);
    grid_close(&T);
    return T.n ? reps : 1;
}

/**
 * Free all that a grid owns, subgrids included, but not the struct itself.
 * @param G (Grid*)
 * @return (void)
 */
static void grid_close(Grid* G) {
    for (int k = 0; k < 2; k++) {
        vec_free(&G->ax[k].names);
        vec_free(&G->sz[k]);
        free(G->ax[k].tr);
        free(G->ax[k].live);
    }
    for (int i = 0; i < G->n; i++)
        if (G->it[i].sub) {
            grid_close(G->it[i].sub);
            free(G->it[i].sub);
        }
    free(G->given);
    free(G->it);
}

/**
 * Tell whether a content alignment stretches: normal, stretch or auto.
 * @param a (Align)
 * @return (bool)
 */
static bool stretchy(Align a) {
    return a.kind == AL_NORMAL || a.kind == AL_STRETCH || a.kind == AL_AUTO;
}

/**
 * In an axis that is filled from its end, for the values that follow the flow.
 * @param a (Align)
 * @param normal (bool)
 * @return (Align)
 */
static Align flow_align(Align a, bool normal) {
    if (a.kind == AL_FLEX_START || normal)
        a.kind = AL_END;
    else if (a.kind == AL_FLEX_END)
        a.kind = AL_START;
    return a;
}

/**
 * 11.5: positions of the tracks, from the start of the axis.
 * @param G (Grid*)
 * @param k (int)
 * @param size (f32)
 * @param rev (bool)
 * @return (void)
 */
static void place_tracks(Grid* G, int k, f32 size, bool rev) {
    GAxis* a = &G->ax[k];
    Align ac = k ? G->b->ls->align_content : G->b->ls->justify_content;
    f32 room = is_def(size) ? size - a->total : 0, at, between;
    if (ac.kind == AL_LEFT || ac.kind == AL_RIGHT)
        ac.kind = k == 0 ? ((ac.kind == AL_RIGHT) != rev ? AL_END : AL_START) : AL_START;
    if (G->lanes && G->track_rev)
        ac = flow_align(ac, stretchy(ac) && room < 0);
    ly_distribute(ac, room, a->live[a->n], &at, &between);
    if (ac.kind == AL_BASELINE)
        at = 0;
    bool first = true;
    for (int i = 0; i < a->n; i++) {
        Track* t = &a->tr[i];
        if (!t->dead) {
            if (!first)
                at += a->gap + between;
            first = false;
        }
        t->pos = at;
        at += t->base;
    }
}

static void push_item(Grid* G, int k, GItem* it);

/**
 * The tracks of axis k are final: hand them to the subgrids.
 * @param G (Grid*)
 * @param k (int)
 * @return (void)
 */
static void push_down(Grid* G, int k) {
    G->known[k] = true;
    edges_of_subgrids(G);
    for (int i = 0; i < G->n; i++)
        if (!G->lanes || k != G->gk || G->it[i].def[k])
            push_item(G, k, &G->it[i]);
}

/**
 * Hand the final tracks of axis k to one subgrid item, and to the subgrids inside it.
 * @param G (Grid*)
 * @param k (int)
 * @param it (GItem*)
 * @return (void)
 */
static void push_item(Grid* G, int k, GItem* it) {
    Grid* S = it->sub;
    if (!S || !it->subk[k])
        return;
    LBox* c         = it->c;
    int sk          = c->orth ? !k : k;
    GAxis* a        = &S->ax[sk];
    const GAxis* u  = &G->ax[k];
    const Track* ul = &u->tr[it->e[k] - 1];
    f32 from = u->tr[it->a[k]].pos, to = ul->pos + ul->base, d;
    Len own  = sk ? c->ls->row_gap : c->ls->col_gap;
    a->total = MAX(0, to - from - a->mbp[0] - a->mbp[1]);
    if (is_pct(own))
        a->gap = ly_gap(own, a->total);
    d        = (a->gap - u->gap) / 2;
    f32* out = sub_tracks(S->given, sk);
    for (int j = 0; j < a->n; j++) {
        const Track* t = &u->tr[a->rev ? it->e[k] - 1 - j : it->a[k] + j];
        f32 p = (a->rev ? to - t->pos - t->base : t->pos - from) - a->mbp[0], q = p + t->base;
        p            = j ? p + d : 0;
        q            = j < a->n - 1 ? q - d : a->total;
        a->tr[j].pos = out[2 * j] = p;
        a->tr[j].base = out[2 * j + 1] = MAX(0, q - p);
    }
    *(sk ? &S->ch : &S->cw) = a->total;
    if (!c->sub || c->sub->bytes != S->given->bytes || memcmp(c->sub, S->given, c->sub->bytes))
        keep_sub(c, S->given);
    push_down(S, sk);
}

/**
 * Before the rows: subgrids that share only those need columns of their own to know how tall their
 * items get.
 * @param G (Grid*)
 * @return (void)
 */
static void own_columns(Grid* G) {
    for (int i = 0; i < G->n; i++) {
        GItem* it = &G->it[i];
        LBox* c   = it->c;
        if (!it->sub)
            continue;
        if (!it->sub->ax[0].sub && !c->orth) {
            f32 w    = area_size(&G->ax[0], it, 0);
            Space sp = area_space(w, INDEF);
            ly_margins(c, w);
            ly_edges(G->L, c, w);
            w = MAX(0,
                    (fills(it, 0) ? fill_size(G, it, 0, w, &sp, INDEF) : ly_used_w(G->L, c, &sp)) -
                        ly_edge_w(c) - c->sb.l - c->sb.r);
            if (c->ls->grid_cols && c->ls->grid_cols->auto_n && w != it->sub->cw) {
                grid_close(it->sub);
                free(it->sub);
                open_sub(G, it, w);
                subgrid_edges(G);
            }
            Grid* S      = it->sub;
            S->cw        = w;
            S->ax[0].gap = ly_gap(c->ls->col_gap, w);
            size_columns(S, false);
        }
        own_columns(it->sub);
    }
}

static void size_rows(Grid* G, Avail av);

/**
 * The same the other way round, for items whose width depends on their height.
 * @param G (Grid*)
 * @return (void)
 */
static void own_rows(Grid* G) {
    for (int i = 0; i < G->n; i++) {
        GItem* it = &G->it[i];
        LBox* c   = it->c;
        Grid* S   = it->sub;
        if (!S)
            continue;
        if (!S->ax[1].sub && !c->orth && S->known[0]) {
            f32 h = S->ch;
            if (!is_def(h) && G->known[1] && fills(it, 1)) {
                h        = area_size(&G->ax[1], it, 1);
                Space sp = area_space(INDEF, h);
                h        = MAX(0, fill_size(G, it, 1, h, &sp, INDEF) - ly_edge_h(c) - ly_sb_h(c));
            }
            size_rows(S, (Avail){.size    = h,
                                 .basis   = h,
                                 .hi      = INFINITY,
                                 .stretch = stretchy(c->ls->align_content)});
        }
        own_rows(S);
    }
}

/**
 * Return the used content height of the container for this height of its content.
 * @param G (Grid*)
 * @param in (const Inner*)
 * @param content (f32)
 * @return (f32)
 */
static f32 grid_inner_h(Grid* G, const Inner* in, f32 content) {
    return MAX(0, ly_used_h(G->L, G->b, in->sp, content) - ly_edge_h(G->b) - ly_sb_h(G->b));
}

/**
 * 9.1: the containing block of an absolutely positioned child. Along one axis, from the low end of
 * the padding box.
 * @param G (const Grid*)
 * @param k (int)
 * @param s (GridLine)
 * @param e (GridLine)
 * @param rev (bool)
 * @param size (f32)
 * @param pad0 (f32)
 * @param pad1 (f32)
 * @param lo (f32*)
 * @param len (f32*)
 * @return (void)
 */
static void abs_axis(const Grid* G, int k, GridLine s, GridLine e, bool rev, f32 size, f32 pad0,
                     f32 pad1, f32* lo, f32* len) {
    const GAxis* a = &G->ax[k];
    f32 full = size + pad0 + pad1, f = rev ? -pad1 : -pad0, t = size + (rev ? pad0 : pad1);
    if (s.kind == 2 && e.kind != 1)
        s.kind = 0;
    if (e.kind == 2 && s.kind != 1)
        e.kind = 0;
    int l0 = 0, l1 = 0;
    bool h0 = s.kind != 0, h1 = e.kind != 0;
    if (h0 || h1) {
        if (h0 && h1)
            resolve_lines(a, s, e, &l0, &l1);
        else if (h0)
            l0 = line_of(a, s, false);
        else
            l1 = line_of(a, e, true);
        l0 += a->neg;
        l1 += a->neg;
        if (l0 < 0 || l0 > a->n)
            h0 = false;
        if (l1 < 0 || l1 > a->n)
            h1 = false;
        if (h0)
            f = !a->n ? 0 : l0 < a->n ? a->tr[l0].pos : a->tr[a->n - 1].pos + a->tr[a->n - 1].base;
        if (h1)
            t = !a->n ? 0 : l1 > 0 ? a->tr[l1 - 1].pos + a->tr[l1 - 1].base : a->tr[0].pos;
    }
    if (t < f)
        t = f;
    *len = t - f;
    *lo  = rev ? size - t + pad0 : f + pad0;
    (void)full;
}

/**
 * Store the containing block that grid lines give an absolutely positioned child.
 * @param G (const Grid*)
 * @param c (LBox*)
 * @param rtl (bool)
 * @return (void)
 */
static void abs_area(const Grid* G, LBox* c, bool rtl) {
    const LBox* b          = G->b;
    const ComputedStyle* s = c->b.cs;
    if (!c->area)
        c->area = xcalloc(1, sizeof *c->area);
    f32 lo, len;
    abs_axis(G, 0, s->col_start, s->col_end, rtl, G->cw, b->pad.l, b->pad.r, &lo, &len);
    c->area->x = b->bor.l + b->sb.l + lo;
    c->area->w = len;
    abs_axis(G, 1, s->row_start, s->row_end, false, G->ch, b->pad.t, b->pad.b, &lo, &len);
    c->area->y = b->bor.t + b->sb.t + lo;
    c->area->h = len;
}

/**
 * Set the static position of an out-of-flow child, aligned in its area or the content box.
 * @param G (Grid*)
 * @param c (LBox*)
 * @param rtl (bool)
 * @return (void)
 */
static void place_abs(Grid* G, LBox* c, bool rtl) {
    LBox* b                = G->b;
    const ComputedStyle* s = c->ps;
    Align js = s->justify_self.kind == AL_AUTO ? b->ls->justify_items : s->justify_self,
          as = s->align_self.kind == AL_AUTO ? b->ls->align_items : s->align_self;
    if (G->lanes) {
        Align *pile = G->gk ? &js : &as, *across = G->gk ? &as : &js;
        if (G->fill_rev)
            *pile = flow_align(*pile, stretchy(*pile));
        if (G->track_rev)
            *across = flow_align(*across, stretchy(*across));
    }
    f32 kx      = ly_align_k(js, rtl, ly_self_rev_in(c, b, true)),
        ky      = ly_align_k(as, false, ly_self_rev_in(c, b, false));
    c->salign_x = (u8)(2 * kx);
    c->salign_y = (u8)(2 * ky);
    Rect r      = {ly_cx(b), ly_cy(b), G->cw, G->ch};
    if (c->b.cb == &b->b) {
        abs_area(G, c, rtl);
        r = *c->area;
    } else {
        free(c->area);
        c->area = NULL;
    }
    c->sx = r.x + kx * r.w;
    c->sy = r.y + ky * r.h;
}

/**
 * Store the used track sizes with the box, for getComputedStyle().
 * @param G (Grid*)
 * @return (void)
 */
static void publish(Grid* G) {
    int nc     = G->ax[0].sub || (G->lanes && G->gk) ? 0 : G->ax[0].n,
        nr     = G->ax[1].sub || (G->lanes && !G->gk) ? 0 : G->ax[1].n;
    GridExt* x = xcalloc(1, sizeof *x + (size_t)(nc + nr) * sizeof(f32));
    x->ncols   = nc;
    x->nrows   = nr;
    for (int k = 0; k < 2; k++) {
        x->lead[k] = G->ax[k].neg;
        x->reps[k] = G->ax[k].reps;
        x->sub[k]  = G->ax[k].sub ? G->ax[k].n : 0;
    }
    for (int i = 0; i < nc; i++)
        x->v[i] = G->ax[0].tr[i].base;
    for (int i = 0; i < nr; i++)
        x->v[nc + i] = G->ax[1].tr[i].base;
    free(G->b->b.ext);
    G->b->b.ext = x;
}

/**
 * Return borrowed track sizes of a grid and what repeat() made; false when there are none.
 * @param b (const LBox*)
 * @param cols (const f32**)
 * @param ncols (int*)
 * @param rows (const f32**)
 * @param nrows (int*)
 * @param lead (int[2])
 * @param reps (int[2])
 * @param sub (int[2])
 * @return (bool)
 */
bool ly_grid_tracks(const LBox* b, const f32** cols, int* ncols, const f32** rows, int* nrows,
                    int lead[2], int reps[2], int sub[2]) {
    if (b->b.kind != BOX_GRID || !b->b.ext)
        return false;
    const GridExt* x = b->b.ext;
    *cols            = x->v;
    *ncols           = x->ncols;
    *rows            = x->v + x->ncols;
    *nrows           = x->nrows;
    memcpy(lead, x->lead, sizeof x->lead);
    memcpy(reps, x->reps, sizeof x->reps);
    memcpy(sub, x->sub, sizeof x->sub);
    return true;
}

/**
 * Lay out an item in its area and align it there, auto margins first.
 * @param G (Grid*)
 * @param it (GItem*)
 * @param rtl (bool)
 * @return (void)
 */
static void place_item(Grid* G, GItem* it, bool rtl) {
    LBox *b = G->b, *c = it->c;
    Layout* L = G->L;
    f32 w = area_size(&G->ax[0], it, 0), h = area_size(&G->ax[1], it, 1);
    Space sp = G->lanes ? area_space(G->gk ? G->cw : w, G->gk ? h : G->basis_h) : area_space(w, h);
    ly_margins(c, sp.cbw);
    ly_edges(L, c, sp.cbw);
    bool fx = fills(it, 0), fy = fills(it, 1);
    if (fy)
        sp.fix_h = fill_size(G, it, 1, h, &sp, c->orth ? INDEF : c->content_h);
    if (fx)
        sp.fix_w = fill_size(G, it, 0, w, &sp, INDEF);
    ly_layout(L, c, &sp);
    if (c->b.cs->position == POS_RELATIVE) {
        if (!c->area)
            c->area = xcalloc(1, sizeof *c->area);
        c->area->w = w;
        c->area->h = h;
    } else if (c->area) {
        free(c->area);
        c->area = NULL;
    }
    const Len* m = c->ps->margin;
    f32 roomx = w - ly_pw(c) - c->m.l - c->m.r, roomy = h - ly_ph(c) - c->m.t - c->m.b;
    bool l = len_is_auto(m[SIDE_LEFT]), r = len_is_auto(m[SIDE_RIGHT]),
         t = len_is_auto(m[SIDE_TOP]), d = len_is_auto(m[SIDE_BOTTOM]);
    f32 x = 0, y = 0;
    if (l || r) {
        if (roomx > 0) {
            f32 v = l && r ? roomx / 2 : roomx;
            if (l)
                c->m.l += v;
            if (r)
                c->m.r += v;
        } else
            x = rtl ? roomx : 0;
    } else {
        Align a = it->as[0];
        if (roomx < 0 && a.safe)
            a.kind = AL_START;
        if (a.kind == AL_FLEX_START)
            a.kind = AL_START;
        if (a.kind == AL_FLEX_END)
            a.kind = AL_END;
        x = roomx * ly_align_k(a, rtl, ly_self_rev_in(c, b, true));
    }
    if (t || d) {
        if (roomy > 0) {
            f32 v = t && d ? roomy / 2 : roomy;
            if (t)
                c->m.t += v;
            if (d)
                c->m.b += v;
        }
    } else {
        Align a = it->as[1];
        if (roomy < 0 && a.safe)
            a.kind = AL_START;
        y = roomy * ly_align_k(a, false, ly_self_rev_in(c, b, false));
    }
    f32 ax = G->ax[0].tr[it->a[0]].pos, ay = G->ax[1].tr[it->a[1]].pos;
    if (rtl)
        ax = G->cw - ax - w;
    c->x = ly_cx(b) + ax + x + c->m.l;
    c->y = ly_cy(b) + ay + y + c->m.t;
}

/**
 * Whether a width depends on the heights of the rows.
 * @param G (const Grid*)
 * @return (bool)
 */
static bool row_dependent(const Grid* G) {
    for (int i = 0; i < G->n; i++) {
        const LBox* c = G->it[i].c;
        if (G->it[i].sub && row_dependent(G->it[i].sub))
            return true;
        if (c->orth || (has_ratio(c) && (fills(&G->it[i], 1) || is_pct(c->ps->height))))
            return true;
    }
    return false;
}

/**
 * The tracks of a subgrid as its parent left them; false while it has not got to them.
 * @param G (Grid*)
 * @param k (int)
 * @return (bool)
 */
static bool take_tracks(Grid* G, int k) {
    GAxis* a = &G->ax[k];
    if (!a->sub)
        return false;
    const f32* v = sub_tracks(G->b->sub, k);
    f32 end      = 0;
    for (int i = 0; i < a->n; i++) {
        a->tr[i].pos  = v[2 * i];
        a->tr[i].base = v[2 * i + 1];
        end           = MAX(end, v[2 * i] + v[2 * i + 1]);
    }
    a->total = end;
    return end > 0;
}

/**
 * Return the tracks a subgrid got from its parent, or NULL when it stands alone.
 * @param b (const LBox*)
 * @return (const SubGrid*)
 */
static const SubGrid* given_sub(const LBox* b) {
    return b->sub && b->b.parent && b->b.parent->kind == BOX_GRID && can_subgrid(b) ? b->sub : NULL;
}

/**
 * Size and place the columns; again means that rows are known and may change widths.
 * @param G (Grid*)
 * @param again (bool)
 * @return (void)
 */
static void size_columns(Grid* G, bool again) {
    if (!G->ax[0].sub) {
        init_tracks(G, 0, G->cw);
        if (again)
            own_rows(G);
        contributions(G, 0);
        size_tracks(G, 0,
                    (Avail){.size    = G->cw,
                            .basis   = G->cw,
                            .hi      = INFINITY,
                            .stretch = stretchy(G->b->ls->justify_content)});
        place_tracks(G, 0, G->cw, ly_rtl(G->b));
    }
    push_down(G, 0);
}

/**
 * Size and place the rows, giving subgrids that own their columns those first.
 * @param G (Grid*)
 * @param av (Avail)
 * @return (void)
 */
static void size_rows(Grid* G, Avail av) {
    if (!G->ax[1].sub) {
        own_columns(G);
        init_tracks(G, 1, av.basis);
        contributions(G, 1);
        size_tracks(G, 1, av);
        place_tracks(G, 1, av.size, false);
    } else
        own_columns(G);
    push_down(G, 1);
}

typedef struct Hole {
    int lane;
    f32 from, to;
} Hole;

typedef struct Lanes {
    Grid* G;
    f32* run;
    VEC(Hole) holes;
    int n;
    f32 gap, tie;
} Lanes;

/**
 * Return the first lane of the ith place an item can take, counted in filling direction.
 * @param l (const Lanes*)
 * @param i (int)
 * @param span (int)
 * @return (int)
 */
static int lane_at(const Lanes* l, int i, int span) {
    return l->G->track_rev ? l->n - span - i : i;
}

/**
 * Tell whether lane is free from at to end: past its run, or in one of its holes.
 * @param l (const Lanes*)
 * @param lane (int)
 * @param at (f32)
 * @param end (f32)
 * @return (bool)
 */
static bool fits_hole(const Lanes* l, int lane, f32 at, f32 end) {
    if (l->run[lane] <= at + 0.01f)
        return true;
    for (size_t j = 0; j < l->holes.n; j++) {
        const Hole* h = &l->holes.p[j];
        if (h->lane == lane && h->to > h->from && h->from <= at + 0.01f && end <= h->to + 0.01f)
            return true;
    }
    return false;
}

/**
 * Return the highest place in the lanes f..f+span that takes size, INFINITY when none does.
 * @param l (const Lanes*)
 * @param f (int)
 * @param span (int)
 * @param size (f32)
 * @return (f32)
 */
static f32 find_hole(const Lanes* l, int f, int span, f32 size) {
    f32 best = INFINITY;
    for (size_t i = 0; i < l->holes.n + (size_t)span; i++) {
        const bool hole = i < l->holes.n;
        const f32 at    = hole ? l->holes.p[i].from : l->run[f + (int)(i - l->holes.n)];
        if ((hole && (l->holes.p[i].lane < f || l->holes.p[i].lane >= f + span)) || at >= best)
            continue;
        bool fit = true;
        for (int j = f; j < f + span && fit; j++)
            fit = fits_hole(l, j, at, at + size + l->gap);
        if (fit)
            best = at;
    }
    return best;
}

/**
 * Take the room of an item placed at `at` out of the holes of its lanes.
 * @param l (Lanes*)
 * @param f (int)
 * @param span (int)
 * @param at (f32)
 * @param size (f32)
 * @return (void)
 */
static void fill_hole(Lanes* l, int f, int span, f32 at, f32 size) {
    for (size_t j = 0, n = l->holes.n; j < n; j++) {
        const Hole h = l->holes.p[j];
        if (h.lane < f || h.lane >= f + span || h.from > at + 0.01f ||
            at + size + l->gap > h.to + 0.01f)
            continue;
        const f32 rest = MAX(h.from, at + size + l->gap);
        if (rest == h.from)
            continue;
        if (at > h.from + 0.01f) {
            l->holes.p[j].to = at;
            vec_push(&l->holes, ((Hole){h.lane, rest, h.to}));
        } else
            l->holes.p[j].from = rest;
    }
}

/**
 * How much of the stacking axis the item takes, margins included. mode: its min-content or
 * max-content size when the rows are asked for one.
 * @param G (Grid*)
 * @param it (GItem*)
 * @param mode (int)
 * @return (f32)
 */
static f32 stack_size(Grid* G, GItem* it, int mode) {
    LBox* c     = it->c;
    const f32 w = G->gk ? G->cw : area_size(&G->ax[0], it, 0),
              h = G->gk ? area_size(&G->ax[1], it, 1) : G->basis_h;
    Space sp    = area_space(w, h);
    ly_margins(c, is_def(w) ? w : 0);
    ly_edges(G->L, c, is_def(w) ? w : 0);
    if (G->gk) {
        if (fills(it, 1))
            sp.fix_h = fill_size(G, it, 1, h, &sp, INDEF);
        if (mode != M_LAYOUT) {
            const MinMax m = ly_contrib_h(G->L, c, h, sp.fix_h);
            return mode == M_MIN ? m.min : m.max;
        }
    } else if (fills(it, 0))
        sp.fix_w = fill_size(G, it, 0, w, &sp, INDEF);
    ly_try(G->L, c, &sp);
    ly_edges(G->L, c, is_def(w) ? w : 0);
    return G->gk ? c->m.l + c->m.r + ly_pw(c) : c->m.t + c->m.b + ly_ph(c);
}

/**
 * Return where an item over the lanes [f, f + span) goes: below the longest of them.
 * @param l (const Lanes*)
 * @param f (int)
 * @param span (int)
 * @return (f32)
 */
static f32 lanes_top(const Lanes* l, int f, int span) {
    f32 top = 0;
    for (int j = f; j < f + span; j++)
        top = MAX(top, l->run[j]);
    return top;
}

/**
 * Return the first lane for an item that may go anywhere: the shortest ones, from cursor on.
 * @param l (const Lanes*)
 * @param span (int)
 * @param cursor (int)
 * @return (int)
 */
static int pick_lane(const Lanes* l, int span, int cursor) {
    const GAxis* a = &l->G->ax[l->G->gk];
    f32* tops      = xcalloc((size_t)l->n + 1, sizeof *tops);
    f32 best       = INFINITY;
    int pick       = -1;
    for (int p = 0; p + span <= l->n; p++) {
        const int from = lane_at(l, p, span);
        tops[p]        = has_dead(a, from, from + span) ? INFINITY : lanes_top(l, from, span);
        best           = MIN(best, tops[p]);
    }
    for (int p = 0; p + span <= l->n && isfinite(best); p++)
        if (tops[p] <= best + l->tie && isfinite(tops[p]) &&
            (pick < 0 || (pick < cursor && p >= cursor)))
            pick = p;
    free(tops);
    return lane_at(l, MAX(pick, 0), span);
}

/**
 * Find a hole above top for an item at the lane f; returns its lane and sets top, or -1.
 * @param l (const Lanes*)
 * @param it (const GItem*)
 * @param f (int)
 * @param size (f32)
 * @param top (f32*)
 * @return (int)
 */
static int pick_hole(const Lanes* l, const GItem* it, int f, f32 size, f32* top) {
    const int k    = l->G->gk;
    const GAxis* a = &l->G->ax[k];
    const int span = it->e[k] - it->a[k];
    const f32 wide = area_size(a, it, k);
    f32 best       = INFINITY;
    for (int pass = 0; pass < 2; pass++)
        for (int p = it->def[k] ? l->n : 0; p <= l->n; p++) {
            const int from = p < l->n ? lane_at(l, p, span) : it->def[k] ? f : -1;
            if (from < 0 || from + span > l->n || has_dead(a, from, from + span))
                continue;
            const GItem there = {.a = {from, from}, .e = {from + span, from + span}};
            if (fabsf(area_size(a, &there, k) - wide) > 0.05f)
                continue;
            const f32 at = find_hole(l, from, span, size);
            if (!pass)
                best = MIN(best, at);
            else if (best < *top - 0.01f && at < *top && at <= best + l->tie) {
                *top = at;
                return from;
            }
        }
    return -1;
}

/**
 * Give the item the lanes [f, f + span) of the grid axis.
 * @param G (Grid*)
 * @param it (GItem*)
 * @param f (int)
 * @param span (int)
 * @return (void)
 */
static void set_lanes(Grid* G, GItem* it, int f, int span) {
    const int k = G->gk;
    it->a[k]    = f;
    it->e[k]    = f + span;
    if (!it->def[k])
        push_item(G, k, it);
}

/**
 * Give every item its lanes and its place in them; returns how far they reach.
 * @param G (Grid*)
 * @param mode (int)
 * @return (f32)
 */
static f32 fill_lanes(Grid* G, int mode) {
    const int k     = G->gk;
    Lanes l         = {.G = G, .n = G->ax[k].n, .gap = G->ax[!k].gap};
    const Len tol   = G->b->ls->fit_tolerance;
    const f32 basis = k ? G->ch : G->cw;
    l.tie           = tol.kind == LEN_NORMAL ? G->b->ls->font_size
                      : tol.kind == LEN_NONE ? INFINITY
                                             : MAX(0, len_resolve(tol, is_def(basis) ? basis : 0));
    l.run           = xcalloc((size_t)l.n + 1, sizeof *l.run);
    f32 reach       = 0;
    int cursor      = 0;
    for (int i = 0; i < G->n; i++) {
        GItem* it      = &G->it[i];
        const int span = it->e[k] - it->a[k], old = cursor;
        int f = it->def[k] ? it->a[k] : pick_lane(&l, span, cursor);
        if (!it->def[k])
            cursor = lane_at(&l, f, span) + span;
        f32 top = lanes_top(&l, f, span);
        set_lanes(G, it, f, span);
        const f32 size = stack_size(G, it, mode);
        const int hole = G->dense && l.holes.n ? pick_hole(&l, it, f, size, &top) : -1;
        if (hole >= 0) {
            fill_hole(&l, hole, span, top, size);
            cursor = old;
            if (hole != f)
                set_lanes(G, it, hole, span);
            f = hole;
        }
        it->at  = top;
        it->end = top + MAX(0, size);
        reach   = MAX(reach, it->end);
        for (int j = f; j < f + span; j++) {
            if (G->dense && top > l.run[j] + 0.01f)
                vec_push(&l.holes, ((Hole){j, l.run[j], top}));
            l.run[j] = MAX(l.run[j], top + size + l.gap);
        }
    }
    vec_free(&l.holes);
    free(l.run);
    G->placed = mode == M_LAYOUT;
    for (int i = 0; i < G->n && !G->placed; i++)
        if (!G->it[i].def[k]) {
            G->it[i].e[k] -= G->it[i].a[k];
            G->it[i].a[k] = 0;
        }
    return reach;
}

static const Grid* slot_grid;

/**
 * Order items by their position in the stacking axis, for qsort(); reads slot_grid.
 * @param x (const void*)
 * @param y (const void*)
 * @return (int)
 */
static int by_slot(const void* x, const void* y) {
    const int i = *(const int*)x, j = *(const int*)y;
    const f32 a = slot_grid->it[i].at, b = slot_grid->it[j].at;
    return a != b ? (a > b) - (a < b) : i - j;
}

/**
 * 6.3, 6.4: stretches the slot of each item up to the next one in its lanes and moves them all to
 * where the container aligns them.
 * @param G (Grid*)
 * @param reach (f32)
 * @param size (f32)
 * @return (void)
 */
static void place_slots(Grid* G, f32 reach, f32 size) {
    const int k    = G->gk;
    const GAxis* a = &G->ax[k];
    Align ac       = k ? G->b->ls->justify_content : G->b->ls->align_content;
    f32 *next = xcalloc((size_t)a->n + 1, sizeof *next), at = 0, between, full = MAX(size, reach);
    int* order     = xcalloc((size_t)G->n + 1, sizeof *order);
    const bool rtl = !k ? false : ly_rtl(G->b);
    if (stretchy(ac)) {
        if (G->fill_rev)
            at = size - full;
    } else {
        full = reach;
        if (ac.kind == AL_LEFT || ac.kind == AL_RIGHT)
            ac.kind = k && (ac.kind == AL_RIGHT) != rtl ? AL_END : AL_START;
        if (ac.kind == AL_BETWEEN)
            ac.kind = AL_FLEX_START;
        if (G->fill_rev)
            ac = flow_align(ac, false);
        if (G->fill_rev && ac.safe && size < reach)
            ac = (Align){.kind = AL_END};
        ly_distribute(ac, size - reach, 1, &at, &between);
    }
    for (int i = 0; i < G->n; i++)
        order[i] = i;
    slot_grid = G;
    if (G->n > 1)
        qsort(order, (size_t)G->n, sizeof *order, by_slot);
    for (int j = 0; j < a->n; j++)
        next[j] = -1;
    for (int q = 0; q < G->n; q++) {
        GItem* it = &G->it[order[q]];
        it->first = false;
        for (int j = it->a[k]; j < it->e[k]; j++) {
            it->first |= next[j] < 0;
            next[j] = 0;
        }
    }
    for (int j = 0; j < a->n; j++)
        next[j] = INFINITY;
    for (int q = G->n - 1; q >= 0; q--) {
        GItem* it = &G->it[order[q]];
        f32 end   = full;
        it->last  = false;
        for (int j = it->a[k]; j < it->e[k]; j++) {
            it->last |= !isfinite(next[j]);
            end     = MIN(end, next[j] - G->ax[!k].gap);
            next[j] = it->at;
        }
        it->end = MAX(it->end, end);
    }
    free(next);
    free(order);
    for (int i = 0; i < G->n; i++) {
        GItem* it   = &G->it[i];
        const f32 f = it->at, e = it->end;
        it->at   = at + (G->fill_rev ? full - e : f);
        it->end  = at + (G->fill_rev ? full - f : e);
        Align* s = &it->as[!k];
        *s       = it->stack;
        if (s->kind == AL_BASELINE || s->kind == AL_NORMAL)
            s->kind = AL_FLEX_START;
        else if (s->kind == AL_LAST_BASELINE)
            s->kind = AL_END;
        if (G->fill_rev)
            *s = flow_align(*s, s->kind == AL_STRETCH && !fills(it, !k));
        if (G->track_rev)
            it->as[k] = flow_align(it->as[k], false);
    }
}

/**
 * Lay out the items of a lanes container once its tracks have their sizes.
 * @param G (Grid*)
 * @param in (Inner*)
 * @param rtl (bool)
 * @return (void)
 */
static void lanes_layout(Grid* G, Inner* in, bool rtl) {
    const int k     = G->gk;
    const f32 reach = fill_lanes(G, M_LAYOUT);
    if (!k) {
        in->content_h = reach;
        if (!is_def(G->ch))
            G->ch = grid_inner_h(G, in, reach);
    }
    const f32 size = k ? G->cw : G->ch;
    place_slots(G, reach, size);
    GAxis* a     = &G->ax[!k];
    G->known[!k] = true;
    for (int i = 0; i < G->n; i++) {
        a->tr[0].pos  = G->it[i].at;
        a->tr[0].base = G->it[i].end - G->it[i].at;
        place_item(G, &G->it[i], rtl);
    }
    a->tr[0].pos  = 0;
    a->tr[0].base = a->total = size;
    gather(G, k);
    for (size_t i = 0; i < G->sz[k].n; i++)
        entry_edges(G, &G->sz[k].p[i]);
    G->sz[!k].n = 0;
}

/**
 * Size the columns and rows of a grid (12.1), or the lanes, for a height that may be INDEF.
 * @param G (Grid*)
 * @param ar (Avail)
 * @return (void)
 */
static void size_axes(Grid* G, Avail ar) {
    if (!G->lanes || G->gk == 0)
        size_columns(G, false);
    if (!G->lanes || G->gk == 1)
        size_rows(G, ar);
    if (G->lanes || G->ax[0].sub || !row_dependent(G))
        return;
    const GAxis* a = &G->ax[0];
    f32* old       = xcalloc((size_t)a->n + 1, sizeof *old);
    for (int i = 0; i < a->n; i++)
        old[i] = a->tr[i].base;
    size_columns(G, true);
    bool changed = false;
    for (int i = 0; i < a->n; i++)
        changed |= fabsf(old[i] - a->tr[i].base) > 0.01f;
    free(old);
    if (changed)
        size_rows(G, ar);
}

/**
 * Size the rows again where they depend on the height that the content gave the container.
 * @param G (Grid*)
 * @param in (const Inner*)
 * @param ar (Avail)
 * @return (void)
 */
static void resolve_auto_height(Grid* G, const Inner* in, Avail ar) {
    GAxis* a       = &G->ax[1];
    const Len gap  = G->b->ls->row_gap;
    const bool pct = is_pct(gap);
    G->ch          = grid_inner_h(G, in, in->content_h);
    if (a->sub ||
        !(a->has_pct || pct || a->has_fr || (G->ch > in->content_h + 0.01f && ar.stretch)))
        return;
    a->gap  = ly_gap(gap, G->ch);
    ar.size = ar.basis = G->ch;
    if (!a->has_pct && !pct)
        ar.basis = INDEF;
    size_tracks(G, 1, ar);
}

/**
 * Move the items of a row that share a baseline to where their baselines meet.
 * @param G (Grid*)
 * @param r (int)
 * @return (void)
 */
static void shift_to_baselines(Grid* G, int r) {
    for (size_t i = 0; i < G->sz[r].n; i++) {
        const Entry* q = &G->sz[r].p[i];
        GItem* it      = q->it;
        const int k    = q->k;
        if (!it || !on_baseline(it, k))
            continue;
        Grid* S = q->own;
        LBox* c = it->c;
        bool low;
        const f32 size = area_size(&S->ax[k], it, k);
        f32 at         = S->ax[k].tr[it->a[k]].pos;
        if (!k && ly_rtl(S->b))
            at = S->cw - at - size;
        baseline_up(S, it, k, &low);
        if (k)
            c->y = ly_cy(S->b) + at +
                   (low ? it->shim[1] + c->m.t : size - it->shim[1] - c->m.b - ly_ph(c));
        else
            c->x = ly_cx(S->b) + at +
                   (low ? it->shim[0] + c->m.l : size - it->shim[0] - c->m.r - ly_pw(c));
    }
}

/**
 * Set the baselines of a lanes container from the items that open and close its lanes.
 * @param G (const Grid*)
 * @return (void)
 */
static void lanes_baselines(const Grid* G) {
    LBox* b = G->b;
    for (int i = 0; i < G->n; i++) {
        const GItem* it = &G->it[i];
        f32 p;
        if (it->first) {
            ly_item_baseline(b, it->c, false, false, &p);
            p += it->c->y;
            if (!is_def(b->base1) || p < b->base1)
                b->base1 = p;
        }
        if (it->last) {
            ly_item_baseline(b, it->c, false, true, &p);
            p += it->c->y;
            if (!is_def(b->base2) || p > b->base2)
                b->base2 = p;
        }
    }
}

/**
 * Return the item that gives the grid its first or last baseline (10.6), or NULL.
 * @param G (const Grid*)
 * @param end (bool)
 * @return (const GItem*)
 */
static const GItem* baseline_item(const Grid* G, bool end) {
    int row = end ? -1 : INT_MAX;
    for (int i = 0; i < G->n; i++)
        row = end ? MAX(row, G->it[i].e[1] - 1) : MIN(row, G->it[i].a[1]);
    const GItem* pick = NULL;
    int base          = 0;
    for (int i = 0; i < G->n; i++) {
        const GItem* it = &G->it[i];
        if (it->a[1] > row || it->e[1] <= row)
            continue;
        const int on      = on_baseline(it, 1) && (end ? it->e[1] - 1 == row : it->a[1] == row)
                                ? 2
                                : !it->c->orth && !isnan(end ? it->c->base2 : it->c->base1);
        const bool nearer = !pick || (end ? it->a[0] > pick->a[0] ||
                                                (it->a[0] == pick->a[0] && it->a[1] >= pick->a[1])
                                          : it->a[0] < pick->a[0]);
        if (on > base || (on == base && nearer)) {
            pick = it;
            base = on;
        }
    }
    return pick;
}

/**
 * Give the static or absolute positions in this grid to the out-of-flow boxes that need them.
 * @param G (Grid*)
 * @param rtl (bool)
 * @return (void)
 */
static void place_oofs(Grid* G, bool rtl) {
    LBox* b         = G->b;
    const Layout* L = G->L;
    EACH_CHILD (c, b)
        if (c->b.oof)
            place_abs(G, c, rtl);
    if (!ly_is_abs_cb(b))
        return;
    for (size_t i = 0; i < L->oofs.n; i++) {
        LBox* c = L->oofs.p[i];
        if (c->b.cb == &b->b && c->b.parent != &b->b)
            abs_area(G, c, rtl);
    }
}

/**
 * Lay out a grid or lanes container, its subgrids and out-of-flow children.
 * @param L (Layout*)
 * @param b (LBox*)
 * @param in (Inner*)
 * @return (void)
 */
static void grid_layout(Layout* L, LBox* b, Inner* in) {
    Grid G                 = {0};
    const ComputedStyle* s = b->ls;
    const f32 e            = ly_edge_h(b) + ly_sb_h(b);
    const f32 fixed        = is_def(in->h)           ? in->h
                             : is_def(in->sp->fix_h) ? MAX(0, in->sp->fix_h - e)
                                                     : INDEF;
    const bool rtl         = ly_rtl(b);
    G.cw                   = in->w;
    G.ch                   = fixed;
    grid_open(&G, L, b, in->w, INDEF,
              is_def(fixed)         ? fixed
              : isfinite(in->max_h) ? in->max_h
                                    : INDEF,
              in->min_h > 0 ? in->min_h : INDEF, given_sub(b));
    const bool stacks_rows = G.lanes && G.gk == 0;
    if (!is_def(fixed) && !G.ax[1].sub)
        G.ax[1].gap = ly_gap(s->row_gap, INDEF);
    for (int k = 0; k < 2; k++)
        if (G.ax[k].sub) {
            take_tracks(&G, k);
            G.known[k] = true;
        }
    G.basis_h = fixed;
    if (G.lanes && G.gk && G.ax[0].n) {
        G.ax[0].tr[0].base = G.ax[0].total = G.cw;
        G.known[0]                         = true;
    }
    const Avail ar = {.size    = fixed,
                      .basis   = fixed,
                      .lo      = in->min_h,
                      .hi      = in->max_h,
                      .stretch = stretchy(s->align_content)};
    size_axes(&G, ar);
    in->content_h = G.ax[1].total;
    if (!is_def(fixed) && !stacks_rows)
        resolve_auto_height(&G, in, ar);
    if (!G.ax[1].sub && !stacks_rows) {
        place_tracks(&G, 1, G.ch, false);
        push_down(&G, 1);
    }
    if (G.lanes)
        lanes_layout(&G, in, rtl);
    else
        for (int i = 0; i < G.n; i++)
            place_item(&G, &G.it[i], rtl);
    for (int r = 0; r < 2; r++)
        if (baseline_shims(&G, r))
            shift_to_baselines(&G, r);
    if (stacks_rows)
        lanes_baselines(&G);
    for (int end = 0; end < 2 && !stacks_rows; end++) {
        const GItem* it = baseline_item(&G, end);
        f32 p;
        if (!it)
            continue;
        ly_item_baseline(b, it->c, false, end, &p);
        *(end ? &b->base2 : &b->base1) = it->c->y + p;
    }
    place_oofs(&G, rtl);
    publish(&G);
    if (b->center_y)
        in->content_h = MAX(in->content_h, G.ch);
    grid_close(&G);
}

/**
 * Return the min- and max-content width of a grid container.
 * @param L (Layout*)
 * @param b (LBox*)
 * @param h (f32)
 * @return (MinMax)
 */
static MinMax grid_minmax(Layout* L, LBox* b, f32 h) {
    Grid G                 = {.cw = INDEF, .ch = h};
    const ComputedStyle* s = b->ls;
    f32 cap                = s->width.kind == LEN_PX   ? s->width.v
                             : s->max_w.kind == LEN_PX ? s->max_w.v
                                                       : INDEF,
        lo                 = s->min_w.kind == LEN_PX ? s->min_w.v : INDEF;
    if (s->box_sizing == 1) {
        if (is_def(cap))
            cap = MAX(0, cap - ly_edge_w(b));
        if (is_def(lo))
            lo = MAX(0, lo - ly_edge_w(b));
    }
    grid_open(&G, L, b, cap, lo, h, INDEF, given_sub(b));
    MinMax m;
    if (G.ax[0].sub) {
        take_tracks(&G, 0);
        m.min = m.max = G.ax[0].total;
        grid_close(&G);
        return m;
    }
    if (G.ax[1].sub)
        G.known[1] = take_tracks(&G, 1);
    G.basis_h = h;
    if (G.lanes && G.gk) {
        size_rows(
            &G,
            (Avail){.size = h, .basis = h, .hi = INFINITY, .stretch = stretchy(s->align_content)});
        m.max = fill_lanes(&G, M_MAX);
        m.min = m.max;
        grid_close(&G);
        return m;
    }
    G.ax[0].gap = ly_gap(s->col_gap, INDEF);
    init_tracks(&G, 0, INDEF);
    contributions(&G, 0);
    if (!G.lanes && row_dependent(&G) && !G.ax[1].sub) {
        size_tracks(&G, 0, (Avail){.size = INDEF, .basis = INDEF, .hi = INFINITY, .mode = M_MAX});
        place_tracks(&G, 0, INDEF, false);
        push_down(&G, 0);
        size_rows(
            &G,
            (Avail){.size = h, .basis = h, .hi = INFINITY, .stretch = stretchy(s->align_content)});
        own_rows(&G);
        contributions(&G, 0);
    }
    size_tracks(&G, 0, (Avail){.size = INDEF, .basis = INDEF, .hi = INFINITY, .mode = M_MIN});
    m.min = G.ax[0].total;
    size_tracks(&G, 0, (Avail){.size = INDEF, .basis = INDEF, .hi = INFINITY, .mode = M_MAX});
    m.max = G.ax[0].total;
    grid_close(&G);
    return m;
}

const Algo ly_grid_algo = {grid_layout, grid_minmax};
