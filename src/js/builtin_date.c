#include "builtin.h"
#include "builtin_intl.h"
#include "os.h"
#include "typed.h"
#include "date_tznames.h"

#pragma STDC FP_CONTRACT OFF

#define DAY_MS 86400000.0

/**
 * Divide rounding towards negative infinity.
 * @param a (i64)
 * @param b (i64)
 * @return (i64)
 */
static i64 div_floor(i64 a, i64 b) { return a / b - (a % b != 0 && (a < 0) != (b < 0)); }

/**
 * Days since 1970-01-01 of a proleptic Gregorian date; m is 0 to 11.
 * @param y (i64)
 * @param m (int)
 * @param d (int)
 * @return (i64)
 */
static i64 days_from_civil(i64 y, int m, int d) {
    y -= m < 2;
    i64 era = div_floor(y, 400), yoe = y - era * 400,
        doy = (153 * (m + (m > 1 ? -2 : 10)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

/**
 * Convert days since 1970-01-01 to a proleptic Gregorian date; m is 0 to 11.
 * @param z (i64)
 * @param y (i64*)
 * @param m (int*)
 * @param d (int*)
 * @return (void)
 */
static void civil_from_days(i64 z, i64* y, int* m, int* d) {
    z += 719468;
    i64 era = div_floor(z, 146097), doe = z - era * 146097,
        yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    i64 doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp < 10 ? mp + 2 : mp - 10);
    *y = yoe + era * 400 + (*m < 2);
}

typedef struct Fields {
    i64 year;
    int mon, day, hour, min, sec, ms, wday;
} Fields;

/**
 * Split a finite time value into calendar fields; wday 0 is Sunday.
 * @param t (f64)
 * @param f (Fields*)
 * @return (void)
 */
static void split(f64 t, Fields* f) {
    i64 ms = (i64)t, days = div_floor(ms, 86400000), r = ms - days * 86400000;
    civil_from_days(days, &f->year, &f->mon, &f->day);
    f->hour = (int)(r / 3600000);
    f->min  = (int)(r / 60000 % 60);
    f->sec  = (int)(r / 1000 % 60);
    f->ms   = (int)(r % 1000);
    f->wday = (int)((days % 7 + 11) % 7);
}

/**
 * Implement MakeTime: milliseconds of a time of day, NaN for non-finite input.
 * @param h (f64)
 * @param m (f64)
 * @param s (f64)
 * @param ms (f64)
 * @return (f64)
 */
static f64 make_time(f64 h, f64 m, f64 s, f64 ms) {
    if (!isfinite(h) || !isfinite(m) || !isfinite(s) || !isfinite(ms))
        return NAN;
    return trunc(h) * 3600000.0 + trunc(m) * 60000.0 + trunc(s) * 1000.0 + trunc(ms);
}

/**
 * Implement MakeDay: the day number of a date, NaN when out of range.
 * @param y (f64)
 * @param m (f64)
 * @param d (f64)
 * @return (f64)
 */
static f64 make_day(f64 y, f64 m, f64 d) {
    if (!isfinite(y) || !isfinite(m) || !isfinite(d))
        return NAN;
    y      = trunc(y);
    m      = trunc(m);
    f64 ym = y + floor(m / 12);
    if (fabs(ym) > 1e6)
        return NAN;
    return (f64)days_from_civil((i64)ym, (int)(m - floor(m / 12) * 12), 1) + trunc(d) - 1;
}

/**
 * Implement MakeDate: a time value from a day number and milliseconds in the day.
 * @param day (f64)
 * @param time (f64)
 * @return (f64)
 */
static f64 make_date(f64 day, f64 time) {
    f64 r = day * DAY_MS + time;
    return isfinite(r) ? r : NAN;
}

/**
 * Implement TimeClip: NaN beyond 8.64e15 ms, else an integer without negative zero.
 * @param t (f64)
 * @return (f64)
 */
static f64 time_clip(f64 t) { return fabs(t) <= 8.64e15 ? trunc(t) + 0.0 : NAN; }

typedef struct Rule {
    char kind;
    int m, w, d, time;
} Rule;

typedef struct Zone {
    u32 n, ntypes;
    i64* at;
    u8* type;

    struct {
        i32 off;
        bool dst;
    } types[256];

    bool has_rule, has_dst;
    i32 std_off, dst_off;
    Rule start, end;
    char name[64];
} Zone;

static Zone zone;
static pthread_once_t zone_once = PTHREAD_ONCE_INIT;
static _Thread_local const Zone* acted;

/**
 * Skip a zone abbreviation of a POSIX TZ string; false if it is under three characters.
 * @param p (const char**)
 * @return (bool)
 */
static bool posix_name(const char** p) {
    const char* s = *p;
    if (*s == '<') {
        while (*s && *s != '>')
            s++;
        if (!*s)
            return false;
        s++;
    } else
        while (ch_alpha(*s))
            s++;
    bool ok = s - *p >= 3;
    *p      = s;
    return ok;
}

/**
 * Read [+-]h[:m[:s]] and return it in seconds.
 * @param p (const char**)
 * @return (i32)
 */
static i32 posix_hms(const char** p) {
    int sign = 1, v[3] = {0};
    if (**p == '-' || **p == '+')
        sign = *(*p)++ == '-' ? -1 : 1;
    for (int i = 0; i < 3; i++) {
        while (ch_digit(**p) && v[i] < 1000)
            v[i] = v[i] * 10 + *(*p)++ - '0';
        if (**p != ':')
            break;
        (*p)++;
    }
    return sign * (v[0] * 3600 + v[1] * 60 + v[2]);
}

/**
 * Read a decimal number, stopping once it reaches 1000.
 * @param p (const char**)
 * @return (int)
 */
static int posix_int(const char** p) {
    int v = 0;
    while (ch_digit(**p) && v < 1000)
        v = v * 10 + *(*p)++ - '0';
    return v;
}

/**
 * Read ",date[/time]" of a POSIX TZ string into r; false when malformed.
 * @param p (const char**)
 * @param r (Rule*)
 * @return (bool)
 */
static bool posix_rule(const char** p, Rule* r) {
    if (*(*p)++ != ',')
        return false;
    if (**p == 'M') {
        (*p)++;
        r->kind = 'M';
        r->m    = posix_int(p);
        if (*(*p)++ != '.')
            return false;
        r->w = posix_int(p);
        if (*(*p)++ != '.')
            return false;
        r->d = posix_int(p);
        if (r->m < 1 || r->m > 12 || r->w < 1 || r->w > 5 || r->d > 6)
            return false;
    } else {
        r->kind = **p == 'J' ? 'J' : 'D';
        if (**p == 'J')
            (*p)++;
        r->d = posix_int(p);
    }
    r->time = 7200;
    if (**p == '/') {
        (*p)++;
        r->time = posix_hms(p);
    }
    return true;
}

/**
 * Read a POSIX TZ string into the offsets and rules of z; false when malformed.
 * @param z (Zone*)
 * @param p (const char*)
 * @return (bool)
 */
static bool posix_tz(Zone* z, const char* p) {
    if (!posix_name(&p) || !(*p == '-' || *p == '+' || ch_digit(*p)))
        return false;
    z->std_off  = -posix_hms(&p);
    z->has_rule = true;
    if (!*p)
        return true;
    if (!posix_name(&p))
        return false;
    z->dst_off = z->std_off + 3600;
    if (*p && *p != ',')
        z->dst_off = -posix_hms(&p);
    if (!*p)
        p = ",M3.2.0,M11.1.0";
    z->has_dst = posix_rule(&p, &z->start) && posix_rule(&p, &z->end);
    return z->has_dst;
}

/**
 * Read a TZif file (RFC 9636) with its POSIX footer into z; false when malformed.
 * @param z (Zone*)
 * @param p (const u8*)
 * @param n (size_t)
 * @return (bool)
 */
static bool parse_tzif(Zone* z, const u8* p, size_t n) {
    if (n < 44 || memcmp(p, "TZif", 4))
        return false;
    int size = 4;
    for (int pass = 0;; pass++) {
        u32 cnt[6];
        for (int i = 0; i < 6; i++)
            cnt[i] = load_be32(p + 20 + i * 4);
        size_t body = (size_t)cnt[3] * (size_t)(size + 1) + (size_t)cnt[4] * 6 + cnt[5] +
                      (size_t)cnt[2] * (size_t)(size + 4) + cnt[1] + cnt[0];
        if (n - 44 < body)
            return false;
        if (!pass && p[4] >= '2') {
            p += 44 + body;
            n -= 44 + body;
            if (n < 44)
                return false;
            size = 8;
            continue;
        }
        if (!cnt[4] || cnt[4] > 256)
            return false;
        const u8 *at = p + 44, *ty = at + (size_t)cnt[3] * (size_t)size, *inf = ty + cnt[3];
        z->n      = cnt[3];
        z->ntypes = cnt[4];
        z->at     = xmalloc((size_t)cnt[3] * 8 + 8);
        z->type   = xmalloc((size_t)cnt[3] + 1);
        for (u32 i = 0; i < cnt[3]; i++) {
            z->at[i]   = size == 8
                             ? (i64)((u64)load_be32(at + i * 8) << 32 | load_be32(at + i * 8 + 4))
                             : (i32)load_be32(at + i * 4);
            z->type[i] = ty[i] < cnt[4] ? ty[i] : 0;
        }
        for (u32 i = 0; i < cnt[4]; i++) {
            z->types[i].off = (i32)load_be32(inf + i * 6);
            z->types[i].dst = inf[i * 6 + 4];
        }
        char foot[128];
        const u8* f = p + 44 + body;
        size_t left = n - 44 - body, k = 0;
        if (size == 8 && left > 1 && f[0] == '\n')
            while (k + 1 < left && f[k + 1] != '\n' && k + 1 < sizeof foot) {
                foot[k] = (char)f[k + 1];
                k++;
            }
        foot[k] = 0;
        if (k && !posix_tz(z, foot))
            z->has_rule = false;
        return true;
    }
}

/**
 * Read a zone of the system into z; false when it is unknown or damaged.
 * @param z (Zone*)
 * @param id (const char*)
 * @return (bool)
 */
static bool load_zone(Zone* z, const char* id) {
    Buf b   = {0};
    bool ok = os_zone_file(id, &b) && parse_tzif(z, (u8*)b.p, b.n);
    buf_free(&b);
    const char* n = strstr(id, "zoneinfo/");
    if (ok)
        snprintf(z->name, sizeof z->name, "%s", n ? n + 9 : *id == '/' ? "" : id);
    return ok;
}

/**
 * Load the zone named by TZ, or else the system's, into `zone`; UTC when that fails.
 * @return (void)
 */
static void init_zone(void) {
    const char* tz = getenv("TZ");
    char name[64];
    if (tz)
        tz += *tz == ':';
    else if (os_zone_name(name, sizeof name))
        tz = name;
    if (tz && (load_zone(&zone, tz) || (*tz && posix_tz(&zone, tz))))
        return;
    memset(&zone, 0, sizeof zone);
    zone.has_rule = true;
    snprintf(zone.name, sizeof zone.name, "UTC");
}

/**
 * The rule's moment in a year, as seconds of standard clock reading.
 * @param r (const Rule*)
 * @param year (i64)
 * @return (i64)
 */
static i64 rule_at(const Rule* r, i64 year) {
    i64 jan1  = days_from_civil(year, 0, 1), day;
    bool leap = days_from_civil(year, 2, 1) - days_from_civil(year, 1, 1) == 29;
    if (r->kind == 'J')
        day = jan1 + r->d - 1 + (leap && r->d >= 60);
    else if (r->kind == 'D')
        day = jan1 + r->d;
    else {
        i64 first = days_from_civil(year, r->m - 1, 1),
            next  = r->m == 12 ? days_from_civil(year + 1, 0, 1) : days_from_civil(year, r->m, 1);
        day       = first + (r->d - (first % 7 + 11) % 7 + 7) % 7 + (r->w - 1) * 7;
        if (day >= next)
            day -= 7;
    }
    return day * 86400 + r->time;
}

static _Thread_local struct {
    i64 lo, hi;
    i32 off;
    bool dst;
} span = {1, 0, 0, false};

/**
 * Seconds east of UTC at a UTC instant in seconds; span.dst tells if that is DST.
 * @param s (i64)
 * @return (i32)
 */
static i32 utc_offset(i64 s) {
    if (LIKELY(s >= span.lo && s < span.hi))
        return span.off;
    pthread_once(&zone_once, init_zone);
    const Zone* z = acted ? acted : &zone;
    if (z->n && (s < z->at[z->n - 1] || !z->has_rule)) {
        u32 lo = 0, hi = z->n;
        while (lo < hi) {
            u32 m = (lo + hi) / 2;
            if (z->at[m] <= s)
                lo = m + 1;
            else
                hi = m;
        }
        u32 ty   = lo ? z->type[lo - 1] : 0;
        span.lo  = lo ? z->at[lo - 1] : INT64_MIN;
        span.hi  = lo < z->n ? z->at[lo] : INT64_MAX;
        span.off = z->types[ty].off;
        span.dst = z->types[ty].dst;
        return span.off;
    }
    i64 floor_ = z->n ? z->at[z->n - 1] : INT64_MIN;
    if (!z->has_dst) {
        span.lo  = floor_;
        span.hi  = INT64_MAX;
        span.off = z->has_rule ? z->std_off : z->ntypes ? z->types[0].off : 0;
        span.dst = false;
        return span.off;
    }
    i64 y;
    int m, d;
    civil_from_days(div_floor(s + z->std_off, 86400), &y, &m, &d);
    i64 lo = INT64_MIN, hi = INT64_MAX;
    bool dst = false;
    for (i64 k = y - 1; k <= y + 1; k++)
        for (int e = 0; e < 2; e++) {
            i64 t = rule_at(e ? &z->end : &z->start, k) - (e ? z->dst_off : z->std_off);
            if (t <= s && t > lo) {
                lo  = t;
                dst = !e;
            }
            if (t > s && t < hi)
                hi = t;
        }
    span.lo  = MAX(lo, floor_);
    span.hi  = hi;
    span.off = dst ? z->dst_off : z->std_off;
    span.dst = dst;
    return span.off;
}

/**
 * Implement LocalTime: a UTC time value as local time in milliseconds.
 * @param t (f64)
 * @return (f64)
 */
static f64 local_from_utc(f64 t) { return t + utc_offset((i64)floor(t / 1000)) * 1000.0; }

/**
 * Implement UTC(t): a local time in milliseconds as a time value, NaN when out of range.
 * @param t (f64)
 * @return (f64)
 */
static f64 utc_from_local(f64 t) {
    if (!(fabs(t) <= 8.64e15 + DAY_MS))
        return NAN;
    i64 s = (i64)floor(t / 1000);
    i32 a = utc_offset(s - 86400), b = utc_offset(s + 86400), use = a;
    if (a != b && utc_offset(s - a) != a && utc_offset(s - b) == b)
        use = b;
    else if (a == b && utc_offset(s - a) != a)
        use = utc_offset(s - a);
    return t - use * 1000.0;
}

enum { TK_END, TK_NUM, TK_WORD, TK_SYM, TK_WS };

typedef struct Token {
    int kind, val, len;
    u32 at;
    char w[4];
} Token;

typedef struct Parser {
    JSString* s;
    u32 n, i;
    Token t;
    int day[3], nday, month;
    int time[4], ntime, half;
    int zsign, zhour, zmin;
    bool iso;
} Parser;

/**
 * Return the code unit at index i, or 0 past the end.
 * @param p (Parser*)
 * @param i (u32)
 * @return (u32)
 */
static u32 ch_at(Parser* p, u32 i) { return i < p->n ? jstr_at(p->s, i) : 0; }

/**
 * Whether c is white space in a date string, where U+202F counts too.
 * @param c (u32)
 * @return (bool)
 */
static bool ws_ch(u32 c) { return c && (lib_ws(c) || c == 0x202F); }

/**
 * Scan the next token into the lookahead p->t.
 * @param p (Parser*)
 * @return (void)
 */
static void advance(Parser* p) {
    Token* t = &p->t;
    u32 c    = ch_at(p, p->i);
    memset(t, 0, sizeof *t);
    t->at = p->i;
    if (p->i >= p->n) {
        t->kind = TK_END;
        return;
    }
    if (c >= '0' && c <= '9') {
        t->kind = TK_NUM;
        for (int digits = 0; (c = ch_at(p, p->i)) >= '0' && c <= '9'; p->i++) {
            if (t->val || c != '0')
                digits++;
            if (digits <= 9)
                t->val = t->val * 10 + (int)(c - '0');
        }
        t->len = (int)(p->i - t->at);
    } else if (c >= 'A' && !ws_ch(c)) {
        t->kind = TK_WORD;
        for (; (c = ch_at(p, p->i)) >= 'A' && !ws_ch(c); p->i++)
            if (p->i - t->at < 3)
                t->w[p->i - t->at] = c < 128 ? (char)ch_lower((int)c) : '?';
        t->len = (int)(p->i - t->at);
    } else if (ws_ch(c)) {
        t->kind = TK_WS;
        while (p->i < p->n && ws_ch(ch_at(p, p->i)))
            p->i++;
        t->len = (int)(p->i - t->at);
    } else {
        t->kind = TK_SYM;
        t->val  = (int)c;
        t->len  = 1;
        p->i++;
    }
}

/**
 * Return the lookahead token and advance.
 * @param p (Parser*)
 * @return (Token)
 */
static Token take(Parser* p) {
    Token t = p->t;
    advance(p);
    return t;
}

/**
 * Whether the lookahead is the symbol c.
 * @param p (Parser*)
 * @param c (int)
 * @return (bool)
 */
static bool at_sym(Parser* p, int c) { return p->t.kind == TK_SYM && p->t.val == c; }

/**
 * Consume the symbol c if it comes next; false when it does not.
 * @param p (Parser*)
 * @param c (int)
 * @return (bool)
 */
static bool skip_sym(Parser* p, int c) {
    if (!at_sym(p, c))
        return false;
    advance(p);
    return true;
}

/**
 * Whether the lookahead is a number of exactly len digits between lo and hi.
 * @param p (Parser*)
 * @param len (int)
 * @param lo (int)
 * @param hi (int)
 * @return (bool)
 */
static bool fixed(Parser* p, int len, int lo, int hi) {
    return p->t.kind == TK_NUM && p->t.len == len && p->t.val >= lo && p->t.val <= hi;
}

/**
 * Add a component of the date; false when there are three already.
 * @param p (Parser*)
 * @param v (int)
 * @return (bool)
 */
static bool add_day(Parser* p, int v) {
    if (p->nday == 3)
        return false;
    p->day[p->nday++] = v;
    return true;
}

/**
 * Add a component of the time; false when there are four already.
 * @param p (Parser*)
 * @param v (int)
 * @return (bool)
 */
static bool add_time(Parser* p, int v) {
    if (p->ntime == 4)
        return false;
    p->time[p->ntime++] = v;
    return true;
}

/**
 * Fill up the missing time components with zeroes.
 * @param p (Parser*)
 * @return (void)
 */
static void close_time(Parser* p) {
    while (p->ntime < 4)
        p->time[p->ntime++] = 0;
}

/**
 * Whether a number of this size continues the time that has been started.
 * @param p (Parser*)
 * @param v (int)
 * @return (bool)
 */
static bool expects_time(Parser* p, int v) {
    return (p->ntime == 1 && v < 60) || (p->ntime == 2 && v < 60) || (p->ntime == 3 && v < 1000);
}

/**
 * Milliseconds of a fraction token: its first three digits, padded with zeroes.
 * @param p (Parser*)
 * @param t (const Token*)
 * @return (int)
 */
static int millis(Parser* p, const Token* t) {
    int v = 0;
    for (int i = 0; i < 3; i++)
        v = v * 10 + (i < t->len ? (int)(jstr_at(p->s, t->at + (u32)i) - '0') : 0);
    return v;
}

/**
 * Whether t is the word w, given in lower case and at most three letters long.
 * @param t (const Token*)
 * @param w (const char*)
 * @return (bool)
 */
static bool is_word(const Token* t, const char* w) {
    return t->kind == TK_WORD && t->len == (int)strlen(w) && !strcmp(t->w, w);
}

/**
 * Parse Z or the offset of the ISO form, both optional; false when the offset is malformed.
 * @param p (Parser*)
 * @return (bool)
 */
static bool iso_zone(Parser* p) {
    if (is_word(&p->t, "z")) {
        advance(p);
        p->zsign = 1;
        p->zhour = p->zmin = 0;
        return true;
    }
    if (!at_sym(p, '+') && !at_sym(p, '-'))
        return true;
    p->zsign = take(p).val == '-' ? -1 : 1;
    if (fixed(p, 4, 0, 2359)) {
        int v    = take(p).val;
        p->zhour = v / 100;
        p->zmin  = v % 100;
        return v % 100 <= 59;
    }
    if (!fixed(p, 2, 0, 23))
        return false;
    p->zhour = take(p).val;
    if (!skip_sym(p, ':') || !fixed(p, 2, 0, 59))
        return false;
    p->zmin = take(p).val;
    return true;
}

/**
 * Parse hh:mm[:ss[.fff]] of the ISO form; false when malformed.
 * @param p (Parser*)
 * @return (bool)
 */
static bool iso_time(Parser* p) {
    if (!fixed(p, 2, 0, 24))
        return false;
    bool h24 = p->t.val == 24;
    add_time(p, take(p).val);
    if (!skip_sym(p, ':') || !fixed(p, 2, 0, h24 ? 0 : 59))
        return false;
    add_time(p, take(p).val);
    if (skip_sym(p, ':')) {
        if (!fixed(p, 2, 0, h24 ? 0 : 59))
            return false;
        add_time(p, take(p).val);
        if (skip_sym(p, '.')) {
            if (p->t.kind != TK_NUM || (h24 && p->t.val))
                return false;
            Token t = take(p);
            add_time(p, millis(p, &t));
        }
    }
    close_time(p);
    return true;
}

/**
 * Parse the ISO form: 1 = done, -1 = not a date at all, 0 = go on with the permissive grammar.
 * @param p (Parser*)
 * @return (int)
 */
static int parse_iso(Parser* p) {
    if (at_sym(p, '-') || at_sym(p, '+')) {
        int sign    = p->t.val == '-' ? -1 : 1;
        Parser save = *p;
        advance(p);
        if (!fixed(p, 6, 0, 999999) || (sign < 0 && !p->t.val)) {
            *p = save;
            return 0;
        }
        add_day(p, sign * take(p).val);
    } else if (fixed(p, 4, 0, 9999))
        add_day(p, take(p).val);
    else
        return 0;
    if (skip_sym(p, '-')) {
        if (!fixed(p, 2, 1, 12))
            return 0;
        add_day(p, take(p).val);
        if (skip_sym(p, '-')) {
            if (!fixed(p, 2, 1, 31))
                return 0;
            add_day(p, take(p).val);
        }
    }
    if (!is_word(&p->t, "t")) {
        if (p->t.kind != TK_END)
            return 0;
        p->zsign = 1;
        p->zhour = p->zmin = 0;
        p->iso             = true;
        return 1;
    }
    advance(p);
    if (!iso_time(p) || !iso_zone(p) || p->t.kind != TK_END)
        return -1;
    p->iso = true;
    return 1;
}

/**
 * Take the number t of the permissive grammar as time, offset minutes or day; false when invalid.
 * @param p (Parser*)
 * @param t (Token)
 * @return (bool)
 */
static bool loose_number(Parser* p, Token t) {
    if (skip_sym(p, ':')) {
        if (skip_sym(p, ':'))
            return !p->ntime && add_time(p, t.val) && add_time(p, 0);
        if (!add_time(p, t.val))
            return false;
        skip_sym(p, '.');
        return true;
    }
    if (at_sym(p, '.') && expects_time(p, t.val)) {
        advance(p);
        add_time(p, t.val);
        if (p->t.kind != TK_NUM)
            return false;
        Token ms = take(p);
        add_time(p, millis(p, &ms));
        close_time(p);
        return true;
    }
    if (p->zhour >= 0 && p->zmin < 0 && t.val < 60) {
        skip_sym(p, '.');
        p->zmin = t.val;
        return true;
    }
    if (expects_time(p, t.val)) {
        skip_sym(p, '.');
        add_time(p, t.val);
        close_time(p);
        return p->t.kind == TK_END || p->t.kind == TK_WS || is_word(&p->t, "z") || at_sym(p, '+') ||
               at_sym(p, '-');
    }
    skip_sym(p, '.');
    if (!add_day(p, t.val))
        return false;
    skip_sym(p, '-');
    return true;
}

/**
 * Take a word of the permissive grammar as AM or PM, month or zone.
 * Returns false for any other word after a number, and for one right in front of a number.
 * @param p (Parser*)
 * @param t (const Token*)
 * @param number (bool)
 * @return (bool)
 */
static bool loose_word(Parser* p, const Token* t, bool number) {
    static const char months[] = "janfebmaraprmayjunjulaugsepoctnovdec";

    static const struct {
        const char* n;
        int off;
    } zones[] = {{"ut", 0},   {"utc", 0},  {"z", 0},    {"gmt", 0},  {"cdt", -5}, {"cst", -6},
                 {"edt", -4}, {"est", -5}, {"mdt", -6}, {"mst", -7}, {"pdt", -7}, {"pst", -8}};

    int month = 0, zone_off = 99;
    for (int m = 0; m < 12 && t->len >= 3; m++)
        if (!memcmp(t->w, months + m * 3, 3))
            month = m + 1;
    for (size_t i = 0; i < ARRAY_LEN(zones); i++)
        if (is_word(t, zones[i].n))
            zone_off = zones[i].off;
    if ((is_word(t, "am") || is_word(t, "pm")) && p->ntime)
        p->half = t->w[0] == 'p' ? 12 : 0;
    else if (month) {
        p->month = month;
        skip_sym(p, '-');
    } else if (zone_off < 99 && number) {
        p->zsign = zone_off < 0 ? -1 : 1;
        p->zhour = abs(zone_off);
        p->zmin  = 0;
    } else
        return !number && p->t.kind != TK_NUM;
    return true;
}

/**
 * Take the digits after the sign of a zone offset; false when there are too many.
 * @param p (Parser*)
 * @param sign (int)
 * @return (bool)
 */
static bool loose_offset(Parser* p, int sign) {
    Token z  = {0};
    p->zsign = sign;
    if (p->t.kind == TK_NUM)
        z = take(p);
    if (at_sym(p, ':')) {
        p->zhour = z.val;
        p->zmin  = -1;
    } else if (z.len == 1 || z.len == 2) {
        p->zhour = z.val;
        p->zmin  = 0;
    } else if (z.len == 3 || z.len == 4) {
        p->zhour = z.val / 100;
        p->zmin  = z.val % 100;
    } else
        return false;
    return true;
}

/**
 * Parse the rest with the permissive grammar into p; false when it is no date.
 * @param p (Parser*)
 * @return (bool)
 */
static bool parse_loose(Parser* p) {
    bool number = p->nday > 0;
    while (p->t.kind != TK_END) {
        Token t = take(p);
        int sym = t.kind == TK_SYM ? t.val : 0;
        bool pm = sym == '+' || sym == '-';
        bool ok = true;
        if (t.kind == TK_NUM) {
            number = true;
            ok     = loose_number(p, t);
        } else if (t.kind == TK_WORD)
            ok = loose_word(p, &t, number);
        else if (pm && (p->ntime || (p->zsign && !p->zhour && !p->zmin))) {
            number = true;
            ok     = loose_offset(p, sym == '-' ? -1 : 1);
        } else if (pm || sym == ')')
            ok = !number;
        else if (sym == '(')
            for (int depth = 1; depth && p->t.kind != TK_END;) {
                int c = p->t.kind == TK_SYM ? p->t.val : 0;
                depth += (c == '(') - (c == ')');
                advance(p);
            }
        if (!ok)
            return false;
    }
    return true;
}

#define IS_DAY(v) ((v) >= 1 && (v) <= 31)

/**
 * Sort the numbers of a parsed date into year, month and day; false when they do not fit.
 * @param p (Parser*)
 * @param y (int*)
 * @param m (int*)
 * @param d (int*)
 * @return (bool)
 */
static bool order_day(Parser* p, int* y, int* m, int* d) {
    while (p->nday < 3)
        p->day[p->nday++] = 1;
    const int* v = p->day;
    if (p->month) {
        bool day_first = IS_DAY(v[0]);
        *y             = v[day_first];
        *m             = p->month;
        *d             = v[!day_first];
    } else {
        bool year_first = p->iso || !IS_DAY(v[0]);
        *y              = v[year_first ? 0 : 2];
        *m              = v[year_first ? 1 : 0];
        *d              = v[year_first ? 2 : 1];
    }
    if (!p->iso)
        *y += *y >= 0 && *y < 50 ? 2000 : *y >= 50 && *y < 100 ? 1900 : 0;
    return *m >= 1 && *m <= 12 && IS_DAY(*d);
}

/**
 * Implement Date.parse for a string: a time value, or NaN when it is no date.
 * @param cx (JSContext*)
 * @param s (JSString*)
 * @return (f64)
 */
static f64 date_parse(JSContext* cx, JSString* s) {
    Parser p = {.s = jstr_flat(cx->rt, s), .n = jstr_len(s), .half = -1, .zhour = -1, .zmin = -1};
    advance(&p);
    int r = parse_iso(&p), y, m, d;
    if (r < 0 || (!r && !parse_loose(&p)) || !p.nday || !order_day(&p, &y, &m, &d))
        return NAN;
    int* t = p.time;
    if (p.half >= 0) {
        if (t[0] > 12)
            return NAN;
        t[0] = t[0] % 12 + p.half;
    }
    if (t[0] > 24 || t[1] > 59 || t[2] > 59 || t[3] > 999 || (t[0] == 24 && (t[1] || t[2] || t[3])))
        return NAN;
    f64 v = make_date(make_day(y, m - 1, d), make_time(t[0], t[1], t[2], t[3]));
    if (p.zsign) {
        u32 off = (u32)MAX(p.zhour, 0) * 3600u + (u32)MAX(p.zmin, 0) * 60u;
        return off > INT32_MAX ? NAN : time_clip(v - p.zsign * (off * 1000.0));
    }
    return time_clip(utc_from_local(v));
}

/**
 * Free a zone.
 * @param z (Zone*) or NULL
 * @return (void)
 */
static void act_free(Zone* z) {
    if (!z)
        return;
    free(z->at);
    free(z->type);
    free(z);
}

/**
 * Free what js_act has set, as the runtime ends.
 * @param rt (JSRuntime*)
 * @return (void)
 */
void js_acts_free(JSRuntime* rt) {
    if (acted == rt->acts.zone)
        js_act_use(NULL);
    act_free(rt->acts.zone);
    free(rt->acts.locale);
}

/**
 * Have the scripts of this thread see what those of a runtime are to.
 * @param rt (const JSRuntime*)
 * @return (void)
 */
void js_act_use(const JSRuntime* rt) {
    acted   = rt ? rt->acts.zone : NULL;
    span.lo = 1;
    span.hi = 0;
    tz_act(rt ? rt->acts.tz : NULL);
}

/**
 * Give the scripts of a runtime another usual locale and time zone.
 * @param rt (JSRuntime*)
 * @param locale (Str) empty: the usual one
 * @param name (Str) likewise, of a time zone
 * @return (bool) false: there is no such zone, and nothing has changed
 */
bool js_act(JSRuntime* rt, Str locale, Str name) {
    Zone* z            = NULL;
    const TimeZone* tz = name.n ? tz_find(name) : NULL;
    Buf b              = {0};
    if (name.n && !tz)
        return false;
    if (tz) {
        z = xcalloc(1, sizeof *z);
        snprintf(z->name, sizeof z->name, STR_FMT, STR_ARG(tz_id(tz)));
        if (!tz_file(z->name, &b) || !parse_tzif(z, (u8*)b.p, b.n)) {
            int minutes = 0;
            tz_is_offset(tz, &minutes);
            z->has_rule = true;
            z->std_off  = minutes * 60;
        }
        buf_free(&b);
    }
    act_free(rt->acts.zone);
    free(rt->acts.locale);
    rt->acts = (JSActs){.locale = locale.n ? str_dupz(locale) : NULL, .zone = z, .tz = tz};
    js_act_use(rt);
    return true;
}

static const char* const wdays[]       = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
static const char* const month_names[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                          "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

/**
 * Long English name of the local zone from the CLDR table, or "" when unknown.
 * @param dst (bool)
 * @return (const char*)
 */
static const char* zone_name(bool dst) {
    size_t lo = 0, hi = ARRAY_LEN(tz_zones);
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        int c    = strcmp(tz_zones[m].zone, acted ? acted->name : zone.name);
        if (!c) {
            const char* const* n = tz_long_names[tz_zones[m].name];
            return dst ? n[1] : n[0];
        }
        if (c < 0)
            lo = m + 1;
        else
            hi = m;
    }
    return "";
}

enum {
    FMT_FULL,
    FMT_DATE,
    FMT_TIME,
    FMT_ISO,
    FMT_UTC,
    FMT_LOCALE,
    FMT_LOCALE_DATE,
    FMT_LOCALE_TIME
};

/**
 * Format a valid time value in one of the FMT_* ways; returns a string.
 * @param cx (JSContext*)
 * @param t (f64)
 * @param how (int)
 * @return (JSValue)
 */
static JSValue format(JSContext* cx, f64 t, int how) {
    Buf b = {0};
    Fields f;
    i32 off  = 0;
    bool dst = false;
    if (how != FMT_ISO && how != FMT_UTC) {
        off = utc_offset((i64)floor(t / 1000));
        dst = span.dst;
    }
    split(t + off * 1000.0, &f);
    const char* sg = f.year < 0 ? "-" : "";
    int year = abs((int)f.year), h12 = f.hour % 12 ? f.hour % 12 : 12;
    switch (how) {
    case FMT_ISO:
        if (f.year >= 0 && f.year <= 9999)
            buf_printf(&b, "%04d", year);
        else
            buf_printf(&b, "%c%06d", f.year < 0 ? '-' : '+', year);
        buf_printf(&b, "-%02d-%02dT%02d:%02d:%02d.%03dZ", f.mon + 1, f.day, f.hour, f.min, f.sec,
                   f.ms);
        break;
    case FMT_UTC:
        buf_printf(&b, "%s, %02d %s %s%04d %02d:%02d:%02d GMT", wdays[f.wday], f.day,
                   month_names[f.mon], sg, year, f.hour, f.min, f.sec);
        break;
    case FMT_LOCALE:
    case FMT_LOCALE_DATE:
    case FMT_LOCALE_TIME:
        if (how != FMT_LOCALE_TIME)
            buf_printf(&b, "%d/%d/%d", f.mon + 1, f.day, f.year <= 0 ? 1 + year : year);
        if (how == FMT_LOCALE)
            buf_puts(&b, S(", "));
        if (how != FMT_LOCALE_DATE)
            buf_printf(&b, "%d:%02d:%02d %s", h12, f.min, f.sec, f.hour < 12 ? "AM" : "PM");
        break;
    default:
        if (how != FMT_TIME)
            buf_printf(&b, "%s %s %02d %s%04d", wdays[f.wday], month_names[f.mon], f.day, sg, year);
        if (how == FMT_FULL)
            buf_putc(&b, ' ');
        if (how != FMT_DATE) {
            int m            = abs(off) / 60;
            const char* name = zone_name(dst);
            buf_printf(&b, "%02d:%02d:%02d GMT%c%02d%02d ", f.hour, f.min, f.sec,
                       off < 0 ? '-' : '+', m / 60, m % 60);
            if (*name)
                buf_printf(&b, "(%s)", name);
            else
                buf_printf(&b, "(GMT%c%02d:%02d)", off < 0 ? '-' : '+', m / 60, m % 60);
        }
    }
    JSValue r = js_string(cx, buf_str(&b));
    buf_free(&b);
    return r;
}

/**
 * Create a Date object with the time value t.
 * @param cx (JSContext*)
 * @param t (f64)
 * @param proto (JSValue)
 * @return (JSValue)
 */
static JSValue new_date(JSContext* cx, f64 t, JSValue proto) {
    JSBoxObj* b = (JSBoxObj*)jo_new_class(cx, C_DATE, sizeof(JSBoxObj), proto);
    b->v        = js_number(t);
    return vcell(b);
}

/**
 * Compute the time value of the arguments year to ms.
 * It applies the defaults and the two-digit year rule that the constructor and Date.UTC share.
 * @param c (JSCall*)
 * @param t (f64*)
 * @return (bool)
 */
static bool from_parts(JSCall* c, f64* t) {
    f64 v[7] = {NAN, 0, 1, 0, 0, 0, 0};
    for (int i = 0; i < MIN(c->argc, 7); i++)
        if (!jv_to_num(c->cx, c->argv[i], &v[i]))
            return false;
    f64 y = trunc(v[0]);
    if (y >= 0 && y <= 99)
        v[0] = 1900 + y;
    *t = make_date(make_day(v[0], v[1], v[2]), make_time(v[3], v[4], v[5], v[6]));
    return true;
}

/**
 * Implement the Date constructor; called without new it returns the current time as text.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue date_ctor(JSCall* c) {
    JSContext* cx = c->cx;
    f64 t;
    if (js_is_undefined(c->new_target))
        return format(cx, floor(wall_ms()), FMT_FULL);
    if (c->argc == 0)
        t = floor(wall_ms());
    else if (c->argc == 1) {
        JSValue v = c->argv[0];
        if (v_class(v, C_DATE))
            t = js_as_number(as_box(v)->v);
        else {
            v = TRY(jv_to_primitive(cx, v, 0));
            if (v_str(v))
                t = date_parse(cx, as_str(v));
            else if (!jv_to_num(cx, v, &t))
                return JS_EXCEPTION;
            else
                t = time_clip(t);
        }
    } else {
        if (!from_parts(c, &t))
            return JS_EXCEPTION;
        t = time_clip(utc_from_local(t));
    }
    return new_date(cx, t, TRY(jo_create_from_ctor(cx, c->new_target, I_DatePrototype)));
}

/**
 * Implement Date.now.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue date_now(JSCall* c) { return js_number(floor(wall_ms())); }

/**
 * Implement Date.parse.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue date_parse_fn(JSCall* c) {
    return js_number(date_parse(c->cx, as_str(TRY(jv_to_str(c->cx, ARG(0))))));
}

/**
 * Implement Date.UTC.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue date_utc(JSCall* c) {
    f64 t;
    return from_parts(c, &t) ? js_number(time_clip(t)) : JS_EXCEPTION;
}

/**
 * Read the time value of `this`; false with a TypeError pending when it is no Date.
 * @param c (JSCall*)
 * @param t (f64*)
 * @return (bool)
 */
static bool this_time(JSCall* c, f64* t) {
    if (UNLIKELY(!v_class(c->this_val, C_DATE))) {
        jerr_type(c->cx, "this is not a Date object.");
        return false;
    }
    *t = js_as_number(as_box(c->this_val)->v);
    return true;
}

enum {
    G_YEAR,
    G_MONTH,
    G_DATE,
    G_DAY,
    G_HOURS,
    G_MINUTES,
    G_SECONDS,
    G_MS,
    G_YY,
    G_TIME,
    G_OFFSET
};

enum { UTC_ = 32 };

/**
 * Implement the getters of Date, local and UTC.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue get(JSCall* c) {
    f64 t;
    if (!this_time(c, &t))
        return JS_EXCEPTION;
    int what = c->magic & 31;
    if (what == G_TIME || isnan(t))
        return js_number(t);
    if (what == G_OFFSET)
        return js_int((i32)trunc((t - local_from_utc(t)) / 60000));
    Fields f;
    split(c->magic & UTC_ ? t : local_from_utc(t), &f);
    switch (what) {
    case G_YEAR:
        return js_int((i32)f.year);
    case G_MONTH:
        return js_int(f.mon);
    case G_DATE:
        return js_int(f.day);
    case G_DAY:
        return js_int(f.wday);
    case G_HOURS:
        return js_int(f.hour);
    case G_MINUTES:
        return js_int(f.min);
    case G_SECONDS:
        return js_int(f.sec);
    case G_MS:
        return js_int(f.ms);
    default:
        return js_int((i32)f.year - 1900);
    }
}

/**
 * Set the time value of `this`, clipped, and return it.
 * @param c (JSCall*)
 * @param t (f64)
 * @return (JSValue)
 */
static JSValue store(JSCall* c, f64 t) { return as_box(c->this_val)->v = js_number(time_clip(t)); }

/**
 * Implement Date.prototype.setTime.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue set_time(JSCall* c) {
    f64 t;
    if (!this_time(c, &t) || !jv_to_num(c->cx, ARG(0), &t))
        return JS_EXCEPTION;
    return store(c, t);
}

/**
 * Implement the setters, which replace a run of fields.
 * magic is the first one
 *  how many << 8
 *  UTC_.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue set(JSCall* c) {
    f64 t, a[4];
    if (!this_time(c, &t))
        return JS_EXCEPTION;
    int first = c->magic & 31, n = c->magic >> 8, argc = CLAMP(c->argc, 1, n);
    bool utc = c->magic & UTC_;
    for (int i = 0; i < argc; i++)
        if (!jv_to_num(c->cx, ARG(i), &a[i]))
            return JS_EXCEPTION;
    if (isnan(t)) {
        if (first != G_YEAR)
            return js_number(NAN);
        t = 0;
    } else if (!utc)
        t = local_from_utc(t);
    Fields f;
    split(t, &f);
    f64 v[8] = {(f64)f.year, f.mon, f.day, 0, f.hour, f.min, f.sec, f.ms};
    for (int i = 0; i < argc; i++)
        v[first + i] = a[i];
    f64 r = make_date(make_day(v[G_YEAR], v[G_MONTH], v[G_DATE]),
                      make_time(v[G_HOURS], v[G_MINUTES], v[G_SECONDS], v[G_MS]));
    return store(c, utc ? r : utc_from_local(r));
}

/**
 * Implement Date.prototype.setYear, where 0 to 99 mean 1900 to 1999.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue set_year(JSCall* c) {
    f64 t, y;
    if (!this_time(c, &t) || !jv_to_num(c->cx, ARG(0), &y))
        return JS_EXCEPTION;
    if (isnan(y))
        return store(c, NAN);
    t = isnan(t) ? 0 : local_from_utc(t);
    y = trunc(y);
    if (y >= 0 && y <= 99)
        y += 1900;
    Fields f;
    split(t, &f);
    return store(
        c, utc_from_local(make_date(make_day(y, f.mon, f.day), t - floor(t / DAY_MS) * DAY_MS)));
}

/**
 * Implement toString, toISOString, toLocaleString and the other Date formats.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue to_string(JSCall* c) {
    static const char* const names[] = {"toString",           "toDateString",      "toTimeString",
                                        "toISOString",        "toUTCString",       "toLocaleString",
                                        "toLocaleDateString", "toLocaleTimeString"};
    JSContext* cx                    = c->cx;
    char nm[48];
    if (!v_class(c->this_val, C_DATE)) {
        snprintf(nm, sizeof nm, "Date.prototype.%s", names[c->magic]);
        return jb_incompatible(cx, nm, c->this_val);
    }
    f64 t = js_as_number(as_box(c->this_val)->v);
    if (isnan(t))
        return c->magic == FMT_ISO ? jerr_range(cx, "Invalid time value") : CSTR("Invalid Date");
    return format(cx, t, c->magic);
}

/**
 * Return the text of a date whatever the page has made of its toString.
 * @param cx (JSContext*)
 * @param date (JSValue) of class C_DATE
 * @return (JSValue)
 */
JSValue jdate_text(JSContext* cx, JSValue date) {
    const f64 t = js_as_number(as_box(date)->v);
    return isnan(t) ? CSTR("Invalid Date") : format(cx, t, 0);
}

/**
 * Implement Date.prototype.toJSON.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue to_json(JSCall* c) {
    JSContext* cx = c->cx;
    JSValue o = TRY(js_to_object(cx, c->this_val)), tv = TRY(jv_to_primitive(cx, o, 1));
    if (js_is_number(tv) && !isfinite(js_as_number(tv)))
        return JS_NULL;
    return jv_invoke(cx, o, atom_c(cx->rt, "toISOString"), 0, NULL);
}

/**
 * Implement Date.prototype[@@toPrimitive], where the default hint means string.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue to_primitive(JSCall* c) {
    JSContext* cx = c->cx;
    JSValue o = c->this_val, hint = ARG(0);
    if (!v_obj(o))
        return jb_incompatible(cx, "Date.prototype [ @@toPrimitive ]", o);
    int str = v_str(hint) ? js_strict_equals(hint, AK(string)) || js_strict_equals(hint, AK(dflt))
                                ? 1
                            : js_strict_equals(hint, AK(number)) ? 0
                                                                 : -1
                          : -1;
    if (str < 0)
        return v_str(hint)
                   ? jerr_type(cx, "Invalid hint: " STR_FMT, STR_ARG(js_str_atomic(cx, hint)))
                   : jerr_value(cx, JS_TYPE_ERROR, "Invalid hint: %s", hint);
    for (int i = 0; i < 2; i++) {
        JSValue f = TRY(jo_get(cx, as_obj(o), (i == 0) == str ? AK(toString) : AK(valueOf), o));
        if (!jv_is_callable(f))
            continue;
        JSValue r = TRY(jv_call(cx, f, o, 0, NULL));
        if (!v_obj(r))
            return r;
    }
    return jerr_type(cx, "Cannot convert object to primitive value");
}

/**
 * Create a Date from milliseconds since 1970, clipped to the valid range.
 * @param cx (JSContext*)
 * @param ms (f64)
 * @return (JSValue)
 */
JSValue js_date(JSContext* cx, f64 ms) {
    return new_date(cx, time_clip(ms), cx->in[I_DatePrototype]);
}

/**
 * Time value of a Date object in milliseconds, NaN for any other value.
 * @param v (JSValue)
 * @return (f64)
 */
f64 js_date_value(JSValue v) { return v_class(v, C_DATE) ? js_as_number(as_box(v)->v) : NAN; }

/**
 * Create the Date constructor and its prototype.
 * @param cx (JSContext*)
 * @return (void)
 */
void js_init_date(JSContext* cx) {
    JSValue f = jb_class(cx, "Date", date_ctor, 7, 0, JB_CTOR, I_Date, I_DatePrototype,
                         JS_UNDEFINED, JS_UNDEFINED),
            p = cx->in[I_DatePrototype];
    static const JSPropDef st[] = {JS_METHOD("now", date_now, 0, 0),
                                   JS_METHOD("parse", date_parse_fn, 1, 0),
                                   JS_METHOD("UTC", date_utc, 7, 0)};
    JB_PROPS(cx, f, st);
#define GET2(n, g) JS_METHOD("get" n, get, 0, g), JS_METHOD("getUTC" n, get, 0, (g) | UTC_)
#define SET2(n, g, k)                                                                              \
    JS_METHOD("set" n, set, k, (g) | (k) << 8), JS_METHOD("setUTC" n, set, k, (g) | (k) << 8 | UTC_)
    static const JSPropDef pd[] = {
        JS_METHOD("toString", to_string, 0, FMT_FULL),
        JS_METHOD("toDateString", to_string, 0, FMT_DATE),
        JS_METHOD("toTimeString", to_string, 0, FMT_TIME),
        JS_METHOD("toISOString", to_string, 0, FMT_ISO),
        JS_METHOD("toUTCString", to_string, 0, FMT_UTC),
        GET2("Date", G_DATE),
        GET2("Day", G_DAY),
        GET2("FullYear", G_YEAR),
        GET2("Hours", G_HOURS),
        GET2("Milliseconds", G_MS),
        GET2("Minutes", G_MINUTES),
        GET2("Month", G_MONTH),
        GET2("Seconds", G_SECONDS),
        JS_METHOD("getTime", get, 0, G_TIME),
        JS_METHOD("getTimezoneOffset", get, 0, G_OFFSET),
        JS_METHOD("getYear", get, 0, G_YY),
        SET2("Date", G_DATE, 1),
        SET2("FullYear", G_YEAR, 3),
        SET2("Hours", G_HOURS, 4),
        SET2("Milliseconds", G_MS, 1),
        SET2("Minutes", G_MINUTES, 3),
        SET2("Month", G_MONTH, 2),
        SET2("Seconds", G_SECONDS, 2),
        JS_METHOD("setTime", set_time, 1, 0),
        JS_METHOD("setYear", set_year, 1, 0),
        JS_METHOD("valueOf", get, 0, G_TIME),
        JS_METHOD("toJSON", to_json, 1, 0),
        JS_METHOD("toLocaleString", to_string, 0, FMT_LOCALE),
        JS_METHOD("toLocaleDateString", to_string, 0, FMT_LOCALE_DATE),
        JS_METHOD("toLocaleTimeString", to_string, 0, FMT_LOCALE_TIME),
        {.name   = "@@toPrimitive",
         .kind   = JS_DEF_METHOD,
         .attrs  = JS_CONFIGURABLE,
         .fn     = to_primitive,
         .length = 1},
    };
    JB_PROPS(cx, p, pd);
    jo_define(cx, as_obj(p), atom_c(cx->rt, "toGMTString"),
              &PD_DATA(jv_get(cx, p, atom_c(cx->rt, "toUTCString")), PA_WC));
}
