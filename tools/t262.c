#include "js_host.h"
#include "t262_agent.h"
#include <dirent.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define ROOT "third_party/test262/"

enum { R_NONE, R_PASS, R_FAIL, R_SKIP, R_CRASH, R_TIMEOUT };

typedef struct Result {
    u8 status;
    char msg[191];
} Result;

typedef struct Worker {
    pid_t pid;
    int test;
    f64 since;
} Worker;

typedef struct Shared {
    int next;
    Worker w[64];
    Result r[];
} Shared;

static VEC(char*) tests;
static Shared* sh;
static f64 limit_ms  = 10000;
static size_t mem_mb = 1024;
static bool run_all;

static const char* const unshipped[] = {
    "import-defer",
    "source-phase-imports",
    "source-phase-imports-module-source",
    "decorators",
    "import-text",
    "import-bytes",
    "ShadowRealm",
    "immutable-arraybuffer",
    "nonextensible-applies-to-private",
    "Iterator.zip",
    "joint-iteration",
    "Error.captureStackTrace",
    "iterator-chunking",
    "tail-call-optimization",
    "await-dictionary",
    "iterator-includes",
    "Iterator.prototype.join",
    "error-stack-accessor",
};

enum { F_ONLY_STRICT = 1, F_NO_STRICT = 2, F_MODULE = 4, F_RAW = 8, F_ASYNC = 16, F_NO_BLOCK = 32 };

typedef struct Meta {
    int flags;
    VEC(Str) includes;
    VEC(Str) features;
    Str neg_phase, neg_type;
} Meta;

/**
 * Return the line that starts at *i and move *i to the next one.
 * @param s (Str)
 * @param i (size_t*)
 * @return (Str)
 */
static Str line_at(Str s, size_t* i) {
    size_t a = *i, b = a;
    while (b < s.n && s.p[b] != '\n' && s.p[b] != '\r')
        b++;
    *i = b + 1 + (b + 1 < s.n && s.p[b] == '\r' && s.p[b + 1] == '\n');
    return str_sub(s, a, b);
}

/**
 * Record one value of a frontmatter key: an include, a feature or a flag.
 * @param m (Meta*)
 * @param key (Str)
 * @param v (Str)
 * @return (void)
 */
static void meta_item(Meta* m, Str key, Str v) {
    v = str_trim(v);
    if (!v.n)
        return;
    if (str_eq(key, S("includes")))
        vec_push(&m->includes, v);
    else if (str_eq(key, S("features")))
        vec_push(&m->features, v);
    else if (str_eq(key, S("flags"))) {
        static const struct {
            const char* n;
            int f;
        } fl[] = {{"onlyStrict", F_ONLY_STRICT},
                  {"noStrict", F_NO_STRICT},
                  {"module", F_MODULE},
                  {"raw", F_RAW},
                  {"async", F_ASYNC},
                  {"CanBlockIsFalse", F_NO_BLOCK}};

        for (size_t i = 0; i < ARRAY_LEN(fl); i++)
            if (str_eq(v, str_c(fl[i].n)))
                m->flags |= fl[i].f;
    }
}

/**
 * Parse the frontmatter of a test; free the lists, whose strings borrow from src.
 * @param src (Str)
 * @return (Meta)
 */
static Meta parse_meta(Str src) {
    Meta m      = {0};
    ptrdiff_t a = str_find(src, S("/*---")), b = str_find(src, S("---*/"));
    if (a < 0 || b < a)
        return m;
    Str y = str_sub(src, (size_t)a + 5, (size_t)b), key = {0};
    for (size_t i = 0; i < y.n;) {
        Str l = line_at(y, &i), t = str_trim(l);
        if (!t.n)
            continue;
        if (str_starts(t, S("- "))) {
            meta_item(&m, key, str_sub(t, 2, t.n));
            continue;
        }
        ptrdiff_t c = str_find_ch(t, ':');
        if (c < 0)
            continue;
        Str k = str_sub(t, 0, (size_t)c), v = str_trim(str_sub(t, (size_t)c + 1, t.n));
        if (!ch_ws(l.p[0]))
            key = k;
        else if (str_eq(key, S("negative"))) {
            if (str_eq(k, S("phase")))
                m.neg_phase = v;
            else if (str_eq(k, S("type")))
                m.neg_type = v;
            continue;
        } else
            continue;
        if (v.n && v.p[0] == '[') {
            v = str_sub(v, 1, v.n - (v.p[v.n - 1] == ']'));
            for (;;) {
                ptrdiff_t q = str_find_ch(v, ',');
                meta_item(&m, key, q < 0 ? v : str_sub(v, 0, (size_t)q));
                if (q < 0)
                    break;
                v = str_sub(v, (size_t)q + 1, v.n);
            }
        }
    }
    return m;
}

static char async_msg[191];
static int async_state;

/**
 * Take the messages of doneprintHandle.js: print() of the test host.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue print_(JSCall* c) {
    Arena a = {0};
    Str s   = js_to_str(c->cx, js_argn(c, 0), &a);
    if (js_has_exception(c->cx))
        return JS_EXCEPTION;
    if (str_eq(s, S("Test262:AsyncTestComplete"))) {
        if (!async_state)
            async_state = 1;
    } else if (str_starts(s, S("Test262:AsyncTestFailure:"))) {
        async_state = 2;
        snprintf(async_msg, sizeof async_msg, STR_FMT, STR_ARG(str_sub(s, 25, s.n)));
    }
    arena_free(&a);
    return JS_UNDEFINED;
}

static JSValue make_262(JSContext* cx);

/**
 * Return the $262 object of a new realm: $262.createRealm().
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue create_realm(JSCall* c) { return make_262(js_context_new(js_runtime(c->cx))); }

/**
 * Run a script in the realm the function belongs to: $262.evalScript().
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue eval_script(JSCall* c) {
    JSContext* cx = js_function_realm(c->cx, c->callee);
    Arena a       = {0};
    Str s         = js_to_str(cx, js_argn(c, 0), &a);
    JSValue r     = js_has_exception(cx) ? JS_EXCEPTION : js_eval(cx, s, S("evalScript"), 1, 0);
    arena_free(&a);
    return r;
}

/**
 * Detach an ArrayBuffer: $262.detachArrayBuffer().
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue detach(JSCall* c) {
    js_detach_arraybuffer(c->cx, js_argn(c, 0));
    return js_has_exception(c->cx) ? JS_EXCEPTION : JS_NULL;
}

/**
 * Collect garbage: $262.gc().
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue gc(JSCall* c) {
    js_gc(js_runtime(c->cx));
    return JS_UNDEFINED;
}

/**
 * Return null, as calling $262.IsHTMLDDA must.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue dda_call(JSCall* c) { return JS_NULL; }

static const JSClassDef dda = {
    .name = "HTMLAllCollection", .call = dda_call, .is_undetectable = true};
static u32 dda_class;

/**
 * Create $262 and print() in a realm and return the $262 object.
 * @param cx (JSContext*)
 * @return (JSValue)
 */
static JSValue make_262(JSContext* cx) {
    JSValue o = js_object(cx), g = js_global(cx);
    static const JSPropDef fns[] = {
        JS_METHOD("createRealm", create_realm, 0, 0), JS_METHOD("evalScript", eval_script, 1, 0),
        JS_METHOD("detachArrayBuffer", detach, 1, 0), JS_METHOD("gc", gc, 0, 0)};
    js_define_props(cx, o, fns, ARRAY_LEN(fns));
    js_set(cx, o, S("global"), g);
    js_set(cx, o, S("agent"), ag_object(cx));
    js_set(cx, o, S("IsHTMLDDA"),
           js_object_class(cx, dda_class, NULL,
                           js_get(cx, js_get(cx, g, S("Object")), S("prototype"))));
    js_define(cx, g, S("$262"), o, JS_WC);
    js_define(cx, g, S("print"), js_function(cx, S("print"), print_, 1, 0, NULL), JS_WC);
    return o;
}

/**
 * Return the text of a harness file, read once per process; NULL when missing.
 * @param name (Str)
 * @return (const Buf*)
 */
static const Buf* harness(Str name) {
    static Map files;
    Buf* b = map_get(&files, name);
    if (b)
        return b;
    char path[512];
    snprintf(path, sizeof path, ROOT "harness/" STR_FMT, STR_ARG(name));
    b = xcalloc(1, sizeof *b);
    if (!file_read(path, b)) {
        free(b);
        return NULL;
    }
    map_set(&files, name, b);
    return b;
}

/**
 * Describe an exception: its constructor's name, and its text with the place in the test.
 * @param cx (JSContext*)
 * @param e (JSValue)
 * @param type (char*)
 * @param tn (size_t)
 * @param msg (char*)
 * @param mn (size_t)
 * @return (void)
 */
static void describe(JSContext* cx, JSValue e, char* type, size_t tn, char* msg, size_t mn) {
    Arena a   = {0};
    JSValue c = js_is_object(e) ? js_get(cx, e, S("constructor")) : JS_UNDEFINED;
    if (js_is_object(c))
        c = js_get(cx, c, S("name"));
    Str n = js_is_string(c) ? js_to_str(cx, c, &a) : S("");
    snprintf(type, tn, STR_FMT, STR_ARG(n));
    if (js_has_exception(cx))
        js_take_exception(cx);
    Str s = js_to_str(cx, e, &a);
    if (js_has_exception(cx))
        js_take_exception(cx);
    JSValue st = js_is_error(e) ? js_get(cx, e, S("stack")) : JS_UNDEFINED;
    Str loc    = js_is_string(st) ? js_to_str(cx, st, &a) : S("");
    if (js_has_exception(cx))
        js_take_exception(cx);
    ptrdiff_t at = str_find(loc, S("test262/test/"));
    if (at >= 0) {
        loc          = str_sub(loc, (size_t)at, loc.n);
        ptrdiff_t c1 = str_find_ch(loc, ':'), nl = str_find_ch(loc, '\n');
        if (nl >= 0)
            loc = str_sub(loc, 0, (size_t)nl);
        if (c1 >= 0)
            loc = str_sub(loc, (size_t)c1, loc.n);
    } else
        loc = S("");
    snprintf(msg, mn, STR_FMT "%s" STR_FMT, STR_ARG(s), loc.n ? "  @" : "", STR_ARG(loc));
    for (char* p = msg; *p; p++)
        if (*p == '\n' || *p == '\r')
            *p = ' ';
    arena_free(&a);
}

/**
 * Evaluate the harness files a test needs; false with the reason in msg when one fails.
 * @param cx (JSContext*)
 * @param m (const Meta*)
 * @param msg (char*)
 * @param mn (size_t)
 * @return (bool)
 */
static bool load_harness(JSContext* cx, const Meta* m, char* msg, size_t mn) {
    const Str base[] = {S("assert.js"), S("sta.js"), S("doneprintHandle.js")};
    size_t nbase     = m->flags & F_ASYNC ? 3 : 2;
    for (size_t i = 0; i < nbase + m->includes.n; i++) {
        Str n        = i < nbase ? base[i] : m->includes.p[i - nbase];
        const Buf* h = harness(n);
        if (!h) {
            snprintf(msg, mn, "missing harness file " STR_FMT, STR_ARG(n));
            return false;
        }
        char hp[256], type[64] = "", text[191] = "";
        snprintf(hp, sizeof hp, "harness/" STR_FMT, STR_ARG(n));
        if (js_is_exception(js_eval(cx, buf_str(h), str_c(hp), 1, 0))) {
            describe(cx, js_take_exception(cx), type, sizeof type, text, sizeof text);
            snprintf(msg, mn, "harness %s: %s", hp, text);
            return false;
        }
    }
    return true;
}

/**
 * Load and evaluate a module test; a rejected or unsettled evaluation is thrown.
 * @param cx (JSContext*)
 * @param path (const char*)
 * @param async (bool)
 * @param phase (const char**)
 * @return (JSValue)
 */
static JSValue eval_module(JSContext* cx, const char* path, bool async, const char** phase) {
    JSValue r = js_host_load(cx, path, S("")), e;
    if (js_is_exception(r)) {
        *phase = "parse";
        return r;
    }
    r = js_module_evaluate(cx, r);
    js_run_jobs(js_runtime(cx));
    if (js_is_exception(r))
        return r;
    int state = js_promise_state(r, &e);
    if (state == 2)
        return js_throw(cx, e);
    if (state == 0 && !async)
        return js_throw(cx, js_string(cx, S("module evaluation never finished")));
    return r;
}

/**
 * Evaluate a script test, with a "use strict" directive in front when strict.
 * @param cx (JSContext*)
 * @param path (const char*)
 * @param src (Str)
 * @param strict (bool)
 * @return (JSValue)
 */
static JSValue eval_test(JSContext* cx, const char* path, Str src, bool strict) {
    Buf b = {0};
    if (strict)
        buf_puts(&b, S("\"use strict\";\n"));
    buf_puts(&b, src);
    JSValue r = js_eval(cx, buf_str(&b), str_c(path), strict ? 0 : 1, 0);
    buf_free(&b);
    return r;
}

/**
 * Run a test in its own context up to the end of its jobs; false with the reason in msg.
 * @param cx (JSContext*)
 * @param path (const char*)
 * @param src (Str)
 * @param m (const Meta*)
 * @param strict (bool)
 * @param msg (char*)
 * @param mn (size_t)
 * @return (bool)
 */
static bool run_in(JSContext* cx, const char* path, Str src, const Meta* m, bool strict, char* msg,
                   size_t mn) {
    bool async = m->flags & F_ASYNC;
    if (!(m->flags & F_RAW) && !load_harness(cx, m, msg, mn))
        return false;
    const char* phase = "runtime";
    char type[64] = "", text[191] = "";
    JSValue r  = m->flags & F_MODULE ? eval_module(cx, path, async, &phase)
                                     : eval_test(cx, path, src, strict);
    bool threw = js_is_exception(r);
    if (threw)
        describe(cx, js_take_exception(cx), type, sizeof type, text, sizeof text);
    if (async)
        ag_run_jobs(js_runtime(cx), &async_state);
    else
        js_run_jobs(js_runtime(cx));
    if (m->neg_type.n) {
        bool early = !str_eq(m->neg_phase, S("runtime"));
        if (threw && str_eq(str_c(type), m->neg_type) && !(early && strstr(text, "@:")))
            return true;
        snprintf(msg, mn, "expected " STR_FMT " " STR_FMT ", got %s", STR_ARG(m->neg_phase),
                 STR_ARG(m->neg_type), threw ? text : "no error");
        return false;
    }
    if (threw)
        snprintf(msg, mn, "%s: %s", phase, text);
    else if (async && async_state != 1)
        snprintf(msg, mn, "async: %s", async_state ? async_msg : "$DONE was never called");
    else
        return true;
    return false;
}

/**
 * Run a test in a new runtime; false when it misbehaves, with the reason in msg.
 * @param path (const char*)
 * @param src (Str)
 * @param m (const Meta*)
 * @param strict (bool)
 * @param msg (char*)
 * @param mn (size_t)
 * @return (bool)
 */
static bool run_once(const char* path, Str src, const Meta* m, bool strict, char* msg, size_t mn) {
    JSRuntime* rt                  = js_runtime_new();
    static const JSHostHooks hooks = {.import_dynamic = js_host_import,
                                      .import_meta    = js_host_meta};
    js_set_host_hooks(rt, &hooks);
    js_set_memory_limit(rt, mem_mb << 20);
    dda_class = js_new_class(rt, &dda);
    js_set_can_block(rt, !(m->flags & F_NO_BLOCK));
    js_set_wake(rt, ag_wake, &main_agent);
    JSContext* cx = js_context_new(rt);
    make_262(cx);
    if (m->flags & F_ASYNC)
        js_define(cx, js_global(cx), S("setTimeout"),
                  js_function(cx, S("setTimeout"), ag_set_timeout, 2, 0, NULL), JS_WC);
    async_state = 0;
    bool ok     = run_in(cx, path, src, m, strict, msg, mn);
    ag_reset(rt);
    js_host_reset(rt);
    js_runtime_free(rt);
    return ok;
}

/**
 * Run a test in the modes its flags ask for and store the result.
 * @param i (int)
 * @return (void)
 */
static void run_test(int i) {
    Result* res = &sh->r[i];
    Buf src     = {0};
    if (!file_read(tests.p[i], &src)) {
        snprintf(res->msg, sizeof res->msg, "cannot read");
        res->status = R_FAIL;
        return;
    }
    Meta m      = parse_meta(buf_str(&src));
    res->status = R_NONE;
    for (size_t k = 0; !run_all && k < m.features.n; k++)
        for (size_t j = 0; j < ARRAY_LEN(unshipped); j++)
            if (str_eq(m.features.p[k], str_c(unshipped[j]))) {
                res->status = R_SKIP;
                snprintf(res->msg, sizeof res->msg, "feature %s", unshipped[j]);
                goto done;
            }
    bool ok       = true;
    char msg[191] = "", why[160] = "";
    if (m.flags & (F_MODULE | F_RAW | F_NO_STRICT))
        ok = run_once(tests.p[i], buf_str(&src), &m, false, msg, sizeof msg);
    else {
        if (!(m.flags & F_ONLY_STRICT))
            ok = run_once(tests.p[i], buf_str(&src), &m, false, msg, sizeof msg);
        if (ok && !run_once(tests.p[i], buf_str(&src), &m, true, why, sizeof why)) {
            ok = false;
            snprintf(msg, sizeof msg, "strict: %s", why);
        }
    }
    if (!ok)
        memcpy(res->msg, msg, sizeof res->msg);
    res->status = ok ? R_PASS : R_FAIL;
done:
    vec_free(&m.includes);
    vec_free(&m.features);
    buf_free(&src);
}

/**
 * Run tests from the shared counter until none is left, then exit.
 * @param w (Worker*)
 * @return (void)
 */
static _Noreturn void work(Worker* w) {
    for (;;) {
        int i = __atomic_fetch_add(&sh->next, 1, __ATOMIC_RELAXED);
        if (i >= (int)tests.n)
            break;
        w->since = now_ms();
        w->test  = i;
        run_test(i);
        w->test = -1;
    }
    _exit(0);
}

/**
 * Fork a worker for this slot.
 * @param w (Worker*)
 * @return (void)
 */
static void spawn(Worker* w) {
    w->test = -1;
    fflush(NULL);
    pid_t p = fork();
    if (!p)
        work(w);
    w->pid = p;
}

/**
 * Order C strings bytewise, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int cmp_str(const void* a, const void* b) {
    return strcmp(*(char* const*)a, *(char* const*)b);
}

/**
 * Append the test files at or below a path to tests.
 * @param path (const char*)
 * @return (void)
 */
static void collect(const char* path) {
    struct stat st;
    if (stat(path, &st)) {
        fprintf(stderr, "t262: no such path: %s\n", path);
        return;
    }
    if (!S_ISDIR(st.st_mode)) {
        if (str_ends(str_c(path), S(".js")) && !strstr(path, "_FIXTURE"))
            vec_push(&tests, str_dupz(str_c(path)));
        return;
    }
    DIR* d = opendir(path);
    for (struct dirent* e; d && (e = readdir(d));) {
        if (e->d_name[0] == '.')
            continue;
        char sub[1024];
        snprintf(sub, sizeof sub, "%s/%s", path, e->d_name);
        collect(sub);
    }
    if (d)
        closedir(d);
}

/**
 * Return the group of a test: language/expressions for test/language/expressions/x/y.js.
 * @param path (const char*)
 * @return (Str)
 */
static Str group_of(const char* path) {
    const char* p = strstr(path, "test262/test/");
    p             = p ? p + 13 : path;
    const char *a = strchr(p, '/'), *b = a ? strchr(a + 1, '/') : NULL;
    return str_n(p, b ? (size_t)(b - p) : a ? (size_t)(a - p) : strlen(p));
}

typedef struct Cli {
    int jobs;
    bool verbose, show_skips;
    const char* fail_path;
    const char* all_path;
} Cli;

/**
 * Read the command line and collect the test files, sorted, in tests.
 * @param c (Cli*)
 * @param argc (int)
 * @param argv (char**)
 * @return (void)
 */
static void parse_args(Cli* c, int argc, char** argv) {
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-j") && i + 1 < argc) {
            int n   = atoi(argv[++i]);
            c->jobs = CLAMP(n, 1, 64);
        } else if (!strcmp(argv[i], "-f") && i + 1 < argc)
            c->fail_path = argv[++i];
        else if (!strcmp(argv[i], "-a") && i + 1 < argc)
            c->all_path = argv[++i];
        else if (!strcmp(argv[i], "-t") && i + 1 < argc)
            limit_ms = atof(argv[++i]) * 1000;
        else if (!strcmp(argv[i], "--mem") && i + 1 < argc)
            mem_mb = (size_t)atoi(argv[++i]);
        else if (!strcmp(argv[i], "-v"))
            c->verbose = true;
        else if (!strcmp(argv[i], "-s"))
            c->show_skips = true;
        else if (!strcmp(argv[i], "--all"))
            run_all = true;
        else {
            char p[1024];
            snprintf(p, sizeof p, "%s%s", access(argv[i], F_OK) ? ROOT "test/" : "", argv[i]);
            size_t n = strlen(p);
            while (n > 1 && p[n - 1] == '/')
                p[--n] = 0;
            collect(p);
        }
    }
    if (tests.n)
        qsort(tests.p, tests.n, sizeof *tests.p, cmp_str);
}

/**
 * Reap w if it ended or kill it over the time limit, and replace it after a crash; true when it
 * ended.
 * @param w (Worker*)
 * @param live (int*)
 * @return (bool)
 */
static bool watch_worker(Worker* w, int* live) {
    int st, t = w->test;
    if (waitpid(w->pid, &st, WNOHANG) == w->pid) {
        t = w->test;
        if (WIFEXITED(st) && WEXITSTATUS(st) == 0) {
            w->pid = 0;
            --*live;
            return true;
        }
        if (t >= 0 && sh->r[t].status != R_TIMEOUT) {
            sh->r[t].status = R_CRASH;
            snprintf(sh->r[t].msg, sizeof sh->r[t].msg, "crashed: signal %d exit %d",
                     WIFSIGNALED(st) ? WTERMSIG(st) : 0, WIFEXITED(st) ? WEXITSTATUS(st) : 0);
        }
        spawn(w);
        return true;
    }
    if (t >= 0 && now_ms() - w->since > limit_ms && w->test == t) {
        sh->r[t].status = R_TIMEOUT;
        snprintf(sh->r[t].msg, sizeof sh->r[t].msg, "timed out");
        kill(w->pid, SIGKILL);
    }
    return false;
}

/**
 * Run all tests in worker processes that share sh, and return when the last one has ended.
 * @param jobs (int)
 * @return (void)
 */
static void run_workers(int jobs) {
    for (int i = 0; i < jobs; i++)
        spawn(&sh->w[i]);
    for (int live = jobs; live;) {
        bool idle = true;
        for (int i = 0; i < jobs; i++)
            if (sh->w[i].pid && watch_worker(&sh->w[i], &live))
                idle = false;
        if (idle)
            usleep(5000);
    }
}

/**
 * Print the pass rate of a group and its other counts, then clear them for the next one.
 * @param name (Str)
 * @param grp (int[6])
 * @return (void)
 */
static void end_group(Str name, int grp[6]) {
    int run = grp[R_PASS] + grp[R_FAIL] + grp[R_CRASH] + grp[R_TIMEOUT];
    printf("%-46.*s %6d/%-6d %6.2f%%", STR_ARG(name), grp[R_PASS], run,
           run ? 100.0 * grp[R_PASS] / run : 100);
    if (grp[R_SKIP])
        printf("  skip %d", grp[R_SKIP]);
    if (grp[R_CRASH])
        printf("  CRASH %d", grp[R_CRASH]);
    if (grp[R_TIMEOUT])
        printf("  TIMEOUT %d", grp[R_TIMEOUT]);
    putchar('\n');
    memset(grp, 0, 6 * sizeof *grp);
}

/**
 * Print the results by group, list the failures where asked for, and count them in total.
 * @param c (const Cli*)
 * @param total (int[6])
 * @return (void)
 */
static void report(const Cli* c, int total[6]) {
    static const char* const word[] = {"NONE", "PASS", "FAIL", "SKIP", "CRASH", "TIMEOUT"};
    FILE* ff                        = c->fail_path ? fopen(c->fail_path, "w") : NULL;
    FILE* all                       = c->all_path ? fopen(c->all_path, "w") : NULL;
    int grp[6]                      = {0};
    for (size_t i = 0; i < tests.n; i++) {
        Result* r = &sh->r[i];
        if (r->status == R_NONE) {
            r->status = R_CRASH;
            snprintf(r->msg, sizeof r->msg, "never ran");
        }
        total[r->status]++;
        grp[r->status]++;
        const char* p = strstr(tests.p[i], "test262/test/");
        p             = p ? p + 13 : tests.p[i];
        if (all)
            fprintf(all, "%s %s\n", word[r->status], p);
        if (r->status != R_PASS && r->status != R_SKIP) {
            if (ff)
                fprintf(ff, "%s %s: %s\n", word[r->status], p, r->msg);
            if (c->verbose)
                printf("%s %s: %s\n", word[r->status], p, r->msg);
        } else if (r->status == R_SKIP && c->show_skips)
            printf("SKIP %s: %s\n", p, r->msg);
        if (i + 1 == tests.n || !str_eq(group_of(tests.p[i]), group_of(tests.p[i + 1])))
            end_group(group_of(tests.p[i]), grp);
    }
    if (ff)
        fclose(ff);
    if (all)
        fclose(all);
}

/**
 * Run test262 tests in parallel processes and print the results per directory.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    Cli c = {.jobs = 4};
    parse_args(&c, argc, argv);
    if (!tests.n) {
        fprintf(stderr, "usage: t262 [-j N] [-f FAILURES] [-a ALL] [-v] [-s] [-t SECONDS] [--mem "
                        "MB] [--all] path...\n");
        return 2;
    }
    size_t size = sizeof(Shared) + tests.n * sizeof(Result);
    sh          = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_ANON | MAP_SHARED, -1, 0);
    if (sh == MAP_FAILED)
        panic("mmap failed");
    f64 t0 = now_ms();
    run_workers(c.jobs);
    int total[6] = {0};
    report(&c, total);
    int run = total[R_PASS] + total[R_FAIL] + total[R_CRASH] + total[R_TIMEOUT];
    printf("total: %d passed of %d run (%.2f%%), %d failed, %d crashed, %d timed out, %d skipped, "
           "%.1f s\n",
           total[R_PASS], run, run ? 100.0 * total[R_PASS] / run : 100, total[R_FAIL],
           total[R_CRASH], total[R_TIMEOUT], total[R_SKIP], (now_ms() - t0) / 1000);
    return total[R_PASS] == run ? 0 : 1;
}
