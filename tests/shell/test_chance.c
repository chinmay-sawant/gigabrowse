#define FAKE_ENGINE_NO_MAIN
#include "rows.h"
int chance_menu(Win* w, f32 x, f32 y, const MenuItem* it, int n);
#define plat_menu chance_menu
#include "../../src/shell/dragout.h"
#include "../../src/shell/pick_do.c"
#undef plat_menu
#include "../../src/shell/access.h"
#include "../../src/shell/same.h"
#include "../../src/shell/vault.h"

static u32 seed = 4711;
static bool may_close;
static bool from_fav;
static Map loved;
static int chosen, dragged, undone, reopened, deepest, widest;

/**
 * Return a number at random, the same ones in every run.
 * @param n (int)
 * @return (int) 0 to n - 1
 */
static int rnd(int n) {
    seed = seed * 1103515245u + 12345u;
    return (int)(seed >> 16 & 0x7fff) % n;
}

/**
 * Stand in for plat_menu: choose any item, but not one that closes tabs.
 * @param w (Win*)
 * @param x (f32)
 * @param y (f32)
 * @param it (const MenuItem*)
 * @param n (int)
 * @return (int)
 */
int chance_menu(Win* w, f32 x, f32 y, const MenuItem* it, int n) {
    int i = rnd(n);
    return it[i].title && !it[i].disabled && it[i].id != DO_CLOSE ? it[i].id : 0;
}

/**
 * Order texts, for qsort.
 * @param a (const void*) const char**
 * @param b (const void*) const char**
 * @return (int)
 */
static int by_text(const void* a, const void* b) {
    return strcmp(*(const char* const*)a, *(const char* const*)b);
}

/**
 * Write down the addresses of all tabs there are, sorted, but for empty ones and those that are or
 * were favorites.
 * @param out (Buf*)
 * @return (void)
 */
static void census(Buf* out) {
    VEC(const char*) all = {0};
    size_t was           = loved.n;
    for (size_t i = 0; i < app.wins.n; i++)
        for (size_t k = 0; k < app.wins.p[i]->tabs.n; k++) {
            const Tab* t = app.wins.p[i]->tabs.p[k];
            if (t->away)
                continue;
            if (t->fav)
                map_set(&loved, str_c(t->url), (void*)1);
            if (!map_has(&loved, str_c(t->url)) && !pages_is_new_tab(str_c(t->url)))
                vec_push(&all, t->url);
        }
    if (all.n)
        qsort(all.p, all.n, sizeof *all.p, by_text);
    out->n = 0;
    for (size_t i = 0; i < all.n; i++)
        buf_printf(out, "%s ", all.p[i]);
    vec_free(&all);
    may_close |= loved.n != was;
}

/**
 * Write down all that Undo has to bring back: the windows with their folders, views and tabs.
 * @param out (Buf*)
 * @return (void)
 */
static void portrait(Buf* out) {
    VEC(char*) all = {0};
    for (size_t i = 0; i < app.wins.n; i++) {
        Win* w  = app.wins.p[i];
        Order l = {0};
        Buf b   = {0};
        order_take(w, &l);
        for (size_t k = 0; k < l.items.n; k++) {
            const Item* x = &l.items.p[k];
            buf_printf(&b, "%d.%d%s", x->space, x->level, x->pinned ? "*" : "");
            if (x->folder)
                buf_printf(&b, "[%s%s]", x->name, x->shut ? " shut" : "");
            for (int p = 0; p < x->n; p++)
                buf_printf(&b, " %s(%s)", x->page[p].t->url,
                           x->page[p].home ? x->page[p].home : "");
            if (x->n > 1)
                split_write(&x->plan, &b);
            buf_puts(&b, S("; "));
        }
        if (!from_fav)
            buf_printf(&b, "on %s in %d", win_behind(w)->url, w->space);
        buf_putc(&b, '\n');
        buf_putc(&b, 0);
        vec_push(&all, b.p);
        order_free(&l);
    }
    if (all.n)
        qsort(all.p, all.n, sizeof *all.p, by_text);
    out->n = 0;
    for (size_t i = 0; i < all.n; i++) {
        buf_puts(out, str_c(all.p[i]));
        free(all.p[i]);
    }
    vec_free(&all);
}

/**
 * Check one tab: its window and its view know it, and it is in one place only.
 * @param w (Win*)
 * @param i (size_t)
 * @return (bool)
 */
static bool fits(Win* w, size_t i) {
    const Tab* t = w->tabs.p[i];
    bool ok      = t->win == w && !t->leaving && (!t->pinned || t->home) && !(t->page && t->memo) &&
                   !t->gone && !(t->away && (t->page || t->memo));
    for (int k = 0; k < split_count(t); k++) {
        const Tab* m = split_tab(t, k);
        ok           = ok && m->win == w && m->split == t->split && m->space == t->space &&
                       m->pinned == t->pinned && tabs_find(w, m) >= 0;
    }
    for (size_t k = 0; ok && k < app.dead.n; k++)
        ok = app.dead.p[k] != t;
    for (size_t k = 0; ok && k < i; k++)
        ok = w->tabs.p[k] != t && w->tabs.p[k]->id != t->id &&
             (!t->same || w->tabs.p[k]->same != t->same);
    return ok;
}

/**
 * Check one window: a tab of its space is on the screen, and all tabs and folders fit together.
 * @param w (Win*)
 * @return (bool)
 */
static bool whole(Win* w) {
    if (!w->tabs.n || w->active < 0 || (size_t)w->active >= w->tabs.n) {
        fprintf(stderr, "%d of %zu tabs is active\n", w->active, w->tabs.n);
        return false;
    }
    bool ok = w->cover ? win_behind(w)->fav || win_behind(w)->space == w->space
                       : win_tab(w)->page || win_tab(w)->away == AWAY_SHOWN;
    if (!ok)
        fprintf(stderr, "in space %d is %s, a page %d; active is %s of %d\n", w->space,
                win_tab(w)->url, win_tab(w)->page != NULL, win_behind(w)->url,
                win_behind(w)->space);
    if (app.prof.set.sidebar && !w->cover && !sound(w)) {
        fprintf(stderr, "the folders do not fit: %s of %d fav %d tw %g in %d, last \"%s\"\n",
                win_base(w)->url, win_base(w)->space, win_base(w)->fav, (f64)win_base(w)->tw,
                w->space, w->toast.text);
        for (size_t k = 0; k < w->tabs.n; k++)
            if (w->tabs.p[k]->pinned && !in_place(w, k) && !w->tabs.p[k]->fav)
                fprintf(stderr, "tab %zu %s\n", k, w->tabs.p[k]->url);
        ok = false;
    }
    for (size_t i = 0; ok && i < w->tabs.n; i++) {
        ok     = fits(w, i);
        widest = MAX(widest, split_count(w->tabs.p[i]));
        if (!ok) {
            const Tab* t = w->tabs.p[i];
            fprintf(stderr, "tab %zu of %zu: %s, page %d memo %d away %d same %d gone %d ", i,
                    w->tabs.n, t->url, t->page != NULL, t->memo != NULL, t->away, t->same, t->gone);
            fprintf(stderr, "leaving %d home %d fav %d of %d\n", t->leaving, t->home != NULL,
                    t->fav, split_count(t));
        }
    }
    for (size_t i = 0; i < w->folders.list.n; i++)
        deepest = MAX(deepest, w->folders.list.p[i]->level + 1);
    return ok;
}

/**
 * Check that windows with the same tabs have all of them, and that each page is in one of these.
 * @return (bool)
 */
static bool shares(void) {
    size_t tabs = 0, pages = 0, windows = 0, most = 0;
    bool ok = true;
    for (size_t i = 0; i < app.wins.n; i++) {
        const Win* w = app.wins.p[i];
        size_t n     = 0;
        if (!w->same_in)
            continue;
        for (size_t k = 0; k < w->tabs.n; k++) {
            const Tab* t = w->tabs.p[k];
            n += !t->fav;
            pages += !t->fav && !t->away;
            ok = ok && (t->fav || t->same);
        }
        windows++;
        tabs += n;
        most = MAX(most, n);
    }
    ok = ok && tabs == windows * most && pages == most;
    if (!ok)
        fprintf(stderr, "%zu windows share %zu tabs of %zu, %zu pages\n", windows, tabs, most,
                pages);
    return ok;
}

/**
 * Return a point: on a row of the list most of the time, or elsewhere, also out of the window.
 * @param w (Win*)
 * @return (Point) not one where a click closes or loads a page
 */
static Point spot(Win* w) {
    chrome_layout(w);
    chrome_settle(w);
    for (int tries = 0; tries < 20; tries++) {
        Rect r = chrome_rect(w, (HitId){H_TAB, rnd((int)w->tabs.n)});
        if (w->folders.list.n && !rnd(3))
            r = folder_rect(w, rnd((int)w->folders.list.n));
        Point p = {r.x + 12 + (f32)rnd(MAX(1, (int)r.w / 2)),
                   r.y + (f32)rnd(MAX(1, (int)r.h + 4)) - 2};
        if (!rnd(8))
            p = (Point){(f32)rnd(1400) - 100, (f32)rnd(1000) - 100};
        u8 k = chrome_hit(w, p.x, p.y).kind;
        if (k == H_TAB || k == H_FOLDER || k == H_PAGE || k == H_CHROME || k == H_NEW_TAB || !k)
            return p;
    }
    return (Point){0, 0};
}

/**
 * Do something that can happen while a tab is being dragged.
 * @param w (Win*)
 * @param op (int)
 * @return (void)
 */
static void meanwhile(Win* w, int op) {
    const KeyInfo esc = {.key = S("Escape")};
    Win* o            = app.wins.p[rnd((int)app.wins.n)];
    if (op == 0)
        win_edit(w, "cancelOperation");
    else if (op < 3)
        win_key(w, &esc, true);
    else if (op == 3)
        win_open(o, S(""), rnd(2), -1);
    else if (op == 4)
        win_select(o, rnd((int)o->tabs.n));
    else if (op == 5)
        app_pump(1);
    else if (op == 6)
        locks_shut(1);
}

/**
 * Press, perhaps move, and let go.
 * @param w (Win*)
 * @return (void)
 */
static void with_mouse(Win* w) {
    Mods m  = {.meta = !rnd(3), .shift = !rnd(4)};
    Point p = spot(w);
    int b   = rnd(12) ? 0 : 2;
    win_mouse_move(w, p.x, p.y, m, 0, 0);
    if (chrome_hit(w, p.x, p.y).kind == H_TAB_CLOSE)
        return;
    win_mouse_down(w, p.x, p.y, b, 1, m, 0, 0);
    for (int i = rnd(3) ? 0 : 1 + rnd(5); i > 0 && !w->closing; i--) {
        Point q = spot(w);
        win_mouse_move(w, q.x, q.y, m, 0, 0);
        win_frame(w, now_ms());
        dragged += w->pick.held && w->drag.moved;
        meanwhile(w, rnd(40));
        p = q;
    }
    bool out = !w->closing && w->drag.on && w->drag.moved && !rnd(4);
    if (out)
        dragout_to(w, app.wins.p[rnd((int)app.wins.n)]);
    if (!w->closing && (!out || w->drag.on))
        win_mouse_up(w, p.x, p.y, b, 1, m, 0, 0);
}

/**
 * Press keys on the list of tabs.
 * @param w (Win*)
 * @return (void)
 */
static void with_keys(Win* w) {
    static const char* const keys[] = {"moveDown",
                                       "moveUp",
                                       "moveLeft",
                                       "moveRight",
                                       "moveUpAndModifySelection",
                                       "moveDownAndModifySelection",
                                       "moveRightAndModifySelection",
                                       "moveToEndOfDocumentAndModifySelection",
                                       "selectAll",
                                       "cancelOperation",
                                       "insertNewline",
                                       "undo"};
    access_enter(w, (HitId){H_TAB, rnd((int)w->tabs.n)});
    for (int i = rnd(5); i >= 0 && !w->closing; i--)
        win_edit(w, keys[rnd(ARRAY_LEN(keys))]);
}

/**
 * Put the folder of one place into another, or take it out.
 * @param w (Win*)
 * @return (void)
 */
static void nest(Win* w) {
    int n = (int)w->folders.list.n;
    if (!n || w->cover)
        return;
    Folder *a = w->folders.list.p[rnd(n)], *b = w->folders.list.p[rnd(n)];
    if (rnd(4) && a->space == b->space)
        folder_nest(w, a, rnd(5) ? b : NULL);
    else
        folder_toggle(w, rnd(n));
}

/**
 * Run a command, or change what all windows have in common.
 * @param w (Win*)
 * @return (void)
 */
static void with_command(Win* w) {
    static const int cmds[] = {CMD_PIN,      CMD_FOLDER_TAB, CMD_MOVE_TAB_WINDOW, CMD_RELOAD,
                               CMD_BOOKMARK, CMD_SPACE_NEXT, CMD_NEXT_TAB,        CMD_COPY_URL,
                               CMD_PICK_ALL, CMD_FOLDER_NEW, CMD_PANE_OUT,        CMD_FAV};
    int op                  = rnd(20);
    bool ck;
    if (op < (int)ARRAY_LEN(cmds)) {
        bool wide = cmds[op] == CMD_MOVE_TAB_WINDOW && app.wins.n > 4;
        if (!wide && win_command_enabled(w, cmds[op], &ck))
            win_command(w, cmds[op]);
    } else if (op == 12)
        app.prof.set.sidebar = rnd(4) > 0;
    else if (op == 13 && w->tabs.p[0]->page && tab_may_sleep(w->tabs.p[0]))
        tab_sleep(w->tabs.p[0]);
    else if (op == 14 && w->toast.undo == UNDO_PICK)
        toast_undo(w);
    else if (op == 15)
        app_save_session();
    else if (op == 16)
        locks_shut(1);
    else if (op < 19)
        nest(w);
    else if (!w->cover)
        split_add(w, win_base(w), w->tabs.p[rnd((int)w->tabs.n)], (PaneEdge)rnd(4), rnd(2));
}

/**
 * Choose some rows by keyboard.
 * @param w (Win*)
 * @return (bool)
 */
static bool choose_some(Win* w) {
    if (w->cover)
        return false;
    access_enter(w, (HitId){H_TAB, rnd((int)w->tabs.n)});
    if (!rnd(6))
        win_edit(w, "selectAll");
    for (int i = rnd(6); i >= 0; i--)
        win_edit(w, rnd(3) ? "moveDownAndModifySelection" : "moveUpAndModifySelection");
    return pick_count(w) > 0;
}

/**
 * Find a window that can take back what was done.
 * @return (Win*) or NULL
 */
static Win* with_step(void) {
    for (size_t i = 0; i < app.wins.n; i++)
        if (app.wins.p[i]->toast.undo == UNDO_PICK)
            return app.wins.p[i];
    return NULL;
}

/**
 * Do something to chosen tabs and take it back: everything is as it was.
 * @param w (Win*)
 * @param wild (bool) pages close themselves, so that it is not
 * @return (bool)
 */
static bool there_and_back(Win* w, bool wild) {
    static const int cmds[] = {CMD_CLOSE_TAB,       CMD_CLOSE_TAB,  CMD_PIN,  CMD_FOLDER_TAB,
                               CMD_MOVE_TAB_WINDOW, CMD_FOLDER_NEW, CMD_SPLIT};

    Buf was = {0}, now = {0};
    if (!choose_some(w))
        return true;
    for (size_t i = 0; i < app.wins.n; i++)
        pick_forget(app.wins.p[i]);
    from_fav = false;
    for (size_t i = 0; i < app.wins.n; i++)
        from_fav |= win_behind(app.wins.p[i])->fav != 0;
    portrait(&was);
    if (rnd(2)) {
        int cmd = cmds[rnd(ARRAY_LEN(cmds))];
        if (cmd != CMD_FOLDER_NEW)
            win_command(w, cmd);
        else {
            Win* o = app.wins.p[rnd((int)app.wins.n)];
            pick_to_window(w, o);
        }
    } else {
        int r = 0;
        for (size_t i = 0; i < w->tabs.n && !r; i++)
            r = pick_has(w, w->tabs.p[i]) && pick_menu(w, (int)i, 0, 0);
    }
    for (int i = rnd(3); i > 0; i--)
        app_pump(1);
    Win* o               = with_step();
    const PickStep* done = o ? o->pick.step : NULL;
    if (done && done->gone.n && vec_last(&done->gone).shut && app.closed.n && !rnd(3) &&
        vec_last(&app.closed).tab == vec_last(&done->gone).id) {
        reopen_tab(o, rnd(2), rnd(2));
        app_pump(1);
        wild = true;
        reopened++;
        o = with_step();
    }
    bool ok = true;
    if (o) {
        const char* did = str_dupz(str_c(o->toast.text));
        toast_undo(o);
        app_pump(1);
        portrait(&now);
        undone++;
        ok = wild || str_eq(buf_str(&was), buf_str(&now));
        if (!ok)
            fprintf(stderr, "%s, was\n" STR_FMT "\nand is\n" STR_FMT "\n", did,
                    STR_ARG(buf_str(&was)), STR_ARG(buf_str(&now)));
        free((char*)did);
    }
    buf_free(&was);
    buf_free(&now);
    return ok;
}

/**
 * Open a window with tabs: pinned ones in folders in folders, a view, others in a second space.
 * @return (void)
 */
static void open_window(void) {
    static int names;
    Win* w = win_new(NULL, false);
    Tab* t[12];
    win_resize(w, 1200, 800, 2);
    for (int i = 0; i < 12; i++, names++) {
        char url[60];
        snprintf(url, sizeof url, "https://t%04d.test/%s", names, i % 5 ? "" : "\xD9\x85");
        t[i] = win_open(w, str_c(url), true, -1);
    }
    for (int i = 0; i < 6; i++)
        tab_pin(t[i], true);
    Folder* a = folder_add(w, S("Outer"), NULL, w->space, 0, false);
    Folder* b = folder_add(w, S("Inner"), a, w->space, 0, rnd(2));
    folder_add(w, S("Empty"), b, w->space, 0, false);
    folder_put(w, a, t[0]);
    folder_put(w, b, t[1]);
    folder_put(w, b, t[2]);
    split_add(w, t[2], t[3], EDGE_RIGHT, false);
    split_add(w, t[2], t[4], EDGE_BOTTOM, false);
    split_add(w, t[2], t[5], EDGE_BOTTOM, true);
    split_add(w, t[2], t[8], EDGE_LEFT, false);
    split_add(w, t[6], t[7], EDGE_LEFT, false);
    tab_to_space(w, tabs_find(w, t[10]), 1);
    tab_to_space(w, tabs_find(w, t[11]), 2);
}

/**
 * Do one thing at random.
 * @param w (Win*)
 * @param wild (bool)
 * @return (bool) false when Undo did not bring back what was there
 */
static bool step(Win* w, bool wild) {
    int op = rnd(10);
    if (op < 4)
        with_mouse(w);
    else if (op < 6)
        with_keys(w);
    else if (op < 8)
        with_command(w);
    else
        return there_and_back(w, wild);
    return true;
}

/**
 * Do things at random and check all windows after each.
 * @param steps (int)
 * @param wild (bool) pages close themselves when the focus comes or goes, or object to leaving
 * @param shared (bool) the setting for the same tabs in all windows goes on and off
 * @return (void)
 */
static void run(int steps, bool wild, bool shared) {
    Buf was = {0}, now = {0};
    for (int i = 0; i < 3; i++)
        open_window();
    os_sleep(50);
    app_pump(1);
    census(&was);
    bool ok = true;
    for (int i = 0; i < steps && ok; i++) {
        bool fresh = app.wins.n < 2;
        while (app.wins.n < 2)
            open_window();
        if (wild || fresh)
            census(&was);
        may_close           = false;
        fake.closes_blurred = wild && !rnd(8);
        fake.closes_focused = wild && !rnd(12);
        fake.holds          = wild && !rnd(6);
        if (shared && !rnd(12)) {
            app.prof.set.same_tabs = !app.prof.set.same_tabs;
            same_touch();
            app_pump(1);
        }
        ok                  = step(app.wins.p[rnd((int)app.wins.n)], wild || shared);
        fake.closes_blurred = fake.closes_focused = fake.holds = false;
        app_pump(1);
        for (size_t k = 0; k < app.wins.n; k++) {
            win_frame(app.wins.p[k], now_ms());
            ok &= whole(app.wins.p[k]);
            chosen += pick_count(app.wins.p[k]) > 1;
        }
        ok &= app.same.touched || shares();
        census(&now);
        ok &= may_close || wild || str_eq(buf_str(&was), buf_str(&now));
        if (!ok)
            fprintf(stderr, "step %d\n" STR_FMT "\n" STR_FMT "\n", i, STR_ARG(buf_str(&was)),
                    STR_ARG(buf_str(&now)));
        Buf keep = was;
        was      = now;
        now      = keep;
    }
    CHECK(ok);
    app.prof.set.same_tabs = false;
    same_touch();
    app_pump(1);
    while (app.wins.n)
        win_free(vec_last(&app.wins));
    app_pump(1);
    session_free(&app.kept);
    buf_free(&was);
    buf_free(&now);
}

/**
 * Run all of it in a profile of its own.
 * @param n (int)
 * @param arg (char**) a number to begin with, and how many steps
 * @return (int)
 */
int main(int n, char** arg) {
    seed       = n > 1 ? (u32)atoi(arg[1]) : seed;
    int steps  = n > 2 ? atoi(arg[2]) : 2000;
    char dir[] = "/tmp/cbchanceXXXXXX";
    if (!mkdtemp(dir))
        return 1;
    bool busy;
    CHECK(app_init(dir, false, &busy));
    secret_stand_in.owner = true;
    app.prof.set.sidebar  = true;
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Home"))});
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Bank")), .lock = 5, .open = true});
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Work")), .jar = jar_new()});
    run(steps, false, false);
    run(steps, true, false);
    run(steps, false, true);
    run(steps, true, true);
    printf("chosen %d, dragged %d, taken back %d, reopened %d, %d folders deep, views of %d\n",
           chosen, dragged, undone, reopened, deepest, widest);
    CHECK(chosen > steps / 20 && dragged > steps / 200 && undone > steps / 100 && deepest > 2 &&
          widest == PANE_MAX);
    app_free();
    map_free(&loved);
    char rm[80];
    snprintf(rm, sizeof rm, "rm -rf %s", dir);
    if (system(rm)) {
    }
    TEST_DONE();
}
