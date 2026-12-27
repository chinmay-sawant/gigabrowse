#include <time.h>
#include "builtin_temporal_ops.h"
#define THIS(kind, name)                                                                           \
    Temporal* t   = tm_this(c, kind, name);                                                        \
    JSContext* cx = c->cx;                                                                         \
    UNUSED(cx);                                                                                    \
    if (!t)                                                                                        \
    return JS_EXCEPTION

/**
 * Create a BigInt from a 128-bit integer.
 * @param cx (JSContext*)
 * @param v (i128)
 * @return (JSValue)
 */
static JSValue big_from(JSContext* cx, i128 v) {
    char s[48];
    int i    = sizeof s;
    bool neg = v < 0;
    if (neg)
        v = -v;
    do
        s[--i] = (char)('0' + (int)(v % 10));
    while (v /= 10);
    JSValue r = jbig_parse(cx, s + i, sizeof s - (size_t)i, 10);
    return neg ? jbig_neg(cx, (JSBigInt*)vptr(r)) : r;
}

/**
 * Convert v to a BigInt and that to epoch nanoseconds; false with an error pending.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param ns (i128*)
 * @return (bool)
 */
static bool big_to_ns(JSContext* cx, JSValue v, i128* ns) {
    if ((v = jv_to_bigint(cx, v)) == JS_EXCEPTION)
        return false;
    if (!(fabs(jbig_to_f64((JSBigInt*)vptr(v))) <= 1e22))
        return jerr_range(cx, "Instant is outside of the supported range"), false;
    Arena a = {0};
    Str s   = js_to_str(cx, v, &a);
    *ns     = 0;
    for (size_t i = s.p[0] == '-'; i < s.n; i++)
        *ns = *ns * 10 + (s.p[i] - '0');
    if (s.p[0] == '-')
        *ns = -*ns;
    arena_free(&a);
    return instant_ok(*ns) ? true
                           : (jerr_range(cx, "Instant is outside of the supported range"), false);
}

/**
 * Milliseconds since the epoch, rounded down.
 * @param t (const Temporal*)
 * @return (f64)
 */
static f64 epoch_ms(const Temporal* t) { return (f64)(t->s * 1000 + t->ns / 1000000); }

/**
 * Implement the Temporal.Instant constructor.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue in_ctor(JSCall* c) {
    JSContext* cx = c->cx;
    i128 ns;
    return big_to_ns(cx, ARG(0), &ns)
               ? tm_instant(cx, ns,
                            TRY(jo_create_from_ctor(cx, c->new_target, I_TemporalInstantPrototype)))
               : JS_EXCEPTION;
}

/**
 * Implement Temporal.Instant.from.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue in_from(JSCall* c) {
    i128 ns;
    return to_instant(c->cx, ARG(0), &ns) ? tm_instant(c->cx, ns, JS_UNDEFINED) : JS_EXCEPTION;
}

/**
 * Implement Temporal.Instant.fromEpochMilliseconds.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue in_from_ms(JSCall* c) {
    f64 v;
    if (!jv_to_num(c->cx, ARG(0), &v))
        return JS_EXCEPTION;
    if (!(fabs(v) <= 8.64e15) || v != trunc(v))
        return jerr_range(c->cx,
                          "Epoch milliseconds must be an integer within the supported range");
    return tm_instant(c->cx, (i128)v * 1000000, JS_UNDEFINED);
}

/**
 * Implement Temporal.Instant.fromEpochNanoseconds.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue in_from_ns(JSCall* c) {
    i128 ns;
    return big_to_ns(c->cx, ARG(0), &ns) ? tm_instant(c->cx, ns, JS_UNDEFINED) : JS_EXCEPTION;
}

/**
 * Implement Temporal.Instant.compare.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue in_compare(JSCall* c) {
    i128 a, b;
    return to_instant(c->cx, ARG(0), &a) && to_instant(c->cx, ARG(1), &b) ? js_int(sgn(a - b))
                                                                          : JS_EXCEPTION;
}

/**
 * Implement epochMilliseconds and epochNanoseconds of Instant and ZonedDateTime.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue epoch_get(JSCall* c) {
    THIS((TemporalKind)(c->magic & 15), c->magic & 16 ? "epochNanoseconds" : "epochMilliseconds");
    return c->magic & 16 ? big_from(cx, t_epoch(t)) : js_number(epoch_ms(t));
}

/**
 * Implement add and subtract (magic 1) of Temporal.Instant.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue in_add(JSCall* c) {
    THIS(TK_INSTANT, c->magic ? "subtract" : "add");
    Duration d;
    i128 ns;
    if (!temporal_to_duration(cx, ARG(0), &d))
        return JS_EXCEPTION;
    if (dur_largest(&d) <= U_DAY)
        return jerr_range(cx, "Days and larger units cannot be added to a Temporal.Instant");
    if (c->magic)
        d = dur_negate(d);
    return add_instant(cx, t_epoch(t), dur_internal(&d).time, &ns)
               ? tm_instant(cx, ns, JS_UNDEFINED)
               : JS_EXCEPTION;
}

/**
 * Implement until and since (magic 1) of Temporal.Instant.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue in_until(JSCall* c) {
    THIS(TK_INSTANT, c->magic ? "since" : "until");
    i128 o;
    DiffSettings s;
    JSValue r;
    if (!to_instant(cx, ARG(0), &o) ||
        !diff_settings(cx, c->magic, ARG(1), false, true, 0, U_NS, U_SECOND, &s))
        return JS_EXCEPTION;
    InDur d = {.time = round_to(o - t_epoch(t), (i128)s.inc * unit_ns[s.smallest], s.mode, false)};
    return tm_result(cx, c->magic, d, s.largest, &r) ? r : JS_EXCEPTION;
}

/**
 * Implement Temporal.Instant.prototype.round.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue in_round(JSCall* c) {
    THIS(TK_INSTANT, "round");
    JSValue o = TRY(tm_unit_or_options(cx, ARG(0), "smallestUnit"));
    i64 inc;
    int mode, unit;
    if ((inc = opt_increment(cx, o)) == -2 ||
        (mode = opt_rounding_mode(cx, o, RM_HALF_EXPAND)) == -2 ||
        (unit = opt_unit(cx, o, "smallestUnit")) == -2)
        return JS_EXCEPTION;
    if (unit == U_UNSET)
        return jerr_range(cx, "smallestUnit is required");
    if (!unit_check(cx, "smallestUnit", unit, false, true, false) ||
        !increment_check(cx, inc, (i64)NS_DAY / unit_ns[unit], true))
        return JS_EXCEPTION;
    return tm_instant(cx, round_to(t_epoch(t), (i128)inc * unit_ns[unit], mode, true),
                      JS_UNDEFINED);
}

/**
 * Implement Temporal.Instant.prototype.equals.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue in_equals(JSCall* c) {
    THIS(TK_INSTANT, "equals");
    i128 o;
    return to_instant(cx, ARG(0), &o) ? js_bool(o == t_epoch(t)) : JS_EXCEPTION;
}

/**
 * Append an offset rounded to minutes, as ISO strings show it.
 * @param b (Buf*)
 * @param ns (i64)
 * @return (void)
 */
static void put_offset(Buf* b, i64 ns) {
    char s[24];
    buf_puts(b, fmt_offset(s, (i64)round_to(ns, unit_ns[U_MINUTE], RM_HALF_EXPAND, false)));
}

/**
 * Implement toString and toJSON (magic 1) of Temporal.Instant.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue in_to_string(JSCall* c) {
    THIS(TK_INSTANT, c->magic ? "toJSON" : "toString");
    Precision p        = {.digits = -1, .inc = 1, .tz = JS_UNDEFINED};
    const TimeZone* tz = NULL;
    if (!c->magic && !tm_precision(cx, ARG(0), TK_INSTANT, &p))
        return JS_EXCEPTION;
    if (!js_is_undefined(p.tz) && !(tz = zone_from_value(cx, p.tz)))
        return JS_EXCEPTION;
    i128 ns = round_to(t_epoch(t), p.inc, p.mode, true);
    if (!instant_ok(ns))
        return jerr_range(cx, "Instant is outside of the supported range");
    IsoDT dt = zone_dt(tz ? tz : tz_utc(), ns);
    Buf b    = {0};
    out_date(&b, dt.d);
    buf_printf(&b, "T");
    out_time(&b, dt.t, p.digits);
    if (tz)
        put_offset(&b, zone_offset_ns(tz, ns));
    else
        buf_printf(&b, "Z");
    return out_string(cx, &b);
}

/**
 * Implement toLocaleString of Instant and ZonedDateTime; magic is the kind.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue to_locale(JSCall* c) {
    return tm_this(c, (TemporalKind)c->magic, "toLocaleString")
               ? dtf_format_temporal(c->cx, c->this_val, ARG(0), ARG(1))
               : JS_EXCEPTION;
}

/**
 * Implement valueOf, which always throws; magic is the kind.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue value_of(JSCall* c) {
    return jerr_type(c->cx, "Use Temporal.%s.compare() to compare",
                     c->magic == TK_INSTANT ? "Instant" : "ZonedDateTime");
}

/**
 * Implement Temporal.Instant.prototype.toZonedDateTimeISO.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue in_to_zoned(JSCall* c) {
    THIS(TK_INSTANT, "toZonedDateTimeISO");
    const TimeZone* tz = zone_from_value(cx, ARG(0));
    return tz ? tm_zoned(cx, t_epoch(t), tz, CAL_ISO, JS_UNDEFINED) : JS_EXCEPTION;
}

#define NEW_ZONED(ns, tz, cal) tm_zoned(cx, ns, tz, (Cal)(cal), JS_UNDEFINED)

/**
 * Implement the Temporal.ZonedDateTime constructor.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue zd_ctor(JSCall* c) {
    JSContext* cx = c->cx;
    i128 ns;
    Cal cal;
    const TimeZone* tz;
    if (!big_to_ns(cx, ARG(0), &ns))
        return JS_EXCEPTION;
    if (!v_str(ARG(1)))
        return jerr_type(cx, "Time zone must be a string");
    Arena a = {0};
    bool ok = zone_from_annotation(cx, js_to_str(cx, ARG(1), &a), &tz);
    arena_free(&a);
    if (!ok || !tm_calendar_arg(cx, ARG(2), &cal))
        return JS_EXCEPTION;
    return tm_zoned(cx, ns, tz, cal,
                    TRY(jo_create_from_ctor(cx, c->new_target, I_TemporalZonedDateTimePrototype)));
}

/**
 * Implement Temporal.ZonedDateTime.from.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue zd_from(JSCall* c) {
    JSContext* cx = c->cx;
    i128 ns;
    const TimeZone* tz;
    Cal cal;
    return to_zoned(cx, ARG(0), ARG(1), &ns, &tz, &cal) ? NEW_ZONED(ns, tz, cal) : JS_EXCEPTION;
}

/**
 * Implement Temporal.ZonedDateTime.compare.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue zd_compare(JSCall* c) {
    i128 a, b;
    const TimeZone* tz;
    Cal cal;
    return to_zoned(c->cx, ARG(0), JS_UNDEFINED, &a, &tz, &cal) &&
                   to_zoned(c->cx, ARG(1), JS_UNDEFINED, &b, &tz, &cal)
               ? js_int(sgn(a - b))
               : JS_EXCEPTION;
}

/**
 * Implement the ZonedDateTime getters about its time zone.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue zd_get(JSCall* c) {
    static const char* const names[] = {"timeZoneId", "hoursInDay", "offsetNanoseconds", "offset"};
    THIS(TK_ZONED, names[c->magic]);
    i128 from, to;
    char buf[24];
    if (!c->magic)
        return js_string(cx, tz_id(t->tz));
    i64 offset = zone_offset_ns(t->tz, t_epoch(t));
    if (c->magic == 2)
        return js_number((f64)offset);
    if (c->magic == 3)
        return js_string(cx, fmt_offset(buf, offset));
    IsoDate d = zone_dt(t->tz, t_epoch(t)).d;
    if (!zone_start_of_day(cx, t->tz, d, &from) ||
        !zone_start_of_day(cx, t->tz, date_add_days(d, 1), &to))
        return JS_EXCEPTION;
    return js_number(ratio(to - from, unit_ns[U_HOUR]));
}

/**
 * Implement Temporal.ZonedDateTime.prototype.with.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue zd_with(JSCall* c) {
    THIS(TK_ZONED, "with");
    Fields f, n;
    IsoDT dt = zone_dt(t->tz, t_epoch(t));
    int how, ofs, ov;
    i128 ns;
    if (!reject_temporal_like(cx, ARG(0)) ||
        !fields_read(cx, (Cal)t->cal, ARG(0), F_DATE | F_TIME | F_OFFSET, 0, true, &n))
        return JS_EXCEPTION;
    fields_of_date((Cal)t->cal, dt.d, F_DATE, &f);
    const f64 v[] = {dt.t.h, dt.t.mi, dt.t.s, dt.t.ms, dt.t.us, dt.t.ns};
    memcpy(f.time, v, sizeof v);
    f.offset = zone_offset_ns(t->tz, t_epoch(t));
    fields_merge(&f, &n);
    JSValue o = TRY(iopt_object(cx, ARG(1)));
    if ((how = opt_disambiguation(cx, o)) == -2 || (ofs = opt_offset(cx, o, OFS_PREFER)) == -2 ||
        (ov = opt_overflow(cx, o)) == -2)
        return JS_EXCEPTION;
    if (!fields_date(cx, (Cal)t->cal, &f, ov, &dt.d) || !fields_time(cx, &f, ov, &dt.t) ||
        !zone_interpret(cx, dt.d, &dt.t, OB_OPTION, f.offset, t->tz, how, ofs, false, &ns))
        return JS_EXCEPTION;
    return NEW_ZONED(ns, t->tz, t->cal);
}

/**
 * Implement Temporal.ZonedDateTime.prototype.withPlainTime.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue zd_with_time(JSCall* c) {
    THIS(TK_ZONED, "withPlainTime");
    IsoDT dt = zone_dt(t->tz, t_epoch(t));
    i128 ns;
    if (js_is_undefined(ARG(0)) ? !zone_start_of_day(cx, t->tz, dt.d, &ns)
                                : !to_time(cx, ARG(0), JS_UNDEFINED, &dt.t) ||
                                      !zone_epoch(cx, t->tz, dt, DIS_COMPATIBLE, &ns))
        return JS_EXCEPTION;
    return NEW_ZONED(ns, t->tz, t->cal);
}

/**
 * Implement Temporal.ZonedDateTime.prototype.withTimeZone.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue zd_with_zone(JSCall* c) {
    THIS(TK_ZONED, "withTimeZone");
    const TimeZone* tz = zone_from_value(cx, ARG(0));
    return tz ? NEW_ZONED(t_epoch(t), tz, t->cal) : JS_EXCEPTION;
}

/**
 * Implement Temporal.ZonedDateTime.prototype.withCalendar.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue zd_with_calendar(JSCall* c) {
    THIS(TK_ZONED, "withCalendar");
    Cal cal;
    return cal_from_value(cx, ARG(0), &cal) ? NEW_ZONED(t_epoch(t), t->tz, cal) : JS_EXCEPTION;
}

/**
 * Implement add and subtract (magic 1) of Temporal.ZonedDateTime.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue zd_add(JSCall* c) {
    THIS(TK_ZONED, c->magic ? "subtract" : "add");
    Duration d;
    int ov;
    i128 ns;
    if (!temporal_to_duration(cx, ARG(0), &d) || (ov = opt_overflow(cx, ARG(1))) == -2)
        return JS_EXCEPTION;
    if (c->magic)
        d = dur_negate(d);
    return add_zoned(cx, t_epoch(t), t->tz, (Cal)t->cal, dur_internal(&d), ov, &ns)
               ? NEW_ZONED(ns, t->tz, t->cal)
               : JS_EXCEPTION;
}

/**
 * Implement until and since (magic 1) of Temporal.ZonedDateTime.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue zd_until(JSCall* c) {
    THIS(TK_ZONED, c->magic ? "since" : "until");
    i128 o;
    const TimeZone* tz;
    Cal cal;
    DiffSettings s;
    InDur d;
    JSValue r;
    if (!to_zoned(cx, ARG(0), JS_UNDEFINED, &o, &tz, &cal))
        return JS_EXCEPTION;
    if (cal != t->cal)
        return jerr_range(cx, "Calendars differ: %s and %s", cal_ids[t->cal], cal_ids[cal]);
    if (!diff_settings(cx, c->magic, ARG(1), true, true, 0, U_NS, U_HOUR, &s))
        return JS_EXCEPTION;
    if (s.largest <= U_DAY && !zone_equal(t->tz, tz))
        return jerr_range(cx, "Time zones must be the same when largestUnit is a day or larger");
    if (!diff_zoned(cx, t_epoch(t), o, t->tz, cal, &s, &d))
        return JS_EXCEPTION;
    return tm_result(cx, c->magic, d, MAX(s.largest, U_HOUR), &r) ? r : JS_EXCEPTION;
}

/**
 * Implement Temporal.ZonedDateTime.prototype.round.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue zd_round(JSCall* c) {
    THIS(TK_ZONED, "round");
    i64 inc;
    int unit, mode;
    i128 ns = t_epoch(t), from, to;
    if (!tm_round_options(cx, ARG(0), true, &inc, &unit, &mode))
        return JS_EXCEPTION;
    if (unit == U_NS && inc == 1)
        return NEW_ZONED(ns, t->tz, t->cal);
    IsoDT dt = zone_dt(t->tz, ns);
    if (unit == U_DAY) {
        if (!zone_start_of_day(cx, t->tz, dt.d, &from) ||
            !zone_start_of_day(cx, t->tz, date_add_days(dt.d, 1), &to))
            return JS_EXCEPTION;
        if (ns >= to)
            ns = mode == RM_FLOOR || mode == RM_TRUNC ? from : to;
        else
            ns = from + round_to(ns - from, to - from, mode, false);
        return NEW_ZONED(ns, t->tz, t->cal);
    }
    dt = dt_round(dt, (i128)inc * unit_ns[unit], mode);
    return zone_interpret(cx, dt.d, &dt.t, OB_OPTION, zone_offset_ns(t->tz, ns), t->tz,
                          DIS_COMPATIBLE, OFS_PREFER, false, &ns)
               ? NEW_ZONED(ns, t->tz, t->cal)
               : JS_EXCEPTION;
}

/**
 * Implement Temporal.ZonedDateTime.prototype.equals.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue zd_equals(JSCall* c) {
    THIS(TK_ZONED, "equals");
    i128 o;
    const TimeZone* tz;
    Cal cal;
    return to_zoned(cx, ARG(0), JS_UNDEFINED, &o, &tz, &cal)
               ? js_bool(o == t_epoch(t) && zone_equal(tz, t->tz) && cal == t->cal)
               : JS_EXCEPTION;
}

/**
 * Implement toString and toJSON (magic 1) of Temporal.ZonedDateTime.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue zd_to_string(JSCall* c) {
    THIS(TK_ZONED, c->magic ? "toJSON" : "toString");
    Precision p = {.digits = -1, .inc = 1};
    if (!c->magic && !tm_precision(cx, ARG(0), TK_ZONED, &p))
        return JS_EXCEPTION;
    i128 ns = round_to(t_epoch(t), p.inc, p.mode, true);
    if (!instant_ok(ns))
        return jerr_range(cx, "Instant is outside of the supported range");
    IsoDT dt = zone_dt(t->tz, ns);
    Buf b    = {0};
    out_date(&b, dt.d);
    buf_printf(&b, "T");
    out_time(&b, dt.t, p.digits);
    if (p.offset != 1)
        put_offset(&b, zone_offset_ns(t->tz, ns));
    if (p.zone != 1)
        buf_printf(&b, "[%s" STR_FMT "]", p.zone == 2 ? "!" : "", STR_ARG(tz_id(t->tz)));
    out_calendar(&b, (Cal)t->cal, p.calendar);
    return out_string(cx, &b);
}

/**
 * Implement Temporal.ZonedDateTime.prototype.startOfDay.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue zd_start_of_day(JSCall* c) {
    THIS(TK_ZONED, "startOfDay");
    i128 ns;
    return zone_start_of_day(cx, t->tz, zone_dt(t->tz, t_epoch(t)).d, &ns)
               ? NEW_ZONED(ns, t->tz, t->cal)
               : JS_EXCEPTION;
}

/**
 * Implement Temporal.ZonedDateTime.prototype.getTimeZoneTransition.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue zd_transition(JSCall* c) {
    THIS(TK_ZONED, "getTimeZoneTransition");
    JSValue o = TRY(tm_unit_or_options(cx, ARG(0), "direction"));
    int dir   = iopt_enum(cx, o, "direction", "next previous", "Temporal");
    if (dir == -2)
        return JS_EXCEPTION;
    if (dir == -1)
        return jerr_range(cx, "direction is required");
    i64 at;
    if (!tz_transition(t->tz, t->s + (dir && t->ns), !dir, &at) ||
        !instant_ok((i128)at * 1000000000))
        return JS_NULL;
    return NEW_ZONED((i128)at * 1000000000, t->tz, t->cal);
}

/**
 * Implement toInstant, toPlainDate, toPlainTime and toPlainDateTime of ZonedDateTime.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue zd_to(JSCall* c) {
    static const char* const names[] = {[TK_INSTANT]  = "toInstant",
                                        [TK_DATE]     = "toPlainDate",
                                        [TK_TIME]     = "toPlainTime",
                                        [TK_DATETIME] = "toPlainDateTime"};
    THIS(TK_ZONED, names[c->magic]);
    if (c->magic == TK_INSTANT)
        return tm_instant(cx, t_epoch(t), JS_UNDEFINED);
    IsoDT dt = zone_dt(t->tz, t_epoch(t));
    if (c->magic == TK_DATE)
        dt.t = (IsoTime){0};
    if (c->magic == TK_TIME)
        dt.d = (IsoDate){0};
    return tm_new(cx, (TemporalKind)c->magic, c->magic == TK_TIME ? CAL_ISO : (Cal)t->cal, dt,
                  JS_UNDEFINED);
}

/**
 * Nanoseconds since the epoch by the system clock, cut to microseconds.
 * @return (i128)
 */
static i128 now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (i128)ts.tv_sec * 1000000000 + ts.tv_nsec / 1000 * 1000;
}

/**
 * Implement Temporal.Now.timeZoneId.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue now_zone(JSCall* c) { return js_string(c->cx, tz_id(tz_system())); }

/**
 * Implement Temporal.Now.instant.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue now_instant(JSCall* c) { return tm_instant(c->cx, now(), JS_UNDEFINED); }

/**
 * Implement the functions of Temporal.Now that take a time zone.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue now_get(JSCall* c) {
    JSContext* cx      = c->cx;
    const TimeZone* tz = js_is_undefined(ARG(0)) ? tz_system() : zone_from_value(cx, ARG(0));
    if (!tz)
        return JS_EXCEPTION;
    i128 ns = now();
    if (c->magic == TK_ZONED)
        return tm_zoned(cx, ns, tz, CAL_ISO, JS_UNDEFINED);
    IsoDT dt = zone_dt(tz, ns);
    if (c->magic == TK_DATE)
        dt.t = (IsoTime){0};
    if (c->magic == TK_TIME)
        dt.d = (IsoDate){0};
    return tm_new(cx, (TemporalKind)c->magic, CAL_ISO, dt, JS_UNDEFINED);
}

/**
 * Implement Date.prototype.toTemporalInstant.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue date_to_instant(JSCall* c) {
    if (!js_is_date(c->this_val))
        return jb_incompatible(c->cx, "Date.prototype.toTemporalInstant", c->this_val);
    f64 v = js_date_value(c->this_val);
    if (!(fabs(v) <= 8.64e15))
        return jerr_range(c->cx, "Invalid time value");
    return tm_instant(c->cx, (i128)v * 1000000, JS_UNDEFINED);
}

/**
 * Create the Temporal namespace with all its classes.
 * @param cx (JSContext*)
 * @return (void)
 */
void js_init_temporal(JSContext* cx) {
    static const JSPropDef ins[]  = {JS_METHOD("from", in_from, 1, 0),
                                     JS_METHOD("fromEpochMilliseconds", in_from_ms, 1, 0),
                                     JS_METHOD("fromEpochNanoseconds", in_from_ns, 1, 0),
                                     JS_METHOD("compare", in_compare, 2, 0)};
    static const JSPropDef in[]   = {JS_STRC("@@toStringTag", "Temporal.Instant"),
                                     JS_GETTER("epochMilliseconds", epoch_get, TK_INSTANT),
                                     JS_GETTER("epochNanoseconds", epoch_get, TK_INSTANT | 16),
                                     JS_METHOD("add", in_add, 1, 0),
                                     JS_METHOD("subtract", in_add, 1, 1),
                                     JS_METHOD("until", in_until, 1, 0),
                                     JS_METHOD("since", in_until, 1, 1),
                                     JS_METHOD("round", in_round, 1, 0),
                                     JS_METHOD("equals", in_equals, 1, 0),
                                     JS_METHOD("toString", in_to_string, 0, 0),
                                     JS_METHOD("toJSON", in_to_string, 0, 1),
                                     JS_METHOD("toLocaleString", to_locale, 0, TK_INSTANT),
                                     JS_METHOD("valueOf", value_of, 0, TK_INSTANT),
                                     JS_METHOD("toZonedDateTimeISO", in_to_zoned, 1, 0)};
    static const JSPropDef zds[]  = {JS_METHOD("from", zd_from, 1, 0),
                                     JS_METHOD("compare", zd_compare, 2, 0)};
    static const JSPropDef zd[]   = {JS_STRC("@@toStringTag", "Temporal.ZonedDateTime"),
                                     DATE_GETTERS(TK_ZONED),
                                     YEAR_GETTERS(TK_ZONED),
                                     DAY_GETTERS(TK_ZONED),
                                     TIME_GETTERS(TK_ZONED),
                                     JS_GETTER("timeZoneId", zd_get, 0),
                                     JS_GETTER("hoursInDay", zd_get, 1),
                                     JS_GETTER("offsetNanoseconds", zd_get, 2),
                                     JS_GETTER("offset", zd_get, 3),
                                     JS_GETTER("epochMilliseconds", epoch_get, TK_ZONED),
                                     JS_GETTER("epochNanoseconds", epoch_get, TK_ZONED | 16),
                                     JS_METHOD("with", zd_with, 1, 0),
                                     JS_METHOD("withPlainTime", zd_with_time, 0, 0),
                                     JS_METHOD("withTimeZone", zd_with_zone, 1, 0),
                                     JS_METHOD("withCalendar", zd_with_calendar, 1, 0),
                                     JS_METHOD("add", zd_add, 1, 0),
                                     JS_METHOD("subtract", zd_add, 1, 1),
                                     JS_METHOD("until", zd_until, 1, 0),
                                     JS_METHOD("since", zd_until, 1, 1),
                                     JS_METHOD("round", zd_round, 1, 0),
                                     JS_METHOD("equals", zd_equals, 1, 0),
                                     JS_METHOD("toString", zd_to_string, 0, 0),
                                     JS_METHOD("toJSON", zd_to_string, 0, 1),
                                     JS_METHOD("toLocaleString", to_locale, 0, TK_ZONED),
                                     JS_METHOD("valueOf", value_of, 0, TK_ZONED),
                                     JS_METHOD("startOfDay", zd_start_of_day, 0, 0),
                                     JS_METHOD("getTimeZoneTransition", zd_transition, 1, 0),
                                     JS_METHOD("toInstant", zd_to, 0, TK_INSTANT),
                                     JS_METHOD("toPlainDate", zd_to, 0, TK_DATE),
                                     JS_METHOD("toPlainTime", zd_to, 0, TK_TIME),
                                     JS_METHOD("toPlainDateTime", zd_to, 0, TK_DATETIME)};
    static const JSPropDef nows[] = {JS_STRC("@@toStringTag", "Temporal.Now"),
                                     JS_METHOD("timeZoneId", now_zone, 0, 0),
                                     JS_METHOD("instant", now_instant, 0, 0),
                                     JS_METHOD("plainDateTimeISO", now_get, 0, TK_DATETIME),
                                     JS_METHOD("zonedDateTimeISO", now_get, 0, TK_ZONED),
                                     JS_METHOD("plainDateISO", now_get, 0, TK_DATE),
                                     JS_METHOD("plainTimeISO", now_get, 0, TK_TIME)};
    static const JSPropDef tag[]  = {JS_STRC("@@toStringTag", "Temporal")};
    JSValue ns = js_object(cx), n = js_object(cx), f;
    jb_global(cx, "Temporal", ns);
    JB_PROPS(cx, ns, tag);
    f = intl_class(cx, ns, "Instant", in_ctor, 1, JB_CTOR_ONLY, I_NONE, I_TemporalInstantPrototype);
    JB_PROPS(cx, f, ins);
    JB_PROPS(cx, cx->in[I_TemporalInstantPrototype], in);
    f = intl_class(cx, ns, "ZonedDateTime", zd_ctor, 2, JB_CTOR_ONLY, I_NONE,
                   I_TemporalZonedDateTimePrototype);
    JB_PROPS(cx, f, zds);
    JB_PROPS(cx, cx->in[I_TemporalZonedDateTimePrototype], zd);
    tm_plain_init(cx, ns);
    tm_duration_init(cx, ns);
    js_define(cx, ns, S("Now"), n, JS_WC);
    JB_PROPS(cx, n, nows);
    jb_method(cx, cx->in[I_DatePrototype], "toTemporalInstant", date_to_instant, 0, 0);
}

/**
 * Fill in the class table before any thread starts, as every runtime reads it.
 * @return (void)
 */
__attribute__((constructor)) static void set_temporal_class(void) {
    js_classes[C_TEMPORAL].trace = NULL;
}
