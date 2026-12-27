#include "apart.h"
#include "http_server.h"

static Srv one, two;
static Net* net;

static struct {
    const char *cancel, *from, *to, *sieve;
    bool grant, answer, watch;
    int sends, redirects, answers, started, done, sieves;
    bool sent;
    char error[80];
    int status;
    u32 page;
} plan;

/**
 * Tell whether an address has a part.
 * @param u (const Url*)
 * @param part (const char*) NULL: never
 * @return (bool)
 */
static bool has(const Url* u, const char* part) {
    return part && str_find(u->href, str_c(part)) >= 0;
}

/**
 * NetSieve: keep everything back until the end, then give it with marks around it.
 * @param ud (void*) Buf
 * @param in (Str)
 * @param end (bool)
 * @param out (Buf*)
 * @return (void)
 */
static void held(void* ud, Str in, bool end, Buf* out) {
    Buf* b = ud;
    buf_puts(b, in);
    if (end)
        buf_printf(out, "<" STR_FMT ">", STR_ARG(buf_str(b)));
}

/**
 * NetSieve: free what was kept back.
 * @param ud (void*) Buf
 * @return (void)
 */
static void held_free(void* ud) {
    buf_free(ud);
    free(ud);
    plan.sieves--;
}

/**
 * A guard that follows the plan.
 * @param ud (void*)
 * @param q (NetTap*)
 * @return (void)
 */
static void guard(void* ud, NetTap* q) {
    plan.page = q->from;
    switch (q->stage) {
    case TAP_SEND:
        plan.sends++;
        q->cancel     = has(q->url, plan.cancel);
        q->granted    = plan.grant;
        q->ask_answer = plan.answer;
        q->ask_done = q->ask_body = plan.watch;
        if (has(q->url, plan.from))
            buf_puts(&q->to, str_c(plan.to));
        if (has(q->url, plan.sieve)) {
            q->sieve = (NetSieve){xcalloc(1, sizeof(Buf)), held, held_free};
            plan.sieves++;
        }
        header_edit(&q->send, HEADER_SET, S("X-Mine"), S("yes"));
        header_edit(&q->send, HEADER_REMOVE, S("X-Theirs"), S(""));
        header_edit(&q->send, HEADER_SET, S("Host"), S("evil.test"));
        header_edit(&q->send, HEADER_SET, S("X-Bad"), S("a\r\nb: c"));
        header_edit(&q->answer, HEADER_REMOVE, S("X-Frame"), S(""));
        break;
    case TAP_REDIRECT:
        plan.redirects += str_find(q->next, S("/resp")) > 0 && q->status == 302;
        break;
    case TAP_DATA:
        break;
    case TAP_ANSWER:
        plan.answers++;
        plan.status = q->status;
        header_edit(&q->answer, HEADER_APPEND, S("Content-Security-Policy"), S("img-src 'none'"));
        q->cancel = has(q->url, "cancel-late");
        break;
    case TAP_STARTED:
        plan.started++;
        plan.sent = q->cached ? !q->sent
                              : q->sent && headers_get(q->sent, S("Accept-Encoding")).n &&
                                    q->protocol && !strcmp(q->protocol, "http/1.1");
        break;
    case TAP_DONE:
        plan.done++;
        snprintf(plan.error, sizeof plan.error, "%s", q->error ? q->error : "");
        break;
    }
}

/**
 * The files of an extension: /a.js for everybody, /b.js for the user and itself.
 * @param ud (void*)
 * @param u (const Url*)
 * @param origin (Str)
 * @param top (Str)
 * @param body (Buf*)
 * @param h (Headers*)
 * @return (bool)
 */
static bool files(void* ud, const Url* u, Str origin, Str top, Buf* body, Headers* h) {
    const bool own = !origin.n || str_starts(origin, S("chrome-extension:"));
    if (!str_eq(u->host, S("abc")) || (!str_eq(u->path, S("/a.js")) && !own))
        return false;
    buf_puts(body, S("file"));
    headers_add(h, S("Content-Type"), S("text/javascript"));
    return true;
}

/**
 * A request of a page at server one.
 * @param url (Str)
 * @param mode (ReqMode)
 * @return (NetFetch)
 */
static NetFetch page(Str url, ReqMode mode) {
    static char origin[64];
    snprintf(origin, sizeof origin, "http://127.0.0.1:%d", one.port);
    return (NetFetch){.url    = url,
                      .mode   = mode,
                      .origin = str_c(origin),
                      .dest   = mode == MODE_CORS ? S("") : S("script"),
                      .from   = 7};
}

/**
 * Test what a guard may decide before a request goes out and after a redirect.
 * @return (void)
 */
static void sending(void) {
    memset(&plan, 0, sizeof plan);
    plan.cancel = "/bad";
    Headers h   = {0};
    headers_add(&h, S("X-Theirs"), S("1"));
    NetFetch f =
        page(U("http://127.0.0.1:%d/resp?id=s&body=x&h=X-Frame:deny", one.port), MODE_CORS);
    f.headers = &h;
    Res r     = get(net, f);
    CHECK(!r.err[0] && plan.sends == 1 && plan.page == 7 && !plan.started && !plan.done);
    CHECK_STR(srv_last(&one, "s", "X-Mine"), S("yes"));
    CHECK_STR(srv_last(&one, "s", "X-Theirs"), S(""));
    CHECK_STR(srv_last(&one, "s", "X-Bad"), S(""));
    CHECK(str_starts(srv_last(&one, "s", "Host"), S("127.0.0.1")));
    CHECK(!headers_get(&r.h, S("X-Frame")).p);
    res_free(&r);
    headers_free(&h);
    r = get(net, page(U("http://127.0.0.1:%d/bad?id=never", one.port), MODE_CORS));
    CHECK(r.err[0] && str_starts(str_c(r.err), S("blocked:")) && !srv_count(&one, "never"));
    res_free(&r);
    r = get(net, page(U("http://127.0.0.1:%d/resp?status=302&h=Location:/bad?id=never", one.port),
                      MODE_CORS));
    CHECK(r.err[0] && str_starts(str_c(r.err), S("blocked:")) && !srv_count(&one, "never"));
    res_free(&r);
    plan.sends = plan.redirects = 0;
    r = get(net, page(U("http://127.0.0.1:%d/resp?status=302&h=Location:/resp?id=moved", one.port),
                      MODE_CORS));
    CHECK(!r.err[0] && plan.sends == 2 && plan.redirects == 1);
    CHECK_STR(srv_last(&one, "moved", "X-Mine"), S("yes"));
    res_free(&r);
}

/**
 * Test sending a request somewhere else, and rights beyond those of a page.
 * @return (void)
 */
static void elsewhere(void) {
    memset(&plan, 0, sizeof plan);
    plan.from = "/ad.js";
    plan.to   = "data:text/javascript,gone";
    Res r     = get(net, page(U("http://127.0.0.1:%d/ad.js", two.port), MODE_NO_CORS));
    CHECK(!r.err[0]);
    CHECK_STR(buf_str(&r.body), S("gone"));
    res_free(&r);
    plan.to = "chrome-extension://abc/b.js";
    r       = get(net, page(U("http://127.0.0.1:%d/ad.js", two.port), MODE_NO_CORS));
    CHECK_STR(buf_str(&r.body), S("file"));
    res_free(&r);
    plan.to = "file:///etc/hosts";
    for (int i = 0; i < 3; i++) {
        static const u8 modes[] = {MODE_NO_CORS, MODE_CORS, MODE_NAVIGATE};
        r = get(net, page(U("http://127.0.0.1:%d/resp?body=web&x=/ad.js", one.port), modes[i]));
        CHECK(!r.err[0]);
        CHECK_STR(buf_str(&r.body), S("web"));
        res_free(&r);
    }
    plan.to = "nonsense";
    r       = get(net, page(U("http://127.0.0.1:%d/ad.js?body=x", one.port), MODE_NO_CORS));
    CHECK(!r.err[0]);
    res_free(&r);
    plan.from = NULL;
    r         = get(net, page(U("http://127.0.0.1:%d/resp?body=x&id=far", two.port), MODE_CORS));
    CHECK(r.err[0] && str_starts(str_c(r.err), S("cors:")));
    res_free(&r);
    plan.grant = true;
    r          = get(net, page(U("http://127.0.0.1:%d/resp?body=x&id=far", two.port), MODE_CORS));
    CHECK(!r.err[0] && r.status == 200);
    CHECK_STR(buf_str(&r.body), S("x"));
    res_free(&r);
}

/**
 * Test the answer: changed, stopped, from the cache, and what is told of it.
 * @return (void)
 */
static void answers(void) {
    memset(&plan, 0, sizeof plan);
    plan.answer = plan.watch = true;
    Str url = U("http://127.0.0.1:%d/resp?id=doc&body=text&h=Cache-Control:max-age=60"
                "&h=Content-Security-Policy:default-src%%20*&h=X-Frame:deny",
                one.port);
    for (int i = 0; i < 2; i++) {
        Res r = get(net, page(url, MODE_CORS));
        Buf b = {0};
        headers_get_all(&r.h, S("Content-Security-Policy"), &b);
        CHECK_STR(buf_str(&b), S("default-src *, img-src 'none'"));
        CHECK_STR(buf_str(&r.body), S("text"));
        CHECK(!headers_get(&r.h, S("X-Frame")).p);
        CHECK(plan.answers == i + 1 && plan.status == 200);
        CHECK(plan.started == i + 1 && plan.done == i + 1 && !plan.error[0]);
        CHECK(plan.sent);
        buf_free(&b);
        res_free(&r);
    }
    CHECK(srv_count(&one, "doc") == 1);
    Res r = get(
        net, page(U("http://127.0.0.1:%d/resp?id=cancel-late&repeat=100000&body=abcdef", one.port),
                  MODE_CORS));
    CHECK(r.err[0] && !r.got && str_starts(str_c(plan.error), S("blocked:")));
    res_free(&r);
    r = get(net,
            page(U("http://127.0.0.1:%d/resp?repeat=100000&body=abcdef", one.port), MODE_CORS));
    CHECK(!r.err[0] && r.body.n == 600000);
    res_free(&r);
    r = get(net, page(S("http://127.0.0.1:1/refused"), MODE_CORS));
    CHECK(r.err[0] && plan.error[0]);
    res_free(&r);
    for (int i = 0; i < 40; i++) {
        Res x = {0};
        res_start(net, page(url, MODE_CORS), &x);
        os_sleep(i * .2);
        if (i & 1)
            net_poll(net);
        if (!x.done)
            net_cancel(x.r);
        res_free(&x);
    }
}

/**
 * Test bodies that are changed on their way: by the last address of a redirect, not in the cache,
 * up to the end of a broken answer, and when the caller cancels in the last piece.
 * @return (void)
 */
static void sieves(void) {
    static const struct {
        const char *url, *body;
        int cancel_at;
        bool fails;
    } all[] = {
        {"/resp?body=ab&repeat=2&sieve=1", "<abab>", 0, false},
        {"/resp?body=&sieve=1", "<>", 0, false},
        {"/resp?status=302&h=Location:/resp?body=plain%26sieve=1", "<plain>", 0, false},
        {"/resp?status=302&sieve=1&h=Location:/resp?body=plain", "plain", 0, false},
        {"/resp?body=kept&h=Cache-Control:max-age=60&sieve=1", "<kept>", 0, false},
        {"/resp?body=ab&sieve=1", "<ab>", 2, false},
        {"/resp?body=ab&sieve=1", "", 1, false},
        {"/bad?x&sieve=1", "", 0, true},
        {"/raw?d=HTTP/1.1%20200%20OK%0D%0AContent-Length:%2099%0D%0A%0D%0Ahalf&sieve=1", "<half>",
         0, true},
    };

    for (size_t i = 0; i < ARRAY_LEN(all); i++) {
        memset(&plan, 0, sizeof plan);
        plan.sieve  = "&sieve=1";
        plan.cancel = "/bad";
        Res r       = {.cancel_at = all[i].cancel_at};
        res_start(net, page(U("http://127.0.0.1:%d%s", one.port, all[i].url), MODE_CORS), &r);
        CHECK(res_spin(net, &r.done, 5000));
        for (int k = 0; k < 20 && plan.sieves; k++) {
            os_sleep(10);
            net_poll(net);
        }
        CHECK(!plan.sieves && !r.err[0] == !all[i].fails);
        CHECK_STR(buf_str(&r.body), str_c(all[i].body));
        CHECK(all[i].fails || r.cancel_at || i == 3 || !headers_get(&r.h, S("Content-Length")).p);
        res_free(&r);
    }
    plan.sieve = NULL;
    Res r      = get(net, page(U("http://127.0.0.1:%d/resp?body=kept&h=Cache-Control:max-age=60"
                                      "&sieve=1",
                                 one.port),
                               MODE_CORS));
    CHECK(r.cached);
    CHECK_STR(buf_str(&r.body), S("kept"));
    res_free(&r);
}

/**
 * Test who gets a file of an extension.
 * @return (void)
 */
static void own_files(void) {
    static const struct {
        const char *url, *origin;
        ReqMode mode;
        bool ok;
    } t[] = {
        {"chrome-extension://abc/b.js", "", MODE_NAVIGATE, true},
        {"chrome-extension://abc/b.js", "chrome-extension://abc", MODE_CORS, true},
        {"chrome-extension://abc/b.js", "https://a.test", MODE_CORS, false},
        {"chrome-extension://abc/b.js", "https://a.test", MODE_NO_CORS, false},
        {"chrome-extension://abc/a.js", "https://a.test", MODE_CORS, true},
        {"chrome-extension://xyz/a.js", "https://a.test", MODE_CORS, false},
        {"chrome-extension:///a.js", "https://a.test", MODE_CORS, false},
    };

    for (int with = 0; with < 2; with++) {
        net_set_tap(net, with ? guard : NULL, NULL);
        for (size_t i = 0; i < ARRAY_LEN(t); i++) {
            Res r = get(net, (NetFetch){.url    = str_c(t[i].url),
                                        .origin = str_c(t[i].origin),
                                        .mode   = t[i].mode,
                                        .dest   = S("script")});
            if (!r.err[0] != t[i].ok)
                fprintf(stderr, "%s from %s: %s\n", t[i].url, t[i].origin, r.err[0] ? r.err : "ok");
            CHECK(!r.err[0] == t[i].ok);
            res_free(&r);
        }
    }
    Url u, v;
    Buf b = {0};
    CHECK(url_parse(S("chrome-extension://abc/x/y?z"), NULL, &u) &&
          url_parse(S("../../etc"), &u, &v));
    url_origin(&u, &b);
    CHECK_STR(buf_str(&b), S("chrome-extension://abc"));
    CHECK(url_same_origin(&u, &v) && url_trustworthy(&u));
    CHECK_STR(v.path, S("/etc"));
    buf_free(&b);
    url_free(&u);
    url_free(&v);
}

static u64 waiting;

/**
 * A guard that holds everything.
 * @param ud (void*)
 * @param q (NetTap*)
 * @return (void)
 */
static void hold_all(void* ud, NetTap* q) {
    if (q->stage != TAP_SEND)
        return;
    q->hold = true;
    waiting = q->id;
    header_edit(&q->answer, HEADER_SET, S("X-First"), S("1"));
}

/**
 * Hold a request, decide about it, and see what comes of it.
 * @param q (NetTap)
 * @param fill (const NetFill*)
 * @param r (Res*) to be freed
 * @return (void)
 */
static void hold_one(NetTap q, const NetFill* fill, Res* r) {
    *r    = (Res){0};
    Buf u = {0};
    buf_printf(&u, "http://127.0.0.1:%d/resp?id=held&body=hey", one.port);
    waiting = 0;
    res_start(net, (NetFetch){.url = buf_str(&u), .mode = MODE_NAVIGATE}, r);
    res_spin(net, &r->done, 60);
    CHECK(waiting && !r->done);
    CHECK(net_tap_go(net, waiting, &q, fill));
    CHECK(!net_tap_go(net, waiting, &(NetTap){.stage = TAP_SEND}, NULL));
    CHECK(res_spin(net, &r->done, 5000));
    buf_free(&u);
}

/**
 * Requests wait for the host, which lets them go, ends them or answers them; synchronous ones do
 * not wait.
 * @return (void)
 */
static void holding(void) {
    net_set_tap(net, hold_all, NULL);
    Res r;
    hold_one((NetTap){.stage = TAP_SEND}, NULL, &r);
    CHECK(!r.err[0] && r.status == 200 && r.body.n > 0);
    CHECK_STR(headers_get(&r.h, S("X-First")), S("1"));
    res_free(&r);
    hold_one((NetTap){.stage = TAP_SEND, .cancel = true}, NULL, &r);
    CHECK(r.err[0]);
    res_free(&r);
    Headers h = {0};
    headers_add(&h, S("Content-Type"), S("text/plain"));
    hold_one((NetTap){.stage = TAP_SEND},
             &(NetFill){.status = 404, .headers = &h, .body = S("mine")}, &r);
    CHECK(!r.err[0] && r.status == 404);
    CHECK_STR(buf_str(&r.body), S("mine"));
    res_free(&r);
    headers_free(&h);
    r = (Res){0};
    res_start(net, (NetFetch){.url = S("http://127.0.0.1:1/"), .mode = MODE_NAVIGATE}, &r);
    CHECK(net_wait(net, r.r, 5000) && r.done && r.err[0]);
    res_free(&r);
}

/**
 * Test the guard of requests.
 * @return (int)
 */
int main(void) {
    apart_begin();
    srv_start(&one, serve_http, NULL);
    srv_start(&two, serve_http, NULL);
    net = net_new(&(NetConfig){.insecure_test_mode = true});
    net_set_files(net, files, NULL);
    net_set_tap(net, guard, NULL);
    sending();
    elsewhere();
    answers();
    sieves();
    own_files();
    holding();
    net_free(net);
    srv_stop(&one);
    srv_stop(&two);
    SRV_CHECKS();
    TEST_DONE();
}
