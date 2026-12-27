#include "dev.h"
#include "pick.h"
#include "same.h"
#include "window_priv.h"
#include "live.h"
#include "shelf.h"
#include "release.h"
#include <limits.h>
#include <math.h>
#include <stdio.h>

#define STALE_MS (24 * 36e5)
#define TOAST_MS 5000
#define UNDO_AWAKE 10

/**
 * Find the tab that shows a page or has it in a frame. The popup of an extension is a preview.
 * @param p (Page*)
 * @return (Tab*) or NULL
 */
Tab* tab_of_page(Page* p) {
    Page* top = page_top(p);
    for (size_t i = 0; i < app.wins.n; i++) {
        Win* w = app.wins.p[i];
        if (w->peek && w->peek->page == top)
            return w->peek;
        for (size_t k = 0; k < w->tabs.n; k++)
            if (tab_web_page(w->tabs.p[k]) == top)
                return w->tabs.p[k];
    }
    return NULL;
}

/**
 * Tell whether a tab is in the lists of the space on show: one stands for a view of several, and a
 * favorite is there with the sign-ins it has in that space.
 * @param w (const Win*)
 * @param t (const Tab*)
 * @return (bool)
 */
bool tab_shown(const Win* w, const Tab* t) {
    if (w->cover || !split_leads(t))
        return false;
    return t->fav ? t->jar_own || t->jar == space_jar(w->space) : t->space == w->space;
}

/**
 * Return the index of a tab in its window, or -1.
 * @param w (const Win*)
 * @param t (const Tab*)
 * @return (int)
 */
int tabs_find(const Win* w, const Tab* t) {
    for (size_t i = 0; i < w->tabs.n; i++)
        if (w->tabs.p[i] == t)
            return (int)i;
    return -1;
}

/**
 * Return the index of the n-th tab of the space on show, but for those in closed folders, or -1.
 * @param w (const Win*)
 * @param n (int)
 * @return (int)
 */
int tabs_nth(const Win* w, int n) {
    for (size_t i = 0; i < w->tabs.n; i++)
        if (tab_shown(w, w->tabs.p[i]) && !tab_folded(w->tabs.p[i]) && n-- == 0)
            return (int)i;
    return -1;
}

/**
 * Return the index of the tab before or after the active one in the space, around the ends.
 * @param w (const Win*)
 * @param by (int) 1 or -1
 * @return (int)
 */
int tabs_step(const Win* w, int by) {
    int n = (int)w->tabs.n, i = w->active;
    for (int k = 0; k < n; k++) {
        i = (i + by + n) % n;
        if (tab_shown(w, w->tabs.p[i]) && !tab_folded(w->tabs.p[i]))
            return i;
    }
    return w->active;
}

/**
 * Count the pinned or the other tabs of the space on show, but for favorites.
 * @param w (const Win*)
 * @param pinned (bool)
 * @return (int)
 */
int tabs_count(const Win* w, bool pinned) {
    int n = 0;
    for (size_t i = 0; i < w->tabs.n; i++)
        n += !w->tabs.p[i]->fav && w->tabs.p[i]->pinned == pinned && tab_shown(w, w->tabs.p[i]);
    return n;
}

/**
 * Pin or unpin a tab and those in its view where they are, remembering their addresses as the ones
 * to return to.
 * @param t (Tab*)
 * @param on (bool)
 * @return (void)
 */
static void set_pinned(Tab* t, bool on) {
    bool was = t->pinned;
    for (int i = 0; was != on && i < split_count(t); i++) {
        Tab* m    = split_tab(t, i);
        m->pinned = on;
        m->till   = 0;
        if (on && m->home)
            continue;
        free(m->home);
        m->home = on ? str_dupz(tab_url(m)) : NULL;
        set_z(&m->home_title, on && !m->failed ? str_c(m->title) : S(""));
    }
}

/**
 * Move a tab to a place among the pinned or the other tabs of its space.
 * @param w (Win*)
 * @param t (Tab*)
 * @param pinned (bool)
 * @param rank (int) counted without t; too large means the end
 * @return (void)
 */
void tabs_place(Win* w, Tab* t, bool pinned, int rank) {
    if (tabs_find(w, t) < 0)
        return;
    t           = split_head(t);
    Tab* active = w->tabs.p[w->active];
    Folder* was = folder_leave(t);
    split_scatter(w, t);
    vec_remove(&w->tabs, (size_t)tabs_find(w, t));
    set_pinned(t, pinned);
    size_t to = 0, pins = 0;
    while (pins < w->tabs.n && w->tabs.p[pins]->pinned)
        pins++;
    size_t end = pinned ? pins : w->tabs.n;
    for (to = pinned ? (size_t)favs_count(w, false) : pins; to < end; to++)
        if (tab_shown(w, w->tabs.p[to]) && rank-- == 0)
            break;
    vec_insert(&w->tabs, to, t);
    if (pinned)
        folder_join(t, was);
    split_gather(w);
    w->active = tabs_find(w, active);
    session_touch();
    win_dirty(w, DIRTY_UI);
}

/**
 * Put tabs that are in no list yet into a window at once: pinned ones after the pinned ones there,
 * the others at the end.
 * @param w (Win*)
 * @param v (Tab* const*)
 * @param n (size_t)
 * @return (void)
 */
void tabs_take(Win* w, Tab* const* v, size_t n) {
    Tab* active = win_behind(w);

    VEC(Tab*) rest = {0};
    size_t pins    = 0;
    while (pins < w->tabs.n && w->tabs.p[pins]->pinned)
        pins++;
    vec_reserve(&rest, w->tabs.n - pins + n);
    for (size_t i = pins; i < w->tabs.n; i++)
        vec_push(&rest, w->tabs.p[i]);
    vec_reserve(&w->tabs, w->tabs.n + n);
    w->tabs.n = pins;
    for (size_t i = 0; i < n; i++)
        if (v[i]->pinned)
            vec_push(&w->tabs, v[i]);
        else
            vec_push(&rest, v[i]);
    for (size_t i = 0; i < rest.n; i++)
        vec_push(&w->tabs, rest.p[i]);
    vec_free(&rest);
    w->active = active ? tabs_find(w, active) : 0;

    for (size_t i = 0; i < n; i++)
        addr_sync(v[i]);
}

/**
 * Return the tab of the space that was seen last, other than one.
 * @param w (const Win*)
 * @param but (const Tab*)
 * @return (Tab*)
 */
Tab* tabs_recent(const Win* w, const Tab* but) {
    Tab* best = NULL;
    for (size_t i = 0; i < w->tabs.n; i++) {
        Tab* t = w->tabs.p[i];
        if (t != but && tab_shown(w, t) && (t->away || t->page || t->memo) && t->away != AWAY_OFF &&
            (!best || t->seen > best->seen))
            best = t;
    }
    return best;
}

/**
 * Pin a tab after the pinned ones, or unpin it before the others.
 * @param t (Tab*)
 * @param on (bool)
 * @return (void)
 */
void tab_pin(Tab* t, bool on) {
    if (t->win && t->pinned != on && !t->fav)
        tabs_place(t->win, t, on, on ? INT_MAX : 0);
}

/**
 * Take the page from a tab, asleep or not, and all that was about it; it loads its address when it
 * shows. Never while a page is on the stack.
 * @param t (Tab*)
 * @return (void)
 */
void tab_clear(Tab* t) {
    if (t->src_req)
        net_cancel(t->src_req);
    t->src_req = NULL;
    print_forget(t);
    reader_drop(t);
    player_gone(t);
    dev_tab_gone(t);
    if (t->page)
        PG(page_free(t->page));
    page_state_free(t->memo);
    t->article_doc = NULL;
    t->counted     = 0;
    t->page        = NULL;
    t->memo        = NULL;
    t->loading = t->failed = t->failing = t->addr_dirty = t->read_again = false;
    t->bar = t->bar_a = 0;
    t->blocked        = 0;
    free(t->pending);
    t->pending = NULL;
    set_z(&t->status, S(""));
}

/**
 * Take the page from a tab of a window, which loads its address when it shows.
 * @param t (Tab*)
 * @return (void)
 */
void tab_drop_page(Tab* t) {
    tab_clear(t);
    app.trim_due = now_ms() + 700;
    session_touch();
    win_dirty(t->win, DIRTY_UI | DIRTY_PAGES);
}

/**
 * Take the page from a pinned tab, which keeps its place and returns to its home address.
 * @param t (Tab*)
 * @return (bool) false while a page is on the stack
 */
bool tab_unload(Tab* t) {
    if (app.in_page || !t->win)
        return false;
    tab_drop_page(t);
    if (!t->home || str_eq(str_c(t->home), str_c(t->url)))
        return true;
    Str home = str_c(t->home);
    if (!str_eq(url_site_of(home), url_site_of(str_c(t->url)))) {
        if (t->icon)
            surface_free(t->icon);
        t->icon        = NULL;
        t->icon_sought = false;
    }
    set_z(&t->url, home);
    bool known = t->home_title && *t->home_title;
    set_z(&t->title, known ? str_c(t->home_title) : profile_title(&app.prof, home));
    return true;
}

/**
 * Return the number of spaces, at least one.
 * @return (int)
 */
int space_count(void) { return MAX(1, (int)app.prof.set.spaces.n); }

/**
 * Return the name of a space.
 * @param i (int)
 * @return (Str)
 */
Str space_name(int i) {
    return i >= 0 && i < (int)app.prof.set.spaces.n ? str_c(app.prof.set.spaces.p[i].name)
                                                    : S("Tabs");
}

/**
 * Return the color with an index; 0 stands for no tint.
 * @param color (int)
 * @return (Color)
 */
Color space_color(int color) {
    static const u32 rgb[SPACE_COLORS] = {0x8e8e93, 0x3b82f6, 0x22a565, 0xf08a24,
                                          0xe0559a, 0x8b5cf6, 0x14a3a8, 0xe5484d};
    return col_hex(rgb[CLAMP(color, 0, SPACE_COLORS - 1)]);
}

/**
 * Return the color index of a space.
 * @param i (int)
 * @return (int)
 */
int space_tint(int i) {
    return i >= 0 && i < (int)app.prof.set.spaces.n ? app.prof.set.spaces.p[i].color : 0;
}

/**
 * Redraw every window after a change of the list of spaces, and save the list.
 * @return (void)
 */
void spaces_changed(void) {
    profile_save_settings(&app.prof);
    session_touch();
    for (size_t i = 0; i < app.wins.n; i++) {
        plat_backdrop(app.wins.p[i]);
        win_dirty(app.wins.p[i], DIRTY_UI);
    }
}

/**
 * Return the tab of a space that was seen last, but no entry of a feed that was never opened.
 * @param w (const Win*)
 * @param i (int)
 * @return (int) its index, or -1 when the space is empty
 */
int space_last(const Win* w, int i) {
    int best = -1;
    for (size_t k = 0; k < w->tabs.n; k++)
        if (w->tabs.p[k]->space == i && split_leads(w->tabs.p[k]) &&
            w->tabs.p[k]->away != AWAY_SHOWN && !live_unopened(w->tabs.p[k]) &&
            (best < 0 || w->tabs.p[k]->seen > w->tabs.p[best]->seen))
            best = (int)k;
    return best;
}

/**
 * Show a space: the tab that was active in it, or a new one when it is empty.
 * @param w (Win*)
 * @param i (int)
 * @return (void)
 */
void space_select(Win* w, int i) {
    if (i < 0 || i >= space_count() || i == w->space)
        return;
    swipe_drop(w);
    int best             = space_last(w, i);
    w->scrolls[w->space] = w->tab_scroll;
    w->tab_scroll        = w->scrolls[i];
    if (best >= 0)
        win_select(w, best);
    else {
        if (w->peek)
            peek_close(w);
        locks_uncover(w);
        w->space = i;
        win_open(w, S(""), true, -1);
    }
    plat_backdrop(w);
    if (w->cover) {
        access_say(w, tr("Space " STR_FMT ", locked"), STR_ARG(space_name(i)));
        return;
    }
    int n = tabs_count(w, true) + tabs_count(w, false);
    access_say(w, trn((u64)n, "Space " STR_FMT ", %d tab", "Space " STR_FMT ", %d tabs"),
               STR_ARG(space_name(i)), n);
}

/**
 * Bring the number of the space of a tab up to date after one was removed.
 * @param t (Tab*) or NULL
 * @param i (int) that one
 * @param to (int) where its tabs go
 * @return (void)
 */
static void space_shift(Tab* t, int i, int to) {
    if (t)
        t->space = t->space == i ? to : t->space > i ? t->space - 1 : t->space;
}

/**
 * Remove a space from every window; its tabs move to the one before it.
 * @param i (int)
 * @return (void)
 */
void space_remove(int i) {
    int to = MAX(0, i - 1);
    for (size_t k = 0; k < app.wins.n; k++) {
        Win* w = app.wins.p[k];
        pick_clear(w);
        pick_forget(w);
        folders_merge(w, to);
        for (size_t j = 0; j < w->tabs.n; j++)
            space_shift(w->tabs.p[j], i, to);
        space_shift(w->peek, i, to);
        space_shift(w->cover, i, to);
        w->space = w->space == i ? to : w->space > i ? w->space - 1 : w->space;
        memmove(w->scrolls + i, w->scrolls + i + 1, (size_t)(SPACE_MAX - 1 - i) * sizeof(f32));
    }
    archive_space_gone(i, to);
    link_space_gone(i, to);
    int jar = space_jar(i);
    free(app.prof.set.spaces.p[i].name);
    vec_remove(&app.prof.set.spaces, (size_t)i);
    spaces_changed();
    jars_fit();
    if (!jar_used(jar))
        jar_erase(jar);
}

/**
 * Remove a space after asking, if that also erases the sign-ins that only it had.
 * @param w (Win*)
 * @param i (int)
 * @return (void)
 */
void space_drop(Win* w, int i) {
    Buf others = {0}, head = {0};
    jar_names(space_jar(i), i, &others);
    buf_printf(&head, tr("Remove \xE2\x80\x9C" STR_FMT "\xE2\x80\x9D and its sign-ins?"),
               STR_ARG(space_name(i)));
    buf_putc(&head, 0);
    if (others.n ||
        plat_dialog(w, 1, head.p,
                    S("No other space has these sign-ins, so they are erased from this device with "
                      "all that sites kept here. Its tabs move to the space before it and load "
                      "again there."),
                    S(""), NULL, NULL))
        space_remove(i);
    buf_free(&others);
    buf_free(&head);
}

/**
 * Tell whether tidying may close a tab.
 * @param w (const Win*)
 * @param i (int)
 * @return (bool)
 */
static bool may_tidy(const Win* w, int i) {
    const Tab* t = w->tabs.p[i];
    return tab_shown(w, t) && !t->pinned && i != w->active && !t->split && !t->loading &&
           t->away != AWAY_SHOWN;
}

/**
 * Tell whether a tab is empty or long unseen.
 * @param t (const Tab*)
 * @param now (f64) wall_ms
 * @return (bool)
 */
static bool idle(const Tab* t, f64 now) {
    return pages_is_new_tab(str_c(t->url)) || (t->seen > SEEN_NEVER && now - t->seen > STALE_MS);
}

/**
 * Tell whether tidying closes a tab: a copy of another one, an empty one, or one long unseen.
 * @param w (Win*)
 * @param i (int)
 * @param now (f64) wall_ms
 * @return (bool)
 */
static bool untidy(Win* w, int i, f64 now) {
    Tab* t = w->tabs.p[i];
    if (!may_tidy(w, i))
        return false;
    if (idle(t, now))
        return true;
    for (int k = 0; k < (int)w->tabs.n; k++) {
        Tab* o = w->tabs.p[k];
        if (k != i && tab_shown(w, o) && str_eq(str_c(o->url), str_c(t->url)) &&
            (k < i || k == w->active || o->pinned))
            return true;
    }
    return false;
}

/**
 * Return how many tabs tidying would close, counted at most once a second.
 * @param w (Win*)
 * @return (int)
 */
int tidy_count(Win* w) {
    if (app.prof.incognito)
        return 0;
    f64 now = now_ms();
    if (w->tidy_t > 0 && now - w->tidy_t < 1000)
        return w->ntidy;
    Map kept = {0};
    f64 wall = wall_ms();
    if (win_behind(w) && tab_shown(w, split_head(win_behind(w))))
        map_set(&kept, str_c(win_behind(w)->url), (void*)1);
    w->tidy_t = now;
    w->ntidy  = 0;
    for (int i = 0; i < (int)w->tabs.n; i++) {
        const Tab* t = w->tabs.p[i];
        w->ntidy += may_tidy(w, i) && (idle(t, wall) || map_has(&kept, str_c(t->url)));
        if (tab_shown(w, t))
            map_set(&kept, str_c(t->url), (void*)1);
    }
    map_free(&kept);
    return w->ntidy;
}

/**
 * Return the tab that stays when all tabs of the space that show the same page as this one go: a
 * pinned one, one with a name of its own or on screen, or the one that was seen last.
 * @param w (Win*)
 * @param i (int)
 * @return (int)
 */
static int kept_copy(Win* w, int i) {
    int best = -1, rank = 0;
    for (int k = 0; k < (int)w->tabs.n; k++) {
        const Tab* o = w->tabs.p[k];
        if (!tab_shown(w, o) || !str_eq(str_c(o->url), str_c(w->tabs.p[i]->url)))
            continue;
        int r = o->pinned ? 3 : o->split || o->name ? 2 : k == w->active;
        if (best < 0 || r > rank || (r == rank && o->seen > w->tabs.p[best]->seen)) {
            best = k;
            rank = r;
        }
    }
    return best;
}

/**
 * Tell whether another tab of the space shows the same and stays instead of this one.
 * @param w (Win*)
 * @param i (int)
 * @param now (f64) not used
 * @return (bool)
 */
static bool is_copy(Win* w, int i, f64 now) {
    const Tab* t = w->tabs.p[i];
    UNUSED(now);
    return tab_shown(w, t) && !t->pinned && !t->split && !t->name && !t->pending &&
           t->away != AWAY_SHOWN && kept_copy(w, i) != i;
}

/**
 * Tell whether the space has a tab that is a copy of another one. Menus and the command bar ask
 * this often, so tabs that nobody shares an address with are not compared with all others.
 * @param w (Win*)
 * @return (bool)
 */
bool copies_any(Win* w) {
    Map seen   = {0};
    bool found = false;
    for (int i = 0; i < (int)w->tabs.n && !found; i++) {
        const Tab* t = w->tabs.p[i];
        if (!tab_shown(w, t))
            continue;
        void* first = map_get(&seen, str_c(t->url));
        if (first)
            found = is_copy(w, i, 0) || is_copy(w, (int)(intptr_t)first - 1, 0);
        else
            map_set(&seen, str_c(t->url), (void*)(intptr_t)(i + 1));
    }
    map_free(&seen);
    return found;
}

/**
 * Close the tabs that a test finds and that are empty, or those that are not.
 * @param w (Win*)
 * @param empty (bool)
 * @param test (bool (*)(Win*, int, f64))
 * @return (int) how many
 */
static int close_found(Win* w, bool empty, bool (*test)(Win*, int, f64)) {
    int n = 0;
    for (int i = (int)w->tabs.n; i-- > 0;) {
        Tab* t = w->tabs.p[i];
        if (pages_is_new_tab(str_c(t->url)) != empty || !test(w, i, wall_ms()) ||
            !tab_may_leave(t) || t->win != w)
            continue;
        win_close_tab(w, i);
        n++;
    }
    return n;
}

/**
 * Close the tabs that a test finds and offer to bring them back. Empty ones go first, as they do
 * not come back: the others return to the places they had then.
 * @param w (Win*)
 * @param test (bool (*)(Win*, int, f64))
 * @param none (const char*) said when there are none
 * @return (void)
 */
static void close_and_tell(Win* w, bool (*test)(Win*, int, f64), const char* none) {
    int n = close_found(w, true, test), back = close_found(w, false, test);
    n += back;
    w->tidy_t = 0;
    char m[160];
    snprintf(m, sizeof m, trn((u64)n, "Closed one tab", "Closed %d tabs"), n);
    win_toast(w, n ? m : none, back);
}

/**
 * Close the tabs that are copies, empty or long unseen, and offer to bring them back.
 * @param w (Win*)
 * @return (void)
 */
void win_tidy(Win* w) { close_and_tell(w, untidy, "Nothing to tidy up"); }

/**
 * Close the tabs of the space that show the same page as another one, and offer to bring them back.
 * @param w (Win*)
 * @return (void)
 */
void win_close_copies(Win* w) {
    int on = w->active;
    if (is_copy(w, on, 0))
        win_select(w, kept_copy(w, on));
    close_and_tell(w, is_copy, "No two tabs show the same page");
}

/**
 * Show a short message at the bottom of the window for some seconds.
 * @param w (Win*)
 * @param text (const char*)
 * @param undo (int) closed tabs that its button brings back, or an UNDO_ number
 * @return (void)
 */
void win_toast(Win* w, const char* text, int undo) {
    Buf all = {0};
    if (stage_says(w, &all) && *text)
        buf_puts(&all, S(". "));
    buf_puts(&all, tr_text(str_c(text)));
    set_z(&w->toast.text, buf_str(&all));
    buf_free(&all);
    int slow       = !undo ? 1 : app.voiceover ? 4 : app.all_keys ? 2 : 1;
    w->toast.undo  = undo;
    w->toast.from  = 0;
    w->toast.until = MAX(w->stage.note, now_ms() + (undo ? TOAST_MS : TOAST_MS / 2) * slow);
    win_dirty(w, DIRTY(L_TOAST));
    access_say(w, "%s%s%s", w->toast.text, undo ? tr(". Press F6 for ") : "",
               undo ? tr(toast_act(w)) : "");
}

/**
 * Return what the button of the message says.
 * @param w (const Win*)
 * @return (const char*)
 */
const char* toast_act(const Win* w) {
    switch (w->toast.undo) {
    case UNDO_RESTART:
        return "Restart";
    case UNDO_CRASH:
        return "Details";
    case POPUP_OPEN:
        return "Open";
    case TOAST_CALL:
        return w->toast.act;
    default:
        return "Undo";
    }
}

/**
 * Show a message with a button that does something.
 * @param w (Win*)
 * @param text (const char*)
 * @param button (const char*) lives as long as the program
 * @param act (void (*)(Win*))
 * @return (void)
 */
void win_toast_call(Win* w, const char* text, const char* button, void (*act)(Win*)) {
    w->toast.act  = button;
    w->toast.call = act;
    win_toast(w, text, TOAST_CALL);
}

/**
 * Say that a window which a page wanted to open by itself stays shut, unless there is something to
 * undo: a page that keeps trying must not take that away.
 * @param w (Win*)
 * @param url (Str) empty when it is not known
 * @param origin (Str) of that page
 * @return (void)
 */
void toast_popup(Win* w, Str url, Str origin) {
    if (w->toast.undo && now_ms() < w->toast.until)
        return;
    set_z(&w->toast.url, url);
    set_z(&w->toast.asker, str_starts(origin, S("https://")) ? origin : S(""));
    win_toast(w, "Pop-up window blocked", str_starts(url, S("http")) ? POPUP_OPEN : 0);
}

/**
 * Bring back the tabs that the message is about, or do what else its button says.
 * @param w (Win*)
 * @return (void)
 */
void toast_undo(Win* w) {
    if (w->toast.undo == UNDO_PICK) {
        pick_undo(w);
        return;
    }
    if (w->toast.undo == UNDO_BOOST)
        boost_undo(w);
    int tabs = w->toast.undo;
    for (int n = tabs; n > 0; n--)
        reopen_tab(w, false, tabs > UNDO_AWAKE);
    if (w->toast.undo == UNDO_START)
        start_undo();
    if (w->toast.undo == UNDO_RESTART)
        update_restart();
    if (w->toast.undo == UNDO_CRASH)
        win_open(w, S("about:crashes"), true, -1);
    if (w->toast.undo == UNDO_LINKS)
        link_undo();
    if (w->toast.undo == TOAST_CALL) {
        w->toast.undo = 0;
        w->toast.call(w);
        if (w->toast.undo)
            return;
    }
    if (w->toast.undo == POPUP_OPEN) {
        Tab* t = win_open(w, str_c(w->toast.url), true, w->active + 1);
        if (t)
            set_z(&t->asker, str_c(w->toast.asker));
    }
    w->toast.undo  = 0;
    w->toast.until = now_ms();
    win_dirty(w, DIRTY_UI);
}
