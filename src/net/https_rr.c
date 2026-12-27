#include "http.h"

enum { TYPE_HTTPS = 65, NAME_MAX_BYTES = 255, FLAG_ANSWER = 0x8000, CODE_MASK = 15 };

enum { KEY_MANDATORY, KEY_ALPN, KEY_NO_DEFAULT_ALPN, KEY_PORT, KEY_IPV4, KEY_ECH, KEY_IPV6 };

/**
 * Take a 16-bit number off the front of s; false when there is none.
 * @param s (Str*)
 * @param v (u32*)
 * @return (bool)
 */
static bool take16(Str* s, u32* v) {
    if (s->n < 2)
        return false;
    *v = (u32)(u8)s->p[0] << 8 | (u8)s->p[1];
    *s = str_sub(*s, 2, s->n);
    return true;
}

/**
 * Take n bytes off the front of s; false when there are fewer.
 * @param s (Str*)
 * @param n (size_t)
 * @param out (Str*)
 * @return (bool)
 */
static bool take(Str* s, size_t n, Str* out) {
    if (s->n < n)
        return false;
    *out = str_sub(*s, 0, n);
    *s   = str_sub(*s, n, s->n);
    return true;
}

/**
 * Take the target name of a record and tell whether the addresses of host are its own.
 * @param s (Str*)
 * @param host (Str)
 * @param same (bool*)
 * @return (bool) false when it is malformed
 */
static bool take_target(Str* s, Str host, bool* same) {
    char name[NAME_MAX_BYTES + 1];
    size_t n = 0;
    Str label;
    for (;;) {
        if (!take(s, 1, &label))
            return false;
        size_t len = (u8)label.p[0];
        if (!len)
            break;
        if (len > 63 || n + len + 1 > NAME_MAX_BYTES || !take(s, len, &label))
            return false;
        if (n)
            name[n++] = '.';
        memcpy(name + n, label.p, len);
        n += len;
    }
    *same = !n || str_ieq(str_n(name, n), host);
    return true;
}

/**
 * Tell whether we know every key a record says one has to know.
 * @param keys (Str)
 * @return (bool)
 */
static bool knows_all(Str keys) {
    u32 key;
    while (take16(&keys, &key))
        if (key > KEY_IPV6)
            return false;
    return !keys.n;
}

/**
 * Tell whether a list of protocols has one that we speak.
 * @param list (Str) names with their length in front
 * @param h3 (bool*) set when HTTP/3 is among them
 * @return (bool) for one over TCP or HTTP/3
 */
static bool speaks_one(Str list, bool* h3) {
    Str len, name;
    bool any = false;
    while (take(&list, 1, &len) && take(&list, (u8)len.p[0], &name)) {
        *h3 |= str_eq(name, S("h3"));
        any |= *h3 || str_eq(name, S("h2")) || str_eq(name, S("http/1.1"));
    }
    return any;
}

/**
 * Read an HTTPS record: which ECHConfigList it gives for connections to host:port, and whether
 * HTTP/3 is spoken there.
 * @param rr (Str) its data; borrowed by ech
 * @param host (Str)
 * @param port (int)
 * @param priority (u32*) lower is better
 * @param ech (Str*)
 * @param h3 (bool*)
 * @return (bool) false when it gives neither, is of no use for us or malformed
 */
bool https_rr_read(Str rr, Str host, int port, u32* priority, Str* ech, bool* h3) {
    bool same, no_default = false, alpn = false;
    u32 key, len, number;
    i64 last = -1;
    *ech     = (Str){0};
    *h3      = false;
    if (!take16(&rr, priority) || !*priority || !take_target(&rr, host, &same) || !same)
        return false;
    while (rr.n) {
        Str v;
        if (!take16(&rr, &key) || !take16(&rr, &len) || !take(&rr, len, &v) || (i64)key <= last)
            return false;
        last = key;
        if (key == KEY_MANDATORY && !knows_all(v))
            return false;
        if (key == KEY_ALPN)
            alpn = speaks_one(v, h3);
        if (key == KEY_NO_DEFAULT_ALPN)
            no_default = true;
        if (key == KEY_PORT && (!take16(&v, &number) || (int)number != port))
            return false;
        if (key == KEY_ECH)
            *ech = v;
    }
    return (ech->n || *h3) && (alpn || !no_default);
}

/**
 * Take a name off a DNS message without reading it.
 * @param s (Str*)
 * @return (bool)
 */
static bool skip_name(Str* s) {
    Str b;
    while (take(s, 1, &b)) {
        u8 len = (u8)b.p[0];
        if (!len)
            return true;
        if (len >= 0xc0)
            return take(s, 1, &b);
        if (len > 63 || !take(s, len, &b))
            return false;
    }
    return false;
}

/**
 * Hand over the data of each record of one type in the answer of a name server.
 * @param msg (Str)
 * @param want (u32) the type
 * @param code (u32*) 0, or why there is nothing: 3 when there is no such name
 * @param ttl (u32*) lowered to the shortest time that a record holds, in seconds
 * @param got (HttpsRrFn)
 * @param ud (void*)
 * @return (bool) false when it is no answer or malformed; what came before was handed over
 */
bool dns_message(Str msg, u32 want, u32* code, u32* ttl, HttpsRrFn got, void* ud) {
    Str head, rest = msg;
    u32 id, flags, questions, answers, type, class, high, low, n;
    if (!take16(&rest, &id) || !take16(&rest, &flags) || !take16(&rest, &questions) ||
        !take16(&rest, &answers) || !take(&rest, 4, &head) || !(flags & FLAG_ANSWER))
        return false;
    *code = flags & CODE_MASK;
    while (questions--)
        if (!skip_name(&rest) || !take(&rest, 4, &head))
            return false;
    while (answers--) {
        Str data;
        if (!skip_name(&rest) || !take16(&rest, &type) || !take16(&rest, &class) ||
            !take16(&rest, &high) || !take16(&rest, &low) || !take16(&rest, &n) ||
            !take(&rest, n, &data))
            return false;
        if (class != 1)
            continue;
        *ttl = MIN(*ttl, high << 16 | low);
        if (type == want)
            got(ud, data);
    }
    return true;
}

/**
 * Hand over the data of each HTTPS record in the answer of a name server.
 * @param msg (Str)
 * @param got (HttpsRrFn)
 * @param ud (void*)
 * @return (void)
 */
void https_rr_message(Str msg, HttpsRrFn got, void* ud) {
    u32 code, ttl = UINT32_MAX;
    dns_message(msg, TYPE_HTTPS, &code, &ttl, got, ud);
}
