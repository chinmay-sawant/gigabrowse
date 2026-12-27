#include "os.h"
#include "engine.h"
#include "../test.h"
#include "../scratch.h"
#include "server.h"

#define NONCE "Content-Security-Policy: script-src 'nonce-n'\r\n"

static char g_moved[128], g_images[160], g_sent_on[128], g_sheet[128];

static const Route routes[] = {
    {"/plain", "text/html", "<title>plain</title><p>x", 0, 0, NULL, 0},
    {"/child", "text/html", "<p id=p>child", 0, 0, NULL, 0},
    {"/back", "text/html", "<script>setTimeout(() => history.back(), 50)</script>", 0, 0, NULL, 0},
    {"/strict", "text/html",
     "<iframe id=f srcdoc=\"<script>parent.pwned = 1</script>\"></iframe>"
     "<iframe id=g name=g src=/child></iframe>",
     0, 0, NONCE, 0},
    {"/swallowed", "text/html",
     "<body><script src=/pwn.js x=\"<p><script\" nonce=n></script><script nonce=n>window.fine = "
     "1</script>",
     0, 0, NONCE, 0},
    {"/pwn.js", "text/javascript", "window.pwned = 1", 0, 0, NULL, 0},
    {"/boxed", "text/html", "<p>x<script>var kept = 1</script>", 0, 0,
     "Content-Security-Policy: sandbox allow-scripts\r\n", 0},
    {"/tied", "text/html", "<p>x", 0, 0,
     "Content-Security-Policy: connect-src 'none'\r\nPermissions-Policy: camera=()\r\n", 0},
    {"/recoded", "text/html", "<meta charset=windows-1251><p>x", 0, 0,
     "Content-Security-Policy: connect-src 'none'\r\nPermissions-Policy: camera=()\r\n", 0},
    {"/link", "text/html",
     "<a href='javascript:window.pwned = 1' target=_top "
     "style='position:fixed;left:0;top:0;width:200px;height:100px'>x</a>",
     0, 0, NULL, 0},
    {"/words", "text/plain", "secret {} p { color: rgb(1, 2, 3) }", 0, 0, NULL, 0},
    {"/save", "application/zip", "PK", 0, 0, "Content-Disposition: attachment\r\n", 0},
    {"/near", "text/plain", "", 0, 302, "Location: /pwn.js?signed-in-as=me\r\n", 0},
    {"/far", "text/plain", "", 0, 302, g_moved, 0},
    {"/calls", "text/plain", "", 0, 302, g_sent_on, 0},
    {"/called.js", "text/javascript", "heard(); setTimeout(() => secretName, 0)", 0, 0, NULL, 0},
    {"/dressed", "text/plain", "", 0, 302, g_sheet, 0},
    {"/dress.css", "text/css", "p { color: rgb(1, 2, 3) }", 0, 0, NULL, 0},
    {"/worker.js", "text/javascript",
     "self.heard = () => postMessage(new Error().stack); "
     "importScripts(origin.replace('//a.', '//b.') + '/calls')",
     0, 0, NULL, 0},
    {"/images", "text/html",
     "<script>window.seen = ''; addEventListener('securitypolicyviolation', e => { seen += "
     "e.blockedURI + ' ' })</script><p>x",
     0, 0, g_images, 0},
    {"/public", "text/html", "<iframe></iframe>", 0, 0,
     "Content-Security-Policy: treat-as-public-address\r\n", 0},
    {"/framed", "text/html", "<iframe name=t src=/child></iframe>", 0, 0,
     "Content-Security-Policy: frame-src 'self'\r\n", 0},
    {0}};

static Browser* B;
static Page* g_opened;
static int g_saved;

/**
 * Count a download (PageHost.download).
 * @param ud (void*)
 * @param url (Str)
 * @param name (Str)
 * @return (void)
 */
static void h_download(void* ud, Str url, Str name) { g_saved++; }

static Page* h_open(void* ud, Str url, Str target, bool front);

/**
 * Create a tab.
 * @return (Page*)
 */
static Page* tab(void) {
    return page_new(B, &(PageHost){.open = h_open, .download = h_download}, 400, 300, 1);
}

/**
 * Open the one window of a test (PageHost.open).
 * @param ud (void*)
 * @param url (Str)
 * @param target (Str)
 * @param front (bool)
 * @return (Page*)
 */
static Page* h_open(void* ud, Str url, Str target, bool front) {
    return g_opened ? NULL : (g_opened = tab());
}

/**
 * Close a tab and the window it opened.
 * @param p (Page*)
 * @return (void)
 */
static void done(Page* p) {
    page_free(p);
    page_free(g_opened);
    g_opened = NULL;
    g_saved  = 0;
}

/**
 * Load a path under a host name.
 * @param p (Page*)
 * @param host (const char*)
 * @param path (const char*)
 * @return (void)
 */
static void go(Page* p, const char* host, const char* path) {
    char url[256];
    snprintf(url, sizeof url, "http://%s:%d%s", host, srv_port, path);
    page_navigate(p, str_c(url));
    page_run(p, 5000);
}

/**
 * Run a script and return its result as text, valid until the next call. A "%d" in it is the port.
 * @param p (Page*)
 * @param js (const char*)
 * @return (Str)
 */
static Str ev(Page* p, const char* js) {
    static Buf b;
    Buf code = {0};
    buf_printf(&code, js, srv_port, srv_port);
    b.n = 0;
    page_eval(p, buf_str(&code), &b);
    buf_free(&code);
    return buf_str(&b);
}

/**
 * Check that a document without a server has the policy of its maker also when the history brings
 * it back.
 * @return (void)
 */
static void t_policy_in_history(void) {
    Page* p = tab();
    go(p, "a.localhost", "/strict");
    CHECK_STR(ev(p, "typeof pwned"), S("undefined"));
    ev(p, "frames[0].location = 'http://b.localhost:%d/back'; 1");
    page_run(p, 3000);
    page_run(p, 1000);
    CHECK_STR(ev(p, "frames[0].location.href"), S("about:srcdoc"));
    CHECK_STR(ev(p, "typeof pwned"), S("undefined"));
    ev(p, "frames[0].location.reload(); 1");
    page_run(p, 1000);
    CHECK_STR(ev(p, "typeof pwned"), S("undefined"));
    done(p);
}

/**
 * Check that a window which a page opens empty, and a blob in a frame that names its encoding, are
 * under the policy of the page.
 * @return (void)
 */
static void t_policy_of_maker(void) {
    Page* p = tab();
    go(p, "a.localhost", "/strict");
    ev(p, "const w = open('', 'w'); w.document.write('<script>opener.pwned = 1</' + 'script>'); "
          "w.document.close(); 1");
    page_run(p, 500);
    CHECK(g_opened != NULL);
    CHECK_STR(ev(p, "typeof pwned"), S("undefined"));
    ev(p, "frames[1].location = URL.createObjectURL(new Blob(['<meta charset=windows-1251>"
          "<script>parent.pwned = 1</' + 'script>'], {type: 'text/html'})); 1");
    page_run(p, 1000);
    CHECK(str_starts(ev(p, "frames[1].location.href"), S("blob:")));
    CHECK_STR(ev(p, "typeof pwned"), S("undefined"));
    done(p);
}

/**
 * Check that a nonce does not count for a script that swallowed the tag it was meant for.
 * @return (void)
 */
static void t_nonce(void) {
    Page* p = tab();
    go(p, "a.localhost", "/swallowed");
    CHECK_STR(ev(p, "typeof pwned + fine"), S("undefined1"));
    done(p);
}

/**
 * Check that a document which a javascript: address makes is no freer than the one before it.
 * @return (void)
 */
static void t_script_document(void) {
    static const char* const calls = "window.r = ''; fetch('/child').then(() => { r = 'yes' }, () "
                                     "=> { r = 'no' }); 1";
    Page* p                        = tab();
    go(p, "a.localhost", "/boxed");
    CHECK_STR(ev(p, "origin"), S("null"));
    for (int i = 0; i < 2; i++) {
        ev(p, i ? "location.reload(); 1"
                : "location = \"javascript:'<p id=made>x<script>var made = 1</\" + "
                  "\"script>'\"; 1");
        page_run(p, 1000);
        CHECK_STR(ev(p, "made + origin"), S("1null"));
        CHECK_STR(ev(p, "try { document.cookie } catch (e) { e.name }"), S("SecurityError"));
    }
    static const char* const paths[] = {"/tied", "/recoded"};
    for (size_t i = 0; i < ARRAY_LEN(paths); i++) {
        go(p, "a.localhost", paths[i]);
        CHECK_STR(ev(p, "document.featurePolicy ? '' : ''"), S(""));
        ev(p, "location = \"javascript:'<p id=made>x'\"; 1");
        page_run(p, 1000);
        ev(p, calls);
        page_run(p, 1000);
        CHECK_STR(ev(p, "document.getElementById('made') ? r : 'not made'"), S("no"));
        CHECK(!page_feature(p, S("camera")));
    }
    go(p, "a.localhost", "/recoded");
    CHECK_STR(ev(p, "document.characterSet"), S("windows-1251"));
    CHECK(!page_feature(p, S("camera")));
    done(p);
}

/**
 * Check that a link in a frame without scripts runs none in the page around it.
 * @return (void)
 */
static void t_script_link(void) {
    Page* p = tab();
    go(p, "a.localhost", "/plain");
    ev(p, "document.body.innerHTML = \"<iframe src=/link sandbox='allow-same-origin "
          "allow-top-navigation' style='position:fixed;left:0;top:0;width:300px;height:200px'>\"; "
          "1");
    page_run(p, 2000);
    page_paint(p, NULL);
    const MouseInfo m = {.x = 50, .y = 50, .detail = 1};
    page_mouse_move(p, &m);
    page_mouse_button(p, &m, true);
    page_mouse_button(p, &m, false);
    page_run(p, 500);
    CHECK_STR(ev(p, "typeof pwned"), S("undefined"));
    done(p);
}

/**
 * Check that a sandboxed frame saves files only when it may.
 * @return (void)
 */
static void t_save(void) {
    static const char* const allowed[] = {"allow-scripts", "allow-scripts allow-downloads"};
    for (int i = 0; i < 2; i++) {
        Page* p = tab();
        go(p, "a.localhost", "/plain");
        char js[400];
        snprintf(js, sizeof js,
                 "{ const f = document.createElement('iframe'); f.sandbox = '%s'; f.src = '/save'; "
                 "document.body.append(f) } 1",
                 allowed[i]);
        ev(p, js);
        page_run(p, 2000);
        CHECK(g_saved == i);
        done(p);
    }
}

/**
 * Check that a page does not learn where a request of another site was sent on to, neither from
 * its timing nor from the report of its own policy.
 * @return (void)
 */
static void t_where_redirects_lead(void) {
    Page* p = tab();
    go(p, "a.localhost", "/plain");
    ev(p, "new Image().src = 'http://b.localhost:%d/near'; "
          "fetch('http://b.localhost:%d/near?2', {mode: 'no-cors'}); 1");
    page_run(p, 2000);
    CHECK_STR(ev(p, "performance.getEntriesByType('resource').map(e => new URL(e.name).pathname + "
                    "new URL(e.name).search).sort().join()"),
              S("/near,/near?2"));
    go(p, "a.localhost", "/images");
    ev(p, "new Image().src = 'http://b.localhost:%d/far?1'; 1");
    page_run(p, 2000);
    CHECK_STR(ev(p, "seen.replace(/:\\d+/, '')"), S("http://b.localhost/far?1 "));
    done(p);
}

/**
 * Check that a worker does not learn from a script of another site where the request for it was
 * sent on to, nor what goes wrong in it later; and a page not from a sheet.
 * @return (void)
 */
static void t_script_of_others(void) {
    Page* p = tab();
    go(p, "a.localhost", "/plain");
    ev(p, "window.said = []; { const w = new Worker('/worker.js'); w.onmessage = e => "
          "said.push(e.data); w.onerror = e => { said.push([e.message, e.filename, e.lineno]"
          ".join()); e.preventDefault() } } 1");
    for (int i = 0; i < 50 && !str_eq(ev(p, "said.length"), S("2")); i++)
        page_run(p, 100);
    CHECK_STR(ev(p, "/calls/.test(said[0]) + ' ' + /called|signed/.test(said[0])"),
              S("true false"));
    CHECK_STR(ev(p, "said[1]"), S("Script error.,,0"));
    ev(p, "{ const l = document.createElement('link'); l.rel = 'stylesheet'; l.id = 'l'; l.href = "
          "'http://b.localhost:%d/dressed'; document.head.append(l); const s = "
          "document.createElement('style'); s.id = 's'; s.textContent = '@import url(' + l.href + "
          "'?2)'; document.head.append(s) } 1");
    page_run(p, 2000);
    CHECK_STR(ev(p, "getComputedStyle(document.querySelector('p')).color"), S("rgb(1, 2, 3)"));
    CHECK_STR(ev(p, "new URL(l.sheet.href).pathname"), S("/dressed"));
    CHECK_STR(ev(p, "new URL(s.sheet.cssRules[0].styleSheet.href).search"), S("?2"));
    done(p);
}

/**
 * Check that a page out of a file learns nothing of what is in the files beside it: not as a
 * script of a worker, whose errors name the words in it, nor as a module.
 * @return (void)
 */
static void t_files_beside(void) {
    ScratchPath dir;
    char path[700], url[800];
    CHECK(scratch_new(dir, "cbrules"));
    snprintf(path, sizeof path, "%s/token.txt", dir);
    CHECK(file_write(path, S("hunter2")));
    snprintf(path, sizeof path, "%s/page.html", dir);
    CHECK(file_write(
        path, S("<!doctype html><script>window.said = []; const hear = e => { "
                "said.push([e.message, e.filename, e.lineno].join()); e.preventDefault() }; "
                "onerror = m => { said.push(m); return true }; "
                "const w = new Worker('token.txt'); w.onerror = hear; "
                "for (const type of ['text', 'json', 'css']) import('./token.txt', {with: {type}})"
                ".then(m => said.push('read ' + m.default), e => said.push(e.name)); "
                "</script><script src=token.txt></script>")));
    snprintf(url, sizeof url, "file://%s", path);
    Page* p = tab();
    page_navigate(p, str_c(url));
    for (int i = 0; i < 50 && !str_eq(ev(p, "said.length"), S("5")); i++)
        page_run(p, 100);
    CHECK_STR(ev(p, "said.sort().join('|')"),
              S("Script error.|Script error.,,0|TypeError|TypeError|TypeError"));
    done(p);
    CHECK(scratch_free(dir));
}

/**
 * Check that a page takes a file of its own for a sheet that is none by its type, and no others.
 * @return (void)
 */
static void t_words_as_sheet(void) {
    static const char* const hosts[] = {"a.localhost", "b.localhost"};
    for (int i = 0; i < 2; i++) {
        Page* p = tab();
        char js[300];
        go(p, "a.localhost", "/plain");
        snprintf(js, sizeof js,
                 "{ const l = document.createElement('link'); l.rel = 'stylesheet'; l.href = "
                 "'http://%s:%%d/words'; document.head.append(l) } document.compatMode",
                 hosts[i]);
        CHECK_STR(ev(p, js), S("BackCompat"));
        page_run(p, 2000);
        CHECK(str_eq(ev(p, "getComputedStyle(document.querySelector('p')).color"),
                     S("rgb(1, 2, 3)")) == !i);
        done(p);
    }
}

/**
 * Check that an empty frame of a page from the internet is no nearer to this computer than the
 * page, also when it is loaded again.
 * @return (void)
 */
static void t_empty_frame_reach(void) {
    Page* p = tab();
    go(p, "a.localhost", "/public");
    const u8 far = page_reach(p).outside;
    CHECK(far != 0 && page_reach(page_frame(p, 0)).outside == far);
    ev(p, "frames[0].location = 'about:blank'; 1");
    page_run(p, 500);
    ev(p, "frames[0].location.reload(); 1");
    page_run(p, 500);
    CHECK_STR(ev(p, "typeof frames[0].document"), S("object"));
    CHECK(page_reach(page_frame(p, 0)).outside == far);
    done(p);
}

/**
 * Check that a form sent with POST goes only where a link could lead the frame.
 * @return (void)
 */
static void t_post_into_frame(void) {
    Page* p = tab();
    go(p, "a.localhost", "/framed");
    ev(p, "{ const f = document.createElement('form'); f.method = 'post'; f.target = 't'; f.action "
          "= 'http://b.localhost:%d/child'; document.body.append(f); f.submit() } 1");
    page_run(p, 2000);
    CHECK(page_nframes(p) == 1 && !str_starts(page_origin(page_frame(p, 0)), S("http://b.")));
    done(p);
}

/**
 * Test the rules on a local server with several names.
 * @return (int)
 */
int main(void) {
    srv_start(routes);
    snprintf(g_moved, sizeof g_moved, "Location: http://c.localhost:%d/pwn.js\r\n", srv_port);
    snprintf(g_sent_on, sizeof g_sent_on,
             "Location: http://c.localhost:%d/called.js?signed-in-as=me\r\n", srv_port);
    snprintf(g_sheet, sizeof g_sheet, "Location: http://c.localhost:%d/dress.css?as=me\r\n",
             srv_port);
    snprintf(g_images, sizeof g_images,
             "Content-Security-Policy: img-src http://b.localhost:%d\r\n", srv_port);
    B = browser_new(&(BrowserConfig){.insecure_test_mode = true});
    t_policy_in_history();
    t_policy_of_maker();
    t_nonce();
    t_script_document();
    t_script_link();
    t_save();
    t_where_redirects_lead();
    t_script_of_others();
    t_files_beside();
    t_words_as_sheet();
    t_post_into_frame();
    t_empty_frame_reach();
    browser_free(B);
    TEST_DONE();
}
