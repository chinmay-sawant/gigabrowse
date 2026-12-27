#pragma clang diagnostic ignored "-Wunused-function"
#ifdef __APPLE__
#include "../../src/shell/cocoa.c"
#include "hidden.h"
#else
#include "../../src/shell/plat_null.c"
#include "hidden_null.h"
#endif
#include "../test.h"
#include <arpa/inet.h>
#include <dlfcn.h>
#include <netdb.h>
#include <netinet/in.h>
#include <stdatomic.h>
#include <sys/socket.h>
#include <unistd.h>

static atomic_int g_calls;

/**
 * Stand in for the system's connect(): count the call, then make it.
 * @param fd (int)
 * @param a (const struct sockaddr*)
 * @param n (socklen_t)
 * @return (int)
 */
int connect(int fd, const struct sockaddr* a, socklen_t n) {
    if (a->sa_family != AF_UNIX)
        atomic_fetch_add(&g_calls, 1);
    int (*real)(int, const struct sockaddr*, socklen_t) = dlsym(RTLD_NEXT, "connect");
    return real(fd, a, n);
}

/**
 * Stand in for the system's getaddrinfo(): count the lookup and answer that the name is unknown.
 * @param host (const char*)
 * @param service (const char*)
 * @param hints (const struct addrinfo*)
 * @param out (struct addrinfo**)
 * @return (int)
 */
int getaddrinfo(const char* host, const char* service, const struct addrinfo* hints,
                struct addrinfo** out) {
    UNUSED(host);
    UNUSED(service);
    UNUSED(hints);
    UNUSED(out);
    atomic_fetch_add(&g_calls, 1);
    return EAI_NONAME;
}

/**
 * Type a text into the address field, which offers what it finds, and leave the field.
 * @param w (Win*)
 * @param text (const char*)
 * @return (void)
 */
static void type_address(Win* w, const char* text) {
    win_command(w, CMD_LOCATION);
    for (const char* s = text; *s; s++) {
        char one[2] = {*s, 0};
        hid_key(w, 0, one, 0, false);
        hid_run(5);
    }
    hid_run(100);
    CHECK(w->omni.n > 0);
    hid_key(w, 53, "\x1b", 0, false);
    hid_key(w, 53, "\x1b", 0, false);
    hid_run(20);
}

/**
 * Check that the current tab shows a page of the browser that has been built.
 * @param w (Win*)
 * @param title (const char*)
 * @return (void)
 */
static void shows(Win* w, const char* title) {
    CHECK(win_tab(w)->page && !win_tab(w)->loading);
    CHECK_STR(page_title(win_tab(w)->page), str_c(title));
}

/**
 * Check what is copied for an address; want NULL: the address as it is.
 * @param url (const char*)
 * @param want (const char*)
 * @return (void)
 */
static void copied(const char* url, const char* want) {
    Buf b = {0};
    address_tidy(str_c(url), &b);
    CHECK_STR(buf_str(&b), str_c(want ? want : url));
    buf_free(&b);
}

/**
 * Check copied addresses, and that the exceptions of the blocker hold for them and for pages.
 * @return (void)
 */
static void addresses(void) {
    copied("https://shop.example/p?id=1&utm_source=x&fbclid=y", "https://shop.example/p?id=1");
    copied("https://www.google.com/url?q=https://shop.example/%3Fgclid%3D1",
           "https://shop.example/");
    copied("https://shop.example?q=A b", NULL);
    copied("not an address?gclid=1", NULL);
    copied("about:settings", NULL);
    CHECK(address_discreet(NULL, S("https://shop.example/")));
    block_set_site(S("https://shop.example/"), false);
    CHECK(!address_discreet(NULL, S("https://www.shop.example/")));
    copied("https://shop.example/?gclid=1", NULL);
    copied("https://news.example/?gclid=1", "https://news.example/");
    block_set_site(S("https://shop.example/"), true);
    CHECK(address_discreet(NULL, S("file:///x.html")) && address_discreet(NULL, S("about:blank")));
    app.prof.set.block = false;
    CHECK(!address_discreet(NULL, S("file:///x.html")));
    app.prof.set.block = true;
}

/**
 * Check that no filter list is fetched before the user has agreed, not even when he asks for one of
 * the extra ones, and that then they are.
 * @return (void)
 */
static void lists_consent(void) {
    char dir[] = "/tmp/cbquietXXXXXX", rm[60];
    bool busy;
    CHECK(mkdtemp(dir) != NULL);
    free(app.prof.dir);
    app.prof.dir = str_dupz(str_c(dir));
    int before   = atomic_load(&g_calls);
    CHECK(!app.prof.set.lists_fresh && !app.prof.set.danger_fresh);
    lists_want(LIST_COOKIES, S(""), true);
    lists_want(LIST_REGION, S("region-ja.txt"), true);
    hid_run(400);
    CHECK(atomic_load(&g_calls) == before);
    lists_agree(true);
    const f64 end = now_ms() + 20e3;
    do {
        hid_run(50);
        lists_state(&busy);
    } while (now_ms() < end && (busy || atomic_load(&g_calls) == before));
    CHECK(atomic_load(&g_calls) > before);
    CHECK(str_starts(lists_state(&busy), S("No connection to ")) && !busy);
    lists_agree(false);
    before = atomic_load(&g_calls);
    hid_run(200);
    CHECK(atomic_load(&g_calls) == before);
    lists_agree(true);
    lists_pump();
    lists_state(&busy);
    CHECK(busy);
    lists_agree(false);
    lists_state(&busy);
    CHECK(!busy);
    before = atomic_load(&g_calls);
    hid_run(200);
    CHECK(atomic_load(&g_calls) <= before + 1);
    snprintf(rm, sizeof rm, "rm -rf %s", dir);
    CHECK(system(rm) == 0);
}

/**
 * Test that starting, typing and the browser's own pages make no connection, and a page does.
 * @return (int)
 */
int main(void) {
    alarm(60);
    bool busy;
    CHECK(app_init(NULL, false, &busy));
    profile_visit(&app.prof, S("https://news.example/today"), S("News of today"), true);
    profile_visit(&app.prof, S("https://shop.example/"), S("Shop"), true);
    hid_start();
    app_open_initial(NULL, 0);
    CHECK(app.wins.n == 1);
    Win* w = app.wins.p[0];
    win_set_key(w, true);
    hid_run(1500);
    render(w->plat);
    shows(w, "New Tab");
    CHECK(atomic_load(&g_calls) == 0);
    type_address(w, "news");
    type_address(w, "www.unknown.example/x");
    type_address(w, "what is this");
    CHECK(atomic_load(&g_calls) == 0);
    static const char* const own[][2] = {{"about:settings", "Settings"},
                                         {"about:history", "History"},
                                         {"about:downloads", "Downloads"}};
    for (size_t i = 0; i < ARRAY_LEN(own); i++) {
        win_open(w, str_c(own[i][0]), true, -1);
        hid_run(300);
        shows(w, own[i][1]);
    }
    CHECK(atomic_load(&g_calls) == 0);
    win_open(w, S("http://127.0.0.1:65533/"), true, -1);
    hid_run(500);
    int before = atomic_load(&g_calls);
    CHECK(before > 0);
    win_open(w, S("https://news.example/"), true, -1);
    hid_run(500);
    CHECK(atomic_load(&g_calls) == before + 1);
    addresses();
    lists_consent();
    hid_stop();
    app_free();
    TEST_DONE();
}
