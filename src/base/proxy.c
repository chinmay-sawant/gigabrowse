#include "os.h"

/**
 * Read an address in its usual notation, in brackets or not. An IPv4 one may lack its end, as in
 * "169.254".
 * @param s (Str)
 * @param out (OsAddr*)
 * @return (bool)
 */
static bool read_addr(Str s, OsAddr* out) {
    char z[64];
    int dots = 0;
    if (s.n > 2 && s.p[0] == '[' && s.p[s.n - 1] == ']')
        s = str_sub(s, 1, s.n - 1);
    if (!s.n || s.n + 6 >= sizeof z)
        return false;
    memcpy(z, s.p, s.n);
    z[s.n] = 0;
    for (size_t i = 0; i < s.n; i++)
        dots += s.p[i] == '.';
    if (str_find_ch(s, ':') < 0)
        for (; dots < 3; dots++)
            strcat(z, ".0");
    return os_addr_parse(z, out);
}

/**
 * Tell whether a host is an address in a range.
 * @param range (Str) such as "10.0.0.0/8", "169.254/16" or "fe80::/10"
 * @param host (Str)
 * @return (bool)
 */
bool os_proxy_within(Str range, Str host) {
    OsAddr net, a;
    const ptrdiff_t slash = str_find_ch(range, '/');
    int bits              = 0;
    if (slash < 0 || (size_t)slash + 1 == range.n || range.n - (size_t)slash > 4)
        return false;
    for (size_t i = (size_t)slash + 1; i < range.n; i++) {
        if (!ch_digit(range.p[i]))
            return false;
        bits = bits * 10 + range.p[i] - '0';
    }
    if (str_find_ch(host, '.') < 0 && str_find_ch(host, ':') < 0)
        return false;
    if (!read_addr(str_sub(range, 0, (size_t)slash), &net) || !read_addr(host, &a) ||
        net.v6 != a.v6 || bits > (a.v6 ? 128 : 32))
        return false;
    for (int i = 0; i < bits; i++)
        if ((net.ip[i / 8] ^ a.ip[i / 8]) >> (7 - i % 8) & 1)
            return false;
    return true;
}

/**
 * Tell whether a list leaves a host out: it has names, each with all names below it, addresses and
 * ranges of them, with a comma, a semicolon or a space between; "*" is every host.
 * @param list (Str)
 * @param host (Str)
 * @return (bool)
 */
bool os_proxy_except(Str list, Str host) {
    if (host.n > 2 && host.p[0] == '[')
        host = str_sub(host, 1, host.n - 1);
    for (size_t i = 0; i < list.n;) {
        size_t end = i;
        while (end < list.n && !strchr(",; ", list.p[end]))
            end++;
        Str r = str_sub(list, i, end);
        i     = end + 1;
        if (str_eq(r, S("*")) || (r.n && os_proxy_within(r, host)))
            return true;
        while (r.n && (r.p[0] == '.' || r.p[0] == '*'))
            r = str_sub(r, 1, r.n);
        if (r.n && host.n >= r.n && str_ieq(str_sub(host, host.n - r.n, host.n), r) &&
            (host.n == r.n || host.p[host.n - r.n - 1] == '.'))
            return true;
    }
    return false;
}
