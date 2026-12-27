#include "image.h"
#include <stdio.h>
#include <stdlib.h>

typedef bool (*Decoder)(Str, Buf*, size_t);
typedef void (*Encoder)(Str, Buf*);
static int fails;
#define CHECK(c)                                                                                   \
    do {                                                                                           \
        if (!(c)) {                                                                                \
            printf("%s:%d: %s\n", __FILE__, __LINE__, #c);                                         \
            fails++;                                                                               \
        }                                                                                          \
    } while (0)

static u64 seed = 1;

/**
 * Return a pseudo-random 32-bit number (xorshift).
 * @return (u32)
 */
static u32 rnd(void) {
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return (u32)(seed >> 16);
}

/**
 * Run one codec from file to file; returns the exit status, 2 for bad arguments.
 * @param av (char**)
 * @return (int)
 */
static int cli(char** av) {
    static const struct {
        const char* name;
        Decoder dec;
        Encoder enc;
    } ops[] = {{"inflate", inflate_raw, 0},  {"zlib", inflate_zlib, 0}, {"gunzip", inflate_gzip, 0},
               {"brotli", brotli_decode, 0}, {"zstd", zstd_decode, 0},  {"deflate", 0, deflate_raw},
               {"dzlib", 0, deflate_zlib},   {"gzip", 0, deflate_gzip}};

    Buf in = {0}, out = {0};
    if (!file_read(av[2], &in))
        return 2;
    for (size_t i = 0; i < ARRAY_LEN(ops); i++)
        if (!strcmp(ops[i].name, av[1])) {
            bool ok = true;
            f64 t   = now_ms();
            if (ops[i].dec)
                ok = ops[i].dec(buf_str(&in), &out, (size_t)1 << 30);
            else
                ops[i].enc(buf_str(&in), &out);
            fprintf(stderr, "%s %zu -> %zu %.1f ms %s\n", av[1], in.n, out.n, now_ms() - t,
                    ok ? "ok" : "FAIL");
            file_write(av[3], buf_str(&out));
            return !ok;
        }
    return 2;
}

/**
 * Mixed content: runs, text-like tokens, noise, far repeats.
 * @param b (Buf*)
 * @param n (size_t)
 * @return (void)
 */
static void make_data(Buf* b, size_t n) {
    static const char* words[] = {"the ",    "browser ", "<div class=\"", "\">", "function(",
                                  "return ", "\n",       "0123456789"};
    b->n                       = 0;
    while (b->n < n)
        switch (rnd() % 5) {
        case 0: {
            char c = (char)rnd();
            for (u32 k = rnd() % 600; k--;)
                buf_putc(b, c);
            break;
        }
        case 1:
        case 2:
            for (u32 k = rnd() % 80; k--;)
                buf_puts(b, str_c(words[rnd() % 8]));
            break;
        case 3:
            for (u32 k = rnd() % 300; k--;)
                buf_putc(b, (char)rnd());
            break;
        default:
            if (b->n > 10) {
                size_t at = rnd() % b->n, k = rnd() % 2000;
                k = MIN(k, b->n - at);
                buf_reserve(b, k);
                memcpy(b->p + b->n, b->p + at, k);
                b->n += k;
            }
        }
    b->n = n;
}

/**
 * Check deflate, zlib and gzip on many sizes, with output limits and damaged ends.
 * @return (void)
 */
static void round_trips(void) {
    static const Decoder dec[]  = {inflate_raw, inflate_zlib, inflate_gzip};
    static const Encoder enc[]  = {deflate_raw, deflate_zlib, deflate_gzip};
    static const size_t sizes[] = {0,     1,     2,     3,     100,    32767,
                                   32768, 32769, 65535, 65536, 300000, 1500000};
    Buf in = {0}, z = {0}, out = {0};
    for (size_t s = 0; s < ARRAY_LEN(sizes); s++)
        for (int f = 0; f < 3; f++) {
            make_data(&in, sizes[s]);
            z.n   = 0;
            out.n = 0;
            enc[f](buf_str(&in), &z);
            buf_puts(&out, S("prefix"));
            CHECK(dec[f](buf_str(&z), &out, in.n));
            CHECK(out.n == in.n + 6 && (!in.n || !memcmp(out.p + 6, in.p, in.n)));
            if (in.n) {
                out.n = 0;
                CHECK(!dec[f](buf_str(&z), &out, in.n - 1));
                CHECK(out.n <= in.n - 1);
            }
            out.n = 0;
            CHECK(!dec[f](str_sub(buf_str(&z), 0, z.n - 1), &out, in.n));
            if (f) {
                z.p[z.n - 1] ^= 1;
                out.n = 0;
                CHECK(!dec[f](buf_str(&z), &out, in.n));
                CHECK(out.n == in.n);
            }
        }
    buf_free(&in);
    buf_free(&z);
    buf_free(&out);
}

#include "vectors.h"

/**
 * Decode stored brotli, zstd and gzip data and compare with the known output.
 * @return (void)
 */
static void vectors(void) {
    Buf out = {0};
    for (size_t i = 0; i < ARRAY_LEN(comp_vectors); i++) {
        const CompVector* v = &comp_vectors[i];
        Decoder d = v->kind == 'b' ? brotli_decode : v->kind == 'z' ? zstd_decode : inflate_gzip;
        out.n     = 0;
        bool ok   = d(str_n((const char*)v->data, v->n), &out, 1 << 24);
        u64 h     = str_hash(buf_str(&out));
        if (!ok || h != str_hash(str_n(v->expect, v->nexpect))) {
            printf("vector %zu (%c) failed\n", i, v->kind);
            fails++;
        }
    }
    buf_free(&out);
}

/**
 * Cut brotli streams short: what comes out is the beginning of the whole, and there is some of it.
 * @return (void)
 */
static void cut_streams(void) {
    Buf out = {0};
    for (size_t i = 0; i < ARRAY_LEN(comp_vectors); i++) {
        const CompVector* v = &comp_vectors[i];
        for (size_t n = 0; v->kind == 'b' && n < v->n; n += 1 + n / 8) {
            out.n   = 0;
            bool ok = brotli_decode(str_n((const char*)v->data, n), &out, 1 << 24);
            CHECK(!ok && out.n <= v->nexpect && !memcmp(out.p ? out.p : "", v->expect, out.n));
            CHECK(n < 1000 || out.n > 0);
        }
    }
    buf_free(&out);
}

/**
 * Decode damaged streams; must neither crash nor exceed the output limit.
 * @return (void)
 */
static void fuzz(void) {
    int rounds = getenv("FUZZ") ? atoi(getenv("FUZZ")) : 300;
    Buf m = {0}, out = {0}, src = {0}, z = {0};
    make_data(&src, 20000);
    deflate_gzip(buf_str(&src), &z);
    for (int i = 0; i < rounds; i++) {
        size_t k  = rnd() % (ARRAY_LEN(comp_vectors) + 1);
        char kind = 'g';
        m.n       = 0;
        if (k == ARRAY_LEN(comp_vectors))
            buf_puts(&m, buf_str(&z));
        else {
            kind = comp_vectors[k].kind;
            buf_put(&m, comp_vectors[k].data, comp_vectors[k].n);
        }
        if (!m.n)
            continue;
        for (u32 c = 1 + rnd() % 6; c--;) {
            size_t at = rnd() % (rnd() & 1 ? MIN(m.n, 64) : m.n);
            switch (rnd() % 4) {
            case 0:
                m.p[at] = (char)rnd();
                break;
            case 1:
                m.p[at] ^= (char)(1 << rnd() % 8);
                break;
            case 2:
                m.n = MAX(at, 1);
                break;
            default:
                m.p[at] = (char)(rnd() & 1 ? 0xFF : 0);
            }
        }
        char* x = xmalloc(m.n);
        memcpy(x, m.p, m.n);
        out.n      = 0;
        Decoder d  = kind == 'b'   ? brotli_decode
                     : kind == 'z' ? zstd_decode
                     : i & 1       ? inflate_gzip
                                   : inflate_raw;
        size_t cut = d == inflate_raw && m.n > 10 ? 10 : 0;
        d(str_n(x + cut, m.n - cut), &out, 1 << 20);
        CHECK(out.n <= 1 << 20);
        free(x);
    }
    buf_free(&m);
    buf_free(&out);
    buf_free(&src);
    buf_free(&z);
}

/**
 * Test the compression codecs, or act as a filter when given a codec and two files.
 * @param ac (int)
 * @param av (char**)
 * @return (int)
 */
int main(int ac, char** av) {
    if (ac == 4)
        return cli(av);
    if (getenv("SEED"))
        seed = strtoull(getenv("SEED"), NULL, 10) * 0x9E3779B97F4A7C15ull | 1;
    round_trips();
    vectors();
    cut_streams();
    fuzz();
    printf("image/compress: %s\n", fails ? "FAIL" : "ok");
    return fails != 0;
}
