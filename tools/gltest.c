#include "engine.h"
#include "image.h"
#include "media.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

void plat_media_init(void);

typedef VEC(Str) Strs;

typedef struct Options {
    const char *root, *png, *one;
    bool webgl2, webgpu, verbose;
    int jobs, port;
    f64 seconds;
    Strs names;
} Options;

typedef struct Job {
    pid_t pid;
    int fd;
    size_t test;
    f64 begun;
    Buf out;
} Job;

static Options opts = {.jobs = 4, .seconds = 60};

/**
 * Return the content type for the end of a name.
 * @param path (Str)
 * @return (const char*)
 */
static const char* type_of(Str path) {
    static const char* const rows[][2] = {
        {".html", "text/html"},    {".js", "text/javascript"},   {".css", "text/css"},
        {".png", "image/png"},     {".jpg", "image/jpeg"},       {".gif", "image/gif"},
        {".svg", "image/svg+xml"}, {".mp4", "video/mp4"},        {".webm", "video/webm"},
        {".webp", "image/webp"},   {".json", "application/json"}};
    for (size_t i = 0; i < ARRAY_LEN(rows); i++)
        if (str_ends(path, str_c(rows[i][0])))
            return rows[i][1];
    return "text/plain";
}

/**
 * Write everything.
 * @param fd (int)
 * @param p (const char*)
 * @param n (size_t)
 * @return (bool)
 */
static bool write_all(int fd, const char* p, size_t n) {
    while (n) {
        const ssize_t k = write(fd, p, n);
        if (k <= 0)
            return false;
        p += k;
        n -= (size_t)k;
    }
    return true;
}

static const char host_page[] =
    "<!doctype html><style>*{margin:0;border:0}</style><script>"
    "RESULTS = {pass: 0, fail: 0}; webglTestHarness = {"
    "reportResults: (u, ok, text) => { RESULTS[ok ? 'pass' : 'fail']++;"
    " if (!ok) { const p = document.body.appendChild(document.createElement('p'));"
    " p.innerHTML = '<span class=fail></span>'; p.append(text); } },"
    "notifyFinished: () => { _didNotifyFinishedToHarness = true; }};"
    "onload = () => { const f = document.createElement('iframe'); f.width = 800; f.height = 600;"
    " f.src = location.hash.slice(1); document.body.prepend(f); }</script><body>";

static const char gpu_page[] =
    "<!doctype html><body><script>RESULTS = {pass: 0, fail: 0, skip: 0};"
    "say = t => { const p = document.body.appendChild(document.createElement('p'));"
    " p.innerHTML = '<span class=fail></span>'; p.append(t); };"
    "onunhandledrejection = e => { RESULTS.fail++; say(String(e.reason && e.reason.stack ||"
    " e.reason)); };</script><script type=module>"
    "import {DefaultTestFileLoader} from '/out/common/internal/file_loader.js';"
    "import {Logger} from '/out/common/internal/logging/logger.js';"
    "import {parseQuery} from '/out/common/internal/query/parseQuery.js';"
    "try { const q = decodeURIComponent(location.hash.slice(1));"
    "const cases = await new DefaultTestFileLoader().loadCases(parseQuery(q));"
    "const log = new Logger(); for (const c of cases) {"
    " const [rec, res] = log.record(c.query.toString()); await c.run(rec, []);"
    " const s = res.status; RESULTS[s == 'skip' ? 'skip' : s == 'fail' ? 'fail' : 'pass']++;"
    " if (s == 'fail') { const t = c.query.toString() + '\\n' +"
    " (res.logs || []).map(l => l.toJSON()).join('\\n'); console.warn(t); say(t); } }"
    "} catch (e) { RESULTS.fail++; say(String(e && e.stack || e)); }"
    "window._didNotifyFinishedToHarness = true;</script></body>";

/**
 * Answer the requests of one connection.
 * @param arg (void*)
 * @return (void*)
 */
static void* serve_one(void* arg) {
    const int fd = (int)(intptr_t)arg;
    char in[8192];
    size_t have = 0;
    for (;;) {
        const ssize_t k = read(fd, in + have, sizeof in - 1 - have);
        if (k <= 0)
            break;
        have += (size_t)k;
        in[have] = 0;
        if (!strstr(in, "\r\n\r\n"))
            continue;
        char path[4096], full[8192];
        Buf body = {0}, head = {0};
        const bool get            = sscanf(in, "GET %4095s", path) == 1;
        path[strcspn(path, "?#")] = 0;
        snprintf(full, sizeof full, "%s%s", opts.root, path);
        const bool host = get && !strcmp(path, "/host");
        if (host)
            buf_puts(&body, str_c(opts.webgpu ? gpu_page : host_page));
        const bool ok = host || (get && !strstr(path, "..") && file_read(full, &body));
        buf_printf(&head,
                   "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
                   "Access-Control-Allow-Origin: *\r\n\r\n",
                   ok ? "200 OK" : "404 Not Found", host ? "text/html" : type_of(str_c(path)),
                   body.n);
        const bool sent = write_all(fd, head.p, head.n) && write_all(fd, body.p, body.n);
        buf_free(&head);
        buf_free(&body);
        have = 0;
        if (!sent)
            break;
    }
    close(fd);
    return NULL;
}

/**
 * Take connections for ever.
 * @param arg (void*)
 * @return (void*)
 */
static void* serve(void* arg) {
    const int s = (int)(intptr_t)arg;
    for (;;) {
        pthread_t t;
        const int fd = accept(s, NULL, NULL);
        if (fd < 0)
            continue;
        if (pthread_create(&t, NULL, serve_one, (void*)(intptr_t)fd))
            close(fd);
        else
            pthread_detach(t);
    }
    return NULL;
}

/**
 * Start the server on a free port, which is returned.
 * @return (int)
 */
static int start_server(void) {
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t n          = sizeof a;
    pthread_t t;
    const int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0 || bind(s, (struct sockaddr*)&a, n) || listen(s, 128) ||
        getsockname(s, (struct sockaddr*)&a, &n) || fcntl(s, F_SETFD, FD_CLOEXEC) ||
        pthread_create(&t, NULL, serve, (void*)(intptr_t)s))
        panic("no server: %s", strerror(errno));
    return ntohs(a.sin_port);
}

/**
 * Print what the console says when that is wanted.
 * @param ud (void*)
 * @param level (int)
 * @param text (Str)
 * @param file (Str)
 * @param line (int)
 * @return (void)
 */
static void on_console(void* ud, int level, Str text, Str file, int line) {
    if (opts.verbose && level >= 1)
        fprintf(stderr, "console: " STR_FMT "\n", STR_ARG(str_cut(text, 1200)));
}

/**
 * Load one test and print "passed failed finished", then the first texts of what failed.
 * @param url (const char*)
 * @return (int)
 */
static int run_one(const char* url) {
    static const char ask[] =
        "(typeof RESULTS == 'object' ? RESULTS.pass + ' ' + RESULTS.fail : '0 0') + ' ' + "
        "(window._didNotifyFinishedToHarness ? 1 : 0)";
    static const char why[] =
        "Array.from(document.querySelectorAll('.fail')).slice(0, 12).map(e => "
        "(e.parentNode.textContent || '').slice(0, 300)).join('\\n')";
    plat_media_init();
    media_set_silent(true);
    web_use_webgpu(true);
    Browser* b      = browser_new(&(BrowserConfig){.insecure_test_mode = true});
    Page* p         = page_new(b, &(PageHost){.console = on_console}, 800, 600, 1);
    const f64 until = now_ms() + opts.seconds * 1000;
    Buf r           = {0};
    page_navigate(p, str_c(url));
    do {
        for (const f64 next = now_ms() + 200; now_ms() < next;)
            if (page_step(p, 50) || page_next_wake(p) > now_ms())
                usleep(2000);
        r.n = 0;
        page_eval(p, str_c(ask), &r);
    } while (now_ms() < until && !(r.n && r.p[r.n - 1] == '1'));
    printf(STR_FMT "\n", STR_ARG(buf_str(&r)));
    r.n = 0;
    page_eval(p, str_c(why), &r);
    printf(STR_FMT "\n", STR_ARG(buf_str(&r)));
    fflush(stdout);
    if (opts.png) {
        Surface* s = surface_new(800, 600);
        Buf png    = {0};
        page_paint(p, s);
        if (!png_encode(s, &png) || !file_write(opts.png, buf_str(&png)))
            fprintf(stderr, "cannot write %s\n", opts.png);
    }
    _exit(0);
}

/**
 * Tell whether a line of a list is for this version, and return where its name begins.
 * @param line (Str)
 * @param name (Str*)
 * @return (bool)
 */
static bool for_version(Str line, Str* name) {
    bool ok = true;
    while (str_starts(line, S("--"))) {
        const ptrdiff_t a = str_find_ch(line, ' ');
        if (a < 0)
            return false;
        const Str option = str_sub(line, 0, (size_t)a);
        line             = str_trim(str_sub(line, (size_t)a, line.n));
        if (str_eq(option, S("--slow")))
            continue;
        const ptrdiff_t b = str_find_ch(line, ' ');
        if (b < 0)
            return false;
        const bool two = line.p[0] >= '2';
        if (str_eq(option, S("--min-version")))
            ok &= opts.webgl2 || !two;
        else
            ok &= !(opts.webgl2 && !two);
        line = str_trim(str_sub(line, (size_t)b, line.n));
    }
    *name = line;
    return ok;
}

/**
 * Add the tests of a list, and of those it names.
 * @param dir (Str)
 * @param file (Str)
 * @param out (Strs*)
 * @param mem (Arena*)
 * @return (void)
 */
static void read_list(Str dir, Str file, Strs* out, Arena* mem) {
    Buf text = {0};
    const Str path =
        arena_printf(mem, "%s/" STR_FMT STR_FMT, opts.root, STR_ARG(dir), STR_ARG(file));
    if (!file_read(path.p, &text))
        return;
    Str all = buf_str(&text), name;
    while (all.n) {
        const ptrdiff_t e = str_find_ch(all, '\n');
        const Str line    = str_trim(str_sub(all, 0, e < 0 ? all.n : (size_t)e));
        all               = str_sub(all, e < 0 ? all.n : (size_t)e + 1, all.n);
        if (!line.n || str_starts(line, S("//")) || line.p[0] == '#' || !for_version(line, &name))
            continue;
        ptrdiff_t slash = (ptrdiff_t)name.n - 1;
        while (slash >= 0 && name.p[slash] != '/')
            slash--;
        if (str_ends(name, S(".txt")))
            read_list(arena_printf(mem, STR_FMT STR_FMT, STR_ARG(dir),
                                   STR_ARG(str_sub(name, 0, (size_t)(slash + 1)))),
                      str_sub(name, (size_t)(slash + 1), name.n), out, mem);
        else
            vec_push(out, arena_printf(mem, STR_FMT STR_FMT, STR_ARG(dir), STR_ARG(name)));
    }
    buf_free(&text);
}

/**
 * Add the files that the list of the WebGPU tests names, each as a query for all in it.
 * @param out (Strs*)
 * @param mem (Arena*)
 * @return (void)
 */
static void read_listing(Strs* out, Arena* mem) {
    static const char mark[] = "\"file\": [";
    Buf text                 = {0};
    if (!file_read(arena_printf(mem, "%s/out/webgpu/listing.js", opts.root).p, &text))
        return;
    Str all = buf_str(&text);
    for (ptrdiff_t at; (at = str_find(all, str_n(mark, sizeof mark - 1))) >= 0;) {
        all                 = str_sub(all, (size_t)at + sizeof mark - 1, all.n);
        const ptrdiff_t end = str_find_ch(all, ']'), stop = str_find_ch(all, '}');
        if (end < 0 || stop < 0)
            break;
        const Str names = str_sub(all, 0, (size_t)end), rest = str_sub(all, 0, (size_t)stop);
        Buf b = {0};
        buf_puts(&b, S("webgpu:"));
        for (size_t i = 0; i < names.n; i++)
            if (!ch_ws(names.p[i]) && names.p[i] != '"')
                buf_putc(&b, names.p[i]);
        buf_puts(&b, S(":*"));
        if (str_find(rest, S("\"readme\"")) < 0)
            vec_push(out, arena_str(mem, buf_str(&b)));
        buf_free(&b);
    }
    buf_free(&text);
}

/**
 * Tell whether a test was asked for.
 * @param test (Str)
 * @return (bool)
 */
static bool wanted(Str test) {
    bool any = !opts.names.n;
    for (size_t i = 0; i < opts.names.n; i++)
        any |= str_find(test, opts.names.p[i]) >= 0;
    return any;
}

/**
 * Start a process for a test.
 * @param j (Job*)
 * @param self (char*)
 * @param test (Str)
 * @param at (size_t)
 * @return (void)
 */
static void start(Job* j, char* self, Str test, size_t at) {
    int ends[2];
    char url[4096], seconds[32];
    snprintf(url, sizeof url, "--one=http://127.0.0.1:%d/%s" STR_FMT "?webglVersion=%d", opts.port,
             str_starts(test, S("conformance/more/")) ? "host#/" : "", STR_ARG(test),
             opts.webgl2 ? 2 : 1);
    if (opts.webgpu)
        snprintf(url, sizeof url, "--one=http://127.0.0.1:%d/host#" STR_FMT, opts.port,
                 STR_ARG(test));
    snprintf(seconds, sizeof seconds, "%g", opts.seconds);
    if (pipe(ends))
        panic("pipe");
    fflush(stdout);
    j->pid = fork();
    if (!j->pid) {
        dup2(ends[1], 1);
        close(ends[0]);
        close(ends[1]);
        execv(self, (char*[]){self, url, "-t", seconds, opts.verbose ? "-v" : "-j", "1",
                              opts.png ? "-p" : NULL, (char*)opts.png, NULL});
        _exit(127);
    }
    close(ends[1]);
    j->fd    = ends[0];
    j->test  = at;
    j->begun = now_ms();
    j->out.n = 0;
}

typedef struct Totals {
    int files, good, pass, fail;
} Totals;

/**
 * Take the result of a process that has ended.
 * @param j (Job*)
 * @param test (Str)
 * @param t (Totals*)
 * @return (void)
 */
static void finish(Job* j, Str test, Totals* t) {
    int status, pass = 0, fail = 0, done = 0;
    close(j->fd);
    kill(j->pid, SIGKILL);
    waitpid(j->pid, &status, 0);
    buf_putc(&j->out, 0);
    j->out.n--;
    const int got   = j->out.n ? sscanf(j->out.p, "%d %d %d", &pass, &fail, &done) : 0;
    const bool good = got == 3 && done && !fail && pass;
    t->files++;
    t->good += good;
    t->pass += pass;
    t->fail += fail;
    printf("%s %5d %4d %5.1fs " STR_FMT "\n",
           good       ? "ok     "
           : got != 3 ? "CRASH  "
           : !done    ? "TIMEOUT"
           : !fail    ? "EMPTY  "
                      : "FAIL   ",
           pass, fail, (now_ms() - j->begun) / 1000, STR_ARG(test));
    const char* more = j->out.n ? strchr(j->out.p, '\n') : NULL;
    if (opts.verbose && !good && more && more[1] > ' ')
        printf("%s\n", more + 1);
    fflush(stdout);
    j->pid = 0;
}

/**
 * Run all tests, some side by side.
 * @param self (char*)
 * @param tests (const Strs*)
 * @param t (Totals*)
 * @return (void)
 */
static void run_all(char* self, const Strs* tests, Totals* t) {
    Job* jobs   = xcalloc((size_t)opts.jobs, sizeof *jobs);
    size_t next = 0;
    int busy    = 0;
    while (next < tests->n || busy) {
        struct pollfd p[64];
        int at[64], n = 0;
        for (int i = 0; i < opts.jobs; i++) {
            if (!jobs[i].pid && next < tests->n) {
                start(&jobs[i], self, tests->p[next], next);
                next++;
                busy++;
            }
            if (jobs[i].pid) {
                at[n]  = i;
                p[n++] = (struct pollfd){.fd = jobs[i].fd, .events = POLLIN};
            }
        }
        poll(p, (nfds_t)n, 500);
        for (int k = 0; k < n; k++) {
            Job* j = &jobs[at[k]];
            char piece[4096];
            const bool late = now_ms() - j->begun > (opts.seconds + 20) * 1000;
            const ssize_t r = p[k].revents ? read(j->fd, piece, sizeof piece) : -1;
            if (r > 0)
                buf_put(&j->out, piece, (size_t)r);
            if (r == 0 || late) {
                finish(j, tests->p[j->test], t);
                busy--;
            }
        }
    }
    free(jobs);
}

/**
 * Read the options.
 * @param argc (int)
 * @param argv (char**)
 * @return (void)
 */
static void read_options(int argc, char** argv) {
    for (int i = 1; i < argc; i++) {
        const char* a = argv[i];
        if (!strcmp(a, "-2"))
            opts.webgl2 = true;
        else if (!strcmp(a, "-g"))
            opts.webgpu = true;
        else if (!strcmp(a, "-v"))
            opts.verbose = true;
        else if (!strncmp(a, "--one=", 6))
            opts.one = a + 6;
        else if (a[0] != '-' && !(opts.one && a[0] == '1'))
            vec_push(&opts.names, str_c(a));
        else if (i + 1 < argc && !strcmp(a, "-j"))
            opts.jobs = atoi(argv[++i]);
        else if (i + 1 < argc && !strcmp(a, "-t"))
            opts.seconds = atof(argv[++i]);
        else if (i + 1 < argc && !strcmp(a, "-r"))
            opts.root = argv[++i];
        else if (i + 1 < argc && !strcmp(a, "-p"))
            opts.png = argv[++i];
    }
}

/**
 * Run the tests that were asked for.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    Arena mem  = {0};
    Strs lists = {0}, tests = {0};
    Totals t = {0};
    signal(SIGPIPE, SIG_IGN);
    read_options(argc, argv);
    opts.jobs = CLAMP(opts.jobs, 1, 32);
    if (opts.one)
        return run_one(opts.one);
    if (!opts.root) {
        fprintf(stderr,
                "usage: gltest [-2] [-g] [-j N] [-t SECONDS] [-v] [-p PNG] -r ROOT [NAME...]\n");
        return 2;
    }
    if (opts.webgpu)
        read_listing(&lists, &mem);
    else
        read_list(S(""), S("00_test_list.txt"), &lists, &mem);
    for (size_t i = 0; i < lists.n; i++)
        if (wanted(lists.p[i]))
            vec_push(&tests, lists.p[i]);
    for (size_t i = 0; opts.webgpu && !tests.n && i < opts.names.n; i++)
        vec_push(&tests, opts.names.p[i]);
    opts.port = start_server();
    run_all(argv[0], &tests, &t);
    printf("%d of %d files, %d of %d checks\n", t.good, t.files, t.pass, t.pass + t.fail);
    return 0;
}
