#define plat_menu answer_menu
#include "../../src/shell/window.c"
#undef plat_menu
#define FAKE_ENGINE_NO_MAIN
#include "fake_engine.c"
#include "../../src/shell/access.h"
#include "../test.h"
#include "../scratch.h"
#include <unistd.h>

#define SHOWN(w, k) chrome_rect(w, (HitId){H_PANE, k})

static const char* answer;

/**
 * Stand in for plat_menu: choose the item that is wanted.
 * @param w (Win*)
 * @param x (f32)
 * @param y (f32)
 * @param it (const MenuItem*)
 * @param n (int)
 * @return (int)
 */
int answer_menu(Win* w, f32 x, f32 y, const MenuItem* it, int n) {
    for (int i = 0; answer && i < n; i++)
        if (it[i].title && !it[i].disabled && !strcmp(it[i].title, answer))
            return it[i].id;
    return 0;
}

/**
 * Lay the window out and run its animations to their end.
 * @param w (Win*)
 * @return (void)
 */
static void settle(Win* w) {
    chrome_layout(w);
    chrome_settle(w);
}

/**
 * Press, move or release the left button.
 * @param w (Win*)
 * @param what (char) 'd' down, 'm' move, 'u' up
 * @param p (Point)
 * @return (void)
 */
static void mouse(Win* w, char what, Point p) {
    if (what == 'd')
        win_mouse_down(w, p.x, p.y, 0, 1, (Mods){0}, p.x, p.y);
    else if (what == 'u')
        win_mouse_up(w, p.x, p.y, 0, 1, (Mods){0}, p.x, p.y);
    else
        win_mouse_move(w, p.x, p.y, (Mods){0}, p.x, p.y);
}

/**
 * Return a point of a rectangle.
 * @param r (Rect)
 * @param x (f32) share of the width
 * @param y (f32) share of the height
 * @return (Point)
 */
static Point spot(Rect r, f32 x, f32 y) { return (Point){r.x + r.w * x, r.y + r.h * y}; }

/**
 * Press at a point and move to another one, without letting go.
 * @param w (Win*)
 * @param from (Point)
 * @param to (Point)
 * @return (void)
 */
static void pull(Win* w, Point from, Point to) {
    mouse(w, 'm', from);
    mouse(w, 'd', from);
    for (int i = 1; i <= 4; i++) {
        mouse(
            w, 'm',
            (Point){from.x + (to.x - from.x) * (f32)i / 4, from.y + (to.y - from.y) * (f32)i / 4});
        win_frame(w, now_ms());
    }
}

/**
 * Click the middle of a rectangle.
 * @param w (Win*)
 * @param r (Rect)
 * @return (void)
 */
static void press(Win* w, Rect r) {
    Point p = spot(r, .5f, .5f);
    mouse(w, 'm', p);
    mouse(w, 'd', p);
    mouse(w, 'u', p);
    settle(w);
}

/**
 * Close every tab, and open new ones a.example, b.example and so on; the last one is active.
 * @param w (Win*)
 * @param n (int) up to 8
 * @param t (Tab**) gets them
 * @return (void)
 */
static void open_tabs(Win* w, int n, Tab** t) {
    Tab* keep = win_open(w, S(""), true, -1);
    if (keep->split)
        split_end(keep);
    for (int i = (int)w->tabs.n; i-- > 0;)
        if (w->tabs.p[i] != keep)
            win_close_tab(w, i);
    while (w->folders.list.n)
        folder_remove(w, 0);
    for (int i = 0; i < n; i++) {
        char url[] = "https://a.example/";
        url[8]     = (char)('a' + i);
        t[i]       = win_open(w, str_c(url), true, -1);
    }
    win_close_tab(w, tabs_find(w, keep));
    win_focus(w, FOCUS_PAGE);
    app_pump(1);
    settle(w);
}

/**
 * Have a view of the first tabs, laid out as the user would who names no place.
 * @param w (Win*)
 * @param n (int)
 * @param t (Tab**) gets all tabs
 * @param more (int) how many others to open
 * @return (void)
 */
static void open_view(Win* w, int n, Tab** t, int more) {
    open_tabs(w, n + more, t);
    for (int i = 1; i < n; i++)
        CHECK(split_add(w, t[0], t[i], i == 1 ? EDGE_RIGHT : EDGE_BOTTOM, i == 3));
    settle(w);
}

/**
 * Compare how a view looks: the plan, with the letters of its tabs in the order of the panes.
 * @param t (const Tab*)
 * @param want (const char*) "bca r(...)"
 * @return (bool)
 */
static bool looks(const Tab* t, const char* want) {
    Buf b = {0};
    for (int i = 0; i < split_count(t); i++)
        buf_putc(&b, split_tab(t, i)->url[8]);
    buf_putc(&b, ' ');
    if (t->split)
        split_write(&t->split->plan, &b);
    bool ok = str_eq(buf_str(&b), str_c(want));
    if (!ok)
        fprintf(stderr, "  the view is %.*s\n", (int)b.n, b.p);
    buf_free(&b);
    return ok;
}

/**
 * Tell whether a tab is where it belongs: next to those of its view, one of which leads it.
 * @param w (Win*)
 * @param k (size_t) its index
 * @return (bool)
 */
static bool in_order(Win* w, size_t k) {
    Tab *t = w->tabs.p[k], *lead = split_head(t);
    int i = split_pane(t);
    if (split_tab(t, i) != t || split_tab(t, 0) != w->tabs.p[k - (size_t)i] || t->win != w)
        return false;
    if (t->space != lead->space || t->pinned != lead->pinned || (t != lead && t->folder))
        return false;
    if (t->pinned && (!t->home || (k && !w->tabs.p[k - 1]->pinned)))
        return false;
    if (t->home && !t->pinned && !t->split)
        return false;
    return !t->split || (t->view == t->split->id && split_count(t) > 1);
}

/**
 * Tell whether the tabs of a window are in order, and each page on show has the size of its place.
 * @param w (Win*)
 * @return (bool)
 */
static bool sound(Win* w) {
    chrome_layout(w);
    bool ok = win_base(w)->space == w->space && split_leads(win_base(w));
    for (size_t k = 0; ok && k < w->tabs.n; k++)
        ok = in_order(w, k);
    for (int i = 0; ok && !w->peek && i < split_count(win_base(w)); i++) {
        Tab* t = split_tab(win_base(w), i);
        int pw, ph;
        f32 dpr;
        if (!t->page || w->press.kind == H_SPLIT_BAR)
            continue;
        fake_size(t->page, &pw, &ph, &dpr);
        Rect r = chrome_layer_rect(w, win_layer(t));
        ok     = win_layer(t) != L__N && (r.w < 2 || abs(pw - (int)r.w) < 2) &&
                 (r.h < 2 || abs(ph - (int)r.h) < 2);
    }
    return ok;
}

/**
 * Check that a view takes a fifth page and no sixth.
 * @param w (Win*)
 * @return (void)
 */
static void fifth(Win* w) {
    Tab* t[6];
    open_view(w, 4, t, 2);
    t[4] = w->tabs.p[4];
    t[5] = w->tabs.p[5];
    win_select(w, tabs_find(w, t[0]));
    CHECK(split_add(w, t[0], t[4], EDGE_RIGHT, true));
    settle(w);
    CHECK(split_count(t[0]) == 5 && w->g.panes.npanes == 5 && w->g.panes.nbars == 4 && sound(w));
    for (int i = 0; i < 5; i++)
        CHECK(win_layer(split_tab(t[0], i)) != L__N);
    CHECK(!split_add(w, t[0], t[5], EDGE_LEFT, false) &&
          !win_command_enabled(w, CMD_SPLIT, &(bool){0}));
    CHECK_STR(str_c(w->toast.text), S("Five pages fit in one view"));
}

/**
 * Check that dragging the tab of one view onto a page of another brings all its pages along.
 * @param w (Win*)
 * @return (void)
 */
static void views_joined(Win* w) {
    Tab* t[4];
    open_tabs(w, 4, t);
    CHECK(split_add(w, t[0], t[1], EDGE_RIGHT, false));
    CHECK(split_add(w, t[2], t[3], EDGE_RIGHT, false));
    win_select(w, tabs_find(w, t[0]));
    settle(w);
    Tab* lead = split_head(t[2]);
    Point to  = spot(w->g.panes.pane[1], .5f, .95f);
    pull(w, (Point){lead->tx + 60, lead->ty + 16}, to);
    CHECK(w->panes.at && w->panes.at->split == t[0]->split && !rect_empty(w->g.drop));
    mouse(w, 'u', to);
    settle(w);
    CHECK(split_count(t[0]) == 4 && t[2]->split == t[0]->split && t[3]->split == t[0]->split);
    CHECK(sound(w));
}

/**
 * Check where up to four pages are, that they fill the window without overlap, and that a click
 * gives a page the input without a new picture of any.
 * @param w (Win*)
 * @return (void)
 */
static void places(Win* w) {
    Tab* t[4];
    open_view(w, 4, t, 0);
    const Geom* g = &w->g;
    CHECK(looks(t[0], "acbd c(0.5000r(0.5000c(0.5000 0.5000) 0.5000) 0.5000)"));
    CHECK(g->panes.npanes == 4 && g->panes.nbars == 3 && sound(w));
    for (int i = 0; i < 4; i++) {
        w->dirty = 0;
        win_dirty(w, 0);
        press(w, g->pane_page[i]);
        CHECK(win_tab(w) == split_tab(t[0], i) && split_leads(win_tab(w)));
        CHECK(!(w->dirty & DIRTY_PAGES) && sound(w));
    }
    static const f32 sizes[][2] = {{800, 600}, {420, 300}, {90, 60}, {2400, 500}, {1200, 800}};
    for (size_t i = 0; i < ARRAY_LEN(sizes); i++) {
        win_resize(w, sizes[i][0], sizes[i][1], 2);
        win_frame(w, now_ms());
        CHECK(sound(w));
    }
    win_command(w, CMD_PANE_NEXT);
    CHECK(win_tab(w) == split_tab(t[0], 0));
    win_command(w, CMD_PANES_TURN);
    CHECK(sound(w));
    win_command(w, CMD_PANES_APART);
    CHECK(!t[0]->split && !t[3]->split && w->tabs.n == 4 && !g->panes.npanes);
    app_pump(1);
}

/**
 * Check that the dividers follow the pointer and the keyboard within limits, that a double click
 * makes the panes even, and that only pages whose size changes are laid out.
 * @param w (Win*)
 * @return (void)
 */
static void dividers(Win* w) {
    Tab* t[3];
    open_view(w, 3, t, 0);
    CHECK(looks(t[0], "acb r(0.5000c(0.5000 0.5000) 0.5000)"));
    settle(w);
    const Geom* g = &w->g;
    int down      = g->panes.bar[0].down ? 0 : 1;
    Point p       = spot(g->panes.bar[down].r, .5f, .5f);
    t[1]->fit_at  = 0;
    pull(w, p, (Point){p.x, p.y + 90});
    CHECK(w->hover.kind == H_SPLIT_BAR && w->cursor == CUR_ROW_RESIZE);
    CHECK(g->panes.pane[0].h > g->panes.pane[1].h + 160);
    CHECK(t[1]->fit_at == 0);
    mouse(w, 'm', (Point){p.x, 5000});
    CHECK(g->panes.pane[1].h >= 129);
    mouse(w, 'u', (Point){p.x, 5000});
    win_frame(w, now_ms());
    CHECK(sound(w));
    p = spot(g->panes.bar[down].r, .5f, .5f);
    mouse(w, 'm', p);
    win_mouse_down(w, p.x, p.y, 0, 2, (Mods){0}, p.x, p.y);
    mouse(w, 'u', p);
    settle(w);
    CHECK(fabsf(g->panes.pane[0].h - g->panes.pane[1].h) < 2 && sound(w));
    HitId across = {H_SPLIT_BAR, 1 - down};
    f32 was      = g->panes.pane[0].w;
    access_enter(w, across);
    CHECK(win_edit(w, "moveRight"));
    settle(w);
    CHECK(fabsf(g->panes.pane[0].w - was - 24) < 2 && sound(w));
    Buf b = {0};
    CHECK(ax_text(w, across, &b) && str_find(buf_str(&b), S(" percent")) > 0);
    buf_free(&b);
    win_focus(w, FOCUS_PAGE);
    win_command(w, CMD_PANES_EVEN);
    CHECK(looks(t[0], "acb r(0.5000c(0.5000 0.5000) 0.5000)"));
}

/**
 * Check the bar of a pane: its buttons act on its page, and dragging it moves the page.
 * @param w (Win*)
 * @return (void)
 */
static void bars(Win* w) {
    Tab* t[4];
    open_view(w, 3, t, 1);
    win_navigate(w, S("https://c.example/2"));
    app_pump(1);
    usleep(60000);
    app_pump(1);
    win_select(w, tabs_find(w, t[0]));
    settle(w);
    int c = split_pane(t[2]) * PP__N;
    press(w, SHOWN(w, c + PP_BACK));
    CHECK(win_tab(w) == t[2] && !page_can_go(t[2]->page, -1));
    press(w, SHOWN(w, c + PP_ADDR));
    CHECK(w->focus == FOCUS_ADDR && win_tab(w) == t[2]);
    win_focus(w, FOCUS_PAGE);
    const Geom* g = &w->g;
    pull(w, spot(SHOWN(w, PP_GRIP), .5f, .5f), spot(g->panes.pane[split_pane(t[1])], .5f, .5f));
    CHECK(w->panes.lift == t[0] && w->panes.at == t[1] && w->panes.swap && !rect_empty(g->drop));
    mouse(w, 'u', spot(g->panes.pane[split_pane(t[1])], .5f, .5f));
    CHECK(looks(t[0], "bca r(0.5000c(0.5000 0.5000) 0.5000)") && win_tab(w) == t[0] && sound(w));
    settle(w);
    pull(w, spot(SHOWN(w, 2 * PP__N + PP_ADDR), .5f, .5f), spot(g->area, .5f, .01f));
    CHECK(w->panes.all && w->panes.edge == EDGE_TOP);
    mouse(w, 'u', spot(g->area, .5f, .01f));
    CHECK(looks(t[0], "abc c(0.3333 0.3333 0.3333)"));
    CHECK(split_pane(t[0]) == 0 && g->panes.pane[0].w == g->area.w && sound(w));
    settle(w);
    pull(w, spot(SHOWN(w, PP_GRIP), .5f, .5f), (Point){100, 500});
    CHECK(w->panes.out);
    KeyInfo esc = {.key = S("Escape"), .code = S("Escape")};
    CHECK(win_key(w, &esc, true) && !w->panes.lift && split_count(t[0]) == 3);
    mouse(w, 'u', (Point){100, 500});
    CHECK(split_count(t[0]) == 3 && w->tabs.n == 4);
    pull(w, spot(SHOWN(w, PP_GRIP), .5f, .5f), (Point){100, 500});
    mouse(w, 'u', (Point){100, 500});
    CHECK(!t[0]->split && split_count(t[1]) == 2 && win_tab(w) == t[0] && w->tabs.n == 4);
    CHECK(sound(w));
}

/**
 * Check dragging a tab onto an edge of a page, which shows where it lands, and a link.
 * @param w (Win*)
 * @return (void)
 */
static void landing(Win* w) {
    Tab* t[4];
    open_tabs(w, 4, t);
    const Geom* g = &w->g;
    win_select(w, tabs_find(w, t[0]));
    settle(w);
    Point row = {t[1]->tx + 60, t[1]->ty + 16};
    pull(w, row, spot(g->area, .5f, .95f));
    CHECK(win_tab(w) == t[0] && w->panes.at == t[0] && w->panes.edge == EDGE_BOTTOM);
    CHECK(g->drop.y > g->area.y + g->area.h * .4f && g->drop.w == g->area.w);
    mouse(w, 'm', spot(g->area, .5f, .5f));
    win_frame(w, now_ms());
    CHECK(!w->panes.at && rect_empty(g->drop));
    mouse(w, 'm', spot(g->area, .5f, .95f));
    mouse(w, 'u', spot(g->area, .5f, .95f));
    CHECK(looks(t[0], "ab c(0.5000 0.5000)") && win_tab(w) == t[1] && sound(w));
    settle(w);
    pull(w, (Point){t[2]->tx + 60, t[2]->ty + 16}, spot(g->panes.pane[0], .95f, .5f));
    KeyInfo esc = {.key = S("Escape"), .code = S("Escape")};
    CHECK(w->panes.at == t[0] && win_key(w, &esc, true) && !w->panes.at);
    mouse(w, 'u', spot(g->panes.pane[0], .95f, .5f));
    CHECK(!t[2]->split && w->tabs.n == 4 && win_tab(w) == t[2] && sound(w));
    win_select(w, tabs_find(w, t[0]));
    settle(w);
    Point from = spot(g->page, .5f, .5f), to = spot(g->page, .97f, .5f);
    t[0]->page->dragged = "https://link.example/";
    pull(w, from, to);
    CHECK(w->panes.at == t[0] && !rect_empty(g->drop));
    mouse(w, 'u', to);
    CHECK(w->tabs.n == 5 && split_count(t[0]) == 3 && split_pane(win_tab(w)) == 1 && sound(w));
    CHECK_STR(str_c(win_tab(w)->url), S("https://link.example/"));
    CHECK(!t[0]->page->dragged && !w->panes.at);
}

/**
 * Check closing one page of a view and all of it, and that both can be undone.
 * @param w (Win*)
 * @return (void)
 */
static void closing(Win* w) {
    Tab* t[4];
    open_view(w, 3, t, 1);
    win_select(w, tabs_find(w, t[2]));
    win_command(w, CMD_CLOSE_TAB);
    CHECK(looks(t[0], "ab r(0.5000 0.5000)") && w->tabs.n == 3 && sound(w));
    CHECK(split_pane(win_tab(w)) == 0);
    win_command(w, CMD_REOPEN);
    CHECK(looks(t[0], "acb r(0.5000c(0.5000 0.5000) 0.5000)") && sound(w));
    settle(w);
    press(w, SHOWN(w, PP__N + PP_CLOSE));
    CHECK(looks(t[0], "ab r(0.5000 0.5000)") && w->tabs.n == 3);
    split_turn(&t[0]->split->plan);
    win_command(w, CMD_REOPEN);
    CHECK(split_count(t[0]) == 3 && sound(w));
    settle(w);
    split_even(&t[0]->split->plan, -1);
    win_press(w, (HitId){H_TAB_CLOSE, w->active});
    CHECK(w->tabs.n == 1 && win_tab(w) == t[3]);
    CHECK_STR(str_c(w->toast.text), S("Closed 3 pages"));
    toast_undo(w);
    CHECK(w->tabs.n == 4 && looks(w->tabs.p[0], "acb r(0.5000c(0.5000 0.5000) 0.5000)"));
    win_select(w, 0);
    CHECK(sound(w));
    win_command(w, CMD_PIN);
    win_command(w, CMD_CLOSE_TAB);
    CHECK(w->tabs.n == 4 && win_tab(w) == t[3] && !w->tabs.p[0]->page && !w->tabs.p[2]->page);
    CHECK(w->tabs.p[0]->split && sound(w));
    win_select(w, 1);
    CHECK(w->tabs.p[0]->page && w->tabs.p[2]->page);
    win_command(w, CMD_PANE_CLOSE);
    CHECK(w->tabs.n == 3 && split_count(w->tabs.p[0]) == 2);
    CHECK_STR(str_c(w->toast.text), S("Closed a page of a pinned view"));
    toast_undo(w);
    CHECK(w->tabs.n == 4 && split_count(w->tabs.p[0]) == 3 && sound(w));
}

/**
 * Check that a view in another space sleeps and wakes as one, and moves to a window of its own.
 * @param w (Win*)
 * @param t (Tab**) the three tabs of the view
 * @return (void)
 */
static void sleeps(Win* w, Tab** t) {
    usleep(60000);
    app_pump(1);
    CHECK(tab_may_sleep(t[2]));
    tab_sleep(t[2]);
    CHECK(!t[0]->page && !t[1]->page && !t[2]->page && t[0]->split);
    win_select(w, tabs_find(w, t[0]));
    CHECK(w->space == 1 && t[0]->page && t[1]->page && t[2]->page && sound(w));
    size_t was = app.wins.n;
    win_command(w, CMD_MOVE_TAB_WINDOW);
    CHECK(app.wins.n == was + 1 && t[1]->win != w && w->tabs.n == 3);
    Win* other = t[1]->win;
    win_resize(other, 1000, 700, 2);
    win_frame(other, now_ms());
    CHECK(other->tabs.n == 3 && split_count(t[0]) == 3 && sound(other) && sound(w));
    win_command(other, CMD_CLOSE_WINDOW);
    app_pump(1);
}

/**
 * Check that a view is one row that is pinned, put into a folder, moved and put to sleep as one.
 * @param w (Win*)
 * @return (void)
 */
static void as_one(Win* w) {
    Tab* t[5];
    open_view(w, 3, t, 2);
    int rows = 0;
    for (size_t i = 0; i < w->tabs.n; i++)
        rows += tab_shown(w, w->tabs.p[i]);
    CHECK(rows == 3);
    win_command(w, CMD_PIN);
    CHECK(t[0]->pinned && t[1]->pinned && t[2]->pinned && tabs_count(w, true) == 1 && sound(w));
    folder_new(w, win_tab(w));
    win_focus(w, FOCUS_PAGE);
    CHECK(split_head(t[0])->folder == w->folders.list.p[0] && sound(w));
    win_select(w, tabs_find(w, t[1]));
    CHECK(t[1]->folder == w->folders.list.p[0] && !t[2]->folder && sound(w));
    win_select(w, tabs_find(w, t[3]));
    if (space_count() < 2)
        win_command(w, CMD_SPACE_NEXT);
    space_select(w, 0);
    tab_set_space(t[0], 1);
    CHECK(t[0]->space == 1 && t[1]->space == 1 && t[2]->space == 1 && sound(w));
    CHECK(!tab_shown(w, t[1]) && win_tab(w)->space == 0);
    sleeps(w, t);
}

/**
 * Check a pinned tab that is shown beside one that is not: it is back among the pins afterwards.
 * @param w (Win*)
 * @return (void)
 */
static void borrow(Win* w) {
    Tab* t[3];
    open_tabs(w, 3, t);
    tab_pin(t[0], true);
    CHECK(split_add(w, t[1], t[0], EDGE_LEFT, false) && !t[0]->pinned && sound(w));
    split_end(t[0]);
    CHECK(t[0]->pinned && t[0]->home && !t[1]->pinned && sound(w));
    CHECK(split_add(w, t[1], t[0], EDGE_LEFT, false));
    win_command(w, CMD_CLOSE_TAB);
    CHECK(w->tabs.n == 3 && t[0]->pinned && !t[0]->page && !t[1]->split && sound(w));
    win_select(w, tabs_find(w, t[0]));
    CHECK(split_add(w, t[1], t[0], EDGE_LEFT, false));
    win_close_tab(w, tabs_find(w, t[1]));
    CHECK(w->tabs.n == 2 && t[0]->pinned && sound(w));
}

/**
 * Check that no pin is lost when two borrowed ones are left alone together, when all others are
 * closed, and by a restart while they are in a view that is not pinned.
 * @param w (Win*)
 * @param dir (const char*) the profile, which is open
 * @return (Win*) the window after the restart
 */
static Win* pins_return(Win* w, const char* dir) {
    Tab* t[5];
    open_tabs(w, 5, t);
    tab_pin(t[0], true);
    tab_pin(t[1], true);
    CHECK(split_add(w, t[2], t[0], EDGE_LEFT, false) && split_add(w, t[2], t[1], EDGE_TOP, false));
    split_end(t[2]);
    CHECK(split_count(t[0]) == 2 && !t[0]->pinned && !t[1]->pinned);
    split_apart(t[0]);
    CHECK(t[0]->pinned && t[1]->pinned && !t[2]->pinned && sound(w));
    CHECK(split_add(w, t[2], t[0], EDGE_LEFT, false) && split_add(w, t[2], t[1], EDGE_TOP, false));
    win_select(w, tabs_find(w, t[4]));
    answer = "Close Other Tabs";
    tab_menu(w, w->active, 0, 0);
    answer = NULL;
    CHECK(w->tabs.n == 3 && t[0]->pinned && t[1]->pinned && sound(w));
    CHECK(split_add(w, t[4], t[0], EDGE_LEFT, false));
    app_save_session();
    app_free();
    bool busy;
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    w = app.wins.p[0];
    win_resize(w, 1200, 800, 2);
    CHECK(w->tabs.n == 3 && win_tab(w)->split && !win_tab(w)->pinned && sound(w));
    split_apart(win_tab(w));
    CHECK(tabs_count(w, true) == 2 && tabs_count(w, false) == 1 && sound(w));
    return w;
}

/**
 * Check that closing the tabs after one, or all others, says how many went and that Undo brings
 * them all back to their places; and that the menu offers neither when nothing would go.
 * @param w (Win*)
 * @return (void)
 */
static void others(Win* w) {
    Tab* t[6];
    open_tabs(w, 6, t);
    tab_pin(t[0], true);
    win_open(w, S(""), false, tabs_find(w, t[3]));
    win_select(w, tabs_find(w, t[4]));
    answer = "Close Other Tabs";
    tab_menu(w, tabs_find(w, t[2]), 0, 0);
    CHECK(w->tabs.n == 2 && win_tab(w) == t[2] && !strcmp(w->toast.text, "Closed 5 tabs"));
    CHECK(w->toast.undo == 4);
    toast_undo(w);
    CHECK(w->tabs.n == 6 && sound(w));
    for (int i = 0; i < 6; i++)
        CHECK(w->tabs.p[i]->url[8] == 'a' + i);
    w->toast.undo = 0;
    int last      = tabs_find(w, win_open(w, S("https://g.example/"), false, -1));
    tab_set_space(w->tabs.p[last], 1);
    last   = 5;
    answer = "Close Tabs Below";
    tab_menu(w, last, 0, 0);
    CHECK(w->tabs.n == 7 && !w->toast.undo);
    tab_menu(w, 3, 0, 0);
    CHECK(w->tabs.n == 5 && w->toast.undo == 2);
    win_command(w, CMD_SIDEBAR_MODE);
    answer = "New Tab to the Right";
    tab_menu(w, 1, 0, 0);
    CHECK(w->tabs.n == 6 && w->active == 2);
    settle(w);
    win_command(w, CMD_SIDEBAR_MODE);
    open_tabs(w, 6, t);
    CHECK(split_add(w, t[4], t[5], EDGE_RIGHT, false));
    for (int i = 0; i < 20; i++)
        win_open(w, S("https://many.example/"), false, -1);
    set_z(&t[1]->title, S("B as it was"));
    answer = "Close Other Tabs";
    tab_menu(w, tabs_find(w, t[0]), 0, 0);
    CHECK(w->tabs.n == 1 && w->toast.undo == 25);
    toast_undo(w);
    CHECK(w->tabs.n == 26 && sound(w) && !strcmp(w->tabs.p[1]->title, "B as it was"));
    CHECK(w->tabs.p[4]->split && w->tabs.p[4]->split == w->tabs.p[5]->split);
    for (int i = 1; i < 26; i++)
        CHECK(!w->tabs.p[i]->page);
    win_select(w, 1);
    CHECK(w->tabs.p[1]->page && !w->tabs.p[2]->page);
    settle(w);
    answer = NULL;
}

/**
 * Check that closing the other tabs, or those below, closes none when the page that is to stay
 * closes itself; and that Undo is no longer offered when it would bring back another tab.
 * @param w (Win*)
 * @return (void)
 */
static void stay_gone(Win* w) {
    Tab* t[4];
    for (int all = 0; all < 2; all++) {
        open_tabs(w, 4, t);
        win_select(w, tabs_find(w, t[3]));
        tab_ensure(t[1]);
        answer      = all ? "Close Other Tabs" : "Close Tabs Below";
        fake.closer = t[1]->page;
        tab_menu(w, tabs_find(w, t[1]), 0, 0);
        fake.closer = NULL;
        CHECK(tabs_find(w, t[1]) < 0 && w->tabs.n == 3 && sound(w));
        settle(w);
    }
    for (int back = 0; back < 2; back++) {
        open_tabs(w, 4, t);
        answer = "Close Tabs Below";
        tab_menu(w, 1, 0, 0);
        CHECK(w->tabs.n == 2 && w->toast.undo == 2);
        win_command(w, back ? CMD_REOPEN : CMD_CLOSE_TAB);
        CHECK(w->tabs.n == (back ? 3 : 1) && !w->toast.undo);
    }
    settle(w);
    answer = NULL;
}

/**
 * Check that Undo brings back the pages of a closed view and nothing else, also when the list of
 * closed tabs is full, and one of them was empty.
 * @param w (Win*)
 * @return (void)
 */
static void undo(Win* w) {
    Tab* t[2];
    open_tabs(w, 2, t);
    for (int i = 0; i < CLOSED_MAX + 10; i++)
        win_close_tab(w, tabs_find(w, win_open(w, S("https://old.example/"), false, -1)));
    CHECK(split_add(w, t[0], t[1], EDGE_RIGHT, false));
    win_open(w, S("https://z.example/"), true, -1);
    win_press(w, (HitId){H_TAB_CLOSE, tabs_find(w, split_head(t[0]))});
    CHECK(w->tabs.n == 1 && w->toast.undo == 2);
    toast_undo(w);
    CHECK(w->tabs.n == 3 && split_count(w->tabs.p[0]) == 2 && sound(w));
    win_select(w, 0);
    CHECK(split_add(w, w->tabs.p[0], win_open(w, S(""), false, -1), EDGE_BOTTOM, false));
    win_select(w, tabs_find(w, w->tabs.p[3]));
    w->toast.undo = 0;
    access_close(w, tabs_find(w, split_head(w->tabs.p[0])));
    CHECK(w->tabs.n == 1 && w->toast.undo == 2);
    toast_undo(w);
    CHECK(w->tabs.n == 3 && split_count(w->tabs.p[0]) == 2 && sound(w));
}

/**
 * Check that a pinned tab passes a pinned view in the strip at its middle, and stays there.
 * @param w (Win*)
 * @return (void)
 */
static void strip(Win* w) {
    Tab* t[5];
    open_view(w, 4, t, 1);
    win_command(w, CMD_SIDEBAR_MODE);
    tab_pin(t[0], true);
    tab_pin(t[4], true);
    settle(w);
    CHECK(w->tabs.n == 5 && w->tabs.p[4] == t[4] && t[4]->tx > 90);
    Point p = {t[4]->tx + 19, t[4]->ty + 15};
    f32 mid = split_head(t[0])->tx + split_head(t[0])->tw / 2;
    pull(w, p, (Point){mid + 25, p.y});
    CHECK(w->tabs.p[4] == t[4]);
    for (int i = 0; i < 4; i++) {
        mouse(w, 'm', (Point){mid + 13 - (f32)i, p.y});
        win_frame(w, now_ms());
        CHECK(w->tabs.p[0] == t[4]);
    }
    mouse(w, 'u', (Point){mid + 10, p.y});
    CHECK(sound(w));
    win_command(w, CMD_SIDEBAR_MODE);
}

/**
 * Check that an element in fullscreen has all the room, and a preview its place over one page.
 * @param w (Win*)
 * @return (void)
 */
static void over(Win* w) {
    Tab* t[4];
    open_view(w, 3, t, 0);
    win_select(w, tabs_find(w, t[1]));
    settle(w);
    Rect was               = w->g.page;
    t[1]->page->fullscreen = true;
    win_frame(w, now_ms());
    CHECK(w->g.page.w == w->g.area.w && !w->g.panes.npanes && sound(w));
    t[1]->page->fullscreen = false;
    win_frame(w, now_ms());
    CHECK(w->g.page.w == was.w && w->g.panes.npanes == 3);
    peek_show(w, tab_make(w, S("https://peek.example/"), S("Peek")));
    settle(w);
    CHECK(win_shown(w, L_PAGE) == w->peek && win_shown(w, L_PAGE2) == t[1]);
    CHECK(win_shown(w, L_PAGE3) && win_shown(w, L_PAGE4) && !win_shown(w, L_PAGE5));
    CHECK(!win_command_enabled(w, CMD_PANE_NEXT, &(bool){0}));
    peek_expand(w, true);
    CHECK(split_count(t[1]) == 4 && sound(w));
    CHECK_STR(str_c(win_tab(w)->url), S("https://peek.example/"));
}

/**
 * Write a session file into a profile and open it.
 * @param dir (const char*)
 * @param text (const char*)
 * @return (Win*) the first window
 */
static Win* open_session(const char* dir, const char* text) {
    char path[100];
    bool busy;
    snprintf(path, sizeof path, "%s/session", dir);
    FILE* f = fopen(path, "w");
    if (!f)
        exit(1);
    fputs(text, f);
    fclose(f);
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    CHECK(app.wins.n == 1);
    win_resize(app.wins.p[0], 1200, 800, 2);
    settle(app.wins.p[0]);
    return app.wins.p[0];
}

/**
 * Check that views come back after a restart, those of older browsers too, and that a damaged file
 * loses no page.
 * @param w (Win*)
 * @param dir (const char*) the profile, which is open
 * @return (Win*) a window of the last session
 */
static Win* sessions(Win* w, const char* dir) {
    Tab* t[4];
    open_view(w, 3, t, 1);
    t[0]->split->plan.line[0].share[0] = .3f;
    t[0]->split->plan.line[0].share[1] = .7f;
    win_select(w, tabs_find(w, t[1]));
    app_save_session();
    app_free();
    bool busy;
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    w = app.wins.p[0];
    CHECK(w->tabs.n == 4 && looks(win_tab(w), "acb r(0.3000c(0.5000 0.5000) 0.7000)"));
    CHECK(win_tab(w)->url[8] == 'b' && split_leads(win_tab(w)) && sound(w));
    app_free();
#define T(c, mate) "t\thttps://" c ".example/\t" c "\n+\t0\t0\t" mate "\t0\t\n"
#define HEAD "w\t0\t0\t1200\t800\t0\nspace\t0\n"
    w = open_session(dir, HEAD T("a", "1") T("b", "0") T("c", "-1"));
    CHECK(w->tabs.n == 3 && looks(win_tab(w), "ab r(0.5000 0.5000)") && sound(w));
    app_free();
    w = open_session(dir, HEAD T("a", "2") T("b", "1") T("c", "9")
                              T("d", "-7") "split\t0 1 7\tr(0.5 0.2 0.3)\nsplit\t0 0\tr(0.5 0.5)\n"
                                           "split\t0 1\tr(0.5\nsplit\t\t\nsplit\t1 3\tc(nan 7)\n"
                                           "split\t3 1\tc(0.25 0.75)\nsplit\t1 2\tc(0.25 0.75)\n");
    CHECK(w->tabs.n == 4 && sound(w));
    return w;
#undef T
#undef HEAD
}

/**
 * Do one random thing that a user could do.
 * @param w (Win*)
 * @param r (int) below 12
 * @return (void)
 */
static void step(Win* w, int r) {
    static const int cmds[] = {CMD_PIN,          CMD_SPLIT,       CMD_PANE_NEXT,  CMD_PANE_SWAP,
                               CMD_PANE_OUT,     CMD_PANE_CLOSE,  CMD_PANES_TURN, CMD_PANES_EVEN,
                               CMD_PANES_APART,  CMD_CLOSE_TAB,   CMD_REOPEN,     CMD_NEXT_TAB,
                               CMD_SIDEBAR_MODE, CMD_PEEK_OPEN,   CMD_SPACE_NEXT, CMD_FOLDER_NEW,
                               CMD_REGION_NEXT,  CMD_SLEEP_OTHERS};
    static Point p;
    Tab* t = w->tabs.p[(size_t)rand() % w->tabs.n];
    if (r == 0 && rand() % 3 == 0 && !w->peek && tab_shown(w, t))
        tab_choice(w, tabs_find(w, t), 1 + rand() % 12);
    else if (r == 0)
        win_command(w, cmds[(size_t)rand() % ARRAY_LEN(cmds)]);
    else if (r == 1 && w->tabs.n < 14) {
        static int n;
        char url[40];
        snprintf(url, sizeof url, "https://r.example/%d", n++);
        win_open(w, str_c(url), rand() % 2, -1);
    } else if (r == 2)
        split_add(w, win_base(w), t, (PaneEdge)(rand() % 4), rand() % 2);
    else if (r == 3 && !w->peek)
        peek_show(w, tab_make(w, S("https://peek.example/"), S("Peek")));
    else if (r == 4)
        win_edit(w, rand() % 2 ? "moveRight" : "cancelOperation");
    else if (r == 5 && t->page)
        t->page->dragged = rand() % 2 ? "https://link.example/" : NULL;
    else if (r > 5) {
        int k     = rand() % (int)L__N;
        Rect near = w->g.panes.npanes && k < 8 ? w->g.panes.pane[k % w->g.panes.npanes] : w->g.area;
        bool side = rand() % 5 == 0;
        near      = side ? (Rect){0, 0, 240, 800} : near;
        p         = (Point){near.x + (f32)(rand() % MAX(1, (int)near.w)),
                            near.y + (f32)(rand() % (rand() % 2 ? 28 : MAX(1, (int)near.h)))};
        mouse(w, "mdmmmu"[r - 6], p);
    }
}

typedef VEC(char*) Addresses;

/**
 * List the addresses of all tabs that have one.
 * @param out (Addresses*) emptied first
 * @return (void)
 */
static void addresses(Addresses* out) {
    for (size_t i = 0; i < out->n; i++)
        free(out->p[i]);
    out->n = 0;
    for (size_t i = 0; i < app.wins.n; i++)
        for (size_t k = 0; k < app.wins.p[i]->tabs.n; k++) {
            Str u = str_c(app.wins.p[i]->tabs.p[k]->url);
            if (str_starts(u, S("https://r.")))
                vec_push(out, str_dupz(u));
        }
}

/**
 * Tell whether each address is that of a tab, or can be opened again.
 * @param all (const Addresses*)
 * @return (bool)
 */
static bool all_kept(const Addresses* all) {
    for (size_t i = 0; i < all->n; i++) {
        bool found = false;
        for (size_t w = 0; w < app.wins.n; w++)
            for (size_t k = 0; k < app.wins.p[w]->tabs.n; k++)
                found |= !strcmp(app.wins.p[w]->tabs.p[k]->url, all->p[i]);
        for (size_t k = 0; k < app.closed.n; k++)
            found |= !strcmp(app.closed.p[k].url, all->p[i]);
        if (!found) {
            fprintf(stderr, "  lost %s\n", all->p[i]);
            return false;
        }
    }
    return true;
}

/**
 * Append how every window looks: its tabs, those that are pinned, and its views.
 * @param b (Buf*)
 * @return (void)
 */
static void describe(Buf* b) {
    for (size_t i = 0; i < app.wins.n; i++) {
        const Win* w = app.wins.p[i];
        buf_printf(b, "window %d\n", w->active);
        for (size_t k = 0; k < w->tabs.n; k++) {
            const Tab* t = w->tabs.p[k];
            buf_printf(b, "%s %d %d %d ", *t->url ? t->url : "about:newtab", t->pinned, t->space,
                       split_pane(t));
            if (t->split)
                split_write(&t->split->plan, b);
            buf_putc(b, '\n');
        }
    }
}

/**
 * Start the browser again; every tab, pin and view has to be there as before.
 * @param dir (const char*) the profile, which is open
 * @return (void)
 */
static void again(const char* dir) {
    Buf was = {0}, now = {0};
    for (size_t i = 0; i < app.wins.n; i++)
        peek_close(app.wins.p[i]);
    describe(&was);
    app_save_session();
    app_free();
    bool busy;
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    describe(&now);
    CHECK_STR(buf_str(&now), buf_str(&was));
    buf_free(&was);
    buf_free(&now);
    for (size_t i = 0; i < app.wins.n; i++)
        win_resize(app.wins.p[i], 1200, 800, 2);
}

/**
 * Do random things in one or two windows; nothing may break or be lost, and the views stay in
 * order.
 * @param dir (const char*) the profile, which is open
 * @return (void)
 */
static void anything(const char* dir) {
    char* seed    = getenv("SEED");
    Addresses all = {0};
    srand(seed ? (unsigned)atoi(seed) : 3);
    for (int i = 0; i < 12000; i++) {
        if (i % 1500 == 1499)
            again(dir);
        while (app.wins.n > 2)
            win_command(app.wins.p[2], CMD_CLOSE_WINDOW);
        app_pump(1);
        if (!app.wins.n)
            win_resize(win_new(NULL, true), 1200, 800, 2);
        addresses(&all);
        int r = rand() % 12;
        step(app.wins.p[(size_t)(i / 40) % app.wins.n], r);
        bool ok = all_kept(&all);
        for (size_t k = 0; k < app.wins.n; k++) {
            if (!(app.wins.p[k]->w > 0))
                win_resize(app.wins.p[k], 1200, 800, 2);
            win_frame(app.wins.p[k], now_ms());
            ok = ok && (app.wins.p[k]->closing || sound(app.wins.p[k]));
        }
        if (!ok) {
            fprintf(stderr, "  broken at step %d by %d\n", i, r);
            CHECK(false);
            break;
        }
    }
    addresses(&all);
    for (size_t i = 0; i < all.n; i++)
        free(all.p[i]);
    vec_free(&all);
}

/**
 * Drive a window.
 * @return (int)
 */
int main(void) {
    char dir[] = "/tmp/cbpanesXXXXXX";
    if (!mkdtemp(dir))
        return 1;
    bool busy;
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    CHECK(app.wins.n == 1);
    Win* w = app.wins.p[0];
    win_resize(w, 1200, 800, 2);
    places(w);
    fifth(w);
    views_joined(w);
    dividers(w);
    bars(w);
    landing(w);
    closing(w);
    as_one(w);
    borrow(w);
    w = pins_return(w, dir);
    undo(w);
    others(w);
    stay_gone(w);
    strip(w);
    over(w);
    sessions(w, dir);
    anything(dir);
    app_free();
    CHECK(scratch_free(dir));
    TEST_DONE();
}
