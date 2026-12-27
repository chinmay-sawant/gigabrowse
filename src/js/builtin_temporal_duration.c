#include "builtin_temporal_ops.h"
#define MAX_TIME ((i128)9007199254740992 * 1000000000 - 1)

/**
 * Implement IsValidDuration: one sign, finite, and within the limits.
 * @param d (const Duration*)
 * @return (bool)
 */
bool dur_valid(const Duration* d) {
    int s = 0;
    for (int i = 0; i < 10; i++) {
        f64 v = d->v[i];
        if (!isfinite(v) || (v < 0 && s > 0) || (v > 0 && s < 0))
            return false;
        if (v != 0)
            s = v < 0 ? -1 : 1;
        if (fabs(v) >= (i < 3 ? 4294967296.0 : 1e25))
            return false;
    }
    i128 t = (i128)d->v[U_DAY] * 86400;
    if (t > MAX_TIME / 1000000000 || t < -(MAX_TIME / 1000000000))
        return false;
    t *= 1000000000;
    for (int i = U_HOUR; i <= U_NS; i++) {
        i128 v = (i128)d->v[i];
        if (v > MAX_TIME / unit_ns[i] || v < -MAX_TIME / unit_ns[i])
            return false;
        t += v * unit_ns[i];
    }
    return t <= MAX_TIME && t >= -MAX_TIME;
}

/**
 * Sign of a duration: -1, 0 or 1.
 * @param d (const Duration*)
 * @return (int)
 */
int dur_sign(const Duration* d) {
    for (int i = 0; i < 10; i++)
        if (d->v[i] != 0)
            return d->v[i] < 0 ? -1 : 1;
    return 0;
}

/**
 * Implement DefaultTemporalLargestUnit: the largest unit that is not zero, else U_NS.
 * @param d (const Duration*)
 * @return (int)
 */
int dur_largest(const Duration* d) {
    for (int i = 0; i < 9; i++)
        if (d->v[i] != 0)
            return i;
    return U_NS;
}

/**
 * Negate all fields without producing negative zeroes.
 * @param d (Duration)
 * @return (Duration)
 */
Duration dur_negate(Duration d) {
    for (int i = 0; i < 10; i++)
        d.v[i] = 0.0 - d.v[i];
    return d;
}

/**
 * Implement ToInternalDurationRecord: date fields, and the time as nanoseconds.
 * @param d (const Duration*)
 * @return (InDur)
 */
InDur dur_internal(const Duration* d) {
    InDur r = {{(i64)d->v[0], (i64)d->v[1], (i64)d->v[2], (i64)d->v[3]}, 0};
    for (int i = U_HOUR; i <= U_NS; i++)
        r.time += (i128)d->v[i] * unit_ns[i];
    return r;
}

/**
 * Convert as dur_internal() does, with days counted as 24 hours of time.
 * @param d (const Duration*)
 * @return (InDur)
 */
InDur dur_internal_24h(const Duration* d) {
    InDur r = dur_internal(d);
    r.time += r.date.d * NS_DAY;
    r.date.d = 0;
    return r;
}

/**
 * Balance the time up to the unit `largest`; false with a RangeError if out of range.
 * @param cx (JSContext*)
 * @param in (InDur)
 * @param largest (int)
 * @param d (Duration*)
 * @return (bool)
 */
bool dur_from_internal(JSContext* cx, InDur in, int largest, Duration* d) {
    i128 t = in.time < 0 ? -in.time : in.time;
    int s  = in.time < 0 ? -1 : 1;
    *d     = (Duration){{(f64)in.date.y, (f64)in.date.m, (f64)in.date.w, (f64)in.date.d}};
    for (int u = MAX(largest, U_DAY); u <= U_NS; u++) {
        d->v[u] += (f64)(t / unit_ns[u] * s);
        t %= unit_ns[u];
    }
    return dur_valid(d) ? true : (jerr_range(cx, "Duration is out of range"), false);
}

/**
 * Sign of a date duration: -1, 0 or 1.
 * @param d (DateDur)
 * @return (int)
 */
int datedur_sign(DateDur d) {
    i64 v = d.y ? d.y : d.m ? d.m : d.w ? d.w : d.d;
    return v < 0 ? -1 : v > 0;
}

/**
 * Add nanoseconds to an instant; false with a RangeError beyond the limits.
 * @param cx (JSContext*)
 * @param ns (i128)
 * @param time (i128)
 * @param out (i128*)
 * @return (bool)
 */
bool add_instant(JSContext* cx, i128 ns, i128 time, i128* out) {
    *out = ns + time;
    return instant_ok(*out) ? true
                            : (jerr_range(cx, "Instant is outside of the supported range"), false);
}

/**
 * Implement AddZonedDateTime; false with an error pending.
 * @param cx (JSContext*)
 * @param ns (i128)
 * @param tz (const TimeZone*)
 * @param c (Cal)
 * @param d (InDur)
 * @param overflow (int)
 * @param out (i128*)
 * @return (bool)
 */
bool add_zoned(JSContext* cx, i128 ns, const TimeZone* tz, Cal c, InDur d, int overflow,
               i128* out) {
    if (!datedur_sign(d.date))
        return add_instant(cx, ns, d.time, out);
    IsoDT dt = zone_dt(tz, ns);
    if (!cal_add(cx, c, dt.d, d.date, overflow, &dt.d))
        return false;
    if (!dt_ok(dt))
        return jerr_range(cx, "Date and time are outside of the supported range"), false;
    return zone_epoch(cx, tz, dt, DIS_COMPATIBLE, &ns) && add_instant(cx, ns, d.time, out);
}

/**
 * Implement DifferenceISODateTime up to the unit `largest`.
 * @param a (IsoDT)
 * @param b (IsoDT)
 * @param c (Cal)
 * @param largest (int)
 * @return (InDur)
 */
static InDur diff_datetime(IsoDT a, IsoDT b, Cal c, int largest) {
    InDur r = {.time = time_ns(b.t) - time_ns(a.t)};
    int ts  = sgn(r.time);
    if (ts && ts == date_cmp(a.d, b.d)) {
        b.d = date_add_days(b.d, ts);
        r.time -= ts * NS_DAY;
    }
    r.date = cal_until(c, a.d, b.d, MIN(largest, U_DAY));
    if (largest > U_DAY) {
        r.time += r.date.d * NS_DAY;
        r.date.d = 0;
    }
    return r;
}

/**
 * Implement DifferenceZonedDateTime without rounding; false with an error pending.
 * @param cx (JSContext*)
 * @param a (i128)
 * @param b (i128)
 * @param tz (const TimeZone*)
 * @param c (Cal)
 * @param largest (int)
 * @param r (InDur*)
 * @return (bool)
 */
static bool diff_zoned_exact(JSContext* cx, i128 a, i128 b, const TimeZone* tz, Cal c, int largest,
                             InDur* r) {
    *r = (InDur){.time = b - a};
    if (a == b)
        return true;
    IsoDT x = zone_dt(tz, a), y = zone_dt(tz, b);
    if (!date_cmp(x.d, y.d))
        return true;
    int sign = b < a ? -1 : 1, fix = sgn(time_ns(y.t) - time_ns(x.t)) == -sign;
    for (; fix <= (sign > 0 ? 2 : 1); fix++) {
        IsoDT mid = {date_add_days(y.d, -fix * sign), x.t};
        i128 ns;
        if (!zone_epoch(cx, tz, mid, DIS_COMPATIBLE, &ns))
            return false;
        r->time = b - ns;
        if (sgn(r->time) != -sign) {
            r->date = cal_until(c, x.d, mid.d, MIN(largest, U_DAY));
            return true;
        }
    }
    return jerr_range(cx, "Date and time are outside of the supported range"), false;
}

/**
 * Epoch nanoseconds of a local time in zone tz, or in UTC when tz is NULL.
 * @param cx (JSContext*)
 * @param d (IsoDate)
 * @param t (IsoTime)
 * @param tz (const TimeZone*)
 * @param ns (i128*)
 * @return (bool)
 */
static bool epoch_of(JSContext* cx, IsoDate d, IsoTime t, const TimeZone* tz, i128* ns) {
    IsoDT dt = {d, t};
    if (tz)
        return zone_epoch(cx, tz, dt, DIS_COMPATIBLE, ns);
    *ns = dt_ns(dt);
    return true;
}

typedef struct Nudge {
    InDur dur;
    i128 epoch;
    bool expanded;
    i128 num, den;
} Nudge;

typedef struct Window {
    i64 r1, r2;
    DateDur start, end;
    i128 from, to;
} Window;

/**
 * Find the multiples of inc units around d and the instants they lead to.
 * @param cx (JSContext*)
 * @param sign (int)
 * @param d (InDur)
 * @param origin (i128)
 * @param dt (IsoDT)
 * @param tz (const TimeZone*)
 * @param c (Cal)
 * @param inc (i64)
 * @param unit (int)
 * @param shift (bool)
 * @param w (Window*)
 * @return (bool)
 */
static bool nudge_window(JSContext* cx, int sign, InDur d, i128 origin, IsoDT dt,
                         const TimeZone* tz, Cal c, i64 inc, int unit, bool shift, Window* w) {
    i64 n = unit == U_YEAR ? d.date.y : unit == U_MONTH ? d.date.m : d.date.d;
    if (unit == U_WEEK) {
        IsoDate from;
        if (!cal_add(cx, c, dt.d, (DateDur){d.date.y, d.date.m, 0, 0}, OV_CONSTRAIN, &from))
            return false;
        n = d.date.w + cal_until(c, from, date_add_days(from, d.date.d), U_WEEK).w;
    }
    w->r1      = n / inc * inc + (shift ? inc * sign : 0);
    w->r2      = w->r1 + inc * sign;
    w->start   = d.date;
    w->start.d = 0;
    switch (unit) {
    case U_YEAR:
        w->start.m = w->start.w = 0;
        w->end                  = w->start;
        w->start.y              = w->r1;
        w->end.y                = w->r2;
        break;
    case U_MONTH:
        w->start.w = 0;
        w->end     = w->start;
        w->start.m = w->r1;
        w->end.m   = w->r2;
        break;
    case U_WEEK:
        w->end     = w->start;
        w->start.w = w->r1;
        w->end.w   = w->r2;
        break;
    default:
        w->end     = w->start;
        w->start.d = w->r1;
        w->end.d   = w->r2;
    }
    IsoDate a, b;
    w->from = origin;
    if (datedur_sign(w->start) &&
        (!cal_add(cx, c, dt.d, w->start, OV_CONSTRAIN, &a) || !epoch_of(cx, a, dt.t, tz, &w->from)))
        return false;
    return cal_add(cx, c, dt.d, w->end, OV_CONSTRAIN, &b) && epoch_of(cx, b, dt.t, tz, &w->to);
}

/**
 * Implement NudgeToCalendarUnit; false with an error pending.
 * @param cx (JSContext*)
 * @param sign (int)
 * @param d (InDur)
 * @param origin (i128)
 * @param dest (i128)
 * @param dt (IsoDT)
 * @param tz (const TimeZone*)
 * @param c (Cal)
 * @param inc (i64)
 * @param unit (int)
 * @param mode (int)
 * @param r (Nudge*)
 * @return (bool)
 */
static bool nudge_calendar(JSContext* cx, int sign, InDur d, i128 origin, i128 dest, IsoDT dt,
                           const TimeZone* tz, Cal c, i64 inc, int unit, int mode, Nudge* r) {
    Window w;
    bool shifted = false;
    if (!nudge_window(cx, sign, d, origin, dt, tz, c, inc, unit, false, &w))
        return false;
#define OUTSIDE (sign > 0 ? w.from > dest || dest > w.to : w.to > dest || dest > w.from)
    if (OUTSIDE) {
        shifted = true;
        if (!nudge_window(cx, sign, d, origin, dt, tz, c, inc, unit, true, &w))
            return false;
    }
    if (OUTSIDE || w.from == w.to)
        return jerr_range(cx, "Cannot round relative to this date in the time zone"), false;
    i128 num = (dest - w.from) * sign, den = (w.to - w.from) * sign;
    r->num = w.r1 * den + num * inc * sign;
    r->den = den;
    bool up;
    if (num == den)
        up = true;
    else if (!num)
        up = false;
    else {
        static const u8 away_pos[] = {
            [RM_CEIL] = 1,        [RM_FLOOR] = 0,      [RM_EXPAND] = 1,
            [RM_TRUNC] = 0,       [RM_HALF_CEIL] = 3,  [RM_HALF_FLOOR] = 2,
            [RM_HALF_EXPAND] = 3, [RM_HALF_TRUNC] = 2, [RM_HALF_EVEN] = 4};
        static const u8 away_neg[] = {
            [RM_CEIL] = 0,        [RM_FLOOR] = 1,      [RM_EXPAND] = 1,
            [RM_TRUNC] = 0,       [RM_HALF_CEIL] = 2,  [RM_HALF_FLOOR] = 3,
            [RM_HALF_EXPAND] = 3, [RM_HALF_TRUNC] = 2, [RM_HALF_EVEN] = 4};
        int m = sign < 0 ? away_neg[mode] : away_pos[mode];
        up = m < 2 ? m : num * 2 != den ? num * 2 > den : m == 4 ? (w.r1 / inc & 1) != 0 : m == 3;
    }
    r->dur      = (InDur){up ? w.end : w.start, 0};
    r->epoch    = up ? w.to : w.from;
    r->expanded = up || shifted;
    return true;
}

/**
 * Implement NudgeToZonedTime: round the time within a day of the zone's length.
 * @param cx (JSContext*)
 * @param sign (int)
 * @param d (InDur)
 * @param dt (IsoDT)
 * @param tz (const TimeZone*)
 * @param c (Cal)
 * @param inc (i64)
 * @param unit (int)
 * @param mode (int)
 * @param r (Nudge*)
 * @return (bool)
 */
static bool nudge_zoned_time(JSContext* cx, int sign, InDur d, IsoDT dt, const TimeZone* tz, Cal c,
                             i64 inc, int unit, int mode, Nudge* r) {
    IsoDate day;
    i128 from, to;
    if (!cal_add(cx, c, dt.d, d.date, OV_CONSTRAIN, &day) || !epoch_of(cx, day, dt.t, tz, &from) ||
        !epoch_of(cx, date_add_days(day, sign), dt.t, tz, &to))
        return false;
    i128 span = to - from, step = (i128)inc * unit_ns[unit];
    if (sgn(span) != sign)
        return jerr_range(cx, "Cannot round relative to this date in the time zone"), false;
    i128 t = round_to(d.time, step, mode, false), beyond = t - span;
    r->expanded = sgn(beyond) != -sign;
    if (r->expanded) {
        t = round_to(beyond, step, mode, false);
        d.date.d += sign;
    }
    r->epoch = (r->expanded ? to : from) + t;
    r->dur   = (InDur){d.date, t};
    return true;
}

/**
 * Implement NudgeToDayOrTime, for days of 24 hours.
 * @param d (InDur)
 * @param dest (i128)
 * @param largest (int)
 * @param inc (i64)
 * @param unit (int)
 * @param mode (int)
 * @param r (Nudge*)
 * @return (void)
 */
static void nudge_time(InDur d, i128 dest, int largest, i64 inc, int unit, int mode, Nudge* r) {
    i128 t = d.time + d.date.d * NS_DAY, n = round_to(t, (i128)inc * unit_ns[unit], mode, false);
    r->expanded   = sgn(n / NS_DAY - t / NS_DAY) == sgn(t);
    r->epoch      = dest + n - t;
    r->dur        = (InDur){d.date, n};
    r->dur.date.d = 0;
    if (largest <= U_DAY) {
        r->dur.date.d = (i64)(n / NS_DAY);
        r->dur.time   = n % NS_DAY;
    }
}

/**
 * Implement BubbleRelativeDuration: carry a rounded unit up into the larger ones.
 * @param cx (JSContext*)
 * @param sign (int)
 * @param d (InDur*)
 * @param epoch (i128)
 * @param dt (IsoDT)
 * @param tz (const TimeZone*)
 * @param c (Cal)
 * @param largest (int)
 * @param smallest (int)
 * @return (bool)
 */
static bool bubble(JSContext* cx, int sign, InDur* d, i128 epoch, IsoDT dt, const TimeZone* tz,
                   Cal c, int largest, int smallest) {
    for (int u = smallest - 1; u >= largest; u--) {
        if (u == U_WEEK && largest != U_WEEK)
            continue;
        DateDur e = d->date;
        e.d       = 0;
        if (u == U_YEAR) {
            e.y += sign;
            e.m = e.w = 0;
        } else if (u == U_MONTH) {
            e.m += sign;
            e.w = 0;
        } else
            e.w += sign;
        IsoDate day;
        i128 end;
        if (!cal_add(cx, c, dt.d, e, OV_CONSTRAIN, &day) || !epoch_of(cx, day, dt.t, tz, &end))
            return false;
        if (sgn(epoch - end) == -sign)
            break;
        *d = (InDur){e, 0};
    }
    return true;
}

/**
 * Sign of an internal duration: -1, 0 or 1.
 * @param d (InDur)
 * @return (int)
 */
static int indur_sign(InDur d) {
    int s = datedur_sign(d.date);
    return s ? s : sgn(d.time);
}

/**
 * Implement RoundRelativeDuration in place; tz is NULL for plain dates.
 * @param cx (JSContext*)
 * @param d (InDur*)
 * @param origin (i128)
 * @param dest (i128)
 * @param dt (IsoDT)
 * @param tz (const TimeZone*)
 * @param c (Cal)
 * @param s (const DiffSettings*)
 * @return (bool)
 */
bool round_relative(JSContext* cx, InDur* d, i128 origin, i128 dest, IsoDT dt, const TimeZone* tz,
                    Cal c, const DiffSettings* s) {
    int sign = indur_sign(*d) < 0 ? -1 : 1, unit = s->smallest;
    Nudge n = {0};
    if (unit < U_DAY || (tz && unit == U_DAY)) {
        if (!nudge_calendar(cx, sign, *d, origin, dest, dt, tz, c, s->inc, unit, s->mode, &n))
            return false;
    } else if (tz) {
        if (!nudge_zoned_time(cx, sign, *d, dt, tz, c, s->inc, unit, s->mode, &n))
            return false;
    } else
        nudge_time(*d, dest, s->largest, s->inc, unit, s->mode, &n);
    *d = n.dur;
    return !n.expanded || unit == U_WEEK ||
           bubble(cx, sign, d, n.epoch, dt, tz, c, s->largest, MIN(unit, U_DAY));
}

/**
 * Implement TotalRelativeDuration: d as a fractional number of units.
 * @param cx (JSContext*)
 * @param d (InDur)
 * @param origin (i128)
 * @param dest (i128)
 * @param dt (IsoDT)
 * @param tz (const TimeZone*)
 * @param c (Cal)
 * @param unit (int)
 * @param out (f64*)
 * @return (bool)
 */
static bool total_relative(JSContext* cx, InDur d, i128 origin, i128 dest, IsoDT dt,
                           const TimeZone* tz, Cal c, int unit, f64* out) {
    if (unit < U_DAY || (tz && unit == U_DAY)) {
        Nudge n;
        if (!nudge_calendar(cx, indur_sign(d) < 0 ? -1 : 1, d, origin, dest, dt, tz, c, 1, unit,
                            RM_TRUNC, &n))
            return false;
        *out = ratio(n.num, n.den);
    } else
        *out = ratio(d.time + d.date.d * NS_DAY, unit_ns[unit]);
    return true;
}

/**
 * Implement DifferencePlainDateTimeWithRounding; false with an error pending.
 * @param cx (JSContext*)
 * @param a (IsoDT)
 * @param b (IsoDT)
 * @param c (Cal)
 * @param s (const DiffSettings*)
 * @param out (InDur*)
 * @return (bool)
 */
bool diff_plain(JSContext* cx, IsoDT a, IsoDT b, Cal c, const DiffSettings* s, InDur* out) {
    *out = (InDur){0};
    if (!memcmp(&a, &b, sizeof a))
        return true;
    if (!dt_ok(a) || !dt_ok(b))
        return jerr_range(cx, "Date and time are outside of the supported range"), false;
    *out = diff_datetime(a, b, c, s->largest);
    return (s->smallest == U_NS && s->inc == 1) ||
           round_relative(cx, out, dt_ns(a), dt_ns(b), a, NULL, c, s);
}

/**
 * Implement DifferencePlainDateTimeWithTotal; false with an error pending.
 * @param cx (JSContext*)
 * @param a (IsoDT)
 * @param b (IsoDT)
 * @param c (Cal)
 * @param unit (int)
 * @param out (f64*)
 * @return (bool)
 */
bool total_plain(JSContext* cx, IsoDT a, IsoDT b, Cal c, int unit, f64* out) {
    *out = 0;
    if (!memcmp(&a, &b, sizeof a))
        return true;
    if (!dt_ok(a) || !dt_ok(b))
        return jerr_range(cx, "Date and time are outside of the supported range"), false;
    return total_relative(cx, diff_datetime(a, b, c, unit), dt_ns(a), dt_ns(b), a, NULL, c, unit,
                          out);
}

/**
 * Implement DifferenceZonedDateTimeWithRounding; false with an error pending.
 * @param cx (JSContext*)
 * @param a (i128)
 * @param b (i128)
 * @param tz (const TimeZone*)
 * @param c (Cal)
 * @param s (const DiffSettings*)
 * @param out (InDur*)
 * @return (bool)
 */
bool diff_zoned(JSContext* cx, i128 a, i128 b, const TimeZone* tz, Cal c, const DiffSettings* s,
                InDur* out) {
    if (s->largest > U_DAY) {
        *out =
            (InDur){.time = round_to(b - a, (i128)s->inc * unit_ns[s->smallest], s->mode, false)};
        return true;
    }
    if (!diff_zoned_exact(cx, a, b, tz, c, s->largest, out))
        return false;
    return (s->smallest == U_NS && s->inc == 1) ||
           round_relative(cx, out, a, b, zone_dt(tz, a), tz, c, s);
}

/**
 * Implement DifferenceZonedDateTimeWithTotal; false with an error pending.
 * @param cx (JSContext*)
 * @param a (i128)
 * @param b (i128)
 * @param tz (const TimeZone*)
 * @param c (Cal)
 * @param unit (int)
 * @param out (f64*)
 * @return (bool)
 */
bool total_zoned(JSContext* cx, i128 a, i128 b, const TimeZone* tz, Cal c, int unit, f64* out) {
    if (unit > U_DAY) {
        *out = ratio(b - a, unit_ns[unit]);
        return true;
    }
    InDur d;
    return diff_zoned_exact(cx, a, b, tz, c, unit, &d) &&
           total_relative(cx, d, a, b, zone_dt(tz, a), tz, c, unit, out);
}

static const char* const names[10] = {"years",        "months",     "weeks",   "days",
                                      "hours",        "minutes",    "seconds", "milliseconds",
                                      "microseconds", "nanoseconds"};

/**
 * Implement ToIntegerIfIntegral without negative zero; false with an error pending.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param out (f64*)
 * @return (bool)
 */
static bool integral(JSContext* cx, JSValue v, f64* out) {
    if (!jv_to_num(cx, v, out))
        return false;
    if (!isfinite(*out) || *out != trunc(*out))
        return jerr_range(cx, "Duration fields must be integers"), false;
    *out += 0.0;
    return true;
}

/**
 * Replace the fields of d that the object v has; TypeError when it has none.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param d (Duration*)
 * @return (bool)
 */
static bool partial(JSContext* cx, JSValue v, Duration* d) {
    static const u8 order[] = {3, 4, 8, 7, 5, 1, 9, 6, 2, 0};
    bool any                = false;
    if (!v_obj(v))
        return jerr_type(cx, "Duration must be an object or a string"), false;
    for (int i = 0; i < 10; i++) {
        JSValue x = js_get(cx, v, str_c(names[order[i]]));
        if (x == JS_EXCEPTION)
            return false;
        if (js_is_undefined(x))
            continue;
        if (!integral(cx, x, &d->v[order[i]]))
            return false;
        any = true;
    }
    return any ? true : (jerr_type(cx, "Duration needs at least one of its fields"), false);
}

/**
 * Implement ToTemporalDuration; false with an error pending.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param d (Duration*)
 * @return (bool)
 */
bool temporal_to_duration(JSContext* cx, JSValue v, Duration* d) {
    *d = (Duration){0};
    if (temporal_kind(v) == TK_DURATION) {
        *d = ((TemporalDur*)as_obj(v))->d;
        return true;
    }
    if (v_str(v)) {
        Arena a = {0};
        Str s   = js_to_str(cx, v, &a);
        bool ok = iso_parse_duration(s, d) && dur_valid(d);
        if (!ok)
            jerr_range(cx, "Invalid duration: " STR_FMT, (int)MIN(s.n, 80u), s.p);
        arena_free(&a);
        return ok;
    }
    if (!partial(cx, v, d))
        return false;
    return dur_valid(d)
               ? true
               : (jerr_range(
                      cx, "Invalid duration: its fields must have one sign and stay within limits"),
                  false);
}

/**
 * Return the duration of `this`; NULL with a TypeError pending when it is none.
 * @param c (JSCall*)
 * @param method (const char*)
 * @return (Duration*)
 */
static Duration* du_this(JSCall* c, const char* method) {
    if (temporal_kind(c->this_val) == TK_DURATION)
        return &((TemporalDur*)as_obj(c->this_val))->d;
    jb_incompatible(c->cx, method, c->this_val);
    return NULL;
}

#define THIS(name)                                                                                 \
    Duration* t   = du_this(c, "Temporal.Duration.prototype." name);                               \
    JSContext* cx = c->cx;                                                                         \
    UNUSED(cx);                                                                                    \
    if (!t)                                                                                        \
    return JS_EXCEPTION

/**
 * Implement the Temporal.Duration constructor.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue du_ctor(JSCall* c) {
    JSContext* cx = c->cx;
    Duration d    = {0};
    for (int i = 0; i < 10; i++)
        if (!js_is_undefined(ARG(i)) && !integral(cx, ARG(i), &d.v[i]))
            return JS_EXCEPTION;
    return tm_duration(cx, &d,
                       TRY(jo_create_from_ctor(cx, c->new_target, I_TemporalDurationPrototype)));
}

/**
 * Implement Temporal.Duration.from.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue du_from(JSCall* c) {
    Duration d;
    return temporal_to_duration(c->cx, ARG(0), &d) ? tm_duration(c->cx, &d, JS_UNDEFINED)
                                                   : JS_EXCEPTION;
}

/**
 * Implement Temporal.Duration.compare.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue du_compare(JSCall* c) {
    JSContext* cx = c->cx;
    Duration a, b;
    Relative r;
    JSValue o;
    if (!temporal_to_duration(cx, ARG(0), &a) || !temporal_to_duration(cx, ARG(1), &b))
        return JS_EXCEPTION;
    o = TRY(iopt_object(cx, ARG(2)));
    if (!relative_to(cx, o, &r))
        return JS_EXCEPTION;
    if (!memcmp(&a, &b, sizeof a))
        return js_int(0);
    int largest = MIN(dur_largest(&a), dur_largest(&b));
    InDur x = dur_internal(&a), y = dur_internal(&b);
    if (r.zoned && largest <= U_DAY) {
        i128 p, q;
        if (!add_zoned(cx, r.ns, r.tz, r.cal, x, OV_CONSTRAIN, &p) ||
            !add_zoned(cx, r.ns, r.tz, r.cal, y, OV_CONSTRAIN, &q))
            return JS_EXCEPTION;
        return js_int(sgn(p - q));
    }
    if (largest < U_DAY) {
        if (!r.plain)
            return jerr_range(cx, "Comparing years, months or weeks needs relativeTo");
        IsoDate p, q;
        if (!cal_add(cx, r.cal, r.d, x.date, OV_CONSTRAIN, &p) ||
            !cal_add(cx, r.cal, r.d, y.date, OV_CONSTRAIN, &q))
            return JS_EXCEPTION;
        x.date.d = iso_days(p.y, p.m, p.d);
        y.date.d = iso_days(q.y, q.m, q.d);
    }
    i64 base = r.plain ? iso_days(r.d.y, r.d.m, r.d.d) : 0;
    if (largest < U_DAY) {
        x.date.d -= base;
        y.date.d -= base;
    }
    x.time += x.date.d * NS_DAY;
    y.time += y.date.d * NS_DAY;
    if (x.time > MAX_TIME || x.time < -MAX_TIME || y.time > MAX_TIME || y.time < -MAX_TIME)
        return jerr_range(cx, "Duration is out of range");
    return js_int(sgn(x.time - y.time));
}

/**
 * Implement the getters of Temporal.Duration.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue du_get(JSCall* c) {
    Duration* t = du_this(c, "get Temporal.Duration.prototype field");
    if (!t)
        return JS_EXCEPTION;
    return c->magic < 10    ? js_number(t->v[c->magic])
           : c->magic == 10 ? js_int(dur_sign(t))
                            : js_bool(!dur_sign(t));
}

/**
 * Implement Temporal.Duration.prototype.with.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue du_with(JSCall* c) {
    THIS("with");
    Duration d = *t;
    return partial(cx, ARG(0), &d) ? tm_duration(cx, &d, JS_UNDEFINED) : JS_EXCEPTION;
}

/**
 * Implement Temporal.Duration.prototype.negated.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue du_negated(JSCall* c) {
    THIS("negated");
    Duration d = dur_negate(*t);
    return tm_duration(cx, &d, JS_UNDEFINED);
}

/**
 * Implement Temporal.Duration.prototype.abs.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue du_abs(JSCall* c) {
    THIS("abs");
    Duration d = *t;
    for (int i = 0; i < 10; i++)
        d.v[i] = fabs(d.v[i]);
    return tm_duration(cx, &d, JS_UNDEFINED);
}

/**
 * Implement add and subtract of Temporal.Duration.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue du_add(JSCall* c) {
    THIS("add");
    Duration o;
    if (!temporal_to_duration(cx, ARG(0), &o))
        return JS_EXCEPTION;
    if (c->magic)
        o = dur_negate(o);
    int largest = MIN(dur_largest(t), dur_largest(&o));
    if (largest < U_DAY)
        return jerr_range(cx, "Durations with years, months or weeks can only be added to a date");
    InDur s = {.time = dur_internal_24h(t).time + dur_internal_24h(&o).time};
    if (s.time > MAX_TIME || s.time < -MAX_TIME)
        return jerr_range(cx, "Duration is out of range");
    return dur_from_internal(cx, s, largest, &o) ? tm_duration(cx, &o, JS_UNDEFINED) : JS_EXCEPTION;
}

/**
 * Start and end of a duration that begins at midnight of the plain relativeTo date.
 * @param cx (JSContext*)
 * @param t (const Duration*)
 * @param r (const Relative*)
 * @param from (IsoDT*)
 * @param to (IsoDT*)
 * @return (bool)
 */
static bool target_plain(JSContext* cx, const Duration* t, const Relative* r, IsoDT* from,
                         IsoDT* to) {
    InDur d  = dur_internal_24h(t);
    i64 days = (i64)(d.time / NS_DAY), rest = (i64)(d.time % NS_DAY);
    if (rest < 0) {
        rest += (i64)NS_DAY;
        days--;
    }
    d.date.d = days;
    *from    = (IsoDT){.d = r->d};
    *to      = (IsoDT){.t = time_from_ns(rest)};
    return cal_add(cx, r->cal, r->d, d.date, OV_CONSTRAIN, &to->d);
}

/**
 * Read and check the options of Duration.round; false with an error pending.
 * `existing` is the largest unit of the duration.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param existing (int)
 * @param r (Relative*)
 * @param s (DiffSettings*)
 * @return (bool)
 */
static bool round_options(JSContext* cx, JSValue o, int existing, Relative* r, DiffSettings* s) {
    if ((s->largest = opt_unit(cx, o, "largestUnit")) == -2 || !relative_to(cx, o, r) ||
        (s->inc = opt_increment(cx, o)) == -2 ||
        (s->mode = opt_rounding_mode(cx, o, RM_HALF_EXPAND)) == -2 ||
        (s->smallest = opt_unit(cx, o, "smallestUnit")) == -2)
        return false;
    if (!unit_check(cx, "smallestUnit", s->smallest, true, true, false))
        return false;
    if (s->smallest == U_UNSET && s->largest == U_UNSET)
        return jerr_range(cx, "smallestUnit or largestUnit is required"), false;
    if (s->smallest == U_UNSET)
        s->smallest = U_NS;
    if (s->largest >= U_AUTO)
        s->largest = MIN(existing, s->smallest);
    if (s->largest > s->smallest)
        return jerr_range(cx, "smallestUnit must not be larger than largestUnit"), false;
    i64 max = unit_max_increment(s->smallest);
    if (max && !increment_check(cx, s->inc, max, false))
        return false;
    if (s->inc > 1 && s->smallest <= U_DAY && s->largest != s->smallest)
        return jerr_range(cx, "roundingIncrement must be 1 when largestUnit differs from this "
                              "smallestUnit"),
               false;
    return true;
}

/**
 * Implement Temporal.Duration.prototype.round.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue du_round(JSCall* c) {
    THIS("round");
    JSValue o = TRY(tm_unit_or_options(cx, ARG(0), "smallestUnit"));
    Relative r;
    DiffSettings s;
    Duration out;
    InDur d;
    int existing = dur_largest(t);
    if (!round_options(cx, o, existing, &r, &s))
        return JS_EXCEPTION;
    int largest = s.largest;
    if (r.zoned) {
        i128 to;
        if (!add_zoned(cx, r.ns, r.tz, r.cal, dur_internal(t), OV_CONSTRAIN, &to) ||
            !diff_zoned(cx, r.ns, to, r.tz, r.cal, &s, &d))
            return JS_EXCEPTION;
        if (largest <= U_DAY)
            largest = U_HOUR;
    } else if (r.plain) {
        IsoDT from, to;
        if (!target_plain(cx, t, &r, &from, &to) || !diff_plain(cx, from, to, r.cal, &s, &d))
            return JS_EXCEPTION;
    } else {
        if (MIN(existing, largest) < U_DAY)
            return jerr_range(cx, "Rounding years, months or weeks needs relativeTo");
        d      = dur_internal_24h(t);
        d.time = round_to(d.time, (i128)s.inc * unit_ns[s.smallest], s.mode, false);
        if (d.time > MAX_TIME || d.time < -MAX_TIME)
            return jerr_range(cx, "Duration is out of range");
    }
    return dur_from_internal(cx, d, largest, &out) ? tm_duration(cx, &out, JS_UNDEFINED)
                                                   : JS_EXCEPTION;
}

/**
 * Implement Temporal.Duration.prototype.total.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue du_total(JSCall* c) {
    THIS("total");
    JSValue o = TRY(tm_unit_or_options(cx, ARG(0), "unit"));
    Relative r;
    int unit;
    f64 v;
    if (!relative_to(cx, o, &r) || (unit = opt_unit(cx, o, "unit")) == -2)
        return JS_EXCEPTION;
    if (unit == U_UNSET)
        return jerr_range(cx, "unit is required");
    if (!unit_check(cx, "unit", unit, true, true, false))
        return JS_EXCEPTION;
    if (r.zoned) {
        i128 to;
        if (!add_zoned(cx, r.ns, r.tz, r.cal, dur_internal(t), OV_CONSTRAIN, &to) ||
            !total_zoned(cx, r.ns, to, r.tz, r.cal, unit, &v))
            return JS_EXCEPTION;
    } else if (r.plain) {
        IsoDT from, to;
        if (!target_plain(cx, t, &r, &from, &to) || !total_plain(cx, from, to, r.cal, unit, &v))
            return JS_EXCEPTION;
    } else {
        if (MIN(dur_largest(t), unit) < U_DAY)
            return jerr_range(cx, "Totals of years, months or weeks need relativeTo");
        v = ratio(dur_internal_24h(t).time, unit_ns[unit]);
    }
    return js_number(v);
}

/**
 * Implement TemporalDurationToString; digits is -1 for as many as needed.
 * @param cx (JSContext*)
 * @param d (const Duration*)
 * @param digits (int)
 * @return (JSValue)
 */
static JSValue du_text(JSContext* cx, const Duration* d, int digits) {
    Buf b                      = {0};
    int sign                   = dur_sign(d);
    static const char letter[] = "YMWDHM";
    buf_printf(&b, "%sP", sign < 0 ? "-" : "");
    for (int i = 0; i < U_DAY + 1; i++)
        if (d->v[i] != 0)
            buf_printf(&b, "%.0f%c", fabs(d->v[i]), letter[i]);
    i128 ns = 0;
    for (int i = U_SECOND; i <= U_NS; i++)
        ns += (i128)fabs(d->v[i]) * unit_ns[i];
    bool seconds = ns || dur_largest(d) >= U_SECOND || digits >= 0;
    if (d->v[U_HOUR] != 0 || d->v[U_MINUTE] != 0 || seconds)
        buf_printf(&b, "T");
    for (int i = U_HOUR; i <= U_MINUTE; i++)
        if (d->v[i] != 0)
            buf_printf(&b, "%.0f%c", fabs(d->v[i]), letter[i]);
    if (seconds) {
        char f[12];
        buf_printf(&b, "%lld", (long long)(ns / 1000000000));
        snprintf(f, sizeof f, ".%09d", (int)(ns % 1000000000));
        int n = digits;
        if (n < 0)
            for (n = 9; n && f[n] == '0';)
                n--;
        if (n)
            buf_put(&b, f, (size_t)n + 1);
        buf_printf(&b, "S");
    }
    return out_string(cx, &b);
}

/**
 * Implement Temporal.Duration.prototype.toString.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue du_to_string(JSCall* c) {
    THIS("toString");
    JSValue o = TRY(iopt_object(cx, ARG(0)));
    int digits, mode, unit;
    i64 inc = 1;
    if ((digits = opt_digits(cx, o)) == -2 || (mode = opt_rounding_mode(cx, o, RM_TRUNC)) == -2 ||
        (unit = opt_unit(cx, o, "smallestUnit")) == -2)
        return JS_EXCEPTION;
    if (!unit_check(cx, "smallestUnit", unit, false, true, false))
        return JS_EXCEPTION;
    if (unit == U_HOUR || unit == U_MINUTE)
        return jerr_range(cx, "smallestUnit is not a unit that can be used here");
    if (unit != U_UNSET)
        digits = (unit - U_SECOND) * 3;
    if (digits < 0 || digits == 9)
        return du_text(cx, t, digits);
    for (int i = digits; i < 9; i++)
        inc *= 10;
    int largest = dur_largest(t);
    InDur d     = dur_internal(t);
    d.time      = round_to(d.time, inc, mode, false);
    Duration r;
    if (!dur_from_internal(cx, d, MIN(largest, U_SECOND), &r))
        return JS_EXCEPTION;
    return du_text(cx, &r, digits);
}

/**
 * Implement Temporal.Duration.prototype.toJSON.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue du_json(JSCall* c) {
    THIS("toJSON");
    return du_text(cx, t, -1);
}

/**
 * Implement Temporal.Duration.prototype.toLocaleString.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue du_locale(JSCall* c) {
    THIS("toLocaleString");
    return durf_format_value(cx, c->this_val, ARG(0), ARG(1));
}

/**
 * Implement Temporal.Duration.prototype.valueOf, which always throws.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue du_value_of(JSCall* c) {
    return jerr_type(c->cx, "Use Temporal.Duration.compare() to compare durations");
}

/**
 * Create Temporal.Duration.
 * @param cx (JSContext*)
 * @param ns (JSValue)
 * @return (void)
 */
void tm_duration_init(JSContext* cx, JSValue ns) {
    static const JSPropDef statics[] = {JS_METHOD("from", du_from, 1, 0),
                                        JS_METHOD("compare", du_compare, 2, 0)};
    static const JSPropDef proto[]   = {JS_STRC("@@toStringTag", "Temporal.Duration"),
                                        JS_GETTER("years", du_get, 0),
                                        JS_GETTER("months", du_get, 1),
                                        JS_GETTER("weeks", du_get, 2),
                                        JS_GETTER("days", du_get, 3),
                                        JS_GETTER("hours", du_get, 4),
                                        JS_GETTER("minutes", du_get, 5),
                                        JS_GETTER("seconds", du_get, 6),
                                        JS_GETTER("milliseconds", du_get, 7),
                                        JS_GETTER("microseconds", du_get, 8),
                                        JS_GETTER("nanoseconds", du_get, 9),
                                        JS_GETTER("sign", du_get, 10),
                                        JS_GETTER("blank", du_get, 11),
                                        JS_METHOD("with", du_with, 1, 0),
                                        JS_METHOD("negated", du_negated, 0, 0),
                                        JS_METHOD("abs", du_abs, 0, 0),
                                        JS_METHOD("add", du_add, 1, 0),
                                        JS_METHOD("subtract", du_add, 1, 1),
                                        JS_METHOD("round", du_round, 1, 0),
                                        JS_METHOD("total", du_total, 1, 0),
                                        JS_METHOD("toString", du_to_string, 0, 0),
                                        JS_METHOD("toJSON", du_json, 0, 0),
                                        JS_METHOD("toLocaleString", du_locale, 0, 0),
                                        JS_METHOD("valueOf", du_value_of, 0, 0)};
    JSValue f = intl_class(cx, ns, "Duration", du_ctor, 0, JB_CTOR_ONLY, I_NONE,
                           I_TemporalDurationPrototype);
    JB_PROPS(cx, f, statics);
    JB_PROPS(cx, cx->in[I_TemporalDurationPrototype], proto);
}
