#define FAKE_ENGINE_NO_MAIN
#include "../scratch.h"
#include "fake_engine.c"
#include "../../src/shell/access.h"
#include "../../src/shell/foldtree.h"
#include "../../src/shell/kit.h"
#include "../../src/shell/window_priv.h"
#include "../test.h"

/**
 * Open an address in a tab at the end and return the tab.
 * @param w (Win*)
 * @param url (const char*)
 * @return (Tab*)
 */
static Tab* open_tab(Win* w, const char* url) { return win_open(w, str_c(url), true, -1); }

/**
 * Lay the window out with its animations ended.
 * @param w (Win*)
 * @return (void)
 */
static void settle(Win* w) {
    app_pump(1);
    win_frame(w, now_ms());
    chrome_layout(w);
    chrome_settle(w);
}

/**
 * Send an editing command and lay the window out.
 * @param w (Win*)
 * @param cmd (const char*)
 * @return (void)
 */
static void press(Win* w, const char* cmd) {
    if (!strcmp(cmd, "space"))
        win_insert_text(w, S(" "));
    else
        win_edit(w, cmd);
    settle(w);
}

/**
 * Tell whether a control has the keyboard.
 * @param w (Win*)
 * @param kind (u8)
 * @param i (int)
 * @return (bool)
 */
static bool at(Win* w, u8 kind, int i) {
    HitId h = access_at(w);
    return h.kind == kind && h.i == i;
}

/**
 * Close all tabs but the first ones and give them new pages.
 * @param w (Win*)
 * @param n (int) how many tabs to have
 * @return (void)
 */
static void with_tabs(Win* w, int n) {
    if (w->peek)
        peek_close(w);
    while (w->folders.list.n)
        folder_remove(w, 0);
    for (size_t i = 0; i < w->tabs.n; i++) {
        w->tabs.p[i]->pinned = false;
        free(w->tabs.p[i]->home);
        w->tabs.p[i]->home = NULL;
    }
    while (w->tabs.n > 1)
        win_close_tab(w, (int)w->tabs.n - 1);
    win_navigate(w, S("https://t0.example/"));
    for (int i = 1; i < n; i++) {
        char url[40];
        snprintf(url, sizeof url, "https://t%d.example/", i);
        open_tab(w, url);
    }
    win_focus(w, FOCUS_PAGE);
    w->toast.until = 0;
    settle(w);
}

/**
 * Check that F6 goes around the page, the list of tabs and the address, in both directions.
 * @param w (Win*)
 * @return (void)
 */
static void regions(Win* w) {
    with_tabs(w, 3);
    CHECK(!access_at(w).kind);
    win_command(w, CMD_REGION_NEXT);
    CHECK(w->focus == FOCUS_CHROME && at(w, H_TAB, 2));
    win_command(w, CMD_REGION_NEXT);
    CHECK(w->focus == FOCUS_ADDR);
    win_command(w, CMD_REGION_NEXT);
    CHECK(w->focus == FOCUS_PAGE);
    win_command(w, CMD_REGION_PREV);
    CHECK(w->focus == FOCUS_ADDR);
    win_command(w, CMD_REGION_PREV);
    CHECK(at(w, H_TAB, 2));
    press(w, "cancelOperation");
    CHECK(w->focus == FOCUS_PAGE);
    Tab *a = w->tabs.p[0], *b = w->tabs.p[1];
    split_add(w, a, b, EDGE_RIGHT, false);
    settle(w);
    CHECK(win_tab(w) == b);
    win_command(w, CMD_REGION_NEXT);
    CHECK(at(w, H_TAB, 1));
    win_command(w, CMD_REGION_NEXT);
    win_command(w, CMD_REGION_NEXT);
    CHECK(w->focus == FOCUS_PAGE && win_tab(w) == a);
    win_command(w, CMD_REGION_NEXT);
    CHECK(w->focus == FOCUS_PAGE && win_tab(w) == b);
    split_end(a);
}

/**
 * Check the arrows, Space, Return and Delete in the list of tabs, and that a closed tab returns.
 * @param w (Win*)
 * @return (void)
 */
static void tab_list(Win* w) {
    with_tabs(w, 4);
    tab_pin(w->tabs.p[1], true);
    Tab* pin = w->tabs.p[0];
    CHECK(pin->pinned);
    win_command(w, CMD_REGION_NEXT);
    settle(w);
    CHECK(at(w, H_TAB, 3));
    press(w, "moveDown");
    CHECK(at(w, H_TAB, 3));
    press(w, "moveUp");
    CHECK(at(w, H_TAB, 2) && w->active == 3);
    fake.b.n = 0;
    press(w, "space");
    CHECK(at(w, H_TAB, 2) && w->active == 2);
    CHECK(!fake.b.n || str_find(buf_str(&fake.b), S("text:")) < 0);
    press(w, "scrollToBeginningOfDocument");
    CHECK(at(w, H_TAB, 0));
    press(w, "moveDown");
    CHECK(at(w, H_NEW_TAB, 0));
    press(w, "moveDown");
    CHECK(at(w, H_TAB, 1));
    press(w, "insertNewline");
    CHECK(w->active == 1 && w->focus == FOCUS_PAGE);

    Tab* gone = w->tabs.p[1];
    win_command(w, CMD_REGION_NEXT);
    press(w, "deleteBackward");
    CHECK(w->tabs.n == 3 && tabs_find(w, gone) < 0);
    CHECK(at(w, H_TAB, 1) && w->toast.undo == 1);
    CHECK_STR(str_c(app.said), S("Tab closed. Press F6 for Undo"));
    win_command(w, CMD_REGION_NEXT);
    CHECK(at(w, H_TOAST_ACT, 0));
    win_command(w, CMD_REGION_NEXT);
    CHECK(w->focus == FOCUS_ADDR);
    win_command(w, CMD_REGION_PREV);
    CHECK(at(w, H_TOAST_ACT, 0));
    win_command(w, CMD_REGION_PREV);
    CHECK(at(w, H_TAB, 1));
    w->toast.from = 0;
    win_focus(w, FOCUS_PAGE);
    win_command(w, CMD_REGION_NEXT);
    CHECK(at(w, H_TOAST_ACT, 0));
    w->toast.until = now_ms() + 1;
    os_sleep(3);
    settle(w);
    CHECK(!rect_empty(w->g.toast_act));
    press(w, "insertNewline");
    CHECK(w->tabs.n == 4);
    CHECK_STR(str_c(w->tabs.p[1]->url), S("https://t0.example/"));
    CHECK(access_at(w).kind == H_TAB && w->toast.until <= now_ms());

    access_enter(w, (HitId){H_TAB, 0});
    tab_unload(pin);
    press(w, "deleteBackward");
    CHECK(tabs_find(w, pin) == 0 && at(w, H_TAB, 0));
    access_enter(w, (HitId){H_TAB, 2});
    int id = w->tabs.p[2]->id;
    win_open(w, S("https://behind.example/"), false, 1);
    CHECK(at(w, H_TAB, 3) && w->tabs.p[3]->id == id);
}

/**
 * Check that keys which scroll the list move all of it at once, and that Undo brings back all tabs
 * that were closed in a row.
 * @param w (Win*)
 * @return (void)
 */
static void long_list(Win* w) {
    with_tabs(w, 60);
    win_command(w, CMD_REGION_NEXT);
    settle(w);
    win_edit(w, "scrollToBeginningOfDocument");
    chrome_layout(w);
    CHECK(at(w, H_NEW_TAB, 0) && w->tab_scroll == 0);
    const Tab* t = w->tabs.p[0];
    CHECK(fabsf(t->vy - t->ty) < .5f && t->vy > w->g.new_tab.y);
    set_z(&w->tabs.p[1]->url, S("https://t0.example/"));
    w->tabs.p[1]->loading = false;
    w->tidy_t             = 0;
    access_enter(w, (HitId){H_TAB, 59});
    settle(w);
    CHECK(w->tab_scroll > 0);
    press(w, "insertBacktab");
    for (int i = 0; i < 20 && !at(w, H_TIDY, 0) && w->focus == FOCUS_CHROME; i++)
        press(w, "insertTab");
    CHECK(at(w, H_TIDY, 0) && w->tab_scroll == 0);
    access_enter(w, (HitId){H_NEW_TAB, 0});
    press(w, "moveDown");
    for (int i = 0; i < 5; i++)
        press(w, "deleteForward");
    CHECK(w->tabs.n == 55 && at(w, H_TAB, 0));
    CHECK_STR(str_c(w->toast.text), S("Closed 5 tabs"));
    win_command(w, CMD_REGION_NEXT);
    press(w, "space");
    CHECK(w->tabs.n == 60);
    CHECK_STR(str_c(w->tabs.p[0]->url), S("https://t0.example/"));
    CHECK_STR(str_c(w->tabs.p[4]->url), S("https://t4.example/"));
}

/**
 * Check that long titles are cut between characters, not in one, where they are named or said.
 * @param w (Win*)
 * @return (void)
 */
static void long_names(Win* w) {
    with_tabs(w, 2);
    Buf title = {0}, b = {0};
    for (int i = 0; i < 400; i++)
        buf_puts(&title, S("\xE6\x97\xA5"));
    set_z(&w->tabs.p[0]->title, buf_str(&title));
    w->tabs.p[0]->loading = false;
    ax_name(w, (HitId){H_TAB, 0}, &b);
    CHECK(b.n == 159);
    access_say(w, STR_FMT, STR_ARG(buf_str(&title)));
    CHECK(strlen(app.said) > 500 && strlen(app.said) % 3 == 0);
    buf_free(&title);
    buf_free(&b);
}

/**
 * Check moving tabs with the command, within the pinned or the other tabs.
 * @param w (Win*)
 * @return (void)
 */
static void moving(Win* w) {
    bool ck;
    with_tabs(w, 3);
    Tab* t = win_tab(w);
    CHECK(!win_command_enabled(w, CMD_TAB_DOWN, &ck));
    win_command(w, CMD_TAB_UP);
    CHECK(tabs_find(w, t) == 1);
    CHECK_STR(str_c(app.said), S("Moved to place 2 of 3"));
    win_command(w, CMD_TAB_UP);
    win_command(w, CMD_TAB_UP);
    CHECK(tabs_find(w, t) == 0 && win_tab(w) == t);
    access_enter(w, (HitId){H_TAB, 2});
    Tab* last = w->tabs.p[2];
    win_command(w, CMD_TAB_UP);
    CHECK(tabs_find(w, last) == 1 && at(w, H_TAB, 1));
    tab_pin(last, true);
    CHECK(!access_can_move(w, (HitId){H_TAB, tabs_find(w, last)}, 1));
}

/**
 * Check that the Tab key visits every control of the chrome once and ends at the page.
 * @param w (Win*)
 * @return (void)
 */
static void all_controls(Win* w) {
    static const u8 want[] = {H_SIDE_TOGGLE, H_RELOAD, H_SECURITY, H_PILL,      H_STAR,
                              H_SHIELD,      H_TAB,    H_SPACE,    H_SPACE_ADD, H_SIDE_EDGE};
    with_tabs(w, 3);
    access_enter(w, (HitId){H_SIDE_TOGGLE, 0});
    size_t k = 0;
    int n    = 0;
    for (; w->focus == FOCUS_CHROME && n < 60; n++) {
        k += k < ARRAY_LEN(want) && access_at(w).kind == want[k];
        press(w, "insertTab");
    }
    CHECK(k == ARRAY_LEN(want) && n < 20 && w->focus == FOCUS_PAGE);
    access_enter(w, (HitId){H_SIDE_TOGGLE, 0});
    press(w, "insertBacktab");
    CHECK(w->focus == FOCUS_PAGE);
    CHECK(str_ends(buf_str(&fake.b), S("in-")));
    fake.tab_out = true;
    press(w, "insertBacktab");
    CHECK(w->focus == FOCUS_PAGE);
    app.all_keys = true;
    press(w, "insertBacktab");
    CHECK(at(w, H_SIDE_EDGE, 0));
    press(w, "insertTab");
    CHECK(w->focus == FOCUS_PAGE && str_ends(buf_str(&fake.b), S("in+")));
    press(w, "insertTab");
    CHECK(w->focus == FOCUS_CHROME && at(w, H_SIDE_TOGGLE, 0));
    win_focus(w, FOCUS_PAGE);
    fake.tab_out = false;
    press(w, "insertTab");
    CHECK(w->focus == FOCUS_PAGE && str_ends(buf_str(&fake.b), S("cmd:insertTab")));
    app.all_keys = false;
    access_enter(w, (HitId){H_TAB, 1});
    press(w, "insertBacktab");
    CHECK(at(w, H_SHIELD, 0));

    access_enter(w, (HitId){H_SIDE_EDGE, 0});
    f32 was = app.prof.set.side_w;
    press(w, "moveRight");
    CHECK(app.prof.set.side_w == was + 16);
    for (int i = 0; i < 20; i++)
        press(w, "moveLeft");
    CHECK(app.prof.set.side_w == 216);
    app.prof.set.side_w = was;

    access_enter(w, (HitId){H_SPACE, 0});
    press(w, "moveRight");
    press(w, "insertNewline");
    CHECK(w->space == 1 && at(w, H_SPACE, 1));
    CHECK_STR(str_c(app.said), S("Space Work, 1 tab"));
    press(w, "moveLeft");
    press(w, "space");
    CHECK(w->space == 0);

    access_enter(w, (HitId){H_PILL, 0});
    press(w, "insertNewline");
    CHECK(w->focus == FOCUS_ADDR);
    press(w, "insertTab");
    CHECK(w->focus == FOCUS_PAGE);
    app.all_keys = true;
    win_command(w, CMD_LOCATION);
    press(w, "insertTab");
    CHECK(at(w, H_STAR, 0));
    win_command(w, CMD_LOCATION);
    press(w, "insertBacktab");
    CHECK(at(w, H_SECURITY, 0));
    app.all_keys = false;
    win_focus(w, FOCUS_PAGE);
}

static bool walk(Win* w, HitId h, HitIds* seen, int depth);

/**
 * Check that the lock and the shield open the card about the site by keyboard, where Escape and F6
 * go from there, and what assistive technology finds on it.
 * @param w (Win*)
 * @return (void)
 */
static void site_card(Win* w) {
    with_tabs(w, 2);
    access_enter(w, (HitId){H_SHIELD, 0});
    press(w, "space");
    CHECK(w->focus == FOCUS_SITE && w->site.ring && w->site.at == SITE_BLOCK);
    CHECK(!access_at(w).kind && access_layer(w) == L__N);
    HitIds v = {0};
    CHECK(walk(w, (HitId){0, 0}, &v, 0));
    int n = 0;
    for (size_t i = 0; i < v.n; i++)
        n += v.p[i].kind == H_SITE;
    vec_free(&v);
    CHECK(n == SITE__N - (w->site.cookies || w->site.stored ? 1 : 2));
    HitId sw = {H_SITE, SITE_BLOCK}, far = {H_SITE, SITE_FOLLOW};
    CHECK(!strcmp(ax_role_of(w, far), "AXCheckBox") && ax_selected(w, far));
    CHECK(!strcmp(ax_role_of(w, sw), "AXCheckBox") && ax_selected(w, sw) && ax_can_focus(sw));
    CHECK(!strcmp(ax_role_of(w, (HitId){H_SITE, SITE_CARD}), "AXStaticText"));
    access_enter(w, (HitId){H_SITE, SITE_ZOOM_IN});
    CHECK(w->focus == FOCUS_SITE && w->site.at == SITE_ZOOM_IN);
    press(w, "cancelOperation");
    CHECK(at(w, H_SHIELD, 0));
    CHECK(!ax_parent_of(w, sw).kind);
    access_enter(w, (HitId){H_SECURITY, 0});
    press(w, "insertNewline");
    CHECK(w->focus == FOCUS_SITE && w->site.at == SITE_COPY);
    press(w, "cancelOperation");
    CHECK(at(w, H_SECURITY, 0));
    press(w, "insertNewline");
    win_command(w, CMD_REGION_NEXT);
    CHECK(w->focus == FOCUS_PAGE);
    win_command(w, CMD_SITE);
    win_command(w, CMD_REGION_PREV);
    CHECK(at(w, H_TAB, w->active));
    win_command(w, CMD_SITE);
    press(w, "cancelOperation");
    CHECK(w->focus == FOCUS_PAGE);
}

/**
 * Check that a hidden sidebar comes for the keyboard, stays while it is there, and goes with it.
 * @param w (Win*)
 * @return (void)
 */
static void hidden_side(Win* w) {
    with_tabs(w, 2);
    w->mx = w->my = 600;
    win_command(w, CMD_SIDEBAR);
    w->side_close     = now_ms();
    app.reduce_motion = true;
    settle(w);
    settle(w);
    CHECK(app.prof.set.side_hidden && w->side_a == 0);
    HitIds v = {0};
    ax_kids(w, (HitId){0, 0}, &v);
    CHECK(v.n == 2 && v.p[0].kind == H_SIDE_EDGE && v.p[1].kind == H_PAGE);
    CHECK(!strcmp(ax_role_of(w, v.p[0]), "AXButton") && !rect_empty(ax_rect(w, v.p[0])));
    vec_free(&v);
    win_command(w, CMD_REGION_NEXT);
    settle(w);
    CHECK(w->side_open && w->side_a == 1 && w->g.side.x == 0);
    win_mouse_move(w, 700, 300, (Mods){0}, 700, 300);
    os_sleep(130);
    settle(w);
    CHECK(w->side_open);
    press(w, "cancelOperation");
    os_sleep(130);
    settle(w);
    settle(w);
    CHECK(!w->side_open && w->side_a == 0);
    access_enter(w, (HitId){H_SECURITY, 0});
    press(w, "space");
    os_sleep(130);
    settle(w);
    settle(w);
    CHECK(w->focus == FOCUS_SITE && w->side_a == 1 && !rect_empty(w->g.site));
    CHECK(app_pump(1) > now_ms());
    press(w, "cancelOperation");
    os_sleep(130);
    settle(w);
    CHECK(at(w, H_SECURITY, 0) && w->side_a == 1);
    press(w, "cancelOperation");
    os_sleep(130);
    settle(w);
    settle(w);
    CHECK(!w->side_open && w->side_a == 0);
    app.reduce_motion = false;
    win_command(w, CMD_SIDEBAR);
    settle(w);
    CHECK(side_docked(w));
}

/**
 * Walk the tree of assistive technology below a group and check each part of it.
 * @param w (Win*)
 * @param h (HitId)
 * @param seen (HitIds*) gets all parts
 * @param depth (int)
 * @return (bool) false when a part has no name or text, no role, no place or another parent
 */
static bool walk(Win* w, HitId h, HitIds* seen, int depth) {
    HitIds v = {0};
    bool ok  = depth < 6;
    ax_kids(w, h, &v);
    for (size_t i = 0; i < v.n && ok; i++) {
        HitId k = v.p[i], up = ax_parent_of(w, k);
        Buf b = {0};
        ax_name(w, k, &b);
        bool named = b.n > 0 || ax_text(w, k, &b), back = up.kind == h.kind && up.i == h.i;
        bool placed = !rect_empty(ax_rect(w, k)), role = !strncmp(ax_role_of(w, k), "AX", 2);
        if (!named || !back || !placed || !role)
            fprintf(stderr, "  part %d.%d of %d.%d: name %d parent %d place %d role %d\n", k.kind,
                    k.i, h.kind, h.i, named, back, placed, role);
        ok = named && back && placed && role;
        buf_free(&b);
        vec_push(seen, k);
        ok = ok && walk(w, k, seen, depth + 1);
    }
    vec_free(&v);
    return ok;
}

/**
 * Count the parts of a kind.
 * @param v (const HitIds*)
 * @param kind (u8)
 * @return (int)
 */
static int count(const HitIds* v, u8 kind) {
    int n = 0;
    for (size_t i = 0; i < v->n; i++)
        n += v->p[i].kind == kind;
    return n;
}

/**
 * Check the tree with many tabs, the command bar, a split view, a preview, find and a message, with
 * tabs at the side and along the top.
 * @param w (Win*)
 * @return (void)
 */
static void tree(Win* w) {
    with_tabs(w, 40);
    tab_pin(w->tabs.p[3], true);
    settle(w);
    HitIds v = {0};
    CHECK(walk(w, (HitId){0, 0}, &v, 0));
    CHECK(count(&v, H_TAB) == 40);
    CHECK(v.p[v.n - 1].kind == H_PAGE);
    v.n = 0;
    split_add(w, w->tabs.p[1], w->tabs.p[2], EDGE_RIGHT, false);
    settle(w);
    ax_kids(w, (HitId){0, 0}, &v);
    CHECK(v.p[v.n - 1].kind == H_PAGE && v.p[v.n - 3].kind == H_PAGE2);
    CHECK(v.p[v.n - 2].kind == H_GROUP && v.p[v.n - 4].kind == H_GROUP);
    win_select(w, 1);
    settle(w);
    v.n = 0;
    ax_kids(w, (HitId){0, 0}, &v);
    CHECK(v.p[v.n - 1].kind == H_PAGE2 && v.p[v.n - 3].kind == H_PAGE);
    v.n = 0;
    win_command(w, CMD_NEW_TAB);
    win_insert_text(w, S("t1"));
    win_toast(w, "Something happened", 1);
    settle(w);
    CHECK(walk(w, (HitId){0, 0}, &v, 0));
    CHECK(count(&v, H_SUG) == w->omni.n && w->omni.n > 1 && count(&v, H_ADDR) == 1);
    CHECK(count(&v, H_TOAST) == 1 && count(&v, H_TOAST_ACT) == 1);
    CHECK(count(&v, H_PAGE2) == 1 && count(&v, H_SPLIT_BAR) == 1);
    v.n = 0;
    win_edit(w, "moveDown");
    CHECK(ax_selected(w, (HitId){H_SUG, 1}) && str_find(str_c(app.said), S("2 of ")) > 0);
    win_focus(w, FOCUS_PAGE);
    win_command(w, CMD_FIND);
    peek_show(w, tab_make(w, S("https://peek.example/"), S("Peek")));
    settle(w);
    CHECK(walk(w, (HitId){0, 0}, &v, 0) && count(&v, H_PEEK_CLOSE) == 1);
    win_command(w, CMD_REGION_NEXT);
    CHECK(access_at(w).kind == H_TOAST_ACT);
    win_command(w, CMD_REGION_NEXT);
    CHECK(at(w, H_PEEK_OPEN, 0));
    press(w, "insertNewline");
    CHECK(!w->peek && w->tabs.n == 41);
    v.n = 0;
    win_command(w, CMD_SIDEBAR_MODE);
    win_command(w, CMD_FIND);
    settle(w);
    CHECK(walk(w, (HitId){0, 0}, &v, 0) && count(&v, H_FIND_FIELD) == 1);
    CHECK(count(&v, H_TAB) == 40 && count(&v, H_ADDR) == 1);
    win_command(w, CMD_SIDEBAR_MODE);
    vec_free(&v);
}

/**
 * Check the panel of downloads: names, the keys from row to row, and Escape.
 * @param w (Win*)
 * @return (void)
 */
static void downloads(Win* w) {
    static const char* const paths[] = {"/tmp/none/first.zip", "/tmp/none/second.pdf"};
    with_tabs(w, 2);
    for (int i = 0; i < 2; i++) {
        Download* d = xcalloc(1, sizeof *d);
        d->url      = str_dupz(S("https://files.example/"));
        d->path     = str_dupz(str_c(paths[i]));
        d->part     = str_dupz(S(""));
        d->err      = str_dupz(S(""));
        d->state    = i ? DL_CANCELED : DL_DONE;
        d->fd       = -1;
        vec_push(&app.prof.dls, d);
    }
    w->dl_open = true;
    settle(w);
    HitIds v = {0};
    CHECK(walk(w, (HitId){0, 0}, &v, 0) && count(&v, H_DL_ROW) == 2);
    CHECK(count(&v, H_DL_ACTION) == 2 && count(&v, H_DL_ALL) == 1);
    vec_free(&v);
    Buf b = {0};
    ax_name(w, (HitId){H_DL_ACTION, 1}, &b);
    CHECK_STR(buf_str(&b), S("Try again: second.pdf"));
    b.n = 0;
    ax_name(w, (HitId){H_DL_ROW, 1}, &b);
    CHECK_STR(buf_str(&b), S("second.pdf, canceled"));
    buf_free(&b);
    access_enter(w, (HitId){H_DL_ROW, 1});
    press(w, "moveDown");
    CHECK(at(w, H_DL_ROW, 0));
    press(w, "insertTab");
    CHECK(at(w, H_DL_ACTION, 0));
    press(w, "cancelOperation");
    CHECK(!w->dl_open && at(w, H_DOWNLOADS, 0));
    press(w, "insertNewline");
    CHECK(w->dl_open);
    w->dl_open = false;
}

/**
 * Check that the find bar and a preview give the keyboard back to the page when they are closed
 * from one of their buttons, by Return or by Escape.
 * @param w (Win*)
 * @return (void)
 */
static void closing(Win* w) {
    static const char* const keys[] = {"insertNewline", "cancelOperation"};
    with_tabs(w, 2);
    for (int i = 0; i < 2; i++) {
        win_command(w, CMD_FIND);
        win_insert_text(w, S("a"));
        settle(w);
        access_enter(w, (HitId){i ? H_FIND_NEXT : H_FIND_CLOSE, 0});
        CHECK(at(w, i ? H_FIND_NEXT : H_FIND_CLOSE, 0));
        press(w, keys[i]);
        CHECK(!w->find_open && w->focus == FOCUS_PAGE);
        peek_show(w, tab_make(w, S("https://peek.example/"), S("Peek")));
        settle(w);
        access_enter(w, (HitId){i ? H_PEEK_OPEN : H_PEEK_CLOSE, 0});
        press(w, keys[i]);
        CHECK(!w->peek && w->tabs.n == 2 && w->focus == FOCUS_PAGE);
    }
}

/**
 * Check what can be done with a tab besides showing it.
 * @param w (Win*)
 * @return (void)
 */
static void actions(Win* w) {
    with_tabs(w, 3);
    HitId h = {H_TAB, 0};
    CHECK(!strcmp(ax_action(w, h, AX_PIN), "Pin Tab") && !ax_action(w, h, AX_UP));
    CHECK(!ax_action(w, (HitId){H_TAB, 2}, AX_SPLIT) && !ax_action(w, (HitId){H_TAB, 99}, 0));
    Tab *t = w->tabs.p[0], *base = win_tab(w);
    CHECK(ax_act(w, h, AX_SPLIT) && split_tab(base, 1) == t);
    h.i = tabs_find(w, t);
    CHECK(!strcmp(ax_action(w, h, AX_SPLIT), "End Split View"));
    Buf b = {0};
    ax_name(w, h, &b);
    CHECK(str_find(buf_str(&b), S(", beside ")) > 0);
    buf_free(&b);
    CHECK(ax_act(w, h, AX_SPLIT) && !t->split);
    tabs_place(w, t, false, 0);
    h.i = 0;
    CHECK(ax_act(w, h, AX_DOWN) && tabs_find(w, t) == 1);
    CHECK(ax_act(w, (HitId){H_TAB, 1}, AX_PIN) && t->pinned);
    CHECK_STR(str_c(app.said), S("Tab pinned"));
    CHECK(ax_act(w, (HitId){H_TAB, 2}, AX_CLOSE) && w->tabs.n == 2 && w->toast.undo == 1);
}

/**
 * Check folders by keyboard and in the tree: their rows are stops of the list, the arrows open and
 * close them, tabs go in, out and past them, and the ring stays on its folder.
 * @param w (Win*)
 * @return (void)
 */
static void folder_keys(Win* w) {
    with_tabs(w, 5);
    Tab *a = w->tabs.p[0], *b = w->tabs.p[1], *c = w->tabs.p[2];
    tab_pin(a, true);
    tab_pin(b, true);
    tab_pin(c, true);
    folder_new(w, b);
    settle(w);
    CHECK(w->focus == FOCUS_FOLDER && !access_at(w).kind);
    HitIds v = {0};
    CHECK(walk(w, (HitId){0, 0}, &v, 0) && count(&v, H_FOLDER) == 1);
    CHECK(count(&v, H_FOLDER_NAME) == 1 && count(&v, H_TAB) == 5);
    win_insert_text(w, S("Work"));
    win_command(w, CMD_REGION_NEXT);
    CHECK(w->focus == FOCUS_ADDR);
    folder_rename(w, w->folders.list.p[0]);
    app.all_keys = true;
    press(w, "insertNewline");
    CHECK(at(w, H_FOLDER, 0));
    app.all_keys = false;
    Folder* f    = w->folders.list.p[0];
    CHECK_STR(str_c(f->name), S("Work"));
    press(w, "moveUp");
    CHECK(at(w, H_TAB, 0));
    press(w, "moveDown");
    press(w, "moveDown");
    CHECK(at(w, H_TAB, 1) && b->folder == f);
    Buf name = {0};
    ax_name(w, (HitId){H_TAB, 1}, &name);
    CHECK(str_find(buf_str(&name), S(", in Work")) > 0);
    buf_free(&name);
    press(w, "moveLeft");
    CHECK(at(w, H_FOLDER, 0) && !f->shut);
    press(w, "moveLeft");
    CHECK(at(w, H_FOLDER, 0) && f->shut);
    CHECK_STR(str_c(app.said), S("Work, folder closed"));
    press(w, "moveDown");
    CHECK(at(w, H_TAB, 2));
    v.n = 0;
    CHECK(walk(w, (HitId){0, 0}, &v, 0) && count(&v, H_TAB) == 4);
    CHECK(ax_act(w, (HitId){H_TAB, 2}, AX_UP) && !c->folder && tabs_find(w, c) == 1);
    win_command(w, CMD_TAB_DOWN);
    CHECK(!c->folder && tabs_find(w, c) == 2 && at(w, H_TAB, 2));
    access_enter(w, (HitId){H_FOLDER, 0});
    settle(w);
    press(w, "moveRight");
    CHECK(!f->shut);
    CHECK(access_can_move(w, (HitId){H_TAB, 2}, 1) == false);
    access_move(w, (HitId){H_TAB, 2}, -1);
    CHECK(c->folder == f && tabs_find(w, c) == 2);
    CHECK_STR(str_c(app.said), S("Moved into Work"));
    access_move(w, (HitId){H_TAB, 2}, -1);
    CHECK(c->folder == f && tabs_find(w, c) == 1);
    access_move(w, (HitId){H_TAB, 1}, -1);
    CHECK(!c->folder && tabs_find(w, c) == 1);
    CHECK_STR(str_c(app.said), S("Moved out of Work"));
    CHECK(!strcmp(ax_action(w, (HitId){H_FOLDER, 0}, AX_UP), "Move Up"));
    CHECK(!ax_action(w, (HitId){H_FOLDER, 0}, AX_CLOSE));
    CHECK(!ax_action(w, (HitId){H_FOLDER, 0}, AX_DOWN));
    win_command(w, CMD_TAB_UP);
    win_command(w, CMD_TAB_UP);
    settle(w);
    CHECK(tabs_find(w, b) == 0 && b->folder == f && at(w, H_FOLDER, 0));
    folder_new(w, NULL);
    win_command(w, CMD_REGION_PREV);
    access_enter(w, (HitId){H_FOLDER, 0});
    win_command(w, CMD_TAB_DOWN);
    CHECK(access_at(w).kind == H_FOLDER && w->folders.list.p[access_at(w).i] == f);
    access_enter(w, (HitId){H_TAB, tabs_find(w, b)});
    folder_toggle(w, folder_index(w, b->folder));
    CHECK(access_at(w).kind == H_FOLDER && w->folders.list.p[access_at(w).i] == f);
    press(w, "deleteBackward");
    CHECK(w->folders.list.n == 2 && w->tabs.n == 5);
    win_command(w, CMD_SIDEBAR_MODE);
    settle(w);
    v.n = 0;
    CHECK(access_at(w).kind == H_TAB || w->focus != FOCUS_CHROME);
    CHECK(walk(w, (HitId){0, 0}, &v, 0) && !count(&v, H_FOLDER) && count(&v, H_TAB) == 5);
    win_command(w, CMD_SIDEBAR_MODE);
    vec_free(&v);
}

/**
 * Check that a folder far down is scrolled to, and that it moves with the list.
 * @param w (Win*)
 * @return (void)
 */
static void folder_scroll(Win* w) {
    with_tabs(w, 40);
    for (int i = 0; i < 40; i++)
        tab_pin(w->tabs.p[i], true);
    folder_new(w, NULL);
    win_focus(w, FOCUS_PAGE);
    access_enter(w, (HitId){H_TAB, 0});
    settle(w);
    CHECK(w->tab_scroll == 0 && rect_empty(chrome_rect(w, (HitId){H_FOLDER, 0})));
    CHECK(!rect_empty(ax_rect(w, (HitId){H_FOLDER, 0})));
    access_enter(w, (HitId){H_FOLDER, 0});
    chrome_layout(w);
    const Folder* f = w->folders.list.p[0];
    CHECK(at(w, H_FOLDER, 0) && w->tab_scroll > 0 && fabsf(f->vy - f->y) < .5f);
    CHECK(chrome_rect(w, (HitId){H_FOLDER, 0}).h == SIDE_ROW);
}

/**
 * Check the card of the switcher in the tree, and that going to a tab with it leaves the list.
 * @param w (Win*)
 * @return (void)
 */
static void switcher(Win* w) {
    with_tabs(w, 4);
    win_command(w, CMD_REGION_NEXT);
    switch_step(w, 1, false);
    switch_step(w, 1, false);
    settle(w);
    HitIds v = {0};
    CHECK(w->sw.shown && walk(w, (HitId){0, 0}, &v, 0) && count(&v, H_SWITCH) == 4);
    CHECK(ax_selected(w, (HitId){H_SWITCH, 2}) && !ax_can_focus((HitId){H_SWITCH, 2}));
    vec_free(&v);
    switch_end(w, true);
    CHECK(w->active == 1 && w->focus == FOCUS_PAGE);
}

/**
 * Check the size of the text: what is drawn, the commands, and that it is saved.
 * @param w (Win*)
 * @return (void)
 */
static void text_size(Win* w) {
    f32 normal = ui_text_w(S("Example"), T_TAB);
    bool ck;
    win_command(w, CMD_TEXT_LARGER);
    CHECK(app.prof.set.text == TEXT_LARGE && ui_text_w(S("Example"), T_TAB) > normal * 1.15f);
    CHECK(!win_command_enabled(w, CMD_TEXT_LARGER, &ck));
    CHECK(ui_text_at(S("Example"), T_TAB, ui_text_x(S("Example"), T_TAB, 3)) == 3);
    win_command(w, CMD_TEXT_SMALLER);
    win_command(w, CMD_TEXT_SMALLER);
    CHECK(app.prof.set.text == TEXT_SMALL && ui_text_w(S("Example"), T_TAB) < normal);
}

/**
 * Do something at random that is not a key: a preview, a split view, another size, a tab closed by
 * its page or put to sleep, or an action of assistive technology on any part.
 * @param w (Win*)
 * @return (void)
 */
static void disturb(Win* w) {
    static const f32 sizes[][2] = {{1200, 800}, {800, 600}, {420, 300}};
    HitIds v                    = {0};
    int n = (int)w->tabs.n, k = rand() % 8, size = rand() % 3;
    Tab* t = w->tabs.p[rand() % n];
    if (k == 0)
        peek_show(w, tab_make(w, S("https://peek.example/"), S("Peek")));
    else if (k == 1)
        split_add(w, win_base(w), t, (PaneEdge)(rand() % 4), rand() % 2);
    else if (k == 2)
        win_resize(w, sizes[size][0], sizes[size][1], 2);
    else if (k == 3 && t->pinned)
        tab_unload(t);
    else if (k == 4 && n > 1)
        win_close_tab(w, tabs_find(w, t));
    else if (k == 5)
        win_toast(w, "Something", rand() % 3);
    else if (k == 7 && size == 0) {
        switch_step(w, 1, false);
        switch_step(w, 1, false);
        switch_end(w, rand() % 2);
    } else if (k == 7 && size == 1)
        folder_remove(w, rand() % (1 + (int)w->folders.list.n));
    else {
        ax_kids(w, (HitId){H_GROUP, 1 + rand() % 12}, &v);
        HitId h = v.n ? v.p[(size_t)rand() % v.n] : (HitId){H_TAB, rand() % n};
        if (k == 6)
            ax_act(w, h, rand() % AX__N);
        else if (ax_can_focus(h))
            access_enter(w, h);
    }
    vec_free(&v);
}

/**
 * Press keys at random and check that the control with the keyboard is always one that exists.
 * @param w (Win*)
 * @return (void)
 */
static void anything(Win* w) {
    static const char* const keys[] = {"moveUp",          "moveDown",       "moveLeft",
                                       "moveRight",       "insertTab",      "insertBacktab",
                                       "insertNewline",   "space",          "deleteBackward",
                                       "cancelOperation", "scrollPageDown", "scrollPageUp"};
    static const int cmds[] = {CMD_REGION_NEXT, CMD_REGION_PREV, CMD_TAB_UP,       CMD_TAB_DOWN,
                               CMD_NEW_TAB,     CMD_SIDEBAR,     CMD_PIN,          CMD_REOPEN,
                               CMD_FIND,        CMD_SPACE_NEXT,  CMD_SIDEBAR_MODE, CMD_FOLDER_NEW,
                               CMD_FOLDER_TAB};
    bool ok                 = true;
    srand(11);
    for (int n = 0; n < 5000 && ok; n++) {
        while (w->tabs.n < 3)
            open_tab(w, "https://more.example/");
        if (rand() % 10 == 0)
            disturb(w);
        else if (rand() % 4)
            press(w, keys[(size_t)rand() % ARRAY_LEN(keys)]);
        else
            win_command(w, cmds[(size_t)rand() % ARRAY_LEN(cmds)]);
        settle(w);
        HitId h = access_at(w);
        ok      = app.wins.n == 1 && (h.kind == H_NONE) == (w->focus != FOCUS_CHROME) &&
             (h.kind != H_TAB || (h.i >= 0 && h.i < (int)w->tabs.n));
        HitIds v = {0};
        ok       = ok && (n % 20 || walk(w, (HitId){0, 0}, &v, 0));
        vec_free(&v);
    }
    CHECK(ok);
}

/**
 * Return the relative luminance by the text of WCAG 2.2, not by the code under test.
 * @param c (Color) opaque
 * @return (f64)
 */
static f64 luminance(Color c) {
    f64 v[3] = {c.r, c.g, c.b}, k[3] = {.2126, .7152, .0722}, sum = 0;
    for (int i = 0; i < 3; i++)
        sum += k[i] * (v[i] <= .04045 ? v[i] / 12.92 : pow((v[i] + .055) / 1.055, 2.4));
    return sum;
}

static f64 lowest_text, lowest_icon;
static int npairs, nbad;

/**
 * Check the contrast of a color on a ground.
 * @param what (const char*)
 * @param c (Color)
 * @param ground (Color) opaque
 * @param want (f64)
 * @return (void)
 */
static void readable(const char* what, Color c, Color ground, f64 want) {
    f64 a = luminance((Color){ground.r + (c.r - ground.r) * c.a, ground.g + (c.g - ground.g) * c.a,
                              ground.b + (c.b - ground.b) * c.a, 1}),
        b = luminance(ground), r = (MAX(a, b) + .05) / (MIN(a, b) + .05);
    f64* low = want >= (app.more_contrast ? 7 : 4.5) ? &lowest_text : &lowest_icon;
    *low     = MIN(*low, r);
    npairs++;
    if (r >= want)
        return;
    if (nbad++ < 12)
        fprintf(stderr, "  %s: %.2f of %.1f\n", what, r, want);
}

/**
 * Check all that is drawn in the sidebar and the bar with a theme.
 * @param t (const Theme*)
 * @param text (f64)
 * @param icon (f64)
 * @return (void)
 */
static void check_bar(const Theme* t, f64 text, f64 icon) {
    Color hover = color_over(t->bg, t->hover), pill = color_over(t->bg, pill_color(t));
    Color shown = color_over(t->bg, col_a(t->tab, .5f)), tile = tile_color(t);
    readable("selected tab", t->text, t->tab, text);
    readable("tab", t->rest, t->bg, text);
    readable("tab under the pointer", t->rest, hover, text);
    readable("tab beside the selected one", t->rest, shown, text);
    readable("tab along the top, pinned tab without a page, New Tab", t->dim, t->bg, text);
    readable("the same under the pointer", t->dim, hover, text);
    readable("close button", t->dim, t->tab, icon);
    readable("split view icon", t->faint, shown, icon);
    readable("split view icon on the selected tab", t->faint, t->tab, icon);
    readable("shortcut of New Tab", t->faint, hover, text);
    readable("icon of a button", t->text, t->bg, icon);
    readable("pressed button", t->text, color_over(t->bg, t->press), text);
    readable("letter for a site", t->text, color_over(t->bg, tile), icon);
    readable("letter for a site, selected", t->text, color_over(t->tab, tile), icon);
    const Color fields[] = {pill, t->field};
    for (int i = 0; i < 2; i++) {
        readable("address", t->text, fields[i], text);
        readable("rest of the address", t->dim, fields[i], text);
        readable("hint in the address", t->faint, fields[i], text);
        readable("Not secure", t->bad, fields[i], text);
        readable("star", t->mark, fields[i], icon);
        readable("shield", t->ok, fields[i], icon);
        readable("number beside the shield", t->rest, fields[i], text);
        readable("progress", t->accent, fields[i], icon);
    }
    readable("folder under a dragged tab", chosen_text(t, false),
             color_over(t->bg, chosen_color(t, false)), text);
    readable("focus ring", t->accent, t->bg, icon);
    readable("focus ring on a tab", t->accent, t->tab, icon);
    for (int k = 0; k < SPACE_COLORS; k++)
        readable("dot of a space", color_fit(space_color(k), &t->bg, 1, (f32)icon + .1f), t->bg,
                 icon);
}

/**
 * Check all that is drawn on floating cards with a theme.
 * @param t (const Theme*)
 * @param text (f64)
 * @param icon (f64)
 * @return (void)
 */
static void check_card(const Theme* t, f64 text, f64 icon) {
    const Color grounds[] = {t->card, color_over(t->card, t->hover)};
    for (int i = 0; i < 2; i++) {
        readable("card", t->text, grounds[i], text);
        readable("card, second text", t->dim, grounds[i], text);
        readable("card, hint", t->faint, grounds[i], text);
        readable("card, link", t->link, grounds[i], text);
        readable("card, failure", t->bad, grounds[i], text);
        readable("card, star", t->mark, grounds[i], icon);
        readable("card, progress and ring", t->accent, grounds[i], icon);
    }
    Color quiet = color_over(t->card, col_a(t->text, app.more_contrast ? 0 : QUIET));
    readable("Clear and the zoom", t->text, quiet, text);
    readable("the same under the pointer", t->text, color_over(quiet, t->hover), text);
    readable("zoom of 100 %", t->dim, quiet, text);
    readable("choice for the look of a site", t->rest, quiet, text);
    readable("the same under the pointer", t->rest, color_over(quiet, t->hover), text);
    readable("the one that holds", t->text, raised_color(t), text);
    readable("Clear Now", on_bad(t), t->bad, text);
    readable("Clear Now under the pointer", on_bad(t), color_over(t->bad, t->hover), text);
    readable("switch that is off", switch_off_color(t), t->card, icon);
    readable("its knob", switch_knob_color(t, false), switch_off_color(t), icon);
    readable("knob of a switch that is on", switch_knob_color(t, true), t->accent, icon);
    readable("card, encrypted or not", t->ok, t->card, icon);
    readable("selected row", t->on_accent, t->fill, text);
    readable("selected row, second text", t->on_dim, t->fill, text);
    readable("tab of the switcher", t->rest, t->card, text);
    readable("chosen tab of the switcher", chosen_text(t, true),
             color_over(t->card, chosen_color(t, true)), text);
    readable("selected text", t->text, color_over(t->card, t->select), text);
    Color toast = toast_color(t), ink = col_hex(0xf4f4f6);
    readable("message", ink, toast, text);
    readable("button of a message", ink, color_over(toast, col_a(ink, TOAST_HOT)), text);
    readable("ring of that button", color_fit(t->accent, &toast, 1, 3.1f), toast, 3);
}

/**
 * Check the bar and the sidebar at the top, in the middle and at the bottom of a window whose space
 * goes from its color to any other.
 * @param w (Win*)
 * @param text (f64)
 * @param icon (f64)
 * @return (void)
 */
static void check_blends(Win* w, f64 text, f64 icon) {
    Space* s = &app.prof.set.spaces.p[0];
    for (int k = 1; k < SPACE_COLORS; k++) {
        s->color2 = (u8)k;
        Theme t   = chrome_theme(w);
        CHECK(t.tall == w->h && theme_blends(&t));
        for (int i = 0; i < 3; i++) {
            Theme at = t;
            at.bg    = theme_ground(&t, w->h * (f32)i / 2);
            at.low   = i == 2 ? t.bg : t.low;
            check_bar(&at, text, icon);
        }
    }
    s->color2 = 0;
}

/**
 * Check the contrast of all pairs in both themes, all spaces, and all accent colors of macOS.
 * @param w (Win*)
 * @return (void)
 */
static void contrast(Win* w) {
    static const u32 accents[] = {0x0a6cff, 0x007aff, 0x0a84ff, 0xa550a7, 0xf74f9e, 0xff5257,
                                  0xf7821b, 0xffc600, 0x62ba46, 0x8c8c8c, 0xffffff, 0x000000};
    bool key = w->key, dark = w->dark;
    u8 was   = app.prof.set.spaces.p[0].color;
    w->space = 0;
    for (int more = 0; more < 2; more++) {
        app.more_contrast = more;
        lowest_text = lowest_icon = 21;
        npairs = nbad = 0;
        for (size_t n = 0; n < ARRAY_LEN(accents) * SPACE_COLORS * 4; n++) {
            app.accent                     = col_hex(accents[n / 4 / SPACE_COLORS]);
            app.prof.set.spaces.p[0].color = (u8)(n / 4 % SPACE_COLORS);
            w->dark                        = n & 1;
            w->key                         = n & 2;
            Theme bar = chrome_theme(w), card = ui_theme(w->dark, true, app.accent);
            check_bar(&bar, more ? 7 : 4.5, more ? 4.5 : 3);
            check_blends(w, more ? 7 : 4.5, more ? 4.5 : 3);
            check_card(&card, more ? 7 : 4.5, more ? 4.5 : 3);
        }
        printf("contrast%s: %d pairs, %d too low, text at least %.2f, icons at least %.2f\n",
               more ? " (increased)" : "", npairs, nbad, lowest_text, lowest_icon);
        CHECK(!nbad && npairs > 10000);
    }
    app.more_contrast              = false;
    app.accent                     = (Color){0};
    app.prof.set.spaces.p[0].color = was;
    w->key                         = key;
    w->dark                        = dark;
    CHECK(fabsf(color_contrast((Color){1, 1, 1, 1}, (Color){0, 0, 0, 1}) - 21) < .01f);
    Color fine = col_hex(0x222222), white = {1, 1, 1, 1};
    CHECK(color_fit(fine, &white, 1, 4.5f).r == fine.r);
}

/**
 * A long message has more lines in a small window, and stays over the pages with its button.
 * @param w (Win*)
 * @return (void)
 */
static void long_message(Win* w) {
    const char* text = "Passwords are not filled here: this form belongs to another site, or sends "
                       "them without encryption";
    win_toast(w, text, 0);
    settle(w);
    CHECK(w->g.toast.h == 38);
    win_resize(w, 420, 400, 2);
    win_toast(w, text, 1);
    settle(w);
    Rect a = w->g.area, r = w->g.toast, b = w->g.toast_act;
    CHECK(r.h > 38 && r.x >= a.x && r.y >= a.y && r.x + r.w <= a.x + a.w && r.y + r.h < a.y + a.h);
    CHECK(b.w > 0 && b.x > r.x && b.x + b.w <= r.x + r.w && b.y > r.y && b.y + b.h < r.y + r.h);
    w->toast.until = 0;
    win_resize(w, 1200, 800, 2);
    settle(w);
}

/**
 * Drive a window by the keyboard only.
 * @return (int)
 */
int main(void) {
    ScratchPath dir;
    if (!scratch_new(dir, "cbaccess"))
        return 1;
    bool busy;
    CHECK(app_init(dir, false, &busy));
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Home")), .color = 0});
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Work")), .color = 3});
    app_open_initial(NULL, 0);
    Win* w = app.wins.p[0];
    win_resize(w, 1200, 800, 2);
    long_message(w);
    regions(w);
    tab_list(w);
    long_list(w);
    long_names(w);
    moving(w);
    all_controls(w);
    site_card(w);
    hidden_side(w);
    tree(w);
    downloads(w);
    closing(w);
    actions(w);
    folder_keys(w);
    folder_scroll(w);
    switcher(w);
    with_tabs(w, 2);
    contrast(w);
    text_size(w);
    app_save_session();
    app_free();
    CHECK(app_init(dir, false, &busy) && app.prof.set.text == TEXT_SMALL);
    app.prof.set.text = TEXT_NORMAL;
    app_open_initial(NULL, 0);
    win_resize(app.wins.p[0], 1200, 800, 2);
    anything(app.wins.p[0]);
    app_free();
    scratch_free(dir);
    TEST_DONE();
}
