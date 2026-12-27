#include "kit.h"
#include "os.h"
#include "vault.h"
#include "window_priv.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LIGHTS_W 80.f
#define NARROW_W 620.f
#define CHEVRON_W 24.f
#define KEEP_MAX_W 190.f
#define ESC_MS 3000

static int g_warned;
static f64 g_warned_till;

/**
 * Return the ordinary window that was used last.
 * @return (Win*) or NULL
 */
Win* win_main(void) {
    Win* best = NULL;
    for (size_t i = 0; i < app.wins.n; i++) {
        Win* w = app.wins.p[i];
        if (!w->quick && (!best || w->used >= best->used))
            best = w;
    }
    return best;
}

/**
 * Count the quick windows.
 * @return (int)
 */
int quick_count(void) {
    int n = 0;
    for (size_t i = 0; i < app.wins.n; i++)
        n += app.wins.p[i]->quick;
    return n;
}

/**
 * Tell whether a page is that of a quick window.
 * @param p (const Page*)
 * @return (bool)
 */
bool quick_has(const Page* p) {
    for (size_t i = 0; i < app.wins.n; i++)
        for (size_t k = 0; p && app.wins.p[i]->quick && k < app.wins.p[i]->tabs.n; k++)
            if (app.wins.p[i]->tabs.p[k]->page == p)
                return true;
    return false;
}

/**
 * Open a quick window.
 * @param url (Str) empty for a new tab page, with the address ready
 * @return (Win*)
 */
Win* quick_open(Str url) {
    char* kept = str_dupz(url);
    Win* w     = win_make(NULL, true);
    win_open(w, str_c(kept), true, -1);
    free(kept);
    return w;
}

/**
 * Tell whether a quick window shows nothing yet and nothing was typed.
 * @param w (Win*)
 * @return (bool)
 */
static bool is_blank(Win* w) {
    const Tab* t = win_tab(w);
    return t && pages_is_new_tab(tab_url(t)) && !t->addr.text.n;
}

/**
 * Do what the key for the quick window does: open one, bring the one that is open, or close it
 * again while it is empty. Its windows are ordinary ones, also when a private one is in front.
 * @return (void)
 */
void quick_summon(void) {
    KEEP_APP;
    app_enter(app_home());
    Win* w = NULL;
    if (app.in_page || app.quitting || print_nested())
        return;
    for (size_t i = 0; i < app.wins.n; i++)
        if (app.wins.p[i]->quick && (!w || app.wins.p[i]->used >= w->used))
            w = app.wins.p[i];
    if (!w)
        quick_open(S(""));
    else if (!w->key)
        plat_window_raise(w);
    else if (is_blank(w))
        plat_window_close(w);
    else
        win_command(w, CMD_LOCATION);
}

/**
 * Return the window in which the page of a quick window opens another one.
 * @param w (Win*)
 * @param foreground (bool)
 * @return (Win*) without a tab, or for a page in the background the ordinary window used last
 */
Win* quick_aside(Win* w, bool foreground) {
    Win* to = foreground ? NULL : win_main();
    if (to) {
        win_toast(w, "Opened in a tab of the last window", 0);
        return to;
    }
    int space = w->space;
    to        = win_make(NULL, true);
    to->space = space;
    return to;
}

/**
 * Remember the size that the user gave a quick window, before it goes.
 * @param w (const Win*)
 * @return (void)
 */
void quick_size(const Win* w) {
    if (fabsf(w->w - w->opened_w) < 1 && fabsf(w->h - w->opened_h) < 1)
        return;
    app.prof.set.quick_w = w->w;
    app.prof.set.quick_h = w->h;
    profile_save_settings(&app.prof);
}

/**
 * Move a tab with its live page to another window and show it there. All moves between a quick
 * window and a space go through this.
 * @param t (Tab*) in the list of its window, which may be empty afterwards
 * @param to (Win*) another window
 * @param space (int)
 * @return (void)
 */
void tab_hand_over(Tab* t, Win* to, int space) {
    Win* w = t->win;
    int i  = tabs_find(w, t);
    if (i < 0 || w == to || app.in_page)
        return;
    win_close_popups(w);
    if (w->find_open)
        find_close(w);
    if (t->page)
        PG(page_mouse_leave(t->page));
    if (t->win != w)
        return;
    split_end(t);
    folder_leave(t);
    i          = tabs_find(w, t);
    w->drag.on = false;
    panes_aim_off(w);
    vec_remove(&w->tabs, (size_t)i);
    w->active = MAX(0, w->active - (w->active >= i));
    w->hover = w->press = (HitId){0, 0};
    w->focus            = FOCUS_PAGE;
    t->win              = to;
    t->space            = CLAMP(space, 0, space_count() - 1);
    t->pinned           = false;
    t->stale |= pages_is_new_tab(str_c(t->url));
    to->drag.on = false;
    tab_insert(to, t, -1);
    win_select(to, tabs_find(to, t));
    win_focus(to, pages_is_new_tab(str_c(t->url)) ? FOCUS_ADDR : FOCUS_PAGE);
    plat_backdrop(to);
    session_touch();
}

/**
 * Go on with the page of a quick window as a tab of the ordinary window used last.
 * @param w (Win*)
 * @param space (int)
 * @return (void)
 */
void quick_keep(Win* w, int space) {
    Tab* t = w->quick ? win_base(w) : NULL;
    if (!t || app.in_page)
        return;
    Win* to = win_main();
    if (!to)
        to = win_make(NULL, false);
    if (space_shut(space))
        space = MAX(0, locks_elsewhere(space));
    w->before = 0;
    tab_hand_over(t, to, space);
    if (to->tabs.n)
        plat_window_raise(to);
    else if (!to->closing)
        plat_window_close(to);
    plat_window_close(w);
}

/**
 * Let the user choose the space into which the page of a quick window moves.
 * @param w (Win*)
 * @return (void)
 */
void quick_menu(Win* w) {
    char names[SPACE_MAX][160];
    MenuItem it[SPACE_MAX];
    int n = space_count();
    for (int i = 0; i < n; i++) {
        snprintf(names[i], sizeof names[i], tr("Open in " STR_FMT), STR_ARG(space_name(i)));
        it[i] = (MenuItem){names[i], i + 1, space_shut(i), false};
    }
    int pick = plat_menu(w, w->g.keep.x, w->g.keep.y + w->g.keep.h + 4, it, n);
    if (pick)
        quick_keep(w, pick - 1);
}

/**
 * Tell whether a command makes sense in a quick window: it is about the page.
 * @param cmd (int)
 * @return (bool)
 */
bool quick_fits(int cmd) {
    static const int fits[] = {CMD_CLOSE_TAB,      CMD_CLOSE_WINDOW,
                               CMD_LOCATION,       CMD_RELOAD,
                               CMD_RELOAD_HARD,    CMD_STOP,
                               CMD_BACK,           CMD_FORWARD,
                               CMD_FIND,           CMD_FIND_NEXT,
                               CMD_FIND_PREV,      CMD_FIND_SELECTION,
                               CMD_ZOOM_IN,        CMD_ZOOM_OUT,
                               CMD_ZOOM_RESET,     CMD_BOOKMARK,
                               CMD_COPY_URL,       CMD_SAVE_PAGE,
                               CMD_READER,         CMD_BLOCK_SITE,
                               CMD_SITE,           CMD_STYLE_SITE,
                               CMD_HIDE_ELEMENT,   CMD_REGION_NEXT,
                               CMD_REGION_PREV,    CMD_SOURCE,
                               CMD_OPEN_FILE,      CMD_QUICK_KEEP,
                               CMD_FILL_PASSWORD,  CMD_PASTE_GO,
                               CMD_PASTE_SEARCH,   CMD_COPY_MARKDOWN,
                               CMD_COPY_CLEAN,     CMD_SIGN_OUT,
                               CMD_STOP_RECORDING, CMD_FOLLOW_SITE,
                               CMD_PRINT,          CMD_BAR,
                               CMD_PAGE_MARKDOWN,  CMD_SAVE_MARKDOWN,
                               CMD_TEXT_MARKDOWN,  CMD_CODE_FROM_PAGE,
                               CMD_HIGHLIGHT,      CMD_KEPT_COPY};
    for (size_t i = 0; i < ARRAY_LEN(fits); i++)
        if (cmd == fits[i])
            return true;
    return cmd >= CMD_MARK_0;
}

/**
 * Open a quick window, or run a command that means something else in one: Command-O moves its page
 * into a space, and what is about tabs and windows goes to the ordinary window used last.
 * @param w (Win*) or NULL
 * @param cmd (int)
 * @return (bool) false when the command is about this page as in any window
 */
bool quick_command(Win* w, int cmd) {
    bool ck;
    if (cmd == CMD_QUICK)
        quick_open(S(""));
    if (cmd == CMD_QUICK || !w || !w->quick)
        return cmd == CMD_QUICK;
    if (cmd == CMD_QUICK_KEEP || cmd == CMD_OPEN_FILE) {
        quick_keep(w, w->space);
        return true;
    }
    if (quick_fits(cmd))
        return false;
    Win* to    = win_main();
    bool shows = cmd != CMD_ABOUT && cmd != CMD_QUIT && cmd != CMD_NEW_WINDOW &&
                 !(cmd >= CMD_THEME_AUTO && cmd <= CMD_THEME_DARK);
    if (!win_command_enabled(w, cmd, &ck))
        return true;
    if (to && shows)
        plat_window_raise(to);
    win_command(to, cmd);
    return true;
}

/**
 * Do what Escape does in a quick window once nothing in the page or the bar wants it: close the
 * list of downloads, the search or the question about a password, empty the address, then close the
 * window. A page that holds typed text is closed by the second Escape.
 * @param w (Win*)
 * @return (bool) false when it means what it does in any window
 */
bool quick_escape(Win* w) {
    Tab* t = win_tab(w);
    if (!w->quick || !t || app.in_page)
        return false;
    if (w->focus == FOCUS_ADDR && (w->bar != BAR_EDIT || !pages_is_new_tab(tab_url(t))))
        return false;
    if (w->focus == FOCUS_ADDR && t->addr.text.n) {
        omni_clear(&w->omni);
        addr_sync(t);
        win_dirty(w, DIRTY_UI);
        return true;
    }
    if (w->dl_open || w->find_open) {
        if (w->dl_open)
            win_close_popups(w);
        else
            find_close(w);
        win_dirty(w, DIRTY_UI);
        return true;
    }
    if (login_mode(w) == LOGIN_SAVE) {
        login_drop(t);
        return true;
    }
    f64 now = now_ms();
    if (t->page && page_typed(t->page) && !(g_warned == t->id && now < g_warned_till)) {
        g_warned      = t->id;
        g_warned_till = now + ESC_MS;
        win_toast(w, "Press Escape again to close and lose what you typed", 0);
        return true;
    }
    win_command(w, CMD_CLOSE_TAB);
    return true;
}

/**
 * Append what the button that moves the page says.
 * @param w (const Win*)
 * @param out (Buf*)
 * @return (void)
 */
void quick_label(const Win* w, Buf* out) {
    if (space_count() < 2) {
        buf_puts(out, tr_text(S("Open as Tab")));
        return;
    }
    buf_puts(out, tr_text(S("Open in ")));
    buf_puts(out, space_name(MIN(w->space, space_count() - 1)));
}

/**
 * Tell whether a file from the page of a quick window is or was downloaded.
 * @param w (Win*)
 * @return (bool)
 */
bool quick_loads(Win* w) {
    const Tab* t = win_tab(w);
    for (size_t i = 0; t && i < app.prof.dls.n; i++)
        if (app.prof.dls.p[i]->tab == t->id)
            return true;
    return w->dl_open;
}

/**
 * Place the button that moves the page, at the end of the bar.
 * @param w (Win*)
 * @param g (Geom*)
 * @param x (f32*) where the bar begins
 * @param right (f32*) and where the rest of it ends
 * @return (void)
 */
void quick_layout(Win* w, Geom* g, f32* x, f32* right) {
    bool many = space_count() > 1;
    Buf b     = {0};
    quick_label(w, &b);
    f32 text = w->w < NARROW_W ? 0 : MIN(ui_text_w(buf_str(&b), T_TAB_ON) + 6, KEEP_MAX_W);
    buf_free(&b);
    f32 wide = 30 + text, end = *right - caption_width(w);
    if (many) {
        g->keep_menu = (Rect){end - CHEVRON_W, g->bar_y + 6, CHEVRON_W, 28};
        end -= CHEVRON_W;
    }
    g->keep = (Rect){end - wide, g->bar_y + 6, wide, 28};
    *x      = w->fullscreen || app.own_frame ? 10 : LIGHTS_W;
    *right  = g->keep.x - 8;
}

/**
 * Draw the button that moves the page, with the color and the name of the space.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @return (void)
 */
static void paint_keep(Win* w, Canvas* c, const Theme* t) {
    Rect k = w->g.keep, m = w->g.keep_menu;
    paint_quiet(c, t, (Rect){k.x, k.y, k.w + m.w, k.h}, 1 / w->dpr);
    paint_hot(w, c, t, k, 7, H_KEEP, 0);
    int tint = space_tint(w->space);
    f32 cx = k.x + 15, cy = k.y + k.h / 2;
    if (space_count() > 1 && tint)
        ui_rrect(c, (Rect){cx - 4, cy - 4, 8, 8}, 4, space_color(tint));
    else
        ui_icon(c, IC_EXPAND, cx, cy, 13, t->text);
    if (k.w > 40) {
        Buf b = {0};
        quick_label(w, &b);
        ui_text(c, (Rect){k.x + 27, k.y, k.w - 32, k.h}, buf_str(&b), T_TAB_ON, t->text, TX_FADE);
        buf_free(&b);
    }
    button(w, c, t, H_KEEP_MENU, m, IC_DOWN, true, 11);
}

/**
 * Draw the bar of a quick window.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param now (f64)
 * @return (void)
 */
void quick_paint(Win* w, Canvas* c, f64 now) {
    Theme t = chrome_theme(w);
    f32 px  = 1 / w->dpr;
    Paint p = paint_color(t.bg);
    canvas_fill_rect(c, (Rect){0, 0, w->w, w->g.chrome_h}, &p);
    if (!win_tab(w))
        return;
    paint_nav(w, c, &t);
    paint_addr(w, c, &t, now);
    paint_downloads_button(w, c, &t);
    paint_keep(w, c, &t);
    p = paint_color(t.line);
    canvas_fill_rect(c, (Rect){0, w->g.chrome_h - px, w->w, px}, &p);
}

/**
 * Read a part of a key that is held, by one of its names.
 * @param s (Str)
 * @param k (QuickKey*)
 * @return (bool) false when it is none
 */
static bool read_held(Str s, QuickKey* k) {
    static const struct {
        const char* names[6];
        size_t at;
    } held[] = {
        {{"ctrl", "control", "\xE2\x8C\x83", "^", "ctrl", "ctrl"}, offsetof(QuickKey, ctrl)},
        {{"alt", "option", "\xE2\x8C\xA5", "opt", "alt", "alt"}, offsetof(QuickKey, alt)},
        {{"shift", "shift", "\xE2\x87\xA7", "shift", "shift", "shift"}, offsetof(QuickKey, shift)},
        {{"cmd", "command", "\xE2\x8C\x98", "meta", "super", "win"}, offsetof(QuickKey, cmd)}};

    for (size_t i = 0; i < ARRAY_LEN(held); i++)
        for (size_t n = 0; n < ARRAY_LEN(held[i].names); n++)
            if (str_ieq(s, str_c(held[i].names[n]))) {
                *(bool*)((char*)k + held[i].at) = true;
                return true;
            }
    return false;
}

/**
 * Read the name of the key itself.
 * @param s (Str)
 * @param k (QuickKey*)
 * @return (bool)
 */
static bool read_name(Str s, QuickKey* k) {
    char z[8] = "";
    if (!s.n || s.n >= sizeof z)
        return false;
    for (size_t i = 0; i < s.n; i++)
        z[i] = (char)(s.p[i] >= 'A' && s.p[i] <= 'Z' ? s.p[i] + 32 : s.p[i]);
    int f = z[0] == 'f' && s.n > 1 ? atoi(z + 1) : 0;
    bool good =
        !strcmp(z, "space") || (s.n == 1 && (ch_digit(z[0]) || (z[0] >= 'a' && z[0] <= 'z')));
    if (f >= 1 && f <= 20) {
        snprintf(z, sizeof z, "f%d", f);
        good = true;
    }
    if (good)
        memcpy(k->name, z, sizeof z);
    return good;
}

/**
 * Read a key as people type it: "Option Space", "ctrl+alt+b".
 * @param typed (Str)
 * @param out (QuickKey*)
 * @return (const char*) why it cannot be used, or NULL
 */
const char* quick_key_read(Str typed, QuickKey* out) {
    *out  = (QuickKey){0};
    Str s = str_trim(typed);
    while (s.n) {
        size_t n = 0;
        while (n < s.n && s.p[n] != '+' && s.p[n] != '-' && s.p[n] != ' ')
            n++;
        Str part = str_sub(s, 0, n);
        if (n > 3 && (u8)s.p[0] == 0xE2)
            part.n = n = 3;
        bool sign = n < s.n && (s.p[n] == '+' || s.p[n] == '-' || s.p[n] == ' ');
        s         = str_sub(s, n + sign, s.n);
        if (part.n && !read_held(part, out) && (*out->name || !read_name(part, out)))
            return os_brand.meta_keys ? "Write a key as in \xE2\x80\x9C"
                                        "Control Option B\xE2\x80\x9D: a letter, a digit, "
                                        "Space or F1 to F20, with what is held."
                                      : "Write a key as in \xE2\x80\x9C"
                                        "Ctrl Alt B\xE2\x80\x9D: a letter, a digit, "
                                        "Space or F1 to F20, with what is held.";
    }
    if (!*out->name)
        return "The key itself is missing.";
    int held = out->ctrl + out->alt + out->cmd;
    if (out->name[0] == 'f' && out->name[1])
        return NULL;
    if (!held)
        return os_brand.meta_keys
                   ? "It would no longer write in any program. Hold Control, Option or Command "
                     "with it."
                   : "It would no longer write in any program. Hold Ctrl or Alt with it.";
    if (held + out->shift < 2 && strcmp(out->name, "space") != 0)
        return "Programs use this one themselves. Hold two keys with it.";
    return out->cmd && held + out->shift < 2 ? "The system uses this one itself." : NULL;
}

/**
 * Write a key for the settings file.
 * @param k (const QuickKey*)
 * @param out (char[40])
 * @return (void)
 */
void quick_key_write(const QuickKey* k, char out[40]) {
    snprintf(out, 40, "%s%s%s%s%s", k->ctrl ? "ctrl+" : "", k->alt ? "alt+" : "",
             k->shift ? "shift+" : "", k->cmd ? "cmd+" : "", k->name);
}

/**
 * Append a key as menus write it.
 * @param key (const char*) as quick_key_write has it
 * @param out (Buf*)
 * @return (void)
 */
void quick_key_text(const char* key, Buf* out) {
    QuickKey k;
    if (quick_key_read(str_c(key), &k))
        return;
    if (os_brand.meta_keys)
        buf_printf(out, "%s%s%s%s", k.ctrl ? "\xE2\x8C\x83" : "", k.alt ? "\xE2\x8C\xA5" : "",
                   k.shift ? "\xE2\x87\xA7" : "", k.cmd ? "\xE2\x8C\x98" : "");
    else
        buf_printf(out, "%s%s%s%s", k.ctrl ? "Ctrl+" : "", k.alt ? "Alt+" : "",
                   k.shift ? "Shift+" : "",
                   !k.cmd                              ? ""
                   : !strcmp(os_brand.hint, "Windows") ? "Win+"
                                                       : "Super+");
    if (!strcmp(k.name, "space"))
        buf_puts(out, S("Space"));
    else
        buf_printf(out, "%c%s", k.name[0] - 32 * (k.name[0] >= 'a'), k.name + 1);
}

/**
 * Take another key for the quick window and save it; the system hears of it at once.
 * @param typed (Str) empty for none
 * @return (const char*) why it stays as it was, or NULL
 */
const char* quick_key_set(Str typed) {
    QuickKey k      = {0};
    const char* err = typed.n ? quick_key_read(typed, &k) : NULL;
    if (err)
        return err;
    char key[40];
    KeyCombo combo;
    quick_key_write(&k, key);
    int owner = typed.n && combo_parse(str_c(key), &combo) ? keys_owner(combo) : 0;
    if (owner) {
        static char used[140];
        snprintf(used, sizeof used,
                 tr("It is the shortcut for \xE2\x80\x9C%s\xE2\x80\x9D in this browser."),
                 keys_title(keys_row(owner)));
        return used;
    }
    if (!plat_quick_key(typed.n ? &k : NULL)) {
        if (!quick_key_read(str_c(app.prof.set.quick_key), &k))
            plat_quick_key(&k);
        return "The system or another program uses this one already.";
    }
    if (typed.n)
        quick_key_write(&k, app.prof.set.quick_key);
    else
        *app.prof.set.quick_key = 0;
    profile_save_settings(&app.prof);
    return NULL;
}
