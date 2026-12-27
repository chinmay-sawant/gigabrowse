#include "engine.h"
#include "image.h"
#include "os.h"
#include "../test.h"
#include "server.h"

#define STYLE                                                                                      \
    "<style>body{margin:0;background:rgb(255,255,255)}#a{position:absolute;width:100px;"           \
    "height:100px;view-transition-name:box}"                                                       \
    "::view-transition-group(*),::view-transition-old(*),::view-transition-new(*)"                 \
    "{animation-timing-function:linear;animation-duration:400ms}"
#define TELL                                                                                       \
    "<script>onpageswap = e => sessionStorage.told = [e.type, !!e.viewTransition,"                 \
    " e.activation && e.activation.navigationType,"                                                \
    " e.activation && new URL(e.activation.entry.url).pathname].join(' ');"                        \
    "var seen = 'none', key = navigation.currentEntry.key;"                                        \
    "onpagereveal = e => { const t = e.viewTransition;"                                            \
    " seen = e.type + ' ' + (t ? [...t.types].join() || 'bare' : t);"                              \
    " t && t.ready.then(() => { seen += ' ready';"                                                 \
    "  for (const a of document.getAnimations()) { a.pause(); a.currentTime = 200 } });"           \
    " t && t.finished.then(() => seen += ' finished') }</script>"

static const Route routes[] = {
    {"/one", "text/html",
     STYLE "@view-transition{navigation:auto;types:out}#a{left:0;top:0;"
           "background:rgb(255,0,0)}</style><div id=a></div>" TELL,
     0, 0, "Cache-Control: max-age=60\r\n", 0},
    {"/two", "text/html",
     STYLE "@view-transition{navigation:auto;types:in far}#a{left:400px;top:200px;"
           "background:rgb(0,128,0)}</style><div id=a></div>" TELL,
     0, 0, "Cache-Control: max-age=60\r\n", 0},
    {"/plain", "text/html", STYLE "</style><p>plain" TELL, 0, 0, "Cache-Control: max-age=60\r\n",
     0},
    {"/broken", "text/html",
     STYLE "@view-transition{navigation:auto}body{background:rgb(0,0,255)}</style>"
           "<script>delete window.Set</script>",
     0, 0, NULL, 0},
    {"/goner", "text/html",
     STYLE "@view-transition{navigation:auto}</style><script>window.Set = function() {"
           "parent.gone = 1; frameElement.remove(); throw 1 }</script>",
     0, 0, NULL, 0},
    {"/late", "text/html",
     STYLE "@view-transition{navigation:auto}</style><script>onpageswap = () =>"
           "{ for (const t = Date.now(); Date.now() - t < 4300;); }</script>",
     0, 0, NULL, 0},
    {"/frame", "text/html", "<body style='margin:0'><iframe id=f src=/one width=600 height=400>", 0,
     0, NULL, 0},
    {0}};

/**
 * Evaluate a script in a page and return the result as text; valid until the next call.
 * @param p (Page*)
 * @param js (const char*)
 * @return (Str)
 */
static Str ev(Page* p, const char* js) {
    static Buf b;
    b.n = 0;
    page_eval(p, str_c(js), &b);
    return buf_str(&b);
}

/**
 * Let a page run and be painted for some time, also when it has nothing to do.
 * @param p (Page*)
 * @param ms (f64)
 * @return (void)
 */
static void run(Page* p, f64 ms) {
    Surface* s = surface_new(800, 600);
    for (const f64 end = now_ms() + ms; now_ms() < end; os_sleep(2)) {
        page_step(p, 20);
        if (page_needs_paint(p))
            page_paint(p, s);
    }
    surface_free(s);
}

/**
 * Have the user open a path of a host, and wait until it is shown.
 * @param p (Page*)
 * @param host (const char*)
 * @param path (const char*)
 * @return (void)
 */
static void open_at(Page* p, const char* host, const char* path) {
    char url[200];
    snprintf(url, sizeof url, "http://%s.localhost:%d%s", host, srv_port, path);
    page_navigate(p, str_c(url));
    page_run(p, 5000);
    run(p, 60);
}

/**
 * Have the page itself go somewhere, and wait until that is shown.
 * @param p (Page*)
 * @param js (const char*)
 * @return (void)
 */
static void by_page(Page* p, const char* js) {
    ev(p, js);
    run(p, 400);
}

/**
 * Paint the page and return a pixel as 0xRRGGBB; the picture goes to $SHOTS.
 * @param p (Page*)
 * @param name (const char*)
 * @param x (int)
 * @param y (int)
 * @return (u32)
 */
static u32 pixel(Page* p, const char* name, int x, int y) {
    Surface* s = surface_new(800, 600);
    page_paint(p, s);
    if (getenv("SHOTS")) {
        Buf b = {0}, to = {0};
        png_encode(s, &b);
        buf_printf(&to, "%s/%s.png", getenv("SHOTS"), name);
        buf_putc(&to, 0);
        file_write(to.p, buf_str(&b));
        buf_free(&b);
        buf_free(&to);
    }
    const u32 c = s->px[y * s->stride + x] & 0xFFFFFF;
    surface_free(s);
    return c;
}

/**
 * Check that a square moves from its place in one document to that in the next.
 * @param p (Page*)
 * @return (void)
 */
static void t_moves(Page* p) {
    open_at(p, "a", "/one");
    CHECK_STR(ev(p, "seen"), S("pagereveal null"));
    by_page(p, "location.href = '/two'");
    CHECK_STR(ev(p, "sessionStorage.told"), S("pageswap true push /two"));
    CHECK_STR(ev(p, "seen"), S("pagereveal in,far ready"));
    const u32 mid = pixel(p, "across", 250, 150);
    CHECK(mid != 0xFFFFFF && mid != 0xFF0000 && mid != 0x008000);
    CHECK(pixel(p, "across", 50, 50) == 0xFFFFFF && pixel(p, "across", 450, 250) == 0xFFFFFF);
    ev(p, "for (const a of document.getAnimations()) a.finish()");
    run(p, 100);
    CHECK_STR(ev(p, "seen"), S("pagereveal in,far ready finished"));
    CHECK(pixel(p, "arrived", 450, 250) == 0x008000);
    CHECK(!page_document(p)->transition);
}

/**
 * Check the way back, to a document that rested, by the user's own button.
 * @param p (Page*)
 * @return (void)
 */
static void t_back(Page* p) {
    CHECK(page_go(p, -1));
    run(p, 400);
    CHECK_STR(ev(p, "location.pathname + ' ' + seen"), S("/one pagereveal out ready"));
    CHECK_STR(ev(p, "sessionStorage.told"), S("pageswap true traverse /one"));
    CHECK_STR(ev(p, "navigation.currentEntry.key == key ? 'same' : 'other'"), S("same"));
    ev(p, "document.activeViewTransition.skipTransition()");
    run(p, 60);
    CHECK(pixel(p, "back", 50, 50) == 0xFF0000);
}

/**
 * Check when there is none: other origins, documents that do not want it, addresses that the user
 * types, reloads, and pages that take too long. Other origins are not told of either.
 * @param p (Page*)
 * @return (void)
 */
static void t_not(Page* p) {
    by_page(p, "location.href = '/plain'");
    CHECK_STR(ev(p, "sessionStorage.told + '|' + seen"),
              S("pageswap true push /plain|pagereveal null"));
    by_page(p, "location.href = '/one'");
    CHECK_STR(ev(p, "sessionStorage.told + '|' + seen"),
              S("pageswap false push /one|pagereveal null"));
    open_at(p, "a", "/two");
    CHECK_STR(ev(p, "sessionStorage.told + '|' + seen"),
              S("pageswap false push /two|pagereveal null"));
    by_page(p, "location.reload()");
    CHECK_STR(ev(p, "sessionStorage.told + '|' + seen"),
              S("pageswap false reload /two|pagereveal null"));
    const Str key = ev(p, "key");
    char mine[64], go[200];
    snprintf(mine, sizeof mine, STR_FMT, STR_ARG(key));
    snprintf(go, sizeof go, "location.replace('http://b.localhost:%d/one')", srv_port);
    by_page(p, go);
    CHECK_STR(ev(p, "seen"), S("pagereveal null"));
    CHECK(!str_eq(ev(p, "key"), str_c(mine)));
    CHECK_STR(ev(p, "navigation.entries().length + String(navigation.activation.from)"),
              S("1null"));
    open_at(p, "a", "/plain");
    CHECK_STR(ev(p, "sessionStorage.told"), S("pageswap false  "));
    open_at(p, "a", "/late");
    ev(p, "location.href = '/two'");
    run(p, 4700);
    CHECK_STR(ev(p, "location.pathname + seen"), S("/twopagereveal null"));
}

/**
 * Check a document whose script has broken what a transition is made of: it is shown without one.
 * @param p (Page*)
 * @return (void)
 */
static void t_broken(Page* p) {
    open_at(p, "a", "/one");
    by_page(p, "location.href = '/broken'");
    CHECK_STR(ev(p, "location.pathname + document.activeViewTransition"), S("/brokennull"));
    CHECK(pixel(p, "broken", 300, 300) == 0x0000FF);
    ev(p, "document.body.style.background = 'rgb(0,128,0)'");
    for (int i = 0; i < 100 && !page_needs_paint(p); i++) {
        os_sleep(5);
        page_step(p, 5);
    }
    CHECK(page_needs_paint(p));
    CHECK(pixel(p, "broken", 300, 300) == 0x008000);
}

/**
 * Check that the first document of a tab is told the key of its place, which nobody asked for yet.
 * @param b (Browser*)
 * @return (void)
 */
static void t_key(Browser* b) {
    Page* p = page_new(b, &(PageHost){0}, 800, 600, 1);
    open_at(p, "a", "/late");
    by_page(p, "onpageswap = e => sessionStorage.told = e.activation.entry.key.length;"
               "location.reload()");
    CHECK_STR(ev(p, "sessionStorage.told"), S("36"));
    page_free(p);
}

/**
 * Check a frame, whose documents follow each other as those of a tab do.
 * @param p (Page*)
 * @return (void)
 */
static void t_frame(Page* p) {
    open_at(p, "a", "/frame");
    by_page(p, "f.src = '/two'");
    CHECK_STR(ev(p, "f.contentWindow.seen"), S("pagereveal in,far ready"));
    const u32 mid = pixel(p, "frame", 252, 152);
    CHECK(mid != 0xFFFFFF && mid != 0xFF0000 && mid != 0x008000);
    by_page(p, "f.src = '/goner'");
    CHECK_STR(ev(p, "gone + ' ' + frames.length"), S("1 0"));
}

/**
 * Check that who wants less motion gets the change without the way.
 * @param b (Browser*)
 * @param p (Page*)
 * @return (void)
 */
static void t_less(Browser* b, Page* p) {
    browser_set_comfort(b, true, false);
    open_at(p, "a", "/one");
    by_page(p, "location.href = '/two'");
    CHECK_STR(ev(p, "seen"), S("pagereveal in,far ready"));
    CHECK(pixel(p, "less", 250, 150) == 0xFFFFFF);
    CHECK(pixel(p, "less", 450, 250) != 0xFFFFFF);
    browser_set_comfort(b, false, false);
}

/**
 * Check that a tab which is closed or goes elsewhere on the way frees everything.
 * @param b (Browser*)
 * @return (void)
 */
static void t_cut_short(Browser* b) {
    static const char* const acts[] = {
        "onpageswap = () => { location.href = '/plain' }; location.href = '/two'",
        "onpageswap = e => e.viewTransition.skipTransition(); location.href = '/two'",
        "onpageswap = () => document.documentElement.remove(); location.href = '/two'",
        "onpageswap = () => document.open(); location.href = '/two'",
        "onpagehide = () => history.back(); location.href = '/two'"};
    for (size_t i = 0; i < ARRAY_LEN(acts); i++) {
        Page* p = page_new(b, &(PageHost){0}, 800, 600, 1);
        open_at(p, "a", "/one");
        ev(p, acts[i]);
        run(p, 200);
        CHECK_STR(ev(p, "location.pathname"), S("/two"));
        ev(p, "location.href = '/one'");
        for (size_t k = 0; k <= i; k++)
            page_step(p, 5);
        page_free(p);
    }
}

/**
 * Check that a page cannot end what the user wants: by a way forth that it asked for just before,
 * or by stop().
 * @param p (Page*)
 * @return (void)
 */
static void t_user_first(Page* p) {
    open_at(p, "a", "/one");
    open_at(p, "a", "/plain");
    ev(p, "history.back()");
    run(p, 200);
    CHECK_STR(ev(p, "location.pathname"), S("/one"));
    ev(p, "navigation.forward()");
    open_at(p, "a", "/two");
    CHECK_STR(ev(p, "location.pathname + navigation.canGoForward"), S("/twofalse"));
    static const char* const holds[] = {"onpageswap = () => stop()", "onpagehide = () => stop()",
                                        "setInterval(stop, 0)"};
    for (size_t i = 0; i < ARRAY_LEN(holds); i++) {
        open_at(p, "a", "/one");
        ev(p, holds[i]);
        open_at(p, "a", "/plain");
        CHECK_STR(ev(p, "location.pathname"), S("/plain"));
    }
}

/**
 * Test documents that take the place of others.
 * @return (int)
 */
int main(void) {
    srv_start(routes);
    Browser* b = browser_new(&(BrowserConfig){.insecure_test_mode = true});
    Page* p    = page_new(b, &(PageHost){0}, 800, 600, 1);
    t_moves(p);
    t_back(p);
    t_not(p);
    t_broken(p);
    t_key(b);
    t_frame(p);
    t_less(b, p);
    t_user_first(p);
    t_cut_short(b);
    page_free(p);
    browser_free(b);
    TEST_DONE();
}
