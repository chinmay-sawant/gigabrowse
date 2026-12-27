#ifndef WPTRUN_REPORT_H
#define WPTRUN_REPORT_H
#include "wptrun_results.h"

static const struct {
    const char *path, *owner;
} owners[] = {{"/css/cssom", "fix-engine"},
              {"/css/css-scroll", "fix-engine"},
              {"/css/css-view-transitions", "fix-engine"},
              {"/css/css-typed-om", "fix-engine"},
              {"/css/css-font-loading", "fix-engine"},
              {"/css/", "fix-style"},
              {"/", "fix-engine"}};

/**
 * Return who works on the directory of a test.
 * @param url (const char*)
 * @return (const char*)
 */
static const char* owner_of(const char* url) {
    for (size_t i = 0; i < ARRAY_LEN(owners); i++)
        if (!strncmp(url, owners[i].path, strlen(owners[i].path)))
            return owners[i].owner;
    return "-";
}

/**
 * Return the first parts of a test's directory.
 * @param url (const char*)
 * @param parts (int)
 * @return (Str)
 */
static Str group_dir(const char* url, int parts) {
    Str s    = str_c(url);
    size_t i = 1, last = 0;
    for (int k = 0; k < parts; k++) {
        while (i < s.n && s.p[i] != '/' && s.p[i] != '?' && s.p[i] != '#')
            i++;
        if (i >= s.n || s.p[i] != '/')
            break;
        last = i++;
    }
    return last ? str_sub(s, 1, last) : S("(files)");
}

/**
 * Return text on one line, cut at max bytes, for the terminal.
 * @param s (Str)
 * @param max (size_t)
 * @return (Str)
 */
static Str flat(Str s, size_t max) {
    s       = str_trim(str_sub(s, 0, max));
    char* p = arena_alloc(&A, s.n + 1);
    for (size_t i = 0; i < s.n; i++)
        p[i] = (u8)s.p[i] < 32 ? ' ' : s.p[i];
    return str_n(p, s.n);
}

typedef struct Row {
    Str name;
    int n, good, ok[4], sub, subpass, crash, hang, timeout, error, blank, teardown;
} Row;

/**
 * Count a result in a row of the summary.
 * @param w (Row*)
 * @param r (const Res*)
 * @return (void)
 */
static void row_add(Row* w, const Res* r) {
    w->n++;
    w->good += res_good(r);
    w->sub += r->total;
    w->subpass += r->pass;
    w->blank += r->blank;
    w->teardown += r->teardown;
    w->crash += res_crashed(r);
    w->hang += !strcmp(r->status, "HANG") || !strcmp(r->status, "OOM");
    w->timeout += !strcmp(r->status, "TIMEOUT");
    w->error += !strcmp(r->status, "ERROR") || !strcmp(r->status, "PRECONDITION_FAILED");
}

/**
 * Print a row of the summary.
 * @param w (const Row*)
 * @return (void)
 */
static void row_print(const Row* w) {
    printf("%-42.*s %6d %6d %5.1f%%  %7d/%-7d %5.1f%%  %5d %5d %5d %5d\n", STR_ARG(w->name),
           w->good, w->n, w->n ? 100.0 * w->good / w->n : 0, w->subpass, w->sub,
           w->sub ? 100.0 * w->subpass / w->sub : 0, w->error, w->timeout, w->crash, w->hang);
}

/**
 * Order rows by name, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int row_cmp(const void* a, const void* b) {
    return str_cmp(((const Row*)a)->name, ((const Row*)b)->name);
}

/**
 * Print the table of results by directory and kind.
 * @param v (const Res*)
 * @param n (size_t)
 * @return (void)
 */
static void summary(const Res* v, size_t n) {
    int parts   = opt.by;
    bool deeper = false;
    if (!parts) {
        parts             = 1;
        const char* first = NULL;
        for (size_t i = 0; i < n; i++)
            if (v[i].status) {
                if (!first)
                    first = v[i].url;
            }
        for (; first && parts < 8; parts++) {
            Str d     = group_dir(first, parts);
            bool same = true;
            for (size_t i = 0; i < n && same; i++)
                if (v[i].status)
                    same = str_eq(d, group_dir(v[i].url, parts));
            if (!same || str_eq(d, group_dir(first, parts + 1)))
                break;
        }
        deeper = parts == 1;
    }
    VEC(Row) rows = {0};
    Map at        = {0};
    Row all = {.name = S("total")}, kind[3] = {{.name = S("  testharness")},
                                               {.name = S("  reftest")},
                                               {.name = S("  crashtest")}};
    for (size_t i = 0; i < n; i++) {
        const Res* r = &v[i];
        if (!r->status)
            continue;
        Str d    = group_dir(r->url, parts + (deeper && !strncmp(r->url, "/css/", 5)));
        size_t k = (size_t)(uintptr_t)map_get(&at, d);
        if (!k) {
            vec_push(&rows, (Row){.name = d});
            k = rows.n;
            map_set(&at, d, (void*)(uintptr_t)k);
        }
        row_add(&rows.p[k - 1], r);
        row_add(&all, r);
        row_add(&kind[r->t->kind == WPT_TESTHARNESS ? 0 : r->t->kind == WPT_REFTEST ? 1 : 2], r);
    }
    if (rows.n)
        qsort(rows.p, rows.n, sizeof *rows.p, row_cmp);
    printf("\n%-42s %6s %6s %6s  %15s %6s  %5s %5s %5s %5s\n", "", "passed", "tests", "",
           "subtests", "", "error", "timeo", "crash", "hang");
    for (size_t i = 0; i < rows.n; i++)
        row_print(&rows.p[i]);
    row_print(&all);
    for (int i = 0; i < 3; i++)
        if (kind[i].n)
            row_print(&kind[i]);
    if (all.blank)
        printf("%d of the passing reftests show nothing but one colour, so they prove little\n",
               all.blank);
    if (all.teardown)
        printf("%d tests crashed or hung after their result, while the page was closed\n",
               all.teardown);
    vec_free(&rows);
    map_free(&at);
}

/**
 * Return the group key of a failure message, equal for those that differ only in values: numbers
 * become N, and quoted text in an "expected ... but got ..." becomes "...".
 * @param m (Str)
 * @param b (Buf*)
 * @return (Str)
 */
static Str msg_key(Str m, Buf* b) {
    b->n         = 0;
    bool asserts = str_starts(m, S("assert_"));
    m            = str_sub(m, 0, 400);
    for (size_t i = 0; i < m.n && b->n < 170; i++) {
        char c    = m.p[i];
        bool word = b->n && (ch_alpha(b->p[b->n - 1]) || b->p[b->n - 1] == '_');
        if (c == '\n')
            break;
        if (asserts && c == '"' && (str_find(str_sub(m, 0, i), S("expected")) >= 0)) {
            size_t e = i + 1;
            while (e < m.n && m.p[e] != '"')
                e += m.p[e] == '\\' ? 2 : 1;
            buf_puts(b, S("\"...\""));
            i = MIN(e, m.n - 1);
            continue;
        }
        if (ch_digit(c) && !word) {
            while (i + 1 < m.n && (ch_digit(m.p[i + 1]) ||
                                   (m.p[i + 1] == '.' && i + 2 < m.n && ch_digit(m.p[i + 2]))))
                i++;
            if (b->n && b->p[b->n - 1] == '-')
                b->n--;
            buf_putc(b, 'N');
            continue;
        }
        buf_putc(b, c);
    }
    return buf_str(b);
}

typedef struct Grp {
    Str msg, last_dir, sample;
    int subs, tests, order;
    const Res* last;
    Map dirs, own;
} Grp;

/**
 * Order failure messages, the more frequent first, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int grp_cmp(const void* a, const void* b) {
    const Grp *x = *(Grp* const*)a, *y = *(Grp* const*)b;
    return x->tests != y->tests ? (y->tests > x->tests) - (y->tests < x->tests)
                                : (y->subs > x->subs) - (y->subs < x->subs);
}

/**
 * Count a key.
 * @param m (Map*)
 * @param k (Str)
 * @return (void)
 */
static void bump(Map* m, Str k) { map_set(m, k, (void*)((uintptr_t)map_get(m, k) + 1)); }

/**
 * Return the most frequent key and its share in percent.
 * @param m (const Map*)
 * @param share (size_t*)
 * @return (Str)
 */
static Str best(const Map* m, size_t* share) {
    Str s      = {0};
    size_t top = 0, all = 0;
    for (size_t i = 0; i < m->cap; i++)
        if (m->ents[i].used) {
            size_t c = (size_t)(uintptr_t)m->ents[i].val;
            all += c;
            if (c > top) {
                top = c;
                s   = m->ents[i].key;
            }
        }
    *share = all ? top * 100 / all : 0;
    return s;
}

/**
 * Print the most frequent failure messages, with where they come from.
 * @param v (const Res*)
 * @param n (size_t)
 * @return (void)
 */
static void messages(const Res* v, size_t n) {
    Map m       = {0};
    VEC(Grp*) g = {0};
    Buf b       = {0};
    for (size_t i = 0; i < n; i++) {
        const Res* r = &v[i];
        if (!r->status || res_good(r) || !strcmp(r->status, "FAIL"))
            continue;
        for (size_t k = 0; k <= r->fails.n; k++) {
            Str s = k < r->fails.n ? r->fails.p[k].msg : r->msg;
            if (k == r->fails.n && !strcmp(r->status, "OK"))
                continue;
            if (k < r->fails.n && !s.n)
                s = str_c(r->fails.p[k].status);
            Str key = msg_key(s, &b);
            if (k == r->fails.n)
                key = arena_printf(&A, "[%s] " STR_FMT, r->status, STR_ARG(key));
            Grp* q = map_get(&m, key);
            if (!q) {
                q         = arena_new(&A, Grp);
                q->msg    = arena_str(&A, key);
                q->sample = str_c(r->url);
                map_set(&m, key, q);
                vec_push(&g, q);
            }
            q->subs++;
            if (q->last != r) {
                q->last = r;
                q->tests++;
                bump(&q->dirs,
                     group_dir(r->url, !strncmp(r->url, "/css/", 5) || !strncmp(r->url, "/html/", 6)
                                           ? 2
                                           : 1));
                bump(&q->own, str_c(owner_of(r->url)));
            }
        }
    }
    if (g.n)
        qsort(g.p, g.n, sizeof *g.p, grp_cmp);
    if (g.n && opt.top)
        printf(
            "\nmost frequent failure messages (tests, subtests, message; where; likely owner)\n");
    for (size_t i = 0; i < g.n; i++) {
        Grp* q = g.p[i];
        size_t a, c;
        if ((int)i < opt.top) {
            Str d = best(&q->dirs, &a), o = best(&q->own, &c);
            printf("%5d %6d  " STR_FMT "\n               " STR_FMT " %zu%%; " STR_FMT
                   " %zu%%; e.g. " STR_FMT "\n",
                   q->tests, q->subs, STR_ARG(q->msg), STR_ARG(d), a, STR_ARG(o), c,
                   STR_ARG(q->sample));
        }
        map_free(&q->dirs);
        map_free(&q->own);
    }
    vec_free(&g);
    map_free(&m);
    buf_free(&b);
}

/**
 * Return the function name of a symbol line.
 * @param s (const char*)
 * @return (Str)
 */
static Str frame_name(const char* s) {
    Str z       = str_c(s);
    ptrdiff_t k = str_find(z, S(" ("));
    return k < 0 ? z : str_sub(z, 0, (size_t)k);
}

/**
 * Return true for a function that says nothing about the cause of a crash.
 * @param f (Str)
 * @return (bool)
 */
static bool dull(Str f) {
    static const char* const d[] = {"__pthread_kill",
                                    "pthread_kill",
                                    "abort",
                                    "panic",
                                    "?",
                                    "__abort",
                                    "_platform_memmove",
                                    "_platform_memset",
                                    "_platform_memcmp",
                                    "xmalloc",
                                    "xrealloc",
                                    "xcalloc",
                                    "xreallocarray",
                                    "malloc",
                                    "free",
                                    "_sigtramp"};
    for (size_t i = 0; i < ARRAY_LEN(d); i++)
        if (str_eq(f, str_c(d[i])))
            return true;
    return str_starts(f, S("malloc_")) || str_starts(f, S("_malloc"));
}

/**
 * Return true for a hang or a test that ran out of memory: its stack tells where, not why.
 * @param r (const Res*)
 * @return (bool)
 */
static bool res_stuck(const Res* r) {
    return !strcmp(r->status, "HANG") || !strcmp(r->status, "OOM");
}

/**
 * Append what tells one place of a crash from others: the status and the first telling functions.
 * @param b (Buf*)
 * @param r (const Res*)
 * @param syms (Map*)
 * @return (void)
 */
static void crash_key(Buf* b, const Res* r, Map* syms) {
    int used = 0, depth = res_stuck(r) ? 1 : 2;
    buf_printf(b, "%s%s", r->status, r->teardown ? "t" : "");
    for (int k = 0; k < r->npc && used < depth; k++) {
        Str f = frame_name(sym_of(syms, r->pc[k]));
        if (dull(f))
            continue;
        buf_printf(b, "|" STR_FMT, STR_ARG(f));
        used++;
    }
    if (!r->npc)
        buf_puts(b, r->msg);
}

/**
 * Print crashes and hangs, one entry for each place.
 * @param v (const Res*)
 * @param n (size_t)
 * @param syms (Map*)
 * @return (void)
 */
static void crashes(const Res* v, size_t n, Map* syms) {
    Map m = {0};

    typedef struct Cr {
        const Res* r;
        int n;
        VEC(const char*) urls;
    } Cr;

    VEC(Cr*) g = {0};
    for (size_t i = 0; i < n; i++) {
        const Res* r = &v[i];
        if (!r->status || !(res_crashed(r) || r->teardown || res_stuck(r)))
            continue;
        Buf b = {0};
        crash_key(&b, r, syms);
        Cr* c = map_get(&m, buf_str(&b));
        if (!c) {
            c    = arena_new(&A, Cr);
            c->r = r;
            map_set(&m, buf_str(&b), c);
            vec_push(&g, c);
        }
        c->n++;
        vec_push(&c->urls, r->url);
        buf_free(&b);
    }
    if (g.n)
        printf("\ncrashes and hangs: %zu different places\n", g.n);
    for (size_t round = 0; round < g.n; round++) {
        size_t top = 0;
        for (size_t i = 0; i < g.n; i++)
            if (g.p[i]->n > g.p[top]->n)
                top = i;
        Cr* c        = g.p[top];
        const Res* r = c->r;
        printf("%5d x %s%s  " STR_FMT "\n", c->n, r->status, r->teardown ? " (teardown)" : "",
               STR_ARG(flat(r->msg, 400)));
        c->n      = 0;
        int shown = 0;
        for (int k = 0; k < r->npc && shown < 12; k++) {
            const char* s = sym_of(syms, r->pc[k]);
            if (k > 1 && !strcmp(s, sym_of(syms, r->pc[k - 1])))
                continue;
            printf("          %s\n", s);
            shown++;
        }
        for (size_t k = 0; k < c->urls.n && k < 6; k++)
            printf("        %s\n", c->urls.p[k]);
        if (c->urls.n > 6)
            printf("        and %zu more\n", c->urls.n - 6);
        vec_free(&c->urls);
    }
    map_free(&m);
    vec_free(&g);
}

/**
 * Tell whether a file got worse, and collect the subtests that fail now and are not among the
 * failures of the baseline: they passed then, or did not exist. Only the first is a loss.
 * @param r (const Res*)
 * @param o (const Res*)
 * @param lost (const Fail**)
 * @param cap (int)
 * @param nlost (int*)
 * @return (bool)
 */
static bool res_worse(const Res* r, const Res* o, const Fail** lost, int cap, int* nlost) {
    static const char* const bad[] = {"CRASH", "HANG", "OOM"};
    bool file                      = false;
    *nlost                         = 0;
    if (strcmp(r->status, o->status) && strcmp(r->status, "OK") && strcmp(r->status, "PASS")) {
        file = res_good(o) || !strcmp(o->status, "OK");
        for (size_t i = 0; i < ARRAY_LEN(bad); i++)
            file |= !strcmp(r->status, bad[i]);
    }
    if (o->pass && !r->total)
        file = true;
    Map was = {0};
    for (size_t k = 0; k < o->fails.n; k++)
        map_set(&was, o->fails.p[k].name, (void*)1);
    if (o->total && r->pass < o->pass)
        for (size_t k = 0; k < r->fails.n; k++)
            if (!map_has(&was, r->fails.p[k].name)) {
                if (*nlost < cap)
                    lost[*nlost] = &r->fails.p[k];
                ++*nlost;
            }
    map_free(&was);
    return file || *nlost;
}

/**
 * Print what got worse against a baseline. Returns the exit code, 1 when something did.
 * @param v (const Res*)
 * @param n (size_t)
 * @param old (const Map*)
 * @return (int)
 */
static int compare_baseline(const Res* v, size_t n, const Map* old) {
    int worse = 0, better = 0, fresh = 0, seen = 0, k;
    const Fail* lost[5];
    printf("\ncompared with %s\n", opt.baseline);
    for (size_t i = 0; i < n; i++) {
        const Res* r = &v[i];
        if (!r->status)
            continue;
        const Res* o = map_get(old, str_c(r->url));
        if (!o) {
            fresh++;
            continue;
        }
        seen++;
        if (res_worse(r, o, lost, 5, &k)) {
            if (worse++ >= 300)
                continue;
            printf("  WORSE %s: %s %d/%d -> %s %d/%d  " STR_FMT "\n", r->url, o->status, o->pass,
                   o->total, r->status, r->pass, r->total, STR_ARG(flat(r->msg, 160)));
            for (int q = 0; q < MIN(k, 5); q++)
                printf("          " STR_FMT ": " STR_FMT "\n", STR_ARG(flat(lost[q]->name, 120)),
                       STR_ARG(flat(lost[q]->msg, 160)));
        } else if ((res_good(r) && !res_good(o)) || r->pass > o->pass)
            better++;
    }
    printf("%d worse, %d better, %d unchanged, %d not in the baseline\n", worse, better,
           seen - worse - better, fresh);
    return worse ? 1 : 0;
}

/**
 * Print every test that failed, with the messages of its first 200 failing subtests.
 * @param v (const ResVec*)
 * @return (void)
 */
static void print_failures(const ResVec* v) {
    for (size_t i = 0; i < v->n; i++) {
        const Res* r = &v->p[i];
        if (!r->status || res_good(r))
            continue;
        printf("%s %s %d/%d  " STR_FMT "\n", r->status, r->url, r->pass, r->total,
               STR_ARG(flat(r->msg, 500)));
        for (size_t k = 0; k < r->fails.n && k < 200; k++)
            printf("    %s " STR_FMT ": " STR_FMT "\n", r->fails.p[k].status,
                   STR_ARG(flat(r->fails.p[k].name, 200)), STR_ARG(flat(r->fails.p[k].msg, 400)));
    }
}
#endif
