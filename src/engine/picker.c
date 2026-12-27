#include "picker.h"
#include "os.h"
#include <time.h>

#define DAY_MS 86400000
#define HOUR_MS 3600000
#define MINUTE_MS 60000
#define YEAR_LAST 275760
#define YEARS 12

PickerHabits picker_habits = {.locale    = "en-US",
                              .accent    = {.04f, .42f, 1, 1},
                              .on_accent = {1, 1, 1, 1},
                              .link      = {{.04f, .42f, 1, 1}, {.4f, .66f, 1, 1}}};

/**
 * Return how the user writes dates, asked for now when nobody has needed it before.
 * @return (Str)
 */
Str picker_locale(void) {
    if (!*picker_habits.locale && picker_habits.ask)
        picker_habits.ask(picker_habits.locale, sizeof picker_habits.locale);
    return str_c(picker_habits.locale);
}

static const struct {
    const char *lang, *today, *now, *clear;
} button_words[] = {
    {"en", "Today", "Now", "Clear"},
    {"ar", "اليوم", "الآن", "مسح"},
    {"bg", "Днес", "Сега", "Изчистване"},
    {"bn", "আজ", "এখন", "মুছুন"},
    {"cs", "Dnes", "Nyní", "Vymazat"},
    {"da", "I dag", "Nu", "Ryd"},
    {"de", "Heute", "Jetzt", "Löschen"},
    {"el", "Σήμερα", "Τώρα", "Απαλοιφή"},
    {"es", "Hoy", "Ahora", "Borrar"},
    {"fa", "امروز", "اکنون", "پاک کردن"},
    {"fi", "Tänään", "Nyt", "Tyhjennä"},
    {"fr", "Aujourd’hui", "Maintenant", "Effacer"},
    {"he", "היום", "עכשיו", "ניקוי"},
    {"hi", "आज", "अभी", "मिटाएँ"},
    {"hu", "Ma", "Most", "Törlés"},
    {"id", "Hari ini", "Sekarang", "Hapus"},
    {"it", "Oggi", "Adesso", "Cancella"},
    {"ja", "今日", "現在", "クリア"},
    {"ko", "오늘", "지금", "지우기"},
    {"nb", "I dag", "Nå", "Tøm"},
    {"nl", "Vandaag", "Nu", "Wissen"},
    {"pl", "Dzisiaj", "Teraz", "Wyczyść"},
    {"pt", "Hoje", "Agora", "Limpar"},
    {"ro", "Azi", "Acum", "Șterge"},
    {"ru", "Сегодня", "Сейчас", "Очистить"},
    {"sv", "I dag", "Nu", "Rensa"},
    {"th", "วันนี้", "ตอนนี้", "ล้าง"},
    {"tr", "Bugün", "Şimdi", "Temizle"},
    {"uk", "Сьогодні", "Зараз", "Очистити"},
    {"vi", "Hôm nay", "Bây giờ", "Xóa"},
    {"zh", "今天", "现在", "清除"},
    {"zh-Hant", "今天", "現在", "清除"},
};

/**
 * Tell whether a control has a picker of its own.
 * @param t (ControlType)
 * @return (bool)
 */
bool picker_fits(ControlType t) { return (t >= CTL_DATE && t <= CTL_DATETIME) || t == CTL_COLOR; }

/**
 * Tell whether a picker has a calendar.
 * @param k (const Picker*)
 * @return (bool)
 */
bool pick_has_grid(const Picker* k) {
    return k->type >= CTL_DATE && k->type <= CTL_DATETIME && k->type != CTL_TIME;
}

/**
 * Tell whether a picker has a clock.
 * @param k (const Picker*)
 * @return (bool)
 */
bool pick_has_clock(const Picker* k) { return k->type == CTL_TIME || k->type == CTL_DATETIME; }

/**
 * Tell whether a picker has a part.
 * @param k (const Picker*)
 * @param part (PickPart)
 * @return (bool)
 */
bool pick_has_part(const Picker* k, PickPart part) {
    switch (part) {
    case PART_GRID:
        return pick_has_grid(k);
    case PART_HOUR:
    case PART_MINUTE:
        return pick_has_clock(k);
    case PART_SECOND:
        return pick_has_clock(k) && k->step > 0 && fmod(k->step, MINUTE_MS) != 0;
    case PART_HALF:
        return pick_has_clock(k) && k->words.h12;
    default:
        return k->type == CTL_COLOR;
    }
}

/**
 * Return the first number from a to b that is on a step and in a range.
 * @param k (const Picker*)
 * @param a (f64)
 * @param b (f64)
 * @param lo (f64)
 * @param hi (f64)
 * @return (f64) NAN when there is none
 */
static f64 first_in(const Picker* k, f64 a, f64 b, f64 lo, f64 hi) {
    a = MAX(a, lo);
    b = MIN(b, hi);
    if (k->step > 0)
        a = k->base + ceil((a - k->base) / k->step - 1e-9) * k->step;
    return a <= b ? a : NAN;
}

/**
 * Return the first number from a to b that the field takes.
 * @param k (const Picker*)
 * @param a (f64)
 * @param b (f64)
 * @return (f64) NAN when there is none
 */
static f64 first_good(const Picker* k, f64 a, f64 b) {
    const f64 lo = k->has_lo ? k->lo : -INFINITY, hi = k->has_hi ? k->hi : INFINITY;
    if (!k->wraps)
        return first_in(k, a, b, lo, hi);
    const f64 early = first_in(k, a, b, -INFINITY, hi);
    return isnan(early) ? first_in(k, a, b, lo, INFINITY) : early;
}

/**
 * Find the numbers that a cell of the calendar stands for.
 * @param k (const Picker*)
 * @param view (PickView)
 * @param cell (i64) a day, a month of the year on show, or a year
 * @param a (f64*)
 * @param b (f64*)
 * @return (void)
 */
static void span_of(const Picker* k, PickView view, i64 cell, f64* a, f64* b) {
    if (k->type == CTL_MONTH) {
        const f64 from = view == VIEW_YEARS ? (f64)((cell - 1970) * 12)
                                            : (f64)(((i64)k->y - 1970) * 12 + cell - 1);
        *a             = from;
        *b             = from + (view == VIEW_YEARS ? 11 : 0);
        return;
    }
    i64 from = cell, to = cell + 1;
    if (view == VIEW_MONTHS) {
        from = js_calendar_days(k->y, (int)cell, 1);
        to   = js_calendar_days(k->y, (int)cell + 1, 1);
    } else if (view == VIEW_YEARS) {
        from = js_calendar_days(cell, 1, 1);
        to   = js_calendar_days(cell + 1, 1, 1);
    } else if (k->type == CTL_WEEK) {
        from = cell - ((cell + 3) % 7 + 7) % 7;
        to   = from + 1;
    }
    *a = (f64)from * DAY_MS;
    *b = (f64)to * DAY_MS - 1;
}

/**
 * Tell whether a cell holds something that the field takes.
 * @param k (const Picker*)
 * @param view (PickView)
 * @param cell (i64)
 * @return (bool)
 */
bool pick_ok(const Picker* k, PickView view, i64 cell) {
    f64 a, b;
    span_of(k, view, cell, &a, &b);
    return !isnan(first_good(k, a, b));
}

/**
 * Return the day of the week in the first column.
 * @param k (const Picker*)
 * @return (int) 1 Monday to 7 Sunday; the weeks of a week field begin on Monday
 */
int pick_first(const Picker* k) { return k->type == CTL_WEEK ? 1 : k->words.first; }

/**
 * Return how many cells the view has.
 * @param k (const Picker*)
 * @return (int)
 */
int pick_ncells(const Picker* k) { return k->view == VIEW_DAYS ? 42 : 12; }

/**
 * Return what is in a place of the view.
 * @param k (const Picker*)
 * @param i (int)
 * @return (i64) a day, a month or a year
 */
i64 pick_cell(const Picker* k, int i) {
    if (k->view == VIEW_MONTHS)
        return i + 1;
    if (k->view == VIEW_YEARS)
        return (i64)(k->y - 1) / YEARS * YEARS + 1 + i;
    const i64 one = js_calendar_days(k->y, k->m, 1);
    const int day = (int)(((one + 3) % 7 + 7) % 7) + 1;
    return one - (day - pick_first(k) + 7) % 7 + i;
}

/**
 * Return the cell that the keyboard is on.
 * @param k (const Picker*)
 * @return (i64)
 */
i64 pick_cursor(const Picker* k) {
    return k->view == VIEW_DAYS ? k->day : k->view == VIEW_MONTHS ? k->m : k->y;
}

/**
 * Tell whether the value of the field is in a cell.
 * @param k (const Picker*)
 * @param cell (i64)
 * @return (bool)
 */
bool pick_chosen(const Picker* k, i64 cell) {
    f64 a, b;
    span_of(k, k->view, cell, &a, &b);
    return k->has_value && k->value >= a && k->value <= b;
}

/**
 * Show the month of the cursor.
 * @param k (Picker*)
 * @return (void)
 */
static void follow(Picker* k) {
    int d;
    js_calendar_date(k->day, &k->y, &k->m, &d);
}

/**
 * Put the cursor on another day, within the years that a field takes.
 * @param k (Picker*)
 * @param day (i64)
 * @return (void)
 */
static void set_day(Picker* k, i64 day) {
    k->day   = CLAMP(day, js_calendar_days(1, 1, 1), js_calendar_days(YEAR_LAST, 1, 1));
    k->moved = true;
    follow(k);
}

/**
 * Show another month or year, with the cursor on the same day of it if there is one.
 * @param k (Picker*)
 * @param months (int)
 * @return (void)
 */
static void turn(Picker* k, int months) {
    int y, m, d;
    js_calendar_date(k->day, &y, &m, &d);
    i64 at        = CLAMP((i64)k->y * 12 + k->m - 1 + months, 12, (i64)YEAR_LAST * 12);
    k->y          = (int)(at / 12);
    k->m          = (int)(at % 12) + 1;
    const i64 one = js_calendar_days(k->y, k->m, 1), next = js_calendar_days(k->y, k->m + 1, 1);
    k->day   = MIN(one + d - 1, next - 1);
    k->moved = true;
}

/**
 * Turn the page that is on show: a month, a year or twelve years.
 * @param k (Picker*)
 * @param by (int) 1 or -1
 * @return (void)
 */
static void page(Picker* k, int by) {
    turn(k, by * (k->view == VIEW_DAYS ? 1 : k->view == VIEW_MONTHS ? 12 : 12 * YEARS));
}

/**
 * Return the time that the clock starts to count from: midnight of the day of the cursor.
 * @param k (const Picker*)
 * @return (f64)
 */
static f64 midnight(const Picker* k) { return k->type == CTL_DATETIME ? (f64)k->day * DAY_MS : 0; }

/**
 * Return the milliseconds that an entry of a column begins with, and how long it is.
 * @param k (const Picker*)
 * @param part (PickPart)
 * @param v (int)
 * @param len (int*)
 * @return (int)
 */
static int item_ms(const Picker* k, PickPart part, int v, int* len) {
    const int hour = k->clock / HOUR_MS * HOUR_MS, minute = k->clock / MINUTE_MS * MINUTE_MS;
    *len = part == PART_HALF     ? 12 * HOUR_MS
           : part == PART_HOUR   ? HOUR_MS
           : part == PART_MINUTE ? MINUTE_MS
                                 : 1000;
    return v * *len + (part == PART_MINUTE ? hour : part == PART_SECOND ? minute : 0);
}

/**
 * Return the entry of a column that the clock is on.
 * @param k (const Picker*)
 * @param part (PickPart)
 * @return (int)
 */
int pick_item_now(const Picker* k, PickPart part) {
    const int s = k->clock / 1000;
    return part == PART_HALF     ? s / 43200
           : part == PART_HOUR   ? s / 3600
           : part == PART_MINUTE ? s / 60 % 60
                                 : s % 60;
}

/**
 * List the entries of a column: those that are on a step.
 * @param k (const Picker*)
 * @param part (PickPart)
 * @param out (PickItem[60])
 * @return (int)
 */
int pick_items(const Picker* k, PickPart part, PickItem out[60]) {
    const int half = k->words.h12 && part == PART_HOUR ? k->clock / (12 * HOUR_MS) * 12 : 0;
    const int from = half, to = part == PART_HALF   ? 2
                                : part != PART_HOUR ? 60
                                : k->words.h12      ? half + 12
                                                    : 24;
    int n = 0;
    for (int v = from; v < to; v++) {
        int len;
        const f64 a = midnight(k) + item_ms(k, part, v, &len), b = a + len - 1;
        if (part == PART_HALF || !isnan(first_in(k, a, b, -INFINITY, INFINITY)))
            out[n++] = (PickItem){v, !isnan(first_good(k, a, b))};
    }
    return n;
}

/**
 * Set the clock to an entry of a column, and leave the rest as it is when the field takes that.
 * @param k (Picker*)
 * @param part (PickPart)
 * @param v (int)
 * @return (bool) false when the field takes nothing in it
 */
static bool set_item(Picker* k, PickPart part, int v) {
    int len;
    const int from = item_ms(k, part, v, &len), same = from + k->clock % len;
    const f64 zero = midnight(k);
    f64 at         = first_good(k, zero + same, zero + from + len - 1);
    if (isnan(at))
        at = first_good(k, zero + from, zero + from + len - 1);
    if (isnan(at))
        return false;
    k->clock = (int)(at - zero);
    k->moved = true;
    return true;
}

/**
 * Scroll a column so that the entry the clock is on can be seen.
 * @param k (Picker*)
 * @param part (PickPart)
 * @param middle (bool) in the middle
 * @return (void)
 */
static void reveal(Picker* k, PickPart part, bool middle) {
    if (part < PART_HOUR || part > PART_SECOND || !pick_has_part(k, part))
        return;
    PickItem it[60];
    const int n = pick_items(k, part, it), now = pick_item_now(k, part);
    const f32 h = pick_column(k, part).h;
    f32* s      = &k->scroll[part - PART_HOUR];
    int at      = 0;
    for (int i = 0; i < n; i++)
        at = it[i].v <= now ? i : at;
    const f32 y = (f32)at * PICK_ROW;
    if (middle)
        *s = y - (h - PICK_ROW) / 2;
    else
        *s = CLAMP(*s, y + PICK_ROW - h, y);
    *s = CLAMP(*s, 0, MAX(0, (f32)n * PICK_ROW - h));
}

/**
 * Return how wide the calendar is.
 * @param k (const Picker*)
 * @return (f32)
 */
static f32 grid_w(const Picker* k) {
    return 7 * PICK_CELL_W + (k->type == CTL_WEEK ? PICK_CELL_W : 0);
}

/**
 * Return how wide the clock is.
 * @param k (const Picker*)
 * @return (f32)
 */
static f32 clock_w(const Picker* k) {
    f32 w = 0;
    for (int p = PART_HOUR; p <= PART_HALF; p++)
        w += pick_has_part(k, (PickPart)p) ? PICK_COL_W : 0;
    return w;
}

/**
 * Return the size of a picker.
 * @param k (const Picker*)
 * @param w (f32*)
 * @param h (f32*)
 * @return (void)
 */
void picker_size(const Picker* k, f32* w, f32* h) {
    if (k->type == CTL_COLOR) {
        *w = PICK_COLOR_W;
        *h = color_height(k);
        return;
    }
    const bool both = pick_has_grid(k) && pick_has_clock(k);
    *w = 2 * PICK_PAD + (pick_has_grid(k) ? grid_w(k) : 0) + clock_w(k) + (both ? PICK_GAP : 0);
    *w = MAX(*w, 150);
    *h = PICK_PAD + (pick_has_grid(k) ? PICK_HEAD + PICK_WEEK + 6 * PICK_CELL_H : 7 * PICK_ROW) +
         PICK_FOOT + 4;
}

/**
 * Return where the calendar is, without its heading.
 * @param k (const Picker*)
 * @return (Rect)
 */
Rect pick_grid(const Picker* k) {
    const f32 x = PICK_PAD + (k->words.rtl && pick_has_clock(k) ? clock_w(k) + PICK_GAP : 0);
    return (Rect){x, PICK_PAD + PICK_HEAD, grid_w(k), PICK_WEEK + 6 * PICK_CELL_H};
}

/**
 * Return where a cell of the calendar is.
 * @param k (const Picker*)
 * @param i (int)
 * @return (Rect)
 */
Rect pick_cell_place(const Picker* k, int i) {
    const Rect g    = pick_grid(k);
    const bool days = k->view == VIEW_DAYS;
    const int cols  = days ? 7 : 3;
    const f32 left  = days && k->type == CTL_WEEK ? PICK_CELL_W : 0;
    const f32 w = (g.w - left) / (f32)cols, h = days ? PICK_CELL_H : g.h / 4;
    const f32 x = left + (f32)(i % cols) * w, y = (days ? PICK_WEEK : 0) + (f32)(i / cols) * h;
    return (Rect){g.x + (k->words.rtl ? g.w - x - w : x), g.y + y, w, h};
}

/**
 * Return where a column of the clock is; hours come first in every language.
 * @param k (const Picker*)
 * @param part (PickPart)
 * @return (Rect)
 */
Rect pick_column(const Picker* k, PickPart part) {
    f32 w, h, x;
    picker_size(k, &w, &h);
    x = pick_has_grid(k) && !k->words.rtl ? w - PICK_PAD - clock_w(k)
        : pick_has_grid(k)                ? PICK_PAD
                                          : (w - clock_w(k)) / 2;
    for (int p = PART_HOUR; p < (int)part; p++)
        x += pick_has_part(k, (PickPart)p) ? PICK_COL_W : 0;
    return (Rect){x, PICK_PAD, PICK_COL_W, h - PICK_PAD - PICK_FOOT - 4};
}

/**
 * Return where a button is.
 * @param k (const Picker*)
 * @param what (HitWhat)
 * @return (Rect) empty when it is not there
 */
Rect pick_place(const Picker* k, HitWhat what) {
    const Rect g = pick_grid(k);
    f32 w, h;
    picker_size(k, &w, &h);
    Rect r = {0};
    switch (what) {
    case HIT_TITLE:
        r = (Rect){g.x, PICK_PAD - 2, g.w - 72, 30};
        break;
    case HIT_PREV:
        r = (Rect){g.x + g.w - 64, PICK_PAD - 2, 30, 30};
        break;
    case HIT_NEXT:
        r = (Rect){g.x + g.w - 32, PICK_PAD - 2, 30, 30};
        break;
    case HIT_NOW:
        r = (Rect){w / 2, h - PICK_FOOT, w / 2 - PICK_PAD, 30};
        break;
    case HIT_CLEAR:
        r = (Rect){PICK_PAD, h - PICK_FOOT, w / 2 - PICK_PAD, 30};
        break;
    default:
        return r;
    }
    if (what == HIT_CLEAR ? !k->optional : what != HIT_NOW && !pick_has_grid(k))
        return (Rect){0};
    if (!k->words.rtl)
        return r;
    const Rect in = what == HIT_NOW || what == HIT_CLEAR ? (Rect){0, 0, w, 0} : g;
    r.x           = 2 * in.x + in.w - r.x - r.w;
    return r;
}

/**
 * Tell whether a point is in a rect.
 * @param r (Rect)
 * @param x (f32)
 * @param y (f32)
 * @return (bool)
 */
static bool in(Rect r, f32 x, f32 y) {
    return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

/**
 * Find what is at a point.
 * @param k (const Picker*)
 * @param x (f32)
 * @param y (f32)
 * @return (PickHit)
 */
static PickHit hit_at(const Picker* k, f32 x, f32 y) {
    static const u8 buttons[] = {HIT_TITLE, HIT_PREV, HIT_NEXT, HIT_NOW, HIT_CLEAR};
    for (size_t i = 0; i < ARRAY_LEN(buttons); i++)
        if (in(pick_place(k, buttons[i]), x, y))
            return (PickHit){.what = buttons[i]};
    for (int i = 0; pick_has_grid(k) && i < pick_ncells(k); i++)
        if (in(pick_cell_place(k, i), x, y)) {
            const i64 v = pick_cell(k, i);
            return pick_ok(k, k->view, v) ? (PickHit){HIT_CELL, 0, v} : (PickHit){0};
        }
    for (int p = PART_HOUR; p <= PART_HALF; p++) {
        const Rect r = pick_column(k, (PickPart)p);
        PickItem it[60];
        if (!pick_has_part(k, (PickPart)p) || !in(r, x, y))
            continue;
        const f32 scroll = p <= PART_SECOND ? k->scroll[p - PART_HOUR] : 0;
        const int n = pick_items(k, (PickPart)p, it), i = (int)((y - r.y + scroll) / PICK_ROW);
        return i < n && it[i].ok ? (PickHit){HIT_ITEM, (u8)p, it[i].v} : (PickHit){0};
    }
    return (PickHit){0};
}

/**
 * Write the value that day and clock make.
 * @param k (Picker*)
 * @return (bool) false when the field does not take it
 */
static bool compose(Picker* k) {
    f64 a, b, at;
    if (k->type == CTL_TIME)
        at = first_good(k, k->clock, k->clock);
    else if (k->type == CTL_DATETIME) {
        at = first_good(k, midnight(k) + k->clock, midnight(k) + DAY_MS - 1);
        if (isnan(at))
            at = first_good(k, midnight(k), midnight(k) + DAY_MS - 1);
        if (!isnan(at))
            k->clock = (int)(at - midnight(k));
    } else {
        span_of(k, k->type == CTL_MONTH ? VIEW_MONTHS : VIEW_DAYS,
                k->type == CTL_MONTH ? k->m : k->day, &a, &b);
        at = first_good(k, a, b);
    }
    k->out.n = 0;
    if (isnan(at) || !web_input_string(k->type, at, &k->out))
        return false;
    k->has_value = true;
    k->value     = at;
    return true;
}

/**
 * Take what the cursor is on: go a view down, or choose it.
 * @param k (Picker*)
 * @return (PickResult)
 */
static PickResult take(Picker* k) {
    const PickView last = k->type == CTL_MONTH ? VIEW_MONTHS : VIEW_DAYS;
    if (pick_has_grid(k) && k->part == PART_GRID && k->view != last) {
        k->view--;
        return PICK_DRAW;
    }
    if (!compose(k))
        return PICK_DRAW;
    return pick_has_clock(k) && k->part == PART_GRID ? PICK_LIVE : PICK_DONE;
}

/**
 * Go to today and this hour, and choose that when the field takes it.
 * @param k (Picker*)
 * @return (PickResult)
 */
static PickResult take_now(Picker* k) {
    set_day(k, k->today_day);
    if (k->type == CTL_WEEK || k->type == CTL_DATE || k->type == CTL_MONTH)
        k->view = k->type == CTL_MONTH ? VIEW_MONTHS : VIEW_DAYS;
    const f64 want = midnight(k) + k->clock_now, step = MAX(k->step, MINUTE_MS);
    if (pick_has_clock(k)) {
        const f64 good = first_good(k, want, want + step);
        if (isnan(good) || good - midnight(k) >= DAY_MS)
            return PICK_DRAW;
        k->clock = (int)(good - midnight(k));
        for (int p = PART_HOUR; p <= PART_SECOND; p++)
            reveal(k, (PickPart)p, true);
    }
    if (!compose(k))
        return PICK_DRAW;
    return pick_has_clock(k) ? PICK_LIVE : PICK_DONE;
}

/**
 * Do what a click is for.
 * @param k (Picker*)
 * @param h (PickHit)
 * @return (PickResult)
 */
static PickResult click(Picker* k, PickHit h) {
    switch (h.what) {
    case HIT_PREV:
    case HIT_NEXT:
        page(k, h.what == HIT_NEXT ? 1 : -1);
        return PICK_DRAW;
    case HIT_TITLE:
        k->view = k->view == VIEW_DAYS     ? VIEW_MONTHS
                  : k->view == VIEW_MONTHS ? VIEW_YEARS
                                           : k->view;
        return PICK_DRAW;
    case HIT_CELL:
        k->part = PART_GRID;
        if (k->view == VIEW_DAYS)
            set_day(k, h.v);
        else
            turn(k, k->view == VIEW_MONTHS ? (int)h.v - k->m : ((int)h.v - k->y) * 12);
        return take(k);
    case HIT_ITEM:
        k->part = h.part;
        return set_item(k, (PickPart)h.part, (int)h.v) && compose(k) ? PICK_LIVE : PICK_DRAW;
    case HIT_NOW:
        return take_now(k);
    case HIT_CLEAR:
        k->out.n = 0;
        return PICK_DONE;
    default:
        return PICK_NOTHING;
    }
}

/**
 * Handle the mouse.
 * @param k (Picker*)
 * @param x (f32) from the corner of the picker
 * @param y (f32)
 * @param phase (int) 0 move, 1 down, 2 up
 * @return (int) a PickResult
 */
int picker_mouse(Picker* k, f32 x, f32 y, int phase) {
    if (k->type == CTL_COLOR)
        return color_mouse(k, x, y, phase);
    const PickHit h = hit_at(k, x, y), was = k->hot, held = k->held;
    k->hot = h;
    if (phase == 1)
        k->held = h;
    if (phase != 2)
        return phase == 1 || memcmp(&h, &was, sizeof h) ? PICK_DRAW : PICK_NOTHING;
    k->held = (PickHit){0};
    return h.what && h.what == held.what && h.part == held.part && h.v == held.v ? click(k, h)
                                                                                 : PICK_DRAW;
}

/**
 * Turn the wheel over a picker: a column scrolls, the calendar goes on by a month.
 * @param k (Picker*)
 * @param x (f32)
 * @param y (f32)
 * @param dy (f32)
 * @return (bool) true when it looks different now
 */
bool picker_wheel(Picker* k, f32 x, f32 y, f32 dy) {
    for (int p = PART_HOUR; p <= PART_SECOND; p++) {
        const Rect r = pick_column(k, (PickPart)p);
        PickItem it[60];
        if (!pick_has_part(k, (PickPart)p) || !in(r, x, y))
            continue;
        const f32 most = MAX(0, (f32)pick_items(k, (PickPart)p, it) * PICK_ROW - r.h);
        f32* s         = &k->scroll[p - PART_HOUR];
        *s             = CLAMP(*s + dy, 0, most);
        return true;
    }
    return false;
}

/**
 * Give the keyboard to the next part.
 * @param k (Picker*)
 * @param by (int) 1 or -1
 * @return (bool) false when there is none
 */
static bool next_part(Picker* k, int by) {
    for (int p = (int)k->part + by; p >= PART_GRID && p <= PART_HALF; p += by)
        if (pick_has_part(k, (PickPart)p)) {
            k->part = (PickPart)p;
            return true;
        }
    return false;
}

/**
 * Move the cursor in the calendar to the next cell that can be chosen, or not at all.
 * @param k (Picker*)
 * @param by (int) cells of the view
 * @return (void)
 */
static void step_grid(Picker* k, int by) {
    if (k->view != VIEW_DAYS) {
        const int months = k->view == VIEW_MONTHS ? by : by * 12;
        turn(k, months);
        return;
    }
    const i64 was = k->day;
    if (k->type == CTL_WEEK)
        by = by < 0 ? -7 : 7;
    for (int i = 0; i < 400; i++) {
        set_day(k, k->day + by);
        if (pick_ok(k, VIEW_DAYS, k->day))
            return;
    }
    set_day(k, was);
}

/**
 * Move the clock to the next entry of the column with the keyboard.
 * @param k (Picker*)
 * @param by (int)
 * @return (PickResult)
 */
static PickResult step_clock(Picker* k, int by) {
    PickItem it[60];
    const int n = pick_items(k, k->part, it), now = pick_item_now(k, k->part);
    int at = by > 0 ? -1 : n;
    for (int i = 0; i < n; i++)
        if (by > 0 ? it[i].v <= now : it[n - 1 - i].v >= now)
            at = by > 0 ? i : n - 1 - i;
    for (int i = at + (by > 0 ? 1 : -1); i >= 0 && i < n; i += by > 0 ? 1 : -1) {
        if (!it[i].ok || !set_item(k, k->part, it[i].v))
            continue;
        for (int p = PART_HOUR; p <= PART_SECOND; p++)
            reveal(k, (PickPart)p, false);
        return compose(k) ? PICK_LIVE : PICK_DRAW;
    }
    return PICK_DRAW;
}

/**
 * Handle the arrows.
 * @param k (Picker*)
 * @param dx (int)
 * @param dy (int)
 * @return (PickResult)
 */
static PickResult arrow(Picker* k, int dx, int dy) {
    if (k->part != PART_GRID) {
        if (dy)
            return step_clock(k, dy);
        next_part(k, dx);
        return PICK_DRAW;
    }
    if (k->words.rtl)
        dx = -dx;
    step_grid(k, dx + dy * (k->view == VIEW_DAYS ? 7 : 3));
    return PICK_DRAW;
}

/**
 * Go to the first or last day of the month.
 * @param k (Picker*)
 * @param last (bool)
 * @return (PickResult)
 */
static PickResult edge(Picker* k, bool last) {
    if (k->part == PART_GRID && k->view == VIEW_DAYS)
        set_day(k, js_calendar_days(k->y, k->m + last, 1) - last);
    return PICK_DRAW;
}

/**
 * Handle an editing command.
 * @param k (Picker*)
 * @param cmd (Str)
 * @return (int) a PickResult
 */
int picker_command(Picker* k, Str cmd) {
    static const struct {
        const char* cmd;
        i8 dx, dy;
    } arrows[] = {{"moveLeft", -1, 0}, {"moveRight", 1, 0}, {"moveUp", 0, -1}, {"moveDown", 0, 1}};

    if (k->type == CTL_COLOR)
        return color_command(k, cmd);
    for (size_t i = 0; i < ARRAY_LEN(arrows); i++)
        if (str_eq(cmd, str_c(arrows[i].cmd)))
            return arrow(k, arrows[i].dx, arrows[i].dy);
    if (str_starts(cmd, S("insertNewline")))
        return take(k);
    if (str_eq(cmd, S("insertTab")) || str_eq(cmd, S("insertBacktab"))) {
        if (next_part(k, str_eq(cmd, S("insertTab")) ? 1 : -1))
            return PICK_DRAW;
        return k->moved && !pick_has_clock(k) && k->view == VIEW_DAYS && compose(k) ? PICK_LEAVE
                                                                                    : PICK_SHUT;
    }
    const bool up = str_starts(cmd, S("pageUp")) || str_starts(cmd, S("scrollPageUp"));
    if (pick_has_grid(k) &&
        (up || str_starts(cmd, S("pageDown")) || str_starts(cmd, S("scrollPageDown")))) {
        const int by = up ? -1 : 1;
        if (str_ends(cmd, S("AndModifySelection")))
            turn(k, 12 * by);
        else
            page(k, by);
        return PICK_DRAW;
    }
    if (str_find(cmd, S("ToBeginningOf")) >= 0)
        return edge(k, false);
    if (str_find(cmd, S("ToEndOf")) >= 0)
        return edge(k, true);
    return PICK_NOTHING;
}

/**
 * Handle typing: the space bar chooses, anything else is for the field.
 * @param k (Picker*)
 * @param text (Str)
 * @return (int) a PickResult
 */
int picker_type(Picker* k, Str text) {
    if (k->type == CTL_COLOR)
        return color_type(k, text);
    return str_eq(text, S(" ")) ? take(k) : PICK_SHUT;
}

/**
 * Return the local time.
 * @param day (i64*) since 1970
 * @param clock (int*) ms of the day, whole minutes
 * @return (void)
 */
void pick_now(i64* day, int* clock) {
    f64 ms = picker_habits.now ? picker_habits.now() : 0;
    if (!picker_habits.now) {
        const time_t t = time(NULL);
        struct tm at;
        os_local_time(t, &at);
        ms = (f64)js_calendar_days(at.tm_year + 1900, at.tm_mon + 1, at.tm_mday) * DAY_MS +
             (at.tm_hour * 60 + at.tm_min) * (f64)MINUTE_MS;
    }
    *day   = (i64)floor(ms / DAY_MS);
    *clock = (int)(ms - (f64)*day * DAY_MS) / MINUTE_MS * MINUTE_MS;
}

/**
 * Put the cursor of a new picker on the value of the field, or on today, or on what is closest to
 * today among what the field takes.
 * @param k (Picker*)
 * @param e (Element*)
 * @return (void)
 */
static void start_at(Picker* k, Element* e) {
    k->has_value = web_input_number(k->type, control_value(e), &k->value);
    f64 at       = k->has_value              ? k->value
                   : k->type == CTL_TIME     ? k->clock_now
                   : k->type == CTL_DATETIME ? (f64)k->today_day * DAY_MS + k->clock_now
                                             : (f64)k->today_day * DAY_MS;
    if (k->type == CTL_MONTH) {
        int y, m, d;
        js_calendar_date(k->today_day, &y, &m, &d);
        at = k->has_value ? k->value : (y - 1970) * 12 + m - 1;
    }
    if (!k->has_value && !k->wraps) {
        at             = k->has_hi ? MIN(at, k->hi) : at;
        at             = k->has_lo ? MAX(at, k->lo) : at;
        const f64 good = k->type == CTL_WEEK ? NAN : first_good(k, at, at + MAX(k->step, 1));
        at             = isnan(good) ? at : good;
    }
    if (k->type == CTL_MONTH)
        k->day =
            js_calendar_days(1970 + (i64)floor(at / 12), (int)(at - floor(at / 12) * 12) + 1, 1);
    else if (k->type == CTL_TIME)
        k->day = k->today_day;
    else
        k->day = (i64)floor(at / DAY_MS);
    k->clock = pick_has_clock(k) ? (int)(at - floor(at / DAY_MS) * DAY_MS) : 0;
    follow(k);
}

/**
 * Make a picker for a field.
 * @param e (Element*)
 * @param dark (bool)
 * @return (Picker*)
 */
Picker* picker_new(Element* e, bool dark) {
    Picker* k   = xcalloc(1, sizeof *k);
    k->type     = control_type(e);
    k->dark     = dark;
    k->optional = !el_has(e, A_required);
    js_calendar_words(picker_locale(), &k->words);
    if (k->type == CTL_COLOR) {
        color_open(k, e);
        return k;
    }
    const Str tag = picker_locale();
    int word      = 0;
    for (int i = 0; i < (int)ARRAY_LEN(button_words); i++)
        if (str_starts(tag, str_c(button_words[i].lang)) && (tag.n == 2 || tag.p[2] == '-'))
            word = i;
    k->today  = button_words[word].today;
    k->now    = button_words[word].now;
    k->clear  = button_words[word].clear;
    k->has_lo = web_input_limit(e, k->type, false, &k->lo);
    k->has_hi = web_input_limit(e, k->type, true, &k->hi);
    k->wraps  = k->type == CTL_TIME && k->has_lo && k->has_hi && k->hi < k->lo;
    k->step   = web_input_step(e, k->type, &k->base);
    k->view   = k->type == CTL_MONTH ? VIEW_MONTHS : VIEW_DAYS;
    k->part   = pick_has_grid(k) ? PART_GRID : PART_HOUR;
    pick_now(&k->today_day, &k->clock_now);
    start_at(k, e);
    for (int p = PART_HOUR; p <= PART_SECOND; p++)
        reveal(k, (PickPart)p, true);
    return k;
}

/**
 * Free a picker.
 * @param k (Picker*) or NULL
 * @return (void)
 */
void picker_free(Picker* k) {
    if (k)
        buf_free(&k->out);
    free(k);
}

/**
 * Return the value that was chosen; empty clears the field.
 * @param k (const Picker*)
 * @return (Str)
 */
Str picker_value(const Picker* k) { return k->out.n ? buf_str(&k->out) : S(""); }

/**
 * Append what a screen reader says about where the keyboard is.
 * @param k (const Picker*)
 * @param out (Buf*)
 * @return (void)
 */
void picker_say(const Picker* k, Buf* out) {
    int y, m, d;
    if (k->type == CTL_COLOR) {
        color_say(k, out);
        return;
    }
    if (k->part != PART_GRID) {
        const int h = k->clock / HOUR_MS;
        buf_printf(out, "%d:%02d", k->words.h12 ? (h + 11) % 12 + 1 : h, k->clock / MINUTE_MS % 60);
        if (k->words.h12)
            buf_printf(out, " " STR_FMT, STR_ARG(h < 12 ? k->words.am : k->words.pm));
        return;
    }
    js_calendar_date(k->day, &y, &m, &d);
    if (k->view == VIEW_DAYS)
        buf_printf(out, STR_FMT " %d ", STR_ARG(k->words.full[((k->day + 3) % 7 + 7) % 7]), d);
    if (k->view != VIEW_YEARS)
        buf_printf(out, STR_FMT " ", STR_ARG(k->words.month[m - 1]));
    buf_printf(out, "%d", y);
    if (!pick_ok(k, k->view, pick_cursor(k)))
        buf_puts(out, S(", unavailable"));
}
