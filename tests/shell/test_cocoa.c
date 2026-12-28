#include "../../src/shell/cocoa.c"
#include "hidden.h"
#include "../../src/shell/window_priv.h"
#define FAKE_ENGINE_NO_MAIN
#include "fake_engine.c"
#include "../test.h"

/**
 * Tell whether the fake engine logged a text.
 * @param s (const char*)
 * @return (bool)
 */
static bool logged(const char* s) { return str_find(buf_str(&fake.b), str_c(s)) >= 0; }

/**
 * Check that the chrome and the page were rendered into the surfaces the layers show.
 * @param w (Win*)
 * @return (void)
 */
static void rendered_layers(Win* w) {
    render(w->plat);
    Surface* s = hid_layer(w, L_CHROME);
    CHECK(s && s->w == (int)lroundf(w->w * w->dpr));
    if (s) {
        CHECK(s->px[0] >> 24 == 255);
        surface_free(s);
    }
    s = hid_layer(w, L_PAGE);
    CHECK(s != NULL);
    if (s) {
        CHECK(s->px[5] >> 24 == 255);
        surface_free(s);
    }
}

/**
 * Type into the address field: keys, a dead key, an input method and Return.
 * @param w (Win*)
 * @return (void)
 */
static void address_keys(Win* w) {
    hid_key(w, 0, "a", 0, false);
    hid_key(w, 11, "b", 0, false);
    CHECK_STR(buf_str(&win_tab(w)->addr.text), S("ab"));
    hid_key(w, 51, "\x7f", 0, false);
    CHECK_STR(buf_str(&win_tab(w)->addr.text), S("a"));
    hid_ime(w, "\xC2\xB4", NULL);
    CHECK(hid_has_marked(w));
    hid_ime(w, NULL, "\xC3\xA9");
    CHECK(!hid_has_marked(w));
    CHECK_STR(buf_str(&win_tab(w)->addr.text), S("a\xC3\xA9"));
    win_edit(w, "selectAll");
    win_insert_text(w, S("example.net"));
    hid_key(w, 36, "\r", 0, false);
    CHECK_STR(str_c(win_tab(w)->url), S("https://example.net/"));
    CHECK(w->focus == FOCUS_PAGE);
}

/**
 * Check that the page gets the key first, then the text or the command.
 * @param w (Win*)
 * @return (void)
 */
static void page_keys(Win* w) {
    fake.b.n = 0;
    hid_key(w, 0, "a", 0, false);
    CHECK(logged("key:a/KeyA/65 text:a"));
    fake.b.n = 0;
    hid_key(w, 123, "\xEF\x9C\x82", 1UL << 21 | 1UL << 23, false);
    CHECK(logged("key:ArrowLeft/ArrowLeft/37 cmd:moveLeft"));
    fake.b.n = 0;
    hid_key(w, 36, "\r", 0, false);
    CHECK(logged("key:Enter/Enter/13 cmd:insertNewline"));
    fake.b.n = 0;
    hid_ime(w, "\xE3\x81\x8B", "\xE8\x9A\x8A");
    CHECK(logged("mark:\xE3\x81\x8B text:\xE8\x9A\x8A"));
}

/**
 * Send the release of a key, 59 for Control.
 * @param w (Win*)
 * @param vk (int)
 * @param chars (const char*)
 * @return (void)
 */
static void release(Win* w, int vk, const char* chars) {
    PWin* p = w->plat;
    id e    = ((id (*)(id, SEL, unsigned long, CGPoint, unsigned long, f64, long, id, id, id, BOOL,
                       unsigned short))objc_msgSend)(
        CLS("NSEvent"),
        sel_registerName("keyEventWithType:location:modifierFlags:timestamp:windowNumber:context:"
                         "characters:charactersIgnoringModifiers:isARepeat:keyCode:"),
        vk == 59 ? 12UL : 11UL, CGPointZero, 0, now_ms() / 1000,
        MSG(long, p->window, "windowNumber"), NULL, ns(chars), ns(chars), NO, (unsigned short)vk);
    MSG(void, p->view, vk == 59 ? "flagsChanged:" : "keyUp:", e);
}

/**
 * Check the menu shortcuts for tabs, zoom and find.
 * @param w (Win*)
 * @return (void)
 */
static void menu_shortcuts(Win* w) {
    fake.keeps = true;
    hid_key(w, 3, "f", CM_, true);
    CHECK(!w->find_open);
    hid_key(w, 17, "t", CM_, true);
    CHECK(w->tabs.n == 2);
    hid_key(w, 13, "w", CM_, true);
    CHECK(w->tabs.n == 1);
    fake.keeps = false;
    fake.b.n   = 0;
    hid_key(w, 17, "t", CM_, true);
    CHECK(w->tabs.n == 2 && w->focus == FOCUS_ADDR);
    CHECK(logged("key:t/KeyT/84"));
    hid_key(w, 18, "1", CM_, true);
    CHECK(w->active == 0);
    hid_key(w, 48, "\t", CT_, true);
    CHECK(w->sw.on && w->active == 0);
    release(w, 59, "");
    CHECK(!w->sw.on && w->active == 1);
    hid_key(w, 48, "\x19", CT_ | SH_, true);
    release(w, 59, "");
    CHECK(w->active == 0);
    hid_key(w, 48, "\t", CT_, true);
    hid_key(w, 53, "\x1b", CT_, true);
    fake.ups = 0;
    release(w, 53, "\x1b");
    CHECK(!fake.ups);
    release(w, 59, "");
    CHECK(w->active == 0 && fake.ups == 1);
    release(w, 53, "\x1b");
    CHECK(fake.ups == 2);
    hid_key(w, 13, "w", CM_, true);
    CHECK(w->tabs.n == 1);
    hid_key(w, 17, "t", CM_ | SH_, true);
    CHECK(w->tabs.n == 2 && w->active == 0 + (w->tabs.p[1] == win_tab(w)));
    hid_key(w, 24, "=", CM_, true);
    f32 z = page_zoom(win_tab(w)->page);
    CHECK(z > 1);
    hid_key(w, 24, "+", CM_, true);
    CHECK(page_zoom(win_tab(w)->page) > z);
    hid_key(w, 29, "0", CM_, true);
    CHECK(page_zoom(win_tab(w)->page) == 1);
    hid_key(w, 3, "f", CM_, true);
    CHECK(w->find_open && w->focus == FOCUS_FIND);
    hid_key(w, 53, "\x1b", 0, false);
    CHECK(!w->find_open);
}

/**
 * Return the first element below another with a label.
 * @param e (id)
 * @param label (const char*)
 * @param nth (int*) how many to pass over
 * @return (id) or NULL
 */
static id labelled(id e, const char* label, int* nth) {
    id k = MSG(id, e, "accessibilityChildren"), found = NULL;
    for (unsigned long i = 0; k && i < MSG(unsigned long, k, "count") && !found; i++) {
        id c = MSG(id, k, "objectAtIndex:", i);
        if (str_eq(from_ns(MSG(id, c, "accessibilityLabel")), str_c(label)) && !(*nth)--)
            return c;
        found = labelled(c, label, nth);
    }
    return found;
}

/**
 * Use the card about the site with real keys: Tab, Space and Escape.
 * @param w (Win*)
 * @return (void)
 */
static void site_keys(Win* w) {
    win_navigate(w, S("https://a.host.with.more.names.than.the.card.has.room.for.keys.example/"));
    hid_run(60);
    win_command(w, CMD_SITE);
    CHECK(w->focus == FOCUS_SITE && w->site.at == SITE_COPY);
    fake.n = 0;
    hid_key(w, 48, "\t", 0, false);
    CHECK(w->site.at == SITE_ZOOM_OUT);
    hid_key(w, 48, "\x19", SH_, false);
    hid_key(w, 48, "\x19", SH_, false);
    CHECK(w->site.at == SITE_BLOCK && block_on(S("https://keys.example/")));
    hid_key(w, 49, " ", 0, false);
    CHECK(!block_on(S("https://keys.example/")) && w->focus == FOCUS_SITE);
    CHECK(!logged("key") && !logged("insert"));
    hid_run(200);
    render(w->plat);
    Surface* s = hid_layer(w, L_POPUP);
    CHECK(s && s->w > 300 && s->h > 300);
    surface_free(s);
    PWin* p  = w->plat;
    int skip = 0;
    id sw    = labelled(p->view, "Block ads and trackers", &skip);
    skip     = 0;
    id more  = labelled(p->view, "Zoom in", &skip);
    CHECK(sw && more && ax_focus_elem(p->view, NULL) == sw);
    CHECK_STR(from_ns(MSG(id, sw, "accessibilityRole")), S("AXCheckBox"));
    CHECK(MSG(BOOL, sw, "isAccessibilityFocused"));
    CHECK(!MSG(BOOL, MSG(id, sw, "accessibilityValue"), "boolValue"));
    MSG(void, more, "setAccessibilityFocused:", (BOOL)YES);
    CHECK(w->site.at == SITE_ZOOM_IN && ax_focus_elem(p->view, NULL) == more);
    hid_key(w, 53, "\x1b", 0, false);
    CHECK(w->focus == FOCUS_PAGE);
    for (int i = 0; i < 40; i++) {
        hid_run(15);
        render(w->plat);
    }
    CHECK(rect_empty(w->g.site));
}

/**
 * Click, resize the window, and check the traffic lights and the draggable strip.
 * @param w (Win*)
 * @return (void)
 */
static void mouse_and_size(Win* w) {
    hid_run(400);
    hid_mouse(w, 1, w->g.reload.x + 10, w->g.reload.y + 10, 1);
    hid_mouse(w, 2, w->g.reload.x + 10, w->g.reload.y + 10, 1);
    CHECK(logged("reload"));
    hid_mouse(w, 1, 100, 300, 1);
    CHECK(fake.mx == 100 && fake.my == 300 - w->g.chrome_h);
    hid_mouse(w, 2, 100, 300, 1);
    hid_resize(w, 777, 555);
    CHECK(w->w == 777);
    int pw, ph;
    f32 d;
    fake_size(win_tab(w)->page, &pw, &ph, &d);
    CHECK(pw == 777);
    Surface* s = hid_layer(w, L_PAGE);
    CHECK(s && s->w == (int)lroundf(777 * w->dpr));
    if (s)
        surface_free(s);
    for (int i = 0; i < 3; i++) {
        Point l = hid_light(w, i);
        if (fabsf(l.y - 20) > 1.5f || fabsf(l.x - 21 - 20 * (f32)i) > 8)
            fprintf(stderr, "  light %d at %g,%g\n", i, l.x, l.y);
        CHECK(fabsf(l.y - 20) <= 1.5f);
    }
    CHECK(hid_strip_hit(w, 200, 12));
    CHECK(hid_strip_hit(w, 400, 30));
    CHECK(!hid_strip_hit(w, hid_light(w, 0).x, hid_light(w, 0).y));
}

/**
 * Check that every control is accessible, says what it is, and can be pressed.
 * @param w (Win*)
 * @return (void)
 */
static void accessibility(Win* w) {
    PWin* p             = w->plat;
    win_tab(w)->loading = false;
    id k                = ax_children(p->view, NULL);
    CHECK(MSG(unsigned long, k, "count") == 3);
    id tabs = MSG(id, k, "objectAtIndex:", 0UL), list = MSG(id, tabs, "accessibilityChildren");
    CHECK_STR(from_ns(MSG(id, tabs, "accessibilityRole")), S("AXTabGroup"));
    CHECK(MSG(unsigned long, list, "count") == w->tabs.n);
    id tab = MSG(id, list, "objectAtIndex:", 0UL);
    CHECK_STR(from_ns(MSG(id, tab, "accessibilityRole")), S("AXRadioButton"));
    CHECK(MSG(id, tab, "accessibilityParent") == tabs);
    CHECK(MSG(id, MSG(id, tabs, "accessibilityChildren"), "objectAtIndex:", 0UL) == tab);
    int skip   = 0;
    id reload  = labelled(p->view, "Reload", &skip);
    skip       = 0;
    id address = labelled(p->view, "Address and search", &skip);
    CHECK(reload && address);
    fake.b.n = 0;
    if (reload)
        MSG(BOOL, reload, "accessibilityPerformPress");
    CHECK(logged("reload"));
    if (reload)
        MSG(void, reload, "setAccessibilityFocused:", (BOOL)YES);
    CHECK(access_at(w).kind == H_RELOAD && MSG(BOOL, reload, "isAccessibilityFocused"));
    CHECK(ax_focus_elem(p->view, NULL) == reload);
}

/**
 * Check that a tab keeps its element when it moves, what can be done with it, and what is left of
 * the element when the tab is closed.
 * @param w (Win*)
 * @return (void)
 */
static void tab_elements(Win* w) {
    PWin* p = w->plat;
    Tab* t  = win_open(w, S("https://moves.example/"), true, 0);
    id e    = MSG(id, ax_elem(p, (HitId){H_TAB, 0}), "retain");
    CHECK(MSG(BOOL, e, "isAccessibilitySelected"));
    access_move(w, (HitId){H_TAB, 0}, 1);
    CHECK(tabs_find(w, t) == 1 && ax_elem(p, (HitId){H_TAB, 1}) == e && ax_live(e)->h.i == 1);
    id acts = MSG(id, e, "accessibilityCustomActions");
    CHECK(MSG(unsigned long, acts, "count") >= 3);
    CHECK(MSG(BOOL, e, "cbAxPin") && t->pinned);
    CHECK(MSG(BOOL, e, "cbAxClose"));
    CHECK(tabs_find(w, t) >= 0 && !t->page);
    CHECK(MSG(BOOL, e, "cbAxPin") && MSG(BOOL, e, "cbAxClose") && tabs_find(w, t) < 0);
    ax_children(p->view, NULL);
    CHECK(!ax_ref(e)->p && !MSG(BOOL, e, "accessibilityPerformPress"));
    CHECK_STR(from_ns(MSG(id, e, "accessibilityLabel")), S(""));
    MSG(void, e, "release");
}

/**
 * Check F6 with the real events, and that arrows and Space go to the list and not to the page.
 * @param w (Win*)
 * @return (void)
 */
static void focus_keys(Win* w) {
    win_focus(w, FOCUS_PAGE);
    while (w->tabs.n < 2)
        win_open(w, S("https://more.example/"), true, -1);
    win_select(w, 0);
    win_focus(w, FOCUS_PAGE);
    w->toast.until = 0;
    hid_key(w, 97, "\xEF\x9C\x89", 1UL << 23, true);
    CHECK(access_at(w).kind == H_TAB && access_at(w).i == 0);
    fake.b.n = 0;
    hid_key(w, 124, "\xEF\x9C\x83", 1UL << 21 | 1UL << 23, false);
    CHECK(access_at(w).kind == H_TAB && access_at(w).i == 1 && w->active == 0);
    hid_key(w, 49, " ", 0, false);
    CHECK(w->active == 1 && w->focus == FOCUS_CHROME && !logged("key:") && !logged("text:"));
    hid_key(w, 97, "\xEF\x9C\x89", 1UL << 23 | SH_, true);
    CHECK(w->focus == FOCUS_PAGE);
    hid_key(w, 126, "\xEF\x9C\x80", CM_ | OP_ | 1UL << 23 | 1UL << 21, true);
    CHECK(w->active == 0);
}

/**
 * Press Command-K.
 * @param w (Win*)
 * @return (void)
 */
static void press_bar(Win* w) { hid_key(w, 40, "k", CM_, true); }

/**
 * Tell whether the command bar is open and empty, with the keyboard in it.
 * @param w (Win*)
 * @return (bool)
 */
static bool bar_ready(Win* w) {
    return w->focus == FOCUS_ADDR && w->bar == BAR_COMMANDS && win_field(w) == &w->cmd &&
           !w->cmd.text.n;
}

/**
 * Check that Command-K opens the command bar from each place that has the keyboard, also while the
 * page would keep it, that it closes it again, and that tabs and pages stay.
 * @param w (Win*)
 * @return (void)
 */
static void bar_from_fields(Win* w) {
    const size_t tabs         = w->tabs.n;
    Tab* t                    = win_tab(w);
    static const Focus from[] = {FOCUS_FIND, FOCUS_ADDR, FOCUS_CHROME, FOCUS_FOLDER, FOCUS_SITE};
    for (size_t i = 0; i < ARRAY_LEN(from) * 2; i++) {
        const Focus f = from[i / 2];
        fake.keeps    = i % 2;
        win_focus(w, FOCUS_PAGE);
        if (f == FOCUS_FIND)
            win_command(w, CMD_FIND);
        else if (f == FOCUS_ADDR)
            win_command(w, CMD_LOCATION);
        else if (f == FOCUS_CHROME)
            win_command(w, CMD_REGION_NEXT);
        else if (f == FOCUS_FOLDER)
            folder_new(w, NULL);
        else
            win_command(w, CMD_SITE);
        CHECK(w->focus == f);
        fake.b.n = 0;
        press_bar(w);
        CHECK(bar_ready(w) && !logged("key:k"));
        win_insert_text(w, S("setti"));
        CHECK_STR(buf_str(&w->cmd.text), S("setti"));
        press_bar(w);
        CHECK(w->bar == BAR_COMMANDS && !w->cmd.text.n);
        press_bar(w);
        CHECK_STR(buf_str(&w->cmd.text), S("setti"));
        win_edit(w, "cancelOperation");
        CHECK(w->focus == FOCUS_PAGE && !w->bar && !w->omni.open);
        CHECK(w->tabs.n == tabs && win_tab(w) == t);
    }
    fake.keeps = false;
}

/**
 * Check Command-K in a page that keeps it and in one that does not, with the sidebar shown, hidden
 * and tabs along the top, on the start page, and when it belongs to another command.
 * @param w (Win*)
 * @return (void)
 */
static void bar_key(Win* w) {
    const bool side = app.prof.set.sidebar;
    win_navigate(w, S("https://docs.example/"));
    win_focus(w, FOCUS_PAGE);
    const size_t tabs = w->tabs.n;
    fake.keeps        = true;
    fake.b.n          = 0;
    for (int i = 0; i < 2; i++) {
        press_bar(w);
        CHECK(w->focus == FOCUS_PAGE && !w->bar && logged("key:k/KeyK/75"));
        fake.b.n = 0;
    }
    fake.keeps = false;
    for (int i = 0; i < 3; i++) {
        app.prof.set.sidebar     = i > 0;
        app.prof.set.side_hidden = i == 2;
        chrome_layout(w);
        fake.b.n = 0;
        press_bar(w);
        CHECK(bar_ready(w) && logged("key:k/KeyK/75") && w->tabs.n == tabs);
        chrome_layout(w);
        CHECK(!rect_empty(w->g.card));
        press_bar(w);
        CHECK(w->focus == FOCUS_PAGE && w->tabs.n == tabs);
        if (i == 1)
            bar_from_fields(w);
    }
    win_command(w, CMD_FULL_PAGE);
    press_bar(w);
    chrome_layout(w);
    CHECK(w->bare.on && bar_ready(w) && !rect_empty(w->g.card));
    press_bar(w);
    CHECK(w->bare.on && w->focus == FOCUS_PAGE && w->tabs.n == tabs);
    win_command(w, CMD_FULL_PAGE);
    CHECK(!w->bare.on);
    app.prof.set.side_hidden = false;
    app.prof.set.sidebar     = side;

    press_bar(w);
    win_insert_text(w, S("one.example.net"));
    hid_key(w, 36, "\r", 0, false);
    CHECK(w->tabs.n == tabs + 1 && w->focus == FOCUS_PAGE);
    CHECK_STR(tab_url(win_tab(w)), S("https://one.example.net/"));
    win_open(w, S(""), true, -1);
    CHECK(w->focus == FOCUS_ADDR && !w->bar);
    press_bar(w);
    CHECK(bar_ready(w) && w->tabs.n == tabs + 2);
    win_insert_text(w, S("two.example.net"));
    hid_key(w, 36, "\r", 0, false);
    CHECK(w->tabs.n == tabs + 2);
    CHECK_STR(tab_url(win_tab(w)), S("https://two.example.net/"));

    keys_choose(CMD_DUP_TAB, (KeyCombo){'k', KEY_META});
    CHECK(!*command_keys(CMD_BAR));
    press_bar(w);
    CHECK(w->tabs.n == tabs + 3 && !w->bar && w->focus == FOCUS_PAGE);
    win_command(w, CMD_BAR);
    CHECK(bar_ready(w));
    win_command(w, CMD_BAR);
    keys_reset_all();
    CHECK_STR(str_c(command_keys(CMD_BAR)), S("⌘K"));
    while (w->tabs.n > tabs)
        win_command(w, CMD_CLOSE_TAB);
}

/**
 * Check that a drop belongs to the page when it wants it, and opens the file otherwise.
 * @param w (Win*)
 * @return (void)
 */
static void drops(Win* w) {
    Str f           = S("/tmp/x y.html");
    size_t tn       = w->tabs.n;
    fake.b.n        = 0;
    fake.takes_drop = true;
    CHECK(win_drag_over(w, 300, 300, &f, 1, S(""), false));
    win_drop(w, 300, 300, &f, 1, S(""));
    CHECK(logged("drag:drop"));
    CHECK(w->tabs.n == tn && !str_starts(str_c(win_tab(w)->url), S("file:")));
    fake.takes_drop = false;
    CHECK(!win_drag_over(w, 300, 300, NULL, 0, S("some words"), false));
    win_drop(w, 300, 300, &f, 1, S(""));
    CHECK_STR(tab_url(win_tab(w)), S("file:///tmp/x%20y.html"));
}

/**
 * Check on a pasteboard of our own that text can be pasted, and whether it is marked as private.
 * @param marked (bool)
 * @return (void)
 */
static void copies(bool marked) {
    id pb = MSG(id, CLS("NSPasteboard"), "pasteboardWithUniqueName");
    clip_fill(pb, S("copied"));
    CHECK_STR(from_ns(MSG(id, pb, "stringForType:", ns("public.utf8-plain-text"))), S("copied"));
    CHECK(marked == !!MSG(id, pb, "stringForType:", ns("org.nspasteboard.ConcealedType")));
    MSG(void, pb, "releaseGlobally");
}

/**
 * Open a private window and check what the system is told of it, where a link
 * from another application goes, and that all of it ends with the window.
 * @param w (Win*) an ordinary window
 * @return (void)
 */
static void private_windows(Win* w) {
    copies(false);
    win_command(w, CMD_NEW_PRIVATE);
    App* p = app_private();
    CHECK(p && p->wins.n == 1);
    if (!p)
        return;
    Win* v = p->wins.p[0];
    app_enter(p);
    copies(true);
    Tab* t = win_tab(v);
    free(t->title);
    t->title = xmalloc(401);
    memset(t->title, 'x', 400);
    t->title[400] = 0;
    win_update_title(v);
    Str title = from_ns(MSG(id, ((PWin*)v->plat)->window, "title"));
    CHECK(title.n == 200 && str_starts(title, S("Private: ")));

    const size_t tabs = w->tabs.n;
    id url            = MSG(id, CLS("NSURL"), "URLWithString:", ns("https://mail.example/"));
    win_set_key(v, true);
    CHECK(front() == v);
    links_start();
    open_urls(delegate, NULL, ns_app, MSG(id, CLS("NSArray"), "arrayWithObject:", url));
    CHECK(p->wins.n == 1 && v->tabs.n == 1 && w->tabs.n == tabs + 1);
    CHECK(front() == v);
    win_navigate(v, S("https://secret.example/"));
    win_focus(v, FOCUS_PAGE);
    press_bar(v);
    CHECK(bar_ready(v) && v->tabs.n == 1 && w->bar == BAR_EDIT);
    press_bar(v);
    CHECK(v->focus == FOCUS_PAGE && v->tabs.n == 1);
    win_command(v, CMD_CLOSE_WINDOW);
    hid_run(100);
    CHECK(!app_private() && front() == w);
}

/**
 * Switch the theme, open and close windows, and update the history menu.
 * @param w (Win*) closed at the end
 * @return (void)
 */
static void theme_and_windows(Win* w) {
    plat_apply_theme(THEME_DARK);
    CHECK(app.dark && w->dark);
    plat_apply_theme(THEME_LIGHT);
    CHECK(!app.dark);
    win_command(w, CMD_NEW_WINDOW);
    CHECK(app.wins.n == 2);
    hid_run(100);
    win_command(app.wins.p[1], CMD_CLOSE_WINDOW);
    CHECK(app.wins.n == 1);
    hid_run(100);
    CHECK(!app.dead_wins.n);
    id dock = MSG(id, delegate, "applicationDockMenu:", ns_app), first = NULL;
    CHECK(MSG(long, dock, "numberOfItems") == 2 && (first = MSG(id, dock, "itemAtIndex:", 0L)));
    CHECK_STR(from_ns(MSG(id, first, "title")), S("New Window"));
    CHECK(MSG(id, first, "target") == delegate && MSG(long, first, "tag") == CMD_NEW_WINDOW &&
          MSG(BOOL, delegate, "respondsToSelector:", MSG(SEL, first, "action")));
    menu_update(delegate, NULL, hist_menu);
    CHECK(MSG(long, hist_menu, "numberOfItems") > hist_fixed);
    while (w->tabs.n > 1)
        win_close_tab(w, 1);
    win_focus(w, FOCUS_PAGE);
    fake.closes = true;
    release(w, 59, "");
    CHECK(!app.wins.n);
}

/**
 * MediaFrame.release.
 * @param f (MediaFrame*)
 * @return (void)
 */
static void film_free(MediaFrame* f) {
    surface_free(f->s);
    free(f);
}

/**
 * Check that a video lies beneath the page it belongs to and beneath no other.
 * @param w (Win*)
 * @param t (const Tab*) whose page has it
 * @return (void)
 */
static void film_with(Win* w, const Tab* t) {
    PWin* p = w->plat;
    render(p);
    for (int l = L_PAGE5; l <= L_PAGE; l++) {
        const bool has       = t && win_shown(w, (LayerId)l) == t;
        const VideoLayers* v = &p->video[l];
        CHECK(v->v.n == (size_t)has);
        if (has && v->v.n) {
            CHECK(MSG(id, v->v.p[0].layer, "superlayer") == p->layer[l]);
            CHECK(p->buf[l].tab == t->id);
            CHECK(MSG(id, p->face[l], "contents") == p->buf[l].surf[p->buf[l].cur]);
        }
    }
}

/**
 * Play a video in one page of a split view while the input goes from one to the other: the pages
 * change their layers, and the video goes along.
 * @param w (Win*)
 * @return (void)
 */
static void split_video(Win* w) {
    Tab* film = win_open(w, S("https://film.example/"), true, -1);
    Tab* text = win_open(w, S("https://text.example/"), true, -1);
    hid_run(50);
    MediaFrame* f = xcalloc(1, sizeof *f);
    *f = (MediaFrame){.refs = 1, .s = surface_new(16, 8), .w = 16, .h = 8, .release = film_free};
    film->page->film = (PageVideo){.at = {10, 10, 160, 80}, .f = f};
    split_add(w, film, text, EDGE_RIGHT, false);
    for (int i = 0; i < 4; i++) {
        win_select(w, (int)w->tabs.n - 1 - (w->tabs.p[w->tabs.n - 1] == film ? i & 1 : !(i & 1)));
        CHECK(win_tab(w) == (i & 1 ? text : film));
        film_with(w, film);
    }
    win_select(w, (int)w->tabs.n - 1 - (w->tabs.p[w->tabs.n - 1] != film));
    split_end(film);
    film_with(w, film);
    film->page->film.f = NULL;
    w->dirty |= DIRTY_PAGES;
    film_with(w, NULL);
    CHECK(f->refs == 1);
    media_frame_unref(f);
}

/**
 * A page that another device hands over opens like a link; what macOS is told about text fields.
 * @param w (Win*)
 * @return (void)
 */
static void from_phone(Win* w) {
    static const struct {
        const char *kind, *url;
        bool opens;
    } of[] = {{"NSUserActivityTypeBrowsingWeb", "https://phone.test/page", true},
              {"NSUserActivityTypeBrowsingWeb", NULL, false},
              {"com.example.notes", "https://phone.test/other", false}};

    links_start();
    for (size_t i = 0; i < ARRAY_LEN(of); i++) {
        const size_t n = w->tabs.n;
        id a           = MSG(id, MSG(id, CLS("NSUserActivity"), "alloc"),
                             "initWithActivityType:", ns(of[i].kind));
        if (of[i].url)
            MSG(void, a, "setWebpageURL:", MSG(id, CLS("NSURL"), "URLWithString:", ns(of[i].url)));
        CHECK(MSG(BOOL, delegate, "application:continueUserActivity:restorationHandler:", ns_app, a,
                  (id)NULL) == of[i].opens);
        CHECK(w->tabs.n == n + of[i].opens);
        if (of[i].opens)
            CHECK_STR(str_c(win_tab(w)->url), str_c(of[i].url));
        MSG(void, a, "release");
    }
    id view = ((PWin*)w->plat)->view;
    CHECK(MSG(BOOL, view, "conformsToProtocol:", (id)objc_getProtocol("NSTextInputClient")));
    fake.code = false;
    win_focus(w, FOCUS_PAGE);
    CHECK(!MSG(id, view, "contentType"));
    fake.code = true;
    CHECK(MSG(id, view, "contentType") == NSTextContentTypeOneTimeCode);
    look_for_code(w->plat);
    CHECK(((PWin*)w->plat)->wants_code);
    CHECK(MSG_RECT(view, "documentVisibleRect").size.width > 100);
    CHECK(MSG_RECT(view, "unionRectInVisibleSelectedRange").size.height > 0);
    win_focus(w, FOCUS_ADDR);
    CHECK(!MSG(id, view, "contentType"));
    fake.code = false;
    win_focus(w, FOCUS_PAGE);
}

/**
 * Test the AppKit layer with hidden windows and the fake engine.
 * @return (int)
 */
int main(void) {
    bool busy;
    CHECK(app_init(NULL, false, &busy));
    app.prof.set.sidebar = false;
    hid_start();
    app_open_initial(NULL, 0);
    CHECK(app.wins.n == 1);
    Win* w = app.wins.p[0];
    win_set_key(w, true);
    CHECK(w->plat && hid_conforms(w));
    hid_run(300);
    CHECK(w->w > 400 && w->dpr >= 1);
    rendered_layers(w);
    address_keys(w);
    page_keys(w);
    menu_shortcuts(w);
    site_keys(w);
    mouse_and_size(w);
    accessibility(w);
    tab_elements(w);
    focus_keys(w);
    bar_key(w);
    drops(w);
    split_video(w);
    from_phone(w);
    private_windows(w);
    theme_and_windows(w);
    hid_run(50);
    running = false;
    app_free();
    TEST_DONE();
}
