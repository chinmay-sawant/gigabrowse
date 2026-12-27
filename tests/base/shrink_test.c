#include "../scratch.h"
#include "../shrink.h"
#include "../test.h"

/**
 * Fail in three ways: end at "boom", give a wrong answer where a line "a" is before a line "b", and
 * end in another place at an input without a line feed.
 * @param in (Str)
 * @return (bool)
 */
static bool faulty(Str in) {
    if (str_find(in, S("boom")) >= 0)
        panic("boom");
    if (str_find_ch(in, '\n') < 0 && in.n > 40)
        panic("another place");
    ptrdiff_t a = str_find(in, S("\na\n"));
    return a < 0 || str_find(str_sub(in, (size_t)a, in.n), S("\nb\n")) < 0;
}

/**
 * Cut down lines of noise around a text.
 * @param middle (const char*)
 * @param want (Str)
 * @param harm (bool) it does some
 * @return (void)
 */
static void cut(const char* middle, Str want, bool harm) {
    ScratchPath dir;
    char log[1024];
    Buf b = {0};
    CHECK(scratch_new(dir, "shrink"));
    snprintf(log, sizeof log, "%s/log", dir);
    for (int i = 0; i < 400; i++) {
        if (i == 200)
            buf_puts(&b, str_c(middle));
        buf_printf(&b, "line %d of no meaning\n", i);
    }
    const size_t was = b.n;
    CHECK(shrink_input(faulty, &b, "x/shrink_test", log) == harm);
    if (harm)
        CHECK_STR(buf_str(&b), want);
    else
        CHECK(b.n == was);
    buf_free(&b);
    scratch_free(dir);
}

/**
 * Cut down one input of each kind.
 * @return (int)
 */
int main(void) {
    cut("so boom here\n", S("boom"), true);
    cut("\na\nmore\nb\n", S("\na\nb\n"), true);
    cut("", S(""), false);
    TEST_DONE();
}
