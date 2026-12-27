#include "kit.h"
#include "permit.h"
#include "window_priv.h"
#include <stdio.h>

#define EDGE_H 6.f
#define REST_MS 180
#define REST_MOVE 14.f
#define SLIP 20.f
#define SLIP_MS 280
#define LEAVE_MS 700
#define LIGHTS_W 82.f
#define LEAVE_LABEL "Leave Full Page View"

/**
 * Turn Full Page View on or off. What the settings say about the sidebar and the bars stays as it
 * is, so all is as before when it is off again.
 * @param w (Win*)
 * @param on (bool)
 * @return (void)
 */
void fullpage_set(Win* w, bool on) {
    if (w->bare.on == on)
        return;
    if (w->focus == FOCUS_SITE || w->focus == FOCUS_CHROME || w->focus == FOCUS_FOLDER)
        win_focus(w, FOCUS_PAGE);
    if (!win_tab(w))
        return;
    if (!on && w->bare.note > 0 && w->toast.until == w->bare.note)
        w->toast.until = now_ms();
    w->bare.on    = on;
    w->bare.strip = false;
    w->bare.due = w->bare.close = w->bare.note = 0;
    w->side_open = w->side_held = false;
    w->side_a                   = 0;
    w->side_close = w->side_due = 0;
    w->show_active              = true;
    w->hover                    = (HitId){0, 0};
    w->tip_on                   = false;
    chrome_layout(w);
    chrome_settle(w);
    win_dirty(w, DIRTY_UI | DIRTY_PAGES);
    if (!app.prof.set.sidebar)
        start_changed(NULL);
    if (!on)
        return;
    char note[200];
    const char* keys = command_keys(CMD_FULL_PAGE);
    snprintf(note, sizeof note, tr("Full Page View. To leave, press Escape%s%s"),
             *keys ? tr(" or ") : "", keys);
    win_toast(w, note, 0);
    w->toast.until += 1500;
    w->bare.note = w->toast.until;
}

/**
 * Tell whether a page is in a window with this view on.
 * @param p (const Page*)
 * @return (bool)
 */
bool fullpage_has(const Page* p) {
    for (size_t i = 0; p && i < app.wins.n; i++)
        for (size_t k = 0; app.wins.p[i]->bare.on && k < app.wins.p[i]->tabs.n; k++)
            if (app.wins.p[i]->tabs.p[k]->page == p)
                return true;
    return false;
}

/**
 * Tell whether a command has a check mark: not for what this view hides, though the settings have
 * it on.
 * @param w (const Win*) or NULL
 * @param cmd (int)
 * @param set (bool) it has one by the settings
 * @return (bool)
 */
bool fullpage_checked(const Win* w, int cmd, bool set) {
    if (cmd == CMD_FULL_PAGE)
        return w && w->bare.on;
    return set && !(w && w->bare.on && (cmd == CMD_SIDEBAR || cmd == CMD_BOOKMARKS_BAR));
}

/**
 * Carry out the command, or one that shows what this view hides: that ends it, and does no more
 * when the settings have the part on already.
 * @param w (Win*)
 * @param cmd (int)
 * @return (bool) false when the command is still to be carried out
 */
bool fullpage_command(Win* w, int cmd) {
    bool on, shows = cmd == CMD_SIDEBAR || cmd == CMD_SIDEBAR_MODE || cmd == CMD_BOOKMARKS_BAR;
    if (cmd != CMD_FULL_PAGE && !(w->bare.on && shows))
        return false;
    if (!win_tab(w) || !win_command_enabled(w, cmd, &on))
        return true;
    fullpage_set(w, cmd == CMD_FULL_PAGE && !w->bare.on);
    if (cmd == CMD_FULL_PAGE || !win_tab(w))
        return true;
    win_command_enabled(w, cmd, &on);
    return on && cmd != CMD_SIDEBAR_MODE;
}

/**
 * Do what Escape does when neither the page nor anything over it had a use for it: close the
 * question of a site, then the search, then leave this view. A key that is held down does not.
 * @param w (Win*)
 * @return (void)
 */
void fullpage_escape(Win* w) {
    if (!w->bare.on || w->site.held || app.in_page)
        return;
    if (w->permit.on)
        permit_press(w, PERMIT_CLOSE);
    else if (w->find_open)
        find_close(w);
    else
        fullpage_set(w, false);
}

/**
 * Follow the pointer.
 * @param w (Win*)
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
void fullpage_move(Win* w, f32 x, f32 y) {
    if (!w->bare.on || w->page_down)
        return;
    f64 now = now_ms();
    if (w->bare.strip) {
        w->bare.due = 0;
        if (y < STRIP_H + SLIP)
            w->bare.close = 0;
        else if (!(w->bare.close > 0))
            w->bare.close = now + SLIP_MS;
    } else if (y >= EDGE_H || w->fullscreen || w->side_open)
        w->bare.due = 0;
    else if (!(w->bare.due > 0) || fabsf(x - w->bare.rest) > REST_MOVE) {
        w->bare.due  = now + REST_MS;
        w->bare.rest = x;
    }
    if (w->bare.due > 0 || w->bare.close > 0)
        plat_wake();
}

/**
 * The pointer has left the window.
 * @param w (Win*)
 * @return (void)
 */
void fullpage_leave(Win* w) {
    w->bare.due = 0;
    if (w->bare.strip && !(w->bare.close > 0))
        w->bare.close = now_ms() + LEAVE_MS;
}

/**
 * Show or hide the strip with the window buttons when it is time to.
 * @param w (Win*)
 * @param now (f64)
 * @return (f64) when to look again
 */
f64 fullpage_tick(Win* w, f64 now) {
    if (!w->bare.on)
        return INFINITY;
    const bool was = w->bare.strip;
    if (w->side_open || w->fullscreen) {
        w->bare.strip = false;
        w->bare.due = w->bare.close = 0;
    } else if (w->bare.due > 0 && now >= w->bare.due) {
        w->bare.strip = true;
        w->bare.due   = 0;
    } else if (w->bare.close > 0 && w->press.kind)
        w->bare.close = MAX(w->bare.close, now + SLIP_MS);
    else if (w->bare.close > 0 && now >= w->bare.close) {
        w->bare.strip = false;
        w->bare.close = 0;
    }
    if (was != w->bare.strip)
        win_dirty(w, DIRTY(L_CHROME));
    return w->bare.due > 0 ? w->bare.due : w->bare.close > 0 ? w->bare.close : INFINITY;
}

/**
 * Give the pages the whole window, and place the strip while it is there.
 * @param w (Win*)
 * @param g (Geom*) with the sidebar or the bar laid out as ever
 * @return (void)
 */
void fullpage_layout(Win* w, Geom* g) {
    if (!w->bare.on)
        return;
    g->area = (Rect){0, 0, w->w, w->h};
    if (!w->side_open)
        g->chrome_h = 0;
    if (!w->bare.strip)
        return;
    f32 wide       = ceilf(ui_text_w(S(LEAVE_LABEL), T_TAB_ON)) + 38;
    g->strip       = (Rect){0, 0, w->w, STRIP_H};
    g->strip_leave = (Rect){LIGHTS_W, 6, wide, 28};
    private_chip(g, w->w - 10, 5);
}

/**
 * Tell whether the window buttons are on something of ours, not on the page.
 * @param w (const Win*)
 * @return (bool)
 */
bool fullpage_lights(const Win* w) {
    if (w->bare.on && w->bare.strip)
        return true;
    return win_side(w) ? w->g.side.x >= 0 : !w->bare.on || w->g.chrome_h > 0;
}

/**
 * Draw the strip: room for the window buttons, the way out and what site this is.
 * @param w (Win*)
 * @param c (Canvas*)
 * @return (void)
 */
void fullpage_paint(Win* w, Canvas* c) {
    Theme t      = chrome_theme(w);
    const Rect s = w->g.strip, b = w->g.strip_leave;
    theme_fill(c, &t, s);
    Paint line = paint_color(t.line);
    canvas_fill_rect(c, (Rect){0, s.h - 1 / w->dpr, s.w, 1 / w->dpr}, &line);
    ui_rrect(c, b, 7, down(w, H_FULL_LEAVE, 0) ? t.press : t.hover);
    if (hot(w, H_FULL_LEAVE, 0))
        ui_border(c, b, 7, 1, t.field_edge);
    ui_icon(c, IC_SIDEBAR, b.x + 16, b.y + b.h / 2, 15, t.text);
    ui_text(c, (Rect){b.x + 29, b.y, b.w - 31, b.h}, S(LEAVE_LABEL), T_TAB_ON, t.text, TX_FADE);
    Tab* tab = bar_tab(w);
    f32 x = b.x + b.w + 16, end = app.prof.incognito ? w->g.private_tag.x : s.w;
    if (!tab || end - 16 - x < 40)
        return;
    const Rect box = {x, 0, end - 16 - x, s.h};
    if (str_starts(tab_url(tab), S("about:")))
        ui_text(c, box, tab_label(tab), T_BODY, t.dim, TX_FADE);
    else
        paint_url(c, &t, tab, tab_url(tab), box);
    private_paint(w, c, &t);
}
