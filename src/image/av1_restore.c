#include "av1.h"

/**
 * Return the frame at its full width.
 * @param d (const Av1Decoder*)
 * @param f (const Av1Frame*)
 * @return (Av1Frame*)
 */
Av1Frame* av1_superres(const Av1Decoder* d, const Av1Frame* f) {
    Av1Frame* o   = av1_frame_new(f->width, f->height, f->ss_x, f->ss_y, f->planes, f->depth);
    const int max = (1 << f->depth) - 1;
    for (int p = 0; p < f->planes; p++) {
        const int ss_x = p ? f->ss_x : 0, ss_y = p ? f->ss_y : 0;
        const int from = (f->coded_width + ss_x) >> ss_x, to = (f->width + ss_x) >> ss_x;
        const int step = ((from << 14) + to / 2) / to, error = to * step - (from << 14);
        const int start = ((-((to - from) * (1 << 13)) + to / 2) / to + 128 - error / 2) & 0x3FFF;
        const int last  = (f->mi_cols >> ss_x) * 4 - 1;
        for (int y = 0; y < (f->height + ss_y) >> ss_y; y++) {
            const u16* in = f->plane[p] + y * f->stride[p];
            u16* out      = o->plane[p] + y * o->stride[p];
            for (int x = 0; x < to; x++) {
                const int at = -(1 << 14) + start + x * step, base = (at >> 14) - 3;
                const i16* taps = av1_upscale + ((at & 0x3FFF) >> 8) * 8;
                int sum         = 64;
                for (int k = 0; k < 8; k++)
                    sum += taps[k] * in[CLAMP(base + k, 0, last)];
                out[x] = clip_sample(sum >> 7, max);
            }
        }
    }
    return o;
}

enum { UNIT_W = 384 + 8, UNIT_H = 64 + 8, STRIDE = UNIT_W };

typedef struct Work {
    u16 in[UNIT_W * UNIT_H];
    i16 mid[UNIT_W * UNIT_H];
    i32 a[UNIT_W * UNIT_H], b[UNIT_W * UNIT_H];
    u32 sums[(UNIT_H + 1) * (UNIT_W + 1)], squares[(UNIT_H + 1) * (UNIT_W + 1)];
    i32 flat[2][UNIT_W * UNIT_H];
} Work;

typedef struct Part {
    int plane, x, y, w, h;
    int stripe_start, stripe_end, end_x, end_y;
} Part;

/**
 * Collect the samples: of the stripe after the filter for lines, around it from before (7.17.6).
 * @param q (const Part*)
 * @param before (const Av1Frame*)
 * @param after (const Av1Frame*)
 * @param o (u16*)
 * @return (void)
 */
static void take_part(const Part* q, const Av1Frame* before, const Av1Frame* after, u16* o) {
    for (int i = -3; i < q->h + 3; i++, o += STRIDE) {
        int y             = CLAMP(q->y + i, 0, q->end_y);
        const Av1Frame* f = after;
        if (y < q->stripe_start || y > q->stripe_end) {
            f = before;
            y = y < q->stripe_start ? MAX(q->stripe_start - 2, y) : MIN(q->stripe_end + 2, y);
        }
        const u16* in   = f->plane[q->plane] + y * f->stride[q->plane];
        const int first = MAX(-3, -q->x), last = MIN(q->w + 3, q->end_x - q->x + 1);
        memcpy(o + 3 + first, in + q->x + first, (size_t)(last - first) * sizeof *o);
        for (int k = -3; k < first; k++)
            o[3 + k] = in[0];
        for (int k = last; k < q->w + 3; k++)
            o[3 + k] = in[q->end_x];
    }
}

/**
 * Filter a part with the two filters of a Wiener unit (section 7.17.4).
 * @param k (Work*)
 * @param q (const Part*)
 * @param u (const Av1LrUnit*)
 * @param out (Av1Frame*)
 * @return (void)
 */
static void wiener(Work* k, const Part* q, const Av1LrUnit* u, Av1Frame* out) {
    const int depth = out->depth, first = depth == 12 ? 5 : 3, second = depth == 12 ? 9 : 11;
    const int offset = 1 << (depth + 7 - first - 1), limit = (1 << (depth + 8 - first)) - 1;
    const int max = (1 << depth) - 1;
    int taps[2][4];
    for (int i = 0; i < 2; i++) {
        for (int j = 0; j < 3; j++)
            taps[i][j] = u->wiener[i][j];
        taps[i][3] = 128 - 2 * (taps[i][0] + taps[i][1] + taps[i][2]);
    }
    const int *v = taps[0], *h = taps[1];
    for (int y = 0; y < q->h + 6; y++) {
        const u16* in = k->in + y * STRIDE;
        i16* o        = k->mid + y * STRIDE;
        for (int x = 0; x < q->w; x++) {
            const int sum =
                (h[0] * (in[x] + in[x + 6]) + h[1] * (in[x + 1] + in[x + 5]) +
                 h[2] * (in[x + 2] + in[x + 4]) + h[3] * in[x + 3] + (1 << (first - 1))) >>
                first;
            o[x] = (i16)CLAMP(sum, -offset, limit - offset);
        }
    }
    for (int y = 0; y < q->h; y++) {
        const i16* in = k->mid + y * STRIDE;
        u16* o        = out->plane[q->plane] + (q->y + y) * out->stride[q->plane] + q->x;
        for (int x = 0; x < q->w; x++) {
            const int sum =
                v[0] * (in[x] + in[x + 6 * STRIDE]) + v[1] * (in[x + STRIDE] + in[x + 5 * STRIDE]) +
                v[2] * (in[x + 2 * STRIDE] + in[x + 4 * STRIDE]) + v[3] * in[x + 3 * STRIDE];
            o[x] = clip_sample((sum + (1 << (second - 1))) >> second, max);
        }
    }
}

/**
 * Add up all samples above and left of each, and their squares.
 * @param k (Work*)
 * @param w (int)
 * @param h (int)
 * @return (void)
 */
static void add_up(Work* k, int w, int h) {
    enum { WIDE = UNIT_W + 1 };

    memset(k->sums, 0, (size_t)(w + 1) * sizeof *k->sums);
    memset(k->squares, 0, (size_t)(w + 1) * sizeof *k->squares);
    for (int y = 0; y < h; y++) {
        u32 sum = 0, square = 0;
        u32 *s = k->sums + (y + 1) * WIDE, *q = k->squares + (y + 1) * WIDE;
        s[0] = q[0] = 0;
        for (int x = 0; x < w; x++) {
            const u32 v = k->in[y * STRIDE + x];
            sum += v;
            square += v * v;
            s[x + 1] = s[x + 1 - WIDE] + sum;
            q[x + 1] = q[x + 1 - WIDE] + square;
        }
    }
}

/**
 * Do one pass of the self guided filter (section 7.17.3).
 * @param k (Work*)
 * @param q (const Part*)
 * @param pass (int)
 * @param r (int)
 * @param eps (int)
 * @param depth (int)
 * @param out (i32*)
 * @return (void)
 */
static void box_filter(Work* k, const Part* q, int pass, int r, int eps, int depth, i32* out) {
    enum { WIDE = UNIT_W + 1 };

    const int n = (2 * r + 1) * (2 * r + 1), up = depth - 8;
    const u32 n2e = (u32)(n * n * eps), s = ((1u << 20) + n2e / 2) / n2e;
    const u32 one_over = (u32)((1 << 12) + n / 2) / (u32)n;
    for (int y = -1; y <= q->h; y++) {
        if (pass == 0 && !(y & 1))
            continue;
        for (int x = -1; x <= q->w; x++) {
            const int top = (y + 3 - r) * WIDE, end = (y + 4 + r) * WIDE, l = x + 3 - r,
                      e = x + 4 + r;
            u32 a       = k->squares[end + e] - k->squares[end + l] - k->squares[top + e] +
                    k->squares[top + l];
            const u32 b = k->sums[end + e] - k->sums[end + l] - k->sums[top + e] + k->sums[top + l];
            a           = up ? (a + (1u << (2 * up - 1))) >> (2 * up) : a;
            const u32 d = up ? (b + (1u << (up - 1))) >> up : b;
            const u32 p = a * (u32)n > d * d ? a * (u32)n - d * d : 0;
            const u32 z = (u32)(((u64)p * s + (1u << 19)) >> 20);
            const u32 a2 = z >= 255 ? 256 : z ? ((z << 8) + z / 2) / (z + 1) : 1;
            const int at = (y + 1) * STRIDE + x + 1;
            k->a[at]     = (i32)a2;
            k->b[at]     = (i32)(((256 - a2) * b * one_over + (1 << 11)) >> 12);
        }
    }
    for (int y = 0; y < q->h; y++) {
        const i32 *a = k->a + (y + 1) * STRIDE + 1, *b = k->b + (y + 1) * STRIDE + 1;
        const u16* in = k->in + (y + 3) * STRIDE + 3;
        for (int x = 0; x < q->w; x++) {
            i32 sa, sb;
            int shift = 5;
#define CROSS(v, i) ((v)[x - STRIDE + (i)] + (v)[x + STRIDE + (i)])
            if (pass) {
                sa = 4 * (a[x] + a[x - 1] + a[x + 1] + CROSS(a, 0)) +
                     3 * (CROSS(a, -1) + CROSS(a, 1));
                sb = 4 * (b[x] + b[x - 1] + b[x + 1] + CROSS(b, 0)) +
                     3 * (CROSS(b, -1) + CROSS(b, 1));
            } else if (y & 1) {
                sa    = 6 * a[x] + 5 * (a[x - 1] + a[x + 1]);
                sb    = 6 * b[x] + 5 * (b[x - 1] + b[x + 1]);
                shift = 4;
            } else {
                sa = 6 * CROSS(a, 0) + 5 * (CROSS(a, -1) + CROSS(a, 1));
                sb = 6 * CROSS(b, 0) + 5 * (CROSS(b, -1) + CROSS(b, 1));
            }
#undef CROSS
            const int bits      = 8 + shift - 4;
            out[y * STRIDE + x] = (sa * in[x] + sb + (1 << (bits - 1))) >> bits;
        }
    }
}

/**
 * Filter a part with the self guided filter (section 7.17.2).
 * @param k (Work*)
 * @param q (const Part*)
 * @param u (const Av1LrUnit*)
 * @param out (Av1Frame*)
 * @return (void)
 */
static void self_guided(Work* k, const Part* q, const Av1LrUnit* u, Av1Frame* out) {
    static const u8 params[16][4] = {{2, 12, 1, 4},  {2, 15, 1, 6},  {2, 18, 1, 8},  {2, 21, 1, 9},
                                     {2, 24, 1, 10}, {2, 29, 1, 11}, {2, 36, 1, 12}, {2, 45, 1, 13},
                                     {2, 56, 1, 14}, {2, 68, 1, 15}, {0, 0, 1, 5},   {0, 0, 1, 8},
                                     {0, 0, 1, 11},  {0, 0, 1, 14},  {2, 30, 0, 0},  {2, 75, 0, 0}};
    const u8* set                 = params[u->set];
    const int max = (1 << out->depth) - 1, w0 = u->xqd[0], w1 = u->xqd[1], w2 = 128 - w0 - w1;
    add_up(k, q->w + 6, q->h + 6);
    for (int pass = 0; pass < 2; pass++)
        if (set[2 * pass])
            box_filter(k, q, pass, set[2 * pass], set[2 * pass + 1], out->depth, k->flat[pass]);
    for (int y = 0; y < q->h; y++) {
        const u16* in = k->in + (y + 3) * STRIDE + 3;
        const i32 *f0 = k->flat[0] + y * STRIDE, *f1 = k->flat[1] + y * STRIDE;
        u16* o = out->plane[q->plane] + (q->y + y) * out->stride[q->plane] + q->x;
        for (int x = 0; x < q->w; x++) {
            const int v   = in[x] << 4;
            const int sum = w1 * v + w0 * (set[0] ? f0[x] : v) + w2 * (set[2] ? f1[x] : v);
            o[x]          = clip_sample((sum + (1 << 10)) >> 11, max);
        }
    }
}

/**
 * Restore a plane: unit by unit, and in each stripe by stripe of 64 rows of luma.
 * @param d (Av1Decoder*)
 * @param k (Work*)
 * @param plane (int)
 * @param before (const Av1Frame*)
 * @param after (const Av1Frame*)
 * @param out (Av1Frame*)
 * @return (void)
 */
static void restore_plane(Av1Decoder* d, Work* k, int plane, const Av1Frame* before,
                          const Av1Frame* after, Av1Frame* out) {
    const int ss_x = plane ? out->ss_x : 0, ss_y = plane ? out->ss_y : 0,
              size = d->h.lr_size[plane];
    const int w = (out->width + ss_x) >> ss_x, h = (out->height + ss_y) >> ss_y;
    for (int y = 0, stripe = 0; y < h; stripe++) {
        Part q        = {.plane        = plane,
                         .y            = y,
                         .stripe_start = (stripe * 64 - 8) >> ss_y,
                         .end_x        = w - 1,
                         .end_y        = h - 1};
        q.stripe_end  = q.stripe_start + (64 >> ss_y) - 1;
        q.h           = MIN(q.stripe_end, h - 1) - y + 1;
        const int row = MIN(d->lr_rows[plane] - 1, (y + (8 >> ss_y)) / size);
        for (int col = 0; col < d->lr_cols[plane]; col++) {
            const Av1LrUnit* u = &d->lr[plane][row * d->lr_cols[plane] + col];
            q.x                = col * size;
            q.w                = (col + 1 < d->lr_cols[plane] ? q.x + size : w) - q.x;
            if (u->type == RESTORE_NONE)
                continue;
            take_part(&q, before, after, k->in);
            if (u->type == RESTORE_WIENER)
                wiener(k, &q, u, out);
            else
                self_guided(k, &q, u, out);
        }
        y += q.h;
    }
}

/**
 * Restore the current frame into out, which is a copy of cdef.
 * @param d (Av1Decoder*)
 * @param deblocked (const Av1Frame*)
 * @param cdef (const Av1Frame*)
 * @param out (Av1Frame*)
 * @return (void)
 */
void av1_restore(Av1Decoder* d, const Av1Frame* deblocked, const Av1Frame* cdef, Av1Frame* out) {
    Work* k = xmalloc(sizeof *k);
    for (int p = 0; p < out->planes; p++)
        if (d->h.lr_type[p] != RESTORE_NONE)
            restore_plane(d, k, p, deblocked, cdef, out);
    free(k);
}
