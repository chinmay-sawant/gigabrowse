#include "../test.h"

/**
 * Test the map, atoms, UTF-16 conversion, buffers, string trimming, vectors and arenas.
 * @return (int)
 */
int main(void) {
    Map m = {0};
    char k[32];
    for (intptr_t i = 1; i <= 5000; i++) {
        int n = snprintf(k, sizeof k, "k%ld", (long)i);
        map_set(&m, str_n(k, (size_t)n), (void*)i);
    }
    for (intptr_t i = 1; i <= 5000; i += 2) {
        int n = snprintf(k, sizeof k, "k%ld", (long)i);
        CHECK(map_del(&m, str_n(k, (size_t)n)));
    }
    bool ok = m.n == 2500;
    for (intptr_t i = 1; i <= 5000; i++) {
        int n = snprintf(k, sizeof k, "k%ld", (long)i);
        ok &= map_get(&m, str_n(k, (size_t)n)) == (i % 2 ? NULL : (void*)i);
    }
    CHECK(ok);
    map_free(&m);
    CHECK(ATOM("div") == atom_lower(S("DIV")) && ATOM("div") != ATOM("p"));
    CHECK_STR(atom_str(ATOM("div")), S("div"));
    Str s = S("a\xC3\xA9\xF0\x9F\x98\x80");
    u16 u[8];
    CHECK(utf8_to_utf16_len(s) == 4 && utf8_to_utf16(s, u) == 4 && u[2] == 0xD83D);
    Buf b = {0};
    utf16_to_utf8(u, 4, &b);
    CHECK_STR(buf_str(&b), s);
    b.n = 0;
    buf_printf(&b, "%d-%s", 7, "x");
    CHECK_STR(buf_str(&b), S("7-x"));
    buf_free(&b);
    const char *bad = "\xE2\x82", *p = bad;
    CHECK(utf8_next(&p, bad + 2) == CP_BAD && p == bad + 2);
    CHECK(str_cut(S("ab"), 9).n == 2 && str_cut(S("a\xC3\xA9"), 2).n == 1 &&
          !str_cut(S("\xC3\xA9"), 1).n);
    CHECK_STR(str_trim(S(" \n x y\t")), S("x y"));
    VEC(int) v = {0};
    for (int i = 0; i < 20; i++)
        vec_push(&v, i);
    vec_remove(&v, 0);
    vec_insert(&v, 3, 99);
    CHECK(v.n == 20 && v.p[3] == 99 && v.p[19] == 19);
    vec_free(&v);
    TEST_DONE();
}
