#include "picker.h"

typedef struct Look {
    View* v;
    Canvas* c;
    f32 px;
    Color card, edge, text, dim, faint, hover, press, accent, on, link, field;
} Look;

/**
 * Return a color with its alpha multiplied.
 * @param c (Color)
 * @param a (f32)
 * @return (Color)
 */
static Color fade(Color c, f32 a) {
    c.a *= a;
    return c;
}

/**
 * Return the colors of the card, which are those of the cards of the window.
 * @param dark (bool)
 * @return (Look)
 */
static Look look(bool dark) {
    const Color ink = dark ? (Color){1, 1, 1, 1} : (Color){0, 0, 0, 1};
    return (Look){.card   = dark ? (Color){.184f, .188f, .204f, 1} : (Color){1, 1, 1, 1},
                  .edge   = fade(ink, .12f),
                  .text   = dark ? (Color){.95f, .95f, .957f, 1} : (Color){.11f, .11f, .122f, 1},
                  .dim    = dark ? (Color){.68f, .685f, .71f, 1} : (Color){.38f, .384f, .41f, 1},
                  .faint  = fade(ink, dark ? .26f : .28f),
                  .hover  = fade(ink, dark ? .08f : .06f),
                  .press  = fade(ink, dark ? .14f : .11f),
                  .field  = fade(ink, dark ? .07f : .045f),
                  .accent = picker_habits.accent,
                  .on     = picker_habits.on_accent,
                  .link   = picker_habits.link[dark]};
}

/**
 * Fill a rect with round corners.
 * @param l (const Look*)
 * @param r (Rect)
 * @param rad (f32)
 * @param col (Color)
 * @return (void)
 */
static void round_rect(const Look* l, Rect r, f32 rad, Color col) {
    Path p  = {0};
    Paint k = paint_color(col);
    path_rrect(&p, r, (f32[8]){rad, rad, rad, rad, rad, rad, rad, rad});
    canvas_fill_path(l->c, &p, false, &k);
    path_free(&p);
}

/**
 * Draw the outline of a rect with round corners, inside of it.
 * @param l (const Look*)
 * @param r (Rect)
 * @param rad (f32)
 * @param w (f32) of the line
 * @param col (Color)
 * @return (void)
 */
static void ring(const Look* l, Rect r, f32 rad, f32 w, Color col) {
    Path p      = {0};
    Paint k     = paint_color(col);
    const f32 h = w / 2;
    rad -= h;
    path_rrect(&p, (Rect){r.x + h, r.y + h, r.w - w, r.h - w},
               (f32[8]){rad, rad, rad, rad, rad, rad, rad, rad});
    canvas_stroke_path(l->c, &p, &(Stroke){.width = w, .miter = 4}, &k);
    path_free(&p);
}

/**
 * Draw a line of text in the font of the system, in the middle of a rect.
 * @param l (const Look*)
 * @param s (Str)
 * @param r (Rect)
 * @param size (f32)
 * @param weight (int)
 * @param col (Color)
 * @param align (int) 0 left, 1 center, 2 right
 * @return (f32) its width
 */
static f32 text(const Look* l, Str s, Rect r, f32 size, int weight, Color col, int align) {
    const Atom families[] = {ATOM("system-ui"), ATOM("sans-serif")};
    const FontDesc d      = {
             .families = families, .nfamilies = 2, .size = size, .weight = weight, .stretch = 100};
    return draw_text(l->v, l->c, &d, s, r, col, align);
}

/**
 * Draw a number in the digits of the language.
 * @param l (const Look*)
 * @param k (const Picker*)
 * @param n (int)
 * @param width (int) of zeros in front
 * @param r (Rect)
 * @param size (f32)
 * @param weight (int)
 * @param col (Color)
 * @return (void)
 */
static void number(const Look* l, const Picker* k, int n, int width, Rect r, f32 size, int weight,
                   Color col) {
    Buf b = {0};
    js_calendar_number(&k->words, n, width, &b);
    text(l, buf_str(&b), r, size, weight, col, 1);
    buf_free(&b);
}

/**
 * Draw an arrow head.
 * @param l (const Look*)
 * @param x (f32) its middle
 * @param y (f32)
 * @param dx (f32) where it points
 * @param dy (f32)
 * @param col (Color)
 * @return (void)
 */
static void chevron(const Look* l, f32 x, f32 y, f32 dx, f32 dy, Color col) {
    Path p  = {0};
    Paint k = paint_color(col);
    path_move(&p, x - dx / 2 - dy, y - dy / 2 - dx);
    path_line(&p, x + dx / 2, y + dy / 2);
    path_line(&p, x - dx / 2 + dy, y - dy / 2 + dx);
    canvas_stroke_path(
        l->c, &p, &(Stroke){.width = 1.6f, .miter = 4, .cap = CAP_ROUND, .join = JOIN_ROUND}, &k);
    path_free(&p);
}

/**
 * Draw the ground of something that can be pressed.
 * @param l (const Look*)
 * @param k (const Picker*)
 * @param what (HitWhat)
 * @param r (Rect)
 * @return (void)
 */
static void ground(const Look* l, const Picker* k, HitWhat what, Rect r) {
    if (k->hot.what == what)
        round_rect(l, r, 7, k->held.what == what ? l->press : l->hover);
}

/**
 * Draw the heading: what is on show, and the arrows.
 * @param l (const Look*)
 * @param k (const Picker*)
 * @return (void)
 */
static void paint_head(const Look* l, const Picker* k) {
    const Rect t = pick_place(k, HIT_TITLE);
    Buf s        = {0};
    if (k->view == VIEW_DAYS)
        js_calendar_heading(&k->words, k->y, k->m, &s);
    else
        js_calendar_number(&k->words, k->view == VIEW_MONTHS ? k->y : (int)pick_cell(k, 0), 1, &s);
    if (k->view == VIEW_YEARS) {
        buf_puts(&s, S(" – "));
        js_calendar_number(&k->words, (int)pick_cell(k, 11), 1, &s);
    }
    const bool rtl = k->words.rtl, more = k->view != VIEW_YEARS;
    if (more)
        ground(l, k, HIT_TITLE, (Rect){t.x, t.y + 1, t.w, t.h - 2});
    const Rect at = {t.x + 10, t.y, t.w - 20, t.h};
    const f32 w   = text(l, buf_str(&s), at, 14, 600, l->text, rtl ? 2 : 0);
    if (more)
        chevron(l, rtl ? at.x + at.w - w - 13 : at.x + w + 13, t.y + t.h / 2 + 1, 0, 3.2f, l->dim);
    buf_free(&s);
    for (int i = HIT_PREV; i <= HIT_NEXT; i++) {
        const Rect r = pick_place(k, i);
        ground(l, k, i, r);
        chevron(l, r.x + r.w / 2, r.y + r.h / 2, (i == HIT_NEXT) == !rtl ? 4.4f : -4.4f, 0,
                l->text);
    }
}

/**
 * Draw what lies under the text of a cell: whether it is chosen, has the keyboard or the mouse.
 * @param l (const Look*)
 * @param k (const Picker*)
 * @param v (i64) the cell
 * @param in (Rect)
 * @param rad (f32)
 * @return (void)
 */
static void paint_state(const Look* l, const Picker* k, i64 v, Rect in, f32 rad) {
    const bool on = pick_chosen(k, v), here = v == pick_cursor(k) && k->part == PART_GRID,
               hot = k->hot.what == HIT_CELL && k->hot.v == v;
    if (on)
        round_rect(l, in, rad, l->accent);
    else if (hot)
        round_rect(l, in, rad, k->held.what == HIT_CELL ? l->press : l->hover);
    if (here && !on)
        ring(l, in, rad, 1.5f, l->accent);
    else if (here && k->moved)
        ring(l, (Rect){in.x + 2, in.y + 2, in.w - 4, in.h - 4}, rad - 2, 1.5f, fade(l->on, .9f));
}

/**
 * Draw one cell of the calendar.
 * @param l (const Look*)
 * @param k (const Picker*)
 * @param i (int)
 * @return (void)
 */
static void paint_cell(const Look* l, const Picker* k, int i) {
    const i64 v     = pick_cell(k, i);
    const Rect r    = pick_cell_place(k, i);
    const bool days = k->view == VIEW_DAYS, week = k->type == CTL_WEEK && days,
               ok = pick_ok(k, k->view, v), on = pick_chosen(k, v);
    int y = 0, m = 0, d = 0;
    if (days)
        js_calendar_date(v, &y, &m, &d);
    const Rect in = days ? (Rect){r.x + (r.w - 30) / 2, r.y + 1, 30, 30}
                         : (Rect){r.x + 3, r.y + 5, r.w - 6, r.h - 10};
    if (!week)
        paint_state(l, k, v, in, days ? 15 : 9);
    const bool other = days && m != k->m, today = days ? v == k->today_day : false;
    const Color ink = !ok     ? l->faint
                      : on    ? l->on
                      : other ? fade(l->dim, .75f)
                      : today ? l->link
                              : l->text;
    if (days) {
        number(l, k, d, 1, r, 13, today || on ? 600 : 400, ink);
        if (today)
            round_rect(l, (Rect){r.x + r.w / 2 - 1.5f, r.y + r.h - 7, 3, 3}, 1.5f,
                       on ? l->on : l->accent);
    } else if (k->view == VIEW_MONTHS)
        text(l, k->words.month_short[v - 1], in, 13, on ? 600 : 400, ink, 1);
    else
        number(l, k, (int)v, 1, in, 13, on ? 600 : 400, ink);
}

/**
 * Draw what lies under the days of a week field: whole rows, and the numbers of the weeks.
 * @param l (const Look*)
 * @param k (const Picker*)
 * @return (void)
 */
static void paint_weeks(const Look* l, const Picker* k) {
    const Rect g = pick_grid(k);
    for (int i = 0; i < 6; i++) {
        const i64 monday = pick_cell(k, i * 7);
        const Rect a     = pick_cell_place(k, i * 7);
        const Rect row   = {g.x, a.y + 1, g.w, a.h - 2};
        const bool on = pick_chosen(k, monday), here = k->day >= monday && k->day < monday + 7,
                   hot = k->hot.what == HIT_CELL && k->hot.v >= monday && k->hot.v < monday + 7;
        int y, m, d;
        js_calendar_date(monday + 3, &y, &m, &d);
        const int n = (int)((monday + 3 - js_calendar_days(y, 1, 1)) / 7) + 1;
        if (on)
            round_rect(l, row, 9, l->accent);
        else if (hot)
            round_rect(l, row, 9, l->hover);
        if (here && !on)
            ring(l, row, 9, 1.5f, l->accent);
        const Rect at = {k->words.rtl ? g.x + g.w - PICK_CELL_W : g.x, a.y, PICK_CELL_W, a.h};
        number(l, k, n, 1, at, 11, 600, on ? fade(l->on, .85f) : l->dim);
    }
}

/**
 * Draw the calendar.
 * @param l (const Look*)
 * @param k (const Picker*)
 * @return (void)
 */
static void paint_grid(const Look* l, const Picker* k) {
    paint_head(l, k);
    if (k->view == VIEW_DAYS) {
        for (int i = 0; i < 7; i++) {
            Rect r = pick_cell_place(k, i);
            r.y -= PICK_WEEK;
            r.h = PICK_WEEK;
            text(l, k->words.day[(pick_first(k) - 1 + i) % 7], r, 11, 500, l->dim, 1);
        }
        if (k->type == CTL_WEEK)
            paint_weeks(l, k);
    }
    for (int i = 0; i < pick_ncells(k); i++)
        paint_cell(l, k, i);
}

/**
 * Draw a column of the clock.
 * @param l (const Look*)
 * @param k (const Picker*)
 * @param part (PickPart)
 * @return (void)
 */
static void paint_column(const Look* l, const Picker* k, PickPart part) {
    PickItem it[60];
    const Rect r = pick_column(k, part);
    const int n = pick_items(k, part, it), now = pick_item_now(k, part);
    const f32 scroll = part <= PART_SECOND ? k->scroll[part - PART_HOUR] : 0,
              all    = (f32)n * PICK_ROW;
    const bool keys  = k->part == part;
    canvas_save(l->c);
    canvas_clip_rect(l->c, r);
    for (int i = 0; i < n; i++) {
        const Rect row = {r.x + 3, r.y + (f32)i * PICK_ROW - scroll + 1, r.w - 6, PICK_ROW - 2};
        const bool on  = it[i].v == now,
                   hot = k->hot.what == HIT_ITEM && k->hot.part == part && k->hot.v == it[i].v;
        if (row.y > r.y + r.h || row.y + row.h < r.y)
            continue;
        if (on)
            round_rect(l, row, 7, keys ? l->accent : l->press);
        else if (hot)
            round_rect(l, row, 7, l->hover);
        const Color ink  = !it[i].ok ? l->faint : on && keys ? l->on : l->text;
        const int weight = on ? 600 : 400;
        if (part == PART_HALF)
            text(l, it[i].v ? k->words.pm : k->words.am, row, 13, weight, ink, 1);
        else
            number(l, k, part == PART_HOUR && k->words.h12 ? (it[i].v + 11) % 12 + 1 : it[i].v,
                   part == PART_HOUR && k->words.h12 ? 1 : 2, row, 13, weight, ink);
    }
    if (all > r.h + 1) {
        const f32 h = MAX(24, r.h * r.h / all);
        round_rect(l, (Rect){r.x + r.w - 3, r.y + (r.h - h) * scroll / (all - r.h), 2.5f, h}, 1.2f,
                   l->faint);
    }
    canvas_restore(l->c);
}

/**
 * Draw the buttons below.
 * @param l (const Look*)
 * @param k (const Picker*)
 * @return (void)
 */
static void paint_foot(const Look* l, const Picker* k) {
    static const u8 both[] = {HIT_CLEAR, HIT_NOW};
    const bool rtl         = k->words.rtl;
    for (size_t i = 0; i < ARRAY_LEN(both); i++) {
        const Rect r = pick_place(k, both[i]);
        if (rect_empty(r))
            continue;
        const bool now   = both[i] == HIT_NOW;
        const Str s      = str_c(!now ? k->clear : pick_has_clock(k) ? k->now : k->today);
        const bool right = now != rtl;
        const f32 w      = MIN(text(l, s, (Rect){0}, 13, 500, l->text, 0) + 20, r.w);
        const Rect b     = {right ? r.x + r.w - w : r.x, r.y, w, r.h - 2};
        ground(l, k, both[i], b);
        text(l, s, b, 13, 500, now ? l->link : l->dim, 1);
    }
}

/**
 * Fill a rect with a gradient from side to side or from top to bottom.
 * @param l (const Look*)
 * @param r (Rect)
 * @param rad (f32)
 * @param down (bool)
 * @param stops (const GradStop*)
 * @param n (int)
 * @return (void)
 */
static void gradient(const Look* l, Rect r, f32 rad, bool down, const GradStop* stops, int n) {
    Path p        = {0};
    const Paint k = {.kind   = PAINT_LINEAR,
                     .p0     = {r.x, r.y},
                     .p1     = {down ? r.x : r.x + r.w, down ? r.y + r.h : r.y},
                     .stops  = stops,
                     .nstops = n,
                     .xf     = MAT_ID};
    path_rrect(&p, r, (f32[8]){rad, rad, rad, rad, rad, rad, rad, rad});
    canvas_fill_path(l->c, &p, false, &k);
    path_free(&p);
}

/**
 * Draw the knob on the square or on the bar.
 * @param l (const Look*)
 * @param x (f32)
 * @param y (f32)
 * @param col (Color)
 * @param keys (bool) it has the keyboard
 * @return (void)
 */
static void knob(const Look* l, f32 x, f32 y, Color col, bool keys) {
    const f32 s   = keys ? 10 : 8.5f;
    const Rect at = {x - s, y - s, 2 * s, 2 * s};
    round_rect(l, (Rect){at.x - 1, at.y - .5f, at.w + 2, at.h + 2}, s + 1, (Color){0, 0, 0, .28f});
    round_rect(l, at, s, (Color){1, 1, 1, 1});
    round_rect(l, (Rect){at.x + 2.5f, at.y + 2.5f, at.w - 5, at.h - 5}, s - 2.5f, col);
}

/**
 * Draw the color picker.
 * @param l (const Look*)
 * @param k (const Picker*)
 * @return (void)
 */
static void paint_colors(const Look* l, const Picker* k) {
    const Rect sq = color_place(k, HIT_SQUARE, 0), bar = color_place(k, HIT_HUE, 0),
               now = color_place(k, HIT_NOW, 0), num = color_place(k, HIT_TITLE, 0);
    const Color hue = color_of_hsv(k->hue, 1, 1), c = color_now(k);
    GradStop rainbow[7];
    gradient(l, sq, 8, false, (GradStop[]){{0, {1, 1, 1, 1}}, {1, hue}}, 2);
    gradient(l, sq, 8, true, (GradStop[]){{0, {0, 0, 0, 0}}, {1, {0, 0, 0, 1}}}, 2);
    ring(l, sq, 8, l->px, l->edge);
    for (int i = 0; i < 7; i++)
        rainbow[i] = (GradStop){(f32)i / 6, color_of_hsv((f32)i / 6, 1, 1)};
    gradient(l, bar, bar.h / 2, false, rainbow, 7);
    knob(l, bar.x + k->hue * bar.w, bar.y + bar.h / 2, hue, k->part == PART_HUE);
    knob(l, sq.x + k->sat * sq.w, sq.y + (1 - k->val) * sq.h, c, k->part == PART_SQUARE);
    round_rect(l, now, now.w / 2, c);
    ring(l, now, now.w / 2, l->px, l->edge);
    char hex[16];
    if (k->nhex)
        snprintf(hex, sizeof hex, "#%.*s", k->nhex, k->hex);
    else
        snprintf(hex, sizeof hex, "#%02X%02X%02X", (int)lroundf(c.r * 255), (int)lroundf(c.g * 255),
                 (int)lroundf(c.b * 255));
    round_rect(l, num, 7, l->field);
    if (k->nhex)
        ring(l, num, 7, 1.5f, l->accent);
    text(l, str_c(hex), num, 12, 500, l->text, 1);
    for (int i = 0; i < k->nswatch; i++) {
        const Rect r = color_place(k, HIT_SWATCH, i);
        round_rect(l, r, 6, k->swatches[i]);
        ring(l, r, 6, l->px, l->edge);
        if (k->part == PART_SWATCHES && k->swatch == i)
            ring(l, (Rect){r.x - 2.5f, r.y - 2.5f, r.w + 5, r.h + 5}, 8.5f, 1.8f, l->accent);
    }
}

/**
 * Draw a picker.
 * @param k (const Picker*)
 * @param v (View*) of the field, whose fonts are used
 * @param c (Canvas*)
 * @param r (Rect)
 * @return (void)
 */
void picker_paint(const Picker* k, View* v, Canvas* c, Rect r) {
    Look l         = look(k->dark);
    const f32 many = canvas_transform(c).d;
    l.v            = v;
    l.c            = c;
    l.px           = many > 0 ? 1 / many : 1;
    const f32 a = k->dark ? .5f : .22f, rad[8] = {12, 12, 12, 12, 12, 12, 12, 12};
    canvas_draw_shadow(c, (Rect){r.x, r.y + 5, r.w, r.h}, rad, 9, (Color){0, 0, 0, a * .8f}, NULL,
                       false);
    canvas_draw_shadow(c, (Rect){r.x, r.y + 1, r.w, r.h}, rad, 1.5f, (Color){0, 0, 0, a * .5f},
                       NULL, false);
    round_rect(&l, r, 12, l.card);
    ring(&l, r, 12, l.px, l.edge);
    canvas_save(c);
    canvas_concat(c, (Mat){1, 0, 0, 1, r.x, r.y});
    if (k->type == CTL_COLOR)
        paint_colors(&l, k);
    else {
        if (pick_has_grid(k))
            paint_grid(&l, k);
        for (int p = PART_HOUR; p <= PART_HALF; p++)
            if (pick_has_part(k, (PickPart)p))
                paint_column(&l, k, (PickPart)p);
        paint_foot(&l, k);
    }
    canvas_restore(c);
}
