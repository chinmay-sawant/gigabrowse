#include "../test.h"
#include "css.h"
#include <dirent.h>
#include <sys/stat.h>

static bool verbose;
static const char* only;

typedef struct Args {
    VEC(Str) v[4];
    int n;
    bool present[4];
    const char* obj;
} Args;

typedef struct Score {
    int ok, bad, skipped;
} Score;

static Score valid, invalid, shorthand, computed;
static Arena A;

/**
 * Return the position after white space and comments of the script.
 * @param p (const char*)
 * @param e (const char*)
 * @return (const char*)
 */
static const char* ws(const char* p, const char* e) {
    for (;;) {
        while (p < e && ch_ws((u8)*p))
            p++;
        if (p + 1 < e && p[0] == '/' && p[1] == '/') {
            while (p < e && *p != '\n')
                p++;
            continue;
        }
        if (p + 1 < e && p[0] == '/' && p[1] == '*') {
            p += 2;
            while (p + 1 < e && !(p[0] == '*' && p[1] == '/'))
                p++;
            p += 2;
            continue;
        }
        return p;
    }
}

/**
 * Read a string literal or a sum of them; NULL for a template with ${} or anything else.
 * @param p (const char*)
 * @param e (const char*)
 * @param out (Str*)
 * @return (const char*)
 */
static const char* js_string(const char* p, const char* e, Str* out) {
    Buf b     = {0};
    bool more = true;
    while (more) {
        char q = p < e ? *p : 0;
        if (q != '\'' && q != '"' && q != '`') {
            buf_free(&b);
            return NULL;
        }
        for (p++; p < e && *p != q; p++) {
            if (q == '`' && *p == '$' && p + 1 < e && p[1] == '{') {
                buf_free(&b);
                return NULL;
            }
            if (*p != '\\') {
                buf_putc(&b, *p);
                continue;
            }
            p++;
            if (*p == 'n')
                buf_putc(&b, '\n');
            else if (*p == 't')
                buf_putc(&b, '\t');
            else if (*p == 'f')
                buf_putc(&b, '\f');
            else if (*p == 'u' || *p == 'x') {
                int n = *p == 'u' ? 4 : 2;
                u32 c = 0;
                if (p[1] == '{') {
                    buf_free(&b);
                    return NULL;
                }
                while (n--)
                    c = c * 16 + (u32)MAX(ch_hex(*++p), 0);
                buf_put_cp(&b, c);
            } else if (*p != '\n')
                buf_putc(&b, *p);
        }
        p    = ws(p + 1, e);
        more = p < e && *p == '+';
        if (more)
            p = ws(p + 1, e);
    }
    *out = arena_str(&A, buf_str(&b));
    buf_free(&b);
    return p;
}

/**
 * Read up to three string or list arguments; false for other expressions.
 * @param p (const char*)
 * @param e (const char*)
 * @param a (Args*)
 * @return (bool)
 */
static bool parse_args(const char* p, const char* e, Args* a) {
    for (int i = 0; i < 4; i++) {
        vec_free(&a->v[i]);
        a->present[i] = false;
    }
    a->n   = 0;
    a->obj = NULL;
    for (;;) {
        p = ws(p, e);
        if (p >= e)
            return false;
        if (*p == ')')
            return true;
        if (a->n >= 3)
            return true;
        if (*p == '{') {
            a->obj = p;
            return true;
        }
        Str s;
        if (*p == '[') {
            p = ws(p + 1, e);
            while (p < e && *p != ']') {
                if (!(p = js_string(p, e, &s)))
                    return false;
                vec_push(&a->v[a->n], s);
                p = ws(p, e);
                if (p < e && *p == ',')
                    p = ws(p + 1, e);
            }
            p = ws(p + 1, e);
        } else {
            if (!(p = js_string(p, e, &s)))
                return false;
            vec_push(&a->v[a->n], s);
        }
        a->present[a->n++] = true;
        p                  = ws(p, e);
        if (p < e && *p == ',') {
            p++;
            continue;
        }
        return p < e && *p == ')';
    }
}

/**
 * Convert a CSSOM property name to its CSS name: backgroundColor to background-color.
 * @param js (Str)
 * @return (Str)
 */
static Str css_name(Str js) {
    Buf b = {0};
    if (str_starts(js, S("webkit")) || str_starts(js, S("Webkit")))
        buf_putc(&b, '-');
    for (size_t i = 0; i < js.n; i++) {
        if (js.p[i] >= 'A' && js.p[i] <= 'Z' && !str_starts(js, S("--"))) {
            if (i)
                buf_putc(&b, '-');
            buf_putc(&b, (char)(js.p[i] + 32));
        } else
            buf_putc(&b, js.p[i]);
    }
    Str r = arena_str(&A, buf_str(&b));
    buf_free(&b);
    return r;
}

/**
 * Print one failure when V is set.
 * @param file (const char*)
 * @param kind (const char*)
 * @param prop (Str)
 * @param value (Str)
 * @param got (Str)
 * @param want (Str)
 * @return (void)
 */
static void fail(const char* file, const char* kind, Str prop, Str value, Str got, Str want) {
    if (verbose)
        printf("%s: %s " STR_FMT ": {" STR_FMT "} got {" STR_FMT "} want {" STR_FMT "}\n", file,
               kind, STR_ARG(prop), STR_ARG(value), STR_ARG(got), STR_ARG(want));
}

/**
 * Return the serialized value of prop in the test arena.
 * @param d (Decls*)
 * @param prop (Str)
 * @return (Str)
 */
static Str get(Decls* d, Str prop) {
    Buf b = {0};
    decls_get(d, prop, &b);
    Str r = arena_str(&A, buf_str(&b));
    buf_free(&b);
    return r;
}

typedef struct Page {
    Document* d;
    StyleEngine* se;
    FontSet* fs;
    VEC(Sheet*) sheets;
    Element* target;
} Page;

/**
 * The size queries of these pages only meet fixed sizes.
 * @param ud (void*)
 * @param e (Element*)
 * @param w (f32*)
 * @param h (f32*)
 * @return (bool)
 */
static bool container_px(void* ud, Element* e, f32* w, f32* h) {
    const ComputedStyle* cs = style_of(((Page*)ud)->se, e);
    if (!cs)
        return false;
    *w = cs->width.kind == LEN_PX ? cs->width.v : 0;
    *h = cs->height.kind == LEN_PX ? cs->height.v : 0;
    return true;
}

/**
 * Load and style a test page at 800x600 without layout.
 * @param g (Page*)
 * @param html (Str)
 * @return (void)
 */
static void page_open(Page* g, Str html) {
    g->d = doc_new(true);
    html_parse(g->d, html, true);
    g->fs = fontset_new();
    g->se = style_engine_new(g->d, g->fs, &(StyleHooks){.ud = g, .container_size = container_px});
    style_set_env(g->se, &(MediaEnv){.width        = 800,
                                     .height       = 600,
                                     .dpr          = 1,
                                     .hover        = true,
                                     .fine_pointer = true,
                                     .page_zoom    = 1});
    for (Node* n = &g->d->n; n; n = node_next(n, &g->d->n))
        if (el_is(n, T_style)) {
            Buf b = {0};
            node_text_content(n, &b);
            vec_push(&g->sheets,
                     sheet_parse_q(buf_str(&b), S("http://web-platform.test/css/x/parsing/t.html"),
                                   ORIGIN_AUTHOR, g->d->quirks == QUIRKS_YES));
            buf_free(&b);
        }
    style_set_sheets(g->se, &g->d->n, g->sheets.p, (int)g->sheets.n);
    g->target = doc_by_id(g->d, ATOM("target"));
}

/**
 * Free what page_open() made; a page never opened is fine.
 * @param g (Page*)
 * @return (void)
 */
static void page_close(Page* g) {
    if (!g->d)
        return;
    style_engine_free(g->se);
    for (size_t i = 0; i < g->sheets.n; i++)
        sheet_unref(g->sheets.p[i]);
    vec_free(&g->sheets);
    fontset_free(g->fs);
    doc_free(g->d);
}

/**
 * Set prop on the page's target element and return its computed value.
 * @param g (Page*)
 * @param prop (Str)
 * @param value (Str)
 * @return (Str)
 */
static Str computed_of(Page* g, Str prop, Str value) {
    Decls* d = style_inline(g->se, g->target);
    decls_remove(d, prop);
    decls_set(d, prop, value, false);
    style_inline_changed(g->se, g->target);
    style_update(g->se);
    Buf b                   = {0};
    const ComputedStyle* cs = style_of(g->se, g->target);
    bool box = (str_eq(prop, S("transform-origin")) || str_eq(prop, S("perspective-origin")) ||
                str_eq(prop, S("transform"))) &&
               cs && cs->width.kind == LEN_PX && cs->height.kind == LEN_PX;
    UsedValues u = {
        .has_box = box, .width = box ? cs->width.v : 0, .height = box ? cs->height.v : 0};
    style_serialize(g->se, cs, prop, &u, &b);
    Str r = arena_str(&A, buf_str(&b));
    buf_free(&b);
    return r;
}

/**
 * Count one result, and report whether it passed.
 * @param sc (Score*)
 * @param ok (bool)
 * @return (void)
 */
static void score(Score* sc, bool ok) {
    if (ok)
        sc->ok++;
    else
        sc->bad++;
}

/**
 * Tell whether got is one of the accepted strings.
 * @param a (const Args*) the third argument holds them
 * @param got (Str)
 * @return (bool)
 */
static bool accepted(const Args* a, Str got) {
    bool ok = false;
    for (size_t i = 0; i < a->v[2].n; i++)
        ok |= str_eq(a->v[2].p[i], got);
    return ok;
}

/**
 * Check a test_computed_value() call: the computed value, and that it computes to itself.
 * @param page (Page*) with a target element
 * @param name (const char*) of the test file
 * @param a (const Args*)
 * @return (void)
 */
static void check_computed(Page* page, const char* name, const Args* a) {
    Str prop = css_name(a->v[0].p[0]), value = a->v[1].p[0];
    Str got = css_supports(prop, value) ? computed_of(page, prop, value) : S("<unsupported>");
    bool ok = accepted(a, got);
    if (!ok)
        fail(name, "computed", prop, value, got, a->v[2].n ? a->v[2].p[0] : S(""));
    else if (!str_eq(got, value)) {
        Str again = computed_of(page, prop, got);
        ok        = str_eq(again, got);
        if (!ok)
            fail(name, "reroundtrip", prop, got, again, got);
    }
    score(&computed, ok);
}

/**
 * Check a test_valid_value() call: how value serializes, and that the result does not change again.
 * @param d (Decls*) with value set
 * @param name (const char*) of the test file
 * @param a (const Args*)
 * @return (void)
 */
static void check_valid(Decls* d, const char* name, const Args* a) {
    Str prop = css_name(a->v[0].p[0]), value = a->v[1].p[0], got = get(d, prop);
    bool ok = accepted(a, got) && got.n;
    if (ok) {
        decls_set(d, prop, got, false);
        Str again = get(d, prop);
        ok        = str_eq(again, got);
        if (!ok)
            fail(name, "roundtrip", prop, got, again, got);
    } else
        fail(name, got.n ? "valid" : "rejected", prop, value, got, a->v[2].p[0]);
    score(&valid, ok);
}

/**
 * Check a test_shorthand_value() call: each longhand listed in its object literal.
 * @param d (Decls*) with the shorthand set
 * @param name (const char*) of the test file
 * @param a (const Args*)
 * @param e (const char*) end of the file
 * @return (void)
 */
static void check_longhands(Decls* d, const char* name, const Args* a, const char* e) {
    Score* sc = &shorthand;
    Str value = a->v[1].p[0];
    for (const char* q = ws(a->obj + 1, e); q && q < e && *q != '}';) {
        Str lh, want;
        if (ch_alpha(*q)) {
            const char* s = q;
            while (q < e && (ch_alpha(*q) || *q == '-'))
                q++;
            lh = str_n(s, (size_t)(q - s));
            q  = ws(q, e);
        } else if (!(q = js_string(q, e, &lh)))
            break;
        if (*q != ':' || !(q = js_string(ws(q + 1, e), e, &want)))
            break;
        Str g = get(d, css_name(lh));
        if (str_eq(g, want))
            sc->ok++;
        else {
            sc->bad++;
            fail(name, "longhand", lh, value, g, want);
        }
        q = ws(q, e);
        if (q < e && *q == ',')
            q = ws(q + 1, e);
    }
}

/**
 * Run one call of a test function whose arguments could be read.
 * @param page (Page*) the test page, opened when a computed value is asked for
 * @param f (Str) the file
 * @param name (const char*) its path below css/
 * @param kind (int) 0 valid, 1 invalid, 2 shorthand, 3 computed
 * @param a (Args*) at least two; without a third the value itself is expected
 * @return (bool) false when the call has to be skipped
 */
static bool run_call(Page* page, Str f, const char* name, int kind, Args* a) {
    Str prop = css_name(a->v[0].p[0]), value = a->v[1].p[0];
    if (kind == 2 ? !a->obj : kind == 3 && a->obj && a->n < 3)
        return false;
    if (a->n < 3 && (kind == 0 || kind == 3)) {
        a->v[2].n = 0;
        vec_push(&a->v[2], value);
    }
    if (kind == 3) {
        if (!page->d)
            page_open(page, f);
        if (page->target)
            check_computed(page, name, a);
        return page->target != NULL;
    }
    Decls* d = decls_parse(S(""), S("http://web-platform.test/css/x/parsing/t.html"));
    decls_set(d, prop, value, false);
    if (kind == 0)
        check_valid(d, name, a);
    else if (kind == 2)
        check_longhands(d, name, a, f.p + f.n);
    else {
        Str got = get(d, prop);
        if (got.n)
            fail(name, "accepted", prop, value, got, S(""));
        score(&invalid, !got.n);
    }
    decls_free(d);
    return true;
}

/**
 * Run the literal parsing and computed value calls of one test page.
 * @param path (const char*)
 * @return (void)
 */
static void run_file(const char* path) {
    static const struct {
        const char* fn;
        Score* sc;
    } fns[] = {{"test_valid_value(", &valid},
               {"test_invalid_value(", &invalid},
               {"test_shorthand_value(", &shorthand},
               {"test_computed_value(", &computed}};

    Page page = {0};
    Buf f     = {0};
    if (!file_read(path, &f))
        return;
    const char *e = f.p + f.n, *name = strstr(path, "/css/") + 5;
    Args a = {0};
    for (const char* p = f.p; p < e; p++) {
        if (*p != 't' || (p > f.p && (ch_alpha(p[-1]) || p[-1] == '_')))
            continue;
        if (p - f.p > 9 && !memcmp(p - 9, "function ", 9))
            continue;
        for (size_t k = 0; k < ARRAY_LEN(fns); k++) {
            size_t n = strlen(fns[k].fn);
            if ((size_t)(e - p) < n || memcmp(p, fns[k].fn, n))
                continue;
            if (!parse_args(p + n, e, &a) || a.n < 2 || a.v[0].n != 1 || a.v[1].n != 1 ||
                !run_call(&page, buf_str(&f), name, (int)k, &a))
                fns[k].sc->skipped++;
            break;
        }
    }
    page_close(&page);
    for (int i = 0; i < 4; i++)
        vec_free(&a.v[i]);
    buf_free(&f);
    arena_free(&A);
}

/**
 * Order C strings for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_name(const void* a, const void* b) {
    return strcmp(*(char* const*)a, *(char* const*)b);
}

/**
 * Run the pages in "parsing" directories below a directory in name order.
 * @param dir (const char*)
 * @return (void)
 */
static void walk(const char* dir) {
    DIR* d = opendir(dir);
    if (!d)
        return;
    VEC(char*) v = {0};
    for (struct dirent* x; (x = readdir(d));)
        if (x->d_name[0] != '.')
            vec_push(&v, str_dupz(str_c(x->d_name)));
    closedir(d);
    if (v.n)
        qsort(v.p, v.n, sizeof *v.p, by_name);
    for (size_t i = 0; i < v.n; i++) {
        char path[2048];
        struct stat st;
        snprintf(path, sizeof path, "%s/%s", dir, v.p[i]);
        if (!stat(path, &st)) {
            if (S_ISDIR(st.st_mode))
                walk(path);
            else if (strstr(path, "/parsing/") && strstr(v.p[i], ".html") &&
                     (!only || strstr(path, only)))
                run_file(path);
        }
        free(v.p[i]);
    }
    vec_free(&v);
}

/**
 * The floor is what passed when it was last raised: a lower count is a regression. It only applies
 * to a full run.
 * @param n (const char*)
 * @param s (Score)
 * @param floor (int)
 * @return (void)
 */
static void report(const char* n, Score s, int floor) {
    printf("%-10s %d/%d pass, %d skipped (floor %d)\n", n, s.ok, s.ok + s.bad, s.skipped, floor);
    if (!only && s.ok + s.bad + s.skipped)
        CHECK(s.ok >= floor);
}

/**
 * Run WPT's CSS parsing pages and hold the pass counts above their floors.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    verbose = getenv("V") != NULL;
    only    = argc > 1 ? argv[1] : NULL;
    walk("third_party/wpt/css");
    report("valid", valid, 3574);
    report("invalid", invalid, 3712);
    report("shorthand", shorthand, 732);
    report("computed", computed, 3168);
    TEST_DONE();
}
