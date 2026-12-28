#include "kit.h"
#include "window_priv.h"
#include "palette.h"

#define CARD_W 640.f
#define CARD_FIELD 54.f
#define CARD_ROW 40.f
#define TOAST_LINE 18.f
#define TOAST_LINES 6

/**
 * Place the card with the address field in the middle of the window, over the field that the start
 * page has.
 * @param w (Win*)
 * @param g (Geom*)
 * @return (void)
 */
static void layout_card(Win* w, Geom* g) {
    bool docked  = side_docked(w);
    Rect a       = docked ? g->area : (Rect){0, 0, w->w, w->h};
    f32 cw       = MIN(CARD_W, a.w - 32);
    f32 rows     = w->omni.open ? (f32)w->omni.n * CARD_ROW + 11 : 0;
    f32 y        = roundf(MAX(g->chrome_h + 12, g->area.y + g->area.h * .15f - 4));
    g->card      = (Rect){roundf(a.x + (a.w - cw) / 2), y, cw, CARD_FIELD + rows};
    g->addr      = (Rect){g->card.x, y, cw, CARD_FIELD};
    g->addr_text = (Rect){g->card.x + 50, y, cw - 50 - 18, CARD_FIELD};
    g->sug_row   = CARD_ROW;
    bar_search_place(w, g);
    if (w->omni.open)
        g->sug = (Rect){g->card.x, y + CARD_FIELD, cw, rows};
}

/**
 * Place a preview over the active tab: a card with a title row and the page.
 * @param g (Geom*)
 * @return (void)
 */
static void layout_peek(Geom* g) {
    Rect a = g->area;
    f32 pw = roundf(MIN(a.w - 48, 1080)), ph = roundf(a.h - 44);
    g->peek       = (Rect){roundf(a.x + (a.w - pw) / 2), roundf(a.y + 22), pw, ph};
    Rect p        = g->peek;
    g->page       = (Rect){p.x + 6, p.y + PEEK_HEAD, p.w - 12, MAX(0, p.h - PEEK_HEAD - 6)};
    g->peek_close = (Rect){p.x + p.w - 36, p.y + 6, 28, 28};
    g->peek_split = (Rect){p.x + p.w - 66, p.y + 6, 28, 28};
    g->peek_open  = (Rect){p.x + p.w - 96, p.y + 6, 28, 28};
}

/**
 * Return the width of the button in the message.
 * @param w (const Win*)
 * @return (f32) 0: there is none
 */
static f32 toast_act_w(const Win* w) {
    const f32 label = ui_text_w(tr_text(str_c(toast_act(w))), (TextStyle){12.5f, 600, false});
    return w->toast.undo ? MAX(58, ceilf(label) + 22) : 0;
}

/**
 * Return the width that the words of the message have at most.
 * @param w (const Win*)
 * @param area (Rect) that of the pages
 * @return (f32)
 */
static f32 toast_room(const Win* w, Rect area) {
    return MAX(80, area.w - 24 - 34 - toast_act_w(w));
}

/**
 * Break the message into lines that fit above the pages.
 * @param w (const Win*)
 * @param area (Rect) that of the pages
 * @param out (Str*) room for TOAST_LINES
 * @return (int) how many there are
 */
static int toast_lines(const Win* w, Rect area, Str* out) {
    return ui_wrap(str_c(w->toast.text), T_BODY, toast_room(w, area), TOAST_LINES, out);
}

/**
 * Place the message at the bottom of the window.
 * @param w (Win*)
 * @param g (Geom*)
 * @return (void)
 */
static void layout_toast(Win* w, Geom* g) {
    g->toast = g->toast_act = (Rect){0};
    if (!w->toast.text || now_ms() >= w->toast.until)
        return;
    Str lines[TOAST_LINES];
    Rect a  = g->area;
    f32 act = toast_act_w(w), wide = 0;
    int n = toast_lines(w, a, lines);
    for (int i = 0; i < n; i++)
        wide = MAX(wide, ui_text_w(lines[i], T_BODY));
    f32 tw = MIN(wide, toast_room(w, a)) + 34 + act, h = 38 + TOAST_LINE * (f32)MAX(0, n - 1);
    g->toast = (Rect){roundf(a.x + (a.w - tw) / 2), a.y + a.h - 20 - h, tw, h};
    if (act > 0)
        g->toast_act = (Rect){g->toast.x + tw - act - 4, g->toast.y + (h - 28) / 2, act, 28};
}

/**
 * Place the pages in the area left to them, and all that floats over them.
 * @param w (Win*)
 * @param g (Geom*)
 * @return (void)
 */
void overlay_layout(Win* w, Geom* g) {
    g->sug_row = 34;
    panes_layout(w, g);
    if (w->peek && w->peek->popup[0])
        ext_popup_layout(w, g);
    else if (w->peek)
        layout_peek(g);
    if (w->focus == FOCUS_ADDR && palette_on(w))
        palette_layout(w, g);
    else if (w->focus == FOCUS_ADDR && (win_side(w) || w->bare.on || w->bar != BAR_EDIT))
        layout_card(w, g);
    layout_toast(w, g);
}

/**
 * Return what is at a point of the page area while a preview is open.
 * @param w (Win*)
 * @param x (f32)
 * @param y (f32)
 * @return (HitId)
 */
HitId peek_hit(Win* w, f32 x, f32 y) {
    Geom* g = &w->g;
    if (in(g->page, x, y))
        return (HitId){H_PAGE, 0};
    if (in(g->peek_open, x, y))
        return (HitId){H_PEEK_OPEN, 0};
    if (in(g->peek_split, x, y))
        return (HitId){H_PEEK_SPLIT, 0};
    if (in(g->peek_close, x, y))
        return (HitId){H_PEEK_CLOSE, 0};
    return (HitId){in(g->peek, x, y) ? H_PEEK : H_SCRIM, 0};
}

/**
 * Draw the card with the address field and the suggestions.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param now (f64)
 * @return (void)
 */
void paint_command_card(Win* w, Canvas* c, const Theme* t, f64 now) {
    static const char* const hints[] = {[BAR_EDIT]    = "Search or enter address",
                                        [BAR_NEW_TAB] = "Search, enter address or type a command",
                                        [BAR_SPLIT] = "Choose a tab or address to open beside this",
                                        [BAR_FOLDER] =
                                            "Choose a folder or type the name of a new one"};
    if (palette_on(w)) {
        palette_paint(w, c, t, now);
        return;
    }
    Geom* g      = &w->g;
    TextField* f = win_field(w);
    paint_card(c, t, g->card, 13, 1 / w->dpr);
    int kind = w->omni.n ? w->omni.s[MAX(0, w->omni.sel)].kind : SUG_SEARCH;
    Icon ic  = w->bar == BAR_SPLIT                 ? IC_SPLIT
               : f && f->text.n && kind == SUG_URL ? IC_GLOBE
               : f && f->text.n && kind == SUG_CMD ? IC_COMMAND
                                                   : IC_SEARCH;
    ui_icon(c, ic, g->card.x + 27, g->addr.y + CARD_FIELD / 2, 18, t->dim);
    if (f) {
        bar_search_paint(w, c, t);
        paint_text_field(w, c, t, f, g->addr_text, true, w->searching ? NULL : hints[w->bar], now);
    }
    if (rect_empty(g->sug))
        return;
    Paint p = paint_color(t->card_edge);
    canvas_fill_rect(c, (Rect){g->card.x + 1, g->sug.y, g->card.w - 2, 1 / w->dpr}, &p);
    paint_suggestions(w, c, t);
}

/**
 * Draw the surroundings of a preview.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @return (void)
 */
void paint_peek(Win* w, Canvas* c, const Theme* t) {
    Geom* g = &w->g;
    if (w->peek->popup[0]) {
        ext_popup_paint(w, c, t);
        return;
    }
    ui_rrect(c, g->area, chrome_radius(w, L_PAGE2), (Color){0, 0, 0, t->dark ? .5f : .28f});
    Rect r   = g->peek;
    Tab* tab = w->peek;
    paint_card(c, t, r, 12, 1 / w->dpr);
    paint_tab_icon(c, t, tab, r.x + 22, r.y + PEEK_HEAD / 2, now_ms());
    f32 x = r.x + 40, room = g->peek_open.x - 12 - x;
    x += 10 + ui_text(c, (Rect){x, r.y, room * .7f, PEEK_HEAD}, tab_label(tab), T_TAB_ON, t->text,
                      TX_FADE);
    ui_text(c, (Rect){x, r.y, MAX(0, g->peek_open.x - 12 - x), PEEK_HEAD},
            url_host_of(tab_url(tab)), T_SMALL, t->dim, TX_FADE);
    button(w, c, t, H_PEEK_OPEN, g->peek_open, IC_EXPAND, true, 15);
    button(w, c, t, H_PEEK_SPLIT, g->peek_split, IC_SPLIT, true, 15);
    button(w, c, t, H_PEEK_CLOSE, g->peek_close, IC_CLOSE, true, 15);
}

/**
 * Return the ground of the message.
 * @param t (const Theme*)
 * @return (Color)
 */
Color toast_color(const Theme* t) {
    return col_hex(app.more_contrast ? 0x1c1c1f : t->dark ? 0x404147 : 0x2b2c30);
}

/**
 * Draw the message, dark in both appearances.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @return (void)
 */
void paint_toast(Win* w, Canvas* c, const Theme* t) {
    Rect r    = w->g.toast;
    Color ink = col_hex(0xf4f4f6);
    ui_shadow(c, r, 10, 4, 8, (Color){0, 0, 0, .3f});
    ui_rrect(c, r, 10, toast_color(t));
    if (app.more_contrast)
        ui_border(c, r, 10, 1, col_a(ink, .6f));
    Str lines[TOAST_LINES];
    int n = toast_lines(w, w->g.area, lines);
    for (int i = 0; i < n; i++)
        ui_text(c,
                (Rect){r.x + 16, r.y + 10 + TOAST_LINE * (f32)i, r.w - 30 - w->g.toast_act.w,
                       TOAST_LINE},
                lines[i], T_BODY, ink, TX_FADE);
    if (!rect_empty(w->g.toast_act)) {
        Rect a = w->g.toast_act;
        ui_rrect(c, a, 7,
                 col_a(ink, down(w, H_TOAST_ACT, 0)  ? .08f
                            : hot(w, H_TOAST_ACT, 0) ? TOAST_HOT
                                                     : .14f));
        ui_text(c, a, str_c(toast_act(w)), (TextStyle){12.5f, 600, false}, ink, TX_CENTER);
    }
}
