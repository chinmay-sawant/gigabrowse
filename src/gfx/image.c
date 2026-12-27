#include "internal.h"

/**
 * Create a transparent surface; NULL when a side is over 32767 or it needs over 1 GB.
 * @param w (int)
 * @param h (int)
 * @return (Surface*)
 */
Surface* surface_new(int w, int h) {
    if (w < 0 || h < 0 || w > 32767 || h > 32767 || (u64)w * (u64)h * 4 > 1u << 30)
        return NULL;
    Surface* s = xcalloc(1, sizeof *s);
    s->px      = px_new((size_t)w * (size_t)h + 1, &s->mapped);
    s->w = s->stride = w;
    s->h             = h;
    s->owns          = true;
    return s;
}

static void scaled_drop(Surface* img);

/**
 * Free a surface, its mip levels and the pixels it owns; NULL is allowed. One that a recording
 * canvas still has to draw from is freed when that is done.
 * @param s (Surface*)
 * @return (void)
 */
void surface_free(Surface* s) {
    if (!s)
        return;
    if (s->held) {
        s->held = HELD_FREED;
        return;
    }
    scaled_drop(s);
    surface_free(s->mip);
    if (s->owns)
        px_free(s->px, s->mapped);
    free(s);
}

/**
 * Promise that the pixels no longer change, so that mip levels may be cached on the surface.
 * @param s (Surface*)
 * @return (void)
 */
void surface_freeze(Surface* s) {
    if (s)
        s->frozen = true;
}

/**
 * Next mip level: 2x2 box average; an odd last row or column is doubled.
 * @param s (const Surface*)
 * @return (Surface*)
 */
static Surface* halve(const Surface* s) {
    Surface* o = surface_new((s->w + 1) / 2, (s->h + 1) / 2);
    for (int y = 0; y < o->h; y++) {
        const u32 *a = s->px + (size_t)(y * 2) * (size_t)s->stride,
                  *b = y * 2 + 1 < s->h ? a + s->stride : a;
        u32* d       = o->px + (size_t)y * (size_t)o->stride;
        for (int x = 0; x < s->w / 2; x++) {
            u32 p = a[x * 2], q = a[x * 2 + 1], r = b[x * 2], t = b[x * 2 + 1];
            u32 rb = (p & 0xFF00FF) + (q & 0xFF00FF) + (r & 0xFF00FF) + (t & 0xFF00FF) + 0x20002;
            u32 ag = ((p >> 8) & 0xFF00FF) + ((q >> 8) & 0xFF00FF) + ((r >> 8) & 0xFF00FF) +
                     ((t >> 8) & 0xFF00FF) + 0x20002;
            d[x] = ((rb >> 2) & 0xFF00FF) | ((ag << 6) & 0xFF00FF00);
        }
        if (s->w & 1) {
            u32 p = a[s->w - 1], r = b[s->w - 1];
            u32 rb      = (p & 0xFF00FF) + (r & 0xFF00FF) + 0x10001,
                ag      = ((p >> 8) & 0xFF00FF) + ((r >> 8) & 0xFF00FF) + 0x10001;
            d[o->w - 1] = ((rb >> 1) & 0xFF00FF) | ((ag << 7) & 0xFF00FF00);
        }
    }
    return o;
}

static pthread_mutex_t mip_lock = PTHREAD_MUTEX_INITIALIZER;

/**
 * Return a mip level of an image; own gets it when the caller must free it, else NULL.
 * @param img (const Surface*)
 * @param level (int)
 * @param own (Surface**)
 * @return (const Surface*)
 */
const Surface* image_mip(const Surface* img, int level, Surface** own) {
    const Surface* s = img;
    Surface* tmp     = NULL;
    for (; level > 0 && (s->w > 1 || s->h > 1); level--) {
        if (img->frozen) {
            pthread_mutex_lock(&mip_lock);
            if (!s->mip) {
                ((Surface*)s)->mip = halve(s);
                s->mip->frozen     = true;
            }
            s = s->mip;
            pthread_mutex_unlock(&mip_lock);
        } else {
            Surface* n = halve(s);
            surface_free(tmp);
            s = tmp = n;
        }
    }
    *own = tmp;
    return s;
}

typedef struct Taps {
    i32 *start, *count, *off;
    VEC(u16) w;
    int max;
} Taps;

/**
 * Compute tent-filter weights for n destination pixels from d0, reading only pixels s0..s1.
 * @param t (Taps*)
 * @param a (f64)
 * @param b (f64)
 * @param d0 (int)
 * @param n (int)
 * @param s0 (int)
 * @param s1 (int)
 * @return (void)
 */
static void taps_build(Taps* t, f64 a, f64 b, int d0, int n, int s0, int s1) {
    t->start = xreallocarray(NULL, (size_t)n * 3 + 1, sizeof(i32));
    t->count = t->start + n;
    t->off   = t->count + n;
    f64 r    = MAX(fabs(a), 1.0);
    for (int i = 0; i < n; i++) {
        f64 c  = clampd(a * (d0 + i + 0.5) + b, s0, s1);
        int lo = MAX((int)ceil(c - r - 0.5), s0), hi = MIN((int)floor(c + r - 0.5), s1 - 1);
        f64 sum = 0;
        if (hi < lo)
            lo = hi = CLAMP((int)c, s0, s1 - 1);
        for (int k = lo; k <= hi; k++)
            sum += MAX(1 - fabs(k + 0.5 - c) / r, 0);
        t->start[i] = lo;
        t->off[i]   = (i32)t->w.n;
        f64 run     = 0;
        int done    = 0;
        for (int k = lo; k <= hi; k++) {
            run += MAX(1 - fabs(k + 0.5 - c) / r, 0);
            int q = k == hi || !(sum > 0) ? 16384 : (int)(run / sum * 16384 + 0.5);
            vec_push(&t->w, (u16)(q - done));
            done = q;
        }
        t->count[i] = hi - lo + 1;
        t->max      = MAX(t->max, hi - lo + 1);
    }
}

/**
 * Free the weights of one axis.
 * @param t (Taps*)
 * @return (void)
 */
static void taps_free(Taps* t) {
    free(t->start);
    vec_free(&t->w);
}

/**
 * Filter one row of source pixels horizontally into n pixels of 16 bits a channel.
 * @param s (const u32*)
 * @param t (const Taps*)
 * @param n (int)
 * @param o (u16*)
 * @return (void)
 */
static void hpass(const u32* s, const Taps* t, int n, u16* o) {
    for (int i = 0; i < n; i++, o += 4) {
        const u32* p = s + t->start[i];
        const u16* w = t->w.p + t->off[i];
        int c        = t->count[i];
#ifdef GFX_NEON
        uint32x4_t acc = vdupq_n_u32(128);
        if (c >= 8) {
            uint32x4_t sum[4] = {acc, vdupq_n_u32(0), vdupq_n_u32(0), vdupq_n_u32(0)};
            for (; c >= 4; c -= 4, p += 4, w += 4) {
                const uint8x16_t v  = vld1q_u8((const u8*)p);
                const uint16x8_t lo = vmovl_u8(vget_low_u8(v)), hi = vmovl_high_u8(v);
                const uint16x4_t by = vld1_u16(w);
                sum[0]              = vmlal_lane_u16(sum[0], vget_low_u16(lo), by, 0);
                sum[1]              = vmlal_high_lane_u16(sum[1], lo, by, 1);
                sum[2]              = vmlal_lane_u16(sum[2], vget_low_u16(hi), by, 2);
                sum[3]              = vmlal_high_lane_u16(sum[3], hi, by, 3);
            }
            acc = vaddq_u32(vaddq_u32(sum[0], sum[1]), vaddq_u32(sum[2], sum[3]));
        }
        for (; c >= 2; c -= 2, p += 2, w += 2) {
            uint16x8_t v = vmovl_u8(vld1_u8((const u8*)p));
            acc          = vmlal_n_u16(acc, vget_low_u16(v), w[0]);
            acc          = vmlal_n_u16(acc, vget_high_u16(v), w[1]);
        }
        if (c)
            acc = vmlal_n_u16(acc, vget_low_u16(vmovl_u8(vcreate_u8(*p))), w[0]);
        vst1_u16(o, vshrn_n_u32(acc, 8));
#else
        typedef u8 u8x4 __attribute__((vector_size(4)));
        typedef u16 u16x4 __attribute__((vector_size(8)));
        typedef u32 u32x4 __attribute__((vector_size(16)));
        u32x4 a = {128, 128, 128, 128};
        for (int k = 0; k < c; k++) {
            u8x4 v;
            memcpy(&v, p + k, 4);
            a += __builtin_convertvector(v, u32x4) * (u32)w[k];
        }
        u16x4 r = __builtin_convertvector(a >> 8, u16x4);
        memcpy(o, &r, 8);
#endif
    }
}

/**
 * Mix two filtered rows into pixels; the weights add up to 1 << 14.
 * @param r (const u16* const[2])
 * @param w (const u16[2])
 * @param n (size_t) of channels, a multiple of 4
 * @param d (u8*)
 * @return (void)
 */
static void mix_rows(const u16* const r[2], const u16 w[2], size_t n, u8* d) {
    size_t i = 0;
#ifdef GFX_NEON
    const uint32x4_t half = vdupq_n_u32(1u << 19);
    for (; i + 8 <= n; i += 8) {
        const uint16x8_t a = vld1q_u16(r[0] + i), b = vld1q_u16(r[1] + i);
        uint32x4_t lo = vmlal_n_u16(half, vget_low_u16(a), w[0]);
        uint32x4_t hi = vmlal_n_u16(half, vget_high_u16(a), w[0]);
        lo            = vmlal_n_u16(lo, vget_low_u16(b), w[1]);
        hi            = vmlal_n_u16(hi, vget_high_u16(b), w[1]);
        vst1_u8(d + i, vshrn_n_u16(vcombine_u16(vshrn_n_u32(lo, 16), vshrn_n_u32(hi, 16)), 4));
    }
#endif
    for (; i < n; i++)
        d[i] = (u8)(((1u << 19) + (u32)r[0][i] * w[0] + (u32)r[1][i] * w[1]) >> 20);
}

/**
 * Compute the rows y0..y1 of a resampled image.
 * @param img (const Surface*)
 * @param tx (const Taps*)
 * @param ty (const Taps*)
 * @param o (Surface*)
 * @param y0 (int)
 * @param y1 (int)
 * @return (void)
 */
static void resample_rows(const Surface* img, const Taps* tx, const Taps* ty, Surface* o, int y0,
                          int y1) {
    const int w   = o->w;
    size_t rowlen = (size_t)w * 4;
    int ring      = MIN(ty->max, MAX(2, (int)((32u << 20) / (rowlen * 2))));
    u16* rows     = xreallocarray(NULL, (size_t)ring * rowlen, sizeof(u16));
    i32* tag      = xreallocarray(NULL, (size_t)ring, sizeof(i32));
    u32* acc      = xreallocarray(NULL, rowlen, sizeof(u32));
    memset(tag, 0xFF, (size_t)ring * sizeof *tag);
    for (int y = y0; y < y1; y++) {
        u8* d            = (u8*)(o->px + (size_t)y * (size_t)o->stride);
        const bool mixed = ty->count[y] == 2;
        for (size_t i = 0; i < rowlen && !mixed; i++)
            acc[i] = 1u << 19;
        for (int k = 0; k < ty->count[y]; k++) {
            int sy = ty->start[y] + k;
            u32 wt = ty->w.p[ty->off[y] + k];
            u16* r = rows + (size_t)(sy % ring) * rowlen;
            if (!wt)
                continue;
            if (tag[sy % ring] != sy) {
                hpass(img->px + (size_t)sy * (size_t)img->stride, tx, w, r);
                tag[sy % ring] = sy;
            }
            for (size_t i = 0; i < rowlen && !mixed; i++)
                acc[i] += r[i] * wt;
        }
        if (mixed) {
            const int at = ty->start[y];
            mix_rows((const u16* const[2]){rows + (size_t)(at % ring) * rowlen,
                                           rows + (size_t)((at + 1) % ring) * rowlen},
                     ty->w.p + ty->off[y], rowlen, d);
            continue;
        }
        for (size_t i = 0; i < rowlen; i++)
            d[i] = (u8)(acc[i] >> 20);
    }
    free(rows);
    free(tag);
    free(acc);
}

/**
 * Compute the weights for both axes of an image resampled to the device rect dev.
 * @param img (const Surface*)
 * @param src (DRect)
 * @param k (const f64[4]) ax, bx, ay, by of image_resample()
 * @param dev (IRect)
 * @param tx (Taps*)
 * @param ty (Taps*)
 * @return (void)
 */
static void build_axes(const Surface* img, DRect src, const f64 k[4], IRect dev, Taps* tx,
                       Taps* ty) {
    int sx0 = CLAMP(floor_i(src.x0 + 1e-3), 0, img->w - 1),
        sx1 = CLAMP(ceil_i(src.x1 - 1e-3), sx0 + 1, img->w);
    int sy0 = CLAMP(floor_i(src.y0 + 1e-3), 0, img->h - 1),
        sy1 = CLAMP(ceil_i(src.y1 - 1e-3), sy0 + 1, img->h);
    taps_build(tx, k[0], k[1], dev.x0, dev.x1 - dev.x0, sx0, sx1);
    taps_build(ty, k[2], k[3], dev.y0, dev.y1 - dev.y0, sy0, sy1);
}

/**
 * Resample an image to the device rect dev; a new surface, or NULL when empty or too large. k is
 * ax, bx, ay, by of the mapping from device pixels.
 * @param img (const Surface*)
 * @param src (DRect)
 * @param k (const f64[4])
 * @param dev (IRect)
 * @return (Surface*)
 */
Surface* image_resample(const Surface* img, DRect src, const f64 k[4], IRect dev) {
    Surface* o = ir_empty(dev) || img->w <= 0 || img->h <= 0
                     ? NULL
                     : surface_new(dev.x1 - dev.x0, dev.y1 - dev.y0);
    if (!o)
        return NULL;
    Taps tx = {0}, ty = {0};
    build_axes(img, src, k, dev, &tx, &ty);
    resample_rows(img, &tx, &ty, o, 0, o->h);
    taps_free(&tx);
    taps_free(&ty);
    return o;
}

enum { ROWS = 16, CACHE_BYTES = 64 << 20 };

typedef enum { ROWS_NONE, ROWS_BUSY, ROWS_READY } RowState;

struct Scaled {
    Scaled *prev, *next, *of_same;
    const Surface *img, *level;
    f64 k[4];
    DRect src;
    IRect dev;
    Surface* out;
    Taps tx, ty;
    u8* rows;
    int refs;
};

static struct {
    pthread_mutex_t lock;
    pthread_cond_t ready;
    Scaled ring;
    size_t bytes;
} kept = {.lock  = PTHREAD_MUTEX_INITIALIZER,
          .ready = PTHREAD_COND_INITIALIZER,
          .ring  = {.prev = &kept.ring, .next = &kept.ring}};

/**
 * Return the size of the pixels of a kept image.
 * @param s (const Scaled*)
 * @return (size_t)
 */
static size_t scaled_bytes(const Scaled* s) { return (size_t)s->out->w * (size_t)s->out->h * 4; }

/**
 * Remove a kept image that nobody draws from, and free it; the lock is held.
 * @param s (Scaled*)
 * @return (void)
 */
static void scaled_free(Scaled* s) {
    Scaled** at = &((Surface*)s->img)->scaled;
    while (*at != s)
        at = &(*at)->of_same;
    *at           = s->of_same;
    s->prev->next = s->next;
    s->next->prev = s->prev;
    kept.bytes -= scaled_bytes(s);
    surface_free(s->out);
    taps_free(&s->tx);
    taps_free(&s->ty);
    free(s->rows);
    free(s);
}

/**
 * Forget all resampled forms of an image that is about to be freed.
 * @param img (Surface*)
 * @return (void)
 */
static void scaled_drop(Surface* img) {
    if (!img->scaled)
        return;
    pthread_mutex_lock(&kept.lock);
    while (img->scaled)
        scaled_free(img->scaled);
    pthread_mutex_unlock(&kept.lock);
}

/**
 * Put a kept image first in the ring, which is ordered by use; the lock is held.
 * @param s (Scaled*)
 * @return (void)
 */
static void scaled_first(Scaled* s) {
    s->prev        = &kept.ring;
    s->next        = kept.ring.next;
    s->next->prev  = s;
    kept.ring.next = s;
}

/**
 * Find a kept image, or make room for one and add it without any rows; the lock is held.
 * @param img (const Surface*)
 * @param level (const Surface*)
 * @param src (DRect)
 * @param k (const f64[4])
 * @param dev (IRect)
 * @return (Scaled*) or NULL when it is too large to keep
 */
static Scaled* scaled_get(const Surface* img, const Surface* level, DRect src, const f64 k[4],
                          IRect dev) {
    for (Scaled* s = img->scaled; s; s = s->of_same)
        if (!memcmp(s->k, k, sizeof s->k) && !memcmp(&s->src, &src, sizeof src) &&
            !memcmp(&s->dev, &dev, sizeof dev)) {
            s->prev->next = s->next;
            s->next->prev = s->prev;
            scaled_first(s);
            return s;
        }
    const size_t need = (size_t)(dev.x1 - dev.x0) * (size_t)(dev.y1 - dev.y0) * 4;
    if (need > CACHE_BYTES / 2)
        return NULL;
    for (Scaled *s = kept.ring.prev, *p; s != &kept.ring && kept.bytes + need > CACHE_BYTES;
         s         = p) {
        p = s->prev;
        if (!s->refs)
            scaled_free(s);
    }
    Surface* out = surface_new(dev.x1 - dev.x0, dev.y1 - dev.y0);
    if (!out)
        return NULL;
    Scaled* s = xcalloc(1, sizeof *s);
    s->img    = img;
    s->level  = level;
    s->src    = src;
    s->dev    = dev;
    s->out    = out;
    s->rows   = xcalloc((size_t)out->h / ROWS + 1, 1);
    memcpy(s->k, k, sizeof s->k);
    build_axes(level, src, k, dev, &s->tx, &s->ty);
    s->of_same              = img->scaled;
    ((Surface*)img)->scaled = s;
    kept.bytes += need;
    scaled_first(s);
    return s;
}

/**
 * Get an image as resampled to dev, with at least the rows of need, from the cache; NULL when the
 * image is not one to keep. Release it with scaled_done().
 * @param img (const Surface*)
 * @param level (const Surface*)
 * @param src (DRect)
 * @param k (const f64[4])
 * @param dev (IRect)
 * @param need (IRect)
 * @param early (bool) keep it although no frame has shown it yet
 * @param out (const Surface**)
 * @return (Scaled*)
 */
Scaled* image_scaled(const Surface* img, const Surface* level, DRect src, const f64 k[4], IRect dev,
                     IRect need, bool early, const Surface** out) {
    if (!img->frozen || need.x0 < dev.x0 || need.x1 > dev.x1 || need.y0 < dev.y0 ||
        need.y1 > dev.y1)
        return NULL;
    pthread_mutex_lock(&kept.lock);
    Scaled* s =
        early || img->frames > 1 || img->scaled ? scaled_get(img, level, src, k, dev) : NULL;
    if (s)
        s->refs++;
    for (int i = (need.y0 - dev.y0) / ROWS; s && i * ROWS < need.y1 - dev.y0; i++) {
        while (s->rows[i] == ROWS_BUSY)
            pthread_cond_wait(&kept.ready, &kept.lock);
        if (s->rows[i] == ROWS_READY)
            continue;
        s->rows[i] = ROWS_BUSY;
        pthread_mutex_unlock(&kept.lock);
        resample_rows(level, &s->tx, &s->ty, s->out, i * ROWS, MIN((i + 1) * ROWS, s->out->h));
        pthread_mutex_lock(&kept.lock);
        s->rows[i] = ROWS_READY;
        pthread_cond_broadcast(&kept.ready);
    }
    pthread_mutex_unlock(&kept.lock);
    if (s)
        *out = s->out;
    return s;
}

/**
 * Let go of an image from image_scaled(); NULL is allowed.
 * @param s (Scaled*)
 * @return (void)
 */
void scaled_done(Scaled* s) {
    if (!s)
        return;
    pthread_mutex_lock(&kept.lock);
    s->refs--;
    pthread_mutex_unlock(&kept.lock);
}
