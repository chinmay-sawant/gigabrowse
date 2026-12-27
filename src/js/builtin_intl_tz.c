#include "builtin_temporal.h"
#include "os.h"
#include <limits.h>

typedef struct Rule {
    char kind;
    int m, w, d, time;
} Rule;

struct TimeZone {
    TimeZone* next;
    Str id, primary;
    bool fixed;
    int minutes;
    int n, ntypes;
    i64* at;
    u8* type;

    struct {
        i32 off;
        bool dst;
    } types[256];

    bool rule, has_dst;
    i32 std_off, dst_off;
    Rule start, end;
};

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static TimeZone* table[256];

typedef struct Cur {
    const char *p, *end;
} Cur;

/**
 * Return the next character, or 0 at the end.
 * @param c (const Cur*)
 * @return (int)
 */
static int peek(const Cur* c) { return c->p < c->end ? (u8)*c->p : 0; }

/**
 * Read a decimal number, stopping once it reaches 100000.
 * @param c (Cur*)
 * @return (int)
 */
static int num(Cur* c) {
    int v = 0;
    while (ch_digit(peek(c)) && v < 100000)
        v = v * 10 + *c->p++ - '0';
    return v;
}

/**
 * Skip a zone abbreviation; false if it is shorter than three characters.
 * @param c (Cur*)
 * @return (bool)
 */
static bool name(Cur* c) {
    const char* s = c->p;
    if (peek(c) == '<') {
        while (peek(c) && peek(c) != '>')
            c->p++;
        if (!peek(c))
            return false;
        c->p++;
    } else
        while (ch_alpha(peek(c)))
            c->p++;
    return c->p - s >= 3;
}

/**
 * Read [+-]h[:m[:s]] and return it in seconds.
 * @param c (Cur*)
 * @return (i32)
 */
static i32 hms(Cur* c) {
    int sign = 1, v = 0;
    if (peek(c) == '-' || peek(c) == '+')
        sign = *c->p++ == '-' ? -1 : 1;
    for (int unit = 3600; unit; unit = unit == 3600 ? 60 : unit == 60) {
        int k = num(c);
        v += MIN(k, 200) * unit;
        if (unit == 1 || peek(c) != ':')
            break;
        c->p++;
    }
    return sign * v;
}

/**
 * Read ",date[/time]" of a POSIX TZ string into r; false when malformed.
 * @param c (Cur*)
 * @param r (Rule*)
 * @return (bool)
 */
static bool rule(Cur* c, Rule* r) {
    if (peek(c) != ',')
        return false;
    c->p++;
    r->kind = peek(c) == 'M' ? 'M' : peek(c) == 'J' ? 'J' : 'D';
    if (r->kind != 'D')
        c->p++;
    r->d = num(c);
    if (r->kind == 'M') {
        r->m = r->d;
        if (peek(c) != '.')
            return false;
        c->p++;
        r->w = num(c);
        if (peek(c) != '.')
            return false;
        c->p++;
        r->d = num(c);
        if (r->m < 1 || r->m > 12 || r->w < 1 || r->w > 5 || r->d > 6)
            return false;
    } else if (r->d > 365)
        return false;
    r->time = 7200;
    if (peek(c) == '/') {
        c->p++;
        r->time = hms(c);
    }
    return true;
}

/**
 * Read a POSIX TZ string into the offsets and rules of z; false when malformed.
 * @param z (TimeZone*)
 * @param s (Str)
 * @return (bool)
 */
static bool posix_tz(TimeZone* z, Str s) {
    Cur c = {s.p, s.p + s.n};
    if (!name(&c))
        return false;
    z->std_off = -hms(&c);
    if (!peek(&c))
        return true;
    if (!name(&c))
        return false;
    z->dst_off        = peek(&c) && peek(&c) != ',' ? -hms(&c) : z->std_off + 3600;
    return z->has_dst = rule(&c, &z->start) && rule(&c, &z->end);
}

/**
 * Whether y is a leap year of the Gregorian calendar.
 * @param y (i64)
 * @return (bool)
 */
static bool leap(i64 y) { return y % 4 == 0 && (y % 100 || y % 400 == 0); }

/**
 * Instant at which a rule takes effect in year y; `off` is in force before it.
 * @param r (const Rule*)
 * @param y (i64)
 * @param off (i32)
 * @return (i64)
 */
static i64 rule_time(const Rule* r, i64 y, i32 off) {
    i64 day = iso_days(y, 1, 1);
    if (r->kind == 'D')
        day += r->d;
    else if (r->kind == 'J')
        day += r->d - 1 + (leap(y) && r->d >= 60);
    else {
        static const u16 before[] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334, 365};
        i64 first                 = day + before[r->m - 1] + (leap(y) && r->m > 2),
            last                  = day + before[r->m] + (leap(y) && r->m >= 2);
        int wd                    = (int)(((first + 4) % 7 + 7) % 7);
        day                       = first + (r->d - wd + 7) % 7 + (r->w - 1) * 7;
        while (day >= last)
            day -= 7;
    }
    return day * 86400 + r->time - off;
}

/**
 * Gregorian year of an instant in UTC.
 * @param t (i64)
 * @return (i64)
 */
static i64 year_of(i64 t) { return iso_from_days(t / 86400 - (t % 86400 < 0)).y; }

/**
 * Offset in seconds that the POSIX rule gives at instant t; *dst tells if it is DST.
 * @param z (const TimeZone*)
 * @param t (i64)
 * @param dst (bool*)
 * @return (i32)
 */
static i32 rule_offset(const TimeZone* z, i64 t, bool* dst) {
    bool d = false;
    if (z->has_dst) {
        i64 y = year_of(t + z->std_off), a = rule_time(&z->start, y, z->std_off),
            b = rule_time(&z->end, y, z->dst_off);
        d     = a < b ? t >= a && t < b : t >= a || t < b;
    }
    *dst = d;
    return d ? z->dst_off : z->std_off;
}

/**
 * Read a big-endian 64-bit integer.
 * @param p (const u8*)
 * @return (i64)
 */
static i64 be64(const u8* p) { return (i64)((u64)load_be32(p) << 32 | load_be32(p + 4)); }

/**
 * Read a TZif file (RFC 9636) into z; false when malformed.
 * @param z (TimeZone*)
 * @param p (const u8*)
 * @param n (size_t)
 * @return (bool)
 */
static bool tzif(TimeZone* z, const u8* p, size_t n) {
    for (int size = 4;; size = 8) {
        if (n < 44 || memcmp(p, "TZif", 4))
            return false;
        u64 isut = load_be32(p + 20), isstd = load_be32(p + 24), leaps = load_be32(p + 28),
            times = load_be32(p + 32), types = load_be32(p + 36), chars = load_be32(p + 40);
        u64 body =
            times * (u64)(size + 1) + types * 6 + chars + leaps * (u64)(size + 4) + isstd + isut;
        if (n - 44 < body || !types || types > 256)
            return false;
        if (size == 4 && p[4] >= '2') {
            p += 44 + body;
            n -= 44 + body;
            continue;
        }
        const u8 *at = p + 44, *ty = at + times * (u64)size, *info = ty + times;
        z->n      = (int)times;
        z->ntypes = (int)types;
        z->at     = xmalloc((times + 1) * sizeof(i64));
        z->type   = xmalloc(times + 1);
        for (u64 i = 0; i < times; i++) {
            z->at[i]   = size == 8 ? be64(at + i * 8) : (i32)load_be32(at + i * 4);
            z->type[i] = ty[i] < types ? ty[i] : 0;
        }
        for (u64 i = 0; i < types; i++) {
            z->types[i].off = (i32)load_be32(info + i * 6);
            z->types[i].dst = info[i * 6 + 4];
        }
        const char *f = (const char*)p + 44 + body,
                   *e = n - 44 - body > 1 ? memchr(f + 1, '\n', n - 45 - body) : NULL;
        z->rule = size == 8 && e && e > f + 1 && posix_tz(z, (Str){f + 1, (size_t)(e - f - 1)});
        return true;
    }
}

/**
 * Parse +hh, +hhmm or +hh:mm into minutes; INT_MIN when s is something else.
 * @param s (Str)
 * @return (int)
 */
static int offset_minutes(Str s) {
    if (s.n != 3 && s.n != 5 && s.n != 6)
        return INT_MIN;
    if ((s.p[0] != '+' && s.p[0] != '-') || (s.n == 6 && s.p[3] != ':'))
        return INT_MIN;
    int v[4] = {0}, k = 0;
    for (size_t i = 1; i < s.n; i++) {
        if (i == 3 && s.n == 6)
            continue;
        if (!ch_digit(s.p[i]))
            return INT_MIN;
        v[k++] = s.p[i] - '0';
    }
    int h = v[0] * 10 + v[1], m = v[2] * 10 + v[3];
    return h > 23 || m > 59 ? INT_MIN : (s.p[0] == '-' ? -1 : 1) * (h * 60 + m);
}

static struct {
    bool (*file)(const char* zone, Buf* out);
    char system[256];
} elsewhere;

/**
 * Keep the zone of the system as it is now and read all others through a function.
 * @param file (bool (*)(const char* zone, Buf* out)) any thread calls it
 * @return (void)
 */
void js_zones_elsewhere(bool (*file)(const char* zone, Buf* out)) {
    tz_system();
    os_zone_name(elsewhere.system, sizeof elsewhere.system);
    elsewhere.file = file;
}

/**
 * Create a zone from the system's files, or a fixed one for minutes other than INT_MIN; or NULL.
 * @param id (Str)
 * @param primary (Str)
 * @param minutes (int)
 * @return (TimeZone*)
 */
static TimeZone* load(Str id, Str primary, int minutes) {
    TimeZone* z = xmalloc(sizeof *z);
    memset(z, 0, sizeof *z);
    z->rule = true;
    if (minutes != INT_MIN) {
        char b[8];
        int m = abs(minutes);
        snprintf(b, sizeof b, "%c%02d:%02d", minutes < 0 ? '-' : '+', m / 60, m % 60);
        z->fixed   = true;
        z->minutes = minutes;
        z->std_off = minutes * 60;
        z->id = z->primary = str_c(str_dupz(str_c(b)));
        return z;
    }
    z->id      = id;
    z->primary = primary;
    if (str_eq(primary, S("UTC")))
        return z;
    for (int i = 0; i < 2; i++) {
        char name[256];
        Str f = i ? primary : id;
        Buf b = {0};
        snprintf(name, sizeof name, STR_FMT, STR_ARG(f));
        bool ok = tz_file(name, &b) && tzif(z, (const u8*)b.p, b.n);
        buf_free(&b);
        if (ok)
            return z;
    }
    free(z);
    return NULL;
}

/**
 * Find a zone by identifier in any case, or by offset; NULL when unknown. It lives forever.
 * @param s (Str)
 * @return (const TimeZone*)
 */
const TimeZone* tz_find(Str s) {
    char low[64];
    if (!s.n || s.n >= sizeof low)
        return NULL;
    int minutes = offset_minutes(s);
    Str id = {0}, primary = {0};
    if (minutes == INT_MIN) {
        if (s.p[0] == '+' || s.p[0] == '-')
            return NULL;
        for (size_t i = 0; i < s.n; i++)
            low[i] = (char)ch_lower((u8)s.p[i]);
        Str v = isup("zp/%.*s", (int)s.n, low);
        if (!v.n)
            return NULL;
        id      = ifield(v, 0);
        primary = ifields(v) > 1 ? ifield(v, 1) : id;
    }
    u32 h = minutes == INT_MIN ? 5381 : (u32)minutes;
    for (size_t i = 0; i < id.n; i++)
        h = h * 33 + (u8)id.p[i];
    TimeZone **slot = &table[h & 255], *z;
    pthread_mutex_lock(&lock);
    for (z = *slot; z; z = z->next)
        if (minutes == INT_MIN ? !z->fixed && str_eq(z->id, id) : z->fixed && z->minutes == minutes)
            break;
    if (!z && (z = load(id, primary, minutes))) {
        z->next = *slot;
        *slot   = z;
    }
    pthread_mutex_unlock(&lock);
    return z;
}

/**
 * Return the zone UTC.
 * @return (const TimeZone*)
 */
const TimeZone* tz_utc(void) { return tz_find(S("UTC")); }

static _Thread_local const TimeZone* acted;

/**
 * Have this thread take a zone for that of the system.
 * @param z (const TimeZone*) NULL: no more
 * @return (void)
 */
void tz_act(const TimeZone* z) { acted = z; }

/**
 * Read the file of a zone, wherever this process gets those.
 * @param name (const char*)
 * @param out (Buf*)
 * @return (bool)
 */
bool tz_file(const char* name, Buf* out) {
    return (elsewhere.file ? elsewhere.file : os_zone_file)(name, out);
}

/**
 * Return the zone named by TZ or /etc/localtime, or UTC when that is unknown.
 * @return (const TimeZone*)
 */
const TimeZone* tz_system(void) {
    if (acted)
        return acted;
    const char* env = getenv("TZ");
    char name[1024];
    if (env)
        snprintf(name, sizeof name, "%s", env + (*env == ':'));
    else if (elsewhere.file)
        snprintf(name, sizeof name, "%s", elsewhere.system);
    else
        os_zone_name(name, sizeof name);
    const char* n     = strstr(name, "zoneinfo/");
    const TimeZone* z = tz_find(str_c(n ? n + 9 : name));
    return z ? z : tz_utc();
}

/**
 * Identifier of a zone in normalized case.
 * @param z (const TimeZone*)
 * @return (Str)
 */
Str tz_id(const TimeZone* z) { return z->id; }

/**
 * Primary identifier of a zone, which its links share.
 * @param z (const TimeZone*)
 * @return (Str)
 */
Str tz_primary(const TimeZone* z) { return z->primary; }

/**
 * Whether the zone is a fixed offset; sets *minutes to it unless NULL.
 * @param z (const TimeZone*)
 * @param minutes (int*)
 * @return (bool)
 */
bool tz_is_offset(const TimeZone* z, int* minutes) {
    if (minutes)
        *minutes = z->minutes;
    return z->fixed;
}

/**
 * Type in force before the first transition: the first one that is not DST.
 * @param z (const TimeZone*)
 * @return (int)
 */
static int before_first(const TimeZone* z) {
    for (int i = 0; i < z->ntypes; i++)
        if (!z->types[i].dst)
            return i;
    return 0;
}

/**
 * Offset from UTC in seconds at instant t; *dst tells whether it is DST, unless NULL.
 * @param z (const TimeZone*)
 * @param t (i64)
 * @param dst (bool*)
 * @return (int)
 */
int tz_offset(const TimeZone* z, i64 t, bool* dst) {
    bool dummy;
    if (!dst)
        dst = &dummy;
    if (z->ntypes && (z->n == 0 ? !z->rule : t < z->at[z->n - 1] || !z->rule)) {
        int lo = 0, hi = z->n;
        while (lo < hi) {
            int m = (lo + hi) / 2;
            if (z->at[m] <= t)
                lo = m + 1;
            else
                hi = m;
        }
        int k = lo ? z->type[lo - 1] : before_first(z);
        *dst  = z->types[k].dst;
        return z->types[k].off;
    }
    return rule_offset(z, t, dst);
}

/**
 * Whether the offset changes at instant t.
 * @param z (const TimeZone*)
 * @param t (i64)
 * @return (bool)
 */
static bool changes(const TimeZone* z, i64 t) {
    return tz_offset(z, t, NULL) != tz_offset(z, t - 1, NULL);
}

/**
 * Find the next or previous change of offset strictly after or before t; false if none.
 * @param z (const TimeZone*)
 * @param t (i64)
 * @param next (bool)
 * @param out (i64*)
 * @return (bool)
 */
bool tz_transition(const TimeZone* z, i64 t, bool next, i64* out) {
    i64 last   = z->n ? z->at[z->n - 1] : INT64_MIN;
    bool rules = z->rule && z->has_dst;
    if (next) {
        for (int i = 0; i < z->n; i++)
            if (z->at[i] > t && changes(z, z->at[i])) {
                *out = z->at[i];
                return true;
            }
        if (rules)
            for (i64 y = year_of(MAX(t, last)) - 1, k = 0; k < 4; k++, y++) {
                i64 a = rule_time(&z->start, y, z->std_off), b = rule_time(&z->end, y, z->dst_off),
                    x[2] = {MIN(a, b), MAX(a, b)};
                for (int i = 0; i < 2; i++)
                    if (x[i] > t && x[i] > last && changes(z, x[i])) {
                        *out = x[i];
                        return true;
                    }
            }
        return false;
    }
    if (rules && t > last)
        for (i64 y = year_of(t) + 1, k = 0; k < 4; k++, y--) {
            i64 a = rule_time(&z->start, y, z->std_off), b = rule_time(&z->end, y, z->dst_off),
                x[2] = {MAX(a, b), MIN(a, b)};
            for (int i = 0; i < 2; i++)
                if (x[i] < t && x[i] > last && changes(z, x[i])) {
                    *out = x[i];
                    return true;
                }
        }
    for (int i = z->n; i--;)
        if (z->at[i] < t && changes(z, z->at[i])) {
            *out = z->at[i];
            return true;
        }
    return false;
}
