#include "av1.h"
#include <assert.h>

enum {
    OBU_SEQUENCE = 1,
    OBU_DELIMITER,
    OBU_HEADER,
    OBU_TILES,
    OBU_METADATA,
    OBU_FRAME,
    OBU_REDUNDANT_HEADER
};

static_assert(offsetof(Av1Cdfs, coef) == 2 * 3886, "as many as tools/gen_av1_tables.c writes");
static_assert(sizeof(Av1CoefCdfs) == 2 * 3999, "as many as tools/gen_av1_tables.c writes");

const u8 av1_bw_log2[BLOCK_SIZES] = {0, 0, 1, 1, 1, 2, 2, 2, 3, 3, 3,
                                     4, 4, 4, 5, 5, 0, 2, 1, 3, 2, 4};
const u8 av1_bh_log2[BLOCK_SIZES] = {0, 1, 0, 1, 2, 1, 2, 3, 2, 3, 4,
                                     3, 4, 5, 4, 5, 2, 0, 3, 1, 4, 2};
const u8 av1_tw_log2[TX_SIZES]    = {2, 3, 4, 5, 6, 2, 3, 3, 4, 4, 5, 5, 6, 2, 4, 3, 5, 4, 6};
const u8 av1_th_log2[TX_SIZES]    = {2, 3, 4, 5, 6, 3, 2, 4, 3, 5, 4, 6, 5, 4, 2, 5, 3, 6, 4};

/**
 * Return the size a block has in a plane; BLOCK_INVALID when it has no such.
 * @param size (int)
 * @param ss_x (int)
 * @param ss_y (int)
 * @return (int)
 */
int av1_plane_size(int size, int ss_x, int ss_y) {
    static u8 const sizes[6][6] = {
        {BLOCK_4X4, BLOCK_4X8, BLOCK_4X16, BLOCK_INVALID, BLOCK_INVALID, BLOCK_INVALID},
        {BLOCK_8X4, BLOCK_8X8, BLOCK_8X16, BLOCK_8X32, BLOCK_INVALID, BLOCK_INVALID},
        {BLOCK_16X4, BLOCK_16X8, BLOCK_16X16, BLOCK_16X32, BLOCK_16X64, BLOCK_INVALID},
        {BLOCK_INVALID, BLOCK_32X8, BLOCK_32X16, BLOCK_32X32, BLOCK_32X64, BLOCK_INVALID},
        {BLOCK_INVALID, BLOCK_INVALID, BLOCK_64X16, BLOCK_64X32, BLOCK_64X64, BLOCK_64X128},
        {BLOCK_INVALID, BLOCK_INVALID, BLOCK_INVALID, BLOCK_INVALID, BLOCK_128X64, BLOCK_128X128}};
    const int w = MAX(av1_bw_log2[size] - ss_x, 0), h = MAX(av1_bh_log2[size] - ss_y, 0);
    return ss_x && !ss_y && av1_bw_log2[size] < av1_bh_log2[size] ? BLOCK_INVALID : sizes[w][h];
}

/**
 * Return the quantizer index of a segment.
 * @param d (const Av1Decoder*)
 * @param segment (int)
 * @param base (int)
 * @return (int)
 */
int av1_qindex(const Av1Decoder* d, int segment, int base) {
    if (!av1_feature(d, segment, SEG_ALT_Q))
        return base;
    const int q = base + d->cur->seg.data[segment][SEG_ALT_Q];
    return CLAMP(q, 0, 255);
}

/**
 * Give a frame memory for its samples: whole superblocks, so that blocks may reach over its edge.
 * @param f (Av1Frame*)
 * @param width (int)
 * @param height (int)
 * @return (void)
 */
static void frame_alloc(Av1Frame* f, int width, int height) {
    size_t at[3] = {0}, total = 0;
    for (int p = 0; p < f->planes; p++) {
        const int ss_x = p ? f->ss_x : 0, ss_y = p ? f->ss_y : 0;
        f->stride[p] = (((width + 127) & ~127) + 32) >> ss_x;
        at[p]        = total;
        total += (size_t)f->stride[p] * (size_t)(((height + 127) & ~127) >> ss_y);
    }
    f->size = total * sizeof(u16);
    f->mem  = xmalloc(f->size);
    for (int p = 0; p < f->planes; p++)
        f->plane[p] = f->mem + at[p];
}

/**
 * Make a frame that has samples and nothing else.
 * @param width (int)
 * @param height (int)
 * @param ss_x (int)
 * @param ss_y (int)
 * @param planes (int)
 * @param depth (int)
 * @return (Av1Frame*)
 */
Av1Frame* av1_frame_new(int width, int height, int ss_x, int ss_y, int planes, int depth) {
    Av1Frame* f = xcalloc(1, sizeof *f);
    f->refs     = 1;
    f->width = f->coded_width = width;
    f->height                 = height;
    f->ss_x                   = (u8)ss_x;
    f->ss_y                   = (u8)ss_y;
    f->planes                 = (u8)planes;
    f->depth                  = (u8)depth;
    frame_alloc(f, width, height);
    return f;
}

/**
 * Copy the samples of a frame and their format.
 * @param f (const Av1Frame*)
 * @return (Av1Frame*)
 */
Av1Frame* av1_frame_copy(const Av1Frame* f) {
    Av1Frame* o    = xcalloc(1, sizeof *o);
    o->refs        = 1;
    o->width       = f->width;
    o->height      = f->height;
    o->coded_width = f->coded_width;
    o->mi_cols     = f->mi_cols;
    o->mi_rows     = f->mi_rows;
    o->ss_x        = f->ss_x;
    o->ss_y        = f->ss_y;
    o->planes      = f->planes;
    o->depth       = f->depth;
    o->size        = f->size;
    o->mem         = xmalloc(f->size);
    memcpy(o->mem, f->mem, f->size);
    for (int p = 0; p < f->planes; p++) {
        o->stride[p] = f->stride[p];
        o->plane[p]  = o->mem + (f->plane[p] - f->mem);
    }
    return o;
}

/**
 * Take a reference.
 * @param f (Av1Frame*)
 * @return (Av1Frame*)
 */
Av1Frame* av1_frame_ref(Av1Frame* f) {
    f->refs++;
    return f;
}

/**
 * Give a reference back; NULL is allowed.
 * @param f (Av1Frame*)
 * @return (void)
 */
void av1_frame_unref(Av1Frame* f) {
    if (!f || --f->refs)
        return;
    free(f->mem);
    free(f->mf_ref);
    free(f->mf_mv);
    free(f->segments);
    free(f);
}

/**
 * Give f the samples of from, which is used up.
 * @param f (Av1Frame*)
 * @param from (Av1Frame*)
 * @return (void)
 */
static void frame_take(Av1Frame* f, Av1Frame* from) {
    free(f->mem);
    f->mem = from->mem;
    memcpy(f->plane, from->plane, sizeof f->plane);
    memcpy(f->stride, from->stride, sizeof f->stride);
    f->size   = from->size;
    from->mem = NULL;
    av1_frame_unref(from);
}

/**
 * Free what only the frame in work needs.
 * @param d (Av1Decoder*)
 * @return (void)
 */
static void work_free(Av1Decoder* d) {
    free(d->mi);
    arena_free(&d->blocks);
    for (int i = 0; i < 2; i++)
        free(d->lf_tx[i]);
    for (int p = 0; p < 3; p++)
        free(d->lr[p]);
    free(d->cdef_idx);
    free(d->tpl_mv);
    free(d->tpl_dist);
    free(d->above);
    d->mi       = NULL;
    d->blocks   = (Arena){0};
    d->lf_tx[0] = d->lf_tx[1] = NULL;
    d->lr[0] = d->lr[1] = d->lr[2] = NULL;
    d->cdef_idx                    = NULL;
    d->tpl_mv                      = NULL;
    d->tpl_dist                    = NULL;
    d->above                       = NULL;
}

/**
 * Prepare the memory that the tiles of the current frame fill.
 * @param d (Av1Decoder*)
 * @return (void)
 */
static void work_start(Av1Decoder* d) {
    Av1Frame* f = d->cur;
    work_free(d);
    frame_alloc(f, f->mi_cols * 4, f->mi_rows * 4);
    d->mi_stride       = f->mi_cols;
    const size_t cells = (size_t)f->mi_cols * (size_t)f->mi_rows;
    d->mi              = xcalloc(cells, sizeof(Av1Block*));
    for (int i = 0; i < (f->planes > 1 ? 2 : 1); i++)
        d->lf_tx[i] = xcalloc(cells, 1);
    d->cdef_stride    = (f->mi_cols + 15) >> 4;
    const size_t sb64 = (size_t)d->cdef_stride * (size_t)((f->mi_rows + 15) >> 4);
    d->cdef_idx       = xmalloc(sb64);
    memset(d->cdef_idx, -1, sb64);
    for (int p = 0; p < f->planes; p++) {
        if (d->h.lr_type[p] == RESTORE_NONE)
            continue;
        const int size = d->h.lr_size[p], ss_x = p ? f->ss_x : 0, ss_y = p ? f->ss_y : 0;
        d->lr_cols[p] = MAX((((f->width + ss_x) >> ss_x) + (size >> 1)) / size, 1);
        d->lr_rows[p] = MAX((((f->height + ss_y) >> ss_y) + (size >> 1)) / size, 1);
        d->lr[p]      = xcalloc((size_t)d->lr_cols[p] * (size_t)d->lr_rows[p], sizeof(Av1LrUnit));
    }
    if (d->h.seg_enabled)
        f->segments = xcalloc(cells, 1);
    d->above_size = (size_t)(f->mi_cols + 32) * 8;
    d->above      = xmalloc(d->above_size);
    if (d->h.ref_mvs)
        av1_motion_field(d);
    d->saved     = f->cdfs;
    d->next_tile = 0;
}

/**
 * Filter the frame that all tiles have filled.
 * @param d (Av1Decoder*)
 * @return (void)
 */
static void filter_frame(Av1Decoder* d) {
    const Av1Head* h = &d->h;
    Av1Frame* f      = d->cur;
    if (h->lf_level[0] || h->lf_level[1])
        av1_deblock(d);
    const bool restore = h->lr_type[0] || h->lr_type[1] || h->lr_type[2];
    bool cdef          = h->cdef_bits > 0;
    for (int uv = 0; uv < 2; uv++)
        cdef |= h->cdef_pri[uv][0] || h->cdef_sec[uv][0];
    Av1Frame *filtered = NULL, *deblocked = f;
    if (cdef) {
        filtered = av1_frame_copy(f);
        av1_cdef(d, filtered);
    }
    if (h->use_superres) {
        deblocked = av1_superres(d, f);
        if (filtered) {
            Av1Frame* wide = av1_superres(d, filtered);
            av1_frame_unref(filtered);
            filtered = wide;
        }
    }
    if (restore) {
        const Av1Frame* from = filtered ? filtered : deblocked;
        Av1Frame* out        = av1_frame_copy(from);
        av1_restore(d, deblocked, from, out);
        av1_frame_unref(filtered);
        filtered = out;
    }
    if (filtered) {
        if (deblocked != f)
            av1_frame_unref(deblocked);
        frame_take(f, filtered);
    } else if (deblocked != f)
        frame_take(f, deblocked);
}

/**
 * Finish the current frame and store it where later ones look for it.
 * @param d (Av1Decoder*)
 * @param shown (Av1Frame**)
 * @return (void)
 */
static void finish_frame(Av1Decoder* d, Av1Frame** shown) {
    Av1Frame* f = d->cur;
    if (!d->h.no_end_update)
        f->cdfs = d->saved;
    filter_frame(d);
    av1_motion_store(d);
    if (d->h.seg_enabled && !d->h.seg_update_map && d->prev_segments)
        memcpy(f->segments, d->prev_segments, (size_t)f->mi_cols * (size_t)f->mi_rows);
    for (int i = 0; i < AV1_SLOTS; i++)
        if (d->h.refresh >> i & 1) {
            av1_frame_unref(d->slot[i]);
            d->slot[i] = av1_frame_ref(f);
        }
    if (d->h.show) {
        av1_frame_unref(*shown);
        *shown = av1_frame_ref(f);
    }
    work_free(d);
    d->prev_segments = NULL;
    d->have_head     = false;
}

/**
 * Decode the tiles of a tile group.
 * @param d (Av1Decoder*)
 * @param p (const u8*)
 * @param n (size_t)
 * @param shown (Av1Frame**)
 * @return (bool)
 */
static bool tile_group(Av1Decoder* d, const u8* p, size_t n, Av1Frame** shown) {
    const Av1Head* h = &d->h;
    Av1Bits b        = {p, n * 8, 0};
    const int tiles  = h->tile_cols * h->tile_rows;
    int first = 0, last = tiles - 1;
    if (tiles > 1 && av1_bits(&b, 1)) {
        first = (int)av1_bits(&b, h->tile_cols_log2 + h->tile_rows_log2);
        last  = (int)av1_bits(&b, h->tile_cols_log2 + h->tile_rows_log2);
    }
    size_t at = (b.at + 7) >> 3;
    if (first != d->next_tile || last < first || last >= tiles || at > n)
        return false;
    Av1Tile* t = xcalloc(1, sizeof *t);
    bool ok    = true;
    for (int i = first; ok && i <= last; i++) {
        size_t size = n - at;
        if (i < last) {
            if (size < (size_t)h->tile_size_bytes)
                break;
            u32 coded = 0;
            for (int k = 0; k < h->tile_size_bytes; k++)
                coded |= (u32)p[at + (size_t)k] << (8 * k);
            at += (size_t)h->tile_size_bytes;
            size = (size_t)coded + 1;
        }
        ok = size && size <= n - at;
        if (!ok)
            break;
        t->d         = d;
        t->row_start = h->row_starts[i / h->tile_cols];
        t->row_end   = h->row_starts[i / h->tile_cols + 1];
        t->col_start = h->col_starts[i % h->tile_cols];
        t->col_end   = h->col_starts[i % h->tile_cols + 1];
        ok           = av1_tile_decode(t, str_n((const char*)p + at, size));
        if (i == h->tile_context)
            d->saved = t->cdf;
        at += size;
        d->next_tile = i + 1;
    }
    free(t);
    if (ok && d->next_tile == tiles)
        finish_frame(d, shown);
    return ok && d->next_tile == (d->have_head ? last + 1 : tiles);
}

/**
 * Show a frame again that was decoded before.
 * @param d (Av1Decoder*)
 * @param slot (int)
 * @param shown (Av1Frame**)
 * @return (bool)
 */
static bool show_existing(Av1Decoder* d, int slot, Av1Frame** shown) {
    Av1Frame* f = d->slot[slot];
    if (!f || !f->showable)
        return false;
    av1_frame_unref(*shown);
    *shown = av1_frame_ref(f);
    if (f->type != FRAME_KEY)
        return true;
    f->refs += AV1_SLOTS;
    for (int i = 0; i < AV1_SLOTS; i++) {
        av1_frame_unref(d->slot[i]);
        d->slot[i] = f;
    }
    return true;
}

/**
 * Take in one unit of the stream; layer: temporal_id | spatial_id << 3.
 * @param d (Av1Decoder*)
 * @param type (int)
 * @param layer (int)
 * @param p (const u8*)
 * @param n (size_t)
 * @param shown (Av1Frame**)
 * @return (bool)
 */
static bool open_unit(Av1Decoder* d, int type, int layer, const u8* p, size_t n, Av1Frame** shown) {
    Av1Bits b    = {p, n * 8, 0};
    int existing = -1;
    if (type == OBU_SEQUENCE) {
        Av1Seq s;
        if (!av1_sequence_header(&s, &b))
            return false;
        d->seq       = s;
        d->have_seq  = true;
        d->have_head = false;
        return true;
    }
    if (type == OBU_DELIMITER)
        d->have_head = false;
    if (type != OBU_HEADER && type != OBU_FRAME && type != OBU_REDUNDANT_HEADER &&
        type != OBU_TILES)
        return true;
    if (!d->have_seq || (type == OBU_FRAME && d->have_head))
        return false;
    if (type == OBU_TILES)
        return d->have_head && tile_group(d, p, n, shown);
    if (d->have_head)
        return true;
    if (!av1_frame_header(d, &b, layer, &existing))
        return false;
    if (existing >= 0)
        return type != OBU_FRAME && show_existing(d, existing, shown);
    d->have_head = true;
    work_start(d);
    const size_t at = (b.at + 7) >> 3;
    return type != OBU_FRAME || (at <= n && tile_group(d, p + at, n - at, shown));
}

/**
 * Decode a temporal unit; false when it is damaged.
 * @param d (Av1Decoder*)
 * @param unit (Str)
 * @param shown (Av1Frame**)
 * @return (bool)
 */
bool av1_decode(Av1Decoder* d, Str unit, Av1Frame** shown) {
    const u8 *p = (const u8*)unit.p, *end = p + unit.n;
    *shown = NULL;
    while (!d->failed && p < end) {
        const int head = *p++, type = head >> 3 & 15;
        int layer = 0;
        if (head & 4) {
            if (p == end)
                break;
            layer = *p >> 5 | (*p >> 3 & 3) << 3;
            p++;
        }
        u64 size = (u64)(end - p);
        if (head & 2) {
            size = 0;
            for (int i = 0; i < 8 && p < end; i++) {
                size |= (u64)(*p & 127) << (7 * i);
                if (!(*p++ & 128))
                    break;
            }
        }
        if ((head & 0x80) || size > (u64)(end - p)) {
            d->failed = true;
            break;
        }
        const int idc   = d->have_seq ? d->seq.op_idc[0] : 0;
        const bool drop = type != OBU_SEQUENCE && type != OBU_DELIMITER && idc && (head & 4) &&
                          (!(idc >> (layer & 7) & 1) || !(idc >> (8 + (layer >> 3)) & 1));
        if (!drop && !open_unit(d, type, layer, p, (size_t)size, shown))
            d->failed = true;
        p += size;
    }
    if (d->failed) {
        av1_frame_unref(*shown);
        *shown = NULL;
        return false;
    }
    if (*shown && (*shown)->grain.apply) {
        Av1Frame* noisy = av1_frame_copy(*shown);
        av1_grain(noisy, &(*shown)->grain, d->seq.matrix == 0);
        av1_frame_unref(*shown);
        *shown = noisy;
    }
    return true;
}

/**
 * Start a decoder; limit: the most samples a frame may have.
 * @param d (Av1Decoder*)
 * @param limit (size_t)
 * @return (void)
 */
void av1_open(Av1Decoder* d, size_t limit) {
    memset(d, 0, sizeof *d);
    d->limit = limit;
}

/**
 * Free what a decoder holds.
 * @param d (Av1Decoder*)
 * @return (void)
 */
void av1_close(Av1Decoder* d) {
    work_free(d);
    for (int i = 0; i < AV1_SLOTS; i++)
        av1_frame_unref(d->slot[i]);
    av1_frame_unref(d->cur);
    free(d->wedge);
    memset(d, 0, sizeof *d);
}
