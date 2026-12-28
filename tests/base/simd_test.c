#include "simd.h"
#include "../test.h"
#include <sys/mman.h>
#include <unistd.h>

static u32 g_random = 1;

/**
 * Return the next number of a repeatable random sequence.
 * @return (u32)
 */
static u32 next_random(void) {
    g_random = g_random * 1664525u + 1013904223u;
    return g_random >> 8;
}

/**
 * Return the end of readable memory: the byte there belongs to nobody.
 * @return (char*)
 */
static char* memory_end(void) {
    const size_t page = (size_t)getpagesize();
    char* p           = mmap(NULL, 2 * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (p == MAP_FAILED || mprotect(p + page, page, PROT_NONE) != 0)
        panic("no memory");
    return p + page;
}

/**
 * Compare the operations on random lanes with what they mean for one lane.
 * @return (void)
 */
static void test_lanes(void) {
    bool lookup = true, lower = true, within = true, wide = true, narrow = true;
    for (int round = 0; round < 2000; round++) {
        u8 a[16], t[16], out[16];
        for (int i = 0; i < 16; i++) {
            a[i] = (u8)next_random();
            t[i] = (u8)next_random();
        }
        const U8x16 v = simd_load(a);
        simd_store(out, simd_lookup(simd_load(t), v & simd_all(15)));
        for (int i = 0; i < 16; i++)
            lookup &= out[i] == t[a[i] & 15];
        simd_store(out, simd_lower(v));
        for (int i = 0; i < 16; i++)
            lower &= out[i] == ch_lower(a[i]);
        simd_store(out, simd_within(v, t[0] / 2, t[0]));
        for (int i = 0; i < 16; i++)
            within &= out[i] == (a[i] >= t[0] / 2 && a[i] <= t[0] ? 255 : 0);
        const U16x8 low = simd_wide_low(v), high = simd_wide_high(v);
        for (int i = 0; i < 8; i++)
            wide &= low[i] == a[i] && high[i] == a[i + 8];
        simd_store(out, simd_narrow(low + 256, high));
        narrow &= !memcmp(out, a, 16);
    }
    CHECK(lookup);
    CHECK(lower);
    CHECK(within);
    CHECK(wide);
    CHECK(narrow);
}

/**
 * Compare the operations on numbers of 16 bits, and the packing of pixels, with the plain way.
 * @return (void)
 */
static void test_numbers(void) {
    bool high = true, minus = true, most = true, rgb = true;
    for (int round = 0; round < 4000; round++) {
        u16 a[8], b[8];
        u8 parts[3][16], bytes[16], signs[16];
        u32 px[17];
        for (int i = 0; i < 8; i++) {
            a[i] = (u16)(round & 1 ? next_random() : next_random() % 520);
            b[i] = (u16)next_random();
        }
        for (int i = 0; i < 48; i++)
            parts[i / 16][i % 16] = (u8)next_random();
        const U16x8 x = (U16x8)simd_load(a), y = (U16x8)simd_load(b);
        const U16x8 up = simd_mul_high(x, b[0]), less = simd_minus(x, y);
        simd_store(bytes, simd_narrow_most(x & 32767, y >> 4));
        const I16x8 down = simd_mul_high_signed((I16x8)x, (i16)b[1]);
        simd_store(signs, simd_narrow_clamp((I16x8)x, (I16x8)y));
        simd_store_rgb(px + 1, simd_load(parts[0]), simd_load(parts[1]), simd_load(parts[2]));
        for (int i = 0; i < 8; i++) {
            high &= up[i] == (u16)((u32)a[i] * b[0] >> 16);
            minus &= less[i] == (a[i] > b[i] ? a[i] - b[i] : 0);
            most &=
                signs[i] == CLAMP((i16)a[i], 0, 255) && signs[i + 8] == CLAMP((i16)b[i], 0, 255);
            high &= down[i] == (i16)(((i32)(i16)a[i] * (i16)b[1]) >> 16);
            most &= bytes[i] == MIN(a[i] & 32767, 255) && bytes[i + 8] == MIN(b[i] >> 4, 255);
        }
        for (int i = 0; i < 16; i++)
            rgb &= px[i + 1] ==
                   (0xFF000000u | (u32)parts[0][i] << 16 | (u32)parts[1][i] << 8 | parts[2][i]);
    }
    CHECK(high);
    CHECK(minus);
    CHECK(most);
    CHECK(rgb);
}

/**
 * Find the first of any set of marks.
 * @return (void)
 */
static void test_first(void) {
    bool first = true, any = true;
    for (u32 set = 0; set < 1u << 16; set++) {
        u8 marks[16];
        for (int i = 0; i < 16; i++)
            marks[i] = set >> i & 1 ? 255 : 0;
        first &= simd_first(simd_load(marks)) == (set ? (unsigned)__builtin_ctz(set) : 16);
        any &= simd_any(simd_load(marks)) == (set != 0);
    }
    CHECK(first);
    CHECK(any);
}

/**
 * Convert text with every length and place of a character that is not ASCII, up to the last byte of
 * a page of memory, and compare with the way of one character after the other.
 * @return (void)
 */
static void test_text(void) {
    char* end = memory_end();
    bool run = true, length = true, wide = true, back = true, latin = true;
    for (size_t n = 0; n <= 70; n++)
        for (size_t at = 0; at <= n; at++) {
            char* p = end - n;
            for (size_t i = 0; i < n; i++)
                p[i] = (char)(next_random() & 127);
            if (at < n)
                p[at] = (char)(128 | next_random());
            u16 units[80], *tight = (u16*)(void*)end;
            size_t count = 0;
            for (const char* q = p; q < end; count++)
                units[count] = (u16)utf8_next(&q, end);
            Buf plain = {0}, out = {0};
            for (size_t i = 0; i < n; i++)
                buf_put_cp(&plain, (u8)p[i]);
            run &= ascii_len(p, n) == at;
            length &= utf8_to_utf16_len(str_n(p, n)) == count;
            latin1_to_utf8((const u8*)p, n, &out);
            latin &= str_eq(buf_str(&out), buf_str(&plain));
            u16 got[80];
            wide &= utf8_to_utf16(str_n(p, n), got) == count && !memcmp(got, units, count * 2);
            plain.n = out.n = 0;
            for (size_t i = 0; i < count; i++)
                buf_put_cp(&plain, units[i]);
            memcpy(tight - count, units, count * 2);
            utf16_to_utf8(tight - count, count, &out);
            back &= str_eq(buf_str(&out), buf_str(&plain));
            buf_free(&plain);
            buf_free(&out);
        }
    CHECK(run);
    CHECK(length);
    CHECK(wide);
    CHECK(back);
    CHECK(latin);
}

/**
 * Run the tests.
 * @return (int)
 */
int main(void) {
    test_lanes();
    test_numbers();
    test_first();
    test_text();
    TEST_DONE();
}
