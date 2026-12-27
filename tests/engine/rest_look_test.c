#include "css.h"
#include "engine.h"
#include "../child.h"
#include "../test.h"
#include "server.h"

static const Route routes[] = {
    {"/a", "text/html",
     "<body><p id=ad style='width:50px'>ad</p><b id=t style='font-size:20px'>text</b><script>"
     "var log = ''; for (const e of ['visibilitychange', 'pageshow', 'pagehide']) "
     "addEventListener(e, () => { log += e[4] + (document.hidden ? 'h ' : 's ') }, true)</script>",
     0, 0, "Cache-Control: max-age=60\r\n", 0},
    {"/b", "text/html", "<p>b", 0, 0, "Cache-Control: max-age=60\r\n", 0},
    {"/sign-in", "text/html", "<form><input id=user><input id=pass type=password></form>", 0, 0,
     "Cache-Control: max-age=60\r\n", 0},
    {0}};

static Sheet* mine;

/**
 * PageHost.user_sheets.
 * @param ud (void*)
 * @param url (Str)
 * @param main (bool)
 * @param out (Sheet**)
 * @param max (int)
 * @return (int)
 */
static int user_sheets(void* ud, Str url, bool main, Sheet** out, int max) {
    UNUSED(ud);
    UNUSED(url);
    if (!mine || !main || !max)
        return 0;
    out[0] = mine;
    return 1;
}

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
 * Send a tab to a path of host a.localhost and let it load.
 * @param p (Page*)
 * @param path (const char*)
 * @return (void)
 */
static void go(Page* p, const char* path) {
    char url[200];
    snprintf(url, sizeof url, "http://a.localhost:%d%s", srv_port, path);
    page_navigate(p, str_c(url));
    CHECK(page_run(p, 5000));
}

/**
 * Go back or forward and let the page come to rest.
 * @param p (Page*)
 * @param delta (int)
 * @return (void)
 */
static void move(Page* p, int delta) { CHECK(page_go(p, delta) && page_run(p, 5000)); }

/**
 * Check that a document which rested gets the sheets and the text size of now.
 * @param p (Page*)
 * @return (void)
 */
static void t_look(Page* p) {
    mine = sheet_parse(S("#ad { display: none }"), S(""), ORIGIN_USER);
    go(p, "/a");
    ev(p, "kept = 1");
    const u32 id = page_document_id(p);
    CHECK_STR(ev(p, "String(ad.offsetWidth)"), S("0"));
    go(p, "/b");
    CHECK(id && page_document_id(p) != id);
    sheet_unref(mine);
    mine = NULL;
    page_user_style_changed(p);
    move(p, -1);
    CHECK(page_document_id(p) == id);
    CHECK_STR(ev(p, "kept + ' ' + ad.offsetWidth"), S("1 50"));
    move(p, 1);
    page_set_look(p, (PageLook){.text = 2});
    move(p, -1);
    CHECK_STR(ev(p, "kept + getComputedStyle(t).fontSize"), S("140px"));
    page_set_look(p, (PageLook){0});
}

/**
 * Check that a document which rested sees what the user has asked the system for since.
 * @param b (Browser*)
 * @param p (Page*)
 * @return (void)
 */
static void t_comfort(Browser* b, Page* p) {
    static const char* const asks = "String(matchMedia('(prefers-reduced-motion)').matches)";
    const u32 id                  = page_document_id(p);
    CHECK_STR(ev(p, asks), S("false"));
    go(p, "/b");
    browser_set_comfort(b, true, false);
    move(p, -1);
    CHECK(page_document_id(p) == id);
    CHECK_STR(ev(p, asks), S("true"));
    browser_set_comfort(b, false, false);
    CHECK_STR(ev(p, asks), S("false"));
}

/**
 * Check what a document hears that comes back in a tab out of sight.
 * @param p (Page*)
 * @return (void)
 */
static void t_hidden(Page* p) {
    ev(p, "log = ''");
    go(p, "/b");
    page_show(p, false);
    CHECK(page_go(p, -1));
    page_run(p, 100);
    CHECK_STR(ev(p, "log"), S("hs bh sh "));
    page_show(p, true);
    CHECK_STR(ev(p, "log"), S("hs bh sh bs "));
}

/**
 * Type into a field of a sign-in form, leave the page and come back.
 * @param p (Page*)
 * @param field (const char*) id
 * @return (bool) whether the same document is shown again
 */
static bool typed_rests(Page* p, const char* field) {
    char js[64];
    snprintf(js, sizeof js, "%s.focus()", field);
    go(p, "/sign-in");
    const u32 id = page_document_id(p);
    ev(p, js);
    page_insert_text(p, S("opensesame"), false);
    snprintf(js, sizeof js, "%s.value", field);
    CHECK_STR(ev(p, js), S("opensesame"));
    go(p, "/b");
    move(p, -1);
    return page_document_id(p) == id;
}

/**
 * Check that Back does not show a password that was typed, and still shows a name.
 * @param p (Page*)
 * @return (void)
 */
static void t_password(Page* p) {
    page_focus(p, true);
    CHECK(typed_rests(p, "user"));
    CHECK_STR(ev(p, "user.value"), S("opensesame"));
    CHECK(!typed_rests(p, "pass"));
    CHECK_STR(ev(p, "pass.value"), S(""));
}

/**
 * Test documents that rest while something about them changes.
 * @return (int)
 */
int main(void) {
    child_limit(120e3, 240e3);
    srv_start(routes);
    Browser* b = browser_new(&(BrowserConfig){.insecure_test_mode = true});
    Page* p    = page_new(b, &(PageHost){.user_sheets = user_sheets}, 400, 300, 1);
    t_look(p);
    t_comfort(b, p);
    t_hidden(p);
    t_password(p);
    page_free(p);
    browser_free(b);
    TEST_DONE();
}
