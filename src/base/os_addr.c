#include "os_addr.h"

/**
 * Make the address the system wants; returns its length.
 * @param a (const OsAddr*)
 * @param out (SockAddr*)
 * @return (socklen_t)
 */
socklen_t os_addr_in(const OsAddr* a, SockAddr* out) {
    memset(out, 0, sizeof *out);
    if (a->v6) {
        out->v6.sin6_family   = AF_INET6;
        out->v6.sin6_port     = htons(a->port);
        out->v6.sin6_scope_id = a->scope;
        memcpy(&out->v6.sin6_addr, a->ip, 16);
        return sizeof out->v6;
    }
    out->v4.sin_family = AF_INET;
    out->v4.sin_port   = htons(a->port);
    memcpy(&out->v4.sin_addr, a->ip, 4);
    return sizeof out->v4;
}

/**
 * Translate an address of the system; false when it is neither IPv4 nor IPv6.
 * @param sa (const struct sockaddr*)
 * @param out (OsAddr*)
 * @return (bool)
 */
bool os_addr_out(const struct sockaddr* sa, OsAddr* out) {
    SockAddr s;
    *out = (OsAddr){.v6 = sa->sa_family == AF_INET6};
    if (!out->v6 && sa->sa_family != AF_INET)
        return false;
    memcpy(&s, sa, out->v6 ? sizeof s.v6 : sizeof s.v4);
    if (out->v6) {
        memcpy(out->ip, &s.v6.sin6_addr, 16);
        out->port  = ntohs(s.v6.sin6_port);
        out->scope = s.v6.sin6_scope_id;
    } else {
        memcpy(out->ip, &s.v4.sin_addr, 4);
        out->port = ntohs(s.v4.sin_port);
    }
    return true;
}

/**
 * Read an IPv4 or IPv6 address in its usual notation.
 * @param text (const char*)
 * @param out (OsAddr*)
 * @return (bool)
 */
bool os_addr_parse(const char* text, OsAddr* out) {
    *out = (OsAddr){0};
    if (inet_pton(AF_INET, text, out->ip) == 1)
        return true;
    out->v6 = true;
    return inet_pton(AF_INET6, text, out->ip) == 1;
}
