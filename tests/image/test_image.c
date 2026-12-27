#include "image.h"
#include "../../src/image/checksum.h"
#include "../../src/image/imgutil.h"
#include "blank.h"
#include <stdio.h>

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
 * Return the pixel at (x, y).
 * @param s (const Surface*)
 * @param x (int)
 * @param y (int)
 * @return (u32)
 */
static u32 at(const Surface* s, int x, int y) {
    return s->px[(size_t)y * (size_t)s->stride + (size_t)x];
}

/**
 * Return a color channel multiplied by an alpha, both 0 to 255, rounded.
 * @param v (u32)
 * @param a (u32)
 * @return (u32)
 */
static u32 premul(u32 v, u32 a) { return (v * a + 127) / 255; }

/**
 * Decode an image file; NULL when it cannot be read or decoded.
 * @param path (const char*)
 * @return (Image*)
 */
static Image* load(const char* path) {
    Buf b = {0};
    if (!file_read(path, &b)) {
        printf("cannot read %s\n", path);
        return NULL;
    }
    Image* im = image_decode(buf_str(&b));
    buf_free(&b);
    return im;
}

typedef struct Ref {
    int w, h, ch, maxv;
    size_t at;
} Ref;

/**
 * Read the header of a P5, P6 or P7 file.
 * @param r (Buf*) the file; a zero is appended
 * @return (Ref)
 */
static Ref ref_header(Buf* r) {
    Ref f = {.maxv = 255, .ch = r->p[1] == '5' ? 1 : 3, .at = 2};
    buf_putc(r, 0);
    if (r->p[1] == '7') {
        f.w  = atoi(strstr(r->p, "WIDTH ") + 6);
        f.h  = atoi(strstr(r->p, "HEIGHT ") + 7);
        f.ch = atoi(strstr(r->p, "DEPTH ") + 6);
        f.at = (size_t)(strstr(r->p, "ENDHDR\n") + 7 - r->p);
        return f;
    }
    int* v[3] = {&f.w, &f.h, &f.maxv};
    size_t i  = f.at;
    for (int k = 0; k < 3; k++) {
        while (ch_ws(r->p[i]) || r->p[i] == '#')
            if (r->p[i++] == '#')
                while (r->p[i++] != '\n') {
                }
        *v[k] = atoi(r->p + i);
        while (ch_digit(r->p[i]))
            i++;
    }
    f.at = i + 1;
    return f;
}

/**
 * Print how far a decoded frame is from a PNM or PAM reference; returns the exit status.
 * @param ac (int)
 * @param av (char**) program, command, image, reference and optionally the frame
 * @return (int) 0 equal, 1 different, 2 unusable reference
 */
static int compare(int ac, char** av) {
    Image* im = load(av[2]);
    Buf r     = {0};
    if (!file_read(av[3], &r) || r.n < 10) {
        printf("no reference\n");
        return 2;
    }
    if (!im) {
        printf("DECODE FAILED\n");
        return 1;
    }
    int f   = ac > 4 ? atoi(av[4]) : 0;
    Ref ref = ref_header(&r);
    int w = ref.w, h = ref.h, ch = ref.ch;
    if (ref.maxv != 255 || f >= im->nframes) {
        printf("bad reference or frame\n");
        return 2;
    }
    const Surface* s = im->frames[f].s;
    if (w != s->w || h != s->h) {
        printf("SIZE %dx%d, reference %dx%d\n", s->w, s->h, w, h);
        return 1;
    }
    const u8* q = (const u8*)r.p + ref.at;
    int worst = 0, wx = 0, wy = 0;
    f64 sum = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++, q += ch) {
            u32 p = at(s, x, y), a = ch == 4 ? q[3] : ch == 2 ? q[1] : 255;
            int c[4] = {(int)premul(q[0], a), (int)premul(q[ch > 2 ? 1 : 0], a),
                        (int)premul(q[ch > 2 ? 2 : 0], a), (int)a};
            for (int k = 0; k < 4; k++) {
                int d = abs((int)(p >> (k == 3 ? 24 : 16 - 8 * k) & 255) - c[k]);
                sum += d;
                if (d > worst) {
                    worst = d;
                    wx    = x;
                    wy    = y;
                }
            }
        }
    printf("max %d mean %.4f (at %d,%d)\n", worst, sum / (4.0 * w * h), wx, wy);
    image_free(im);
    buf_free(&r);
    return worst > (getenv("TOL") ? atoi(getenv("TOL")) : 1);
}

/**
 * Print type, size, frames, loops, orientation and decoding time of image files.
 * @param ac (int)
 * @param av (char**)
 * @return (int)
 */
static int info(int ac, char** av) {
    for (int i = 2; i < ac; i++) {
        Buf b = {0};
        int w = 0, h = 0;
        file_read(av[i], &b);
        f64 t         = now_ms();
        Image* im     = image_decode(buf_str(&b));
        t             = now_ms() - t;
        bool sz       = image_size(buf_str(&b), &w, &h);
        const char* m = image_sniff(buf_str(&b));
        printf("%s: %s ", av[i], m ? m : "?");
        if (!im) {
            printf("undecodable\n");
            continue;
        }
        printf("%dx%d frames=%d loops=%d orient=%d %.1fms%s", im->w, im->h, im->nframes, im->loops,
               im->orientation, t, sz && w == im->w && h == im->h ? "" : " SIZE MISMATCH");
        for (int k = 0; k < MIN(im->nframes, 8) && im->nframes > 1; k++)
            printf(" %g", im->frames[k].delay_ms);
        printf("\n");
        image_free(im);
        buf_free(&b);
    }
    return 0;
}

/**
 * Write the first frame of an image as PNG or JPEG; returns the exit status.
 * @param ac (int)
 * @param av (char**)
 * @return (int)
 */
static int reencode(int ac, char** av) {
    Image* im = load(av[2]);
    Buf out   = {0};
    if (!im)
        return 1;
    bool ok = av[1][0] == 'p' ? png_encode(im->frames[0].s, &out)
                              : jpeg_encode(im->frames[0].s, ac > 4 ? atoi(av[4]) : 85, &out);
    return !(ok && file_write(av[3], buf_str(&out)));
}

/**
 * Return the largest channel difference of two surfaces, 999 for different sizes.
 * @param a (const Surface*)
 * @param b (const Surface*)
 * @return (int)
 */
static int max_diff(const Surface* a, const Surface* b) {
    int m = 0;
    if (a->w != b->w || a->h != b->h)
        return 999;
    for (int y = 0; y < a->h; y++)
        for (int x = 0; x < a->w; x++)
            for (int s = 0; s < 32; s += 8)
                m = MAX(m, abs((int)(at(a, x, y) >> s & 255) - (int)(at(b, x, y) >> s & 255)));
    return m;
}

/**
 * Return a generated picture: kind 0 smooth, 1 with alpha, 2 noise.
 * @param w (int)
 * @param h (int)
 * @param kind (int)
 * @return (Surface*)
 */
static Surface* picture(int w, int h, int kind) {
    Surface* s = surface_new(w, h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            u32 a = kind == 1 ? (u32)(x * 7 + y * 3) & 255 : 255,
                r = kind == 2 ? rnd() & 255 : (u32)(x * 255 / w),
                g = kind == 2 ? rnd() & 255 : (u32)(y * 255 / h), b = (u32)(x + y) & 63;
            s->px[(size_t)y * (size_t)s->stride + (size_t)x] =
                a << 24 | premul(r, a) << 16 | premul(g, a) << 8 | premul(b, a);
        }
    return s;
}

/**
 * Check that encoded pictures decode to the same pixels, or close to them for JPEG.
 * @return (void)
 */
static void encoders(void) {
    static const int sizes[][2] = {{1, 1}, {7, 3}, {16, 16}, {33, 17}, {200, 131}};
    for (size_t i = 0; i < ARRAY_LEN(sizes); i++)
        for (int kind = 0; kind < 3; kind++) {
            Surface* s = picture(sizes[i][0], sizes[i][1], kind);
            Buf out    = {0};
            CHECK(png_encode(s, &out));
            Image* im = image_decode(buf_str(&out));
            CHECK(im && im->nframes == 1 && max_diff(im->frames[0].s, s) <= (kind == 1));
            image_free(im);
            for (int q = 1; kind != 1 && q <= 100; q += 33) {
                out.n = 0;
                CHECK(jpeg_encode(s, q, &out));
                im = image_decode(buf_str(&out));
                CHECK(im && im->w == s->w && im->h == s->h);
                if (im && q == 100)
                    CHECK(max_diff(im->frames[0].s, s) <= 4);
                image_free(im);
            }
            buf_free(&out);
            surface_free(s);
        }
}

/**
 * Check that a picture written in bands decodes to the same pixels as the whole.
 * @param w (int)
 * @param h (int)
 * @param band (int) rows of each piece
 * @param kind (int) see picture
 * @return (void)
 */
static void banded(int w, int h, int band, int kind) {
    Surface* s   = picture(w, h, kind);
    Surface* row = surface_new(w, band);
    Buf out      = {0};
    PngWriter* p = png_writer_new(w, h, kind == 1, &out);
    for (int y = 0; p && y < h; y += band) {
        int n = MIN(band, h - y);
        for (int i = 0; i < n; i++)
            memcpy(row->px + (size_t)i * (size_t)row->stride,
                   s->px + (size_t)(y + i) * (size_t)s->stride, (size_t)w * 4);
        png_writer_rows(p, row, n, &out);
    }
    png_writer_free(p);
    Image* im = image_decode(buf_str(&out));
    CHECK(im && im->w == w && im->h == h);
    if (im)
        CHECK(max_diff(im->frames[0].s, s) <= (kind == 1));
    image_free(im);
    buf_free(&out);
    surface_free(row);
    surface_free(s);
}

/**
 * Write pictures in bands of one row, of many and of all rows.
 * @return (void)
 */
static void bands(void) {
    for (int kind = 0; kind < 3; kind++) {
        banded(1, 1, 1, kind);
        banded(33, 17, 1, kind);
        banded(200, 131, 40, kind);
        banded(200, 131, 131, kind);
        banded(700, 900, 256, kind);
    }
}

#include "samples.h"
#include "avif_samples.h"

/**
 * Check stored images of each format against reference pixels, and every truncation.
 * @param all (const ImageSample*)
 * @param count (size_t)
 * @return (void)
 */
static void samples(const ImageSample* all, size_t count) {
    for (size_t i = 0; i < count; i++) {
        const ImageSample* t = &all[i];
        Str d                = str_n((const char*)t->data, t->n);
        int w = 0, h = 0;
        Image* im = image_decode(d);
        if (!im) {
            printf("%s: does not decode\n", t->name);
            fails++;
            continue;
        }
        CHECK(image_size(d, &w, &h) && w == im->w && h == im->h);
        const Surface* s = im->frames[MIN(t->frame, im->nframes - 1)].s;
        int bad          = im->nframes != t->nframes || im->w != t->w || im->h != t->h;
        for (int k = 0; !bad && k < 16; k++) {
            u32 p = at(s, (k % 4 * 2 + 1) * im->w / 8, (k / 4 * 2 + 1) * im->h / 8);
            for (int b = 0; b < 32; b += 8)
                bad |= abs((int)(p >> b & 255) - (int)(t->grid[k] >> b & 255)) > t->tol;
        }
        if (bad) {
            printf("%s: wrong picture (%dx%d, %d frames)\n", t->name, im->w, im->h, im->nframes);
            fails++;
        }
        image_free(im);
        for (size_t n = 0; n < t->n; n += 1 + t->n / 40) {
            char* x = xmalloc(MAX(n, 1));
            memcpy(x, d.p, n);
            image_free(image_decode(str_n(x, n)));
            image_size(str_n(x, n), &w, &h);
            free(x);
        }
    }
}

/**
 * Check the eight EXIF orientations and their inverses.
 * @return (void)
 */
static void orientations(void) {
    Surface* s = picture(5, 3, 2);

    static const int right[9]  = {0, 0, 1, 1, 0, 0, 1, 1, 0},
                     bottom[9] = {0, 0, 0, 1, 1, 0, 0, 1, 1};
    for (int o = 1; o <= 8; o++) {
        Surface* c = surface_new(5, 3);
        for (int y = 0; y < 3; y++)
            for (int x = 0; x < 5; x++)
                c->px[(size_t)y * (size_t)c->stride + (size_t)x] = at(s, x, y);
        c = surface_orient(c, o);
        CHECK(c->w == (o > 4 ? 3 : 5) && c->h == (o > 4 ? 5 : 3));
        CHECK(at(c, right[o] ? c->w - 1 : 0, bottom[o] ? c->h - 1 : 0) == at(s, 0, 0));
        Surface* u = image_unorient(c, o);
        CHECK(u && max_diff(u, s) == 0);
        surface_free(u);
        surface_free(c);
    }
    surface_free(s);
}

/**
 * A file cut at 60% still shows its first rows.
 * @return (void)
 */
static void partial(void) {
    Surface* s = picture(200, 131, 0);
    for (int kind = 0; kind < 2; kind++) {
        Buf out = {0};
        CHECK(kind ? jpeg_encode(s, 90, &out) : png_encode(s, &out));
        Image* im = image_decode(str_n(out.p, out.n * 6 / 10));
        CHECK(im && im->w == 200 && im->h == 131);
        Image* full = image_decode(buf_str(&out));
        CHECK(full != NULL);
        for (int y = 0; im && full && y < 16; y++)
            for (int x = 0; x < 200; x++) {
                u32 p = at(im->frames[0].s, x, y), q = at(full->frames[0].s, x, y);
                if (p != q) {
                    printf("partial kind %d differs at %d,%d: %08X %08X\n", kind, x, y, p, q);
                    fails++;
                }
            }
        if (getenv("SHOW") && full)
            for (int x = 0; x < 200; x++)
                for (int b = 0; b < 32; b += 8) {
                    int d = abs((int)(at(full->frames[0].s, x, 2) >> b & 255) -
                                (int)(at(s, x, 2) >> b & 255));
                    if (d > (kind ? 24 : 0))
                        printf("full file, kind %d x %d shift %d: off by %d\n", kind, x, b, d);
                }
        image_free(full);
        image_free(im);
        buf_free(&out);
    }
    surface_free(s);
}

/**
 * Tiny files that claim enormous canvases are refused; the same header with a sane size decodes.
 * @return (void)
 */
static void implausible(void) {
    static const u8 gif[]      = {'G', 'I', 'F', '8', '9', 'a', 0, 0,    0, 0, 0x80, 0,
                                  0,   1,   2,   3,   4,   5,   6, 0x2C, 0, 0, 0,    0,
                                  1,   0,   1,   0,   0,   2,   2, 0x44, 1, 0, 0x3B};
    static const int dims[][3] = {
        {20, 20, 1}, {5000, 5000, 1}, {16000, 16000, 0}, {65535, 65535, 0}};
    for (size_t i = 0; i < ARRAY_LEN(dims); i++) {
        u8 x[sizeof gif];
        memcpy(x, gif, sizeof gif);
        x[6]      = (u8)dims[i][0];
        x[7]      = (u8)(dims[i][0] >> 8);
        x[8]      = (u8)dims[i][1];
        x[9]      = (u8)(dims[i][1] >> 8);
        Image* im = image_decode(str_n((const char*)x, sizeof x));
        CHECK((im != NULL) == (dims[i][2] == 1));
        if (im)
            CHECK(im->w == dims[i][0] && at(im->frames[0].s, 0, 0) == 0xFF010203u &&
                  at(im->frames[0].s, 1, 0) == 0);
        image_free(im);
    }
}

/**
 * Check that a second, progressive frame header after the scan of a JPEG leaves the picture be.
 * @return (void)
 */
static void second_frame(void) {
    Surface* s = picture(33, 17, 0);
    Buf out    = {0};
    CHECK(jpeg_encode(s, 90, &out));
    out.n -= 2;
    buf_puts(&out, S("\xFF\xC2\0\x0B\x08\0\x11\0\x21\1\1\x11\0\xFF\xD9"));
    Image* im = image_decode(buf_str(&out));
    CHECK(im && im->w == s->w && im->h == s->h && max_diff(im->frames[0].s, s) <= 40);
    image_free(im);
    buf_free(&out);
    surface_free(s);
}

/**
 * Makes the checksums of a damaged PNG right again so the damage reaches the code behind them.
 * @param x (u8*)
 * @param n (size_t)
 * @return (void)
 */
static void png_fix_crcs(u8* x, size_t n) {
    for (size_t i = 8; i + 12 <= n;) {
        size_t len = (size_t)x[i] << 24 | (size_t)x[i + 1] << 16 | (size_t)x[i + 2] << 8 | x[i + 3];
        if (len > n - i - 12)
            return;
        u32 c = crc32_ieee(0, x + i + 4, len + 4);
        for (int k = 0; k < 4; k++)
            x[i + 8 + len + (size_t)k] = (u8)(c >> (24 - 8 * k));
        i += len + 12;
    }
}

/**
 * Decode damaged images; must neither crash nor take long.
 * @return (void)
 */
static void fuzz(void) {
    int rounds       = getenv("FUZZ") ? atoi(getenv("FUZZ")) : 400;
    const char* only = getenv("ONLY");
    f64 slowest      = 0;
    for (int i = 0; i < rounds; i++) {
        const bool avif      = !(rnd() % 4);
        const ImageSample* t = avif ? &avif_samples[rnd() % ARRAY_LEN(avif_samples)]
                                    : &image_samples[rnd() % ARRAY_LEN(image_samples)];
        if (only && !strstr(t->name, only))
            continue;
        size_t n = t->n;
        u8* x    = xmalloc(n);
        memcpy(x, t->data, n);
        for (u32 c = 1 + rnd() % 8; c--;) {
            size_t p = rnd() % (rnd() & 1 ? MIN(n, 200) : n);
            switch (rnd() % 5) {
            case 0:
                x[p] = (u8)rnd();
                break;
            case 1:
                x[p] ^= (u8)(1 << rnd() % 8);
                break;
            case 2:
                x[p] = rnd() & 1 ? 0xFF : 0;
                break;
            case 3: {
                size_t q = rnd() % n, k = rnd() % 32;
                if (p + k < n && q + k < n)
                    memmove(x + p, x + q, k);
                break;
            }
            default:
                if (!(rnd() & 7))
                    n = MAX(p, 1);
            }
        }
        x = xrealloc(x, n);
        if (rnd() & 3 && n > 8 && x[0] == 0x89)
            png_fix_crcs(x, n);
        int w, h;
        f64 t0    = now_ms();
        Image* im = image_decode(str_n((char*)x, n));
        t0        = now_ms() - t0;
        if (t0 > slowest) {
            slowest = t0;
            if (t0 > 3000) {
                printf("slow: %.0f ms from %s\n", t0, t->name);
                file_write("build/image/tmp/slow.bin", str_n((char*)x, n));
            }
        }
        for (int f = 0; f < (im ? im->nframes : 1); f++)
            blank_note(t->name, i, im ? im->frames[f].s : NULL);
        image_free(im);
        image_size(str_n((char*)x, n), &w, &h);
        free(x);
    }
    if (getenv("FUZZ"))
        printf("slowest %.0f ms\n", slowest);
}

/**
 * Test the image codecs, or run the tool named by the first argument.
 * @param ac (int)
 * @param av (char**)
 * @return (int)
 */
int main(int ac, char** av) {
    if (ac >= 4 && !strcmp(av[1], "cmp"))
        return compare(ac, av);
    if (ac >= 3 && !strcmp(av[1], "info"))
        return info(ac, av);
    if (ac >= 4 && (!strcmp(av[1], "png") || !strcmp(av[1], "jpeg")))
        return reencode(ac, av);
    if (getenv("SEED"))
        seed = strtoull(getenv("SEED"), NULL, 10) * 0x9E3779B97F4A7C15ull | 1;
    if (ac == 2 && !strcmp(av[1], "damaged")) {
        fuzz();
        return 0;
    }
    encoders();
    bands();
    orientations();
    partial();
    implausible();
    second_frame();
    samples(image_samples, ARRAY_LEN(image_samples));
    samples(avif_samples, ARRAY_LEN(avif_samples));
    fuzz();
    CHECK(blank_compare(av[0]) == 0);
    printf("image/codecs: %s\n", fails ? "FAIL" : "ok");
    return fails != 0;
}
