#include "authn.h"
#include "net.h"

bool authn_keys_only;

/**
 * Free a request with all that it has.
 * @param a (AuthnAsk*)
 * @return (void)
 */
void authn_ask_free(AuthnAsk* a) {
    vec_free(&a->ids);
    vec_free(&a->salts);
    arena_free(&a->mem);
    *a = (AuthnAsk){0};
}

/**
 * Copy a request, for another thread.
 * @param a (const AuthnAsk*)
 * @return (AuthnAsk)
 */
AuthnAsk authn_ask_copy(const AuthnAsk* a) {
    AuthnAsk n           = *a;
    n.mem                = (Arena){0};
    Str* const strings[] = {&n.origin, &n.top,       &n.rp,         &n.rp_name, &n.challenge,
                            &n.user,   &n.user_name, &n.user_shown, &n.appid,   &n.blob};
    for (size_t i = 0; i < ARRAY_LEN(strings); i++)
        *strings[i] = arena_str(&n.mem, *strings[i]);
    memset(&n.ids, 0, sizeof n.ids);
    memset(&n.salts, 0, sizeof n.salts);
    for (size_t i = 0; i < a->ids.n; i++)
        vec_push(&n.ids, (AuthnId){arena_str(&n.mem, a->ids.p[i].id), a->ids.p[i].via});
    for (size_t i = 0; i < a->salts.n; i++) {
        const AuthnSalts* s = &a->salts.p[i];
        vec_push(&n.salts, (AuthnSalts){arena_str(&n.mem, s->id), arena_str(&n.mem, s->first),
                                        arena_str(&n.mem, s->second), s->two});
    }
    return n;
}

/**
 * Free an answer with all that it has.
 * @param r (AuthnAnswer*)
 * @return (void)
 */
void authn_answer_free(AuthnAnswer* r) {
    arena_free(&r->mem);
    *r = (AuthnAnswer){0};
}

/**
 * Note what a page is told about the extensions that it has asked for.
 * @param a (const AuthnAsk*)
 * @param r (AuthnAnswer*)
 * @return (void)
 */
void authn_answer_for(const AuthnAsk* a, AuthnAnswer* r) {
    r->asked_prf   = a->prf;
    r->asked_blob  = a->blob_write                             ? BLOB_WRITE
                     : a->blob_read || (a->create && a->large) ? BLOB_ASKED
                                                               : BLOB_NONE;
    r->asked_props = a->create && a->cred_props;
}

/**
 * Tell whether host is a domain or one below it.
 * @param host (Str)
 * @param domain (Str)
 * @return (bool)
 */
static bool within(Str host, Str domain) {
    return str_eq(host, domain) ||
           (host.n > domain.n && str_ends(host, domain) && host.p[host.n - domain.n - 1] == '.');
}

/**
 * Tell whether a page may speak for a relying party: its own host, or a domain above that which is
 * no public suffix. Addresses without a name have none.
 * @param origin (Str) serialized
 * @param rp (Str)
 * @return (bool)
 */
bool authn_rp_ok(Str origin, Str rp) {
    Url u;
    if (!rp.n || !url_parse(origin, NULL, &u))
        return false;
    const Str host   = u.host;
    const bool local = within(host, S("localhost"));
    const bool open  = str_eq(u.scheme, S("https")) || (local && str_eq(u.scheme, S("http")));
    const Str site   = psl_registrable_domain(host);
    const bool named = host.n && host.p[0] != '[' && !ch_digit(host.p[host.n - 1]);
    const bool ok =
        open && named && (str_eq(host, rp) || (site.n && within(host, rp) && within(rp, site)));
    url_free(&u);
    return ok;
}

static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";

/**
 * Append bytes in base64url without padding.
 * @param s (Str)
 * @param out (Buf*)
 * @return (void)
 */
void base64url_put(Str s, Buf* out) {
    for (size_t i = 0; i < s.n; i += 3) {
        const size_t left = s.n - i;
        const u32 v       = (u32)(u8)s.p[i] << 16 | (left > 1 ? (u32)(u8)s.p[i + 1] << 8 : 0) |
                      (left > 2 ? (u8)s.p[i + 2] : 0);
        for (size_t k = 0; k < MIN(left, (size_t)3) + 1; k++)
            buf_putc(out, b64[v >> (18 - 6 * k) & 63]);
    }
}

/**
 * Append the bytes of base64url text.
 * @param s (Str)
 * @param out (Buf*)
 * @return (bool) false when it has padding or anything else that does not belong
 */
bool base64url_get(Str s, Buf* out) {
    u32 v = 0;
    int n = 0;
    if (s.n % 4 == 1)
        return false;
    for (size_t i = 0; i < s.n; i++) {
        const char* at = s.p[i] ? strchr(b64, s.p[i]) : NULL;
        if (!at)
            return false;
        v = v << 6 | (u32)(at - b64);
        if (++n % 4) {
            if (n % 4 > 1)
                buf_putc(out, (char)(v >> (n % 4 == 2 ? 4 : 2)));
        } else
            buf_putc(out, (char)v);
    }
    return true;
}

/**
 * Append a string as the standard has it in client data (CCDToString).
 * @param b (Buf*)
 * @param s (Str)
 * @return (void)
 */
static void put_quoted(Buf* b, Str s) {
    buf_putc(b, '"');
    for (size_t i = 0; i < s.n; i++) {
        const u8 c = (u8)s.p[i];
        if (c == '"' || c == '\\')
            buf_putc(b, '\\');
        if (c < 0x20)
            buf_printf(b, "\\u%04x", c);
        else
            buf_putc(b, (char)c);
    }
    buf_putc(b, '"');
}

/**
 * Append the clientDataJSON of a request.
 * @param a (const AuthnAsk*)
 * @param out (Buf*)
 * @return (void)
 */
void authn_client_data(const AuthnAsk* a, Buf* out) {
    buf_puts(out, a->create ? S("{\"type\":\"webauthn.create\",\"challenge\":\"")
                            : S("{\"type\":\"webauthn.get\",\"challenge\":\""));
    base64url_put(a->challenge, out);
    buf_puts(out, S("\",\"origin\":"));
    put_quoted(out, a->origin);
    buf_puts(out, a->foreign ? S(",\"crossOrigin\":true") : S(",\"crossOrigin\":false"));
    if (a->foreign) {
        buf_puts(out, S(",\"topOrigin\":"));
        put_quoted(out, a->top);
    }
    buf_putc(out, '}');
}
