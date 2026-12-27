#include "http.h"

/**
 * Tell whether an IPv4 address is none of the public internet.
 * @param ip (u32) in the order of the host
 * @return (bool)
 */
static bool inside4(u32 ip) {
    static const struct {
        u32 net;
        int bits;
    } nets[] = {{0x00000000, 8},  {0x0A000000, 8},  {0x64400000, 10},
                {0x7F000000, 8},  {0xA9FE0000, 16}, {0xAC100000, 12},
                {0xC0000000, 24}, {0xC0A80000, 16}, {0xE0000000, 3}};

    for (size_t i = 0; i < ARRAY_LEN(nets); i++)
        if (!((ip ^ nets[i].net) >> (32 - nets[i].bits)))
            return true;
    return false;
}

/**
 * Tell whether an IPv6 address is none of the public internet, also when it stands for an IPv4 one.
 * @param b (const u8*) 16 bytes
 * @return (bool)
 */
static bool inside6(const u8* b) {
    static const u8 v4[12] = {[10] = 0xFF, [11] = 0xFF}, nat64[12] = {0, 0x64, 0xFF, 0x9B};
    u32 low = (u32)b[12] << 24 | (u32)b[13] << 16 | (u32)b[14] << 8 | b[15];
    if (!memcmp(b, v4, 12) || !memcmp(b, nat64, 12))
        return inside4(low);
    if (b[0] == 0x20 && b[1] == 0x02)
        return inside4((u32)b[2] << 24 | (u32)b[3] << 16 | (u32)b[4] << 8 | b[5]);
    return (b[0] & 0xE0) != 0x20;
}

/**
 * Tell whether an address is of this computer or the network it is in.
 * @param a (const OsAddr*)
 * @return (bool)
 */
bool addr_is_inside(const OsAddr* a) {
    const u8* b = a->ip;
    return a->v6 ? inside6(b) : inside4((u32)b[0] << 24 | (u32)b[1] << 16 | (u32)b[2] << 8 | b[3]);
}

/**
 * Tell whether an address is this computer, the network it is in, or neither.
 * @param a (const OsAddr*)
 * @return (u8) NEAR_COMPUTER, NEAR_NETWORK or 0
 */
u8 addr_near(const OsAddr* a) {
    static const u8 v4[12] = {[10] = 0xFF, [11] = 0xFF}, zero[15] = {0};
    const u8 *b = a->ip, *low = a->v6 ? b + 12 : b;
    if (!addr_is_inside(a))
        return 0;
    bool mapped = !a->v6 || !memcmp(b, v4, 12);

    bool here = mapped ? low[0] == 127 || low[0] == 0 : !memcmp(b, zero, 15) && b[15] <= 1;
    return here ? NEAR_COMPUTER : NEAR_NETWORK;
}

/**
 * Return what is nearer than a server at some place, and so not for its pages to reach.
 * @param near (u8) 0: in the public internet
 * @return (u8) NEAR_ bits
 */
u8 near_beyond(u8 near) {
    return near == NEAR_COMPUTER ? 0 : near == NEAR_NETWORK ? NEAR_COMPUTER : NEAR_ALL;
}

/**
 * Return why a request that may not go to a place ended, as a static error.
 * @param bit (u8) one of NEAR_
 * @return (const char*)
 */
const char* near_error(u8 bit) {
    return bit == NEAR_COMPUTER ? "blocked: the address is this computer"
                                : "blocked: the address is in the local network";
}

/**
 * Tell whether an address leads nowhere: name servers and lists of hosts that block a name say it
 * is at 0.0.0.0 or [::]. No page has a use for these.
 * @param a (const OsAddr*)
 * @return (bool)
 */
bool addr_nowhere(const OsAddr* a) {
    static const u8 zero[16] = {0};
    return !memcmp(a->ip, zero, a->v6 ? 16 : 4);
}

/**
 * Tell which place an error of a connection refused to go to.
 * @param err (const char*)
 * @return (u8) one of NEAR_, or 0
 */
u8 near_refused(const char* err) {
    for (u8 bit = NEAR_NETWORK; bit <= NEAR_COMPUTER; bit++)
        if (str_eq(str_c(err), str_c(near_error(bit))))
            return bit;
    return 0;
}

/**
 * Note in the head of an answer where it came from. What a server says of that itself is dropped.
 * @param h (Headers*)
 * @param near (u8)
 * @return (void)
 */
void near_note(Headers* h, u8 near) {
    headers_del(h, NEAR_NOTE);
    if (near)
        headers_add(h, NEAR_NOTE, near == NEAR_COMPUTER ? S("2") : S("1"));
}

/**
 * Return where the head of an answer came from.
 * @param h (const Headers*)
 * @return (u8) one of NEAR_, or 0
 */
u8 near_noted(const Headers* h) {
    Str v = headers_get(h, NEAR_NOTE);
    return str_eq(v, S("2")) ? NEAR_COMPUTER : v.n ? NEAR_NETWORK : 0;
}

/**
 * Read the address that a host of a parsed URL is.
 * @param h (Str)
 * @param out (OsAddr*)
 * @return (bool) false when it is a name
 */
static bool host_addr(Str h, OsAddr* out) {
    char z[64];
    Str s = h.n > 2 && h.p[0] == '[' ? str_sub(h, 1, h.n - 1) : h;
    if (s.n >= sizeof z)
        return false;
    memcpy(z, s.p, s.n);
    z[s.n] = 0;
    return os_addr_parse(z, out);
}

/**
 * Tell whether a host cannot be anywhere but in the local network, so that a page may ask it
 * without TLS: an address of it, or a name that only its machines answer for.
 * @param h (Str)
 * @return (bool)
 */
bool near_surely(Str h) {
    OsAddr a;
    return host_addr(h, &a) ? addr_is_inside(&a) : str_ends(h, S(".local"));
}

/**
 * Tell whether a request goes back to the very server that sent its document, with a certificate
 * that proves it. That is no way into the local network, wherever the server is: a page in there
 * with a public name keeps what is its own, and so does its service worker.
 * @param from (const Origin*) of the request
 * @param to (const Url*) also of a WebSocket
 * @return (bool)
 */
bool near_own(const Origin* from, const Url* to) {
    return from->present && !from->opaque && str_eq(from->url.scheme, S("https")) &&
           (str_eq(to->scheme, S("https")) || str_eq(to->scheme, S("wss"))) &&
           str_eq(from->url.host, to->host) &&
           (from->url.port < 0 ? 443 : from->url.port) == (to->port < 0 ? 443 : to->port);
}

/**
 * Tell whether a host of a parsed URL is this computer or in the network it is in, as far as its
 * name says. What a public name leads to is known only after a lookup: see NetFetch.outside.
 * @param h (Str)
 * @return (bool)
 */
bool host_is_inside(Str h) {
    static const char* const ends[] = {".local", ".localhost", ".internal", ".lan", ".home.arpa"};
    OsAddr a;
    if (h.n && h.p[h.n - 1] == '.')
        h.n--;
    if (host_addr(h, &a))
        return addr_is_inside(&a);
    if (h.n > 2 && h.p[0] == '[')
        return true;
    for (size_t i = 0; i < ARRAY_LEN(ends); i++)
        if (str_ends(h, str_c(ends[i])))
            return true;
    return str_find_ch(h, '.') < 0;
}

/**
 * Tell which place a host stands for by its name or address alone.
 * @param h (Str)
 * @return (u8) NEAR_COMPUTER, NEAR_NETWORK or 0
 */
u8 host_near(Str h) {
    OsAddr a;
    return host_addr(h, &a)    ? addr_near(&a)
           : host_is_local(h)  ? NEAR_COMPUTER
           : host_is_inside(h) ? NEAR_NETWORK
                               : 0;
}
