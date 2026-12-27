#include "picker.h"
#include "words.h"

#define NUMBERS 6

typedef struct Typed {
    int v[NUMBERS], digits[NUMBERS];
    int n;
    char half;
} Typed;

/**
 * Take the numbers out of a text.
 * @param s (Str)
 * @param w (const CalendarWords*)
 * @param out (Typed*)
 * @return (bool) false when there are too many or too long ones
 */
static bool split(Str s, const CalendarWords* w, Typed* out) {
    const char *p = s.p, *end = s.p + s.n;
    bool in = false;
    *out    = (Typed){0};
    while (p < end) {
        const char* from = p;
        const u32 c      = utf8_next(&p, end);
        const u32 d      = c - '0' < 10 ? c - '0' : c - w->zero;
        const Str rest   = str_n(from, (size_t)(end - from));
        if (d > 9) {
            in = false;
            if (out->n && !out->half && w->pm.n && str_starts(rest, w->pm))
                out->half = 'p';
            else if (out->n && !out->half && w->am.n && str_starts(rest, w->am))
                out->half = 'a';
            else if (out->n && !out->half && (c == 'a' || c == 'A' || c == 'p' || c == 'P'))
                out->half = (char)(c | 0x20);
            continue;
        }
        if (!in && out->n == NUMBERS)
            return false;
        out->n += !in;
        in     = true;
        int* v = &out->v[out->n - 1];
        if (++out->digits[out->n - 1] > 6)
            return false;
        *v = *v * 10 + (int)d;
    }
    return out->n > 0;
}

/**
 * Return the year that is on.
 * @return (int)
 */
static int this_year(void) {
    i64 day;
    int clock, y, m, d;
    pick_now(&day, &clock);
    js_calendar_date(day, &y, &m, &d);
    return y;
}

/**
 * Return the whole year for one that may have two digits: at most twenty years ahead.
 * @param y (int)
 * @param digits (int)
 * @return (int)
 */
static int whole_year(int y, int digits) {
    const int now = this_year(), full = now / 100 * 100 + y;
    return digits > 2 ? y : full > now + 20 ? full - 100 : full;
}

/**
 * Write the date that the first numbers make.
 * @param t (const Typed*)
 * @param n (int) how many of them: 3, or 2 without the year
 * @param w (const CalendarWords*)
 * @param out (Buf*)
 * @return (void)
 */
static void put_date(const Typed* t, int n, const CalendarWords* w, Buf* out) {
    const char* order = t->digits[0] > 2 ? "ymd" : w->order;
    int y = this_year(), m = 0, d = 0, at = 0;
    for (int i = 0; i < 3 && at < n; i++) {
        if (order[i] == 'y' && n == 2)
            continue;
        if (order[i] == 'y')
            y = whole_year(t->v[at], t->digits[at]);
        else if (order[i] == 'm')
            m = t->v[at];
        else
            d = t->v[at];
        at++;
    }
    if (m > 12 && d <= 12) {
        const int was = m;
        m             = d;
        d             = was;
    }
    buf_printf(out, "%04d-%02d-%02d", y, m, d);
}

/**
 * Write the time that the numbers from one on make: 9, 930, 9:30, 9.30 pm.
 * @param t (const Typed*)
 * @param at (int)
 * @param out (Buf*)
 * @return (void)
 */
static void put_time(const Typed* t, int at, Buf* out) {
    int h = t->v[at], m = at + 1 < t->n ? t->v[at + 1] : 0;
    if (at + 1 == t->n && t->digits[at] > 2) {
        m = h % 100;
        h /= 100;
    }
    if (t->half && h >= 1 && h <= 12)
        h = h % 12 + (t->half == 'p' ? 12 : 0);
    buf_printf(out, "%02d:%02d", h, m);
    if (at + 2 < t->n)
        buf_printf(out, ":%02d", t->v[at + 2]);
}

/**
 * Read what was typed into a date or time field.
 * @param type (ControlType)
 * @param s (Str)
 * @param out (Buf*) gets the value of the field
 * @return (bool) false when it is no such thing, or not a day that there is
 */
bool picker_read(ControlType type, Str s, Buf* out) {
    CalendarWords w;
    Typed t;
    f64 v;
    const size_t from = out->n;
    if (s.n > 100)
        return false;
    js_calendar_words(picker_locale(), &w);
    if (!split(s, &w, &t))
        return false;
    const int year = t.n == 2 && t.digits[1] > t.digits[0];
    if (type == CTL_TIME && t.n <= 3)
        put_time(&t, 0, out);
    else if (type == CTL_DATE && (t.n == 2 || t.n == 3))
        put_date(&t, t.n, &w, out);
    else if (type == CTL_DATETIME && t.n >= 4) {
        put_date(&t, 3, &w, out);
        buf_putc(out, 'T');
        put_time(&t, 3, out);
    } else if (type == CTL_MONTH && t.n == 2)
        buf_printf(out, "%04d-%02d", whole_year(t.v[year], t.digits[year]), t.v[!year]);
    else if (type == CTL_WEEK && t.n == 2)
        buf_printf(out, "%04d-W%02d", whole_year(t.v[year], t.digits[year]), t.v[!year]);
    if (out->n > from && web_input_number(type, str_sub(buf_str(out), from, out->n), &v))
        return true;
    out->n = from;
    return false;
}

/**
 * Append day, month and year in the order of the user.
 * @param w (const CalendarWords*)
 * @param parts (const Str[3]) year, month and day; an empty one is left out
 * @param out (Buf*)
 * @return (void)
 */
static void put_own(const CalendarWords* w, const Str parts[3], Buf* out) {
    bool any = false;
    for (const char* o = w->order; *o; o++) {
        const Str part = parts[*o == 'y' ? 0 : *o == 'm' ? 1 : 2];
        if (!part.n)
            continue;
        if (any)
            buf_puts(out, str_c(w->between));
        any = true;
        if (ch_digit(part.p[0]))
            js_calendar_number(w, atoi(part.p), (int)part.n, out);
        else
            buf_puts(out, part);
    }
}

/**
 * Write a date in the way of the user, or what an empty field wants to have in his words.
 * @param type (ControlType)
 * @param value (Str) of the field, or empty
 * @param out (Buf*)
 * @return (bool) false when nothing is to be written differently: weeks, times, odd years
 */
bool picker_own(ControlType type, Str value, Buf* out) {
    static _Thread_local char known[sizeof picker_habits.locale];
    static _Thread_local CalendarWords w;
    const bool day = type != CTL_MONTH;
    if (type != CTL_DATE && type != CTL_MONTH && type != CTL_DATETIME)
        return false;
    if (!w.order[0] || !str_eq(picker_locale(), str_c(known))) {
        snprintf(known, sizeof known, STR_FMT, STR_ARG(picker_locale()));
        js_calendar_words(str_c(known), &w);
    }
    if (!value.n) {
        put_own(&w, (Str[]){str_c(tr("yyyy")), str_c(tr("mm")), day ? str_c(tr("dd")) : S("")},
                out);
        buf_puts(out, type == CTL_DATETIME ? S(" hh:mm") : S(""));
        return true;
    }
    if (value.n < (day ? 10u : 7u) || value.p[4] != '-')
        return false;
    put_own(
        &w,
        (Str[]){str_sub(value, 0, 4), str_sub(value, 5, 7), day ? str_sub(value, 8, 10) : S("")},
        out);
    if (type == CTL_DATETIME) {
        buf_putc(out, ' ');
        buf_puts(out, str_sub(value, 11, value.n));
    }
    return true;
}
