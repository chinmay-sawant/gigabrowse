#include "net.h"
#include "os.h"
#include <math.h>
#include <stdio.h>

typedef struct Job {
    Str url;
    bool verbose, head, quiet;
    FILE* out;
    size_t bytes;
    bool done, failed;
    f64 t0;
    WsConn* ws;
    Str body;
} Job;

/**
 * Print the status and, with -i or -I, the response headers.
 * @param ud (void*)
 * @param r (const NetResponse*)
 * @return (void)
 */
static void on_headers(void* ud, const NetResponse* r) {
    Job* j = ud;
    if (j->verbose) {
        fprintf(stderr, "%d " STR_FMT " %s " STR_FMT "%s%s\n", r->raw_status,
                STR_ARG(r->status_text), r->protocol, STR_ARG(r->raw_url.href),
                r->redirected ? " (redirected)" : "", r->from_cache ? " (from cache)" : "");
        if (r->type == RESP_OPAQUE)
            fprintf(stderr, "(opaque to script)\n");
    }
    if (j->head) {
        printf("%d " STR_FMT "\n", r->status, STR_ARG(r->status_text));
        for (size_t i = 0; i < r->headers.n; i++)
            printf(STR_FMT ": " STR_FMT "\n", STR_ARG(r->headers.p[i].name),
                   STR_ARG(r->headers.p[i].value));
        printf("\n");
    }
}

/**
 * Count the body bytes and write them to the output unless quiet.
 * @param ud (void*)
 * @param d (Str)
 * @return (void)
 */
static void on_data(void* ud, Str d) {
    Job* j = ud;
    j->bytes += d.n;
    if (!j->quiet)
        fwrite(d.p, 1, d.n, j->out);
}

/**
 * Record the end of a fetch and print its error or its timing.
 * @param ud (void*)
 * @param err (const char*)
 * @return (void)
 */
static void on_done(void* ud, const char* err) {
    Job* j    = ud;
    j->done   = true;
    j->failed = err;
    if (err)
        fprintf(stderr, "fetch: " STR_FMT ": %s\n", STR_ARG(j->url), err);
    if (j->verbose)
        fprintf(stderr, STR_FMT ": %zu bytes in %.0f ms\n", STR_ARG(j->url), j->bytes,
                now_ms() - j->t0);
}

/**
 * Report the open WebSocket with -v and send the -d body.
 * @param ud (void*)
 * @param p (Str)
 * @param e (Str)
 * @return (void)
 */
static void ws_opened(void* ud, Str p, Str e) {
    Job* j = ud;
    if (j->verbose)
        fprintf(stderr, "open protocol=" STR_FMT " extensions=" STR_FMT "\n", STR_ARG(p),
                STR_ARG(e));
    if (j->body.n)
        ws_send(j->ws, j->body, false);
}

/**
 * Print a text message, or the size of a binary one.
 * @param ud (void*)
 * @param d (Str)
 * @param bin (bool)
 * @return (void)
 */
static void ws_message(void* ud, Str d, bool bin) {
    UNUSED(ud);
    if (bin)
        printf("(%zu binary bytes)\n", d.n);
    else
        printf(STR_FMT "\n", STR_ARG(d));
    fflush(stdout);
}

/**
 * Print the close code and reason and mark the job done.
 * @param ud (void*)
 * @param code (int)
 * @param why (Str)
 * @param clean (bool)
 * @return (void)
 */
static void ws_closed(void* ud, int code, Str why, bool clean) {
    Job* j = ud;
    fprintf(stderr, "closed %d " STR_FMT " clean=%d\n", code, STR_ARG(why), clean);
    j->done = true;
}

/**
 * Return the index of an option value; exits with 2 when it is unknown.
 * @param v (const char*)
 * @param names (const char* const*)
 * @param n (int)
 * @return (int)
 */
static int pick(const char* v, const char* const* names, int n) {
    for (int i = 0; i < n; i++)
        if (!strcmp(v, names[i]))
            return i;
    fprintf(stderr, "fetch: unknown value %s\n", v);
    exit(2);
}

/**
 * Run the event loop until every job is done.
 * @param n (Net*)
 * @param jobs (Job*)
 * @param count (size_t)
 * @return (void)
 */
static void spin(Net* n, Job* jobs, size_t count) {
    for (;;) {
        size_t left = 0;
        for (size_t i = 0; i < count; i++)
            left += !jobs[i].done;
        if (!left)
            return;
        os_bell_wait(net_fd(n), INFINITY);
        net_poll(n);
    }
}

typedef struct Cli {
    NetConfig cfg;
    NetFetch f;
    Headers h;
    bool verbose, head;
    Str dns;
    int times;
    FILE* out;
    VEC(Str) urls;
} Cli;

/**
 * Apply an option without a value; false when a is none.
 * @param c (Cli*)
 * @param a (const char*)
 * @return (bool)
 */
static bool flag_option(Cli* c, const char* a) {
    if (!strcmp(a, "-v"))
        c->verbose = true;
    else if (!strcmp(a, "-i"))
        c->head = true;
    else if (!strcmp(a, "-I")) {
        c->head     = true;
        c->f.method = S("HEAD");
    } else if (!strcmp(a, "-k"))
        c->cfg.insecure_test_mode = true;
    else
        return false;
    return true;
}

/**
 * Apply the option -o with value v: 0, or the exit code of the program when it cannot be used.
 * @param c (Cli*)
 * @param o (char)
 * @param v (const char*)
 * @return (int)
 */
static int value_option(Cli* c, char o, const char* v) {
    static const char *const modes[]         = {"navigate", "no-cors", "cors", "same-origin"},
                             *const caches[] = {"default",  "no-store", "reload",
                                                "no-cache", "force",    "only"};
    switch (o) {
    case 'X':
        c->f.method = str_c(v);
        break;
    case 'd':
        c->f.body = str_c(v);
        if (!c->f.method.n)
            c->f.method = S("POST");
        break;
    case 'o':
        if (!(c->out = fopen(v, "wb"))) {
            perror(v);
            return 1;
        }
        break;
    case 'p':
        c->cfg.profile_dir = v;
        break;
    case 'O':
        c->f.origin = str_c(v);
        break;
    case 'm':
        c->f.mode = (ReqMode)pick(v, modes, 4);
        break;
    case 'c':
        c->f.cache = (CacheMode)pick(v, caches, 6);
        break;
    case 'D':
        c->dns = str_c(v);
        break;
    case 'n':
        c->times = atoi(v);
        break;
    case 'H': {
        Str s           = str_c(v);
        ptrdiff_t colon = str_find_ch(s, ':');
        if (colon < 0) {
            fprintf(stderr, "fetch: bad header %s\n", v);
            return 2;
        }
        headers_add(&c->h, str_sub(s, 0, (size_t)colon),
                    str_trim(str_sub(s, (size_t)colon + 1, s.n)));
        break;
    }
    default:
        fprintf(stderr, "fetch: unknown option -%c\n", o);
        return 2;
    }
    return 0;
}

/**
 * Read the command line: 0, or the exit code of the program when it is wrong.
 * @param c (Cli*)
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
static int parse_args(Cli* c, int argc, char** argv) {
    for (int i = 1; i < argc; i++) {
        const char* a = argv[i];
        if (a[0] != '-' || !a[1]) {
            vec_push(&c->urls, str_c(a));
            continue;
        }
        if (flag_option(c, a))
            continue;
        const char* v = i + 1 < argc ? argv[++i] : NULL;
        if (!v || a[2]) {
            fprintf(stderr, "fetch: bad option %s\n", a);
            return 2;
        }
        int code = value_option(c, a[1], v);
        if (code)
            return code;
    }
    if (c->urls.n)
        return 0;
    fprintf(
        stderr,
        "usage: fetch [-v] [-i] [-I] [-X method] [-H header] [-d body] [-o file] "
        "[-p profile] [-O origin] [-m mode] [-c cache] [-n times] [-D name-server] [-k] url...\n");
    return 2;
}

/**
 * Fetch every URL once, in parallel, and wait for all; true when one failed.
 * @param n (Net*)
 * @param c (Cli*)
 * @param quiet (bool)
 * @return (bool)
 */
static bool fetch_all(Net* n, Cli* c, bool quiet) {
    Job* jobs   = xcalloc(c->urls.n, sizeof *jobs);
    bool failed = false;
    for (size_t i = 0; i < c->urls.n; i++) {
        Str url = c->urls.p[i];
        jobs[i] = (Job){.url     = url,
                        .verbose = c->verbose,
                        .head    = c->head,
                        .quiet   = quiet,
                        .out     = c->out,
                        .t0      = now_ms()};
        if (str_starts(url, S("ws:")) || str_starts(url, S("wss:"))) {
            WsCallbacks cb = {&jobs[i], ws_opened, ws_message, ws_closed, NULL};
            jobs[i].body   = c->f.body;
            jobs[i].ws     = ws_connect(n, url, NULL, 0, c->f.origin, &cb);
            continue;
        }
        c->f.url = url;
        net_fetch(n, &c->f,
                  &(NetCallbacks){
                      .ud = &jobs[i], .headers = on_headers, .data = on_data, .done = on_done});
    }
    spin(n, jobs, c->urls.n);
    for (size_t i = 0; i < c->urls.n; i++)
        failed |= jobs[i].failed;
    free(jobs);
    return failed;
}

/**
 * Fetch URLs in parallel through the browser's network stack, like a small curl.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    os_args(&argc, &argv);
    Cli c    = {.f = {.mode = MODE_NAVIGATE, .cred = CRED_INCLUDE}, .times = 1, .out = stdout};
    int code = parse_args(&c, argc, argv);
    if (code)
        return code;
    c.f.headers = &c.h;
    Net* n      = net_new(&c.cfg);
    net_set_dns(n, c.dns);
    bool failed = false;
    for (int t = 0; t < c.times; t++)
        failed |= fetch_all(n, &c, c.urls.n > 1 || t);
    net_free(n);
    headers_free(&c.h);
    vec_free(&c.urls);
    if (c.out != stdout)
        fclose(c.out);
    return failed;
}
