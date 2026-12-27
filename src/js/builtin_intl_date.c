#include "builtin_intl_date.h"
#include <time.h>

enum {
    O_WEEKDAY,
    O_ERA,
    O_YEAR,
    O_MONTH,
    O_DAY,
    O_PERIOD,
    O_HOUR,
    O_MINUTE,
    O_SECOND,
    O_FRAC,
    O_ZONE,
    O_COUNT
};

static const struct {
    const char *name, *allowed, *pat[6];
} comps[O_COUNT] = {
    {"weekday", "narrow short long", {"EEEEE", "EEE", "EEEE"}},
    {"era", "narrow short long", {"GGGGG", "GGG", "GGGG"}},
    {"year", "2-digit numeric", {"yy", "y"}},
    {"month", "2-digit numeric narrow short long", {"MM", "M", "MMMMM", "MMM", "MMMM"}},
    {"day", "2-digit numeric", {"dd", "d"}},
    {"dayPeriod", "narrow short long", {"BBBBB", "B", "BBBB"}},
    {"hour", "2-digit numeric", {"hh", "h"}},
    {"minute", "2-digit numeric", {"mm", "m"}},
    {"second", "2-digit numeric", {"ss", "s"}},
    {"fractionalSecondDigits", NULL, {"S", "SS", "SSS"}},
    {"timeZoneName",
     "short long shortOffset longOffset shortGeneric longGeneric",
     {"z", "zzzz", "O", "OOOO", "v", "vvvv"}},
};

#define NUMERIC 2

enum { RQ_DATE, RQ_TIME, RQ_YEARMONTH, RQ_MONTHDAY, RQ_ANY };

enum { DF_ALL = 4, DF_ZONED };

static const u16 required[] = {
    1 << O_WEEKDAY | 1 << O_YEAR | 1 << O_MONTH | 1 << O_DAY,
    1 << O_PERIOD | 1 << O_HOUR | 1 << O_MINUTE | 1 << O_SECOND | 1 << O_FRAC,
    1 << O_YEAR | 1 << O_MONTH, 1 << O_MONTH | 1 << O_DAY,
    1 << O_WEEKDAY | 1 << O_YEAR | 1 << O_MONTH | 1 << O_DAY | 1 << O_PERIOD | 1 << O_HOUR |
        1 << O_MINUTE | 1 << O_SECOND | 1 << O_FRAC};
#define D_ 1 << O_YEAR | 1 << O_MONTH | 1 << O_DAY
#define T_ 1 << O_HOUR | 1 << O_MINUTE | 1 << O_SECOND
static const u16 defaults[] = {
    D_, T_, 1 << O_YEAR | 1 << O_MONTH, 1 << O_MONTH | 1 << O_DAY, D_ | T_, D_ | T_};

typedef struct Fmt {
    bool done, none;
    Str pat;
} Fmt;

typedef struct DateFmt {
    IntlBase b;
    Str nu;
    Cal cal;
    u32 zero;
    const TimeZone* tz;
    char hour;
    u8 opt[O_COUNT];
    i8 date_style, time_style;
    int req, dflt;
    Fmt fmt[TK_DURATION];
} DateFmt;

static const char DTF[] = "Intl.DateTimeFormat";

/**
 * Preference of the locale's region from a supplemental table, or the world's.
 * @param f (const DateFmt*)
 * @param table (const char*)
 * @return (Str)
 */
static Str region_pref(const DateFmt* f, const char* table) {
    Arena a = {0};
    LTag t;
    Str r = {0};
    if (ltag_parse(&a, f->b.locale, &t)) {
        ltag_maximize(&t);
        r = isup("%s/" STR_FMT "-" STR_FMT, table, STR_ARG(t.lang), STR_ARG(t.region));
        if (!r.n)
            r = isup("%s/" STR_FMT, table, STR_ARG(t.region));
    }
    arena_free(&a);
    return r.n ? r : isup("%s/001", table);
}

/**
 * Whether v is an hour cycle, for RKey.ok; "" is one because hour12 overrides it.
 * @param tab (int)
 * @param v (Str)
 * @return (bool)
 */
static bool ok_hc(int tab, Str v) {
    return !v.n || (v.n == 3 && v.p[0] == 'h' &&
                    (str_eq(v, S("h11")) || str_eq(v, S("h12")) || str_eq(v, S("h23")) ||
                     str_eq(v, S("h24"))));
}

/**
 * Whether v is a supported calendar, for RKey.ok.
 * @param tab (int)
 * @param v (Str)
 * @return (bool)
 */
static bool ok_ca(int tab, Str v) { return intl_calendar_ok(tab, v) || str_eq(v, S("islamic")); }

/**
 * Hour letter of the format from hour12, the hour cycle of the locale tag and the region.
 * @param h12 (int)
 * @param hc (Str)
 * @param pref (Str)
 * @return (char)
 */
static char hour_letter(int h12, Str hc, Str pref) {
    if (h12 < 0 && hc.n)
        return "KhHk"[str_eq(hc, S("h11"))   ? 0
                      : str_eq(hc, S("h12")) ? 1
                      : str_eq(hc, S("h23")) ? 2
                                             : 3];
    if (h12 < 0)
        return pref.p[0];
    if (!h12)
        return 'H';
    Str al = ifield(pref, 1);
    for (size_t i = 0; i < al.n; i++)
        if (al.p[i] == 'h' || al.p[i] == 'K')
            return al.p[i];
    return 'h';
}

/**
 * Set the time zone from its option, else from `fixed` or the system; false on an error.
 * @param cx (JSContext*)
 * @param f (DateFmt*)
 * @param tz (JSValue)
 * @param fixed (const TimeZone*)
 * @return (bool)
 */
static bool zone_option(JSContext* cx, DateFmt* f, JSValue tz, const TimeZone* fixed) {
    if (js_is_undefined(tz)) {
        f->tz = fixed ? fixed : tz_system();
        return true;
    }
    if (fixed) {
        jerr_type(cx, "The timeZone option cannot be used with "
                      "Temporal.ZonedDateTime.prototype.toLocaleString");
        return false;
    }
    Str s = js_to_str(cx, tz, &f->b.a);
    if (!s.p)
        return false;
    if (!(f->tz = tz_find(s)))
        jerr_range(cx, "Invalid time zone specified: " STR_FMT, STR_ARG(s));
    return f->tz != NULL;
}

/**
 * Read the options for single fields and the formatMatcher; false with an error pending.
 * @param cx (JSContext*)
 * @param f (DateFmt*)
 * @param o (JSValue)
 * @return (bool)
 */
static bool field_options(JSContext* cx, DateFmt* f, JSValue o) {
    for (int i = 0; i < O_COUNT; i++) {
        int e;
        if (i == O_FRAC) {
            if (!iopt_int(cx, o, comps[i].name, 1, 3, 0, &e))
                return false;
            f->opt[i] = (u8)e;
        } else {
            if ((e = iopt_enum(cx, o, comps[i].name, comps[i].allowed, DTF)) == -2)
                return false;
            f->opt[i] = (u8)(e + 1);
        }
    }
    Str fm;
    if (!iopt_str(cx, o, "formatMatcher", &f->b.a, &fm))
        return false;
    if (fm.p && !str_eq(fm, S("basic")) && !str_eq(fm, S("best fit"))) {
        jerr_range(cx,
                   "Value " STR_FMT
                   " out of range for Intl.DateTimeFormat options property formatMatcher",
                   STR_ARG(fm));
        return false;
    }
    return true;
}

/**
 * Read dateStyle and timeStyle, which exclude the options for single fields; false on an error.
 * @param cx (JSContext*)
 * @param f (DateFmt*)
 * @param o (JSValue)
 * @return (bool)
 */
static bool style_options(JSContext* cx, DateFmt* f, JSValue o) {
    int e;
    if ((e = iopt_enum(cx, o, "dateStyle", "full long medium short", DTF)) == -2)
        return false;
    f->date_style = (i8)e;
    if ((e = iopt_enum(cx, o, "timeStyle", "full long medium short", DTF)) == -2)
        return false;
    f->time_style = (i8)e;
    if (f->date_style < 0 && f->time_style < 0)
        return true;
    for (int i = 0; i < O_COUNT; i++)
        if (f->opt[i]) {
            jerr_type(cx, "Can't set option %s when %s is used", comps[i].name,
                      f->date_style >= 0 ? "dateStyle" : "timeStyle");
            return false;
        }
    if ((f->req == RQ_DATE && f->time_style >= 0) || (f->req == RQ_TIME && f->date_style >= 0)) {
        jerr_type(cx, "Invalid option : %s", f->req == RQ_DATE ? "timeStyle" : "dateStyle");
        return false;
    }
    return true;
}

/**
 * Implement CreateDateTimeFormat into a zeroed f; false with an error pending.
 * `fixed` is the time zone of a ZonedDateTime, NULL for other callers.
 * @param cx (JSContext*)
 * @param f (DateFmt*)
 * @param locales (JSValue)
 * @param o (JSValue)
 * @param req (int)
 * @param dflt (int)
 * @param fixed (const TimeZone*)
 * @return (bool)
 */
static bool dtf_init(JSContext* cx, DateFmt* f, JSValue locales, JSValue o, int req, int dflt,
                     const TimeZone* fixed) {
    Arena* a = &f->b.a;
    f->req   = req;
    f->dflt  = dflt;
    if ((locales = intl_canon(cx, locales)) == JS_EXCEPTION)
        return false;
    if (!js_is_undefined(o) && (o = js_to_object(cx, o)) == JS_EXCEPTION)
        return false;
    RKey k[3] = {{.k = "ca", .ok = ok_ca}, {.k = "hc", .ok = ok_hc}, {.k = "nu", .ok = nu_ok}};
    int h12, e;
    if (!iopt_matcher(cx, o, DTF) || !iopt_type(cx, o, "calendar", "ca", DTF, a, &k[0].opt) ||
        !iopt_type(cx, o, "numberingSystem", "nu", DTF, a, &k[2].opt))
        return false;
    if ((h12 = iopt_bool(cx, o, "hour12")) == -2 ||
        (e = iopt_enum(cx, o, "hourCycle", "h11 h12 h23 h24", DTF)) == -2)
        return false;
    if (h12 >= 0)
        k[1].opt = S("");
    else if (e >= 0)
        k[1].opt = ienum("h11 h12 h23 h24", e);
    JSValue tz = js_is_undefined(o) ? o : js_get(cx, o, S("timeZone"));
    if (js_is_exception(tz) || !intl_resolve(cx, locales, &f->b, k, 3))
        return false;
    Str ca  = k[0].val.p ? k[0].val : ifield(region_pref(f, "cp"), 0);
    int cal = cal_find(ca);
    f->cal  = cal >= 0 ? (Cal)cal : str_eq(ca, S("islamic")) ? CAL_ISLAMIC_TBLA : CAL_GREGORY;
    f->nu   = k[2].val.p ? k[2].val : idata(f->b.tab, "ns");
    f->zero = nu_zero(f->nu);
    f->hour = hour_letter(h12, k[1].val, region_pref(f, "hc"));
    return zone_option(cx, f, tz, fixed) && field_options(cx, f, o) && style_options(cx, f, o);
}

/**
 * Return number symbol i of the locale for the numbering system of f.
 * @param f (const DateFmt*)
 * @param i (int)
 * @return (Str)
 */
static Str symbol(const DateFmt* f, int i) {
    Str v = idata(f->b.tab, "sy/" STR_FMT, STR_ARG(f->nu));
    return ifield(v.n ? v : idata(f->b.tab, "sy/latn"), i);
}

/**
 * Pattern context of f's locale and calendar.
 * @param f (DateFmt*)
 * @return (PatCtx)
 */
static PatCtx ctx(DateFmt* f) { return (PatCtx){&f->b.a, f->b.tab, f->cal, symbol(f, 0), false}; }

/**
 * Find the locale's best pattern for the chosen component options.
 * @param f (DateFmt*)
 * @param opt (const u8*)
 * @return (Str)
 */
static Str from_options(DateFmt* f, const u8* opt) {
    Skel s;
    char b[64] = "";
    for (int i = 0; i < O_COUNT; i++)
        if (opt[i])
            strcat(b, comps[i].pat[opt[i] - 1]);
    if (opt[O_FRAC] && opt[O_MINUTE] && !opt[O_SECOND])
        strcat(b, "s");
    for (char* p = b; *p; p++)
        if (*p == 'h')
            *p = f->hour;
    skel_parse(&s, str_c(b));
    PatCtx x = ctx(f);
    return pat_set_hour(&f->b.a, pat_best(&x, &s), f->hour);
}

/**
 * Implement AdjustDateTimeStyleFormat; a string without data when no field is left.
 * @param f (DateFmt*)
 * @param p (Str)
 * @param mask (u32)
 * @return (Str)
 */
static Str only_fields(DateFmt* f, Str p, u32 mask) {
    Skel s;
    skel_parse(&s, p);
    if (!(skel_mask(&s) & ~mask))
        return p;
    for (int i = 0; i < PF_COUNT; i++)
        if (!(mask >> i & 1))
            skel_set(&s, i, 0, 0);
    if (!skel_mask(&s))
        return (Str){0};
    PatCtx x = ctx(f);
    return pat_set_hour(&f->b.a, pat_best(&x, &s), f->hour);
}

/**
 * Pattern of the locale for the timeStyle option.
 * @param f (DateFmt*)
 * @return (Str)
 */
static Str style_time(DateFmt* f) {
    return cal_style(f->b.tab, f->cal, true, f->time_style, f->hour);
}

/**
 * Find a pattern anew if p does not use the wanted hour cycle, else return p.
 * @param f (DateFmt*)
 * @param p (Str)
 * @return (Str)
 */
static Str change_hour(DateFmt* f, Str p) {
    Skel s;
    skel_parse(&s, p.n && p.p[0] == 2 ? str_sub(p, 2, p.n) : p);
    if (!s.t[PF_HOUR] || s.ch[PF_HOUR] == f->hour)
        return p;
    char b[64];
    int n = 0;
    for (int i = 0; i < PF_COUNT; i++)
        if (s.t[i] && i != PF_PERIOD)
            for (int k = 0; k < s.len[i]; k++)
                b[n++] = i == PF_HOUR ? f->hour : i == PF_YEAR ? 'y' : s.ch[i];
    skel_parse(&s, str_n(b, (size_t)n));
    PatCtx x = ctx(f);
    return pat_set_hour(&f->b.a, pat_best(&x, &s), f->hour);
}

/**
 * Join a date and a time pattern, either of which may be empty.
 * @param f (DateFmt*)
 * @param d (Str)
 * @param t (Str)
 * @return (Str)
 */
static Str join_styles(DateFmt* f, Str d, Str t) {
    if (!d.n || !t.n)
        return d.n ? d : t;
    PatCtx x = ctx(f);
    if (d.p[0] != 2)
        return pat_join(&x, d, t, f->date_style, true);
    return arena_printf(&f->b.a, "\2%c" STR_FMT, d.p[1],
                        STR_ARG(pat_join(&x, str_sub(d, 2, d.n), t, f->date_style, true)));
}

#define TIME_MASK                                                                                  \
    (1u << PF_PERIOD | 1u << PF_HOUR | 1u << PF_MINUTE | 1u << PF_SECOND | 1u << PF_FRAC)

/**
 * Pattern of dateStyle and timeStyle for a kind of value; no data when none applies.
 * @param f (DateFmt*)
 * @param k (TemporalKind)
 * @return (Str)
 */
static Str style_pattern(DateFmt* f, TemporalKind k) {
    Str d = f->date_style >= 0 ? cal_style(f->b.tab, f->cal, false, f->date_style, f->hour)
                               : (Str){0},
        t = f->time_style >= 0 ? style_time(f) : (Str){0};
    if (k == TK_TIME)
        t = change_hour(f, t);
    switch (k) {
    case TK_DATE:
        return d;
    case TK_YEARMONTH:
        return d.n ? only_fields(f, d, 1u << PF_ERA | 1u << PF_YEAR | 1u << PF_MONTH) : d;
    case TK_MONTHDAY:
        return d.n ? only_fields(f, d, 1u << PF_MONTH | 1u << PF_DAY) : d;
    case TK_TIME:
        return t.n ? only_fields(f, t, TIME_MASK) : t;
    case TK_DATETIME:
        return change_hour(f, join_styles(f, d, t.n ? only_fields(f, t, TIME_MASK) : t));
    default:
        return change_hour(f, join_styles(f, d, t));
    }
}

/**
 * Implement GetDateTimeFormat; `all` keeps options that the type does not need, as Date does.
 * @param f (const DateFmt*)
 * @param req (int)
 * @param dflt (int)
 * @param all (bool)
 * @param out (u8*)
 * @return (bool)
 */
static bool pick_options(const DateFmt* f, int req, int dflt, bool all, u8* out) {
    memset(out, 0, O_COUNT);
    if (all)
        memcpy(out, f->opt, O_COUNT);
    else if (req == RQ_DATE || req == RQ_YEARMONTH || req == RQ_ANY)
        out[O_ERA] = f->opt[O_ERA];
    bool any = false, need = true;
    for (int i = 0; i < O_COUNT; i++) {
        if (f->opt[i] && required[RQ_ANY] >> i & 1)
            any = true;
        if (f->opt[i] && required[req] >> i & 1) {
            out[i] = f->opt[i];
            need   = false;
        }
    }
    if (!need)
        return true;
    if (any && !all)
        return false;
    for (int i = 0; i < O_COUNT; i++)
        if (defaults[dflt] >> i & 1)
            out[i] = NUMERIC;
    if (dflt == DF_ZONED && !out[O_ZONE])
        out[O_ZONE] = 1;
    return true;
}

/**
 * Pattern for a kind of value, computed at first use; `none` when nothing is left of it.
 * @param f (DateFmt*)
 * @param k (TemporalKind)
 * @return (const Fmt*)
 */
static const Fmt* get_format(DateFmt* f, TemporalKind k) {
    Fmt* m = &f->fmt[k];
    if (m->done)
        return m;
    if (f->date_style >= 0 || f->time_style >= 0)
        m->pat = style_pattern(f, k);
    else {
        u8 o[O_COUNT];
        bool ok = k == TK_DATE        ? pick_options(f, RQ_DATE, RQ_DATE, false, o)
                  : k == TK_YEARMONTH ? pick_options(f, RQ_YEARMONTH, RQ_YEARMONTH, false, o)
                  : k == TK_MONTHDAY  ? pick_options(f, RQ_MONTHDAY, RQ_MONTHDAY, false, o)
                  : k == TK_TIME      ? pick_options(f, RQ_TIME, RQ_TIME, false, o)
                  : k == TK_DATETIME  ? pick_options(f, RQ_ANY, DF_ALL, false, o)
                  : k == TK_INSTANT   ? pick_options(f, RQ_ANY, DF_ALL, true, o)
                                      : pick_options(f, f->req, f->dflt, true, o);
        if (ok)
            m->pat = from_options(f, o);
    }
    m->none = !m->pat.p;
    m->done = true;
    return m;
}

typedef struct When {
    i64 s;
    int ms, h, mi, sec, off;
    bool dst;
    const TimeZone* tz;
    i64 days;
    CalDate c;
    IsoDate g;
} When;

/**
 * Fill in the calendar and clock fields of w from local seconds since 1970.
 * @param f (const DateFmt*)
 * @param w (When*)
 * @param local (i64)
 * @return (void)
 */
static void split_local(const DateFmt* f, When* w, i64 local) {
    w->days = local / 86400 - (local % 86400 < 0);
    int r   = (int)(local - w->days * 86400);
    w->h    = r / 3600;
    w->mi   = r / 60 % 60;
    w->sec  = r % 60;
    w->c    = cal_date(f->cal, w->days);
    w->g    = iso_from_days(w->days);
}

/**
 * Split a UTC instant into fields in the formatter's time zone.
 * @param f (const DateFmt*)
 * @param s (i64)
 * @param ms (int)
 * @return (When)
 */
static When at_instant(const DateFmt* f, i64 s, int ms) {
    When w = {.s = s, .ms = ms, .tz = f->tz};
    w.off  = tz_offset(f->tz, s, &w.dst);
    split_local(f, &w, s + w.off);
    return w;
}

/**
 * Split a plain Temporal value into fields, without any time zone.
 * @param f (const DateFmt*)
 * @param t (const Temporal*)
 * @return (When)
 */
static When at_plain(const DateFmt* f, const Temporal* t) {
    i64 local = iso_days(t->dt.d.y, t->dt.d.m, t->dt.d.d) * 86400 + t->dt.t.h * 3600 +
                t->dt.t.mi * 60 + t->dt.t.s;
    if (t->kind == TK_TIME)
        local = t->dt.t.h * 3600 + t->dt.t.mi * 60 + t->dt.t.s;
    When w = {.s = local, .ms = t->dt.t.ms, .tz = tz_utc()};
    split_local(f, &w, local);
    return w;
}

/**
 * Implement ToDateTimeFormattable and HandleDateTimeValue; *k tells which format applies.
 * @param cx (JSContext*)
 * @param f (DateFmt*)
 * @param v (JSValue)
 * @param w (When*)
 * @param k (TemporalKind*)
 * @return (bool)
 */
static bool get_when(JSContext* cx, DateFmt* f, JSValue v, When* w, TemporalKind* k) {
    *k = temporal_kind(v);
    if (*k == TK_NONE || *k == TK_DURATION) {
        f64 t;
        *k = TK_NONE;
        if (js_is_undefined(v)) {
            struct timespec ts;
            clock_gettime(CLOCK_REALTIME, &ts);
            *w = at_instant(f, ts.tv_sec, (int)(ts.tv_nsec / 1000000));
            return true;
        }
        if (!jv_to_num(cx, v, &t))
            return false;
        if (!(fabs(t) <= 8.64e15)) {
            jerr_range(cx, "Invalid time value");
            return false;
        }
        i64 ms = (i64)t, s = ms / 1000 - (ms % 1000 < 0);
        *w = at_instant(f, s, (int)(ms - s * 1000));
        return true;
    }
    const Temporal* t = as_temporal(v);
    if (*k == TK_ZONED) {
        jerr_type(cx, "Temporal.ZonedDateTime is not supported in DateTimeFormat format method. "
                      "Use toLocaleString() instead.");
        return false;
    }
    if (*k == TK_INSTANT) {
        *w = at_instant(f, t->s, t->ns / 1000000);
        return true;
    }
    if (*k != TK_TIME && t->cal != f->cal &&
        (t->cal != CAL_ISO || *k == TK_YEARMONTH || *k == TK_MONTHDAY)) {
        jerr_range(cx, "Invalid calendar: %s does not match %s of the formatter", cal_ids[t->cal],
                   cal_ids[f->cal]);
        return false;
    }
    if (get_format(f, *k)->none) {
        jerr_type(cx, "Invalid time value: the options of this DateTimeFormat have nothing in "
                      "common with the Temporal object");
        return false;
    }
    *w = at_plain(f, t);
    return true;
}

/**
 * Append an offset in the locale's GMT format; `wide` pads the hour and keeps minutes.
 * @param f (const DateFmt*)
 * @param b (Buf*)
 * @param off (int)
 * @param wide (bool)
 * @return (void)
 */
static void put_gmt(const DateFmt* f, Buf* b, int off, bool wide) {
    Str zf = idata(f->b.tab, "zf"), hf = ifield(zf, 0), tpl = ifield(zf, 1);
    size_t semi = 0;
    while (semi < hf.n && hf.p[semi] != ';')
        semi++;
    Str p = off < 0 ? str_sub(hf, MIN(semi + 1, hf.n), hf.n) : str_sub(hf, 0, semi);
    int o = abs(off), h = o / 3600, m = o / 60 % 60, s = o % 60;
    for (size_t i = 0; i < tpl.n; i++) {
        if (i + 2 >= tpl.n || memcmp(tpl.p + i, "{0}", 3)) {
            buf_putc(b, tpl.p[i]);
            continue;
        }
        i += 2;
        char sep[8] = ":";
        for (size_t j = 0; j < p.n; j++) {
            size_t n = 1;
            while (j + n < p.n && p.p[j + n] == p.p[j])
                n++;
            char d[8];
            if (p.p[j] == 'H') {
                snprintf(d, sizeof d, wide ? "%02d" : "%d", h);
                nf_put_digits(b, f->zero, str_c(d));
                j += n - 1;
            } else if (p.p[j] == 'm') {
                snprintf(d, sizeof d, "%02d", m);
                nf_put_digits(b, f->zero, str_c(d));
                j += n - 1;
                if (s) {
                    buf_puts(b, str_c(sep));
                    snprintf(d, sizeof d, "%02d", s);
                    nf_put_digits(b, f->zero, str_c(d));
                }
            } else {
                size_t e = j;
                while (e < p.n && p.p[e] != 'H' && p.p[e] != 'm')
                    e++;
                if (e < p.n && p.p[e] == 'm') {
                    if (!wide && !m && !s)
                        break;
                    snprintf(sep, sizeof sep, "%.*s", (int)MIN(e - j, 7), p.p + j);
                }
                buf_put(b, p.p + j, e - j);
                j = e - 1;
            }
        }
    }
}

/**
 * Name of the metazone a zone belongs to at instant s; no data when it has none.
 * @param zone (Str)
 * @param s (i64)
 * @return (Str)
 */
static Str metazone(Str zone, i64 s) {
    Str v   = isup("zm/" STR_FMT, STR_ARG(zone));
    i64 min = s / 60 - (s % 60 < 0);
    for (size_t i = 0; i < v.n;) {
        size_t a = i, c[2] = {0};
        for (int k = 0; i < v.n && v.p[i] != ';'; i++)
            if (v.p[i] == ',' && k < 2)
                c[k++] = i;
        i64 from = c[1] > c[0] + 1 ? strtoll(v.p + c[0] + 1, NULL, 10) : INT64_MIN,
            to   = i > c[1] + 1 ? strtoll(v.p + c[1] + 1, NULL, 10) : INT64_MAX;
        if (min >= from && min < to)
            return str_sub(v, a, c[0]);
        i++;
    }
    return (Str){0};
}

/**
 * Name under which CLDR lists a primary time zone identifier.
 * @param primary (Str)
 * @return (Str)
 */
static Str cldr_zone(Str primary) {
    Str o = str_eq(primary, S("UTC")) ? S("Etc/UTC") : isup("zo/" STR_FMT, STR_ARG(primary));
    return o.n ? o : primary;
}

/**
 * Append a template with {0} and {1} replaced.
 * @param b (Buf*)
 * @param tpl (Str)
 * @param a0 (Str)
 * @param a1 (Str)
 * @return (void)
 */
static void fill2(Buf* b, Str tpl, Str a0, Str a1) {
    for (size_t i = 0; i < tpl.n; i++) {
        if (i + 2 < tpl.n && tpl.p[i] == '{' && tpl.p[i + 2] == '}') {
            buf_puts(b, tpl.p[i + 1] == '0' ? a0 : a1);
            i += 2;
        } else
            buf_putc(b, tpl.p[i]);
    }
}

/**
 * Name of a zone's exemplar city, or the last part of its identifier.
 * @param f (const DateFmt*)
 * @param zone (Str)
 * @param a (Arena*)
 * @return (Str)
 */
static Str zone_city(const DateFmt* f, Str zone, Arena* a) {
    Str c = idata(f->b.tab, "zx/" STR_FMT, STR_ARG(zone));
    if (c.n)
        return c;
    size_t i = zone.n;
    while (i && zone.p[i - 1] != '/')
        i--;
    c = arena_str(a, str_sub(zone, i, zone.n));
    for (size_t j = 0; j < c.n; j++)
        if (c.p[j] == '_')
            ((char*)(uintptr_t)c.p)[j] = ' ';
    return c;
}

/**
 * Append the name of a zone without regard to daylight time; false when it has none.
 * @param f (const DateFmt*)
 * @param b (Buf*)
 * @param w (const When*)
 * @param zone (Str)
 * @param base (int)
 * @return (bool)
 */
static bool put_generic_name(const DateFmt* f, Buf* b, const When* w, Str zone, int base) {
    Str z = idata(f->b.tab, "zn/" STR_FMT, STR_ARG(zone)), mz = metazone(zone, w->s),
        n = ifield(z, base);
    if (n.n || !mz.n) {
        buf_puts(b, n);
        return n.n;
    }
    Str m = idata(f->b.tab, "mz/" STR_FMT, STR_ARG(mz)), gen = ifield(m, base);
    i64 t;
    bool std = !w->dst && !(tz_transition(w->tz, w->s, true, &t) && t < w->s + 184 * 86400) &&
               !(tz_transition(w->tz, w->s + 1, false, &t) && t > w->s - 184 * 86400);
    if (std) {
        n = ifield(z, base + 1);
        if (!n.n)
            n = ifield(m, base + 1);
        if (n.n && !str_eq(n, gen)) {
            buf_puts(b, n);
            return true;
        }
    }
    if (!gen.n)
        return false;
    Arena a = {0};
    LTag tag;
    Str gold = {0};
    if (ltag_parse(&a, f->b.locale, &tag)) {
        ltag_maximize(&tag);
        gold = isup("mg/" STR_FMT "/" STR_FMT, STR_ARG(mz), STR_ARG(tag.region));
    }
    if (!gold.n)
        gold = isup("mg/" STR_FMT "/001", STR_ARG(mz));
    const TimeZone* g = gold.n && !str_eq(gold, zone) ? tz_find(gold) : NULL;
    if (!g || tz_offset(g, w->s, NULL) == w->off)
        buf_puts(b, gen);
    else
        fill2(b, ifield(idata(f->b.tab, "zf"), 6), zone_city(f, zone, &a), gen);
    arena_free(&a);
    return true;
}

/**
 * Append a time zone name for the pattern letter c (UTS 35, time zone formats).
 * @param f (const DateFmt*)
 * @param b (Buf*)
 * @param w (const When*)
 * @param c (char)
 * @param len (int)
 * @return (void)
 */
static void put_zone(const DateFmt* f, Buf* b, const When* w, char c, int len) {
    bool wide = len == 4;
    int minutes, base = wide ? 0 : 3;
    bool offset = tz_is_offset(w->tz, &minutes), greenwich = offset && !minutes;
    if (c == 'O' || c == 'Z' || (offset && !greenwich)) {
        put_gmt(f, b, w->off, wide);
        return;
    }
    Str primary = greenwich ? S("Etc/GMT") : tz_primary(w->tz), zone = cldr_zone(primary);
    if (c == 'z') {
        Str n  = ifield(idata(f->b.tab, "zn/" STR_FMT, STR_ARG(zone)), base + 1 + w->dst),
            mz = metazone(zone, w->s);
        if (!n.n && mz.n)
            n = ifield(idata(f->b.tab, "mz/" STR_FMT, STR_ARG(mz)), base + 1 + w->dst);
        if (n.n)
            buf_puts(b, n);
        else
            put_gmt(f, b, w->off, wide);
        return;
    }
    if (put_generic_name(f, b, w, zone, base))
        return;
    Str country = isup("zc/" STR_FMT, STR_ARG(primary));
    if (country.n < 3) {
        put_gmt(f, b, w->off, wide);
        return;
    }
    Arena a = {0};
    Str reg = country.p[2] == '1' ? idata(f->b.tab, "dr/%.2s", country.p) : S("");
    fill2(b, ifield(idata(f->b.tab, "zf"), 3), reg.n ? reg : zone_city(f, zone, &a), S(""));
    arena_free(&a);
}

/**
 * Look up name i of kind/{f,s}{w,a,n,s}, with CLDR's fallbacks among widths.
 * @param f (const DateFmt*)
 * @param kind (const char*)
 * @param ctx_ (char)
 * @param len (int)
 * @param i (int)
 * @param cal (bool)
 * @return (Str)
 */
static Str names(const DateFmt* f, const char* kind, char ctx_, int len, int i, bool cal) {
    static const char* const order[3][6] = {{"%s/%ca", "%s/fa", "%s/%cw", "%s/fw"},
                                            {"%s/%cw", "%s/fw", "%s/fa"},
                                            {"%s/%cn", "%s/sn", "%s/fn", "%s/fa", "%s/fw"}};
    const char* const* o                 = order[len == 4 ? 1 : len == 5 ? 2 : 0];
    for (int k = 0; k < 6 && o[k]; k++) {
        char key[24];
        snprintf(key, sizeof key, o[k], kind, ctx_);
        Str v = ifield(cal ? cal_data(f->b.tab, f->cal, key) : idata(f->b.tab, "%s", key), i);
        if (v.n)
            return v;
    }
    return S("");
}

/**
 * Append v modulo 1000 in Hebrew numerals with geresh or gershayim.
 * @param b (Buf*)
 * @param v (int)
 * @return (void)
 */
static void put_hebrew(Buf* b, int v) {
    static const u16 val[] = {400, 300, 200, 100, 90, 80, 70, 60, 50, 40, 30,
                              20,  10,  9,   8,   7,  6,  5,  4,  3,  2,  1};
    static const u16 let[] = {0x5EA, 0x5E9, 0x5E8, 0x5E7, 0x5E6, 0x5E4, 0x5E2, 0x5E1,
                              0x5E0, 0x5DE, 0x5DC, 0x5DB, 0x5D9, 0x5D8, 0x5D7, 0x5D6,
                              0x5D5, 0x5D4, 0x5D3, 0x5D2, 0x5D1, 0x5D0};
    u32 out[12];
    int n = 0;
    v %= 1000;
    for (size_t i = 0; i < ARRAY_LEN(val) && n < 10; i++)
        while (v >= val[i] && n < 10) {
            if (v == 15 || v == 16) {
                out[n++] = 0x5D8;
                out[n++] = v == 15 ? 0x5D5 : 0x5D6;
                v        = 0;
                break;
            }
            out[n++] = let[i];
            v -= val[i];
        }
    for (int i = 0; i < n; i++) {
        if (n > 1 && i == n - 1)
            buf_put_cp(b, 0x5F4);
        buf_put_cp(b, out[i]);
    }
    if (n == 1)
        buf_put_cp(b, 0x5F3);
}

/**
 * Append a number; mode asks for Hebrew numerals, Chinese days or the first Japanese year.
 * @param f (const DateFmt*)
 * @param b (Buf*)
 * @param v (int)
 * @param width (int)
 * @param field (char)
 * @param mode (char)
 * @return (void)
 */
static void put_num(const DateFmt* f, Buf* b, int v, int width, char field, char mode) {
    static const char* const han[] = {"", "一", "二", "三", "四", "五", "六", "七", "八", "九"};
    if (mode == 'y' && field == 'y' && v == 1) {
        buf_puts(b, S("元"));
        return;
    }
    if (mode == 'h' && v > 0) {
        put_hebrew(b, v);
        return;
    }
    if (mode == 'd' && field == 'd' && v >= 1 && v <= 30) {
        if (v <= 10)
            buf_printf(b, "初%s", v == 10 ? "十" : han[v]);
        else if (v % 10 == 0)
            buf_printf(b, "%s十", v == 20 ? "二" : "三");
        else
            buf_printf(b, "%s%s", v < 20 ? "十" : "廿", han[v % 10]);
        return;
    }
    char d[24];
    snprintf(d, sizeof d, "%0*d", width, abs(v));
    if (v < 0)
        buf_putc(b, '-');
    nf_put_digits(b, mode == 'H' ? 0 : f->zero, str_c(d));
}

/**
 * Append a month as number or name, marked as leap month in lunisolar calendars.
 * @param f (const DateFmt*)
 * @param b (Buf*)
 * @param w (const When*)
 * @param c (char)
 * @param len (int)
 * @param mode (char)
 * @return (void)
 */
static void put_month(const DateFmt* f, Buf* b, const When* w, char c, int len, char mode) {
    char ctx_ = c == 'L' ? 's' : 'f';
    bool luni = f->cal == CAL_CHINESE || f->cal == CAL_DANGI;
    Buf t     = {0};
    if (len <= 2)
        put_num(f, &t, luni ? w->c.code : w->c.month, len, 'M', mode);
    else {
        int i = f->cal != CAL_HEBREW               ? w->c.code - 1
                : w->c.leap                        ? 5
                : w->c.code == 6 && w->c.leap_year ? 13
                : w->c.code >= 6                   ? w->c.code
                                                   : w->c.code - 1;
        buf_puts(&t, names(f, "mo", ctx_, len, i, true));
    }
    Str lp = {0};
    if (luni && w->c.leap)
        lp = len <= 2 ? cal_data(f->b.tab, f->cal, "ml/num")
                      : cal_data(f->b.tab, f->cal,
                                 len == 4   ? "ml/fw"
                                 : len == 5 ? "ml/sn"
                                            : "ml/fa");
    if (lp.n)
        fill2(b, lp, buf_str(&t), S(""));
    else
        buf_puts(b, buf_str(&t));
    buf_free(&t);
}

/**
 * Index of the day period in pe/: 0 AM, 1 PM, 2 midnight, 3 noon, then flexible ones.
 * @param f (const DateFmt*)
 * @param w (const When*)
 * @param c (char)
 * @param mins (bool)
 * @param secs (bool)
 * @return (int)
 */
static int day_period(const DateFmt* f, const When* w, char c, bool mins, bool secs) {
    int now = w->h * 60 + w->mi, best = w->h >= 12;
    bool sharp = (!mins || !w->mi) && (!secs || !w->sec);
    if (c == 'a')
        return best;
    Str r = idata(f->b.tab, "dq");
    for (size_t i = 0; i < r.n;) {
        char* e;
        int k = (int)strtol(r.p + i, &e, 10), from = (int)strtol(e + 1, &e, 10),
            to = (int)strtol(e + 1, &e, 10);
        i      = (size_t)(e - r.p) + 1;
        if (from == to) {
            if (k != 2 && sharp && w->h == from / 60 && ifield(idata(f->b.tab, "pe/fw"), k).n)
                return k;
        } else if (c == 'B' && (from < to ? now >= from && now < to : now >= from || now < to))
            best = k;
    }
    return best;
}

/**
 * Set *list to the era names under key and return the index of the date's era in it.
 * @param f (const DateFmt*)
 * @param w (const When*)
 * @param list (Str*)
 * @param key (const char*)
 * @return (int)
 */
static int era_name(const DateFmt* f, const When* w, Str* list, const char* key) {
    int i = w->c.era_index;
    *list = i < 0 || f->cal == CAL_ISO || f->cal == CAL_GREGORY ? idata(f->b.tab, "%s", key)
                                                                : cal_data(f->b.tab, f->cal, key);
    return f->cal == CAL_ISO ? w->g.y > 0 : i < 0 ? i + 2 : i;
}

/**
 * Append the year a pattern letter stands for and return the type its part has.
 * @param f (const DateFmt*)
 * @param b (Buf*)
 * @param w (const When*)
 * @param c (char) y in the era, u without eras, r in the ISO calendar, U the cyclic name
 * @param len (int)
 * @param mode (char)
 * @return (const char*)
 */
static const char* put_year(const DateFmt* f, Buf* b, const When* w, char c, int len, char mode) {
    i64 year = w->c.year;
    if (c == 'y') {
        int y = f->cal == CAL_ISO      ? (w->c.year > 0 ? w->c.year : 1 - w->c.year)
                : cal_has_eras(f->cal) ? w->c.era_year
                                       : w->c.year;
        put_num(f, b, len == 2 ? abs(y) % 100 : y, len, 'y', mode);
        return "year";
    }
    if (c == 'U') {
        buf_puts(b, ifield(cal_data(f->b.tab, f->cal, "cy/a"), (int)((year - 4) % 60 + 60) % 60));
        return "yearName";
    }
    if (c == 'u') {
        put_num(f, b, w->c.year, len, c, mode);
        return "year";
    }
    bool lunisolar = f->cal == CAL_CHINESE || f->cal == CAL_DANGI;
    put_num(f, b, lunisolar ? w->c.year : w->g.y, len, c, mode);
    return "relatedYear";
}

/**
 * Turn an hour from 0 to 23 into the one a pattern letter shows.
 * @param h (int)
 * @param c (char) h from 1 to 12, K from 0 to 11, H from 0 to 23, k from 1 to 24
 * @return (int)
 */
static int clock_hour(int h, char c) {
    switch (c) {
    case 'h':
        return h % 12 ? h % 12 : 12;
    case 'K':
        return h % 12;
    case 'k':
        return h ? h : 24;
    default:
        return h;
    }
}

/**
 * Append the field for a pattern letter and return the type its part has.
 * @param f (const DateFmt*)
 * @param b (Buf*)
 * @param w (const When*)
 * @param c (char)
 * @param len (int)
 * @param mode (char)
 * @param mask (u32)
 * @return (const char*)
 */
static const char* put_field(const DateFmt* f, Buf* b, const When* w, char c, int len, char mode,
                             u32 mask) {
    CalDate d = w->c;
    switch (c) {
    case 'G': {
        Str l;
        int i = era_name(f, w, &l, len == 4 ? "er/w" : len == 5 ? "er/n" : "er/a");
        buf_puts(b, ifield(l, i));
        return "era";
    }
    case 'y':
    case 'u':
    case 'r':
    case 'U':
        return put_year(f, b, w, c, len, mode);
    case 'M':
    case 'L':
        put_month(f, b, w, c, len, mode);
        return "month";
    case 'E':
    case 'c':
    case 'e': {
        int i = iso_weekday(w->days) % 7;
        Str s = len == 6 ? ifield(idata(f->b.tab, "da/fs"), i) : S("");
        buf_puts(b, s.n ? s : names(f, "da", c == 'E' ? 'f' : 's', len, i, false));
        return "weekday";
    }
    case 'd':
        put_num(f, b, d.day, len, c, mode);
        return "day";
    case 'a':
    case 'b':
    case 'B': {
        int i = day_period(f, w, c, mask >> PF_MINUTE & 1, mask >> PF_SECOND & 1);
        Str s = names(f, "pe", 'f', len, i, false);
        buf_puts(b, s.n ? s : names(f, "pe", 'f', len, w->h >= 12, false));
        return "dayPeriod";
    }
    case 'h':
    case 'K':
    case 'H':
    case 'k':
        put_num(f, b, clock_hour(w->h, c), len, c, mode);
        return "hour";
    case 'm':
        put_num(f, b, w->mi, len, c, mode);
        return "minute";
    case 's':
        put_num(f, b, w->sec, len, c, mode);
        return "second";
    case 'S': {
        char s[8];
        snprintf(s, sizeof s, "%03d", w->ms);
        nf_put_digits(b, f->zero, str_sub(str_c(s), 0, (size_t)CLAMP(len, 1, 3)));
        return "fractionalSecond";
    }
    default:
        put_zone(f, b, w, c, len);
        return "timeZoneName";
    }
}

/**
 * Append a part, turning narrow no-break spaces into plain ones as every browser does.
 * @param out (Parts*)
 * @param type (const char*)
 * @param s (Str)
 * @return (void)
 */
static void put_text(Parts* out, const char* type, Str s) {
    for (size_t i = 0; i + 2 < s.n; i++)
        if (!memcmp(s.p + i, "\xE2\x80\xAF", 3)) {
            Buf b = {0};
            for (i = 0; i < s.n; i++)
                if (i + 2 < s.n && !memcmp(s.p + i, "\xE2\x80\xAF", 3)) {
                    buf_putc(&b, ' ');
                    i += 2;
                } else
                    buf_putc(&b, s.p[i]);
            parts_add(out, type, buf_str(&b));
            buf_free(&b);
            return;
        }
    parts_add(out, type, s);
}

/**
 * Append literal text.
 * @param out (Parts*)
 * @param s (Str)
 * @return (void)
 */
static void put_literal(Parts* out, Str s) { put_text(out, "literal", s); }

typedef struct Tok {
    char c;
    int len;
    Str lit;
} Tok;

/**
 * Split a pattern into fields and literals; sets the numeral mode and the mask of fields.
 * @param a (Arena*)
 * @param p (Str)
 * @param out (Tok**)
 * @param mode (char*)
 * @param mask (u32*)
 * @return (int)
 */
static int tokens(Arena* a, Str p, Tok** out, char* mode, u32* mask) {
    *mode = 0;
    *mask = 0;
    if (p.n > 1 && p.p[0] == 2) {
        *mode = p.p[1];
        p     = str_sub(p, 2, p.n);
    }
    Tok* t   = arena_array(a, Tok, p.n + 1);
    int n    = 0;
    size_t i = 0;
    bool q   = false;
    while (pat_next(p, &i, &t[n].c, &t[n].len, &t[n].lit, &q)) {
        if (t[n].c && pat_field(t[n].c) >= 0)
            *mask |= 1u << pat_field(t[n].c);
        n++;
    }
    *out = t;
    return n;
}

/**
 * Append one field or literal of a pattern.
 * @param f (const DateFmt*)
 * @param out (Parts*)
 * @param t (const Tok*)
 * @param w (const When*)
 * @param mode (char)
 * @param mask (u32)
 * @return (void)
 */
static void put_tok(const DateFmt* f, Parts* out, const Tok* t, const When* w, char mode,
                    u32 mask) {
    if (!t->c) {
        put_literal(out, t->lit);
        return;
    }
    Buf b            = {0};
    const char* type = put_field(f, &b, w, t->c, t->len, mode, mask);
    put_text(out, type, buf_str(&b));
    buf_free(&b);
}

/**
 * Append a moment formatted by a pattern.
 * @param f (const DateFmt*)
 * @param pat (Str)
 * @param w (const When*)
 * @param out (Parts*)
 * @return (void)
 */
static void format_one(const DateFmt* f, Str pat, const When* w, Parts* out) {
    Arena a = {0};
    Tok* t;
    char mode;
    u32 mask;
    int n = tokens(&a, pat, &t, &mode, &mask);
    for (int i = 0; i < n; i++)
        put_tok(f, out, &t[i], w, mode, mask);
    arena_free(&a);
}

/**
 * Order of a pattern field by size, from 0 for eras to 8 for fractions of a second.
 * @param field (int)
 * @return (int)
 */
static int rank(int field) {
    static const u8 r[PF_COUNT] = {0, 1, 2, 3, 3, 5, 5, 6, 7, 8, 0};
    return r[field];
}

/**
 * Largest unit in which x and y differ: 0 era to 8 fraction, 9 when none does.
 * @param f (const DateFmt*)
 * @param x (const When*)
 * @param y (const When*)
 * @return (int)
 */
static int first_difference(const DateFmt* f, const When* x, const When* y) {
    if (cal_has_eras(f->cal) && x->c.era != y->c.era &&
        (!x->c.era || !y->c.era || strcmp(x->c.era, y->c.era)))
        return 0;
    return x->c.year != y->c.year       ? 1
           : x->c.month != y->c.month   ? 2
           : x->c.day != y->c.day       ? 3
           : (x->h < 12) != (y->h < 12) ? 4
           : x->h != y->h               ? 5
           : x->mi != y->mi             ? 6
           : x->sec != y->sec           ? 7
           : x->ms != y->ms             ? 8
                                        : 9;
}

/**
 * Append both ends in full, joined by the calendar's fallback range pattern.
 * @param f (const DateFmt*)
 * @param pat (Str)
 * @param x (const When*)
 * @param y (const When*)
 * @param out (Parts*)
 * @return (void)
 */
static void format_both(const DateFmt* f, Str pat, const When* x, const When* y, Parts* out) {
    Str tpl = cal_data(f->b.tab, f->cal, "iv");
    if (f->cal == CAL_ISO || !tpl.n)
        tpl = S("{0} – {1}");
    size_t from = 0;
    for (size_t i = 0; i + 2 < tpl.n; i++)
        if (tpl.p[i] == '{') {
            bool second = tpl.p[i + 1] == '1';
            put_literal(out, str_sub(tpl, from, i));
            out->src = second ? 2 : 1;
            format_one(f, pat, second ? y : x, out);
            out->src = 0;
            i += 2;
            from = i + 1;
        }
    put_literal(out, str_sub(tpl, from, tpl.n));
}

/**
 * Append a range by an interval pattern, in which repeated fields belong to the end.
 * @param f (const DateFmt*)
 * @param pat (Str)
 * @param x (const When*)
 * @param y (const When*)
 * @param out (Parts*)
 * @return (void)
 */
static void format_interval(const DateFmt* f, Str pat, const When* x, const When* y, Parts* out) {
    Arena a = {0};
    Tok* t;
    char mode;
    u32 mask, seen = 0, twice = 0;
    int n = tokens(&a, pat, &t, &mode, &mask), cut = n;
    for (int i = 0; i < n; i++)
        if (t[i].c) {
            u32 m = 1u << MAX(pat_field(t[i].c), 0);
            if (seen & m) {
                twice |= m;
                cut = MIN(cut, i);
            }
            seen |= m;
        }
    int span[2][2] = {{n, -1}, {n, -1}};
    for (int i = 0; i < n; i++)
        if (t[i].c && twice >> MAX(pat_field(t[i].c), 0) & 1) {
            int k      = i >= cut;
            span[k][0] = MIN(span[k][0], i);
            span[k][1] = i;
        }
    for (int i = 0; i < n; i++) {
        int k    = i >= cut;
        out->src = i >= span[k][0] && i <= span[k][1] ? (u8)(1 + k) : 0;
        put_tok(f, out, &t[i], k ? y : x, mode, mask);
    }
    out->src = 0;
    arena_free(&a);
}

/**
 * Remove the fields in mask from a skeleton.
 * @param s (Skel*)
 * @param mask (u32)
 * @return (void)
 */
static void drop(Skel* s, u32 mask) {
    for (int i = 0; i < PF_COUNT; i++)
        if (mask >> i & 1)
            skel_set(s, i, 0, 0);
}

/**
 * Reduce a skeleton to the widths under which interval patterns are listed.
 * @param s (Skel)
 * @return (Skel)
 */
static Skel plain_widths(Skel s) {
    if (s.t[PF_MONTH] > 0)
        skel_set(&s, PF_MONTH, s.ch[PF_MONTH], 1);
    skel_set(&s, PF_DAY, s.ch[PF_DAY], 1);
    skel_set(&s, PF_HOUR, s.ch[PF_HOUR], 1);
    skel_set(&s, PF_ZONE, s.ch[PF_ZONE], 1);
    if (s.ch[PF_ZONE] == 'O')
        drop(&s, 1u << PF_ZONE);
    return s;
}

/**
 * Add a field at width 1 unless the skeleton has it.
 * @param s (Skel*)
 * @param c (char)
 * @return (void)
 */
static void add_field(Skel* s, char c) {
    if (!s->t[pat_field(c)])
        skel_set(s, pat_field(c), c, 1);
}

/**
 * Best pattern for a skeleton with its hour field kept.
 * @param f (DateFmt*)
 * @param s (const Skel*)
 * @return (Str)
 */
static Str range_pattern(DateFmt* f, const Skel* s) {
    PatCtx c    = ctx(f);
    c.keep_hour = true;
    return pat_set_hour(&f->b.a, pat_best(&c, s), f->hour);
}

/**
 * Format a range of days without times, in full when the calendar has no pattern for it.
 * @param f (DateFmt*)
 * @param pat (Str)
 * @param s (const Skel*)
 * @param d (int)
 * @param x (const When*)
 * @param y (const When*)
 * @param out (Parts*)
 * @return (void)
 */
static void format_date_range(DateFmt* f, Str pat, const Skel* s, int d, const When* x,
                              const When* y, Parts* out) {
    static const char letter[] = "GyMd";
    PatCtx c                   = ctx(f);
    Skel n                     = plain_widths(*s);
    if (skel_mask(s) == 1u << PF_DAY && d < 3) {
        skel_parse(&n, d == 2 ? S("Md") : S("yMd"));
        pat = range_pattern(f, &n);
    }
    Str p = skel_mask(s) == 1u << PF_MONTH ? S("") : pat_interval(&c, &n, letter[d]);
    if (!p.n && d == 1 && !n.t[PF_YEAR] && n.t[PF_MONTH] &&
        (n.len[PF_MONTH] != 5 || n.t[PF_WEEKDAY]) && n.t[PF_DAY]) {
        add_field(&n, 'y');
        p = pat_interval(&c, &n, 'y');
    }
    if (p.n)
        format_interval(f, p, x, y, out);
    else
        format_both(f, pat, x, y, out);
}

/**
 * Format a range of times on different days, which must be told apart by date fields.
 * @param f (DateFmt*)
 * @param s (Skel)
 * @param d (int)
 * @param x (const When*)
 * @param y (const When*)
 * @param out (Parts*)
 * @return (void)
 */
static void format_days_range(DateFmt* f, Skel s, int d, const When* x, const When* y, Parts* out) {
    bool date = skel_mask(&s) & PF_DATE_MASK;
    if (!date && s.ch[PF_ZONE] == 'O')
        drop(&s, 1u << PF_ZONE);
    if (!date || d <= 1)
        add_field(&s, 'y');
    if (!date || d <= 2)
        add_field(&s, 'M');
    add_field(&s, 'd');
    format_both(f, range_pattern(f, &s), x, y, out);
}

/**
 * Format one date followed by both times in full.
 * @param f (DateFmt*)
 * @param date (Str)
 * @param time (const Skel*)
 * @param x (const When*)
 * @param y (const When*)
 * @param out (Parts*)
 * @return (void)
 */
static void format_day_times(DateFmt* f, Str date, const Skel* time, const When* x, const When* y,
                             Parts* out) {
    PatCtx c = ctx(f);
    Arena a  = {0};
    Tok* tk;
    char mode;
    u32 mask;
    int count = tokens(&a, pat_join(&c, date, S("\1"), 2, false), &tk, &mode, &mask);
    for (int i = 0; i < count; i++) {
        const char* at = tk[i].c ? NULL : memchr(tk[i].lit.p, 1, tk[i].lit.n);
        if (!at) {
            put_tok(f, out, &tk[i], x, mode, mask);
            continue;
        }
        size_t k = (size_t)(at - tk[i].lit.p);
        put_literal(out, str_sub(tk[i].lit, 0, k));
        format_both(f, range_pattern(f, time), x, y, out);
        put_literal(out, str_sub(tk[i].lit, k + 1, tk[i].lit.n));
    }
    arena_free(&a);
}

/**
 * Format a range as every browser prints it, down to which fields get repeated.
 * @param f (DateFmt*)
 * @param pat (Str)
 * @param x (const When*)
 * @param y (const When*)
 * @param out (Parts*)
 * @return (void)
 */
static void format_range(DateFmt* f, Str pat, const When* x, const When* y, Parts* out) {
    int d = first_difference(f, x, y), low = -1;
    Skel s;
    PatCtx c = ctx(f);
    skel_parse(&s, pat.n && pat.p[0] == 2 ? str_sub(pat, 2, pat.n) : pat);
    for (int i = 0; i < PF_COUNT; i++)
        if (s.t[i])
            low = MAX(low, rank(i));
    if (d > low) {
        format_one(f, pat, x, out);
        return;
    }
    bool date = skel_mask(&s) & PF_DATE_MASK, time = skel_mask(&s) & TIME_MASK;
    if (d <= 3) {
        if (time)
            format_days_range(f, s, d, x, y, out);
        else
            format_date_range(f, pat, &s, d, x, y, out);
        return;
    }
    Skel n = plain_widths(s), t = n;
    drop(&t, PF_DATE_MASK);
    Str p = S("");
    if (d <= 6 && !s.t[PF_SECOND] && !s.t[PF_FRAC]) {
        bool h24 = s.ch[PF_HOUR] == 'H' || s.ch[PF_HOUR] == 'k', b = s.ch[PF_PERIOD] == 'B';
        p = pat_interval(&c, &t, d == 6 ? 'm' : h24 ? 'H' : d == 5 ? 'h' : b ? 'B' : 'a');
        if (!p.n && b)
            p = pat_interval(&c, &t, 'h');
    }
    if (!date) {
        if (p.n)
            format_interval(f, p, x, y, out);
        else
            format_both(f, range_pattern(f, &s), x, y, out);
        return;
    }
    Skel e = p.n ? s : n;
    drop(&e, ~PF_DATE_MASK);
    Str dp = pat_best(&c, &e);
    if (p.n)
        format_interval(f, pat_join(&c, dp, p, 2, false), x, y, out);
    else
        format_day_times(f, dp, &t, x, y, out);
}

/**
 * Create an Intl.DateTimeFormat; JS_EXCEPTION on failure.
 * @param cx (JSContext*)
 * @param proto (JSValue)
 * @param locales (JSValue)
 * @param options (JSValue)
 * @param req (int)
 * @param dflt (int)
 * @param fixed (const TimeZone*)
 * @return (JSValue)
 */
static JSValue dtf_new(JSContext* cx, JSValue proto, JSValue locales, JSValue options, int req,
                       int dflt, const TimeZone* fixed) {
    DateFmt* f = intl_alloc(sizeof *f);
    if (dtf_init(cx, f, locales, options, req, dflt, fixed))
        return intl_wrap(cx, IK_DATE, proto, f);
    intl_free(f);
    return JS_EXCEPTION;
}

/**
 * Implement the Intl.DateTimeFormat constructor.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue dtf_ctor(JSCall* c) {
    JSContext* cx = c->cx;

    JSValue p = js_is_undefined(c->new_target)
                    ? cx->in[I_IntlDateTimeFormatPrototype]
                    : TRY(jo_create_from_ctor(cx, c->new_target, I_IntlDateTimeFormatPrototype));
    return intl_chain(c, I_IntlDateTimeFormat,
                      dtf_new(cx, p, ARG(0), ARG(1), RQ_ANY, RQ_DATE, NULL));
}

/**
 * Format a Date, number or Temporal value to a string or to an array of parts.
 * @param cx (JSContext*)
 * @param f (DateFmt*)
 * @param v (JSValue)
 * @param parts (bool)
 * @return (JSValue)
 */
static JSValue dtf_value(JSContext* cx, DateFmt* f, JSValue v, bool parts) {
    When w;
    TemporalKind k;
    Parts p = {0};
    if (!get_when(cx, f, v, &w, &k))
        return JS_EXCEPTION;
    format_one(f, get_format(f, k)->pat, &w, &p);
    return parts ? parts_array(cx, &p, false) : parts_string(cx, &p);
}

/**
 * The function that the format getter returns, bound to its formatter.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue dtf_bound(JSCall* c) {
    return dtf_value(c->cx, intl_data(js_closure_get(c->callee, 0), IK_DATE), ARG(0), false);
}

/**
 * Implement the format getter of Intl.DateTimeFormat.prototype.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue dtf_get_format(JSCall* c) {
    JSValue o;
    if (!intl_unwrap(c, IK_DATE, I_IntlDateTimeFormat, "get Intl.DateTimeFormat.prototype.format",
                     &o))
        return JS_EXCEPTION;
    return intl_bound(c->cx, o, dtf_bound, 1);
}

/**
 * Implement Intl.DateTimeFormat.prototype.formatToParts.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue dtf_to_parts(JSCall* c) {
    DateFmt* f = intl_this(c, IK_DATE, "Intl.DateTimeFormat.prototype.formatToParts");
    return f ? dtf_value(c->cx, f, ARG(0), true) : JS_EXCEPTION;
}

/**
 * Implement Intl.DateTimeFormat.prototype.formatRange and formatRangeToParts.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue dtf_range(JSCall* c) {
    JSContext* cx = c->cx;
    DateFmt* f    = intl_this(c, IK_DATE,
                           c->magic ? "Intl.DateTimeFormat.prototype.formatRangeToParts"
                                       : "Intl.DateTimeFormat.prototype.formatRange");
    if (!f)
        return JS_EXCEPTION;
    if (js_is_undefined(ARG(0)) || js_is_undefined(ARG(1)))
        return jerr_type(cx, "startDate or endDate cannot be undefined");
    JSValue v[2] = {ARG(0), ARG(1)};
    TemporalKind k[2];
    for (int i = 0; i < 2; i++)
        if (!(k[i] = temporal_kind(v[i])) || k[i] == TK_DURATION) {
            k[i] = TK_NONE;
            f64 t;
            if (!jv_to_num(cx, v[i], &t))
                return JS_EXCEPTION;
            v[i] = js_number(t);
        }
    if (k[0] != k[1])
        return jerr_type(cx, "Both ends of a range must be of the same type");
    if (k[0] > TK_ZONED && k[0] != TK_TIME && as_temporal(v[0])->cal != as_temporal(v[1])->cal)
        return jerr_range(cx, "Both ends of a range must have the same calendar");
    When x, y;
    Parts p = {0};
    if (!get_when(cx, f, v[0], &x, &k[0]) || !get_when(cx, f, v[1], &y, &k[1]))
        return JS_EXCEPTION;
    format_range(f, get_format(f, k[0])->pat, &x, &y, &p);
    return c->magic ? parts_array(cx, &p, true) : parts_string(cx, &p);
}

/**
 * Index of the word that resolvedOptions reports for field i, printed with n letters; -1 for none.
 * @param f (const DateFmt*)
 * @param i (int)
 * @param n (int)
 * @return (int)
 */
static int resolved_word(const DateFmt* f, int i, int n) {
    switch (i) {
    case O_ZONE:
    case O_PERIOD:
        return f->opt[i] - 1;
    case O_WEEKDAY:
    case O_ERA:
        return n == 5 ? 0 : n == 4 ? 2 : 1;
    case O_MONTH:
        return n == 1 ? 1 : n == 2 ? 0 : n == 5 ? 2 : n;
    default:
        return n != 2;
    }
}

/**
 * Implement Intl.DateTimeFormat.prototype.resolvedOptions.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue dtf_resolved(JSCall* c) {
    JSContext* cx = c->cx;
    JSValue self;
    DateFmt* f = intl_unwrap(c, IK_DATE, I_IntlDateTimeFormat,
                             "Intl.DateTimeFormat.prototype.resolvedOptions", &self);
    if (!f)
        return JS_EXCEPTION;
    JSValue o = js_object(cx);
    Skel s;
    Str pat = get_format(f, TK_NONE)->pat;
    skel_parse(&s, pat.n && pat.p[0] == 2 ? str_sub(pat, 2, pat.n) : pat);
    iset_str(cx, o, "locale", f->b.locale);
    iset(cx, o, "calendar", CSTR(cal_ids[f->cal]));
    iset_str(cx, o, "numberingSystem", f->nu);
    iset_str(cx, o, "timeZone", tz_id(f->tz));
    if (s.t[PF_HOUR]) {
        iset(cx, o, "hourCycle",
             CSTR(f->hour == 'K'   ? "h11"
                  : f->hour == 'h' ? "h12"
                  : f->hour == 'H' ? "h23"
                                   : "h24"));
        iset(cx, o, "hour12", js_bool(f->hour == 'K' || f->hour == 'h'));
    }
    if (f->date_style < 0 && f->time_style < 0) {
        static const u8 field[O_COUNT] = {PF_WEEKDAY, PF_ERA,    PF_YEAR, PF_MONTH,
                                          PF_DAY,     PF_PERIOD, PF_HOUR, PF_MINUTE,
                                          PF_SECOND,  PF_FRAC,   PF_ZONE};
        for (int i = 0; i < O_COUNT; i++) {
            int k = field[i], n = s.len[k], e;
            if (!s.t[k] || (i == O_PERIOD && s.ch[k] == 'a'))
                continue;
            if (i == O_FRAC)
                iset(cx, o, comps[i].name, js_int(n));
            else if ((e = resolved_word(f, i, n)) >= 0)
                iset_str(cx, o, comps[i].name, ienum(comps[i].allowed, e));
        }
    }
    if (f->date_style >= 0)
        iset_str(cx, o, "dateStyle", ienum("full long medium short", f->date_style));
    if (f->time_style >= 0)
        iset_str(cx, o, "timeStyle", ienum("full long medium short", f->time_style));
    return o;
}

/**
 * Implement Date.prototype.toLocaleString, toLocaleDateString and toLocaleTimeString.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue date_locale(JSCall* c) {
    static const char* const nm[] = {"Date.prototype.toLocaleString",
                                     "Date.prototype.toLocaleDateString",
                                     "Date.prototype.toLocaleTimeString"};
    static const u8 rq[] = {RQ_ANY, RQ_DATE, RQ_TIME}, df[] = {DF_ALL, RQ_DATE, RQ_TIME};
    JSContext* cx = c->cx;
    if (!js_is_date(c->this_val))
        return jb_incompatible(cx, nm[c->magic], c->this_val);
    f64 t = js_date_value(c->this_val);
    if (isnan(t))
        return CSTR("Invalid Date");
    IntlKind slot = (IntlKind)(100 + c->magic);
    JSValue d     = intl_cached(cx, slot, ARG(0), ARG(1));
    if (js_is_undefined(d)) {
        d = TRY(dtf_new(cx, cx->in[I_IntlDateTimeFormatPrototype], ARG(0), ARG(1), rq[c->magic],
                        df[c->magic], NULL));
        intl_cache(cx, slot, ARG(0), ARG(1), d);
    }
    return dtf_value(cx, intl_data(d, IK_DATE), js_number(t), false);
}

/**
 * Implement toLocaleString of the Temporal types other than Duration.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param locales (JSValue)
 * @param options (JSValue)
 * @return (JSValue)
 */
JSValue dtf_format_temporal(JSContext* cx, JSValue v, JSValue locales, JSValue options) {
    TemporalKind k = temporal_kind(v);
    if (k != TK_ZONED) {
        int req   = k == TK_DATE || k == TK_YEARMONTH || k == TK_MONTHDAY ? RQ_DATE
                    : k == TK_TIME                                        ? RQ_TIME
                                                                          : RQ_ANY,
            dflt  = k == TK_DATE || k == TK_YEARMONTH || k == TK_MONTHDAY ? RQ_DATE
                    : k == TK_TIME                                        ? RQ_TIME
                                                                          : DF_ALL;
        JSValue d = TRY(
            dtf_new(cx, cx->in[I_IntlDateTimeFormatPrototype], locales, options, req, dflt, NULL));
        return dtf_value(cx, intl_data(d, IK_DATE), v, false);
    }
    const Temporal* z = as_temporal(v);
    JSValue d  = TRY(dtf_new(cx, cx->in[I_IntlDateTimeFormatPrototype], locales, options, RQ_ANY,
                             DF_ZONED, z->tz));
    DateFmt* f = intl_data(d, IK_DATE);
    if (z->cal != CAL_ISO && z->cal != f->cal)
        return jerr_range(cx, "Invalid calendar: %s does not match %s of the formatter",
                          cal_ids[z->cal], cal_ids[f->cal]);
    When w  = at_instant(f, z->s, z->ns / 1000000);
    Parts p = {0};
    format_one(f, get_format(f, TK_NONE)->pat, &w, &p);
    return parts_string(cx, &p);
}

/**
 * Create Intl.DateTimeFormat and the locale-aware Date methods.
 * @param cx (JSContext*)
 * @param intl (JSValue)
 * @return (void)
 */
void intl_date_init(JSContext* cx, JSValue intl) {
    static const JSPropDef p[] = {
        JS_STRC("@@toStringTag", "Intl.DateTimeFormat"),
        JS_METHOD("resolvedOptions", dtf_resolved, 0, 0),
        JS_METHOD("formatToParts", dtf_to_parts, 1, 0),
        JS_GETTER("format", dtf_get_format, 0),
        JS_METHOD("formatRange", dtf_range, 2, 0),
        JS_METHOD("formatRangeToParts", dtf_range, 2, 1),
    };
    intl_service(cx, intl, "DateTimeFormat", dtf_ctor, JB_CTOR, I_IntlDateTimeFormat,
                 I_IntlDateTimeFormatPrototype);
    JB_PROPS(cx, cx->in[I_IntlDateTimeFormatPrototype], p);
    jb_method(cx, cx->in[I_DatePrototype], "toLocaleString", date_locale, 0, 0);
    jb_method(cx, cx->in[I_DatePrototype], "toLocaleDateString", date_locale, 0, 1);
    jb_method(cx, cx->in[I_DatePrototype], "toLocaleTimeString", date_locale, 0, 2);
}
