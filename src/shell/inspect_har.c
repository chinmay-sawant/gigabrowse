#include "inspect.h"
#include "appinfo.h"
#include "words.h"
#include <math.h>
#include <stdio.h>

static const char LEFT_OUT[] = "LEFT-OUT";

/**
 * Tell whether a header names somebody, or lets one in.
 * @param name (Str)
 * @return (bool)
 */
bool inspect_is_secret(Str name) {
    static const char* const all[]   = {"cookie", "set-cookie", "authorization",
                                        "proxy-authorization", "www-authenticate"};
    static const char* const parts[] = {"token",   "secret", "password", "api-key",    "apikey",
                                        "session", "csrf",   "xsrf",     "credential", "signature",
                                        "auth-",   "-auth",  "jwt"};
    for (size_t i = 0; i < ARRAY_LEN(all); i++)
        if (str_ieq(name, str_c(all[i])))
            return true;
    for (size_t i = 0; i < ARRAY_LEN(parts); i++)
        if (itext_has(name, str_c(parts[i])))
            return true;
    return false;
}

/**
 * Tell whether the name of a parameter in an address is one of those that let somebody in.
 * @param name (Str)
 * @return (bool)
 */
static bool secret_param(Str name) {
    static const char* const whole[] = {"key",  "sig", "code", "auth", "state",
                                        "pass", "pwd", "sid",  "hash", "ticket"};
    for (size_t i = 0; i < ARRAY_LEN(whole); i++)
        if (str_ieq(name, str_c(whole[i])))
            return true;
    return inspect_is_secret(name) || itext_has(name, S("signature")) || itext_has(name, S("_key"));
}

/**
 * Append an address without its password and without what looks like a key.
 * @param url (Str)
 * @param out (Buf*)
 * @return (void)
 */
void inspect_plain_url(Str url, Buf* out) {
    const ptrdiff_t host = str_find(url, S("://"));
    size_t from = host < 0 ? 0 : (size_t)host + 3, end = from;
    while (end < url.n && !strchr("/?#", url.p[end]))
        end++;
    buf_puts(out, str_sub(url, 0, from));
    for (size_t i = from; i < end; i++)
        if (url.p[i] == '@')
            from = i + 1;
    while (end < url.n && url.p[end] != '?' && url.p[end] != '#')
        end++;
    buf_puts(out, str_sub(url, from, end));
    if (end < url.n && url.p[end] == '#')
        return;
    while (end < url.n && url.p[end] != '#') {
        size_t to = end + 1, is = 0;
        while (to < url.n && url.p[to] != '&' && url.p[to] != '#') {
            if (!is && url.p[to] == '=')
                is = to;
            to++;
        }
        if (is && secret_param(str_sub(url, end + 1, is))) {
            buf_puts(out, str_sub(url, end, is + 1));
            buf_puts(out, str_c(LEFT_OUT));
        } else
            buf_puts(out, str_sub(url, end, to));
        end = to;
    }
}

/**
 * Tell whether a byte would be a key when it is pasted into a terminal: a control character, also
 * one of those that UTF-8 writes as two bytes.
 * @param s (Str)
 * @param i (size_t)
 * @return (bool)
 */
static bool is_key(Str s, size_t i) {
    const u8 c = (u8)s.p[i], next = i + 1 < s.n ? (u8)s.p[i + 1] : 0;
    const bool second = i && (u8)s.p[i - 1] == 0xC2 && c >= 0x80 && c < 0xA0;
    return c < 0x20 || c == 0x7F || second || (c == 0xC2 && next >= 0x80 && next < 0xA0);
}

/**
 * Append a text as one word for a shell, with nothing in it that does something when it is pasted.
 * Pages write most of these texts.
 * @param s (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void put_word(Str s, Buf* out) {
    bool keys = false;
    for (size_t i = 0; i < s.n && !keys; i++)
        keys = is_key(s, i);
    buf_puts(out, keys ? S("$'") : S("'"));
    for (size_t i = 0; i < s.n; i++) {
        const char c = s.p[i];
        if (keys && (is_key(s, i) || c == '\'' || c == '!'))
            buf_printf(out, "\\x%02x", (u8)c);
        else if (keys && c == '\\')
            buf_puts(out, S("\\\\"));
        else if (c == '\'')
            buf_puts(out, S("'\\''"));
        else
            buf_putc(out, c);
    }
    buf_putc(out, '\'');
}

/**
 * Take the next header off lines of "name: value".
 * @param lines (Str*)
 * @param name (Str*)
 * @param value (Str*)
 * @return (bool)
 */
static bool next_header(Str* lines, Str* name, Str* value) {
    while (lines->n) {
        const ptrdiff_t nl = str_find_ch(*lines, '\n');
        const Str line     = nl < 0 ? *lines : str_sub(*lines, 0, (size_t)nl);
        *lines             = nl < 0 ? S("") : str_sub(*lines, (size_t)nl + 1, lines->n);
        const ptrdiff_t at = line.n ? str_find(str_sub(line, 1, line.n), S(": ")) : -1;
        if (at < 0)
            continue;
        *name  = str_sub(line, 0, (size_t)at + 1);
        *value = str_sub(line, (size_t)at + 3, line.n);
        return true;
    }
    return false;
}

/**
 * Append a request as a command for curl.
 * @param r (const IReq*)
 * @param secrets (bool)
 * @param out (Buf*)
 * @return (void)
 */
void inspect_put_curl(const IReq* r, bool secrets, Buf* out) {
    Buf url   = {0};
    Str lines = str_c(r->sent ? r->sent : ""), name, value;
    if (secrets)
        buf_puts(&url, str_c(r->url));
    else
        inspect_plain_url(str_c(r->url), &url);
    buf_puts(out, S("curl --globoff "));
    put_word(buf_str(&url), out);
    if (strcmp(r->method, "GET") != 0 && !(r->posted && !strcmp(r->method, "POST"))) {
        buf_puts(out, S(" \\\n  -X "));
        put_word(str_c(r->method), out);
    }
    while (next_header(&lines, &name, &value)) {
        if (name.p[0] == ':' || str_ieq(name, S("content-length")) || str_ieq(name, S("host")) ||
            str_ieq(name, S("connection")) || (!secrets && inspect_is_secret(name)))
            continue;
        Buf h = {0};
        if (!secrets && str_ieq(name, S("referer"))) {
            buf_printf(&h, STR_FMT ": ", STR_ARG(name));
            inspect_plain_url(value, &h);
        } else
            buf_printf(&h, STR_FMT ": " STR_FMT, STR_ARG(name), STR_ARG(value));
        buf_puts(out, S(" \\\n  -H "));
        put_word(buf_str(&h), out);
        buf_free(&h);
    }
    if (r->posted) {
        buf_puts(out, S(" \\\n  --data-raw "));
        put_word(secrets ? str_c(r->posted) : str_c(LEFT_OUT), out);
    }
    buf_puts(out, S(" \\\n  --compressed\n"));
    buf_free(&url);
}

/**
 * Append headers as a list of an archive.
 * @param text (const char*) lines, or NULL
 * @param secrets (bool)
 * @param out (Buf*)
 * @return (void)
 */
static void put_list(const char* text, bool secrets, Buf* out) {
    Str lines = str_c(text ? text : ""), name, value;
    int n     = 0;
    buf_puts(out, S("\"headers\":["));
    while (next_header(&lines, &name, &value)) {
        Buf plain = {0};
        if (!secrets && inspect_is_secret(name))
            continue;
        if (!secrets && (str_ieq(name, S("referer")) || str_ieq(name, S("location")))) {
            inspect_plain_url(value, &plain);
            value = buf_str(&plain);
        }
        dev_put(out, "%r{'name':%s,'value':%s}", n++ ? S(",") : S(""), name, value);
        buf_free(&plain);
    }
    buf_puts(out, S("],\"cookies\":[],\"headersSize\":-1,"));
}

/**
 * Append a time: 2026-12-27T18:00:00.000Z.
 * @param s (f64) seconds since 1970
 * @param out (Buf*)
 * @return (void)
 */
void inspect_put_date(f64 s, Buf* out) {
    const i64 ms = (i64)(MAX(s, 0) * 1000), day = ms / 86400000, rest = ms % 86400000;
    const i64 z = day + 719468, era = z / 146097, doe = z - era * 146097;
    const i64 yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const i64 doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    const int d = (int)(doy - (153 * mp + 2) / 5 + 1), m = (int)(mp < 10 ? mp + 3 : mp - 9);
    buf_printf(out, "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ", (int)(yoe + era * 400 + (m <= 2)), m, d,
               (int)(rest / 3600000), (int)(rest / 60000 % 60), (int)(rest / 1000 % 60),
               (int)(rest % 1000));
}

/**
 * Append a request to an archive.
 * @param r (const IReq*)
 * @param secrets (bool)
 * @param body (void (*)(void* ud, const IReq* r, Buf* out)) or NULL
 * @param ud (void*)
 * @param out (Buf*)
 * @return (void)
 */
static void put_entry(const IReq* r, bool secrets, void (*body)(void* ud, const IReq* r, Buf* out),
                      void* ud, Buf* out) {
    Buf url             = {0};
    const f64 waited    = r->answered > 0 ? MAX(0, (r->answered - r->began) * 1000) : 0;
    const f64 took      = r->ended > 0 ? MAX(0, (r->ended - r->began) * 1000) : waited;
    const char* version = r->protocol && *r->protocol ? r->protocol : "http/1.1";
    if (secrets)
        buf_puts(&url, str_c(r->url));
    else
        inspect_plain_url(str_c(r->url), &url);
    buf_puts(out, S("{\"startedDateTime\":\""));
    inspect_put_date(r->when, out);
    dev_put(out,
            "','time':%f,'request':{'method':%z,'url':%s,'httpVersion':%z,'queryString':[],"
            "'bodySize':%d,",
            took, r->method, buf_str(&url), version, r->posted ? (int)strlen(r->posted) : 0);
    if (secrets && r->posted) {
        Str lines = str_c(r->sent ? r->sent : ""), name, value, type = S("");
        while (next_header(&lines, &name, &value))
            if (str_ieq(name, S("content-type")))
                type = value;
        dev_put(out, "'postData':{'mimeType':%s,'text':%z},", type, r->posted);
    }
    put_list(r->sent, secrets, out);
    out->n--;
    dev_put(out, "},'response':{'status':%d,'statusText':%z,'httpVersion':%z,'redirectURL':'',",
            r->status, r->error ? r->error : "", version);
    dev_put(out, "'bodySize':%f,", r->cached ? 0 : r->wire);
    put_list(r->got, secrets, out);
    dev_put(out, "'content':{'size':%f,'mimeType':%z", r->size, r->mime ? r->mime : "");
    if (body)
        body(ud, r, out);
    dev_put(out, "}},'cache':{},'timings':{'send':0,'wait':%f,'receive':%f}}", waited,
            MAX(0, took - waited));
    buf_free(&url);
}

/**
 * Append requests as an HTTP archive (HAR 1.2).
 * @param reqs (IReq* const*)
 * @param n (size_t)
 * @param secrets (bool)
 * @param body (void (*)(void* ud, const IReq* r, Buf* out)) or NULL
 * @param ud (void*)
 * @param out (Buf*)
 * @return (void)
 */
void inspect_put_har(IReq* const* reqs, size_t n, bool secrets,
                     void (*body)(void* ud, const IReq* r, Buf* out), void* ud, Buf* out) {
    dev_put(out, "{'log':{'version':'1.2','creator':{'name':%z,'version':%z},", APP_NAME,
            APP_VERSION);
    dev_put(out, "'comment':%z,'entries':[",
            tr(secrets ? "Saved with cookies and sign-ins. Give it to nobody you do not trust"
                       : "Saved without cookies, sign-ins and contents"));
    for (size_t i = 0; i < n; i++) {
        if (i)
            buf_puts(out, S(",\n"));
        put_entry(reqs[i], secrets, body, ud, out);
    }
    buf_puts(out, S("]}}\n"));
}
