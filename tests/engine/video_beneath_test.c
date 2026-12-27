#include "engine.h"
#include "../test.h"
#include "server.h"
#include "../media/make.h"
#include "../media/standin.h"

enum { W = 600, H = 400 };

static Route routes[] = {
    {"/page", "text/html",
     "<!doctype html><body style='margin:0;background:linear-gradient(#fff,#28c)'>"
     "<div id=d style='position:relative;width:400px'><video id=v muted loop src=/v.mp4 width=400 "
     "height=300 style='display:block'></video><p id=o style='position:absolute;left:30px;top:"
     "40px;width:200px;height:90px;margin:0'></p></div><div style='height:2000px'></div>"
     "<script>const v = document.getElementById('v'), o = document.getElementById('o'), d = "
     "document.getElementById('d'); let ok = false; v.oncanplaythrough = () => ok = true;"
     "</script>",
     0, 0, NULL, 0},
    {"/outer", "text/html",
     "<!doctype html><body style='margin:20px'><iframe src=/page width=450 height=330 "
     "style='border:5px solid red;border-radius:30px'></iframe>",
     0, 0, NULL, 0},
    {"/v.mp4", "video/mp4", "@binary", 0, 0, NULL, 0},
    {.path = NULL}};

static Browser* B;
static int news, repaints;

/**
 * PageHost.video: count.
 * @param ud (void*)
 * @return (void)
 */
static void h_video(void* ud) {
    UNUSED(ud);
    news++;
}

/**
 * Open a page of the tests in a new tab.
 * @param path (const char*)
 * @return (Page*)
 */
static Page* fresh(const char* path) {
    Page* p = page_new(B, &(PageHost){.video = h_video}, W, H, 1);
    Buf u   = {0};
    buf_printf(&u, "http://localhost:%d%s", srv_port, path);
    page_navigate(p, buf_str(&u));
    CHECK(page_run(p, 8000));
    buf_free(&u);
    return p;
}

/**
 * Run a script in a page.
 * @param p (Page*)
 * @param js (const char*)
 * @return (void)
 */
static void run(Page* p, const char* js) {
    Buf b = {0};
    page_eval(p, str_c(js), &b);
    buf_free(&b);
}

/**
 * Wait until the video of a page has all it needs to play: a page can be at rest before.
 * @param p (Page*)
 * @param doc (const char*) the document it is in
 * @return (void)
 */
static void ready(Page* p, const char* doc) {
    char js[100];
    bool on = false;
    snprintf(js, sizeof js, "%s.getElementById('v').readyState == 4", doc);
    for (const f64 end = now_ms() + 8000; !on && now_ms() < end;) {
        Buf b = {0};
        page_run(p, 50);
        page_eval(p, str_c(js), &b);
        on = str_eq(buf_str(&b), S("true"));
        buf_free(&b);
    }
    CHECK(on);
}

/**
 * Paint a page the way a window does, and put its videos and it together.
 * @param p (Page*)
 * @param nv (int*) how many videos lie beneath it
 * @return (Surface*)
 */
static Surface* joined(Page* p, int* nv) {
    Surface *face = surface_new(W, H), *out = surface_new(W, H);
    CanvasSum shown = {0};
    page_sum(p, W, H);
    page_paint_over(p, face, &shown);
    const PageVideo* v = page_videos(p, nv);
    Canvas* c          = canvas_new(out);
    const Rect all     = {0, 0, W, H};
    for (int i = 0; i < *nv; i++)
        canvas_draw_image(c, v[i].f->s, (Rect){0, 0, 8, 6}, v[i].at, true);
    canvas_draw_image(c, face, all, all, false);
    canvas_free(c);
    canvas_sum_free(&shown);
    surface_free(face);
    return out;
}

/**
 * Tell whether two pictures are the same but for rounding.
 * @param a (const Surface*)
 * @param b (const Surface*)
 * @return (bool)
 */
static bool alike(const Surface* a, const Surface* b) {
    int bad = 0;
    for (int i = 0; i < a->stride * a->h; i++)
        for (int k = 0; k < 32; k += 8)
            bad += abs((int)(a->px[i] >> k & 255) - (int)(b->px[i] >> k & 255)) > 2;
    if (bad)
        printf("  %d values differ\n", bad);
    return !bad;
}

/**
 * Check that a page looks the same both ways, with so many videos beneath it.
 * @param p (Page*)
 * @param js (const char*) run before
 * @param want (int)
 * @return (void)
 */
static void look(Page* p, const char* js, int want) {
    int n;
    run(p, js);
    page_run(p, 60);
    Surface *a = joined(p, &n), *b = surface_new(W, H);
    page_paint(p, b);
    const bool same = alike(a, b);
    if (!same || n != want)
        printf("  %s: %d beneath, not %d\n", js, n, want);
    CHECK(same && n == want);
    surface_free(a);
    surface_free(b);
}

/**
 * Open a page of the tests and wait until its video has a picture that lies beneath.
 * @param path (const char*)
 * @return (Page*)
 */
static Page* shown(const char* path) {
    Page* p = fresh(path);
    int n   = 0;
    for (const f64 end = now_ms() + 10000; !n && now_ms() < end;) {
        page_run(p, 50);
        surface_free(joined(p, &n));
    }
    page_run(p, 500);
    return p;
}

/**
 * What lies over, clips or changes a video.
 * @return (void)
 */
static void test_looks(void) {
    Page* p = shown("/page");
    look(p, "1", 1);
    look(p, "o.style.background = '#f008'; o.textContent = 'over it'", 1);
    look(p, "v.style.borderRadius = '40px'", 1);
    look(p, "v.style.objectFit = 'cover'; v.style.height = '200px'", 1);
    look(p, "scrollTo(0, 70)", 1);
    look(p, "v.style.transform = 'scale(.5)'", 1);
    look(p, "v.style.transform = 'rotate(9deg)'", 0);
    look(p, "v.style.transform = ''; d.style.opacity = .5", 0);
    look(p, "d.style.opacity = ''; v.style.filter = 'invert(1)'", 0);
    look(p, "v.style.filter = ''; o.style.mixBlendMode = 'multiply'", 0);
    look(p, "o.style.mixBlendMode = ''; o.style.backdropFilter = 'invert(1)'", 0);
    look(p, "o.style.backdropFilter = ''; 1", 0);
    for (const f64 end = now_ms() + 1100; now_ms() < end;)
        page_run(p, 20);
    look(p, "o.style.color = 'blue'", 1);
    look(p, "v.style.visibility = 'hidden'", 0);
    look(p, "v.style.visibility = ''; d.append(v.cloneNode())", 1);
    look(p, "d.textContent = ''", 0);
    page_free(p);
    p = shown("/outer");
    look(p, "1", 1);
    page_free(p);
}

/**
 * While a video plays its pictures change and the page is left alone; without a host that shows
 * them the page is painted.
 * @return (void)
 */
static void test_playing(void) {
    for (int beneath = 1; beneath >= 0; beneath--) {
        browser_videos_beneath(B, beneath);
        Page* p = fresh("/page");
        int n, other = 0;
        const MediaFrame* last = NULL;
        ready(p, "document");
        run(p, "v.play()");
        page_run(p, 500);
        surface_free(joined(p, &n));
        CHECK(n == beneath);
        news = repaints = 0;
        for (const f64 end = now_ms() + 800; now_ms() < end;) {
            page_run(p, 10);
            if (page_needs_paint(p)) {
                repaints++;
                surface_free(joined(p, &n));
            }
            if (!page_video_news(p))
                continue;
            const PageVideo* v = page_videos(p, &n);
            other += n && v->f != last;
            last = n ? v->f : NULL;
        }
        printf("  beneath %d: %d told, %d pictures, %d paintings\n", beneath, news, other,
               repaints);
        CHECK(beneath ? other > 5 && news >= other && repaints < 3 : !news && repaints > 5);
        page_free(p);
    }
    browser_videos_beneath(B, true);
}

/**
 * Run the tests.
 * @return (int)
 */
int main(void) {
    Buf b = {0};
    make_file(&b, MAKE_MP4, 50);
    srv_binary = buf_str(&b);
    srv_start(routes);
    fake_native = &fake_native;
    media_set_platform(&fake);
    media_set_silent(true);
    B = browser_new(&(BrowserConfig){.insecure_test_mode = true});
    browser_videos_beneath(B, true);
    test_looks();
    test_playing();
    browser_free(B);
    buf_free(&b);
    CHECK(__atomic_load_n(&frames, __ATOMIC_SEQ_CST) == 0);
    TEST_DONE();
}
