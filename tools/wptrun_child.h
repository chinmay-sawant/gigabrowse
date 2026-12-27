#ifndef WPTRUN_CHILD_H
#define WPTRUN_CHILD_H
#include "wptrun_driver.h"
#include <limits.h>
#include <poll.h>

/**
 * Run every tab once and wait for the network or a timer, at most max_wait; true when nothing will
 * happen any more by itself.
 * @param max_wait (f64)
 * @return (bool)
 */
static bool pump(f64 max_wait) {
    bool idle = true;
    f64 now, wake = INFINITY;
    for (size_t i = 0; i < ch.tabs.n; i++)
        idle &= page_step(ch.tabs.p[i]->p, 20);
    if (commands_run() || keys_answer())
        return false;
    for (size_t i = ch.tabs.n; i-- > 0;)
        if (ch.tabs.p[i]->closing) {
            Tab* t = ch.tabs.p[i];
            vec_remove(&ch.tabs, i);
            page_free(t->p);
            free(t);
            idle = false;
        }
    if (ch.done)
        return false;
    for (size_t i = 0; i < ch.tabs.n; i++) {
        wake = MIN(wake, page_next_wake(ch.tabs.p[i]->p));
        idle &= !page_attends(ch.tabs.p[i]->p);
    }
    wake     = MIN(wake, MIN(commands_wake(), keys_wake()));
    now      = now_ms();
    f64 wait = MIN(wake - now, max_wait);
    if (wait > 0) {
        struct pollfd f = {.fd = net_fd(browser_net(ch.b)), .events = POLLIN};
        if (poll(&f, 1, (int)ceil(wait)) > 0)
            idle = false;
    }
    return idle && isinf(wake);
}

/**
 * Return true if the page has loaded.
 * @param p (Page*)
 * @return (bool)
 */
static bool page_complete(Page* p) { return str_eq(page_ready_state(p), S("complete")); }

/**
 * Return true if the root element has this class.
 * @param p (Page*)
 * @param want (Str)
 * @return (bool)
 */
static bool root_class(Page* p, Str want) {
    Document* d = page_document(p);
    Element* r  = d ? doc_element(d) : NULL;
    Str c       = r ? el_get(r, ATOM("class")) : S("");
    while (c.n) {
        size_t i = 0;
        while (i < c.n && !ch_ws((u8)c.p[i]))
            i++;
        if (str_eq(str_sub(c, 0, i), want))
            return true;
        while (i < c.n && ch_ws((u8)c.p[i]))
            i++;
        c = str_sub(c, i, c.n);
    }
    return false;
}

/**
 * Write the absolute URL of a test or reference; one that is absolute already stays.
 * @param b (Buf*)
 * @param t (const WptTest*)
 * @param url (const char*)
 * @return (void)
 */
static void test_url(Buf* b, const WptTest* t, const char* url) {
    if (url[0] != '/') {
        buf_puts(b, str_c(url));
        return;
    }
    buf_printf(b, "%s://" WPT_HOST ":%d%s", t->https ? "https" : "http",
               cfg.port[t->https ? WPT_HTTPS : WPT_HTTP], url);
}

/**
 * Return how many milliseconds a test may take.
 * @param t (const WptTest*)
 * @return (f64)
 */
static f64 test_limit(const WptTest* t) { return (t->timeout_long ? 60000 : 10000) * cfg.mult; }

/**
 * Tell whether a test makes films: the encoders of macOS do not work in a process that was forked.
 * @param t (const WptTest*)
 * @return (bool)
 */
static bool needs_services(const WptTest* t) {
    return t->kind == WPT_TESTHARNESS && (str_starts(str_c(t->url), S("/webrtc")) ||
                                          str_starts(str_c(t->url), S("/mediacapture-")));
}

/**
 * Run a testharness test until it reports, its time is up, or nothing is left that could go on.
 * @param t (const WptTest*)
 * @return (void)
 */
static void run_harness(const WptTest* t) {
    Buf u = {0};
    test_url(&u, t, t->url);
    f64 end = now_ms() + test_limit(t), quiet_since = 0,
        grace = strstr(t->url, "worker") || strstr(t->url, "websocket") ||
                        strstr(t->url, "eventsource") || strstr(t->url, "webrtc")
                    ? 2500
                    : 600;
    web_sound_unasked(str_starts(str_c(t->url), S("/webaudio/")) || needs_services(t));
    ch.main       = tab_new(buf_str(&u));
    bool idle_end = false;
    while (!ch.done && now_ms() < end) {
        if (!pump(100)) {
            quiet_since = 0;
            continue;
        }
        f64 now = now_ms();
        if (!quiet_since)
            quiet_since = now;
        else if (now - quiet_since > grace) {
            idle_end = true;
            break;
        }
    }
    if (ch.done)
        return;
    if (harness_time_out())
        for (f64 e2 = now_ms() + 1000; !ch.done && now_ms() < e2;)
            pump(50);
    if (!ch.done)
        out_status(ch.harness ? "TIMEOUT" : "ERROR", "%s%s%s",
                   ch.harness ? "no results" : "testharness did not load", ch.err[0] ? ": " : "",
                   ch.err);
    else
        out_rec('I', idle_end ? "idle" : "clock", idle_end ? 4 : 5);
    if (ch.err[0])
        out_rec('X', ch.err, strlen(ch.err));
}

/**
 * Fire TestRendered at the root element: a page that waits for it changes after its first frame.
 * @param p (Page*)
 * @param cx (JSContext*)
 * @param ud (void*)
 * @return (void)
 */
static void test_rendered(Page* p, JSContext* cx, void* ud) {
    Element* root = doc_element(page_document(p));
    if (root)
        web_dispatch_simple(page_web(p), &root->n, S("TestRendered"), (EventInit){.bubbles = true});
}

/**
 * Load a page and wait until wait_class is gone from its root. NULL, or why it did not get ready.
 * @param t (const WptTest*)
 * @param url (const char*)
 * @param wait_class (const char*)
 * @return (const char*)
 */
static const char* load_and_wait(const WptTest* t, const char* url, const char* wait_class) {
    Buf u = {0};
    test_url(&u, t, url);
    f64 end = now_ms() + test_limit(t), loaded = 0;
    ch.err[0] = 0;
    ch.main   = tab_new(buf_str(&u));
    buf_free(&u);
    bool told       = false;
    f64 quiet_since = 0, settled = 0;
    while (now_ms() < end) {
        bool idle = true;
        for (size_t i = 0; i < ch.tabs.n; i++)
            idle &= page_step(ch.tabs.p[i]->p, 20);
        f64 now = now_ms();
        if (page_complete(ch.main)) {
            if (!loaded)
                loaded = now;
            if (idle || now - loaded > 1000) {
                bool wait = root_class(ch.main, str_c(wait_class));
                if (!wait) {
                    if (!settled)
                        settled = now;
                    if (isinf(page_next_wake(ch.main)) || now - settled >= 150)
                        return NULL;
                    pump(17);
                    continue;
                }
                if (!told) {
                    told = true;
                    page_update_rendering(ch.main);
                    page_call(ch.main, test_rendered, NULL);
                    continue;
                }
            }
        }
        if (!pump(50) || !told) {
            quiet_since = 0;
            continue;
        }
        if (!quiet_since)
            quiet_since = now;
        else if (now - quiet_since > 600)
            break;
    }
    return page_complete(ch.main) ? "the wait class was never removed"
                                  : "the page did not finish loading";
}

enum { SHEET_W = 480, SHEET_H = 288, SHEETS_MAX = 100, SHEET_GAP = 4 };

/**
 * Tell which sheets of the page under test count: those that <meta name=reftest-pages> names.
 * @param want (bool[SHEETS_MAX]) SHEETS_MAX of them, changed
 * @return (void)
 */
static void wanted_sheets(bool want[SHEETS_MAX]) {
    const Document* d = page_document(ch.main);
    for (int i = 0; i < SHEETS_MAX; i++)
        want[i] = true;
    for (Node* n = d ? (Node*)&d->n : NULL; n; n = node_next(n, &d->n)) {
        if (!el_is(n, T_meta) || !str_eq(el_get((Element*)n, A_name), S("reftest-pages")))
            continue;
        memset(want, 0, SHEETS_MAX * sizeof *want);
        char* z = str_dupz(el_get((Element*)n, A_content));
        for (char *at = z, *next; at; at = next) {
            if ((next = strchr(at, ',')))
                *next++ = 0;
            const char* dash = strchr(at, '-');
            const int a = MAX(atoi(at), 1), b = !dash            ? a
                                                : atoi(dash + 1) ? atoi(dash + 1)
                                                                 : SHEETS_MAX;
            for (int i = a; i <= b && i <= SHEETS_MAX; i++)
                want[i - 1] = true;
        }
        free(z);
    }
}

/**
 * Print the page under test and show its sheets below each other. NULL: that failed.
 * @return (Surface*)
 */
static Surface* shot_printed(void) {
    const PrintSetup set = {.w = SHEET_W, .h = SHEET_H, .scale = 1, .backgrounds = true};
    bool want[SHEETS_MAX];
    if (!page_print_begin(ch.main, &set))
        return NULL;
    for (const f64 end = now_ms() + 3000; page_print_loading(ch.main) && now_ms() < end;)
        page_run(ch.main, 50);
    const int n = MIN(page_print_layout(ch.main, &set), SHEETS_MAX);
    wanted_sheets(want);
    f32 w = 1, h = 0, sw, sh;
    for (int i = 0; i < n; i++)
        if (want[i] && page_print_sheet(ch.main, i, &sw, &sh)) {
            w = MAX(w, ceilf(sw - 0.01f));
            h += ceilf(sh - 0.01f) + SHEET_GAP;
        }
    Surface* all = surface_new((int)MIN(w, 4000), (int)CLAMP(h, 1, 20000));
    for (size_t i = 0; all && i < (size_t)all->stride * (size_t)all->h; i++)
        all->px[i] = 0xFF808080u;
    int y = 0;
    for (int i = 0; all && i < n; i++) {
        if (!want[i] || !page_print_sheet(ch.main, i, &sw, &sh))
            continue;
        Surface* one = surface_new((int)ceilf(sw - 0.01f), (int)ceilf(sh - 0.01f));
        if (!one)
            break;
        page_print_paint(ch.main, i, one);
        for (int r = 0; r < one->h && y + r < all->h; r++)
            memcpy(all->px + (size_t)(y + r) * (size_t)all->stride,
                   one->px + (size_t)r * (size_t)one->stride,
                   (size_t)MIN(one->w, all->w) * sizeof *one->px);
        y += one->h + SHEET_GAP;
        surface_free(one);
    }
    page_print_end(ch.main);
    return all;
}

/**
 * Paint the page under test. NULL: no memory. Free with surface_free.
 * @return (Surface*)
 */
static Surface* shot(void) {
    Surface* s = surface_new(VIEW_W, VIEW_H);
    if (!s)
        return NULL;
    page_update_rendering(ch.main);
    page_paint(ch.main, s);
    return s;
}

/**
 * Close all tabs and forget what test_driver was asked for.
 * @return (void)
 */
static void close_tabs(void) {
    commands_clear();
    while (ch.tabs.n) {
        Tab* t = vec_pop(&ch.tabs);
        page_free(t->p);
        free(t);
    }
    ch.main = NULL;
}

/**
 * Count the pixels that differ, all of them for pictures of different sizes, and find the largest
 * difference of a channel.
 * @param a (const Surface*)
 * @param b (const Surface*)
 * @param diff (int*)
 * @param px (int*)
 * @return (void)
 */
static void compare(const Surface* a, const Surface* b, int* diff, int* px) {
    int d = 0, n = 0;
    if (a->w != b->w || a->h != b->h) {
        *diff = 255;
        *px   = MAX(a->w * a->h, b->w * b->h);
        return;
    }
    for (int y = 0; y < a->h; y++)
        for (int x = 0; x < a->w; x++) {
            u32 p = a->px[y * a->stride + x], q = b->px[y * b->stride + x];
            if (p == q)
                continue;
            int m = 0;
            for (int s = 0; s < 32; s += 8) {
                int v = abs((int)(p >> s & 255) - (int)(q >> s & 255));
                m     = MAX(m, v);
            }
            n++;
            d = MAX(d, m);
        }
    *diff = d;
    *px   = n;
}

/**
 * Return true if a picture has only one colour.
 * @param a (const Surface*)
 * @return (bool)
 */
static bool uniform(const Surface* a) {
    for (int y = 0; y < a->h; y++)
        for (int x = 0; x < a->w; x++)
            if (a->px[y * a->stride + x] != a->px[0])
                return false;
    return true;
}

/**
 * Write a picture to the --images directory, named after the test.
 * @param t (const WptTest*)
 * @param s (const Surface*)
 * @param what (const char*)
 * @return (void)
 */
static void save_png(const WptTest* t, const Surface* s, const char* what) {
    char path[PATH_MAX];
    int k = snprintf(path, sizeof path, "%s/", cfg.images);
    if (k < 0 || !s)
        return;
    for (const char* c = t->url + 1; *c && k < (int)sizeof path - 32; c++)
        path[k++] = ch_alpha(*c) || ch_digit(*c) || *c == '.' || *c == '-' || *c == '_' ? *c : '+';
    snprintf(path + k, sizeof path - (size_t)k, ".%s.png", what);
    Buf b = {0};
    if (png_encode(s, &b))
        file_write(path, buf_str(&b));
    buf_free(&b);
}

/**
 * Return true if a difference is within the test's fuzzy limits for this reference, by wptrunner's
 * rule.
 * @param t (const WptTest*)
 * @param ref (const char*)
 * @param diff (int)
 * @param px (int)
 * @return (bool)
 */
static bool images_equal(const WptTest* t, const char* ref, int diff, int px) {
    if (!px)
        diff = 0;
    const WptFuzzy* z = NULL;
    for (int i = 0; i < t->nfuzzy; i++) {
        if (t->fuzzy[i].ref && !strcmp(t->fuzzy[i].ref, ref)) {
            z = &t->fuzzy[i];
            break;
        }
        if (!t->fuzzy[i].ref && !z)
            z = &t->fuzzy[i];
    }
    if (!z)
        return px == 0;
    return (!px && !z->px_min) || (!diff && !z->diff_min) ||
           (diff >= z->diff_min && diff <= z->diff_max && px >= z->px_min && px <= z->px_max);
}

/**
 * Make the picture of the page under test that its kind asks for. NULL: that failed.
 * @param t (const WptTest*)
 * @return (Surface*)
 */
static Surface* shot_for(const WptTest* t) {
    return t->kind == WPT_PRINT_REFTEST ? shot_printed() : shot();
}

/**
 * Run a reftest: the page must look like one of its references, and unlike every mismatch.
 * @param t (const WptTest*)
 * @return (void)
 */
static void run_reftest(const WptTest* t) {
    const char* e = load_and_wait(t, t->url, "reftest-wait");
    if (e) {
        out_status("TIMEOUT", "%s%s%s", e, ch.err[0] ? ": " : "", ch.err);
        return;
    }
    if (!strncmp(ch.err, "load failed", 11)) {
        out_status("ERROR", "%s", ch.err);
        return;
    }
    Surface* a = shot_for(t);
    if (!a) {
        out_status("ERROR", "no surface");
        return;
    }
    if (cfg.images && cfg.shots_all)
        save_png(t, a, "test");
    int matches = 0, matched = 0;
    char why[600] = "";
    bool blank    = uniform(a);
    for (int i = 0; i < t->nrefs; i++) {
        const WptRef* r = &t->refs[i];
        if (!r->mismatch) {
            matches++;
            if (matched)
                continue;
        }
        close_tabs();
        const char* query = strchr(r->url, '?') ? NULL : strchr(t->url, '?');
        char url[2048];
        snprintf(url, sizeof url, "%s%s", r->url, query ? query : "");
        if ((e = load_and_wait(t, url, "reftest-wait")) || !strncmp(ch.err, "load failed", 11)) {
            out_status(e ? "TIMEOUT" : "ERROR", "reference %s: %s", r->url, e ? e : ch.err);
            return;
        }
        Surface* b = shot_for(t);
        int diff, px;
        if (!b) {
            out_status("ERROR", "no surface");
            return;
        }
        compare(a, b, &diff, &px);
        bool same = images_equal(t, r->url, diff, px);
        if (r->mismatch && same) {
            snprintf(why, sizeof why, "looks the same as the mismatch reference %.300s", r->url);
            if (cfg.images)
                save_png(t, a, "test");
            surface_free(b);
            matched = 0;
            matches = MAX(matches, 1);
            break;
        }
        if (!r->mismatch) {
            if (same)
                matched++;
            else {
                snprintf(why, sizeof why, "%d pixels differ by up to %d from %.300s", px, diff,
                         r->url);
                if (cfg.images) {
                    save_png(t, a, "test");
                    save_png(t, b, "ref");
                }
            }
        }
        surface_free(b);
    }
    surface_free(a);
    if (matches && !matched)
        out_status("FAIL", "%s", why);
    else
        out_status("PASS", "%s", blank ? "blank" : "");
}

/**
 * Run a crashtest: load it, paint it, and be alive.
 * @param t (const WptTest*)
 * @return (void)
 */
static void run_crashtest(const WptTest* t) {
    const char* e = load_and_wait(t, t->url, "test-wait");
    if (e) {
        out_status("TIMEOUT", "%s", e);
        return;
    }
    Surface* s = shot();
    if (s)
        surface_free(s);
    out_status("PASS", "%s", "");
}

/**
 * Run one test in the forked process, send the results and exit.
 * @param t (const WptTest*)
 * @return (void)
 */
static _Noreturn void child_main(const WptTest* t) {
    signal(SIGPIPE, SIG_IGN);
    signal(SIGINT, SIG_DFL);
    signal(SIGTERM, SIG_DFL);
    crash_setup();
    sigset_t m;
    sigemptyset(&m);
    sigaddset(&m, SIGUSR1);
    pthread_sigmask(SIG_BLOCK, &m, NULL);
    services_pretend();
    plat_media_init();
    media_set_silent(true);
    ch.b = browser_new(&(BrowserConfig){.insecure_test_mode = true});
    pthread_sigmask(SIG_UNBLOCK, &m, NULL);
    if (t->kind == WPT_TESTHARNESS)
        run_harness(t);
    else if (t->kind == WPT_REFTEST || t->kind == WPT_PRINT_REFTEST)
        run_reftest(t);
    else
        run_crashtest(t);
    out_rec('T', "", 0);
    close_tabs();
    browser_free(ch.b);
    out_rec('Z', "", 0);
    _exit(0);
}
#endif
