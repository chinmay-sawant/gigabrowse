#include "../test.h"
#include "num.h"
#include <math.h>

static u64 rng = 0x9E3779B97F4A7C15;

/**
 * Return 64 pseudo-random bits (xorshift).
 * @return (u64)
 */
static u64 rnd(void) {
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return rng;
}

/**
 * Return the double with this bit pattern.
 * @param b (u64)
 * @return (f64)
 */
static f64 from_bits(u64 b) {
    f64 v;
    memcpy(&v, &b, 8);
    return v;
}

/**
 * Return the bit pattern of a double.
 * @param v (f64)
 * @return (u64)
 */
static u64 to_bits(f64 v) {
    u64 b;
    memcpy(&b, &v, 8);
    return b;
}

static char out[NUM_BUF];
static size_t used;

#define STR10(v, want) CHECK_STR(str_n(out, (size_t)num_to_str(v, 10, out)), S(want))
#define RADIX(v, r, want) CHECK_STR(str_n(out, (size_t)num_to_str(v, r, out)), S(want))
#define FIXED(v, d, want) CHECK_STR(str_n(out, (size_t)num_to_fixed(v, d, out)), S(want))
#define EXPO(v, d, want) CHECK_STR(str_n(out, (size_t)num_to_exponential(v, d, out)), S(want))
#define PREC(v, d, want) CHECK_STR(str_n(out, (size_t)num_to_precision(v, d, out)), S(want))
#define PARSE(s, want, len)                                                                        \
    CHECK(to_bits(num_parse(s, sizeof(s) - 1, true, &used)) == to_bits(want) && used == (len))

/**
 * Check known results of printing numbers, with rounding cases and radixes.
 * @return (void)
 */
static void known_output(void) {
    STR10(0.0, "0");
    STR10(-0.0, "0");
    STR10(NAN, "NaN");
    STR10(-INFINITY, "-Infinity");
    STR10(1e21, "1e+21");
    STR10(123456789012345680000.0, "123456789012345680000");
    STR10(1e-6, "0.000001");
    STR10(1e-7, "1e-7");
    STR10(-1.5e-9, "-1.5e-9");
    STR10(5e-324, "5e-324");
    STR10(1e-323, "1e-323");
    STR10(1.7976931348623157e308, "1.7976931348623157e+308");
    STR10(2.2250738585072014e-308, "2.2250738585072014e-308");
    STR10(0.1 + 0.2, "0.30000000000000004");
    STR10(4.35, "4.35");
    STR10(9007199254740993.0, "9007199254740992");
    STR10(9007199254740991.0, "9007199254740991");
    STR10(-42.0, "-42");
    STR10(1.2e21, "1.2e+21");
    STR10(100.25, "100.25");
    STR10(2e-44, "2e-44");
    STR10(9.5367431640625e-7, "9.5367431640625e-7");
    STR10(5.764607523034235e39, "5.764607523034235e+39");
    STR10(1.0 / 3, "0.3333333333333333");
    RADIX(255.0, 16, "ff");
    RADIX(-255.5, 16, "-ff.8");
    RADIX(0.5, 2, "0.1");
    RADIX(0.1, 2, "0.0001100110011001100110011001100110011001100110011001101");
    RADIX(0.1, 3, "0.0022002200220022002200220022002201");
    RADIX(35.0, 36, "z");
    RADIX(1e21, 16, "3635c9adc5dea00000");
    RADIX(NAN, 2, "NaN");
    RADIX(1e21, 7, "5135235413265003022600000");
    RADIX(M_PI, 36, "3.53i5ab8p5f");
    RADIX(1e-7, 36, "0.000061oezo085tl");
    RADIX(4275289653093291000.0, 21, "16e4936ggjai000");
    RADIX(0x1p57, 3, "221220221212112102120020110012020000");
    FIXED(1.005, 2, "1.00");
    FIXED(1.45, 1, "1.4");
    FIXED(-1.5, 0, "-2");
    FIXED(2.5, 0, "3");
    FIXED(0.5, 0, "1");
    FIXED(0.0000001, 2, "0.00");
    FIXED(-0.0000001, 2, "-0.00");
    FIXED(0.0, 2, "0.00");
    FIXED(1e21, 2, "1e+21");
    FIXED(123.456, 0, "123");
    FIXED(1000000000000000128.0, 1, "1000000000000000128.0");
    FIXED(0.1, 20, "0.10000000000000000555");
    FIXED(999.9999, 2, "1000.00");
    FIXED(0.99, 0, "1");
    FIXED(0.000001, 7, "0.0000010");
    FIXED(0.0, 25, "0.0000000000000000000000000");
    FIXED(6e-26, 25, "0.0000000000000000000000001");
    FIXED(4e-26, 25, "0.0000000000000000000000000");
    FIXED(5e-324, 100,
          "0."
          "0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"
          "000000000000");
    EXPO(123456.0, 2, "1.23e+5");
    EXPO(123456.0, -1, "1.23456e+5");
    EXPO(0.0, -1, "0e+0");
    EXPO(0.0, 2, "0.00e+0");
    EXPO(0.00015, 0, "1e-4");
    EXPO(9.99, 1, "1.0e+1");
    EXPO(25.0, 0, "3e+1");
    EXPO(12345.0, 3, "1.235e+4");
    EXPO(-1.0, 3, "-1.000e+0");
    EXPO(INFINITY, 3, "Infinity");
    PREC(123.456, 4, "123.5");
    PREC(0.000001, 2, "0.0000010");
    PREC(1e-7, 2, "1.0e-7");
    PREC(123456.0, 2, "1.2e+5");
    PREC(1.25, 2, "1.3");
    PREC(1.35, 2, "1.4");
    PREC(99.99, 3, "100");
    PREC(1e21, 22, "1000000000000000000000");
    PREC(0.0, 3, "0.00");
    PREC(0.0, 1, "0");
    PREC(35.0, 1, "4e+1");
    PREC(-1.5, 1, "-2");
}

/**
 * Check known results of parsing, in radix 10 and others.
 * @return (void)
 */
static void known_input(void) {
    PARSE("1", 1.0, 1);
    PARSE("1.", 1.0, 2);
    PARSE(".5", .5, 2);
    PARSE(".", 0.0, 0);
    PARSE("", 0.0, 0);
    PARSE("-", 0.0, 0);
    PARSE("-0", -0.0, 2);
    PARSE("+7x", 7.0, 2);
    PARSE("1e", 1.0, 1);
    PARSE("1e+", 1.0, 1);
    PARSE("1e5", 1e5, 3);
    PARSE("1.5E-3z", 1.5e-3, 6);
    PARSE("1..2", 1.0, 2);
    PARSE("e5", 0.0, 0);
    PARSE(".e5", 0.0, 0);
    PARSE("-Infinityx", -INFINITY, 9);
    PARSE("Infinit", 0.0, 0);
    PARSE("1e400", INFINITY, 5);
    PARSE("1e-400", 0.0, 6);
    PARSE("0e99999999999999999999", 0.0, 22);
    PARSE("1e99999999999999999999", INFINITY, 22);
    PARSE("1e-99999999999999999999", 0.0, 23);
    PARSE("179769313486231580793728971405304e276", INFINITY, 37);
    PARSE("179769313486231580793728971405301e276", 1.7976931348623157e308, 37);
    PARSE("1.7976931348623158e308", 1.7976931348623157e308, 22);
    PARSE("1.7976931348623159e308", INFINITY, 22);
    PARSE("2.4703282292062327e-324", 0.0, 23);
    PARSE("2.4703282292062328e-324", 5e-324, 23);
    PARSE("9007199254740993", 9007199254740992.0, 16);
    PARSE("9007199254740993.00000000000000000000000001", 9007199254740994.0, 43);
    CHECK(num_parse("Infinity", 8, false, &used) == 0 && used == 0);
    CHECK(num_parse_radix("ff", 2, 16, &used) == 255 && used == 2);
    CHECK(num_parse_radix("129", 3, 8, &used) == 10 && used == 2);
    CHECK(num_parse_radix("zZ", 2, 36, &used) == 1295 && used == 2);
    CHECK(num_parse_radix("", 0, 16, &used) == 0 && used == 0);
    CHECK(num_parse_radix("20000000000001", 14, 16, &used) == 0x1p53 &&
          num_parse_radix("20000000000003", 14, 16, &used) == 0x1p53 + 4);
    CHECK(num_parse_radix("200000000000010000000001", 24, 16, &used) == ldexp(0x1p53 + 2, 40));
    CHECK(num_parse_radix("200000000000010000000000", 24, 16, &used) == ldexp(0x1p53, 40));
    char big[400];
    memset(big, 'f', sizeof big);
    CHECK(num_parse_radix(big, 257, 16, &used) == INFINITY && used == 257 &&
          num_parse_radix(big, 256, 16, &used) == INFINITY);
    memset(big + 13, '0', 243);
    CHECK(num_parse_radix(big, 256, 16, &used) == ldexp(0xfffffffffffffp0, 972));
}

/**
 * Shortest: no shorter %e form round-trips and, among equal lengths, ours is what printf rounds to.
 * @param v (f64)
 * @return (bool)
 */
static bool check_shortest(f64 v) {
    char ref[64];
    int n = num_to_str(v, 10, out);
    if (to_bits(num_parse(out, (size_t)n, true, &used)) != to_bits(v) || used != (size_t)n)
        return false;
    char mine[40], theirs[40];
    n          = num_to_exponential(v, -1, out);
    int digits = 0;
    for (int i = 0; i < n && out[i] != 'e'; i++)
        digits += ch_digit(out[i]);
    out[n] = 0;
    if (strtod(out, NULL) != v)
        return false;
    snprintf(mine, sizeof mine, "%.*e", digits - 1, strtod(out, NULL));
    if (digits > 1) {
        snprintf(ref, sizeof ref, "%.*e", digits - 2, v);
        if (strtod(ref, NULL) == v)
            return false;
    }
    snprintf(theirs, sizeof theirs, "%.*e", digits - 1, v);
    long double a = strtold(out, NULL), b = strtold(theirs, NULL);
    return a == b || strtod(theirs, NULL) != v || strcmp(mine, theirs) == 0;
}

/**
 * Tell whether printf with as many digits as the shortest form gives the same ones.
 * @param v (f64)
 * @return (bool)
 */
static bool check_same_digits(f64 v) {
    char ref[64];
    int n = num_to_exponential(v, -1, out), digits = 0;
    out[n] = 0;
    for (int i = 0; i < n && out[i] != 'e'; i++)
        digits += ch_digit(out[i]);
    snprintf(ref, sizeof ref, "%.*e", digits - 1, v);
    if (strtod(ref, NULL) != v)
        return true;
    char* e = strchr(ref, 'e');
    return !strncmp(ref, out, (size_t)(e - ref)) && atoi(e + 1) == atoi(strchr(out, 'e') + 1);
}

/**
 * Tell whether num_parse() consumes all of s and agrees with strtod().
 * @param s (const char*)
 * @return (bool)
 */
static bool check_parse(const char* s) {
    size_t n = strlen(s);
    f64 a    = num_parse(s, n, false, &used);
    bool ok  = to_bits(a) == to_bits(strtod(s, NULL)) && used == n;
    if (!ok)
        fprintf(stderr, "parse mismatch: %.60s...\n", s);
    return ok;
}

/**
 * Arbitrary bytes in exact-size heap blocks: never reads past n, and `used` re-parses to the same
 * value.
 * @param iters (long)
 * @return (void)
 */
static void fuzz(long iters) {
    static const char HOT[] = "0123456789..eE+-Infinity0000000099999999";
    int bad                 = 0;
    for (long i = 0; i < iters; i++) {
        size_t n = rnd() % (i % 100 ? 30 : 2000), u2;
        char* p  = xmalloc(n + !n);
        for (size_t j = 0; j < n; j++)
            p[j] = rnd() % 30 ? HOT[rnd() % (sizeof HOT - 1)] : (char)rnd();
        f64 a = num_parse(p, n, i & 1, &used), b = num_parse(p, used, i & 1, &u2);
        bad += used > n || u2 != used || to_bits(a) != to_bits(b);
        num_parse_radix(p, n, 2 + (int)(rnd() % 35), &used);
        bad += used > n;
        free(p);
    }
    CHECK(bad == 0);
}

/**
 * Check shortest output at both ends of every binade and for random numbers.
 * @param iters (long) - number of random rounds
 * @return (void)
 */
static void shortest(long iters) {
    int bad = 0;
    for (int e = 0; e < 2047; e++)
        for (int d = -2; d <= 2; d++) {
            u64 b = ((u64)e << 52) + (u64)d;
            f64 v = from_bits(b);
            if (b == 0 || b >> 52 >= 2047)
                continue;
            bad += !check_shortest(v) || !check_same_digits(v);
        }
    CHECK(bad == 0);
    for (long i = 0; i < iters; i++) {
        f64 v = from_bits(rnd() >> 1);
        if (!isfinite(v) || v == 0)
            continue;
        bad += !check_shortest(v) || !check_same_digits(v);
        f64 w = (f64)(rnd() % 100000000) / 1e4 * (i & 1 ? 1 : 1e-3);
        if (w)
            bad += !check_shortest(w) || !check_same_digits(w);
    }
    CHECK(bad == 0);
}

/**
 * Check num_parse() at the midpoint of two adjacent doubles, just above it and just below it.
 * @param v (f64)
 * @param nx (f64) - the next larger double
 * @return (int) number of failures
 */
static int check_midpoint(f64 v, f64 nx) {
    char da[1200], db[1200];
    int la = snprintf(da, sizeof da, "%.1080f", v), lb = snprintf(db, sizeof db, "%.1080f", nx);
    if (la > 1190 || lb > 1190 || la != lb)
        return 0;
    int carry = 0;
    for (int j = la; j--;)
        if (da[j] != '.') {
            int t = da[j] - '0' + db[j] - '0' + carry;
            carry = t / 10;
            da[j] = (char)('0' + t % 10);
        }
    int rem = carry;
    for (int j = 0; j < la; j++)
        if (da[j] != '.') {
            int t = rem * 10 + da[j] - '0';
            da[j] = (char)('0' + t / 2);
            rem   = t & 1;
        }
    int bad = !check_parse(da);
    strcat(da, "0001");
    bad += !check_parse(da);
    da[la - 1] = 0;
    while (la > 2 && da[la - 2] == '0')
        da[--la - 1] = 0;
    if (ch_digit(da[la - 2]) && da[la - 2] != '0') {
        da[la - 2]--;
        strcat(da, "9999");
        bad += !check_parse(da);
    }
    return bad;
}

/**
 * Check parsing of random decimals and of exact halfway points against strtod().
 * @param iters (long) - number of random rounds
 * @return (void)
 */
static void parsing(long iters) {
    char s[100];
    int bad = 0;
    for (long i = 0; i < iters; i++) {
        int k = 0, nd = 1 + (int)(rnd() % (i % 16 ? 22 : 60)), dot = (int)(rnd() % 30);
        for (int j = 0; j < nd; j++) {
            if (j == dot)
                s[k++] = '.';
            s[k++] = (char)('0' + rnd() % 10);
        }
        snprintf(s + k, 20, "e%d", (int)(rnd() % 700) - 370);
        bad += !check_parse(s);
        if (i % 16 == 0) {
            u64 b = rnd() >> 1;
            if (i % 64 == 0)
                b >>= 11;
            f64 v = from_bits(b), nx = from_bits(b + 1);
            if (isfinite(v) && isfinite(nx) && v != 0)
                bad += check_midpoint(v, nx);
        }
    }
    CHECK(bad == 0);
}

/**
 * Check fixed, exponential and precision output of random numbers against printf.
 * @param iters (long) - number of random rounds
 * @return (void)
 */
static void fixed_digits(long iters) {
    int bad = 0;
    for (long i = 0; i < iters / 4; i++) {
        f64 v = i % 3 ? from_bits(rnd() >> 1) : (f64)(i64)rnd() / 0x1p53;
        if (!isfinite(v))
            continue;
        int d = (int)(rnd() % 101);
        char ref[1500];
        if (i % 3 == 0) {
            d     = 54 + d % 47;
            int n = snprintf(ref, sizeof ref, "%.*f", d, v);
            bad += !str_eq(str_n(ref, (size_t)n), str_n(out, (size_t)num_to_fixed(v, d, out)));
        }
        snprintf(ref, sizeof ref, "%.*e", d, v);
        out[num_to_exponential(v, d, out)] = 0;
        char *e = strchr(ref, 'e'), *f = strchr(out, 'e');
        char full[1200];
        snprintf(full, sizeof full, "%.800e", v);
        bool tie = full[d + 2] == '5' && strspn(full + d + 3, "0") == (size_t)(799 - d);
        if (!tie)
            bad += e - ref != f - out || strncmp(ref, out, (size_t)(e - ref)) ||
                   atoi(e + 1) != atoi(f + 1);
        out[num_to_precision(v, d + 1, out)] = 0;
        bad += strtod(out, NULL) != strtod(ref, NULL) && !tie;
        for (int r = 2; r <= 36; r += 1 + (int)(rnd() % 9))
            if (num_to_str(v, r, out) >= NUM_BUF)
                bad++;
    }
    CHECK(bad == 0);
}

/**
 * Check that power-of-two radixes round-trip exactly, and radix 10 against strtod().
 * @param iters (long) - number of random rounds
 * @return (void)
 */
static void radixes(long iters) {
    char s[100];
    int bad = 0;
    for (long i = 0; i < iters / 4; i++) {
        f64 v = from_bits(rnd() >> 1);
        if (!isfinite(v) || v < 1 || v != floor(v)) {
            v = floor((f64)(rnd() >> (rnd() % 63)));
        }
        for (int r = 2; r <= 32; r *= 2) {
            int n = num_to_str(v, r, out);
            bad += num_parse_radix(out, (size_t)n, r, &used) != v || used != (size_t)n;
        }
        int n =
            snprintf(s, sizeof s, "%llu%llu", (unsigned long long)rnd(), (unsigned long long)rnd());
        bad += num_parse_radix(s, (size_t)n, 10, &used) != strtod(s, NULL);
    }
    CHECK(bad == 0);
}

/**
 * Test number printing and parsing against libc; an argument sets the number of rounds.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    known_output();
    known_input();
    fuzz(100000);
    long iters = argc > 1 ? atol(argv[1]) : 300000;
    if (to_bits(strtod("3.839223843572815e-239", NULL)) == 0x0e6fffffffffffff)
        shortest(iters);
    else
        printf("shortest: skipped, strtod of this system (Wine?) is off by one bit\n");
    parsing(iters);
    fixed_digits(iters);
    radixes(iters);
    TEST_DONE();
}
