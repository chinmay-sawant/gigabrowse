#include "painter.h"
#include "../child.h"

enum { R_SKIP = 's', R_PASS = 'p', R_FAIL = 'f', R_CRASH = 'c' };

static int verbose;

/**
 * Return offsetLeft and offsetTop (CSSOM View).
 * @param p (Page*)
 * @param e (Element*)
 * @param ol (f32*)
 * @param ot (f32*)
 * @return (void)
 */
static void el_offsets(Page* p, Element* e, f32* ol, f32* ot) {
    Box* b = box_of(&e->n);
    *ol = *ot = 0;
    if (!b || el_is(&e->n, T_body))
        return;
    Rect r = box_page_rect(b, false);
    *ol    = r.x;
    *ot    = r.y;
    if (b->cs->position == POS_FIXED)
        return;
    for (Node* a = flat_parent(&e->n); a; a = flat_parent(a)) {
        Box* q = is_el(a) ? box_of(a) : NULL;
        if (!q || el_is(a, T_body))
            continue;
        bool pos = q->cs->position != POS_STATIC || q->cs->ntransform || q->cs->contain & 4;
        if (!pos && !(b->cs->position == POS_STATIC &&
                      (el_is(a, T_td) || el_is(a, T_th) || el_is(a, T_table))))
            continue;
        Rect o = box_page_rect(q, false), pad = box_padding_rect(q);
        *ol -= o.x + pad.x;
        *ot -= o.y + pad.y;
        return;
    }
    UNUSED(p);
}

/**
 * Tell whether a value is less than 1 from the attribute text; an empty text always fits.
 * @param got (f32)
 * @param want (Str)
 * @return (bool)
 */
static bool tolerant(f32 got, Str want) {
    char buf[32];
    size_t n = MIN(want.n, sizeof buf - 1);
    if (!want.n)
        return true;
    memcpy(buf, want.p, n);
    buf[n] = 0;
    return fabs((f64)got - atof(buf)) < 1;
}

/**
 * Compare the geometry of all elements with their data-expected-* attributes.
 * @param p (Page*)
 * @param path (const char*)
 * @return (int)
 */
static int check_layout(Page* p, const char* path) {
    int bad = 0, n = 0;
    for (Node* q = p->doc->n.first; q; q = node_next(q, &p->doc->n)) {
        if (!is_el(q))
            continue;
        Element* e = (Element*)q;
        Box* b     = box_of(q);
        Rect r     = b ? box_page_rect(b, false) : (Rect){0},
             t = b ? box_page_rect(b, true) : (Rect){0}, pad = b ? box_padding_rect(b) : (Rect){0};
        if (b && b->kind == BOX_TABLE_WRAPPER)
            for (Box* c = b->first; c; c = c->next)
                if (c->kind == BOX_TABLE)
                    pad = box_padding_rect(c);
        f32 ol, ot;
        el_offsets(p, e, &ol, &ot);
        f32 sw = pad.w, sh = pad.h, mx, my;
        if (b) {
            if (box_is_scroller(b)) {
                box_scroll_range(b, &mx, &my);
                sw += mx;
                sh += my;
            } else {
                sw = MAX(sw, b->overflow.x + b->overflow.w - pad.x);
                sh = MAX(sh, b->overflow.y + b->overflow.h - pad.y);
            }
        }
        const f32 zero[4] = {0}, *m = b ? &b->mt : zero, *pd = b ? &b->pt : zero;

        const struct {
            const char* attr;
            f32 v;
        } c[] = {{"data-expected-width", roundf(r.w)},
                 {"data-expected-height", roundf(r.h)},
                 {"data-offset-x", roundf(ol)},
                 {"data-offset-y", roundf(ot)},
                 {"data-expected-client-width", roundf(pad.w)},
                 {"data-expected-client-height", roundf(pad.h)},
                 {"data-expected-scroll-width", roundf(sw)},
                 {"data-expected-scroll-height", roundf(sh)},
                 {"data-expected-bounding-client-rect-width", t.w},
                 {"data-expected-bounding-client-rect-height", t.h},
                 {"data-total-x", ol + pad.x},
                 {"data-total-y", ot + pad.y},
                 {"data-expected-padding-top", pd[0]},
                 {"data-expected-padding-right", pd[1]},
                 {"data-expected-padding-bottom", pd[2]},
                 {"data-expected-padding-left", pd[3]},
                 {"data-expected-margin-top", m[0]},
                 {"data-expected-margin-right", m[1]},
                 {"data-expected-margin-bottom", m[2]},
                 {"data-expected-margin-left", m[3]}};

        for (size_t i = 0; i < ARRAY_LEN(c); i++) {
            Atom a = atom_find(str_c(c[i].attr));
            if (!a || !el_has(e, a))
                continue;
            n++;
            Str want = el_get(e, a);
            if (tolerant(c[i].v, want))
                continue;
            if (verbose && (!bad || verbose > 3))
                fprintf(stderr,
                        "  %s: <" STR_FMT " id=" STR_FMT " class=" STR_FMT " style=" STR_FMT
                        "> %s got %g want " STR_FMT "\n",
                        path, STR_ARG(atom_str(e->tag)), STR_ARG(atom_str(e->id)),
                        STR_ARG(el_get(e, A_class)), STR_ARG(el_get(e, A_style)), c[i].attr,
                        (f64)c[i].v, STR_ARG(want));
            bad++;
        }
    }
    return !n ? R_SKIP : bad ? R_FAIL : R_PASS;
}

/**
 * A same-directory or absolute link target; also reads the fuzzy meta.
 * @param p (Page*)
 * @param from (Node**)
 * @param path (Buf*)
 * @param mismatch (bool*)
 * @return (bool)
 */
static bool find_ref(Page* p, Node** from, Buf* path, bool* mismatch) {
    for (Node* q = *from; q; q = node_next(q, &p->doc->n)) {
        if (!el_is(q, T_link))
            continue;
        Str rel   = str_trim(el_get((Element*)q, A_rel));
        *mismatch = str_ieq(rel, S("mismatch"));
        if (!*mismatch && !str_ieq(rel, S("match")))
            continue;
        path->n = 0;
        page_path(p, str_trim(el_get((Element*)q, A_href)), path);
        *from = node_next(q, &p->doc->n);
        return path->n > 0;
    }
    return false;
}

/**
 * Read the allowed color difference and pixel count of a reference test's fuzzy meta.
 * @param p (Page*)
 * @param maxd (int*)
 * @param maxn (int*)
 * @return (void)
 */
static void fuzz_of(Page* p, int* maxd, int* maxn) {
    *maxd = 2;
    *maxn = 0;
    for (Node* q = p->doc->n.first; q; q = node_next(q, &p->doc->n)) {
        if (!el_is(q, T_meta) || !str_ieq(el_get((Element*)q, A_name), S("fuzzy")))
            continue;
        Str c = el_get((Element*)q, A_content);
        int v[4], n = 0;
        for (size_t i = 0; i < c.n && n < 4;) {
            if (!ch_digit(c.p[i])) {
                if (c.p[i] == ';' && n == 1) {
                    v[1] = v[0];
                    n    = 2;
                }
                i++;
                continue;
            }
            v[n] = 0;
            while (i < c.n && ch_digit(c.p[i]))
                v[n] = v[n] * 10 + c.p[i++] - '0';
            n++;
        }
        if (n == 2) {
            *maxd = MAX(2, v[0]);
            *maxn = v[1];
        }
        if (n == 4) {
            *maxd = MAX(2, v[1]);
            *maxn = v[3];
        }
    }
}

/**
 * Count the pixels where some channel differs by more than maxd.
 * @param a (const Surface*)
 * @param b (const Surface*)
 * @param maxd (int)
 * @return (int)
 */
static int differing(const Surface* a, const Surface* b, int maxd) {
    int n = 0;
    for (int y = 0; y < a->h; y++)
        for (int x = 0; x < a->w; x++) {
            u32 p = a->px[y * a->stride + x], q = b->px[y * b->stride + x];
            if (p == q)
                continue;
            int d = 0;
            for (int k = 0; k < 32; k += 8)
                d = MAX(d, abs((int)(p >> k & 255) - (int)(q >> k & 255)));
            n += d > maxd;
        }
    return n;
}

/**
 * Write a surface as a PNG file.
 * @param s (const Surface*)
 * @param name (const char*)
 * @return (void)
 */
static void save(const Surface* s, const char* name) {
    Buf o = {0};
    png_encode(s, &o);
    file_write(name, buf_str(&o));
    buf_free(&o);
}

/**
 * Tell whether a page needs scripts: a script element or an onload on its body.
 * @param p (Page*)
 * @return (bool)
 */
static bool scripted(Page* p) {
    for (Node* q = p->doc->n.first; q; q = node_next(q, &p->doc->n))
        if (el_is(q, T_script))
            return true;
    Element* b  = doc_body(p->doc);
    Atom onload = atom_find(S("onload"));
    return b && onload && el_has(b, onload);
}

/**
 * Run a check-layout or reference test; returns R_SKIP, R_PASS or R_FAIL.
 * @param path (const char*)
 * @return (int)
 */
static int run_file(const char* path) {
    Buf raw = {0};
    if (!file_read(path, &raw))
        return R_SKIP;
    bool cl = str_find(buf_str(&raw), S("check-layout-th.js")) >= 0;
    if (str_find(buf_str(&raw), S(".style.")) >= 0 || str_find(buf_str(&raw), S(".offsetTop")) >= 0)
        cl = false;
    bool rt = str_find(buf_str(&raw), S("match")) >= 0;
    buf_free(&raw);
    if (!cl && !rt)
        return R_SKIP;
    Page* p = page_file(path, 800, 600, cl);
    int res = R_SKIP;
    Buf ref = {0};
    bool mismatch;
    if (cl)
        res = check_layout(p, path);
    else
        for (Node* at = p->doc->n.first;
             res != R_PASS && find_ref(p, &at, &ref, &mismatch) && !scripted(p);) {
            Page* r = page_file(ref.p, 800, 600, false);
            if (r && !scripted(r)) {
                int maxd, maxn;
                fuzz_of(p, &maxd, &maxn);
                Surface *a = page_paint(p), *b = page_paint(r);
                int n = differing(a, b, maxd);
                res   = mismatch ? n > 0 ? R_PASS : R_FAIL : n <= maxn ? R_PASS : R_FAIL;
                if (verbose && res == R_FAIL)
                    fprintf(stderr, "  %s: %d pixels differ from %s\n", path, n, ref.p);
                if (verbose > 1) {
                    save(a, "build/layout-core/a.png");
                    save(b, "build/layout-core/b.png");
                }
                surface_free(a);
                surface_free(b);
            }
            if (r)
                page_free(r);
        }
    if (verbose > 2) {
        Buf o = {0};
        layout_dump(p->l, &o);
        fprintf(stderr, STR_FMT, STR_ARG(buf_str(&o)));
        buf_free(&o);
    }
    buf_free(&ref);
    page_free(p);
    return res;
}

typedef VEC(char*) Files;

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
 * Append the test files at or below path, without references and support files.
 * @param path (const char*)
 * @param out (Files*)
 * @return (void)
 */
static void collect(const char* path, Files* out) {
    OsStat st;
    if (!os_stat(path, &st) || !st.dir) {
        if (os_readable(path))
            vec_push(out, str_dupz(str_c(path)));
        return;
    }
    OsDir* d = os_dir_open(path);
    for (const char* e; (e = os_dir_next(d));) {
        char sub[1024];
        snprintf(sub, sizeof sub, "%s/%s", path, e);
        Str n = str_c(e);
        if (e[0] == '.' || !os_stat(sub, &st))
            continue;
        if (st.dir) {
            if (!str_eq(n, S("support")) && !str_eq(n, S("reference")) &&
                !str_eq(n, S("resources")))
                collect(sub, out);
            continue;
        }
        if (!str_ends(n, S(".html")) && !str_ends(n, S(".xht")) && !str_ends(n, S(".htm")) &&
            !str_ends(n, S(".xhtml")))
            continue;
        if (str_find(n, S("-ref.")) >= 0 || str_find(n, S("-notref")) >= 0)
            continue;
        vec_push(out, str_dupz(str_c(sub)));
    }
    os_dir_close(d);
}

#include "wpt_dirs.h"

typedef struct Job {
    OsChild child;
    bool runs;
    size_t at;
} Job;

enum { JOBS = 4, COMPUTE_MS = 30000, HANG_MS = 300000 };

/**
 * Start the child of a job, which goes on at j->at.
 * @param j (Job*)
 * @param argv (char**) of this program, from which the child finds the same files
 * @return (void)
 */
static void job_start(Job* j, char** argv) {
    char at[24];
    int n = 1;
    while (argv[n])
        n++;
    const char** args = xcalloc((size_t)n + 3, sizeof *args);
    snprintf(at, sizeof at, "%zu", j->at);
    memcpy(args, argv, (size_t)n * sizeof *args);
    args[n]     = "-at";
    args[n + 1] = at;
    if (!os_spawn(args, true, &j->child))
        panic("cannot start %s", argv[0]);
    free(args);
    j->runs = true;
}

/**
 * Be the child of a job.
 * @param f (const Files*)
 * @param at (size_t)
 * @return (void)
 */
static void be_job(const Files* f, size_t at) {
    for (; at < f->n; at += JOBS) {
        child_limit(COMPUTE_MS, HANG_MS);
        char c = (char)run_file(f->p[at]);
        if (!os_write(1, &c, 1))
            break;
    }
}

/**
 * Run the files in child processes; after a crash a job goes on behind the file that crashed.
 * @param f (const Files*)
 * @param argv (char**)
 * @param res (char*) a result for each file
 * @return (void)
 */
static void run_jobs(const Files* f, char** argv, char* res) {
    Job job[JOBS];
    for (int k = 0; k < JOBS; k++)
        job[k] = (Job){.at = (size_t)k};
    for (int live = JOBS; live;) {
        live = 0;
        for (int k = 0; k < JOBS; k++) {
            Job* j = &job[k];
            if (!j->runs && j->at < f->n)
                job_start(j, argv);
            if (!j->runs)
                continue;
            live++;
            char buf[64];
            ptrdiff_t n = os_read(j->child.out, buf, sizeof buf);
            for (ptrdiff_t i = 0; i < n; i++, j->at += JOBS)
                res[j->at] = buf[i];
            if (n > 0)
                continue;
            int code;
            os_child_done(&j->child, INFINITY, &code);
            j->runs = false;
            if (j->at < f->n) {
                res[j->at] = R_CRASH;
                j->at += JOBS;
            }
        }
    }
}

/**
 * Print how many tests pass in each default directory, and hold that above its floor.
 * @param f (const Files*)
 * @param res (const char*)
 * @return (void)
 */
static void check_floors(const Files* f, const char* res) {
    Font* known = font_local(S("Geeza Pro"));
    int slack   = known ? 0 : 1;
    if (known)
        font_unref(known);
    for (size_t d = 0; d < ARRAY_LEN(wpt_dirs); d++) {
        int pass = 0, all = 0;
        for (size_t i = 0; i < f->n; i++)
            if (res[i] != R_SKIP && str_starts(str_c(f->p[i]), str_c(wpt_dirs[d].dir)) &&
                f->p[i][strlen(wpt_dirs[d].dir)] == '/') {
                all++;
                pass += res[i] == R_PASS;
            }
        printf("%5d of %5d  %s\n", pass, all, wpt_dirs[d].dir + sizeof WPT);
        CHECK(pass >= wpt_dirs[d].floor * (100 - slack) / 100);
    }
}

/**
 * Run WPT layout tests in child processes and compare the passes with the expected ones.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    os_args(&argc, &argv);
    Files f   = {0};
    bool list = false, any = false, in_process = false;
    const char* at = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-v"))
            verbose++;
        else if (!strcmp(argv[i], "-l"))
            list = true;
        else if (!strcmp(argv[i], "-i"))
            in_process = true;
        else if (!strcmp(argv[i], "-at") && i + 1 < argc)
            at = argv[++i];
        else {
            any = true;
            collect(argv[i], &f);
        }
    }
    if (!any)
        for (size_t i = 0; i < ARRAY_LEN(wpt_dirs); i++)
            collect(wpt_dirs[i].dir, &f);
    qsort(f.p, f.n, sizeof *f.p, by_name);
    if (at) {
        be_job(&f, strtoul(at, NULL, 10));
        return 0;
    }
    char* res = xcalloc(f.n + 1, 1);
    if (in_process)
        for (size_t i = 0; i < f.n; i++)
            res[i] = (char)run_file(f.p[i]);
    else
        run_jobs(&f, argv, res);
    int total[3] = {0};
    for (size_t i = 0; i < f.n; i++) {
        int k = res[i] == R_PASS ? 0 : res[i] == R_FAIL ? 1 : res[i] == R_CRASH ? 2 : -1;
        if (k >= 0)
            total[k]++;
        if (list && k >= 0)
            printf("%c %s\n", res[i], f.p[i]);
        else if (k == 2)
            printf("CRASH %s\n", f.p[i]);
    }
    if (!any)
        check_floors(&f, res);
    printf("wpt: %d passed, %d failed, %d crashed\n", total[0], total[1], total[2]);
    CHECK(total[2] == 0);
    for (size_t i = 0; i < f.n; i++)
        free(f.p[i]);
    vec_free(&f);
    free(res);
    TEST_DONE();
}
