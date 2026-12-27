#define plat_menu answer_menu
#include "../../src/shell/window.c"
#undef plat_menu
#include "../test.h"

static const char* answer;
static Buf offered;

/**
 * Stand in for plat_menu: note the titles and choose the one that is wanted.
 * @param w (Win*)
 * @param x (f32)
 * @param y (f32)
 * @param it (const MenuItem*)
 * @param n (int)
 * @return (int)
 */
int answer_menu(Win* w, f32 x, f32 y, const MenuItem* it, int n) {
    int id    = 0;
    offered.n = 0;
    for (int i = 0; i < n; i++) {
        buf_printf(&offered, "%s|", it[i].title ? it[i].title : "-");
        if (answer && it[i].title && !it[i].disabled && !strcmp(it[i].title, answer))
            id = it[i].id;
    }
    return id;
}

/**
 * Let pages load and the start pages be built again.
 * @return (void)
 */
static void settle(void) {
    f64 end = now_ms() + 5000;
    for (int calm = 0; calm < 3 && now_ms() < end;) {
        app_pump(20);
        const Tab* t = win_tab(app.wins.p[0]);
        calm         = t->loading || t->pending || t->stale ? 0 : calm + 1;
    }
    page_update_rendering(win_tab(app.wins.p[0])->page);
}

/**
 * Tell whether the page shows these tiles, by the first letters of their names; a pinned one has a
 * "*" before it, the one with the focus is in brackets.
 * @param w (Win*)
 * @param want (const char*)
 * @return (bool)
 */
static bool shows(Win* w, const char* want) {
    Page* p     = win_tab(w)->page;
    Document* d = page_document(p);
    Element* f  = page_focused(p);
    Buf b       = {0};
    for (int i = 0; i < START_MAX; i++) {
        char id[16];
        snprintf(id, sizeof id, "tile%d", i);
        Element* e = doc_by_id(d, atom(str_c(id)));
        if (!e)
            break;
        Element* a = el_first_child(&e->n);
        char c     = url_host_of(el_get(a, A_href)).p[0];
        bool held  = str_find(el_get(el_next_sibling(a), A_class), S("held")) >= 0;
        buf_printf(&b, a == f ? "[%s%c]" : "%s%c", held ? "*" : "", c);
    }
    bool ok = str_eq(buf_str(&b), str_c(want));
    if (!ok)
        printf("tiles: %.*s, not %s\n", (int)b.n, b.p, want);
    buf_free(&b);
    return ok;
}

/**
 * Callback of node_client_rects: keep the last one.
 * @param ud (void*) Rect
 * @param r (Rect)
 * @return (void)
 */
static void keep_rect(void* ud, Rect r) { *(Rect*)ud = r; }

/**
 * Return the middle of a tile, or of a part of it, in the window.
 * @param w (Win*)
 * @param i (int)
 * @param part (int) 0 its link, 1 its pin, 2 its remove button
 * @return (Point)
 */
static Point middle(Win* w, int i, int part) {
    char id[16];
    snprintf(id, sizeof id, "tile%d", i);
    Page* p    = win_tab(w)->page;
    Element* e = el_first_child(&doc_by_id(page_document(p), atom(str_c(id)))->n);
    while (part--)
        e = el_next_sibling(e);
    Rect r = {0};
    node_client_rects(page_layout(p), &e->n, keep_rect, &r);
    CHECK(r.w > 0);
    return (Point){w->g.page.x + r.x + r.w / 2, w->g.page.y + r.y + r.h / 2};
}

/**
 * Press, move or release a button of the mouse.
 * @param w (Win*)
 * @param what (char) 'd' down, 'm' move, 'u' up
 * @param at (Point)
 * @param button (int)
 * @return (void)
 */
static void mouse(Win* w, char what, Point at, int button) {
    Mods m = {0};
    if (what == 'd')
        win_mouse_down(w, at.x, at.y, button, 1, m, at.x, at.y);
    else if (what == 'u')
        win_mouse_up(w, at.x, at.y, button, 1, m, at.x, at.y);
    else
        win_mouse_move(w, at.x, at.y, m, at.x, at.y);
}

/**
 * Click a point.
 * @param w (Win*)
 * @param at (Point)
 * @param button (int)
 * @return (void)
 */
static void press(Win* w, Point at, int button) {
    mouse(w, 'm', at, button);
    mouse(w, 'd', at, button);
    mouse(w, 'u', at, button);
    settle();
}

/**
 * Take a tile to the place of another without letting go of it.
 * @param w (Win*)
 * @param from (int)
 * @param to (int)
 * @return (Point) where the pointer is
 */
static Point carry(Win* w, int from, int to) {
    Point a = middle(w, from, 0), b = middle(w, to, 0);
    mouse(w, 'm', a, 0);
    mouse(w, 'd', a, 0);
    mouse(w, 'm', (Point){a.x + 10, a.y + 5}, 0);
    mouse(w, 'm', b, 0);
    return b;
}

/**
 * Check dragging: it moves and pins, Escape takes it back, and nothing is opened by it.
 * @param w (Win*)
 * @return (void)
 */
static void dragging(Win* w) {
    CHECK(shows(w, "abcdef"));
    mouse(w, 'u', carry(w, 0, 2), 0);
    settle();
    CHECK(shows(w, "bc[*a]def"));
    Point at = carry(w, 5, 0);
    CHECK(win_edit(w, "cancelOperation"));
    mouse(w, 'm', (Point){at.x + 3, at.y}, 0);
    mouse(w, 'u', at, 0);
    settle();
    CHECK(shows(w, "bc*ade[f]") && app.prof.set.pins.n == 1);
    at = carry(w, 3, 0);
    start_changed(NULL);
    app_pump(20);
    CHECK(win_tab(w)->stale);
    mouse(w, 'u', at, 0);
    settle();
    CHECK(shows(w, "[*d]bc*aef"));
    at = carry(w, 3, 0);
    press(w, at, 0);
    CHECK(shows(w, "[*a]*dbcef") && !w->page_down);
    mouse(w, 'u', carry(w, 0, 3), 0);
    settle();
    CHECK(shows(w, "*dbc[*a]ef"));
    int n = (int)w->tabs.n;
    win_open(w, S("about:newtab"), true, -1);
    settle();
    at = carry(w, 0, 3);
    win_close_tab(w, w->active);
    settle();
    mouse(w, 'm', (Point){at.x + 9, at.y}, 0);
    mouse(w, 'u', at, 0);
    settle();
    CHECK((int)w->tabs.n == n && shows(w, "*dbc[*a]ef"));
    CHECK(str_eq(tab_url(win_tab(w)), S("about:newtab")));
}

/**
 * Check the arrow keys, also when they come faster than the page is built.
 * @param w (Win*)
 * @return (void)
 */
static void keys(Win* w) {
    win_focus(w, FOCUS_PAGE);
    for (int i = 0; i < 4; i++)
        win_edit(w, "moveLeft");
    win_command(w, CMD_LOCATION);
    CHECK(win_edit(w, "moveDown") && w->focus == FOCUS_PAGE);
    CHECK(shows(w, "[*d]bc*aef"));
    win_edit(w, "moveLeft");
    win_edit(w, "moveRight");
    CHECK(shows(w, "*d[b]c*aef"));
    for (int i = 0; i < 3; i++)
        win_edit(w, "moveWordRight");
    settle();
    CHECK(shows(w, "*dc*ae[*b]f"));
    win_edit(w, "moveWordLeft");
    app_pump(1);
    win_edit(w, "moveWordLeft");
    settle();
    CHECK(shows(w, "*dc[*b]*aef"));
    win_edit(w, "moveUp");
    CHECK(w->focus == FOCUS_ADDR);
    win_focus(w, FOCUS_PAGE);
    win_open(w, S("about:newtab"), true, -1);
    settle();
    win_focus(w, FOCUS_PAGE);
    win_edit(w, "moveDown");
    win_edit(w, "moveWordRight");
    settle();
    CHECK(shows(w, "c[*d]*b*aef"));
    win_close_tab(w, w->active);
    settle();
    CHECK(shows(w, "c*d[*b]*aef"));
}

/**
 * Check the buttons and the menu of tiles: they mean the site that is seen, whatever was visited
 * since the page was built.
 * @param w (Win*)
 * @return (void)
 */
static void buttons(Win* w) {
    Profile* p = &app.prof;
    for (int i = 0; i < 90; i++)
        profile_visit(p, S("https://f.example/"), S("F"), false);
    CHECK(shows(w, "c*d[*b]*aef"));
    press(w, middle(w, 4, 2), 0);
    CHECK(map_has(&p->set.unlisted, S("e.example")) && p->set.unlisted.n == 1);
    CHECK(shows(w, "f*d*b*a[c]"));
    toast_undo(w);
    settle();
    CHECK(!p->set.unlisted.n && shows(w, "f*d*b*a[c]e"));
    press(w, middle(w, 1, 1), 0);
    CHECK(shows(w, "fc*b*a[d]e"));
    answer = "Remove from This Page";
    press(w, middle(w, 0, 0), 2);
    CHECK(str_starts(buf_str(&offered), S("Pin|Move Left|Move Right|Remove from This Page|-|")));
    CHECK(map_has(&p->set.unlisted, S("f.example")));
    toast_undo(w);
    settle();
    answer = "Move Right";
    press(w, middle(w, 0, 0), 2);
    CHECK(p->set.pins.n == 3 && start_place(p, S("https://f.example/")) == 1);
    answer = "Unpin";
    press(w, middle(w, 1, 0), 2);
    CHECK(p->set.pins.n == 2 && !w->buttons && !w->page_down);
    answer = NULL;
}

/**
 * Check that a page that is about to be left is not built again under the user.
 * @param w (Win*)
 * @return (void)
 */
static void leaving(Win* w) {
    Tab* t = win_tab(w);
    win_navigate(w, S("http://127.0.0.1:9/"));
    CHECK(t->pending != NULL);
    start_changed(NULL);
    app_pump(1);
    settle();
    CHECK(str_eq(str_c(t->url), S("http://127.0.0.1:9/")) && t->failed);
    win_navigate(w, S("about:welcome?step=3"));
    settle();
    CHECK(str_eq(str_c(t->url), S("about:welcome")));
}

/**
 * Test the tiles.
 * @return (int)
 */
int main(void) {
    bool busy;
    CHECK(app_init(NULL, false, &busy));
    for (int i = 0; i < 6; i++) {
        char url[40];
        snprintf(url, sizeof url, "https://%c.example/", 'a' + i);
        for (int k = 0; k < 14 - 2 * i; k++)
            profile_visit(&app.prof, str_c(url), S("T"), false);
    }
    app_open_initial(NULL, 0);
    Win* w = app.wins.p[0];
    win_resize(w, 1200, 800, 1);
    settle();
    dragging(w);
    keys(w);
    buttons(w);
    leaving(w);
    app_free();
    buf_free(&offered);
    TEST_DONE();
}
