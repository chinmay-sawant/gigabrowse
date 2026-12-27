#include "http.h"
#include <stdio.h>

enum { MAX_VARIANTS = 4 };

typedef struct Slot {
    Str key;
    CacheEnt* vars;
    struct Slot *prev, *next;
    size_t size;
} Slot;

struct HttpCache {
    char* dir;
    Workers* w;
    size_t disk_max, mem_max, used, written;
    Map idx;
    Slot *head, *tail;
};

/**
 * Write a file with mode 0600 through a temporary name and a rename; false leaves path as it was.
 * @param path (const char*)
 * @param d (Str)
 * @return (bool)
 */
bool write_atomic(const char* path, Str d) {
    Buf t = {0};
    buf_printf(&t, "%s.tmp%d", path, os_pid());
    buf_putc(&t, 0);
    int fd  = os_open(t.p, OS_WRITE | OS_CREATE | OS_EMPTY);
    bool ok = fd >= 0 && os_write(fd, d.p, d.n);
    if (fd >= 0)
        ok = os_close(fd) && ok;
    ok = ok && os_rename(t.p, path);
    if (!ok && fd >= 0)
        os_remove(t.p);
    buf_free(&t);
    return ok;
}

/**
 * Append a u32 in host byte order, as rd_u32 reads it.
 * @param b (Buf*)
 * @param v (u32)
 * @return (void)
 */
void ser_u32(Buf* b, u32 v) { buf_put(b, &v, 4); }

/**
 * Append a double in host byte order, as rd_f64 reads it.
 * @param b (Buf*)
 * @param v (f64)
 * @return (void)
 */
void ser_f64(Buf* b, f64 v) { buf_put(b, &v, 8); }

/**
 * Append a string with a u32 length in front, as rd_str reads it.
 * @param b (Buf*)
 * @param s (Str)
 * @return (void)
 */
void ser_str(Buf* b, Str s) {
    ser_u32(b, (u32)s.n);
    buf_puts(b, s);
}

/**
 * Take n bytes off the reader as a borrowed slice; sets bad and returns empty when short.
 * @param r (Reader*)
 * @param n (size_t)
 * @return (Str)
 */
static Str rd_take(Reader* r, size_t n) {
    if (r->bad || r->s.n < n) {
        r->bad = true;
        return (Str){0};
    }
    Str t = str_sub(r->s, 0, n);
    r->s  = str_sub(r->s, n, r->s.n);
    return t;
}

/**
 * Read a u32 written by ser_u32; 0 with bad set when the input is short.
 * @param r (Reader*)
 * @return (u32)
 */
u32 rd_u32(Reader* r) {
    u32 v = 0;
    Str t = rd_take(r, 4);
    if (!r->bad)
        memcpy(&v, t.p, 4);
    return v;
}

/**
 * Read a double written by ser_f64; 0 with bad set when the input is short.
 * @param r (Reader*)
 * @return (f64)
 */
f64 rd_f64(Reader* r) {
    f64 v = 0;
    Str t = rd_take(r, 8);
    if (!r->bad)
        memcpy(&v, t.p, 8);
    return v;
}

/**
 * Read a string written by ser_str as a slice of the input; empty with bad set when short.
 * @param r (Reader*)
 * @return (Str)
 */
Str rd_str(Reader* r) {
    u32 n = rd_u32(r);
    return rd_take(r, n);
}

/**
 * Read up to maxd decimal digits at *i, advancing it; false when there is none.
 * @param s (Str)
 * @param i (size_t*)
 * @param v (int*)
 * @param maxd (int)
 * @return (bool)
 */
static bool two(Str s, size_t* i, int* v, int maxd) {
    size_t a = *i;
    *v       = 0;
    while (*i < s.n && ch_digit(s.p[*i]) && *i - a < (size_t)maxd)
        *v = *v * 10 + (s.p[(*i)++] - '0');
    return *i > a;
}

/**
 * Return the number of the month from 0, by its first three letters in any case, or -1.
 * @param s (Str)
 * @return (int)
 */
static int month_index(Str s) {
    static const char names[] = "janfebmaraprmayjunjulaugsepoctnovdec";
    for (int k = 0; s.n == 3 && k < 12; k++)
        if (str_ieq(s, str_n(names + 3 * k, 3)))
            return k;
    return -1;
}

/**
 * Return a UTC date in Unix milliseconds, NAN when a field is out of range; mo counts from 0.
 * @param y (int)
 * @param mo (int)
 * @param d (int)
 * @param h (int)
 * @param m (int)
 * @param sec (int)
 * @return (f64)
 */
static f64 utc_ms(int y, int mo, int d, int h, int m, int sec) {
    if (d < 1 || d > 31 || mo < 0 || y < 1601 || h < 0 || h > 23 || m > 59 || sec > 60)
        return NAN;
    i64 yy = mo < 2 ? y - 1 : y, era = yy / 400, yoe = yy - era * 400,
        doy  = (153 * (mo + (mo > 1 ? -2 : 10)) + 2) / 5 + d - 1;
    i64 days = era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
    return (f64)(days * 86400 + h * 3600 + m * 60 + sec) * 1000;
}

/**
 * Parse an IMF-fixdate, RFC 850 or asctime date into Unix milliseconds; NAN when malformed.
 * @param s (Str)
 * @return (f64)
 */
f64 http_date(Str s) {
    int d = -1, mo = -1, y = -1, h = -1, m = 0, sec = 0;
    for (size_t i = 0; i < s.n;) {
        size_t at = i;
        if (ch_digit(s.p[i])) {
            int v;
            two(s, &i, &v, 4);
            if (i < s.n && s.p[i] == ':' && h < 0) {
                h = v;
                i++;
                if (!two(s, &i, &m, 2) || i >= s.n || s.p[i] != ':')
                    return NAN;
                i++;
                if (!two(s, &i, &sec, 2))
                    return NAN;
            } else if (d < 0 && i - at <= 2)
                d = v;
            else if (y < 0)
                y = i - at <= 2 ? v + (v < 70 ? 2000 : 1900) : v;
            else
                return NAN;
        } else if (ch_alpha(s.p[i])) {
            while (i < s.n && ch_alpha(s.p[i]))
                i++;
            if (mo < 0)
                mo = month_index(str_sub(s, at, i));
        } else
            i++;
    }
    return utc_ms(y, mo, d, h, m, sec);
}

/**
 * Append a time in Unix milliseconds as an IMF-fixdate.
 * @param ms (f64)
 * @param out (Buf*)
 * @return (void)
 */
void http_date_put(f64 ms, Buf* out) {
    static const char *const wd[]        = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"},
                             *const mn[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                            "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    i64 t = (i64)floor(ms / 1000), days = t / 86400, rem = t % 86400;
    if (rem < 0) {
        rem += 86400;
        days--;
    }
    i64 z = days + 719468, era = (z >= 0 ? z : z - 146096) / 146097, doe = z - era * 146097,
        yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    i64 doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153,
        d = doy - (153 * mp + 2) / 5 + 1, mo = mp < 10 ? mp + 2 : mp - 10,
        y = yoe + era * 400 + (mo < 2);
    buf_printf(out, "%s, %02d %s %04d %02d:%02d:%02d GMT", wd[((days % 7) + 11) % 7], (int)d,
               mn[mo], (int)y, (int)(rem / 3600), (int)(rem / 60 % 60), (int)(rem % 60));
}

typedef struct CcScan {
    Str want;
    f64 v;
    bool found;
} CcScan;

/**
 * Match one Cache-Control directive against CcScan.want and keep the value of the first hit.
 * @param ud (void*)
 * @param v (Str)
 * @return (void)
 */
static void cc_cb(void* ud, Str v) {
    CcScan* s    = ud;
    ptrdiff_t eq = str_find_ch(v, '=');
    if (s->found || !str_ieq(str_trim(eq < 0 ? v : str_sub(v, 0, (size_t)eq)), s->want))
        return;
    s->found = true;
    s->v     = -1;
    Str x    = eq < 0 ? (Str){0} : str_trim(str_sub(v, (size_t)eq + 1, v.n));
    if (x.n >= 2 && x.p[0] == '"' && x.p[x.n - 1] == '"')
        x = str_sub(x, 1, x.n - 1);
    for (size_t i = 0; i < x.n; i++) {
        if (!ch_digit(x.p[i])) {
            s->v = 0;
            break;
        }
        s->v = MIN(MAX(s->v, 0) * 10 + (x.p[i] - '0'), 2147483648.0);
    }
}

/**
 * Find directive d. *v: the delta-seconds value, 0 when malformed, -1 when there is none
 * @param h (const Headers*)
 * @param d (const char*)
 * @param v (f64*)
 * @return (bool)
 */
static bool cc_num(const Headers* h, const char* d, f64* v) {
    CcScan s = {.want = str_c(d)};
    headers_split(h, S("Cache-Control"), cc_cb, &s);
    *v = s.v;
    return s.found;
}

/**
 * Tell whether Cache-Control holds the directive d, with or without a value.
 * @param h (const Headers*)
 * @param d (const char*)
 * @return (bool)
 */
bool cc_has(const Headers* h, const char* d) {
    f64 v;
    return cc_num(h, d, &v);
}

/**
 * Parse a one-range bytes= value into [from, to): 1 usable, 0 ignore it, -1 not satisfiable.
 * @param v (Str)
 * @param n (size_t)
 * @param from (size_t*)
 * @param to (size_t*)
 * @return (int)
 */
int range_parse(Str v, size_t n, size_t* from, size_t* to) {
    if (!str_starts(v, S("bytes")))
        return 0;
    v = http_trim(str_sub(v, 5, v.n));
    if (!v.n || v.p[0] != '=')
        return 0;
    v              = http_trim(str_sub(v, 1, v.n));
    ptrdiff_t dash = str_find_ch(v, '-');
    if (dash < 0 || str_find_ch(v, ',') >= 0)
        return 0;
    Str a = http_trim(str_sub(v, 0, (size_t)dash)),
        b = http_trim(str_sub(v, (size_t)dash + 1, v.n));
    u64 x = 0, y = 0;
    for (size_t i = 0; i < a.n; i++) {
        if (!ch_digit(a.p[i]))
            return 0;
        x = MIN(x * 10 + (u64)(a.p[i] - '0'), (u64)1 << 58);
    }
    for (size_t i = 0; i < b.n; i++) {
        if (!ch_digit(b.p[i]))
            return 0;
        y = MIN(y * 10 + (u64)(b.p[i] - '0'), (u64)1 << 58);
    }
    if (!a.n && !b.n)
        return 0;
    if (!a.n) {
        if (!y || !n)
            return -1;
        *from = y >= n ? 0 : n - (size_t)y;
        *to   = n;
        return 1;
    }
    if (b.n && y < x)
        return 0;
    if (x >= n)
        return -1;
    *from = (size_t)x;
    *to   = b.n ? (size_t)MIN(y + 1, (u64)n) : n;
    return 1;
}

/**
 * Tell whether RFC 9110 lets a status be cached without explicit freshness.
 * @param s (int)
 * @return (bool)
 */
static bool heuristic_status(int s) {
    static const int ok[] = {200, 203, 204, 300, 301, 308, 404, 405, 410, 414, 501};
    for (size_t i = 0; i < ARRAY_LEN(ok); i++)
        if (ok[i] == s)
            return true;
    return false;
}

/**
 * Set the bool behind ud when a Vary member is "*".
 * @param ud (void*)
 * @param v (Str)
 * @return (void)
 */
static void star_cb(void* ud, Str v) {
    if (str_eq(v, S("*")))
        *(bool*)ud = true;
}

/**
 * Decide from status and both header lists whether a private cache may store the response.
 * @param status (int)
 * @param req (const Headers*)
 * @param resp (const Headers*)
 * @return (bool)
 */
bool cache_storable(int status, const Headers* req, const Headers* resp) {
    if (status < 200 || status == 206 || status == 304 || cc_has(resp, "no-store") ||
        cc_has(req, "no-store"))
        return false;
    bool star = false;
    headers_split(resp, S("Vary"), star_cb, &star);
    if (star)
        return false;
    if (cc_has(resp, "max-age") || headers_get(resp, S("Expires")).p)
        return true;
    bool validator = headers_get(resp, S("ETag")).n || headers_get(resp, S("Last-Modified")).n;
    return validator && (heuristic_status(status) || cc_has(resp, "public"));
}

/**
 * Return the current age of a stored response in milliseconds (RFC 9111 4.2.3).
 * @param e (const CacheEnt*)
 * @param date (f64)
 * @param now (f64)
 * @return (f64)
 */
static f64 current_age(const CacheEnt* e, f64 date, f64 now) {
    f64 age = 0;
    Str a   = headers_get(&e->h, S("Age"));
    for (size_t i = 0; i < a.n && ch_digit(a.p[i]); i++)
        age = MIN(age * 10 + (a.p[i] - '0'), 2147483648.0);
    return MAX(MAX(0, e->t_resp - date), age * 1000 + (e->t_resp - e->t_req)) +
           MAX(0, now - e->t_resp);
}

/**
 * Return the freshness lifetime in ms, by a heuristic when none is given (RFC 9111 4.2.1).
 * @param e (const CacheEnt*)
 * @param date (f64)
 * @return (f64)
 */
static f64 freshness_lifetime(const CacheEnt* e, f64 date) {
    f64 v;
    if (cc_num(&e->h, "max-age", &v))
        return MAX(v, 0) * 1000;
    Str exp = headers_get(&e->h, S("Expires"));
    if (exp.p) {
        v = http_date(exp);
        return isnan(v) ? 0 : v - date;
    }
    if (!heuristic_status(e->status) && !cc_has(&e->h, "public"))
        return 0;
    f64 lm = http_date(headers_get(&e->h, S("Last-Modified")));
    return !isnan(lm) && lm < date ? MIN((date - lm) / 10, 7 * 86400e3) : 0;
}

/**
 * Compare age and lifetime (RFC 9111 section 4.2) under the request's own Cache-Control.
 * @param e (const CacheEnt*)
 * @param req (const Headers*)
 * @param now (f64)
 * @return (Freshness)
 */
Freshness cache_freshness(const CacheEnt* e, const Headers* req, f64 now) {
    f64 v, date = http_date(headers_get(&e->h, S("Date")));
    if (isnan(date))
        date = e->t_resp;
    f64 age = current_age(e, date, now), life = freshness_lifetime(e, date);
    bool rcc = headers_get(req, S("Cache-Control")).p;
    if (cc_has(&e->h, "no-cache") || cc_has(req, "no-cache"))
        return STALE;
    if (!rcc && str_ieq(headers_get(req, S("Pragma")), S("no-cache")))
        return STALE;
    if (cc_num(req, "max-age", &v))
        life = MIN(life, MAX(v, 0) * 1000);
    if (cc_num(req, "min-fresh", &v) && life - age < v * 1000)
        return STALE;
    if (life > age)
        return FRESH;
    if (cc_has(&e->h, "must-revalidate"))
        return STALE;
    if (cc_num(req, "max-stale", &v) && (v < 0 || age - life < v * 1000))
        return FRESH;
    if (!rcc && cc_num(&e->h, "stale-while-revalidate", &v) && age - life < v * 1000)
        return STALE_OK;
    return STALE;
}

/**
 * Drop one reference and free the entry with the last one; NULL is allowed.
 * @param e (CacheEnt*)
 * @return (void)
 */
void cache_release(CacheEnt* e) {
    if (!e || --e->refs)
        return;
    str_free(&e->reason);
    str_free(&e->body);
    headers_free(&e->h);
    headers_free(&e->vary);
    free(e);
}

/**
 * Estimate the bytes an entry holds in memory, for the LRU budget.
 * @param e (const CacheEnt*)
 * @return (size_t)
 */
static size_t ent_size(const CacheEnt* e) {
    size_t n = sizeof *e + e->body.n;
    for (size_t i = 0; i < e->h.n; i++)
        n += e->h.p[i].name.n + e->h.p[i].value.n + sizeof(Header);
    return n;
}

typedef struct VaryScan {
    Headers* out;
    const Headers* req;
} VaryScan;

/**
 * Append "=" and the combined request value of a header, or nothing when it is absent.
 * @param req (const Headers*)
 * @param name (Str)
 * @param b (Buf*)
 * @return (void)
 */
static void vary_value(const Headers* req, Str name, Buf* b) {
    if (headers_get(req, name).p) {
        buf_putc(b, '=');
        headers_get_all(req, name, b);
    }
}

/**
 * Record the request's value for one field named by Vary, once per field.
 * @param ud (void*)
 * @param v (Str)
 * @return (void)
 */
static void vary_cb(void* ud, Str v) {
    VaryScan* s = ud;
    Buf b       = {0};
    if (!v.n || headers_get(s->out, v).p)
        return;
    vary_value(s->req, v, &b);
    headers_add(s->out, v, buf_str(&b));
    buf_free(&b);
}

/**
 * Tell whether a request has the same values as the one stored for every Vary field.
 * @param vary (const Headers*)
 * @param req (const Headers*)
 * @return (bool)
 */
static bool vary_matches(const Headers* vary, const Headers* req) {
    bool ok = true;
    for (size_t i = 0; ok && i < vary->n; i++) {
        Buf b = {0};
        vary_value(req, vary->p[i].name, &b);
        ok = str_eq(buf_str(&b), vary->p[i].value);
        buf_free(&b);
    }
    return ok;
}

static const u32 MAGIC = 0x31484342;

/**
 * Append a header list in the disk format: a count, then name and value strings.
 * @param b (Buf*)
 * @param h (const Headers*)
 * @return (void)
 */
static void put_headers(Buf* b, const Headers* h) {
    ser_u32(b, (u32)h->n);
    for (size_t i = 0; i < h->n; i++) {
        ser_str(b, h->p[i].name);
        ser_str(b, h->p[i].value);
    }
}

/**
 * Read a header list written by put_headers into h; stops when the reader goes bad.
 * @param r (Reader*)
 * @param h (Headers*)
 * @return (void)
 */
static void get_headers(Reader* r, Headers* h) {
    u32 n = rd_u32(r);
    for (u32 i = 0; i < n && !r->bad; i++) {
        Str k = rd_str(r), v = rd_str(r);
        if (!r->bad)
            headers_add(h, k, v);
    }
}

/**
 * Build the file name of a stored variant: the hashed key plus the variant slot.
 * @param c (const HttpCache*)
 * @param key (Str)
 * @param slot (int)
 * @param out (char*)
 * @param n (size_t)
 * @return (void)
 */
static void ent_path(const HttpCache* c, Str key, int slot, char* out, size_t n) {
    char hex[33];
    sha256_hex(key, 16, hex);
    snprintf(out, n, "%s/%s-%d", c->dir, hex, slot);
}

/**
 * Load one variant from disk with one reference; NULL when absent, a damaged file is deleted.
 * @param c (HttpCache*)
 * @param key (Str)
 * @param slot (int)
 * @return (CacheEnt*)
 */
static CacheEnt* ent_read(HttpCache* c, Str key, int slot) {
    char path[1200];
    Buf f = {0};
    ent_path(c, key, slot, path, sizeof path);
    if (!file_read(path, &f)) {
        buf_free(&f);
        return NULL;
    }
    Reader r    = {buf_str(&f), false};
    CacheEnt* e = xcalloc(1, sizeof *e);
    e->refs     = 1;
    e->slot     = slot;
    r.bad       = rd_u32(&r) != MAGIC || !str_eq(rd_str(&r), key);
    e->status   = (int)rd_u32(&r);
    e->reason   = str_own(rd_str(&r));
    e->t_req    = rd_f64(&r);
    e->t_resp   = rd_f64(&r);
    get_headers(&r, &e->h);
    get_headers(&r, &e->vary);
    e->body = str_own(rd_str(&r));
    buf_free(&f);
    if (r.bad || r.s.n) {
        cache_release(e);
        os_remove(path);
        return NULL;
    }
    os_touch(path);
    return e;
}

typedef struct TrimJob {
    Job j;
    char* dir;
    size_t max;
} TrimJob;

typedef struct TrimFile {
    f64 at;
    size_t size;
    char name[48];
} TrimFile;

/**
 * Order TrimFile entries oldest first, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_age(const void* a, const void* b) {
    f64 x = ((const TrimFile*)a)->at, y = ((const TrimFile*)b)->at;
    return (x > y) - (x < y);
}

/**
 * Delete the oldest cache files until 80% of the limit is left; runs on a helper thread.
 * @param j (Job*)
 * @return (void)
 */
static void trim_work(Job* j) {
    TrimJob* t      = (TrimJob*)j;
    VEC(TrimFile) v = {0};
    size_t total    = 0;
    char path[1200];
    OsDir* d = os_dir_open(t->dir);
    for (const char* name; (name = os_dir_next(d));) {
        OsStat st;
        TrimFile f = {0};
        if (name[0] == '.' || strlen(name) >= sizeof f.name)
            continue;
        snprintf(path, sizeof path, "%s/%s", t->dir, name);
        if (!os_stat(path, &st) || !st.file)
            continue;
        memcpy(f.name, name, strlen(name));
        f.at   = st.mtime;
        f.size = (size_t)st.size;
        total += f.size;
        vec_push(&v, f);
    }
    os_dir_close(d);
    if (total > t->max) {
        qsort(v.p, v.n, sizeof *v.p, by_age);
        for (size_t i = 0; i < v.n && total > t->max / 5 * 4; i++) {
            snprintf(path, sizeof path, "%s/%s", t->dir, v.p[i].name);
            if (os_remove(path))
                total -= v.p[i].size;
        }
    }
    vec_free(&v);
}

/**
 * Free a trim job that will not run or has run.
 * @param j (Job*)
 * @return (void)
 */
static void trim_drop(Job* j) {
    free(((TrimJob*)j)->dir);
    free(j);
}

/**
 * Free a finished trim job on the network thread; there is no result to deliver.
 * @param n (Net*)
 * @param j (Job*)
 * @return (void)
 */
static void trim_finish(Net* n, Job* j) {
    UNUSED(n);
    trim_drop(j);
}

/**
 * Queue a trim of the cache directory; does nothing without one.
 * @param c (HttpCache*)
 * @return (void)
 */
static void trim(HttpCache* c) {
    if (!c->dir)
        return;
    TrimJob* t = xcalloc(1, sizeof *t);
    t->j       = (Job){NULL, trim_work, trim_finish, trim_drop};
    t->dir     = str_dupz(str_c(c->dir));
    t->max     = c->disk_max;
    c->written = 0;
    workers_push(c->w, &t->j);
}

/**
 * Store a variant on disk and queue a trim once enough has been written since the last.
 * @param c (HttpCache*)
 * @param key (Str)
 * @param e (const CacheEnt*)
 * @return (void)
 */
static void ent_write(HttpCache* c, Str key, const CacheEnt* e) {
    if (!c->dir)
        return;
    char path[1200];
    Buf b = {0};
    buf_reserve(&b, e->body.n + 4096);
    ser_u32(&b, MAGIC);
    ser_str(&b, key);
    ser_u32(&b, (u32)e->status);
    ser_str(&b, e->reason);
    ser_f64(&b, e->t_req);
    ser_f64(&b, e->t_resp);
    put_headers(&b, &e->h);
    put_headers(&b, &e->vary);
    ser_str(&b, e->body);
    ent_path(c, key, e->slot, path, sizeof path);
    write_atomic(path, buf_str(&b));
    c->written += b.n;
    buf_free(&b);
    if (c->written > c->disk_max / 16)
        trim(c);
}

/**
 * Take a slot out of the LRU list, leaving it in the index.
 * @param c (HttpCache*)
 * @param s (Slot*)
 * @return (void)
 */
static void lru_unlink(HttpCache* c, Slot* s) {
    if (s->prev)
        s->prev->next = s->next;
    else
        c->head = s->next;
    if (s->next)
        s->next->prev = s->prev;
    else
        c->tail = s->prev;
    s->prev = s->next = NULL;
}

/**
 * Link an unlinked slot at the most recently used end.
 * @param c (HttpCache*)
 * @param s (Slot*)
 * @return (void)
 */
static void lru_front(HttpCache* c, Slot* s) {
    s->next = c->head;
    if (c->head)
        c->head->prev = s;
    else
        c->tail = s;
    c->head = s;
}

/**
 * Forget a key in memory and release its variants; the files stay.
 * @param c (HttpCache*)
 * @param s (Slot*)
 * @return (void)
 */
static void slot_drop(HttpCache* c, Slot* s) {
    lru_unlink(c, s);
    c->used -= s->size;
    for (CacheEnt *e = s->vars, *nx; e; e = nx) {
        nx      = e->next;
        e->next = NULL;
        cache_release(e);
    }
    map_del(&c->idx, s->key);
    str_free(&s->key);
    free(s);
}

/**
 * Recount a slot and evict from the old end to fit mem_max; may drop s itself.
 * @param c (HttpCache*)
 * @param s (Slot*)
 * @return (void)
 */
static void resize(HttpCache* c, Slot* s) {
    size_t n = sizeof *s;
    for (CacheEnt* e = s->vars; e; e = e->next)
        n += ent_size(e);
    c->used += n - s->size;
    s->size = n;
    while (c->used > c->mem_max && c->tail && c->tail != s)
        slot_drop(c, c->tail);
    if (c->used > c->mem_max)
        slot_drop(c, s);
}

/**
 * Find a key in memory or on disk and make it most recent; NULL when unknown and not create.
 * @param c (HttpCache*)
 * @param key (Str)
 * @param create (bool)
 * @return (Slot*)
 */
static Slot* slot_get(HttpCache* c, Str key, bool create) {
    Slot* s = map_get(&c->idx, key);
    if (s) {
        lru_unlink(c, s);
        lru_front(c, s);
        return s;
    }
    CacheEnt* vars = NULL;
    if (c->dir)
        for (int i = MAX_VARIANTS - 1; i >= 0; i--) {
            CacheEnt* e = ent_read(c, key, i);
            if (e) {
                e->next = vars;
                vars    = e;
            }
        }
    if (!vars && !create)
        return NULL;
    s       = xcalloc(1, sizeof *s);
    s->key  = str_own(key);
    s->vars = vars;
    map_set(&c->idx, s->key, s);
    lru_front(c, s);
    return s;
}

/**
 * Open the cache in profile/cache, or in memory alone when that fails or profile is NULL.
 * @param profile (const char*)
 * @param bytes (size_t)
 * @param w (Workers*)
 * @return (HttpCache*)
 */
HttpCache* cache_new(const char* profile, size_t bytes, Workers* w) {
    HttpCache* c = xcalloc(1, sizeof *c);
    c->w         = w;
    c->disk_max  = bytes ? bytes : (size_t)256 << 20;
    c->mem_max   = MIN(c->disk_max, (size_t)64 << 20);
    if (profile) {
        Buf b = {0};
        buf_printf(&b, "%s/cache", profile);
        buf_putc(&b, 0);
        c->dir = b.p;
        if (strlen(c->dir) > 1024 || !os_make_dir(c->dir)) {
            free(c->dir);
            c->dir = NULL;
        }
        trim(c);
    }
    return c;
}

/**
 * Release the cache; files stay, and entries still referenced live on until cache_release.
 * @param c (HttpCache*)
 * @return (void)
 */
void cache_free(HttpCache* c) {
    while (c->head)
        slot_drop(c, c->head);
    map_free(&c->idx);
    free(c->dir);
    free(c);
}

/**
 * Forget every entry in memory and delete the files.
 * @param c (HttpCache*)
 * @return (void)
 */
void cache_clear(HttpCache* c) {
    while (c->head)
        slot_drop(c, c->head);
    OsDir* d = c->dir ? os_dir_open(c->dir) : NULL;
    for (const char* name; (name = os_dir_next(d));) {
        char path[1200];
        snprintf(path, sizeof path, "%s/%s", c->dir, name);
        if (name[0] != '.')
            os_remove(path);
    }
    os_dir_close(d);
}

/**
 * Tell whether a key of the caches or of the remembered passwords is about a site: the address in
 * it, or the page that it was loaded for.
 * @param key (Str) "<site of the page>|<url>", with a digit between the two or without
 * @param site (Str) registrable domain, or a host without one; empty for every site
 * @return (bool)
 */
bool key_of_site(Str key, Str site) {
    ptrdiff_t a = str_find_ch(key, '|');
    if (a < 0)
        return !site.n;
    Str url = str_sub(key, (size_t)a + 1, key.n);
    if (url.n > 2 && ch_digit(url.p[0]) && url.p[1] == '|')
        url = str_sub(url, 2, url.n);
    return net_key_of_site(str_sub(key, 0, (size_t)a), site) || net_key_of_site(url, site);
}

/**
 * Tell whether a file of the cache holds something of a site, by the key it begins with.
 * @param path (const char*)
 * @param site (Str)
 * @return (bool)
 */
static bool file_of_site(const char* path, Str site) {
    char head[4096];
    const int fd      = os_open(path, OS_READ);
    const ptrdiff_t n = fd < 0 ? 0 : os_read(fd, head, sizeof head);
    if (fd >= 0)
        os_close(fd);
    Reader r   = {str_n(head, (size_t)MAX(0, n)), false};
    bool magic = rd_u32(&r) == MAGIC;
    Str key    = rd_str(&r);
    return !magic || r.bad || key_of_site(key, site);
}

/**
 * Forget what the cache holds of a site, in memory and on disk.
 * @param c (HttpCache*)
 * @param site (Str) registrable domain, or a host without one; empty for every site
 * @return (void)
 */
void cache_drop_site(HttpCache* c, Str site) {
    for (Slot *s = c->head, *next; s; s = next) {
        next = s->next;
        if (key_of_site(s->key, site))
            slot_drop(c, s);
    }
    OsDir* d = c->dir ? os_dir_open(c->dir) : NULL;
    for (const char* name; (name = os_dir_next(d));) {
        char path[1200];
        snprintf(path, sizeof path, "%s/%s", c->dir, name);
        if (name[0] != '.' && file_of_site(path, site))
            os_remove(path);
    }
    os_dir_close(d);
}

/**
 * Return the largest body in bytes that cache_store accepts.
 * @param c (const HttpCache*)
 * @return (size_t)
 */
size_t cache_max_entry(const HttpCache* c) {
    return MIN(c->dir ? c->disk_max / 8 : c->mem_max / 4, (size_t)32 << 20);
}

/**
 * Return the newest variant matching the request with a reference for the caller, else NULL.
 * @param c (HttpCache*)
 * @param r (const CacheReq*)
 * @return (CacheEnt*)
 */
CacheEnt* cache_find(HttpCache* c, const CacheReq* r) {
    Slot* s = slot_get(c, r->key, false);
    if (!s)
        return NULL;
    CacheEnt* best = NULL;
    for (CacheEnt* e = s->vars; e; e = e->next)
        if (vary_matches(&e->vary, r->h) && (!best || e->t_resp > best->t_resp))
            best = e;
    if (best)
        best->refs++;
    resize(c, s);
    return best;
}

/**
 * Add an entry, taking its reference, in place of the matching or the oldest variant.
 * @param c (HttpCache*)
 * @param key (Str)
 * @param n (CacheEnt*)
 * @param req (const Headers*)
 * @return (void)
 */
static void insert(HttpCache* c, Str key, CacheEnt* n, const Headers* req) {
    Slot* s                  = slot_get(c, key, true);
    bool taken[MAX_VARIANTS] = {0};
    int count                = 0;
    CacheEnt **old = NULL, **oldest = NULL;
    for (CacheEnt** p = &s->vars; *p; p = &(*p)->next) {
        taken[(*p)->slot] = true;
        count++;
        if (vary_matches(&(*p)->vary, req))
            old = p;
        if (!oldest || (*p)->t_resp < (*oldest)->t_resp)
            oldest = p;
    }
    if (!old && count == MAX_VARIANTS)
        old = oldest;
    if (old) {
        CacheEnt* e = *old;
        *old        = e->next;
        e->next     = NULL;
        n->slot     = e->slot;
        cache_release(e);
    } else
        for (n->slot = 0; taken[n->slot];)
            n->slot++;
    n->next = s->vars;
    s->vars = n;
    ent_write(c, key, n);
    resize(c, s);
}

/**
 * Store a copy of a response without its cookies; does nothing when the body is too large.
 * @param c (HttpCache*)
 * @param r (const CacheReq*)
 * @param status (int)
 * @param reason (Str)
 * @param h (const Headers*)
 * @param body (Str)
 * @param t_req (f64)
 * @param t_resp (f64)
 * @return (void)
 */
void cache_store(HttpCache* c, const CacheReq* r, int status, Str reason, const Headers* h,
                 Str body, f64 t_req, f64 t_resp) {
    if (body.n > cache_max_entry(c))
        return;
    CacheEnt* e = xcalloc(1, sizeof *e);
    *e          = (CacheEnt){.refs   = 1,
                             .status = status,
                             .reason = str_own(reason),
                             .body   = str_own(body),
                             .t_req  = t_req,
                             .t_resp = t_resp};
    for (size_t i = 0; i < h->n; i++)
        if (!str_ieq(h->p[i].name, S("Set-Cookie")) && !str_ieq(h->p[i].name, S("Set-Cookie2")))
            headers_add(&e->h, h->p[i].name, h->p[i].value);
    VaryScan v = {&e->vary, r->h};
    headers_split(h, S("Vary"), vary_cb, &v);
    insert(c, r->key, e, r->h);
}

/**
 * Tell whether the stored value of a field outlives a 304. That describes the stored
 * representation; fields about its own framing or coding do not carry over.
 * @param n (Str)
 * @return (bool)
 */
static bool kept_by_304(Str n) {
    static const char* const keep[] = {
        "connection",   "keep-alive", "proxy-connection", "transfer-encoding", "te",
        "trailer",      "upgrade",    "content-length",   "content-encoding",  "content-range",
        "content-type", "set-cookie", "set-cookie2",      "www-authenticate"};
    for (size_t i = 0; i < ARRAY_LEN(keep); i++)
        if (str_ieq(n, str_c(keep[i])))
            return true;
    return false;
}

/**
 * Freshen a stored response from a 304; consumes old and returns a new entry with a reference.
 * @param c (HttpCache*)
 * @param r (const CacheReq*)
 * @param old (CacheEnt*)
 * @param h (const Headers*)
 * @param t_req (f64)
 * @param t_resp (f64)
 * @return (CacheEnt*)
 */
CacheEnt* cache_update(HttpCache* c, const CacheReq* r, CacheEnt* old, const Headers* h, f64 t_req,
                       f64 t_resp) {
    CacheEnt* e = xcalloc(1, sizeof *e);
    *e          = (CacheEnt){.refs   = 1,
                             .status = old->status,
                             .reason = str_own(old->reason),
                             .body   = str_own(old->body),
                             .t_req  = t_req,
                             .t_resp = t_resp};
    headers_copy(&e->h, &old->h);
    headers_copy(&e->vary, &old->vary);
    headers_del(&e->h, S("Age"));
    for (size_t i = 0; i < h->n; i++)
        if (!kept_by_304(h->p[i].name))
            headers_del(&e->h, h->p[i].name);
    for (size_t i = 0; i < h->n; i++)
        if (!kept_by_304(h->p[i].name))
            headers_add(&e->h, h->p[i].name, h->p[i].value);
    cache_release(old);
    e->refs++;
    if (cc_has(&e->h, "no-store")) {
        cache_invalidate(c, r->key);
        e->refs--;
    } else
        insert(c, r->key, e, r->h);
    return e;
}

/**
 * Remove every variant of a key from memory and disk.
 * @param c (HttpCache*)
 * @param key (Str)
 * @return (void)
 */
void cache_invalidate(HttpCache* c, Str key) {
    Slot* s = map_get(&c->idx, key);
    if (s)
        slot_drop(c, s);
    if (c->dir)
        for (int i = 0; i < MAX_VARIANTS; i++) {
            char path[1200];
            ent_path(c, key, i, path, sizeof path);
            os_remove(path);
        }
}
