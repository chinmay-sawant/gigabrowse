#include "ext.h"

/**
 * Tell whether a text fits a glob, in which * stands for any characters.
 * @param glob (Str)
 * @param s (Str)
 * @param one (bool) ? stands for one character
 * @return (bool)
 */
bool glob_fits(Str glob, Str s, bool one) {
    size_t i = 0, k = 0, star = SIZE_MAX, mark = 0;
    while (k < s.n) {
        if (i < glob.n && glob.p[i] == '*') {
            star = ++i;
            mark = k;
        } else if (i < glob.n && (glob.p[i] == s.p[k] || (one && glob.p[i] == '?'))) {
            i++;
            k++;
        } else if (star != SIZE_MAX) {
            i = star;
            k = ++mark;
        } else
            return false;
    }
    while (i < glob.n && glob.p[i] == '*')
        i++;
    return i == glob.n;
}

static const struct {
    Str name;
    u8 bits;
} schemes[] = {{S("*"), SCHEME_HTTP | SCHEME_HTTPS | SCHEME_WS | SCHEME_WSS},
               {S("http"), SCHEME_HTTP},
               {S("https"), SCHEME_HTTPS},
               {S("file"), SCHEME_FILE},
               {S("ws"), SCHEME_WS},
               {S("wss"), SCHEME_WSS}};

/**
 * Return the bits of a scheme.
 * @param name (Str)
 * @return (u8) 0 for one that no pattern is about
 */
static u8 scheme_bits(Str name) {
    for (size_t i = 0; i < ARRAY_LEN(schemes); i++)
        if (str_eq(schemes[i].name, name))
            return schemes[i].bits;
    return 0;
}

/**
 * Read the host of a pattern, with its port.
 * @param host (Str)
 * @param out (ExtPattern*)
 * @return (bool)
 */
static bool host_read(Str host, ExtPattern* out) {
    ptrdiff_t colon = str_find_ch(host, ':');
    if (colon >= 0 && host.p[0] != '[') {
        Str port = str_sub(host, (size_t)colon + 1, host.n);
        host     = str_sub(host, 0, (size_t)colon);
        if (!str_eq(port, S("*"))) {
            out->port = 0;
            for (size_t i = 0; i < port.n; i++) {
                if (!ch_digit(port.p[i]) || out->port > 65535)
                    return false;
                out->port = out->port * 10 + port.p[i] - '0';
            }
        }
    }
    out->any_host = str_eq(host, S("*"));
    out->below    = str_starts(host, S("*."));
    out->host     = out->any_host ? S("") : out->below ? str_sub(host, 2, host.n) : host;
    return out->any_host || (out->host.n && str_find_ch(out->host, '*') < 0);
}

/**
 * Read a match pattern.
 * @param s (Str) borrowed by the pattern
 * @param out (ExtPattern*)
 * @return (bool) false when it is none
 */
bool pattern_parse(Str s, ExtPattern* out) {
    *out = (ExtPattern){.text = s, .port = -1};
    if (str_eq(s, S("<all_urls>"))) {
        out->schemes  = 31;
        out->any_host = true;
        out->path     = S("/*");
        return true;
    }
    ptrdiff_t at = str_find(s, S("://"));
    if (at <= 0 || !(out->schemes = scheme_bits(str_sub(s, 0, (size_t)at))))
        return false;
    s            = str_sub(s, (size_t)at + 3, s.n);
    ptrdiff_t to = str_find_ch(s, '/');
    if (to < 0)
        return false;
    out->path = str_sub(s, (size_t)to, s.n);
    if (out->schemes == SCHEME_FILE) {
        out->any_host = true;
        return true;
    }
    return host_read(str_sub(s, 0, (size_t)to), out);
}

/**
 * Tell whether a host is another one or below it.
 * @param host (Str)
 * @param top (Str)
 * @return (bool)
 */
static bool host_below(Str host, Str top) {
    return host.n > top.n && host.p[host.n - top.n - 1] == '.' &&
           str_ieq(str_sub(host, host.n - top.n, host.n), top);
}

/**
 * Tell whether an address fits a pattern.
 * @param p (const ExtPattern*)
 * @param u (const Url*)
 * @return (bool)
 */
bool pattern_fits(const ExtPattern* p, const Url* u) {
    if (!(p->schemes & scheme_bits(u->scheme)))
        return false;
    if (!p->any_host && !str_ieq(u->host, p->host) && !(p->below && host_below(u->host, p->host)))
        return false;
    if (p->port >= 0) {
        bool plain = str_eq(u->scheme, S("http")) || str_eq(u->scheme, S("ws"));
        if ((u->port >= 0 ? u->port : plain ? 80 : 443) != p->port)
            return false;
    }
    if (str_eq(p->path, S("/*")))
        return true;
    Str s = u->path;
    if (u->has_query && u->query.p > u->path.p)
        s.n = (size_t)(u->query.p + u->query.n - u->path.p);
    return glob_fits(p->path, s, false);
}

/**
 * Tell whether a pattern is about every site.
 * @param p (const ExtPattern*)
 * @return (bool)
 */
bool pattern_everywhere(const ExtPattern* p) {
    return p->schemes & (SCHEME_HTTP | SCHEME_HTTPS) && (p->any_host || !p->host.n);
}

/**
 * Tell whether an address fits one of a list of patterns.
 * @param l (const ExtPatterns*)
 * @param u (const Url*)
 * @return (bool)
 */
bool patterns_fit(const ExtPatterns* l, const Url* u) {
    for (size_t i = 0; i < l->n; i++)
        if (pattern_fits(&l->p[i], u))
            return true;
    return false;
}

/**
 * Tell whether one pattern stands for the hosts of another. Paths do not count.
 * @param wide (const ExtPattern*)
 * @param narrow (const ExtPattern*)
 * @return (bool)
 */
bool pattern_covers(const ExtPattern* wide, const ExtPattern* narrow) {
    if ((narrow->schemes & ~wide->schemes & (SCHEME_HTTP | SCHEME_HTTPS | SCHEME_FILE)) ||
        (wide->port >= 0 && wide->port != narrow->port))
        return false;
    return wide->any_host ||
           (!narrow->any_host && str_ieq(wide->host, narrow->host) &&
            (wide->below || !narrow->below)) ||
           (!narrow->any_host && wide->below && host_below(narrow->host, wide->host));
}
