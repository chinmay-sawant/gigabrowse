#define FAKE_ENGINE_NO_MAIN
#include "fake_engine.c"
#include "../../src/shell/kit.h"
#include "../../src/shell/window_priv.h"
#include <stdio.h>

static const char* wanted_item;
static bool item_there, item_checked, item_off;

/**
 * Stand in for plat_menu: choose the item that is wanted and note how it looked.
 * @param w (Win*)
 * @param x (f32)
 * @param y (f32)
 * @param it (const MenuItem*)
 * @param n (int)
 * @return (int) 0 when it is not there
 */
static int answer_menu(Win* w, f32 x, f32 y, const MenuItem* it, int n) {
    int id     = 0;
    item_there = item_checked = item_off = false;
    for (int i = 0; i < n; i++)
        if (it[i].title && wanted_item && !strcmp(it[i].title, wanted_item)) {
            item_there   = true;
            item_checked = it[i].checked;
            item_off     = it[i].disabled;
            id           = it[i].disabled ? 0 : it[i].id;
        }
    return id;
}

#define plat_menu answer_menu
#include "../../src/shell/favs.c"
#undef plat_menu
#undef PAD
#undef GAP
#undef TILE
#include "../test.h"
#include "../scratch.h"
#include <unistd.h>

#define Q(s) "\xE2\x80\x9C" s "\xE2\x80\x9D"

typedef struct Spot {
    f32 x, y;
} Spot;

/**
 * Tell whether a command can be run.
 * @param w (Win*)
 * @param cmd (int)
 * @return (bool)
 */
static bool offered(Win* w, int cmd) {
    bool on;
    return win_command_enabled(w, cmd, &on);
}

/**
 * Tell whether the menu has a check mark at a command.
 * @param w (Win*)
 * @param cmd (int)
 * @return (bool)
 */
static bool checked(Win* w, int cmd) {
    bool on = false;
    win_command_enabled(w, cmd, &on);
    return on;
}

/**
 * Lay the window out and run its animations to their end.
 * @param w (Win*)
 * @return (void)
 */
static void settle(Win* w) {
    app_pump(1);
    app.reduce_motion = true;
    chrome_layout(w);
    chrome_animate(w, now_ms());
    app.reduce_motion = false;
    chrome_layout(w);
    chrome_settle(w);
}

/**
 * Press, move or release the left button.
 * @param w (Win*)
 * @param what (char) 'd' down, 'm' move, 'u' up
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
static void mouse(Win* w, char what, f32 x, f32 y) {
    if (what == 'd')
        win_mouse_down(w, x, y, 0, 1, (Mods){0}, x, y);
    else if (what == 'u')
        win_mouse_up(w, x, y, 0, 1, (Mods){0}, x, y);
    else
        win_mouse_move(w, x, y, (Mods){0}, x, y);
}

/**
 * Drag from one place to another in small steps.
 * @param w (Win*)
 * @param from (Spot)
 * @param to (Spot)
 * @return (void)
 */
static void drag(Win* w, Spot from, Spot to) {
    mouse(w, 'm', from.x, from.y);
    mouse(w, 'd', from.x, from.y);
    for (int i = 1; i <= 20; i++) {
        f32 at = (f32)i / 20;
        mouse(w, 'm', from.x + (to.x - from.x) * at, from.y + (to.y - from.y) * at);
        win_frame(w, now_ms());
    }
    mouse(w, 'u', to.x, to.y);
    settle(w);
}

/**
 * Return the middle of a tab where it is drawn.
 * @param w (const Win*)
 * @param t (const Tab*)
 * @return (Spot)
 */
static Spot mid(const Win* w, const Tab* t) {
    if (!app.prof.set.sidebar)
        return (Spot){t->tx + t->tw / 2, w->g.strip_h / 2};
    return (Spot){t->tx + t->tw / 2, t->ty + 16};
}

/**
 * Return the favorites as the first letters of their hosts.
 * @return (const char*)
 */
static const char* favs_are(void) {
    static char got[FAV_MAX + 1];
    size_t n = app.prof.set.favs.n;
    for (size_t i = 0; i < n; i++)
        got[i] = app.prof.set.favs.p[i].url[8];
    got[n] = 0;
    return got;
}

/**
 * Say what is wrong with a tab that is to stand for a favorite.
 * @param t (const Tab*) or NULL
 * @param f (const Fav*)
 * @param jar (int) the sign-ins of the place, if the favorite has none
 * @return (const char*) NULL when it is right
 */
static const char* fault(const Tab* t, const Fav* f, int jar) {
    if (!t || t->fav != f->id)
        return "another tab in the place of a favorite";
    if (t->jar != (f->jar < 0 ? jar : f->jar) || t->jar_own != (f->jar >= 0))
        return "other sign-ins";
    if (!t->pinned || !t->home || strcmp(t->home, f->url))
        return "no home";
    return t->space != -1 || t->folder ? "in a space or a folder" : NULL;
}

/**
 * Tell whether the tabs of a window fit the list: every favorite has one for each set of sign-ins
 * it can open with, in the order of the list and before all others.
 * @param w (Win*)
 * @return (bool)
 */
static bool sound(Win* w) {
    int jars[SPACE_MAX], n = jars_list(jars), i = 0, all = favs_count(w, false);
    const char* wrong = NULL;
    for (size_t k = 0; k < app.prof.set.favs.n && !wrong; k++) {
        const Fav* f = &app.prof.set.favs.p[k];
        for (int j = 0; j < (f->jar < 0 ? n : 1) && !wrong; j++, i++)
            wrong = fault(i < (int)w->tabs.n ? w->tabs.p[i] : NULL, f, jars[j]);
    }
    if (!wrong && i != all)
        wrong = "too many tabs of favorites";
    if (!wrong && (w->active < 0 || w->active >= (int)w->tabs.n))
        wrong = "no active tab";
    if (!wrong && !tab_shown(w, w->tabs.p[w->active]))
        wrong = "the active tab is not of this space";
    for (size_t k = (size_t)i; k < w->tabs.n && !wrong; k++)
        if (w->tabs.p[k]->fav || w->tabs.p[k]->space < 0)
            wrong = "one that is not in the list";
    if (wrong)
        fprintf(stderr, "  unsound: %s\n", wrong);
    return !wrong;
}

/**
 * Open a site in a tab of its own.
 * @param w (Win*)
 * @param c (char) the first letter of its name
 * @return (Tab*)
 */
static Tab* site(Win* w, char c) {
    char u[32];
    snprintf(u, sizeof u, "https://%c.example/", c);
    Tab* t = win_open(w, str_c(u), true, -1);
    settle(w);
    return t;
}

/**
 * Choose an item in the menu of a tab.
 * @param w (Win*)
 * @param t (Tab*)
 * @param item (const char*)
 * @return (bool) whether it was there and could be chosen
 */
static bool choose(Win* w, Tab* t, const char* item) {
    wanted_item = item;
    fav_menu(w, tabs_find(w, t), 0, 0);
    settle(w);
    return item_there && !item_off;
}

/**
 * Take all favorites away and close all tabs but one that is new.
 * @param w (Win*)
 * @return (void)
 */
static void start_over(Win* w) {
    while (app.prof.set.favs.n)
        fav_cut(&app.prof.set, 0);
    favs_fit();
    Tab* t = win_open(w, S("about:newtab"), true, -1);
    for (size_t i = w->tabs.n; i-- > 0;)
        if (w->tabs.p[i] != t)
            win_close_tab(w, (int)i);
    settle(w);
    CHECK(w->tabs.n == 1 && sound(w));
}

/**
 * Check adding a second one, one that is there, one that cannot be, too many, and removing.
 * @param w (Win*)
 * @param b (Tab*) a site that is not in the list, which has one
 * @return (void)
 */
static void some(Win* w, Tab* b) {
    win_select(w, tabs_find(w, b));
    win_command(w, CMD_FAV);
    CHECK_STR(str_c(favs_are()), S("ab"));
    Tab* again = site(w, 'b');
    win_command(w, CMD_FAV);
    CHECK(!again->fav && app.prof.set.favs.n == 2 && strstr(w->toast.text, "already"));
    site(w, 'c');
    win_navigate(w, S("about:settings"));
    settle(w);
    CHECK(!offered(w, CMD_FAV));
    win_select(w, tabs_find(w, b));
    win_command(w, CMD_FAV);
    settle(w);
    CHECK_STR(str_c(favs_are()), S("a"));
    CHECK(win_tab(w) == b && b->page && !b->fav && !b->pinned && !b->home && b->space == 0);
    CHECK(sound(w));
    for (int i = 0; i < FAV_MAX + 2; i++)
        fav_add(site(w, (char)('d' + i)), INT_MAX);
    CHECK(app.prof.set.favs.n == FAV_MAX && !fav_can(win_tab(w)) && sound(w));
}

/**
 * Check adding, opening, leaving and closing: a favorite goes home and keeps its place.
 * @param w (Win*)
 * @return (void)
 */
static void rules(Win* w) {
    start_over(w);
    Tab* a = site(w, 'a');
    CHECK(offered(w, CMD_FAV) && !checked(w, CMD_FAV));
    win_command(w, CMD_FAV);
    settle(w);
    CHECK(a->fav && a->page && win_tab(w) == a && w->tabs.p[0] == a && sound(w));
    CHECK(checked(w, CMD_FAV) && !offered(w, CMD_PIN));
    CHECK(tabs_count(w, true) == 0 && favs_count(w, true) == 1);
    win_navigate(w, S("https://elsewhere.example/"));
    settle(w);
    CHECK_STR(str_c(a->url), S("https://elsewhere.example/"));
    CHECK_STR(str_c(favs_are()), S("a"));
    win_command(w, CMD_CLOSE_TAB);
    settle(w);
    CHECK(w->tabs.p[0] == a && !a->page && win_tab(w) != a && sound(w));
    CHECK_STR(str_c(a->url), S("https://a.example/"));
    win_select(w, 0);
    settle(w);
    CHECK(a->page && win_tab(w) == a);
    Tab* b = site(w, 'b');
    tab_sleep(a);
    CHECK(!a->page && a->memo && a->fav && sound(w));
    win_select(w, 0);
    settle(w);
    CHECK(a->page && !a->memo);
    some(w, b);
}

/**
 * Check what a favorite does in spaces that have sign-ins of their own.
 * @param w (Win*)
 * @return (void)
 */
static void twins(Win* w) {
    start_over(w);
    Tab* a = site(w, 'a');
    win_command(w, CMD_FAV);
    int own = jar_new();
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Home"))});
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Work")), .jar = own});
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Play"))});
    spaces_changed();
    jars_fit();
    settle(w);
    CHECK(favs_count(w, false) == 2 && favs_count(w, true) == 1 && sound(w));
    space_select(w, 1);
    CHECK(sound(w) && !tab_shown(w, a) && w->space == 1);
    Tab* there = w->tabs.p[a == w->tabs.p[0]];
    win_command(w, CMD_TAB_1);
    settle(w);
    CHECK(win_tab(w) == there && there->page && there->jar == own && w->space == 1);
    space_select(w, 2);
    win_command(w, CMD_TAB_1);
    CHECK(win_tab(w) == a && w->space == 2 && sound(w));
    CHECK(choose(w, a, "With the Sign-ins of the Space on Show") && item_checked);
    CHECK(choose(w, a, "Always with the Sign-ins of " Q("Work")) && !item_checked);
    CHECK(app.prof.set.favs.p[0].jar == own && favs_count(w, false) == 1 && sound(w));
    CHECK(win_tab(w)->jar == own && w->tabs.p[0]->jar_own);
    space_select(w, 0);
    CHECK(favs_count(w, true) == 1);
    Buf note = {0};
    fav_note(w->tabs.p[0], &note);
    CHECK_STR(buf_str(&note), S(", with the sign-ins of " Q("Work")));
    buf_free(&note);
    app.prof.set.spaces.p[1].jar = 0;
    jars_fit();
    settle(w);
    CHECK(app.prof.set.favs.p[0].jar == -1 && sound(w) && tab_shown(w, w->tabs.p[0]));
    space_drop(w, 1);
    space_drop(w, 1);
    settle(w);
    CHECK(sound(w));
}

/**
 * Check dragging into the grid, in it, and out of it, with the sidebar and with tabs along the top.
 * @param w (Win*)
 * @return (void)
 */
static void dragging(Win* w) {
    start_over(w);
    Tab *a = site(w, 'a'), *b = site(w, 'b'), *c = site(w, 'c');
    drag(w, mid(w, a), (Spot){60, w->g.pill.y + 6});
    CHECK_STR(str_c(favs_are()), S("a"));
    drag(w, mid(w, b), (Spot){w->g.favs.x + w->g.favs.w - 4, w->g.favs.y + 10});
    CHECK_STR(str_c(favs_are()), S("ab"));
    drag(w, mid(w, c), (Spot){w->g.favs.x + 4, w->g.favs.y + 10});
    CHECK_STR(str_c(favs_are()), S("cab"));
    CHECK(sound(w) && a->page && b->page && c->page);
    app.session_due = 0;
    drag(w, mid(w, c), mid(w, b));
    CHECK(app.session_due > 0);
    CHECK_STR(str_c(favs_are()), S("abc"));
    drag(w, mid(w, b), (Spot){60, w->g.rest_y + 80});
    CHECK_STR(str_c(favs_are()), S("ac"));
    CHECK(!b->fav && !b->pinned && b->page && sound(w));
    drag(w, mid(w, a), (Spot){60, w->g.line.y + 5});
    CHECK_STR(str_c(favs_are()), S("c"));
    CHECK(!a->fav && a->pinned && a->home && sound(w));
    app.prof.set.sidebar = false;
    settle(w);
    drag(w, mid(w, a), mid(w, c));
    CHECK_STR(str_c(favs_are()), S("ac"));
    drag(w, mid(w, a), (Spot){mid(w, c).x + 6, mid(w, c).y});
    CHECK_STR(str_c(favs_are()), S("ca"));
    drag(w, mid(w, c), (Spot){mid(w, b).x, mid(w, b).y});
    CHECK_STR(str_c(favs_are()), S("a"));
    CHECK(!c->fav && !c->pinned && sound(w));
    app.prof.set.sidebar = true;
    settle(w);
}

/**
 * Check that favorites which come into one view leave their places to others without a page.
 * @param w (Win*) with the favorites b, a and e
 * @param a (Tab*) a favorite
 * @param b (Tab*) another one
 * @return (void)
 */
static void beside(Win* w, Tab* a, Tab* b) {
    win_select(w, tabs_find(w, b));
    CHECK(choose(w, a, "Open Beside This Page") && a->split && a->split == b->split);
    CHECK(a->page && !a->fav && !b->fav && !b->pinned && sound(w));
    CHECK_STR(str_c(favs_are()), S("bae"));
    CHECK(favs_count(w, false) == 3 && tab_off(w->tabs.p[0]) && a->space == w->space);
    split_end(a);
    CHECK(!a->split && w->tabs.p[0]->fav && sound(w));
}

/**
 * Check the arrow keys, the keys that move a tab, and the rest of the menu.
 * @param w (Win*)
 * @return (void)
 */
static void keys(Win* w) {
    start_over(w);
    Tab* t[5];
    for (int i = 0; i < 5; i++) {
        t[i] = site(w, (char)('a' + i));
        fav_add(t[i], INT_MAX);
    }
    settle(w);
    CHECK(fav_arrow(w, 0, false, 1) == 1 && fav_arrow(w, 0, false, -1) == 0);
    CHECK(fav_arrow(w, 0, true, 1) == 3 && fav_arrow(w, 4, true, 1) == 1);
    CHECK(fav_arrow(w, 4, true, -1) == -3 && fav_arrow(w, 1, true, -1) == 0);
    CHECK(!fav_step(t[0], -1, true) && fav_step(t[0], 1, true) && sound(w));
    CHECK_STR(str_c(favs_are()), S("bacde"));
    CHECK(!fav_step(t[4], 1, false));
    CHECK(choose(w, t[2], "Pin in This Space Only") && t[2]->pinned && !t[2]->fav);
    CHECK_STR(str_c(t[2]->home), S("https://c.example/"));
    CHECK(choose(w, t[3], "Remove from Favorites") && !t[3]->fav && t[3]->page && sound(w));
    CHECK(choose(w, t[1], "Close Tab") && t[1]->fav && !t[1]->page &&
          !choose(w, t[1], "Close Tab"));
    CHECK(choose(w, t[1], "Duplicate") && !win_tab(w)->fav && sound(w));
    CHECK_STR(str_c(favs_are()), S("bae"));
    beside(w, t[1], t[4]);
}

/**
 * Check that a page which closes itself leaves the favorite in its place.
 * @param w (Win*)
 * @return (void)
 */
static void closes(Win* w) {
    start_over(w);
    Tab* a = site(w, 'a');
    fav_add(a, 0);
    win_close_tab(w, tabs_find(w, a));
    settle(w);
    CHECK_STR(str_c(favs_are()), S("a"));
    CHECK(sound(w) && favs_count(w, true) == 1 && !w->tabs.p[0]->page);
}

/**
 * Put text into a file of the profile.
 * @param dir (const char*)
 * @param name (const char*)
 * @param text (const char*)
 * @param mode (const char*)
 * @return (void)
 */
static void put_file(const char* dir, const char* name, const char* text, const char* mode) {
    char path[200];
    snprintf(path, sizeof path, "%s/%s", dir, name);
    FILE* f = fopen(path, mode);
    CHECK(f && fputs(text, f) >= 0);
    if (f)
        fclose(f);
}

/**
 * Check that favorites and their open pages come back, and that damaged files do no harm.
 * @param w (Win*)
 * @param dir (const char*)
 * @return (Win*)
 */
static Win* sessions(Win* w, const char* dir) {
    start_over(w);
    fav_add(site(w, 'a'), INT_MAX);
    fav_add(site(w, 'b'), INT_MAX);
    win_navigate(w, S("https://b.example/deep"));
    settle(w);
    Tab* p = site(w, 'p');
    tab_pin(p, true);
    win_select(w, 1);
    settle(w);
    app_save_session();
    app_free();
    bool busy;
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    w = app.wins.p[0];
    win_resize(w, 1200, 800, 2);
    settle(w);
    CHECK_STR(str_c(favs_are()), S("ab"));
    CHECK(sound(w) && w->active == 1 && tabs_count(w, true) == 1);
    CHECK_STR(str_c(win_tab(w)->url), S("https://b.example/deep"));
    CHECK_STR(str_c(win_tab(w)->home), S("https://b.example/"));
    app_save_session();
    app_free();
    put_file(dir, "settings",
             "fav\t\nfav\t-1 \t\nfav\tx https://x.example/\tX\nfav\t99 https://y.example/\tY\n"
             "fav\t-1 javascript:1\tJ\nfav\t-9 https://z.example/\t\n",
             "a");
    put_file(dir, "session",
             "w\t0\t0\t1200\t800\t9\nt\thttps://o.example/\tO\nf\n"
             "f\t1\t0\t1\thttps://a.example/x\tA\nf\t77\t0\t0\thttps://q.example/\tQ\n"
             "f\t-3\t-5\t1\thttps://q.example/\tQ\nfh\t1\t0\t0\n",
             "w");
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    w = app.wins.p[0];
    win_resize(w, 1200, 800, 2);
    settle(w);
    CHECK(sound(w) && app.prof.set.favs.n >= 2);
    for (size_t i = 0; i < app.prof.set.favs.n; i++)
        CHECK(app.prof.set.favs.p[i].jar <= 0 && app.prof.set.favs.p[i].url[0] == 'h');
    return w;
}

/**
 * Check that a private window has no favorites and cannot make one.
 * @param w (Win*) an ordinary one with favorites
 * @return (void)
 */
static void hidden(Win* w) {
    win_command(w, CMD_NEW_PRIVATE);
    App* mine = app_now;
    EACH_APP(a) {
        if (!app.prof.incognito || !app.wins.n)
            continue;
        Win* p = app.wins.p[0];
        win_open(p, S("https://a.example/"), true, -1);
        CHECK(!favs_count(p, false) && !fav_can(win_base(p)));
        CHECK(!offered(p, CMD_FAV));
    }
    CHECK(app_now == mine && sound(w));
}

/**
 * Give the second space sign-ins of its own, or those of the first.
 * @return (void)
 */
static void other_jar(void) {
    app.prof.set.spaces.p[1].jar = rand() % 2 ? 0 : jar_new();
    spaces_changed();
    jars_fit();
}

/**
 * Do random things that a user could do; the tabs have to fit the list after each.
 * @param w (Win*)
 * @return (void)
 */
static void anything(Win* w) {
    static const char* const items[] = {"Pin in This Space Only",
                                        "Remove from Favorites",
                                        "Close Tab",
                                        "Duplicate",
                                        "Open Beside This Page",
                                        "Always with the Sign-ins of " Q("Two"),
                                        "With the Sign-ins of the Space on Show"};

    static const int cmds[] = {CMD_FAV,   CMD_PIN,        CMD_CLOSE_TAB,  CMD_NEXT_TAB,
                               CMD_SPLIT, CMD_SPACE_NEXT, CMD_REOPEN,     CMD_TIDY,
                               CMD_FAV,   CMD_TAB_1,      CMD_FOLDER_TAB, CMD_SIDEBAR_MODE};
    char* seed              = getenv("SEED");
    srand(seed ? (unsigned)atoi(seed) : 7);
    start_over(w);
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("One"))});
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Two")), .jar = jar_new()});
    spaces_changed();
    jars_fit();
    for (int i = 0; i < 8000; i++) {
        int r = rand() % 14;
        if (r < 3)
            win_command(w, cmds[(size_t)rand() % ARRAY_LEN(cmds)]);
        else if (r == 3 && w->tabs.n < 40)
            site(w, (char)('a' + rand() % 20));
        else if (r == 4 && favs_count(w, false)) {
            Tab* t = w->tabs.p[rand() % favs_count(w, false)];
            if (tab_shown(w, t))
                choose(w, t, items[(size_t)rand() % ARRAY_LEN(items)]);
        } else if (r == 5)
            space_select(w, rand() % space_count());
        else if (r == 6 && rand() % 40 == 0 && space_count() > 1)
            other_jar();
        else {
            f32 x = (f32)(rand() % 260), y = (f32)(rand() % 300);
            mouse(w, "mmmmdu"[rand() % 6], x, y);
        }
        while (app.wins.n > 1)
            win_command(app.wins.p[app.wins.p[0] == w], CMD_CLOSE_WINDOW);
        app_pump(1);
        if (!app.wins.n) {
            w = win_new(NULL, true);
            win_resize(w, 1200, 800, 2);
        }
        win_frame(w, now_ms());
        app_pump(1);
        if (!sound(w)) {
            fprintf(stderr, "  broken at step %d by %d\n", i, r);
            CHECK(false);
            break;
        }
    }
}

/**
 * Drive a window with favorites.
 * @return (int)
 */
int main(void) {
    char dir[] = "/tmp/cbfavsXXXXXX";
    if (!mkdtemp(dir))
        return 1;
    bool busy;
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    Win* w = app.wins.p[0];
    win_resize(w, 1200, 800, 2);
    rules(w);
    twins(w);
    dragging(w);
    keys(w);
    closes(w);
    w = sessions(w, dir);
    hidden(w);
    anything(w);
    app_free();
    CHECK(scratch_free(dir));
    TEST_DONE();
}
