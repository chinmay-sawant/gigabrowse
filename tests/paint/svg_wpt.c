#include "../test.h"
#include "paint.h"
#include "image.h"
#include <dirent.h>
#include <sys/stat.h>
#include <time.h>
#define ROOT "third_party/wpt"

enum { W = 800, H = 600 };

static Font* ahem;
static bool verbose;
static const char* dump;
static char** filters;
static int nfilters, ran, passed, skipped, scripted;

typedef struct Page {
    Document* d;
    FontSet* fs;
    StyleEngine* se;
    VEC(Sheet*) sheets;
    VEC(Element*) svgs;
    bool script, other;
} Page;

/**
 * Turn a reference in a file into a path below ROOT, without query and fragment.
 * @param from (const char*)
 * @param href (Str)
 * @param out (char[1024])
 * @return (void)
 */
static void resolve(const char* from, Str href, char out[1024]) {
    size_t n = 0;
    while (n < href.n && href.p[n] != '?' && href.p[n] != '#')
        n++;
    if (n && href.p[0] == '/') {
        snprintf(out, 1024, ROOT "%.*s", (int)n, href.p);
        return;
    }
    const char* slash = strrchr(from, '/');
    snprintf(out, 1024, "%.*s/%.*s", (int)(slash - from), from, (int)n, href.p);
}

/**
 * Parse a style sheet and add it to the page.
 * @param p (Page*)
 * @param css (Str)
 * @return (void)
 */
static void add_sheet(Page* p, Str css) {
    Sheet* s = sheet_parse(css, p->d->base_url, ORIGIN_AUTHOR);
    if (s)
        vec_push(&p->sheets, s);
}

/**
 * Add the text of a style element as a sheet.
 * @param p (Page*)
 * @param n (Node*)
 * @return (void)
 */
static void add_style(Page* p, Node* n) {
    Buf t = {0};
    node_text_content(n, &t);
    add_sheet(p, buf_str(&t));
    buf_free(&t);
}

/**
 * Note the scripts and add the sheets inside a svg element.
 * @param p (Page*)
 * @param svg (Node*)
 * @return (void)
 */
static void scan_svg(Page* p, Node* svg) {
    for (Node* k = svg->first; k; k = node_next(k, svg))
        if (is_el(k) && ((Element*)k)->tag == T_script)
            p->script = true;
        else if (is_el(k) && ((Element*)k)->tag == T_style)
            add_style(p, k);
}

/**
 * Tell whether an element outside svg draws something, so that the svg alone is not the picture.
 * @param e (Element*)
 * @return (bool)
 */
static bool draws_other(Element* e) {
    static const Atom plain[] = {T_html, T_head, T_body,  T_p,     T_title,
                                 T_link, T_meta, T_style, T_script};
    for (size_t i = 0; i < ARRAY_LEN(plain); i++)
        if (e->tag == plain[i])
            return false;
    if (e->tag == T_br || el_is(&e->n, T_b) || el_is(&e->n, T_strong))
        return e->n.parent && !el_is(e->n.parent, T_p);
    return true;
}

/**
 * Load a page with its sheets and find its svg elements; free it with unload().
 * @param path (const char*)
 * @param p (Page*)
 * @return (bool)
 */
static bool load(const char* path, Page* p) {
    Buf b    = {0};
    size_t n = strlen(path);
    memset(p, 0, sizeof *p);
    if (!file_read(path, &b))
        return false;
    bool html = n > 5 && !strcmp(path + n - 5, ".html");
    Str err   = {0};
    p->d      = doc_new(html);
    char url[1100];
    p->d->base_url.n = (size_t)snprintf(url, sizeof url, "http://wpt/%s", path + sizeof ROOT);
    p->d->base_url.p = strdup(url);
    if (html)
        html_parse(p->d, buf_str(&b), false);
    else
        xml_parse(p->d, buf_str(&b), &err);
    free((void*)err.p);
    buf_free(&b);
    for (Node* q = p->d->n.first; q;) {
        Element* e = is_el(q) ? (Element*)q : NULL;
        Node* next = node_next(q, &p->d->n);
        if (e && e->tag == T_script)
            p->script = true;
        if (e && e->tag == T_style)
            add_style(p, q);
        if (e && e->tag == T_link && str_ieq(str_trim(el_get(e, A_rel)), S("stylesheet"))) {
            char css[1024];
            Buf t = {0};
            resolve(path, el_get(e, A_href), css);
            if (file_read(css, &t))
                add_sheet(p, buf_str(&t));
            buf_free(&t);
        }
        if (el_is_svg(q, T_svg)) {
            vec_push(&p->svgs, e);
            next = q->next;
            scan_svg(p, q);
            for (Node* a = q; a && !next; a = a->parent)
                next = a->next;
        } else if (e)
            p->other |= draws_other(e);
        q = next;
    }
    p->fs = fontset_new();
    font_ref(ahem);
    fontset_add(p->fs, S("Ahem"), 400, 400, 100, 100, 0, NULL, 0, ahem);
    p->se = style_engine_new(p->d, p->fs, NULL);
    style_set_env(p->se, &(MediaEnv){.width = W, .height = H, .dpr = 1, .page_zoom = 1});
    style_set_sheets(p->se, &p->d->n, p->sheets.p, (int)p->sheets.n);
    style_update(p->se);
    return true;
}

/**
 * Free a page.
 * @param p (Page*)
 * @return (void)
 */
static void unload(Page* p) {
    if (!p->d)
        return;
    style_engine_free(p->se);
    for (size_t i = 0; i < p->sheets.n; i++)
        sheet_unref(p->sheets.p[i]);
    free(p->sheets.p);
    free(p->svgs.p);
    doc_free(p->d);
    fontset_free(p->fs);
}

static struct {
    char* path;
    Surface* s;
    ReplacedInfo size;
} images[256];

static int nimages;

/**
 * Return the SVG image of a style sheet URL and its natural size (SvgHooks.image).
 * @param ud (void*)
 * @param img (const CssImage*)
 * @param w (f32*)
 * @param h (f32*)
 * @param ratio (f32*)
 * @return (Surface*)
 */
static Surface* image_hook(void* ud, const CssImage* img, f32* w, f32* h, f32* ratio) {
    UNUSED(ud);
    char path[1024];
    if (!str_starts(img->url, S("http://wpt/")))
        return NULL;
    snprintf(path, sizeof path, ROOT "/" STR_FMT, STR_ARG(str_sub(img->url, 11, img->url.n)));
    int i = 0;
    while (i < nimages && strcmp(images[i].path, path))
        i++;
    if (i == ARRAY_LEN(images))
        return NULL;
    if (i == nimages) {
        Buf b = {0};
        nimages++;
        images[i].path = strdup(path);
        if (file_read(path, &b) && svg_image_size(buf_str(&b), &images[i].size))
            images[i].s = svg_render_image(buf_str(&b), 0, 0, 1);
        buf_free(&b);
    }
    *w     = images[i].size.w;
    *h     = images[i].size.h;
    *ratio = images[i].size.ratio;
    return images[i].s;
}

/**
 * Return the used width or height of an svg element.
 * @param l (Len)
 * @param has (bool)
 * @param natural (f32)
 * @param all (f32)
 * @param dflt (f32)
 * @return (f32)
 */
static f32 side(Len l, bool has, f32 natural, f32 all, f32 dflt) {
    return l.kind == LEN_PX ? l.v : l.kind == LEN_PCT ? len_resolve(l, all) : has ? natural : dflt;
}

/**
 * Paint the svg elements of a page below each other; the caller frees the surface.
 * @param p (Page*)
 * @return (Surface*)
 */
static Surface* render(Page* p) {
    Surface* s = surface_new(W, H);
    Canvas* c  = canvas_new(s);
    canvas_clear(c, (Color){1, 1, 1, 1});
    Element *root_el = doc_element(p->d), *body = root_el ? el_first_child(&root_el->n) : NULL;
    while (body && !el_is(&body->n, T_body))
        body = el_next_sibling(body);
    for (int k = 0; k < 2; k++) {
        Element* e              = k ? body : root_el;
        const ComputedStyle* cs = e && e->ns == NS_HTML ? style_of(p->se, e) : NULL;
        if (cs && cs->bg_color.a > 0) {
            Paint bg = paint_color(cs->bg_color);
            canvas_fill_rect(c, (Rect){0, 0, W, H}, &bg);
        }
    }
    f32 y = 0;
    for (size_t i = 0; i < p->svgs.n; i++) {
        Element* e              = p->svgs.p[i];
        const ComputedStyle* cs = style_of(p->se, e);
        ReplacedInfo r;
        if (!cs || cs->display == DISP_NONE)
            continue;
        svg_size(e, &r);
        bool root = doc_element(p->d) == e;
        Rect vp   = {0, y, side(cs->width, r.has_w, r.w, W, root ? W : 300),
                     side(cs->height, r.has_h, r.h, H, root ? H : 150)};
        if (cs->bg_color.a > 0) {
            Paint bg = paint_color(cs->bg_color);
            canvas_fill_rect(c, vp, &bg);
        }
        SvgEnv env = {
            .se = p->se, .fs = p->fs, .hooks = &(SvgHooks){.image = image_hook}, .viewport = vp};
        Canvas* inner;
        SvgGroup* g = svg_group_begin(e, cs, &env, c, vp, &inner);
        svg_paint_env(e, &env, inner);
        if (g)
            svg_group_end(g);
        y += vp.h;
    }
    canvas_free(c);
    return s;
}

/**
 * Write a surface as a PNG file in the dump directory.
 * @param s (const Surface*)
 * @param path (const char*)
 * @param suffix (const char*)
 * @return (void)
 */
static void save(const Surface* s, const char* path, const char* suffix) {
    char name[1400];
    Buf b = {0};
    int n = snprintf(name, sizeof name, "%s/", dump);
    snprintf(name + n, sizeof name - (size_t)n, "%s%s.png", path + sizeof ROOT, suffix);
    for (char* q = name + n; *q; q++)
        if (*q == '/')
            *q = '_';
    png_encode(s, &b);
    file_write(name, buf_str(&b));
    buf_free(&b);
}

/**
 * Get the largest channel difference and the number of different pixels.
 * @param a (const Surface*)
 * @param b (const Surface*)
 * @param max (int*)
 * @param count (int*)
 * @return (void)
 */
static void compare(const Surface* a, const Surface* b, int* max, int* count) {
    *max = *count = 0;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            u32 p = a->px[(size_t)y * (size_t)a->stride + (size_t)x],
                q = b->px[(size_t)y * (size_t)b->stride + (size_t)x];
            if (p == q)
                continue;
            ++*count;
            for (int k = 0; k < 24; k += 8) {
                int v = abs((int)(p >> k & 255) - (int)(q >> k & 255));
                *max  = MAX(*max, v);
            }
        }
}

/**
 * <meta name=fuzzy content="maxDifference=0-70; totalPixels=0-210"> or "0-70;0-210": the upper
 * bounds
 * @param s (Str)
 * @param out (int[2])
 * @return (void)
 */
static void fuzzy(Str s, int out[2]) {
    for (int k = 0; k < 2; k++) {
        size_t e = 0;
        while (e < s.n && s.p[e] != ';')
            e++;
        int v = 0;
        for (size_t i = 0; i < e; i++)
            v = s.p[i] >= '0' && s.p[i] <= '9' ? MIN(v * 10 + s.p[i] - '0', 1000000)
                : s.p[i] == '-'                ? 0
                                               : v;
        out[k] = v;
        s      = str_sub(s, MIN(e + 1, s.n), s.n);
    }
}

/**
 * Run one reftest and count it as passed, failed or not run.
 * @param path (const char*)
 * @return (void)
 */
static void one(const char* path) {
    Page t;
    if (!load(path, &t))
        return;
    int fz[2] = {0, 0}, worst = 0, count = 0;
    bool any = false, usable = true, ok = false;
    Surface* a = NULL;
    for (Node* q = t.d->n.first; q; q = node_next(q, &t.d->n))
        if (el_is(q, T_meta) && str_eq(el_get((Element*)q, A_name), S("fuzzy")))
            fuzzy(el_get((Element*)q, A_content), fz);
    for (Node* q = t.d->n.first; q; q = node_next(q, &t.d->n)) {
        if (!el_is(q, T_link))
            continue;
        Str rel   = str_trim(el_get((Element*)q, A_rel));
        bool same = str_ieq(rel, S("match"));
        if (!same && !str_ieq(rel, S("mismatch")))
            continue;
        any = true;
        if (!t.svgs.n || t.other || t.script) {
            usable = false;
            break;
        }
        char ref[1024];
        Page r;
        resolve(path, el_get((Element*)q, A_href), ref);
        if (!load(ref, &r)) {
            usable = false;
            break;
        }
        if (!r.svgs.n || r.other || r.script) {
            usable = false;
            unload(&r);
            break;
        }
        if (!a)
            a = render(&t);
        Surface* b = render(&r);
        compare(a, b, &worst, &count);
        bool equal = !count || (worst <= fz[0] && count <= fz[1]);
        if (equal == same)
            ok = true;
        if (dump) {
            save(a, path, "");
            save(b, path, ".ref");
        }
        surface_free(b);
        unload(&r);
    }
    if (any && t.svgs.n && !usable) {
        if (t.script)
            scripted++;
        else
            skipped++;
    }
    if (any && usable) {
        ran++;
        passed += ok;
        if (!ok && verbose)
            printf("fail %7d px, max %3d  %s\n", count, worst, path + sizeof ROOT);
    }
    surface_free(a);
    unload(&t);
}

/**
 * Order paths by name for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_name(const void* a, const void* b) {
    return strcmp(*(char* const*)a, *(char* const*)b);
}

/**
 * Run the tests in a directory and below, in order of name.
 * @param dir (const char*)
 * @return (void)
 */
static void walk(const char* dir) {
    DIR* d = opendir(dir);
    if (!d)
        return;
    VEC(char*) names = {0};
    for (struct dirent* e; (e = readdir(d));)
        if (e->d_name[0] != '.')
            vec_push(&names, strdup(e->d_name));
    closedir(d);
    if (names.n)
        qsort(names.p, names.n, sizeof *names.p, by_name);
    for (size_t i = 0; i < names.n; i++) {
        char p[1024];
        struct stat st;
        const char* dot = strrchr(names.p[i], '.');
        snprintf(p, sizeof p, "%s/%s", dir, names.p[i]);
        if (!stat(p, &st) && S_ISDIR(st.st_mode))
            walk(p);
        else if (dot && (!strcmp(dot, ".svg") || !strcmp(dot, ".html") || !strcmp(dot, ".xht"))) {
            bool want = !nfilters;
            for (int k = 0; k < nfilters; k++)
                want |= strstr(p, filters[k]) != NULL;
            if (want)
                one(p);
        }
        free(names.p[i]);
    }
    free(names.p);
}

/**
 * Run the SVG reftests of WPT.
 * @param c (int)
 * @param v (char**)
 * @return (int)
 */
int main(int c, char** v) {
    int i = 1;
    for (; i < c; i++)
        if (!strcmp(v[i], "-v"))
            verbose = true;
        else if (!strcmp(v[i], "-d") && i + 1 < c)
            dump = v[++i];
        else
            break;
    filters  = v + i;
    nfilters = c - i;
    text_init();
    gfx_font_smoothing(false);
    Buf b = {0};
    if (!file_read(ROOT "/fonts/Ahem.ttf", &b) || !(ahem = font_load(buf_str(&b), 0))) {
        printf("svg_wpt: no " ROOT ", nothing run\n");
        return 0;
    }
    static const char* const dirs[] = {
        "css-masking", "css-transforms", "filter-effects", "fill-stroke",   "compositing",
        "css-images",  "css-shapes",     "css-color",      "css-variables", "css-writing-modes",
        "css-fonts",   "css-text-decor", "css-paint-api",  "motion"};
    for (size_t k = 0; k < ARRAY_LEN(dirs); k++) {
        char p[256];
        int r0 = ran, p0 = passed;
        snprintf(p, sizeof p, ROOT "/css/%s", dirs[k]);
        walk(p);
        if (ran > r0)
            printf("svg_wpt %-18s %d of %d\n", dirs[k], passed - p0, ran - r0);
    }
    printf("svg_wpt: %d of %d reftests pass (not run: %d with scripts, %d that need box layout)\n",
           passed, ran, scripted, skipped);
    if (!nfilters)
        CHECK(passed >= 487);
    for (int k = 0; k < nimages; k++) {
        free(images[k].path);
        surface_free(images[k].s);
    }
    font_unref(ahem);
    buf_free(&b);
    TEST_DONE();
}
