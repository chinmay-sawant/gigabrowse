#include "internal.h"
#include <errno.h>
#include <math.h>
#include <openssl/crypto.h>
#include <pthread.h>
#include <stdio.h>

#define MAX_NAME_VALUE 4096
#define MAX_ATTR 1024
#define MAX_AGE_MS (400.0 * 86400e3)
#define SCRIPT_AGE_MS (7.0 * 86400e3)
#define MAX_PER_SITE 180
#define KEEP_PER_SITE 150
#define MAX_TOTAL 3300
#define KEEP_TOTAL 3000
#define FLUSH_MS 5000.0
#define PAST_MS (30.0 * 86400e3)
#define FILE_MAGIC "browser-cookies 1"

typedef enum { SS_DEFAULT, SS_NONE, SS_LAX, SS_STRICT } SameSite;

typedef struct Cookie {
    Str name, value, domain, path, partition;
    size_t site;
    f64 created, accessed, expires;
    u64 seq;
    bool persistent, host_only, secure, http_only;
    bool answer;
    u8 same_site;
    u8 way;
} Cookie;

struct CookieJar {
    pthread_mutex_t lock, io;
    VEC(Cookie) v;
    char* path;
    bool dirty;
    u64 seq;
    f64 flushed;
    Map kept;
    u64 brought, brought_end;
    VEC(Cookie) ousted;
    VEC(char*) newly_kept;
    bool resumes;
    VEC(Cookie) past;
};

/**
 * Return a malloc'd copy of s.
 * @param s (Str)
 * @return (Str)
 */
static Str own(Str s) { return (Str){str_dupz(s), s.n}; }

/**
 * Free the strings of a cookie, not the struct.
 * @param c (Cookie*)
 * @return (void)
 */
static void cookie_free(Cookie* c) {
    free((char*)c->name.p);
    OPENSSL_cleanse((char*)c->value.p, c->value.n);
    free((char*)c->value.p);
    free((char*)c->domain.p);
    free((char*)c->path.p);
    free((char*)c->partition.p);
}

/**
 * Remove cookie i from the jar and free its strings; later cookies move down.
 * @param j (CookieJar*)
 * @param i (size_t)
 * @return (void)
 */
static void drop(CookieJar* j, size_t i) {
    cookie_free(&j->v.p[i]);
    vec_remove(&j->v, i);
}

/**
 * Tell whether a cookie is one for the file, if its site is kept.
 * @param j (const CookieJar*)
 * @param c (const Cookie*)
 * @return (bool)
 */
static bool lasts(const CookieJar* j, const Cookie* c) {
    return c->persistent || (j->resumes && !str_starts(c->partition, S("null")));
}

/**
 * Tell whether a byte is a cookie-date delimiter (RFC 6265bis section 5.1.1).
 * @param c (u8)
 * @return (bool)
 */
static bool date_delim(u8 c) {
    return c == 9 || (c >= 0x20 && c <= 0x2F) || (c >= 0x3B && c <= 0x40) ||
           (c >= 0x5B && c <= 0x60) || (c >= 0x7B && c <= 0x7E);
}

/**
 * Read lo..hi digits at *i, not followed by another digit; false when there are none.
 * @param t (Str)
 * @param i (size_t*)
 * @param lo (size_t)
 * @param hi (size_t)
 * @param out (int*)
 * @return (bool)
 */
static bool number(Str t, size_t* i, size_t lo, size_t hi, int* out) {
    size_t k = *i;
    int v    = 0;
    while (k < t.n && ch_digit((u8)t.p[k])) {
        if (k - *i == hi)
            return false;
        v = v * 10 + t.p[k++] - '0';
    }
    if (k - *i < lo)
        return false;
    *i   = k;
    *out = v;
    return true;
}

/**
 * Return the days from 1970-01-01 to a Gregorian date; month and day count from 1.
 * @param y (i64)
 * @param m (int)
 * @param d (int)
 * @return (i64)
 */
static i64 days_from_civil(i64 y, int m, int d) {
    y -= m <= 2;
    i64 era = y / 400, yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

/**
 * Read "hh:mm:ss", one or two digits each, from the start of a token into v.
 * @param t (Str)
 * @param v (int[3])
 * @return (bool)
 */
static bool clock_time(Str t, int v[3]) {
    int r[3];
    for (size_t i = 0, k = 0; i < 3; i++) {
        if (i && (k >= t.n || t.p[k++] != ':'))
            return false;
        if (!number(t, &k, 1, 2, &r[i]))
            return false;
    }
    memcpy(v, r, sizeof r);
    return true;
}

/**
 * Return the month a token starts with, 1 to 12, or -1.
 * @param t (Str)
 * @return (int)
 */
static int month_number(Str t) {
    static const char months[] = "janfebmaraprmayjunjulaugsepoctnovdec";
    for (int m = 0; t.n >= 3 && m < 12; m++)
        if (str_ieq(str_sub(t, 0, 3), str_n(months + 3 * m, 3)))
            return m + 1;
    return -1;
}

/**
 * Tell whether the date exists, from the year 1601 on.
 * @param year (int)
 * @param mon (int)
 * @param day (int)
 * @return (bool)
 */
static bool real_day(int year, int mon, int day) {
    static const u8 len[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    bool leap             = (year % 4 == 0 && year % 100) || year % 400 == 0;
    return year >= 1601 && mon > 0 && day > 0 && day <= len[mon - 1] + (mon == 2 && leap);
}

/**
 * Parse a cookie-date by the lenient algorithm of 5.1.1 into Unix ms; false when it is
 * invalid.
 * @param s (Str)
 * @param ms (f64*)
 * @return (bool)
 */
static bool parse_date(Str s, f64* ms) {
    int time[3] = {-1, 0, 0}, day = -1, mon = -1, year = -1;
    for (size_t i = 0; i < s.n;) {
        while (i < s.n && date_delim((u8)s.p[i]))
            i++;
        size_t e = i, k = 0;
        while (e < s.n && !date_delim((u8)s.p[e]))
            e++;
        Str t = str_sub(s, i, e);
        i     = e;
        if (!t.n)
            break;
        if (time[0] < 0 && clock_time(t, time))
            continue;
        if (day < 0 && number(t, &k, 1, 2, &day))
            continue;
        if (mon < 0 && (mon = month_number(t)) > 0)
            continue;
        if (year < 0)
            number(t, &k, 2, 4, &year);
    }
    if (year >= 70 && year <= 99)
        year += 1900;
    else if (year >= 0 && year <= 69)
        year += 2000;
    if (time[0] < 0 || time[0] > 23 || time[1] > 59 || time[2] > 59 || !real_day(year, mon, day))
        return false;
    *ms = ((f64)days_from_civil(year, mon, day) * 86400 + time[0] * 3600 + time[1] * 60 + time[2]) *
          1000;
    return true;
}

/**
 * Tell whether host domain-matches (5.1.3): it equals domain or is a subdomain of it, and not an IP
 * address.
 * @param host (Str)
 * @param domain (Str)
 * @return (bool)
 */
static bool domain_match(Str host, Str domain) {
    if (str_eq(host, domain))
        return true;
    return host.n > domain.n && str_ends(host, domain) && host.p[host.n - domain.n - 1] == '.' &&
           !host_is_ip(host);
}

/**
 * Tell whether req path-matches (5.1.4): path is a prefix of req that ends at a slash or at its
 * end.
 * @param req (Str)
 * @param path (Str)
 * @return (bool)
 */
static bool path_match(Str req, Str path) {
    if (!str_starts(req, path))
        return false;
    return req.n == path.n || (path.n && path.p[path.n - 1] == '/') || req.p[path.n] == '/';
}

/**
 * Return the default cookie path of a URL path: all before the last slash, at least "/".
 * @param p (Str)
 * @return (Str)
 */
static Str default_path(Str p) {
    if (!p.n || p.p[0] != '/')
        return S("/");
    size_t n = p.n;
    while (p.p[n - 1] != '/')
        n--;
    return n > 1 ? str_sub(p, 0, n - 1) : S("/");
}

/**
 * Tell whether the scheme of a URL can carry cookies: http, https, ws or wss.
 * @param u (const Url*)
 * @return (bool)
 */
static bool http_like(const Url* u) {
    return str_eq(u->scheme, S("http")) || str_eq(u->scheme, S("https")) ||
           str_eq(u->scheme, S("ws")) || str_eq(u->scheme, S("wss"));
}

/**
 * Tell whether a URL may set and get Secure cookies: https, wss or a loopback host.
 * @param u (const Url*)
 * @return (bool)
 */
static bool is_secure(const Url* u) {
    if (str_eq(u->scheme, S("https")) || str_eq(u->scheme, S("wss")))
        return true;
    Str h = u->host;
    return str_eq(h, S("localhost")) || str_ends(h, S(".localhost")) || str_eq(h, S("[::1]")) ||
           (str_starts(h, S("127.")) && host_is_ip(h));
}

/**
 * Tell whether a domain as a whole is a public suffix.
 * @param d (Str)
 * @return (bool)
 */
static bool is_public_suffix(Str d) {
    Str s = psl_public_suffix(d);
    return s.n && s.n == d.n;
}

/**
 * Return the offset of the registrable domain in domain; 0 when it has none.
 * @param domain (Str)
 * @return (size_t)
 */
static size_t site_of(Str domain) {
    Str r = psl_registrable_domain(domain);
    return r.n ? domain.n - r.n : 0;
}

/**
 * Return the schemeful site of the top-level document, malloc'd.
 * @param c (const CookieCtx*)
 * @return (Str)
 */
static Str partition_key(const CookieCtx* c) {
    if (str_starts(c->partition, S("null")))
        return own(c->partition);
    Url t        = {0};
    const Url* u = c->partition.n && url_parse(c->partition, NULL, &t) ? &t : c->url;
    Str site = psl_registrable_domain(u->host), scheme = str_eq(u->scheme, S("ws"))    ? S("http")
                                                         : str_eq(u->scheme, S("wss")) ? S("https")
                                                                                       : u->scheme;
    Buf b = {0};
    buf_printf(&b, STR_FMT "://" STR_FMT, STR_ARG(scheme), STR_ARG(site.n ? site : u->host));
    Str r = own(buf_str(&b));
    buf_free(&b);
    url_free(&t);
    return r;
}

/**
 * Remove the cookies whose time has passed; the caller holds the lock.
 * @param j (CookieJar*)
 * @param now (f64)
 * @return (void)
 */
static void drop_expired(CookieJar* j, f64 now) {
    size_t w = 0;
    for (size_t i = 0; i < j->v.n; i++) {
        if (j->v.p[i].expires <= now) {
            j->dirty |= j->v.p[i].persistent;
            cookie_free(&j->v.p[i]);
        } else
            j->v.p[w++] = j->v.p[i];
    }
    j->v.n = w;
}

/**
 * Return the registrable domain a cookie counts against, a part of its domain.
 * @param c (const Cookie*)
 * @return (Str)
 */
static Str cookie_site(const Cookie* c) { return str_sub(c->domain, c->site, c->domain.n); }

/**
 * Tell whether two cookies share one limit: they are of one site, below the same one. A service
 * that is on many sites may not lose what it has on one of them for what it has on the others.
 * @param a (const Cookie*)
 * @param b (const Cookie*)
 * @return (bool)
 */
static bool share_limit(const Cookie* a, const Cookie* b) {
    return str_eq(cookie_site(a), cookie_site(b)) && str_eq(a->partition, b->partition);
}

/**
 * Drop the least recently used cookie, insecure ones first within a site.
 * @param j (CookieJar*)
 * @param like (const Cookie*) only those that share its limit; NULL: any
 * @return (void)
 */
static void drop_lru(CookieJar* j, const Cookie* like) {
    size_t best = SIZE_MAX;
    for (size_t i = 0; i < j->v.n; i++) {
        const Cookie *c = &j->v.p[i], *b = best == SIZE_MAX ? NULL : &j->v.p[best];
        if (like && !share_limit(c, like))
            continue;
        if (!b || (like && b->secure && !c->secure) ||
            ((!like || b->secure == c->secure) && c->accessed < b->accessed))
            best = i;
    }
    if (best != SIZE_MAX)
        drop(j, best);
}

/**
 * Evict cookies until those like the one that was stored last and the whole jar are within their
 * limits.
 * @param j (CookieJar*) with at least one
 * @return (void)
 */
static void enforce_limits(CookieJar* j) {
    const Cookie last = vec_last(&j->v);
    const Cookie like = {
        .domain = own(last.domain), .partition = own(last.partition), .site = last.site};
    size_t n = 0;
    for (size_t i = 0; i < j->v.n; i++)
        n += share_limit(&j->v.p[i], &like);
    if (n > MAX_PER_SITE)
        for (; n > KEEP_PER_SITE; n--)
            drop_lru(j, &like);
    if (j->v.n > MAX_TOTAL)
        while (j->v.n > KEEP_TOTAL)
            drop_lru(j, NULL);
    free((char*)like.domain.p);
    free((char*)like.partition.p);
}

/**
 * Strip spaces and tabs from both ends.
 * @param s (Str)
 * @return (Str)
 */
static Str trim_wsp(Str s) {
    while (s.n && (s.p[0] == ' ' || s.p[0] == '\t')) {
        s.p++;
        s.n--;
    }
    while (s.n && (s.p[s.n - 1] == ' ' || s.p[s.n - 1] == '\t'))
        s.n--;
    return s;
}

/**
 * Tell whether s holds a control character other than tab, which voids a Set-Cookie line.
 * @param s (Str)
 * @return (bool)
 */
static bool has_ctl(Str s) {
    for (size_t i = 0; i < s.n; i++) {
        u8 c = (u8)s.p[i];
        if ((c < 0x20 && c != '\t') || c == 0x7F)
            return true;
    }
    return false;
}

/**
 * Tell whether every byte is below 0x80.
 * @param s (Str)
 * @return (bool)
 */
static bool is_ascii(Str s) {
    for (size_t i = 0; i < s.n; i++)
        if ((u8)s.p[i] >= 0x80)
            return false;
    return true;
}

/**
 * Tell whether s begins with prefix, ignoring ASCII case.
 * @param s (Str)
 * @param prefix (Str)
 * @return (bool)
 */
static bool prefixed(Str s, Str prefix) { return str_ieq(str_sub(s, 0, prefix.n), prefix); }

/**
 * Cut s at the first `c` and return what follows it, or an empty string.
 * @param s (Str*)
 * @param c (char)
 * @param found (bool*)
 * @return (Str)
 */
static Str cut(Str* s, char c, bool* found) {
    ptrdiff_t i = str_find_ch(*s, c);
    Str rest    = i < 0 ? S("") : str_sub(*s, (size_t)i + 1, s->n);
    *found      = i >= 0;
    if (i >= 0)
        s->n = (size_t)i;
    return rest;
}

/**
 * Parse Max-Age into an expiry in Unix ms, 0 for already expired; false when not a number.
 * @param v (Str)
 * @param now (f64)
 * @param expires (f64*)
 * @return (bool)
 */
static bool parse_max_age(Str v, f64 now, f64* expires) {
    bool neg = v.n && v.p[0] == '-';
    Str d    = neg ? str_sub(v, 1, v.n) : v;
    f64 n    = 0;
    if (!d.n)
        return false;
    for (size_t i = 0; i < d.n; i++) {
        if (!ch_digit((u8)d.p[i]))
            return false;
        n = MIN(n * 10 + (d.p[i] - '0'), 1e12);
    }
    *expires = neg || n == 0 ? 0 : now + MIN(n * 1000, MAX_AGE_MS);
    return true;
}

typedef struct Attrs {
    Str domain, path;
    bool explicit_path, secure, http_only, partitioned, dot, has_age, has_expires;
    f64 age, expires;
    SameSite ss;
} Attrs;

/**
 * Collect the attributes after the first ';' into a; the last of a kind wins, bad ones are skipped.
 * @param rest (Str)
 * @param now (f64)
 * @param a (Attrs*)
 * @return (void)
 */
static void parse_attrs(Str rest, f64 now, Attrs* a) {
    for (bool more = true; more && rest.n;) {
        Str av = rest;
        rest   = cut(&av, ';', &more);
        bool eq;
        Str v = trim_wsp(cut(&av, '=', &eq)), k = trim_wsp(av);
        f64 t;
        if (v.n > MAX_ATTR)
            continue;
        if (str_ieq(k, S("Expires"))) {
            if (parse_date(v, &t)) {
                a->has_expires = true;
                a->expires     = MIN(t, now + MAX_AGE_MS);
            }
        } else if (str_ieq(k, S("Max-Age"))) {
            if (parse_max_age(v, now, &t)) {
                a->has_age = true;
                a->age     = t;
            }
        } else if (str_ieq(k, S("Domain"))) {
            a->dot    = str_eq(v, S("."));
            a->domain = v.n && v.p[0] == '.' ? str_sub(v, 1, v.n) : v;
        } else if (str_ieq(k, S("Path"))) {
            a->explicit_path = v.n && v.p[0] == '/';
            a->path          = v;
        } else if (str_ieq(k, S("Secure")))
            a->secure = true;
        else if (str_ieq(k, S("HttpOnly")))
            a->http_only = true;
        else if (str_ieq(k, S("Partitioned")))
            a->partitioned = true;
        else if (str_ieq(k, S("SameSite")))
            a->ss = str_ieq(v, S("None"))     ? SS_NONE
                    : str_ieq(v, S("Lax"))    ? SS_LAX
                    : str_ieq(v, S("Strict")) ? SS_STRICT
                                              : SS_DEFAULT;
    }
}

/**
 * Name prefix rules; they apply case-insensitively, and to the value of nameless cookies too (which
 * could pose as one).
 * @param name (Str)
 * @param value (Str)
 * @param a (const Attrs*)
 * @param host_only (bool)
 * @param http_api (bool)
 * @return (bool)
 */
static bool prefix_ok(Str name, Str value, const Attrs* a, bool host_only, bool http_api) {
    static const Str all[] = {S("__Secure-"), S("__Host-"), S("__Http-")};
    if (!name.n) {
        for (size_t i = 0; i < ARRAY_LEN(all); i++)
            if (prefixed(value, all[i]))
                return false;
        return true;
    }
    bool host = prefixed(name, S("__Host-")),
         http = prefixed(name, S("__Http-")) || prefixed(name, S("__Host-Http-"));
    if ((host || http || prefixed(name, S("__Secure-"))) && !a->secure)
        return false;
    if (host && !(host_only && a->explicit_path && str_eq(a->path, S("/"))))
        return false;
    return !http || (a->http_only && http_api);
}

/**
 * Insert a cookie, replacing its predecessor; takes its strings only when it returns true.
 * @param j (CookieJar*)
 * @param c (Cookie*)
 * @param http_api (bool)
 * @param secure_origin (bool)
 * @return (bool)
 */
static bool store(CookieJar* j, Cookie* c, bool http_api, bool secure_origin) {
    size_t old = SIZE_MAX;
    for (size_t i = 0; i < j->v.n; i++) {
        const Cookie* o = &j->v.p[i];
        if (!str_eq(o->name, c->name))
            continue;
        if (!c->secure && !secure_origin && o->secure &&
            (domain_match(o->domain, c->domain) || domain_match(c->domain, o->domain)) &&
            path_match(c->path, o->path))
            return false;
        if (str_eq(o->domain, c->domain) && o->host_only == c->host_only &&
            str_eq(o->path, c->path) && str_eq(o->partition, c->partition))
            old = i;
    }
    if (old != SIZE_MAX) {
        const Cookie* o = &j->v.p[old];
        if (!http_api && o->http_only)
            return false;
        c->created = o->created;
        c->seq     = o->seq;
        j->dirty |= lasts(j, o);
        drop(j, old);
    }
    if (c->expires <= c->accessed) {
        cookie_free(c);
        return true;
    }
    j->dirty |= lasts(j, c);
    vec_push(&j->v, *c);
    enforce_limits(j);
    return true;
}

/**
 * Settle the domain of a cookie; false when the host must not set cookies for it.
 * @param host (Str)
 * @param attr (Str)
 * @param lower (char[MAX_ATTR]) storage that *domain may borrow
 * @param domain (Str*)
 * @param host_only (bool*)
 * @return (bool)
 */
static bool cookie_domain(Str host, Str attr, char lower[MAX_ATTR], Str* domain, bool* host_only) {
    *domain    = host;
    *host_only = true;
    if (!attr.n)
        return true;
    for (size_t i = 0; i < attr.n; i++)
        lower[i] = (char)ch_lower((u8)attr.p[i]);
    Str d = str_n(lower, attr.n);
    if (is_public_suffix(d))
        return str_eq(d, host);
    if (!domain_match(host, d))
        return false;
    *host_only = false;
    *domain    = d;
    return true;
}

/**
 * Tell whether a request is one of a bare frame (NET_BARE). Its cookies are all partitioned, and as
 * it has none from elsewhere, it does not matter which sites are around it.
 * @param x (const CookieCtx*)
 * @return (bool)
 */
static bool is_bare(const CookieCtx* x) { return str_starts(x->partition, S(NET_BARE)); }

/**
 * Tell whether the attributes allow a cookie from this context: Secure, HttpOnly, SameSite and
 * Partitioned.
 * @param x (const CookieCtx*)
 * @param a (const Attrs*)
 * @return (bool)
 */
static bool attrs_allow(const CookieCtx* x, const Attrs* a) {
    if (x->third_party && !is_bare(x) && (!a->partitioned || str_starts(x->partition, S("null"))))
        return false;
    if (a->secure && !is_secure(x->url))
        return false;
    if (a->http_only && !x->http_api)
        return false;
    if (a->ss != SS_NONE && x->cross_site && !(x->http_api && x->top_level_nav))
        return false;
    return a->secure || (a->ss != SS_NONE && !a->partitioned);
}

/**
 * Return what holds for a request of a bare frame.
 * @param x (const CookieCtx*)
 * @return (CookieCtx)
 */
static CookieCtx bare_ctx(const CookieCtx* x) {
    CookieCtx c   = *x;
    c.third_party = true;
    c.cross_site  = false;
    return c;
}

/**
 * Apply one Set-Cookie line (RFC 6265bis section 5.7); false when the cookie is refused.
 * @param j (CookieJar*)
 * @param ctx (const CookieCtx*)
 * @param line (Str)
 * @return (bool)
 */
bool cookie_jar_set(CookieJar* j, const CookieCtx* ctx, Str line) {
    const bool bare    = is_bare(ctx);
    const CookieCtx in = bare ? bare_ctx(ctx) : *ctx, *x = &in;
    if (!http_like(x->url) || !x->url->host.n || has_ctl(line))
        return false;
    bool more, eq, host_only;
    f64 now  = wall_ms();
    Str pair = line, rest = cut(&pair, ';', &more), name = pair, value = cut(&name, '=', &eq);
    if (!eq) {
        value = name;
        name  = S("");
    }
    name  = trim_wsp(name);
    value = trim_wsp(value);
    if (!(name.n + value.n) || name.n + value.n > MAX_NAME_VALUE)
        return false;
    Attrs a = {0};
    parse_attrs(rest, now, &a);
    if (a.dot || !is_ascii(a.domain) || !is_ascii(a.path))
        return false;
    char lower[MAX_ATTR];
    Str domain, path = a.explicit_path ? a.path : default_path(x->url->path);
    if (!cookie_domain(x->url->host, a.domain, lower, &domain, &host_only) || !attrs_allow(x, &a) ||
        !prefix_ok(name, value, &a, host_only, x->http_api))
        return false;

    Cookie c = {.name       = own(name),
                .value      = own(value),
                .domain     = own(domain),
                .path       = own(path),
                .partition  = a.partitioned || bare ? partition_key(x) : own(S("")),
                .created    = now,
                .accessed   = now,
                .expires    = a.has_age       ? a.age
                              : a.has_expires ? a.expires
                                              : (f64)INFINITY,
                .persistent = !bare && (a.has_age || a.has_expires),
                .host_only  = host_only,
                .secure     = a.secure,
                .http_only  = a.http_only,
                .answer     = x->answer,
                .same_site  = (u8)a.ss,
                .way        = str_eq(x->url->scheme, S("https")) ? 2 : 1};
    c.site   = site_of(c.domain);
    if (!x->http_api && !x->long_lived)
        c.expires = MIN(c.expires, now + SCRIPT_AGE_MS);
    pthread_mutex_lock(&j->lock);
    c.seq = j->seq++;
    drop_expired(j, now);
    bool ok = store(j, &c, x->http_api, is_secure(x->url));
    pthread_mutex_unlock(&j->lock);
    if (!ok)
        cookie_free(&c);
    return ok;
}

/**
 * Order Cookie pointers for the header: longest path first, then oldest first.
 * @param pa (const void*)
 * @param pb (const void*)
 * @return (int)
 */
static int send_order(const void* pa, const void* pb) {
    const Cookie *a = *(Cookie* const*)pa, *b = *(Cookie* const*)pb;
    if (a->path.n != b->path.n)
        return a->path.n < b->path.n ? 1 : -1;
    if (a->created != b->created)
        return a->created < b->created ? -1 : 1;
    return a->seq < b->seq ? -1 : a->seq > b->seq;
}

/**
 * Tell whether SameSite keeps a cookie from a request.
 * @param c (const Cookie*)
 * @param x (const CookieCtx*)
 * @return (bool)
 */
static bool site_forbids(const Cookie* c, const CookieCtx* x) {
    return x->cross_site && c->same_site != SS_NONE &&
           !(x->http_api && c->same_site != SS_STRICT && x->safe_method && x->top_level_nav);
}

/**
 * Append the matching cookies as "a=1; b=2" and mark them used; appends nothing for none.
 * @param j (CookieJar*)
 * @param ctx (const CookieCtx*)
 * @param out (Buf*)
 * @return (void)
 */
void cookie_jar_get(CookieJar* j, const CookieCtx* ctx, Buf* out) {
    const CookieCtx in = is_bare(ctx) ? bare_ctx(ctx) : *ctx, *x = &in;
    const Url* u = x->url;
    if (!http_like(u))
        return;
    bool secure = is_secure(u), first = true;
    Str key = {0}, path = u->path.n ? u->path : S("/");
    f64 now          = wall_ms();
    VEC(Cookie*) hit = {0};
    pthread_mutex_lock(&j->lock);
    drop_expired(j, now);
    for (size_t i = 0; i < j->v.n; i++) {
        Cookie* c = &j->v.p[i];
        if (c->host_only ? !str_eq(u->host, c->domain) : !domain_match(u->host, c->domain))
            continue;
        if (!path_match(path, c->path) || (c->secure && !secure) || (c->http_only && !x->http_api))
            continue;
        if (site_forbids(c, x))
            continue;
        if (c->partition.n || x->third_party) {
            if (!key.p)
                key = partition_key(x);
            if (!str_eq(key, c->partition))
                continue;
        }
        vec_push(&hit, c);
    }
    if (hit.n)
        qsort(hit.p, hit.n, sizeof *hit.p, send_order);
    for (size_t i = 0; i < hit.n; i++) {
        Cookie* c   = hit.p[i];
        c->accessed = now;
        if (!first)
            buf_puts(out, S("; "));
        first = false;
        if (c->name.n) {
            buf_puts(out, c->name);
            buf_putc(out, '=');
        }
        buf_puts(out, c->value);
    }
    pthread_mutex_unlock(&j->lock);
    vec_free(&hit);
    free((char*)key.p);
}

/**
 * Return the site that decides whether a cookie is kept: that of the page it was partitioned by.
 * @param c (const Cookie*)
 * @return (Str)
 */
static Str keeper(const Cookie* c) {
    ptrdiff_t i = str_find(c->partition, S("://"));
    return i < 0 ? cookie_site(c) : str_sub(c->partition, (size_t)i + 3, c->partition.n);
}

/**
 * Let the cookies of a site outlive the session.
 * @param j (CookieJar*)
 * @param site (Str)
 * @return (bool) false when they did already
 */
bool cookie_jar_keep(CookieJar* j, Str site) {
    static char yes;
    pthread_mutex_lock(&j->lock);
    bool fresh = !map_has(&j->kept, site);
    if (fresh) {
        map_set(&j->kept, site, &yes);
        j->dirty = true;
    }
    pthread_mutex_unlock(&j->lock);
    return fresh;
}

/**
 * Tell whether the data of a site outlives the session.
 * @param j (CookieJar*)
 * @param site (Str)
 * @return (bool)
 */
bool cookie_jar_kept(CookieJar* j, Str site) {
    pthread_mutex_lock(&j->lock);
    bool kept = map_has(&j->kept, site);
    pthread_mutex_unlock(&j->lock);
    return kept;
}

/**
 * Append one field of the cookie file with tab and '%' encoded, then a tab.
 * @param b (Buf*)
 * @param s (Str)
 * @return (void)
 */
static void put_field(Buf* b, Str s) {
    for (size_t i = 0; i < s.n; i++) {
        if (s.p[i] == '\t')
            buf_puts(b, S("%09"));
        else if (s.p[i] == '%')
            buf_puts(b, S("%25"));
        else
            buf_putc(b, s.p[i]);
    }
    buf_putc(b, '\t');
}

/**
 * Append the line of a cookie to the file.
 * @param c (const Cookie*)
 * @param b (Buf*)
 * @return (void)
 */
static void put_line(const Cookie* c, Buf* b) {
    put_field(b, c->domain);
    put_field(b, c->path);
    put_field(b, c->partition);
    put_field(b, c->name);
    put_field(b, c->value);
    buf_printf(b, "%.0f\t%.0f\t%.0f\t%d%d%d%d\n", c->created, c->accessed,
               c->persistent ? c->expires : 0, c->host_only, c->secure, c->http_only, c->same_site);
}

/**
 * Append the cookie file; the caller holds the lock.
 * @param j (const CookieJar*)
 * @param b (Buf*)
 * @return (void)
 */
static void serialize(const CookieJar* j, Buf* b) {
    buf_puts(b, S(FILE_MAGIC "\n"));
    for (size_t i = 0; i < j->v.n; i++)
        if (lasts(j, &j->v.p[i]) && map_has(&j->kept, keeper(&j->v.p[i])))
            put_line(&j->v.p[i], b);
    for (size_t i = 0; j->resumes && i < j->past.n; i++)
        put_line(&j->past.p[i], b);
}

/**
 * Read the times of a line of the cookie file: created, used last, and the end.
 * @param f (const Str*) three fields
 * @param t (f64[3])
 * @return (bool)
 */
static bool line_times(const Str* f, f64 t[3]) {
    for (int i = 0; i < 3; i++) {
        char z[32];
        if (!f[i].n || f[i].n >= sizeof z)
            return false;
        memcpy(z, f[i].p, f[i].n);
        z[f[i].n] = 0;
        char* end;
        t[i] = strtod(z, &end);
        if (*end || !(t[i] >= 0 && t[i] < 1e15))
            return false;
    }
    return true;
}

/**
 * Load one line of the cookie file; false when damaged, true also for a skipped expired cookie.
 * @param j (CookieJar*)
 * @param line (Str)
 * @param now (f64)
 * @return (bool)
 */
static bool load_line(CookieJar* j, Str line, f64 now) {
    Str f[9];
    bool tab = true;
    for (size_t i = 0; i < 9; i++) {
        if (!tab)
            return false;
        f[i] = line;
        line = cut(&f[i], '\t', &tab);
    }
    if (tab || f[8].n != 4 || !f[0].n || !f[1].n || f[1].p[0] != '/')
        return false;
    f64 t[3];
    if (!line_times(f + 5, t))
        return false;
    for (int i = 0; i < 4; i++)
        if (f[8].p[i] < '0' || f[8].p[i] > (i == 3 ? '3' : '1'))
            return false;
    const bool session = t[2] == 0;
    if (session ? t[1] < now - PAST_MS : t[2] <= now)
        return true;
    Str s[5];
    bool ok = true;
    for (int i = 0; i < 5; i++) {
        Buf b = {0};
        url_percent_decode(f[i], &b);
        s[i] = own(buf_str(&b));
        ok &= !has_ctl(s[i]);
        buf_free(&b);
    }
    Cookie c = {.domain     = s[0],
                .path       = s[1],
                .partition  = s[2],
                .name       = s[3],
                .value      = s[4],
                .created    = MIN(t[0], now),
                .accessed   = MIN(t[1], now),
                .expires    = session ? (f64)INFINITY : MIN(t[2], now + MAX_AGE_MS),
                .seq        = j->seq++,
                .persistent = !session,
                .host_only  = f[8].p[0] == '1',
                .secure     = f[8].p[1] == '1',
                .http_only  = f[8].p[2] == '1',
                .same_site  = (u8)(f[8].p[3] - '0')};
    if (!ok || c.name.n + c.value.n > MAX_NAME_VALUE ||
        (!c.host_only && is_public_suffix(c.domain))) {
        cookie_free(&c);
        return ok;
    }
    c.site = site_of(c.domain);
    if (session) {
        vec_push(&j->past, c);
        return true;
    }
    static char yes;
    map_set(&j->kept, keeper(&c), &yes);
    vec_push(&j->v, c);
    return true;
}

/**
 * Fill the jar from its file; a missing, foreign or damaged one leaves out what is unusable.
 * @param j (CookieJar*)
 * @return (void)
 */
static void load(CookieJar* j) {
    Buf b = {0};
    if (file_read_own(j->path, &b)) {
        f64 now = wall_ms();
        bool nl;
        Str all = buf_str(&b), line = all;
        all     = cut(&line, '\n', &nl);
        bool ok = str_eq(line, S(FILE_MAGIC));
        int bad = 0;
        while (ok && all.n && j->v.n < MAX_TOTAL && j->past.n < MAX_TOTAL) {
            line = all;
            all  = cut(&line, '\n', &nl);
            bad += line.n && !load_line(j, line, now);
        }
        if (!ok || bad)
            LOGW("cookie", "%s: %s", j->path,
                 ok ? "skipped damaged lines" : "not a cookie file, ignored");
    }
    buf_free(&b);
}

/**
 * Write the jar to disk when it changed, every five seconds at most unless forced.
 * @param j (CookieJar*)
 * @param force (bool)
 * @return (void)
 */
void cookie_jar_flush(CookieJar* j, bool force) {
    if (!j->path)
        return;
    f64 now = now_ms();
    Buf b   = {0};
    if (force)
        pthread_mutex_lock(&j->io);
    else if (pthread_mutex_trylock(&j->io))
        return;
    pthread_mutex_lock(&j->lock);
    bool due = j->dirty && (force || now - j->flushed >= FLUSH_MS);
    if (due) {
        serialize(j, &b);
        j->dirty   = false;
        j->flushed = now;
    }
    pthread_mutex_unlock(&j->lock);
    if (due && !file_replace(j->path, buf_str(&b), true)) {
        LOGW("cookie", "cannot write %s: %s", j->path, strerror(errno));
        pthread_mutex_lock(&j->lock);
        j->dirty = true;
        pthread_mutex_unlock(&j->lock);
    }
    pthread_mutex_unlock(&j->io);
    buf_free(&b);
}

/**
 * Write the jar when that is due, or say when it will be. Whatever changes, also while no page asks
 * for anything, is on the disk five seconds later.
 * @param j (CookieJar*)
 * @param now (f64)
 * @param wake (f64*)
 * @return (void)
 */
void cookie_jar_turn(CookieJar* j, f64 now, f64* wake) {
    if (!j->path)
        return;
    pthread_mutex_lock(&j->lock);
    const f64 at = j->dirty ? j->flushed + FLUSH_MS : INFINITY;
    pthread_mutex_unlock(&j->lock);
    if (at <= now)
        cookie_jar_flush(j, false);
    else
        *wake = MIN(*wake, at);
}

/**
 * Open the jar kept in dir/cookies; NULL or an empty dir keeps cookies in memory only.
 * @param dir (const char*)
 * @return (CookieJar*)
 */
CookieJar* cookie_jar_new(const char* dir) {
    CookieJar* j = xcalloc(1, sizeof *j);
    pthread_mutex_init(&j->lock, NULL);
    pthread_mutex_init(&j->io, NULL);
    if (dir && *dir) {
        Buf b = {0};
        buf_printf(&b, "%s/cookies", dir);
        j->path = str_dupz(buf_str(&b));
        buf_free(&b);
        load(j);
    }
    j->flushed = -FLUSH_MS;
    return j;
}

/**
 * Forget what is known for taking back the cookies of another browser; the caller holds the lock.
 * @param j (CookieJar*)
 * @return (void)
 */
static void bring_forget(CookieJar* j) {
    for (size_t i = 0; i < j->ousted.n; i++)
        cookie_free(&j->ousted.p[i]);
    for (size_t i = 0; i < j->newly_kept.n; i++)
        free(j->newly_kept.p[i]);
    vec_free(&j->ousted);
    vec_free(&j->newly_kept);
    j->brought = j->brought_end = 0;
}

/**
 * Forget the cookies of the last run that no tab has come back for; the caller holds the lock.
 * @param j (CookieJar*)
 * @return (void)
 */
static void past_free(CookieJar* j) {
    j->dirty |= j->past.n > 0;
    for (size_t i = 0; i < j->past.n; i++)
        cookie_free(&j->past.p[i]);
    vec_free(&j->past);
}

/**
 * Say whether cookies that end with the session are written, for the next run to go on with; off
 * at first. Off forgets those of the last run.
 * @param j (CookieJar*)
 * @param on (bool)
 * @return (void)
 */
void cookie_jar_set_resume(CookieJar* j, bool on) {
    pthread_mutex_lock(&j->lock);
    j->dirty |= on != j->resumes;
    j->resumes = on;
    if (!on)
        past_free(j);
    pthread_mutex_unlock(&j->lock);
}

/**
 * Find the cookie whose place another one would take.
 * @param j (const CookieJar*)
 * @param c (const Cookie*)
 * @return (size_t) SIZE_MAX when there is none
 */
static size_t place_of(const CookieJar* j, const Cookie* c) {
    for (size_t i = 0; i < j->v.n; i++) {
        const Cookie* o = &j->v.p[i];
        if (str_eq(o->name, c->name) && str_eq(o->domain, c->domain) &&
            o->host_only == c->host_only && str_eq(o->path, c->path) &&
            str_eq(o->partition, c->partition))
            return i;
    }
    return SIZE_MAX;
}

/**
 * Go on with the session cookies that the last run had for a site.
 * @param j (CookieJar*)
 * @param site (Str)
 * @return (void)
 */
void cookie_jar_resume(CookieJar* j, Str site) {
    static char yes;
    size_t left = 0;
    pthread_mutex_lock(&j->lock);
    for (size_t i = 0; i < j->past.n; i++) {
        Cookie* c = &j->past.p[i];
        if (!str_eq(keeper(c), site)) {
            j->past.p[left++] = *c;
            continue;
        }
        map_set(&j->kept, site, &yes);
        if (place_of(j, c) != SIZE_MAX)
            cookie_free(c);
        else
            vec_push(&j->v, *c);
    }
    j->past.n = left;
    pthread_mutex_unlock(&j->lock);
}

/**
 * Delete all cookies, in memory and on disk.
 * @param j (CookieJar*)
 * @return (void)
 */
void cookie_jar_clear(CookieJar* j) {
    pthread_mutex_lock(&j->lock);
    for (size_t i = 0; i < j->v.n; i++)
        cookie_free(&j->v.p[i]);
    j->v.n = 0;
    bring_forget(j);
    past_free(j);
    map_free(&j->kept);
    j->dirty = true;
    pthread_mutex_unlock(&j->lock);
    cookie_jar_flush(j, true);
}

/**
 * Write unsaved cookies and free the jar; NULL is allowed.
 * @param j (CookieJar*)
 * @return (void)
 */
void cookie_jar_free(CookieJar* j) {
    if (!j)
        return;
    j->dirty |= j->resumes;
    cookie_jar_flush(j, true);
    for (size_t i = 0; i < j->v.n; i++)
        cookie_free(&j->v.p[i]);
    vec_free(&j->v);
    bring_forget(j);
    past_free(j);
    map_free(&j->kept);
    pthread_mutex_destroy(&j->lock);
    pthread_mutex_destroy(&j->io);
    free(j->path);
    free(j);
}

/**
 * Return the number of cookies that have not expired.
 * @param j (CookieJar*)
 * @return (size_t)
 */
size_t cookie_jar_count(CookieJar* j) {
    pthread_mutex_lock(&j->lock);
    drop_expired(j, wall_ms());
    size_t n = j->v.n;
    pthread_mutex_unlock(&j->lock);
    return n;
}

/**
 * Tell whether a cookie is one of a site, or kept by another one in its pages.
 * @param c (const Cookie*)
 * @param site (Str)
 * @return (bool)
 */
static bool of_this_site(const Cookie* c, Str site) {
    return str_eq(cookie_site(c), site) || (c->partition.n && net_key_of_site(c->partition, site));
}

/**
 * Go through some cookies for those of a site and those that others keep in its pages.
 * @param all (Cookie*)
 * @param count (size_t*) shrinks when they are dropped
 * @param site (Str) registrable domain, or a host without one
 * @param drop (bool)
 * @param bytes (u64*) grows by the size of their names and values
 * @return (size_t) how many there are
 */
static size_t of_site(Cookie* all, size_t* count, Str site, bool drop, u64* bytes) {
    size_t n = 0, kept = 0;
    for (size_t i = 0; i < *count; i++) {
        Cookie* c      = &all[i];
        const bool its = of_this_site(c, site);
        n += its;
        if (its)
            *bytes += c->name.n + c->value.n;
        if (its && drop)
            cookie_free(c);
        else
            all[kept++] = *c;
    }
    *count = kept;
    return n;
}

/**
 * Count the cookies of a site and those that others keep in its pages; drop deletes them too.
 * @param j (CookieJar*)
 * @param site (Str) registrable domain, or a host without one
 * @param drop (bool)
 * @param bytes (u64*) grows by the size of their names and values
 * @return (size_t)
 */
size_t cookie_jar_site(CookieJar* j, Str site, bool drop, u64* bytes) {
    pthread_mutex_lock(&j->lock);
    drop_expired(j, wall_ms());
    const size_t n = of_site(j->v.p, &j->v.n, site, drop, bytes) +
                     of_site(j->past.p, &j->past.n, site, drop, bytes);
    j->dirty |= drop && n;
    for (size_t i = drop ? j->ousted.n : 0; i-- > 0;)
        if (of_this_site(&j->ousted.p[i], site)) {
            cookie_free(&j->ousted.p[i]);
            vec_remove(&j->ousted, i);
        }
    pthread_mutex_unlock(&j->lock);
    if (drop && n)
        cookie_jar_flush(j, true);
    return n;
}

/**
 * Delete the cookies that answers have set, for the requests were made before all was deleted.
 * @param j (CookieJar*)
 * @param site (Str) registrable domain, or a host without one; empty for every site
 * @return (void)
 */
void cookie_jar_late(CookieJar* j, Str site) {
    size_t kept = 0, before;
    pthread_mutex_lock(&j->lock);
    before = j->v.n;
    for (size_t i = 0; i < before; i++) {
        Cookie* c = &j->v.p[i];
        if (c->answer && (!site.n || of_this_site(c, site)))
            cookie_free(c);
        else
            j->v.p[kept++] = *c;
    }
    j->v.n = kept;
    j->dirty |= kept < before;
    pthread_mutex_unlock(&j->lock);
    if (kept < before)
        cookie_jar_flush(j, true);
}

/**
 * Call fn for every cookie of the jar, which stays locked meanwhile.
 * @param j (CookieJar*)
 * @param fn (void (*)(void* ud, const CookieInfo* c))
 * @param ud (void*)
 * @return (void)
 */
void cookie_jar_each(CookieJar* j, void (*fn)(void* ud, const CookieInfo* c), void* ud) {
    pthread_mutex_lock(&j->lock);
    drop_expired(j, wall_ms());
    for (size_t i = 0; i < j->v.n; i++) {
        const Cookie* c = &j->v.p[i];
        fn(ud, &(CookieInfo){.name       = c->name,
                             .value      = c->value,
                             .domain     = c->domain,
                             .path       = c->path,
                             .partition  = c->partition,
                             .expires    = c->expires,
                             .persistent = c->persistent,
                             .host_only  = c->host_only,
                             .secure     = c->secure,
                             .http_only  = c->http_only,
                             .same_site  = c->same_site,
                             .way        = c->way});
    }
    pthread_mutex_unlock(&j->lock);
}

/**
 * Tell whether a text is one that a cookie line could have had there.
 * @param s (Str)
 * @return (bool)
 */
static bool fits_line(Str s) {
    return !has_ctl(s) && str_find_ch(s, ';') < 0 && trim_wsp(s).n == s.n;
}

/**
 * Tell whether a text is the host of a web address as url_parse writes it.
 * @param host (Str)
 * @return (bool)
 */
static bool is_host(Str host) {
    Buf b = {0};
    Url u = {0};
    buf_printf(&b, "https://" STR_FMT "/", STR_ARG(host));
    const bool ok =
        host.n && host.n <= MAX_ATTR && url_parse(buf_str(&b), NULL, &u) && str_eq(u.host, host);
    url_free(&u);
    buf_free(&b);
    return ok;
}

/**
 * Tell whether a text is a site as partition_key writes it.
 * @param s (Str)
 * @return (bool)
 */
static bool is_partition(Str s) {
    CookieCtx c = {.partition = s};
    Url u       = {0};
    bool ok     = url_parse(s, NULL, &u) && u.host.n &&
              (str_eq(u.scheme, S("https")) || str_eq(u.scheme, S("http")));
    url_free(&u);
    if (ok) {
        const Str key = partition_key(&c);
        ok            = str_eq(key, s);
        free((char*)key.p);
    }
    return ok;
}

/**
 * Tell whether a site could have set a cookie like that, and it is not over.
 * @param b (const CookieBring*)
 * @param now (f64)
 * @return (bool)
 */
static bool bring_ok(const CookieBring* b, f64 now) {
    const CookieInfo* c = &b->c;
    Attrs a             = {.secure = c->secure, .http_only = c->http_only};
    a.path              = c->path;
    a.explicit_path     = true;
    if (!(c->name.n + c->value.n) || c->name.n + c->value.n > MAX_NAME_VALUE ||
        !fits_line(c->name) || str_find_ch(c->name, '=') >= 0 || !fits_line(c->value))
        return false;
    if (!c->path.n || c->path.p[0] != '/' || c->path.n > MAX_ATTR || !is_ascii(c->path) ||
        !fits_line(c->path) || !is_host(c->domain))
        return false;
    if (!c->host_only && !psl_registrable_domain(c->domain).n)
        return false;
    if (!c->secure && (c->same_site == SS_NONE || c->partition.n))
        return false;
    if (c->partition.n && !is_partition(c->partition))
        return false;
    return c->same_site <= SS_STRICT && (!c->persistent || c->expires > now) &&
           prefix_ok(c->name, c->value, &a, c->host_only, true);
}

/**
 * Return the registrable domain of a cookie that is not in a jar, or its host.
 * @param c (const CookieInfo*)
 * @return (Str)
 */
static Str bring_site(const CookieInfo* c) {
    return str_sub(c->domain, site_of(c->domain), c->domain.n);
}

/**
 * Tell whether a cookie of the same name was used on the same site after another one was set. Also
 * one for another host or path counts: with both, the site would read either.
 * @param j (const CookieJar*)
 * @param b (const CookieBring*)
 * @return (bool)
 */
static bool newer_here(const CookieJar* j, const CookieBring* b) {
    const Str site = bring_site(&b->c);
    for (size_t i = 0; i < j->v.n; i++) {
        const Cookie* o = &j->v.p[i];
        if (str_eq(o->name, b->c.name) && MAX(o->created, o->accessed) >= b->set &&
            str_eq(o->partition, b->c.partition) && str_eq(cookie_site(o), site))
            return true;
    }
    return false;
}

/**
 * Tell whether there is room for one more cookie without another having to go.
 * @param j (const CookieJar*)
 * @param c (const Cookie*)
 * @return (bool)
 */
static bool has_room(const CookieJar* j, const Cookie* c) {
    size_t n = 0;
    for (size_t i = 0; i < j->v.n; i++)
        n += share_limit(&j->v.p[i], c);
    return n < KEEP_PER_SITE && j->v.n < KEEP_TOTAL;
}

/**
 * Store one cookie of another browser and note what it replaced.
 * @param j (CookieJar*) locked
 * @param b (CookieBring*)
 * @param now (f64)
 * @return (void)
 */
static void bring_one(CookieJar* j, CookieBring* b, f64 now) {
    static char yes;
    const CookieInfo* c = &b->c;
    const Cookie like   = {.name      = c->name,
                           .domain    = c->domain,
                           .path      = c->path,
                           .partition = c->partition,
                           .host_only = c->host_only,
                           .site      = site_of(c->domain)};
    const size_t old    = place_of(j, &like);
    if (old != SIZE_MAX && j->v.p[old].seq >= j->brought)
        return;
    if (old == SIZE_MAX && !has_room(j, &like)) {
        b->fate = BRING_FULL;
        return;
    }
    if (old != SIZE_MAX) {
        vec_push(&j->ousted, j->v.p[old]);
        vec_remove(&j->v, old);
    }
    Cookie mine = {.name       = own(c->name),
                   .value      = own(c->value),
                   .domain     = own(c->domain),
                   .path       = own(c->path),
                   .partition  = own(c->partition),
                   .created    = CLAMP(b->created, 0, now),
                   .accessed   = CLAMP(b->used, 0, now),
                   .expires    = c->persistent ? MIN(c->expires, now + MAX_AGE_MS) : (f64)INFINITY,
                   .seq        = j->seq++,
                   .persistent = c->persistent,
                   .host_only  = c->host_only,
                   .secure     = c->secure,
                   .http_only  = c->http_only,
                   .same_site  = c->same_site};
    mine.site   = site_of(mine.domain);
    if (!map_has(&j->kept, keeper(&mine))) {
        map_set(&j->kept, keeper(&mine), &yes);
        vec_push(&j->newly_kept, str_dupz(keeper(&mine)));
    }
    vec_push(&j->v, mine);
}

/**
 * Take over cookies of another browser. A site of which one was used here after the one that would
 * replace it was set stays as it is: half of one sign-in and half of another are none.
 * @param j (CookieJar*)
 * @param v (CookieBring*) the most important first; gets what became of each
 * @param n (size_t)
 * @return (void)
 */
void cookie_jar_bring(CookieJar* j, CookieBring* v, size_t n) {
    static char yes;
    const f64 now = wall_ms();
    Map newer     = {0};
    pthread_mutex_lock(&j->lock);
    drop_expired(j, now);
    bring_forget(j);
    j->brought = j->seq;
    for (size_t i = 0; i < n; i++) {
        v[i].fate = bring_ok(&v[i], now) ? BRING_TAKEN : BRING_BAD;
        if (v[i].fate == BRING_BAD)
            continue;
        if (newer_here(j, &v[i]))
            map_set(&newer, bring_site(&v[i].c), &yes);
    }
    for (size_t i = 0; i < n; i++)
        if (v[i].fate == BRING_TAKEN) {
            if (map_has(&newer, bring_site(&v[i].c)))
                v[i].fate = BRING_NEWER;
            else
                bring_one(j, &v[i], now);
        }
    j->brought_end = j->seq;
    j->dirty       = true;
    pthread_mutex_unlock(&j->lock);
    map_free(&newer);
    cookie_jar_flush(j, true);
}

/**
 * Take back what cookie_jar_bring did last. What was there comes back, unless the site has set a
 * new one in its place.
 * @param j (CookieJar*)
 * @return (bool) false when nothing is known of it
 */
bool cookie_jar_unbring(CookieJar* j) {
    pthread_mutex_lock(&j->lock);
    const bool any = j->brought_end > j->brought;
    for (size_t i = j->v.n; any && i-- > 0;)
        if (j->v.p[i].seq >= j->brought && j->v.p[i].seq < j->brought_end)
            drop(j, i);
    for (size_t i = j->ousted.n; i-- > 0;) {
        const Cookie* o = &j->ousted.p[i];
        if (place_of(j, o) != SIZE_MAX)
            continue;
        vec_push(&j->v, *o);
        vec_remove(&j->ousted, i);
    }
    for (size_t i = 0; i < j->newly_kept.n; i++)
        map_del(&j->kept, str_c(j->newly_kept.p[i]));
    bring_forget(j);
    j->dirty |= any;
    pthread_mutex_unlock(&j->lock);
    if (any)
        cookie_jar_flush(j, true);
    return any;
}
