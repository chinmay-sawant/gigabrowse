#include "avif.h"

enum {
    MAX_ITEMS   = 1024,
    MAX_PROPS   = 1024,
    MAX_EXTENTS = 64,
    MAX_LINKS   = 4096,
    MAX_TILES   = 256,
    MAX_FRAMES  = 20000
};

typedef struct Reader {
    const u8 *p, *end;
    bool bad;
} Reader;

typedef struct Box {
    u32 type;
    Reader r;
} Box;

#define TAG(a, b, c, d) ((u32)(a) << 24 | (u32)(b) << 16 | (u32)(c) << 8 | (u32)(d))

/**
 * Return how many bytes are left.
 * @param r (const Reader*)
 * @return (size_t)
 */
static size_t left(const Reader* r) { return (size_t)(r->end - r->p); }

/**
 * Read a number of n bytes, up to 8.
 * @param r (Reader*)
 * @param n (int)
 * @return (u64)
 */
static u64 num(Reader* r, int n) {
    u64 v = 0;
    if (left(r) < (size_t)n) {
        r->p   = r->end;
        r->bad = true;
        return 0;
    }
    while (n-- > 0)
        v = v << 8 | *r->p++;
    return v;
}

/**
 * Read a number of 32 bits.
 * @param r (Reader*)
 * @return (u32)
 */
static u32 num32(Reader* r) { return (u32)num(r, 4); }

/**
 * Pass over n bytes.
 * @param r (Reader*)
 * @param n (size_t)
 * @return (void)
 */
static void skip(Reader* r, size_t n) {
    r->bad |= n > left(r);
    r->p += MIN(n, left(r));
}

/**
 * Take the next box; false at the end or when what is there is no box.
 * @param r (Reader*)
 * @param b (Box*)
 * @return (bool)
 */
static bool next_box(Reader* r, Box* b) {
    if (left(r) < 8)
        return false;
    const u8* start = r->p;
    u64 size        = num32(r);
    b->type         = num32(r);
    if (size == 1)
        size = num(r, 8);
    else if (!size)
        size = (u64)(r->end - start);
    const u64 head = (u64)(r->p - start);
    if (r->bad || size < head || size - head > left(r))
        return false;
    b->r = (Reader){r->p, r->p + (size - head), false};
    r->p = b->r.end;
    return true;
}

/**
 * Find the first box of a type.
 * @param r (Reader)
 * @param type (u32)
 * @param out (Reader*)
 * @return (bool)
 */
static bool find_box(Reader r, u32 type, Reader* out) {
    for (Box b; next_box(&r, &b);)
        if (b.type == type) {
            *out = b.r;
            return true;
        }
    return false;
}

typedef struct Item {
    u32 id, type;
    u16 props[32];
    int props_n;
    u8 method;

    struct {
        u64 at, n;
    } extents[MAX_EXTENTS];

    int extents_n;
} Item;

typedef struct Link {
    u32 type, from, to;
} Link;

typedef struct Avif {
    Str file;
    Reader idat;
    u32 primary;
    VEC(Item) items;
    VEC(Box) props;
    VEC(Link) links;
} Avif;

/**
 * Return the item with this number, or NULL.
 * @param a (Avif*)
 * @param id (u32)
 * @return (Item*)
 */
static Item* item_of(Avif* a, u32 id) {
    for (size_t i = 0; i < a->items.n; i++)
        if (a->items.p[i].id == id)
            return &a->items.p[i];
    return NULL;
}

/**
 * Return the item with this number, made when it is not there yet; NULL when there are too many.
 * @param a (Avif*)
 * @param id (u32)
 * @return (Item*)
 */
static Item* need_item(Avif* a, u32 id) {
    Item* it = item_of(a, id);
    if (it || a->items.n >= MAX_ITEMS)
        return it;
    vec_push(&a->items, (Item){.id = id});
    return &a->items.p[a->items.n - 1];
}

/**
 * Read which items there are.
 * @param a (Avif*)
 * @param r (Reader)
 * @return (void)
 */
static void read_infos(Avif* a, Reader r) {
    const int version = (int)(num32(&r) >> 24);
    num(&r, version ? 4 : 2);
    for (Box b; next_box(&r, &b);) {
        if (b.type != TAG('i', 'n', 'f', 'e'))
            continue;
        const int v  = (int)(num32(&b.r) >> 24);
        const u32 id = (u32)num(&b.r, v == 3 ? 4 : 2);
        num(&b.r, 2);
        const u32 type = num32(&b.r);
        Item* it       = v < 2 || b.r.bad ? NULL : need_item(a, id);
        if (it)
            it->type = type;
    }
}

/**
 * Read where the bytes of the items are.
 * @param a (Avif*)
 * @param r (Reader)
 * @return (void)
 */
static void read_places(Avif* a, Reader r) {
    const int version = (int)(num32(&r) >> 24), sizes = (int)num(&r, 2);
    const int off_n = sizes >> 12, len_n = sizes >> 8 & 15, base_n = sizes >> 4 & 15,
              idx_n = version ? sizes & 15 : 0;
    const u32 count = (u32)num(&r, version < 2 ? 2 : 4);
    if (version > 2 || off_n > 8 || len_n > 8 || base_n > 8 || idx_n > 8)
        return;
    for (u32 i = 0; i < count && !r.bad; i++) {
        const u32 id     = (u32)num(&r, version < 2 ? 2 : 4);
        const int method = version ? (int)num(&r, 2) & 15 : 0, from = (int)num(&r, 2);
        const u64 base = num(&r, base_n);
        const int n    = (int)num(&r, 2);
        Item* it       = need_item(a, id);
        if (!it)
            return;
        it->method    = (u8)(from ? 15 : method);
        it->extents_n = 0;
        for (int k = 0; k < n && !r.bad; k++) {
            num(&r, idx_n);
            const u64 at = num(&r, off_n), len = num(&r, len_n);
            if (it->extents_n == MAX_EXTENTS || at > a->file.n || base > a->file.n)
                it->method = 15;
            else {
                it->extents[it->extents_n].at  = base + at;
                it->extents[it->extents_n++].n = len;
            }
        }
    }
}

/**
 * Read what is said about items, and about which.
 * @param a (Avif*)
 * @param r (Reader)
 * @return (void)
 */
static void read_props(Avif* a, Reader r) {
    for (Box b; next_box(&r, &b);) {
        if (b.type == TAG('i', 'p', 'c', 'o') && !a->props.n)
            for (Box p; next_box(&b.r, &p) && a->props.n < MAX_PROPS;)
                vec_push(&a->props, p);
        if (b.type != TAG('i', 'p', 'm', 'a'))
            continue;
        const u32 head = num32(&b.r), count = num32(&b.r);
        const bool wide = head & 1;
        for (u32 i = 0; i < count && !b.r.bad; i++) {
            Item* it    = need_item(a, (u32)num(&b.r, head >> 24 ? 4 : 2));
            const int n = (int)num(&b.r, 1);
            for (int k = 0; k < n; k++) {
                const int v = (int)num(&b.r, wide ? 2 : 1) & (wide ? 0x7FFF : 0x7F);
                if (it && it->props_n < (int)ARRAY_LEN(it->props) && v)
                    it->props[it->props_n++] = (u16)(v - 1);
            }
        }
    }
}

/**
 * Read how items belong together.
 * @param a (Avif*)
 * @param r (Reader)
 * @return (void)
 */
static void read_links(Avif* a, Reader r) {
    const int size = num32(&r) >> 24 ? 4 : 2;
    for (Box b; next_box(&r, &b);) {
        const u32 from = (u32)num(&b.r, size);
        const int n    = (int)num(&b.r, 2);
        for (int i = 0; i < n && !b.r.bad && a->links.n < MAX_LINKS; i++)
            vec_push(&a->links, (Link){b.type, from, (u32)num(&b.r, size)});
    }
}

/**
 * Read the meta box; false when it names no picture.
 * @param a (Avif*)
 * @param r (Reader)
 * @return (bool)
 */
static bool read_meta(Avif* a, Reader r) {
    num32(&r);
    for (Box b; next_box(&r, &b);) {
        if (b.type == TAG('p', 'i', 't', 'm'))
            a->primary = num32(&b.r) >> 24 ? num32(&b.r) : (u32)num(&b.r, 2);
        else if (b.type == TAG('i', 'i', 'n', 'f'))
            read_infos(a, b.r);
        else if (b.type == TAG('i', 'l', 'o', 'c'))
            read_places(a, b.r);
        else if (b.type == TAG('i', 'p', 'r', 'p'))
            read_props(a, b.r);
        else if (b.type == TAG('i', 'r', 'e', 'f'))
            read_links(a, b.r);
        else if (b.type == TAG('i', 'd', 'a', 't'))
            a->idat = b.r;
    }
    return item_of(a, a->primary) != NULL;
}

/**
 * Free what was read of the file.
 * @param a (Avif*)
 * @return (void)
 */
static void avif_free(Avif* a) {
    vec_free(&a->items);
    vec_free(&a->props);
    vec_free(&a->links);
}

/**
 * Tell which kind of AVIF a file is: 0 none, 1 a picture, 2 a sequence.
 * @param d (Str)
 * @return (int)
 */
int avif_kind(Str d) {
    Reader r = {(const u8*)d.p, (const u8*)d.p + MIN(d.n, 4096), false};
    Box b;
    if (!next_box(&r, &b) || b.type != TAG('f', 't', 'y', 'p'))
        return 0;
    const u32 major = num32(&b.r);
    if (major == TAG('a', 'v', 'i', 's'))
        return 2;
    num32(&b.r);
    bool still = major == TAG('a', 'v', 'i', 'f');
    while (!still && left(&b.r) >= 4) {
        const u32 brand = num32(&b.r);
        still           = brand == TAG('a', 'v', 'i', 'f') || brand == TAG('a', 'v', 'i', 's');
    }
    return still;
}

/**
 * Return the property of a type that an item has; the next one after *from.
 * @param a (const Avif*)
 * @param it (const Item*)
 * @param type (u32)
 * @param from (int*)
 * @param out (Reader*)
 * @return (bool)
 */
static bool prop_of(const Avif* a, const Item* it, u32 type, int* from, Reader* out) {
    for (; *from < it->props_n; (*from)++)
        if (it->props[*from] < a->props.n && a->props.p[it->props[*from]].type == type) {
            *out = a->props.p[it->props[(*from)++]].r;
            return true;
        }
    return false;
}

/**
 * Return the first property of a type that an item has.
 * @param a (const Avif*)
 * @param it (const Item*)
 * @param type (u32)
 * @param out (Reader*)
 * @return (bool)
 */
static bool first_prop(const Avif* a, const Item* it, u32 type, Reader* out) {
    int from = 0;
    return prop_of(a, it, type, &from, out);
}

/**
 * Collect the bytes of an item; joined holds them when they lie apart.
 * @param a (const Avif*)
 * @param it (const Item*)
 * @param joined (Buf*)
 * @param out (Str*)
 * @return (bool)
 */
static bool item_bytes(const Avif* a, const Item* it, Buf* joined, Str* out) {
    const Str all = it->method == 0   ? a->file
                    : it->method == 1 ? str_n((const char*)a->idat.p, left(&a->idat))
                                      : S("");
    joined->n     = 0;
    for (int i = 0; i < it->extents_n; i++) {
        const u64 at = it->extents[i].at,
                  n  = it->extents[i].n ? it->extents[i].n : all.n - MIN(at, all.n);
        if (at > all.n || n > all.n - at || joined->n + n > a->file.n)
            return false;
        *out = str_n(all.p + at, (size_t)n);
        if (it->extents_n > 1)
            buf_puts(joined, *out);
    }
    if (it->extents_n > 1)
        *out = buf_str(joined);
    return it->extents_n && out->n;
}

/**
 * Read a colr box over what is known of the colour.
 * @param r (Reader)
 * @param c (AvifColor*)
 * @return (void)
 */
static void read_colr(Reader r, AvifColor* c) {
    const u32 kind = num32(&r);
    if (kind == TAG('n', 'c', 'l', 'x') && left(&r) >= 7) {
        c->primaries  = (u8)num(&r, 2);
        c->transfer   = (u8)num(&r, 2);
        c->matrix     = (u8)num(&r, 2);
        c->full_range = num(&r, 1) >> 7;
    } else if (kind == TAG('p', 'r', 'o', 'f') || kind == TAG('r', 'I', 'C', 'C')) {
        c->icc   = r.p;
        c->icc_n = left(&r);
    }
}

/**
 * Return the colour a sequence header describes.
 * @param s (const Av1Seq*)
 * @return (AvifColor)
 */
static AvifColor color_of(const Av1Seq* s) {
    return (AvifColor){.primaries  = s->primaries,
                       .transfer   = s->transfer,
                       .matrix     = s->matrix,
                       .full_range = s->full_range};
}

/**
 * Return the most samples that frames of a file of this length may have.
 * @param file_size (size_t)
 * @return (size_t)
 */
static size_t most_samples(size_t file_size) {
    return CLAMP(file_size, (size_t)1 << 12, (size_t)1 << 15) << 13;
}

/**
 * Decode the one frame of an item.
 * @param a (const Avif*)
 * @param it (const Item*)
 * @param seq (Av1Seq*)
 * @return (Av1Frame*)
 */
static Av1Frame* decode_item(const Avif* a, const Item* it, Av1Seq* seq) {
    Buf joined = {0};
    Str bytes;
    Av1Frame* f = NULL;
    if (it->type == TAG('a', 'v', '0', '1') && item_bytes(a, it, &joined, &bytes)) {
        Av1Decoder* d = xmalloc(sizeof *d);
        av1_open(d, most_samples(a->file.n));
        av1_decode(d, bytes, &f);
        *seq = d->seq;
        av1_close(d);
        free(d);
    }
    buf_free(&joined);
    return f;
}

/**
 * Copy a tile to its place in a larger picture.
 * @param all (Av1Frame*)
 * @param f (const Av1Frame*)
 * @param x (int)
 * @param y (int)
 * @return (void)
 */
static void place_tile(Av1Frame* all, const Av1Frame* f, int x, int y) {
    for (int p = 0; p < all->planes; p++) {
        const int ss_x = p ? f->ss_x : 0, ss_y = p ? f->ss_y : 0;
        const int w = (MIN(f->width, all->width - x) + ss_x) >> ss_x;
        const int h = (MIN(f->height, all->height - y) + ss_y) >> ss_y;
        for (int i = 0; i < h; i++)
            memcpy(all->plane[p] + ((y >> ss_y) + i) * all->stride[p] + (x >> ss_x),
                   f->plane[p] + i * f->stride[p], (size_t)w * sizeof(u16));
    }
}

typedef struct Grid {
    int rows, cols, n;
    int tile_w, tile_h;
    u64 w, h;
    Av1Frame* all;
} Grid;

/**
 * Read the head of a grid; false when it is damaged or too large.
 * @param a (const Avif*)
 * @param it (const Item*)
 * @param g (Grid*)
 * @return (bool)
 */
static bool read_grid(const Avif* a, const Item* it, Grid* g) {
    Buf joined = {0};
    Str bytes;
    bool ok = item_bytes(a, it, &joined, &bytes);
    if (ok) {
        Reader r = {(const u8*)bytes.p, (const u8*)bytes.p + bytes.n, false};
        num(&r, 1);
        const int size = num(&r, 1) & 1 ? 4 : 2;
        g->rows        = (int)num(&r, 1) + 1;
        g->cols        = (int)num(&r, 1) + 1;
        g->w           = num(&r, size);
        g->h           = num(&r, size);
        ok = !r.bad && g->rows * g->cols <= MAX_TILES && image_plausible(g->w, g->h, a->file.n);
    }
    buf_free(&joined);
    return ok;
}

/**
 * Put the next tile in its place; false when it does not fit the grid or the first tile.
 * @param g (Grid*)
 * @param f (const Av1Frame*)
 * @return (bool)
 */
static bool add_tile(Grid* g, const Av1Frame* f) {
    const u64 w = (u64)f->width, h = (u64)f->height, cols = (u64)g->cols, rows = (u64)g->rows;
    if (!g->all) {
        if (w * cols < g->w || h * rows < g->h || w * (cols - 1) >= g->w ||
            h * (rows - 1) >= g->h || (f->ss_x && w & 1 && cols > 1) ||
            (f->ss_y && h & 1 && rows > 1))
            return false;
        g->all    = av1_frame_new((int)g->w, (int)g->h, f->ss_x, f->ss_y, f->planes, f->depth);
        g->tile_w = f->width;
        g->tile_h = f->height;
    }
    const Av1Frame* o = g->all;
    if (f->width != g->tile_w || f->height != g->tile_h || f->planes != o->planes ||
        f->depth != o->depth || f->ss_x != o->ss_x || f->ss_y != o->ss_y)
        return false;
    place_tile(g->all, f, g->n % g->cols * f->width, g->n / g->cols * f->height);
    g->n++;
    return true;
}

/**
 * Find the item that holds the alpha of another.
 * @param a (Avif*)
 * @param id (u32)
 * @return (const Item*)
 */
static const Item* alpha_item(Avif* a, u32 id) {
    static const char* const names[2] = {"urn:mpeg:mpegB:cicp:systems:auxiliary:alpha",
                                         "urn:mpeg:hevc:2015:auxid:1"};
    for (size_t i = 0; i < a->links.n; i++) {
        const Link* l = &a->links.p[i];
        Reader r;
        const Item* it =
            l->type == TAG('a', 'u', 'x', 'l') && l->to == id ? item_of(a, l->from) : NULL;
        if (!it || !first_prop(a, it, TAG('a', 'u', 'x', 'C'), &r))
            continue;
        num32(&r);
        const u8* end = memchr(r.p, 0, left(&r));
        const Str urn = str_n((const char*)r.p, end ? (size_t)(end - r.p) : left(&r));
        if (str_eq(urn, str_c(names[0])) || str_eq(urn, str_c(names[1])))
            return it;
    }
    return NULL;
}

/**
 * Decode a picture that is put together of tiles, row by row.
 * @param a (Avif*)
 * @param it (const Item*)
 * @param alpha (bool) take the alpha that each tile has of its own instead of the tile
 * @param seq (Av1Seq*)
 * @return (Av1Frame*) NULL also when a tile has none
 */
static Av1Frame* decode_grid(Avif* a, const Item* it, bool alpha, Av1Seq* seq) {
    Grid g         = {0};
    Av1Frame* last = NULL;
    u32 last_id    = 0;
    bool ok        = read_grid(a, it, &g);
    for (size_t i = 0; ok && i < a->links.n && g.n < g.rows * g.cols; i++) {
        const Link* l = &a->links.p[i];
        if (l->type != TAG('d', 'i', 'm', 'g') || l->from != it->id)
            continue;
        const Item* tile = alpha ? alpha_item(a, l->to) : item_of(a, l->to);
        if (!last || last_id != l->to) {
            av1_frame_unref(last);
            last    = tile ? decode_item(a, tile, seq) : NULL;
            last_id = l->to;
        }
        ok = last && add_tile(&g, last);
    }
    av1_frame_unref(last);
    if (ok && g.n == g.rows * g.cols)
        return g.all;
    av1_frame_unref(g.all);
    return NULL;
}

/**
 * Decode an item of either kind.
 * @param a (Avif*)
 * @param it (const Item*)
 * @param seq (Av1Seq*)
 * @return (Av1Frame*)
 */
static Av1Frame* decode_any(Avif* a, const Item* it, Av1Seq* seq) {
    return it->type == TAG('g', 'r', 'i', 'd') ? decode_grid(a, it, false, seq)
                                               : decode_item(a, it, seq);
}

/**
 * Tell whether the colours of an item are multiplied by its alpha already.
 * @param a (const Avif*)
 * @param color (u32)
 * @param alpha (u32)
 * @return (bool)
 */
static bool is_premultiplied(const Avif* a, u32 color, u32 alpha) {
    for (size_t i = 0; i < a->links.n; i++)
        if (a->links.p[i].type == TAG('p', 'r', 'e', 'm') && a->links.p[i].from == color &&
            a->links.p[i].to == alpha)
            return true;
    return false;
}

/**
 * Work out the crop of a clap box in whole samples; false when it is none.
 * @param r (Reader)
 * @param w (int)
 * @param h (int)
 * @param out (int[4])
 * @return (bool)
 */
static bool read_crop(Reader r, int w, int h, int out[4]) {
    i64 v[8];
    for (int i = 0; i < 8; i++)
        v[i] = i < 4 ? (i64)num32(&r) : i & 1 ? (i64)num32(&r) : (i32)num32(&r);
    if (r.bad || !v[1] || !v[3] || !v[5] || !v[7] || v[0] % v[1] || v[2] % v[3])
        return false;
    const i64 cw = v[0] / v[1], ch = v[2] / v[3];
    if (cw <= 0 || ch <= 0 || cw > w || ch > h)
        return false;
    const i64 x2 = (w - cw) * v[5] + 2 * v[4], y2 = (h - ch) * v[7] + 2 * v[6];
    if (x2 < 0 || y2 < 0 || x2 % (2 * v[5]) || y2 % (2 * v[7]))
        return false;
    out[0] = (int)MIN(x2 / (2 * v[5]), w);
    out[1] = (int)MIN(y2 / (2 * v[7]), h);
    out[2] = (int)cw;
    out[3] = (int)ch;
    return out[0] + cw <= w && out[1] + ch <= h;
}

/**
 * Crop a surface; uses it up.
 * @param s (Surface*)
 * @param to (const int[4])
 * @return (Surface*)
 */
static Surface* crop(Surface* s, const int to[4]) {
    Surface* o = surface_new(to[2], to[3]);
    for (int y = 0; o && y < to[3]; y++)
        memcpy(o->px + (size_t)y * (size_t)o->stride,
               s->px + (size_t)(to[1] + y) * (size_t)s->stride + to[0], (size_t)to[2] * 4);
    surface_free(s);
    return o;
}

/**
 * Return the turn of a picture as an EXIF orientation.
 * @param a (const Avif*)
 * @param it (const Item*)
 * @return (int)
 */
static int turn_of(const Avif* a, const Item* it) {
    static const u8 turns[4] = {1, 8, 3, 6};
    Reader r;
    return first_prop(a, it, TAG('i', 'r', 'o', 't'), &r) ? turns[num(&r, 1) & 3] : 1;
}

/**
 * Crop, turn and mirror a picture as its properties say, in this order; uses it up.
 * @param a (const Avif*)
 * @param it (const Item*)
 * @param s (Surface*)
 * @return (Surface*)
 */
static Surface* arrange(const Avif* a, const Item* it, Surface* s) {
    Reader r;
    int to[4];
    if (s && first_prop(a, it, TAG('c', 'l', 'a', 'p'), &r) && read_crop(r, s->w, s->h, to))
        s = crop(s, to);
    s = surface_orient(s, turn_of(a, it));
    if (first_prop(a, it, TAG('i', 'm', 'i', 'r'), &r))
        s = surface_orient(s, num(&r, 1) & 1 ? 2 : 4);
    return s;
}

/**
 * Decode the picture that a file is about.
 * @param a (Avif*)
 * @return (Image*)
 */
static Image* decode_still(Avif* a) {
    const Item* it = item_of(a, a->primary);
    Av1Seq seq, alpha_seq;
    Av1Frame* f = decode_any(a, it, &seq);
    if (!f || !image_plausible((u64)f->width, (u64)f->height, a->file.n)) {
        av1_frame_unref(f);
        return NULL;
    }
    AvifColor c = color_of(&seq);
    Reader r;
    for (int from = 0; prop_of(a, it, TAG('c', 'o', 'l', 'r'), &from, &r);)
        read_colr(r, &c);
    const Item* aux = alpha_item(a, it->id);
    Av1Frame* af    = aux ? decode_any(a, aux, &alpha_seq) : NULL;
    if (!aux && it->type == TAG('g', 'r', 'i', 'd'))
        af = decode_grid(a, it, true, &alpha_seq);
    Surface* s = NULL;
    if (!aux || af) {
        AvifPainter* p        = avif_painter_new(&c, f->depth);
        const AvifAlpha alpha = {.f             = af,
                                 .full_range    = af && alpha_seq.full_range,
                                 .premultiplied = aux && is_premultiplied(a, it->id, aux->id)};
        image_straight &= !alpha.premultiplied;
        s = avif_paint(p, f, &alpha, f->width, f->height);
        avif_painter_free(p);
    }
    av1_frame_unref(f);
    av1_frame_unref(af);
    Image* im = image_single(arrange(a, it, s));
    if (im)
        im->lossy = true;
    return im;
}

typedef struct Track {
    u32 id, handler, belongs, scale;
    int w, h;
    u64 length, piece;
    bool repeats;
    Reader entry;
    Reader sizes, times, chunks, places;
    bool wide_places;
    u32 count, size;
} Track;

typedef struct Walk {
    u32 sample, chunk, in_chunk, per_chunk, runs, next_first;
    u32 time_runs, time_delta;
    u64 at;
    Reader sizes, times, chunks;
} Walk;

/**
 * Read the sample table of a track.
 * @param t (Track*)
 * @param r (Reader)
 * @return (void)
 */
static void read_table(Track* t, Reader r) {
    for (Box b; next_box(&r, &b);) {
        num32(&b.r);
        if (b.type == TAG('s', 't', 's', 'd')) {
            num32(&b.r);
            Box e;
            if (next_box(&b.r, &e) && e.type == TAG('a', 'v', '0', '1')) {
                skip(&e.r, 24);
                t->w = (int)num(&e.r, 2);
                t->h = (int)num(&e.r, 2);
                skip(&e.r, 50);
                t->entry = e.r;
            }
        } else if (b.type == TAG('s', 't', 's', 'z')) {
            t->size  = num32(&b.r);
            t->count = num32(&b.r);
            t->sizes = b.r;
        } else if (b.type == TAG('s', 't', 't', 's')) {
            num32(&b.r);
            t->times = b.r;
        } else if (b.type == TAG('s', 't', 's', 'c')) {
            num32(&b.r);
            t->chunks = b.r;
        } else if (b.type == TAG('s', 't', 'c', 'o') || b.type == TAG('c', 'o', '6', '4')) {
            num32(&b.r);
            t->places      = b.r;
            t->wide_places = b.type == TAG('c', 'o', '6', '4');
        }
    }
}

/**
 * Read the edit list: whether the track is repeated, and how long one round is.
 * @param t (Track*)
 * @param r (Reader)
 * @return (void)
 */
static void read_edits(Track* t, Reader r) {
    const u32 head = num32(&r);
    if (num32(&r) != 1)
        return;
    t->repeats = head & 1;
    t->piece   = num(&r, head >> 24 ? 8 : 4);
}

/**
 * Read a track.
 * @param t (Track*)
 * @param r (Reader)
 * @return (void)
 */
static void read_track(Track* t, Reader r) {
    for (Box b; next_box(&r, &b);) {
        if (b.type == TAG('t', 'k', 'h', 'd')) {
            const bool wide = num32(&b.r) >> 24;
            skip(&b.r, wide ? 16 : 8);
            t->id = num32(&b.r);
            num32(&b.r);
            t->length = num(&b.r, wide ? 8 : 4);
            if (t->length == (wide ? UINT64_MAX : UINT32_MAX))
                t->length = UINT64_MAX;
        } else if (b.type == TAG('t', 'r', 'e', 'f')) {
            Reader aux;
            if (find_box(b.r, TAG('a', 'u', 'x', 'l'), &aux))
                t->belongs = num32(&aux);
        } else if (b.type == TAG('e', 'd', 't', 's')) {
            Reader list;
            if (find_box(b.r, TAG('e', 'l', 's', 't'), &list))
                read_edits(t, list);
        } else if (b.type == TAG('m', 'd', 'i', 'a')) {
            Reader x, y;
            if (find_box(b.r, TAG('m', 'd', 'h', 'd'), &x)) {
                skip(&x, num32(&x) >> 24 ? 16 : 8);
                t->scale = num32(&x);
            }
            if (find_box(b.r, TAG('h', 'd', 'l', 'r'), &x)) {
                skip(&x, 8);
                t->handler = num32(&x);
            }
            if (find_box(b.r, TAG('m', 'i', 'n', 'f'), &x) &&
                find_box(x, TAG('s', 't', 'b', 'l'), &y))
                read_table(t, y);
        }
    }
}

/**
 * Start at the first sample of a track.
 * @param t (const Track*)
 * @return (Walk)
 */
static Walk walk_start(const Track* t) {
    Walk w = {.sizes = t->sizes, .times = t->times, .chunks = t->chunks, .next_first = 1};
    return w;
}

/**
 * Return the next sample of a track and how long it lasts; false at the end or at damage.
 * @param t (const Track*)
 * @param w (Walk*)
 * @param file (Str)
 * @param out (Str*)
 * @param delta (u32*)
 * @return (bool)
 */
static bool walk_next(const Track* t, Walk* w, Str file, Str* out, u32* delta) {
    if (w->sample >= t->count)
        return false;
    if (w->in_chunk == w->per_chunk) {
        w->chunk++;
        w->in_chunk = 0;
        if (w->chunk == w->next_first || w->chunk == 1) {
            if (w->chunk == 1)
                num32(&w->chunks);
            w->per_chunk = num32(&w->chunks);
            num32(&w->chunks);
            w->next_first = left(&w->chunks) >= 12 ? num32(&w->chunks) : 0;
        }
        const int each  = t->wide_places ? 8 : 4;
        const size_t at = (size_t)(w->chunk - 1) * (size_t)each;
        if (!w->per_chunk || at >= left(&t->places))
            return false;
        Reader place = {t->places.p + at, t->places.end, false};
        w->at        = num(&place, each);
        if (place.bad)
            return false;
    }
    while (!w->time_runs) {
        if (left(&w->times) < 8)
            return false;
        w->time_runs  = num32(&w->times);
        w->time_delta = num32(&w->times);
    }
    const u32 size = t->size ? t->size : num32(&w->sizes);
    if (w->sizes.bad || !size || w->at > file.n || size > file.n - w->at)
        return false;
    *out   = str_n(file.p + w->at, size);
    *delta = w->time_delta;
    w->at += size;
    w->time_runs--;
    w->in_chunk++;
    w->sample++;
    return true;
}

/**
 * Find the track of pictures and the one of their alpha; false when there is none.
 * @param d (Str)
 * @param color (Track*)
 * @param alpha (Track*)
 * @return (bool)
 */
static bool find_tracks(Str d, Track* color, Track* alpha) {
    Reader file = {(const u8*)d.p, (const u8*)d.p + d.n, false}, moov;
    *color = *alpha = (Track){0};
    if (!find_box(file, TAG('m', 'o', 'o', 'v'), &moov))
        return false;
    for (int pass = 0; pass < 2; pass++) {
        Reader r = moov;
        int n    = 0;
        for (Box b; next_box(&r, &b) && n < 16;) {
            if (b.type != TAG('t', 'r', 'a', 'k'))
                continue;
            Track t = {0};
            n++;
            read_track(&t, b.r);
            if (!t.count || !t.entry.p || !t.w || !t.h)
                continue;
            if (!pass && !color->count && !t.belongs && t.handler == TAG('p', 'i', 'c', 't'))
                *color = t;
            else if (pass && !alpha->count && t.belongs == color->id && t.belongs)
                *alpha = t;
        }
    }
    return color->count > 0;
}

/**
 * Return how often a sequence is shown, 0 for ever.
 * @param t (const Track*)
 * @return (int)
 */
static int loops_of(const Track* t) {
    if (!t->repeats)
        return t->piece ? 1 : 0;
    if (t->length == UINT64_MAX || !t->piece)
        return 0;
    const u64 n = t->length / t->piece + (t->length % t->piece != 0);
    return (int)CLAMP(n, 1, 65535);
}

/**
 * Decode a sequence of pictures.
 * @param d (Str)
 * @param color (const Track*)
 * @param alpha (const Track*)
 * @return (Image*)
 */
static Image* decode_sequence(Str d, const Track* color, const Track* alpha) {
    Anim an;
    Av1Decoder *dc = xmalloc(sizeof *dc), *da = xmalloc(sizeof *da);
    AvifPainter* p = NULL;
    Walk wc = walk_start(color), wa = walk_start(alpha);
    av1_open(dc, most_samples(d.n));
    av1_open(da, most_samples(d.n));
    anim_init(&an, color->w, color->h, d.n);
    Str bytes;
    u32 delta, other;
    for (int n = 0; n < MAX_FRAMES && walk_next(color, &wc, d, &bytes, &delta); n++) {
        Av1Frame *f = NULL, *af = NULL;
        bool ok = av1_decode(dc, bytes, &f) && f;
        if (ok && alpha->count)
            ok = walk_next(alpha, &wa, d, &bytes, &other) && av1_decode(da, bytes, &af) && af;
        ok = ok && f->width == color->w && f->height == color->h &&
             anim_work(&an, (u64)color->w * (u64)color->h);
        if (ok && !p) {
            AvifColor c = color_of(&dc->seq);
            Reader r    = color->entry;
            for (Box b; next_box(&r, &b);)
                if (b.type == TAG('c', 'o', 'l', 'r'))
                    read_colr(b.r, &c);
            p = avif_painter_new(&c, f->depth);
        }
        const AvifAlpha with = {.f = af, .full_range = da->seq.full_range};
        Surface* s           = ok ? avif_paint(p, f, &with, color->w, color->h) : NULL;
        av1_frame_unref(f);
        av1_frame_unref(af);
        const f32 ms  = color->scale ? (f32)((f64)delta * 1000 / color->scale) : 100;
        const bool on = s && anim_push(&an, &s, ms);
        surface_free(s);
        if (!on)
            break;
    }
    avif_painter_free(p);
    av1_close(dc);
    av1_close(da);
    free(dc);
    free(da);
    Image* im = anim_done(&an);
    if (im)
        im->loops = loops_of(color);
    return im;
}

/**
 * Read the meta box of a file.
 * @param a (Avif*)
 * @param d (Str)
 * @return (bool)
 */
static bool open_file(Avif* a, Str d) {
    *a       = (Avif){.file = d};
    Reader r = {(const u8*)d.p, (const u8*)d.p + d.n, false}, meta;
    return find_box(r, TAG('m', 'e', 't', 'a'), &meta) && read_meta(a, meta);
}

/**
 * Decode an AVIF file; NULL when it is damaged.
 * @param d (Str)
 * @return (Image*)
 */
Image* avif_decode(Str d) {
    Track color, alpha;
    Image* im = NULL;
    if (avif_kind(d) == 2 && find_tracks(d, &color, &alpha) &&
        image_plausible((u64)color.w, (u64)color.h, d.n))
        im = decode_sequence(d, &color, &alpha);
    if (im)
        return im;
    Avif a;
    if (open_file(&a, d))
        im = decode_still(&a);
    avif_free(&a);
    return im;
}

/**
 * Read the size of the picture from the boxes.
 * @param d (Str)
 * @param w (int*)
 * @param h (int*)
 * @return (bool)
 */
bool avif_size(Str d, int* w, int* h) {
    Track color, alpha;
    if (avif_kind(d) == 2 && find_tracks(d, &color, &alpha)) {
        *w = color.w;
        *h = color.h;
        return true;
    }
    Avif a;
    Reader r;
    bool ok = open_file(&a, d);
    if (ok) {
        const Item* it = item_of(&a, a.primary);
        int to[4];
        ok = first_prop(&a, it, TAG('i', 's', 'p', 'e'), &r) && (num32(&r), left(&r) >= 8);
        const u32 width = ok ? num32(&r) : 0, height = ok ? num32(&r) : 0;
        ok = width && height && width <= 65536 && height <= 65536;
        if (ok) {
            *w = (int)width;
            *h = (int)height;
            if (first_prop(&a, it, TAG('c', 'l', 'a', 'p'), &r) && read_crop(r, *w, *h, to)) {
                *w = to[2];
                *h = to[3];
            }
            if (turn_of(&a, it) >= 5) {
                const int swap = *w;
                *w             = *h;
                *h             = swap;
            }
        }
    }
    avif_free(&a);
    return ok;
}
