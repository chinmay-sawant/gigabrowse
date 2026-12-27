#include "url_json.h"
#include "../../src/net/internal.h"
#define DIR "third_party/wpt/url/resources/"

static const char* parts[] = {"href", "protocol", "username", "password", "host",   "hostname",
                              "port", "pathname", "search",   "hash",     "origin", "searchParams"};

/**
 * Append a form field to the Buf at ud.
 * @param ud (void*)
 * @param k (Str)
 * @param v (Str)
 * @return (void)
 */
static void reserialize(void* ud, Str k, Str v) { url_form_append(ud, k, v); }

/**
 * Return an attribute of the URL API by name, stored in b.
 * @param u (const Url*)
 * @param name (Str)
 * @param b (Buf*)
 * @return (Str)
 */
static Str get(const Url* u, Str name, Buf* b) {
    b->n = 0;
    buf_reserve(b, 1);
    if (str_eq(name, S("href")))
        buf_puts(b, u->href);
    else if (str_eq(name, S("protocol"))) {
        buf_puts(b, u->scheme);
        buf_putc(b, ':');
    } else if (str_eq(name, S("username")))
        buf_puts(b, u->username);
    else if (str_eq(name, S("password")))
        buf_puts(b, u->password);
    else if (str_eq(name, S("host"))) {
        buf_puts(b, u->host);
        if (u->port >= 0)
            buf_printf(b, ":%d", u->port);
    } else if (str_eq(name, S("hostname")))
        buf_puts(b, u->host);
    else if (str_eq(name, S("port"))) {
        if (u->port >= 0)
            buf_printf(b, "%d", u->port);
    } else if (str_eq(name, S("pathname")))
        buf_puts(b, u->path);
    else if (str_eq(name, S("search"))) {
        if (u->query.n) {
            buf_putc(b, '?');
            buf_puts(b, u->query);
        }
    } else if (str_eq(name, S("hash"))) {
        if (u->fragment.n) {
            buf_putc(b, '#');
            buf_puts(b, u->fragment);
        }
    } else if (str_eq(name, S("origin")))
        url_origin(u, b);
    else if (str_eq(name, S("searchParams")))
        url_form_parse(u->query, reserialize, b);
    else
        CHECK(!"unknown attribute");
    return buf_str(b);
}

static int suite_pass, suite_all;

/**
 * Count one case, printing its input when it failed.
 * @param ok (bool)
 * @param what (const char*)
 * @param input (Str)
 * @return (void)
 */
static void result(bool ok, const char* what, Str input) {
    suite_all++;
    if (ok) {
        suite_pass++;
        t_pass_++;
    } else {
        t_fail_++;
        fprintf(stderr, "FAIL %s: <" STR_FMT ">\n", what, STR_ARG(input));
    }
}

/**
 * Print and reset the counts of a data file.
 * @param name (const char*)
 * @return (void)
 */
static void report(const char* name) {
    printf("  %-32s %d/%d\n", name, suite_pass, suite_all);
    suite_pass = suite_all = 0;
}

/**
 * Compare an attribute with the expected text, printing both when they differ.
 * @param u (const Url*)
 * @param key (Str)
 * @param want (Str)
 * @param b (Buf*)
 * @return (bool)
 */
static bool same(const Url* u, Str key, Str want, Buf* b) {
    Str got = get(u, key, b);
    if (str_eq(got, want))
        return true;
    fprintf(stderr, "  " STR_FMT ": got \"" STR_FMT "\" want \"" STR_FMT "\"\n", STR_ARG(key),
            STR_ARG(got), STR_ARG(want));
    return false;
}

/**
 * Run a file of URLs to parse against a base; results must reparse the same.
 * @param a (Arena*)
 * @param file (const char*)
 * @return (void)
 */
static void run_parse(Arena* a, const char* file) {
    J t   = jload(a, file);
    Buf b = {0};
    for (size_t i = 0; i < t.n; i++) {
        const J *c = &t.kids[i], *base = jget(c, "base"), *fail = jget(c, "failure"),
                *in = jget(c, "input");
        if (c->kind != J_OBJ)
            continue;
        Url bu = {0}, u = {0};
        bool has_base = base && base->kind == J_STR,
             ok       = !has_base || url_parse(base->s, NULL, &bu);
        ok            = ok && url_parse(in->s, has_base ? &bu : NULL, &u);
        if (fail)
            ok = !ok;
        else if (ok) {
            for (size_t k = 0; k < ARRAY_LEN(parts); k++) {
                const J* want = jget(c, parts[k]);
                if (want && !(k == 10 && url_is_extension(&u)))
                    ok &= same(&u, str_c(parts[k]), want->s, &b);
            }
            Url again = {0}, copy;
            ok &= url_parse(u.href, NULL, &again) && str_eq(again.href, u.href) &&
                  again.has_host == u.has_host;
            url_copy(&u, &copy);
            ok &= str_eq(copy.href, u.href);
            url_free(&again);
            url_free(&copy);
        }
        result(ok, file + sizeof DIR - 1, in->s);
        url_free(&bu);
        url_free(&u);
    }
    buf_free(&b);
    report(file + sizeof DIR - 1);
}

/**
 * Run the tests of URL attribute setters.
 * @param a (Arena*)
 * @return (void)
 */
static void run_setters(Arena* a) {
    static const char* names[] = {
        [URL_HREF] = "href",         [URL_PROTOCOL] = "protocol", [URL_USERNAME] = "username",
        [URL_PASSWORD] = "password", [URL_HOST] = "host",         [URL_HOSTNAME] = "hostname",
        [URL_PORT] = "port",         [URL_PATHNAME] = "pathname", [URL_SEARCH] = "search",
        [URL_HASH] = "hash"};
    J t   = jload(a, DIR "setters_tests.json");
    Buf b = {0};
    for (size_t s = 0; s < t.n; s++) {
        size_t part = 0;
        while (part < ARRAY_LEN(names) && !str_eq(t.keys[s], str_c(names[part])))
            part++;
        if (part == ARRAY_LEN(names)) {
            CHECK_STR(t.keys[s], S("comment"));
            continue;
        }
        for (size_t i = 0; i < t.kids[s].n; i++) {
            const J *c = &t.kids[s].kids[i], *want = jget(c, "expected");
            Url u;
            bool ok = url_parse(jget(c, "href")->s, NULL, &u);
            if (ok) {
                url_set(&u, (UrlPart)part, jget(c, "new_value")->s);
                for (size_t k = 0; k < want->n; k++)
                    ok &= same(&u, want->keys[k], want->kids[k].s, &b);
            }
            result(ok, names[part], jget(c, "href")->s);
            if (!ok)
                fprintf(stderr, "  new value \"" STR_FMT "\"\n", STR_ARG(jget(c, "new_value")->s));
            url_free(&u);
        }
    }
    buf_free(&b);
    report("setters_tests.json");
}

/**
 * Run a file of hosts to convert to ASCII, by parsing and optionally by setters.
 * @param a (Arena*)
 * @param file (const char*)
 * @param setters (bool)
 * @return (void)
 */
static void run_hosts(Arena* a, const char* file, bool setters) {
    J t   = jload(a, file);
    Buf b = {0}, tmp = {0};
    for (size_t i = 0; i < t.n; i++) {
        const J* c = &t.kids[i];
        if (c->kind != J_OBJ)
            continue;
        Str in        = jget(c, "input")->s;
        const J* want = jget(c, "output");
        if (!in.n)
            continue;
        Url u;
        b.n = 0;
        buf_puts(&b, S("https://"));
        buf_puts(&b, in);
        buf_puts(&b, S("/x"));
        bool ok = url_parse(buf_str(&b), NULL, &u);
        if (want->kind == J_NULL)
            ok = !ok;
        else if (ok) {
            ok  = same(&u, S("host"), want->s, &tmp) && same(&u, S("pathname"), S("/x"), &tmp);
            b.n = 0;
            buf_printf(&b, "https://" STR_FMT "/x", STR_ARG(want->s));
            ok &= same(&u, S("href"), buf_str(&b), &tmp);
        }
        result(ok, file + sizeof DIR - 1, in);
        url_free(&u);
        for (int k = 0; setters && k < 2; k++) {
            url_parse(S("https://x/x"), NULL, &u);
            url_set(&u, k ? URL_HOST : URL_HOSTNAME, in);
            result(same(&u, S("host"), want->kind == J_NULL ? S("x") : want->s, &tmp),
                   "toascii setter", in);
            url_free(&u);
        }
    }
    buf_free(&b);
    buf_free(&tmp);
    report(file + sizeof DIR - 1);
}

/**
 * Run the tests of queries in legacy encodings.
 * @param a (Arena*)
 * @return (void)
 */
static void run_encoding(Arena* a) {
    J t = jload(a, DIR "percent-encoding.json");
    Url base;
    url_parse(S("http://doc.invalid/"), NULL, &base);
    for (size_t i = 0; i < t.n; i++) {
        const J* c = &t.kids[i];
        if (c->kind != J_OBJ)
            continue;
        Str in        = jget(c, "input")->s;
        const J* want = jget(c, "output");
        Str utf8      = jget(want, "utf-8")->s;
        for (size_t k = 0; k < want->n; k++) {
            Buf b = {0};
            Url u = {0};
            buf_printf(&b, "?" STR_FMT "#" STR_FMT, STR_ARG(in), STR_ARG(in));
            char* enc = str_dupz(want->keys[k]);
            bool ok   = url_parse_enc(buf_str(&b), &base, enc, &u) &&
                      str_eq(u.query, want->kids[k].s) && str_eq(u.fragment, utf8);
            result(ok, enc, in);
            if (!ok)
                fprintf(stderr, "  got " STR_FMT " want " STR_FMT "\n", STR_ARG(u.query),
                        STR_ARG(want->kids[k].s));
            free(enc);
            buf_free(&b);
            url_free(&u);
        }
    }
    url_free(&base);
    report("percent-encoding.json");
}

typedef struct Full {
    const char* scheme;
    Str user, pass, host, port, path, query, frag;
} Full;

/**
 * Check the URL that results from setting one part of base.
 * @param base (const Full*)
 * @param part (UrlPart)
 * @param value (Str)
 * @param want (const Full*)
 * @param what (const char*)
 * @return (void)
 */
static void check_strip(const Full* base, UrlPart part, Str value, const Full* want,
                        const char* what) {
    Buf in = {0}, out = {0};
    const Full* f = base;
    Url u;
    for (int i = 0; i < 2; i++, f = want)
        buf_printf(i ? &out : &in,
                   "%s://" STR_FMT ":" STR_FMT "@" STR_FMT ":" STR_FMT "/" STR_FMT "?" STR_FMT
                   "#" STR_FMT,
                   f->scheme, STR_ARG(f->user), STR_ARG(f->pass), STR_ARG(f->host),
                   STR_ARG(f->port), STR_ARG(f->path), STR_ARG(f->query), STR_ARG(f->frag));
    url_parse(buf_str(&in), NULL, &u);
    url_set(&u, part, value);
    result(str_eq(u.href, buf_str(&out)), what, u.href);
    url_free(&u);
    buf_free(&in);
    buf_free(&out);
}

/**
 * Check control characters at the start, middle and end of setter values.
 * @return (void)
 */
static void run_stripping(void) {
    static const int codes[] = {0, 9, 10, 13, 31};
    for (int web = 0; web < 2; web++)
        for (size_t c = 0; c < ARRAY_LEN(codes); c++) {
            int ch          = codes[c];
            bool strip      = ch == 9 || ch == 10 || ch == 13;
            const Full base = {web ? "https" : "wpt++",
                               S("username"),
                               S("password"),
                               S("host"),
                               S("8000"),
                               S("path"),
                               S("query"),
                               S("fragment")};
            const char* next = web ? "http" : "wpt--";
            for (int pos = 0; pos < 3; pos++) {
                char raw[16], esc[16];
                static const char *pre[] = {"", "te", "test"}, *post[] = {"test", "st", ""};
                size_t n = (size_t)snprintf(raw, sizeof raw, "%s", pre[pos]);
                raw[n++] = (char)ch;
                n += (size_t)snprintf(raw + n, sizeof raw - n, "%s", post[pos]);
                snprintf(esc, sizeof esc, "%s%%%02X%s", pre[pos], ch, post[pos]);
                Str v = str_n(raw, n), e = str_c(esc), parsed = strip ? S("test") : e;
                Full w = base;
                w.user = e;
                check_strip(&base, URL_USERNAME, v, &w, "strip username");
                w      = base;
                w.pass = e;
                check_strip(&base, URL_PASSWORD, v, &w, "strip password");
                w      = base;
                w.path = parsed;
                check_strip(&base, URL_PATHNAME, v, &w, "strip pathname");
                w       = base;
                w.query = parsed;
                check_strip(&base, URL_SEARCH, v, &w, "strip search");
                w      = base;
                w.frag = parsed;
                check_strip(&base, URL_HASH, v, &w, "strip hash");
                w = base;
                if (strip)
                    w.host = S("test");
                else if (ch && !web)
                    w.host = e;
                check_strip(&base, URL_HOST, v, &w, "strip host");
                check_strip(&base, URL_HOSTNAME, v, &w, "strip hostname");
                static const char *a[] = {"", "90", "9000"}, *b[] = {"9000", "00", ""};
                n        = (size_t)snprintf(raw, sizeof raw, "%s", a[pos]);
                raw[n++] = (char)ch;
                n += (size_t)snprintf(raw + n, sizeof raw - n, "%s", b[pos]);
                w      = base;
                w.port = strip || pos == 2 ? S("9000") : pos ? S("90") : S("8000");
                check_strip(&base, URL_PORT, str_n(raw, n), &w, "strip port");
                if (pos == 1)
                    continue;
                n        = pos ? (size_t)snprintf(raw, sizeof raw, "%s", next) : 0;
                raw[n++] = (char)ch;
                if (!pos)
                    n += (size_t)snprintf(raw + n, sizeof raw - n, "%s", next);
                w = base;
                if (strip)
                    w.scheme = next;
                check_strip(&base, URL_PROTOCOL, str_n(raw, n), &w, "strip protocol");
            }
        }
    report("url-setters-stripping");
}

/**
 * Run the URL data files of WPT.
 * @return (int)
 */
int main(void) {
    Arena a = {0};
    run_parse(&a, DIR "urltestdata.json");
    run_parse(&a, DIR "urltestdata-javascript-only.json");
    run_setters(&a);
    run_hosts(&a, DIR "toascii.json", true);
    run_hosts(&a, DIR "IdnaTestV2.json", false);
    run_hosts(&a, DIR "IdnaTestV2-removed.json", false);
    run_encoding(&a);
    run_stripping();
    arena_free(&a);
    TEST_DONE();
}
