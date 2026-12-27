#include "trouble.h"
#include "net.h"
#include <math.h>

#define DAY 864e5

enum { DEPTH_MAX = 4 };

/**
 * Tell whether an error has a word in it.
 * @param f (const Findings*)
 * @param word (const char*)
 * @return (bool)
 */
static bool says(const Findings* f, const char* word) {
    return str_find(str_c(f->error), str_c(word)) >= 0;
}

/**
 * Name the cause when the site was reached and the encryption failed.
 * @param f (const Findings*)
 * @return (Cause)
 */
static Cause cause_of_tls(const Findings* f) {
    if (says(f, "not yet valid") || says(f, "expired")) {
        const bool off = f->theirs > 0 ? fabs(f->now - f->theirs) > DAY : f->now < f->built;
        return off ? CAUSE_CLOCK : CAUSE_CERT_TIME;
    }
    if (f->away[0])
        return CAUSE_AWAY;
    if (says(f, "mismatch"))
        return CAUSE_CERT_NAME;
    if (says(f, "certificate"))
        return CAUSE_CERT_UNKNOWN;
    return f->plain ? CAUSE_PLAIN_ONLY : CAUSE_NO_CIPHER;
}

/**
 * Name the cause that fits what was found.
 * @param f (const Findings*)
 * @return (Cause)
 */
Cause trouble_cause(const Findings* f) {
    if (f->answered)
        return CAUSE_FINE;
    if (!f->up && !f->inside)
        return CAUSE_OFFLINE;
    if (str_starts(str_c(f->error), S("proxy: ")))
        return CAUSE_PROXY;
    if (says(f, "the proxy could not reach"))
        return CAUSE_PROXY_LOST;
    if (f->name == NAME_NOWHERE)
        return CAUSE_FILTER;
    if (f->name == NAME_SILENT || says(f, "name server") || says(f, "name lookup"))
        return CAUSE_NAME_SERVER;
    if (f->name == NAME_NONE || says(f, "dns: "))
        return CAUSE_NO_NAME;
    if (says(f, "tls: "))
        return cause_of_tls(f);
    if (f->away[0])
        return CAUSE_AWAY;
    if (f->plain && f->secure)
        return CAUSE_PLAIN_ONLY;
    if (says(f, "refused"))
        return CAUSE_REFUSED;
    return says(f, "timeout: ") || says(f, "unreachable") ? CAUSE_SILENT : CAUSE_OTHER;
}

typedef struct Search {
    Url found;
    bool is;
} Search;

/**
 * Take a text for the address that is looked for, if it is one, also when it was encoded again.
 * @param s (Search*)
 * @param text (Str)
 * @return (void)
 */
static void consider(Search* s, Str text) {
    Buf held = {0};
    buf_puts(&held, text);
    for (int i = 0; i < DEPTH_MAX && !s->is; i++) {
        const Str now = buf_str(&held);
        if (str_starts(now, S("http://")) || str_starts(now, S("https://"))) {
            s->is = url_parse(now, NULL, &s->found);
            break;
        }
        if (!str_starts(now, S("http%")) && !str_starts(now, S("https%")))
            break;
        Buf next = {0};
        url_percent_decode(now, &next);
        buf_free(&held);
        held = next;
    }
    buf_free(&held);
    if (s->is && (!s->found.host.n || s->found.username.n || s->found.password.n)) {
        url_free(&s->found);
        s->is = false;
    }
}

/**
 * url_form_parse callback: look at a parameter, whose name can be the address, too.
 * @param ud (void*) Search
 * @param k (Str)
 * @param v (Str)
 * @return (void)
 */
static void consider_param(void* ud, Str k, Str v) {
    if (!((Search*)ud)->is)
        consider(ud, v.n ? v : k);
}

/**
 * Find a whole address in another one that has it as a parameter, or at its end.
 * @param u (const Url*)
 * @return (Search)
 */
static Search address_within(const Url* u) {
    Search s = {0};

    for (size_t i = u->path.n ? (size_t)(u->path.p - u->href.p) : 0; i + 8 < u->href.n; i++) {
        const Str rest = str_sub(u->href, i, u->href.n);
        if (strchr("/?;", u->href.p[i]) && (str_starts(str_sub(rest, 1, rest.n), S("http://")) ||
                                            str_starts(str_sub(rest, 1, rest.n), S("https://")))) {
            consider(&s, str_sub(rest, 1, rest.n));
            return s;
        }
    }
    url_form_parse(u->query, consider_param, &s);
    for (size_t i = 0; i + 1 < u->path.n && !s.is; i++)
        if (u->path.p[i] == '/')
            consider(&s, str_sub(u->path, i + 1, u->path.n));
    return s;
}

/**
 * Read the address out of one that belongs to an ad server or a counter and leads on.
 * @param url (Str)
 * @param ad (bool) it is known to be one
 * @param out (Buf*) gets it, without what follows people
 * @return (bool) false when it belongs to nobody of that kind, or tells of no other site
 */
bool trouble_beyond(Str url, bool ad, Buf* out) {
    Url u;
    if (!url_parse(url, NULL, &u))
        return false;
    bool found = false;
    for (int i = 0; i < DEPTH_MAX; i++) {
        found |= url_unwrap(&u);
        if (!(ad && !i) && !block_tracker(u.host))
            break;
        found    = false;
        Search s = address_within(&u);
        if (!s.is)
            break;
        found = !url_near(&u, &s.found);
        url_free(&u);
        u = s.found;
        if (!found)
            break;
    }
    if (found) {
        url_strip(&u);
        buf_puts(out, u.href);
    }
    url_free(&u);
    return found;
}
