#include "url_json.h"
#include "../../src/net/internal.h"
#define WPT "third_party/wpt/fetch/"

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
 * Isomorphic encode; false when a code point does not fit a byte.
 * @param s (Str)
 * @param out (Buf*)
 * @return (bool)
 */
static bool bytes_of(Str s, Buf* out) {
    out->n = 0;
    buf_reserve(out, 1);
    for (const char *p = s.p, *e = p + s.n; p < e;) {
        u32 c = utf8_next(&p, e);
        if (c > 0xFF)
            return false;
        buf_putc(out, (char)c);
    }
    return true;
}

/**
 * Run a WPT file of MIME types to parse and serialize.
 * @param a (Arena*)
 * @param path (const char*)
 * @return (void)
 */
static void run_mime_types(Arena* a, const char* path) {
    J t    = jload(a, path);
    Buf in = {0}, want = {0}, got = {0};
    int skipped = 0;
    for (size_t i = 0; i < t.n; i++) {
        if (t.kids[i].kind != J_OBJ)
            continue;
        const J* out = jget(&t.kids[i], "output");
        if (!bytes_of(jget(&t.kids[i], "input")->s, &in)) {
            skipped++;
            continue;
        }
        MimeType m;
        got.n   = 0;
        bool ok = mime_parse(buf_str(&in), &m);
        if (ok)
            mime_serialize(&m, &got);
        if (out->kind == J_NULL)
            ok = !ok;
        else
            ok = ok && bytes_of(out->s, &want) && str_eq(buf_str(&got), buf_str(&want));
        result(ok, "mime", buf_str(&in));
        mime_free(&m);
    }
    buf_free(&in);
    buf_free(&want);
    buf_free(&got);
    if (skipped)
        printf("  (%d inputs are not byte strings)\n", skipped);
    report(strrchr(path, '/') + 1);
}

/**
 * Run the WPT files for Content-Type headers and script types.
 * @param a (Arena*)
 * @return (void)
 */
static void run_content_types(Arena* a) {
    J t = jload(a, WPT "content-type/resources/content-types.json");
    for (size_t i = 0; i < t.n; i++) {
        const J *in = jget(&t.kids[i], "contentType"), *want = jget(&t.kids[i], "mimeType"),
                *doc = jget(&t.kids[i], "documentContentType");
        Headers h    = {0};
        for (size_t k = 0; k < in->n; k++)
            headers_add(&h, S("content-TYPE"), in->kids[k].s);
        MimeType m;
        Buf b = {0}, all = {0};
        if (headers_extract_mime(&h, &m))
            mime_serialize(&m, &b);
        bool ok = str_eq(buf_str(&b), want->s);
        headers_get_all(&h, S("Content-Type"), &all);
        Str computed = net_mime_sniff(buf_str(&all), S("<b>hi</b>\n"), false, "document");
        if (doc && doc->s.n)
            ok &= str_eq(computed, doc->s);
        result(ok, "content-type", buf_str(&all));
        if (!ok)
            fprintf(stderr, "  got " STR_FMT ", computed " STR_FMT "\n", STR_ARG(buf_str(&b)),
                    STR_ARG(computed));
        mime_free(&m);
        buf_free(&b);
        buf_free(&all);
        headers_free(&h);
    }
    report("content-types.json");
    t = jload(a, WPT "content-type/resources/script-content-types.json");
    for (size_t i = 0; i < t.n; i++) {
        const J* in = jget(&t.kids[i], "contentType");
        Headers h   = {0};
        for (size_t k = 0; k < in->n; k++)
            headers_add(&h, S("Content-Type"), in->kids[k].s);
        MimeType m;
        bool ok = headers_extract_mime(&h, &m);
        result((ok && mime_is_javascript(m.essence)) == (jget(&t.kids[i], "executes")->num != 0),
               "script type", in->n ? in->kids[0].s : S(""));
        mime_free(&m);
        headers_free(&h);
    }
    report("script-content-types.json");
    t = jload(a, WPT "nosniff/resources/x-content-type-options.json");
    for (size_t i = 0; i < t.n; i++) {
        Str in    = jget(&t.kids[i], "input")->s;
        Headers h = {0};
        while (in.n) {
            ptrdiff_t e = str_find(in, S("\r\n"));
            Str line    = e < 0 ? in : str_sub(in, 0, (size_t)e);
            in          = e < 0 ? S("") : str_sub(in, (size_t)e + 2, in.n);
            ptrdiff_t c = str_find_ch(line, ':');
            if (c > 0)
                headers_add(&h, str_sub(line, 0, (size_t)c),
                            http_trim(str_sub(line, (size_t)c + 1, line.n)));
        }
        result(headers_nosniff(&h) == (jget(&t.kids[i], "nosniff")->num != 0), "nosniff",
               jget(&t.kids[i], "input")->s);
        headers_free(&h);
    }
    report("x-content-type-options.json");
}

/**
 * Compare a body with a JSON array of bytes.
 * @param b (const Buf*)
 * @param want (const J*)
 * @return (bool)
 */
static bool body_is(const Buf* b, const J* want) {
    if (!want || want->n != b->n)
        return false;
    for (size_t i = 0; i < b->n; i++)
        if ((u8)b->p[i] != (u8)want->kids[i].num)
            return false;
    return true;
}

/**
 * Run the WPT files for data: URLs and forgiving base64.
 * @param a (Arena*)
 * @return (void)
 */
static void run_data_urls(Arena* a) {
    J t = jload(a, WPT "data-urls/resources/data-urls.json");
    for (size_t i = 0; i < t.n; i++) {
        const J* c = &t.kids[i];
        Url u;
        Buf mime = {0}, body = {0};
        bool ok = url_parse(c->kids[0].s, NULL, &u) && data_url_process(&u, &mime, &body);
        if (c->kids[1].kind == J_NULL)
            ok = !ok;
        else
            ok = ok && str_eq(buf_str(&mime), c->kids[1].s) && body_is(&body, &c->kids[2]);
        result(ok, "data url", c->kids[0].s);
        url_free(&u);
        buf_free(&mime);
        buf_free(&body);
    }
    report("data-urls.json");
    t = jload(a, WPT "data-urls/resources/base64.json");
    for (size_t i = 0; i < t.n; i++) {
        Buf body = {0};
        bool ok  = base64_decode_forgiving(t.kids[i].kids[0].s, &body);
        if (t.kids[i].kids[1].kind == J_NULL)
            ok = !ok && !body.n;
        else
            ok = ok && body_is(&body, &t.kids[i].kids[1]);
        result(ok, "base64", t.kids[i].kids[0].s);
        buf_free(&body);
    }
    report("base64.json");
}

/**
 * Check MIME sniffing by context, with and without nosniff.
 * @return (void)
 */
static void sniffing(void) {
    static const struct {
        Str type, bytes;
        const char* ctx;
        bool nosniff;
        Str want;
    } t[] = {
        {S(""), S(" \n<!doctype html>x"), "document", 0, S("text/html")},
        {S(""), S("<!doctype htmlx"), "document", 0, S("text/plain")},
        {S(""), S("<b>"), "document", 0, S("text/html")},
        {S(""), S("<bx>"), "document", 0, S("text/plain")},
        {S(""), S("<!-- x"), "document", 0, S("text/html")},
        {S(""), S("<html>"), "document", 1, S("text/plain")},
        {S(""), S(" <?xml version"), "document", 0, S("text/xml")},
        {S(""), S("%PDF-1.4"), "document", 0, S("application/pdf")},
        {S(""), S(" %PDF-1.4"), "document", 0, S("text/plain")},
        {S(""), S("a\0b"), "document", 0, S("application/octet-stream")},
        {S(""), S(""), "document", 0, S("text/plain")},
        {S("*/*"), S("PK\3\4"), "document", 0, S("application/zip")},
        {S("text/plain"), S("<html>"), "document", 0, S("text/plain")},
        {S("text/plain"), S("a\1"), "document", 0, S("application/octet-stream")},
        {S("text/plain"), S("a\1"), "document", 1, S("text/plain")},
        {S("text/plain;charset=x"), S("a\1"), "document", 0, S("text/plain")},
        {S("text/plain; charset=UTF-8"), S("\xEF\xBB\xBF\1"), "document", 0, S("text/plain")},
        {S("Text/HTML; charset=x"), S("GIF89a"), "document", 0, S("text/html")},
        {S("application/xhtml+xml"), S("GIF89a"), "image", 0, S("application/xhtml+xml")},
        {S("image/png"), S("GIF89a"), "document", 0, S("image/gif")},
        {S("image/png"), S("nothing"), "image", 0, S("image/png")},
        {S(""), S("\xFF\xD8\xFF\xE0"), "image", 0, S("image/jpeg")},
        {S("image/svg+xml"), S("\xFF\xD8\xFF\xE0"), "image", 0, S("image/svg+xml")},
        {S("x/y"), S("RIFF1234WEBPVP8 "), "image", 0, S("image/webp")},
        {S("x/y"), S("RIFF1234WAVE"), "audio", 0, S("audio/wave")},
        {S("x/y"),
         S("\0\0\0\x14"
           "ftypisom\0\0\0\0mp42"),
         "video", 0, S("video/mp4")},
        {S("x/y"),
         S("\0\0\0\x18"
           "ftypisom\0\0\0\0mp42"),
         "video", 0, S("x/y")},
        {S("x/y"),
         S("\x1A\x45\xDF\xA3\x01\0\0\0\0\0\0\x1F\x42\x86\x81\x01\x42\x82\x84webm\x42\x87"), "video",
         0, S("video/webm")},
        {S("x/y"), S("wOF2...."), "font", 0, S("font/woff2")},
        {S("x/y"), S("\0\1\0\0"), "font", 0, S("font/ttf")},
        {S("TEXT/Css"), S("GIF89a"), "style", 0, S("text/css")},
        {S(""), S("GIF89a"), "script", 0, S("")},
    };

    for (size_t i = 0; i < ARRAY_LEN(t); i++)
        CHECK_STR(net_mime_sniff(t[i].type, t[i].bytes, t[i].nosniff, t[i].ctx), t[i].want);
    char mp3[900]            = {0};
    static const char head[] = "\xFF\xFB\x90\x64";
    memcpy(mp3, head, 4);
    CHECK_STR(net_mime_sniff(S("x/y"), str_n(mp3, sizeof mp3), false, "audio"), S("x/y"));
    memcpy(mp3 + 417, head, 4);
    CHECK_STR(net_mime_sniff(S("x/y"), str_n(mp3, sizeof mp3), false, "audio"), S("audio/mpeg"));
    CHECK_STR(net_mime_sniff(S("x/y"), str_n(mp3, 420), false, "audio"), S("x/y"));
}

/**
 * Check adding, joining, replacing and deleting headers, and their syntax.
 * @return (void)
 */
static void header_lists(void) {
    Headers h = {0};
    Buf b     = {0};
    CHECK(!headers_get(&h, S("a")).p);
    headers_add(&h, S("A"), S("1"));
    headers_add(&h, S("b"), S(""));
    headers_add(&h, S("a"), S("2"));
    CHECK(headers_get(&h, S("B")).p && !headers_get(&h, S("B")).n);
    CHECK_STR(headers_get(&h, S("a")), S("1"));
    headers_get_all(&h, S("a"), &b);
    CHECK_STR(buf_str(&b), S("1, 2"));
    headers_set(&h, S("a"), headers_get(&h, S("a")));
    CHECK(h.n == 2);
    CHECK_STR(headers_get(&h, S("a")), S("1"));
    headers_del(&h, h.p[0].name);
    CHECK(h.n == 1 && !headers_get(&h, S("a")).p);
    headers_set(&h, S("c"), S("3"));
    CHECK_STR(headers_get(&h, S("C")), S("3"));
    CHECK(header_name_ok(S("X-a_1")) && !header_name_ok(S("")) && !header_name_ok(S("a b")) &&
          !header_name_ok(S("a\0")) && !header_name_ok(S("\xC3\xA9")));
    CHECK(header_value_ok(S("")) && header_value_ok(S("a b")) && !header_value_ok(S(" a")) &&
          !header_value_ok(S("a\nb")) && !header_value_ok(S("a\0b")));
    headers_free(&h);
    buf_free(&b);
}

/**
 * Test MIME types, sniffing, data: URLs and header lists.
 * @return (int)
 */
int main(void) {
    Arena a = {0};
    header_lists();
    sniffing();
    run_content_types(&a);
    run_data_urls(&a);
    const char* dir = getenv("MIMESNIFF_DATA");
    char path[1024];
    for (int i = 0; dir && i < 2; i++) {
        snprintf(path, sizeof path, "%s/%s", dir,
                 i ? "generated-mime-types.json" : "mime-types.json");
        run_mime_types(&a, path);
    }
    arena_free(&a);
    TEST_DONE();
}
