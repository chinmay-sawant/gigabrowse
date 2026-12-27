#include "enc_util.h"

/**
 * Check all 228 encoding labels, also padded and in upper case, and names to refuse.
 * @return (void)
 */
static void labels(void) {
    Buf f = {0};
    CHECK(file_read(WPT "encoding/resources/encodings.js", &f));
    Str s = buf_str(&f);
    int n = 0;
    ptrdiff_t at;
    while ((at = str_find(s, S("\"labels\": ["))) >= 0) {
        s             = str_sub(s, (size_t)at + 11, s.n);
        Str list      = str_sub(s, 0, (size_t)str_find_ch(s, ']'));
        ptrdiff_t nm  = str_find(s, S("\"name\": \""));
        Str name      = str_sub(s, (size_t)nm + 9, s.n);
        name          = str_sub(name, 0, (size_t)str_find_ch(name, '"'));
        const char *p = list.p, *end = list.p + list.n;
        Buf l = {0};
        for (js_skip(&p, end); p < end; js_skip(&p, end)) {
            if (!js_string(&p, end, &l))
                break;
            const char* got = enc_for_label(buf_str(&l));
            CHECK_STR(str_c(got), name);
            Buf pad = {0};
            buf_puts(&pad, S(" \t\n\f\r"));
            for (size_t i = 0; i < l.n; i++)
                buf_putc(&pad, (char)(ch_alpha(l.p[i]) ? l.p[i] & ~32 : l.p[i]));
            buf_puts(&pad, S("\r\n "));
            CHECK(enc_for_label(buf_str(&pad)) == got);
            buf_free(&pad);
            n++;
        }
        buf_free(&l);
    }
    CHECK(n == 228);
    CHECK(!enc_for_label(S("")) && !enc_for_label(S("  ")) && !enc_for_label(S("utf-7")) &&
          !enc_for_label(S("\vutf-8")));
    CHECK(!enc_for_label(S("\xE2\x84\xAAoi8-r")) && !enc_for_label(S("utf-8\0")) &&
          !enc_for_label(S("cesu-8")));
    CHECK(!enc_decoder_new("nope", false, false));
    buf_free(&f);
}

/**
 * Check the full decoding table of each single-byte encoding.
 * @return (void)
 */
static void single_byte(void) {
    Buf f = {0}, out = {0}, want = {0};
    CHECK(file_read(WPT "encoding/resources/single-byte-decoder.js", &f));
    Str s = buf_str(&f);
    char all[256];
    for (int i = 0; i < 256; i++)
        all[i] = (char)i;
    int n = 0;
    ptrdiff_t at;
    while ((at = str_find(s, S("\":["))) >= 0) {
        size_t start = (size_t)at;
        while (s.p[start - 1] != '"')
            start--;
        char* name = str_dupz(str_sub(s, start, (size_t)at));
        s          = str_sub(s, (size_t)at + 3, s.n);
        want.n     = 0;
        buf_put(&want, all, 128);
        const char* p = s.p;
        for (int i = 0; i < 128; i++) {
            js_skip(&p, s.p + s.n);
            if (*p == 'n') {
                buf_put_cp(&want, 0xFFFD);
                p += 4;
            } else {
                char* e;
                buf_put_cp(&want, (u32)strtoul(p, &e, 10));
                p = e;
            }
        }
        CHECK_STR(decode_all(name, str_n(all, 256), &out), buf_str(&want));
        free(name);
        n++;
    }
    CHECK(n == 27);
    CHECK_STR(decode_all("iso-8859-8-i", S("\xE0\xBF"), &out), S("\u05D0\uFFFD"));
    CHECK_STR(decode_all("x-user-defined", S("a\x80\xFF"), &out), S("a\uF780\uF7FF"));
    buf_free(&f);
    buf_free(&out);
    buf_free(&want);
}

/**
 * decode([bytes], "text", "description") calls
 * @param path (const char*)
 * @param enc (const char*)
 * @return (int)
 */
static int decode_calls(const char* path, const char* enc) {
    Buf f = {0}, in = {0}, want = {0}, out = {0};
    CHECK(file_read(path, &f));
    Str s = buf_str(&f);
    int n = 0;
    ptrdiff_t at;
    while ((at = str_find(s, S("decode("))) >= 0) {
        s             = str_sub(s, (size_t)at + 7, s.n);
        const char *p = s.p, *end = s.p + s.n;
        js_skip(&p, end);
        if (!js_bytes(&p, end, &in))
            continue;
        js_skip(&p, end);
        if (!js_string(&p, end, &want))
            continue;
        CHECK_STR(decode_all(enc, buf_str(&in), &out), buf_str(&want));
        n++;
    }
    buf_free(&f);
    buf_free(&in);
    buf_free(&want);
    buf_free(&out);
    return n;
}

/**
 * Check the first code point of each gb18030 four-byte range.
 * @return (void)
 */
static void gb_ranges(void) {
    Buf f = {0}, want = {0}, out = {0};
    CHECK(file_read(WPT "encoding/legacy-mb-schinese/gb18030/resources/ranges.js", &f));
    const char *p = f.p + str_find(buf_str(&f), S("const ranges = [")) + 16, *end = f.p + f.n;
    int n = 0;
    while ((p = memchr(p, '[', (size_t)(end - p)))) {
        char* e;
        unsigned long ptr = strtoul(p + 1, &e, 10);
        p                 = e;
        js_skip(&p, end);
        if (!js_string(&p, end, &want))
            break;
        char b[4] = {(char)(ptr / 12600 + 0x81), (char)(ptr % 12600 / 1260 + 0x30),
                     (char)(ptr % 1260 / 10 + 0x81), (char)(ptr % 10 + 0x30)};
        CHECK_STR(decode_all("gb18030", str_n(b, 4), &out), buf_str(&want));
        n++;
    }
    CHECK(n == 207);
    buf_free(&f);
    buf_free(&want);
    buf_free(&out);
}

/**
 * <span data-cp="A7" data-bytes="A1 B1">..</span> pages
 * @param path (const char*)
 * @param enc (const char*)
 * @param expect (int)
 * @return (void)
 */
static void char_page(const char* path, const char* enc, int expect) {
    Buf f = {0}, out = {0}, one = {0}, back = {0}, bytes = {0}, rt = {0};
    bool extra = strstr(path, "extra") != NULL;
    CHECK(file_read(path, &f));
    decode_all(enc, buf_str(&f), &out);
    Str s = buf_str(&out);
    int n = 0, bad = 0, bad_enc = 0;
    ptrdiff_t at;
    while ((at = str_find(s, S("data-cp=\""))) >= 0) {
        s     = str_sub(s, (size_t)at + 9, s.n);
        one.n = bytes.n = back.n = 0;
        const char* p            = s.p;
        while (*p != '"') {
            char* e;
            buf_put_cp(&one, (u32)strtoul(p, &e, 16));
            p = e;
            while (*p == ' ')
                p++;
        }
        p = s.p + str_find(s, S("data-bytes=\"")) + 12;
        for (; *p != '"'; p++)
            if (*p != ' ') {
                buf_putc(&bytes, (char)(ch_hex(p[0]) * 16 + ch_hex(p[1])));
                p++;
            }
        Str text = str_sub(s, (size_t)str_find_ch(s, '>') + 1, s.n);
        text     = str_sub(text, 0, (size_t)str_find_ch(text, '<'));
        n++;
        Str want = buf_str(&one);
        bool jp = strstr(path, "japanese") != NULL, iso = strstr(path, "2022") != NULL;
        if (jp && str_eq(want, S("\u2212")))
            want = S("\uFF0D");
        if (jp && !iso && str_eq(want, S("\u00A5")))
            want = S("\\");
        if (jp && !iso && str_eq(want, S("\u203E")))
            want = S("~");
        if (iso && str_starts(want, S("\xEF\xBD")) && !str_eq(text, want))
            continue;
        if (!str_eq(text, want))
            bad++;
        enc_encode(enc, buf_str(&one), true, &back);
        if (extra || (u8)bytes.p[0] == 0x8F) {
            if (!str_starts(buf_str(&back), S("&#")) &&
                !str_eq(decode_all(enc, buf_str(&back), &rt), want))
                bad_enc++;
            continue;
        }
        if (!str_eq(buf_str(&back), buf_str(&bytes)) &&
            !str_eq(decode_all(enc, buf_str(&back), &rt), want))
            bad_enc++;
    }
    if (bad || bad_enc || n != expect)
        fprintf(stderr, "%s: %d spans, %d decode wrong, %d encode wrong\n", path, n, bad, bad_enc);
    CHECK(bad == 0);
    CHECK(bad_enc == 0);
    CHECK(n == expect);
    buf_free(&f);
    buf_free(&out);
    buf_free(&one);
    buf_free(&back);
    buf_free(&bytes);
    buf_free(&rt);
}

/**
 * Check a decoder on one input: whole, fatal, reused, and in every split into three chunks.
 * @param enc (const char*)
 * @param in (Str)
 * @param want (Str)
 * @return (void)
 */
static void one(const char* enc, Str in, Str want) {
    Buf b = {0};
    CHECK_STR(decode_all(enc, in, &b), want);
    b.n           = 0;
    EncDecoder* d = enc_decoder_new(enc, true, false);
    CHECK(enc_decode(d, in, true, &b) == (str_find(want, S("\uFFFD")) < 0));
    b.n    = 0;
    Str at = str_starts(str_c(enc), S("utf-16")) ? (!strcmp(enc, "utf-16le") ? S("@\0") : S("\0@"))
                                                 : S("@");
    if (strcmp(enc, "replacement")) {
        CHECK(enc_decode(d, at, true, &b));
        CHECK_STR(buf_str(&b), S("@"));
    }
    enc_decoder_free(d);
    d = enc_decoder_new(enc, false, false);
    for (size_t i = 0; i <= in.n; i++)
        for (size_t j = i; j <= in.n; j++) {
            b.n = 0;
            enc_decode(d, str_sub(in, 0, i), false, &b);
            enc_decode(d, str_sub(in, i, j), false, &b);
            enc_decode(d, str_sub(in, j, in.n), true, &b);
            CHECK_STR(buf_str(&b), want);
        }
    enc_decoder_free(d);
    buf_free(&b);
}

/**
 * Check malformed sequences of the multi-byte decoders and what each is replaced by.
 * @return (void)
 */
static void vectors(void) {
#define R "\uFFFD"
    one("utf-8", S("\xF0\x90\x80"), S(R));
    one("utf-8", S("\xF0\x80\x80"), S(R R R));
    one("utf-8", S("\0\xFE\xFF"), S("\0" R R));
    one("utf-8", S("\xF0\xC3\x80**"), S(R "\u00C0**"));
    one("utf-8", S("\xED\xA0\x80"), S(R R R));
    one("utf-8", S("\xED\xBF"), S(R R));
    one("utf-8", S("\xC0\xAF\xE0\x80\xBF\xF0\x81\x82\x41"), S(R R R R R R R R "A"));
    one("utf-8", S("\xE1\x80\xE2\xF0\x91\x92\xF1\xBF\x41"), S(R R R R "A"));
    one("utf-8", S("\xF4\x90\x80\x80\xF5"), S(R R R R R));
    one("utf-8", S("\xF4\x8F\xBF\xBF\xF0\x9F\x92\xA9"), S("\xF4\x8F\xBF\xBF\xF0\x9F\x92\xA9"));
    one("utf-8", S("\xEF\xBB\xBF\xEF\xBB\xBFx"), S("\uFEFFx"));
    one("utf-8", S("\xEF\xBB"), S(R));
    one("utf-8", S("\xEF\xBB\x41"), S(R "A"));
    one("utf-16le", S("\xFF\xFE\xFF\xFE\x03\0"), S("\uFEFF\x03"));
    one("utf-16be", S("\xFE\xFF\0\x41"), S("A"));
    one("utf-16le", S("\x3D\xD8\xA9\xDC"), S("\xF0\x9F\x92\xA9"));
    one("utf-16le", S("\0\xD8\0\xD8"), S(R R));
    one("utf-16le", S("\0\xD8\x41\0"), S(R "A"));
    one("utf-16be", S("\xDF\xFF\0\x41\0"), S(R "A" R));
    one("utf-16le", S("\0\xD8\0"), S(R));
    one("big5", S("\x80"), S(R));
    one("big5", S("\x81\x40"), S(R "@"));
    one("big5", S("\x87\x87\x40"), S(R "@"));
    one("big5", S("\x81\x81"), S(R));
    one("big5", S("\x87\x3a\x87"), S(R ":" R));
    one("big5", S("\xfe\x40"), S("\u9442"));
    one("big5", S("\x88\x62\x88\x64\x88\xA3\x88\xA5"),
        S("\u00CA\u0304\u00CA\u030C\u00EA\u0304\u00EA\u030C"));
    one("iso-2022-jp", S("\x1b$"), S(R "$"));
    one("iso-2022-jp", S("\x1b$@\x1b$"), S(R R));
    one("iso-2022-jp", S("\x1b"), S(R));
    one("iso-2022-jp", S("\x1b("), S(R "("));
    one("iso-2022-jp", S("\x1b(J\\\x1b(B\x1b(J\\\x1b(B"), S("\u00A5" R "\u00A5"));
    one("gb18030", S("\xa0\x30\x2b"), S(R "0+"));
    one("gb18030", S("\x81\x31"), S(R));
    one("gb18030", S("\xfe\x39\xfe\x39"), S(R));
    one("gb18030", S("\xff\x39\xfe\x39"), S(R "9" R));
    one("gb18030", S("\xfe\x39\xff\x39"), S(R "9" R "9"));
    one("gb18030", S("\xfe\x39\xfe\x40"), S(R "9\uFA0C"));
    one("gb18030", S("\x84\x31\x95\x33"), S("\uFEFF"));
    one("gbk", S("\x81\x3a\x81"), S(R ":" R));
    one("euc-jp", S("\x80"), S(R));
    one("euc-jp", S("\x8d\x8d"), S(R R));
    one("euc-jp", S("\x8e\x8e"), S(R));
    one("euc-jp", S("\x8f\xa2\x20\xa1\xa1"), S(R " \u3000"));
    one("euc-jp", S("\x8f\xa2\xa0\xa1\xa1"), S(R "\u3000"));
    one("euc-jp", S("\x8f\xa2\xaf\xa1\xa1"), S("\u02D8\u3000"));
    one("euc-jp", S("\x8f\xa1"), S(R));
    one("euc-kr", S("\xad\xad"), S(R));
    one("euc-kr", S("\x41\xc7\x41"), S("A" R "A"));
    one("shift_jis", S("\x85\x85"), S(R));
    one("shift_jis", S("\x81\x3a\x81"), S(R ":" R));
    one("shift_jis", S("\x80\xB1\xF0\x40\xFC\xFC"), S("\xC2\x80\uFF71\uE000" R));
    one("shift_jis", S("\xF9\xFC"), S("\uE757"));
    one("replacement", S("hello"), S(R));
    one("replacement", S(""), S(""));

    Buf b         = {0};
    EncDecoder* d = enc_decoder_new("UTF-8", false, true);
    CHECK(enc_decode(d, S("\xEF\xBB\xBFx"), true, &b));
    CHECK_STR(buf_str(&b), S("\uFEFFx"));
    enc_decoder_free(d);
    d = enc_decoder_new("EUC-JP", true, false);
    CHECK(!enc_decode(d, S("\x8f\xa2\x20"), false, &b));
    b.n = 0;
    CHECK(enc_decode(d, S("\xa1\xa1"), true, &b));
    CHECK_STR(buf_str(&b), S("\u3000"));
    enc_decoder_free(d);
    buf_free(&b);
}

/**
 * Spans of an errors page against the assert_equals(nodes[..].textContent, "..") list of its test.
 * @param page (const char*)
 * @param test (const char*)
 * @param enc (const char*)
 * @return (void)
 */
static void error_page(const char* page, const char* test, const char* enc) {
    Buf f = {0}, t = {0}, out = {0}, want = {0};
    CHECK(file_read(page, &f));
    CHECK(file_read(test, &t));
    decode_all(enc, buf_str(&f), &out);
    Str s = buf_str(&out), ts = buf_str(&t);
    ptrdiff_t at;
    int n = 0;
    while ((at = str_find(ts, S(".textContent, "))) >= 0) {
        ts            = str_sub(ts, (size_t)at + 14, ts.n);
        const char* p = ts.p;
        if (js_string(&p, ts.p + ts.n, &want)) {
            const char* line = ts.p;
            while (line > t.p && line[-1] != '\n')
                line--;
            if (str_starts(str_trim(str_n(line, 20)), S("//")))
                continue;
            ptrdiff_t sp = str_find(s, S("<span>"));
            if (sp < 0)
                break;
            s = str_sub(s, (size_t)sp + 6, s.n);
            CHECK_STR(str_sub(s, 0, (size_t)str_find(s, S("</span>"))), buf_str(&want));
            n++;
        }
    }
    CHECK(n > 3);
    buf_free(&f);
    buf_free(&t);
    buf_free(&out);
    buf_free(&want);
}

/**
 * Random bytes: output is valid UTF-8, chunking never matters, and nothing is read out of bounds.
 * @return (void)
 */
static void fuzz(void) {
    static const char* const encs[] = {"utf-8",   "utf-16le", "utf-16be",      "big5",
                                       "gb18030", "euc-jp",   "iso-2022-jp",   "shift_jis",
                                       "euc-kr",  "ibm866",   "x-user-defined"};
    static const u8 likely[] = {0x1B, 0x24, 0x28, 0x42, 0x4A, 0x49, 0x30, 0x39, 0x81, 0x8E, 0x8F,
                                0xFE, 0xFF, 0xEF, 0xBB, 0xBF, 0xD8, 0xDC, 0xF0, 0x90, 0};
    u32 r                    = 12345;
    Buf a = {0}, b = {0};
    int bad = 0;
    for (int it = 0; it < 60000; it++) {
        char* in = xmalloc(24);
        size_t n = 0, len = 1 + it % 23;
        for (; n < len; n++) {
            r     = r * 1103515245 + 12345;
            u32 v = r >> 16;
            in[n] = (char)(v & 0x100 ? likely[v % ARRAY_LEN(likely)] : v);
        }
        in              = xrealloc(in, len);
        const char* enc = encs[it % ARRAY_LEN(encs)];
        decode_all(enc, str_n(in, len), &a);
        EncDecoder* d = enc_decoder_new(enc, false, false);
        b.n           = 0;
        size_t cut    = (r >> 8) % (len + 1);
        enc_decode(d, str_n(in, cut), false, &b);
        enc_decode(d, str_n(in + cut, len - cut), true, &b);
        if (!str_eq(buf_str(&a), buf_str(&b)))
            bad++;
        enc_decoder_free(d);
        d   = enc_decoder_new("utf-8", true, true);
        b.n = 0;
        if (!enc_decode(d, buf_str(&a), true, &b) || !str_eq(buf_str(&a), buf_str(&b)))
            bad++;
        enc_decoder_free(d);
        free(in);
    }
    CHECK(bad == 0);
    buf_free(&a);
    buf_free(&b);
}

/**
 * Test the decoders against the WPT encoding data and with random input.
 * @return (int)
 */
int main(void) {
    labels();
    single_byte();
    CHECK(decode_calls(WPT "encoding/iso-2022-jp-decoder.any.js", "iso-2022-jp") == 34);
    CHECK(decode_calls(WPT "encoding/legacy-mb-schinese/gb18030/gb18030-decoder.any.js",
                       "gb18030") >= 60);
    CHECK(decode_calls(WPT "encoding/legacy-mb-schinese/gb18030/gb18030-decoder.any.js", "gbk") >=
          60);
    gb_ranges();
#define MB WPT "encoding/legacy-mb-"
    char_page(MB "japanese/euc-jp/eucjp_chars.html", "euc-jp", 13459);
    char_page(MB "japanese/iso-2022-jp/iso2022jp_chars.html", "iso-2022-jp", 7329);
    char_page(MB "japanese/shift_jis/sjis_chars.html", "shift_jis", 7393);
    char_page(MB "korean/euc-kr/euckr_chars.html", "euc-kr", 17048);
    char_page(MB "tchinese/big5/big5_chars.html", "big5", 14651);
    char_page(MB "tchinese/big5/big5_chars_extra.html", "big5", 2472);
    error_page(MB "japanese/euc-jp/eucjp_errors.html",
               MB "japanese/euc-jp/eucjp-decode-errors.html", "euc-jp");
    error_page(MB "japanese/iso-2022-jp/iso2022jp_errors.html",
               MB "japanese/iso-2022-jp/iso2022jp-decode-errors.html", "iso-2022-jp");
    error_page(MB "japanese/shift_jis/sjis_errors.html",
               MB "japanese/shift_jis/sjis-decode-errors.html", "shift_jis");
    error_page(MB "korean/euc-kr/euckr_errors.html", MB "korean/euc-kr/euckr-decode-errors.html",
               "euc-kr");
    error_page(MB "tchinese/big5/big5_errors.html", MB "tchinese/big5/big5-decode-errors.html",
               "big5");
    vectors();
    fuzz();
    TEST_DONE();
}
