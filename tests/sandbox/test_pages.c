#include "children.h"
#include "engine.h"
#include "liar.h"
#include "../../src/engine/far.h"
#include "../engine/server.h"
#include "../test.h"

static const Route routes[] = {
    {"/", "text/html", "<title>page</title><p>some text", 0, 0, NULL, 0},
    {"/x", "text/html", "<title>other</title><p>secret of another site", 0, 0, NULL, 0},
    {"/box/1", "text/html", "<p>one", 0, 0, NULL, 0},
    {"/box/2", "text/html", "<p>two", 0, 0, NULL, 0},
    {"/box/3", "text/html", "<p>three", 0, 0, NULL, 0},
    {.path = NULL}};

static Browser* B;
static Page* tabs[4];
static int calls;
static int bad;

/**
 * Say that a document wants to go on to the next one: the first as a frame in a sandbox that opened
 * its tab, the second as if that sandbox allowed what no sandbox knows, and nothing else.
 * @param c (IpcChannel*)
 * @param in (const IpcIncoming*) FM_START
 * @return (void)
 */
static void go_on(IpcChannel* c, const IpcIncoming* in) {
    const FmStart* m = in->body;
    const char at    = m->url.p[m->url.n - 1];
    char next[200];
    if (at == '3' || m->url.n >= sizeof next)
        return;
    snprintf(next, sizeof next, STR_FMT "%c", STR_ARG(str_sub(m->url, 0, m->url.n - 1)), at + 1);
    ipc_send(c, FM_GO, in->serial,
             &(FmGo){.url     = str_c(next),
                     .method  = S("GET"),
                     .how     = HIST_PUSH,
                     .steps   = 1000,
                     .doc     = m->doc,
                     .sandbox = at == '1' ? SB_ON | SB_SCRIPTS : 1u << 31});
}

/**
 * Be a renderer that was taken over: one that leads its tab through "/box", or one that lies.
 * @param c (IpcChannel*)
 * @return (void)
 */
static void taken_over(IpcChannel* c) {
    IpcIncoming in;
    while (ipc_recv(c, &in, -1) == IPC_GOT) {
        if (in.id != FM_START)
            continue;
        if (str_find(((const FmStart*)in.body)->url, S("/box/")) < 0)
            break;
        go_on(c, &in);
    }
    lying_child(c);
}

/**
 * Return text that a renderer of a.localhost might say, or one of another site.
 * @param name (const char*) of the field
 * @return (Str)
 */
static Str said(const char* name) {
    static const char* const places[]  = {"http://a.localhost/",
                                          "http://a.localhost",
                                          "http://a.localhost/x?y#z",
                                          "http://a.localhost^http://a.localhost",
                                          "null",
                                          "",
                                          "about:blank",
                                          "blob:http://a.localhost/1",
                                          "data:text/html,<script>1</script>"};
    static const char* const others[]  = {"http://b.localhost/x",
                                          "http://b.localhost",
                                          "file:///etc/passwd",
                                          "about:settings",
                                          "http://a.localhost^^1",
                                          "null http://b.localhost",
                                          "null 1 2",
                                          "null http://a.localhost",
                                          "javascript:1",
                                          "x",
                                          "mailto:a@b.example"};
    static const char* const methods[] = {"GET", "GET", "GET", "POST", "PUT", "TRACE"};
    static const char* const dests[]   = {"", "script", "image", "iframe", "document", "worker"};
    if (!strcmp(name, "method"))
        return str_c(methods[liar_rnd(ARRAY_LEN(methods))]);
    if (!strcmp(name, "dest"))
        return str_c(dests[liar_rnd(ARRAY_LEN(dests))]);
    return str_c(liar_rnd(40) ? places[liar_rnd(ARRAY_LEN(places))]
                              : others[liar_rnd(ARRAY_LEN(others))]);
}

/**
 * Return a block for a field.
 * @param name (const char*)
 * @param n (u32)
 * @return (Str)
 */
static Str likely(const char* name, u32 n) {
    static const char zeros[2000];
    static const char* const some[] = {"",
                                       "a=b\n",
                                       "data:,x",
                                       "x-a: b\n",
                                       "id=1; path=/",
                                       "chat",
                                       "\n\ntext",
                                       "http://b.localhost/"};
    if (!strcmp(name, "pixels"))
        return str_n(zeros, (size_t)n * n * 4);
    return liar_rnd(4) ? str_c(some[liar_rnd(ARRAY_LEN(some))])
                       : str_n(zeros, liar_rnd(sizeof zeros));
}

/**
 * Note a call with an address or an origin that has to be of the site of the renderer.
 * @param s (Str)
 * @return (void)
 */
static void mine(Str s) {
    calls++;
    if (s.n && !str_starts(s, S("http://a.localhost"))) {
        bad++;
        printf("  the host was told " STR_FMT "\n", STR_ARG(str_sub(s, 0, 100)));
    }
}

/**
 * PageHost.title and PageHost.status.
 * @param ud (void*)
 * @param s (Str)
 * @return (void)
 */
static void h_text(void* ud, Str s) {
    UNUSED(ud);
    calls++;
    bad += !utf8_valid(s);
}

/**
 * PageHost.url: the address bar never shows another site than that of the process.
 * @param ud (void*)
 * @param url (Str)
 * @return (void)
 */
static void h_url(void* ud, Str url) {
    UNUSED(ud);
    calls++;
    bad += str_starts(url, S("file:")) || str_starts(url, S("about:settings"));
}

/**
 * PageHost.dialog.
 * @param ud (void*)
 * @param kind (int)
 * @param msg (Str)
 * @param deflt (Str)
 * @param out (Buf*)
 * @return (int)
 */
static int h_dialog(void* ud, int kind, Str msg, Str deflt, Buf* out) {
    UNUSED(ud);
    UNUSED(kind);
    calls += msg.n + deflt.n > 0;
    buf_puts(out, S("answer"));
    return 1;
}

/**
 * PageHost.download_from: only an address of the web or what the page made itself.
 * @param ud (void*)
 * @param url (Str)
 * @param name (Str)
 * @param origin (Str)
 * @param top (Str)
 * @return (void)
 */
static void h_save(void* ud, Str url, Str name, Str origin, Str top) {
    UNUSED(ud);
    UNUSED(top);
    mine(origin);
    bad += str_starts(url, S("file:")) || str_find_ch(name, '/') >= 0;
}

/**
 * PageHost.clipboard: the user has done nothing, so nobody may come here.
 * @param ud (void*)
 * @param write (bool)
 * @param text (Buf*)
 * @return (bool)
 */
static bool h_clipboard(void* ud, bool write, Buf* text) {
    UNUSED(ud);
    UNUSED(write);
    UNUSED(text);
    bad++;
    return false;
}

/**
 * PageHost.choose_file: the same.
 * @param ud (void*)
 * @param e (Element*)
 * @return (void)
 */
static void h_files(void* ud, Element* e) {
    UNUSED(ud);
    UNUSED(e);
    bad++;
}

/**
 * PageHost.permission.
 * @param ud (void*)
 * @param origin (Str)
 * @param what (Permission)
 * @return (PermState)
 */
static PermState h_permission(void* ud, Str origin, Permission what) {
    UNUSED(ud);
    mine(origin);
    bad += what >= PERM__N;
    return what & 1 ? PERM_ALLOW : PERM_BLOCK;
}

/**
 * PageHost.ask.
 * @param ud (void*)
 * @param a (const PageAsk*)
 * @return (bool)
 */
static bool h_ask(void* ud, const PageAsk* a) {
    UNUSED(ud);
    mine(a->origin);
    bad += a->clicked;
    return true;
}

/**
 * PageHost.notify.
 * @param ud (void*)
 * @param n (const WebNotice*)
 * @return (bool)
 */
static bool h_notify(void* ud, const WebNotice* n) {
    UNUSED(ud);
    mine(n->origin);
    bad += !utf8_valid(n->title) || !utf8_valid(n->body) || !utf8_valid(n->tag);
    return true;
}

/**
 * PageHost.login_sent: the user has typed nothing.
 * @param ud (void*)
 * @param s (const LoginSent*)
 * @return (void)
 */
static void h_login(void* ud, const LoginSent* s) {
    UNUSED(ud);
    UNUSED(s);
    bad++;
}

/**
 * PageHost.outside: the same.
 * @param ud (void*)
 * @param by (Str)
 * @param url (Str)
 * @return (void)
 */
static void h_outside(void* ud, Str by, Str url) {
    UNUSED(ud);
    UNUSED(by);
    UNUSED(url);
    bad++;
}

/**
 * PageHost.favicon.
 * @param ud (void*)
 * @param s (const Surface*)
 * @return (void)
 */
static void h_icon(void* ud, const Surface* s) {
    UNUSED(ud);
    calls += s->w > 0;
}

/**
 * PageHost.open.
 * @param ud (void*)
 * @param url (Str)
 * @param target (Str)
 * @param front (bool)
 * @return (Page*)
 */
static Page* h_open(void* ud, Str url, Str target, bool front) {
    UNUSED(ud);
    UNUSED(url);
    UNUSED(target);
    UNUSED(front);
    bad++;
    return NULL;
}

/**
 * PageHost.follow, which is for reader pages of ours: none of these pages is one.
 * @param ud (void*)
 * @param url (Str)
 * @return (bool)
 */
static bool h_follow(void* ud, Str url) {
    calls++;
    bad++;
    return true;
}

/**
 * PageHost.spell: the text is what the page made up, and no answer comes.
 * @param ud (void*)
 * @param ticket (u32)
 * @param text (Str)
 * @return (void)
 */
static void h_spell(void* ud, u32 ticket, Str text) {
    calls++;
    bad += !ticket || text.n > 64 << 10;
}

static const PageHost host = {.title         = h_text,
                              .follow        = h_follow,
                              .spell         = h_spell,
                              .status        = h_text,
                              .url           = h_url,
                              .dialog        = h_dialog,
                              .open          = h_open,
                              .download_from = h_save,
                              .clipboard     = h_clipboard,
                              .choose_file   = h_files,
                              .permission    = h_permission,
                              .ask           = h_ask,
                              .notify        = h_notify,
                              .login_sent    = h_login,
                              .outside       = h_outside,
                              .favicon       = h_icon};

/**
 * Give every tab some time, and look at them.
 * @param ms (int)
 * @return (void)
 */
static void run_for(int ms) {
    Surface* s = surface_new(5, 5);
    for (const f64 end = now_ms() + ms; now_ms() < end;) {
        for (size_t i = 0; i < ARRAY_LEN(tabs); i++) {
            if (!tabs[i])
                continue;
            page_step(tabs[i], 2);
            page_paint(tabs[i], s);
        }
        usleep(500);
    }
    surface_free(s);
}

/**
 * Do with a page what a browser does, whose document answers with lies.
 * @param p (Page*)
 * @return (void)
 */
static void use(Page* p) {
    Buf out       = {0};
    LoginSpot at  = {0};
    FillSpot fill = {0};
    PagePick pick;
    int index = 0;
    Rect r;
    page_eval(p, S("document.title"), &out);
    page_spot(p, S("p"), &r);
    page_login_at(p, &at);
    page_fill_at(p, &fill);
    bad += (at.origin[0] && !str_starts(str_c(at.origin), S("http://a.localhost"))) ||
           (fill.origin[0] && !str_starts(str_c(fill.origin), S("http://a.localhost")));
    page_pick(p, 1, 1, 0, &pick, &out);
    page_find(p, S("text"), true, false, &index);
    buf_free(&out);
}

/**
 * A tab that a sandboxed frame has opened stays in that sandbox, whatever its renderer says of it.
 * @return (void)
 */
static void test_sandbox(void) {
    char url[64];
    B = browser_new(&(BrowserConfig){.insecure_test_mode = true});
    browser_use_processes(B, true);
    snprintf(url, sizeof url, "http://a.localhost:%d/box/1", srv_port);
    tabs[0] = page_new(B, &(PageHost){0}, 5, 5, 1);
    page_navigate(tabs[0], str_c(url));
    CHECK(!page_in_sandbox(tabs[0]));
    for (const f64 end = now_ms() + 10000;
         now_ms() < end && !str_ends(page_url(tabs[0])->href, S("/box/3"));)
        run_for(20);
    CHECK(str_ends(page_url(tabs[0])->href, S("/box/3")));
    CHECK(page_in_sandbox(tabs[0]));
    page_free(tabs[0]);
    tabs[0] = NULL;
    browser_free(B);
}

/**
 * Let renderers lie for a while; those that go too far are ended, and the page is loaded again.
 * @param seconds (int)
 * @return (void)
 */
static void test_liars(int seconds) {
    char url[64];
    int ended = 0, rounds = 0;
    log_level = LOG_ERROR;
    B         = browser_new(&(BrowserConfig){.insecure_test_mode = true});
    browser_use_processes(B, true);
    snprintf(url, sizeof url, "http://a.localhost:%d/", srv_port);
    for (size_t i = 0; i < 2; i++)
        tabs[i] = page_new(B, &host, 5, 5, 1);
    for (const f64 end = now_ms() + seconds * 1000; now_ms() < end; rounds++) {
        for (size_t i = 0; i < 2; i++)
            if (!page_is_far(tabs[i]))
                page_navigate(tabs[i], str_c(url));
        run_for(20);
        for (size_t i = 0; i < 2; i++)
            if (page_is_far(tabs[i]))
                use(tabs[i]);
            else
                ended++;
    }
    printf("  %d rounds, %d calls of the host, %d times ended\n", rounds, calls, ended);
    CHECK(calls > 0 && ended > 0);
    CHECK(bad == 0);
    for (size_t i = 0; i < ARRAY_LEN(tabs); i++)
        if (tabs[i])
            page_free(tabs[i]);
    memset(tabs, 0, sizeof tabs);
    browser_free(B);
}

/**
 * Be the child, or test.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    static const SbWork works[] = {{SB_RENDERER_JIT, &renderer_page_protocol, taken_over, NULL}};
    liar_protocol               = &renderer_page_protocol;
    liar_block                  = likely;
    liar_text                   = said;
    if (argc == 2 && !strncmp(argv[1], "--sandbox", 9))
        return sandbox_child_main(argc, argv, works, ARRAY_LEN(works));
    srv_start(routes);
    CHECK(use_own_copy(argv[0]));
    CHECK(use_liars(argv[0]));
    test_sandbox();
    test_liars(argc > 1 ? atoi(argv[1]) : 6);
    sandbox_cool();
    TEST_DONE();
}
