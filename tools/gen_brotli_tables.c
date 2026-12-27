#include "genlib.h"

enum { DICT = 122784, TRANSFORMS = 121 };

static Buf out;

/**
 * Panic unless the bytes have the expected length and CRC-32.
 * @param what (const char*)
 * @param bytes (Str)
 * @param n (size_t)
 * @param crc (u32)
 * @return (void)
 */
static void check(const char* what, Str bytes, size_t n, u32 crc) {
    if (bytes.n != n || gen_crc32(bytes.p, bytes.n) != crc)
        panic("%s: wrong length (%zu) or checksum", what, bytes.n);
}

/**
 * Return the text from the last occurrence of from up to the last one of to.
 * @param s (Str)
 * @param from (const char*)
 * @param to (const char*)
 * @return (Str)
 */
static Str between_last(Str s, const char* from, const char* to) {
    ptrdiff_t a = gen_rfind(s, str_c(from)), b = gen_rfind(s, str_c(to));
    if (a < 0 || b < a)
        panic("not found: %s", from);
    return str_sub(s, (size_t)a, (size_t)b);
}

/**
 * Collect the static dictionary bytes from the hexadecimal lines of Appendix A.
 * @param appendix (Str)
 * @return (Str)
 */
static Str dictionary(Str appendix) {
    Buf hex = {0}, b = {0};
    Str line;
    for (Split sp = gen_split(appendix); gen_line(&sp, &line);) {
        if (!str_starts(line, S("      ")) || line.n < 7)
            continue;
        bool all = true;
        for (size_t i = 6; i < line.n; i++)
            all &= ch_digit(line.p[i]) || (line.p[i] >= 'a' && line.p[i] <= 'f');
        if (all)
            buf_puts(&hex, str_sub(line, 6, line.n));
    }
    for (size_t i = 0; i + 1 < hex.n; i += 2)
        buf_putc(&b, (char)gen_hex(str_n(hex.p + i, 2)));
    return buf_str(&b);
}

/**
 * Write a byte array definition with this many numbers a line.
 * @param name (const char*)
 * @param v (Str)
 * @param per (int)
 * @return (void)
 */
static void put_bytes(const char* name, Str v, int per) {
    buf_printf(&out, "const u8 %s[%zu] = {\n", name, v.n);
    gen_put_ints(&out, (const u8*)v.p, v.n, per, true);
    buf_puts(&out, S("};\n"));
}

/**
 * Append the quoted string of the transform table at *p, unescaped; false when there is none.
 * @param p (const char**)
 * @param e (const char*)
 * @param to (Buf*)
 * @return (bool)
 */
static bool quoted(const char** p, const char* e, Buf* to) {
    if (*p == e || **p != '"')
        return false;
    for (const char* q = *p + 1; q < e; q++) {
        if (*q == '"') {
            *p = q + 1;
            return true;
        }
        if (*q != '\\') {
            buf_putc(to, *q);
            continue;
        }
        if (++q == e)
            return false;
        if (*q == 'x' && e - q > 2) {
            buf_putc(to, (char)gen_hex(str_n(q + 1, 2)));
            q += 2;
        } else
            buf_putc(to, *q == 'n' ? '\n' : *q == 't' ? '\t' : *q == 'r' ? '\r' : *q);
    }
    return false;
}

/**
 * Skip spaces; false when there is none.
 * @param p (const char**)
 * @param e (const char*)
 * @return (bool)
 */
static bool spaces(const char** p, const char* e) {
    const char* s = *p;
    while (*p < e && **p == ' ')
        ++*p;
    return *p > s;
}

/**
 * Take the letters, digits and underscores at *p; may be empty.
 * @param p (const char**)
 * @param e (const char*)
 * @return (Str)
 */
static Str word(const char** p, const char* e) {
    const char* s = *p;
    while (*p < e && gen_word_ch(**p))
        ++*p;
    return str_n(s, (size_t)(*p - s));
}

/**
 * Return the BrotliTransform type number for its name in Appendix B; panics when unknown.
 * @param name (Str)
 * @return (int)
 */
static int transform_type(Str name) {
    static const char* const first[] = {"Identity", "FermentFirst", "FermentAll"};
    for (int i = 0; i < 3; i++)
        if (str_eq(name, str_c(first[i])))
            return i;
    int digit = name.n ? name.p[name.n - 1] - '0' : 0;
    if (digit >= 1 && digit <= 9 && str_starts(name, S("OmitFirst")) && name.n == 10)
        return 2 + digit;
    if (digit >= 1 && digit <= 9 && str_starts(name, S("OmitLast")) && name.n == 9)
        return 11 + digit;
    panic("unknown transform " STR_FMT, STR_ARG(name));
}

/**
 * Write a C string literal, unprintable bytes as octal escapes.
 * @param s (Str)
 * @return (void)
 */
static void put_literal(Str s) {
    buf_putc(&out, '"');
    for (size_t i = 0; i < s.n; i++) {
        u8 c = (u8)s.p[i];
        if (c >= 32 && c < 127 && c != '"' && c != '\\')
            buf_putc(&out, (char)c);
        else
            buf_printf(&out, "\\%03o", c);
    }
    buf_putc(&out, '"');
}

/**
 * Write the rows of the transform table of Appendix B and verify them by checksum.
 * @param appendix (Str)
 * @return (void)
 */
static void transforms(Str appendix) {
    Buf blob = {0};
    Str line;
    int n = 0;
    for (Split sp = gen_split(appendix); gen_line(&sp, &line);) {
        const char *p = line.p, *e = p + line.n;
        Buf pre = {0}, suf = {0};
        if (!spaces(&p, e))
            continue;
        Str num = word(&p, e);
        if (!num.n || !ch_digit(num.p[0]) || !spaces(&p, e) || !quoted(&p, e, &pre) ||
            !spaces(&p, e))
            continue;
        Str type = word(&p, e);
        if (!type.n || !spaces(&p, e) || !quoted(&p, e, &suf) || p != e)
            continue;
        if (gen_int(num) != n++)
            panic("transforms out of order at " STR_FMT, STR_ARG(num));
        int t = transform_type(type);
        buf_puts(&blob, buf_str(&pre));
        buf_putc(&blob, 0);
        buf_putc(&blob, (char)t);
        buf_puts(&blob, buf_str(&suf));
        buf_putc(&blob, 0);
        buf_putc(&out, '{');
        put_literal(buf_str(&pre));
        buf_puts(&out, S(", "));
        put_literal(buf_str(&suf));
        buf_printf(&out, ", %zu, %zu, %d},\n", pre.n, suf.n, t);
    }
    if (n != TRANSFORMS)
        panic("%d transforms", n);
    check("transforms", buf_str(&blob), 648, 0x3D965F81);
}

/**
 * Generate src/image/brotli_tables.c from the text of RFC 7932.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    if (argc != 3) {
        fprintf(stderr, "usage: gen_brotli_tables rfc7932.txt OUT.c\n");
        return 2;
    }
    Str rfc  = gen_read_rfc(argv[1], S("Alakuijala & Szabadka"), S("RFC 7932  "));
    Str dict = dictionary(
        between_last(rfc, "Appendix A.  Static Dictionary Data", "Appendix B.  List of Word"));
    check("dictionary", dict, DICT, 0x5136CB04);
    buf_puts(&out, S("/* Generated by tools/gen_brotli_tables.c from RFC 7932. Do not edit. "
                     "*/\n#include \"brotli_tables.h\"\n"));

    static const struct {
        const char *def, *name;
        u32 crc;
    } luts[] = {{"Lut0 :=", "brotli_lut0", 0x8E91EFB7},
                {"Lut1 :=", "brotli_lut1", 0xD01A32F4},
                {"Lut2 :=", "brotli_lut2", 0x0DD7A0D6}};

    for (size_t i = 0; i < ARRAY_LEN(luts); i++) {
        i64 v[256];
        u8 b[256];
        int n = gen_find_ints(gen_after(rfc, luts[i].def, 0), false, 256, v);
        for (int k = 0; k < n; k++)
            b[k] = (u8)v[k];
        check(luts[i].name, str_n((char*)b, (size_t)n), 256, luts[i].crc);
        put_bytes(luts[i].name, str_n((char*)b, 256), 32);
    }
    buf_printf(&out, "const BrotliTransform brotli_transforms[%d] = {\n", TRANSFORMS);
    transforms(between_last(rfc, "Appendix B.  List of Word", "Appendix C.  Computing"));
    buf_puts(&out, S("};\n"));
    put_bytes("brotli_dict", dict, 40);
    gen_write(argv[2], buf_str(&out));
    return 0;
}
