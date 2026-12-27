#include "builtin_temporal_ops.h"

static const char* const class_names[] = {
    "",          "Instant",        "ZonedDateTime", "PlainDateTime", "PlainDate",
    "PlainTime", "PlainYearMonth", "PlainMonthDay", "Duration"};

/**
 * Return `this` if it has kind k; NULL with a TypeError pending otherwise.
 * @param c (JSCall*)
 * @param k (TemporalKind)
 * @param method (const char*)
 * @return (Temporal*)
 */
Temporal* tm_this(JSCall* c, TemporalKind k, const char* method) {
    if (temporal_kind(c->this_val) == k)
        return as_temporal(c->this_val);
    char name[80];
    snprintf(name, sizeof name, "Temporal.%s.prototype.%s", class_names[k], method);
    jb_incompatible(c->cx, name, c->this_val);
    return NULL;
}

#define THIS(kind, name)                                                                           \
    Temporal* t   = tm_this(c, kind, name);                                                        \
    JSContext* cx = c->cx;                                                                         \
    UNUSED(cx);                                                                                    \
    if (!t)                                                                                        \
    return JS_EXCEPTION

/**
 * Turn a string argument into an options object with it under `key`.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param key (const char*)
 * @return (JSValue)
 */
JSValue tm_unit_or_options(JSContext* cx, JSValue v, const char* key) {
    if (js_is_undefined(v))
        return jerr_type(cx, "%s is required", key);
    if (!v_str(v))
        return iopt_object(cx, v);
    JSValue o = js_object(cx);
    jo_set_proto(cx, as_obj(o), JS_NULL);
    iset(cx, o, key, v);
    return o;
}

/**
 * Implement ToIntegerWithTruncation; a dflt of NaN makes the argument required.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param dflt (f64)
 * @param out (f64*)
 * @return (bool)
 */
bool tm_int(JSContext* cx, JSValue v, f64 dflt, f64* out) {
    *out = dflt;
    if (js_is_undefined(v) && dflt == dflt)
        return true;
    if (!jv_to_num(cx, v, out))
        return false;
    if (!isfinite(*out))
        return jerr_range(cx, "Temporal fields must be finite numbers"), false;
    *out = trunc(*out);
    return true;
}

/**
 * Read the calendar argument of a constructor; false with an error pending.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param c (Cal*)
 * @return (bool)
 */
bool tm_calendar_arg(JSContext* cx, JSValue v, Cal* c) {
    *c = CAL_ISO;
    if (js_is_undefined(v))
        return true;
    if (!v_str(v))
        return jerr_type(cx, "Calendar must be a string"), false;
    Arena a = {0};
    bool ok = cal_from_str(cx, js_to_str(cx, v, &a), c);
    arena_free(&a);
    return ok;
}

/**
 * Create the duration that until or since returns; false with an error pending.
 * @param cx (JSContext*)
 * @param since (bool)
 * @param in (InDur)
 * @param largest (int)
 * @param out (JSValue*)
 * @return (bool)
 */
bool tm_result(JSContext* cx, bool since, InDur in, int largest, JSValue* out) {
    Duration d;
    if (!dur_from_internal(cx, in, largest, &d))
        return false;
    if (since)
        d = dur_negate(d);
    return (*out = tm_duration(cx, &d, JS_UNDEFINED)) != JS_EXCEPTION;
}

/**
 * Read the toString options of kind k in the order of the specification.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param k (TemporalKind)
 * @param p (Precision*)
 * @return (bool)
 */
bool tm_precision(JSContext* cx, JSValue o, TemporalKind k, Precision* p) {
    *p = (Precision){.inc = 1, .tz = JS_UNDEFINED};
    if ((o = iopt_object(cx, o)) == JS_EXCEPTION)
        return false;
    if (k != TK_TIME && k != TK_INSTANT && (p->calendar = opt_calendar_name(cx, o)) == -2)
        return false;
    if ((p->digits = opt_digits(cx, o)) == -2)
        return false;
    if (k == TK_ZONED && (p->offset = iopt_enum(cx, o, "offset", "auto never", "Temporal")) == -2)
        return false;
    if ((p->mode = opt_rounding_mode(cx, o, RM_TRUNC)) == -2 ||
        (p->unit = opt_unit(cx, o, "smallestUnit")) == -2)
        return false;
    if (k == TK_ZONED &&
        (p->zone = iopt_enum(cx, o, "timeZoneName", "auto never critical", "Temporal")) == -2)
        return false;
    if (k == TK_INSTANT && !js_is_undefined(o) &&
        (p->tz = js_get(cx, o, S("timeZone"))) == JS_EXCEPTION)
        return false;
    if (!unit_check(cx, "smallestUnit", p->unit, false, true, false))
        return false;
    if (p->unit == U_HOUR)
        return jerr_range(cx, "smallestUnit is not a unit that can be used here"), false;
    if (p->unit != U_UNSET) {
        p->digits = p->unit == U_MINUTE ? -2 : (p->unit - U_SECOND) * 3;
        p->inc    = unit_ns[p->unit];
    } else if (p->digits >= 0)
        for (int i = p->digits; i < 9; i++)
            p->inc *= 10;
    return true;
}

/**
 * Read the options of a round method; `day` allows days. False with an error pending.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param day (bool)
 * @param inc (i64*)
 * @param unit (int*)
 * @param mode (int*)
 * @return (bool)
 */
bool tm_round_options(JSContext* cx, JSValue v, bool day, i64* inc, int* unit, int* mode) {
    JSValue o = tm_unit_or_options(cx, v, "smallestUnit");
    if (o == JS_EXCEPTION || (*inc = opt_increment(cx, o)) == -2 ||
        (*mode = opt_rounding_mode(cx, o, RM_HALF_EXPAND)) == -2 ||
        (*unit = opt_unit(cx, o, "smallestUnit")) == -2)
        return false;
    if (*unit == U_UNSET)
        return jerr_range(cx, "smallestUnit is required"), false;
    if (*unit == U_DAY && day)
        return increment_check(cx, *inc, 1, true);
    return unit_check(cx, "smallestUnit", *unit, false, true, false) &&
           increment_check(cx, *inc, unit_max_increment(*unit), false);
}

/**
 * Implement RoundISODateTime to a step in nanoseconds; the date may move by a day.
 * @param dt (IsoDT)
 * @param step (i128)
 * @param mode (int)
 * @return (IsoDT)
 */
IsoDT dt_round(IsoDT dt, i128 step, int mode) {
    i128 n = time_ns(dt.t), base = 0;
    for (int u = U_NS; u > U_DAY; u--)
        if (unit_ns[u] > step) {
            base = n / unit_ns[u] * unit_ns[u];
            break;
        }
    n = base + round_to(n - base, step, mode, false);
    return (IsoDT){date_add_days(dt.d, (i64)(n / NS_DAY)), time_from_ns((i64)(n % NS_DAY))};
}

/**
 * ISO 8601 week number; *year is the year that the week belongs to.
 * @param d (IsoDate)
 * @param year (i32*)
 * @return (int)
 */
static int week_of(IsoDate d, i32* year) {
    i64 n = iso_days(d.y, d.m, d.d), thursday = n - iso_weekday(n) + 4;
    *year = iso_from_days(thursday).y;
    return (int)((thursday - iso_days(*year, 1, 1)) / 7) + 1;
}

/**
 * Implement the field getters of all types but Duration; magic is kind << 8 | G_*.
 * @param c (JSCall*)
 * @return (JSValue)
 */
JSValue tm_get(JSCall* c) {
    JSContext* cx  = c->cx;
    TemporalKind k = (TemporalKind)(c->magic >> 8);
    int g          = c->magic & 255;
    Temporal* t    = tm_this(c, k, "field getter");
    if (!t)
        return JS_EXCEPTION;
    if (g == G_CALENDAR)
        return CSTR(cal_ids[t->cal]);
    IsoDT dt = k == TK_ZONED ? zone_dt(t->tz, t_epoch(t)) : t->dt;
    if (g >= G_TIME) {
        const i32 v[] = {dt.t.h, dt.t.mi, dt.t.s, dt.t.ms, dt.t.us, dt.t.ns};
        return js_int(v[g - G_TIME]);
    }
    i64 days  = iso_days(dt.d.y, dt.d.m, dt.d.d);
    CalDate d = cal_date((Cal)t->cal, days);
    i32 wy;
    char buf[8];
    switch (g) {
    case G_ERA:
        return d.era ? CSTR(d.era) : JS_UNDEFINED;
    case G_ERA_YEAR:
        return d.era ? js_int(d.era_year) : JS_UNDEFINED;
    case G_YEAR:
        return js_int(d.year);
    case G_MONTH:
        return js_int(d.month);
    case G_MONTH_CODE:
        snprintf(buf, sizeof buf, "M%02d%s", d.code % 100, d.leap ? "L" : "");
        return CSTR(buf);
    case G_DAY:
        return js_int(d.day);
    case G_DAY_OF_WEEK:
        return js_int(iso_weekday(days));
    case G_DAY_OF_YEAR:
        return js_int(d.day_of_year);
    case G_WEEK:
        return t->cal == CAL_ISO ? js_int(week_of(dt.d, &wy)) : JS_UNDEFINED;
    case G_WEEK_YEAR:
        if (t->cal != CAL_ISO)
            return JS_UNDEFINED;
        week_of(dt.d, &wy);
        return js_int(wy);
    case G_DAYS_IN_WEEK:
        return js_int(7);
    case G_DAYS_IN_MONTH:
        return js_int(d.month_len);
    case G_DAYS_IN_YEAR:
        return js_int(d.year_len);
    case G_MONTHS_IN_YEAR:
        return js_int(d.months);
    default:
        return js_bool(d.leap_year);
    }
}

/**
 * Check year, month and day of a constructor; false with a RangeError pending.
 * @param cx (JSContext*)
 * @param y (f64)
 * @param m (f64)
 * @param d (f64)
 * @param out (IsoDate*)
 * @return (bool)
 */
static bool date_args(JSContext* cx, f64 y, f64 m, f64 d, IsoDate* out) {
    if (!(fabs(y) <= 999999 && m >= 1 && m <= 12 && d >= 1 && d <= iso_month_len((i64)y, (int)m)))
        return jerr_range(cx, "Invalid date"), false;
    *out = (IsoDate){(i32)y, (i32)m, (i32)d};
    return true;
}

/**
 * Whether t uses calendar c; false with a RangeError pending.
 * @param cx (JSContext*)
 * @param t (const Temporal*)
 * @param c (Cal)
 * @return (bool)
 */
static bool cal_same(JSContext* cx, const Temporal* t, Cal c) {
    return t->cal == c
               ? true
               : (jerr_range(cx, "Calendars differ: %s and %s", cal_ids[t->cal], cal_ids[c]),
                  false);
}

/**
 * Implement valueOf, which always throws; magic is the kind.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue value_of(JSCall* c) {
    return jerr_type(c->cx, "Use Temporal.%s.%s to compare", class_names[c->magic],
                     c->magic == TK_MONTHDAY ? "prototype.equals()" : "compare()");
}

/**
 * Implement toLocaleString; magic is the kind.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue to_locale(JSCall* c) {
    return tm_this(c, (TemporalKind)c->magic, "toLocaleString")
               ? dtf_format_temporal(c->cx, c->this_val, ARG(0), ARG(1))
               : JS_EXCEPTION;
}

/**
 * Read a duration to add, its days counted as time; false with an error pending.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param subtract (bool)
 * @param d (InDur*)
 * @return (bool)
 */
static bool date_dur(JSContext* cx, JSValue v, bool subtract, InDur* d) {
    Duration u;
    if (!temporal_to_duration(cx, v, &u))
        return false;
    if (subtract)
        u = dur_negate(u);
    *d = dur_internal_24h(&u);
    return true;
}

#define PROTO(slot) JSValue proto = TRY(jo_create_from_ctor(cx, c->new_target, slot))
#define MAKE(kind, cal, date, time) tm_new(cx, kind, cal, (IsoDT){date, time}, JS_UNDEFINED)
#define MIDNIGHT ((IsoTime){0})

/**
 * Implement the Temporal.PlainDate constructor.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue pd_ctor(JSCall* c) {
    JSContext* cx = c->cx;
    f64 y, m, d;
    Cal cal;
    IsoDate i;
    if (!tm_int(cx, ARG(0), NAN, &y) || !tm_int(cx, ARG(1), NAN, &m) ||
        !tm_int(cx, ARG(2), NAN, &d) || !tm_calendar_arg(cx, ARG(3), &cal) ||
        !date_args(cx, y, m, d, &i))
        return JS_EXCEPTION;
    PROTO(I_TemporalPlainDatePrototype);
    return tm_new(cx, TK_DATE, cal, (IsoDT){i, MIDNIGHT}, proto);
}

/**
 * Implement Temporal.PlainDate.from.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue pd_from(JSCall* c) {
    JSContext* cx = c->cx;
    IsoDate d;
    Cal cal;
    return to_date(cx, ARG(0), ARG(1), &d, &cal) ? MAKE(TK_DATE, cal, d, MIDNIGHT) : JS_EXCEPTION;
}

/**
 * Implement Temporal.PlainDate.compare.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue pd_compare(JSCall* c) {
    IsoDate a, b;
    Cal cal;
    return to_date(c->cx, ARG(0), JS_UNDEFINED, &a, &cal) &&
                   to_date(c->cx, ARG(1), JS_UNDEFINED, &b, &cal)
               ? js_int(date_cmp(a, b))
               : JS_EXCEPTION;
}

/**
 * Implement Temporal.PlainDate.prototype.toPlainYearMonth.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue pd_to_year_month(JSCall* c) {
    THIS(TK_DATE, "toPlainYearMonth");
    Fields f;
    IsoDate d;
    fields_of_date((Cal)t->cal, t->dt.d, F_YEAR | F_CODE, &f);
    return fields_year_month(cx, (Cal)t->cal, &f, OV_CONSTRAIN, &d)
               ? MAKE(TK_YEARMONTH, (Cal)t->cal, d, MIDNIGHT)
               : JS_EXCEPTION;
}

/**
 * Implement Temporal.PlainDate.prototype.toPlainMonthDay.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue pd_to_month_day(JSCall* c) {
    THIS(TK_DATE, "toPlainMonthDay");
    Fields f;
    IsoDate d;
    fields_of_date((Cal)t->cal, t->dt.d, F_CODE | F_DAY, &f);
    return fields_month_day(cx, (Cal)t->cal, &f, OV_CONSTRAIN, &d)
               ? MAKE(TK_MONTHDAY, (Cal)t->cal, d, MIDNIGHT)
               : JS_EXCEPTION;
}

/**
 * Implement add and subtract of Temporal.PlainDate.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue pd_add(JSCall* c) {
    THIS(TK_DATE, c->magic ? "subtract" : "add");
    InDur d;
    IsoDate r;
    int ov;
    if (!date_dur(cx, ARG(0), c->magic, &d) || (ov = opt_overflow(cx, ARG(1))) == -2)
        return JS_EXCEPTION;
    d.date.d = (i64)(d.time / NS_DAY);
    return cal_add(cx, (Cal)t->cal, t->dt.d, d.date, ov, &r)
               ? MAKE(TK_DATE, (Cal)t->cal, r, MIDNIGHT)
               : JS_EXCEPTION;
}

/**
 * Merge the argument of a `with` method into the fields of t; false with an error pending.
 * @param c (JSCall*)
 * @param t (const Temporal*)
 * @param want (unsigned)
 * @param f (Fields*)
 * @param ov (int*)
 * @return (bool)
 */
static bool with_fields(JSCall* c, const Temporal* t, unsigned want, Fields* f, int* ov) {
    Fields n;
    JSContext* cx = c->cx;
    if (!reject_temporal_like(cx, ARG(0)) ||
        !fields_read(cx, (Cal)t->cal, ARG(0), want, 0, true, &n))
        return false;
    fields_of_date((Cal)t->cal, t->dt.d, want, f);
    const f64 v[] = {t->dt.t.h, t->dt.t.mi, t->dt.t.s, t->dt.t.ms, t->dt.t.us, t->dt.t.ns};
    memcpy(f->time, v, sizeof v);
    fields_merge(f, &n);
    return (*ov = opt_overflow(cx, ARG(1))) != -2;
}

/**
 * Implement Temporal.PlainDate.prototype.with.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue pd_with(JSCall* c) {
    THIS(TK_DATE, "with");
    Fields f;
    IsoDate d;
    int ov;
    return with_fields(c, t, F_DATE, &f, &ov) && fields_date(cx, (Cal)t->cal, &f, ov, &d)
               ? MAKE(TK_DATE, (Cal)t->cal, d, MIDNIGHT)
               : JS_EXCEPTION;
}

/**
 * Implement withCalendar of PlainDate and PlainDateTime.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue with_calendar(JSCall* c) {
    THIS((TemporalKind)c->magic, "withCalendar");
    Cal cal;
    return cal_from_value(cx, ARG(0), &cal) ? MAKE((TemporalKind)c->magic, cal, t->dt.d, t->dt.t)
                                            : JS_EXCEPTION;
}

/**
 * Implement until and since of Temporal.PlainDate.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue pd_until(JSCall* c) {
    THIS(TK_DATE, c->magic ? "since" : "until");
    IsoDate o;
    Cal cal;
    DiffSettings s;
    JSValue r;
    if (!to_date(cx, ARG(0), JS_UNDEFINED, &o, &cal) || !cal_same(cx, t, cal) ||
        !diff_settings(cx, c->magic, ARG(1), true, false, 0, U_DAY, U_DAY, &s))
        return JS_EXCEPTION;
    InDur d  = {.date = cal_until(cal, t->dt.d, o, (Unit)s.largest)};
    IsoDT to = {.d = o};
    if (date_cmp(t->dt.d, o) && (s.smallest != U_DAY || s.inc != 1) &&
        !round_relative(cx, &d, dt_ns(t->dt), dt_ns(to), t->dt, NULL, cal, &s))
        return JS_EXCEPTION;
    return tm_result(cx, c->magic, d, U_DAY, &r) ? r : JS_EXCEPTION;
}

/**
 * Implement Temporal.PlainDate.prototype.equals.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue pd_equals(JSCall* c) {
    THIS(TK_DATE, "equals");
    IsoDate o;
    Cal cal;
    return to_date(cx, ARG(0), JS_UNDEFINED, &o, &cal)
               ? js_bool(!date_cmp(t->dt.d, o) && cal == t->cal)
               : JS_EXCEPTION;
}

/**
 * Implement Temporal.PlainDate.prototype.toPlainDateTime.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue pd_to_datetime(JSCall* c) {
    THIS(TK_DATE, "toPlainDateTime");
    IsoTime k;
    return to_time_or_midnight(cx, ARG(0), &k) ? MAKE(TK_DATETIME, (Cal)t->cal, t->dt.d, k)
                                               : JS_EXCEPTION;
}

/**
 * Implement Temporal.PlainDate.prototype.toZonedDateTime.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue pd_to_zoned(JSCall* c) {
    THIS(TK_DATE, "toZonedDateTime");
    JSValue item = ARG(0), time = JS_UNDEFINED;
    const TimeZone* tz;
    i128 ns;
    if (v_obj(item) && temporal_kind(item) != TK_ZONED) {
        JSValue z = TRY(js_get(cx, item, S("timeZone")));
        if (js_is_undefined(z))
            z = item;
        if (!(tz = zone_from_value(cx, z)))
            return JS_EXCEPTION;
        if (z != item)
            time = TRY(js_get(cx, item, S("plainTime")));
    } else if (!(tz = zone_from_value(cx, item)))
        return JS_EXCEPTION;
    if (js_is_undefined(time)) {
        if (!zone_start_of_day(cx, tz, t->dt.d, &ns))
            return JS_EXCEPTION;
    } else {
        IsoDT dt = {.d = t->dt.d};
        if (!to_time(cx, time, JS_UNDEFINED, &dt.t))
            return JS_EXCEPTION;
        if (!dt_ok(dt))
            return jerr_range(cx, "Date and time are outside of the supported range");
        if (!zone_epoch(cx, tz, dt, DIS_COMPATIBLE, &ns))
            return JS_EXCEPTION;
    }
    return tm_zoned(cx, ns, tz, (Cal)t->cal, JS_UNDEFINED);
}

/**
 * Implement toString and toJSON of Temporal.PlainDate.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue pd_to_string(JSCall* c) {
    THIS(TK_DATE, c->magic ? "toJSON" : "toString");
    int show = 0;
    if (!c->magic && (show = opt_calendar_name(cx, TRY(iopt_object(cx, ARG(0))))) == -2)
        return JS_EXCEPTION;
    Buf b = {0};
    out_date(&b, t->dt.d);
    out_calendar(&b, (Cal)t->cal, show);
    return out_string(cx, &b);
}

/**
 * Implement the Temporal.PlainTime constructor.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue pt_ctor(JSCall* c) {
    JSContext* cx = c->cx;
    f64 v[6];
    IsoTime k;
    for (int i = 0; i < 6; i++)
        if (!tm_int(cx, ARG(i), 0, &v[i]))
            return JS_EXCEPTION;
    if (!time_regulate(cx, v, OV_REJECT, &k))
        return JS_EXCEPTION;
    PROTO(I_TemporalPlainTimePrototype);
    return tm_new(cx, TK_TIME, CAL_ISO, (IsoDT){.t = k}, proto);
}

#define NEW_TIME(k) tm_new(cx, TK_TIME, CAL_ISO, (IsoDT){.t = (k)}, JS_UNDEFINED)

/**
 * Implement Temporal.PlainTime.from.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue pt_from(JSCall* c) {
    JSContext* cx = c->cx;
    IsoTime k;
    return to_time(cx, ARG(0), ARG(1), &k) ? NEW_TIME(k) : JS_EXCEPTION;
}

/**
 * Implement Temporal.PlainTime.compare.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue pt_compare(JSCall* c) {
    IsoTime a, b;
    return to_time(c->cx, ARG(0), JS_UNDEFINED, &a) && to_time(c->cx, ARG(1), JS_UNDEFINED, &b)
               ? js_int(sgn(time_ns(a) - time_ns(b)))
               : JS_EXCEPTION;
}

/**
 * Reduce nanoseconds to a time of day, 0 up to one day.
 * @param n (i128)
 * @return (i64)
 */
static i64 time_mod(i128 n) {
    i64 r = (i64)(n % NS_DAY);
    return r < 0 ? r + (i64)NS_DAY : r;
}

/**
 * Implement add and subtract (magic 1) of Temporal.PlainTime, wrapping at midnight.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue pt_add(JSCall* c) {
    THIS(TK_TIME, c->magic ? "subtract" : "add");
    InDur d;
    return date_dur(cx, ARG(0), c->magic, &d)
               ? NEW_TIME(time_from_ns(time_mod(time_ns(t->dt.t) + d.time)))
               : JS_EXCEPTION;
}

/**
 * Implement Temporal.PlainTime.prototype.with.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue pt_with(JSCall* c) {
    THIS(TK_TIME, "with");
    Fields f;
    IsoTime k;
    int ov;
    return with_fields(c, t, F_TIME, &f, &ov) && fields_time(cx, &f, ov, &k) ? NEW_TIME(k)
                                                                             : JS_EXCEPTION;
}

/**
 * Implement until and since (magic 1) of Temporal.PlainTime.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue pt_until(JSCall* c) {
    THIS(TK_TIME, c->magic ? "since" : "until");
    IsoTime o;
    DiffSettings s;
    JSValue r;
    if (!to_time(cx, ARG(0), JS_UNDEFINED, &o) ||
        !diff_settings(cx, c->magic, ARG(1), false, true, 0, U_NS, U_HOUR, &s))
        return JS_EXCEPTION;
    InDur d = {.time = round_to(time_ns(o) - time_ns(t->dt.t), (i128)s.inc * unit_ns[s.smallest],
                                s.mode, false)};
    return tm_result(cx, c->magic, d, s.largest, &r) ? r : JS_EXCEPTION;
}

/**
 * Implement Temporal.PlainTime.prototype.round.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue pt_round(JSCall* c) {
    THIS(TK_TIME, "round");
    i64 inc;
    int unit, mode;
    return tm_round_options(cx, ARG(0), false, &inc, &unit, &mode)
               ? NEW_TIME(dt_round(t->dt, (i128)inc * unit_ns[unit], mode).t)
               : JS_EXCEPTION;
}

/**
 * Implement Temporal.PlainTime.prototype.equals.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue pt_equals(JSCall* c) {
    THIS(TK_TIME, "equals");
    IsoTime o;
    return to_time(cx, ARG(0), JS_UNDEFINED, &o) ? js_bool(time_ns(t->dt.t) == time_ns(o))
                                                 : JS_EXCEPTION;
}

/**
 * Implement toString and toJSON (magic 1) of Temporal.PlainTime.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue pt_to_string(JSCall* c) {
    THIS(TK_TIME, c->magic ? "toJSON" : "toString");
    Precision p = {.digits = -1, .inc = 1};
    if (!c->magic && !tm_precision(cx, ARG(0), TK_TIME, &p))
        return JS_EXCEPTION;
    Buf b = {0};
    out_time(&b, dt_round(t->dt, p.inc, p.mode).t, p.digits);
    return out_string(cx, &b);
}

/**
 * Implement the Temporal.PlainDateTime constructor.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue dt_ctor(JSCall* c) {
    JSContext* cx = c->cx;
    f64 v[9];
    Cal cal;
    IsoDT dt;
    for (int i = 0; i < 9; i++)
        if (!tm_int(cx, ARG(i), i < 3 ? NAN : 0, &v[i]))
            return JS_EXCEPTION;
    if (!tm_calendar_arg(cx, ARG(9), &cal) || !date_args(cx, v[0], v[1], v[2], &dt.d) ||
        !time_regulate(cx, v + 3, OV_REJECT, &dt.t))
        return JS_EXCEPTION;
    PROTO(I_TemporalPlainDateTimePrototype);
    return tm_new(cx, TK_DATETIME, cal, dt, proto);
}

#define NEW_DT(cal, dt) tm_new(cx, TK_DATETIME, (Cal)(cal), dt, JS_UNDEFINED)

/**
 * Implement Temporal.PlainDateTime.from.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue dt_from(JSCall* c) {
    JSContext* cx = c->cx;
    IsoDT dt;
    Cal cal;
    return to_datetime(cx, ARG(0), ARG(1), &dt, &cal) ? NEW_DT(cal, dt) : JS_EXCEPTION;
}

/**
 * Convert the other operand to a date and time within the limits; false on an error.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param dt (IsoDT*)
 * @param cal (Cal*)
 * @return (bool)
 */
static bool dt_other(JSContext* cx, JSValue v, IsoDT* dt, Cal* cal) {
    return to_datetime(cx, v, JS_UNDEFINED, dt, cal) &&
           (dt_ok(*dt) ||
            (jerr_range(cx, "Date and time are outside of the supported range"), false));
}

/**
 * Implement Temporal.PlainDateTime.compare.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue dt_compare(JSCall* c) {
    IsoDT a, b;
    Cal cal;
    return dt_other(c->cx, ARG(0), &a, &cal) && dt_other(c->cx, ARG(1), &b, &cal)
               ? js_int(sgn(dt_ns(a) - dt_ns(b)))
               : JS_EXCEPTION;
}

/**
 * Implement Temporal.PlainDateTime.prototype.with.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue dt_with(JSCall* c) {
    THIS(TK_DATETIME, "with");
    Fields f;
    IsoDT r;
    int ov;
    return with_fields(c, t, F_DATE | F_TIME, &f, &ov) &&
                   fields_date(cx, (Cal)t->cal, &f, ov, &r.d) && fields_time(cx, &f, ov, &r.t)
               ? NEW_DT(t->cal, r)
               : JS_EXCEPTION;
}

/**
 * Implement Temporal.PlainDateTime.prototype.withPlainTime.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue dt_with_time(JSCall* c) {
    THIS(TK_DATETIME, "withPlainTime");
    IsoDT r = t->dt;
    return to_time_or_midnight(cx, ARG(0), &r.t) ? NEW_DT(t->cal, r) : JS_EXCEPTION;
}

/**
 * Implement add and subtract (magic 1) of Temporal.PlainDateTime.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue dt_add(JSCall* c) {
    THIS(TK_DATETIME, c->magic ? "subtract" : "add");
    InDur d;
    int ov;
    IsoDT r;
    if (!date_dur(cx, ARG(0), c->magic, &d) || (ov = opt_overflow(cx, ARG(1))) == -2)
        return JS_EXCEPTION;
    i128 n   = time_ns(t->dt.t) + d.time;
    r.t      = time_from_ns(time_mod(n));
    d.date.d = (i64)((n - time_ns(r.t)) / NS_DAY);
    return cal_add(cx, (Cal)t->cal, t->dt.d, d.date, ov, &r.d) ? NEW_DT(t->cal, r) : JS_EXCEPTION;
}

/**
 * Implement until and since (magic 1) of Temporal.PlainDateTime.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue dt_until(JSCall* c) {
    THIS(TK_DATETIME, c->magic ? "since" : "until");
    IsoDT o;
    Cal cal;
    DiffSettings s;
    InDur d;
    JSValue r;
    if (!dt_other(cx, ARG(0), &o, &cal) || !cal_same(cx, t, cal) ||
        !diff_settings(cx, c->magic, ARG(1), true, true, 0, U_NS, U_DAY, &s) ||
        !diff_plain(cx, t->dt, o, cal, &s, &d))
        return JS_EXCEPTION;
    return tm_result(cx, c->magic, d, s.largest, &r) ? r : JS_EXCEPTION;
}

/**
 * Implement Temporal.PlainDateTime.prototype.round.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue dt_round_method(JSCall* c) {
    THIS(TK_DATETIME, "round");
    i64 inc;
    int unit, mode;
    return tm_round_options(cx, ARG(0), true, &inc, &unit, &mode)
               ? NEW_DT(t->cal, dt_round(t->dt, (i128)inc * unit_ns[unit], mode))
               : JS_EXCEPTION;
}

/**
 * Implement Temporal.PlainDateTime.prototype.equals.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue dt_equals(JSCall* c) {
    THIS(TK_DATETIME, "equals");
    IsoDT o;
    Cal cal;
    return dt_other(cx, ARG(0), &o, &cal) ? js_bool(dt_ns(t->dt) == dt_ns(o) && cal == t->cal)
                                          : JS_EXCEPTION;
}

/**
 * Implement toString and toJSON (magic 1) of Temporal.PlainDateTime.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue dt_to_string(JSCall* c) {
    THIS(TK_DATETIME, c->magic ? "toJSON" : "toString");
    Precision p = {.digits = -1, .inc = 1};
    if (!c->magic && !tm_precision(cx, ARG(0), TK_DATETIME, &p))
        return JS_EXCEPTION;
    IsoDT r = dt_round(t->dt, p.inc, p.mode);
    if (!dt_ok(r))
        return jerr_range(cx, "Date and time are outside of the supported range");
    Buf b = {0};
    out_date(&b, r.d);
    buf_printf(&b, "T");
    out_time(&b, r.t, p.digits);
    out_calendar(&b, (Cal)t->cal, p.calendar);
    return out_string(cx, &b);
}

/**
 * Implement Temporal.PlainDateTime.prototype.toZonedDateTime.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue dt_to_zoned(JSCall* c) {
    THIS(TK_DATETIME, "toZonedDateTime");
    const TimeZone* tz = zone_from_value(cx, ARG(0));
    int how;
    i128 ns;
    if (!tz || (how = opt_disambiguation(cx, TRY(iopt_object(cx, ARG(1))))) == -2 ||
        !zone_epoch(cx, tz, t->dt, how, &ns))
        return JS_EXCEPTION;
    return tm_zoned(cx, ns, tz, (Cal)t->cal, JS_UNDEFINED);
}

/**
 * Implement Temporal.PlainDateTime.prototype.toPlainDate.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue dt_to_date(JSCall* c) {
    THIS(TK_DATETIME, "toPlainDate");
    return MAKE(TK_DATE, (Cal)t->cal, t->dt.d, MIDNIGHT);
}

/**
 * Implement Temporal.PlainDateTime.prototype.toPlainTime.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue dt_to_time(JSCall* c) {
    THIS(TK_DATETIME, "toPlainTime");
    return NEW_TIME(t->dt.t);
}

/**
 * Implement the Temporal.PlainYearMonth constructor.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue ym_ctor(JSCall* c) {
    JSContext* cx = c->cx;
    f64 y, m, d;
    Cal cal;
    IsoDate i;
    if (!tm_int(cx, ARG(0), NAN, &y) || !tm_int(cx, ARG(1), NAN, &m) ||
        !tm_calendar_arg(cx, ARG(2), &cal) || !tm_int(cx, ARG(3), 1, &d) ||
        !date_args(cx, y, m, d, &i))
        return JS_EXCEPTION;
    PROTO(I_TemporalPlainYearMonthPrototype);
    return tm_new(cx, TK_YEARMONTH, cal, (IsoDT){i, MIDNIGHT}, proto);
}

/**
 * Convert the other operand to a year and month within the limits; false on an error.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param o (JSValue)
 * @param d (IsoDate*)
 * @param cal (Cal*)
 * @return (bool)
 */
static bool ym_other(JSContext* cx, JSValue v, JSValue o, IsoDate* d, Cal* cal) {
    return to_year_month(cx, v, o, d, cal) &&
           tm_new(cx, TK_YEARMONTH, *cal, (IsoDT){.d = *d}, JS_UNDEFINED) != JS_EXCEPTION;
}

/**
 * Implement Temporal.PlainYearMonth.from.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue ym_from(JSCall* c) {
    JSContext* cx = c->cx;
    IsoDate d;
    Cal cal;
    return to_year_month(cx, ARG(0), ARG(1), &d, &cal) ? MAKE(TK_YEARMONTH, cal, d, MIDNIGHT)
                                                       : JS_EXCEPTION;
}

/**
 * Implement Temporal.PlainYearMonth.compare.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue ym_compare(JSCall* c) {
    IsoDate a, b;
    Cal cal;
    return ym_other(c->cx, ARG(0), JS_UNDEFINED, &a, &cal) &&
                   ym_other(c->cx, ARG(1), JS_UNDEFINED, &b, &cal)
               ? js_int(date_cmp(a, b))
               : JS_EXCEPTION;
}

/**
 * Implement Temporal.PlainYearMonth.prototype.with.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue ym_with(JSCall* c) {
    THIS(TK_YEARMONTH, "with");
    Fields f;
    IsoDate d;
    int ov;
    return with_fields(c, t, F_YEAR | F_MONTH | F_CODE, &f, &ov) &&
                   fields_year_month(cx, (Cal)t->cal, &f, ov, &d)
               ? MAKE(TK_YEARMONTH, (Cal)t->cal, d, MIDNIGHT)
               : JS_EXCEPTION;
}

/**
 * First day of the calendar month that d lies in; false with a RangeError pending.
 * @param cx (JSContext*)
 * @param cal (Cal)
 * @param d (IsoDate)
 * @param out (IsoDate*)
 * @return (bool)
 */
static bool first_of_month(JSContext* cx, Cal cal, IsoDate d, IsoDate* out) {
    Fields f;
    fields_of_date(cal, d, F_YEAR | F_CODE, &f);
    f.has |= F_DAY;
    f.day = 1;
    return fields_date(cx, cal, &f, OV_CONSTRAIN, out);
}

/**
 * Implement add and subtract (magic 1) of Temporal.PlainYearMonth.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue ym_add(JSCall* c) {
    THIS(TK_YEARMONTH, c->magic ? "subtract" : "add");
    Duration u;
    int ov;
    IsoDate d, r;
    if (!temporal_to_duration(cx, ARG(0), &u) || (ov = opt_overflow(cx, ARG(1))) == -2)
        return JS_EXCEPTION;
    for (int i = U_WEEK; i < 10; i++)
        if (u.v[i] != 0)
            return jerr_range(cx,
                              "Only years and months can be added to a Temporal.PlainYearMonth");
    if (c->magic)
        u = dur_negate(u);
    if (!first_of_month(cx, (Cal)t->cal, t->dt.d, &d) ||
        !cal_add(cx, (Cal)t->cal, d, dur_internal(&u).date, ov, &r))
        return JS_EXCEPTION;
    return MAKE(TK_YEARMONTH, (Cal)t->cal, r, MIDNIGHT);
}

/**
 * Implement until and since (magic 1) of Temporal.PlainYearMonth.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue ym_until(JSCall* c) {
    THIS(TK_YEARMONTH, c->magic ? "since" : "until");
    IsoDate o;
    Cal cal;
    DiffSettings s;
    IsoDT a = {0}, b = {0};
    InDur d = {0};
    JSValue r;
    if (!ym_other(cx, ARG(0), JS_UNDEFINED, &o, &cal) || !cal_same(cx, t, cal) ||
        !diff_settings(cx, c->magic, ARG(1), true, false, 1u << U_WEEK | 1u << U_DAY, U_MONTH,
                       U_YEAR, &s))
        return JS_EXCEPTION;
    if (date_cmp(t->dt.d, o)) {
        if (!first_of_month(cx, cal, t->dt.d, &a.d) || !first_of_month(cx, cal, o, &b.d))
            return JS_EXCEPTION;
        d.date   = cal_until(cal, a.d, b.d, (Unit)s.largest);
        d.date.w = d.date.d = 0;
        if ((s.smallest != U_MONTH || s.inc != 1) &&
            !round_relative(cx, &d, dt_ns(a), dt_ns(b), a, NULL, cal, &s))
            return JS_EXCEPTION;
    }
    return tm_result(cx, c->magic, d, U_DAY, &r) ? r : JS_EXCEPTION;
}

/**
 * Implement Temporal.PlainYearMonth.prototype.equals.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue ym_equals(JSCall* c) {
    THIS(TK_YEARMONTH, "equals");
    IsoDate o;
    Cal cal;
    return ym_other(cx, ARG(0), JS_UNDEFINED, &o, &cal)
               ? js_bool(!date_cmp(t->dt.d, o) && cal == t->cal)
               : JS_EXCEPTION;
}

/**
 * Implement toString and toJSON of PlainYearMonth and PlainMonthDay.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue short_string(JSCall* c) {
    TemporalKind k = (TemporalKind)(c->magic & 15);
    THIS(k, c->magic & 16 ? "toJSON" : "toString");
    int show = 0;
    if (!(c->magic & 16) && (show = opt_calendar_name(cx, TRY(iopt_object(cx, ARG(0))))) == -2)
        return JS_EXCEPTION;
    Buf b = {0};
    out_date(&b, t->dt.d);
    if (show != 1 && show != 3 && t->cal == CAL_ISO) {
        if (k == TK_YEARMONTH)
            b.n -= 3;
        else {
            memmove(b.p, b.p + b.n - 5, 5);
            b.n = 5;
        }
    }
    out_calendar(&b, (Cal)t->cal, show);
    return out_string(cx, &b);
}

/**
 * Implement toPlainDate of PlainYearMonth and PlainMonthDay.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue ym_to_date(JSCall* c) {
    TemporalKind k = (TemporalKind)c->magic;
    THIS(k, "toPlainDate");
    bool ym = k == TK_YEARMONTH;
    Fields f, n;
    IsoDate d;
    if (!v_obj(ARG(0)))
        return jerr_type(cx, "Argument must be an object");
    fields_of_date((Cal)t->cal, t->dt.d, ym ? F_YEAR | F_CODE : F_CODE | F_DAY, &f);
    if (!fields_read(cx, (Cal)t->cal, ARG(0), ym ? F_DAY : F_YEAR, 0, false, &n))
        return JS_EXCEPTION;
    fields_merge(&f, &n);
    return fields_date(cx, (Cal)t->cal, &f, OV_CONSTRAIN, &d)
               ? MAKE(TK_DATE, (Cal)t->cal, d, MIDNIGHT)
               : JS_EXCEPTION;
}

/**
 * Implement the Temporal.PlainMonthDay constructor.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue md_ctor(JSCall* c) {
    JSContext* cx = c->cx;
    f64 y, m, d;
    Cal cal;
    IsoDate i;
    if (!tm_int(cx, ARG(0), NAN, &m) || !tm_int(cx, ARG(1), NAN, &d) ||
        !tm_calendar_arg(cx, ARG(2), &cal) || !tm_int(cx, ARG(3), 1972, &y) ||
        !date_args(cx, y, m, d, &i))
        return JS_EXCEPTION;
    PROTO(I_TemporalPlainMonthDayPrototype);
    return tm_new(cx, TK_MONTHDAY, cal, (IsoDT){i, MIDNIGHT}, proto);
}

/**
 * Implement Temporal.PlainMonthDay.from.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue md_from(JSCall* c) {
    JSContext* cx = c->cx;
    IsoDate d;
    Cal cal;
    return to_month_day(cx, ARG(0), ARG(1), &d, &cal) ? MAKE(TK_MONTHDAY, cal, d, MIDNIGHT)
                                                      : JS_EXCEPTION;
}

/**
 * Implement Temporal.PlainMonthDay.prototype.with.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue md_with(JSCall* c) {
    THIS(TK_MONTHDAY, "with");
    Fields f, n;
    IsoDate d;
    int ov;
    if (!reject_temporal_like(cx, ARG(0)) ||
        !fields_read(cx, (Cal)t->cal, ARG(0), F_DATE, 0, true, &n))
        return JS_EXCEPTION;
    fields_of_date((Cal)t->cal, t->dt.d, F_CODE | F_DAY, &f);
    fields_merge(&f, &n);
    if ((ov = opt_overflow(cx, ARG(1))) == -2)
        return JS_EXCEPTION;
    return fields_month_day(cx, (Cal)t->cal, &f, ov, &d)
               ? MAKE(TK_MONTHDAY, (Cal)t->cal, d, MIDNIGHT)
               : JS_EXCEPTION;
}

/**
 * Implement Temporal.PlainMonthDay.prototype.equals.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue md_equals(JSCall* c) {
    THIS(TK_MONTHDAY, "equals");
    IsoDate o;
    Cal cal;
    return to_month_day(cx, ARG(0), JS_UNDEFINED, &o, &cal)
               ? js_bool(!date_cmp(t->dt.d, o) && cal == t->cal)
               : JS_EXCEPTION;
}

/**
 * Create the five Temporal.Plain* classes.
 * @param cx (JSContext*)
 * @param ns (JSValue)
 * @return (void)
 */
void tm_plain_init(JSContext* cx, JSValue ns) {
#define COMMON(k, str, json, js)                                                                   \
    JS_METHOD("toString", str, 0, js), JS_METHOD("toJSON", str, 0, json),                          \
        JS_METHOD("toLocaleString", to_locale, 0, k), JS_METHOD("valueOf", value_of, 0, k)
#define STATICS(from, compare)                                                                     \
    {                                                                                              \
        JS_METHOD("from", from, 1, 0), JS_METHOD("compare", compare, 2, 0)                         \
    }
    static const JSPropDef pds[] = STATICS(pd_from, pd_compare),
                           pts[] = STATICS(pt_from, pt_compare),
                           dts[] = STATICS(dt_from, dt_compare),
                           yms[] = STATICS(ym_from, ym_compare),
                           mds[] = {JS_METHOD("from", md_from, 1, 0)};
    static const JSPropDef pd[]  = {JS_STRC("@@toStringTag", "Temporal.PlainDate"),
                                    DATE_GETTERS(TK_DATE),
                                    YEAR_GETTERS(TK_DATE),
                                    DAY_GETTERS(TK_DATE),
                                    COMMON(TK_DATE, pd_to_string, 1, 0),
                                    JS_METHOD("toPlainYearMonth", pd_to_year_month, 0, 0),
                                    JS_METHOD("toPlainMonthDay", pd_to_month_day, 0, 0),
                                    JS_METHOD("add", pd_add, 1, 0),
                                    JS_METHOD("subtract", pd_add, 1, 1),
                                    JS_METHOD("with", pd_with, 1, 0),
                                    JS_METHOD("withCalendar", with_calendar, 1, TK_DATE),
                                    JS_METHOD("until", pd_until, 1, 0),
                                    JS_METHOD("since", pd_until, 1, 1),
                                    JS_METHOD("equals", pd_equals, 1, 0),
                                    JS_METHOD("toPlainDateTime", pd_to_datetime, 0, 0),
                                    JS_METHOD("toZonedDateTime", pd_to_zoned, 1, 0)};
    static const JSPropDef pt[]  = {JS_STRC("@@toStringTag", "Temporal.PlainTime"),
                                    TIME_GETTERS(TK_TIME),
                                    COMMON(TK_TIME, pt_to_string, 1, 0),
                                    JS_METHOD("add", pt_add, 1, 0),
                                    JS_METHOD("subtract", pt_add, 1, 1),
                                    JS_METHOD("with", pt_with, 1, 0),
                                    JS_METHOD("until", pt_until, 1, 0),
                                    JS_METHOD("since", pt_until, 1, 1),
                                    JS_METHOD("round", pt_round, 1, 0),
                                    JS_METHOD("equals", pt_equals, 1, 0)};
    static const JSPropDef dt[]  = {JS_STRC("@@toStringTag", "Temporal.PlainDateTime"),
                                    DATE_GETTERS(TK_DATETIME),
                                    YEAR_GETTERS(TK_DATETIME),
                                    DAY_GETTERS(TK_DATETIME),
                                    TIME_GETTERS(TK_DATETIME),
                                    COMMON(TK_DATETIME, dt_to_string, 1, 0),
                                    JS_METHOD("with", dt_with, 1, 0),
                                    JS_METHOD("withPlainTime", dt_with_time, 0, 0),
                                    JS_METHOD("withCalendar", with_calendar, 1, TK_DATETIME),
                                    JS_METHOD("add", dt_add, 1, 0),
                                    JS_METHOD("subtract", dt_add, 1, 1),
                                    JS_METHOD("until", dt_until, 1, 0),
                                    JS_METHOD("since", dt_until, 1, 1),
                                    JS_METHOD("round", dt_round_method, 1, 0),
                                    JS_METHOD("equals", dt_equals, 1, 0),
                                    JS_METHOD("toZonedDateTime", dt_to_zoned, 1, 0),
                                    JS_METHOD("toPlainDate", dt_to_date, 0, 0),
                                    JS_METHOD("toPlainTime", dt_to_time, 0, 0)};
    static const JSPropDef ym[]  = {
        JS_STRC("@@toStringTag", "Temporal.PlainYearMonth"),
        DATE_GETTERS(TK_YEARMONTH),
        YEAR_GETTERS(TK_YEARMONTH),
        COMMON(TK_YEARMONTH, short_string, TK_YEARMONTH | 16, TK_YEARMONTH),
        JS_METHOD("with", ym_with, 1, 0),
        JS_METHOD("add", ym_add, 1, 0),
        JS_METHOD("subtract", ym_add, 1, 1),
        JS_METHOD("until", ym_until, 1, 0),
        JS_METHOD("since", ym_until, 1, 1),
        JS_METHOD("equals", ym_equals, 1, 0),
        JS_METHOD("toPlainDate", ym_to_date, 1, TK_YEARMONTH)};
    static const JSPropDef md[] = {JS_STRC("@@toStringTag", "Temporal.PlainMonthDay"),
                                   DATE_GETTERS(TK_MONTHDAY),
                                   JS_GETTER("day", tm_get, G(TK_MONTHDAY, G_DAY)),
                                   COMMON(TK_MONTHDAY, short_string, TK_MONTHDAY | 16, TK_MONTHDAY),
                                   JS_METHOD("with", md_with, 1, 0),
                                   JS_METHOD("equals", md_equals, 1, 0),
                                   JS_METHOD("toPlainDate", ym_to_date, 1, TK_MONTHDAY)};
#define CLASS(name, ctor, len, slot, st, pr)                                                       \
    do {                                                                                           \
        JSValue f = intl_class(cx, ns, name, ctor, len, JB_CTOR_ONLY, I_NONE, slot);               \
        JB_PROPS(cx, f, st);                                                                       \
        JB_PROPS(cx, cx->in[slot], pr);                                                            \
    } while (0)
    CLASS("PlainDate", pd_ctor, 3, I_TemporalPlainDatePrototype, pds, pd);
    CLASS("PlainTime", pt_ctor, 0, I_TemporalPlainTimePrototype, pts, pt);
    CLASS("PlainDateTime", dt_ctor, 3, I_TemporalPlainDateTimePrototype, dts, dt);
    CLASS("PlainYearMonth", ym_ctor, 2, I_TemporalPlainYearMonthPrototype, yms, ym);
    CLASS("PlainMonthDay", md_ctor, 2, I_TemporalPlainMonthDayPrototype, mds, md);
}
