#include "../test.h"
#include "css.h"
#include "num.h"
#include <dirent.h>
#include <math.h>
#include <sys/stat.h>

static bool verbose;
static const char* only;
static Arena A;
static int skipped, nfail;

typedef struct Score {
    int ok, bad;
} Score;

static Score by[4];

typedef struct Js {
    const char *p, *e;
    bool bad;
} Js;

/**
 * Skip white space and comments of the script.
 * @param j (Js*)
 * @return (void)
 */
static void ws(Js* j) {
    for (;;) {
        while (j->p < j->e && ch_ws((u8)*j->p))
            j->p++;
        if (j->p + 1 < j->e && j->p[0] == '/' && j->p[1] == '/') {
            while (j->p < j->e && *j->p != '\n')
                j->p++;
            continue;
        }
        if (j->p + 1 < j->e && j->p[0] == '/' && j->p[1] == '*') {
            j->p += 2;
            while (j->p + 1 < j->e && !(j->p[0] == '*' && j->p[1] == '/'))
                j->p++;
            j->p += 2;
            continue;
        }
        return;
    }
}

/**
 * Consume c after white space; false when something else follows.
 * @param j (Js*)
 * @param c (char)
 * @return (bool)
 */
static bool take(Js* j, char c) {
    ws(j);
    if (j->p < j->e && *j->p == c) {
        j->p++;
        return true;
    }
    return false;
}

/**
 * Read an identifier after white space; empty when there is none.
 * @param j (Js*)
 * @return (Str)
 */
static Str word(Js* j) {
    ws(j);
    const char* s = j->p;
    while (j->p < j->e && (ch_alpha((u8)*j->p) || ch_digit((u8)*j->p) || *j->p == '_'))
        j->p++;
    return str_n(s, (size_t)(j->p - s));
}

/**
 * Read a string literal or a sum of them; sets j->bad for anything else.
 * @param j (Js*)
 * @return (Str)
 */
static Str string(Js* j) {
    Buf b = {0};
    do {
        ws(j);
        char q = j->p < j->e ? *j->p : 0;
        if (q != '\'' && q != '"' && q != '`') {
            j->bad = true;
            break;
        }
        for (j->p++; j->p < j->e && *j->p != q; j->p++) {
            if (q == '`' && *j->p == '$')
                j->bad = true;
            if (*j->p == '\\') {
                j->p++;
                if (*j->p == '\n')
                    continue;
            }
            buf_putc(&b, *j->p);
        }
        j->p++;
    } while (take(j, '+'));
    Str r = arena_str(&A, buf_str(&b));
    buf_free(&b);
    return r;
}

typedef struct Opts {
    Str prop, from, to, under;
    bool nfrom, nto, has_from, has_to, has_under, comp;
    u8 cfrom, cto;
} Opts;

/**
 * Read a keyframe value: a string, or neutralKeyframe; false for other expressions.
 * @param j (Js*)
 * @param s (Str*)
 * @param neutral (bool*)
 * @return (bool)
 */
static bool value(Js* j, Str* s, bool* neutral) {
    ws(j);
    *neutral = false;
    if (j->p < j->e && ch_alpha((u8)*j->p)) {
        *neutral = str_eq(word(j), S("neutralKeyframe"));
        j->bad |= !*neutral;
        return !j->bad;
    }
    *s = string(j);
    return !j->bad;
}

/**
 * Read the first argument of a test call; false when it uses what is not supported.
 * @param j (Js*)
 * @param o (Opts*)
 * @return (bool)
 */
static bool options(Js* j, Opts* o) {
    *o = (Opts){0};
    if (!take(j, '{'))
        return false;
    while (!take(j, '}')) {
        ws(j);
        Str k = *j->p == '\'' || *j->p == '"' ? string(j) : word(j);
        bool n;
        if (!take(j, ':'))
            return false;
        if (str_eq(k, S("property"))) {
            if (!value(j, &o->prop, &n) || n)
                return false;
        } else if (str_eq(k, S("underlying"))) {
            if (!value(j, &o->under, &n) || n)
                return false;
            o->has_under = true;
        } else if (str_ends(k, S("rom")) || str_ends(k, S("o"))) {
            bool f = str_ends(k, S("rom"));
            u8 c   = str_starts(k, S("add")) ? 1 : str_starts(k, S("acc")) ? 2 : 0;
            if (!value(j, f ? &o->from : &o->to, f ? &o->nfrom : &o->nto))
                return false;
            if (f) {
                o->has_from = true;
                o->cfrom    = c;
            } else {
                o->has_to = true;
                o->cto    = c;
            }
        } else
            return false;
        take(j, ',');
    }
    return o->prop.n && o->has_from && o->has_to;
}

typedef struct Page {
    Document* d;
    StyleEngine* se;
    FontSet* fs;
    VEC(Sheet*) sheets;
    Element *target, *expected;
} Page;

/**
 * Append a div with a class to parent and return it.
 * @param d (Document*)
 * @param parent (Element*)
 * @param cls (const char*)
 * @return (Element*)
 */
static Element* add(Document* d, Element* parent, const char* cls) {
    Element* e = el_new(d, NS_HTML, ATOM("div"));
    el_set(e, ATOM("class"), str_c(cls));
    node_append(&parent->n, &e->n);
    return e;
}

/**
 * Add a container with a copy of the page's target template; return its target element.
 * @param g (Page*)
 * @param test (Element*)
 * @param cls (const char*)
 * @return (Element*)
 */
static Element* make_target(Page* g, Element* test, const char* cls) {
    Element* box = add(g->d, test, "container");
    Element* t   = doc_by_id(g->d, ATOM("target-template"));
    if (t && t->content)
        for (Node* k = t->content->first; k; k = k->next)
            node_append(&box->n, node_clone(k, g->d, true));
    Element* target = box;
    for (Node* n = box->n.first; n; n = node_next(n, &box->n))
        if (n->type == NODE_ELEMENT && el_has_class((Element*)n, ATOM("target"))) {
            target = (Element*)n;
            break;
        }
    char c[64];
    snprintf(c, sizeof c, "%s target %s", target == box ? "container" : "", cls);
    el_set(target, ATOM("class"), str_c(c));
    Element* p = (Element*)target->n.parent;
    Buf b      = {0};
    buf_puts(&b, el_get(p, ATOM("class")));
    buf_puts(&b, S(" parent"));
    el_set(p, ATOM("class"), buf_str(&b));
    buf_free(&b);
    return target;
}

/**
 * Load and style a test page, with one target to animate and one for expected values.
 * @param g (Page*)
 * @param html (Str)
 * @return (void)
 */
static void page_open(Page* g, Str html) {
    *g   = (Page){0};
    g->d = doc_new(true);
    html_parse(g->d, html, true);
    free((char*)(uintptr_t)g->d->base_url.p);
    g->d->base_url = str_c(str_dupz(S("http://web-platform.test/css/x/animation/t.html")));
    g->fs          = fontset_new();
    g->se          = style_engine_new(g->d, g->fs, NULL);
    style_set_env(g->se, &(MediaEnv){.width = 800, .height = 600, .dpr = 1, .page_zoom = 1});
    for (Node* n = &g->d->n; n; n = node_next(n, &g->d->n))
        if (el_is(n, T_style)) {
            Buf b = {0};
            node_text_content(n, &b);
            vec_push(&g->sheets,
                     sheet_parse(buf_str(&b), S("http://web-platform.test/css/x/animation/t.html"),
                                 ORIGIN_AUTHOR));
            buf_free(&b);
        }
    Element* body = NULL;
    for (Node* n = &g->d->n; n; n = node_next(n, &g->d->n))
        if (el_is(n, T_body))
            body = (Element*)n;
    Element* box = add(g->d, body, "");
    g->target    = make_target(g, box, "actual");
    g->expected  = make_target(g, box, "expected");
    style_set_sheets(g->se, &g->d->n, g->sheets.p, (int)g->sheets.n);
    style_update(g->se);
}

/**
 * Free everything a test page holds.
 * @param g (Page*)
 * @return (void)
 */
static void page_close(Page* g) {
    style_engine_free(g->se);
    for (size_t i = 0; i < g->sheets.n; i++)
        sheet_unref(g->sheets.p[i]);
    vec_free(&g->sheets);
    fontset_free(g->fs);
    doc_free(g->d);
}

/**
 * Set one inline property of e; styles are not updated yet.
 * @param g (Page*)
 * @param e (Element*)
 * @param prop (Str)
 * @param v (Str)
 * @return (void)
 */
static void set(Page* g, Element* e, Str prop, Str v) {
    decls_set(style_inline(g->se, e), prop, v, false);
    style_inline_changed(g->se, e);
}

/**
 * Drop the inline style of e and update styles.
 * @param g (Page*)
 * @param e (Element*)
 * @return (void)
 */
static void clear(Page* g, Element* e) {
    decls_set_text(style_inline(g->se, e), S(""));
    style_inline_changed(g->se, e);
    style_update(g->se);
}

/**
 * Return the computed value of prop in the test arena; transforms resolve against a fixed box.
 * @param g (Page*)
 * @param e (Element*)
 * @param prop (Str)
 * @return (Str)
 */
static Str read_prop(Page* g, Element* e, Str prop) {
    style_update(g->se);
    const ComputedStyle* cs = style_of(g->se, e);
    Buf b                   = {0};
    bool box                = cs->width.kind == LEN_PX && cs->height.kind == LEN_PX &&
               (str_starts(prop, S("transform")) || str_eq(prop, S("perspective-origin")));
    UsedValues u = {
        .has_box = box, .width = box ? cs->width.v : 0, .height = box ? cs->height.v : 0};
    style_serialize(g->se, cs, prop, &u, &b);
    Str r = arena_str(&A, buf_str(&b));
    buf_free(&b);
    return r;
}

/**
 * Equal up to rounding: the original compares two decimals.
 * @param a (Str)
 * @param b (Str)
 * @return (bool)
 */
static bool alike(Str a, Str b) {
    Js x = {a.p, a.p + a.n, false}, y = {b.p, b.p + b.n, false};
    for (;;) {
        ws(&x);
        ws(&y);
        if (x.p == x.e || y.p == y.e)
            return x.p == x.e && y.p == y.e;
        size_t n = 0, m = 0;
        f64 u = 0, v = 0;
        if (ch_digit((u8)*x.p) || strchr("-.", *x.p))
            u = num_parse(x.p, (size_t)(x.e - x.p), false, &n);
        if (ch_digit((u8)*y.p) || strchr("-.", *y.p))
            v = num_parse(y.p, (size_t)(y.e - y.p), false, &m);
        if (n && m) {
            if (fabs(u - v) > 0.0101 + 1e-5 * fabs(v))
                return false;
            x.p += n;
            y.p += m;
        } else if (*x.p++ != *y.p++)
            return false;
    }
}

/**
 * Return a timing function whose output at half time is y.
 * @param y (f64)
 * @return (Str)
 */
static Str easing(f64 y) {
    if (y == 0)
        return S("steps(1, end)");
    if (y == 1)
        return S("steps(1, start)");
    if (y == 0.5)
        return S("linear");
    f64 b = (8 * y - 1) / 6;
    return arena_printf(&A, "cubic-bezier(0, %.9g, 1, %.9g)", b, b);
}

/**
 * Count one comparison for method how, printing a failure when V is set.
 * @param file (const char*)
 * @param how (int)
 * @param o (const Opts*)
 * @param at (f64)
 * @param got (Str)
 * @param want (Str)
 * @return (void)
 */
static void check(const char* file, int how, const Opts* o, f64 at, Str got, Str want) {
    static const char* const n[] = {"keyframes", "transition", "script", "composition"};
    if (alike(got, want)) {
        by[how].ok++;
        return;
    }
    by[how].bad++;
    nfail++;
    if (verbose)
        printf("%s: %s " STR_FMT ": {" STR_FMT "} to {" STR_FMT "}%s" STR_FMT " at %g got {" STR_FMT
               "} want {" STR_FMT "}\n",
               file, n[how], STR_ARG(o->prop), STR_ARG(o->from), STR_ARG(o->to),
               o->has_under ? " over " : "", STR_ARG(o->under), at, STR_ARG(got), STR_ARG(want));
}

/**
 * Animate the target by an added @keyframes rule, held at progress at.
 * @param g (Page*)
 * @param o (const Opts*)
 * @param at (f64)
 * @return (void)
 */
static void run_keyframes(Page* g, const Opts* o, f64 at) {
    static const char* const comp[] = {"replace", "add", "accumulate"};
    Str css                         = arena_printf(
        &A, "@keyframes k { %s%.*s%s%.*s%s%s%s %s%.*s%s%.*s%s%s%s }", o->nfrom ? "/*" : "from {",
        (int)o->prop.n, o->prop.p, ":", (int)o->from.n, o->nfrom ? "" : o->from.p,
        ";animation-composition:", comp[o->cfrom], o->nfrom ? "*/" : "}", o->nto ? "/*" : "to {",
        (int)o->prop.n, o->prop.p, ":", (int)o->to.n, o->nto ? "" : o->to.p,
        ";animation-composition:", comp[o->cto], o->nto ? "*/" : "}");
    vec_push(&g->sheets,
             sheet_parse(css, S("http://web-platform.test/css/x/animation/t.html"), ORIGIN_AUTHOR));
    style_set_sheets(g->se, &g->d->n, g->sheets.p, (int)g->sheets.n);
    set(g, g->target, S("animation"), arena_printf(&A, "k 100s -50s %s", easing(at).p));
}

/**
 * Animate the target by a paused script animation at progress at; NULL when refused.
 * @param g (Page*)
 * @param o (const Opts*)
 * @param at (f64)
 * @return (StyleAnim*)
 */
static StyleAnim* run_script(Page* g, const Opts* o, f64 at) {
    AnimKeyframe k[2];
    int n = 0;
    if (!o->nfrom)
        k[n++] = (AnimKeyframe){
            .offset = 0, .composite = o->cfrom, .props = &o->prop, .values = &o->from, .n = 1};
    if (!o->nto)
        k[n++] = (AnimKeyframe){
            .offset = 1, .composite = o->cto, .props = &o->prop, .values = &o->to, .n = 1};
    AnimTiming t    = {.iters = 1, .dur = 100, .fill = 1, .easing = easing(at)};
    const char* exc = NULL;
    StyleAnim* a    = style_anim_new(g->se, g->target, -1, k, n, &t, 0, &exc);
    CHECK(a && !exc);
    if (!a)
        return NULL;
    style_anim_play(a, NULL);
    style_anim_pause(a, NULL);
    style_anim_set_current(a, 50, NULL);
    return a;
}

/**
 * Check one expected value through keyframes, a script animation and a transition.
 * @param g (Page*)
 * @param file (const char*)
 * @param o (const Opts*)
 * @param at (f64)
 * @param want (Str)
 * @param wneutral (bool)
 * @param flip (bool)
 * @return (void)
 */
static void one(Page* g, const char* file, const Opts* o, f64 at, Str want, bool wneutral,
                bool flip) {
    if (!wneutral)
        set(g, g->expected, o->prop, want);
    Str ex  = read_prop(g, g->expected, o->prop);
    bool ok = (o->nfrom || css_supports(o->prop, o->from)) &&
              (o->nto || css_supports(o->prop, o->to)) &&
              (!o->has_under || css_supports(o->prop, o->under));
    if (o->has_under)
        set(g, g->target, o->prop, o->under);
    int c = o->comp ? 3 : -1;
    if (!ok) {
        check(file, c < 0 ? 2 : c, o, at, S("<unsupported>"), want);
        goto out;
    }
    run_keyframes(g, o, at);
    check(file, c < 0 ? 0 : c, o, at, read_prop(g, g->target, o->prop), ex);
    sheet_unref(vec_pop(&g->sheets));
    style_set_sheets(g->se, &g->d->n, g->sheets.p, (int)g->sheets.n);
    if (!o->comp) {
        StyleAnim* a = run_script(g, o, at);
        if (a) {
            check(file, 2, o, at, read_prop(g, g->target, o->prop), ex);
            style_anim_cancel(a);
            style_anim_unref(a);
        }
        clear(g, g->target);
        if (!o->nfrom)
            set(g, g->target, o->prop, o->from);
        style_update(g->se);
        set(g, g->target, S("transition"),
            arena_printf(&A, "%s 100s %s -50s%s", arena_str(&A, o->prop).p, easing(at).p,
                         " allow-discrete"));
        if (o->nto) {
            decls_remove(style_inline(g->se, g->target), o->prop);
            style_inline_changed(g->se, g->target);
        } else
            set(g, g->target, o->prop, o->to);
        check(file, 1, o, at, read_prop(g, g->target, o->prop), ex);
    }
    UNUSED(flip);
out:
    clear(g, g->target);
    clear(g, g->expected);
    for (AnimEvent ev; style_next_anim_event(g->se, &ev);) {
    }
}

/**
 * Check a list of { at, expect } objects; what cannot be read ends it and counts as skipped.
 * @param g (Page*)
 * @param name (const char*) of the test file
 * @param j (Js*) at the list
 * @param o (Opts*)
 * @return (void)
 */
static void expectations(Page* g, const char* name, Js* j, Opts* o) {
    if (!take(j, '[')) {
        skipped++;
        return;
    }
    while (!take(j, ']')) {
        f64 at       = NAN;
        Str want     = {0};
        bool neutral = false, good = take(j, '{');
        while (good && !take(j, '}')) {
            Str k = word(j);
            good  = take(j, ':');
            ws(j);
            size_t u = 0;
            if (str_eq(k, S("at"))) {
                at = num_parse(j->p, (size_t)(j->e - j->p), false, &u);
                j->p += u;
                good = u > 0;
            } else
                good = good && str_eq(k, S("expect")) && value(j, &want, &neutral);
            take(j, ',');
        }
        if (!good || isnan(at)) {
            skipped++;
            return;
        }
        one(g, name, o, at, want, neutral, false);
        take(j, ',');
    }
}

/**
 * Run the interpolation and composition calls of one test page.
 * @param path (const char*)
 * @return (void)
 */
static void run_file(const char* path) {
    Buf f = {0};
    if (!file_read(path, &f))
        return;
    const char* name = strstr(path, "/css/") + 5;
    Page g           = {0};

    static const struct {
        const char* fn;
        int kind;
    } fns[] = {{"test_interpolation(", 0}, {"test_no_interpolation(", 1}, {"test_composition(", 2}};

    for (const char *p = f.p, *e = f.p + f.n; p < e; p++)
        for (size_t i = 0; i < ARRAY_LEN(fns); i++) {
            size_t n = strlen(fns[i].fn);
            if ((size_t)(e - p) < n || memcmp(p, fns[i].fn, n) ||
                (p > f.p && (ch_alpha((u8)p[-1]) || p[-1] == '_' || p[-1] == ' ')))
                continue;
            Js j = {p + n, e, false};
            Opts o;
            if (!options(&j, &o)) {
                skipped++;
                break;
            }
            if (!g.d)
                page_open(&g, buf_str(&f));
            if (fns[i].kind == 1) {
                static const f64 at[] = {-0.3, 0, 0.3, 0.5, 0.6, 1, 1.5};
                for (size_t k = 0; k < ARRAY_LEN(at); k++)
                    one(&g, name, &o, at[k], at[k] < 0.5 ? o.from : o.to,
                        at[k] < 0.5 ? o.nfrom : o.nto, true);
                break;
            }
            o.comp = fns[i].kind == 2;
            take(&j, ',');
            expectations(&g, name, &j, &o);
            break;
        }
    if (g.d)
        page_close(&g);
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
 * Run the interpolation and composition pages below a directory in name order.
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
            else if (strstr(v.p[i], ".html") &&
                     (strstr(v.p[i], "interpolation") || strstr(v.p[i], "composition")) &&
                     (!only || strstr(path, only)))
                run_file(path);
        }
        free(v.p[i]);
    }
    vec_free(&v);
}

/**
 * Run WPT's CSS interpolation pages and hold the pass counts above their floors.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    verbose = getenv("V") != NULL;
    only    = argc > 1 ? argv[1] : NULL;
    walk("third_party/wpt/css");

    static const struct {
        const char* n;
        int floor;
    } k[] = {{"keyframes", 5433}, {"transition", 5428}, {"script", 5433}, {"composition", 2370}};

    for (int i = 0; i < 4; i++) {
        printf("%-12s %d/%d pass (floor %d)\n", k[i].n, by[i].ok, by[i].ok + by[i].bad, k[i].floor);
        if (!only && by[i].ok + by[i].bad)
            CHECK(by[i].ok >= k[i].floor);
    }
    printf("%d calls skipped\n", skipped);
    TEST_DONE();
}
