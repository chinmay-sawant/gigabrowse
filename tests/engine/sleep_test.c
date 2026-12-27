#include "engine.h"
#include "../test.h"
#include "server.h"

#define TALL "<div style='height:3000px'>tall</div>"

static Route routes[] = {
    {"/was", "text/html", "<title>was</title><input name=t>", 0, 0, NULL, 0},
    {"/else", "text/html", "<title>else</title><input name=t>", 0, 0, NULL, 0},
    {"/form", "text/html",
     "<title>form</title><form><input name=t value=a><input name=p type=password>"
     "<textarea id=x>b</textarea><input name=c type=checkbox><input name=r type=radio value=1>"
     "<input name=r type=radio value=2><select name=s><option>1<option>2<option>3</select>"
     "<select name=m multiple><option>1<option>2<option>3</select><input name=u></form>"
     "<div id=box style='height:50px;overflow:auto'><div style='height:500px'>in</div></div>" TALL
     "<script>const f = document.forms[0]; let told = 0; f.addEventListener('input', () => "
     "told++); let seen; addEventListener('DOMContentLoaded', () => seen = f.t.value); const all = "
     "() => [f.t.value, f.x.value, f.c.checked, "
     "f.r.value, f.s.value, [...f.m.selectedOptions].map(o => o.value).join('+'), f.u.value]"
     ".join();</script>",
     0, 0, NULL, 0},
    {"/two", "text/html", "<title>two</title>" TALL, 0, 0, NULL, 0},
    {"/late", "text/html",
     "<title>late</title><div id=d></div><script>setTimeout(() => d.style.height = '4000px', 700)"
     "</script>",
     0, 0, NULL, 0},
    {"/edit", "text/html",
     "<title>edit</title><div id=e contenteditable style='height:100px'>x</div>", 0, 0, NULL, 0},
    {"/frame", "text/html",
     "<title>frame</title><body style='margin:0'><iframe srcdoc=\"<body style='margin:0'><input "
     "style='width:200px;height:40px'>\" style='border:0'></iframe>",
     0, 0, NULL, 0},
    {"/script", "text/html",
     "<title>script</title><body style='margin:0'><script>document.body.innerHTML = '<input "
     "style=\"width:200px;height:40px\">'</script>",
     0, 0, NULL, 0},
    {"/object", "text/html",
     "<title>object</title><body style='margin:0'><input style='width:200px;height:40px'><script>"
     "addEventListener('beforeunload', e => e.preventDefault())</script>",
     0, 0, NULL, 0},
    {"/busy", "text/html",
     "<title>busy</title><div id=d>x</div><script>let n = 0, t = 0; const f = () => { n++; "
     "d.style.width = n + 'px'; requestAnimationFrame(f); }; f(); setInterval(() => t++, 20); "
     "const s = []; document.addEventListener('visibilitychange', () => "
     "s.push(document.visibilityState));</script>",
     0, 0, NULL, 0},
    {"/calls", "text/html",
     "<title>calls</title><script>document.addEventListener('visibilitychange', () => "
     "alert(document.visibilityState))</script>",
     0, 0, NULL, 0},
    {"/moves", "text/html",
     "<title>moves</title><body style='background: #102030'><input name=t><script>onload = () => "
     "setTimeout(() => history.pushState(null, '', '/moved'), 1)</script>",
     0, 0, NULL, 0},
    {"/many", "text/html",
     "<title>many</title><body style='margin:0'><input style='width:200px;height:40px'><div id=d>"
     "</div><script>for (let i = 0; i < 400; i++) document.write('<input name=n>')</script>",
     0, 0, NULL, 0},
    {"/opens", "text/html",
     "<title>opens</title><input name=t><input name=u><script>addEventListener('input', () => {"
     "document.open(); document.write('<title>new</title>'); document.close(); })</script>",
     0, 0, NULL, 0},
    {.path = NULL},
};
static Browser* b;
static Page* page;

/**
 * Load a path of the test server in a new page.
 * @param path (const char*)
 * @return (void)
 */
static void start(const char* path) {
    Buf u = {0};
    buf_printf(&u, "http://localhost:%d%s", srv_port, path);
    page = page_new(b, NULL, 800, 600, 1);
    page_navigate(page, buf_str(&u));
    CHECK(page_run(page, 8000));
    buf_free(&u);
}

/**
 * Tell whether a script expression has a value.
 * @param js (const char*)
 * @param want (const char*)
 * @return (bool)
 */
static bool is(const char* js, const char* want) {
    Buf t = {0};
    page_eval(page, str_c(js), &t);
    bool same = str_eq(buf_str(&t), str_c(want));
    if (!same)
        fprintf(stderr, "%s: got " STR_FMT ", want %s\n", js, STR_ARG(buf_str(&t)), want);
    buf_free(&t);
    return same;
}

/**
 * Run a script for what it does.
 * @param js (const char*)
 * @return (void)
 */
static void run(const char* js) {
    Buf t = {0};
    page_eval(page, str_c(js), &t);
    buf_free(&t);
}

/**
 * Let the page live for a while.
 * @param ms (f64)
 * @return (void)
 */
static void live_for(f64 ms) {
    for (f64 end = now_ms() + ms; now_ms() < end;) {
        page_step(page, 5);
        if (page_needs_paint(page))
            page_update_rendering(page);
    }
}

/**
 * Click near the top left corner and type a letter.
 * @return (void)
 */
static void type_there(void) {
    MouseInfo m = {.x = 20, .y = 20, .button = 0, .buttons = 1};
    page_update_rendering(page);
    page_mouse_move(page, &m);
    page_mouse_button(page, &m, true);
    m.buttons = 0;
    page_mouse_button(page, &m, false);
    page_insert_text(page, S("z"), false);
}

/**
 * Put the page to sleep and wake it up in a new one.
 * @param ms (f64) how long it lives once it has loaded
 * @return (void)
 */
static void nap(f64 ms) {
    CHECK(page_may_sleep(page));
    PageState* s = page_sleep(page);
    page         = page_new(b, NULL, 800, 600, 1);
    page_wake(page, s);
    bool done = false;
    for (f64 end = now_ms() + 8000; !done && now_ms() < end;) {
        Buf t = {0};
        page_eval(page, S("document.readyState"), &t);
        done = str_eq(buf_str(&t), S("complete"));
        buf_free(&t);
        live_for(10);
    }
    live_for(ms);
}

/**
 * Check that fields, scroll positions, storage and history come back.
 * @return (void)
 */
static void test_back(void) {
    start("/form");
    run("f.t.value = 'typed'; f.x.value = 'two\\nlines'; f.c.checked = true; f.r[1].checked = true;"
        "f.s.selectedIndex = 2; f.m.options[0].selected = f.m.options[2].selected = true;"
        "sessionStorage.k = 'v'; history.replaceState({a: 7}, ''); box.scrollTop = 120;"
        "scrollTo(0, 900)");
    live_for(50);
    nap(50);
    CHECK(is("all()", "typed,two\nlines,true,2,3,1+3,"));
    CHECK(is("seen", "typed"));
    CHECK(is("told > 0", "true"));
    CHECK(is("sessionStorage.k + history.state.a", "v7"));
    CHECK(is("box.scrollTop + ',' + Math.round(scrollY)", "120,900"));
    CHECK(!page_can_go(page, -1) && !page_can_go(page, 1));
    page_free(page);
}

/**
 * Check that the name of a tab wakes up with its site, but does not go along to another one, and
 * that only what the user has typed counts as typed.
 * @return (void)
 */
static void test_name(void) {
    start("/was");
    run("name = 'number'; document.querySelector('input').value = 'script'");
    nap(50);
    CHECK(is("name + document.querySelector('input').value", "numberscript"));
    PageState* s = page_sleep(page);
    CHECK(!page_state_typed(s));
    page = page_new(b, NULL, 800, 600, 1);
    page_wake(page, s);
    Buf u = {0};
    buf_printf(&u, "http://127.0.0.1:%d/two", srv_port);
    page_navigate(page, buf_str(&u));
    buf_free(&u);
    CHECK(page_run(page, 8000));
    CHECK(is("document.title + name", "two"));
    page_free(page);
}

/**
 * Check that back and forward work after sleep, and that a page seen before is scrolled as it was.
 * @return (void)
 */
static void test_history(void) {
    char js[64];
    start("/form");
    run("scrollTo(0, 700)");
    live_for(50);
    snprintf(js, sizeof js, "location.href = '/two'");
    run(js);
    live_for(100);
    CHECK(page_run(page, 8000));
    CHECK(is("document.title", "two"));
    page_go(page, -1);
    CHECK(page_run(page, 8000));
    CHECK(is("document.title", "form"));
    nap(50);
    CHECK(is("document.title", "form") && is("Math.round(scrollY)", "700"));
    CHECK(page_can_go(page, 1) && !page_can_go(page, -1));
    page_go(page, 1);
    CHECK(page_run(page, 8000));
    CHECK(is("document.title", "two") && is("history.length", "2"));
    nap(50);
    PageStop stops[8];
    int at = 0;
    CHECK(page_trail(page, stops, 8, &at) == 2 && at == 1 && stops[0].y == 700);
    CHECK(page_trail(page, stops, 1, &at) == 1 && at == 0);
    CHECK(page_trail(page, stops, 8, &at) == 2);
    PageState* s = page_state_new(b, stops, 2, 1);
    page_state_trail_erase(s);
    CHECK(page_state_trail(s, stops, 8, &at) == 1 && at == 0);
    CHECK_STR(stops[0].url, page_url(page)->href);
    page_state_free(s);
    CHECK(page_trail(page, stops, 8, &at) == 2);
    s = page_state_new(b, stops, 2, 0);
    CHECK(page_state_trail(s, stops, 8, &at) == 2 && at == 0);
    CHECK(!page_state_new(b, stops, 0, 0) && !page_state_new(b, stops, 2, 2));
    PageStop bad[] = {{.url = S("javascript:1")}, stops[0]};
    CHECK(!page_state_new(b, bad, 2, 1));
    page_free(page);
    page = page_new(b, NULL, 800, 600, 1);
    page_wake(page, s);
    CHECK(page_run(page, 8000));
    CHECK(is("document.title", "form") && is("Math.round(scrollY)", "700"));
    CHECK(page_can_go(page, 1));
    page_go(page, 1);
    page_trail_erase(page);
    CHECK(page_run(page, 8000));
    CHECK(is("document.title", "two") && page_can_go(page, -1) && !page_can_go(page, 1));
    page_trail_erase(page);
    CHECK(is("history.length", "1") && !page_can_go(page, -1) && !page_can_go(page, 1));
    CHECK(page_trail(page, stops, 8, &at) == 1 && at == 0);
    run("location.hash = 'more'");
    nap(20);
    CHECK(is("history.length", "2") && page_can_go(page, -1));
    page_free(page);
}

/**
 * Check that a page which is somewhere else by now does not get what was typed.
 * @return (void)
 */
static void test_moved(void) {
    start("/was");
    run("document.querySelector('input').value = 'typed'");
    nap(50);
    CHECK(is("document.title + document.querySelector('input').value", "wastyped"));
    routes[0].status  = 302;
    routes[0].headers = "Location: /else\r\n";
    nap(50);
    CHECK(is("document.title + document.querySelector('input').value", "else"));
    page_free(page);
}

/**
 * Check that a page which grows late is scrolled once it is long enough, unless the user was first.
 * @return (void)
 */
static void test_late(void) {
    for (int user = 0; user < 2; user++) {
        start("/late");
        live_for(900);
        run("scrollTo(0, 2500)");
        live_for(30);
        nap(100);
        CHECK(is("scrollY < 100", "true"));
        live_for(1100);
        if (user) {
            page_wheel(page, &(MouseInfo){.x = 100, .y = 100, .wheel_y = 40});
            live_for(400);
        } else
            CHECK(is("Math.round(scrollY)", "2500"));
        run("scrollTo(0, 60)");
        live_for(700);
        CHECK(is("Math.round(scrollY)", "60"));
        page_free(page);
    }
}

/**
 * Check that a page stays awake after a letter was typed where sleep would lose it.
 * @param path (const char*)
 * @return (void)
 */
static void stays(const char* path) {
    start(path);
    CHECK(page_may_sleep(page));
    type_there();
    CHECK(!page_may_sleep(page));
    page_free(page);
}

/**
 * Check what keeps a page awake.
 * @return (void)
 */
static void test_stay(void) {
    stays("/edit");
    stays("/frame");
    stays("/script");
    stays("/object");
    start("/form");
    run("f.p.value = 'secret'");
    CHECK(page_may_sleep(page));
    type_there();
    CHECK(!page_may_sleep(page));
    run("f.p.value = ''");
    CHECK(page_may_sleep(page));
    page_reload(page, false);
    CHECK(!page_may_sleep(page));
    page_free(page);
    PageState* s = NULL;
    start("/two");
    s = page_sleep(page);
    page_state_free(s);
}

/**
 * Press Escape on the page, and let it go.
 * @return (bool) true when the page did something with it
 */
static bool escape(void) {
    const KeyInfo k = {.key = S("Escape"), .code = S("Escape"), .keycode = 27};
    page_key(page, &k, true);
    bool used = page_edit_command(page, "cancelOperation");
    page_key(page, &k, false);
    return used;
}

/**
 * Check that Escape counts as used when a script closed something with it, though it did not
 * cancel the event.
 * @return (void)
 */
static void escape_heard(void) {
    CHECK(!escape());
    run("document.body.innerHTML = '<div id=menu>menu</div>';"
        "addEventListener('keydown', e => { let m = document.getElementById('menu');"
        "if (e.key == 'Escape' && m) m.remove(); })");
    CHECK(escape());
    CHECK(!escape());
}

/**
 * Check that a page knows whether it holds something typed, in a frame too, and whether Escape
 * means anything to it: a quick window closes by that.
 * @return (void)
 */
static void test_typed(void) {
    static const char* const paths[] = {"/was", "/edit", "/frame"};
    for (size_t i = 0; i < ARRAY_LEN(paths); i++) {
        start(paths[i]);
        CHECK(!page_typed(page) && !page_edit_command(page, "cancelOperation"));
        type_there();
        CHECK(page_typed(page) && !page_edit_command(page, "cancelOperation"));
        page_free(page);
    }
    start("/form");
    run("f.t.value = 'by a script'");
    CHECK(!page_typed(page) && page_edit_command(page, "selectAll"));
    run("document.body.innerHTML = '<input type=search value=x>'; document.body.firstChild.focus();"
        "document.body.firstChild.select()");
    page_focus(page, true);
    CHECK(page_edit_command(page, "cancelOperation"));
    CHECK(is("document.querySelector('input').value", ""));
    CHECK(!page_edit_command(page, "cancelOperation"));
    escape_heard();
    page_free(page);
}

/**
 * Check that a page out of sight draws nothing and has rare timers, and goes on when shown.
 * @return (void)
 */
static void test_rest(void) {
    start("/busy");
    live_for(200);
    CHECK(is("n > 3 && t > 3 && !document.hidden", "true"));
    page_show(page, false);
    CHECK(is("document.hidden + s.join()", "truehidden"));
    run("n = t = 0");
    live_for(1200);
    CHECK(is("n", "0") && is("t > 0 && t < 4", "true"));
    page_show(page, true);
    page_show(page, true);
    live_for(200);
    CHECK(is("s.join()", "hidden,visible") && is("n > 3 && t > 5", "true"));
    page_free(page);
}

/**
 * Page host: count the dialogs.
 * @param ud (void*) int
 * @param kind (int)
 * @param msg (Str)
 * @param deflt (Str)
 * @param out (Buf*)
 * @return (int)
 */
static int count_dialog(void* ud, int kind, Str msg, Str deflt, Buf* out) { return ++*(int*)ud; }

/**
 * Check that a tab that goes out of sight cannot call the user back.
 * @return (void)
 */
static void test_calls(void) {
    Buf u = {0};
    int n = 0;
    buf_printf(&u, "http://localhost:%d/calls", srv_port);
    page = page_new(b, &(PageHost){.ud = &n, .dialog = count_dialog}, 800, 600, 1);
    page_navigate(page, buf_str(&u));
    CHECK(page_run(page, 8000));
    page_show(page, false);
    CHECK(n == 0);
    page_show(page, true);
    CHECK(n == 1);
    page_free(page);
    buf_free(&u);
}

static int leave_asked, leave_answer;

/**
 * Page host: count the questions whether a page may be left, and answer them.
 * @param ud (void*)
 * @param kind (int)
 * @param msg (Str)
 * @param deflt (Str)
 * @param out (Buf*)
 * @return (int)
 */
static int leave_dialog(void* ud, int kind, Str msg, Str deflt, Buf* out) {
    leave_asked += kind == DIALOG_LEAVE;
    return leave_answer;
}

/**
 * Check that a page with unsaved work is asked before it is loaded again and before a step back.
 * @return (void)
 */
static void test_leave(void) {
    Buf u = {0}, second = {0};
    buf_printf(&u, "http://localhost:%d/many", srv_port);
    buf_printf(&second, "http://localhost:%d/object", srv_port);
    page = page_new(b, &(PageHost){.dialog = leave_dialog}, 800, 600, 1);
    page_navigate(page, buf_str(&u));
    CHECK(page_run(page, 8000));
    page_navigate(page, buf_str(&second));
    CHECK(page_run(page, 8000));
    type_there();
    run("window.mark = 1");
    page_reload(page, false);
    CHECK(page_run(page, 8000));
    CHECK(leave_asked == 1 && is("document.title + window.mark", "object1"));
    page_go(page, -1);
    CHECK(page_run(page, 8000));
    CHECK(leave_asked == 2 && is("document.title + window.mark", "object1"));
    leave_answer = 1;
    page_reload(page, false);
    CHECK(page_run(page, 8000));
    CHECK(leave_asked == 3 && is("document.title + window.mark", "objectundefined"));
    type_there();
    page_go(page, -1);
    CHECK(page_run(page, 8000));
    CHECK(leave_asked == 4 && is("document.title", "many"));
    page_free(page);
    buf_free(&u);
    buf_free(&second);
}

/**
 * Check that a page which goes on to another address can sleep again, and that its tab has its
 * color before it is there.
 * @return (void)
 */
static void test_moves(void) {
    start("/moves");
    live_for(50);
    run("history.back()");
    live_for(50);
    page_update_rendering(page);
    CHECK(is("location.pathname", "/moves"));
    CHECK(page_may_sleep(page));
    PageState* s = page_sleep(page);
    Surface* px  = surface_new(8, 8);
    page         = page_new(b, NULL, 8, 8, 1);
    page_wake(page, s);
    page_paint(page, px);
    CHECK((px->px[9] & 0xffffff) == 0x102030 || (px->px[9] & 0xffffff) == 0x302010);
    surface_free(px);
    CHECK(page_run(page, 8000));
    live_for(600);
    CHECK(is("location.pathname", "/moved"));
    CHECK(page_may_sleep(page));
    page_free(page);
}

/**
 * Check a page that writes itself anew as soon as its first field is filled.
 * @return (void)
 */
static void test_opens(void) {
    start("/opens");
    run("document.querySelectorAll('input').forEach(e => e.value = 'x')");
    nap(400);
    CHECK(is("document.title + document.querySelectorAll('input').length", "new0"));
    page_free(page);
}

/**
 * Check that a page with more changed fields than are kept stays awake once it was used.
 * @return (void)
 */
static void test_many(void) {
    start("/many");
    run("document.querySelectorAll('[name=n]').forEach(e => e.value = 'x')");
    CHECK(page_may_sleep(page));
    type_there();
    CHECK(!page_may_sleep(page));
    run("document.querySelectorAll('[name=n]').forEach(e => e.value = '')");
    CHECK(page_may_sleep(page));
    page_free(page);
}

/**
 * Run the tests.
 * @return (int)
 */
int main(void) {
    srv_start(routes);
    b = browser_new(&(BrowserConfig){.insecure_test_mode = true});
    test_back();
    test_name();
    test_leave();
    test_history();
    test_moved();
    test_late();
    test_stay();
    test_typed();
    test_rest();
    test_calls();
    test_moves();
    test_many();
    test_opens();
    browser_free(b);
    TEST_DONE();
}
