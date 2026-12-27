#include "input_page.h"
#include "os.h"
#include "image.h"

/**
 * Paint the page as it is now; the caller frees the picture. A PNG goes to $SHOTS.
 * @param name (const char*)
 * @return (Surface*)
 */
static Surface* shot(const char* name) {
    Surface* s = surface_new(800, 600);
    page_paint(P, s);
    if (getenv("SHOTS")) {
        Buf b = {0}, to = {0};
        png_encode(s, &b);
        buf_printf(&to, "%s/%s.png", getenv("SHOTS"), name);
        buf_putc(&to, 0);
        file_write(to.p, buf_str(&b));
        buf_free(&b);
        buf_free(&to);
    }
    return s;
}

/**
 * Return a pixel of the page as it is painted now, as 0xRRGGBB.
 * @param name (const char*) of the PNG
 * @param x (int)
 * @param y (int)
 * @return (u32)
 */
static u32 pixel(const char* name, int x, int y) {
    Surface* s  = shot(name);
    const u32 p = s->px[y * s->stride + x] & 0xFFFFFF;
    surface_free(s);
    return p;
}

/**
 * Let the page run for some time, also when it has nothing to do.
 * @param ms (f64)
 * @return (void)
 */
static void run(f64 ms) {
    for (const f64 end = now_ms() + ms; now_ms() < end; os_sleep(2))
        page_step(P, 20);
}

#define SQUARE                                                                                     \
    "<style>#a{position:absolute;left:100px;top:100px;width:100px;height:100px;"                   \
    "background:rgb(255,0,0);view-transition-name:box}.b #a{left:500px;top:300px;width:200px;"     \
    "height:200px;background:rgb(0,128,0)}body{background:rgb(255,255,255)}"                       \
    "::view-transition-group(*),::view-transition-old(*),::view-transition-new(*)"                 \
    "{animation-timing-function:linear}"

#define GO                                                                                         \
    "var t = document.startViewTransition(() => { log('update'); "                                 \
    "document.body.className = 'b'; });"                                                           \
    "for (const k of ['updateCallbackDone', 'ready', 'finished'])"                                 \
    "    t[k].then(() => log(k), e => log(k + ' ' + e.name));"

/**
 * Check that a square moves from the one place to the other, and that all is over then.
 * @return (void)
 */
static void t_moves(void) {
    load(SQUARE "::view-transition-group(box){animation-duration:600ms}</style><div id=a></div>");
    js(GO);
    CHECK(str_eq(js("String(document.activeViewTransition === t)"), S("true")));
    run(250);
    LOGGED("update updateCallbackDone ready");
    CHECK_STR(js("getComputedStyle(document.documentElement, '::view-transition-group(box)')"
                 ".position"),
              S("absolute"));
    js("for (const a of document.getAnimations()) { a.pause(); a.currentTime = 0 }");
    run(40);
    CHECK(pixel("moves-0", 150, 150) == 0xFF0000);
    CHECK(pixel("moves-0", 600, 400) == 0xFFFFFF);
    js("for (const a of document.getAnimations()) a.currentTime = 300");
    run(40);
    const u32 mid = pixel("moves-1", 375, 275);
    CHECK(mid != 0xFFFFFF && mid != 0xFF0000);
    CHECK(pixel("moves-1", 150, 150) == 0xFFFFFF);
    js("for (const a of document.getAnimations()) a.finish()");
    run(80);
    LOGGED("finished");
    CHECK(pixel("moves-2", 600, 400) == 0x008000);
    CHECK_STR(js("String(document.activeViewTransition)"), S("null"));
    CHECK(!page_document(P)->transition);
}

/**
 * Check that the new page can come in from the side without covering the old one.
 * @return (void)
 */
static void t_slides(void) {
    load("<style>html{background:rgb(0,0,255)}html.g{background:rgb(0,128,0)}"
         "::view-transition-old(root),::view-transition-new(root){animation:none}"
         "::view-transition-group(root){animation:500s linear s}@keyframes s{to{opacity:1}}"
         "::view-transition-new(root){transform:translateX(50%)}</style>");
    js("document.startViewTransition(() => document.documentElement.className = 'g')");
    run(300);
    CHECK(pixel("slides", 200, 300) == 0x0000FF);
    CHECK(pixel("slides", 600, 300) == 0x008000);
}

/**
 * Check that script can open the new look of a page in a circle, as pages do for light and dark.
 * @return (void)
 */
static void t_circle(void) {
    load("<style>html{background:rgb(0,0,255)}html.g{background:rgb(0,128,0)}"
         "::view-transition-old(root),::view-transition-new(root){animation:none;"
         "mix-blend-mode:normal}</style>");
    js("var a, t = document.startViewTransition(() => document.documentElement.className = 'g');"
       "t.ready.then(() => { a = document.documentElement.animate({clipPath:"
       "  ['circle(0px at 100px 100px)', 'circle(400px at 100px 100px)']},"
       "  {duration: 1000, pseudoElement: '::view-transition-new(root)'});"
       "  a.pause(); a.currentTime = 500 }); t.finished.then(() => log('over'))");
    run(300);
    CHECK(pixel("circle", 100, 200) == 0x008000);
    CHECK(pixel("circle", 100, 400) == 0x0000FF);
    js("a.finish()");
    run(80);
    LOGGED("over");
    CHECK(pixel("circle-over", 100, 400) == 0x008000);
}

/**
 * Check that who wants less motion gets the change without the way.
 * @return (void)
 */
static void t_less(void) {
    browser_set_comfort(B, true, false);
    load(SQUARE "</style><div id=a></div>");
    js("document.startViewTransition(() => document.body.className = 'b').ready"
       ".then(() => document.getAnimations().forEach(a => { a.pause(); a.currentTime = 100 }))");
    run(300);
    CHECK_STR(js("[...new Set(document.getAnimations().map(a => a.animationName))].filter(n => "
                 "n.includes('group')).length"),
              S("0"));
    CHECK(pixel("less-moves", 375, 275) == 0xFFFFFF);
    CHECK(pixel("less-moves", 600, 400) != 0xFFFFFF);
    browser_set_comfort(B, false, false);
}

/**
 * Check names that elements get from the browser, and classes.
 * @return (void)
 */
static void t_names(void) {
    load("<style>.i{view-transition-name:auto;view-transition-class:one two;height:50px}"
         ":root{view-transition-name:none}::view-transition{background:rgb(0,0,255)}"
         "::view-transition-group(.two){animation-play-state:paused}"
         ".s .i:first-child{order:2}main{display:flex;flex-direction:column}</style>"
         "<main><div class=i></div><div class=i id=x></div></main>");
    js("var t = document.startViewTransition(() => "
       "{ document.querySelector('main').className = 's' })");
    run(400);
    CHECK_STR(js("document.getAnimations().filter(a => a.playState == 'paused').length"), S("10"));
    CHECK_STR(js("getComputedStyle(document.documentElement, '::view-transition-group"
                 "(-ua-auto-id-x)').width"),
              S("800px"));
    CHECK(pixel("names", 400, 300) == 0x0000FF);
}

/**
 * Check that a page in which everything wants to be part of a transition is refused it soon.
 * @return (void)
 */
static void t_many(void) {
    load("<style>i{display:block;height:1px;view-transition-name:match-element}</style>");
    js("document.body.innerHTML = '<i></i>'.repeat(60000)");
    run(100);
    const f64 t0 = now_ms();
    js("document.startViewTransition().ready.catch(e => log(e.name))");
    for (int i = 0; i < 400 && !str_eq(js("String(document.activeViewTransition)"), S("null")); i++)
        run(5);
    printf("refused after %.0f ms\n", now_ms() - t0);
    LOGGED("InvalidStateError");
}

/**
 * Run the tests of view transitions.
 * @return (int)
 */
int main(void) {
    setup();
    t_moves();
    t_names();
    t_slides();
    t_circle();
    t_less();
    t_many();
    teardown();
    TEST_DONE();
}
