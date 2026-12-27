#include "wptserve.h"
#include "wptmanifest.h"

static volatile sig_atomic_t quit;
static int quit_pipe[2];

/**
 * Ask the server to stop, from a signal handler.
 * @param sig (int)
 * @return (void)
 */
static void on_signal(int sig) {
    (void)sig;
    quit = 1;
    if (write(quit_pipe[1], "", 1) < 0)
        quit = 2;
}

static const struct {
    const char* name;
    WptPort port;
} port_names[] = {{"http", WPT_HTTP},
                  {"http2", WPT_HTTP2ND},
                  {"https", WPT_HTTPS},
                  {"https2", WPT_HTTPS2ND},
                  {"ws", WPT_WS},
                  {"wss", WPT_WSS},
                  {"http-local", WPT_HTTP_LOCAL},
                  {"http-public", WPT_HTTP_PUBLIC},
                  {"https-local", WPT_HTTPS_LOCAL},
                  {"https-public", WPT_HTTPS_PUBLIC}};

/**
 * Print the tests under a prefix, or only their number by kind. Returns the exit code.
 * @param root (const char*)
 * @param prefix (const char*)
 * @param counts (bool)
 * @return (int)
 */
static int list_manifest(const char* root, const char* prefix, bool counts) {
    WptManifest m;
    size_t by[WPT_NKINDS] = {0};
    if (!wpt_manifest_scan(root, prefix, &m)) {
        fprintf(stderr, "wptserve: cannot scan %s/%s\n", root, prefix);
        return 1;
    }
    for (size_t i = 0; i < m.n; i++) {
        const WptTest* t = &m.v[i];
        by[t->kind]++;
        if (counts)
            continue;
        printf("%s\t%s%s%s%s%s%s", wpt_kind_names[t->kind], t->url, t->timeout_long ? "\tlong" : "",
               t->https ? "\thttps" : "", t->h2 ? "\th2" : "", t->testdriver ? "\ttestdriver" : "",
               t->tentative ? "\ttentative" : "");
        for (int k = 0; k < t->nrefs; k++)
            printf("\t%s%s", t->refs[k].mismatch ? "!=" : "==", t->refs[k].url);
        for (int k = 0; k < t->nfuzzy; k++) {
            const WptFuzzy* z = &t->fuzzy[k];
            printf("\tfuzzy(%s%s%d-%d;%d-%d)", z->ref ? z->ref : "", z->ref ? ":" : "", z->diff_min,
                   z->diff_max, z->px_min, z->px_max);
        }
        putchar('\n');
    }
    fprintf(counts ? stdout : stderr, "%zu files, %zu tests:", m.files, m.n);
    for (int k = 0; k < WPT_SUPPORT; k++)
        fprintf(counts ? stdout : stderr, " %zu %s", by[k], wpt_kind_names[k]);
    fputc('\n', counts ? stdout : stderr);
    wpt_manifest_free(&m);
    return 0;
}

typedef struct Handler {
    char* path;
    bool h2_only;
    int refs;
} Handler;

/**
 * Order handlers, those with more references first, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int cmp_refs(const void* a, const void* b) {
    const Handler *x = a, *y = b;
    return x->refs != y->refs ? y->refs - x->refs : strcmp(x->path, y->path);
}

/**
 * Return true for an ASCII letter or digit.
 * @param c (int)
 * @return (bool)
 */
static bool ch_alnum_(int c) { return ch_alpha(c) || ch_digit(c); }

/**
 * Return true for a character that can be part of a handler's path in a source.
 * @param c (int)
 * @return (bool)
 */
static bool py_char(int c) { return ch_alnum_(c) || c == '_' || c == '-' || c == '.' || c == '/'; }

/**
 * Return the handler that a reference in the file `from` means, NULL if it cannot be told.
 * @param by_path (Map*)
 * @param by_base (Map*)
 * @param hs (Handler*)
 * @param ref (Str)
 * @param from (const char*)
 * @return (Handler*)
 */
static Handler* resolve(Map* by_path, Map* by_base, Handler* hs, Str ref, const char* from) {
    Buf b    = {0};
    Str rest = ref, seg;
    Handler* h;
    if (!ref.n || ref.p[0] != '/') {
        buf_puts(&b, str_c(from));
        while (b.n && b.p[b.n - 1] != '/')
            b.n--;
    }
    while (rest.n) {
        ptrdiff_t i = str_find_ch(rest, '/');
        seg         = i < 0 ? rest : str_sub(rest, 0, (size_t)i);
        rest        = i < 0 ? S("") : str_sub(rest, (size_t)i + 1, rest.n);
        if (!seg.n || str_eq(seg, S(".")))
            continue;
        if (str_eq(seg, S(".."))) {
            if (b.n > 1)
                do
                    b.n--;
                while (b.n && b.p[b.n - 1] != '/');
            if (!b.n)
                buf_putc(&b, '/');
            continue;
        }
        if (!b.n)
            buf_putc(&b, '/');
        buf_puts(&b, seg);
        if (i >= 0)
            buf_putc(&b, '/');
    }
    h = map_get(by_path, buf_str(&b));
    buf_free(&b);
    if (h)
        return h;
    while (ref.n && (ref.p[0] == '.' || ref.p[0] == '/'))
        ref = str_sub(ref, 1, ref.n);
    size_t s = ref.n;
    while (s && ref.p[s - 1] != '/')
        s--;
    Handler* best = NULL;
    size_t score  = 0;
    for (size_t i = (size_t)(uintptr_t)map_get(by_base, str_sub(ref, s, ref.n)); i--;) {
        Str p    = str_c(hs[i].path);
        size_t k = 0, c = 0;
        if (!str_ends(p, str_sub(ref, s, ref.n)))
            break;
        if (p.p[p.n - (ref.n - s) - 1] != '/')
            break;
        while (k < ref.n && k < p.n && p.p[p.n - 1 - k] == ref.p[ref.n - 1 - k])
            k++;
        while (from[c] && from[c] == p.p[c])
            c++;
        if (k * 4096 + c >= score) {
            score = k * 4096 + c;
            best  = &hs[i];
        }
    }
    return best;
}

/**
 * Order handlers by file name, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int cmp_base(const void* a, const void* b) {
    const Handler *x = a, *y = b;
    int c = strcmp(strrchr(x->path, '/'), strrchr(y->path, '/'));
    return c ? c : strcmp(x->path, y->path);
}

/**
 * Print how many handler references in the checkout have a C equivalent, and the missing ones.
 * Returns the exit code.
 * @param root (const char*)
 * @param missing_max (int)
 * @return (int)
 */
static int coverage(const char* root, int missing_max) {
    MfJob j    = {.root = root};
    size_t cap = 0;
    Buf rel = {0}, b = {0};
    VEC(Handler) hs = {0};
    Map by_path = {0}, by_base = {0};
    char full[PATH_MAX];
    mf_walk(root, &rel, 0, &j, &cap);
    buf_free(&rel);
    for (size_t i = 0; i < j.n; i++) {
        Str p = str_c(j.paths[i]);
        if (!str_ends(p, S(".py")) || str_starts(p, S("tools/")) || str_find(p, S("/tools/")) >= 0)
            continue;
        snprintf(full, sizeof full, "%s/%s", root, j.paths[i]);
        b.n = 0;
        if (!file_read(full, &b))
            continue;
        Str s   = buf_str(&b);
        bool m  = str_find(s, S("def main(req")) >= 0 || str_find(s, S("def main(_req")) >= 0,
             h2 = str_find(s, S("def handle_headers(")) >= 0;
        if (m || h2) {
            Buf z = {0};
            buf_putc(&z, '/');
            buf_puts(&z, p);
            vec_push(&hs, (Handler){str_dupz(buf_str(&z)), !m, 0});
            buf_free(&z);
        }
    }
    qsort(hs.p, hs.n, sizeof *hs.p, cmp_base);
    for (size_t i = 0; i < hs.n; i++) {
        map_set(&by_path, str_c(hs.p[i].path), &hs.p[i]);
        map_set(&by_base, str_c(strrchr(hs.p[i].path, '/') + 1), (void*)(uintptr_t)(i + 1));
    }
    static const char* const exts =
        "html htm js mjs css svg xht xhtml xml headers asis py txt json";
    for (size_t i = 0; i < j.n; i++) {
        Str p    = str_c(j.paths[i]);
        size_t e = p.n;
        while (e && p.p[e - 1] != '.')
            e--;
        if (!mf_in(str_sub(p, e, p.n), exts) || str_starts(p, S("tools/")) ||
            str_find(p, S("/tools/")) >= 0)
            continue;
        Buf z = {0};
        buf_putc(&z, '/');
        buf_puts(&z, p);
        const char* from = mf_z(&z);
        snprintf(full, sizeof full, "%s/%s", root, j.paths[i]);
        b.n = 0;
        if (!file_read(full, &b)) {
            buf_free(&z);
            continue;
        }
        Str s = buf_str(&b);
        for (size_t at = 0; at < s.n;) {
            ptrdiff_t k = str_find(str_sub(s, at, s.n), S(".py"));
            if (k < 0)
                break;
            size_t end = at + (size_t)k + 3, st = end - 3;
            at = end;
            if (end < s.n && (ch_alnum_((u8)s.p[end]) || s.p[end] == '_'))
                continue;
            while (st && end - st < 1000 && py_char((u8)s.p[st - 1]))
                st--;
            Handler* h = resolve(&by_path, &by_base, hs.p, str_sub(s, st, end), from);
            if (h && strcmp(h->path, from))
                h->refs++;
        }
        buf_free(&z);
    }
    qsort(hs.p, hs.n, sizeof *hs.p, cmp_refs);
    long refs = 0, ok = 0;
    size_t have = 0, miss = 0;
    for (size_t i = 0; i < hs.n; i++) {
        bool c = py_find(str_c(hs.p[i].path)) != NULL;
        refs += hs.p[i].refs;
        if (c) {
            have++;
            ok += hs.p[i].refs;
        }
    }
    printf("handlers: %zu of %zu have a C equivalent; references: %ld of %ld covered (%.2f%%)\n",
           have, hs.n, ok, refs, refs ? 100.0 * (f64)ok / (f64)refs : 100.0);
    for (size_t i = 0; i < hs.n; i++)
        if (!py_find(str_c(hs.p[i].path)) && miss++ < (size_t)missing_max)
            printf("missing\t%d\t%s%s\n", hs.p[i].refs, hs.p[i].path,
                   hs.p[i].h2_only ? "\t(HTTP/2 frames only)" : "");
    for (size_t i = 0; i < ARRAY_LEN(py_rows); i++)
        if (!map_has(&by_path, str_c(py_rows[i].path)))
            printf("stale\t%s\n", py_rows[i].path);
    map_free(&by_path);
    map_free(&by_base);
    buf_free(&b);
    for (size_t i = 0; i < hs.n; i++)
        free(hs.p[i].path);
    for (size_t i = 0; i < j.n; i++)
        free(j.paths[i]);
    vec_free(&hs);
    free(j.paths);
    return 0;
}

/**
 * Print the options. Returns the exit code.
 * @return (int)
 */
static int usage(void) {
    fputs("usage: wptserve [--root DIR] [--ephemeral] [--port NAME=N]... [--report FILE] [--vendor "
          "FILE] [--verbose]\n"
          "       wptserve [--root DIR] --manifest [PREFIX] | --count [PREFIX] | --coverage\n"
          "port names: http http2 https https2 ws wss http-local http-public https-local "
          "https-public\n",
          stderr);
    return 2;
}

/**
 * Serve until a signal comes, or print the manifest or the coverage.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    WptServeConfig cfg = {.root = "third_party/wpt"};
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--manifest") || !strcmp(a, "--count"))
            return list_manifest(cfg.root, v ? v : "", a[2] == 'c');
        if (!strcmp(a, "--coverage"))
            return coverage(cfg.root, 1000);
        if (!strcmp(a, "--ephemeral")) {
            cfg.ephemeral = true;
            continue;
        }
        if (!strcmp(a, "--verbose")) {
            cfg.verbose = true;
            continue;
        }
        if (!v)
            return usage();
        i++;
        if (!strcmp(a, "--root"))
            cfg.root = v;
        else if (!strcmp(a, "--report"))
            cfg.report_js = v;
        else if (!strcmp(a, "--vendor"))
            cfg.vendor_js = v;
        else if (!strcmp(a, "--port")) {
            const char* eq = strchr(v, '=');
            int n          = eq ? atoi(eq + 1) : 0;
            bool ok        = false;
            for (size_t k = 0; k < ARRAY_LEN(port_names) && eq; k++)
                if (strlen(port_names[k].name) == (size_t)(eq - v) &&
                    !strncmp(v, port_names[k].name, (size_t)(eq - v))) {
                    cfg.port[port_names[k].port] = n;
                    ok                           = n > 0 && n < 65536;
                }
            if (!ok)
                return usage();
        } else
            return usage();
    }
    const char* err = NULL;
    if (pipe(quit_pipe))
        return 1;
    signal(SIGPIPE, SIG_IGN);
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    WptServer* s = wpt_serve_start(&cfg, &err);
    if (!s) {
        fprintf(stderr, "wptserve: %s\n", err);
        return 1;
    }
    for (size_t k = 0; k < ARRAY_LEN(port_names); k++)
        printf("%s=%d%s", port_names[k].name, wpt_serve_port(s, port_names[k].port),
               k + 1 < ARRAY_LEN(port_names) ? " " : "\n");
    fflush(stdout);
    char c;
    while (!quit && read(quit_pipe[0], &c, 1) < 0 && errno == EINTR) {
    }
    wpt_serve_stop(s);
    return 0;
}
