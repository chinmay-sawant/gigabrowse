#include "builtin_temporal_ops.h"

typedef struct Cur {
    const char *p, *e;
} Cur;

/**
 * Return the next character, or -1 at the end.
 * @param c (const Cur*)
 * @return (int)
 */
static int peek(const Cur* c) { return c->p < c->e ? (u8)*c->p : -1; }

/**
 * Consume the character x if it comes next.
 * @param c (Cur*)
 * @param x (char)
 * @return (bool)
 */
static bool eat(Cur* c, char x) {
    if (peek(c) != x)
        return false;
    c->p++;
    return true;
}

/**
 * Read exactly n digits as a number; false, with c unmoved, if there are fewer.
 * @param c (Cur*)
 * @param n (int)
 * @param v (int*)
 * @return (bool)
 */
static bool digits(Cur* c, int n, int* v) {
    if (c->e - c->p < n)
        return false;
    *v = 0;
    for (int i = 0; i < n; i++) {
        if (!ch_digit(c->p[i]))
            return false;
        *v = *v * 10 + (c->p[i] - '0');
    }
    c->p += n;
    return true;
}

/**
 * Read two digits between lo and hi; false, with c unmoved, otherwise.
 * @param c (Cur*)
 * @param lo (int)
 * @param hi (int)
 * @param v (int*)
 * @return (bool)
 */
static bool two(Cur* c, int lo, int hi, int* v) {
    Cur k = *c;
    if (!digits(&k, 2, v) || *v < lo || *v > hi)
        return false;
    *c = k;
    return true;
}

/**
 * Read DateYear: four digits, or a sign and six digits other than -000000.
 * @param c (Cur*)
 * @param y (int*)
 * @return (bool)
 */
static bool year(Cur* c, int* y) {
    int s = peek(c);
    if (s != '+' && s != '-')
        return digits(c, 4, y);
    c->p++;
    if (!digits(c, 6, y) || (s == '-' && !*y))
        return false;
    if (s == '-')
        *y = -*y;
    return true;
}

/**
 * Read a full date with or without hyphens; false if it does not exist.
 * @param c (Cur*)
 * @param d (IsoDate*)
 * @return (bool)
 */
static bool date(Cur* c, IsoDate* d) {
    if (!year(c, &d->y))
        return false;
    bool sep = eat(c, '-');
    return two(c, 1, 12, &d->m) && eat(c, '-') == sep && two(c, 1, 31, &d->d) &&
           d->d <= iso_month_len(d->y, d->m);
}

/**
 * Read an optional fraction of up to 9 digits, scaled to billionths.
 * @param c (Cur*)
 * @param ns (i32*)
 * @return (bool)
 */
static bool fraction(Cur* c, i32* ns) {
    *ns = 0;
    if (peek(c) != '.' && peek(c) != ',')
        return true;
    c->p++;
    int n = 0;
    while (n < 9 && ch_digit(peek(c))) {
        *ns = *ns * 10 + (*c->p++ - '0');
        n++;
    }
    if (!n || ch_digit(peek(c)))
        return false;
    while (n++ < 9)
        *ns *= 10;
    return true;
}

/**
 * Read hh, hh:mm or hh:mm:ss.fff with or without colons; *parts counts what was given.
 * @param c (Cur*)
 * @param max_second (int)
 * @param h (int*)
 * @param m (int*)
 * @param s (int*)
 * @param ns (i32*)
 * @param parts (int*)
 * @return (bool)
 */
static bool clock_time(Cur* c, int max_second, int* h, int* m, int* s, i32* ns, int* parts) {
    *m = *s = *ns = 0;
    *parts        = 1;
    if (!two(c, 0, 23, h))
        return false;
    bool sep = eat(c, ':');
    if (!two(c, 0, 59, m))
        return !sep;
    *parts = 2;
    if (sep && !eat(c, ':'))
        return true;
    if (!two(c, 0, max_second, s))
        return !sep;
    *parts = 3;
    return fraction(c, ns);
}

/**
 * Read a time of day; the leap second 60 becomes 59.
 * @param c (Cur*)
 * @param t (IsoTime*)
 * @return (bool)
 */
static bool time_spec(Cur* c, IsoTime* t) {
    int parts;
    i32 ns;
    if (!clock_time(c, 60, &t->h, &t->mi, &t->s, &ns, &parts))
        return false;
    if (t->s == 60)
        t->s = 59;
    t->ms = ns / 1000000;
    t->us = ns / 1000 % 1000;
    t->ns = ns % 1000;
    return true;
}

/**
 * Read a UTC offset in nanoseconds; *parts is 3 when it has seconds.
 * @param c (Cur*)
 * @param out (i64*)
 * @param parts (int*)
 * @return (bool)
 */
static bool offset(Cur* c, i64* out, int* parts) {
    int s = peek(c), h, m, sec;
    i32 ns;
    if (s != '+' && s != '-')
        return false;
    c->p++;
    if (!clock_time(c, 59, &h, &m, &sec, &ns, parts))
        return false;
    i64 v = ((h * 60 + m) * 60 + sec) * (i64)1000000000 + ns;
    *out  = s == '-' ? -v : v;
    return true;
}

/**
 * Parse a whole string as UTC offset in nanoseconds; false when it is none.
 * @param s (Str)
 * @param ns (i64*)
 * @param sub_minute (bool*)
 * @return (bool)
 */
bool iso_parse_offset(Str s, i64* ns, bool* sub_minute) {
    Cur c = {s.p, s.p + s.n};
    int parts;
    if (!offset(&c, ns, &parts) || c.p != c.e)
        return false;
    *sub_minute = parts > 2;
    return true;
}

/**
 * Read an IANA name or an offset up to minutes; false when there is none.
 * @param c (Cur*)
 * @return (bool)
 */
static bool zone_name(Cur* c) {
    if (peek(c) == '+' || peek(c) == '-') {
        i64 v;
        int parts;
        return offset(c, &v, &parts) && parts <= 2;
    }
    for (;;) {
        int k = peek(c);
        if (!ch_alpha(k) && k != '.' && k != '_')
            return false;
        do
            k = (c->p++, peek(c));
        while (ch_alpha(k) || ch_digit(k) || k == '.' || k == '_' || k == '-' || k == '+');
        if (k != '/')
            return true;
        c->p++;
    }
}

/**
 * Whether s has the syntax of a time zone identifier; it need not exist.
 * @param s (Str)
 * @return (bool)
 */
bool iso_is_zone_name(Str s) {
    Cur c = {s.p, s.p + s.n};
    return zone_name(&c) && c.p == c.e;
}

/**
 * Read the value of an annotation: letters and digits in groups joined by hyphens.
 * @param c (Cur*)
 * @return (bool)
 */
static bool annotation_value(Cur* c) {
    do {
        const char* from = c->p;
        while (ch_alpha(peek(c)) || ch_digit(peek(c)))
            c->p++;
        if (c->p == from)
            return false;
    } while (eat(c, '-'));
    return true;
}

/**
 * Whether s has the syntax of an annotation value, as calendar names do.
 * @param s (Str)
 * @return (bool)
 */
bool iso_is_annotation_value(Str s) {
    Cur c = {s.p, s.p + s.n};
    return annotation_value(&c) && c.p == c.e;
}

/**
 * Read the annotations up to the end of the string; false for unknown critical ones.
 * @param c (Cur*)
 * @param r (IsoParse*)
 * @return (bool)
 */
static bool annotations(Cur* c, IsoParse* r) {
    int calendars          = 0;
    bool critical_calendar = false;
    if (peek(c) == '[') {
        Cur k = *c;
        k.p++;
        eat(&k, '!');
        const char* from = k.p;
        if (zone_name(&k) && peek(&k) == ']') {
            r->zone = str_n(from, (size_t)(k.p - from));
            k.p++;
            *c = k;
        }
    }
    while (eat(c, '[')) {
        bool critical    = eat(c, '!');
        const char* from = c->p;
        int k            = peek(c);
        if (!(k >= 'a' && k <= 'z') && k != '_')
            return false;
        while ((k >= 'a' && k <= 'z') || k == '_' || k == '-' || ch_digit(k))
            k = (c->p++, peek(c));
        Str key = str_n(from, (size_t)(c->p - from));
        if (!eat(c, '='))
            return false;
        from = c->p;
        if (!annotation_value(c))
            return false;
        Str v = str_n(from, (size_t)(c->p - from));
        if (!eat(c, ']'))
            return false;
        if (str_eq(key, S("u-ca"))) {
            if (!calendars++)
                r->calendar = v;
            critical_calendar |= critical;
        } else if (critical)
            return false;
    }
    return c->p == c->e && !(calendars > 1 && critical_calendar);
}

/**
 * Read YYYY-MM or YYYYMM; the day becomes 1.
 * @param c (Cur*)
 * @param d (IsoDate*)
 * @return (bool)
 */
static bool year_month(Cur* c, IsoDate* d) {
    if (!year(c, &d->y))
        return false;
    eat(c, '-');
    d->d = 1;
    return two(c, 1, 12, &d->m);
}

/**
 * Read MM-DD, MMDD or --MM-DD in the leap year 1972.
 * @param c (Cur*)
 * @param d (IsoDate*)
 * @return (bool)
 */
static bool month_day(Cur* c, IsoDate* d) {
    if (eat(c, '-') && !eat(c, '-'))
        return false;
    d->y = 1972;
    if (!two(c, 1, 12, &d->m))
        return false;
    eat(c, '-');
    return two(c, 1, 31, &d->d) && d->d <= iso_month_len(1972, d->m);
}

/**
 * Read an optional Z or UTC offset; false when an offset is malformed.
 * @param c (Cur*)
 * @param r (IsoParse*)
 * @return (bool)
 */
static bool offset_or_z(Cur* c, IsoParse* r) {
    if (peek(c) == 'Z' || peek(c) == 'z') {
        c->p++;
        return r->z = true;
    }
    if (peek(c) != '+' && peek(c) != '-')
        return true;
    int parts;
    r->has_offset = true;
    if (!offset(c, &r->offset, &parts))
        return false;
    r->offset_sub_minute = parts > 2;
    return true;
}

/**
 * Parse a date with optional time, offset and annotations to the end of the string.
 * @param c (Cur)
 * @param r (IsoParse*)
 * @return (bool)
 */
static bool date_time(Cur c, IsoParse* r) {
    if (!date(&c, &r->d))
        return false;
    r->has_year = true;
    int k       = peek(&c);
    if (k == 'T' || k == 't' || k == ' ') {
        c.p++;
        if (!time_spec(&c, &r->t) || !offset_or_z(&c, r))
            return false;
        r->has_time = true;
    }
    return annotations(&c, r);
}

/**
 * Parse a time without a date; without a leading T it must not look like a date.
 * @param c (Cur)
 * @param r (IsoParse*)
 * @return (bool)
 */
static bool bare_time(Cur c, IsoParse* r) {
    bool t           = eat(&c, 'T') || eat(&c, 't');
    const char* from = c.p;
    if (!time_spec(&c, &r->t) || !offset_or_z(&c, r))
        return false;
    if (!t) {
        Cur a = {from, c.p}, b = a;
        IsoDate d;
        if ((month_day(&a, &d) && a.p == a.e) || (year_month(&b, &d) && b.p == b.e))
            return false;
    }
    r->has_time = true;
    return annotations(&c, r);
}

/**
 * Parse a string as a year and month or a month and day, short or as part of a date.
 * @param c (Cur)
 * @param goal (int) GOAL_YEARMONTH or GOAL_MONTHDAY
 * @param r (IsoParse*)
 * @return (bool)
 */
static bool partial_date(Cur c, int goal, IsoParse* r) {
    Cur k = c;
    if ((goal == GOAL_YEARMONTH ? year_month(&k, &r->d) : month_day(&k, &r->d)) &&
        annotations(&k, r) && (!r->calendar.p || str_ieq(r->calendar, S("iso8601")))) {
        r->has_year = goal == GOAL_YEARMONTH;
        return true;
    }
    *r = (IsoParse){.goal = goal};
    return date_time(c, r) && !r->z;
}

/**
 * Parse an RFC 9557 string as one goal; false if it does not match.
 * @param c (Cur)
 * @param goal (int)
 * @param r (IsoParse*)
 * @return (bool)
 */
static bool parse_goal(Cur c, int goal, IsoParse* r) {
    *r = (IsoParse){.goal = goal};
    switch (goal) {
    case GOAL_ZONED:
        return date_time(c, r) && r->zone.p;
    case GOAL_DATETIME:
        return date_time(c, r) && !r->z;
    case GOAL_INSTANT:
        return date_time(c, r) && (r->z || r->has_offset);
    case GOAL_TIME:
        if (bare_time(c, r) && !r->z)
            return true;
        *r = (IsoParse){.goal = GOAL_TIME};
        return date_time(c, r) && !r->z && r->has_time;
    default:
        return partial_date(c, goal, r);
    }
}

/**
 * Parse an RFC 9557 string as the first of the wanted goals that matches; false if none.
 * @param s (Str)
 * @param goals (int)
 * @param r (IsoParse*)
 * @return (bool)
 */
bool iso_parse(Str s, int goals, IsoParse* r) {
    const Cur c              = {s.p, s.p + s.n};
    static const int order[] = {GOAL_ZONED, GOAL_DATETIME,  GOAL_INSTANT,
                                GOAL_TIME,  GOAL_YEARMONTH, GOAL_MONTHDAY};
    for (size_t i = 0; i < ARRAY_LEN(order); i++)
        if (goals & order[i] && parse_goal(c, order[i], r))
            return true;
    return false;
}

/**
 * Parse a month code such as M05 or M05L; false when malformed.
 * @param s (Str)
 * @param code (int*)
 * @param leap (bool*)
 * @return (bool)
 */
bool iso_parse_month_code(Str s, int* code, bool* leap) {
    if ((s.n != 3 && s.n != 4) || s.p[0] != 'M' || !ch_digit(s.p[1]) || !ch_digit(s.p[2]) ||
        (s.n == 4 && s.p[3] != 'L'))
        return false;
    *code = (s.p[1] - '0') * 10 + s.p[2] - '0';
    *leap = s.n == 4;
    return *code || *leap;
}

/**
 * Read the whole part of a duration field, at least one digit and at most 399.
 * @param c (Cur*)
 * @param v (f64*)
 * @return (bool)
 */
static bool duration_whole(Cur* c, f64* v) {
    const char* from = c->p;
    *v               = 0;
    if (!ch_digit(peek(c)))
        return false;
    while (ch_digit(peek(c)))
        c->p++;
    if (c->p - from < 16) {
        for (const char* q = from; q < c->p; q++)
            *v = *v * 10 + (*q - '0');
        return true;
    }
    char* z;
    char tmp[400];
    size_t n = (size_t)(c->p - from);
    if (n >= sizeof tmp)
        return false;
    memcpy(tmp, from, n);
    tmp[n] = 0;
    *v     = strtod(tmp, &z);
    return true;
}

/**
 * Spread the fraction of a time unit over the smaller units.
 * @param d (Duration*)
 * @param u (int) the unit with the fraction: 4 hours, 5 minutes, 6 seconds
 * @param frac (i32) in billionths
 * @return (void)
 */
static void duration_fraction(Duration* d, int u, i32 frac) {
    static const i64 size[] = {60000000000, 1000000000, 1000000, 1000, 1};
    i64 ns                  = (i64)frac * (u == 4 ? 3600 : u == 5 ? 60 : 1);
    for (int i = u + 1; i < 10; i++) {
        d->v[i] = (f64)(ns / size[i - 5]);
        ns %= size[i - 5];
    }
}

/**
 * Parse an ISO 8601 duration; false when malformed. Its limits are not checked.
 * @param s (Str)
 * @param d (Duration*)
 * @return (bool)
 */
bool iso_parse_duration(Str s, Duration* d) {
    static const char names[] = "ymwdhms";
    Cur c                     = {s.p, s.p + s.n};
    *d                        = (Duration){0};
    bool neg                  = peek(&c) == '-';
    if (neg || peek(&c) == '+')
        c.p++;
    if (peek(&c) != 'P' && peek(&c) != 'p')
        return false;
    c.p++;
    int next = 0, lo = 0, hi = 4;
    while (c.p < c.e) {
        if (lo == 0 && (peek(&c) == 'T' || peek(&c) == 't')) {
            c.p++;
            lo = next = 4;
            hi        = 7;
            if (c.p == c.e)
                return false;
        }
        f64 v;
        if (!duration_whole(&c, &v))
            return false;
        i32 frac;
        const char* from = c.p;
        if (!fraction(&c, &frac))
            return false;
        bool has_frac = c.p != from;
        int k = peek(&c) | 0x20, u = -1;
        for (int i = MAX(lo, next); i < hi; i++)
            if (names[i] == k) {
                u = i;
                break;
            }
        if (u < 0 || (has_frac && u < 4))
            return false;
        c.p++;
        d->v[u] = v;
        next    = u + 1;
        if (has_frac) {
            duration_fraction(d, u, frac);
            if (c.p != c.e)
                return false;
        }
    }
    if (!next || next == lo)
        return false;
    if (neg)
        for (int i = 0; i < 10; i++)
            if (d->v[i] != 0)
                d->v[i] = -d->v[i];
    return true;
}
