#include "palette.h"
#include "ext.h"
#include "kit.h"
#include "os.h"
#include "spaces.h"

#define CARD_W 640.f
#define FIELD_H 54.f
#define ROW_H 36.f
#define HEAD_H 26.f
#define FOOT_H 32.f
#define PAD 5.f
#define ROWS_SEEN 8
#define EDGE 12.f
#define WAY_MAX 130.f

static const TextStyle T_HEAD = {11, 600, false}, T_KEY = {11, 500, false};

/**
 * Return the heading above a row.
 * @param r (const SeekRow*)
 * @return (const char*)
 */
static const char* head_of(const SeekRow* r) {
    static const char* const names[SEEK__N] = {[SEEK_CERTAIN]  = "Go To",
                                               [SEEK_NOW]      = "For This Page",
                                               [SEEK_RECENT]   = "Used Last",
                                               [SEEK_COMMANDS] = "Commands",
                                               [SEEK_TABS]     = "Tabs",
                                               [SEEK_PAGES]    = "Pages",
                                               [SEEK_KEEPS]    = "Kept",
                                               [SEEK_SETTINGS] = "Settings",
                                               [SEEK_PLACES]   = "Spaces and Folders",
                                               [SEEK_HINTS]    = "Good to Know",
                                               [SEEK_WEB]      = "Web",
                                               [SEEK_RISKY]    = "Did You Mean"};
    return r->head ? r->head : names[r->group];
}

/**
 * Tell whether a row is the first below its heading.
 * @param p (const Palette*)
 * @param i (int)
 * @return (bool)
 */
static bool leads(const Palette* p, int i) {
    return !i || strcmp(head_of(&p->list.rows.p[i]), head_of(&p->list.rows.p[i - 1])) != 0;
}

/**
 * Return where a row begins in the whole list, below its heading.
 * @param p (const Palette*)
 * @param row (int) up to their number, which gives the height of all
 * @return (f32)
 */
static f32 top_of(const Palette* p, int row) {
    f32 y = PAD;
    for (int i = 0; i <= row && (size_t)i < p->list.rows.n; i++)
        y += (leads(p, i) ? HEAD_H : 0) + (i < row ? ROW_H : 0);
    return y;
}

/**
 * Return how wide the ground is on which a step stands before the field.
 * @param way (const PaletteWay*)
 * @return (f32)
 */
static f32 way_width(const PaletteWay* way) {
    return MIN(WAY_MAX, ui_text_w(str_c(way->label), T_SMALL)) + 16;
}

/**
 * Place the card; Geom.sug is the list between the field and the foot.
 * @param w (Win*)
 * @param g (Geom*)
 * @return (void)
 */
void palette_layout(Win* w, Geom* g) {
    const Rect a   = side_docked(w) ? g->area : (Rect){0, 0, w->w, w->h};
    const f32 wide = MIN(CARD_W, a.w - 32), most = ROWS_SEEN * ROW_H + 2 * HEAD_H + 2 * PAD;
    const f32 y    = roundf(MAX(g->chrome_h + 12, g->area.y + g->area.h * .15f - 4));
    const f32 high = MAX(ROW_H, MIN(most, w->h - y - EDGE - FIELD_H - FOOT_H));
    g->card        = (Rect){roundf(a.x + (a.w - wide) / 2), y, wide, FIELD_H + high + FOOT_H};
    g->addr        = (Rect){g->card.x, y, wide, FIELD_H};
    g->addr_text   = (Rect){g->card.x + 50, y, wide - 50 - 18, FIELD_H};
    for (size_t i = 0; i < w->palette->way.n; i++) {
        const f32 taken = way_width(&w->palette->way.p[i]) + 6;
        g->addr_text.x += taken;
        g->addr_text.w = MAX(60, g->addr_text.w - taken);
    }
    g->sug_row = ROW_H;
    g->sug     = (Rect){g->card.x, y + FIELD_H, wide, high};
}

/**
 * Return the part of a row that is in sight.
 * @param w (const Win*)
 * @param row (int)
 * @return (Rect) window points; empty when there is none
 */
Rect palette_rect(const Win* w, int row) {
    const Palette* p = w->palette;
    const Rect l     = w->g.sug;
    if (rect_empty(l) || row < 0 || (size_t)row >= p->list.rows.n)
        return (Rect){0};
    return rect_intersect((Rect){l.x + PAD, l.y + top_of(p, row) - p->scroll, l.w - 2 * PAD, ROW_H},
                          l);
}

/**
 * Return the row at a height of the window.
 * @param w (const Win*)
 * @param y (f32)
 * @return (int) -1 for a heading or the end
 */
int palette_hit(const Win* w, f32 y) {
    for (size_t i = 0; i < w->palette->list.rows.n; i++) {
        const Rect r = palette_rect(w, (int)i);
        if (!rect_empty(r) && y >= r.y && y < r.y + r.h)
            return (int)i;
    }
    return -1;
}

/**
 * Scroll the list, but not past its ends.
 * @param w (Win*)
 * @param to (f32)
 * @return (void)
 */
static void scroll_to(Win* w, f32 to) {
    Palette* p    = w->palette;
    const f32 all = top_of(p, (int)p->list.rows.n) + PAD;
    p->scroll     = CLAMP(to, 0, MAX(0, all - w->g.sug.h));
    win_dirty(w, DIRTY(L_POPUP));
}

/**
 * Scroll as far as it takes to have the chosen row in sight, with its heading.
 * @param w (Win*)
 * @return (void)
 */
void palette_reveal(Win* w) {
    const Palette* p = w->palette;
    chrome_layout(w);
    const f32 y = top_of(p, p->sel), up = y - (leads(p, p->sel) ? HEAD_H : 0) - PAD;
    if (up < p->scroll)
        scroll_to(w, up);
    else if (y + ROW_H + PAD > p->scroll + w->g.sug.h)
        scroll_to(w, y + ROW_H + PAD - w->g.sug.h);
}

/**
 * Scroll the list as the wheel says.
 * @param w (Win*)
 * @param dy (f32)
 * @return (void)
 */
void palette_wheel(Win* w, f32 dy) { scroll_to(w, w->palette->scroll + dy); }

/**
 * Return the shortcut of a row as menus write it.
 * @param w (Win*)
 * @param r (const SeekRow*)
 * @return (Str)
 */
static Str keys_of(Win* w, const SeekRow* r) {
    Str title, name, keys = {0};
    if (r->kind == SEEK_COMMAND)
        return str_c(command_keys(r->id));
    if (r->kind == SEEK_ADDON)
        ext_command_at(w, r->id, &title, &name, &keys);
    return keys;
}

/**
 * Append the name of a row for screen readers: its group, title, what it is, its state and keys.
 * @param w (Win*)
 * @param row (int)
 * @param b (Buf*)
 * @return (void)
 */
void palette_name(Win* w, int row, Buf* b) {
    const Palette* p = w->palette;
    if ((size_t)row >= p->list.rows.n)
        return;
    const SeekRow* r = &p->list.rows.p[row];
    const KeyRow* k  = r->kind == SEEK_COMMAND ? keys_row(r->id) : NULL;
    buf_printf(b, "%s, %s", tr(head_of(r)), r->title);
    if (*r->note)
        buf_printf(b, ", %s", r->note);
    if (*r->says)
        buf_printf(b, ", %s", r->says);
    if (r->state)
        buf_printf(b, ", %s", tr(r->state == SEEK_OFF ? "Off" : "On"));
    if (r->more)
        buf_printf(b, ", %s", tr("opens a list"));
    if (k && k->k[0].key && os_brand.meta_keys) {
        buf_puts(b, S(", "));
        combo_spell(k->k[0], b);
    } else if (keys_of(w, r).n) {
        buf_puts(b, S(", "));
        buf_puts(b, keys_of(w, r));
    }
}

/**
 * Draw the icon of a row: that of a site or a space where it has one.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param r (const SeekRow*)
 * @param x (f32) its middle
 * @param y (f32)
 * @param on (bool) the row is chosen
 * @return (void)
 */
static void paint_icon(Win* w, Canvas* c, const Theme* t, const SeekRow* r, f32 x, f32 y, bool on) {
    const Color ink    = on ? t->on_accent : t->dim;
    const bool site    = r->kind == SEEK_TAB || r->kind == SEEK_PAGE;
    const Surface* fav = site ? profile_icon(&app.prof, str_c(r->url)) : NULL;
    if (fav)
        site_icon(c, t, fav, str_c(r->url), x, y, 16);
    else if (r->kind != SEEK_SPACE || !space_mark(c, r->id, x, y, 15, ink))
        ui_icon(c, (Icon)r->icon, x, y, 15, r->icon == IC_STAR_FULL && !on ? t->mark : ink);
}

/**
 * Draw what stands at the right end of a row: its keys and its state.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param r (const SeekRow*)
 * @param row (Rect)
 * @param ink (Color)
 * @return (f32) where the room for the title ends
 */
static f32 paint_end(Win* w, Canvas* c, const SeekRow* r, Rect row, Color ink) {
    f32 right         = row.x + row.w - 12;
    const Str texts[] = {str_c(r->more ? "\xE2\x80\xBA" : ""), str_c(r->says), keys_of(w, r)};
    for (size_t i = 0; i < ARRAY_LEN(texts); i++) {
        if (!texts[i].n)
            continue;
        const f32 kw = MIN(row.w / 2, ui_text_w(texts[i], i ? T_SMALL : T_BODY));
        ui_text(c, (Rect){right - kw, row.y, kw + 1, row.h}, texts[i], i ? T_SMALL : T_BODY, ink,
                TX_FADE);
        right -= kw + (i ? 14 : 8);
    }
    if (r->state == SEEK_CHOSEN) {
        ui_icon(c, IC_CHECK, right - 7, row.y + row.h / 2, 14, ink);
        right -= 24;
    } else if (r->state) {
        const Str s  = str_c(tr(r->state == SEEK_ON ? "On" : "Off"));
        const f32 sw = ui_text_w(s, T_SMALL);
        ui_text(c, (Rect){right - sw, row.y, sw + 1, row.h}, s, T_SMALL, ink, TX_CLIP);
        right -= sw + 14;
    }
    return right;
}

/**
 * Draw a row.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param i (int)
 * @param row (Rect) all of it, also what is out of sight
 * @return (void)
 */
static void paint_row(Win* w, Canvas* c, const Theme* t, int i, Rect row) {
    const SeekRow* r = &w->palette->list.rows.p[i];
    const bool on    = i == w->palette->sel;
    const Color sub  = on ? t->on_dim : t->dim;
    if (on)
        ui_rrect(c, row, 8, t->fill);
    else
        paint_hot(w, c, t, row, 8, H_SUG, i);
    paint_icon(w, c, t, r, row.x + 22, row.y + row.h / 2, on);
    const f32 x = row.x + 45, right = paint_end(w, c, r, row, sub);
    const Str title = str_c(r->title), note = str_c(r->note);
    const f32 tw = ui_text(c, (Rect){x, row.y, (right - x) * (note.n ? .66f : 1), row.h}, title,
                           T_BODY, on ? t->on_accent : t->text, TX_FADE);
    if (note.n)
        ui_text(c, (Rect){x + tw + 10, row.y, MAX(0, right - x - tw - 10), row.h}, note, T_SMALL,
                sub, TX_FADE);
}

/**
 * Draw a key on a small ground and what it does.
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param x (f32)
 * @param y (f32) the middle
 * @param key (const char*)
 * @param does (const char*) in English
 * @return (f32) where the next one begins
 */
static f32 paint_key(Canvas* c, const Theme* t, f32 x, f32 y, const char* key, const char* does) {
    const Str k = str_c(key), d = str_c(tr(does));
    const f32 kw = MAX(18, ui_text_w(k, T_KEY) + 9), dw = ui_text_w(d, T_SMALL);
    ui_rrect(c, (Rect){x, y - 9, kw, 18}, 4.5f, t->hover);
    ui_text(c, (Rect){x, y - 9, kw, 18}, k, T_KEY, t->dim, TX_CENTER | TX_CLIP);
    ui_text(c, (Rect){x + kw + 6, y - 9, dw + 1, 18}, d, T_SMALL, t->dim, TX_CLIP);
    return x + kw + dw + 20;
}

/**
 * Tell whether there is more to do with a row than what Return does.
 * @param kind (int)
 * @return (bool)
 */
static bool has_actions(int kind) {
    return kind != SEEK_FILL && kind != SEEK_SETTING && kind != SEEK_VALUE && kind != SEEK_STEP &&
           kind != SEEK_ACT && kind != SEEK_KEYS;
}

/**
 * Return what Return does with a row, in English.
 * @param r (const SeekRow*)
 * @return (const char*)
 */
static const char* return_does(const SeekRow* r) {
    if (r->kind == SEEK_SETTING || r->kind == SEEK_VALUE)
        return r->more ? "Open" : "Change";
    const bool runs = r->kind == SEEK_COMMAND || r->kind == SEEK_ADDON || r->kind == SEEK_ACT ||
                      r->kind == SEEK_KEYS;
    return runs && !r->more ? "Run" : "Open";
}

/**
 * Draw what the keys do with the chosen row.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param x (f32)
 * @param y (f32) the middle
 * @return (f32) where the last one ends
 */
static f32 paint_keys(Win* w, Canvas* c, const Theme* t, f32 x, f32 y) {
    const Palette* p = w->palette;
    const bool mac   = os_brand.meta_keys;
    const SeekRow* r = p->list.rows.n ? &p->list.rows.p[p->sel] : NULL;
    if (r)
        x = paint_key(c, t, x, y, "↩", return_does(r));
    if (r && (r->kind == SEEK_PAGE || r->kind == SEEK_SEARCH))
        x = paint_key(c, t, x, y, mac ? "⌘↩" : "Ctrl ↩", "Open Behind");
    if (r && r->kind == SEEK_TAB)
        x = paint_key(c, t, x, y, mac ? "⌘⌫" : "Ctrl ⌫", "Close Tab");
    if (r && (w->cmd.text.n || p->moved) && has_actions(r->kind))
        x = paint_key(c, t, x, y, mac ? "⌘K" : "Ctrl K", "Actions");
    if (p->way.n && !w->cmd.text.n)
        x = paint_key(c, t, x, y, palette_listens(w) ? "esc" : "⌫", "Back");
    return x;
}

/**
 * Draw the foot: what the keys do, and before anything is typed, the signs that limit the list.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @return (void)
 */
static void paint_foot(Win* w, Canvas* c, const Theme* t) {
    static const char* const signs[][2] = {{">", "Commands"}, {"@", "Tabs"}, {"/", "History"}};
    const Rect card                     = w->g.card;
    const f32 top = card.y + card.h - FOOT_H, y = top + FOOT_H / 2;
    Paint line = paint_color(t->card_edge);
    canvas_fill_rect(c, (Rect){card.x + 1, top, card.w - 2, 1 / w->dpr}, &line);
    const f32 x = paint_keys(w, c, t, card.x + 14, y);
    if (w->cmd.text.n || w->palette->way.n)
        return;
    f32 all = 0;
    for (size_t i = 0; i < ARRAY_LEN(signs); i++)
        all += 18 + ui_text_w(str_c(tr(signs[i][1])), T_SMALL) + 20;
    f32 at = card.x + card.w - all;
    for (size_t i = 0; i < ARRAY_LEN(signs) && at > x; i++)
        at = paint_key(c, t, at, y, signs[i][0], signs[i][1]);
}

/**
 * Draw what there is to say about keys that were pressed.
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param why (const char*)
 * @param box (Rect)
 * @return (void)
 */
static void paint_why(Canvas* c, const Theme* t, const char* why, Rect box) {
    Str lines[6];
    const int n = ui_wrap(str_c(why), T_BODY, box.w, ARRAY_LEN(lines), lines);
    for (int i = 0; i < n; i++)
        ui_text(c, (Rect){box.x, box.y + 19 * (f32)i, box.w, 19}, lines[i], T_BODY, t->text,
                TX_FADE);
}

/**
 * Draw the card.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param now (f64)
 * @return (void)
 */
void palette_paint(Win* w, Canvas* c, const Theme* t, f64 now) {
    const Geom* g    = &w->g;
    const Palette* p = w->palette;
    const Rect l     = g->sug;
    TextField* f     = win_field(w);
    Paint line       = paint_color(t->card_edge);
    paint_card(c, t, g->card, 13, 1 / w->dpr);
    ui_icon(c, IC_COMMAND, g->card.x + 27, g->addr.y + FIELD_H / 2, 18, t->dim);
    f32 x = g->card.x + 50;
    for (size_t i = 0; i < p->way.n; i++) {
        const Rect r = {x, g->addr.y + FIELD_H / 2 - 12, way_width(&p->way.p[i]), 24};
        ui_rrect(c, r, 6, t->hover);
        ui_text(c, (Rect){r.x + 8, r.y, r.w - 15, r.h}, str_c(p->way.p[i].label), T_SMALL, t->text,
                TX_FADE);
        x += r.w + 6;
    }
    const char* hint = palette_listens(w) ? "Press the new keys"
                       : !p->way.n        ? "Type a command, or search for anything"
                       : vec_last(&p->way).step == STEP_MOVE ? "Space, folder or a new name"
                                                             : "Type to narrow it down";
    if (f)
        paint_text_field(w, c, t, f, g->addr_text, true, hint, now);
    canvas_fill_rect(c, (Rect){g->card.x + 1, l.y, g->card.w - 2, 1 / w->dpr}, &line);
    canvas_save(c);
    canvas_clip_rect(c, (Rect){l.x, l.y + 1 / w->dpr, l.w, l.h - 1 / w->dpr});
    f32 y = l.y + PAD - p->scroll;
    for (int i = 0; (size_t)i < p->list.rows.n && y < l.y + l.h; i++) {
        if (leads(p, i)) {
            if (y + HEAD_H > l.y)
                ui_text(c, (Rect){l.x + PAD + 14, y + 3, l.w - 40, HEAD_H - 3},
                        str_c(tr(head_of(&p->list.rows.p[i]))), T_HEAD, t->dim, TX_FADE);
            y += HEAD_H;
        }
        if (y + ROW_H > l.y)
            paint_row(w, c, t, i, (Rect){l.x + PAD, y, l.w - 2 * PAD, ROW_H});
        y += ROW_H;
    }
    if (p->why)
        paint_why(c, t, p->why, (Rect){l.x + PAD + 14, y + 8, l.w - 2 * PAD - 28, l.y + l.h - y});
    canvas_restore(c);
    paint_foot(w, c, t);
}
