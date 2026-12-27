#include "webp.h"

typedef struct Chunk {
    char id[4];
    const u8* p;
    size_t n;
} Chunk;

typedef struct Chunks {
    const u8 *p, *end;
} Chunks;

/**
 * Read the next RIFF chunk; a truncated last one is returned with what is there.
 * @param c (Chunks*)
 * @param o (Chunk*)
 * @return (bool)
 */
static bool next_chunk(Chunks* c, Chunk* o) {
    if (c->end - c->p < 8)
        return false;
    size_t left = (size_t)(c->end - c->p) - 8, n = rd32le(c->p + 4);
    memcpy(o->id, c->p, 4);
    o->p = c->p + 8;
    o->n = MIN(n, left);
    c->p += 8 + MIN(o->n + (o->n & 1), left);
    return true;
}

/**
 * Compare the four-character id of a chunk.
 * @param c (const Chunk*)
 * @param id (const char*)
 * @return (bool)
 */
static bool is(const Chunk* c, const char* id) { return !memcmp(c->id, id, 4); }

/**
 * Check the RIFF header and set *c to the chunks inside.
 * @param d (Str)
 * @param c (Chunks*)
 * @return (bool)
 */
static bool open_file(Str d, Chunks* c) {
    const u8* p = (const u8*)d.p;
    if (d.n < 20 || memcmp(p, "RIFF", 4) || memcmp(p + 8, "WEBP", 4))
        return false;
    size_t n = rd32le(p + 4);
    n        = n < 12 || n > d.n - 8 ? d.n - 8 : n;
    *c       = (Chunks){p + 12, p + 8 + n};
    return true;
}

/**
 * Alpha plane of w x h bytes, or NULL. Rows that are missing are opaque.
 * @param c (const Chunk*)
 * @param w (int)
 * @param h (int)
 * @return (u8*)
 */
static u8* read_alpha(const Chunk* c, int w, int h) {
    if (c->n < 2)
        return NULL;
    int head = c->p[0], filter = head >> 2 & 3, rows = 0;
    size_t total = (size_t)w * (size_t)h;
    if ((head & 3) > 1)
        return NULL;
    u8* a = xmalloc(total);
    if (head & 3) {
        u32* px = vp8l_stream(c->p + 1, c->n - 1, w, h, &rows);
        if (!px) {
            free(a);
            return NULL;
        }
        for (size_t i = 0; i < (size_t)w * (size_t)rows; i++)
            a[i] = (u8)(px[i] >> 8);
        free(px);
    } else {
        rows = (int)(MIN(total, c->n - 1) / (size_t)w);
        memcpy(a, c->p + 1, (size_t)rows * (size_t)w);
    }
    for (int y = 0; filter && y < rows; y++) {
        u8* o        = a + (size_t)y * (size_t)w;
        const u8* up = o - w;
        o[0]         = (u8)(o[0] + (y ? up[0] : 0));
        for (int x = 1; x < w; x++) {
            int l = o[x - 1], pred = l;
            if (y && filter == 2)
                pred = up[x];
            else if (y && filter == 3) {
                pred = l + up[x] - up[x - 1];
                pred = CLAMP(pred, 0, 255);
            }
            o[x] = (u8)(o[x] + pred);
        }
    }
    memset(a + (size_t)rows * (size_t)w, 255, total - (size_t)rows * (size_t)w);
    return a;
}

/**
 * Decodes the ALPH / VP8 / VP8L chunks of one picture.
 * @param c (Chunks*)
 * @param xf (const ColorXf*)
 * @return (Surface*)
 */
static Surface* read_picture(Chunks* c, const ColorXf* xf) {
    Chunk k, alpha = {0};
    while (next_chunk(c, &k)) {
        if (is(&k, "ALPH")) {
            if (!alpha.p)
                alpha = k;
            continue;
        }
        if (is(&k, "VP8L")) {
            Surface* s = vp8l_decode(k.p, k.n);
            if (s)
                xf_surface(xf, s);
            return s;
        }
        if (!is(&k, "VP8 "))
            continue;
        Surface* s = vp8_decode(k.p, k.n);
        if (!s)
            return NULL;
        xf_surface(xf, s);
        u8* a = alpha.p ? read_alpha(&alpha, s->w, s->h) : NULL;
        for (int y = 0; a && y < s->h; y++) {
            u32* o      = s->px + (size_t)y * (size_t)s->stride;
            const u8* q = a + (size_t)y * (size_t)s->w;
            for (int x = 0; x < s->w; x++)
                if (o[x] >> 24)
                    o[x] = pack_rgba(o[x] >> 16 & 255, o[x] >> 8 & 255, o[x] & 255, q[x],
                                     image_straight);
        }
        free(a);
        return s;
    }
    return NULL;
}

/**
 * Composite the ANMF frames; NULL when none is usable.
 * @param c (Chunks)
 * @param w (int)
 * @param h (int)
 * @param xf (const ColorXf*)
 * @param file_size (size_t)
 * @return (Image*)
 */
static Image* animation(Chunks c, int w, int h, const ColorXf* xf, size_t file_size) {
    Anim an;
    Surface* canvas = image_plausible((u64)w, (u64)h, file_size) ? surface_new(w, h) : NULL;
    if (!canvas)
        return NULL;
    anim_init(&an, w, h, file_size);
    int loops = 0;
    for (Chunk k; next_chunk(&c, &k);) {
        if (is(&k, "ANIM") && k.n >= 6)
            loops = (int)rd16le(k.p + 4);
        if (!is(&k, "ANMF") || k.n < 16)
            continue;
        u32 x0 = 2 * rd24le(k.p), y0 = 2 * rd24le(k.p + 3), fw = rd24le(k.p + 6) + 1,
            fh    = rd24le(k.p + 9) + 1;
        f32 delay = (f32)rd24le(k.p + 12);
        int flags = k.p[15];
        if (x0 + fw > (u32)w || y0 + fh > (u32)h || !anim_work(&an, (u64)fw * fh))
            break;
        Chunks sub = {k.p + 16, k.p + k.n};
        Surface* f = read_picture(&sub, xf);
        if (!f)
            break;
        bool ok = (u32)f->w == fw && (u32)f->h == fh;
        for (u32 y = 0; ok && y < fh; y++) {
            u32* o       = canvas->px + (size_t)(y0 + y) * (size_t)canvas->stride + x0;
            const u32* s = f->px + (size_t)y * (size_t)f->stride;
            if (flags & 2)
                memcpy(o, s, (size_t)fw * 4);
            else
                for (u32 x = 0; x < fw; x++)
                    o[x] = blend_over(o[x], s[x]);
        }
        surface_free(f);
        if (!ok || !anim_push(&an, &canvas, delay))
            break;
        if (flags & 1)
            for (u32 y = 0; y < fh; y++)
                memset(canvas->px + (size_t)(y0 + y) * (size_t)canvas->stride + x0, 0,
                       (size_t)fw * 4);
    }
    surface_free(canvas);
    Image* im = anim_done(&an);
    if (im)
        im->loops = loops;
    return im;
}

/**
 * Decode a still or animated WebP; NULL on failure.
 * @param d (Str)
 * @return (Image*)
 */
Image* webp_decode(Str d) {
    Chunks c;
    Chunk k;
    ColorXf* xf = xcalloc(1, sizeof *xf);
    Image* im   = NULL;
    if (open_file(d, &c)) {
        Chunks probe = c;
        bool anim = false, lossy = false;
        int w = 0, h = 0;
        for (bool pix = false; !pix && next_chunk(&probe, &k);) {
            if (is(&k, "VP8X") && k.n >= 10) {
                anim = k.p[0] & 2;
                w    = (int)rd24le(k.p + 4) + 1;
                h    = (int)rd24le(k.p + 7) + 1;
            } else if (is(&k, "ICCP"))
                xf_icc(xf, k.p, k.n, false);
            else
                pix = is(&k, "ANMF") || (lossy = is(&k, "VP8 ")) || is(&k, "VP8L");
        }
        im = anim ? animation(c, w, h, xf, d.n) : image_single(read_picture(&c, xf));
        if (im)
            im->lossy = lossy;
    }
    free(xf);
    return im;
}

/**
 * Read the size from the first chunk that has one.
 * @param d (Str)
 * @param w (int*)
 * @param h (int*)
 * @return (bool)
 */
bool webp_size(Str d, int* w, int* h) {
    Chunks c;
    if (!open_file(d, &c))
        return false;
    for (Chunk k; next_chunk(&c, &k);) {
        if (is(&k, "VP8X") && k.n >= 10 && k.p[0] & 2) {
            *w = (int)rd24le(k.p + 4) + 1;
            *h = (int)rd24le(k.p + 7) + 1;
            return true;
        }
        if (is(&k, "VP8 "))
            return vp8_size(k.p, k.n, w, h);
        if (is(&k, "VP8L"))
            return vp8l_size(k.p, k.n, w, h);
    }
    return false;
}
