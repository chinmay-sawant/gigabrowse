#define FAKE_ENGINE_NO_MAIN
#include "fake_engine.c"
#include "../../src/shell/access.h"
#include "../../src/shell/foldtree.h"
#include "../../src/shell/pick.h"
#include "../../src/shell/shelf.h"
#include "../../src/shell/same.h"
#include "../../src/shell/vault.h"
#include "../../src/shell/window_priv.h"
#include "../test.h"
#include <unistd.h>

#define MANY 5000

/**
 * Write down the tabs of a window by the first letter of their hosts: "*" pinned, a digit for the
 * folder, "=" in a view, "." when the page is in another window, "!" for the active tab.
 * @param w (Win*)
 * @return (const char*) until the next call
 */
static const char* look(Win* w) {
    static Buf b;
    b.n = 0;
    for (size_t i = 0; i < w->tabs.n; i++) {
        const Tab* t = w->tabs.p[i];
        Str host     = url_host_of(str_c(t->url));
        buf_printf(&b, "%s%c", i ? " " : "", host.n ? host.p[0] : '-');
        if (t->pinned)
            buf_putc(&b, '*');
        if (split_head(t)->folder)
            buf_printf(&b, "%d", folder_index(w, split_head(t)->folder) + 1);
        if (t->split)
            buf_putc(&b, '=');
        if (t->away)
            buf_putc(&b, '.');
        if ((int)i == w->active)
            buf_putc(&b, '!');
    }
    buf_putc(&b, 0);
    b.n--;
    return b.p;
}

/**
 * Check the tabs of a window, and print them when they are not as they should be.
 * @param w (Win*)
 * @param want (const char*) as from look
 * @param line (int)
 * @return (void)
 */
static void is(Win* w, const char* want, int line) {
    const char* got = look(w);
    bool ok         = !strcmp(got, want);
    if (!ok)
        fprintf(stderr, "line %d: \"%s\", not \"%s\"\n", line, got, want);
    CHECK(ok);
}

#undef IS
#define IS(w, want) is(w, want, __LINE__)

/**
 * Check one window: every tab knows it, and its view, folder and page fit.
 * @param w (Win*)
 * @return (bool)
 */
static bool whole(Win* w) {
    bool ok = w->tabs.n > 0 && w->active >= 0 && (size_t)w->active < w->tabs.n &&
              (win_base(w)->fav || win_base(w)->space == w->space);
    for (size_t i = 0; ok && i < w->tabs.n; i++) {
        const Tab* t = w->tabs.p[i];
        ok           = t->win == w && !(t->away && (t->page || t->memo)) && !t->gone &&
             split_tab(t, split_pane(t)) == t && split_head(t)->win == w &&
             (t->fav ? !t->same : w->same_in == (t->same != 0)) && (w->same_in || !t->away);
        ok &= !t->folder || folder_index(w, t->folder) >= 0;
    }
    const Tab* on = win_tab(w);
    return ok && (on->page || on->away == AWAY_SHOWN);
}

/**
 * Check that two windows show the same tabs, folders and views.
 * @param a (Win*)
 * @param b (Win*)
 * @return (bool)
 */
static bool alike(Win* a, Win* b) {
    Order x = {0}, y = {0};
    order_take(a, &x);
    order_take(b, &y);
    bool ok = x.items.n == y.items.n;
    for (size_t i = 0; ok && i < x.items.n; i++) {
        const Item *p = &x.items.p[i], *q = &y.items.p[i];
        ok = p->folder == q->folder && p->up == q->up && p->space == q->space && p->n == q->n &&
             p->pinned == q->pinned && p->shut == q->shut &&
             (!p->folder || !strcmp(p->name, q->name));
        for (int k = 0; ok && k < p->n; k++) {
            const Tab *t = p->page[k].t, *o = q->page[k].t;
            ok = t->same == o->same && !strcmp(t->url, o->url) && !strcmp(t->title, o->title);
        }
    }
    order_free(&x);
    order_free(&y);
    return ok;
}

/**
 * Check that all windows that share show the same, and that every page is there once.
 * @param line (int)
 * @return (bool)
 */
static bool sound(int line) {
    Win* first = NULL;
    bool ok    = true;
    for (size_t i = 0; i < app.wins.n; i++) {
        Win* w = app.wins.p[i];
        ok &= whole(w);
        if (!w->same_in)
            continue;
        first = first ? first : w;
        ok    = ok && alike(w, first);
    }
    for (size_t k = 0; ok && first && k < first->tabs.n; k++) {
        int homes = first->tabs.p[k]->fav ? 1 : 0;
        for (size_t i = 0; i < app.wins.n && !first->tabs.p[k]->fav; i++)
            homes += app.wins.p[i]->same_in && !same_here(app.wins.p[i], first->tabs.p[k])->away;
        ok = homes == 1;
    }
    if (!ok)
        fprintf(stderr, "line %d: windows differ\n", line);
    for (size_t i = 0; !ok && i < app.wins.n; i++)
        fprintf(stderr, "%d %d \"%s\"\n", app.wins.p[i]->same_in, whole(app.wins.p[i]),
                look(app.wins.p[i]));
    return ok;
}

/**
 * Let everything that is due happen, and check the windows.
 * @param line (int)
 * @return (void)
 */
static void pump(int line) {
    app_pump(1);
    app_pump(1);
    for (size_t i = 0; i < app.wins.n; i++)
        win_frame(app.wins.p[i], now_ms());
    CHECK(sound(line));
}

#define PUMP() pump(__LINE__)

/**
 * Turn the setting on or off.
 * @param on (bool)
 * @return (void)
 */
static void share(bool on) {
    app.prof.set.same_tabs = on;
    same_touch();
    PUMP();
}

/**
 * Open a new window with tabs that are all loaded; the last one is active.
 * @param names (const char*) a letter for each; those before a "|" are pinned
 * @return (Win*)
 */
static Win* window(const char* names) {
    Win* w    = win_new(NULL, false);
    bool pins = strchr(names, '|') != NULL;
    win_resize(w, 1200, 800, 2);
    for (const char* s = names; *s; s++) {
        if (*s == '|') {
            pins = false;
            continue;
        }
        char url[40];
        snprintf(url, sizeof url, "https://%c.test/", *s);
        Tab* t = win_open(w, str_c(url), true, -1);
        if (pins)
            tab_pin(t, true);
    }
    usleep(20000);
    PUMP();
    return w;
}

/**
 * Find a tab by the first letter of its host.
 * @param w (Win*)
 * @param name (char)
 * @return (int)
 */
static int find(Win* w, char name) {
    for (int i = 0; i < (int)w->tabs.n; i++) {
        Str host = url_host_of(str_c(w->tabs.p[i]->url));
        if (host.n && host.p[0] == name)
            return i;
    }
    CHECK(!"there is such a tab");
    return 0;
}

/**
 * Give a folder a name, as its field does.
 * @param w (Win*)
 * @param f (Folder*)
 * @param s (Str)
 * @return (void)
 */
static void name(Win* w, Folder* f, Str s) {
    folder_rename(w, f);
    field_set(&w->folders.name, s, false);
    folder_edited(w);
    win_edit(w, "insertNewline");
}

/**
 * Command-click a tab.
 * @param w (Win*)
 * @param i (int)
 * @return (void)
 */
static void choose(Win* w, int i) {
    pick_press(w, (HitId){H_TAB, i}, (Mods){.meta = true}, 0, 0);
    w->press = (HitId){0, 0};
}

/**
 * Close all windows and forget the tabs that were kept.
 * @return (void)
 */
static void clear(void) {
    app.prof.set.same_tabs = false;
    same_touch();
    app_pump(1);
    while (app.wins.n)
        win_free(vec_last(&app.wins));
    app_pump(1);
    session_free(&app.kept);
    CHECK(!app.wins.n);
}

/**
 * Turn the setting on and off with two windows: nothing is lost, doubled or loaded again.
 * @return (void)
 */
static void on_and_off(void) {
    Win *a = window("abc"), *b = window("xy");
    Page *pc = win_tab(a)->page, *py = win_tab(b)->page, *px = b->tabs.p[0]->page;
    share(true);
    IS(b, "x y! a. b. c.");
    IS(a, "x. y. a b c!");
    CHECK(win_tab(a)->page == pc && win_tab(b)->page == py);
    CHECK(a->tabs.p[1]->away == AWAY_SHOWN && a->tabs.p[0]->away == AWAY_AWAKE);
    share(false);
    IS(b, "x y! a b");
    IS(a, "c!");
    CHECK(win_tab(a)->page == pc && win_tab(b)->page == py && b->tabs.p[0]->page == px);
    share(true);
    share(true);
    CHECK(a->tabs.n == 5 && b->tabs.n == 5);
    share(false);
    CHECK(a->tabs.n + b->tabs.n == 5);
    clear();

    a = window("ab|c"), b = window("ab|d");
    share(true);
    CHECK(a->tabs.n == 4 && b->tabs.n == 4);
    share(false);
    CHECK(a->tabs.n + b->tabs.n == 4);
    clear();

    a = window("pp|cd");
    pick_only(a, a->tabs.p[2]);
    win_command(a, CMD_PIN);
    pick_clear(a);
    win_select(a, 0);
    win_command(a, CMD_MOVE_TAB_WINDOW);
    win_select(a, find(a, 'd'));
    tab_clear(a->tabs.p[0]);
    PUMP();
    CHECK(app.wins.n == 2 && a->pick.step);
    share(true);
    CHECK(a->tabs.n == 3);
    pick_undo(a);
    PUMP();
    for (size_t i = 0; i < a->tabs.n; i++)
        for (size_t k = 0; k < i; k++)
            CHECK(a->tabs.p[i] != a->tabs.p[k] && a->tabs.p[i]->same != a->tabs.p[k]->same);
    share(false);
    clear();
}

/**
 * Choose a tab in one window whose page is in the other.
 * @return (void)
 */
static void bringing(void) {
    Win* a = window("abc");
    share(true);
    Win* b = win_new(NULL, true);
    win_resize(b, 900, 700, 2);
    PUMP();
    IS(b, "a. b. c. -!");
    Page* pc = win_tab(a)->page;
    win_select(b, find(b, 'c'));
    CHECK(win_tab(b)->page == pc && !win_tab(a)->page && win_tab(a)->away);
    CHECK(fake_host(pc)->ud == win_tab(b));
    int w, h;
    f32 dpr;
    fake_size(pc, &w, &h, &dpr);
    CHECK(w <= 900 && !fake_hidden(pc));
    PUMP();
    IS(a, "a b c.! -.");
    CHECK(win_tab(a)->away == AWAY_SHOWN);
    PUMP();
    CHECK(win_tab(a)->away);

    Buf name = {0};
    ax_name(a, (HitId){H_PAGE, 0}, &name);
    CHECK(str_find(buf_str(&name), S("another window")) >= 0);
    CHECK(!strcmp(ax_role_of(a, (HitId){H_PAGE, 0}), "AXButton"));
    name.n = 0;
    ax_name(b, (HitId){H_TAB, 1}, &name);
    CHECK(str_find(buf_str(&name), S("asleep")) < 0);
    buf_free(&name);

    Rect r = a->g.page;
    win_mouse_down(a, r.x + 100, r.y + 100, 0, 1, (Mods){0}, 0, 0);
    win_mouse_up(a, r.x + 100, r.y + 100, 0, 1, (Mods){0}, 0, 0);
    CHECK(win_tab(a)->page == pc);
    PUMP();
    IS(b, "a. b. c.! -");
    win_press(b, (HitId){H_PAGE, 0});
    CHECK(win_tab(b)->page == pc && b->focus == FOCUS_PAGE);
    PUMP();
    CHECK(win_edit(a, "insertNewline") && win_tab(a)->page == pc);
    PUMP();
    win_select(b, 3);
    PUMP();
    CHECK(!b->tabs.p[2]->still);
    win_select(b, 2);
    win_command(a, CMD_RELOAD);
    CHECK(win_tab(a)->page == pc && win_tab(b)->away);
    PUMP();
    win_navigate(b, S("https://z.test/"));
    usleep(20000);
    PUMP();
    CHECK(win_tab(b)->page == pc && !strcmp(win_tab(a)->url, "https://z.test/"));
    clear();
}

/**
 * Change folders, pins and the order in two windows.
 * @return (void)
 */
static void arranging(void) {
    Win* a = window("abcd");
    share(true);
    Win* b = win_new(NULL, true);
    PUMP();
    tab_pin(a->tabs.p[1], true);
    PUMP();
    IS(b, "b*. a. c. d. -!");
    tab_pin(b->tabs.p[0], false);
    PUMP();
    IS(a, "b a c d! -.");

    a->focus = FOCUS_CHROME;
    win_command(a, CMD_PICK_ALL);
    win_command(a, CMD_FOLDER_TAB);
    PUMP();
    CHECK(b->folders.list.n == 1 && b->tabs.p[0]->folder == b->folders.list.p[0]);
    name(b, b->folders.list.p[0], S("Work"));
    PUMP();
    CHECK(!strcmp(a->folders.list.p[0]->name, "Work"));
    folder_toggle(a, 0);
    PUMP();
    CHECK(a->folders.list.p[0]->shut == b->folders.list.p[0]->shut);

    name(a, a->folders.list.p[0], S("Mine"));
    name(b, b->folders.list.p[0], S("Yours"));
    win_open(b, S("https://n.test/"), true, -1);
    PUMP();
    CHECK(!strcmp(a->folders.list.p[0]->name, b->folders.list.p[0]->name));
    CHECK(find(a, 'n') > 0 && a->folders.list.n == 1);
    clear();
}

/**
 * Close tabs and windows.
 * @return (void)
 */
static void closing(void) {
    Win* a = window("abcd");
    share(true);
    Win* b = win_new(NULL, true);
    PUMP();
    win_close_tab(b, find(b, 'a'));
    PUMP();
    IS(a, "b c d! -.");
    win_close_tab(b, find(b, 'd'));
    PUMP();
    IS(a, "b c! -.");
    win_select(b, find(b, 'c'));
    win_close_tab(b, find(b, 'c'));
    PUMP();
    CHECK(win_tab(a)->page && win_tab(b)->page && a->tabs.n == b->tabs.n);

    win_open(a, S("https://x.test/"), true, -1);
    win_open(a, S("https://y.test/"), false, -1);
    win_open(a, S("https://z.test/"), false, -1);
    PUMP();
    win_select(b, find(b, 'x'));
    PUMP();
    win_select(a, find(a, 'x'));
    PUMP();
    CHECK(win_tab(b)->away == AWAY_SHOWN);
    win_command(b, CMD_CLOSE_TAB);
    PUMP();
    CHECK(win_tab(b)->page && win_tab(a)->page);
    win_close_tab(b, find(b, 'y'));
    win_close_tab(b, find(b, 'z'));
    PUMP();
    win_select(a, find(a, 'b'));
    PUMP();

    Page* pb   = a->tabs.p[find(a, 'b')]->page ? a->tabs.p[find(a, 'b')]->page
                                               : b->tabs.p[find(b, 'b')]->page;
    fake.holds = true;
    CHECK(win_may_end(a) && !win_may_close(a));
    fake.holds = false;
    win_free(a);
    PUMP();
    CHECK(b->tabs.p[find(b, 'b')]->page == pb);

    win_free(b);
    app_pump(1);
    CHECK(app.kept.n == 1 && !app.wins.n);
    app_save_session();
    Session s = {0};
    session_load(&app.prof, &s);
    CHECK(s.n == 1 && s.p[0].tabs.n >= 1);
    session_free(&s);
    b = win_new(NULL, true);
    PUMP();
    CHECK(!app.kept.n && b->tabs.p[find(b, 'b')] && b->tabs.n == 2);
    IS(b, "b -!");
    win_close_tab(b, 1);
    PUMP();
    IS(b, "b!");
    win_close_tab(b, 0);
    app_pump(1);
    CHECK(!app.wins.n && !app.kept.n);
    clear();
}

/**
 * Do things to several tabs at once, with Undo.
 * @return (void)
 */
static void chosen(void) {
    Win* a = window("abcd");
    share(true);
    Win* b = win_new(NULL, true);
    PUMP();
    Page* pb = a->tabs.p[1]->page;
    b->focus = FOCUS_CHROME;
    choose(b, 1);
    choose(b, 2);
    choose(b, 4);
    CHECK(pick_count(b) == 2);
    win_select(a, 1);
    PUMP();
    CHECK(pick_count(b) == 2);
    win_command(b, CMD_RELOAD);
    CHECK(win_tab(a)->page == pb && !a->tabs.p[1]->away);
    b->focus = FOCUS_CHROME;
    win_command(b, CMD_CLOSE_TAB);
    PUMP();
    CHECK(a->tabs.n == 3 && b->tabs.n == 3);
    toast_undo(b);
    PUMP();
    CHECK(a->tabs.n == 5 && b->tabs.n == 5);
    CHECK(find(a, 'b') == 1 && find(b, 'c') == 2);
    b->focus = FOCUS_CHROME;
    choose(b, 0);
    choose(b, 1);
    size_t n = app.wins.n;
    pick_to_window(b, NULL);
    PUMP();
    CHECK(app.wins.n == n + 1 && vec_last(&app.wins)->tabs.n == 5);
    CHECK(vec_last(&app.wins)->active == 0 && win_tab(vec_last(&app.wins))->page);

    clear();
}

/**
 * Write the session with two windows and read it again.
 * @return (void)
 */
static void again(void) {
    Win* a = window("ab|cd");
    share(true);
    Win* b = win_new(NULL, true);
    PUMP();
    win_select(b, 0);
    split_add(a, a->tabs.p[2], a->tabs.p[3], EDGE_RIGHT, false);
    PUMP();
    app_save_session();
    Session s = {0};
    session_load(&app.prof, &s);
    CHECK(s.n == 2 && s.p[0].tabs.n == 5 && !s.p[0].same && s.p[1].same && !s.p[1].tabs.n);
    CHECK(s.p[1].active == b->active - favs_count(b, false));
    session_free(&s);
    app.quitting = true;
    while (app.wins.n)
        win_free(vec_last(&app.wins));
    app.quitting           = false;
    app.prof.set.same_tabs = false;
    app_open_initial(NULL, 0);
    PUMP();
    CHECK(app.wins.n == 1 && app.wins.p[0]->tabs.n == 5);
    app.quitting = true;
    win_free(app.wins.p[0]);
    app.quitting           = false;
    app.prof.set.same_tabs = true;
    app_open_initial(NULL, 0);
    PUMP();
    CHECK(app.wins.n == 2 && app.wins.p[0]->tabs.n == 5);
    IS(app.wins.p[0], "a*. b* c= d=! -");
    IS(app.wins.p[1], "a*! b*. c=. d=. -.");
    clear();
}

/**
 * Find windows as they were, each with its own tab in front, also when the file says nonsense.
 * @return (void)
 */
static void each_its_own(void) {
    Win* a = window("ab|cd");
    share(true);
    Win* b = win_new(NULL, true);
    PUMP();
    win_select(b, find(b, 'd'));
    win_select(a, find(a, 'a'));
    PUMP();
    app_save_session();
    for (int odd = 0; odd < 2; odd++) {
        app.quitting = true;
        while (app.wins.n)
            win_free(vec_last(&app.wins));
        app.quitting = false;
        if (odd) {
            Session s = {0};
            session_load(&app.prof, &s);
            CHECK(s.n == 2 && s.p[1].same);
            s.p[1].active = 2000000000;
            Buf out       = {0};
            session_put(&app.prof, &out, &s);
            session_free(&s);
            session_parse(&app.prof, &out, &s);
            CHECK(s.n == 2 && s.p[1].active == 2000000000);
            same_open(win_new(NULL, false), NULL, s.p[1].active, false);
            session_free(&s);
            buf_free(&out);
            CHECK(app.wins.n == 1 && win_tab(app.wins.p[0])->page);
            continue;
        }
        app_open_initial(NULL, 0);
        PUMP();
        CHECK(app.wins.n == 2);
        CHECK(win_tab(app.wins.p[0]) == app.wins.p[0]->tabs.p[find(app.wins.p[0], 'a')]);
        CHECK(win_tab(app.wins.p[1]) == app.wins.p[1]->tabs.p[find(app.wins.p[1], 'd')]);
    }
    clear();
}

/**
 * What erases pages or shows them again keeps each page in the window that shows it, and no picture
 * of it is left in another one.
 * @return (void)
 */
static void erased(void) {
    Win *a = window("abc"), *b = window("d");
    share(true);
    win_select(b, find(b, 'c'));
    win_select(a, find(a, 'c'));
    PUMP();
    Tab *here = win_tab(a), *there = win_tab(b);
    CHECK(here->page && there->away == AWAY_SHOWN);
    surface_free(there->still);
    there->still = surface_new(4, 4);
    pages_let_go(-1, S(""));
    CHECK(!here->page && !there->still);
    pages_show_again();
    PUMP();
    CHECK(win_tab(a) == here && here->page && win_tab(b) == there && !there->page);
    clear();
}

/**
 * Lock a space that two windows show and open it again: no picture of its pages is left, and the
 * window in front gets the page.
 * @return (void)
 */
static void locked(void) {
    secret_stand_in.owner = true;
    vec_push(&app.prof.set.spaces,
             (Space){.name = str_dupz(S("Bank")), .lock = 5, .open = true, .used = wall_ms()});
    Win *a = window("abc"), *b = window("d");
    share(true);
    win_select(b, find(b, 'c'));
    PUMP();
    app.front = a;
    CHECK(win_tab(a)->away == AWAY_SHOWN);
    surface_free(win_tab(a)->still);
    Tab* t   = win_tab(a);
    t->still = surface_new(4, 4);
    locks_shut(0);
    PUMP();
    CHECK(a->cover && b->cover && !t->still);
    locks_ask(0);
    PUMP();
    CHECK(!a->cover && !b->cover && win_tab(a)->page && win_tab(b)->away == AWAY_SHOWN);
    IS(a, "d. a b c!");
    clear();
    app.prof.set.spaces.p[0].lock = 0;
}

/**
 * A link that a rule sends to the tab of its site arrives there, whatever window has the page.
 * @return (void)
 */
static void by_a_rule(void) {
    Win *a = window("ab"), *b = window("c");
    share(true);
    win_select(b, find(b, 'a'));
    win_select(b, find(b, 'c'));
    PUMP();
    CHECK(a->tabs.p[find(a, 'a')]->away && !b->tabs.p[find(b, 'a')]->away);
    a->tabs.p[find(a, 'a')]->seen += 1e6;
    LinkRule r = {"a.test/", "", "", LINK_TAB, 0};
    CHECK(link_rule_put(-1, &r));
    links_start();
    link_arrived(S("https://a.test/deep"), S(""));
    PUMP();
    int n = 0;
    for (size_t i = 0; i < app.wins.n; i++)
        for (size_t k = 0; k < app.wins.p[i]->tabs.n; k++) {
            const Tab* t  = app.wins.p[i]->tabs.p[k];
            const char* u = t->pending ? t->pending : t->url;
            n += !t->away && !strcmp(u, "https://a.test/deep");
        }
    CHECK(n == 1 && a->tabs.n == 3 && b->tabs.n == 3);
    clear();
}

/**
 * Keep a tab and a folder for a while: all windows know until when, and what is over goes to the
 * archive once.
 * @return (void)
 */
static void kept_for_a_while(void) {
    Win *a = window("pq|cd"), *b = window("z");
    f64 soon = wall_ms() + DAY_MS;
    folder_put(a, folder_add(a, S("Trip"), NULL, a->space, 0, false), a->tabs.p[1]);
    share(true);
    int p = find(b, 'p');
    CHECK(b->tabs.p[p]->away);
    tab_keep(b, b->tabs.p[p], soon);
    folder_keep(b, b->folders.list.p[0], soon);
    PUMP();
    CHECK(a->tabs.p[find(a, 'p')]->till == soon && b->tabs.p[find(b, 'p')]->till == soon);
    CHECK(a->folders.list.p[0]->till == soon);
    pick_only(a, a->tabs.p[find(a, 'c')]);
    win_command(a, CMD_PIN);
    PUMP();
    pick_undo(a);
    PUMP();
    CHECK(a->folders.list.p[0]->till == soon && b->folders.list.p[0]->till == soon);
    size_t closed = app.closed.n, n = a->tabs.n;
    tab_keep(b, b->tabs.p[find(b, 'p')], wall_ms() - 1);
    folder_keep(b, b->folders.list.p[0], wall_ms() - 1);
    app.shelf.due = 0;
    shelf_run(now_ms());
    PUMP();
    CHECK(app.closed.n == closed + 2 && a->tabs.n == n - 2 && b->tabs.n == n - 2);
    CHECK(!a->folders.list.n && !b->folders.list.n);
    clear();
}

/**
 * The window that all follow no longer has a tab whose page is in another one: it is new again, and
 * comes to all windows, also to one that opens now.
 * @return (void)
 */
static void lost_in_one(void) {
    Win *a = window("ab"), *b = window("cd");
    share(true);
    Tab* t  = a->tabs.p[find(a, 'd')];
    Order l = {0}, gone = {0};
    CHECK(t->away);
    vec_push(&gone.items, (Item){.n = 1, .page = {{.id = t->id}}});
    order_take(a, &l);
    order_drop(&l, &gone, NULL);
    order_apply(a, &l);
    order_free(&l);
    order_free(&gone);
    t->same = 0;
    tab_bury(t);
    app.front = a;
    same_touch();
    Win* c = win_new(NULL, false);
    win_resize(c, 1200, 800, 2);
    same_open(c, NULL, 0, false);
    PUMP();
    CHECK(a->tabs.p[find(a, 'd')]->same && a->tabs.n == b->tabs.n && a->tabs.n == c->tabs.n);
    clear();
}

/**
 * The windows get tabs of their own while one of them drags: the drag does not bring back those
 * that are in the other window now.
 * @return (void)
 */
static void parted_in_a_drag(void) {
    Win *a = window("ab"), *b = window("cd");
    share(true);
    chrome_layout(b);
    chrome_settle(b);
    Rect r = chrome_rect(b, (HitId){H_TAB, find(b, 'a')});
    f32 x = r.x + 20, y = r.y + r.h / 2;
    win_mouse_move(b, x, y, (Mods){0}, x, y);
    win_mouse_down(b, x, y, 0, 1, (Mods){0}, x, y);
    for (int i = 1; i < 9; i++)
        win_mouse_move(b, x, y + (f32)i * 5, (Mods){0}, x, y + (f32)i * 5);
    CHECK(b->pick.dragged);
    app.front = a;
    share(false);
    size_t n = a->tabs.n + b->tabs.n;
    pick_back(b);
    PUMP();
    CHECK(a->tabs.n + b->tabs.n == n);
    clear();
}

/**
 * Private windows show neither the tabs of others nor those of each other.
 * @return (void)
 */
static void private_ones(void) {
    Win* a = window("ab");
    share(true);
    Win* b = win_new(NULL, true);
    PUMP();
    CHECK(a->same_in && b->tabs.n == 3);
    const size_t closed = app.closed.n;
    private_window(S("https://quokka.test/"));
    private_window(S("https://wombat.test/"));
    App* p = app_private();
    CHECK(p && p->prof.set.same_tabs && p->wins.n == 2);
    for (int i = 0; i < 3; i++)
        apps_pump(1);
    PUMP();
    CHECK(p->wins.p[0]->tabs.n == 1 && p->wins.p[1]->tabs.n == 1 && !p->wins.p[0]->same_in);
    CHECK(a->tabs.n == 3 && b->tabs.n == 3);
    app_enter(p);
    Win* w = p->wins.p[1];
    win_open(w, S("https://numbat.test/"), true, -1);
    win_focus(w, FOCUS_CHROME);
    win_command(w, CMD_PICK_ALL);
    win_command(w, CMD_CLOSE_TAB);
    CHECK(w->tabs.n == 1 && !w->toast.undo && !p->closed.n);
    while (p->wins.n)
        win_free(vec_last(&p->wins));
    CHECK(!p->kept.n);
    app_enter(app_home());
    apps_pump(1);
    apps_pump(1);
    CHECK(!app_private());
    CHECK(app.closed.n == closed);
    app_save_session();
    Session s = {0};
    session_load(&app.prof, &s);
    for (size_t i = 0; i < s.n; i++)
        for (size_t k = 0; k < s.p[i].tabs.n; k++)
            CHECK(!strstr(s.p[i].tabs.p[k].url, "bat.test"));
    session_free(&s);
    clear();
}

/**
 * Share 5,000 tabs between three windows; the limits are for processor time, wide enough for a
 * sanitizer.
 * @return (void)
 */
static void very_many(void) {
    Win *a = window("a"), *b = window("b"), *c = window("c");
    for (int i = 0; i < MANY - 3; i++) {
        char url[60], title[40];
        snprintf(url, sizeof url, "https://h%d.test/a/page", i);
        snprintf(title, sizeof title, "Page %d", i);
        Tab* t = tab_make(a, str_c(url), str_c(title));
        vec_push(&a->tabs, t);
    }
    f64 t0 = cpu_ms();
    share(true);
    f64 t1 = cpu_ms();
    CHECK(a->tabs.n == MANY && b->tabs.n == MANY && c->tabs.n == MANY);
    tab_pin(b->tabs.p[4000], true);
    PUMP();
    f64 t2 = cpu_ms();
    for (int i = 0; i < 20; i++) {
        win_select(c, i * 7);
        app_pump(1);
    }
    f64 t3   = cpu_ms();
    a->focus = FOCUS_CHROME;
    win_command(a, CMD_PICK_ALL);
    win_command(a, CMD_CLOSE_TAB);
    PUMP();
    f64 t4 = cpu_ms();
    CHECK(b->tabs.n < 5 && c->tabs.n < 5);
    toast_undo(a);
    PUMP();
    CHECK(b->tabs.n >= MANY - 2);
    share(false);
    f64 t5 = cpu_ms();
    printf("5,000 tabs in 3 windows: on %.1f ms, pin %.1f ms, choose %.2f ms, close all %.1f ms, "
           "undo and off %.1f ms\n",
           t1 - t0, t2 - t1, (t3 - t2) / 20, t4 - t3, t5 - t4);
    CHECK(t1 - t0 < 2000 && t2 - t1 < 500 && t3 - t2 < 2000 && t4 - t3 < 4000);
    clear();
}

/**
 * Run all of it in a profile of its own.
 * @return (int)
 */
int main(void) {
    char dir[] = "/tmp/cbsameXXXXXX";
    if (!mkdtemp(dir))
        return 1;
    bool busy;
    CHECK(app_init(dir, false, &busy));
    app.prof.set.sidebar = true;
    on_and_off();
    kept_for_a_while();
    bringing();
    arranging();
    closing();
    chosen();
    again();
    each_its_own();
    erased();
    by_a_rule();
    locked();
    lost_in_one();
    parted_in_a_drag();
    private_ones();
    very_many();
    app_free();
    char rm[80];
    snprintf(rm, sizeof rm, "rm -rf %s", dir);
    if (system(rm)) {
    }
    TEST_DONE();
}
