/**
 * Set the headers of a script that is not to be cached.
 * @param q (Rq*)
 * @return (void)
 */
static void sw_script(Rq* q) {
    SETL("Cache-Control", "no-cache, must-revalidate");
    SETL("Pragma", "no-cache");
    SETL("Content-Type", "application/javascript");
}

/**
 * Return text that is another one for each request.
 * @param q (Rq*)
 * @return (Str)
 */
static Str sw_fresh(Rq* q) {
    return arena_printf(&q->a, "%.6f %.9f", wall_ms() / 1000, arc4random_uniform(1000000) / 1e6);
}

/**
 * Add the CORS headers that the query asks for.
 * @param q (Rq*)
 * @return (void)
 */
static void sw_cors(Rq* q) {
    Str rest = ARG("ACAOrigin"), one;
    while (rest.p && cut(rest, S(","), &one, &rest))
        ADD("Access-Control-Allow-Origin", one);
    if (rest.p)
        ADD("Access-Control-Allow-Origin", rest);
    if (HAS("ACAHeaders"))
        ADD("Access-Control-Allow-Headers", ARG("ACAHeaders"));
    if (HAS("ACAMethods"))
        ADD("Access-Control-Allow-Methods", ARG("ACAMethods"));
    if (HAS("ACACredentials"))
        ADD("Access-Control-Allow-Credentials", ARG("ACACredentials"));
    if (HAS("ACEHeaders"))
        ADD("Access-Control-Expose-Headers", ARG("ACEHeaders"));
}

H(h_sw_direct) {
    if (str_find(q->query, S("server_slow")) >= 0)
        nap(q, 0.2);
    CTYPE("text/plain");
    if (str_find(q->query, S("server_no_content")) >= 0)
        q->status = 204;
    else if (str_find(q->query, S("server_not_found")) >= 0) {
        q->status = 404;
        BODYL("Not Found");
        return;
    }
    body(q, CAT(q, S("Network with "), q->method, S(" request")));
}

H(h_sw_redirect) {
    q->status = to_int(q, ARGD("Status", "302"));
    ADD("Location", NEED("Redirect"));
    sw_cors(q);
    BODYL("");
}

H(h_sw_update_worker) {
    Str key = NEED("Key"), mode = NEED("Mode");
    int n = to_int(q, or_(take(q, key), S("0"))) + 1;
    put(q, key, num(q, n));
    Str count = CAT(q, S("/* "), num(q, n), S(" */ "));
    sw_script(q);
    if (n != 2)
        body(q, count);
    else if (str_eq(mode, S("not_found"))) {
        q->status = 404;
        SETL("Content-Type", "text/plain");
        BODYL("Page not found");
    } else if (str_eq(mode, S("redirect"))) {
        q->status = 301;
        SET("Location", HAS("Redirect") ? unquote(q, ARG("Redirect"), false) : S("empty.js"));
        body(q, count);
    } else {
        if (str_eq(mode, S("bad_mime_type")))
            SETL("Content-Type", "text/html");
        body(q,
             CAT(q, count,
                 str_eq(mode, S("syntax_error")) ? S("badsyntax(isbad;")
                 : str_eq(mode, S("throw_install"))
                     ? S("addEventListener('install', function(e) { throw new Error('boom'); });")
                     : S("")));
    }
}

H(h_sw_echo) {
    sw_script(q);
    body(q, CAT(q, S("echo_output = \""), NEED("msg"), STR(q->row->a), S("\";\n")));
}

H(h_sw_get) {
    sw_script(q);
    body(q, CAT(q, NEED("output"), S(" = \""), NEED("msg"), S("\";\n")));
}

H(h_sw_version) {
    nap(q, 0.1);
    sw_script(q);
    body(q, CAT(q, S("version = \""), sw_fresh(q), S("\";\n")));
}

H(h_sw_csp) {
    Str d = NEED("directive");
    CTYPE("application/javascript");
    ADD("Content-Security-Policy", CAT(q, d, S("-src 'self'")));
    body(q, str_eq(d, S("default"))  ? py_lit(q, "bodyDefault = ", 0)
            : str_eq(d, S("script")) ? py_lit(q, "bodyScript = ", 0)
                                     : py_lit(q, "bodyConnect = ", 0));
}

H(h_sw_fresh) {
    sw_script(q);
    Str more = q->row->a ? STR(q->row->a) : S("");
    if (HAS("filename"))
        more = file_or_fail(q, ARG("filename"));
    else if (q->row->b)
        more = file_or_fail(q, STR(q->row->b));
    if (HAS("skip-waiting"))
        more = CAT(q, S("skipWaiting();"), more);
    body(q, CAT(q, S("// "), sw_fresh(q), S("\n"), more));
}

H(h_sw_bytecheck) {
    bool now = str_eq(ARGD("main", ""), S("time")), sub = str_eq(ARGD("imported", ""), S("time"));
    CTYPE("application/javascript");
    ADDL("Cache-Control", "max-age=0");
    Str url = CAT(q, S("'"), ARGD("path", ""), S("bytecheck-worker-imported-script.py"),
                  sub ? S("?imported=time'") : S("'")),
        top = CAT(q, S("\n        // "), now ? sw_fresh(q) : S("default"), S("\n        "));
    body(q, str_eq(ARGD("type", ""), S("module"))
                ? CAT(q, top, S("import "), url, S(";\n        "))
                : CAT(q, top, S("importScripts("), url, S(");\n        ")));
}

H(h_sw_bytecheck_imported) {
    CTYPE("application/javascript");
    ADDL("Cache-Control", "max-age=0");
    ADDL("Access-Control-Allow-Origin", "*");
    body(q, CAT(q, S("\n    // "),
                str_eq(ARGD("imported", ""), S("time")) ? sw_fresh(q) : S("default"), S("\n    ")));
}

H(h_sw_from_file) {
    Str key = NEED("Key");
    int n   = to_int(q, or_(take(q, key), S("0"))) + 1;
    put(q, key, num(q, n));
    if (n > 2)
        fail(q, 500, "Unknown state");
    sw_script(q);
    body(q, file_or_fail(q, n == 1 ? NEED("First") : NEED("Second")));
}

H(h_sw_echo_cookie) {
    Cookies all = cookies_of(q);
    Str key     = NEED("key");
    int n       = to_int(q, or_(take(q, key), S("0"))) + 1;
    Buf b       = {0};
    put(q, key, num(q, n));
    CTYPE("text/javascript");
    buf_printf(&b, "\n// %d\nself.addEventListener('message', e => {\n  e.source.postMessage({", n);
    for (size_t i = 0; i < all.v.n; i++)
        buf_printf(&b, "%s\"" STR_FMT "\": \"" STR_FMT "\"", i ? "," : "", STR_ARG(all.v.p[i].k),
                   STR_ARG(all.v.p[i].v));
    buf_puts(&b, S("})\n});"));
    body(q, take_buf(q, &b));
}

H(h_sw_nav_scope) {
    if (HAS("url")) {
        q->status = 302;
        ADD("Location", ARG("url"));
        BODYL("");
        return;
    }
    if (HAS("noLocationRedirect"))
        q->status = 302;
    CTYPE("text/html");
    body(q, py_lit(q, "b\"text/html\")], ", 0));
}

/**
 * Return the request's headers as a JSON object.
 * @param q (Rq*)
 * @return (Str)
 */
static Str sw_headers(Rq* q) { return j_dump(q, j_headers(q)); }

H(h_sw_test_request) {
    Str t = file_or_fail(q, STR(q->row->a));
    t     = replace(q, t, S("%HEADERS%"), sw_headers(q));
    ADDL("ETag", "etag");
    CTYPE("text/javascript");
    body(q, replace(q, t, S("%UUID%"), sw_fresh(q)));
}

H(h_sw_webworker) {
    Str t = file_or_fail(q, S("/service-workers/service-worker/resources/"
                              "worker-interception-redirect-webworker.js"));
    CTYPE("text/javascript");
    body(q, replace(q, t, S("%GREETING_TEXT%"), ARGD("greeting", "")));
}

H(h_sw_malformed) {
    static const char* const all[][2] = {
        {"parse-error", "var foo = function() {;"},
        {"undefined-error", "foo.bar = 42;"},
        {"uncaught-exception", "throw new DOMException(\"AbortError\");"},
        {"caught-exception", "try { throw new Error; } catch(e) {}"},
        {"import-malformed-script", "importScripts(\"malformed-worker.py?parse-error\");"},
        {"import-no-such-script", "importScripts(\"no-such-script.js\");"},
        {"top-level-await", "await Promise.resolve(1);"},
        {"instantiation-error", "import nonexistent from \"./imported-module-script.js\";"},
        {"instantiation-error-and-top-level-await",
         "import nonexistent from \"./imported-module-script.js\"; await Promise.resolve(1);"}};
    CTYPE("application/javascript");
    for (size_t i = 0; i < ARRAY_LEN(all); i++)
        if (str_eq(q->query, STR(all[i][0]))) {
            body(q, STR(all[i][1]));
            return;
        }
    fail(q, 500, "malformed-worker.py: KeyError");
}

H(h_sw_request_headers) {
    CTYPE("application/json");
    body(q, sw_headers(q));
}

H(h_sw_404) {
    q->status = 404;
    CTYPE("text/plain");
    BODYL("Page not found");
}

H(h_sw_mime) {
    if (HAS("mime"))
        ADD("Content-Type", ARG("mime"));
    BODYL("");
}

H(h_sw_import_mime) {
    CTYPE("application/javascript");
    body(q, HAS("mime")
                ? CAT(q, S("importScripts('./mime-type-worker.py?mime="), ARG("mime"), S("');"))
                : S("importScripts('./mime-type-worker.py');"));
}

H(h_sw_vary) {
    Str name = S("vary-value-override"), want = ARGD("set-vary-value-override-cookie", "");
    if (HAS("clear-vary-value-override-cookie")) {
        set_cookie(q, name, S(""), -1, false, false);
        BODYL("vary cookie cleared");
        return;
    }
    if (want.n) {
        set_cookie(q, name, want, 0, false, false);
        BODYL("vary cookie set");
        return;
    }
    Str v = or_(cookie(q, name), ARGD("vary", ""));
    if (v.n)
        SET("vary", v);
    BODYL("vary response");
}

H(h_sw_status) {
    q->status = to_int(q, NEED("status"));
    BODYL("");
}

H(h_sw_with_type) {
    bool classic = str_eq(NEED("classic_first"), S("1"));
    Str key      = NEED("key");
    CTYPE("application/javascript");
    ADDL("Pragma", "no-store");
    ADDL("Cache-Control", "no-store");
    if (take(q, key).p)
        classic = !classic;
    else
        put(q, key, S("1"));
    body(q, classic ? S("importScripts('./imported-classic-script.js'); self.onmessage = e => { "
                        "e.source.postMessage(imported); };")
                    : S("import * as module from './imported-module-script.js'; self.onmessage = "
                        "e => { e.source.postMessage(module.imported); };"));
}

H(h_sw_max_aged) {
    CTYPE("application/javascript");
    ADDL("Cache-Control", "max-age=86400");
    ADD("Last-Modified", rq_date(q, time(NULL)));
    Str now = arena_printf(&q->a, "%.6f", wall_ms() / 1000);
    if (q->row->a) {
        body(q, CAT(q, S("const importTime = "), now, S(";")));
        return;
    }
    Str t = j_dump(q, j_raw(q, NEED("test")));
    body(q, CAT(q, S("const mainTime = "), now, S("; const testName = "), t,
                S("; importScripts('update-max-aged-worker-imported-script.py'); "
                  "addEventListener('message', event => { event.source.postMessage({ mainTime, "
                  "importTime, test: "),
                t, S(" }); });")));
}

H(h_sw_recovery) {
    Str name = S("update-recovery-mode"), mode = or_(cookie(q, name), S("init"));
    sw_script(q);
    if (str_eq(mode, S("init"))) {
        set_cookie(q, name, S("bad"), 0, false, false);
        BODYL("addEventListener('fetch', function(e) { e.respondWith(Promise.reject()); });");
        return;
    }
    if (str_eq(mode, S("bad")))
        set_cookie(q, name, S(""), -1, false, false);
    BODYL("");
}

H(h_sw_header) {
    bool has = str_eq(or_(HDR("service-worker"), S("")), S("script"));
    if ((HAS("header") && !has) || (HAS("no-header") && has)) {
        q->status = 400;
        CTYPE("text/plain");
        BODYL("Bad Request");
        return;
    }
    sw_script(q);
    Str top = S("/* This is a service worker script */\n");
    body(q, HAS("import") ? CAT(q, top, S("importScripts('"), ARG("import"), S("');")) : top);
}

H(h_sw_nav_headers) {
    static const char* const names[] = {"origin", "referer", "sec-fetch-site", "sec-fetch-mode",
                                        "sec-fetch-dest"};
    Buf b                            = {0};
    SETL("Content-Type", "text/html");
    buf_puts(&b, S("<script>self.addEventListener('load', evt => { self.parent.postMessage({"));
    for (size_t i = 0; i < ARRAY_LEN(names); i++)
        buf_printf(&b, "'%s': '" STR_FMT "',", names[i],
                   STR_ARG(or_(hdrz(q, STR(names[i])), S("not set"))));
    buf_puts(&b, S("}); });</script>"));
    body(q, take_buf(q, &b));
}

H(h_sw_missing_import) {
    bool first = !take(q, NEED("key")).p;
    if (first)
        put(q, NEED("key"), S("1"));
    if (q->row->a && !first) {
        q->status = 404;
        BODYL("");
        return;
    }
    CTYPE("application/javascript");
    if (q->row->a)
        BODYL("// initial script");
    else
        body(q, first ? CAT(q,
                            S("importScripts(\"./update-missing-import-scripts-imported-worker.py?"
                              "key="),
                            NEED("key"), S("\")"))
                      : S("// removed importScripts()"));
}

H(h_sw_nav_body) {
    if (is_method(q, "POST")) {
        q->status = 302;
        ADDL("Location", "./navigation-redirect-body.py?redirect");
        BODYL("");
        return;
    }
    CTYPE("text/plain");
    body(q, q->query.n ? CAT(q, q->path, S("?"), q->query) : q->path);
}

H(h_sw_success) {
    sw_cors(q);
    BODYL("{ \"result\": \"success\" }");
}

H(h_sw_cookie_module) {
    CTYPE("text/javascript");
    body(q, CAT(q, S("import './echo-cookie-worker.py?key="), NEED("key"), S("'")));
}

H(h_sw_no_freshness) {
    ADDL("ETag", "abc123");
    CTYPE("text/javascript");
    BODYL("/* empty script */");
}

H(h_sw_with_body) {
    q->status = q->body.n ? 200 : 400;
    body(q, q->body.n ? S("BODY") : S("NO BODY"));
}

H(h_sw_sandboxed) {
    CTYPE("text/html");
    if (HAS("test")) {
        body(q, file_or_fail(q, S("sample.js")));
        return;
    }
    if (HAS("sandbox"))
        ADD("Content-Security-Policy", CAT(q, S("sandbox "), ARG("sandbox")));
    body(q, file_or_fail(q, S("sandboxed-iframe-fetch-event-iframe.html")));
}

H(h_sw_access) {
    Str user, pass;
    bool auth = auth_basic(q, &user, &pass);
    ADDL("X-ServiceWorker-ServerHeader", "SetInTheServer");
    sw_cors(q);
    if ((HAS("Auth") && !(auth && user.n)) || HAS("AuthFail")) {
        q->status = 401;
        ADDL("WWW-Authenticate", "Basic realm=\"Restricted\"");
        BODYL("Authentication canceled");
        return;
    }
    if (HAS("PNGIMAGE")) {
        CTYPE("image/png");
        body(q, b64_decode(q, py_lit(q, "decodebytes(", 0)));
        return;
    }
    J *data = j_new(q, J_OBJ, ABSENT), *get = j_new(q, J_OBJ, ABSENT),
      *post = j_new(q, J_OBJ, ABSENT), *files = j_new(q, J_ARR, ABSENT);
    need_get(q);
    need_post(q);
    for (size_t i = 0; i < q->get.n; i++)
        j_set(q, get, q->get.p[i].k, *j_raw(q, q->get.p[i].v));
    for (size_t i = 0; i < q->post.n; i++)
        j_set(q, post, q->post.p[i].k, *j_raw(q, q->post.p[i].v));
    j_add(data, S("jsonpResult"), j_utf8(q, S("success")));
    j_add(data, S("method"), j_utf8(q, q->method));
    j_add(data, S("headers"), j_headers(q));
    j_add(data, S("body"), j_raw(q, q->body.p ? q->body : S("")));
    j_add(data, S("files"), files);
    j_add(data, S("GET"), get);
    j_add(data, S("POST"), post);
    j_add(data, S("username"), j_raw(q, auth && user.n ? user : S("undefined")));
    j_add(data, S("password"), j_raw(q, auth && user.n ? pass : S("undefined")));
    j_add(data, S("cookie"), j_raw(q, or_(cookie(q, S("cookie")), S("undefined"))));
    body(q, CAT(q, S("report( "), j_dump(q, data), S(" )")));
}

H(h_sw_chunked) {
    SETL("Content-type", "text/html; charset=UTF-8");
    SETL("Transfer-encoding", "chunked");
    bare(q);
    send_head(q);
    for (int i = 0; i < 10; i++)
        wr(q, arena_printf(&q->a, HAS("use_broken_body") ? "1\n%d\n" : "1\r\n%d\r\n", i));
    wr(q, S("0\r\n\r\n"));
}

H(h_sw_gzip) {
    Buf z = {0};
    deflate_gzip(S("Hello World"), &z);
    SETL("Content-Type", "text/html; charset=UTF-8");
    SETL("Content-Encoding", "gzip");
    body(q, take_buf(q, &z));
}

H(h_sw_same_site) {
    Str name = NEED("cookie-name"), had = cookie(q, name);
    CTYPE("text/html");
    ADD("Set-Cookie", CAT(q, name, S("=1; Secure; SameSite="), NEED("same-site"),
                          str_eq(NEED("drop"), S("1")) ? S("; Max-Age=0") : S("")));
    body(q, or_(had, S("0")));
}

H(h_sw_preload_redirect) {
    Str t = ARGD("type", "");
    if (HAS("base")) {
        CTYPE("text/html");
        BODYL("OK");
        return;
    }
    q->status = 302;
    if (str_eq(t, S("redirect-to-scope")))
        ADDL("Location", "redirect-scope.py?type=redirect-to-scope2");
    else if (str_eq(t, S("redirect-to-scope2")))
        ADDL("Location", "redirect-scope.py?type=redirect-to-scope3");
    else {
        if (str_starts(t, S("no-location")))
            CTYPE("text/html");
        else
            ADDL("Location", "redirect-redirected.html");
        ADDL("Custom-Header", "hello");
    }
    body(q, str_eq(t, S("no-location-with-body")) ? S("<body>BODY</body>") : S(""));
}

/**
 * Return a letter in upper case.
 * @param c (char)
 * @return (char)
 */
static char upper(char c) { return c >= 'a' && c <= 'z' ? (char)(c - 32) : c; }

H(h_sw_preload_headers) {
    J* o = j_new(q, J_OBJ, ABSENT);
    for (size_t i = 0; i < q->h.n; i++) {
        Buf up = {0};
        for (size_t k = 0; k < q->h.p[i].name.n; k++)
            buf_putc(&up, upper(q->h.p[i].name.p[k]));
        Str key = take_buf(q, &up);
        if (!j_get(o, key))
            j_add(o, key, j_new(q, J_ARR, ABSENT));
        j_add(j_get(o, key), ABSENT, j_raw(q, q->h.p[i].value));
    }
    CTYPE("text/html");
    body(q, j_dump(q, o));
}

#define SWR "/service-workers/service-worker/resources/"
#define SWP "/service-workers/service-worker/navigation-preload/resources/"
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wmissing-field-initializers"
static const PyRow sw_rows[] = {
    {SWR "direct.py", h_sw_direct},
    {SWR "redirect.py", h_sw_redirect},
    {SWR "scope1/redirect.py", h_sw_redirect},
    {SWR "update-worker.py", h_sw_update_worker},
    {SWR "import-scripts-echo.py", h_sw_echo, ""},
    {SWR "subdir/import-scripts-echo.py", h_sw_echo, " (subdir/)"},
    {SWR "scope2/import-scripts-echo.py", h_sw_echo, " (scope2/)"},
    {SWR "import-scripts-get.py", h_sw_get},
    {SWR "import-scripts-version.py", h_sw_version},
    {SWR "service-worker-csp-worker.py", h_sw_csp},
    {SWR "update-nocookie-worker.py", h_sw_fresh},
    {SWR "update_shell.py", h_sw_fresh},
    {SWR "update-fetch-worker.py", h_sw_fresh,
     "self.onfetch = (event) => { event.respondWith(fetch(event.request)); };"},
    {SWR "update-during-installation-worker.py", h_sw_fresh,
     "importScripts('update-during-installation-worker.js');"},
    {SWR "mint-new-worker.py", h_sw_fresh,
     "onactivate = (e) => e.waitUntil(clients.claim()); var resolve_wait_until; var wait_until = "
     "new Promise(resolve => { resolve_wait_until = resolve; }); onmessage = (e) => { if (e.data "
     "== 'wait') e.waitUntil(wait_until); if (e.data == 'go') resolve_wait_until(); };"},
    {"/service-workers/service-worker/ServiceWorkerGlobalScope/resources/update-worker.py",
     h_sw_fresh, NULL, "update-worker.js"},
    {SWR "update-claim-worker.py", h_sw_fresh,
     "addEventListener('fetch', event => { return; }); addEventListener('install', event => { "
     "event.waitUntil(self.skipWaiting()); }); addEventListener('activate', event => { "
     "event.waitUntil(self.clients.claim()); });"},
    {SWR "bytecheck-worker.py", h_sw_bytecheck},
    {SWR "bytecheck-worker-imported-script.py", h_sw_bytecheck_imported},
    {SWR "update-worker-from-file.py", h_sw_from_file},
    {SWR "echo-cookie-worker.py", h_sw_echo_cookie},
    {SWR "import-echo-cookie-worker-module.py", h_sw_cookie_module},
    {SWR "navigation-redirect-scope1.py", h_sw_nav_scope},
    {SWR "navigation-redirect-scope2.py", h_sw_nav_scope},
    {SWR "navigation-redirect-out-scope.py", h_sw_nav_scope},
    {SWR "test-request-headers-worker.py", h_sw_test_request, "test-request-headers-worker.js"},
    {SWR "test-request-mode-worker.py", h_sw_test_request, "test-request-mode-worker.js"},
    {SWR "worker_interception_redirect_webworker.py", h_sw_webworker},
    {SWR "subdir/worker_interception_redirect_webworker.py", h_sw_webworker},
    {SWR "scope2/worker_interception_redirect_webworker.py", h_sw_webworker},
    {SWR "malformed-worker.py", h_sw_malformed},
    {SWR "request-headers.py", h_sw_request_headers},
    {SWR "404.py", h_sw_404},
    {SWR "mime-type-worker.py", h_sw_mime},
    {SWR "import-mime-type-worker.py", h_sw_import_mime},
    {"/service-workers/cache-storage/resources/vary.py", h_sw_vary},
    {"/service-workers/cache-storage/resources/fetch-status.py", h_sw_status},
    {SWR "update-registration-with-type.py", h_sw_with_type},
    {SWR "update-max-aged-worker.py", h_sw_max_aged},
    {SWR "update-max-aged-worker-imported-script.py", h_sw_max_aged, "import"},
    {SWR "update-recovery-worker.py", h_sw_recovery},
    {SWR "service-worker-header.py", h_sw_header},
    {SWR "navigation-headers-server.py", h_sw_nav_headers},
    {SWR "update-missing-import-scripts-main-worker.py", h_sw_missing_import},
    {SWR "update-missing-import-scripts-imported-worker.py", h_sw_missing_import, "import"},
    {SWR "navigation-redirect-body.py", h_sw_nav_body},
    {SWR "success.py", h_sw_success},
    {SWR "echo-content.py", h_f_echo_content},
    {SWR "trickle.py", h_f_trickle},
    {SWR "fetch-request-no-freshness-headers-script.py", h_sw_no_freshness},
    {SWR "fetch-with-body-worker.py", h_sw_with_body},
    {SWR "sandboxed-iframe-fetch-event-iframe.py", h_sw_sandboxed},
    {SWR "fetch-access-control.py", h_sw_access},
    {SWP "chunked-encoding-scope.py", h_sw_chunked},
    {SWP "content-encoding-scope.py", h_sw_gzip},
    {SWP "cookie.py", h_sw_same_site},
    {SWP "redirect-scope.py", h_sw_preload_redirect},
    {SWP "request-headers-scope.py", h_sw_preload_headers},
};
#pragma clang diagnostic pop
#undef SWR
#undef SWP
