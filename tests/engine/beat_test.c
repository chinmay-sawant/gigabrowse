#include "input_page.h"
#include "os.h"

enum { SPAN_MS = 600 };

#define BEAT (1000.0 / 120)

/**
 * Run the page as a host does whose screen takes a picture on every beat.
 * @param ms (f64)
 * @param busy (f64) ms that painting takes
 * @return (int) how often the page wanted to be painted
 */
static int beats(f64 ms, f64 busy) {
    static Surface* s;
    static CanvasSum shown;
    if (!s)
        s = surface_new(400, 300);
    int n         = 0;
    const f64 end = now_ms() + ms;
    for (f64 next = now_ms(); next < end; next += BEAT) {
        while (now_ms() < next) {
            page_step(P, 1);
            const f64 wait = MIN(MIN(page_next_wake(P), next) - now_ms(), 1);
            if (wait > 0)
                os_sleep(wait);
        }
        page_set_beat(P, now_ms(), BEAT);
        if (!page_needs_paint(P))
            continue;
        n++;
        page_sum(P, 400, 300);
        page_paint_over(P, s, &shown);
        for (const f64 done = now_ms() + busy; now_ms() < done;)
            ;
    }
    return n;
}

/**
 * Read the number of animation frames since the last call.
 * @return (int)
 */
static int frames(void) {
    Str n = js("{ const k = n; n = 0; k }");
    char text[16];
    snprintf(text, sizeof text, "%.*s", STR_ARG(n));
    return atoi(text);
}

/**
 * What moves out of sight costs little while energy is saved, and is not held up once something in
 * sight changes or the user does something.
 * @return (void)
 */
static void spared(void) {
    enum { USUAL = SPAN_MS / 25 };

    load("<style>@keyframes go { to { transform: rotate(1turn) } }</style><p id=t>text</p><div "
         "id=far style='position:absolute;top:3000px;width:50px;height:50px;background:red;"
         "animation:go 1s linear infinite'></div><script>let n = 0; requestAnimationFrame("
         "function f() { n++; requestAnimationFrame(f) })</script>");
    page_run(P, 100);
    page_resize(P, 400, 300, 1);
    beats(1300, 0);
    frames();
    beats(SPAN_MS, 0);
    CHECK(frames() > USUAL);
    browser_spare(B, true);
    beats(1400, 0);
    frames();
    beats(2 * SPAN_MS, 0);
    const int few = frames();
    printf("out of sight: %d frames in %d ms\n", few, 2 * SPAN_MS);
    CHECK(few >= 2 && few <= 8);
    page_mouse_move(P, &(MouseInfo){.x = 5, .y = 5});
    beats(SPAN_MS, 0);
    CHECK(frames() > USUAL);
    beats(1000, 0);
    frames();
    js("t.textContent = 'other'");
    beats(SPAN_MS, 0);
    CHECK(frames() > USUAL);
    page_scroll_to(P, 0, 2900, false);
    beats(1400, 0);
    frames();
    beats(SPAN_MS, 0);
    CHECK(frames() > USUAL);
    page_scroll_to(P, 0, 0, false);
    beats(1400, 0);
    browser_spare(B, false);
    frames();
    beats(SPAN_MS, 0);
    CHECK(frames() > USUAL);
}

/**
 * Run the tests. The numbers leave room for a computer with other work.
 * @return (int)
 */
int main(void) {
    setup();
    load("<div id=a style='position:absolute;width:9px;height:9px;background:red'></div>"
         "<script>let n = 0, going = true, work = 0; requestAnimationFrame(function f() {"
         "n++; a.style.left = n % 90 + 'px'; const t = performance.now() + work;"
         "while (performance.now() < t); if (going) requestAnimationFrame(f) })</script>");
    page_run(P, 100);
    page_resize(P, 400, 300, 1);
    beats(200, 0);
    frames();
    const int fast = beats(SPAN_MS, 0), ran = frames();
    printf("fast: %d frames, %d painted in %d ms\n", ran, fast, SPAN_MS);
    CHECK(ran > SPAN_MS / 1000. * 80 && ran <= SPAN_MS / BEAT + 3 && abs(ran - fast) < 12);
    js("work = 6");
    beats(300, 0);
    frames();
    beats(SPAN_MS, 0);
    const int slow = frames();
    printf("slow: %d frames\n", slow);
    CHECK(slow > SPAN_MS / 1000. * 30 && slow < SPAN_MS / 1000. * 75);
    js("work = 0");
    beats(500, 0);
    frames();
    beats(SPAN_MS, 0);
    CHECK(frames() > SPAN_MS / 1000. * 80);
    js("going = false");
    beats(300, 0);
    frames();
    CHECK(!beats(200, 0) && !frames());
    CHECK(page_next_wake(P) > now_ms() + 100);
    spared();
    teardown();
    TEST_DONE();
}
