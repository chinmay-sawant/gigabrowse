#include "http.h"
#include <stdio.h>

typedef struct HstsEnt {
    f64 until;
    bool sub;
} HstsEnt;

struct Hsts {
    Map m;
    Map sites;
    char* path;
};

enum { HSTS_MAX = 20000, HSTS_SITE = 64 };

/**
 * Return the site that an entry counts for: the registrable domain, or a host without one.
 * @param host (Str)
 * @return (Str) a part of host
 */
static Str site_of(Str host) {
    Str site = psl_registrable_domain(host);
    return site.n ? site : host;
}

/**
 * Count one entry more or less for the site of a host.
 * @param h (Hsts*)
 * @param host (Str)
 * @param by (int)
 * @return (void)
 */
static void count(Hsts* h, Str host, int by) {
    Str site   = site_of(host);
    intptr_t n = (intptr_t)map_get(&h->sites, site) + by;
    if (n > 0)
        map_set(&h->sites, site, (void*)n);
    else
        map_del(&h->sites, site);
}

/**
 * Forget an entry.
 * @param h (Hsts*)
 * @param e (const MapEnt*)
 * @return (void)
 */
static void drop(Hsts* h, const MapEnt* e) {
    count(h, e->key, -1);
    free(e->val);
    map_del(&h->m, e->key);
}

/**
 * Drop the entry of a site that ends first, its own name last.
 * @param h (Hsts*)
 * @param site (Str)
 * @return (void)
 */
static void drop_one(Hsts* h, Str site) {
    const MapEnt* first = NULL;
    for (size_t i = 0; i < h->m.cap; i++) {
        const MapEnt* e = &h->m.ents[i];
        if (!e->used || !str_eq(site_of(e->key), site))
            continue;
        bool own = e->key.n == site.n, had_own = first && first->key.n == site.n;
        if (!first || (had_own && !own) ||
            (had_own == own &&
             ((const HstsEnt*)e->val)->until < ((const HstsEnt*)first->val)->until))
            first = e;
    }
    if (first)
        drop(h, first);
}

/**
 * Return the site that has the most entries; of several the one whose entry ends first.
 * @param h (const Hsts*)
 * @return (Str) borrowed from the table
 */
static Str crowded(const Hsts* h) {
    Str most     = {0};
    intptr_t max = 0;
    f64 until    = 0;
    for (size_t i = 0; i < h->m.cap; i++) {
        const MapEnt* e = &h->m.ents[i];
        if (!e->used)
            continue;
        Str site         = site_of(e->key);
        const intptr_t n = (intptr_t)map_get(&h->sites, site);
        const f64 ends   = ((const HstsEnt*)e->val)->until;
        if (n > max || (n == max && ends < until)) {
            max   = n;
            most  = site;
            until = ends;
        }
    }
    return most;
}

/**
 * Make room for the entry of a new host.
 * @param h (Hsts*)
 * @param host (Str)
 * @return (void)
 */
static void make_room(Hsts* h, Str host) {
    Str site = site_of(host);
    if ((intptr_t)map_get(&h->sites, site) >= HSTS_SITE)
        drop_one(h, site);
    else if (h->m.n >= HSTS_MAX)
        drop_one(h, crowded(h));
}

/**
 * Store or replace the entry of a host.
 * @param h (Hsts*)
 * @param host (Str)
 * @param until (f64)
 * @param sub (bool)
 * @return (void)
 */
static void put(Hsts* h, Str host, f64 until, bool sub) {
    HstsEnt* e = map_get(&h->m, host);
    if (!e) {
        make_room(h, host);
        e = xcalloc(1, sizeof *e);
        map_set(&h->m, host, e);
        count(h, host, 1);
    }
    *e = (HstsEnt){until, sub};
}

/**
 * Load the HSTS table from profile/hsts; NULL keeps it in memory only.
 * @param profile (const char*)
 * @return (Hsts*)
 */
Hsts* hsts_new(const char* profile) {
    Hsts* h = xcalloc(1, sizeof *h);
    Buf p = {0}, f = {0};
    if (!profile)
        return h;
    buf_printf(&p, "%s/hsts", profile);
    buf_putc(&p, 0);
    h->path = p.p;
    f64 now = wall_ms();
    if (file_read(h->path, &f)) {
        Str s = buf_str(&f);
        while (s.n) {
            ptrdiff_t nl = str_find_ch(s, '\n');
            Str l        = nl < 0 ? s : str_sub(s, 0, (size_t)nl);
            s            = nl < 0 ? (Str){0} : str_sub(s, (size_t)nl + 1, s.n);
            f64 t        = 0;
            size_t i     = 0;
            for (; i < l.n && i < 15 && ch_digit(l.p[i]); i++)
                t = t * 10 + (l.p[i] - '0');
            if (!i || i + 3 >= l.n || l.p[i] != ' ' || l.p[i + 2] != ' ' || t * 1000 < now)
                continue;
            put(h, str_sub(l, i + 3, l.n), t * 1000, l.p[i + 1] == '1');
        }
    }
    buf_free(&f);
    return h;
}

/**
 * Write the entries that have not expired to the profile.
 * @param h (Hsts*)
 * @return (void)
 */
static void save(Hsts* h) {
    if (!h->path)
        return;
    Buf b   = {0};
    f64 now = wall_ms();
    for (size_t i = 0; i < h->m.cap; i++)
        if (h->m.ents[i].used) {
            HstsEnt* e = h->m.ents[i].val;
            if (e->until > now)
                buf_printf(&b, "%.0f %d " STR_FMT "\n", e->until / 1000, e->sub,
                           STR_ARG(h->m.ents[i].key));
        }
    write_atomic(h->path, buf_str(&b));
    buf_free(&b);
}

/**
 * Forget the hosts of a site: the list tells which sites were visited.
 * @param h (Hsts*)
 * @param site (Str) registrable domain, or a host without one; empty for every site
 * @return (void)
 */
void hsts_forget(Hsts* h, Str site) {
    Map kept   = {0};
    size_t had = h->m.n;
    for (size_t i = 0; i < h->m.cap; i++) {
        const MapEnt* e = &h->m.ents[i];
        if (e->used && site.n && !str_eq(site_of(e->key), site))
            map_set(&kept, e->key, e->val);
        else if (e->used)
            free(e->val);
    }
    map_free(&h->m);
    h->m = kept;
    map_free(&h->sites);
    h->sites = (Map){0};
    for (size_t i = 0; i < kept.cap; i++)
        if (kept.ents[i].used)
            count(h, kept.ents[i].key, 1);
    if (kept.n != had)
        save(h);
}

/**
 * Free the table; hsts_note has saved every change already.
 * @param h (Hsts*)
 * @return (void)
 */
void hsts_free(Hsts* h) {
    for (size_t i = 0; i < h->m.cap; i++)
        if (h->m.ents[i].used)
            free(h->m.ents[i].val);
    map_free(&h->m);
    map_free(&h->sites);
    free(h->path);
    free(h);
}

/**
 * Tell whether a host, or a parent with includeSubDomains, demands https.
 * @param h (Hsts*)
 * @param host (Str)
 * @return (bool)
 */
bool hsts_check(Hsts* h, Str host) {
    if (host.n && host.p[host.n - 1] == '.')
        host.n--;
    if (!h->m.n || host_is_ip(host) || host_is_local(host))
        return false;
    f64 now = wall_ms();
    for (Str s = host;;) {
        HstsEnt* e = map_get(&h->m, s);
        if (e && e->until > now && (e->sub || s.n == host.n))
            return true;
        ptrdiff_t dot = str_find_ch(s, '.');
        if (dot < 0)
            return false;
        s = str_sub(s, (size_t)dot + 1, s.n);
    }
}

/**
 * Parse Strict-Transport-Security; false when a repeated or malformed directive voids it, or
 * max-age is missing.
 * @param v (Str)
 * @param age (f64*) seconds, capped at ten years
 * @param sub (bool*)
 * @return (bool)
 */
static bool parse_sts(Str v, f64* age, bool* sub) {
    *age = -1;
    *sub = false;
    while (v.n) {
        ptrdiff_t semi = str_find_ch(v, ';');
        Str d          = str_trim(semi < 0 ? v : str_sub(v, 0, (size_t)semi));
        v              = semi < 0 ? (Str){0} : str_sub(v, (size_t)semi + 1, v.n);
        ptrdiff_t eq   = str_find_ch(d, '=');
        Str k          = str_trim(eq < 0 ? d : str_sub(d, 0, (size_t)eq)),
            x          = eq < 0 ? (Str){0} : str_trim(str_sub(d, (size_t)eq + 1, d.n));
        if (x.n >= 2 && x.p[0] == '"' && x.p[x.n - 1] == '"')
            x = str_sub(x, 1, x.n - 1);
        if (str_ieq(k, S("includeSubDomains"))) {
            if (eq >= 0)
                return false;
            *sub = true;
        } else if (str_ieq(k, S("max-age"))) {
            if (*age >= 0 || !x.n)
                return false;
            *age = 0;
            for (size_t i = 0; i < x.n; i++) {
                if (!ch_digit(x.p[i]))
                    return false;
                *age = MIN(*age * 10 + (x.p[i] - '0'), 63072000.0 * 5);
            }
        }
    }
    return *age >= 0;
}

/**
 * Apply a Strict-Transport-Security value received over TLS; a malformed one is ignored.
 * @param h (Hsts*)
 * @param host (Str)
 * @param v (Str)
 * @return (void)
 */
void hsts_note(Hsts* h, Str host, Str v) {
    f64 age;
    bool sub;
    if (host.n && host.p[host.n - 1] == '.')
        host.n--;
    if (host_is_ip(host) || host_is_local(host) || !parse_sts(v, &age, &sub))
        return;
    HstsEnt* e = map_get(&h->m, host);
    f64 until  = wall_ms() + age * 1000;
    if (age == 0) {
        if (!e)
            return;
        free(e);
        map_del(&h->m, host);
        count(h, host, -1);
        save(h);
        return;
    }
    bool minor = e && e->sub == sub && until - e->until < 6 * 3600e3 && until > e->until - 1000;
    if (minor)
        return;
    put(h, host, until, sub);
    save(h);
}
