#include "enc_util.h"

static int total, right;

/**
 * Count one sniffed encoding, comparing it with the encoding that a label names.
 * @param what (const char*)
 * @param got (const char*)
 * @param want (Str)
 * @return (void)
 */
static void expect(const char* what, const char* got, Str want) {
    total++;
    const char* w = enc_for_label(want);
    if (w && !strcmp(got, w)) {
        right++;
        t_pass_++;
        return;
    }
    fprintf(stderr, "FAIL %s: got %s want " STR_FMT "\n", what, got, STR_ARG(want));
    t_fail_++;
}

/**
 * Run the cases of an html5lib encoding test file, except those inside script and style.
 * @param path (const char*)
 * @return (void)
 */
static void html5lib(const char* path) {
    Buf f = {0};
    CHECK(file_read(path, &f));
    Str s = buf_str(&f);
    ptrdiff_t at;
    while (str_starts(s, S("#data\n")) || (at = str_find(s, S("\n#data\n"))) >= 0) {
        s = str_starts(s, S("#data\n")) ? str_sub(s, 6, s.n) : str_sub(s, (size_t)at + 7, s.n);
        ptrdiff_t e = str_find(s, S("\n#encoding\n"));
        if (e < 0)
            break;
        Str data = str_sub(s, 0, (size_t)e), rest = str_sub(s, (size_t)e + 11, s.n);
        ptrdiff_t nl = str_find_ch(rest, '\n');
        s            = rest;
        if (str_find(data, S("<script")) >= 0 || str_find(data, S("<style")) >= 0)
            continue;
        char* what = str_dupz(data);
        expect(what, enc_sniff_html(data, S("")),
               str_trim(str_sub(rest, 0, nl < 0 ? rest.n : (size_t)nl)));
        free(what);
    }
    buf_free(&f);
}

/**
 * <div class="windows-1251"><iframe src="support/x.htm"></iframe>...
 * @param page (const char*)
 * @return (void)
 */
static void xmldecl(const char* page) {
    Buf f = {0};
    CHECK(file_read(page, &f));
    Str s = buf_str(&f);
    ptrdiff_t at;
    while ((at = str_find(s, S("<div class=\""))) >= 0) {
        s        = str_sub(s, (size_t)at + 12, s.n);
        Str want = str_sub(s, 0, (size_t)str_find_ch(s, '"'));
        Str div  = str_sub(s, 0, (size_t)str_find(s, S("</div>")));
        while ((at = str_find(div, S("src=\"support/"))) >= 0) {
            div = str_sub(div, (size_t)at + 13, div.n);
            char path[256];
            snprintf(path, sizeof path, WPT "html/syntax/xmldecl/support/" STR_FMT,
                     (int)str_find_ch(div, '"'), div.p);
            if (str_ends(str_c(path), S(".py")))
                continue;
            Buf d = {0};
            CHECK(file_read(path, &d));
            expect(path,
                   enc_sniff_html(buf_str(&d), strstr(path, "-vs-http")
                                                   ? S("text/html; charset=UTF-8")
                                                   : S("text/html")),
                   want);
            buf_free(&d);
        }
    }
    buf_free(&f);
}

/**
 * Check the encoding sniffed for a page with only a Content-Type header.
 * @param type (const char*)
 * @param want (const char*)
 * @return (void)
 */
static void ct(const char* type, const char* want) {
    expect(type, enc_sniff_html(S("<p>x"), str_c(type)), str_c(want));
}

#define CS WPT "html/syntax/charset/"

/**
 * Not listed: two *.tentative.html about CDATA, where the standard and browsers differ from the
 * test. Reftests: rel=match means the windows-1251 <meta> took effect, rel=mismatch that it did
 * not.
 * @return (void)
 */
static void charset_dir(void) {
    static const char* const names[] = {"after-1kb",
                                        "after-bogus-after-1kb",
                                        "after-bogus",
                                        "after-head-after-1kb-crlf",
                                        "after-head-after-1kb",
                                        "after-head-in-1kb-crlf",
                                        "after-head-in-1kb",
                                        "baseline",
                                        "document-write",
                                        "in-comment",
                                        "in-noscript-after-template-after-1kb",
                                        "in-object",
                                        "in-script",
                                        "in-style",
                                        "in-svg-in-cdata",
                                        "in-svg",
                                        "in-template-after-1kb",
                                        "in-template",
                                        "in-title",
                                        "ncr",
                                        "non-ascii-in-comment-before",
                                        "non-ascii-in-title-before"};
    for (size_t i = 0; i < ARRAY_LEN(names); i++) {
        char path[128];
        snprintf(path, sizeof path, CS "%s.html", names[i]);
        Buf d = {0};
        CHECK(file_read(path, &d));
        bool match = str_find(buf_str(&d), S("rel=\"match\"")) >= 0;
        if (str_find(buf_str(&d), S("windows-1251")) < 0)
            match = false;
        expect(path, enc_sniff_html(buf_str(&d), S("text/html")),
               match ? S("windows-1251") : S("windows-1252"));
        buf_free(&d);
    }
}

/**
 * Test HTML and XML encoding sniffing with test suites, headers and damaged input.
 * @return (int)
 */
int main(void) {
    html5lib("third_party/html5lib-tests/encoding/tests1.dat");
    html5lib("third_party/html5lib-tests/encoding/tests2.dat");
    html5lib("third_party/html5lib-tests/encoding/test-yahoo-jp.dat");
    xmldecl(WPT "html/syntax/xmldecl/xmldecl-1.html");
    xmldecl(WPT "html/syntax/xmldecl/xmldecl-2.html");
    charset_dir();
    ct("text/html", "windows-1252");
    ct("text/html;charset=gbk", "gbk");
    ct("text/html; CHARSET = gbk", "windows-1252");
    ct("text/html; x=y; charset=\"utf\\-8\"; charset=gbk", "utf-8");
    ct("text/html;;charset=;charset=big5", "big5");
    ct("text/html;charset=bogus", "windows-1252");
    ct("charset=gbk", "windows-1252");
    expect("bom", enc_sniff_html(S("\xEF\xBB\xBFx"), S("text/html;charset=gbk")), S("utf-8"));
    expect("bom16", enc_sniff_html(S("\xFF\xFEx"), S("text/html;charset=gbk")), S("utf-16le"));
    expect("x-user-defined", enc_sniff_html(S("<meta charset=x-user-defined>"), S("")),
           S("windows-1252"));
    expect("comment", enc_sniff_html(S("<!--><meta charset=gbk>-->"), S("")), S("gbk"));
    expect("comment2", enc_sniff_html(S("<!-- <meta charset=gbk> --><meta charset=big5>"), S("")),
           S("big5"));
    expect("xml default", enc_sniff_xml(S("<a/>"), S("text/xml")), S("utf-8"));
    expect("xml decl", enc_sniff_xml(S("<?xml version='1.0' encoding='Shift_JIS'?><a/>"), S("")),
           S("shift_jis"));
    expect("xml http",
           enc_sniff_xml(S("<?xml version='1.0' encoding='Shift_JIS'?><a/>"),
                         S("text/xml; charset=euc-kr")),
           S("euc-kr"));
    expect("xml 16", enc_sniff_xml(S("<\0?\0x\0"), S("")), S("utf-16le"));

    Str seed =
        S("<?xml encoding='x'><!-- a --><meta http-equiv='content-type' content=\"text/html; "
          "charset = 'gbk'\"/><a b=c d='e' f=\"g\"><script></script><meta charset=q");
    u32 r = 7;
    for (int it = 0; it < 40000; it++) {
        size_t n = (size_t)it % seed.n + 1, big = it % 50 ? 0 : 1100;
        char* m = xmalloc(n + big);
        memset(m, 'x', big);
        memcpy(m + big, seed.p, n);
        for (int k = 0; k < 3; k++) {
            r                      = r * 1103515245 + 12345;
            m[big + (r >> 16) % n] = "<>/='\"- \0!?c"[(r >> 8) % 12];
        }
        if (!enc_sniff_html(str_n(m, n + big), str_n(m + big, n)) ||
            !enc_sniff_xml(str_n(m + big, n), S("")))
            CHECK(false);
        free(m);
    }
    fprintf(stderr, "sniffing: %d/%d\n", right, total);
    TEST_DONE();
}
