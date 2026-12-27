/**
 * Write a start tag. The arguments after name are attribute names (const char*), each followed by
 * its value (Str, escaped here); NULL ends them.
 * @param q (Rq*)
 * @param b (Buf*)
 * @param name (const char*)
 * @return (void)
 */
static void html_open(Rq* q, Buf* b, const char* name, ...) {
    va_list args;
    va_start(args, name);
    buf_printf(b, "<%s", name);
    for (const char* attr; (attr = va_arg(args, const char*));) {
        Str value = html_escape(q, va_arg(args, Str));
        buf_printf(b, " %s=\"" STR_FMT "\"", attr, STR_ARG(value));
    }
    buf_putc(b, '>');
    va_end(args);
}

/**
 * Write an end tag.
 * @param b (Buf*)
 * @param name (const char*)
 * @return (void)
 */
static void html_close(Buf* b, const char* name) { buf_printf(b, "</%s>", name); }

/**
 * Write an element that contains only text, and a line end.
 * @param q (Rq*)
 * @param b (Buf*)
 * @param name (const char*)
 * @param text (Str)
 * @return (void)
 */
static void html_text(Rq* q, Buf* b, const char* name, Str text) {
    html_open(q, b, name, NULL);
    buf_puts(b, html_escape(q, text));
    html_close(b, name);
    buf_putc(b, '\n');
}

/**
 * Write a script element that loads src, and a line end.
 * @param q (Rq*)
 * @param b (Buf*)
 * @param src (Str)
 * @param module (bool)
 * @return (void)
 */
static void html_script_src(Rq* q, Buf* b, Str src, bool module) {
    if (module)
        html_open(q, b, "script", "type", S("module"), "src", src, NULL);
    else
        html_open(q, b, "script", "src", src, NULL);
    html_close(b, "script");
    buf_putc(b, '\n');
}

/**
 * Write a script element with this text, and a line end.
 * @param q (Rq*)
 * @param b (Buf*)
 * @param code (Str)
 * @return (void)
 */
static void html_script(Rq* q, Buf* b, Str code) {
    html_open(q, b, "script", NULL);
    buf_putc(b, '\n');
    buf_puts(b, code);
    html_close(b, "script");
    buf_putc(b, '\n');
}

/**
 * Write the document type, and a line end.
 * @param b (Buf*)
 * @return (void)
 */
static void html_doctype(Buf* b) { buf_puts(b, S("<!doctype html>\n")); }

/**
 * Return a string literal.
 * @param q (Rq*)
 * @param s (Str)
 * @return (Str)
 */
static Str js_quote(Rq* q, Str s) {
    Buf b = {0};
    buf_putc(&b, '"');
    for (size_t i = 0; i < s.n; i++) {
        u8 c = (u8)s.p[i];
        if (c == '"' || c == '\\')
            buf_putc(&b, '\\');
        if (c < 32 || c == '<')
            buf_printf(&b, "\\x%02x", c);
        else
            buf_putc(&b, (char)c);
    }
    buf_putc(&b, '"');
    return take_buf(q, &b);
}

/**
 * Return a call of callee. second: another argument, or empty.
 * @param q (Rq*)
 * @param callee (Str)
 * @param first (Str)
 * @param second (Str)
 * @return (Str)
 */
static Str js_call_of(Rq* q, Str callee, Str first, Str second) {
    return CAT(q, callee, S("("), first, second.n ? S(", ") : S(""), second, S(")"));
}

/**
 * Return an object literal with one more member; object empty starts one.
 * @param q (Rq*)
 * @param object (Str)
 * @param name (Str)
 * @param value (Str)
 * @return (Str)
 */
static Str js_member(Rq* q, Str object, Str name, Str value) {
    Str head = object.n ? CAT(q, str_sub(object, 0, object.n - 1), S(", ")) : S("{");
    return CAT(q, head, name, S(": "), value, S("}"));
}

/**
 * Return a statement: an expression, assigned to target unless that is empty.
 * @param q (Rq*)
 * @param target (Str)
 * @param expression (Str)
 * @return (Str)
 */
static Str js_statement(Rq* q, Str target, Str expression) {
    return CAT(q, target, target.n ? S(" = ") : S(""), expression, S(";\n"));
}

/**
 * Return an import declaration.
 * @param q (Rq*)
 * @param url (Str)
 * @return (Str)
 */
static Str js_import(Rq* q, Str url) {
    return js_statement(q, S(""), CAT(q, S("import "), js_quote(q, url)));
}

/**
 * Return the statement that loads a script in a worker: an import in a module, else importScripts.
 * @param q (Rq*)
 * @param url (Str)
 * @param module (bool)
 * @return (Str)
 */
static Str js_load(Rq* q, Str url, bool module) {
    return module
               ? js_import(q, url)
               : js_statement(q, S(""), js_call_of(q, S("importScripts"), js_quote(q, url), S("")));
}

/**
 * Return a function without parameters whose body is one return statement.
 * @param q (Rq*)
 * @param value (bool)
 * @return (Str)
 */
static Str js_returning(Rq* q, bool value) {
    return CAT(q, js_call_of(q, S("function"), S(""), S("")), S(" { return "),
               value ? S("true") : S("false"), S("; }"));
}

/**
 * Return the statement that defines GLOBAL, by which tests ask where they run.
 * @param q (Rq*)
 * @param worker (bool)
 * @return (Str)
 */
static Str js_global_object(Rq* q, bool worker) {
    Str o = js_member(q, S(""), S("isWindow"), js_returning(q, !worker));
    o     = js_member(q, o, S("isWorker"), js_returning(q, worker));
    o     = js_member(q, o, S("isShadowRealm"), js_returning(q, false));
    return js_statement(q, S("self.GLOBAL"), o);
}

/**
 * Return the script that starts a dedicated or shared worker and collects its results.
 * @param q (Rq*)
 * @param interface (Str)
 * @param url (Str)
 * @param module (bool)
 * @return (Str)
 */
static Str js_worker_page(Rq* q, Str interface, Str url, bool module) {
    Str options = module ? js_member(q, S(""), S("type"), js_quote(q, S("module"))) : S("");
    Str worker  = js_call_of(q, CAT(q, S("new "), interface), js_quote(q, url), options);
    return js_statement(q, S(""), js_call_of(q, S("fetch_tests_from_worker"), worker, S("")));
}

/**
 * Return the script that registers a service worker anew, for a scope that matches no page, and
 * collects its results.
 * @param q (Rq*)
 * @param url (Str)
 * @param module (bool)
 * @return (Str)
 */
static Str js_service_worker_page(Rq* q, Str url, bool module) {
    Str scope = js_quote(q, S("does/not/exist")), container = S("navigator.serviceWorker.");
    Str options = js_member(q, S(""), S("scope"), scope);
    options     = js_member(q, options, S("updateViaCache"), js_quote(q, S("none")));
    options     = module ? js_member(q, options, S("type"), js_quote(q, S("module"))) : options;
    Str old     = js_call_of(q, CAT(q, S("await "), container, S("getRegistration")), scope, S(""));
    Str made =
        js_call_of(q, CAT(q, S("await "), container, S("register")), js_quote(q, url), options);
    Str parts =
        CAT(q, js_statement(q, S("let reg"), old),
            js_statement(q, S(""), S("if (reg) await reg.unregister()")),
            js_statement(q, S("reg"), made),
            js_statement(q, S(""),
                         js_call_of(q, S("fetch_tests_from_worker"), S("reg.installing"), S(""))));
    Str function =
        CAT(q, S("async "), js_call_of(q, S("function"), S(""), S("")), S(" {\n"), parts, S("}"));
    return js_statement(q, S(""),
                        js_call_of(q, js_call_of(q, S(""), function, S("")), S(""), S("")));
}

/**
 * Order file names bytewise, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int cmp_name(const void* a, const void* b) {
    return strcmp(*(char* const*)a, *(char* const*)b);
}

/**
 * Write one entry of a directory listing.
 * @param q (Rq*)
 * @param b (Buf*)
 * @param href (Str)
 * @param name (Str)
 * @param dir (bool)
 * @return (void)
 */
static void put_dir_entry(Rq* q, Buf* b, Str href, Str name, bool dir) {
    html_open(q, b, "li", "class", dir ? S("dir") : S("file"), NULL);
    html_open(q, b, "a", "href", href, NULL);
    buf_puts(b, html_escape(q, name));
    html_close(b, "a");
    html_close(b, "li");
    buf_putc(b, '\n');
}

/**
 * Answer with the list of files in a directory; without the final slash, redirect to it.
 * @param q (Rq*)
 * @param full (const char*)
 * @return (void)
 */
static void serve_dir(Rq* q, const char* full) {
    if (!str_ends(q->path, S("/"))) {
        q->status = 301;
        SET("Location", CAT(q, q->url, S("/")));
        return;
    }
    DIR* d       = opendir(full);
    VEC(char*) v = {0};
    Buf b        = {0};
    if (!d)
        fail(q, 404, "");
    for (struct dirent* e; (e = readdir(d));)
        if (e->d_name[0] != '.') {
            char* z = str_dupz(str_c(e->d_name));
            vec_push(&v, z);
        }
    closedir(d);
    qsort(v.p, v.n, sizeof *v.p, cmp_name);
    Str title = CAT(q, S("Directory listing for "), q->path);
    html_doctype(&b);
    html_open(q, &b, "meta", "name", S("viewport"), "content", S("width=device-width"), NULL);
    buf_putc(&b, '\n');
    html_text(q, &b, "title", title);
    html_text(q, &b, "h1", title);
    html_open(q, &b, "ul", NULL);
    buf_putc(&b, '\n');
    if (q->path.n > 1)
        put_dir_entry(q, &b, S("../"), S(".."), true);
    for (size_t i = 0; i < v.n; i++) {
        struct stat st;
        char p[PATH_MAX];
        snprintf(p, sizeof p, "%s/%s", full, v.p[i]);
        bool dir = !stat(p, &st) && S_ISDIR(st.st_mode);
        Buf u    = {0};
        url_percent_encode(str_c(v.p[i]), "component", &u);
        if (dir)
            buf_putc(&u, '/');
        put_dir_entry(q, &b, buf_str(&u), str_c(v.p[i]), dir);
        buf_free(&u);
        free(v.p[i]);
    }
    vec_free(&v);
    html_close(&b, "ul");
    buf_putc(&b, '\n');
    SETL("Content-Type", "text/html");
    body(q, take_buf(q, &b));
}

typedef struct Wrapper {
    const char *suffix, *src;
    const char* global;

    enum {
        WR_HTML,
        WR_WINDOW_MODULE,
        WR_WORKER,
        WR_SHARED,
        WR_SERVICE,
        WR_CLASSIC_JS,
        WR_MODULE_JS
    } kind;

    const char* target;
    bool module;
} Wrapper;

static const Wrapper wpt_wrappers[] = {
    {".any.html", ".any.js", "window", WR_HTML, ".any.js", false},
    {".any.window-module.html", ".any.js", "window-module", WR_WINDOW_MODULE, ".any.js", true},
    {".any.worker.html", ".any.js", "dedicatedworker", WR_WORKER, ".any.worker.js", false},
    {".any.worker-module.html", ".any.js", "dedicatedworker-module", WR_WORKER,
     ".any.worker-module.js", true},
    {".any.sharedworker.html", ".any.js", "sharedworker", WR_SHARED, ".any.worker.js", false},
    {".any.sharedworker-module.html", ".any.js", "sharedworker-module", WR_SHARED,
     ".any.worker-module.js", true},
    {".any.serviceworker.html", ".any.js", "serviceworker", WR_SERVICE, ".any.worker.js", false},
    {".any.serviceworker-module.html", ".any.js", "serviceworker-module", WR_SERVICE,
     ".any.worker-module.js", true},
    {".any.worker.js", ".any.js", "*", WR_CLASSIC_JS, ".any.js", false},
    {".any.worker-module.js", ".any.js", "*", WR_MODULE_JS, ".any.js", true},
    {".window.html", ".window.js", NULL, WR_HTML, ".window.js", false},
    {".worker.html", ".worker.js", NULL, WR_WORKER, ".worker.js", false},
};

/**
 * Take the next "// META: key=value" line at the top of a script; the first other line ends them.
 * @param src (Str*)
 * @param key (Str*)
 * @param val (Str*)
 * @return (bool)
 */
static bool meta_next(Str* src, Str* key, Str* val) {
    Str line;
    cut(*src, S("\n"), &line, src);
    if (!str_starts(line, S("//")))
        return false;
    line = str_sub(line, 2, line.n);
    while (line.n && ch_ws((u8)line.p[0]))
        line = str_sub(line, 1, line.n);
    if (!str_starts(line, S("META:")))
        return false;
    line = str_trim(str_sub(line, 5, line.n));
    cut(line, S("="), key, val);
    return true;
}

/**
 * Tell whether a META global list (or the default, when empty) includes this scope. "worker" and
 * "*" stand for every classic worker.
 * @param list (Str)
 * @param want (Str)
 * @return (bool)
 */
static bool meta_global_has(Str list, Str want) {
    if (!list.n)
        list = S("window,dedicatedworker");
    while (list.n) {
        Str g;
        cut(list, S(","), &g, &list);
        g            = str_trim(g);
        bool classic = str_eq(g, S("dedicatedworker")) || str_eq(g, S("sharedworker")) ||
                       str_eq(g, S("serviceworker"));
        if (str_eq(g, want))
            return true;
        if (str_eq(g, S("worker")) &&
            (str_eq(want, S("dedicatedworker")) || str_eq(want, S("sharedworker")) ||
             str_eq(want, S("serviceworker")) || str_eq(want, S("*"))))
            return true;
        if (str_eq(want, S("*")) && (classic || str_ends(g, S("worker-module"))))
            return true;
    }
    return false;
}

typedef struct WrapperMeta {
    Str global, head, scripts;
} WrapperMeta;

/**
 * Read the META lines of a source for this kind of wrapper.
 * @param q (Rq*)
 * @param w (const Wrapper*)
 * @param src (Str)
 * @return (WrapperMeta)
 */
static WrapperMeta wrapper_meta(Rq* q, const Wrapper* w, Str src) {
    WrapperMeta m = {.global = S("")};
    bool module = w->kind == WR_MODULE_JS, js = module || w->kind == WR_CLASSIC_JS;
    bool window = w->kind == WR_HTML || w->kind == WR_WINDOW_MODULE;
    Buf head = {0}, scripts = {0};
    for (Str key, val; meta_next(&src, &key, &val);) {
        if (str_eq(key, S("global")))
            m.global = val;
        else if (str_eq(key, S("timeout")) && str_eq(val, S("long")) && !js) {
            html_open(q, &head, "meta", "name", S("timeout"), "content", S("long"), NULL);
            buf_putc(&head, '\n');
        } else if (str_eq(key, S("title")) && js)
            buf_puts(&head, js_statement(q, S("self.META_TITLE"), js_quote(q, val)));
        else if (str_eq(key, S("title")))
            html_text(q, &head, "title", val);
        else if (str_eq(key, S("script")) && js)
            buf_puts(&scripts, js_load(q, val, module));
        else if (str_eq(key, S("script")) && window)
            html_script_src(q, &scripts, val, false);
    }
    m.head    = take_buf(q, &head);
    m.scripts = take_buf(q, &scripts);
    return m;
}

/**
 * Return the script that runs in the worker: the harness, the META scripts, then the test itself.
 * @param q (Rq*)
 * @param m (const WrapperMeta*)
 * @param url (Str)
 * @param module (bool)
 * @return (Str)
 */
static Str wrapper_script(Rq* q, const WrapperMeta* m, Str url, bool module) {
    return CAT(q, m->head, js_global_object(q, true),
               js_load(q, S("/resources/testharness.js"), module), m->scripts,
               js_load(q, url, module),
               js_statement(q, S(""), js_call_of(q, S("done"), S(""), S(""))));
}

/**
 * Return the page that runs the test, or starts the worker that does.
 * @param q (Rq*)
 * @param w (const Wrapper*)
 * @param m (const WrapperMeta*)
 * @param url (Str)
 * @return (Str)
 */
static Str wrapper_page(Rq* q, const Wrapper* w, const WrapperMeta* m, Str url) {
    Buf b       = {0};
    bool window = w->kind == WR_HTML || w->kind == WR_WINDOW_MODULE;
    html_doctype(&b);
    html_open(q, &b, "meta", "charset", S("utf-8"), NULL);
    buf_putc(&b, '\n');
    buf_puts(&b, m->head);
    if (w->global && window)
        html_script(q, &b, js_global_object(q, false));
    html_script_src(q, &b, S("/resources/testharness.js"), false);
    html_script_src(q, &b, S("/resources/testharnessreport.js"), false);
    buf_puts(&b, m->scripts);
    html_open(q, &b, "div", "id", S("log"), NULL);
    html_close(&b, "div");
    buf_putc(&b, '\n');
    if (window)
        html_script_src(q, &b, url, w->module);
    else if (w->kind == WR_SERVICE)
        html_script(q, &b, js_service_worker_page(q, url, w->module));
    else
        html_script(q, &b,
                    js_worker_page(q, w->kind == WR_SHARED ? S("SharedWorker") : S("Worker"), url,
                                   w->module));
    return take_buf(q, &b);
}

/**
 * Answer a request for a generated page or worker script. false: the path is none.
 * @param q (Rq*)
 * @return (bool)
 */
static bool serve_wrapper(Rq* q) {
    const Wrapper* w = NULL;
    char full[PATH_MAX];
    for (size_t i = 0; i < ARRAY_LEN(wpt_wrappers) && !w; i++)
        if (str_ends(q->dpath, str_c(wpt_wrappers[i].suffix)))
            w = &wpt_wrappers[i];
    if (!w)
        return false;
    if (fs_path(q->s, q->dpath, full))
        return false;
    Str file = CAT(q, str_sub(q->dpath, 0, q->dpath.n - strlen(w->suffix)), STR(w->src));
    Str src  = try_file(q, file);
    if (!src.p)
        fail(q, 404, "");
    WrapperMeta m = wrapper_meta(q, w, src);
    if (w->global && !meta_global_has(m.global, str_c(w->global)))
        fail(q, 404, "This test cannot be loaded in this scope");
    Str url =
        CAT(q, str_sub(q->path, 0, q->path.n - MIN(q->path.n, strlen(w->suffix))), STR(w->target));
    bool js = w->kind == WR_CLASSIC_JS || w->kind == WR_MODULE_JS;
    Str out = js ? wrapper_script(q, &m, url, w->kind == WR_MODULE_JS)
                 : wrapper_page(q, w, &m, q->query.n ? CAT(q, url, S("?"), q->query) : url);
    ADD("Content-Type", js ? S("text/javascript") : S("text/html"));
    body(q, out);
    load_headers(q, file, true);
    run_pipes(q, file);
    return true;
}
