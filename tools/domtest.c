#include "../tests/web/fake_page.h"
#include <dirent.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <poll.h>
#include <unistd.h>

static bool verbose, show_console, shim;
static bool done;
static int out_fd = 1;
static int npass, nfail;

/**
 * Write "kind a -- b" as one line to the result pipe, texts cut and newlines flattened.
 * @param kind (const char*)
 * @param a (Str)
 * @param b (Str)
 * @return (void)
 */
static void put_line(const char* kind, Str a, Str b) {
    Buf o = {0};
    buf_puts(&o, str_c(kind));
    buf_putc(&o, ' ');
    for (size_t i = 0; i < a.n && i < 300; i++)
        buf_putc(&o, a.p[i] == '\n' ? ' ' : a.p[i]);
    if (b.n)
        buf_puts(&o, S(" -- "));
    for (size_t i = 0; i < b.n && i < 400; i++)
        buf_putc(&o, b.p[i] == '\n' ? ' ' : b.p[i]);
    buf_putc(&o, '\n');
    if (write(out_fd, o.p, o.n) < 0) {
    }
    buf_free(&o);
}

/**
 * Return a property as a string in the arena, "" when it is missing or throws.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param k (const char*)
 * @param a (Arena*)
 * @return (Str)
 */
static Str get_str(JSContext* cx, JSValue o, const char* k, Arena* a) {
    JSValue v = js_get(cx, o, str_c(k));
    if (js_is_nullish(v) || js_is_exception(v))
        return S("");
    return js_to_str(cx, v, a);
}

/**
 * Count the subtests testharness.js reports and print the failures.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue report(JSCall* c) {
    JSContext* cx = c->cx;
    Arena a       = {0};
    JSValue tests = js_argn(c, 0), st = js_argn(c, 1);
    i32 hs = 0;
    js_to_i32(cx, js_get(cx, st, S("status")), &hs);
    if (hs)
        put_line("HARNESS",
                 hs == 1   ? S("ERROR")
                 : hs == 2 ? S("TIMEOUT")
                           : S("PRECONDITION"),
                 get_str(cx, st, "message", &a));
    for (i64 i = 0, n = js_length(cx, tests); i < n; i++) {
        JSValue t = js_get_index(cx, tests, (u32)i);
        i32 s     = 1;
        js_to_i32(cx, js_get(cx, t, S("status")), &s);
        if (s == 0)
            npass++;
        else {
            nfail++;
            if (verbose)
                put_line(s == 2   ? "TIMEOUT"
                         : s == 3 ? "NOTRUN"
                                  : "FAIL",
                         get_str(cx, t, "name", &a), get_str(cx, t, "message", &a));
        }
    }
    done = true;
    arena_free(&a);
    return JS_UNDEFINED;
}

/**
 * Collect garbage, as the global gc() of the test page.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue gc(JSCall* c) {
    js_gc(js_runtime(c->cx));
    return JS_UNDEFINED;
}

/**
 * Install the test globals in a new page.
 * @param p (Page*)
 * @return (void)
 */
static void setup(Page* p) {
    JSContext* cx = web_context(p->web);
    js_set(cx, js_global(cx), S("gc"), js_function(cx, S("gc"), gc, 0, 0, NULL));
    if (shim)
        web_run_script(
            p->web,
            S("if (!('style' in HTMLElement.prototype)) { const m = new WeakMap(); "
              "Object.defineProperty(Element.prototype, 'style', {configurable: true, get() { if "
              "(!m.has(this)) m.set(this, {}); return m.get(this); }, set(v) { }}); }"),
            S("shim"), 1, NULL);
    if (!p->parent)
        js_set(web_context(p->web), js_global(web_context(p->web)), S("__report"),
               js_function(web_context(p->web), S("__report"), report, 2, 0, NULL));
}

/**
 * Print a console message when -c is given.
 * @param p (Page*)
 * @param level (int)
 * @param text (Str)
 * @return (void)
 */
static void on_console(Page* p, int level, Str text) {
    if (show_console)
        put_line(level == 3 ? "console.error" : "console", text, S(""));
}

static f64 deadline;

/**
 * Tell the engine to stop script once the deadline has passed.
 * @param ud (void*)
 * @return (bool)
 */
static bool interrupted(void* ud) { return now_ms() > deadline; }

/**
 * Run one test file in the child process, write its results to the pipe and exit.
 * @param root (const char*)
 * @param path (Str)
 * @param ms (f64)
 * @return (void)
 */
static void run_one(const char* root, Str path, f64 ms) {
    setrlimit(RLIMIT_CORE, &(struct rlimit){0, 0});
    alarm((unsigned)(ms / 1000) + 3);
    deadline      = now_ms() + ms;
    JSRuntime* rt = js_runtime_new();
    js_set_memory_limit(rt, (size_t)1 << 30);
    js_set_interrupt(rt, interrupted, NULL);
    Page* p    = fake_page(rt, root, NULL, NULL);
    p->setup   = setup;
    p->console = on_console;
    Buf url    = {0};
    buf_puts(&url, S(FAKE_HOST "/"));
    if (str_ends(path, S(".js"))) {
        buf_puts(&url, str_sub(path, 0, path.n - 2));
        buf_puts(&url, S("html"));
    } else
        buf_puts(&url, path);
    fake_load(p, buf_str(&url));
    bool in_time = fake_run(p, deadline - now_ms(), &done);
    if (!done)
        put_line("HARNESS", in_time ? S("STUCK") : S("TIMEOUT"), S("no result"));
    char tmp[64];
    snprintf(tmp, sizeof tmp, "%d %d", npass, nfail);
    put_line("TOTAL", str_c(tmp), S(""));
    fake_free(p);
    js_gc(rt);
    js_runtime_free(rt);
    _exit(0);
}

typedef VEC(char*) Paths;

/**
 * Tell whether a file is a testharness.js test.
 * @param full (const char*)
 * @param name (Str)
 * @return (bool)
 */
static bool wanted(const char* full, Str name) {
    if (str_ends(name, S(".window.js")) || str_ends(name, S(".any.js")))
        return true;
    if (!(str_ends(name, S(".html")) || str_ends(name, S(".htm")) || str_ends(name, S(".xhtml")) ||
          str_ends(name, S(".svg")) || str_ends(name, S(".xht"))))
        return false;
    Buf b   = {0};
    bool ok = file_read(full, &b) && str_find(buf_str(&b), S("testharness.js")) >= 0;
    buf_free(&b);
    return ok;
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
 * Append the test files at or below a path under the WPT root, sorted per directory.
 * @param root (const char*)
 * @param path (const char*)
 * @param out (Paths*)
 * @return (void)
 */
static void collect(const char* root, const char* path, Paths* out) {
    char full[4096];
    struct stat st;
    snprintf(full, sizeof full, "%s/%s", root, path);
    if (stat(full, &st)) {
        fprintf(stderr, "domtest: no %s\n", full);
        return;
    }
    if (!S_ISDIR(st.st_mode)) {
        if (wanted(full, str_c(path)))
            vec_push(out, str_dupz(str_c(path)));
        return;
    }
    DIR* d      = opendir(full);
    Paths names = {0};
    for (struct dirent* e; d && (e = readdir(d));)
        if (e->d_name[0] != '.' && strcmp(e->d_name, "support") && strcmp(e->d_name, "resources"))
            vec_push(&names, str_dupz(str_c(e->d_name)));
    if (d)
        closedir(d);
    if (names.n)
        qsort(names.p, names.n, sizeof *names.p, by_name);
    for (size_t i = 0; i < names.n; i++) {
        char sub[2048];
        snprintf(sub, sizeof sub, "%s/%s", path, names.p[i]);
        struct stat s2;
        snprintf(full, sizeof full, "%s/%s", root, sub);
        if (!stat(full, &s2) && (S_ISDIR(s2.st_mode) || wanted(full, str_c(sub)))) {
            if (S_ISDIR(s2.st_mode))
                collect(root, sub, out);
            else
                vec_push(out, str_dupz(str_c(sub)));
        }
        free(names.p[i]);
    }
    vec_free(&names);
}

typedef struct Job {
    pid_t pid;
    int fd;
    size_t file;
    Buf out;
    f64 start;
} Job;

typedef struct Cli {
    const char* root;
    int jobs;
    f64 ms;
    Paths files;
} Cli;

typedef struct Totals {
    int pass, fail, bad, clean;
} Totals;

/**
 * Read the command line and collect the test files; false when an option is unknown.
 * @param c (Cli*)
 * @param argc (int)
 * @param argv (char**)
 * @return (bool)
 */
static bool parse_args(Cli* c, int argc, char** argv) {
    int i = 1;
    for (; i < argc && argv[i][0] == '-'; i++) {
        if (!strcmp(argv[i], "-v"))
            verbose = true;
        else if (!strcmp(argv[i], "-c"))
            show_console = true;
        else if (!strcmp(argv[i], "-s"))
            shim = true;
        else if (!strcmp(argv[i], "-j") && i + 1 < argc) {
            int n   = atoi(argv[++i]);
            c->jobs = CLAMP(n, 1, 4);
        } else if (!strcmp(argv[i], "-t") && i + 1 < argc)
            c->ms = atof(argv[++i]);
        else if (!strcmp(argv[i], "-r") && i + 1 < argc)
            c->root = argv[++i];
        else {
            fprintf(stderr, "usage: domtest [-v] [-c] [-s] [-j n] [-t ms] [-r root] path...\n");
            return false;
        }
    }
    for (; i < argc; i++)
        collect(c->root, argv[i], &c->files);
    return true;
}

/**
 * Fork a process that runs the given file and writes its results to a pipe; false on failure.
 * @param c (const Cli*)
 * @param file (size_t)
 * @param run (Job*)
 * @return (bool)
 */
static bool start_file(const Cli* c, size_t file, Job* run) {
    int fd[2];
    if (pipe(fd))
        return false;
    fflush(stdout);
    pid_t pid = fork();
    if (!pid) {
        close(fd[0]);
        out_fd = fd[1];
        run_one(c->root, str_c(c->files.p[file]), c->ms);
    }
    close(fd[1]);
    *run = (Job){.pid = pid, .fd = fd[0], .file = file, .start = now_ms()};
    return true;
}

/**
 * Reap a run whose pipe has ended, print its results and add them to the totals; frees its text.
 * @param c (const Cli*)
 * @param run (Job*)
 * @param t (Totals*)
 * @return (void)
 */
static void finish_file(const Cli* c, Job* run, Totals* t) {
    int st = 0;
    close(run->fd);
    waitpid(run->pid, &st, 0);
    buf_putc(&run->out, 0);
    char* tot = strstr(run->out.p, "TOTAL ");
    int p = 0, f = 0;
    if (tot && sscanf(tot, "TOTAL %d %d", &p, &f) == 2)
        *tot = 0;
    char note[64] = "";
    if (WIFSIGNALED(st))
        snprintf(note, sizeof note, WTERMSIG(st) == SIGALRM ? " KILLED" : " CRASH (signal %d)",
                 WTERMSIG(st));
    else if (WEXITSTATUS(st))
        snprintf(note, sizeof note, " CRASH (exit %d)", WEXITSTATUS(st));
    char* h      = strstr(run->out.p, "HARNESS ");
    bool harness = h || note[0];
    t->pass += p;
    t->fail += f;
    t->bad += harness;
    t->clean += !f && !harness && p;
    printf("%s %d/%d%s%s\n", c->files.p[run->file], p, p + f, note, h ? " HARNESS" : "");
    if (verbose || show_console || note[0])
        printf("%s", run->out.p);
    else if (h)
        printf("%.*s\n", (int)strcspn(h, "\n"), h);
    fflush(stdout);
    buf_free(&run->out);
    *run = (Job){0};
}

/**
 * Run WPT DOM tests in child processes and print subtest totals; exit 1 on any failure.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    Cli c = {.root = "third_party/wpt", .jobs = 1, .ms = 10000};
    if (!parse_args(&c, argc, argv))
        return 2;
    Totals t    = {0};
    Job run[4]  = {0};
    size_t next = 0;
    int live    = 0;
    while (next < c.files.n || live) {
        for (int k = 0; k < c.jobs && next < c.files.n; k++)
            if (!run[k].pid) {
                if (!start_file(&c, next++, &run[k]))
                    return 1;
                live++;
            }
        struct pollfd pf[4];
        for (int k = 0; k < c.jobs; k++)
            pf[k] = (struct pollfd){.fd = run[k].pid ? run[k].fd : -1, .events = POLLIN};
        poll(pf, (nfds_t)c.jobs, 1000);
        for (int k = 0; k < c.jobs; k++)
            if (run[k].pid && pf[k].revents) {
                char buf[65536];
                ssize_t n = read(run[k].fd, buf, sizeof buf);
                if (n > 0) {
                    buf_put(&run[k].out, buf, (size_t)n);
                    continue;
                }
                finish_file(&c, &run[k], &t);
                live--;
            }
    }
    printf("== %zu files: %d subtests passed, %d failed; %d files clean, %d with harness errors, "
           "crashes or timeouts\n",
           c.files.n, t.pass, t.fail, t.clean, t.bad);
    for (size_t k = 0; k < c.files.n; k++)
        free(c.files.p[k]);
    vec_free(&c.files);
    return t.fail || t.bad;
}
