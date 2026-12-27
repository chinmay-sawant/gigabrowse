#include "av1.h"

enum { STACK_MOST = 8, CLOSE_WEIGHT = 640 };

/**
 * Tell whether two vectors are the same.
 * @param a (Mv)
 * @param b (Mv)
 * @return (bool)
 */
static bool same(Mv a, Mv b) { return a.y == b.y && a.x == b.x; }

/**
 * Take the precision off a vector that the frame does not allow.
 * @param h (const Av1Head*)
 * @param mv (Mv)
 * @return (Mv)
 */
static Mv lower_precision(const Av1Head* h, Mv mv) {
    i16* part[2] = {&mv.y, &mv.x};
    if (h->hp_mv)
        return mv;
    for (int i = 0; i < 2; i++) {
        const int v = *part[i];
        if (h->integer_mv) {
            const int whole = ((abs(v) + 3) >> 3) * 8;
            *part[i]        = (i16)(v > 0 ? whole : -whole);
        } else if (v & 1)
            *part[i] = (i16)(v > 0 ? v - 1 : v + 1);
    }
    return mv;
}

/**
 * Return the motion that the whole frame has where the block is.
 * @param t (const Av1Tile*)
 * @param ref (int)
 * @return (Mv)
 */
static Mv global_motion(const Av1Tile* t, int ref) {
    if (ref <= INTRA_FRAME || t->h->gm_type[ref] == GM_IDENTITY)
        return (Mv){0, 0};
    const i32* m = t->f->gm[ref];
    i64 y = m[0] >> 13, x = m[1] >> 13;
    if (t->h->gm_type[ref] != GM_TRANSLATION) {
        const i64 cx = t->col * 4 + t->bw4 * 2 - 1, cy = t->row * 4 + t->bh4 * 2 - 1;
        const i64 xc = (m[2] - (1 << 16)) * cx + m[3] * cy + m[0];
        const i64 yc = m[4] * cx + (m[5] - (1 << 16)) * cy + m[1];
        const int hp = t->h->hp_mv;
        y            = round2_signed(yc, 14 - hp) * (2 - hp);
        x            = round2_signed(xc, 14 - hp) * (2 - hp);
    }
    return lower_precision(t->h, (Mv){(i16)CLAMP(y, -32768, 32767), (i16)CLAMP(x, -32768, 32767)});
}

/**
 * Add a candidate, or its weight to the one that is the same.
 * @param t (Av1Tile*)
 * @param a (Mv)
 * @param b (Mv)
 * @param compound (bool)
 * @param weight (int)
 * @return (void)
 */
static void add_candidate(Av1Tile* t, Mv a, Mv b, bool compound, int weight) {
    for (int i = 0; i < t->stack_n; i++)
        if (same(t->stack[i][0], a) && (!compound || same(t->stack[i][1], b))) {
            t->weight[i] += weight;
            return;
        }
    if (t->stack_n >= STACK_MOST)
        return;
    t->stack[t->stack_n][0] = a;
    t->stack[t->stack_n][1] = b;
    t->weight[t->stack_n++] = weight;
}

/**
 * Look at a block that is decoded already.
 * @param t (Av1Tile*)
 * @param row (int)
 * @param col (int)
 * @param compound (bool)
 * @param weight (int)
 * @return (void)
 */
static void add_ref_mv(Av1Tile* t, int row, int col, bool compound, int weight) {
    const Av1Block *c = av1_at(t, row, col), *b = t->b;
    const u8* gm = t->h->gm_type;
    if (!c->is_inter)
        return;
    const bool large  = MIN(BW4(c->size), BH4(c->size)) >= 2;
    const bool new_mv = c->y_mode == NEWMV || c->y_mode == NEW_NEWMV || c->y_mode == NEAR_NEWMV ||
                        c->y_mode == NEW_NEARMV || c->y_mode == NEAREST_NEWMV ||
                        c->y_mode == NEW_NEARESTMV;
    const bool global = c->y_mode == GLOBALMV || c->y_mode == GLOBAL_GLOBALMV;
    if (compound) {
        if (c->ref[0] != b->ref[0] || c->ref[1] != b->ref[1])
            return;
        Mv mv[2];
        for (int i = 0; i < 2; i++)
            mv[i] = lower_precision(t->h, c->y_mode == GLOBAL_GLOBALMV && large &&
                                                  gm[b->ref[i]] > GM_TRANSLATION
                                              ? t->global_mv[i]
                                              : c->mv[i]);
        t->found = true;
        add_candidate(t, mv[0], mv[1], true, weight);
        t->new_mv_count += new_mv;
        return;
    }
    for (int list = 0; list < 2; list++) {
        if (c->ref[list] != b->ref[0])
            continue;
        const Mv mv =
            global && large && gm[b->ref[0]] > GM_TRANSLATION ? t->global_mv[0] : c->mv[list];
        t->new_mv_count += new_mv;
        t->found = true;
        add_candidate(t, lower_precision(t->h, mv), (Mv){0, 0}, false, weight);
    }
}

/**
 * Look along the row above or, with left, the column to the left; far: in units of 4 samples.
 * @param t (Av1Tile*)
 * @param left (bool)
 * @param far (int)
 * @param compound (bool)
 * @return (void)
 */
static void scan_line(Av1Tile* t, bool left, int far, bool compound) {
    const int size = left ? t->bh4 : t->bw4;
    const int end  = MIN(MIN(size, left ? t->f->mi_rows - t->row : t->f->mi_cols - t->col), 16);
    int row = left ? 0 : -far, col = left ? -far : 0;
    if (far > 1) {
        row += left ? 1 - (t->row & 1) : t->row & 1;
        col += left ? t->col & 1 : 1 - (t->col & 1);
    }
    for (int i = 0; i < end;) {
        const int r = t->row + row + (left ? i : 0), c = t->col + col + (left ? 0 : i);
        if (!av1_inside(t, r, c))
            break;
        const int other = av1_at(t, r, c)->size;
        int len         = MIN(size, left ? BH4(other) : BW4(other));
        if ((left ? -col : -row) > 1)
            len = MAX(2, len);
        if (size >= 16)
            len = MAX(4, len);
        add_ref_mv(t, r, c, compound, len * 2);
        i += len;
    }
}

/**
 * Look at one block that may not be decoded yet.
 * @param t (Av1Tile*)
 * @param row (int)
 * @param col (int)
 * @param compound (bool)
 * @return (void)
 */
static void scan_point(Av1Tile* t, int row, int col, bool compound) {
    if (av1_inside(t, t->row + row, t->col + col) && av1_at(t, t->row + row, t->col + col))
        add_ref_mv(t, t->row + row, t->col + col, compound, 4);
}

/**
 * Stretch a vector from one distance in time to another.
 * @param mv (Mv)
 * @param num (int)
 * @param den (int)
 * @return (Mv)
 */
static Mv project(Mv mv, int num, int den) {
    static const u16 div[32] = {0,    16384, 8192, 5461, 4096, 3276, 2730, 2340, 2048, 1820, 1638,
                                1489, 1365,  1260, 1170, 1092, 1024, 963,  910,  862,  819,  780,
                                744,  712,   682,  655,  630,  606,  585,  564,  546,  528};
    const int scale          = CLAMP(num, -31, 31) * div[MIN(den, 31)];
    const i64 y = round2_signed((i64)mv.y * scale, 14), x = round2_signed((i64)mv.x * scale, 14);
    return (Mv){(i16)CLAMP(y, -16383, 16383), (i16)CLAMP(x, -16383, 16383)};
}

/**
 * Add what an earlier frame's motion says of a place in or beside the block.
 * @param t (Av1Tile*)
 * @param dy (int)
 * @param dx (int)
 * @param compound (bool)
 * @return (void)
 */
static void add_temporal(Av1Tile* t, int dy, int dx, bool compound) {
    const Av1Decoder* d = t->d;
    const int row = (t->row + dy) | 1, col = (t->col + dx) | 1;
    if (!av1_inside(t, row, col))
        return;
    const bool first = !dy && !dx;
    if (first)
        t->zero_ctx = 1;
    const int at = (row >> 1) * (t->f->mi_cols >> 1) + (col >> 1);
    if (!d->tpl_dist[at])
        return;
    Mv mv[2] = {{0, 0}, {0, 0}};
    bool far = false;
    for (int i = 0; i < 1 + compound; i++) {
        const int dist = av1_distance(t->s, t->h->order, t->f->orders[t->b->ref[i]]);
        mv[i]          = lower_precision(t->h, project(d->tpl_mv[at], dist, d->tpl_dist[at]));
        far |= abs(mv[i].y - t->global_mv[i].y) >= 16 || abs(mv[i].x - t->global_mv[i].x) >= 16;
    }
    if (first)
        t->zero_ctx = far;
    add_candidate(t, mv[0], mv[1], compound, 2);
}

/**
 * Look at the motion of earlier frames in and around the block.
 * @param t (Av1Tile*)
 * @param compound (bool)
 * @return (void)
 */
static void scan_temporal(Av1Tile* t, bool compound) {
    const int w = t->bw4, h = t->bh4, step_w = w >= 16 ? 4 : 2, step_h = h >= 16 ? 4 : 2;
    for (int y = 0; y < MIN(h, 16); y += step_h)
        for (int x = 0; x < MIN(w, 16); x += step_w)
            add_temporal(t, y, x, compound);
    if (h < 2 || h >= 16 || w < 2 || w >= 16)
        return;
    const int around[3][2] = {{h, -2}, {h, w}, {h - 2, w}};
    for (int i = 0; i < 3; i++) {
        const int y = (t->row & 15) + around[i][0], x = (t->col & 15) + around[i][1];
        if (y < 16 && x >= 0 && x < 16)
            add_temporal(t, around[i][0], around[i][1], compound);
    }
}

/**
 * Project the motion of one reference into the current frame; false when it has none to give.
 * @param d (Av1Decoder*)
 * @param src (int)
 * @param sign (int)
 * @return (bool)
 */
static bool project_frame(Av1Decoder* d, int src, int sign) {
    const Av1Frame *f = d->cur, *r = d->slot[d->h.ref_idx[src - 1]];
    const int w8 = f->mi_cols >> 1, h8 = f->mi_rows >> 1;
    if (r->mi_rows != f->mi_rows || r->mi_cols != f->mi_cols || !r->mf_ref ||
        r->type == FRAME_KEY || r->type == FRAME_INTRA_ONLY)
        return false;
    const int to_cur = av1_distance(&d->seq, f->orders[src], d->h.order);
    if (abs(to_cur) > 31)
        return true;
    for (int y = 0; y < h8; y++)
        for (int x = 0; x < w8; x++) {
            const int from = r->mf_ref[y * w8 + x];
            if (from <= INTRA_FRAME)
                continue;
            const int dist = av1_distance(&d->seq, f->orders[src], r->orders[from]);
            if (dist > 31 || dist <= 0)
                continue;
            const Mv mv = r->mf_mv[y * w8 + x], p = project(mv, to_cur * sign, dist);
            const int py = y + sign * (p.y >= 0 ? p.y >> 6 : -(-p.y >> 6));
            const int px = x + sign * (p.x >= 0 ? p.x >> 6 : -(-p.x >> 6));
            if (py < 0 || py >= h8 || py >> 3 != y >> 3 || px < 0 || px >= w8 ||
                px < (x & ~7) - 8 || px >= (x & ~7) + 16)
                continue;
            d->tpl_mv[py * w8 + px]   = mv;
            d->tpl_dist[py * w8 + px] = (i8)dist;
        }
    return true;
}

/**
 * Estimate the motion at every 8x8 of the current frame from that of its references.
 * @param d (Av1Decoder*)
 * @return (void)
 */
void av1_motion_field(Av1Decoder* d) {
    static const u8 later[3] = {BWDREF_FRAME, ALTREF2_FRAME, ALTREF_FRAME};
    const Av1Frame* f        = d->cur;
    const size_t cells       = (size_t)(f->mi_cols >> 1) * (size_t)(f->mi_rows >> 1);
    d->tpl_mv                = xcalloc(cells, sizeof(Mv));
    d->tpl_dist              = xcalloc(cells, 1);
    if (d->slot[d->h.ref_idx[0]]->orders[ALTREF_FRAME] != f->orders[GOLDEN_FRAME])
        project_frame(d, LAST_FRAME, -1);
    int left = 1;
    for (int i = 0; i < 3; i++)
        if (av1_distance(&d->seq, f->orders[later[i]], d->h.order) > 0 && (i < 2 || left >= 0))
            left -= project_frame(d, later[i], 1);
    if (left >= 0)
        project_frame(d, LAST2_FRAME, -1);
}

/**
 * Keep the motion of the finished frame for later ones.
 * @param d (Av1Decoder*)
 * @return (void)
 */
void av1_motion_store(Av1Decoder* d) {
    Av1Frame* f = d->cur;
    if (d->h.intra || !d->seq.ref_mvs)
        return;
    const int w8 = f->mi_cols >> 1, h8 = f->mi_rows >> 1;
    f->mf_ref = xcalloc((size_t)w8 * (size_t)h8, 1);
    f->mf_mv  = xcalloc((size_t)w8 * (size_t)h8, sizeof(Mv));
    for (int y = 0; y < h8; y++)
        for (int x = 0; x < w8; x++) {
            const Av1Block* b = d->mi[(2 * y + 1) * d->mi_stride + 2 * x + 1];
            for (int i = 0; i < 2; i++) {
                const int ref = b->ref[i];
                if (ref <= INTRA_FRAME || av1_distance(&d->seq, f->orders[ref], d->h.order) >= 0 ||
                    abs(b->mv[i].y) > 4095 || abs(b->mv[i].x) > 4095)
                    continue;
                f->mf_ref[y * w8 + x] = (i8)ref;
                f->mf_mv[y * w8 + x]  = b->mv[i];
            }
        }
}

/**
 * Sort candidates by weight, those of the same weight staying in order.
 * @param t (Av1Tile*)
 * @param start (int)
 * @param end (int)
 * @return (void)
 */
static void sort_stack(Av1Tile* t, int start, int end) {
    for (int i = start + 1; i < end; i++)
        for (int k = i; k > start && t->weight[k - 1] < t->weight[k]; k--) {
            const Mv a = t->stack[k][0], b = t->stack[k][1];
            const int w = t->weight[k];
            memcpy(t->stack[k], t->stack[k - 1], sizeof t->stack[k]);
            t->weight[k]       = t->weight[k - 1];
            t->stack[k - 1][0] = a;
            t->stack[k - 1][1] = b;
            t->weight[k - 1]   = w;
        }
}

typedef struct Extra {
    Mv same[2][2], other[2][2];
    int same_n[2], other_n[2];
} Extra;

/**
 * Take vectors of a neighbour that point to other frames.
 * @param t (Av1Tile*)
 * @param c (const Av1Block*)
 * @param compound (bool)
 * @param e (Extra*)
 * @return (void)
 */
static void add_extra(Av1Tile* t, const Av1Block* c, bool compound, Extra* e) {
    const bool* bias = t->h->sign_bias;
    for (int k = 0; k < 2; k++) {
        const int ref = c->ref[k];
        if (ref <= INTRA_FRAME)
            continue;
        for (int list = 0; list < 1 + compound; list++) {
            const int want  = t->b->ref[list];
            Mv mv           = c->mv[k];
            const bool flip = bias[ref] != bias[MAX(want, 0)];
            if (compound && ref == want && e->same_n[list] < 2) {
                e->same[list][e->same_n[list]++] = mv;
                continue;
            }
            if (flip)
                mv = (Mv){(i16)-mv.y, (i16)-mv.x};
            if (compound) {
                if (e->other_n[list] < 2)
                    e->other[list][e->other_n[list]++] = mv;
                continue;
            }
            int i = 0;
            while (i < t->stack_n && !same(t->stack[i][0], mv))
                i++;
            if (i == t->stack_n) {
                t->stack[i][0] = mv;
                t->weight[i]   = 2;
                t->stack_n++;
            }
        }
    }
}

/**
 * Fill the list up to two candidates.
 * @param t (Av1Tile*)
 * @param compound (bool)
 * @return (void)
 */
static void extra_search(Av1Tile* t, bool compound) {
    Extra e      = {0};
    const int w4 = MIN(MIN(16, t->bw4), t->f->mi_cols - t->col);
    const int h4 = MIN(MIN(16, t->bh4), t->f->mi_rows - t->row), n = MIN(w4, h4);
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < n && t->stack_n < 2;) {
            const int row = pass ? t->row + i : t->row - 1, col = pass ? t->col - 1 : t->col + i;
            if (!av1_inside(t, row, col))
                break;
            const Av1Block* c = av1_at(t, row, col);
            add_extra(t, c, compound, &e);
            i += pass ? BH4(c->size) : BW4(c->size);
        }
    if (!compound) {
        for (int i = t->stack_n; i < 2; i++)
            t->stack[i][0] = t->global_mv[0];
        return;
    }
    Mv both[2][2];
    for (int list = 0; list < 2; list++) {
        int n2 = 0;
        for (int i = 0; i < e.same_n[list]; i++)
            both[n2++][list] = e.same[list][i];
        for (int i = 0; i < e.other_n[list] && n2 < 2; i++)
            both[n2++][list] = e.other[list][i];
        while (n2 < 2)
            both[n2++][list] = t->global_mv[list];
    }
    int first = 0;
    if (t->stack_n == 1)
        first = same(both[0][0], t->stack[0][0]) && same(both[0][1], t->stack[0][1]);
    for (int i = first; t->stack_n < 2; i++) {
        memcpy(t->stack[t->stack_n], both[i], sizeof both[i]);
        t->weight[t->stack_n++] = 2;
    }
}

/**
 * Limit one part of a vector to where the frame ends.
 * @param v (int)
 * @param at4 (int)
 * @param size4 (int)
 * @param all4 (int)
 * @return (i16)
 */
static i16 clamp_part(int v, int at4, int size4, int all4) {
    const int border = 128 + size4 * 4 * 8;
    const int low = -(at4 * 32) - border, high = (all4 - size4 - at4) * 32 + border;
    return (i16)CLAMP(v, low, high);
}

/**
 * Work out the contexts that the list gives, and keep its vectors near the frame.
 * @param t (Av1Tile*)
 * @param compound (bool)
 * @param close (int)
 * @param total (int)
 * @param new_count (int)
 * @return (void)
 */
static void finish_stack(Av1Tile* t, bool compound, int close, int total, int new_count) {
    for (int i = 0; i < t->stack_n; i++) {
        t->drl_ctx[i] = 0;
        if (i + 1 < t->stack_n)
            t->drl_ctx[i] = t->weight[i] < CLOSE_WEIGHT ? 2 : t->weight[i + 1] < CLOSE_WEIGHT;
        for (int list = 0; list < 1 + compound; list++) {
            Mv* mv = &t->stack[i][list];
            mv->y  = clamp_part(mv->y, t->row, t->bh4, t->f->mi_rows);
            mv->x  = clamp_part(mv->x, t->col, t->bw4, t->f->mi_cols);
        }
    }
    t->new_ctx = close ? 2 * close + 1 - (new_count > 0) : MIN(total, 1);
    t->ref_ctx = close == 0 ? total : close == 1 ? 2 + total : 5;
}

/**
 * Collect the motion vectors a block is likely to have, best first.
 * @param t (Av1Tile*)
 * @param compound (bool)
 * @return (void)
 */
void av1_find_mv_stack(Av1Tile* t, bool compound) {
    t->stack_n = t->new_mv_count = 0;
    t->zero_ctx                  = 0;
    for (int i = 0; i < 1 + compound; i++)
        t->global_mv[i] = global_motion(t, t->b->ref[i]);
    t->found = false;
    scan_line(t, false, 1, compound);
    bool above = t->found, left;
    t->found   = false;
    scan_line(t, true, 1, compound);
    left     = t->found;
    t->found = false;
    if (MAX(t->bw4, t->bh4) <= 16)
        scan_point(t, -1, t->bw4, compound);
    above |= t->found;
    const int close = above + left, nearest = t->stack_n, new_count = t->new_mv_count;
    for (int i = 0; i < nearest; i++)
        t->weight[i] += CLOSE_WEIGHT;
    if (t->h->ref_mvs)
        scan_temporal(t, compound);
    t->found = false;
    scan_point(t, -1, -1, compound);
    above |= t->found;
    for (int far = 3; far <= 5; far += 2) {
        t->found = false;
        if (far == 3 || t->bh4 > 1)
            scan_line(t, false, far, compound);
        above |= t->found;
        t->found = false;
        if (far == 3 || t->bw4 > 1)
            scan_line(t, true, far, compound);
        left |= t->found;
    }
    sort_stack(t, 0, nearest);
    sort_stack(t, nearest, t->stack_n);
    if (t->stack_n < 2)
        extra_search(t, compound);
    finish_stack(t, compound, close, above + left, new_count);
}

/**
 * Tell whether a block above or to the left has a motion of its own.
 * @param t (const Av1Tile*)
 * @return (bool)
 */
bool av1_overlappable(const Av1Tile* t) {
    for (int x = t->col; t->up && x < MIN(t->f->mi_cols, t->col + t->bw4); x += 2)
        if (av1_at(t, t->row - 1, x | 1)->ref[0] > INTRA_FRAME)
            return true;
    for (int y = t->row; t->left && y < MIN(t->f->mi_rows, t->row + t->bh4); y += 2)
        if (av1_at(t, y | 1, t->col - 1)->ref[0] > INTRA_FRAME)
            return true;
    return false;
}

/**
 * Take the motion of a neighbour as a sample of the warp.
 * @param t (Av1Tile*)
 * @param dy (int)
 * @param dx (int)
 * @return (void)
 */
static void add_sample(Av1Tile* t, int dy, int dx) {
    const int row = t->row + dy, col = t->col + dx;
    if (t->samples_scanned >= 8 || !av1_inside(t, row, col))
        return;
    const Av1Block* c = av1_at(t, row, col);
    if (!c || c->ref[0] != t->b->ref[0] || c->ref[1] != -1)
        return;
    const int w4 = BW4(c->size), h4 = BH4(c->size);
    const int y = (row & ~(h4 - 1)) * 4 + h4 * 2 - 1, x = (col & ~(w4 - 1)) * 4 + w4 * 2 - 1;
    const int size = 4 * MAX(t->bw4, t->bh4), limit = CLAMP(size, 16, 112);
    const Mv a = c->mv[0], b = t->b->mv[0];
    const bool valid = abs(a.y - b.y) + abs(a.x - b.x) <= limit;
    t->samples_scanned++;
    if (!valid && t->samples_scanned > 1)
        return;
    memcpy(t->samples[t->samples_n], (int[4]){y * 8, x * 8, y * 8 + a.y, x * 8 + a.x},
           sizeof t->samples[0]);
    t->samples_n += valid;
}

/**
 * Collect the motion around the block that a warp could follow.
 * @param t (Av1Tile*)
 * @return (void)
 */
void av1_find_warp_samples(Av1Tile* t) {
    bool top_left = true, top_right = true;
    t->samples_n = t->samples_scanned = 0;
    if (t->up) {
        const int w = BW4(t->up->size);
        if (t->bw4 <= w) {
            const int offset = -(t->col & (w - 1));
            top_left &= offset >= 0;
            top_right &= offset + w <= t->bw4;
            add_sample(t, -1, 0);
        } else
            for (int i = 0; i < MIN(t->bw4, t->f->mi_cols - t->col);
                 i += MIN(t->bw4, BW4(av1_at(t, t->row - 1, t->col + i)->size)))
                add_sample(t, -1, i);
    }
    if (t->left) {
        const int h = BH4(t->left->size);
        if (t->bh4 <= h) {
            top_left &= (t->row & (h - 1)) == 0;
            add_sample(t, 0, -1);
        } else
            for (int i = 0; i < MIN(t->bh4, t->f->mi_rows - t->row);
                 i += MIN(t->bh4, BH4(av1_at(t, t->row + i, t->col - 1)->size)))
                add_sample(t, i, -1);
    }
    if (top_left)
        add_sample(t, -1, -1);
    if (top_right && MAX(t->bw4, t->bh4) <= 16)
        add_sample(t, -1, t->bw4);
    if (!t->samples_n && t->samples_scanned)
        t->samples_n = 1;
}
