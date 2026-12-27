#include "import.h"
#include "inspect_text.h"
#include <stdlib.h>

enum { FILES_MAX = 20000, SEGS_MAX = 8000000, VALUES_MAX = 4000000 };

typedef struct Seg {
    i32 line, col, file, to_line, to_col;
} Seg;

struct IMap {
    Arena a;
    VEC(Str) names, texts;
    VEC(Seg) segs;
    VEC(u32) by_file;
};

/**
 * Read a number in Base64 VLQ.
 * @param s (Str*) what is left
 * @param out (i64*)
 * @return (bool) false: there is none
 */
static bool vlq(Str* s, i64* out) {
    static const char digits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    u64 v                      = 0;
    for (int shift = 0; s->n && shift < 35; shift += 5) {
        const char* d = s->p[0] ? strchr(digits, s->p[0]) : NULL;
        if (!d)
            return false;
        const u64 x = (u64)(d - digits);
        s->p++;
        s->n--;
        v |= (x & 31) << shift;
        if (!(x & 32)) {
            *out = v & 1 ? -(i64)(v >> 1) : (i64)(v >> 1);
            return true;
        }
    }
    return false;
}

/**
 * Add to a number of a segment.
 * @param to (i64*)
 * @param by (i64)
 * @return (bool) false: it is no place any more
 */
static bool move(i64* to, i64 by) {
    *to += by;
    return *to >= 0 && *to <= INT32_MAX;
}

/**
 * Read the mappings of a map, or of a section of one.
 * @param m (IMap*)
 * @param s (Str)
 * @param first (int) the number of its first file
 * @param at (IPlace) where it begins in the script
 * @return (void)
 */
static void read_mappings(IMap* m, Str s, int first, IPlace at) {
    i64 col = at.col, file = 0, to_line = 0, to_col = 0, line = at.line;
    while (s.n && m->segs.n < SEGS_MAX) {
        if (s.p[0] == ';' || s.p[0] == ',') {
            if (s.p[0] == ';') {
                line++;
                col = 0;
            }
            s = str_sub(s, 1, s.n);
            continue;
        }
        i64 d[5];
        int n = 0;
        while (n < 5 && s.n && s.p[0] != ',' && s.p[0] != ';' && vlq(&s, &d[n]))
            n++;
        if ((s.n && s.p[0] != ',' && s.p[0] != ';') || !n || !move(&col, d[0]) || line > INT32_MAX)
            return;
        if (n < 4)
            continue;
        if (!move(&file, d[1]) || !move(&to_line, d[2]) || !move(&to_col, d[3]))
            return;
        if ((size_t)(first + file) < m->names.n)
            vec_push(&m->segs,
                     ((Seg){(i32)line, (i32)col, (i32)(first + file), (i32)to_line, (i32)to_col}));
    }
}

/**
 * Read a map that has no sections.
 * @param m (IMap*)
 * @param j (const Json*)
 * @param at (IPlace) where it begins in the script
 * @return (void)
 */
static void read_part(IMap* m, const Json* j, IPlace at) {
    const Json *l = json_get(j, "sources"), *texts = json_get(j, "sourcesContent");
    const Str root  = json_text(j, "sourceRoot");
    const int first = (int)m->names.n;
    const Json* t   = texts ? texts->child : NULL;
    for (const Json* e = l ? l->child : NULL; e && m->names.n < FILES_MAX; e = e->next) {
        const bool slash = root.n && !str_ends(root, S("/"));
        vec_push(&m->names, arena_printf(&m->a, STR_FMT "%s" STR_FMT, STR_ARG(root),
                                         slash ? "/" : "", STR_ARG(str_cut(e->text, 2000))));
        vec_push(&m->texts, t ? arena_str(&m->a, t->text) : S(""));
        t = t ? t->next : NULL;
    }
    read_mappings(m, json_text(j, "mappings"), first, at);
}

/**
 * Order segments by their place in the script.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_place(const void* a, const void* b) {
    const Seg *x = a, *y = b;
    return x->line != y->line ? (x->line < y->line ? -1 : 1)
           : x->col != y->col ? (x->col < y->col ? -1 : 1)
                              : 0;
}

static const Seg* sorted;

/**
 * Order the numbers of segments by file, line and column there.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_origin(const void* a, const void* b) {
    const Seg *x = &sorted[*(const u32*)a], *y = &sorted[*(const u32*)b];
    return x->file != y->file         ? (x->file < y->file ? -1 : 1)
           : x->to_line != y->to_line ? (x->to_line < y->to_line ? -1 : 1)
           : x->to_col != y->to_col   ? (x->to_col < y->to_col ? -1 : 1)
                                      : by_place(x, y);
}

/**
 * Read a source map.
 * @param json (Str)
 * @return (IMap*) NULL: it is none
 */
IMap* imap_parse(Str json) {
    Arena a = {0};
    if (str_starts(json, S(")]}"))) {
        const ptrdiff_t nl = str_find_ch(json, '\n');
        json               = nl < 0 ? S("") : str_sub(json, (size_t)nl + 1, json.n);
    }
    const Json* j = json_parse_most(&a, json, VALUES_MAX);
    IMap* m       = xcalloc(1, sizeof *m);
    if (j && json_num(j, "version", 0) == 3) {
        const Json* l = json_get(j, "sections");
        read_part(m, j, (IPlace){0, 0});
        for (const Json* e = l ? l->child : NULL; e; e = e->next) {
            const Json* at = json_get(e, "offset");
            read_part(m, json_get(e, "map"),
                      (IPlace){(int)CLAMP(json_num(at, "line", 0), 0, INT32_MAX),
                               (int)CLAMP(json_num(at, "column", 0), 0, INT32_MAX)});
        }
    }
    arena_free(&a);
    if (!m->names.n) {
        imap_free(m);
        return NULL;
    }
    if (m->segs.n)
        qsort(m->segs.p, m->segs.n, sizeof *m->segs.p, by_place);
    for (u32 i = 0; i < m->segs.n; i++)
        vec_push(&m->by_file, i);
    sorted = m->segs.p;
    if (m->by_file.n)
        qsort(m->by_file.p, m->by_file.n, sizeof *m->by_file.p, by_origin);
    return m;
}

/**
 * Free a map.
 * @param m (IMap*) or NULL
 * @return (void)
 */
void imap_free(IMap* m) {
    if (!m)
        return;
    arena_free(&m->a);
    vec_free(&m->names);
    vec_free(&m->texts);
    vec_free(&m->segs);
    vec_free(&m->by_file);
    free(m);
}

/**
 * Return how many files a script was made of.
 * @param m (const IMap*)
 * @return (int)
 */
int imap_files(const IMap* m) { return (int)m->names.n; }

/**
 * Return the name of a file.
 * @param m (const IMap*)
 * @param file (int)
 * @return (Str)
 */
Str imap_name(const IMap* m, int file) { return m->names.p[file]; }

/**
 * Return the text of a file.
 * @param m (const IMap*)
 * @param file (int)
 * @return (Str) empty: the map does not have it
 */
Str imap_text(const IMap* m, int file) { return m->texts.p[file]; }

/**
 * Find what was written for a place in the script.
 * @param m (const IMap*)
 * @param p (IPlace)
 * @param file (int*)
 * @param out (IPlace*)
 * @return (bool)
 */
bool imap_to(const IMap* m, IPlace p, int* file, IPlace* out) {
    size_t lo = 0, hi = m->segs.n;
    while (lo < hi) {
        const size_t mid = (lo + hi) / 2;
        const Seg* s     = &m->segs.p[mid];
        if (s->line < p.line || (s->line == p.line && s->col <= p.col))
            lo = mid + 1;
        else
            hi = mid;
    }
    if (!lo || m->segs.p[lo - 1].line != p.line)
        return false;
    *file = m->segs.p[lo - 1].file;
    *out  = (IPlace){m->segs.p[lo - 1].to_line, m->segs.p[lo - 1].to_col};
    return true;
}

/**
 * Find what a line of a file became in the script: that line, or the next one that is there.
 * @param m (const IMap*)
 * @param file (int)
 * @param line (int)
 * @param out (IPlace*)
 * @return (bool)
 */
bool imap_from(const IMap* m, int file, int line, IPlace* out) {
    size_t lo = 0, hi = m->by_file.n;
    while (lo < hi) {
        const size_t mid = (lo + hi) / 2;
        const Seg* s     = &m->segs.p[m->by_file.p[mid]];
        if (s->file < file || (s->file == file && s->to_line < line))
            lo = mid + 1;
        else
            hi = mid;
    }
    if (lo >= m->by_file.n || m->segs.p[m->by_file.p[lo]].file != file)
        return false;
    const Seg* s = &m->segs.p[m->by_file.p[lo]];
    *out         = (IPlace){s->line, s->col};
    return true;
}
