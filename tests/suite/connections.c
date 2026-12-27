#include <signal.h>
#include <stdlib.h>
#include "../../src/shell/shell.h"
#include "kit/kit.h"

#define BIG 3000000

/**
 * Return the number of the process that the window in front has its connections in.
 * @return (long) 0: there is none now
 */
static long number(void) {
    const char* s = strstr(ask("network"), "network process=");
    return s ? strtol(s + 16, NULL, 10) : 0;
}

/**
 * End that process, and wait for the next one.
 * @return (void)
 */
static void end_it(void) {
    const long was = number();
    CHECK(was > 1 && !kill((pid_t)was, SIGKILL));
    for (int i = 0; i < 500; i++) {
        const long now = number();
        if (now && now != was)
            return;
        rest(10);
    }
    fail("no other process has come for the one that ended");
}

/**
 * Start the browser with such a process.
 * @return (void)
 */
static void apart(void) {
    browser_quit();
    browser_start((Start){.env = "BROWSER_NETWORK_PROCESS=1"});
    CHECK(number());
}

/**
 * Pages load after an end, cookies are there, and what was open still answers.
 * @return (void)
 */
static void goes_on(void) {
    apart();
    go("~s~/r?h=Set-Cookie:who=me;HttpOnly&body=<title>one</title><p id=p>one");
    for (int i = 0; i < 5; i++) {
        end_it();
        js("fetch('/echo').then(r => r.text()).then(t => { window.got = t })");
        expect("String(window.got).includes('who=me')", "true");
        js("window.got = 0");
        if (i < 2)
            go(text("~s~/r?body=<title>again %d</title>", i));
    }
}

/**
 * What is under way when it ends: a question that may be asked twice is, another fails and is not
 * sent again, and a WebSocket closes.
 * @return (void)
 */
static void under_way(void) {
    apart();
    show("<p>here");
    js("const w = new WebSocket('~ws~/ws/echo'); w.onopen = () => window.open_ = 1; "
       "w.onclose = e => window.closed_ = e.code + ' ' + e.wasClean");
    expect("window.open_", "1");
    js("fetch('/r?delay=700&body=answer').then(r => r.text()).then(t => window.get = t, "
       "e => window.get = e.name); fetch('/r?delay=700&body=answer', {method: 'POST', body: 'x'})"
       ".then(r => r.text()).then(t => window.post = t, e => window.post = e.name)");
    rest(200);
    end_it();
    expect("window.closed_", "1006 false");
    expect("window.get", "answer");
    expect("window.post", "TypeError");
}

/**
 * Serve a large file, from where it is asked for, slowly the first time.
 * @param x (Exchange*)
 * @return (void)
 */
static void large(Exchange* x) {
    const Str range = headers_get(&x->in, S("range"));
    const int from  = str_starts(range, S("bytes=")) ? atoi(range.p + 6) : 0;
    buf_puts(&x->head, S("Content-Type: application/x-thing\r\nETag: \"v1\"\r\n"
                         "Accept-Ranges: bytes\r\n"));
    if (from > 0) {
        x->status = 206;
        buf_printf(&x->head, "Content-Range: bytes %d-%d/%d\r\n", from, BIG - 1, BIG);
    } else
        x->slow = 60;
    for (int i = MAX(from, 0); i < BIG; i++)
        buf_putc(&x->out, (char)(i * 7 % 251));
}

/**
 * A download that loses its connection says so, and goes on from there.
 * @return (void)
 */
static void download(void) {
    apart();
    serve_with("/large", large);
    leave("~h~/large");
    see(" state=0 ");
    rest(400);
    end_it();
    see(text(" state=%d ", DL_STOPPED));
    go("about:downloads");
    click("[data-do=keep]");
    see(text(" state=%d ", DL_DONE));
    Buf b = {0};
    file_read(text("~dir~/home/Downloads/large"), &b);
    CHECK(b.n == BIG);
    for (size_t i = 0; i < b.n; i++)
        if (b.p[i] != (char)(i * 7 % 251))
            fail("byte %zu is wrong", i);
    buf_free(&b);
}

/**
 * A private window has a process of its own, which goes with it.
 * @return (void)
 */
static void private_one(void) {
    apart();
    go("~h~/r?body=<title>ordinary</title>");
    const long ordinary = number();
    command(CMD_NEW_PRIVATE);
    see("private\n");
    go("~h~/r?body=<title>hidden</title>");
    const long own = number();
    CHECK(own && own != ordinary);
    command(CMD_CLOSE_WINDOW);
    see("ordinary");
    CHECK(number() == ordinary);
    for (int i = 0; !kill((pid_t)own, 0); i++) {
        if (i > 300)
            fail("the process of the private window is still there");
        rest(10);
    }
}

static const Case cases[] = {
    RUN("go on after an end", goes_on),
    RUN("an end while much is under way", under_way),
    RUN("a download over an end", download),
    RUN("one for private windows", private_one),
};

SUITE_MAIN("connections", cases)
