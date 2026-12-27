#include "../tests/paint/paint_util.h"
#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <stdatomic.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define ROOT WPT "/css/"

enum { MAX_JOBS = 16, TIMEOUT_S = 10, CACHED = 48, RECYCLE = 400 };

typedef struct Result {
    char st;
    u8 diff;
    bool blank;
    u32 px;
} Result;

typedef struct Shared {
    atomic_int next;
    int running[MAX_JOBS];
    Result r[];
} Shared;

static VEC(char*) files;
static const char* out_dir;
static Buf known;

/**
 * Tell whether a file name is that of a page this program can render.
 * @param n (const char*)
 * @return (bool)
 */
static bool is_page(const char* n) {
    static const char* const ext[] = {".html", ".htm", ".xht", ".xhtml", ".svg"};
    Str s                          = str_c(n);
    if (str_find(s, S("-print.")) >= 0 || str_find(s, S(".sub.")) >= 0)
        return false;
    for (size_t i = 0; i < ARRAY_LEN(ext); i++)
        if (str_ends(s, str_c(ext[i])))
            return true;
    return false;
}

/**
 * Append the page files at or below a path to files, without references and support.
 * @param path (const char*)
 * @return (void)
 */
static void collect(const char* path) {
    struct stat st;
    if (stat(path, &st)) {
        fprintf(stderr, "no such path: %s\n", path);
        return;
    }
    if (!S_ISDIR(st.st_mode)) {
        vec_push(&files, str_dupz(str_c(path)));
        return;
    }
    DIR* d = opendir(path);
    if (!d)
        return;
    for (struct dirent* e; (e = readdir(d));) {
        if (e->d_name[0] == '.' || !strcmp(e->d_name, "support") ||
            !strcmp(e->d_name, "reference") || !strcmp(e->d_name, "tools"))
            continue;
        char sub[1024];
        snprintf(sub, sizeof sub, "%s/%s", path, e->d_name);
        if (e->d_type == DT_DIR || is_page(e->d_name))
            collect(sub);
    }
    closedir(d);
}

/**
 * Order file names bytewise, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_name(const void* a, const void* b) {
    return strcmp(*(char* const*)a, *(char* const*)b);
}

/**
 * Append the directory of a path, NUL-terminated; false when it has none.
 * @param path (const char*)
 * @param out (Buf*)
 * @return (bool)
 */
static bool dir_of(const char* path, Buf* out) {
    const char* s = strrchr(path, '/');
    if (!s)
        return false;
    buf_put(out, path, (size_t)(s - path));
    buf_putc(out, 0);
    out->n--;
    return true;
}

typedef struct Ref {
    char* path;
    bool mismatch;
    u32 dlo, dhi, plo, phi;
} Ref;

typedef VEC(Ref) Refs;

/**
 * Parse a number or range of a fuzzy annotation, with or without "name=".
 * @param s (Str)
 * @param lo (u32*)
 * @param hi (u32*)
 * @return (void)
 */
static void range(Str s, u32* lo, u32* hi) {
    s            = str_trim(s);
    ptrdiff_t eq = str_find_ch(s, '=');
    if (eq >= 0)
        s = str_sub(s, (size_t)eq + 1, s.n);
    char z[48] = {0}, *e;
    memcpy(z, s.p, MIN(s.n, sizeof z - 1));
    *lo = (u32)strtoul(z, &e, 10);
    while (*e == ' ')
        e++;
    *hi = *e == '-' ? (u32)strtoul(e + 1, NULL, 10) : *lo;
}

/**
 * Append the references a test names, with the fuzziness it allows for each.
 * @param path (const char*)
 * @param src (Str)
 * @param refs (Refs*)
 * @return (void)
 */
static void links(const char* path, Str src, Refs* refs) {
    Str ps      = str_c(path);
    bool xml    = !str_ends(ps, S(".html")) && !str_ends(ps, S(".htm"));
    Document* d = doc_new(!xml);
    Str err     = {0};
    if (xml)
        xml_parse(d, src, &err);
    else
        html_parse(d, src, false);
    free((char*)err.p);
    Buf dir = {0};
    dir_of(path, &dir);
    Page at = {.dir = buf_str(&dir)};
    for (Node* n = d->n.first; n; n = node_next(n, &d->n)) {
        if (!is_el(n) || ((Element*)n)->tag != T_link)
            continue;
        Str rel  = str_trim(el_get((Element*)n, A_rel));
        bool mis = str_ieq(rel, S("mismatch"));
        if (!mis && !str_ieq(rel, S("match")))
            continue;
        Buf b = {0};
        page_path(&at, str_trim(el_get((Element*)n, A_href)), &b);
        if (b.n)
            vec_push(refs, (Ref){.path = str_dupz(buf_str(&b)), .mismatch = mis});
        buf_free(&b);
    }
    for (Node* n = d->n.first; n; n = node_next(n, &d->n)) {
        if (!is_el(n) || ((Element*)n)->tag != T_meta ||
            !str_ieq(el_get((Element*)n, A_name), S("fuzzy")))
            continue;
        Str v = el_get((Element*)n, A_content), only = {0};
        ptrdiff_t c = str_find_ch(v, ':'), semi;
        if (c >= 0) {
            only = str_trim(str_sub(v, 0, (size_t)c));
            v    = str_sub(v, (size_t)c + 1, v.n);
        }
        if ((semi = str_find_ch(v, ';')) < 0)
            continue;
        Str a = str_sub(v, 0, (size_t)semi), b = str_sub(v, (size_t)semi + 1, v.n);
        if (str_find(a, S("totalPixels")) >= 0) {
            Str t = a;
            a     = b;
            b     = t;
        }
        for (size_t i = 0; i < refs->n; i++) {
            Str rp = str_c(refs->p[i].path);
            while (only.n && (only.p[0] == '.' || only.p[0] == '/'))
                only = str_sub(only, 1, only.n);
            if (only.n && !str_ends(rp, only))
                continue;
            range(a, &refs->p[i].dlo, &refs->p[i].dhi);
            range(b, &refs->p[i].plo, &refs->p[i].phi);
        }
    }
    buf_free(&dir);
    doc_free(d);
}

/**
 * Tell whether a page needs scripts, which this program does not run.
 * @param s (Str)
 * @return (bool)
 */
static bool scripted(Str s) {
    return str_find(s, S("<script")) >= 0 || str_find(s, S(":script")) >= 0 ||
           str_find(s, S("reftest-wait")) >= 0;
}

/**
 * Render a page at 800 by 600; NULL on failure, with *skip set when it needs scripts.
 * @param path (const char*)
 * @param skip (bool*)
 * @return (Surface*)
 */
static Surface* shot(const char* path, bool* skip) {
    Buf b = {0};
    if (!file_read(path, &b)) {
        *skip = true;
        return NULL;
    }
    *skip = scripted(buf_str(&b));
    buf_free(&b);
    if (*skip)
        return NULL;
    Page* p = page_file(path, 800, 600, false);
    if (!p)
        return NULL;
    Surface* s = pu_paint(p, 1, 0, 0, NULL);
    pu_free(p);
    return s;
}

static struct {
    char* path;
    Surface* s;
    bool skip;
} cache[CACHED];

/**
 * Render a reference through a small cache, which owns the result.
 * @param path (const char*)
 * @param skip (bool*)
 * @return (const Surface*)
 */
static const Surface* ref_shot(const char* path, bool* skip) {
    size_t k = str_hash(str_c(path)) % CACHED;
    if (!cache[k].path || strcmp(cache[k].path, path)) {
        free(cache[k].path);
        surface_free(cache[k].s);
        cache[k].path = str_dupz(str_c(path));
        cache[k].s    = shot(path, &cache[k].skip);
    }
    *skip = cache[k].skip;
    return cache[k].s;
}

/**
 * Count the pixels that differ and find the largest difference of a colour channel.
 * @param a (const Surface*)
 * @param b (const Surface*)
 * @param diff (u32*)
 * @param px (u32*)
 * @return (void)
 */
static void compare(const Surface* a, const Surface* b, u32* diff, u32* px) {
    *diff = *px = 0;
    for (int y = 0; y < a->h; y++) {
        const u32 *p = a->px + y * a->stride, *q = b->px + y * b->stride;
        if (!memcmp(p, q, (size_t)a->w * 4))
            continue;
        for (int x = 0; x < a->w; x++) {
            if (p[x] == q[x])
                continue;
            ++*px;
            for (int s = 0; s < 24; s += 8) {
                u32 d = (u32)abs((int)(p[x] >> s & 255) - (int)(q[x] >> s & 255));
                *diff = MAX(*diff, d);
            }
        }
    }
}

/**
 * Tell whether every pixel is the same.
 * @param s (const Surface*)
 * @return (bool)
 */
static bool one_colour(const Surface* s) {
    for (int y = 0; y < s->h; y++)
        for (int x = 0; x < s->w; x++)
            if (s->px[y * s->stride + x] != s->px[0])
                return false;
    return true;
}

/**
 * Write test, reference and difference side by side; with -n only for new failures.
 * @param path (const char*)
 * @param a (const Surface*)
 * @param b (const Surface*)
 * @return (void)
 */
static void save(const char* path, const Surface* a, const Surface* b) {
    Surface* s = surface_new(a->w * 3 + 8, a->h);
    if (!s)
        return;
    for (int y = 0; y < s->h; y++)
        for (int x = 0; x < s->w; x++)
            s->px[y * s->stride + x] = 0xFF4060FF;
    for (int y = 0; y < a->h; y++)
        for (int x = 0; x < a->w; x++) {
            u32 p = a->px[y * a->stride + x], q = b->px[y * b->stride + x],
                *o      = s->px + y * s->stride + x;
            o[0]        = p | 0xFF000000;
            o[a->w + 4] = q | 0xFF000000;
            o[a->w * 2 + 8] =
                p == q ? 0xFFFFFFFF - ((255 - (p >> 8 & 255)) / 6) * 0x010101u : 0xFFFF0000;
        }
    Buf n = {0}, png = {0};
    if (known.n) {
        buf_printf(&n, "f\t%s\t", path + strlen(ROOT));
        const bool old = str_find(buf_str(&known), buf_str(&n)) >= 0;
        n.n            = 0;
        if (old) {
            buf_free(&n);
            surface_free(s);
            return;
        }
    }
    buf_printf(&n, "%s/", out_dir);
    for (const char* c = path + strlen(ROOT); *c; c++)
        buf_putc(&n, *c == '/' ? '~' : *c);
    buf_puts(&n, S(".png"));
    buf_putc(&n, 0);
    if (png_encode(s, &png))
        file_write(n.p, buf_str(&png));
    buf_free(&n);
    buf_free(&png);
    surface_free(s);
}

/**
 * Tell whether d (largest channel difference) and px (pixels that differ) meet the fuzz of f.
 * @param f (const Ref*)
 * @param d (u32)
 * @param px (u32)
 * @return (bool)
 */
static bool within(const Ref* f, u32 d, u32 px) {
    if (d == 0 && (f->dlo == 0 || f->plo == 0))
        return true;
    return d >= f->dlo && d <= f->dhi && px >= f->plo && px <= f->phi;
}

/**
 * Compare the page at path with each of its references and store the verdict in r.
 * @param path (const char*)
 * @param refs (const Refs*)
 * @param r (Result*)
 * @return (void)
 */
static void judge(const char* path, const Refs* refs, Result* r) {
    bool skip = false, match = false, any_match = false, mis = true, usable = false;
    Surface* s           = NULL;
    const Surface* worst = NULL;
    for (size_t i = 0; i < refs->n; i++) {
        const Ref* f     = &refs->p[i];
        const Surface* t = ref_shot(f->path, &skip);
        if (skip || !t)
            continue;
        if (!s && !(s = shot(path, &skip)))
            break;
        usable = true;
        u32 d, px;
        compare(s, t, &d, &px);
        bool same = within(f, d, px);
        if (f->mismatch) {
            if (same) {
                mis   = false;
                worst = t;
            }
            continue;
        }
        any_match = true;
        match |= same;
        if (!same) {
            worst   = t;
            r->diff = (u8)d;
            r->px   = px;
        }
    }
    if (usable) {
        r->blank = one_colour(s);
        r->st    = (match || !any_match) && mis ? 'p' : 'f';
        if (r->st == 'p') {
            r->diff = 0;
            r->px   = 0;
        } else if (out_dir && worst)
            save(path, s, worst);
    }
    surface_free(s);
}

/**
 * Run one reftest and return its result.
 * @param path (const char*)
 * @return (Result)
 */
static Result run(const char* path) {
    Result r  = {.st = 's'};
    Buf b     = {0};
    Refs refs = {0};
    if (file_read(path, &b) && !scripted(buf_str(&b)) && str_find(buf_str(&b), S("match")) >= 0)
        links(path, no_bom(buf_str(&b)), &refs);
    buf_free(&b);
    if (refs.n)
        judge(path, &refs, &r);
    for (size_t i = 0; i < refs.n; i++)
        free(refs.p[i].path);
    vec_free(&refs);
    return r;
}

/**
 * Fork a process that takes tests from the shared counter; returns its pid.
 * @param sh (Shared*)
 * @param slot (int)
 * @return (pid_t)
 */
static pid_t worker(Shared* sh, int slot) {
    pid_t pid = fork();
    if (pid)
        return pid;
    int null = open("/dev/null", O_WRONLY);
    if (null >= 0 && !getenv("REFTEST_STDERR"))
        dup2(null, 2);
    for (int done = 0; done < RECYCLE; done++) {
        int i = atomic_fetch_add(&sh->next, 1);
        if (i >= (int)files.n)
            _exit(0);
        sh->running[slot] = i;
        alarm(TIMEOUT_S);
        sh->r[i] = run(files.p[i]);
        alarm(0);
        sh->running[slot] = -1;
    }
    _exit(7);
}

/**
 * Run every test in parallel, replacing workers that crash or hang.
 * @param sh (Shared*)
 * @param jobs (int)
 * @return (void)
 */
static void run_all(Shared* sh, int jobs) {
    pid_t pids[MAX_JOBS];
    int live = 0;
    for (int i = 0; i < jobs; i++) {
        sh->running[i] = -1;
        pids[i]        = worker(sh, i);
        live++;
    }
    while (live) {
        int st;
        pid_t pid = wait(&st);
        if (pid < 0)
            break;
        for (int i = 0; i < jobs; i++) {
            if (pids[i] != pid)
                continue;
            int t = sh->running[i];
            if (t >= 0)
                sh->r[t] = (Result){.st = WIFSIGNALED(st) && WTERMSIG(st) == SIGALRM ? 't' : 'c'};
            sh->running[i] = -1;
            if (atomic_load(&sh->next) < (int)files.n)
                pids[i] = worker(sh, i);
            else {
                pids[i] = 0;
                live--;
            }
        }
    }
}

/**
 * Return the length of the first depth directories of a path.
 * @param p (const char*)
 * @param depth (int)
 * @return (size_t)
 */
static size_t group_len(const char* p, int depth) {
    size_t n = 0;
    for (; p[n]; n++)
        if (p[n] == '/' && !--depth)
            break;
    if (!p[n])
        while (n && p[n] != '/')
            n--;
    return n;
}

/**
 * Print the results per directory and in all.
 * @param sh (const Shared*)
 * @param depth (int)
 * @return (void)
 */
static void totals(const Shared* sh, int depth) {
    int all[5] = {0};
    printf("%-44s %6s %6s %6s %6s %6s %6s\n", "directory", "pass", "total", "%", "near", "crash",
           "blank");
    for (size_t i = 0; i < files.n;) {
        const char* g = files.p[i] + strlen(ROOT);
        size_t n      = group_len(g, depth);
        int c[5]      = {0};
        for (; i < files.n && group_len(files.p[i] + strlen(ROOT), depth) == n &&
               !strncmp(g, files.p[i] + strlen(ROOT), n);
             i++) {
            Result r = sh->r[i];
            if (r.st == 's' || !r.st)
                continue;
            c[1]++;
            c[0] += r.st == 'p';
            c[2] += r.st == 'f' && r.diff && (r.diff <= 3 || r.px <= 4);
            c[3] += r.st == 'c' || r.st == 't';
            c[4] += r.st == 'p' && r.blank;
        }
        if (!c[1])
            continue;
        printf("%-44.*s %6d %6d %6.1f %6d %6d %6d\n", (int)n, g, c[0], c[1], 100.0 * c[0] / c[1],
               c[2], c[3], c[4]);
        for (int k = 0; k < 5; k++)
            all[k] += c[k];
    }
    if (all[1])
        printf("%-44s %6d %6d %6.1f %6d %6d %6d\n", "all", all[0], all[1], 100.0 * all[0] / all[1],
               all[2], all[3], all[4]);
}

/**
 * Print which tests changed since an older results file.
 * @param sh (const Shared*)
 * @param old (const char*)
 * @return (void)
 */
static void against(const Shared* sh, const char* old) {
    Buf b = {0};
    Map m = {0};
    if (!file_read(old, &b))
        return;
    int won = 0, lost = 0;
    for (size_t i = 0; i < b.n;) {
        size_t e = i;
        while (e < b.n && b.p[e] != '\n')
            e++;
        Str l       = str_n(b.p + i, e - i);
        ptrdiff_t t = l.n > 2 ? str_find_ch(str_sub(l, 2, l.n), '\t') : -1;
        if (t > 0)
            map_set(&m, str_sub(l, 2, 2 + (size_t)t), (void*)(uintptr_t)(u8)l.p[0]);
        i = e + 1;
    }
    for (size_t i = 0; i < files.n; i++) {
        char was = (char)(uintptr_t)map_get(&m, str_c(files.p[i] + strlen(ROOT))), is = sh->r[i].st;
        if (!was || is == 's' || (was == 'p') == (is == 'p'))
            continue;
        if (is == 'p')
            won++;
        else {
            lost++;
            printf("LOST %s\n", files.p[i] + strlen(ROOT));
        }
    }
    printf("against %s: %d won, %d lost\n", old, won, lost);
    map_free(&m);
    buf_free(&b);
}

typedef struct Cli {
    int jobs, depth;
    const char *results, *before;
    bool verbose, fresh;
} Cli;

/**
 * Read the command line and collect the test files, sorted, in files; false when it is wrong.
 * @param c (Cli*)
 * @param argc (int)
 * @param argv (char**)
 * @return (bool)
 */
static bool parse_args(Cli* c, int argc, char** argv) {
    for (int o; (o = getopt(argc, argv, "j:o:r:b:d:nv")) != -1;) {
        if (o == 'j')
            c->jobs = CLAMP(atoi(optarg), 1, MAX_JOBS);
        else if (o == 'o')
            out_dir = optarg;
        else if (o == 'r')
            c->results = optarg;
        else if (o == 'b')
            c->before = optarg;
        else if (o == 'd')
            c->depth = MAX(1, atoi(optarg));
        else if (o == 'v')
            c->verbose = true;
        else if (o == 'n')
            c->fresh = true;
        else
            return false;
    }
    if (out_dir)
        mkdir(out_dir, 0755);
    if (c->fresh && c->before)
        file_read(c->before, &known);
    for (int i = optind; i < argc; i++) {
        char path[1024];
        snprintf(path, sizeof path, "%s%s",
                 str_starts(str_c(argv[i]), S("third_party/")) ? "" : ROOT, argv[i]);
        collect(path);
    }
    if (optind == argc)
        collect(WPT "/css");
    if (files.n)
        qsort(files.p, files.n, sizeof *files.p, by_name);
    return files.n;
}

/**
 * Write one line per test that was not skipped, for a later comparison with -b.
 * @param sh (const Shared*)
 * @param path (const char*)
 * @return (void)
 */
static void write_results(const Shared* sh, const char* path) {
    Buf b = {0};
    for (size_t i = 0; i < files.n; i++)
        if (sh->r[i].st && sh->r[i].st != 's')
            buf_printf(&b, "%c\t%s\t%d\t%u\n", sh->r[i].st, files.p[i] + strlen(ROOT),
                       sh->r[i].diff, sh->r[i].px);
    file_write(path, buf_str(&b));
    buf_free(&b);
}

/**
 * Run the scriptless reference tests of WPT's css directory and print totals.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    Cli c = {.jobs = 4, .depth = 1};
    if (!parse_args(&c, argc, argv))
        return 2;
    Shared* sh = mmap(NULL, sizeof *sh + files.n * sizeof *sh->r, PROT_READ | PROT_WRITE,
                      MAP_SHARED | MAP_ANON, -1, 0);
    if (sh == MAP_FAILED)
        return 1;
    text_init();
    gfx_font_smoothing(false);
    f64 t0 = now_ms();
    run_all(sh, c.jobs);
    if (c.verbose)
        for (size_t i = 0; i < files.n; i++)
            if (sh->r[i].st && !strchr("ps", sh->r[i].st))
                printf("%c %3d %6u %s\n", sh->r[i].st, sh->r[i].diff, sh->r[i].px,
                       files.p[i] + strlen(ROOT));
    totals(sh, c.depth);
    printf("%.1f s\n", (now_ms() - t0) / 1000);
    if (c.results)
        write_results(sh, c.results);
    if (c.before)
        against(sh, c.before);
    return 0;
}
