#include <limits.h>
#include "builtin_temporal_ops.h"

const i64 unit_ns[10] = {0,           0,          604800000000000, 86400000000000, 3600000000000,
                         60000000000, 1000000000, 1000000,         1000,           1};

/**
 * Round x to a multiple of inc; as_if_positive makes trunc and expand work as floor and ceil.
 * @param x (i128)
 * @param inc (i128)
 * @param mode (int)
 * @param as_if_positive (bool)
 * @return (i128)
 */
i128 round_to(i128 x, i128 inc, int mode, bool as_if_positive) {
    i128 q = x / inc, r = x % inc;
    if (!r)
        return x;
    if (r < 0) {
        r += inc;
        q--;
    }
    bool neg = x < 0 && !as_if_positive, up;
    int half = r * 2 > inc ? 1 : r * 2 < inc ? -1 : 0;
    switch (mode) {
    case RM_CEIL:
        up = true;
        break;
    case RM_FLOOR:
        up = false;
        break;
    case RM_EXPAND:
        up = !neg;
        break;
    case RM_TRUNC:
        up = neg;
        break;
    default:
        up = half                     ? half > 0
             : mode == RM_HALF_CEIL   ? true
             : mode == RM_HALF_FLOOR  ? false
             : mode == RM_HALF_EXPAND ? !neg
             : mode == RM_HALF_TRUNC  ? neg
                                      : (q & 1) != 0;
    }
    return (q + up) * inc;
}

/**
 * Divide exactly and round once to the nearest double.
 * @param n (i128)
 * @param d (i128)
 * @return (f64)
 */
f64 ratio(i128 n, i128 d) {
    bool neg = (n < 0) != (d < 0);
    if (n < 0)
        n = -n;
    if (d < 0)
        d = -d;
    i128 q = n / d, r = n % d;
    int k = 0;
    for (; r && q < (i128)1 << 55; k++) {
        r *= 2;
        q = q * 2 + (r >= d);
        if (r >= d)
            r -= d;
    }
    f64 v = ldexp((f64)(q | (r != 0)), -k);
    return neg ? -v : v;
}

/**
 * Nanoseconds since midnight.
 * @param t (IsoTime)
 * @return (i128)
 */
i128 time_ns(IsoTime t) {
    return (i128)(((t.h * 60 + t.mi) * 60 + t.s) * (i64)1000000000 + t.ms * 1000000 + t.us * 1000 +
                  t.ns);
}

/**
 * Convert nanoseconds since midnight, less than a day, to a time.
 * @param n (i64)
 * @return (IsoTime)
 */
IsoTime time_from_ns(i64 n) {
    return (IsoTime){(i32)(n / unit_ns[U_HOUR]), (i32)(n / unit_ns[U_MINUTE] % 60),
                     (i32)(n / 1000000000 % 60), (i32)(n / 1000000 % 1000),
                     (i32)(n / 1000 % 1000),     (i32)(n % 1000)};
}

/**
 * Nanoseconds from 1970-01-01T00:00 to a local date and time.
 * @param dt (IsoDT)
 * @return (i128)
 */
i128 dt_ns(IsoDT dt) { return iso_days(dt.d.y, dt.d.m, dt.d.d) * NS_DAY + time_ns(dt.t); }

/**
 * Convert nanoseconds since 1970-01-01T00:00 to a date and time.
 * @param ns (i128)
 * @return (IsoDT)
 */
IsoDT dt_from_ns(i128 ns) {
    i64 days = (i64)(ns / NS_DAY), rest = (i64)(ns % NS_DAY);
    if (rest < 0) {
        rest += (i64)NS_DAY;
        days--;
    }
    return (IsoDT){iso_from_days(days), time_from_ns(rest)};
}

/**
 * Compare two dates; returns -1, 0 or 1.
 * @param a (IsoDate)
 * @param b (IsoDate)
 * @return (int)
 */
int date_cmp(IsoDate a, IsoDate b) {
    return a.y != b.y   ? (a.y < b.y ? -1 : 1)
           : a.m != b.m ? (a.m < b.m ? -1 : 1)
           : a.d != b.d ? (a.d < b.d ? -1 : 1)
                        : 0;
}

/**
 * Add n days to an ISO date.
 * @param d (IsoDate)
 * @param n (i64)
 * @return (IsoDate)
 */
IsoDate date_add_days(IsoDate d, i64 n) { return iso_from_days(iso_days(d.y, d.m, d.d) + n); }

/**
 * Implement ISODateTimeWithinLimits.
 * @param dt (IsoDT)
 * @return (bool)
 */
bool dt_ok(IsoDT dt) {
    i128 n;
    return dt.d.y >= -271821 && dt.d.y <= 275760 && (n = dt_ns(dt)) > -NS_MAX_INSTANT - NS_DAY &&
           n < NS_MAX_INSTANT + NS_DAY;
}

/**
 * Whether noon of the date is within the limits of Temporal.
 * @param d (IsoDate)
 * @return (bool)
 */
bool date_ok(IsoDate d) { return dt_ok((IsoDT){d, {.h = 12}}); }

/**
 * Implement IsValidEpochNanoseconds.
 * @param ns (i128)
 * @return (bool)
 */
bool instant_ok(i128 ns) { return ns >= -NS_MAX_INSTANT && ns <= NS_MAX_INSTANT; }

/**
 * Allocate a Temporal object with its kind set; an undefined proto means the default one.
 * @param cx (JSContext*)
 * @param k (TemporalKind)
 * @param proto (JSValue)
 * @param v (JSValue*)
 * @return (Temporal*)
 */
static Temporal* tm_alloc(JSContext* cx, TemporalKind k, JSValue proto, JSValue* v) {
    static const Intrinsic protos[] = {[TK_INSTANT]   = I_TemporalInstantPrototype,
                                       [TK_ZONED]     = I_TemporalZonedDateTimePrototype,
                                       [TK_DATETIME]  = I_TemporalPlainDateTimePrototype,
                                       [TK_DATE]      = I_TemporalPlainDatePrototype,
                                       [TK_TIME]      = I_TemporalPlainTimePrototype,
                                       [TK_YEARMONTH] = I_TemporalPlainYearMonthPrototype,
                                       [TK_MONTHDAY]  = I_TemporalPlainMonthDayPrototype,
                                       [TK_DURATION]  = I_TemporalDurationPrototype};
    Temporal* t                     = (Temporal*)jo_new_class(cx, C_TEMPORAL,
                                          k == TK_DURATION ? sizeof(TemporalDur) : sizeof(Temporal),
                                          js_is_undefined(proto) ? cx->in[protos[k]] : proto);
    *v                              = vcell(t);
    t->kind                         = (u8)k;
    return t;
}

/**
 * Create an object of a plain type; RangeError outside of the limits.
 * @param cx (JSContext*)
 * @param k (TemporalKind)
 * @param cal (Cal)
 * @param dt (IsoDT)
 * @param proto (JSValue)
 * @return (JSValue)
 */
JSValue tm_new(JSContext* cx, TemporalKind k, Cal cal, IsoDT dt, JSValue proto) {
    if (k == TK_DATETIME ? !dt_ok(dt)
        : k == TK_DATE || k == TK_MONTHDAY
            ? !date_ok(dt.d)
            : k == TK_YEARMONTH && !(dt.d.y > -271821 && dt.d.y < 275760) &&
                  !(dt.d.y == -271821 && dt.d.m >= 4) && !(dt.d.y == 275760 && dt.d.m <= 9))
        return jerr_range(cx, "Date is outside of the supported range");
    JSValue v;
    Temporal* t = tm_alloc(cx, k, proto, &v);
    t->cal      = (u8)cal;
    t->dt       = dt;
    return v;
}

/**
 * Create an Instant or ZonedDateTime; RangeError outside of the limits.
 * @param cx (JSContext*)
 * @param k (TemporalKind)
 * @param ns (i128)
 * @param tz (const TimeZone*)
 * @param cal (Cal)
 * @param proto (JSValue)
 * @return (JSValue)
 */
static JSValue tm_exact(JSContext* cx, TemporalKind k, i128 ns, const TimeZone* tz, Cal cal,
                        JSValue proto) {
    if (!instant_ok(ns))
        return jerr_range(cx, "Instant is outside of the supported range");
    JSValue v;
    Temporal* t = tm_alloc(cx, k, proto, &v);
    t->s        = (i64)(ns / 1000000000);
    t->ns       = (i32)(ns % 1000000000);
    if (t->ns < 0) {
        t->ns += 1000000000;
        t->s--;
    }
    t->tz  = tz;
    t->cal = (u8)cal;
    return v;
}

/**
 * Create a Temporal.Instant; RangeError outside of the limits.
 * @param cx (JSContext*)
 * @param ns (i128)
 * @param proto (JSValue)
 * @return (JSValue)
 */
JSValue tm_instant(JSContext* cx, i128 ns, JSValue proto) {
    return tm_exact(cx, TK_INSTANT, ns, NULL, CAL_ISO, proto);
}

/**
 * Create a Temporal.ZonedDateTime; RangeError outside of the limits.
 * @param cx (JSContext*)
 * @param ns (i128)
 * @param tz (const TimeZone*)
 * @param cal (Cal)
 * @param proto (JSValue)
 * @return (JSValue)
 */
JSValue tm_zoned(JSContext* cx, i128 ns, const TimeZone* tz, Cal cal, JSValue proto) {
    return tm_exact(cx, TK_ZONED, ns, tz, cal, proto);
}

/**
 * Create a Temporal.Duration; RangeError when the fields are not a valid duration.
 * @param cx (JSContext*)
 * @param d (const Duration*)
 * @param proto (JSValue)
 * @return (JSValue)
 */
JSValue tm_duration(JSContext* cx, const Duration* d, JSValue proto) {
    if (!dur_valid(d))
        return jerr_range(cx,
                          "Invalid duration: its fields must have one sign and stay within limits");
    JSValue v;
    TemporalDur* t = (TemporalDur*)tm_alloc(cx, TK_DURATION, proto, &v);
    for (int i = 0; i < 10; i++)
        t->d.v[i] = d->v[i] + 0.0;
    return v;
}

/**
 * Convert nanoseconds to seconds, rounding down.
 * @param ns (i128)
 * @return (i64)
 */
static i64 floor_s(i128 ns) {
    i64 s = (i64)(ns / 1000000000);
    return ns % 1000000000 < 0 ? s - 1 : s;
}

/**
 * Implement GetOffsetNanosecondsFor.
 * @param tz (const TimeZone*)
 * @param ns (i128)
 * @return (i64)
 */
i64 zone_offset_ns(const TimeZone* tz, i128 ns) {
    bool dst;
    return tz_offset(tz, floor_s(ns), &dst) * (i64)1000000000;
}

/**
 * Implement GetISODateTimeFor: the local date and time of an instant.
 * @param tz (const TimeZone*)
 * @param ns (i128)
 * @return (IsoDT)
 */
IsoDT zone_dt(const TimeZone* tz, i128 ns) { return dt_from_ns(ns + zone_offset_ns(tz, ns)); }

/**
 * Implement GetPossibleEpochNanoseconds: up to *n instants in ascending order.
 * @param cx (JSContext*)
 * @param tz (const TimeZone*)
 * @param dt (IsoDT)
 * @param out (i128[4])
 * @param n (int*)
 * @return (bool)
 */
static bool possible(JSContext* cx, const TimeZone* tz, IsoDT dt, i128 out[4], int* n) {
    i128 local = dt_ns(dt);
    *n         = 0;
    for (int k = -1; k <= 1; k++) {
        i128 e = local - zone_offset_ns(tz, local + k * NS_DAY);
        if (e + zone_offset_ns(tz, e) != local)
            continue;
        int i = 0;
        while (i < *n && out[i] < e)
            i++;
        if (i < *n && out[i] == e)
            continue;
        for (int j = (*n)++; j > i; j--)
            out[j] = out[j - 1];
        out[i] = e;
    }
    for (int i = 0; i < *n; i++)
        if (!instant_ok(out[i]))
            return jerr_range(cx, "Date and time are outside of the supported range"), false;
    return true;
}

/**
 * Implement DisambiguatePossibleEpochNanoseconds; `how` is DIS_*.
 * @param cx (JSContext*)
 * @param tz (const TimeZone*)
 * @param dt (IsoDT)
 * @param p (const i128*)
 * @param n (int)
 * @param how (int)
 * @param ns (i128*)
 * @return (bool)
 */
static bool disambiguate(JSContext* cx, const TimeZone* tz, IsoDT dt, const i128* p, int n, int how,
                         i128* ns) {
    if (n == 1) {
        *ns = p[0];
        return true;
    }
    if (how == DIS_REJECT)
        return jerr_range(cx, n ? "Local time is ambiguous in the time zone"
                                : "Local time does not exist in the time zone"),
               false;
    if (n) {
        *ns = p[how == DIS_LATER ? n - 1 : 0];
        return true;
    }
    i128 local = dt_ns(dt), q[4];
    if (!instant_ok(local - NS_DAY) || !instant_ok(local + NS_DAY))
        return jerr_range(cx, "Date and time are outside of the supported range"), false;
    i64 before = zone_offset_ns(tz, local - NS_DAY), after = zone_offset_ns(tz, local + NS_DAY),
        gap = after - before;
    if (!possible(cx, tz, dt_from_ns(how == DIS_EARLIER ? local - gap : local + gap), q, &n))
        return false;
    if (!n)
        return jerr_range(cx, "Local time does not exist in the time zone"), false;
    *ns = how == DIS_EARLIER ? q[0] : q[n - 1];
    return true;
}

/**
 * Implement GetEpochNanosecondsFor; false with a RangeError pending.
 * @param cx (JSContext*)
 * @param tz (const TimeZone*)
 * @param dt (IsoDT)
 * @param how (int)
 * @param ns (i128*)
 * @return (bool)
 */
bool zone_epoch(JSContext* cx, const TimeZone* tz, IsoDT dt, int how, i128* ns) {
    i128 p[4];
    int n;
    return possible(cx, tz, dt, p, &n) && disambiguate(cx, tz, dt, p, n, how, ns);
}

/**
 * Implement GetStartOfDay; false with a RangeError pending.
 * @param cx (JSContext*)
 * @param tz (const TimeZone*)
 * @param d (IsoDate)
 * @param ns (i128*)
 * @return (bool)
 */
bool zone_start_of_day(JSContext* cx, const TimeZone* tz, IsoDate d, i128* ns) {
    IsoDT dt = {.d = d};
    i128 p[4];
    int n;
    if (!possible(cx, tz, dt, p, &n))
        return false;
    if (n) {
        *ns = p[0];
        return true;
    }
    i64 local = floor_s(dt_ns(dt)), t = local - 2 * 86400;
    bool dst;
    while (tz_transition(tz, t, true, &t))
        if (t + tz_offset(tz, t, &dst) > local) {
            *ns = (i128)t * 1000000000;
            return true;
        }
    return jerr_range(cx, "Day does not exist in the time zone"), false;
}

/**
 * Implement CheckISODaysRange; false with a RangeError pending.
 * @param cx (JSContext*)
 * @param d (IsoDate)
 * @return (bool)
 */
static bool days_range(JSContext* cx, IsoDate d) {
    i64 n = iso_days(d.y, d.m, d.d);
    return n >= -100000000 && n <= 100000000
               ? true
               : (jerr_range(cx, "Date is outside of the supported range"), false);
}

/**
 * Implement InterpretISODateTimeOffset; t is NULL for the start of the day.
 * @param cx (JSContext*)
 * @param d (IsoDate)
 * @param t (const IsoTime*)
 * @param behaviour (int)
 * @param offset (i64)
 * @param tz (const TimeZone*)
 * @param how (int)
 * @param option (int)
 * @param match_minutes (bool)
 * @param ns (i128*)
 * @return (bool)
 */
bool zone_interpret(JSContext* cx, IsoDate d, const IsoTime* t, int behaviour, i64 offset,
                    const TimeZone* tz, int how, int option, bool match_minutes, i128* ns) {
    if (!t)
        return zone_start_of_day(cx, tz, d, ns);
    IsoDT dt = {d, *t};
    if (behaviour == OB_WALL || (behaviour == OB_OPTION && option == OFS_IGNORE))
        return zone_epoch(cx, tz, dt, how, ns);
    if (behaviour == OB_EXACT || option == OFS_USE) {
        *ns = dt_ns(dt) - offset;
        if (!days_range(cx, dt_from_ns(*ns).d))
            return false;
        return instant_ok(*ns)
                   ? true
                   : (jerr_range(cx, "Date and time are outside of the supported range"), false);
    }
    i128 p[4], utc = dt_ns(dt);
    int n;
    if (!days_range(cx, d) || !possible(cx, tz, dt, p, &n))
        return false;
    for (int i = 0; i < n; i++)
        if (utc - p[i] == offset || (match_minutes && round_to(utc - p[i], unit_ns[U_MINUTE],
                                                               RM_HALF_EXPAND, false) == offset)) {
            *ns = p[i];
            return true;
        }
    if (option == OFS_REJECT)
        return jerr_range(cx, "Offset does not match the time zone"), false;
    return disambiguate(cx, tz, dt, p, n, how, ns);
}

/**
 * Implement TimeZoneEquals: the same offset or the same primary zone.
 * @param a (const TimeZone*)
 * @param b (const TimeZone*)
 * @return (bool)
 */
bool zone_equal(const TimeZone* a, const TimeZone* b) {
    int x, y;
    if (a == b)
        return true;
    bool ox = tz_is_offset(a, &x), oy = tz_is_offset(b, &y);
    return ox || oy ? ox && oy && x == y : str_eq(tz_primary(a), tz_primary(b));
}

/**
 * Write an offset as +hh:mm[:ss[.fff]] into buf and return that text.
 * @param buf (char[24])
 * @param ns (i64)
 * @return (Str)
 */
Str fmt_offset(char buf[24], i64 ns) {
    i64 a = ns < 0 ? -ns : ns;
    int n = snprintf(buf, 24, "%c%02d:%02d", ns < 0 ? '-' : '+', (int)(a / unit_ns[U_HOUR]),
                     (int)(a / unit_ns[U_MINUTE] % 60));
    if (a % unit_ns[U_MINUTE])
        n += snprintf(buf + n, 24 - (size_t)n, ":%02d", (int)(a / 1000000000 % 60));
    if (a % 1000000000) {
        n += snprintf(buf + n, 24 - (size_t)n, ".%09d", (int)(a % 1000000000));
        while (buf[n - 1] == '0')
            n--;
    }
    return str_n(buf, (size_t)n);
}

/**
 * Find a zone by name or offset; NULL with a RangeError pending.
 * @param cx (JSContext*)
 * @param id (Str)
 * @return (const TimeZone*)
 */
static const TimeZone* zone_find(JSContext* cx, Str id) {
    i64 ns;
    bool sub;
    char buf[24];
    const TimeZone* z = NULL;
    if (iso_parse_offset(id, &ns, &sub))
        z = sub ? NULL : tz_find(fmt_offset(buf, ns));
    else if (iso_is_zone_name(id))
        z = tz_find(id);
    if (!z)
        jerr_range(cx, "Invalid time zone: " STR_FMT, (int)MIN(id.n, 80u), id.p);
    return z;
}

/**
 * Find the zone named by an identifier or annotation; false with a RangeError.
 * @param cx (JSContext*)
 * @param s (Str)
 * @param tz (const TimeZone**)
 * @return (bool)
 */
bool zone_from_annotation(JSContext* cx, Str s, const TimeZone** tz) {
    return (*tz = zone_find(cx, s)) != NULL;
}

/**
 * Implement ParseTemporalTimeZoneString and the lookup; NULL with a RangeError pending.
 * @param cx (JSContext*)
 * @param s (Str)
 * @return (const TimeZone*)
 */
const TimeZone* zone_from_str(JSContext* cx, Str s) {
    IsoParse p;
    if (iso_is_zone_name(s) || !iso_parse(s,
                                          GOAL_ZONED | GOAL_DATETIME | GOAL_INSTANT | GOAL_TIME |
                                              GOAL_YEARMONTH | GOAL_MONTHDAY,
                                          &p))
        return zone_find(cx, s);
    if (p.zone.p)
        return zone_find(cx, p.zone);
    if (p.z)
        return tz_utc();
    if (!p.has_offset || p.offset_sub_minute)
        return jerr_range(cx, "Invalid time zone: " STR_FMT, (int)MIN(s.n, 80u), s.p), NULL;
    char buf[24];
    return tz_find(fmt_offset(buf, p.offset));
}

/**
 * Implement ToTemporalTimeZoneIdentifier; NULL with an error pending.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (const TimeZone*)
 */
const TimeZone* zone_from_value(JSContext* cx, JSValue v) {
    if (temporal_kind(v) == TK_ZONED)
        return as_temporal(v)->tz;
    if (!v_str(v))
        return jerr_type(cx, "Time zone must be a string"), NULL;
    Arena a           = {0};
    const TimeZone* z = zone_from_str(cx, js_to_str(cx, v, &a));
    arena_free(&a);
    return z;
}

static const char where[] = "Temporal";
#define OPT(name, list, dflt)                                                                      \
    int r = iopt_enum(cx, o, name, list, where);                                                   \
    return r == -1 ? (dflt) : r

/**
 * Implement GetTemporalOverflowOption: OV_*, or -2 with an error pending.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @return (int)
 */
int opt_overflow(JSContext* cx, JSValue o) {
    if ((o = iopt_object(cx, o)) == JS_EXCEPTION)
        return -2;
    OPT("overflow", "constrain reject", OV_CONSTRAIN);
}

/**
 * Implement GetTemporalDisambiguationOption: DIS_*, or -2 with an error pending.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @return (int)
 */
int opt_disambiguation(JSContext* cx, JSValue o) {
    OPT("disambiguation", "compatible earlier later reject", DIS_COMPATIBLE);
}

/**
 * Implement GetTemporalOffsetOption: OFS_*, or -2 with an error pending.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param dflt (int)
 * @return (int)
 */
int opt_offset(JSContext* cx, JSValue o, int dflt) {
    OPT("offset", "prefer use ignore reject", dflt);
}

/**
 * Implement GetRoundingModeOption: RM_*, or -2 with an error pending.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param dflt (int)
 * @return (int)
 */
int opt_rounding_mode(JSContext* cx, JSValue o, int dflt) {
    OPT("roundingMode", "ceil floor expand trunc halfCeil halfFloor halfExpand halfTrunc halfEven",
        dflt);
}

/**
 * Read calendarName: 0 auto, 1 always, 2 never, 3 critical; -2 on an error.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @return (int)
 */
int opt_calendar_name(JSContext* cx, JSValue o) {
    OPT("calendarName", "auto always never critical", 0);
}

/**
 * Implement GetRoundingIncrementOption; -2 with an error pending.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @return (i64)
 */
i64 opt_increment(JSContext* cx, JSValue o) {
    f64 f;
    if (js_is_undefined(o))
        return 1;
    JSValue v = js_get(cx, o, S("roundingIncrement"));
    if (v == JS_EXCEPTION)
        return -2;
    if (js_is_undefined(v))
        return 1;
    if (!jv_to_num(cx, v, &f))
        return -2;
    f = trunc(f);
    if (!(f >= 1 && f <= 1e9))
        return jerr_range(cx, "roundingIncrement is out of range"), -2;
    return (int)f;
}

/**
 * Implement GetTemporalUnitValuedOption: U_*, U_UNSET when absent, or -2 on an error.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param name (const char*)
 * @return (int)
 */
int opt_unit(JSContext* cx, JSValue o, const char* name) {
    int r = iopt_enum(
        cx, o, name,
        "year month week day hour minute second millisecond microsecond nanosecond auto years "
        "months weeks days hours minutes seconds milliseconds microseconds nanoseconds",
        where);
    return r == -1 ? U_UNSET : r > U_AUTO ? r - U_AUTO - 1 : r;
}

/**
 * Read fractionalSecondDigits: 0 to 9, -1 for auto, or -2 with an error pending.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @return (int)
 */
int opt_digits(JSContext* cx, JSValue o) {
    if (js_is_undefined(o))
        return -1;
    JSValue v = js_get(cx, o, S("fractionalSecondDigits"));
    if (v == JS_EXCEPTION)
        return -2;
    if (js_is_undefined(v))
        return -1;
    if (!js_is_number(v)) {
        Arena a = {0};
        Str s   = js_to_str(cx, v, &a);
        bool ok = s.p && str_eq(s, S("auto"));
        if (s.p && !ok)
            jerr_range(cx, "fractionalSecondDigits must be 0 to 9 or \"auto\"");
        arena_free(&a);
        return ok ? -1 : -2;
    }
    f64 f = floor(js_as_number(v));
    if (!(f >= 0 && f <= 9))
        return jerr_range(cx, "fractionalSecondDigits must be 0 to 9 or \"auto\""), -2;
    return (int)f;
}

/**
 * Implement ValidateTemporalUnitValue for date and time units; false with a RangeError.
 * @param cx (JSContext*)
 * @param name (const char*)
 * @param unit (int)
 * @param date (bool)
 * @param time (bool)
 * @param allow_auto (bool)
 * @return (bool)
 */
bool unit_check(JSContext* cx, const char* name, int unit, bool date, bool time, bool allow_auto) {
    if (unit == U_UNSET || (unit == U_AUTO ? allow_auto : unit <= U_DAY ? date : time))
        return true;
    return jerr_range(cx, "%s is not a unit that can be used here", name), false;
}

/**
 * Implement ValidateTemporalRoundingIncrement; false with a RangeError pending.
 * @param cx (JSContext*)
 * @param inc (i64)
 * @param max (i64)
 * @param inclusive (bool)
 * @return (bool)
 */
bool increment_check(JSContext* cx, i64 inc, i64 max, bool inclusive) {
    if (inc <= (inclusive ? max : max - 1) && max % inc == 0)
        return true;
    if (inc == 1 && max == 1)
        return true;
    return jerr_range(cx, "roundingIncrement does not divide the next larger unit"), false;
}

/**
 * Implement MaximumTemporalDurationRoundingIncrement; 0 means no limit.
 * @param unit (int)
 * @return (i64)
 */
i64 unit_max_increment(int unit) {
    return unit <= U_DAY ? 0 : unit == U_HOUR ? 24 : unit <= U_SECOND ? 60 : 1000;
}

/**
 * Implement GetDifferenceSettings; `disallowed` is a mask of units. False on an error.
 * @param cx (JSContext*)
 * @param since (bool)
 * @param o (JSValue)
 * @param date (bool)
 * @param time (bool)
 * @param disallowed (unsigned)
 * @param fallback (int)
 * @param dflt (int)
 * @param s (DiffSettings*)
 * @return (bool)
 */
bool diff_settings(JSContext* cx, bool since, JSValue o, bool date, bool time, unsigned disallowed,
                   int fallback, int dflt, DiffSettings* s) {
    if ((o = iopt_object(cx, o)) == JS_EXCEPTION)
        return false;
    if ((s->largest = opt_unit(cx, o, "largestUnit")) == -2 ||
        (s->inc = opt_increment(cx, o)) == -2 ||
        (s->mode = opt_rounding_mode(cx, o, RM_TRUNC)) == -2 ||
        (s->smallest = opt_unit(cx, o, "smallestUnit")) == -2)
        return false;
    if (!unit_check(cx, "largestUnit", s->largest, date, time, true))
        return false;
    if (s->largest == U_UNSET)
        s->largest = U_AUTO;
    if (disallowed >> s->largest & 1)
        return jerr_range(cx, "largestUnit is not a unit that can be used here"), false;
    static const u8 negated[] = {[RM_CEIL]        = RM_FLOOR,
                                 [RM_FLOOR]       = RM_CEIL,
                                 [RM_EXPAND]      = RM_EXPAND,
                                 [RM_TRUNC]       = RM_TRUNC,
                                 [RM_HALF_CEIL]   = RM_HALF_FLOOR,
                                 [RM_HALF_FLOOR]  = RM_HALF_CEIL,
                                 [RM_HALF_EXPAND] = RM_HALF_EXPAND,
                                 [RM_HALF_TRUNC]  = RM_HALF_TRUNC,
                                 [RM_HALF_EVEN]   = RM_HALF_EVEN};
    if (since)
        s->mode = negated[s->mode];
    if (!unit_check(cx, "smallestUnit", s->smallest, date, time, false))
        return false;
    if (s->smallest == U_UNSET)
        s->smallest = fallback;
    if (disallowed >> s->smallest & 1)
        return jerr_range(cx, "smallestUnit is not a unit that can be used here"), false;
    if (s->largest == U_AUTO)
        s->largest = MIN(dflt, s->smallest);
    if (s->largest > s->smallest)
        return jerr_range(cx, "smallestUnit must not be larger than largestUnit"), false;
    i64 max = unit_max_increment(s->smallest);
    return !max || increment_check(cx, s->inc, max, false);
}

/**
 * Find a calendar by identifier; false with a RangeError pending.
 * @param cx (JSContext*)
 * @param id (Str)
 * @param c (Cal*)
 * @return (bool)
 */
bool cal_from_str(JSContext* cx, Str id, Cal* c) {
    int k = cal_find(id);
    if (k < 0)
        return jerr_range(cx, "Invalid calendar: " STR_FMT, (int)MIN(id.n, 80u), id.p), false;
    *c = (Cal)k;
    return true;
}

/**
 * Implement ToTemporalCalendarIdentifier; false with an error pending.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param c (Cal*)
 * @return (bool)
 */
bool cal_from_value(JSContext* cx, JSValue v, Cal* c) {
    TemporalKind k = temporal_kind(v);
    if (k == TK_ZONED || (k >= TK_DATETIME && k <= TK_MONTHDAY && k != TK_TIME)) {
        *c = (Cal)as_temporal(v)->cal;
        return true;
    }
    if (!v_str(v))
        return jerr_type(cx, "Calendar must be a string"), false;
    Arena a = {0};
    Str s   = js_to_str(cx, v, &a);
    IsoParse p;
    if (!iso_is_annotation_value(s) || cal_find(s) < 0)
        if (iso_parse(s,
                      GOAL_ZONED | GOAL_DATETIME | GOAL_INSTANT | GOAL_TIME | GOAL_YEARMONTH |
                          GOAL_MONTHDAY,
                      &p))
            s = p.calendar.p ? p.calendar : S("iso8601");
    bool ok = cal_from_str(cx, s, c);
    arena_free(&a);
    return ok;
}

/**
 * Implement GetTemporalCalendarIdentifierWithISODefault; false with an error pending.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param c (Cal*)
 * @return (bool)
 */
bool cal_of_object(JSContext* cx, JSValue o, Cal* c) {
    TemporalKind k = temporal_kind(o);
    if (k == TK_ZONED || (k >= TK_DATETIME && k <= TK_MONTHDAY && k != TK_TIME)) {
        *c = (Cal)as_temporal(o)->cal;
        return true;
    }
    JSValue v = js_get(cx, o, S("calendar"));
    *c        = CAL_ISO;
    return v != JS_EXCEPTION && (js_is_undefined(v) || cal_from_value(cx, v, c));
}

/**
 * Implement IsPartialTemporalObject, throwing a TypeError when it is false.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @return (bool)
 */
bool reject_temporal_like(JSContext* cx, JSValue v) {
    if (!v_obj(v))
        return jerr_type(cx, "Argument must be an object"), false;
    TemporalKind k = temporal_kind(v);
    if (k == TK_ZONED || (k >= TK_DATETIME && k <= TK_MONTHDAY))
        return jerr_type(cx, "Argument must be a plain object with fields, not a Temporal object"),
               false;
    JSValue x = js_get(cx, v, S("calendar"));
    if (x == JS_EXCEPTION)
        return false;
    if (!js_is_undefined(x))
        return jerr_type(cx, "The calendar cannot be changed here"), false;
    if ((x = js_get(cx, v, S("timeZone"))) == JS_EXCEPTION)
        return false;
    if (!js_is_undefined(x))
        return jerr_type(cx, "The time zone cannot be changed here"), false;
    return true;
}

static const struct {
    Str name;
    unsigned bit;
    u8 slot;
} field_names[] = {
    {S("day"), F_DAY, 0},       {S("era"), F_ERA, 0},        {S("eraYear"), F_ERA_YEAR, 0},
    {S("hour"), F_HOUR, 0},     {S("microsecond"), F_US, 4}, {S("millisecond"), F_MS, 3},
    {S("minute"), F_MINUTE, 1}, {S("month"), F_MONTH, 0},    {S("monthCode"), F_CODE, 0},
    {S("nanosecond"), F_NS, 5}, {S("offset"), F_OFFSET, 0},  {S("second"), F_SECOND, 2},
    {S("timeZone"), F_ZONE, 0}, {S("year"), F_YEAR, 0}};

/**
 * Convert an object to a primitive that must be a string; false with an error pending.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param name (const char*)
 * @param a (Arena*)
 * @param s (Str*)
 * @return (bool)
 */
static bool field_string(JSContext* cx, JSValue v, const char* name, Arena* a, Str* s) {
    if (v_obj(v) && (v = jv_to_primitive(cx, v, 2)) == JS_EXCEPTION)
        return false;
    if (!v_str(v))
        return jerr_type(cx, "%s must be a string", name), false;
    return (*s = js_to_str(cx, v, a)).p != NULL;
}

/**
 * Convert the value of a numeric field and store it in f; false with an error pending.
 * @param cx (JSContext*)
 * @param i (size_t)
 * @param v (JSValue)
 * @param f (Fields*)
 * @return (bool)
 */
static bool read_number_field(JSContext* cx, size_t i, JSValue v, Fields* f) {
    unsigned bit = field_names[i].bit;
    f64 n        = 0;
    if (!jv_to_num(cx, v, &n))
        return false;
    if (!isfinite(n)) {
        jerr_range(cx, STR_FMT " must be finite", STR_ARG(field_names[i].name));
        return false;
    }
    n = trunc(n) + 0.0;
    if (bit & (F_DAY | F_MONTH) && n < 1) {
        jerr_range(cx, STR_FMT " must be positive", STR_ARG(field_names[i].name));
        return false;
    }
    *(bit == F_DAY        ? &f->day
      : bit == F_MONTH    ? &f->month
      : bit == F_YEAR     ? &f->year
      : bit == F_ERA_YEAR ? &f->era_year
                          : &f->time[field_names[i].slot]) = n;
    return true;
}

/**
 * Convert the value of field i and store it in f; false with an error pending.
 * @param cx (JSContext*)
 * @param i (size_t)
 * @param v (JSValue)
 * @param a (Arena*)
 * @param f (Fields*)
 * @return (bool)
 */
static bool read_field(JSContext* cx, size_t i, JSValue v, Arena* a, Fields* f) {
    Str s;
    bool sub;
    switch (field_names[i].bit) {
    case F_CODE:
        if (!field_string(cx, v, "monthCode", a, &s))
            return false;
        if (!iso_parse_month_code(s, &f->code, &f->leap))
            return jerr_range(cx, "Invalid monthCode"), false;
        return true;
    case F_OFFSET:
        if (!field_string(cx, v, "offset", a, &s))
            return false;
        if (!iso_parse_offset(s, &f->offset, &sub))
            return jerr_range(cx, "Invalid offset"), false;
        return true;
    case F_ZONE:
        f->tz = zone_from_value(cx, v);
        return f->tz != NULL;
    case F_ERA:
        s = js_to_str(cx, v, a);
        if (!s.p)
            return false;
        snprintf(f->era, sizeof f->era, STR_FMT, (int)MIN(s.n, 23u), s.p);
        return true;
    default:
        return read_number_field(cx, i, v, f);
    }
}

/**
 * Implement PrepareCalendarFields; want and required are masks of F_*. False on an error.
 * @param cx (JSContext*)
 * @param cal (Cal)
 * @param o (JSValue)
 * @param want (unsigned)
 * @param required (unsigned)
 * @param partial (bool)
 * @param f (Fields*)
 * @return (bool)
 */
bool fields_read(JSContext* cx, Cal cal, JSValue o, unsigned want, unsigned required, bool partial,
                 Fields* f) {
    *f = (Fields){0};
    if (want & F_YEAR && cal_has_eras(cal))
        want |= F_ERA | F_ERA_YEAR;
    Arena a = {0};
    bool ok = true;
    for (size_t i = 0; i < ARRAY_LEN(field_names) && ok; i++) {
        unsigned bit = field_names[i].bit;
        if (!(want & bit))
            continue;
        JSValue v = js_get(cx, o, field_names[i].name);
        if (v == JS_EXCEPTION)
            ok = false;
        else if (!js_is_undefined(v)) {
            ok = read_field(cx, i, v, &a, f);
            f->has |= bit;
        } else if (required & bit) {
            jerr_type(cx, "Missing field: " STR_FMT, STR_ARG(field_names[i].name));
            ok = false;
        }
    }
    arena_free(&a);
    if (ok && partial && !f->has) {
        jerr_type(cx, "Argument must have at least one of the fields that can be changed");
        return false;
    }
    return ok;
}

/**
 * Implement CalendarMergeFields: overwrite f with n, dropping what n contradicts.
 * @param f (Fields*)
 * @param n (const Fields*)
 * @return (void)
 */
void fields_merge(Fields* f, const Fields* n) {
    if (n->has & (F_YEAR | F_ERA | F_ERA_YEAR))
        f->has &= ~(unsigned)(F_YEAR | F_ERA | F_ERA_YEAR);
    if (n->has & (F_MONTH | F_CODE))
        f->has &= ~(unsigned)(F_MONTH | F_CODE);
    f->has |= n->has;
    if (n->has & F_YEAR)
        f->year = n->year;
    if (n->has & F_ERA)
        memcpy(f->era, n->era, sizeof f->era);
    if (n->has & F_ERA_YEAR)
        f->era_year = n->era_year;
    if (n->has & F_MONTH)
        f->month = n->month;
    if (n->has & F_CODE) {
        f->code = n->code;
        f->leap = n->leap;
    }
    if (n->has & F_DAY)
        f->day = n->day;
    for (int i = 0; i < 6; i++)
        if (n->has & (unsigned)F_HOUR << i)
            f->time[i] = n->time[i];
    if (n->has & F_OFFSET)
        f->offset = n->offset;
    if (n->has & F_ZONE)
        f->tz = n->tz;
}

/**
 * Implement ISODateToFields for the wanted ones of year, month code and day.
 * @param cal (Cal)
 * @param d (IsoDate)
 * @param want (unsigned)
 * @param f (Fields*)
 * @return (void)
 */
void fields_of_date(Cal cal, IsoDate d, unsigned want, Fields* f) {
    CalDate c = cal_date(cal, iso_days(d.y, d.m, d.d));
    *f        = (Fields){.has  = want & (F_YEAR | F_CODE | F_DAY),
                         .year = c.year,
                         .code = c.code,
                         .leap = c.leap,
                         .day  = c.day};
}

/**
 * Bring era, month and month code together.
 * What a type needs is checked first, as TypeErrors.
 * @param cx (JSContext*)
 * @param cal (Cal)
 * @param f (Fields*)
 * @param need (unsigned)
 * @param year (i64*)
 * @param month (int*)
 * @param overflow (int)
 * @return (bool)
 */
static bool resolve(JSContext* cx, Cal cal, Fields* f, unsigned need, i64* year, int* month,
                    int overflow) {
    bool ok_year = true;
    if (cal != CAL_ISO && !(f->has & F_ERA) != !(f->has & F_ERA_YEAR))
        return jerr_type(cx, "era and eraYear must be given together"), false;
    if (need & F_YEAR && !(f->has & (F_YEAR | F_ERA_YEAR)))
        return jerr_type(cx, "Missing field: year"), false;
    if (need & F_DAY && !(f->has & F_DAY))
        return jerr_type(cx, "Missing field: day"), false;
    if (!(f->has & (F_MONTH | F_CODE)))
        return jerr_type(cx, "Missing field: month or monthCode"), false;
    if (f->has & F_ERA) {
        i64 y;
        if (fabs(f->era_year) > 1e6 || !cal_era_year(cal, str_c(f->era), (i64)f->era_year, &y))
            return jerr_range(cx, "Invalid era or eraYear"), false;
        if (f->has & F_YEAR && f->year != (f64)y)
            return jerr_range(cx, "year does not match era and eraYear"), false;
        f->year = (f64)y;
        f->has |= F_YEAR;
    }
    if (f->has & F_CODE && !cal_code_possible(cal, f->code, f->leap))
        return jerr_range(cx, "monthCode does not exist in this calendar"), false;
    if (!(f->has & F_YEAR)) {
        *year  = 0;
        *month = 0;
        return true;
    }
    ok_year = fabs(f->year) <= 1e6;
    if (!ok_year)
        return jerr_range(cx, "Date is outside of the supported range"), false;
    *year = (i64)f->year;
    if (f->has & F_CODE) {
        *month = cal_month_of_code(cal, *year, f->code, f->leap);
        if (!*month) {
            if (overflow == OV_REJECT)
                return jerr_range(cx, "monthCode does not exist in this year"), false;
            *month = cal_month_of_code(cal, *year, f->code + (cal == CAL_HEBREW), false);
        }
        if (f->has & F_MONTH && f->month != *month)
            return jerr_range(cx, "month does not match monthCode"), false;
    } else {
        int n = cal_months(cal, *year);
        if (f->month > n && overflow == OV_REJECT)
            return jerr_range(cx, "month is out of range"), false;
        *month = (int)MIN(f->month, (f64)n);
    }
    return true;
}

/**
 * Implement CalendarDateFromFields; false with an error pending.
 * @param cx (JSContext*)
 * @param cal (Cal)
 * @param f (Fields*)
 * @param overflow (int)
 * @param d (IsoDate*)
 * @return (bool)
 */
bool fields_date(JSContext* cx, Cal cal, Fields* f, int overflow, IsoDate* d) {
    i64 y;
    int m;
    if (!resolve(cx, cal, f, F_YEAR | F_DAY, &y, &m, overflow))
        return false;
    int len = cal_month_len(cal, y, m);
    if (f->day > len && overflow == OV_REJECT)
        return jerr_range(cx, "day is out of range"), false;
    *d = iso_from_days(cal_to_days(cal, y, m, (int)MIN(f->day, (f64)len)));
    return date_ok(*d) ? true : (jerr_range(cx, "Date is outside of the supported range"), false);
}

/**
 * Implement CalendarYearMonthFromFields, giving the first day of the month.
 * @param cx (JSContext*)
 * @param cal (Cal)
 * @param f (Fields*)
 * @param overflow (int)
 * @param d (IsoDate*)
 * @return (bool)
 */
bool fields_year_month(JSContext* cx, Cal cal, Fields* f, int overflow, IsoDate* d) {
    i64 y;
    int m;
    if (!resolve(cx, cal, f, F_YEAR, &y, &m, overflow))
        return false;
    *d = iso_from_days(cal_to_days(cal, y, m, 1));
    return true;
}

/**
 * Find the latest date up to the end of 1972 with a month code and day, else the first one after.
 * @param cal (Cal)
 * @param f (const Fields*)
 * @param day (int)
 * @param d (IsoDate*)
 * @return (bool)
 */
static bool reference_date(Cal cal, const Fields* f, int day, IsoDate* d) {
    i64 last = iso_days(1972, 12, 31);
    int from = cal_date(cal, last).year;
    for (int step = 0; step < 600; step++) {
        i64 year = step < 300 ? from - step : from + step - 299;
        if (year < 1900 && (cal == CAL_CHINESE || cal == CAL_DANGI))
            continue;
        int k = cal_month_of_code(cal, year, f->code, f->leap);
        if (!k || cal_month_len(cal, year, k) < day)
            continue;
        i64 at = cal_to_days(cal, year, k, day);
        if (step >= 300 || at <= last) {
            *d = iso_from_days(at);
            return true;
        }
    }
    return false;
}

/**
 * Whether a leap month of the Chinese and Korean calendars never has this day in known years.
 * @param cal (Cal)
 * @param f (const Fields*)
 * @return (bool)
 */
static bool unknown_leap_day(Cal cal, const Fields* f) {
    return (cal == CAL_CHINESE || cal == CAL_DANGI) && f->leap &&
           (f->code == 1 || f->code == 12 || (f->day >= 30 && (f->code == 2 || f->code >= 8)));
}

/**
 * Implement CalendarMonthDayFromFields, with a reference year up to 1972.
 * @param cx (JSContext*)
 * @param cal (Cal)
 * @param f (Fields*)
 * @param overflow (int)
 * @param d (IsoDate*)
 * @return (bool)
 */
bool fields_month_day(JSContext* cx, Cal cal, Fields* f, int overflow, IsoDate* d) {
    i64 y;
    int m, day, max;
    if (cal == CAL_ISO && !(f->has & F_YEAR)) {
        f->has |= F_YEAR;
        f->year = 1972;
    }
    if (cal == CAL_ISO && fabs(f->year) > 1e6)
        f->year = 2000 + fmod(f->year, 400);
    if (cal != CAL_ISO && f->has & F_MONTH && !(f->has & (F_YEAR | F_ERA_YEAR))) {
        if (!(f->has & F_DAY))
            return jerr_type(cx, "Missing field: day"), false;
        return jerr_type(cx, "month needs a year in this calendar"), false;
    }
    if (!resolve(cx, cal, f, F_DAY, &y, &m, overflow))
        return false;
    if (f->has & F_YEAR) {
        max = cal_month_len(cal, y, m);
        if (cal != CAL_ISO &&
            !date_ok(iso_from_days(cal_to_days(cal, y, m, (int)MIN(f->day, (f64)max)))))
            return jerr_range(cx, "Date is outside of the supported range"), false;
        cal_month_code(cal, y, m, &f->code, &f->leap);
    } else
        max = cal_max_day(cal, f->code, f->leap);
    if (unknown_leap_day(cal, f)) {
        if (overflow == OV_REJECT)
            return jerr_range(cx, "monthCode and day do not occur in this calendar"), false;
        f->leap = false;
        max     = cal_max_day(cal, f->code, false);
    }
    if (f->day > max && overflow == OV_REJECT)
        return jerr_range(cx, "day is out of range"), false;
    day = (int)MIN(f->day, (f64)max);
    if (cal == CAL_ISO) {
        *d = (IsoDate){1972, f->code, day};
        return true;
    }
    if (!reference_date(cal, f, day, d))
        return jerr_range(cx, "monthCode and day do not occur in this calendar"), false;
    return true;
}

/**
 * Implement RegulateTime on hour to nanosecond; false with a RangeError pending.
 * @param cx (JSContext*)
 * @param v (const f64[6])
 * @param overflow (int)
 * @param t (IsoTime*)
 * @return (bool)
 */
bool time_regulate(JSContext* cx, const f64 v[6], int overflow, IsoTime* t) {
    static const int max[6] = {23, 59, 59, 999, 999, 999};
    i32 r[6];
    for (int i = 0; i < 6; i++) {
        if (overflow == OV_REJECT && !(v[i] >= 0 && v[i] <= max[i]))
            return jerr_range(cx, "Time is out of range"), false;
        r[i] = v[i] < 0 ? 0 : v[i] > max[i] ? max[i] : (i32)v[i];
    }
    *t = (IsoTime){r[0], r[1], r[2], r[3], r[4], r[5]};
    return true;
}

/**
 * Convert the time fields to a time; false with a RangeError pending.
 * @param cx (JSContext*)
 * @param f (const Fields*)
 * @param overflow (int)
 * @param t (IsoTime*)
 * @return (bool)
 */
bool fields_time(JSContext* cx, const Fields* f, int overflow, IsoTime* t) {
    return time_regulate(cx, f->time, overflow, t);
}

/**
 * Sort key of a month code within a year.
 * @param code (int)
 * @param leap (bool)
 * @return (int)
 */
static int code_order(int code, bool leap) { return code * 2 + leap; }

/**
 * Month with a code in year y, or the one that stands in for it when *changed is set.
 * @param c (Cal)
 * @param y (i64)
 * @param code (int)
 * @param leap (bool)
 * @param changed (bool*)
 * @return (int)
 */
static int constrained_month(Cal c, i64 y, int code, bool leap, bool* changed) {
    int m    = cal_month_of_code(c, y, code, leap);
    *changed = !m;
    return m ? m : cal_month_of_code(c, y, code + (c == CAL_HEBREW), false);
}

/**
 * Whether every year of the calendar has the same number of months.
 * @param c (Cal)
 * @return (bool)
 */
static bool fixed_months(Cal c) { return c != CAL_HEBREW && c != CAL_CHINESE && c != CAL_DANGI; }

/**
 * Add n months to a year and month; false when that is far outside of the range.
 * @param c (Cal)
 * @param y (i64*)
 * @param m (int*)
 * @param n (i64)
 * @return (bool)
 */
static bool add_months(Cal c, i64* y, int* m, i64 n) {
    if (n > 8000000 || n < -8000000)
        return false;
    i64 k = *m - 1 + n;
    if (fixed_months(c)) {
        int p = cal_months(c, *y);
        i64 q = k / p;
        k %= p;
        if (k < 0) {
            k += p;
            q--;
        }
        *y += q;
        *m = (int)k + 1;
        return true;
    }
    while (k < 0)
        k += cal_months(c, --*y);
    for (int p; k >= (p = cal_months(c, *y)); ++*y)
        k -= p;
    *m = (int)k + 1;
    return true;
}

/**
 * Implement CalendarDateAdd; false with a RangeError pending.
 * @param cx (JSContext*)
 * @param c (Cal)
 * @param d (IsoDate)
 * @param u (DateDur)
 * @param overflow (int)
 * @param out (IsoDate*)
 * @return (bool)
 */
bool cal_add(JSContext* cx, Cal c, IsoDate d, DateDur u, int overflow, IsoDate* out) {
    i64 days = iso_days(d.y, d.m, d.d);
    if (u.y | u.m) {
        CalDate p = cal_date(c, days);
        i64 y     = p.year + u.y;
        bool changed;
        if (y < -400000 || y > 400000)
            goto range;
        int m = constrained_month(c, y, p.code, p.leap, &changed);
        if (changed && overflow == OV_REJECT)
            return jerr_range(cx, "Month does not exist in the resulting year"), false;
        if (!add_months(c, &y, &m, u.m) || y < -400000 || y > 400000)
            goto range;
        int len = cal_month_len(c, y, m);
        if (p.day > len && overflow == OV_REJECT)
            return jerr_range(cx, "Day does not exist in the resulting month"), false;
        days = cal_to_days(c, y, m, MIN(p.day, len));
    }
    days += u.w * 7 + u.d;
    if (days < -100000001 || days > 100000000)
        goto range;
    *out = iso_from_days(days);
    return true;
range:
    return jerr_range(cx, "Date is outside of the supported range"), false;
}

/**
 * Number of months from month m1 of year y1 to month m2 of year y2.
 * @param c (Cal)
 * @param y1 (i64)
 * @param m1 (int)
 * @param y2 (i64)
 * @param m2 (int)
 * @return (i64)
 */
static i64 months_between(Cal c, i64 y1, int m1, i64 y2, int m2) {
    if (fixed_months(c))
        return (y2 - y1) * cal_months(c, y1) + m2 - m1;
    i64 n = m2 - m1;
    for (; y1 < y2; y1++)
        n += cal_months(c, y1);
    for (; y1 > y2; y1--)
        n -= cal_months(c, y1 - 1);
    return n;
}

/**
 * Implement CalendarDateUntil with `largest` from U_YEAR to U_DAY.
 * @param c (Cal)
 * @param a (IsoDate)
 * @param b (IsoDate)
 * @param largest (Unit)
 * @return (DateDur)
 */
DateDur cal_until(Cal c, IsoDate a, IsoDate b, Unit largest) {
    int sign  = -date_cmp(a, b);
    DateDur r = {0};
    i64 da = iso_days(a.y, a.m, a.d), db = iso_days(b.y, b.m, b.d);
    if (!sign)
        return r;
    if (largest <= U_MONTH) {
        CalDate p = cal_date(c, da), q = cal_date(c, db);
        i64 years = 0, base;
        if (largest == U_YEAR) {
            int code = p.code, to = code_order(q.code, q.leap) * 64 + q.day,
                x     = code_order(code, p.leap) * 64 + p.day;
            bool leap = p.leap, changed;
            years     = q.year - p.year;
            int m     = constrained_month(c, q.year, code, leap, &changed);
            if (changed)
                cal_month_code(c, q.year, m, &code, &leap);
            if (years &&
                ((x - to) * sign > 0 || (code_order(code, leap) * 64 + p.day - to) * sign > 0))
                years -= sign;
        }
        for (;; years -= sign) {
            bool changed;
            i64 y      = p.year + years;
            int m      = constrained_month(c, y, p.code, p.leap, &changed);
            i64 months = months_between(c, y, m, q.year, q.month);
            if (sign > 0 ? p.day > q.day : p.day < q.day)
                months -= sign;
            if (months * sign < 0)
                months = 0;
            i64 y2 = y;
            int m2 = m;
            add_months(c, &y2, &m2, months);
            base = cal_to_days(c, y2, m2, MIN(p.day, cal_month_len(c, y2, m2)));
            r.m  = months;
            if ((db - base) * sign >= 0 || !years)
                break;
        }
        r.y = years;
        da  = base;
    }
    r.d = db - da;
    if (largest == U_WEEK) {
        r.w = r.d / 7;
        r.d %= 7;
    }
    return r;
}

/**
 * Parse a string for one of the goals; TypeError for other values, else RangeError.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param goals (int)
 * @param what (const char*)
 * @param a (Arena*)
 * @param p (IsoParse*)
 * @return (bool)
 */
static bool parse_or_throw(JSContext* cx, JSValue v, int goals, const char* what, Arena* a,
                           IsoParse* p) {
    if (!v_str(v))
        return jerr_type(cx, "%s must be an object or a string", what), false;
    Str s = js_to_str(cx, v, a);
    if (iso_parse(s, goals, p))
        return true;
    return jerr_range(cx, "Invalid ISO 8601 string for %s: " STR_FMT, what, (int)MIN(s.n, 80u),
                      s.p),
           false;
}

/**
 * Calendar of a parsed string, ISO by default; false with a RangeError pending.
 * @param cx (JSContext*)
 * @param p (const IsoParse*)
 * @param c (Cal*)
 * @return (bool)
 */
static bool parsed_calendar(JSContext* cx, const IsoParse* p, Cal* c) {
    *c = CAL_ISO;
    return !p->calendar.p || cal_from_str(cx, p->calendar, c);
}

#define GOALS_PLAIN (GOAL_DATETIME)

/**
 * Implement ToTemporalDate; false with an error pending.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param options (JSValue)
 * @param d (IsoDate*)
 * @param c (Cal*)
 * @return (bool)
 */
bool to_date(JSContext* cx, JSValue v, JSValue options, IsoDate* d, Cal* c) {
    int ov;
    if (v_obj(v)) {
        TemporalKind k    = temporal_kind(v);
        const Temporal* t = as_temporal(v);
        if (k == TK_DATE || k == TK_DATETIME || k == TK_ZONED) {
            if (opt_overflow(cx, options) == -2)
                return false;
            *d = k == TK_ZONED ? zone_dt(t->tz, t_epoch(t)).d : t->dt.d;
            *c = (Cal)t->cal;
            return true;
        }
        Fields f;
        return cal_of_object(cx, v, c) && fields_read(cx, *c, v, F_DATE, 0, false, &f) &&
               (ov = opt_overflow(cx, options)) != -2 && fields_date(cx, *c, &f, ov, d);
    }
    Arena a = {0};
    IsoParse p;
    bool ok = parse_or_throw(cx, v, GOALS_PLAIN, "Temporal.PlainDate", &a, &p) &&
              parsed_calendar(cx, &p, c) && opt_overflow(cx, options) != -2;
    arena_free(&a);
    if (!ok)
        return false;
    *d = p.d;
    return date_ok(*d) ? true : (jerr_range(cx, "Date is outside of the supported range"), false);
}

/**
 * Implement ToTemporalDateTime without checking the limits; false with an error pending.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param options (JSValue)
 * @param dt (IsoDT*)
 * @param c (Cal*)
 * @return (bool)
 */
bool to_datetime(JSContext* cx, JSValue v, JSValue options, IsoDT* dt, Cal* c) {
    int ov;
    if (v_obj(v)) {
        TemporalKind k    = temporal_kind(v);
        const Temporal* t = as_temporal(v);
        if (k == TK_DATE || k == TK_DATETIME || k == TK_ZONED) {
            if (opt_overflow(cx, options) == -2)
                return false;
            *dt = k == TK_ZONED ? zone_dt(t->tz, t_epoch(t)) : t->dt;
            *c  = (Cal)t->cal;
            return true;
        }
        Fields f;
        if (!cal_of_object(cx, v, c) || !fields_read(cx, *c, v, F_DATE | F_TIME, 0, false, &f) ||
            (ov = opt_overflow(cx, options)) == -2)
            return false;
        return fields_date(cx, *c, &f, ov, &dt->d) && fields_time(cx, &f, ov, &dt->t);
    }
    Arena a = {0};
    IsoParse p;
    bool ok = parse_or_throw(cx, v, GOALS_PLAIN, "Temporal.PlainDateTime", &a, &p) &&
              parsed_calendar(cx, &p, c) && opt_overflow(cx, options) != -2;
    arena_free(&a);
    if (!ok)
        return false;
    *dt = (IsoDT){p.d, p.t};
    return true;
}

/**
 * Implement ToTemporalTime; false with an error pending.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param options (JSValue)
 * @param t (IsoTime*)
 * @return (bool)
 */
bool to_time(JSContext* cx, JSValue v, JSValue options, IsoTime* t) {
    int ov;
    if (v_obj(v)) {
        TemporalKind k    = temporal_kind(v);
        const Temporal* x = as_temporal(v);
        if (k == TK_TIME || k == TK_DATETIME || k == TK_ZONED) {
            if (opt_overflow(cx, options) == -2)
                return false;
            *t = k == TK_ZONED ? zone_dt(x->tz, t_epoch(x)).t : x->dt.t;
            return true;
        }
        Fields f;
        return fields_read(cx, CAL_ISO, v, F_TIME, 0, true, &f) &&
               (ov = opt_overflow(cx, options)) != -2 && fields_time(cx, &f, ov, t);
    }
    Arena a = {0};
    IsoParse p;
    bool ok = parse_or_throw(cx, v, GOAL_TIME, "Temporal.PlainTime", &a, &p) &&
              opt_overflow(cx, options) != -2;
    arena_free(&a);
    *t = p.t;
    return ok;
}

/**
 * Implement ToTimeRecordOrMidnight; false with an error pending.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param t (IsoTime*)
 * @return (bool)
 */
bool to_time_or_midnight(JSContext* cx, JSValue v, IsoTime* t) {
    *t = (IsoTime){0};
    return js_is_undefined(v) || to_time(cx, v, JS_UNDEFINED, t);
}

/**
 * Implement ToTemporalYearMonth; false with an error pending.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param options (JSValue)
 * @param d (IsoDate*)
 * @param c (Cal*)
 * @return (bool)
 */
bool to_year_month(JSContext* cx, JSValue v, JSValue options, IsoDate* d, Cal* c) {
    int ov;
    if (v_obj(v)) {
        if (temporal_kind(v) == TK_YEARMONTH) {
            *d = as_temporal(v)->dt.d;
            *c = (Cal)as_temporal(v)->cal;
            return opt_overflow(cx, options) != -2;
        }
        Fields f;
        return cal_of_object(cx, v, c) &&
               fields_read(cx, *c, v, F_YEAR | F_MONTH | F_CODE, 0, false, &f) &&
               (ov = opt_overflow(cx, options)) != -2 && fields_year_month(cx, *c, &f, ov, d);
    }
    Arena a = {0};
    IsoParse p;
    bool ok = parse_or_throw(cx, v, GOAL_YEARMONTH, "Temporal.PlainYearMonth", &a, &p) &&
              parsed_calendar(cx, &p, c) && opt_overflow(cx, options) != -2;
    arena_free(&a);
    if (!ok)
        return false;
    *d = p.d;
    if (*c == CAL_ISO) {
        d->d = 1;
        return true;
    }
    if (!date_ok(*d))
        return jerr_range(cx, "Date is outside of the supported range"), false;
    i64 n = iso_days(d->y, d->m, d->d);
    *d    = iso_from_days(n - cal_date(*c, n).day + 1);
    return true;
}

/**
 * Implement ToTemporalMonthDay; false with an error pending.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param options (JSValue)
 * @param d (IsoDate*)
 * @param c (Cal*)
 * @return (bool)
 */
bool to_month_day(JSContext* cx, JSValue v, JSValue options, IsoDate* d, Cal* c) {
    int ov;
    Fields f;
    if (v_obj(v)) {
        if (temporal_kind(v) == TK_MONTHDAY) {
            *d = as_temporal(v)->dt.d;
            *c = (Cal)as_temporal(v)->cal;
            return opt_overflow(cx, options) != -2;
        }
        return cal_of_object(cx, v, c) && fields_read(cx, *c, v, F_DATE, 0, false, &f) &&
               (ov = opt_overflow(cx, options)) != -2 && fields_month_day(cx, *c, &f, ov, d);
    }
    Arena a = {0};
    IsoParse p;
    bool ok = parse_or_throw(cx, v, GOAL_MONTHDAY, "Temporal.PlainMonthDay", &a, &p) &&
              parsed_calendar(cx, &p, c) && opt_overflow(cx, options) != -2;
    arena_free(&a);
    if (!ok)
        return false;
    *d = (IsoDate){1972, p.d.m, p.d.d};
    if (*c == CAL_ISO)
        return true;
    if (!date_ok(p.d))
        return jerr_range(cx, "Date is outside of the supported range"), false;
    fields_of_date(*c, p.d, F_CODE | F_DAY, &f);
    return fields_month_day(cx, *c, &f, OV_CONSTRAIN, d);
}

/**
 * Implement ToTemporalInstant as epoch nanoseconds; false with an error pending.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param ns (i128*)
 * @return (bool)
 */
bool to_instant(JSContext* cx, JSValue v, i128* ns) {
    TemporalKind k = temporal_kind(v);
    if (k == TK_INSTANT || k == TK_ZONED) {
        *ns = t_epoch(as_temporal(v));
        return true;
    }
    if (v_obj(v) && (v = jv_to_primitive(cx, v, 2)) == JS_EXCEPTION)
        return false;
    Arena a = {0};
    IsoParse p;
    bool ok = parse_or_throw(cx, v, GOAL_INSTANT, "Temporal.Instant", &a, &p);
    arena_free(&a);
    if (!ok)
        return false;
    *ns = dt_ns((IsoDT){p.d, p.t}) - (p.z ? 0 : p.offset);
    return instant_ok(*ns) ? true
                           : (jerr_range(cx, "Instant is outside of the supported range"), false);
}

/**
 * Implement ToTemporalZonedDateTime; false with an error pending.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param options (JSValue)
 * @param ns (i128*)
 * @param tz (const TimeZone**)
 * @param c (Cal*)
 * @return (bool)
 */
bool to_zoned(JSContext* cx, JSValue v, JSValue options, i128* ns, const TimeZone** tz, Cal* c) {
    int how, ofs, ov, behaviour = OB_OPTION;
    IsoDT dt     = {0};
    i64 offset   = 0;
    bool minutes = false, has_time = true;
    if (v_obj(v)) {
        if (temporal_kind(v) == TK_ZONED) {
            const Temporal* t = as_temporal(v);
            *ns               = t_epoch(t);
            *tz               = t->tz;
            *c                = (Cal)t->cal;
            return (options = iopt_object(cx, options)) != JS_EXCEPTION &&
                   opt_disambiguation(cx, options) != -2 &&
                   opt_offset(cx, options, OFS_REJECT) != -2 && opt_overflow(cx, options) != -2;
        }
        Fields f;
        if (!cal_of_object(cx, v, c) ||
            !fields_read(cx, *c, v, F_DATE | F_TIME | F_OFFSET | F_ZONE, F_ZONE, false, &f))
            return false;
        if ((options = iopt_object(cx, options)) == JS_EXCEPTION ||
            (how = opt_disambiguation(cx, options)) == -2 ||
            (ofs = opt_offset(cx, options, OFS_REJECT)) == -2 ||
            (ov = opt_overflow(cx, options)) == -2)
            return false;
        if (!fields_date(cx, *c, &f, ov, &dt.d) || !fields_time(cx, &f, ov, &dt.t))
            return false;
        *tz    = f.tz;
        offset = f.offset;
        if (!(f.has & F_OFFSET))
            behaviour = OB_WALL;
    } else {
        Arena a = {0};
        IsoParse p;
        bool ok = parse_or_throw(cx, v, GOAL_ZONED, "Temporal.ZonedDateTime", &a, &p) &&
                  zone_from_annotation(cx, p.zone, tz) && parsed_calendar(cx, &p, c);
        arena_free(&a);
        if (!ok)
            return false;
        behaviour = p.z ? OB_EXACT : p.has_offset ? OB_OPTION : OB_WALL;
        minutes   = !p.offset_sub_minute;
        offset    = p.offset;
        has_time  = p.has_time;
        dt        = (IsoDT){p.d, p.t};
        if ((options = iopt_object(cx, options)) == JS_EXCEPTION ||
            (how = opt_disambiguation(cx, options)) == -2 ||
            (ofs = opt_offset(cx, options, OFS_REJECT)) == -2 || opt_overflow(cx, options) == -2)
            return false;
    }
    return zone_interpret(cx, dt.d, has_time ? &dt.t : NULL, behaviour, offset, *tz, how, ofs,
                          minutes, ns);
}

/**
 * Implement GetTemporalRelativeToOption; r is neither zoned nor plain when absent.
 * @param cx (JSContext*)
 * @param options (JSValue)
 * @param r (Relative*)
 * @return (bool)
 */
bool relative_to(JSContext* cx, JSValue options, Relative* r) {
    *r = (Relative){0};
    if (js_is_undefined(options))
        return true;
    JSValue v = js_get(cx, options, S("relativeTo"));
    if (v == JS_EXCEPTION)
        return false;
    if (js_is_undefined(v))
        return true;
    IsoDT dt      = {0};
    int behaviour = OB_OPTION;
    i64 offset    = 0;
    bool minutes = false, has_time = true;
    if (v_obj(v)) {
        TemporalKind k    = temporal_kind(v);
        const Temporal* t = as_temporal(v);
        if (k == TK_ZONED) {
            *r = (Relative){.zoned = true, .ns = t_epoch(t), .tz = t->tz, .cal = (Cal)t->cal};
            return true;
        }
        if (k == TK_DATE || k == TK_DATETIME) {
            *r = (Relative){.plain = true, .d = t->dt.d, .cal = (Cal)t->cal};
            return true;
        }
        Fields f;
        if (!cal_of_object(cx, v, &r->cal) ||
            !fields_read(cx, r->cal, v, F_DATE | F_TIME | F_OFFSET | F_ZONE, 0, false, &f) ||
            !fields_date(cx, r->cal, &f, OV_CONSTRAIN, &dt.d) ||
            !fields_time(cx, &f, OV_CONSTRAIN, &dt.t))
            return false;
        r->tz  = f.tz;
        offset = f.offset;
        if (!(f.has & F_OFFSET))
            behaviour = OB_WALL;
    } else {
        Arena a = {0};
        IsoParse p;
        bool ok = parse_or_throw(cx, v, GOAL_ZONED | GOAL_DATETIME, "relativeTo", &a, &p) &&
                  (!p.zone.p || zone_from_annotation(cx, p.zone, &r->tz)) &&
                  parsed_calendar(cx, &p, &r->cal);
        arena_free(&a);
        if (!ok)
            return false;
        behaviour = p.z ? OB_EXACT : p.has_offset ? OB_OPTION : OB_WALL;
        minutes   = !p.offset_sub_minute;
        offset    = p.offset;
        has_time  = p.has_time;
        dt        = (IsoDT){p.d, p.t};
    }
    if (!r->tz) {
        r->plain = true;
        r->d     = dt.d;
        return date_ok(dt.d) ? true
                             : (jerr_range(cx, "Date is outside of the supported range"), false);
    }
    r->zoned = true;
    return zone_interpret(cx, dt.d, has_time ? &dt.t : NULL, behaviour, offset, r->tz,
                          DIS_COMPATIBLE, OFS_REJECT, minutes, &r->ns);
}

/**
 * Append a date as YYYY-MM-DD, with a sign and six digits for years beyond 0 to 9999.
 * @param b (Buf*)
 * @param d (IsoDate)
 * @return (void)
 */
void out_date(Buf* b, IsoDate d) {
    if (d.y < 0 || d.y > 9999)
        buf_printf(b, "%c%06d", d.y < 0 ? '-' : '+', abs(d.y));
    else
        buf_printf(b, "%04d", d.y);
    buf_printf(b, "-%02d-%02d", d.m, d.d);
}

/**
 * Append a time; digits is -1 for as many as needed and -2 for no seconds.
 * @param b (Buf*)
 * @param t (IsoTime)
 * @param digits (int)
 * @return (void)
 */
void out_time(Buf* b, IsoTime t, int digits) {
    buf_printf(b, "%02d:%02d", t.h, t.mi);
    if (digits == -2)
        return;
    buf_printf(b, ":%02d", t.s);
    char f[12];
    snprintf(f, sizeof f, ".%03d%03d%03d", t.ms % 1000, t.us % 1000, t.ns % 1000);
    int n = digits;
    if (n < 0)
        for (n = 9; n && f[n] == '0';)
            n--;
    if (n)
        buf_put(b, f, (size_t)n + 1);
}

/**
 * Append the calendar annotation if `show`, from opt_calendar_name(), asks for it.
 * @param b (Buf*)
 * @param c (Cal)
 * @param show (int)
 * @return (void)
 */
void out_calendar(Buf* b, Cal c, int show) {
    if (show == 1 || show == 3 || (!show && c != CAL_ISO))
        buf_printf(b, "[%su-ca=%s]", show == 3 ? "!" : "", cal_ids[c]);
}

/**
 * Return the text of b as a string and free the buffer.
 * @param cx (JSContext*)
 * @param b (Buf*)
 * @return (JSValue)
 */
JSValue out_string(JSContext* cx, Buf* b) {
    JSValue v = js_string(cx, buf_str(b));
    buf_free(b);
    return v;
}
