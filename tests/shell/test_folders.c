#define FAKE_ENGINE_NO_MAIN
#include "rows.h"

/**
 * Check making a folder around tabs, naming it in its row, and what the menu of a tab offers.
 * @param w (Win*)
 * @return (void)
 */
static void making(Win* w) {
    Tab* t[4];
    start_over(w);
    open_pins(w, 4, t);
    CHECK(pins_are(w, "abcd"));
    CHECK(choose(w, t[1], "New Folder with This Tab"));
    CHECK(pins_are(w, "a(b)cd"));
    Folder* f = folder(w, 0);
    CHECK(folder_renaming(w) == f && win_field(w) == &w->folders.name);
    win_insert_text(w, S("  Recipes "));
    CHECK_STR(str_c(f->name), S("Recipes"));
    Rect caret = win_caret_rect(w);
    CHECK(caret.y > f->y && caret.y + caret.h < f->y + 32 && caret.x > 60);
    win_edit(w, "insertNewline");
    CHECK(w->focus == FOCUS_PAGE && !folder_renaming(w));
    folder_rename(w, f);
    win_insert_text(w, S("Other"));
    win_edit(w, "cancelOperation");
    CHECK_STR(str_c(f->name), S("Recipes"));
    folder_rename(w, f);
    win_edit(w, "deleteBackward");
    CHECK_STR(str_c(f->name), S("Recipes"));
    settle(w);
    click_at(w, 100, mid(t[3]), 1);
    CHECK(!folder_renaming(w) && win_tab(w) == t[3]);
    CHECK(choose(w, t[3], "Move to \xE2\x80\x9CRecipes\xE2\x80\x9D"));
    CHECK(pins_are(w, "a(bd)c"));
    CHECK(!choose(w, t[3], "Move to \xE2\x80\x9CRecipes\xE2\x80\x9D"));
    CHECK(choose(w, t[1], "Take Out of Folder"));
    CHECK(pins_are(w, "a(d)bc"));
    CHECK(choose(w, t[3], "New Folder with This Tab"));
    CHECK(w->folders.list.n == 2 && f->n == 1 && folder(w, 1)->up == f);
    CHECK(pins_are(w, "a((d))bc"));
    Tab* loose = win_open(w, S("https://z.example/"), true, -1);
    win_command(w, CMD_FOLDER_TAB);
    CHECK(loose->pinned && loose->folder && loose->home);
    win_command(w, CMD_FOLDER_TAB);
    CHECK(pins_are(w, "a((d))bc(z)") && folder_renaming(w) == loose->folder);
    win_command(w, CMD_FOLDER_NEW);
    CHECK(pins_are(w, "a((d))bc(z)()"));
    win_command(w, CMD_PIN);
    CHECK(!loose->pinned && !loose->folder && pins_are(w, "a((d))bc()()"));
}

/**
 * Check closing and opening a folder: only the active tab still shows, and the keys skip the rest.
 * @param w (Win*)
 * @return (void)
 */
static void closing(Win* w) {
    Tab* t[4];
    start_over(w);
    open_pins(w, 4, t);
    folder_new(w, t[1]);
    folder_put(w, folder(w, 0), t[2]);
    win_focus(w, FOCUS_PAGE);
    win_select(w, tabs_find(w, t[1]));
    settle(w);
    Folder* f = folder(w, 0);
    CHECK(pins_are(w, "a(bc)d"));
    f32 below = t[3]->ty;
    mouse(w, 'm', 100, head(f), 0);
    CHECK(w->hover.kind == H_FOLDER && w->hover.i == 0);
    mouse(w, 'd', 100, head(f), 1);
    mouse(w, 'u', 100, head(f), 1);
    CHECK(f->shut);
    win_frame(w, now_ms());
    chrome_layout(w);
    CHECK(t[2]->ty > f->y && t[3]->ty > below - 34 && t[3]->ty < below);
    settle(w);
    CHECK(pins_are(w, "a(b)d") && t[2]->tw == 0);
    CHECK(fabsf(t[3]->ty - (below - 34)) < .01f);
    CHECK(rect_empty(chrome_rect(w, (HitId){H_TAB, tabs_find(w, t[2])})));
    win_command(w, CMD_NEXT_TAB);
    CHECK(win_tab(w) == t[3]);
    CHECK(pins_are(w, "a()d") && f->n == 2);
    win_command(w, CMD_PREV_TAB);
    CHECK(win_tab(w) == t[0]);
    win_command(w, CMD_TAB_1 + 1);
    CHECK(win_tab(w) == t[3]);
    win_command(w, CMD_TAB_9);
    CHECK(win_tab(w) != t[2] && !win_tab(w)->pinned);
    win_select(w, tabs_find(w, t[2]));
    CHECK(pins_are(w, "a(c)d"));
    win_command(w, CMD_CLOSE_TAB);
    CHECK(!t[2]->page && t[2]->folder == f && pins_are(w, "a()d"));
    click_at(w, 100, head(f), 1);
    CHECK(!f->shut && pins_are(w, "a(bc)d"));
    click_at(w, 100, head(f), 1);
    click_at(w, 100, head(f), 2);
    CHECK(!f->shut && folder_renaming(w) == f);
    click_at(w, 80, head(f), 1);
    CHECK(folder_renaming(w) == f && !f->shut);
    click_at(w, 25, head(f), 1);
    CHECK(!folder_renaming(w) && !f->shut);
    folder_new(w, t[0]);
    CHECK(win_tab(w)->tw > 0 && sound(w));
}

/**
 * Check dragging tabs into, within, out of and past folders, open and closed ones.
 * @param w (Win*)
 * @return (void)
 */
static void dragging_tabs(Win* w) {
    Tab* t[5];
    start_over(w);
    open_pins(w, 5, t);
    folder_new(w, t[1]);
    folder_put(w, folder(w, 0), t[2]);
    win_focus(w, FOCUS_PAGE);
    settle(w);
    Folder* f = folder(w, 0);
    CHECK(pins_are(w, "a(bc)de"));
    drag(w, mid(t[4]), mid(t[2]));
    CHECK(pins_are(w, "a(bec)d"));
    drag(w, mid(t[4]), mid(t[1]));
    CHECK(pins_are(w, "a(ebc)d"));
    drag(w, mid(t[4]), mid(t[0]));
    CHECK(pins_are(w, "ea(bc)d"));
    drag(w, mid(t[4]), mid(t[2]) + 8);
    CHECK(pins_are(w, "a(bc)ed"));
    drag(w, mid(t[4]), mid(t[4]) - 10);
    CHECK(pins_are(w, "a(bce)d"));
    Tab* r = win_open(w, S("https://r.example/"), true, -1);
    settle(w);
    drag(w, mid(r), mid(t[1]));
    CHECK(r->pinned && r->home && r->folder == f && pins_are(w, "a(rbce)d"));
    drag(w, mid(r), w->g.rest_y + 40);
    CHECK(!r->pinned && !r->folder && pins_are(w, "a(bce)d"));
    folder_toggle(w, 0);
    win_select(w, tabs_find(w, t[3]));
    settle(w);
    CHECK(pins_are(w, "a()d"));
    f32 x0 = mid(t[3]), into = head(f);
    mouse(w, 'm', 100, x0, 0);
    mouse(w, 'd', 100, x0, 1);
    mouse(w, 'm', 100, into + 4, 0);
    CHECK(w->folders.into == f && !t[3]->folder);
    mouse(w, 'm', 100, x0, 0);
    CHECK(!w->folders.into);
    mouse(w, 'm', 100, into, 0);
    mouse(w, 'u', 100, into, 1);
    settle(w);
    CHECK(t[3]->folder == f && !w->folders.into && f->n == 4 && pins_are(w, "a(d)"));
    drag(w, mid(t[3]), mid(t[3]) + 6);
    CHECK(t[3]->folder == f);
    drag(w, mid(t[3]), mid(t[0]));
    CHECK(pins_are(w, "da()") && !t[3]->folder);
    drag(w, mid(t[3]), head(f) + 14);
    CHECK(pins_are(w, "a()d") && !t[3]->folder);
    folder_toggle(w, 0);
    settle(w);
    CHECK(pins_are(w, "a(bce)d") && sound(w));
}

/**
 * Check dragging folders with their tabs past tabs and other folders.
 * @param w (Win*)
 * @return (void)
 */
static void dragging_folders(Win* w) {
    Tab* t[6];
    start_over(w);
    open_pins(w, 6, t);
    folder_new(w, t[1]);
    folder_put(w, folder(w, 0), t[2]);
    folder_new(w, t[4]);
    win_focus(w, FOCUS_PAGE);
    win_select(w, tabs_find(w, t[5]));
    settle(w);
    Folder *f = folder(w, 0), *g = folder(w, 1);
    CHECK(pins_are(w, "a(bc)d(e)f"));
    win_mouse_down(w, 100, head(f), 2, 1, (Mods){0}, 0, 0);
    win_mouse_down(w, 100, mid(t[1]), 2, 1, (Mods){0}, 0, 0);
    drag(w, head(f), w->g.pins_y + 4);
    CHECK(pins_are(w, "(bc)ad(e)f") && !f->shut);
    drag(w, head(f), w->g.pins_y + 2.5f * 34);
    CHECK(pins_are(w, "ad(bc)(e)f"));
    CHECK(w->hover.kind == H_FOLDER && folder(w, (size_t)w->hover.i) == f);
    drag(w, head(g), head(f) - 4);
    CHECK(pins_are(w, "ad((e)bc)f") && g->up == f);
    drag(w, head(g), head(f) - 14);
    CHECK(pins_are(w, "ad(e)(bc)f") && folder(w, 0) == g);
    drag(w, head(g), 780);
    CHECK(pins_are(w, "ad(bc)f(e)"));
    folder_toggle(w, 0);
    settle(w);
    drag(w, head(f), mid(t[0]));
    CHECK(pins_are(w, "()adf(e)") && f->shut && f->n == 2);
    folder_new(w, NULL);
    win_focus(w, FOCUS_PAGE);
    settle(w);
    drag(w, head(folder(w, 2)), mid(t[3]));
    CHECK(pins_are(w, "()a()df(e)") && sound(w));
    folder_toggle(w, 0);
    settle(w);
    CHECK(pins_are(w, "(bc)a()df(e)"));
    folder_remove(w, 0);
    CHECK(pins_are(w, "bca()df(e)") && !t[1]->folder && w->tabs.n == 7);
    win_close_tab(w, tabs_find(w, t[0]));
    CHECK(pins_are(w, "bc()df(e)"));
}

/**
 * Check that split views, tidying, spaces, windows and tabs along the top get on with folders.
 * @param w (Win*)
 * @return (void)
 */
static void together(Win* w) {
    Tab* t[4];
    start_over(w);
    open_pins(w, 4, t);
    folder_new(w, t[1]);
    folder_put(w, folder(w, 0), t[2]);
    win_focus(w, FOCUS_PAGE);
    Folder* f = folder(w, 0);
    split_add(w, t[0], t[2], EDGE_RIGHT, false);
    folder_toggle(w, 0);
    settle(w);
    CHECK(pins_are(w, "c()d"));
    win_select(w, tabs_find(w, t[0]));
    CHECK(pins_are(w, "a()d"));
    split_end(t[2]);
    folder_put(w, f, t[2]);
    settle(w);
    CHECK(pins_are(w, "a()d"));
    t[1]->seen = t[2]->seen = 0;
    win_tidy(w);
    CHECK(tabs_find(w, t[1]) >= 0 && t[1]->folder == f);
    win_command(w, CMD_SIDEBAR_MODE);
    settle(w);
    CHECK(t[1]->tw > 0 && t[2]->tw > 0 && rect_empty(chrome_rect(w, (HitId){H_FOLDER, 0})));
    bool ck;
    CHECK(!win_command_enabled(w, CMD_FOLDER_NEW, &ck) &&
          !choose(w, t[0], "New Folder with This Tab"));
    tabs_place(w, t[0], true, 1);
    CHECK(t[0]->folder == f);
    tabs_place(w, t[0], true, 0);
    win_command(w, CMD_SIDEBAR_MODE);
    settle(w);
    CHECK(sound(w));
    while (space_count() < 3)
        vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Space")), .color = 1});
    folder_toggle(w, 0);
    tab_set_space(t[2], 1);
    CHECK(!t[2]->folder && t[1]->folder == f && t[2]->pinned && sound(w));
    win_select(w, tabs_find(w, t[2]));
    win_command(w, CMD_FOLDER_TAB);
    win_command(w, CMD_FOLDER_NEW);
    CHECK(pins_are(w, "(c)()"));
    folders_merge(w, 0);
    w->space = 0;
    CHECK(w->folders.list.n == 3 && t[2]->folder && sound(w));
    size_t n = w->folders.list.n;
    win_select(w, tabs_find(w, t[2]));
    win_command(w, CMD_MOVE_TAB_WINDOW);
    CHECK(app.wins.n == 2 && t[2]->win != w && !t[2]->folder && w->folders.list.n == n && sound(w));
    win_command(t[2]->win, CMD_CLOSE_WINDOW);
    if (app.wins.n == 2)
        win_free(app.wins.p[app.wins.p[0] == w]);
    app_pump(1);
    win_command(w, CMD_SIDEBAR);
    folder_rename(w, folder(w, 0));
    CHECK(w->side_open);
    win_mouse_leave(w);
    w->side_close = 1;
    app_pump(1);
    CHECK(w->side_open);
    win_command(w, CMD_SIDEBAR);
    CHECK(!folder_renaming(w));
}

/**
 * Open pinned tabs with a folder that holds the second and the third, and end its naming.
 * @param w (Win*)
 * @param n (int) at least 3
 * @param t (Tab**) n of them
 * @return (Folder*)
 */
static Folder* one_folder(Win* w, int n, Tab** t) {
    start_over(w);
    open_pins(w, n, t);
    folder_new(w, t[1]);
    folder_put(w, folder(w, 0), t[2]);
    win_focus(w, FOCUS_PAGE);
    settle(w);
    return folder(w, 0);
}

/**
 * Check dropping tabs on folders: empty, open and closed ones, which open when the tab waits there.
 * @param w (Win*)
 * @return (void)
 */
static void dropping(Win* w) {
    Tab* t[4];
    start_over(w);
    open_pins(w, 4, t);
    folder_new(w, t[1]);
    win_focus(w, FOCUS_PAGE);
    folder_choice(w, t[1], 101);
    settle(w);
    Folder* f = folder(w, 0);
    CHECK(pins_are(w, "a()bcd"));
    drag(w, mid(t[0]), head(f));
    CHECK(pins_are(w, "(a)bcd"));
    drag(w, mid(t[0]), head(f));
    CHECK(pins_are(w, "(a)bcd"));
    drag(w, mid(t[0]), w->g.pins_y - 10);
    CHECK(pins_are(w, "a()bcd"));
    drag(w, mid(t[3]), head(f));
    CHECK(pins_are(w, "a(d)bc"));
    drag(w, mid(t[2]), head(f));
    CHECK(pins_are(w, "a(cd)b"));
    folder_toggle(w, 0);
    win_select(w, tabs_find(w, t[0]));
    settle(w);
    CHECK(pins_are(w, "a()b"));
    f32 y0 = mid(t[1]), y = head(f);
    mouse(w, 'm', 100, y0, 0);
    mouse(w, 'd', 100, y0, 1);
    mouse(w, 'm', 100, y + 2, 0);
    CHECK(w->folders.into == f && f->shut);
    CHECK(app_pump(1) <= w->folders.open_at && f->shut);
    w->folders.open_at = 1;
    app_pump(1);
    settle(w);
    CHECK(!f->shut && w->folders.into == f);
    mouse(w, 'm', 100, y + 3, 0);
    CHECK(w->folders.into == f && !t[1]->folder);
    mouse(w, 'm', 100, y + 34, 0);
    CHECK(!w->folders.into && w->folders.onto == t[2]->id);
    mouse(w, 'u', 100, y + 34, 1);
    CHECK(pins_are(w, "a(bcd)") && sound(w));
}

/**
 * Check that a tab dropped on another one makes a folder of the two, inside the one that this is
 * in, but only after a while: until then it goes past.
 * @param w (Win*)
 * @return (void)
 */
static void pairing(Win* w) {
    Tab* t[4];
    start_over(w);
    open_pins(w, 4, t);
    f32 y0 = mid(t[3]), y = mid(t[1]);
    mouse(w, 'm', 100, y0, 0);
    mouse(w, 'd', 100, y0, 1);
    mouse(w, 'm', 100, y + 2, 0);
    CHECK(w->folders.onto == t[1]->id && !w->folders.armed && pins_are(w, "abcd"));
    CHECK(app_pump(1) <= w->folders.onto_at);
    w->folders.onto_at = 1;
    app_pump(1);
    CHECK(w->folders.armed && folder_pairs(w, t[1]) && !folder_pairs(w, t[0]));
    mouse(w, 'u', 100, y + 2, 1);
    CHECK(pins_are(w, "a(bd)c") && sound(w) && !w->folders.armed);
    CHECK(folder_renaming(w) == folder(w, 0));
    win_focus(w, FOCUS_PAGE);
    settle(w);
    y0 = mid(t[2]);
    y  = mid(t[3]);
    mouse(w, 'm', 100, y0, 0);
    mouse(w, 'd', 100, y0, 1);
    mouse(w, 'm', 100, y - 2, 0);
    w->folders.onto_at = 1;
    app_pump(1);
    mouse(w, 'm', 100, y + 90, 0);
    CHECK(!w->folders.armed && !w->folders.onto);
    mouse(w, 'm', 100, y - 2, 0);
    w->folders.onto_at = 1;
    app_pump(1);
    mouse(w, 'u', 100, y - 2, 1);
    CHECK(pins_are(w, "a(b(dc))") && sound(w) && folder(w, 1)->up == folder(w, 0));
    win_focus(w, FOCUS_PAGE);
    settle(w);
    Rect add = folder_add_rect(w, 0);
    CHECK(chrome_hit(w, add.x + 4, add.y + 4).kind == H_FOLDER_ADD);
    CHECK(chrome_hit(w, add.x - 4, add.y + 4).kind == H_FOLDER);
    win_press(w, (HitId){H_FOLDER_ADD, 0});
    CHECK(pins_are(w, "a(b(dc)())") && folder(w, 2)->up == folder(w, 0));
    win_focus(w, FOCUS_PAGE);
}

/**
 * Check that pressing a tab moves no row away from under the pointer, that a closed folder keeps
 * what it holds when a tab is closed, and that dragging near the end of the list scrolls it.
 * @param w (Win*)
 * @return (void)
 */
static void steady(Win* w) {
    Tab* t[26];
    Folder* f = one_folder(w, 5, t);
    win_select(w, tabs_find(w, t[2]));
    folder_toggle(w, 0);
    settle(w);
    CHECK(pins_are(w, "a(c)de"));
    f32 y = mid(t[3]);
    mouse(w, 'm', 100, y, 0);
    mouse(w, 'd', 100, y, 1);
    chrome_layout(w);
    CHECK(win_tab(w) == t[3] && mid(t[3]) == y);
    mouse(w, 'm', 106, y, 0);
    mouse(w, 'u', 106, y, 1);
    CHECK(pins_are(w, "a()de"));
    Tab* loose = win_open(w, S("https://z.example/"), true, -1);
    for (int i = (int)w->tabs.n; i-- > 0;)
        if (!w->tabs.p[i]->pinned && w->tabs.p[i] != loose)
            win_close_tab(w, i);
    tab_unload(t[3]);
    tab_unload(t[4]);
    win_command(w, CMD_CLOSE_TAB);
    CHECK(win_tab(w) == t[0] && pins_are(w, "a()de"));
    CHECK(t[1]->page && t[1]->folder == f);
    start_over(w);
    open_pins(w, 26, t);
    win_resize(w, 800, 400, 2);
    win_select(w, tabs_find(w, t[0]));
    settle(w);
    CHECK(w->tab_scroll == 0);
    y = w->g.list.y + w->g.list.h - 4;
    mouse(w, 'm', 100, mid(t[0]), 0);
    mouse(w, 'd', 100, mid(t[0]), 1);
    mouse(w, 'm', 100, y, 0);
    for (int i = 0; i < 400; i++) {
        w->drag.scroll_t = now_ms() - 16;
        win_frame(w, now_ms());
    }
    CHECK(w->tab_scroll > 600 && !t[0]->pinned);
    mouse(w, 'm', 100, 0, 0);
    for (int i = 0; i < 400; i++) {
        w->drag.scroll_t = now_ms() - 16;
        win_frame(w, now_ms());
    }
    CHECK(w->tab_scroll == 0);
    mouse(w, 'u', 100, 0, 1);
    CHECK(t[0]->pinned && w->tabs.p[0] == t[0]);
    win_resize(w, 1200, 800, 2);
    settle(w);
}

/**
 * Check moving a folder to another space, with the active tab in it and without.
 * @param w (Win*)
 * @return (void)
 */
static void moving(Win* w) {
    Tab* t[5];
    while (space_count() < 3)
        vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Space")), .color = 1});
    Folder* f = one_folder(w, 5, t);
    tab_set_space(t[4], 1);
    folder_new(w, NULL);
    win_focus(w, FOCUS_PAGE);
    win_select(w, tabs_find(w, t[0]));
    CHECK(pins_are(w, "a(bc)d()"));
    split_add(w, t[2], t[0], EDGE_RIGHT, false);
    CHECK(pins_are(w, "(ba)d()"));
    folder_to_space(w, f, 1);
    CHECK(w->space == 1 && win_tab(w) == t[0] && t[2]->split && pins_are(w, "e(ba)") && sound(w));
    split_end(t[0]);
    CHECK(t[0]->folder == f && t[2]->folder == f && sound(w));
    tabs_place(w, t[0], true, 0);
    tab_set_space(t[0], 0);
    win_select(w, tabs_find(w, t[2]));
    CHECK(w->space == 1 && pins_are(w, "e(bc)") && sound(w));
    folder_to_space(w, f, 2);
    CHECK(w->space == 2 && win_tab(w) == t[2] && pins_are(w, "(bc)") && sound(w));
    folder_to_space(w, f, 7);
    folder_to_space(w, f, 0);
    CHECK(w->space == 0 && pins_are(w, "d()a(bc)") && sound(w));
}

/**
 * Check naming with an input method, in a hidden sidebar, and with a page that closes its tab when
 * it gets the focus back.
 * @param w (Win*)
 * @return (void)
 */
static void naming(Win* w) {
    Tab* t[4];
    Folder* f = one_folder(w, 4, t);
    folder_rename(w, f);
    win_mark_text(w, S("\xE3\x81\x8B"), 3, 3);
    settle(w);
    click_at(w, 100, mid(t[0]), 1);
    CHECK_STR(str_c(f->name), S("\xE3\x81\x8B"));
    folder_rename(w, f);
    win_insert_text(w, S("line\nbreak\ttab"));
    CHECK(!strpbrk(f->name, "\n\t"));
    char big[400];
    memset(big, 'x', sizeof big);
    win_edit(w, "selectAll");
    win_insert_text(w, (Str){big, sizeof big});
    CHECK(strlen(f->name) == 80);
    win_command(w, CMD_SIDEBAR);
    w->mx = 900;
    w->my = 400;
    folder_rename(w, f);
    CHECK(w->side_open && w->side_close > 0);
    w->side_close = 1;
    app_pump(1);
    CHECK(w->side_open);
    win_edit(w, "insertNewline");
    w->side_close = MIN(w->side_close, 1);
    app_pump(1);
    CHECK(!w->side_open);
    win_command(w, CMD_SIDEBAR);
    win_select(w, tabs_find(w, t[0]));
    settle(w);
    folder_rename(w, f);
    settle(w);
    f32 y               = mid(vec_last(&w->tabs));
    size_t n            = w->tabs.n;
    fake.closes_focused = true;
    mouse(w, 'm', 100, y, 0);
    mouse(w, 'd', 100, y, 1);
    fake.closes_focused = false;
    mouse(w, 'u', 100, y, 1);
    app_pump(1);
    CHECK(w->tabs.n < n && sound(w));
    one_folder(w, 4, t);
    win_select(w, tabs_find(w, t[0]));
    settle(w);
    y                   = mid(t[3]);
    fake.closes_focused = true;
    mouse(w, 'm', 100, y, 0);
    mouse(w, 'd', 100, y, 1);
    fake.closes_focused = false;
    mouse(w, 'm', 100, y + 50, 0);
    CHECK(!w->drag.on && !t[3]->win);
    mouse(w, 'u', 100, y, 1);
    CHECK(sound(w));
}

/**
 * Check that Control-Tab reaches the tabs in a closed folder, that a row which goes out of sight
 * takes its preview along, and that no tab is switched while a folder is dragged.
 * @param w (Win*)
 * @return (void)
 */
static void switching(Win* w) {
    Tab* t[3];
    start_over(w);
    open_pins(w, 3, t);
    folder_new(w, t[1]);
    win_edit(w, "insertNewline");
    Folder* f = folder(w, 0);
    folder_put(w, f, t[2]);
    for (int i = 2; i >= 0; i--) {
        win_select(w, tabs_find(w, t[i]));
        os_sleep(2);
    }
    folder_toggle(w, 0);
    settle(w);
    CHECK(tab_folded(t[1]) && tab_folded(t[2]));
    switch_step(w, 1, false);
    CHECK(w->sw.n == 4 && w->sw.ids[1] == t[1]->id && w->sw.ids[2] == t[2]->id);
    switch_end(w, true);
    settle(w);
    CHECK(win_base(w) == t[1] && f->shut && t[1]->tw > 0 && !(t[2]->tw > 0));
    switch_step(w, 1, false);
    switch_end(w, true);
    settle(w);
    CHECK(win_base(w) == t[0] && f->shut && !(t[1]->tw > 0));

    folder_toggle(w, 0);
    settle(w);
    win_set_key(w, true);
    mouse(w, 'm', 100, mid(t[2]), 0);
    w->hover_t = now_ms() - 5000;
    app_pump(1);
    chrome_layout(w);
    CHECK(w->sw.preview && !rect_empty(w->g.tip));
    folder_toggle(w, 0);
    settle(w);
    CHECK(rect_empty(w->g.tip));
    mouse(w, 'm', 100, head(f), 0);
    CHECK(!w->tip_on && w->hover.kind == H_FOLDER);
    w->hover_t = now_ms() - 5000;
    app_pump(1);
    chrome_layout(w);
    CHECK(w->tip_on && !w->sw.preview && w->g.tip.x > w->g.side.w &&
          in(w->g.tip, w->g.tip.x, head(f)));

    mouse(w, 'd', 100, head(f), 1);
    mouse(w, 'm', 100, head(f) + 20, 0);
    CHECK(w->folders.moved);
    switch_step(w, 1, false);
    CHECK(!w->sw.on && win_base(w) == t[0]);
    mouse(w, 'u', 100, head(f), 1);
    CHECK(sound(w));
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
 * Check that folders come back after a restart, and that old and damaged files do no harm.
 * @param w (Win*)
 * @param dir (const char*) the profile, which is open
 * @return (Win*) a window of the last session
 */
static Win* sessions(Win* w, const char* dir) {
    Tab* t[4];
    start_over(w);
    win_command(w, CMD_FOLDER_NEW);
    win_insert_text(w, S("First \\ one"));
    open_pins(w, 4, t);
    folder_new(w, t[1]);
    folder_put(w, folder(w, 1), t[2]);
    folder_toggle(w, 1);
    win_focus(w, FOCUS_PAGE);
    win_select(w, tabs_find(w, t[3]));
    settle(w);
    CHECK(pins_are(w, "()a()d"));
    app_save_session();
    app_free();
    bool busy;
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    w = app.wins.p[0];
    CHECK(w->folders.list.n == 2 && folder(w, 1)->shut && folder(w, 1)->n == 2);
    CHECK(pins_are(w, "()a()d"));
    CHECK_STR(str_c(folder(w, 0)->name), S("First \\ one"));
    folder_toggle(w, 1);
    settle(w);
    CHECK(pins_are(w, "()a(bc)d"));
    app_free();
    w = open_session(dir, "w\t0\t0\t1200\t800\t1\nspace\t0\n"
                          "t\thttps://a.example/\tA\n+\t1\t0\t-1\t0\thttps://a.example/\n"
                          "t\thttps://b.example/\tB\n+\t0\t0\t-1\t0\t\n");
    CHECK(w->folders.list.n == 0 && w->tabs.n == 2 && pins_are(w, "a"));
    app_free();
    w = open_session(dir, "folder\t0\t0\t0\tlost\nin\t1\n"
                          "w\t0\t0\t1200\t800\t0\nspace\t0\nin\t3\nfolder\t0\n"
                          "folder\t0\t-7\t1\t\nfolder\t99\t2000000000\t0\tfar\n"
                          "folder\tx\t1e300\t7\t\xE2\x82\xAC\xFF\xFE\n"
                          "t\thttps://a.example/\tA\n+\t1\t0\t-1\t0\thttps://a.example/\nin\t1\n"
                          "t\thttps://b.example/\tB\n+\t1\t0\t-1\t0\t\nin\t3\n"
                          "t\thttps://c.example/\tC\n+\t1\t0\t-1\t0\t\nin\t1\n"
                          "t\thttps://d.example/\tD\n+\t0\t0\t-1\t0\t\nin\t1\n"
                          "t\thttps://e.example/\tE\n+\t1\t0\t-1\t0\t\nin\t-5\n"
                          "t\thttps://f.example/\tF\n+\t1\t0\t-1\t0\t\nin\t4000000000\n");
    CHECK(w->folders.list.n == 3 && w->tabs.n == 6 && sound(w));
    CHECK(!w->tabs.p[5]->folder && !w->tabs.p[5]->pinned);
    for (size_t i = 0; i < w->folders.list.n; i++)
        w->folders.list.p[i]->shut = false;
    settle(w);
    CHECK(pins_are(w, "(ac)(b)ef"));
    return w;
}

/**
 * Do one random thing to the folders of a window.
 * @param w (Win*)
 * @param r (int) a random number
 * @return (void)
 */
static void touch_folders(Win* w, int r) {
    Tab* t   = w->tabs.p[(size_t)rand() % w->tabs.n];
    size_t n = w->folders.list.n, i = n ? (size_t)rand() % n : 0;
    MenuItem it[FOLDER_ITEMS];
    switch (r) {
    case 0:
        if (t->space == w->space) {
            int k = folder_items(w, t, it);
            if (k)
                folder_choice(w, t, it[1 + rand() % (k - 1)].id);
        }
        break;
    case 1:
        if (n && n < 12)
            win_command(w, CMD_FOLDER_NEW);
        break;
    case 2:
        if (n)
            folder_toggle(w, (int)i);
        break;
    case 3:
        if (n && app.prof.set.sidebar && w->folders.list.p[i]->space == w->space)
            folder_rename(w, w->folders.list.p[i]);
        break;
    case 4:
        win_insert_text(w, rand() % 2 ? S("n\xC3\xA4me") : S(" "));
        w->folders.open_at = 0;
        break;
    case 5:
        if (n > 8)
            folder_remove(w, (int)i);
        break;
    default:
        if (t->fav)
            break;
        if (rand() % 3 == 0)
            split_add(w, win_base(w), t, (PaneEdge)(rand() % 4), rand() % 2);
        else if (n && rand() % 2)
            folder_to_space(w, w->folders.list.p[i], rand() % space_count());
        else
            tab_set_space(t, rand() % space_count());
        w->space = win_base(w)->fav ? w->space : win_base(w)->space;
        break;
    }
}

/**
 * Do one random thing that a user could do.
 * @param w (Win*)
 * @param r (int) below 16
 * @return (bool) whether all tabs should still be there
 */
static bool step(Win* w, int r) {
    static const int cmds[] = {CMD_PIN,      CMD_TIDY,       CMD_SPLIT,        CMD_CLOSE_TAB,
                               CMD_NEXT_TAB, CMD_SPACE_NEXT, CMD_SIDEBAR_MODE, CMD_SIDEBAR,
                               CMD_REOPEN,   CMD_FOLDER_TAB, CMD_FOLDER_NEW,   CMD_LOCATION,
                               CMD_PANE_OUT, CMD_PANE_SWAP,  CMD_PANE_NEXT,    CMD_PANES_APART};
    static f32 y            = 200;
    if (r == 0) {
        win_command(w, cmds[(size_t)rand() % ARRAY_LEN(cmds)]);
        return false;
    }
    if (r == 1 && w->tabs.n < 30)
        tab_pin(win_open(w, S("https://r.example/"), rand() % 2, -1), rand() % 3);
    else if (r < 5)
        touch_folders(w, rand() % 7);
    else if (r < 14) {
        f32 x     = w->drag.on || rand() % 8 ? (f32)(rand() % 240) : (f32)(rand() % 1200);
        y         = rand() % 3 ? CLAMP(y + (f32)(rand() % 60 - 30), 80, 780) : (f32)(rand() % 800);
        char what = "mdmmmmmmu"[r - 5];
        bool safe = app.prof.set.sidebar && (what == 'm' || w->drag.on || w->folders.lifted);
        mouse(w, what, x, y, 1 + rand() % 2);
        return safe;
    } else if (r == 14)
        win_edit(w, rand() % 2 ? "insertNewline" : "cancelOperation");
    else
        win_wheel(w, 100, 300, 0, (f32)(rand() % 200 - 100), (Mods){0});
    return true;
}

/**
 * Press, drag and release at random places and touch folders in between; nothing may break and no
 * tab may get lost.
 * @param w (Win*)
 * @return (void)
 */
static void anything(Win* w) {
    char* seed = getenv("SEED");
    srand(seed ? (unsigned)atoi(seed) : 5);
    for (int i = 0; i < 12000; i++) {
        size_t before = w->tabs.n;
        int r         = rand() % 16;
        bool counts   = step(w, r) && !app.prof.set.favs.n;
        while (app.wins.n > 1)
            win_command(app.wins.p[app.wins.p[0] == w], CMD_CLOSE_WINDOW);
        app_pump(1);
        if (!app.wins.n) {
            w = win_new(NULL, true);
            win_resize(w, 1200, 800, 2);
            before = 0;
        }
        win_frame(w, now_ms());
        if (!sound(w) || (counts && w->tabs.n < before)) {
            fprintf(stderr, "  broken at step %d by %d\n", i, r);
            CHECK(false);
            break;
        }
    }
}

/**
 * Drive a window with folders in its sidebar.
 * @return (int)
 */
int main(void) {
    ScratchPath dir;
    if (!scratch_new(dir, "cbfolders"))
        return 1;
    bool busy;
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    Win* w = app.wins.p[0];
    win_resize(w, 1200, 800, 2);
    making(w);
    closing(w);
    dragging_tabs(w);
    dragging_folders(w);
    together(w);
    dropping(w);
    pairing(w);
    steady(w);
    moving(w);
    naming(w);
    switching(w);
    w = sessions(w, dir);
    anything(w);
    app_free();
    scratch_free(dir);
    TEST_DONE();
}
