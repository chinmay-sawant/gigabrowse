#include "http.h"

/**
 * Parse a serialized origin; empty means browser-initiated, "null" or garbage means opaque.
 * @param s (Str)
 * @param o (Origin*)
 * @return (void)
 */
void origin_parse(Str s, Origin* o) {
    *o = (Origin){.present = s.n > 0};
    if (s.n)
        o->opaque = str_starts(s, S("null")) || !url_parse(s, NULL, &o->url);
    if (o->opaque)
        o->part = (Str){str_dupz(s), s.n};
}

/**
 * Free the URL of an origin and zero it.
 * @param o (Origin*)
 * @return (void)
 */
void origin_free(Origin* o) {
    if (o->present && !o->opaque)
        url_free(&o->url);
    free((char*)o->part.p);
    *o = (Origin){0};
}

/**
 * Tell whether u has this origin; false for opaque and browser-initiated ones.
 * @param o (const Origin*)
 * @param u (const Url*)
 * @return (bool)
 */
bool origin_same(const Origin* o, const Url* u) {
    return o->present && !o->opaque && url_same_origin(&o->url, u);
}

/**
 * Tell whether u is schemefully same-site with this origin; false for opaque or absent ones.
 * @param o (const Origin*)
 * @param u (const Url*)
 * @return (bool)
 */
bool origin_same_site(const Origin* o, const Url* u) {
    return o->present && !o->opaque && url_same_site(&o->url, u);
}

/**
 * Append the site of a URL: scheme and registrable domain, or the host when it has none.
 * @param u (const Url*)
 * @param out (Buf*)
 * @return (void)
 */
void url_site(const Url* u, Buf* out) {
    Str dom = psl_registrable_domain(u->host);
    buf_puts(out, u->scheme);
    buf_puts(out, S("://"));
    buf_puts(out, dom.p ? dom : u->host);
}

/**
 * Tell whether the scheme is http or https.
 * @param u (const Url*)
 * @return (bool)
 */
bool url_is_http(const Url* u) {
    return str_eq(u->scheme, S("http")) || str_eq(u->scheme, S("https"));
}

/**
 * Tell whether a host always means this machine: localhost names, 127.0.0.0/8 and [::1].
 * @param h (Str)
 * @return (bool)
 */
bool host_is_local(Str h) {
    if (h.n && h.p[h.n - 1] == '.')
        h.n--;
    if (str_eq(h, S("[::1]")) || str_eq(h, S("localhost")) || str_ends(h, S(".localhost")))
        return true;
    return str_starts(h, S("127.")) && host_is_ip(h);
}

/**
 * Tell whether the URL is "potentially trustworthy" (Secure Contexts), also true for file, blob,
 * data and about.
 * @param u (const Url*)
 * @return (bool)
 */
bool url_trustworthy(const Url* u) {
    Str s = u->scheme;
    return str_eq(s, S("https")) || str_eq(s, S("wss")) || str_eq(s, S("file")) ||
           str_eq(s, S("blob")) || str_eq(s, S("data")) || str_eq(s, S("about")) ||
           url_is_extension(u) ||
           ((str_eq(s, S("http")) || str_eq(s, S("ws"))) && host_is_local(u->host));
}

/**
 * Tell whether an origin is one of https; that of a document in a sandbox says it in its name.
 * @param o (const Origin*)
 * @return (bool)
 */
static bool is_https(const Origin* o) {
    return o->present && (o->opaque ? str_starts(o->part, S("null https://"))
                                    : str_eq(o->url.scheme, S("https")));
}

/**
 * Tell whether a secure page (or one below a secure top) asks for an insecure URL.
 * @param o (const Origin*)
 * @param top (const Origin*)
 * @param u (const Url*)
 * @return (bool)
 */
bool mixed_blocked(const Origin* o, const Origin* top, const Url* u) {
    return (is_https(o) || is_https(top)) && !url_trustworthy(u);
}

/**
 * Tell whether a port is on Fetch's list of bad ports: other protocols live there.
 * @param port (int)
 * @return (bool)
 */
bool net_port_blocked(int port) {
    static const u16 bad[] = {
        0,    1,    7,    9,    11,   13,   15,   17,   19,   20,   21,   22,   23,    25,
        37,   42,   43,   53,   69,   77,   79,   87,   95,   101,  102,  103,  104,   109,
        110,  111,  113,  115,  117,  119,  123,  135,  137,  139,  143,  161,  179,   389,
        427,  465,  512,  513,  514,  515,  526,  530,  531,  532,  540,  548,  554,   556,
        563,  587,  601,  636,  989,  990,  993,  995,  1719, 1720, 1723, 2049, 3659,  4045,
        4190, 5060, 5061, 6000, 6566, 6665, 6666, 6667, 6668, 6669, 6679, 6697, 10080,
    };
    for (size_t i = 0; i < ARRAY_LEN(bad); i++)
        if (port == bad[i])
            return true;
    return false;
}

/**
 * Tell whether the port of a URL is a bad one.
 * @param u (const Url*)
 * @return (bool)
 */
bool port_blocked(const Url* u) { return net_port_blocked(u->port); }

/**
 * Tell whether a method is forbidden to script: CONNECT, TRACE or TRACK.
 * @param m (Str)
 * @return (bool)
 */
bool method_forbidden(Str m) {
    return str_ieq(m, S("CONNECT")) || str_ieq(m, S("TRACE")) || str_ieq(m, S("TRACK"));
}

/**
 * Return the static upper-case form of the six standard methods, any other unchanged.
 * @param m (Str)
 * @return (Str)
 */
Str method_normalize(Str m) {
    static const char* const std[] = {"DELETE", "GET", "HEAD", "OPTIONS", "POST", "PUT"};
    for (size_t i = 0; i < ARRAY_LEN(std); i++)
        if (str_ieq(m, str_c(std[i])))
            return str_c(std[i]);
    return m;
}

/**
 * Tell whether a method is CORS-safelisted: GET, HEAD or POST.
 * @param m (Str)
 * @return (bool)
 */
bool method_safelisted(Str m) {
    return str_eq(m, S("GET")) || str_eq(m, S("HEAD")) || str_eq(m, S("POST"));
}

/**
 * Tell whether name with this value is a "forbidden request-header" of the Fetch standard.
 * @param n (Str)
 * @param v (Str)
 * @return (bool)
 */
bool header_forbidden(Str n, Str v) {
    static const char* const names[] = {"accept-charset",
                                        "accept-encoding",
                                        "access-control-request-headers",
                                        "access-control-request-method",
                                        "access-control-request-private-network",
                                        "available-dictionary",
                                        "connection",
                                        "content-length",
                                        "cookie",
                                        "cookie2",
                                        "date",
                                        "dictionary-id",
                                        "dnt",
                                        "expect",
                                        "host",
                                        "keep-alive",
                                        "origin",
                                        "referer",
                                        "set-cookie",
                                        "te",
                                        "trailer",
                                        "transfer-encoding",
                                        "upgrade",
                                        "via"};
    for (size_t i = 0; i < ARRAY_LEN(names); i++)
        if (str_ieq(n, str_c(names[i])))
            return true;
    if (str_ieq(str_sub(n, 0, 6), S("proxy-")) || str_ieq(str_sub(n, 0, 4), S("sec-")))
        return true;
    if (!str_ieq(n, S("x-http-method")) && !str_ieq(n, S("x-http-method-override")) &&
        !str_ieq(n, S("x-method-override")))
        return false;
    while (v.n) {
        ptrdiff_t c = str_find_ch(v, ',');
        if (method_forbidden(http_trim(c < 0 ? v : str_sub(v, 0, (size_t)c))))
            return true;
        v = c < 0 ? S("") : str_sub(v, (size_t)c + 1, v.n);
    }
    return false;
}

/**
 * Tell whether a header controls framing or the connection, so that no caller may set it.
 * @param n (Str)
 * @return (bool)
 */
bool request_header_stripped(Str n) {
    static const char* const names[] = {"host",
                                        "content-length",
                                        "transfer-encoding",
                                        "connection",
                                        "keep-alive",
                                        "te",
                                        "trailer",
                                        "upgrade",
                                        "expect",
                                        "proxy-connection",
                                        "http2-settings"};
    for (size_t i = 0; i < ARRAY_LEN(names); i++)
        if (str_ieq(n, str_c(names[i])))
            return true;
    return false;
}

/**
 * Tell whether a byte is a CORS-unsafe request-header byte.
 * @param b (u8)
 * @return (bool)
 */
static bool unsafe_byte(u8 b) {
    return (b < 0x20 && b != 9) || b == 0x7f || (b < 0x80 && b && strchr("\"():<>?@[\\]{}", b));
}

/**
 * Tell whether a header value holds a CORS-unsafe request-header byte.
 * @param v (Str)
 * @return (bool)
 */
static bool has_unsafe(Str v) {
    for (size_t i = 0; i < v.n; i++)
        if (unsafe_byte((u8)v.p[i]))
            return true;
    return false;
}

/**
 * Tell whether every byte may be in a CORS-safelisted language list.
 * @param v (Str)
 * @return (bool)
 */
static bool language_safe(Str v) {
    for (size_t i = 0; i < v.n; i++)
        if (!ch_digit(v.p[i]) && !ch_alpha(v.p[i]) && !(v.p[i] && strchr(" *,-.;=", v.p[i])))
            return false;
    return true;
}

/**
 * Tell whether v is "bytes=N-" or "bytes=N-M" with N <= M.
 * @param v (Str)
 * @return (bool)
 */
static bool simple_range(Str v) {
    if (!str_starts(v, S("bytes=")))
        return false;
    u64 a = 0, b = 0;
    size_t i = 6, s = i;
    for (; i < v.n && ch_digit(v.p[i]) && i - s < 18; i++)
        a = a * 10 + (u64)(v.p[i] - '0');
    if (i == s || i >= v.n || v.p[i++] != '-')
        return false;
    for (s = i; i < v.n && ch_digit(v.p[i]) && i - s < 18; i++)
        b = b * 10 + (u64)(v.p[i] - '0');
    return i == v.n && (i == s || a <= b);
}

/**
 * Fetch "CORS-safelisted request-header": tell whether it needs no preflight.
 * @param n (Str)
 * @param v (Str)
 * @return (bool)
 */
bool cors_header_safelisted(Str n, Str v) {
    if (v.n > 128)
        return false;
    if (str_ieq(n, S("accept")))
        return !has_unsafe(v);
    if (str_ieq(n, S("accept-language")) || str_ieq(n, S("content-language")))
        return language_safe(v);
    if (str_ieq(n, S("range")))
        return simple_range(v);
    MimeType m;
    if (!str_ieq(n, S("content-type")) || has_unsafe(v) || !mime_parse(v, &m))
        return false;
    bool ok = str_eq(m.essence, S("application/x-www-form-urlencoded")) ||
              str_eq(m.essence, S("multipart/form-data")) || str_eq(m.essence, S("text/plain"));
    mime_free(&m);
    return ok;
}

/**
 * Insert a lower-cased name into a sorted list, without duplicates.
 * @param out (Headers*)
 * @param name (Str)
 * @return (void)
 */
static void add_sorted(Headers* out, Str name) {
    char low[256];
    size_t n = MIN(name.n, sizeof low);
    for (size_t i = 0; i < n; i++)
        low[i] = (char)ch_lower(name.p[i]);
    Str l     = name.n <= sizeof low ? str_n(low, n) : name;
    size_t at = 0;
    for (; at < out->n; at++) {
        int c = str_cmp(out->p[at].name, l);
        if (c == 0)
            return;
        if (c > 0)
            break;
    }
    headers_add(out, l, S(""));
    Header h = out->p[out->n - 1];
    memmove(out->p + at + 1, out->p + at, (out->n - 1 - at) * sizeof h);
    out->p[at] = h;
}

/**
 * Fetch "CORS-unsafe request-header names": sorted, lower-case, added to out with empty values.
 * @param h (const Headers*)
 * @param out (Headers*)
 * @return (void)
 */
void cors_unsafe_names(const Headers* h, Headers* out) {
    size_t safe = 0;
    for (size_t i = 0; i < h->n; i++)
        if (cors_header_safelisted(h->p[i].name, h->p[i].value))
            safe += h->p[i].value.n;
    for (size_t i = 0; i < h->n; i++)
        if (safe > 1024 || !cors_header_safelisted(h->p[i].name, h->p[i].value))
            add_sorted(out, h->p[i].name);
}

/**
 * Fetch "CORS check" of a response; false with a static error in *why.
 * @param resp (const Headers*)
 * @param origin (Str)
 * @param cred (bool)
 * @param why (const char**)
 * @return (bool)
 */
bool cors_check(const Headers* resp, Str origin, bool cred, const char** why) {
    Buf b = {0};
    headers_get_all(resp, S("Access-Control-Allow-Origin"), &b);
    Str allow    = buf_str(&b);
    bool present = headers_get(resp, S("Access-Control-Allow-Origin")).p != NULL, ok = false;
    if (!present)
        *why = "cors: no Access-Control-Allow-Origin header";
    else if (!cred && str_eq(allow, S("*")))
        ok = true;
    else if (!str_eq(allow, origin))
        *why = cred && str_eq(allow, S("*")) ? "cors: wildcard origin with credentials"
                                             : "cors: origin not allowed";
    else if (!cred)
        ok = true;
    else {
        b.n = 0;
        headers_get_all(resp, S("Access-Control-Allow-Credentials"), &b);
        ok = str_eq(buf_str(&b), S("true"));
        if (!ok)
            *why = "cors: credentials not allowed";
    }
    buf_free(&b);
    return ok;
}

/**
 * Fetch "extract header list values" for #token headers.
 * @param resp (const Headers*)
 * @param name (Str)
 * @param out (Headers*)
 * @param present (bool*)
 * @return (bool)
 */
static bool token_list(const Headers* resp, Str name, Headers* out, bool* present) {
    *present = false;
    for (size_t i = 0; i < resp->n; i++) {
        if (!str_ieq(resp->p[i].name, name))
            continue;
        *present = true;
        Str v    = resp->p[i].value;
        for (;;) {
            ptrdiff_t c = str_find_ch(v, ',');
            Str t       = http_trim(c < 0 ? v : str_sub(v, 0, (size_t)c));
            if (t.n) {
                if (!header_name_ok(t))
                    return false;
                headers_add(out, t, S(""));
            }
            if (c < 0)
                break;
            v = str_sub(v, (size_t)c + 1, v.n);
        }
    }
    return true;
}

/**
 * Read the permissions of a preflight answer into o; false when an Allow list is malformed.
 * @param resp (const Headers*)
 * @param method (Str)
 * @param force (bool)
 * @param o (Preflight*)
 * @return (bool)
 */
bool preflight_parse(const Headers* resp, Str method, bool force, Preflight* o) {
    *o = (Preflight){0};
    bool have, dummy;
    if (!token_list(resp, S("Access-Control-Allow-Methods"), &o->methods, &have) ||
        !token_list(resp, S("Access-Control-Allow-Headers"), &o->names, &dummy)) {
        preflight_free(o);
        return false;
    }
    if (!have && force)
        headers_add(&o->methods, method, S(""));
    f64 age = 5;
    Str a   = headers_get(resp, S("Access-Control-Max-Age"));
    if (a.n && a.n < 12) {
        f64 v    = 0;
        size_t i = 0;
        for (; i < a.n && ch_digit(a.p[i]); i++)
            v = v * 10 + (a.p[i] - '0');
        if (i == a.n)
            age = MIN(v, 7200);
    }
    o->expires = now_ms() + age * 1000;
    return true;
}

/**
 * Tell whether a list of names holds t, ignoring case when icase is set.
 * @param l (const Headers*)
 * @param t (Str)
 * @param icase (bool)
 * @return (bool)
 */
static bool listed(const Headers* l, Str t, bool icase) {
    for (size_t i = 0; i < l->n; i++)
        if (icase ? str_ieq(l->p[i].name, t) : str_eq(l->p[i].name, t))
            return true;
    return false;
}

/**
 * Tell whether a preflight covers a method and header names; false with an error in *why.
 * @param p (const Preflight*)
 * @param method (Str)
 * @param unsafe (const Headers*)
 * @param cred (bool)
 * @param force (bool)
 * @param why (const char**)
 * @return (bool)
 */
bool preflight_allows(const Preflight* p, Str method, const Headers* unsafe, bool cred, bool force,
                      const char** why) {
    if (!listed(&p->methods, method, false) && (force || !method_safelisted(method)) &&
        (cred || !listed(&p->methods, S("*"), false))) {
        *why = "cors: method not allowed by the preflight";
        return false;
    }
    for (size_t i = 0; i < unsafe->n; i++) {
        Str n = unsafe->p[i].name;
        if (listed(&p->names, n, true))
            continue;
        if (cred || str_eq(n, S("authorization")) || !listed(&p->names, S("*"), false)) {
            *why = "cors: request header not allowed by the preflight";
            return false;
        }
    }
    return true;
}

/**
 * Free the lists of a preflight result and zero it.
 * @param p (Preflight*)
 * @return (void)
 */
void preflight_free(Preflight* p) {
    headers_free(&p->methods);
    headers_free(&p->names);
    *p = (Preflight){0};
}

/**
 * Tell whether a CORS response shows a header to script.
 * @param resp (const Headers*)
 * @param name (Str)
 * @param cred (bool)
 * @return (bool)
 */
bool header_exposed(const Headers* resp, Str name, bool cred) {
    static const char* const safe[] = {"cache-control", "content-language", "content-length",
                                       "content-type",  "expires",          "last-modified",
                                       "pragma"};
    for (size_t i = 0; i < ARRAY_LEN(safe); i++)
        if (str_ieq(name, str_c(safe[i])))
            return true;
    Headers l = {0};
    bool have;
    bool ok = token_list(resp, S("Access-Control-Expose-Headers"), &l, &have) &&
              (listed(&l, name, true) || (!cred && listed(&l, S("*"), false)));
    headers_free(&l);
    return ok;
}

/**
 * Tell whether Cross-Origin-Resource-Policy forbids a no-cors response to this origin.
 * @param resp (const Headers*)
 * @param o (const Origin*)
 * @param u (const Url*)
 * @param agreed (bool) it has to allow others expressly
 * @return (bool)
 */
bool corp_blocked(const Headers* resp, const Origin* o, const Url* u, bool agreed) {
    Buf b = {0};
    headers_get_all(resp, S("Cross-Origin-Resource-Policy"), &b);
    Str v  = buf_str(&b);
    bool r = false;
    if (str_eq(v, S("same-origin")))
        r = !origin_same(o, u);
    else if (str_eq(v, S("same-site")))
        r = !(o->present && !o->opaque &&
              (str_eq(o->url.host, u->host) || host_same_site(o->url.host, u->host)) &&
              (str_eq(o->url.scheme, S("https")) || !str_eq(u->scheme, S("https"))));
    else if (agreed && !str_eq(v, S("cross-origin")))
        r = !origin_same(o, u);
    buf_free(&b);
    return r;
}

/**
 * Tell whether a document that only takes what others give expressly may not have a response.
 * @param resp (const Headers*)
 * @param origin (Str) serialized, of the document
 * @param url (Str) where the response is from
 * @return (bool)
 */
bool net_embed_refused(const Headers* resp, Str origin, Str url) {
    Origin o;
    Url u;
    if (!url_parse(url, NULL, &u))
        return true;
    origin_parse(origin, &o);
    const bool bad = corp_blocked(resp, &o, &u, true);
    origin_free(&o);
    url_free(&u);
    return bad;
}

/**
 * Tell whether a request destination is script-like.
 * @param dest (Str)
 * @return (bool)
 */
static bool script_like(Str dest) {
    static const char* const d[] = {"script",        "audioworklet", "paintworklet",
                                    "serviceworker", "sharedworker", "worker"};
    for (size_t i = 0; i < ARRAY_LEN(d); i++)
        if (str_eq(dest, str_c(d[i])))
            return true;
    return false;
}

/**
 * Tell whether the MIME type, or nosniff with it, bars a response from scripts or styles.
 * @param resp (const Headers*)
 * @param dest (Str)
 * @return (bool)
 */
bool nosniff_blocked(const Headers* resp, Str dest) {
    bool script = script_like(dest), style = str_eq(dest, S("style")), r = false;
    if (!script && !style)
        return false;
    MimeType m;
    bool have = headers_extract_mime(resp, &m);
    if (script && have)
        r = str_eq(m.type, S("audio")) || str_eq(m.type, S("image")) ||
            str_eq(m.type, S("video")) || str_eq(m.essence, S("text/csv"));
    if (!r && headers_nosniff(resp))
        r = script ? !have || !mime_is_javascript(m.essence)
                   : !have || !str_eq(m.essence, S("text/css"));
    if (have)
        mime_free(&m);
    return r;
}

/**
 * Judge an opaque response by its headers alone: allow, block, or decide by the first bytes.
 * @param resp (const Headers*)
 * @param status (int)
 * @return (OrbVerdict)
 */
OrbVerdict orb_headers(const Headers* resp, int status) {
    static const char* const never[] = {
        "application/gzip",
        "application/x-gzip",
        "application/zip",
        "application/pdf",
        "application/msexcel",
        "application/mspowerpoint",
        "application/msword",
        "application/vnd.ms-excel",
        "application/vnd.ms-powerpoint",
        "application/vnd.ms-word",
        "application/x-protobuf",
        "application/x-protobuffer",
        "multipart/byteranges",
        "multipart/signed",
        "text/event-stream",
        "text/csv",
        "application/vnd.openxmlformats-officedocument.wordprocessingml.document",
        "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet",
        "application/vnd.openxmlformats-officedocument.presentationml.presentation"};
    MimeType m;
    if (!headers_extract_mime(resp, &m))
        return ORB_ALLOW;
    Str e            = m.essence;
    OrbVerdict v     = ORB_ALLOW;
    bool listed_type = mime_is_html(e) ||
                       (mime_is_json(e) || (mime_is_xml(e) && !str_eq(e, S("image/svg+xml")))),
         plain = str_eq(e, S("text/plain"));
    for (size_t i = 0; i < ARRAY_LEN(never); i++)
        if (str_eq(e, str_c(never[i])))
            v = ORB_BLOCK;
    if (v == ORB_ALLOW && (listed_type || plain))
        v = status == 206 && listed_type ? ORB_BLOCK
            : headers_nosniff(resp)      ? ORB_BLOCK
                                         : ORB_SNIFF;
    mime_free(&m);
    return v;
}

/**
 * Drop leading white space.
 * @param s (Str)
 * @return (Str)
 */
static Str skip_ws(Str s) {
    while (s.n && ch_ws(s.p[0]))
        s = str_sub(s, 1, s.n);
    return s;
}

/**
 * Tell whether s begins with lit, ignoring ASCII case.
 * @param s (Str)
 * @param lit (const char*)
 * @return (bool)
 */
static bool starts_ci(Str s, const char* lit) {
    size_t n = strlen(lit);
    return s.n >= n && str_ieq(str_sub(s, 0, n), str_n(lit, n));
}

/**
 * Tell by its first bytes whether a response labelled HTML, XML, JSON or plain text really is that,
 * and not a mislabelled script or image; such a response must be blocked.
 * @param s (Str)
 * @return (bool)
 */
bool orb_sniff_blocks(Str s) {
    static const char* const tags[] = {
        "<!doctype html", "<script", "<html",  "<head",  "<h1", "<iframe", "<div", "<font",
        "<table",         "<a",      "<style", "<title", "<b",  "<body",   "<br",  "<p"};
    static const char* const breakers[] = {")]}'",  "{}&&",      "for(;;);",  "while(1);",
                                           "{} &&", "for (;;);", "while (1);"};
    if (str_starts(s, S("\xEF\xBB\xBF")))
        s = str_sub(s, 3, s.n);
    for (size_t i = 0; i < ARRAY_LEN(breakers); i++)
        if (str_starts(s, str_c(breakers[i])))
            return true;
    s = skip_ws(s);
    if (starts_ci(s, "<?xml"))
        return true;
    while (str_starts(s, S("<!--"))) {
        ptrdiff_t e = str_find(s, S("-->"));
        if (e < 0)
            return false;
        s = str_sub(s, (size_t)e + 3, s.n);
        e = str_find_ch(s, '\n');
        if (e < 0)
            return false;
        s = skip_ws(str_sub(s, (size_t)e + 1, s.n));
    }
    for (size_t i = 0; i < ARRAY_LEN(tags); i++)
        if (starts_ci(s, tags[i])) {
            size_t n = strlen(tags[i]);
            return s.n == n || ch_ws(s.p[n]) || s.p[n] == '>';
        }
    if (!s.n || s.p[0] != '{')
        return false;
    s = skip_ws(str_sub(s, 1, s.n));
    if (!s.n || s.p[0] != '"')
        return s.n && s.p[0] == '}' && !skip_ws(str_sub(s, 1, s.n)).n;
    size_t i = 1;
    while (i < s.n && s.p[i] != '"') {
        if (s.p[i] == '\\')
            i++;
        else if (s.p[i] == '\n')
            return false;
        i++;
    }
    if (i >= s.n)
        return false;
    s = skip_ws(str_sub(s, i + 1, s.n));
    return s.n && s.p[0] == ':';
}

static const char* const policies[] = {"no-referrer",
                                       "no-referrer-when-downgrade",
                                       "same-origin",
                                       "origin",
                                       "strict-origin",
                                       "origin-when-cross-origin",
                                       "strict-origin-when-cross-origin",
                                       "unsafe-url"};

/**
 * Store a list member behind ud when it is a known policy, so that the last one wins.
 * @param ud (void*)
 * @param v (Str)
 * @return (void)
 */
static void policy_cb(void* ud, Str v) {
    for (size_t i = 0; i < ARRAY_LEN(policies); i++)
        if (str_ieq(v, str_c(policies[i])))
            *(Str*)ud = str_c(policies[i]);
}

/**
 * Return the last known token of Referrer-Policy, static; empty when there is none.
 * @param resp (const Headers*)
 * @return (Str)
 */
Str referrer_policy_parse(const Headers* resp) {
    Str r = {0};
    headers_split(resp, S("Referrer-Policy"), policy_cb, &r);
    return r;
}

/**
 * Append the Referer value for a request to target under a policy; nothing means send none.
 * @param source (Str)
 * @param policy (Str)
 * @param target (const Url*)
 * @param out (Buf*)
 * @return (void)
 */
void referrer_compute(Str source, Str policy, const Url* target, Buf* out) {
    Url r;
    if (!source.n || !url_parse(source, NULL, &r))
        return;
    if (!url_is_http(&r)) {
        url_free(&r);
        return;
    }
    bool same = url_same_origin(&r, target), down = url_trustworthy(&r) && !url_trustworthy(target);

    enum { NONE, ORIGIN, FULL } send;

#define IS(p) str_eq(policy, S(p))
    if (IS("no-referrer"))
        send = NONE;
    else if (IS("unsafe-url"))
        send = FULL;
    else if (IS("origin"))
        send = ORIGIN;
    else if (IS("strict-origin"))
        send = down ? NONE : ORIGIN;
    else if (IS("same-origin"))
        send = same ? FULL : NONE;
    else if (IS("origin-when-cross-origin"))
        send = same ? FULL : ORIGIN;
    else if (IS("no-referrer-when-downgrade"))
        send = down ? NONE : FULL;
    else
        send = same ? FULL : down ? NONE : ORIGIN;
#undef IS
    size_t at = out->n;
    if (send != NONE) {
        url_origin(&r, out);
        buf_putc(out, '/');
    }
    if (send == FULL) {
        out->n--;
        buf_puts(out, r.path);
        if (r.has_query) {
            buf_putc(out, '?');
            buf_puts(out, r.query);
        }
        if (out->n - at > 4096) {
            out->n = at;
            url_origin(&r, out);
            buf_putc(out, '/');
        }
    }
    url_free(&r);
}
