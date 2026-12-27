#include "enc_util.h"

/**
 * Tell whether a URL query percent-encodes this ASCII byte.
 * @param b (u8)
 * @return (bool)
 */
static bool query_set(u8 b) { return b == ' ' || b == '"' || b == '#' || b == '<' || b == '>'; }

/**
 * Tell whether application/x-www-form-urlencoded escapes this byte.
 * @param b (u8)
 * @return (bool)
 */
static bool form_set(u8 b) {
    return !(ch_alpha(b) || ch_digit(b) || b == '*' || b == '-' || b == '.' || b == '_');
}

/**
 * encode("input", "expected", "description") calls
 * @param path (const char*)
 * @param enc (const char*)
 * @param affix (const char*)
 * @return (int)
 */
static int encode_calls(const char* path, const char* enc, const char* affix) {
    Buf f = {0}, in = {0}, want = {0}, out = {0};
    CHECK(file_read(path, &f));
    Str s = buf_str(&f);
    int n = 0;
    ptrdiff_t at;
    while ((at = str_find(s, S("encode("))) >= 0) {
        s             = str_sub(s, (size_t)at + 7, s.n);
        const char *p = s.p, *end = s.p + s.n;
        if (!js_string(&p, end, &in))
            continue;
        js_skip(&p, end);
        if (!js_string(&p, end, &want))
            continue;
        Buf a = {0}, b = {0};
        buf_printf(&a, "%s" STR_FMT "%s", affix, STR_ARG(buf_str(&in)), affix);
        buf_printf(&b, "%s" STR_FMT "%s", affix, STR_ARG(buf_str(&want)), affix);
        out.n = 0;
        enc_percent_encode(enc, buf_str(&a), query_set, false, &out);
        CHECK_STR(buf_str(&out), buf_str(&b));
        buf_free(&a);
        buf_free(&b);
        n++;
    }
    buf_free(&f);
    buf_free(&in);
    buf_free(&want);
    buf_free(&out);
    return n;
}

/**
 * Check what a text encodes to; esc writes unencodable characters as &#N; instead of ?.
 * @param enc (const char*)
 * @param esc (bool)
 * @param in (Str)
 * @param want (Str)
 * @return (void)
 */
static void enc_is(const char* enc, bool esc, Str in, Str want) {
    Buf b = {0};
    enc_encode(enc, in, esc, &b);
    CHECK_STR(buf_str(&b), want);
    buf_free(&b);
}

/**
 * Every scalar either encodes to bytes that decode back to it, or is reported as an error.
 * @param enc (const char*)
 * @param min_ok (int)
 * @return (void)
 */
static void round_trip(const char* enc, int min_ok) {
    Buf b = {0}, d = {0};
    int ok = 0, bad = 0;
    for (u32 cp = 0x80; cp < 0x110000; cp++) {
        if (cp >= 0xD800 && cp < 0xE000)
            continue;
        char u[4];
        Str in = str_n(u, (size_t)utf8_put(u, cp));
        b.n    = 0;
        enc_encode(enc, in, true, &b);
        if (b.p[0] == '&')
            continue;
        ok++;
        if (str_eq(decode_all(enc, buf_str(&b), &d), in))
            continue;
        bool jp    = strstr(enc, "jp") || strstr(enc, "jis");
        bool known = (jp && (cp == 0xA5 || cp == 0x203E || cp == 0x2212 ||
                             (cp >= 0xFF61 && cp <= 0xFF9F))) ||
                     (enc[0] == 'g' && cp >= 0xE78D && cp <= 0xE864);
        if (!known)
            bad++;
    }
    if (bad || ok < min_ok)
        fprintf(stderr, "%s: %d encodable, %d wrong\n", enc, ok, bad);
    CHECK(!bad);
    CHECK(ok >= min_ok);
    buf_free(&b);
    buf_free(&d);
}

/**
 * Test the encoders against WPT's expectations and by round trips over all of Unicode.
 * @return (int)
 */
int main(void) {
    CHECK(encode_calls(WPT "encoding/iso-2022-jp-encoder.html", "iso-2022-jp", "") == 12);
    CHECK(encode_calls(WPT "encoding/big5-encoder.html", "big5", "X") == 13);
    CHECK(encode_calls(WPT "encoding/legacy-mb-schinese/gb18030/gb18030-encoder.html", "gb18030",
                       "") >= 47);
    CHECK(encode_calls(WPT "encoding/legacy-mb-schinese/gbk/gbk-encoder.html", "gbk", "") >= 10);

    enc_is("utf-8", true, S("a\u00E9\xED\xA0\x80z"), S("a\u00E9\uFFFDz"));
    enc_is("utf-16le", true, S("\u00E9"), S("\u00E9"));
    enc_is("replacement", true, S("\u00E9"), S("\u00E9"));
    enc_is("windows-1252", true, S("\u20AC\u0100"), S("\x80&#256;"));
    enc_is("windows-1252", false, S("\u20AC\u0100"), S("\x80?"));
    enc_is("iso-8859-8-i", true, S("\u05D0"), S("\xE0"));
    enc_is("x-user-defined", true, S("a\uF780\uF7FF\uF77F"), S("a\x80\xFF&#63359;"));
    enc_is("shift_jis", true, S("\u00A5\u203E\uFF71\u2212\uFF0D"), S("\\~\xB1\x81\x7C\x81\x7C"));
    enc_is("euc-jp", true, S("\u00A5\uFF71"), S("\\\x8E\xB1"));
    enc_is("iso-2022-jp", true, S("\u3042\x0E"), S("\x1b$B$\"\x1b(B&#65533;"));

    Buf b = {0};
    enc_percent_encode("utf-8", S("a b\u00E9\x01\x7F&;"), form_set, true, &b);
    CHECK_STR(buf_str(&b), S("a+b%C3%A9%01%7F%26%3B"));
    b.n = 0;
    enc_percent_encode("windows-1252", S("\u2603&"), query_set, false, &b);
    CHECK_STR(buf_str(&b), S("%26%239731%3B&"));
    buf_free(&b);

    round_trip("gb18030", 1112064 - 128 - 1);
    round_trip("gbk", 23000);
    round_trip("big5", 13000);
    round_trip("euc-jp", 6900);
    round_trip("shift_jis", 6900);
    round_trip("iso-2022-jp", 6900);
    round_trip("euc-kr", 17048);
    round_trip("windows-1252", 128);
    round_trip("windows-874", 120);
    round_trip("x-user-defined", 128);
    TEST_DONE();
}
