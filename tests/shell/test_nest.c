#define FAKE_ENGINE_NO_MAIN
#include "../scratch.h"
#include "rows.h"
#include "../../src/shell/access.h"
#include <limits.h>

/**
 * Make pinned tabs and folders as in "a(b(c)d)": what pins_are tells them to be. All are open.
 * @param w (Win*)
 * @param s (const char*)
 * @param t (Tab**) by letter, from a on
 * @param f (Folder**) in the order of their brackets
 * @return (void)
 */
static void plant(Win* w, const char* s, Tab** t, Folder** f) {
    Folder* in = NULL;
    int nf     = 0;
    start_over(w);
    for (; *s; s++)
        if (*s == '(') {
            char name[] = "F0";
            name[1]     = (char)('0' + nf);
            f[nf++] = in = folder_add(w, str_c(name), in, w->space, tabs_count(w, true), false);
        } else if (*s == ')')
            in = in->up;
        else {
            char url[] = "https://a.example/";
            url[8]     = *s;
            Tab* x     = win_open(w, str_c(url), false, -1);
            tabs_place(w, x, true, INT_MAX);
            x->folder   = in;
            t[*s - 'a'] = x;
        }
    folders_tidy(w);
    settle(w);
}

/**
 * Drag from one place to another in small steps.
 * @param w (Win*)
 * @param x0 (f32)
 * @param y0 (f32)
 * @param x (f32)
 * @param y (f32)
 * @param drop (bool) let go at the end
 * @return (void)
 */
static void drag_to(Win* w, f32 x0, f32 y0, f32 x, f32 y, bool drop) {
    int n = (int)((fabsf(y - y0) + fabsf(x - x0)) / 3) + 2;
    mouse(w, 'm', x0, y0, 0);
    mouse(w, 'd', x0, y0, 1);
    for (int i = 1; i <= n; i++) {
        f32 k = (f32)i / (f32)n;
        mouse(w, 'm', x0 + (x - x0) * k, y0 + (y - y0) * k, 0);
        win_frame(w, now_ms());
    }
    if (drop)
        mouse(w, 'u', x, y, 1);
    settle(w);
}

/**
 * Check how deep folders go, that none gets into itself, and how the rows are indented.
 * @param w (Win*)
 * @return (void)
 */
static void depth(Win* w) {
    Tab* t[26];
    Folder* f[40];
    plant(w, "((((((((((((((((a))))))))))))))))b(c)(())", t, f);
    CHECK(pins_are(w, "((((((((((((((((a))))))))))))))))b(c)(())") && sound(w));
    CHECK(f[15]->level == 15 && f[0]->n == 1 && f[0]->inside == 15);
    CHECK(!folder_nest(w, f[16], f[15]) && !folder_nest(w, f[17], f[14]));
    CHECK(folder_nest(w, f[16], f[14]) && f[16]->level == 15);
    for (int i = 0; i < 16; i++)
        CHECK(!folder_nest(w, f[0], f[i]) && !folder_nest(w, f[i], f[i]));
    CHECK(sound(w) && !f[0]->up);
    size_t n = w->folders.list.n;
    folder_new(w, t[0]);
    CHECK(w->folders.list.n == n);
    app.prof.set.side_w = 216;
    settle(w);
    CHECK(w->folders.indent >= 5 && t[0]->tx + t[0]->tw < 216 && t[0]->tw >= 100);
    for (int i = 1; i < 16; i++)
        CHECK(f[i]->x > f[i - 1]->x + 4 && f[i - 1]->end == f[0]->end);
    CHECK(t[0]->tx > f[15]->x && t[1]->tx == f[0]->x);
    folders_fold(w, NULL, true);
    settle(w);
    CHECK(pins_are(w, "()b()") && w->folders.indent == 14 && f[0]->share == 1 && !f[1]->share);
    win_select(w, tabs_find(w, t[0]));
    settle(w);
    CHECK(pins_are(w, "(a)b()") && t[0]->tx == f[0]->x + 14);
    app.prof.set.side_w = 240;
    folder_show(w, f[15]);
    settle(w);
    CHECK(!f[14]->shut && f[15]->shut && f[15]->share == 1);
}

/**
 * Check dragging tabs and folders into, out of and between folders at all levels.
 * @param w (Win*)
 * @return (void)
 */
static void dragging(Win* w) {
    Tab* t[26];
    Folder* f[8];
    plant(w, "a(b(cd)e)f(g)", t, f);
    drag(w, mid(t[0]), mid(t[2]));
    CHECK(pins_are(w, "(b(cad)e)f(g)"));
    drag(w, mid(t[0]), mid(t[5]));
    CHECK(pins_are(w, "(b(cd)e)fa(g)"));

    plant(w, "a(b(cd)e)f(g)", t, f);
    drag(w, head(f[2]), mid(t[3]));
    CHECK(f[2]->up == f[1] && f[2]->level == 2 && t[6]->folder == f[2] && sound(w));
    drag(w, head(f[1]), mid(t[0]) - 14);
    CHECK(!f[1]->up && f[2]->up == f[1] && f[1]->y < t[0]->ty && sound(w));

    plant(w, "a(b(cd)e)f(g)", t, f);
    drag(w, head(f[0]), mid(t[4]));
    CHECK(!f[0]->up && f[1]->up == f[0] && sound(w));

    plant(w, "a(b(c))d", t, f);
    drag_to(w, 100, mid(t[0]), 100, mid(t[2]) + 6, true);
    CHECK(pins_are(w, "(b(ca))d"));
    drag_to(w, 100, mid(t[0]), 100 - 10 - 15, mid(t[0]), true);
    CHECK(pins_are(w, "(b(c)a)d"));
    drag_to(w, 100, mid(t[0]), 100 - 10 - 15, mid(t[0]), true);
    CHECK(pins_are(w, "(b(c))ad"));
    drag_to(w, 60, mid(t[0]), 60 + 10 + 2 * 14 + 2, mid(t[0]), true);
    CHECK(pins_are(w, "(b(ca))d"));
    drag_to(w, 100, mid(t[0]), 100, mid(t[0]) + 12, true);
    CHECK(pins_are(w, "(b(c))ad"));
}

/**
 * Check dropping on closed folders, which open when something is held over them.
 * @param w (Win*)
 * @return (void)
 */
static void onto(Win* w) {
    Tab* t[26];
    Folder* f[8];
    plant(w, "a(b)(c(d))", t, f);
    folder_toggle(w, folder_index(w, f[0]));
    folder_toggle(w, folder_index(w, f[2]));
    settle(w);
    drag(w, mid(t[0]), head(f[0]) + 2);
    CHECK(t[0]->folder == f[0] && f[0]->shut && f[0]->n == 2);
    drag_to(w, 100, head(f[1]), 100, head(f[0]) + 2, false);
    CHECK(w->folders.into == f[0] && folder_dragged(w) == f[1]);
    w->folders.open_at = 1;
    app_pump(1);
    settle(w);
    CHECK(!f[0]->shut);
    f32 y = mid(t[1]);
    mouse(w, 'm', 100, y, 0);
    mouse(w, 'u', 100, y, 1);
    settle(w);
    CHECK(f[1]->up == f[0] && f[2]->up == f[1] && f[2]->shut && f[0]->inside == 2 && sound(w));
    drag_to(w, 100, mid(t[0]), 100, head(f[2]) + 2, true);
    CHECK(t[0]->folder == f[2] && f[2]->n == 2);
}

/**
 * Check that a tab or a folder goes through every place by keyboard, and back the same way.
 * @param w (Win*)
 * @return (void)
 */
static void by_keyboard(Win* w) {
    static const char* const tab[]   = {"ab(c(d)())e", "b a(c(d)())e", "b(ac(d)())e", "b(ca(d)())e",
                                        "b(c(ad)())e", "b(c(da)())e",  "b(c(d)a())e", "b(c(d)(a))e",
                                        "b(c(d)()a)e", "b(c(d)())a e", "b(c(d)())ea"};
    static const char* const head_[] = {"(a)b(c(d))e", "b(a)(c(d))e", "b((a)c(d))e",
                                        "b(c(a)(d))e", "b(c((a)d))e", "b(c(d(a)))e",
                                        "b(c(d)(a))e", "b(c(d))(a)e", "b(c(d))e(a)"};
    Tab* t[26];
    Folder* f[8];
    for (int k = 0; k < 2; k++) {
        const char* const* want = k ? head_ : tab;
        int n                   = k ? (int)ARRAY_LEN(head_) : (int)ARRAY_LEN(tab);
        plant(w, want[0], t, f);
        for (int i = 1; i < 2 * n - 1; i++) {
            int at = i < n ? i : 2 * n - 2 - i;
            char s[40];
            size_t len = 0;
            for (const char* p = want[at]; *p; p++)
                if (*p != ' ')
                    s[len++] = *p;
            s[len] = 0;
            HitId h =
                k ? (HitId){H_FOLDER, folder_index(w, f[0])} : (HitId){H_TAB, tabs_find(w, t[0])};
            CHECK(access_can_move(w, h, i < n ? 1 : -1));
            access_move(w, h, i < n ? 1 : -1);
            settle(w);
            CHECK(pins_are(w, s) && sound(w));
        }
    }
    CHECK(!access_can_move(w, (HitId){H_FOLDER, folder_index(w, f[0])}, -1));
    plant(w, "a((b)c)d", t, f);
    folders_fold(w, NULL, true);
    win_select(w, tabs_find(w, t[1]));
    settle(w);
    CHECK(pins_are(w, "a(b)d"));
    access_enter(w, (HitId){H_TAB, w->active});
    win_edit(w, "moveLeft");
    CHECK(access_at(w).kind == H_FOLDER && w->folders.list.p[access_at(w).i] == f[0]);
    win_edit(w, "moveRight");
    settle(w);
    CHECK(!f[0]->shut && f[1]->shut);
    win_edit(w, "moveRight");
    CHECK(w->folders.list.p[access_at(w).i] == f[1]);
    win_edit(w, "moveLeft");
    CHECK(w->folders.list.p[access_at(w).i] == f[0]);
    folder_toggle(w, folder_index(w, f[1]));
    access_enter(w, (HitId){H_FOLDER, folder_index(w, f[1])});
    folder_toggle(w, folder_index(w, f[0]));
    CHECK(access_at(w).kind == H_FOLDER && w->folders.list.p[access_at(w).i] == f[0]);
    Buf b = {0};
    ax_name(w, (HitId){H_FOLDER, folder_index(w, f[1])}, &b);
    ax_name(w, (HitId){H_TAB, tabs_find(w, t[1])}, &b);
    CHECK(str_find(buf_str(&b), S("F1, open folder, 1 tab, level 2")) >= 0);
    CHECK(str_find(buf_str(&b), S(", in F1, level 3")) >= 0);
    CHECK(ax_depth(w, (HitId){H_TAB, tabs_find(w, t[1])}) == 2);
    buf_free(&b);
}

/**
 * Check taking folders apart, moving them out and to another space, and the commands for all.
 * @param w (Win*)
 * @return (void)
 */
static void apart(Win* w) {
    Tab* t[26];
    Folder* f[8];
    bool ck;
    plant(w, "a(b(c(d))e)f", t, f);
    folder_remove(w, folder_index(w, f[1]));
    CHECK(pins_are(w, "a(bc(d)e)f") && f[2]->up == f[0] && sound(w));
    folder_nest(w, f[2], NULL);
    settle(w);
    CHECK(pins_are(w, "a(bce)(d)f"));
    folder_take_out(w, t[1]);
    settle(w);
    CHECK(pins_are(w, "a(ce)b(d)f"));

    plant(w, "a(b(c(d))e)f", t, f);
    CHECK(win_command_enabled(w, CMD_FOLDERS_SHUT, &ck) &&
          !win_command_enabled(w, CMD_FOLDERS_OPEN, &ck));
    win_command(w, CMD_FOLDERS_SHUT);
    CHECK(f[0]->shut && f[1]->shut && f[2]->shut);
    CHECK(win_command_enabled(w, CMD_FOLDERS_OPEN, &ck));
    folder_toggle(w, folder_index(w, f[0]));
    folders_fold(w, f[1], false);
    CHECK(!f[1]->shut && !f[2]->shut);
    win_select(w, tabs_find(w, t[3]));
    win_command(w, CMD_FOLDER_OUT);
    settle(w);
    CHECK(pins_are(w, "a(b(c()d)e)f") && t[3]->folder == f[1]);

    while (space_count() < 2)
        vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Space")), .color = 1});
    folder_to_space(w, f[1], 1);
    settle(w);
    CHECK(w->space == 1 && pins_are(w, "(c()d)") && f[2]->up == f[1] && f[2]->space == 1);
    space_select(w, 0);
    CHECK(!f[1]->up && sound(w));
    CHECK(folder_nest(w, f[1], f[0]) && f[1]->space == 0 && f[2]->space == 0);
    settle(w);
    CHECK(pins_are(w, "a(be(c()d))f"));
    folder_to_space(w, f[0], 1);
    folders_merge(w, 0);
    for (size_t i = 0; i < w->tabs.n; i++)
        CHECK(!w->tabs.p[i]->space);
    settle(w);
    CHECK(pins_are(w, "af(be(c()d))") && sound(w));
}

/**
 * Type into the command bar and choose the row with a title.
 * @param w (Win*)
 * @param text (const char*)
 * @param title (const char*)
 * @return (bool) false when it is not offered
 */
static bool pick(Win* w, const char* text, const char* title) {
    win_edit(w, "selectAll");
    win_insert_text(w, str_c(text));
    for (int i = 0; i < w->omni.n; i++)
        if (!strcmp(w->omni.s[i].title, title)) {
            win_edit(w, "moveUp");
            CHECK(str_find(buf_str(&win_field(w)->text), S("folder:")) < 0);
            bar_run(w, i, false);
            settle(w);
            return true;
        }
    return false;
}

/**
 * Check finding folders by name in the command bar, to go there or to put something in.
 * @param w (Win*)
 * @return (void)
 */
static void command_bar(Win* w) {
    Tab* t[26];
    Folder* f[8];
    plant(w, "a(b(c)(d))e", t, f);
    set_z(&f[0]->name, S("Trips"));
    set_z(&f[1]->name, S("Norway by train"));
    set_z(&f[2]->name, S("Kyoto"));
    folders_fold(w, NULL, true);
    win_select(w, tabs_find(w, t[0]));
    bar_open(w, BAR_NEW_TAB);
    CHECK(pick(w, "norw", "Norway by train"));
    CHECK(!f[0]->shut && !f[1]->shut && f[2]->shut && win_base(w) == t[0]);
    CHECK(access_at(w).kind == H_FOLDER && w->folders.list.p[access_at(w).i] == f[1]);

    win_select(w, tabs_find(w, t[0]));
    win_command(w, CMD_FOLDER_MOVE);
    CHECK(w->bar == BAR_FOLDER && w->omni.n == 3);
    chrome_layout(w);
    Buf b = {0};
    ax_name(w, (HitId){H_SUG, 1}, &b);
    CHECK_STR(buf_str(&b), S("Norway by train, folder in Trips, move there"));
    buf_free(&b);
    CHECK(pick(w, "kyo", "Kyoto") && t[0]->folder == f[2] && w->focus == FOCUS_PAGE);
    folder_ask(w, (HitId){H_FOLDER, folder_index(w, f[1])});
    for (int i = 0; i < w->omni.n; i++)
        CHECK(w->omni.s[i].tab != f[0]->id && w->omni.s[i].tab != f[1]->id);
    CHECK(pick(w, "kyoto", "Kyoto") && f[1]->up == f[2] && sound(w));
    folder_ask(w, (HitId){H_FOLDER, folder_index(w, f[1])});
    CHECK(pick(w, "", "Take Out of All Folders") && !f[1]->up && sound(w));
    win_command(w, CMD_FOLDER_MOVE);
    CHECK(pick(w, "Later", "New Folder \xE2\x80\x9CLater\xE2\x80\x9D"));
    CHECK(t[0]->folder && !strcmp(t[0]->folder->name, "Later") && w->folders.list.n == 4);
    CHECK(sound(w));
    win_command(w, CMD_FOLDER_MOVE);
    CHECK(!pick(w, "nothing like it", "Kyoto"));
    win_edit(w, "cancelOperation");
    win_focus(w, FOCUS_PAGE);
    folder_ask(w, (HitId){H_FOLDER, folder_index(w, f[1])});
    folder_remove(w, folder_index(w, f[1]));
    CHECK(pick(w, "kyoto", "Kyoto") && sound(w));
}

/**
 * Check deleting a folder with all that is in it, and bringing it back.
 * @param w (Win*)
 * @return (void)
 */
static void deleting(Win* w) {
    Tab* t[26];
    Folder* f[8];
    const char* all = "a(b(c)()d(e))f";
    plant(w, all, t, f);
    win_select(w, tabs_find(w, t[2]));
    folder_toggle(w, folder_index(w, f[3]));
    settle(w);
    folder_delete(w, folder_index(w, f[1]));
    settle(w);
    CHECK(pins_are(w, "a(b()d())f") && sound(w) && vec_last(&app.closed).folder);
    toast_undo(w);
    settle(w);
    CHECK(pins_are(w, "a(b(c)()d())f") && sound(w) && !vec_last(&app.closed).folder);

    folder_delete(w, folder_index(w, f[0]));
    settle(w);
    CHECK(pins_are(w, "af") && !w->folders.list.n && sound(w));
    win_command(w, CMD_REOPEN);
    settle(w);
    CHECK(pins_are(w, "a(b(c)()d())f") && w->folders.list.n == 4 && sound(w));
    CHECK(!strcmp(w->folders.list.p[3]->name, "F3") && w->folders.list.p[3]->n == 1);
    app_pump(1);

    plant(w, "(a)", t, f);
    for (int i = (int)w->tabs.n; i-- > 0;)
        if (!w->tabs.p[i]->pinned)
            win_close_tab(w, i);
    CHECK(w->tabs.n == 1);
    folder_delete(w, 0);
    settle(w);
    CHECK(w->tabs.n == 1 && !w->closing && !w->tabs.p[0]->pinned && sound(w));
    toast_undo(w);
    settle(w);
    CHECK(pins_are(w, "(a)"));
    plant(w, "a((b)c)", t, f);
    folder_delete(w, folder_index(w, f[1]));
    folder_remove(w, folder_index(w, f[0]));
    toast_undo(w);
    settle(w);
    CHECK(w->folders.list.n == 1 && w->folders.list.p[0]->n == 1 && sound(w));
    for (int i = 0; i < CLOSED_MAX + 10; i++) {
        plant(w, "(a)", t, f);
        folder_delete(w, 0);
    }
    CHECK(app.closed.n >= CLOSED_MAX);
}

/**
 * Check that a folder and a tab that were closed in turn come back in turn, each with its history.
 * @param w (Win*)
 * @return (void)
 */
static void histories(Win* w) {
    Tab* t[26];
    Folder* f[8];
    plant(w, "(a)b", t, f);
    for (int i = 0; i < 2; i++) {
        win_select(w, tabs_find(w, t[i]));
        win_navigate(w, S("https://second.example/"));
        app_pump(1);
        CHECK(t[i]->page && t[i]->page->hist.n > 1);
    }
    const size_t of_a = t[0]->page->hist.n, of_b = t[1]->page->hist.n;
    folder_delete(w, 0);
    win_close_tab(w, tabs_find(w, t[1]));
    CHECK(vec_last(&app.closed).past.trail.n == of_b && !vec_last(&app.closed).folder);
    win_command(w, CMD_REOPEN);
    CHECK(win_tab(w)->page && win_tab(w)->page->hist.n >= of_b && vec_last(&app.closed).folder);
    win_command(w, CMD_REOPEN);
    settle(w);
    CHECK(w->folders.list.n == 1 && sound(w));
    for (size_t i = 0; i < w->tabs.n; i++) {
        PageStop s[8];
        int at;
        Tab* x = w->tabs.p[i];
        if (x->folder)
            CHECK((x->memo ? page_state_trail(x->memo, s, 8, &at)
                           : page_trail(x->page, s, 8, &at)) >= (int)of_a);
    }
}

/**
 * Move two fingers sideways over the sidebar.
 * @param w (Win*)
 * @param dx (f32) in each step
 * @param n (int) steps
 * @param wait (int) ms before they are lifted
 * @return (void)
 */
static void fingers(Win* w, f32 dx, int n, int wait) {
    for (int i = 0; i < n; i++) {
        win_fingers(w, 100, 300, dx, 0, (Mods){0}, i ? WHEEL_MOVE : WHEEL_BEGIN);
        win_frame(w, now_ms());
        os_sleep(4);
    }
    os_sleep(wait);
    win_fingers(w, 100, 300, 0, 0, (Mods){0}, WHEEL_END);
}

/**
 * Let a glide come to its end, and check that the lists never jump.
 * @param w (Win*)
 * @return (void)
 */
static void glide(Win* w) {
    f32 was = w->swipe.x;
    for (int i = 0; i < 200 && w->swipe.state; i++) {
        os_sleep(4);
        win_frame(w, now_ms());
        CHECK(!w->swipe.state || fabsf(w->swipe.x - was) < 120);
        was = w->swipe.x;
        app_pump(1);
    }
    CHECK(!w->swipe.state && !w->swipe.pic[0] && !w->swipe.pic[1] && !w->swipe.pic[2]);
}

/**
 * Check fingers that come back before the lists are at rest, that turn to scrolling, and that go
 * further than there is to go.
 * @param w (Win*) in the first of three spaces
 * @return (void)
 */
static void catching(Win* w) {
    f32 wide = w->g.side.w;
    fingers(w, 9, 5, 0);
    f32 left = w->swipe.x - w->swipe.goal;
    CHECK(left < -9 && w->swipe.goal == wide);
    win_fingers(w, 100, 300, 0, 0, (Mods){0}, WHEEL_BEGIN);
    CHECK(w->space == 1 && w->swipe.x == left && w->swipe.pic[0]);
    win_fingers(w, 100, 300, 9, 0, (Mods){0}, WHEEL_MOVE);
    CHECK(fabsf(w->swipe.x - left - 9) < .1f);
    for (int i = 0; i < 4; i++) {
        os_sleep(4);
        win_fingers(w, 100, 300, 9, 0, (Mods){0}, WHEEL_MOVE);
    }
    win_fingers(w, 100, 300, 0, 0, (Mods){0}, WHEEL_END);
    CHECK(w->space == 1 && w->swipe.goal == wide && w->swipe.pic[2]);
    win_command(w, CMD_SPACE_NEXT);
    CHECK(w->space == 0 && space_count() == 3);
    win_fingers(w, 100, 300, 1, 0, (Mods){0}, WHEEL_BEGIN);
    win_fingers(w, 100, 300, 0, 30, (Mods){0}, WHEEL_MOVE);
    CHECK(w->swipe.goal == 0 && w->swipe.along != 2);
    glide(w);
    fingers(w, 9, 5, 0);
    win_fingers(w, 100, 300, 0, 3, (Mods){0}, WHEEL_BEGIN);
    CHECK(w->space == 1 && w->swipe.goal == 0);
    glide(w);
    CHECK(w->space == 1);
    space_select(w, 0);
    win_fingers(w, 100, 300, 60, 0, (Mods){0}, WHEEL_BEGIN);
    for (int i = 0; i < 9; i++)
        win_fingers(w, 100, 300, 100, 0, (Mods){0}, WHEEL_MOVE);
    CHECK(w->swipe.x == wide);
    win_fingers(w, 100, 300, -50, 0, (Mods){0}, WHEEL_MOVE);
    CHECK(w->swipe.x == wide - 50);
    swipe_drop(w);
}

/**
 * Check that swiping between spaces follows the fingers and ends where it should.
 * @param w (Win*)
 * @return (void)
 */
static void swiping(Win* w) {
    Tab* t[26];
    Folder* f[8];
    bool still        = app.reduce_motion;
    app.reduce_motion = false;
    while (space_count() < 3)
        vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Space")), .color = 1});
    space_select(w, 1);
    win_open(w, S("https://o.example/"), true, -1);
    space_select(w, 0);
    plant(w, "a(b(c))d", t, f);
    Tab* first = win_base(w);
    f32 wide   = w->g.side.w;
    win_fingers(w, 100, 300, 5, 1, (Mods){0}, WHEEL_BEGIN);
    CHECK(w->swipe.x == 5 && w->space == 0 && win_wants_frame(w));
    win_fingers(w, 100, 300, 30, 0, (Mods){0}, WHEEL_MOVE);
    int to;
    CHECK(w->swipe.x == 35 && swipe_share(w, &to) == 35 / wide && to == 1);
    CHECK(w->swipe.pic[1] && w->swipe.pic[2] && !w->swipe.pic[0] && win_base(w) == first);
    CHECK(pins_are(w, "a(b(c))d") && sound(w));
    win_fingers(w, 100, 300, -20, 0, (Mods){0}, WHEEL_MOVE);
    CHECK(w->swipe.x == 15);
    os_sleep(80);
    win_fingers(w, 100, 300, 0, 0, (Mods){0}, WHEEL_END);
    CHECK(!win_wants_frame(w) || w->swipe.goal == 0);
    glide(w);
    CHECK(w->space == 0);
    fingers(w, 12, 12, 80);
    glide(w);
    CHECK(w->space == 1 && win_base(w)->space == 1);
    fingers(w, -9, 5, 0);
    CHECK(w->space == 1 && fabsf(w->swipe.x) < wide / 2);
    glide(w);
    CHECK(w->space == 0 && win_base(w) == first);
    win_fingers(w, 100, 300, -40, 0, (Mods){0}, WHEEL_COAST);
    CHECK(!w->swipe.state);
    fingers(w, -20, 20, 0);
    CHECK(fabsf(w->swipe.x) > 10 && fabsf(w->swipe.x) < wide / 3);
    glide(w);
    CHECK(w->space == 0);
    catching(w);
    os_sleep(200);
    for (int i = 0; i < 3; i++)
        win_wheel(w, 100, 300, 30, 0, (Mods){0});
    glide(w);
    CHECK(w->space == 1);
    os_sleep(200);
    win_wheel(w, 100, 300, 30, 0, (Mods){0});
    os_sleep(100);
    app_pump(1);
    glide(w);
    CHECK(w->space == 1);
    space_select(w, 0);
    app.reduce_motion = still;
}

/**
 * Write a session file into a profile and open it.
 * @param dir (const char*)
 * @param text (const char*) NULL: the file that is there
 * @return (Win*) the first window
 */
static Win* reopen(const char* dir, const char* text) {
    char path[100];
    bool busy;
    app_free();
    snprintf(path, sizeof path, "%s/session", dir);
    FILE* f = text ? fopen(path, "w") : NULL;
    if (f) {
        fputs(text, f);
        fclose(f);
    }
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    win_resize(app.wins.p[0], 1200, 800, 2);
    settle(app.wins.p[0]);
    return app.wins.p[0];
}

/**
 * Return a file as text without the lines that begin with a word, as an older version reads it.
 * @param dir (const char*)
 * @param word (const char*) with the tab after it
 * @param out (Buf*)
 * @return (int) how many lines were left out
 */
static int without(const char* dir, const char* word, Buf* out) {
    char path[100], line[4096];
    int n = 0;
    snprintf(path, sizeof path, "%s/session", dir);
    FILE* f = fopen(path, "r");
    while (f && fgets(line, sizeof line, f))
        if (strncmp(line, word, strlen(word)))
            buf_puts(out, str_c(line));
        else
            n++;
    if (f)
        fclose(f);
    buf_putc(out, 0);
    return n;
}

/**
 * Check that the tree comes back after a restart, that an older version still has all tabs in
 * their folders, and that damaged lines do no harm.
 * @param w (Win*)
 * @param dir (const char*) the profile, which is open
 * @return (Win*) a window of the last session
 */
static Win* sessions(Win* w, const char* dir) {
    Tab* t[26];
    Folder* f[8];
    const char* all = "a(b(c)()d(e(f)))g";
    plant(w, all, t, f);
    folder_toggle(w, folder_index(w, f[1]));
    app_save_session();
    w = reopen(dir, NULL);
    CHECK(w->folders.list.n == 5 && w->folders.list.p[1]->shut);
    folder_toggle(w, 1);
    settle(w);
    CHECK(pins_are(w, all) && sound(w));
    app_save_session();
    Buf old = {0};
    CHECK(without(dir, "up\t", &old) == 4);
    w = reopen(dir, old.p);
    CHECK(pins_are(w, "a(bd)(c)()(e)(f)g") && sound(w) && w->folders.list.n == 5);
    for (size_t i = 0; i < w->tabs.n; i++)
        CHECK((w->tabs.p[i]->folder != NULL) ==
              (w->tabs.p[i]->pinned && !strchr("ag", w->tabs.p[i]->url[8])));
    buf_free(&old);
    w = reopen(dir, "w\t0\t0\t1200\t800\t0\nspace\t0\nup\t1\n"
                    "folder\t0\t0\t0\tself\nup\t1\nfolder\t0\t0\t0\tlater\nup\t3\n"
                    "folder\t0\t0\t0\tin\nup\t2\nup\t-1\nup\t2\n"
                    "folder\t0\t0\t0\tfar\nup\t99999999999\nfolder\t0\t0\t0\tx\nup\tx\n"
                    "folder\t1\t0\t0\telsewhere\nup\t1\n"
                    "t\thttps://a.example/\tA\n+\t1\t0\t-1\t0\t\nin\t3\nup\t1\n");
    CHECK(w->folders.list.n == 6 && w->tabs.p[0]->folder && sound(w));
    int nested = 0;
    for (size_t i = 0; i < w->folders.list.n; i++)
        nested += w->folders.list.p[i]->up != NULL;
    CHECK(w->tabs.p[0]->folder->up && nested >= 1 && nested <= 2);
    Buf deep = {0};
    buf_puts(&deep, S("w\t0\t0\t1200\t800\t0\nspace\t0\n"));
    for (int i = 1; i < 300; i++)
        buf_printf(&deep, "folder\t0\t0\t0\tD%d\nup\t%d\n", i, i - 1);
    buf_puts(&deep, S("t\thttps://a.example/\tA\n+\t1\t0\t-1\t0\t\nin\t299\n"));
    buf_putc(&deep, 0);
    w = reopen(dir, deep.p);
    CHECK(w->folders.list.n == 299 && w->tabs.p[0]->folder && sound(w));
    for (size_t i = 0; i < w->folders.list.n; i++)
        CHECK(w->folders.list.p[i]->level < FOLDER_DEPTH);
    buf_free(&deep);
    return w;
}

/**
 * Check that pinned tabs and folders outlive the window they are in: they go to the one that is
 * left or wait for the next one, also over a restart.
 * @param w (Win*)
 * @param dir (const char*) the profile, which is open
 * @return (Win*) a window of the last session
 */
static Win* outliving(Win* w, const char* dir) {
    Tab* t[26];
    Folder* f[8];
    const char* all = "a(b(c)()d(e))f";
    plant(w, all, t, f);
    win_command(w, CMD_CLOSE_WINDOW);
    CHECK(!app.wins.n && app.kept.n == 1);
    app_save_session();
    app_save_session();
    CHECK(app.kept.p[0].tabs.n == 6);
    app_pump(1);
    win_command(NULL, CMD_NEW_WINDOW);
    w = app.wins.p[0];
    win_resize(w, 1200, 800, 2);
    settle(w);
    CHECK(app.wins.n == 1 && !app.kept.n && pins_are(w, all) && sound(w));
    CHECK(pages_is_new_tab(str_c(win_base(w)->url)) && w->tabs.n == 7);

    win_command(w, CMD_CLOSE_WINDOW);
    w = reopen(dir, NULL);
    CHECK(app.wins.n == 1 && pins_are(w, all) && sound(w) && w->tabs.n == 7);
    CHECK(pages_is_new_tab(str_c(win_base(w)->url)));

    Win* other = win_new(NULL, true);
    win_resize(other, 1200, 800, 2);
    tab_pin(win_open(other, S("https://z.example/"), true, -1), true);
    folder_new(other, NULL);
    win_command(w, CMD_CLOSE_WINDOW);
    settle(other);
    CHECK(app.wins.n == 1 && pins_are(other, "z()a(b(c)()d(e))f") && sound(other));
    CHECK(other->toast.text && !app.kept.n);
    app_pump(1);

    app_save_session();
    app.prof.set.restore = false;
    profile_save_settings(&app.prof);
    w = reopen(dir, NULL);
    CHECK(app.wins.n == 1 && pins_are(w, "z()a(b(c)()d(e))f") && w->tabs.n == 8 && sound(w));
    app.prof.set.restore = true;
    profile_save_settings(&app.prof);

    start_over(w);
    folder_new(w, NULL);
    CHECK(w->tabs.n == 1);
    folder_delete(w, 0);
    win_command(w, CMD_CLOSE_WINDOW);
    CHECK(!app.wins.n && !app.kept.n);
    win_command(NULL, CMD_REOPEN);
    CHECK(app.wins.n == 1);
    w = app.wins.p[0];
    win_resize(w, 1200, 800, 2);
    settle(w);
    CHECK(pins_are(w, "()") && w->tabs.n == 1 && win_base(w)->page && sound(w));
    folder_delete(w, 0);
    tab_pin(win_base(w), true);
    win_close_tab(w, 0);
    CHECK(!app.wins.n && !app.kept.n);
    app_pump(1);
    win_command(NULL, CMD_NEW_WINDOW);
    w = app.wins.p[0];
    win_resize(w, 1200, 800, 2);
    return w;
}

/**
 * Check that a drag keeps to its tab while the keyboard moves the rows, and that a swipe ends when
 * another space is shown.
 * @param w (Win*)
 * @return (void)
 */
static void at_once(Win* w) {
    Tab* t[26];
    Folder* f[8];
    plant(w, "a(b(c))def", t, f);
    drag_to(w, 100, mid(t[4]), 100, mid(t[4]) + 9, false);
    access_move(w, (HitId){H_TAB, tabs_find(w, t[0])}, 1);
    CHECK(w->drag.on && w->drag.tab == t[4]);
    folder_delete(w, folder_index(w, f[1]));
    mouse(w, 'u', 100, 300, 1);
    drag_to(w, 100, mid(t[4]), 100, mid(t[4]) + 9, false);
    win_command(w, CMD_REOPEN);
    CHECK(!w->drag.on || w->drag.tab == t[4]);
    mouse(w, 'u', 100, 300, 1);
    settle(w);
    CHECK(w->folders.list.n == 2 && sound(w));
    folder_rename(w, f[0]);
    folder_delete(w, w->folders.list.p[0] == f[0]);
    win_insert_text(w, S("Named"));
    CHECK(folder_renaming(w) == f[0] && !strcmp(f[0]->name, "Named"));
    win_focus(w, FOCUS_PAGE);
    space_select(w, 1);
    int there = w->active;
    space_select(w, 0);
    win_fingers(w, 100, 300, 9, 0, (Mods){0}, WHEEL_BEGIN);
    CHECK(w->swipe.state);
    win_select(w, there);
    CHECK(w->space == 1 && !w->swipe.state);
    win_fingers(w, 100, 300, 9, 0, (Mods){0}, WHEEL_MOVE);
    win_fingers(w, 100, 300, 0, 0, (Mods){0}, WHEEL_END);
    swipe_drop(w);
    space_select(w, 0);
}

static bool g_closed;

/**
 * Count the tabs of all windows.
 * @return (size_t)
 */
static size_t all_tabs(void) {
    size_t n = 0;
    for (size_t i = 0; i < app.wins.n; i++)
        n += app.wins.p[i]->tabs.n - (size_t)favs_count(app.wins.p[i], false);
    return n;
}

/**
 * Count the pinned tabs and the folders of a window.
 * @param w (const Win*)
 * @return (size_t)
 */
static size_t pinned_in(const Win* w) {
    size_t n = w->folders.list.n;
    for (size_t i = 0; i < w->tabs.n; i++)
        n += !w->tabs.p[i]->fav && w->tabs.p[i]->home;
    return n;
}

/**
 * Do one random thing to a folder.
 * @param w (Win*)
 * @param f (Folder*)
 * @param t (Tab*)
 * @param r (int) below 8
 * @return (void)
 */
static void shake_folder(Win* w, Folder* f, Tab* t, int r) {
    int i = folder_index(w, f);
    if (r < 2)
        folder_nest(w, f,
                    rand() % 5 ? w->folders.list.p[(size_t)rand() % w->folders.list.n] : NULL);
    else if (r == 2 && t->space == f->space)
        folder_put(w, f, t);
    else if (r == 3 && rand() % 3 == 0) {
        g_closed = true;
        folder_delete(w, i);
    } else if (r == 4)
        folder_toggle(w, i);
    else if (r == 5 && w->folders.list.n > 40)
        folder_remove(w, i);
    else if (r == 6)
        folder_to_space(w, f, rand() % space_count());
    else if (r == 7 && f->space == w->space)
        access_move(w, (HitId){H_FOLDER, i}, rand() % 2 ? 1 : -1);
}

/**
 * Choose at random what the command bar offers for a tab or a folder that is to be moved.
 * @param w (Win*)
 * @param t (Tab*)
 * @return (void)
 */
static void shake_bar(Win* w, Tab* t) {
    size_t n = w->folders.list.n;
    folder_ask(w, n && rand() % 2 ? (HitId){H_FOLDER, (int)((size_t)rand() % n)}
                                  : (HitId){H_TAB, tabs_find(w, t)});
    if (rand() % 2)
        win_insert_text(w, S("New F"));
    if (rand() % 4)
        bar_run(w, w->omni.n ? rand() % w->omni.n : -1, false);
}

/**
 * Close the second window, whose pinned tabs and folders come here then, bring back there what was
 * deleted here, or delete a folder of it.
 * @param w (Win*)
 * @return (void)
 */
static void shake_other(Win* w) {
    Win* other = app.wins.p[1];
    if (rand() % 3 == 0) {
        size_t pins = 0, now = 0;
        for (size_t i = 0; i < app.wins.n; i++)
            pins += pinned_in(app.wins.p[i]);
        g_closed = true;
        win_command(other, CMD_CLOSE_WINDOW);
        for (size_t i = 0; i < app.wins.n; i++)
            now += pinned_in(app.wins.p[i]);
        CHECK(now == pins);
        return;
    }
    if (rand() % 2)
        win_command(other, CMD_REOPEN);
    else if (other->folders.list.n) {
        g_closed = true;
        folder_delete(other, 0);
    }
    CHECK(sound(other));
}

/**
 * Do one random thing around folders: swiping, splitting, closing, a second window.
 * @param w (Win*)
 * @param t (Tab*)
 * @param r (int) below 10
 * @return (void)
 */
static void shake_more(Win* w, Tab* t, int r) {
    if (r == 0)
        win_fingers(w, 100, 300, (f32)(rand() % 200 - 100), (f32)(rand() % 40 - 20), (Mods){0},
                    (WheelPhase)(rand() % (WHEEL_COAST + 1)));
    else if (r == 1 && w->tabs.n > 20) {
        g_closed = true;
        win_close_tab(w, tabs_find(w, t));
    } else if (r == 2 && t->space == w->space)
        split_add(w, win_base(w), t, (PaneEdge)(rand() % 4), rand() % 2);
    else if (r == 3)
        split_end(t);
    else if (r == 4)
        tab_pin(t, !t->pinned);
    else if (r == 5)
        shake_bar(w, t);
    else if (r == 6)
        win_resize(w, (f32)(300 + rand() % 1200), (f32)(150 + rand() % 800), 2);
    else if (r == 7 && t->space == w->space && !w->swipe.state)
        folder_choice(w, t, 100 + rand() % 12);
    else if (r == 8 && w->tabs.n > 20 && app.wins.n < 4)
        win_command(w, CMD_MOVE_TAB_WINDOW);
    else if (r == 9 && app.wins.n > 1)
        shake_other(w);
}

/**
 * Do one random thing to the tree.
 * @param w (Win*)
 * @return (void)
 */
static void shake(Win* w) {
    size_t n = w->folders.list.n;
    Tab* t   = w->tabs.p[(size_t)rand() % w->tabs.n];
    int r    = rand() % 23;
    if (r < 8 && n)
        shake_folder(w, w->folders.list.p[(size_t)rand() % n], t, r);
    else if (r == 8 && n < 60)
        folder_new(w, t->space == w->space && rand() % 2 ? t : NULL);
    else if (r == 9)
        win_command(w, rand() % 3 ? CMD_REOPEN : CMD_FOLDERS_OPEN);
    else if (r == 10 && t->space == w->space)
        access_move(w, (HitId){H_TAB, tabs_find(w, t)}, rand() % 2 ? 1 : -1);
    else if (r == 11 && w->tabs.n < 60)
        tab_pin(win_open(w, S("https://r.example/"), rand() % 2, -1), true);
    else if (r == 12)
        space_select(w, rand() % space_count());
    else if (r > 12)
        shake_more(w, t, r - 13);
}

/**
 * Tell whether the folders of a window form a tree that is not too deep.
 * @param w (Win*)
 * @return (bool)
 */
static bool is_tree(Win* w) {
    for (size_t i = 0; i < w->folders.list.n; i++) {
        int n = 0;
        for (const Folder* f = w->folders.list.p[i]; f; f = f->up)
            if (++n > FOLDER_DEPTH || f->space != w->folders.list.p[i]->space ||
                folder_index(w, f) < 0)
                return false;
    }
    return true;
}

/**
 * Check that a session file with bytes changed or cut off anywhere gives a sound tree, which can be
 * saved again.
 * @param w (Win*)
 * @param dir (const char*) the profile, which is open
 * @return (Win*) a window of the last session
 */
static Win* damaged(Win* w, const char* dir) {
    static const char odd[] = "\t\n0123456789-\\u";
    Tab* t[26];
    Folder* f[8];
    Buf whole = {0};
    plant(w, "a(b(c)()d(e(f)))g(h(i(j)))", t, f);
    app_save_session();
    without(dir, "#", &whole);
    char* text = xmalloc(whole.n);
    for (int i = 0; i < 80; i++) {
        memcpy(text, whole.p, whole.n);
        size_t n = strlen(text);
        for (int k = 0; k <= i % 12; k++)
            text[(size_t)rand() % n] = odd[(size_t)rand() % (sizeof odd - 1)];
        if (i % 5 == 0)
            text[(size_t)rand() % n] = 0;
        w = reopen(dir, text);
        CHECK(sound(w) && is_tree(w));
        app_save_session();
    }
    free(text);
    buf_free(&whole);
    return w;
}

/**
 * Check that a pinned view of several pages in a folder stays one through deleting the folder and
 * bringing it back, and through the end of its window; and that a pinned tab in a view that is not
 * pinned is one of the pinned tabs again after that.
 * @param w (Win*)
 * @param dir (const char*)
 * @return (Win*) the only window then
 */
static Win* views(Win* w, const char* dir) {
    Tab* t[26];
    Folder* f[8];
    plant(w, "a(bc)d", t, f);
    split_add(w, t[1], t[2], EDGE_BOTTOM, false);
    split_add(w, t[2], t[0], EDGE_RIGHT, false);
    settle(w);
    CHECK(pins_are(w, "(a)d") && split_count(t[1]) == 3 && t[0]->folder == f[0]);
    win_select(w, tabs_find(w, t[3]));
    folder_delete(w, 0);
    settle(w);
    CHECK(pins_are(w, "d") && sound(w));
    toast_undo(w);
    settle(w);
    CHECK(pins_are(w, "(a)d") && sound(w) && split_count(w->tabs.p[0]) == 3);

    Tab* plain = win_open(w, S("https://p.example/"), true, -1);
    for (size_t i = 0; i < w->tabs.n; i++)
        if (w->tabs.p[i]->url[8] == 'd')
            split_add(w, plain, w->tabs.p[i], EDGE_RIGHT, false);
    settle(w);
    CHECK(pins_are(w, "(a)") && split_count(plain) == 2 && sound(w));
    win_command(w, CMD_CLOSE_WINDOW);
    CHECK(app.kept.n == 1 && app.kept.p[0].tabs.n == 4 && app.kept.p[0].splits.n == 1);
    for (size_t i = 0; app.kept.n && i < app.kept.p[0].tabs.n; i++) {
        SessTab* x = &app.kept.p[0].tabs.p[i];
        x->seen    = 1e12 + (x->url[8] == 'a' ? .5 : -.5);
    }
    app_save_session();
    w = reopen(dir, NULL);
    CHECK(pins_are(w, "(a)d") && sound(w) && split_count(w->tabs.p[0]) == 3 && w->tabs.n == 5);
    CHECK(w->tabs.p[0]->split->plan.lines == 2);
    app_save_session();
    app.prof.set.restore = false;
    profile_save_settings(&app.prof);
    w = reopen(dir, NULL);
    CHECK(pins_are(w, "(a)d") && sound(w) && split_count(w->tabs.p[0]) == 3 && w->tabs.n == 5);
    app.prof.set.restore = true;
    profile_save_settings(&app.prof);
    return w;
}

/**
 * Do things to nested folders at random, by hand and otherwise, and save and restore them.
 * @param w (Win*)
 * @param dir (const char*)
 * @return (void)
 */
static void anything(Win* w, const char* dir) {
    char* seed = getenv("SEED");
    srand(seed ? (unsigned)atoi(seed) : 7);
    f32 y = 200;
    for (int i = 0; i < 9000; i++) {
        int r         = rand() % 10;
        size_t before = all_tabs(), favs = app.prof.set.favs.n;
        g_closed = false;
        if (r < 4)
            shake(w);
        else if (r < 9) {
            y = rand() % 4 ? CLAMP(y + (f32)(rand() % 80 - 40), 80, 700) : (f32)(rand() % 790);

            g_closed = w->press.kind == H_TAB_CLOSE || w->press.kind == H_TIDY;
            mouse(w, "dmmmmu"[rand() % 6], (f32)(rand() % 230), y, 1);
            w->folders.open_at = rand() % 3 ? w->folders.open_at : 0;
        } else
            win_wheel(w, 100, 300, 0, (f32)(rand() % 200 - 100), (Mods){0});
        app_pump(1);
        win_frame(w, now_ms());
        bool lost = !g_closed && app.prof.set.favs.n == favs && all_tabs() < before;
        if (i % 1500 == 1499) {
            size_t tabs = w->tabs.n, folders = w->folders.list.n;
            app_save_session();
            w = reopen(dir, NULL);
            CHECK(w->tabs.n == tabs && w->folders.list.n == folders);
        }
        if (lost || !sound(w) || !is_tree(w)) {
            fprintf(stderr, "  broken at step %d by %d, %s\n", i, r,
                    lost         ? "a tab is lost"
                    : is_tree(w) ? "a row"
                                 : "the tree");
            CHECK(false);
            break;
        }
    }
}

/**
 * Check that names from right to left are measured, pointed at and edited from the right.
 * @return (void)
 */
static void right_to_left(void) {
    Str one = S("\xD7\x90\xD7\x91\xD7\x92");
    Str two = S("ab \xD7\x90\xD7\x91\xD7\x92 12");
    f32 w   = ui_text_w(one, T_TAB);
    CHECK(w > 0 && ui_text_x(one, T_TAB, 0) == w && ui_text_x(one, T_TAB, (u32)one.n) == 0);
    CHECK(ui_text_x(one, T_TAB, 2) < w && ui_text_x(one, T_TAB, 2) > ui_text_x(one, T_TAB, 4));
    CHECK(ui_text_at(one, T_TAB, -1) == one.n && ui_text_at(one, T_TAB, w + 9) == 0);
    for (u32 i = 0; i <= one.n; i += 2)
        CHECK(ui_text_at(one, T_TAB, ui_text_x(one, T_TAB, i)) == i);
    CHECK(ui_text_x(two, T_TAB, 0) == 0);
    CHECK(ui_text_x(two, T_TAB, 5) > ui_text_x(two, T_TAB, 7));
    CHECK(fabsf(ui_text_w(two, T_TAB) - ui_text_x(two, T_TAB, (u32)two.n)) < .1f);
}

/**
 * Drive a window with nested folders in its sidebar.
 * @return (int)
 */
int main(void) {
    ScratchPath dir;
    if (!scratch_new(dir, "test_nest"))
        return 1;
    bool busy;
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    Win* w = app.wins.p[0];
    win_resize(w, 1200, 800, 2);
    depth(w);
    dragging(w);
    onto(w);
    by_keyboard(w);
    apart(w);
    command_bar(w);
    deleting(w);
    histories(w);
    swiping(w);
    right_to_left();
    at_once(w);
    w = sessions(w, dir);
    w = outliving(w, dir);
    w = views(w, dir);
    w = damaged(w, dir);
    anything(w, dir);
    app_free();
    CHECK(scratch_free(dir));
    TEST_DONE();
}
