#include "live.h"
#include "kit.h"
#include "pages_priv.h"
#include "window_priv.h"
#include <stdio.h>

enum { LM_REFRESH = 100000, LM_SETTINGS, LM_READ, LM_CLEAN, LM_PEEK, LM_KEEP, LM_DISMISS };

/**
 * Note that the page of a tab is about to be loaded: an entry is not new any more, and stays until
 * the user dismisses it.
 * @param t (Tab*)
 * @return (void)
 */
void live_opened(Tab* t) {
    if (live_state(t) == ENTRY_NONE || t->entry_state == ENTRY_OPENED)
        return;
    t->entry_state = ENTRY_OPENED;
    session_touch();
}

static char dismissed[120];

/**
 * Write the notice that entries were dismissed.
 * @param n (int)
 * @return (const char*) until the next call
 */
static const char* say_dismissed(int n) {
    snprintf(dismissed, sizeof dismissed,
             n == 1 ? tr("Entry dismissed") : tr("%d entries dismissed"), n);
    return dismissed;
}

/**
 * Take an entry that is not loaded out of its folder, and offer to bring it back, with those that
 * were dismissed just before.
 * @param w (Win*)
 * @param t (Tab*)
 * @return (bool) false when it is something else
 */
bool live_dismiss(Win* w, Tab* t) {
    if (!live_unopened(t))
        return false;
    bool more = w->toast.undo > 0 && w->toast.until > now_ms() && w->toast.text &&
                str_eq(str_c(w->toast.text), str_c(dismissed));
    int n = more ? w->toast.undo + 1 : 1;
    win_close_tab(w, tabs_find(w, t));
    win_toast(w, say_dismissed(n), n);
    return true;
}

/**
 * List what the menu of a tab offers when it is an entry of a feed.
 * @param t (const Tab*)
 * @param out (MenuItem*) room for LIVE_ITEMS
 * @return (int) how many
 */
int live_tab_items(const Tab* t, MenuItem* out) {
    if (live_state(t) == ENTRY_NONE)
        return 0;
    out[0] = (MenuItem){"Open in Preview", LM_PEEK, false, false};
    out[1] = (MenuItem){"Keep as Pinned Tab", LM_KEEP, false, false};
    out[2] = (MenuItem){"Dismiss Entry", LM_DISMISS, false, false};
    out[3] = (MenuItem){0};
    return 4;
}

/**
 * Do what was chosen among the items of live_tab_items.
 * @param w (Win*)
 * @param t (Tab*)
 * @param r (int) number of the menu item
 * @return (bool) false when it is none of them
 */
bool live_tab_choice(Win* w, Tab* t, int r) {
    if (r < LM_PEEK || live_state(t) == ENTRY_NONE)
        return false;
    if (r == LM_PEEK) {
        live_opened(t);
        peek_show(w, tab_make(w, str_c(t->home ? t->home : t->url), S("")));
    } else if (r == LM_KEEP) {
        folder_take_out(w, t);
        access_say(w, tr("Kept as a pinned tab below the folder"));
    } else if (!live_dismiss(w, t) && tab_may_leave(t) && t->win == w) {
        if (w->tabs.n == 1)
            win_step_off(w, false);
        win_close_tab(w, tabs_find(w, t));
        win_toast(w, say_dismissed(1), 1);
    }
    return true;
}

/**
 * List what the menu of a folder offers when a feed fills it.
 * @param f (const Folder*)
 * @param out (MenuItem*) room for LIVE_ITEMS
 * @return (int) how many
 */
int live_folder_items(const Folder* f, MenuItem* out) {
    if (!live_of(f))
        return 0;
    out[0] = (MenuItem){"Refresh Now", LM_REFRESH, false, false};
    out[1] = (MenuItem){"Mark All as Read", LM_READ, !live_new_in(f), false};
    out[2] = (MenuItem){"Dismiss Opened Entries", LM_CLEAN, !live_opened_in(f), false};
    out[3] = (MenuItem){"Live Folder Settings\xE2\x80\xA6", LM_SETTINGS, false, false};
    out[4] = (MenuItem){0};
    return 5;
}

/**
 * Take the marks off the new entries of a folder.
 * @param w (Win*)
 * @param f (const Folder*)
 * @return (void)
 */
static void mark_read(Win* w, const Folder* f) {
    for (size_t i = 0; i < w->tabs.n; i++) {
        Tab* t = w->tabs.p[i];
        if (t->folder == f && live_state(t) == ENTRY_NEW)
            t->entry_state = ENTRY_PLAIN;
    }
    session_touch();
    win_dirty(w, DIRTY_UI);
}

/**
 * Dismiss the entries of a folder that were opened, but for those on screen or with unsaved work.
 * @param w (Win*)
 * @param f (const Folder*)
 * @return (void)
 */
static void dismiss_opened(Win* w, const Folder* f) {
    int n = 0;
    for (int i = (int)w->tabs.n; i-- > 0;) {
        Tab* t = w->tabs.p[i];
        if (t->folder != f || live_state(t) != ENTRY_OPENED || win_layer(t) != L__N || t->split ||
            !tab_may_leave(t) || t->win != w)
            continue;
        win_close_tab(w, i);
        n++;
    }
    win_toast(w, n ? say_dismissed(n) : "What is open on screen stays", n);
}

/**
 * Do what was chosen among the items of live_folder_items.
 * @param w (Win*)
 * @param f (Folder*)
 * @param r (int) number of the menu item
 * @return (bool) false when it is none of them
 */
bool live_folder_choice(Win* w, Folder* f, int r) {
    LiveFolder* l = live_of(f);
    if (r < LM_REFRESH || !l)
        return false;
    if (r == LM_REFRESH)
        live_refresh(w, l);
    else if (r == LM_SETTINGS)
        show_page(w, "about:live");
    else if (r == LM_READ)
        mark_read(w, f);
    else
        dismiss_opened(w, f);
    return true;
}

/**
 * Ask for a feed now, or say why that has to wait.
 * @param w (Win*)
 * @param l (LiveFolder*)
 * @return (void)
 */
void live_refresh(Win* w, LiveFolder* l) {
    char at[16], m[160];
    live_ask(l);
    if (l->hold <= wall_ms())
        return;
    clock_text(l->hold, at);
    snprintf(m, sizeof m, tr("The site has asked to be left alone until %s"), at);
    win_toast(w, m, 0);
}

/**
 * Tell whether a command about live folders makes sense for a tab now.
 * @param t (const Tab*)
 * @param cmd (int)
 * @return (bool)
 */
bool live_can(const Tab* t, int cmd) {
    if (!app.live || !app.prof.set.sidebar)
        return false;
    return cmd == CMD_LIVE_REFRESH ? app.live->v.n > 0
                                   : t->page && str_starts(str_c(t->url), S("http"));
}

/**
 * Show the page about live folders with what can be followed on the page in front.
 * @param w (Win*)
 * @return (void)
 */
static void follow_page(Win* w) {
    const Tab* t      = win_tab(w);
    const Document* d = t && t->page ? page_document(tab_web_page(t)) : NULL;
    if (!d || !live_can(t, CMD_LIVE_FOLLOW))
        return;
    feed_free(&app.live->found);
    set_z(&app.live->found_on, str_c(t->url));
    live_find_on(d, str_c(t->url), &app.live->found);
    show_page(w, "about:live");
}

/**
 * Carry out a command about live folders.
 * @param w (Win*)
 * @param cmd (int)
 * @return (bool) false when it is another command
 */
bool live_run(Win* w, int cmd) {
    if (cmd != CMD_LIVE && cmd != CMD_LIVE_FOLLOW && cmd != CMD_LIVE_REFRESH)
        return false;
    if (cmd == CMD_LIVE)
        show_page(w, "about:live");
    else if (cmd == CMD_LIVE_FOLLOW)
        follow_page(w);
    else
        for (size_t i = 0; app.live && i < app.live->v.n; i++)
            live_ask(app.live->v.p[i]);
    return true;
}

/**
 * Draw the mark of a new entry.
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param x (f32) its middle
 * @param y (f32)
 * @return (void)
 */
void live_paint_mark(Canvas* c, const Theme* t, f32 x, f32 y) {
    ui_rrect(c, (Rect){x - 3, y - 3, 6, 6}, 3, t->accent);
}

/**
 * Append what the name of a tab leaves out: that it is an entry nobody has opened.
 * @param t (const Tab*)
 * @param b (Buf*)
 * @return (void)
 */
void live_tab_label(const Tab* t, Buf* b) {
    if (live_state(t) == ENTRY_NEW)
        buf_puts(b, tr_text(S(", new")));
}

/**
 * Append that a folder follows a feed, and how many entries are new or why none come.
 * @param f (const Folder*)
 * @param b (Buf*)
 * @return (void)
 */
void live_folder_label(const Folder* f, Buf* b) {
    const LiveFolder* l = live_of(f);
    if (!l)
        return;
    buf_puts(b, tr_text(S(", live")));
    int n = live_new_in(f);
    if (n)
        buf_printf(b, tr(", %d new"), n);
    if (live_troubled(l))
        buf_puts(b, tr_text(S(", could not be refreshed")));
}

/**
 * Return what the row of a folder says at its end when a feed fills it.
 * @param f (const Folder*)
 * @param n (char[24]) for a number
 * @return (const char*) NULL when it is as for other folders
 */
const char* live_row_note(const Folder* f, char n[24]) {
    const LiveFolder* l = live_of(f);
    if (!l)
        return NULL;
    if (live_troubled(l))
        return "Not refreshed";
    if (!f->n && !l->read)
        return "Loading\xE2\x80\xA6";
    int fresh = f->shut ? live_new_in(f) : 0;
    if (!fresh)
        return NULL;
    snprintf(n, 24, tr("%d new"), fresh);
    return n;
}

/**
 * Tell whether a folder has been without an answer for so long that its row should say so: a site
 * that is away for a moment is not worth a word.
 * @param l (const LiveFolder*)
 * @return (bool)
 */
bool live_troubled(const LiveFolder* l) {
    return l->fails >= 3 || (l->fails && !l->filled) || l->trouble == LIVE_ENDED;
}
