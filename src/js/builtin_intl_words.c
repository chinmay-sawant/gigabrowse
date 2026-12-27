#include "builtin_intl_date.h"
#include <stdio.h>

/**
 * Return name i of a kind in the first of some widths that the language has.
 * @param tab (int)
 * @param kind (const char*)
 * @param widths (const char*) pairs of letters: context, width
 * @param i (int)
 * @return (Str)
 */
static Str name_in(int tab, const char* kind, const char* widths, int i) {
    for (; *widths; widths += 2) {
        Str v = ifield(idata(tab, "%s/%.2s", kind, widths), i);
        if (v.n)
            return v;
    }
    return S("");
}

/**
 * Return the preference of a region, or of the world.
 * @param table (const char*)
 * @param t (const LTag*) maximized
 * @return (Str)
 */
static Str region_word(const char* table, const LTag* t) {
    Str r = isup("%s/" STR_FMT "-" STR_FMT, table, STR_ARG(t->lang), STR_ARG(t->region));
    if (!r.n)
        r = isup("%s/" STR_FMT, table, STR_ARG(t->region));
    return r.n ? r : isup("%s/001", table);
}

/**
 * Find out how a language writes a month and its year.
 * @param a (Arena*)
 * @param tab (int)
 * @param out (char*)
 * @param cap (size_t)
 * @return (void)
 */
static void heading_of(Arena* a, int tab, char* out, size_t cap) {
    Skel want      = {0};
    const PatCtx x = {.a = a, .tab = tab, .cal = CAL_GREGORY, .decimal = S(".")};
    skel_parse(&want, S("yMMMM"));
    const Str p = pat_best(&x, &want);
    snprintf(out, cap, STR_FMT, STR_ARG(p.n && p.n < cap ? p : S("LLLL y")));
}

/**
 * Find out in which order a language writes day, month and year as numbers, and what stands
 * between.
 * @param a (Arena*)
 * @param tab (int)
 * @param out (char[4])
 * @param between (char[2]) a full stop, a hyphen or a slash
 * @return (void)
 */
static void order_of(Arena* a, int tab, char out[4], char between[2]) {
    Skel want      = {0};
    const PatCtx x = {.a = a, .tab = tab, .cal = CAL_GREGORY, .decimal = S(".")};
    skel_parse(&want, S("yMd"));
    const Str p = pat_best(&x, &want);
    size_t i = 0, n = 0;
    char c;
    int len;
    Str lit;
    bool quoted = false;
    memcpy(out, "ymd", 4);
    memcpy(between, str_find_ch(p, '.') > 0 ? "." : str_find_ch(p, '-') > 0 ? "-" : "/", 2);
    while (n < 3 && pat_next(p, &i, &c, &len, &lit, &quoted)) {
        const char part = c == 'L' || c == 'M' ? 'm' : c;
        if ((part == 'd' || part == 'm' || part == 'y') && !memchr(out, part, n))
            out[n++] = part;
    }
    if (n < 3)
        memcpy(out, "ymd", 4);
}

/**
 * Append a number in the digits of a language.
 * @param w (const CalendarWords*)
 * @param n (int)
 * @param width (int) of zeros in front
 * @param out (Buf*)
 * @return (void)
 */
void js_calendar_number(const CalendarWords* w, int n, int width, Buf* out) {
    char ascii[16];
    snprintf(ascii, sizeof ascii, "%0*d", width, n);
    nf_put_digits(out, w->zero, str_c(ascii));
}

/**
 * Append the name of a month with its year, as the language writes them.
 * @param w (const CalendarWords*)
 * @param y (int)
 * @param m (int) from 1
 * @param out (Buf*)
 * @return (void)
 */
void js_calendar_heading(const CalendarWords* w, int y, int m, Buf* out) {
    size_t i = 0;
    char c;
    int len;
    Str lit;
    bool quoted = false;
    while (pat_next(str_c(w->heading), &i, &c, &len, &lit, &quoted)) {
        if (!c)
            buf_puts(out, lit);
        else if (c == 'y')
            js_calendar_number(w, y, 1, out);
        else if (len >= 3)
            buf_puts(out, w->month[m - 1]);
        else
            js_calendar_number(w, m, len, out);
    }
}

/**
 * Look up the words and habits of a language and region for the Gregorian calendar.
 * @param locale (Str) a tag of BCP 47; its keywords fw, hc and nu count. English for unknown ones
 * @param out (CalendarWords*) the strings are static
 * @return (void)
 */
void js_calendar_words(Str locale, CalendarWords* out) {
    Arena a = {0};
    LTag t;
    *out    = (CalendarWords){.first = 1, .zero = '0'};
    int tab = -1;
    if (ltag_parse(&a, locale, &t)) {
        ltag_canon(&t);
        tab = intl_find_locale(ltag_base(&t));
    }
    if (tab < 0 && ltag_parse(&a, S("en-US"), &t))
        tab = intl_find_locale(S("en"));
    const Str fw = ltag_kw(&t, "fw", NULL), hc = ltag_kw(&t, "hc", NULL),
              nu = ltag_kw(&t, "nu", NULL);
    ltag_maximize(&t);
    for (int i = 0; i < 12; i++) {
        out->month[i]       = name_in(tab, "mo", "swfw", i);
        out->month_short[i] = name_in(tab, "mo", "safaswfw", i);
    }
    for (int i = 0; i < 7; i++) {
        const int k  = (i + 1) % 7;
        out->day[i]  = name_in(tab, "da", "ssfssafasnfn", k);
        out->full[i] = name_in(tab, "da", "swfw", k);
    }
    out->am        = name_in(tab, "pe", "fafw", 0);
    out->pm        = name_in(tab, "pe", "fafw", 1);
    const Str week = region_word("wf", &t), hour = region_word("hc", &t);
    if (week.n && week.p[0] >= '1' && week.p[0] <= '7')
        out->first = week.p[0] - '0';
    for (int i = 0; i < 7; i++)
        if (str_eq(fw, ienum("mon tue wed thu fri sat sun", i)))
            out->first = i + 1;
    out->h12       = hc.n ? str_eq(hc, S("h12")) || str_eq(hc, S("h11"))
                          : hour.n && (hour.p[0] == 'h' || hour.p[0] == 'K');
    const Str side = isup("sr/" STR_FMT, STR_ARG(t.script));
    out->rtl       = side.n && side.p[0] == 'Y';
    heading_of(&a, tab, out->heading, sizeof out->heading);
    order_of(&a, tab, out->order, out->between);
    const Str own  = nu.n && nu_ok(tab, nu) ? nu : idata(tab, "ns");
    const u32 zero = nu_zero(own);
    out->zero      = zero ? zero : '0';
    arena_free(&a);
}

/**
 * Return the plural form of a count.
 * @param locale (Str)
 * @param n (u64)
 * @return (int) index into plural_names
 */
int js_plural(Str locale, u64 n) {
    Arena a = {0};
    Dec d   = {0};
    char z[24];
    snprintf(z, sizeof z, "%llu", (unsigned long long)n);
    dec_from_str(&d, str_c(z), &a);
    const int form = plural_select(MAX(intl_find_locale(locale), 0), false, &d, 0, 0);
    arena_free(&a);
    return form;
}

/**
 * Return the days from 1970-01-01 to a date of the Gregorian calendar.
 * @param y (i64)
 * @param m (int) from 1; months beyond the year count on
 * @param d (int)
 * @return (i64)
 */
i64 js_calendar_days(i64 y, int m, int d) {
    y += (m - 1) / 12;
    return iso_days(y, (m - 1) % 12 + 1, d);
}

/**
 * Split days since 1970-01-01 into year, month from 1 and day.
 * @param days (i64)
 * @param y (int*)
 * @param m (int*)
 * @param d (int*)
 * @return (void)
 */
void js_calendar_date(i64 days, int* y, int* m, int* d) {
    const IsoDate at = iso_from_days(days);
    *y               = (int)at.y;
    *m               = at.m;
    *d               = at.d;
}
