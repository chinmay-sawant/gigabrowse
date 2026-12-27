#include "image.h"
#include "../../src/image/av1.h"
#include "../../src/image/imgutil.h"
#include <math.h>
#include <stdio.h>

typedef struct ImageSample {
    const char* name;
    const u8* data;
    size_t n;
    int w, h, nframes, frame, tol;
    u32 grid[16];
} ImageSample;

#include "avif_samples.h"

static int fails;
#define CHECK(c)                                                                                   \
    do {                                                                                           \
        if (!(c)) {                                                                                \
            printf("%s:%d: %s\n", __FILE__, __LINE__, #c);                                         \
            fails++;                                                                               \
        }                                                                                          \
    } while (0)

/**
 * Return a copy of a stored file, to be changed.
 * @param name (const char*)
 * @param n (size_t*)
 * @return (u8*)
 */
static u8* copy_of(const char* name, size_t* n) {
    for (size_t i = 0; i < ARRAY_LEN(avif_samples); i++)
        if (!strcmp(avif_samples[i].name, name)) {
            u8* x = xmalloc(avif_samples[i].n);
            memcpy(x, avif_samples[i].data, *n = avif_samples[i].n);
            return x;
        }
    panic("no sample %s", name);
}

/**
 * Return the first place of four letters in a file.
 * @param x (u8*)
 * @param n (size_t)
 * @param tag (const char*)
 * @return (u8*)
 */
static u8* find_tag(u8* x, size_t n, const char* tag) {
    for (size_t i = 0; i + 4 <= n; i++)
        if (!memcmp(x + i, tag, 4))
            return x + i;
    panic("no %s", tag);
}

/**
 * Return a pixel.
 * @param s (const Surface*)
 * @param x (int)
 * @param y (int)
 * @return (u32)
 */
static u32 at(const Surface* s, int x, int y) {
    return s->px[(size_t)y * (size_t)s->stride + (size_t)x];
}

/**
 * Turn and mirror a picture by a property that stands where the file had another one.
 * @return (void)
 */
static void arranged(void) {
    size_t n;
    u8* x       = copy_of("avif_8", &n);
    Image* flat = image_decode(str_n((char*)x, n));
    u8* box     = find_tag(x, n, "pixi");
    int w = 0, h = 0;
    memcpy(box, "irot", 4);
    box[4]      = 1;
    Image* turn = image_decode(str_n((char*)x, n));
    CHECK(flat && turn && turn->w == flat->h && turn->h == flat->w);
    CHECK(image_size(str_n((char*)x, n), &w, &h) && w == flat->h && h == flat->w);
    if (flat && turn && turn->w == flat->h)
        CHECK(at(turn->frames[0].s, 3, turn->h - 1 - 10) == at(flat->frames[0].s, 10, 3));
    image_free(turn);
    memcpy(box, "imir", 4);
    for (int axis = 0; axis < 2; axis++) {
        box[4]        = (u8)axis;
        Image* mirror = image_decode(str_n((char*)x, n));
        CHECK(mirror && mirror->w == flat->w);
        if (mirror)
            CHECK(at(mirror->frames[0].s, axis ? flat->w - 1 - 10 : 10,
                     axis ? 3 : flat->h - 1 - 3) == at(flat->frames[0].s, 10, 3));
        image_free(mirror);
    }
    image_free(flat);
    free(x);
}

/**
 * Check the times and rounds of sequences, and that their pictures differ.
 * @return (void)
 */
static void sequences(void) {
    size_t n;
    u8* x     = copy_of("avif_anim10", &n);
    Image* im = image_decode(str_n((char*)x, n));
    CHECK(im && im->nframes == 8);
    for (int i = 0; im && i < im->nframes; i++)
        CHECK(fabsf(im->frames[i].delay_ms - 200) < 1);
    if (im)
        CHECK(memcmp(im->frames[0].s->px, im->frames[7].s->px, 96 * 64 * 4) != 0);
    CHECK(!strcmp(image_sniff(str_n((char*)x, n)), "image/avif"));
    image_free(im);
    free(x);
    x  = copy_of("avif_anim_alpha", &n);
    im = image_decode(str_n((char*)x, n));
    CHECK(im && im->nframes == 5 && im->loops == 0 && at(im->frames[2].s, 0, 0) >> 24 < 255);
    image_free(im);
    free(x);
}

/**
 * Refuse what claims more than a file of its size can hold, and other kinds of files.
 * @return (void)
 */
static void hostile(void) {
    static const char* const other[] = {"mif1", "heic", "isom"};
    size_t n;
    int w, h;
    u8* x = copy_of("avif_8", &n);
    for (size_t i = 0; i < ARRAY_LEN(other); i++) {
        u8 head[24] = {0, 0, 0, 24, 'f', 't', 'y', 'p'};
        memcpy(head + 8, other[i], 4);
        CHECK(!image_sniff(str_n((char*)head, sizeof head)));
    }
    u8* size = find_tag(x, n, "ispe") + 8;
    size[1] = size[5] = 0xFF;
    CHECK(!image_size(str_n((char*)x, n), &w, &h));
    size[1] = size[5] = 0;

    u8* place = find_tag(x, n, "iloc");
    memset(place + 12, 0xFF, 12);
    CHECK(!image_decode(str_n((char*)x, n)));
    free(x);
}

/**
 * A number generator that always starts the same.
 * @return (u32)
 */
static u32 rnd(void) {
    static u32 s = 2463534242u;
    s ^= s << 13;
    s ^= s >> 17;
    return s ^= s << 5;
}

/**
 * Damage the coded pictures only, so that all of it reaches the decoder.
 * @return (void)
 */
static void damaged(void) {
    const int rounds = getenv("FUZZ") ? atoi(getenv("FUZZ")) : 300;
    f64 slowest      = 0;
    for (int i = 0; i < rounds; i++) {
        const ImageSample* t = &avif_samples[rnd() % ARRAY_LEN(avif_samples)];
        u8* x                = xmalloc(t->n);
        memcpy(x, t->data, t->n);
        const size_t from = (size_t)(find_tag(x, t->n, "mdat") - x) + 4;
        for (u32 k = 1 + rnd() % 6; k--;)
            x[from + rnd() % (t->n - from)] ^= (u8)(1 + rnd() % 255);
        const f64 start = now_ms();
        image_free(image_decode(str_n((char*)x, t->n)));
        slowest = MAX(slowest, now_ms() - start);
        free(x);
    }
    CHECK(slowest < 5000);
}

/**
 * Return where the temporal unit that starts at `at` in a plain stream ends.
 * @param p (const u8*)
 * @param n (size_t)
 * @param at (size_t)
 * @return (size_t)
 */
static size_t unit_end(const u8* p, size_t n, size_t at) {
    do {
        size_t q = at + 1 + (p[at] >> 2 & 1);
        u64 size = 0;
        for (int i = 0; i < 8 && q < n; i++) {
            size |= (u64)(p[q] & 127) << (7 * i);
            if (!(p[q++] & 128))
                break;
        }
        at = size > n - MIN(q, n) ? n : q + (size_t)size;
    } while (at < n && (p[at] >> 3 & 15) != 2);
    return at;
}

/**
 * Count the samples of a plane that are not those of the reference, which moves behind it.
 * @param f (const Av1Frame*)
 * @param plane (int)
 * @param ref (Str)
 * @param at (size_t*)
 * @return (int)
 */
static int wrong_samples(const Av1Frame* f, int plane, Str ref, size_t* at) {
    const int w     = plane ? (f->width + f->ss_x) >> f->ss_x : f->width;
    const int h     = plane ? (f->height + f->ss_y) >> f->ss_y : f->height,
              bytes = f->depth > 8 ? 2 : 1;
    int wrong       = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++, *at += (size_t)bytes) {
            const u8* r = (const u8*)ref.p + *at;
            if (*at + (size_t)bytes > ref.n)
                return wrong + 1;
            wrong += f->plane[plane][y * f->stride[plane] + x] != (bytes == 2 ? rd16le(r) : *r);
        }
    return wrong;
}

/**
 * Compare every frame of a stream with a reference; the exit status.
 * @param path (const char*)
 * @param reference (const char*)
 * @return (int)
 */
static int compare(const char* path, const char* reference) {
    Buf b = {0}, r = {0};
    if (!file_read(path, &b) || !file_read(reference, &r)) {
        printf("cannot read\n");
        return 2;
    }
    Av1Decoder* d  = xmalloc(sizeof *d);
    const u8* p    = (const u8*)b.p;
    const bool ivf = b.n > 32 && !memcmp(p, "DKIF", 4);
    size_t ref     = 0;
    int n = 0, bad = 0;
    av1_open(d, 1u << 28);
    for (size_t at = ivf ? 32 : 0, end; at + (ivf ? 12 : 1) < b.n; at = end) {
        end = ivf ? at + 12 + rd32le(p + at) : unit_end(p, b.n, at);
        at += ivf ? 12 : 0;
        Av1Frame* f;
        if (end > b.n || !av1_decode(d, str_n(b.p + at, end - at), &f)) {
            printf("%s: damaged after %d frames\n", path, n);
            return 1;
        }
        for (int i = 0; f && i < f->planes; i++)
            bad += wrong_samples(f, i, buf_str(&r), &ref) > 0;
        n += f != NULL;
        av1_frame_unref(f);
    }
    printf("%s: %d frames, %d wrong planes%s\n", path, n, bad, ref == r.n ? "" : ", other length");
    av1_close(d);
    free(d);
    return bad || ref != r.n;
}

/**
 * Test AVIF files, or run the tool.
 * @param ac (int)
 * @param av (char**)
 * @return (int)
 */
int main(int ac, char** av) {
    if (ac == 4 && !strcmp(av[1], "cmp"))
        return compare(av[2], av[3]);
    arranged();
    sequences();
    hostile();
    damaged();
    printf("image/av1: %s\n", fails ? "FAIL" : "ok");
    return fails != 0;
}
