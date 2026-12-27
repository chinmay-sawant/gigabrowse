#include "../../src/shell/pages_priv.h"
#include "../test.h"
#include "net.h"
#include <stdlib.h>
#include <unistd.h>

#define ROW(n) "document.querySelectorAll('#proxy ~ .set')[" #n "]"
#define CHOSEN(n) ROW(n) ".querySelector('b').textContent"
#define WORDS "document.body.textContent"

static Page* page;
static char dir[] = "/tmp/cbproxyXXXXXX";

/**
 * Build one of our own pages (PageHost.build_page).
 * @param ud (void*)
 * @param p (Page*)
 * @param d (Document*)
 * @param url (Str)
 * @param err (Str)
 * @return (bool)
 */
static bool build(void* ud, Page* p, Document* d, Str url, Str err) {
    return pages_build(&app.prof, p, d, url);
}

/**
 * Check the result of a script as text.
 * @param js (const char*)
 * @param want (const char*)
 * @return (void)
 */
static void eval(const char* js, const char* want) {
    Buf b = {0};
    page_eval(page, str_c(js), &b);
    CHECK_STR(buf_str(&b), str_c(want));
    buf_free(&b);
}

/**
 * Click the choice that has a name.
 * @param row (const char*) ROW
 * @param name (const char*)
 * @return (void)
 */
static void choose(const char* row, const char* name) {
    Buf b = {0};
    buf_printf(&b,
               "void [...%s.querySelectorAll('a')]"
               ".find(e=>e.textContent=='%s').click()%c",
               row, name, 0);
    eval(b.p, "undefined");
    buf_free(&b);
    page_run(page, 1000);
}

/**
 * Write the address of a proxy and send it.
 * @param url (const char*)
 * @return (void)
 */
static void write_down(const char* url) {
    Buf b = {0};
    buf_printf(&b,
               "(f=>{f.value='%s';f.form.requestSubmit()})(document.querySelector('[name=proxyurl]"
               "'))%c",
               url, 0);
    eval(b.p, "undefined");
    buf_free(&b);
    page_run(page, 1000);
}

/**
 * Choose for all sites and for a space, and look at what the page says and the settings keep.
 * @return (void)
 */
static void test_choices(void) {
    page_navigate(page, S("about:settings"));
    page_run(page, 3000);
    eval(CHOSEN(0), "As the System");
    CHECK(!app.prof.set.proxy[0]);
    choose(ROW(0), "No Proxy");
    eval(CHOSEN(0), "No Proxy");
    CHECK_STR(str_c(app.prof.set.proxy), S("direct"));
    eval(WORDS ".includes('whatever your system says')", "true");
    choose(ROW(0), "Another");
    CHECK_STR(str_c(app.prof.set.proxy), S("direct"));
    write_down("http://a:secret@proxy.example:1");
    eval(WORDS ".includes('No proxy can be at this address')", "true");
    CHECK_STR(str_c(app.prof.set.proxy), S("direct"));
    write_down("socks5://proxy.example:1080");
    CHECK_STR(str_c(app.prof.set.proxy), S("socks5://proxy.example:1080"));
    eval(WORDS ".includes('goes through socks5://proxy.example:1080.')", "true");
    eval(WORDS ".includes('never goes around it')", "true");
    eval(CHOSEN(1), "As Above");
    eval(ROW(1) ".querySelector('.what').textContent", "\xE2\x80\x9CWork\xE2\x80\x9D");
    choose(ROW(1), "Another");
    write_down("http://work.example:3128");
    CHECK_STR(str_c(app.prof.set.proxy), S("socks5://proxy.example:1080"));
    CHECK_STR(str_c(map_get(&app.prof.set.jar_proxies, S("7"))), S("http://work.example:3128"));
}

/**
 * Open the profile again: the choices are still there, until they are taken back.
 * @return (void)
 */
static void test_kept(void) {
    bool busy;
    profile_close(&app.prof);
    CHECK(profile_open(&app.prof, dir, &busy));
    CHECK_STR(str_c(app.prof.set.proxy), S("socks5://proxy.example:1080"));
    CHECK_STR(str_c(map_get(&app.prof.set.jar_proxies, S("7"))), S("http://work.example:3128"));
    page_navigate(page, S("about:settings"));
    page_run(page, 3000);
    choose(ROW(1), "As Above");
    CHECK(!map_has(&app.prof.set.jar_proxies, S("7")));
    choose(ROW(0), "As the System");
    profile_close(&app.prof);
    CHECK(profile_open(&app.prof, dir, &busy));
    CHECK(!app.prof.set.proxy[0] && !app.prof.set.jar_proxies.n);
}

/**
 * Check that a proxy from the command line leaves nothing to choose.
 * @return (void)
 */
static void test_fixed(void) {
    proxy_fixed = true;
    page_navigate(page, S("about:settings"));
    page_run(page, 3000);
    eval("document.querySelectorAll('[href*=\"proxy=\"]').length", "0");
    eval(WORDS ".includes('was said when the browser was started')", "true");
    proxy_fixed = false;
}

/**
 * Run the tests.
 * @return (int)
 */
int main(void) {
    bool busy;
    if (!mkdtemp(dir))
        return 1;
    CHECK(profile_open(&app.prof, dir, &busy));
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Home"))});
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Work")), .jar = 7});
    app.b = browser_new(&(BrowserConfig){0});
    page  = page_new(app.b, &(PageHost){.build_page = build}, 900, 700, 1);
    test_choices();
    test_kept();
    test_fixed();
    page_free(page);
    browser_free(app.b);
    app.b = NULL;
    profile_close(&app.prof);
    char rm[64];
    snprintf(rm, sizeof rm, "rm -rf %s", dir);
    if (system(rm)) {
    }
    TEST_DONE();
}
