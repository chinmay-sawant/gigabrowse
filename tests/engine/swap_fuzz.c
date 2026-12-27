#include "engine.h"
#include "os.h"
#include "../test.h"
#include "server.h"

#define LOOK                                                                                       \
    "<style>@view-transition{navigation:auto;types:a b}div{width:90px;height:60px;"                \
    "view-transition-name:match-element;view-transition-class:k l}#n{view-transition-name:n}"      \
    ":root:active-view-transition-type(a){color:red}.bare{view-transition-name:none}"              \
    "::view-transition-group(.k):only-child{color:blue}"                                           \
    "::view-transition-old(*){animation-duration:30ms}</style>"
#define BODY                                                                                       \
    "<div id=n>n</div><div id=m>m</div><a id=l href='#x'>l</a><iframe id=f src=/in></iframe>"      \
    "<form id=o method=post action=/two><button id=s>s</button></form>"                            \
    "<script>const doc = document, root = () => doc.documentElement, nav = navigation;"            \
    "const act = i => { try { return acts[i % acts.length]() } catch (e) {} };"                    \
    "const some = () => act(Math.random() * 1e6 | 0);"                                             \
    "const late = () => new Promise(r => setTimeout(r, Math.random() * 20));"                      \
    "const vt = f => doc.startViewTransition(f); var kept = [], deep = 0;"                         \
    "const once = f => { if (deep < 3) { deep++; try { return f() } finally { deep-- } } };"

static const Route routes[] = {
    {"/one", "text/html", LOOK BODY "</script>", 0, 0, "Cache-Control: max-age=60\r\n", 0},
    {"/two", "text/html", LOOK "<p>two" BODY "</script>", 0, 0, "Cache-Control: max-age=60\r\n", 0},
    {"/in", "text/html", LOOK "<div id=n>in</div>", 0, 0, "Cache-Control: max-age=60\r\n", 0},
    {0}};

static const char* const acts[] = {
    "vt(some)",
    "vt(() => once(some))",
    "vt(async () => { await late(); once(some) })",
    "vt({update: some, types: ['a', 'c']})",
    "vt(() => Promise.reject(1)).ready.catch(() => once(some))",
    "kept.push(vt()); kept.at(-1).waitUntil(late())",
    "kept.at(-1).types.add('x').add('b'); kept.at(-1).types.clear()",
    "for (const t of kept) t.skipTransition()",
    "doc.activeViewTransition.finished.then(some)",
    "f.contentDocument.startViewTransition(some)",
    "f.contentDocument.startViewTransition(() => f.remove())",
    "f.contentDocument.body.append(n)",
    "f.contentWindow.navigation.navigate('?' + Math.random(), {state: [1]})",
    "f.contentWindow.navigation.onnavigate = e => e.intercept({handler: () => f.remove()})",
    "f.contentWindow.navigation.onnavigate = () => f.remove()",
    "doc.body.append(f, n, m)",
    "n.remove()",
    "root().remove()",
    "const r = root(); r.remove(); doc.append(r)",
    "root().replaceWith(root().cloneNode(true))",
    "root().classList.toggle('bare')",
    "doc.body.innerHTML = '<div id=n>x</div>'.repeat(3)",
    "n.style.cssText = 'transform:scale(1e-9);width:1e30px;height:1e30px'",
    "n.style.cssText = 'transform:matrix(0,0,0,0,0,0)'",
    "n.style.cssText = 'transform:rotate3d(1,1,0,60deg);transform-style:preserve-3d'",
    "n.style.cssText = 'display:none'",
    "n.style.cssText = 'content-visibility:auto;filter:blur(9px);overflow:scroll'",
    "m.style.cssText = 'view-transition-name:n'",
    "m.style.cssText = 'position:fixed;writing-mode:vertical-rl;direction:rtl'",
    "m.attachShadow({mode: 'open'}).innerHTML = '<div style=\"view-transition-name:q\">q</div>'",
    "root().animate({opacity: [0, 1]}, {duration: 30, pseudoElement: '::view-transition-new(n)'})",
    "kept.a = doc.getAnimations({subtree: true})",
    "for (const a of kept.a) { a.effect.getKeyframes(); a.play(); a.currentTime = 5; a.reverse() }",
    "for (const a of kept.a) { a.effect.target = m; a.finish(); a.effect.updateTiming({delay: 9}) "
    "}",
    "getComputedStyle(root(), '::view-transition-old(n)').transform",
    "kept.s = getComputedStyle(root(), '::view-transition-group(n)')",
    "kept.s.width + kept.s.transform",
    "doc.elementsFromPoint(20, 20)",
    "nav.onnavigate = e => { e.intercept({handler: late}); once(some) }",
    "nav.onnavigate = e => e.intercept({handler: some})",
    "nav.onnavigate = e => e.intercept({handler: late, scroll: 'manual', focusReset: 'manual'})",
    "nav.onnavigate = e => e.intercept({precommitHandler: async c => { await late();"
    " c.redirect('#r', {state: 5, history: 'replace'}); c.addHandler(some) }, handler: some})",
    "nav.onnavigate = e => e.intercept({precommitHandler: some})",
    "nav.onnavigate = e => { e.signal.onabort = some; e.preventDefault() }",
    "nav.onnavigate = e => { kept.e = e; once(some) }",
    "nav.onnavigate = null",
    "kept.e.intercept()",
    "kept.e.scroll()",
    "nav.onnavigateerror = () => once(some)",
    "nav.onnavigatesuccess = () => once(some)",
    "nav.oncurrententrychange = () => once(some)",
    "for (const e of nav.entries()) e.ondispose = () => once(some)",
    "nav.navigate('#' + Math.random(), {state: {a: [1, 2]}, info: kept}).finished.then(some, some)",
    "nav.navigate('#x', {history: 'push'})",
    "nav.navigate('/two', {state: 3})",
    "nav.navigate('/two', {get state() { once(some); return 1 }})",
    "nav.reload({state: 2})",
    "nav.back().committed.then(some, some)",
    "nav.forward()",
    "nav.traverseTo(nav.entries()[0].key).finished.catch(some)",
    "nav.updateCurrentEntry({state: kept.length})",
    "kept.n = nav.entries(); kept.n.map(e => e.getState() + e.index + e.url + e.sameDocument)",
    "nav.transition.finished.then(some, some)",
    "nav.activation.from.getState()",
    "history.pushState(1, '', '#' + Math.random())",
    "history.replaceState({}, '', '/one')",
    "history.back()",
    "history.go(-2)",
    "location.hash = Math.random()",
    "location.href = '/two'",
    "location.href = '/one'",
    "location.replace('/two#y')",
    "l.click()",
    "s.click()",
    "stop()",
    "doc.open(); doc.write('<div id=n>w</div>'); doc.close()",
    "scrollTo(0, 50); n.style.height = '4000px'",
    "onpageswap = e => { kept.w = e; once(some) }",
    "onpageswap = e => { e.viewTransition.skipTransition(); stop() }",
    "onpageswap = e => { e.viewTransition.types.add('z'); root().remove() }",
    "onpagehide = some",
    "onpageshow = some",
    "onpagereveal = some",
    "onpopstate = some",
    "onhashchange = some",
    "Set.prototype[Symbol.iterator] = function* () { once(some); yield 'k' }",
    "window.Set = function () { once(some); return {add() { once(some) }} }",
};

static u32 g_seed;

/**
 * Return a random number below n.
 * @param n (int)
 * @return (int)
 */
static int rnd(int n) {
    g_seed = g_seed * 1664525u + 1013904223u;
    return (int)((g_seed >> 8) % (u32)n);
}

/**
 * Have the user open a path.
 * @param p (Page*)
 * @param path (const char*)
 * @return (void)
 */
static void open_path(Page* p, const char* path) {
    char url[100];
    snprintf(url, sizeof url, "http://a.localhost:%d%s", srv_port, path);
    page_navigate(p, str_c(url));
    page_run(p, 2000);
}

/**
 * Run a script in a page; what comes of it does not matter.
 * @param p (Page*)
 * @param js (Str)
 * @return (void)
 */
static void run(Page* p, Str js) {
    Buf out = {0};
    page_eval(p, js, &out);
    buf_free(&out);
}

/**
 * Give the page the list of what it can do; it is gone with the document.
 * @param p (Page*)
 * @return (void)
 */
static void teach(Page* p) {
    Buf b = {0};
    buf_puts(&b, S("var acts = window.acts || ["));
    for (size_t i = 0; i < ARRAY_LEN(acts); i++)
        buf_printf(&b, "() => { %s },", acts[i]);
    buf_puts(&b, S("]; 0"));
    run(p, buf_str(&b));
    buf_free(&b);
}

/**
 * Do what comes from outside: the user, the window and the clock.
 * @param p (Page*)
 * @param s (Surface*)
 * @return (void)
 */
static void outside(Page* p, Surface* s) {
    switch (rnd(12)) {
    case 0:
        page_go(p, rnd(2) ? 1 : -1);
        break;
    case 1:
        page_show(p, false);
        page_step(p, 1);
        page_show(p, true);
        break;
    case 2:
        page_resize(p, 200 + rnd(200), 200, 1);
        break;
    case 3:
        page_stop(p);
        break;
    case 4:
        page_reload(p, rnd(2));
        break;
    default:
        break;
    }
    for (int i = rnd(6); i-- > 0;) {
        page_step(p, 3);
        if (page_needs_paint(p))
            page_paint(p, s);
        os_sleep(1);
    }
}

/**
 * Let one tab do random things.
 * @param b (Browser*)
 * @param s (Surface*)
 * @return (void)
 */
static void round_of(Browser* b, Surface* s) {
    Page* p = page_new(b, &(PageHost){0}, 400, 300, 1);
    open_path(p, "/one");
    for (int i = 0; i < 25; i++) {
        char js[40];
        teach(p);
        snprintf(js, sizeof js, "act(%d); 0", rnd((int)ARRAY_LEN(acts)));
        run(p, str_c(js));
        if (!rnd(3))
            js_gc(browser_runtime(b));
        outside(p, s);
    }
    if (rnd(2)) {
        Buf out = {0};
        open_path(p, "/two");
        page_eval(p, S("document.querySelector('p').firstChild.data"), &out);
        CHECK_STR(buf_str(&out), S("two"));
        buf_free(&out);
    }
    page_free(p);
}

/**
 * Run the rounds, for a minute at most.
 * @return (int)
 */
int main(void) {
    const int rounds = getenv("FUZZ") ? atoi(getenv("FUZZ")) : 25;
    const u32 first  = getenv("SEED") ? (u32)atoi(getenv("SEED")) : 1;
    srv_start(routes);
    Browser* b   = browser_new(&(BrowserConfig){.insecure_test_mode = true});
    Surface* s   = surface_new(400, 300);
    const f64 t0 = now_ms();
    for (int i = 0; i < rounds && now_ms() - t0 < 60000; i++) {
        g_seed = (first + (u32)i) * 7919;
        if (getenv("FUZZ"))
            printf("seed %u\n", first + (u32)i);
        fflush(stdout);
        round_of(b, s);
    }
    surface_free(s);
    browser_free(b);
    TEST_DONE();
}
