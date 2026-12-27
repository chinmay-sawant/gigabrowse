#include "../../src/shell/window_priv.h"
#include "../scratch.h"
#include "../test.h"
#include <stdio.h>
#include <string.h>

static const char markup[] =
    "<!doctype html><title>t</title><style>body{margin:0;background:#fff;color:#222}"
    "div,p{margin:0}.ad{height:100px;background:#f00}.box{padding:20px;height:60px}</style>"
    "<div class=box><p id=inner>in it</p></div><div class='ad open'>buy</div>"
    "<div style='height:2000px'>rest</div>"
    "<script>var seen=[];for(const k "
    "of['mousemove','mousedown','mouseup','click','keydown','keyup',"
    "'input'])addEventListener(k,e=>seen.push(k),true)</script>";

/**
 * Check the result of a script in the page of the window as text.
 * @param w (Win*)
 * @param js (const char*)
 * @param want (const char*)
 * @return (void)
 */
static void eval(Win* w, const char* js, const char* want) {
    Buf b = {0};
    page_eval(win_tab(w)->page, str_c(js), &b);
    CHECK_STR(buf_str(&b), str_c(want));
    buf_free(&b);
}

/**
 * Load markup as a page of the web into the active tab.
 * @param w (Win*)
 * @param html (const char*)
 * @param url (const char*)
 * @return (void)
 */
static void load(Win* w, const char* html, const char* url) {
    Page* p = win_tab(w)->page;
    page_load_html(p, str_c(html), str_c(url));
    page_run(p, 3000);
    win_frame(w, now_ms());
}

/**
 * Press and release a key.
 * @param w (Win*)
 * @param name (const char*)
 * @return (void)
 */
static void key(Win* w, const char* name) {
    KeyInfo k = {.key = str_c(name), .code = str_c(name)};
    win_key(w, &k, true);
    win_key(w, &k, false);
    win_frame(w, now_ms());
}

/**
 * Click a window point.
 * @param w (Win*)
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
static void press(Win* w, f32 x, f32 y) {
    win_mouse_move(w, x, y, (Mods){0}, x, y);
    win_frame(w, now_ms());
    win_mouse_down(w, x, y, 0, 1, (Mods){0}, x, y);
    win_mouse_up(w, x, y, 0, 1, (Mods){0}, x, y);
    win_frame(w, now_ms());
}

/**
 * Click a control of the panel or the picker, which has to be there.
 * @param w (Win*)
 * @param i (BoostControl)
 * @return (void)
 */
static void control(Win* w, BoostControl i) {
    win_frame(w, now_ms());
    const Rect r = chrome_rect(w, (HitId){H_BOOST_ACT, i});
    CHECK(!rect_empty(r));
    press(w, r.x + r.w / 2, r.y + r.h / 2);
}

/**
 * Give a line of the settings file to a new set of settings.
 * @param s (Settings*)
 * @param a (const char*)
 * @param b (const char*)
 * @param c (const char*)
 * @return (void)
 */
static void line(Settings* s, const char* a, const char* b, const char* c) {
    boost_load(s, (Str[3]){str_c(a), str_c(b), str_c(c)});
}

/**
 * Check what is kept of good and of damaged lines, and what a site is.
 * @return (void)
 */
static void keeping(void) {
    CHECK_STR(boost_site(S("https://www.a.example/b?c")), S("a.example"));
    CHECK_STR(boost_site(S("http://m.a.example:81/")), S("m.a.example"));
    CHECK(!boost_site(S("about:settings")).n && !boost_site(S("view-source:https://a.example/")).n);
    Settings s = {0};
    line(&s, "style", "a.example", "1 130 2 3");
    line(&s, "hide", "a.example", "div.ad > p");
    line(&s, "hide", "a.example", "div.ad > p");
    line(&s, "hide", "a.example", "}} body {");
    line(&s, "hide", "a.example", "");
    line(&s, "style", "b.example", "7 99999 88 -4");
    line(&s, "style", "c.example", "x");
    line(&s, "style", "d.example", "");
    line(&s, "style", "", "1 100 0 0");
    line(&s, "other", "e.example", "1 100 0 0");
    CHECK(s.boosts.n == 2);
    Boost* a = map_get(&s.boosts, S("a.example"));
    CHECK(a && a->dark && a->text == 130 && a->font == FONT_SERIF && a->width == WIDTH_NARROW);
    CHECK(a && a->hidden.n == 1);
    char out[32];
    boost_line(a, out);
    CHECK_STR(str_c(out), S("1 130 2 3"));
    Buf note = {0};
    boost_note(a, &note);
    CHECK_STR(buf_str(&note), S("dark page, text 130%, serif font, narrow, 1 hidden element"));
    buf_free(&note);
    Boost* b = map_get(&s.boosts, S("b.example"));
    CHECK(b && b->dark && b->text == 200 && b->font == FONT_SITE && b->width == WIDTH_SITE);
    for (int i = 0; i < 500; i++) {
        char sel[32];
        snprintf(sel, sizeof sel, "#x%d", i);
        line(&s, "hide", "a.example", sel);
    }
    CHECK(a && a->hidden.n == 200);
    srand(7);
    for (int i = 0; i < 3000; i++) {
        static const char some[] = ":not(is)[=\"\\]>+~ *#.a1|,{}\n\xff\xc3";
        char sel[64];
        const int n = rand() % 63;
        for (int k = 0; k < n; k++)
            sel[k] = some[(size_t)rand() % (sizeof some - 1)];
        sel[n] = 0;
        line(&s, i & 1 ? "hide" : "style", "f.example", sel);
    }
    boost_clear(&s.boosts);
}

/**
 * Check the selector that is made for the element with the attribute x.
 * @param w (Win*)
 * @param html (const char*) of the body
 * @param want (const char*)
 * @return (void)
 */
static void selector(Win* w, const char* html, const char* want) {
    load(w, html, "https://sel.example/");
    Selector* q = selector_parse(S("[x]"), false, false);
    Element* e  = selector_query(q, &page_document(win_tab(w)->page)->n);
    Buf b       = {0};
    CHECK(e && page_selector(e, &b));
    CHECK_STR(buf_str(&b), str_c(want));
    Selector* got = selector_parse(buf_str(&b), false, false);
    CHECK(got && selector_query(got, &page_document(win_tab(w)->page)->n) == e);
    if (got)
        selector_free(got);
    selector_free(q);
    buf_free(&b);
}

/**
 * Check that selectors say what lasts: no states, no names made up by tools, no more than needed.
 * @param w (Win*)
 * @return (void)
 */
static void selectors(Win* w) {
    selector(w, "<div id=banner x></div>", "#banner");
    selector(w, "<div id=ember1234 class='promo is-open css-1x2y3z' x></div>", "div.promo");
    selector(w, "<div class='Nav_x7Kq2z active top' x></div><p>", "div.top");
    selector(w, "<p id=a1></p><p id=a1 class=kk x></p>", "p.kk");
    selector(w, "<div class=card></div><div class=card x></div>", "div.card:nth-of-type(2)");
    selector(w, "<div id=side><p></p><p x></p></div><div><p></p><p></p></div>",
             "#side > p:nth-of-type(2)");
    selector(w, "<div class='a.b:c' x></div>", "div.a\\.b\\:c");
    selector(w, "<my-ad x></my-ad>", "my-ad");
    selector(w, "<div><p id=mwRA class=note x></p><p id=mwaw></p></div>", "p.note");
    selector(w, "<div id=mw-head x></div>", "#mw-head");
    selector(w, "<p><a href=/1>a</a><p><a href=/2 x>b</a>", "a[href=\"/2\"]");
    selector(w, "<b title='5 votes'></b><b title='7 votes' x></b>", "body > b:nth-of-type(2)");
    selector(w, "<ul><li><b></b><li><b x></b></ul>", "body > ul > li:nth-of-type(2) > b");
    selector(w, "<div><p x>the only one</p></div>", "body > div > p");
    selector(w, "<header x></header><main><p>", "body > header");
    selector(w, "<div class=top><div><i></i><p x></p></div></div>", "div.top > div > p");
    selector(w, "<nav><a href=/a>a</a><a href=/b?c x>b</a></nav>", "a[href=\"/b?c\"]");
    selector(w, "<nav><a title='1\\2'>a</a><a title='3\\4' x>b</a></nav>",
             "body > nav > a:nth-of-type(2)");
    selector(w, "<b class=kk title=t></b><b class=kk title=t href=u x></b>", "b.kk[href=\"u\"]");
}

/**
 * Check the picker: what it chooses, hides and brings back, and that the page learns nothing.
 * @param w (Win*)
 * @return (void)
 */
static void picker(Win* w) {
    load(w, markup, "https://pick.example/one");
    const Rect g = w->g.page;
    win_command(w, CMD_HIDE_ELEMENT);
    CHECK(w->boost.mode == BOOST_PICK && boost_covers(w));
    win_mouse_move(w, g.x + 40, g.y + 25, (Mods){0}, 0, 0);
    win_frame(w, now_ms());
    CHECK(w->boost.on && w->boost.to.h < 40 && w->boost.to.x == g.x + 20);
    key(w, "ArrowUp");
    CHECK(w->boost.up == 1 && w->boost.to.h == 100 && w->boost.to.w == g.w);
    key(w, "ArrowUp");
    CHECK(w->boost.up == 1);
    key(w, "ArrowDown");
    CHECK(w->boost.up == 0);
    win_insert_text(w, S("typed"));
    press(w, g.x + 40, g.y + 150);
    Boost* b = boost_of(S("pick.example"));
    CHECK(b && b->hidden.n == 1);
    if (b && b->hidden.n)
        CHECK_STR(str_c(b->hidden.p[0]), S("div.ad"));
    eval(w, "getComputedStyle(document.querySelector('.ad')).display", "none");
    eval(w, "seen.join()", "");
    CHECK(w->boost.mode == BOOST_PICK && w->toast.undo == UNDO_BOOST);
    toast_undo(w);
    CHECK(!boost_of(S("pick.example")));
    eval(w, "getComputedStyle(document.querySelector('.ad')).display", "block");
    press(w, g.x + 40, g.y + 150);
    win_edit(w, "undo");
    CHECK(!boost_of(S("pick.example")));
    press(w, g.x + 40, g.y + 150);
    b = boost_of(S("pick.example"));
    win_mouse_down(w, g.x + 40, g.y + 25, 0, 2, (Mods){0}, 0, 0);
    win_mouse_up(w, g.x + 40, g.y + 25, 0, 2, (Mods){0}, 0, 0);
    KeyInfo held = {.key = S("Enter"), .code = S("Enter"), .repeat = true};
    win_key(w, &held, true);
    win_key(w, &held, false);
    CHECK(b && b->hidden.n == 1);
    key(w, "Enter");
    CHECK(b && b->hidden.n == 2);
    win_edit(w, "undo");
    b = boost_of(S("pick.example"));
    CHECK(b && b->hidden.n == 1);
    key(w, "Escape");
    CHECK(w->boost.mode == BOOST_OFF);
    eval(w, "seen.join()", "");
    press(w, g.x + 40, g.y + 150);
    eval(w, "seen.join()", "mousemove,mousedown,mouseup,click");
    load(w, markup, "https://www.pick.example/two");
    eval(w, "getComputedStyle(document.querySelector('.ad')).display", "none");
    load(w, markup, "https://other.example/");
    eval(w, "getComputedStyle(document.querySelector('.ad')).display", "block");
    win_command(w, CMD_HIDE_ELEMENT);
    win_command(w, CMD_LOCATION);
    win_frame(w, now_ms());
    CHECK(w->boost.mode == BOOST_OFF);
    win_focus(w, FOCUS_PAGE);
}

/**
 * Check the panel with the mouse and with the keyboard.
 * @param w (Win*)
 * @return (void)
 */
static void panel(Win* w) {
    load(w, markup, "https://panel.example/");
    eval(w, "getComputedStyle(inner).fontSize", "16px");
    win_command(w, CMD_STYLE_SITE);
    control(w, BC_LARGER);
    control(w, BC_LARGER);
    control(w, BC_DARK);
    control(w, BC_FONT + FONT_MONO);
    control(w, BC_WIDTH + WIDTH_NARROW);
    Boost* b = boost_of(S("panel.example"));
    CHECK(b && b->text == 120 && b->dark && b->font == FONT_MONO && b->width == WIDTH_NARROW);
    eval(w, "getComputedStyle(inner).fontSize", "19.2px");
    eval(w, "getComputedStyle(inner).fontFamily", "ui-monospace, monospace");
    eval(w, "getComputedStyle(document.documentElement).maxWidth", "720px");
    eval(w, "getComputedStyle(document.body).backgroundColor", "rgb(255, 255, 255)");
    eval(w, "matchMedia('(prefers-color-scheme: dark)').matches", "false");
    eval(w, "seen.join()", "");
    key(w, "ArrowDown");
    key(w, " ");
    CHECK(b && !b->dark);
    key(w, "ArrowDown");
    key(w, "ArrowLeft");
    CHECK(b && b->text == 110);
    key(w, "Escape");
    CHECK(w->boost.mode == BOOST_OFF);
    win_command(w, CMD_STYLE_SITE);
    CHECK(boost_hide(boost_of(S("panel.example")), S(".ad")));
    control(w, BC_SHOW);
    b = boost_of(S("panel.example"));
    CHECK(b && !b->hidden.n && w->toast.undo == UNDO_BOOST);
    toast_undo(w);
    b = boost_of(S("panel.example"));
    CHECK(b && b->hidden.n == 1 && b->text == 110);
    control(w, BC_RESET);
    CHECK(!boost_of(S("panel.example")));
    toast_undo(w);
    b = boost_of(S("panel.example"));
    CHECK(b && b->hidden.n == 1 && b->text == 110 && b->font == FONT_MONO);
    control(w, BC_LARGER);
    CHECK(now_ms() >= w->toast.until);
    win_edit(w, "undo");
    b = boost_of(S("panel.example"));
    CHECK(b && b->text == 110);
    for (int i = 0; i < 100; i++) {
        boost_click(w, i & 1 ? BC_SMALLER : BC_LARGER);
        boost_click(w, BC_DARK);
    }
    for (int i = 0; i < 200; i++)
        boost_undo(w);
    CHECK(boost_of(S("panel.example")) && !boost_of(S("pick.example"))->dark);
    boost_click(w, BC_RESET);
    CHECK(!boost_of(S("panel.example")));
    eval(w, "getComputedStyle(inner).fontSize", "16px");
    eval(w, "seen.join()", "");
    control(w, BC_HIDE);
    CHECK(w->boost.mode == BOOST_PICK);
    control(w, BC_CLOSE);
    CHECK(w->boost.mode == BOOST_PANEL);
    win_command(w, CMD_NEW_TAB);
    win_edit(w, "cancelOperation");
    win_open(w, S(""), true, -1);
    win_frame(w, now_ms());
    CHECK(w->boost.mode == BOOST_OFF && !boost_can(win_tab(w)));
    win_command(w, CMD_STYLE_SITE);
    CHECK(w->boost.mode == BOOST_OFF);
}

static const char story[] =
    "<!doctype html><title>t</title><article><h1>A story</h1><p class=lead>LONG</p><p>LONG</p>"
    "<p>LONG</p><p>LONG</p><p>LONG</p></article><p class=promo>Buy this now</p>";

/**
 * Load a page with an article.
 * @param w (Win*)
 * @param url (const char*)
 * @return (void)
 */
static void load_story(Win* w, const char* url) {
    Buf b = {0};
    for (const char* s = story; *s; s++) {
        if (strncmp(s, "LONG", 4)) {
            buf_putc(&b, *s);
            continue;
        }
        for (int i = 0; i < 12; i++)
            buf_puts(&b,
                     S("Long ago, in a town by the sea, somebody wrote a line, and one more. "));
        s += 3;
    }
    buf_putc(&b, 0);
    load(w, b.p, url);
    buf_free(&b);
}

/**
 * Check a tab in the reader: the look of a site is for the page below, and changing it shows that.
 * @param w (Win*)
 * @return (void)
 */
static void with_reader(Win* w) {
    load_story(w, "https://story.example/");
    win_command(w, CMD_STYLE_SITE);
    win_frame(w, now_ms());
    CHECK(w->boost.mode == BOOST_PANEL);
    win_command(w, CMD_READER);
    win_frame(w, now_ms());
    CHECK(win_tab(w)->reader && w->boost.mode == BOOST_OFF);
    Boost* b = boost_make(S("story.example"));
    b->text  = 150;
    boost_changed(S("story.example"));
    page_run(win_tab(w)->page, 200);
    eval(w, "document.querySelector('article p').textContent.length>400", "true");
    win_command(w, CMD_STYLE_SITE);
    win_frame(w, now_ms());
    CHECK(!win_tab(w)->reader && w->boost.mode == BOOST_PANEL);
    eval(w, "getComputedStyle(document.querySelector('.promo')).fontSize", "24px");
    key(w, "Escape");
    CHECK(w->boost.mode == BOOST_OFF);
    win_command(w, CMD_READER);
    key(w, "Escape");
    CHECK(!win_tab(w)->reader);
    boost_forget(S("story.example"));
}

/**
 * Check a tab that slept while the look of its site changed: it wakes up with the new one, and
 * after an Undo with the old one.
 * @param w (Win*)
 * @return (void)
 */
static void with_sleep(Win* w) {
    load(w, markup, "https://sleepy.example/");
    Tab* t = win_tab(w);
    win_open(w, S("about:blank"), true, -1);
    CHECK(tab_may_sleep(t));
    tab_sleep(t);
    CHECK(!t->page && !boost_can(t));
    Boost* b = boost_make(S("sleepy.example"));
    b->dark  = true;
    b->text  = 120;
    boost_changed(S("sleepy.example"));
    win_select(w, tabs_find(w, t));
    CHECK(t->page && boost_can(t));
    load(w, markup, "https://sleepy.example/");
    eval(w, "getComputedStyle(inner).fontSize", "19.2px");
    boost_forget(S("sleepy.example"));
}

/**
 * Check that what the filter lists hide and what the user hides are both gone, each on its own.
 * @param w (Win*)
 * @return (void)
 */
static void with_lists(Win* w) {
    load(w, "<div class=adsbygoogle style='height:9px'>a</div><div class=mine>b</div><p>c",
         "https://both.example/");
    const char* seen = "[...document.querySelectorAll('div')].map(e=>getComputedStyle(e).display)"
                       ".join()";
    eval(w, seen, "none,block");
    CHECK(boost_hide(boost_make(S("both.example")), S(".mine")));
    boost_changed(S("both.example"));
    eval(w, seen, "none,none");
    block_set_site(S("https://both.example/"), false);
    page_user_style_changed(win_tab(w)->page);
    eval(w, seen, "block,none");
    block_set_site(S("https://both.example/"), true);
    boost_forget(S("both.example"));
    eval(w, seen, "none,block");
}

/**
 * Check the way of the keyboard through the window, and what assistive technology is told.
 * @param w (Win*)
 * @return (void)
 */
static void with_access(Win* w) {
    load(w, markup, "https://keys.example/");
    win_command(w, CMD_STYLE_SITE);
    win_frame(w, now_ms());
    CHECK(boost_at(w) == BC_DARK && !w->boost.ring);
    win_command(w, CMD_REGION_PREV);
    CHECK(w->focus == FOCUS_PAGE && boost_at(w) < 0 && w->boost.mode == BOOST_PANEL);
    key(w, " ");
    eval(w, "seen.join()", "keydown,keyup");
    win_command(w, CMD_REGION_NEXT);
    CHECK(boost_at(w) == BC_DARK && w->boost.ring);
    win_command(w, CMD_REGION_NEXT);
    CHECK(w->focus == FOCUS_CHROME && boost_at(w) < 0);
    win_command(w, CMD_REGION_PREV);
    CHECK(boost_at(w) == BC_DARK);
    HitIds v = {0};
    ax_kids(w, (HitId){0, 0}, &v);
    HitId group = {0};
    for (size_t i = 0; i < v.n; i++) {
        Buf name = {0};
        ax_name(w, v.p[i], &name);
        if (str_eq(buf_str(&name), S("Style this site")))
            group = v.p[i];
        buf_free(&name);
    }
    CHECK(group.kind == H_GROUP && !rect_empty(ax_rect(w, group)));
    v.n = 0;
    ax_kids(w, group, &v);
    CHECK(v.n == BC__N - 2);
    for (size_t i = 0; i < v.n; i++)
        CHECK(ax_parent_of(w, v.p[i]).i == group.i && ax_can_focus(v.p[i]));
    vec_free(&v);
    const HitId serif = {H_BOOST_ACT, BC_FONT + FONT_SERIF}, dark = {H_BOOST_ACT, BC_DARK};
    CHECK_STR(str_c(ax_role_of(w, serif)), S("AXRadioButton"));
    CHECK_STR(str_c(ax_role_of(w, dark)), S("AXCheckBox"));
    CHECK(!ax_selected(w, serif) && !ax_selected(w, dark));
    win_press(w, serif);
    win_press(w, dark);
    CHECK(ax_selected(w, serif) && ax_selected(w, dark));
    access_enter(w, serif);
    CHECK(boost_at(w) == serif.i);
    key(w, "ArrowRight");
    CHECK(boost_at(w) == BC_FONT + FONT_MONO);
    CHECK_STR(str_c(app.said), S("Mono"));
    key(w, "Escape");
    CHECK(boost_at(w) < 0 && !rect_empty(w->g.page));
    boost_forget(S("keys.example"));
    win_command(w, CMD_HIDE_ELEMENT);
    win_command(w, CMD_SITE);
    win_frame(w, now_ms());
    CHECK(w->focus == FOCUS_SITE && w->boost.mode == BOOST_OFF);
    win_command(w, CMD_STYLE_SITE);
    win_frame(w, now_ms());
    CHECK(w->focus == FOCUS_PAGE && w->boost.mode == BOOST_PANEL);
    key(w, "Escape");
}

/**
 * Check that the picker belongs to one half of a split view, and ends with its tab.
 * @param w (Win*)
 * @return (void)
 */
static void halves(Win* w) {
    load(w, markup, "https://left.example/");
    Tab* left  = win_tab(w);
    Tab* right = win_open(w, S("about:blank"), true, -1);
    load(w, markup, "https://right.example/");
    split_add(w, left, right, EDGE_RIGHT, false);
    win_select(w, tabs_find(w, left));
    win_frame(w, now_ms());
    CHECK(!rect_empty(w->g.rest[0]));
    win_command(w, CMD_HIDE_ELEMENT);
    press(w, w->g.rest[0].x + 40, w->g.rest[0].y + 150);
    CHECK(win_tab(w) == right && w->boost.mode == BOOST_OFF);
    CHECK(!boost_of(S("left.example")) && !boost_of(S("right.example")));
    eval(w, "seen.includes('click')", "true");
    win_command(w, CMD_HIDE_ELEMENT);
    press(w, w->g.page.x + 40, w->g.page.y + 150);
    CHECK(boost_of(S("right.example")) != NULL);
    win_command(w, CMD_CLOSE_TAB);
    win_frame(w, now_ms());
    CHECK(w->boost.mode == BOOST_OFF && win_tab(w) == left);
    toast_undo(w);
    CHECK(!boost_of(S("right.example")));
}

/**
 * Check that all that is ever painted of a styled page has its look: a dark ground, no hidden box.
 * @param w (Win*)
 * @return (void)
 */
static void first_paint(Win* w) {
    Boost* b = boost_make(S("first.example"));
    b->dark  = true;
    CHECK(boost_hide(b, S(".ad")));
    boost_changed(S("first.example"));
    Page* p = win_tab(w)->page;
    int wd = 0, ht = 0, painted = 0, bad = 0;
    wd          = (int)w->g.page.w;
    ht          = (int)w->g.page.h;
    Surface* px = surface_new(wd * 2, ht * 2);
    page_load_html(p, str_c(markup), S("https://first.example/"));
    for (f64 end = now_ms() + 600; now_ms() < end;) {
        page_step(p, 2);
        if (!page_needs_paint(p))
            continue;
        page_paint(p, px);
        painted++;
        const u32 v = px->px[150 * 2 * px->stride + 300], ground = px->px[4 * px->stride + 1000];
        bad += (v >> 16 & 255) > 80 || (ground >> 16 & 255) > 80;
    }
    CHECK(painted > 0 && bad == 0);
    surface_free(px);
}

/**
 * Check that about:settings lists the sites, that its links work, and that all lasts a restart.
 * @param dir (const char*) of the profile
 * @return (void)
 */
static void listed(const char* dir) {
    bool busy;
    app_free();
    CHECK(app_init(dir, false, &busy));
    app_open_initial((Str[]){S("about:settings")}, 1);
    Win* w = app.wins.p[0];
    win_resize(w, 1200, 800, 2);
    Boost* b = boost_of(S("first.example"));
    CHECK(b && b->dark && b->hidden.n == 1);
    page_run(win_tab(w)->page, 3000);
    eval(w,
         "var rows=()=>[...document.querySelectorAll('.filter')].filter(e=>"
         "e.querySelector('[href*=unstyle],[href*=unhide]'));"
         "rows().map(e=>e.firstChild.textContent).join('|')",
         "first.exampledark page, 1 hidden element|.ad|pick.example1 hidden element|div.ad");
    eval(w, "rows()[1].querySelector('.act').click()", "undefined");
    page_run(win_tab(w)->page, 3000);
    CHECK(b && b->hidden.n == 0);
    eval(w, "document.querySelector('[href*=unstyle]').click()", "undefined");
    page_run(win_tab(w)->page, 3000);
    CHECK(!boost_of(S("first.example")) && boost_of(S("pick.example")));
    eval(w, "document.querySelectorAll('[href*=unstyle],[href*=unhide]').length", "2");
    load(w, "<p>x", "https://evil.example/");
    page_navigate(win_tab(w)->page, S("about:settings?t=0&unstyle=pick.example"));
    page_run(win_tab(w)->page, 3000);
    CHECK(boost_of(S("pick.example")) != NULL);
}

/**
 * Run the tests.
 * @return (int)
 */
int main(void) {
    ScratchPath dir;
    if (!scratch_new(dir, "cbboost"))
        return 1;
    bool busy;
    keeping();
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    Win* w = app.wins.p[0];
    win_resize(w, 1200, 800, 2);
    win_set_key(w, true);
    win_open(w, S("about:blank"), true, -1);
    win_frame(w, now_ms());
    selectors(w);
    picker(w);
    panel(w);
    win_open(w, S("about:blank"), true, -1);
    with_reader(w);
    with_lists(w);
    with_access(w);
    with_sleep(w);
    win_open(w, S("about:blank"), true, -1);
    halves(w);
    win_open(w, S("about:blank"), true, -1);
    win_frame(w, now_ms());
    first_paint(w);
    listed(dir);
    app_free();
    CHECK(scratch_free(dir));
    TEST_DONE();
}
