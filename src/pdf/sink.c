#include "internal.h"

#define TILE_PIXELS 256
#define TILES_MAX 4000
#define DOTS 0.8f

/**
 * Return the stream that is drawn to.
 * @param d (PdfDoc*)
 * @return (Stream*)
 */
Stream* stream_top(PdfDoc* d) { return &vec_last(&d->streams); }

/**
 * Free what a stream holds.
 * @param s (Stream*)
 * @return (void)
 */
void stream_free(Stream* s) {
    buf_free(&s->b);
    buf_free(&s->clips);
    vec_free(&s->levels);
}

/**
 * Append a matrix and concatenate it.
 * @param b (Buf*)
 * @param m (Mat)
 * @return (void)
 */
void put_mat(Buf* b, Mat m) {
    const f32 v[] = {m.a, m.b, m.c, m.d, m.e, m.f};
    for (int i = 0; i < 6; i++)
        put_fine(b, v[i]);
    buf_puts(b, S("cm "));
}

/**
 * Append a path as a rect if it is one that stays upright.
 * @param b (Buf*)
 * @param p (const Path*)
 * @param m (Mat)
 * @return (bool)
 */
static bool put_rect(Buf* b, const Path* p, Mat m) {
    const Point* q = p->pts.p;
    if (p->pts.n < 4 || p->pts.n > 5 || p->verbs.n < 5 || p->verbs.n > 6 || m.b != 0 || m.c != 0 ||
        vec_last(&p->verbs) != PATH_CLOSE)
        return false;
    for (size_t i = 1; i + 1 < p->verbs.n; i++)
        if (p->verbs.p[i] != PATH_LINE)
            return false;
    const bool wide = q[0].y == q[1].y && q[1].x == q[2].x && q[2].y == q[3].y && q[3].x == q[0].x,
               tall = q[0].x == q[1].x && q[1].y == q[2].y && q[2].x == q[3].x && q[3].y == q[0].y;
    if (!(wide || tall) || (p->pts.n == 5 && (q[4].x != q[0].x || q[4].y != q[0].y)))
        return false;
    const Point s = mat_apply(m, q[0].x, q[0].y), t = mat_apply(m, q[2].x, q[2].y);

    const f32 x = roundf(MIN(s.x, t.x) * 100) / 100, y = roundf(MIN(s.y, t.y) * 100) / 100;
    put_nums(
        b,
        (f32[]){x, y, roundf(MAX(s.x, t.x) * 100) / 100 - x, roundf(MAX(s.y, t.y) * 100) / 100 - y},
        4);
    buf_puts(b, S("re "));
    return true;
}

/**
 * Append a path.
 * @param b (Buf*)
 * @param p (const Path*)
 * @param m (Mat)
 * @return (void)
 */
void put_path(Buf* b, const Path* p, Mat m) {
    Point at = {0}, q[3];
    if (put_rect(b, p, m))
        return;
    size_t k = 0;
    for (size_t i = 0; i < p->verbs.n; i++) {
        const u8 verb = p->verbs.p[i];
        const int n   = verb == PATH_CLOSE ? 0 : verb == PATH_QUAD ? 2 : verb == PATH_CUBIC ? 3 : 1;
        for (int j = 0; j < n; j++, k++)
            q[j] = mat_apply(m, p->pts.p[k].x, p->pts.p[k].y);
        if (verb == PATH_QUAD) {
            const Point c = q[0], e = q[1];
            q[0] = (Point){at.x + (c.x - at.x) * 2 / 3, at.y + (c.y - at.y) * 2 / 3};
            q[1] = (Point){e.x + (c.x - e.x) * 2 / 3, e.y + (c.y - e.y) * 2 / 3};
            q[2] = e;
        }
        const int out = verb == PATH_QUAD ? 3 : n;
        for (int j = 0; j < out; j++) {
            put_num(b, q[j].x);
            put_num(b, q[j].y);
        }
        if (out)
            at = q[out - 1];
        buf_puts(b, verb == PATH_CLOSE  ? S("h ")
                    : verb == PATH_MOVE ? S("m ")
                    : verb == PATH_LINE ? S("l ")
                                        : S("c "));
    }
}

/**
 * Return a colour as a number, without its alpha.
 * @param c (Color)
 * @return (u32) 0xRRGGBB
 */
static u32 rgb_of(Color c) {
    const f32 v[] = {c.r, c.g, c.b};
    u32 out       = 0;
    for (int i = 0; i < 3; i++)
        out = out << 8 | (u32)lroundf((v[i] > 0 ? MIN(v[i], 1.f) : 0) * 255);
    return out;
}

/**
 * Set the colour that fills, or that of lines.
 * @param d (PdfDoc*)
 * @param c (Color)
 * @param line (bool)
 * @return (void)
 */
static void pen_color(PdfDoc* d, Color c, bool line) {
    Stream* s   = stream_top(d);
    const u32 v = s->veil ? 0xFFFFFF : rgb_of(c);
    u32* is     = line ? &s->pen.line : &s->pen.fill;
    if (*is == v)
        return;
    *is            = v;
    const bool one = v % 0x10101 == 0;
    for (int i = one ? 0 : 2; i >= 0; i--) {
        const f32 k = (f32)(v >> (8 * i) & 255) / 255;
        buf_printf(&s->b, "%.3g ", (f64)(k < 0.001f ? 0 : k));
    }
    buf_puts(&s->b, one ? line ? S("G ") : S("g ") : line ? S("RG ") : S("rg "));
}

/**
 * Return how pictures and gradients are laid over each other: in a mask, light takes the place of
 * alpha, and adds up as alpha does.
 * @param d (PdfDoc*)
 * @param blend (Blend)
 * @return (Blend)
 */
Blend veil_blend(PdfDoc* d, Blend blend) { return stream_top(d)->veil ? BLEND_SCREEN : blend; }

static const char* const blend_names[] = {
    [BLEND_MULTIPLY] = "Multiply",     [BLEND_SCREEN] = "Screen",
    [BLEND_OVERLAY] = "Overlay",       [BLEND_DARKEN] = "Darken",
    [BLEND_LIGHTEN] = "Lighten",       [BLEND_COLOR_DODGE] = "ColorDodge",
    [BLEND_COLOR_BURN] = "ColorBurn",  [BLEND_HARD_LIGHT] = "HardLight",
    [BLEND_SOFT_LIGHT] = "SoftLight",  [BLEND_DIFFERENCE] = "Difference",
    [BLEND_EXCLUSION] = "Exclusion",   [BLEND_HUE] = "Hue",
    [BLEND_SATURATION] = "Saturation", [BLEND_COLOR] = "Color",
    [BLEND_LUMINOSITY] = "Luminosity", [BLEND_PLUS] = "Screen",
};

/**
 * Set opacity, blending and mask of what is drawn next.
 * @param d (PdfDoc*)
 * @param alpha (f32)
 * @param blend (Blend)
 * @param mask (int)
 * @param inverse (bool)
 * @return (void)
 */
void pen_state(PdfDoc* d, f32 alpha, Blend blend, int mask, bool inverse) {
    Stream* s        = stream_top(d);
    const char* name = (size_t)blend < ARRAY_LEN(blend_names) ? blend_names[blend] : NULL;
    alpha            = roundf((alpha > 0 ? MIN(alpha, 1.f) : 0) * 1000) / 1000;
    if (!name)
        blend = BLEND_SRC_OVER;
    if (!s->pen.gs && alpha == 1 && blend == BLEND_SRC_OVER && !mask)
        return;
    PdfState* is = NULL;
    for (size_t i = d->states.n; i-- > 0 && !is;) {
        PdfState* o = &d->states.p[i];
        if (o->alpha == alpha && o->blend == blend && o->mask == mask && o->inverse == inverse)
            is = o;
    }
    if (!is) {
        Buf b = {0};
        vec_push(&d->states, (PdfState){alpha, blend, mask, inverse, obj_new(d)});
        is = &vec_last(&d->states);
        buf_printf(&b, "<</Type/ExtGState/ca %.3g/CA %.3g/BM/%s/SMask", (f64)alpha, (f64)alpha,
                   name ? name : "Normal");
        if (mask)
            buf_printf(&b, "<</Type/Mask/S/Luminosity/G %d 0 R%s>>", mask,
                       inverse ? "/TR<</FunctionType 2/Domain[0 1]/C0[1]/C1[0]/N 1>>" : "");
        else
            buf_puts(&b, S("/None"));
        buf_puts(&b, S(">>"));
        obj_put(d, is->obj, buf_str(&b));
        buf_free(&b);
    }
    if (s->pen.gs == is->obj)
        return;
    s->pen.gs = is->obj;
    page_use(d, USED_STATE, is->obj);
    buf_printf(&s->b, "/G%d gs ", is->obj);
}

/**
 * Write a content stream that can be drawn like a picture.
 * @param d (PdfDoc*)
 * @param content (Str)
 * @param box (Rect)
 * @param cs (const char*)
 * @return (int)
 */
int form_put(PdfDoc* d, Str content, Rect box, const char* cs) {
    const int n = obj_new(d);
    Buf b       = {0};
    buf_puts(&b, S("/Type/XObject/Subtype/Form/BBox["));
    put_nums(&b, (f32[]){box.x, box.y, box.x + box.w, box.y + box.h}, 4);
    buf_printf(&b, "]/Resources %d 0 R", vec_last(&d->pages).resources);
    if (cs)
        buf_printf(&b, "/Group<</S/Transparency/I true/CS/%s>>", cs);
    obj_stream(d, n, buf_str(&b), content);
    buf_free(&b);
    return n;
}

/**
 * Draw a form or picture.
 * @param d (PdfDoc*)
 * @param obj (int)
 * @return (void)
 */
static void put_object(PdfDoc* d, int obj) {
    page_use(d, USED_OBJECT, obj);
    buf_printf(&stream_top(d)->b, "/X%d Do ", obj);
}

/**
 * Open a level; q is written only when something is cut in it.
 * @param ud (void*)
 * @return (void)
 */
static void on_save(void* ud) {
    Stream* s = stream_top(ud);
    vec_push(&s->levels, (Level){.clips = s->clips.n});
}

/**
 * Close a level.
 * @param ud (void*)
 * @return (void)
 */
static void on_restore(void* ud) {
    Stream* s = stream_top(ud);
    if (!s->levels.n)
        return;
    const Level l = vec_pop(&s->levels);
    s->clips.n    = l.clips;
    if (!l.open)
        return;
    buf_puts(&s->b, S("Q\n"));
    s->pen = l.was;
}

/**
 * Cut what follows with a path.
 * @param d (PdfDoc*)
 * @param p (const Path*)
 * @param m (Mat)
 * @param evenodd (bool)
 * @return (void)
 */
void cut(PdfDoc* d, const Path* p, Mat m, bool evenodd) {
    Stream* s = stream_top(d);
    if (s->levels.n && !vec_last(&s->levels).open) {
        vec_last(&s->levels).open = true;
        vec_last(&s->levels).was  = s->pen;
        buf_puts(&s->b, S("q "));
    }
    const size_t at = s->clips.n;
    if (p->verbs.n)
        put_path(&s->clips, p, m);
    else
        buf_puts(&s->clips, S("0 0 0 0 re "));
    buf_puts(&s->clips, evenodd ? S("W* n\n") : S("W n\n"));
    buf_puts(&s->b, str_sub(buf_str(&s->clips), at, s->clips.n));
}

/**
 * Return the matrix that puts a picture where its pixels are pixels: w by h, the first row on top.
 * @param im (const PdfImage*)
 * @return (Mat)
 */
static Mat image_mat(const PdfImage* im) {
    static const Mat turn[] = {
        {1, 0, 0, 1, 0, 0}, {-1, 0, 0, 1, 1, 0}, {-1, 0, 0, -1, 1, 1}, {1, 0, 0, -1, 0, 1},
        {0, 1, 1, 0, 0, 0}, {0, 1, -1, 0, 1, 0}, {0, -1, -1, 0, 1, 1}, {0, -1, 1, 0, 0, 1},
    };
    return mat_mul((Mat){(f32)im->w, 0, 0, (f32)im->h, 0, 0},
                   mat_mul(turn[im->orientation - 1], (Mat){1, 0, 0, -1, 0, 1}));
}

/**
 * Draw a picture whose pixels are units of m.
 * @param d (PdfDoc*)
 * @param im (const PdfImage*)
 * @param m (Mat)
 * @return (void)
 */
static void put_image(PdfDoc* d, const PdfImage* im, Mat m) {
    Buf* b = &stream_top(d)->b;
    buf_puts(b, S("q "));
    put_mat(b, mat_mul(m, image_mat(im)));
    put_object(d, im->obj);
    buf_puts(b, S("Q\n"));
}

/**
 * Draw a part of a picture.
 * @param d (PdfDoc*)
 * @param s (const Surface*)
 * @param src (Rect)
 * @param dst (Rect)
 * @param m (Mat)
 * @param smooth (bool)
 * @param alpha (f32)
 * @param blend (Blend)
 * @return (void)
 */
static void draw_image(PdfDoc* d, const Surface* s, Rect src, Rect dst, Mat m, bool smooth,
                       f32 alpha, Blend blend) {
    if (rect_empty(src) || rect_empty(dst) || s->w < 1 || s->h < 1)
        return;
    const f32 kx = dst.w / src.w, ky = dst.h / src.h;
    const bool part = src.x > 0.01f || src.y > 0.01f || src.x + src.w < (f32)s->w - 0.01f ||
                      src.y + src.h < (f32)s->h - 0.01f;
    const PdfImage im = image_put(d, s, smooth, hypotf(m.a, m.b) * kx * (f32)s->w);
    pen_state(d, alpha, veil_blend(d, blend), 0, false);
    if (part) {
        Path p = {0};
        path_rect(&p, dst);
        on_save(d);
        cut(d, &p, m, false);
        path_free(&p);
    }
    put_image(d, &im, mat_mul(m, (Mat){kx, 0, 0, ky, dst.x - src.x * kx, dst.y - src.y * ky}));
    if (part)
        on_restore(d);
}

/**
 * Repeat a small surface in a larger one.
 * @param s (const Surface*)
 * @param nx (int)
 * @param ny (int)
 * @return (Surface*)
 */
static Surface* repeated(const Surface* s, int nx, int ny) {
    Surface* o = surface_new(s->w * nx, s->h * ny);
    for (int y = 0; o && y < o->h; y++)
        for (int x = 0; x < nx; x++)
            memcpy(o->px + (size_t)y * (size_t)o->stride + (size_t)(x * s->w),
                   s->px + (size_t)(y % s->h) * (size_t)s->stride, (size_t)s->w * 4);
    return o;
}

/**
 * Fill the clip with a picture that may repeat.
 * @param d (PdfDoc*)
 * @param paint (const Paint*)
 * @param m (Mat) from its pixels to units
 * @param area (Rect) of units
 * @return (void)
 */
static void put_tiles(PdfDoc* d, const Paint* paint, Mat m, Rect area) {
    const Surface* s = paint->image;
    Mat inv;
    if (!s || s->w < 1 || s->h < 1 || !mat_invert(m, &inv))
        return;
    const Rect r = mat_rect(inv, area);
    int from[2] = {0, 0}, n[2] = {1, 1}, size[2] = {s->w, s->h}, by[2] = {1, 1};
    const f32 lo[] = {r.x, r.y}, hi[] = {r.x + r.w, r.y + r.h};
    const bool tile[] = {paint->tile_x, paint->tile_y};
    for (int i = 0; i < 2; i++) {
        if (!tile[i])
            continue;
        const f32 a = floorf(lo[i] / (f32)size[i]), b = ceilf(hi[i] / (f32)size[i]);
        n[i] = (int)CLAMP(b - a, 1.f, 1e6f);
        if (n[i] > 4 && size[i] < TILE_PIXELS) {
            by[i] = MIN(n[i], (TILE_PIXELS + size[i] - 1) / size[i]);
            size[i] *= by[i];
            n[i] = (n[i] + by[i] - 1) / by[i];
        }
        n[i]    = MIN(n[i], TILES_MAX);
        from[i] = (int)CLAMP(a, -1e7f, 1e7f) * (size[i] / by[i]);
    }
    Surface* more     = by[0] > 1 || by[1] > 1 ? repeated(s, by[0], by[1]) : NULL;
    const PdfImage im = image_put(d, more ? more : s, paint->smooth, INFINITY);
    Buf* b            = &stream_top(d)->b;
    int row           = 0;
    if (n[0] > 1 && n[1] > 1) {
        const bool veil = stream_top(d)->veil;
        vec_push(&d->streams, (Stream){.veil = veil});
        for (int x = 0; x < n[0]; x++)
            put_image(d, &im, (Mat){1, 0, 0, 1, (f32)(x * size[0]), 0});
        Stream f = vec_pop(&d->streams);
        row =
            form_put(d, buf_str(&f.b), (Rect){0, 0, (f32)n[0] * (f32)size[0], (f32)size[1]}, NULL);
        stream_free(&f);
        b = &stream_top(d)->b;
    }
    buf_puts(b, S("q "));
    put_mat(b, m);
    for (int y = 0; y < n[1]; y++)
        for (int x = 0; x < (row ? 1 : n[0]); x++) {
            const Mat at = {1, 0, 0, 1, (f32)(from[0] + x * size[0]), (f32)(from[1] + y * size[1])};
            if (row) {
                buf_puts(b, S("q "));
                put_mat(b, at);
                put_object(d, row);
                buf_puts(b, S("Q\n"));
            } else
                put_image(d, &im, at);
        }
    buf_puts(b, S("Q\n"));
    surface_free(more);
}

/**
 * Fill a path.
 * @param d (PdfDoc*)
 * @param p (const Path*)
 * @param m (Mat)
 * @param evenodd (bool)
 * @param paint (const Paint*)
 * @param paint_m (Mat)
 * @param alpha (f32)
 * @param blend (Blend)
 * @return (void)
 */
static void fill(PdfDoc* d, const Path* p, Mat m, bool evenodd, const Paint* paint, Mat paint_m,
                 f32 alpha, Blend blend) {
    if (!p->verbs.n)
        return;
    if (paint->kind == PAINT_COLOR) {
        pen_state(d, alpha * paint->color.a, blend, 0, false);
        pen_color(d, paint->color, false);
        put_path(&stream_top(d)->b, p, m);
        buf_puts(&stream_top(d)->b, evenodd ? S("f*\n") : S("f\n"));
    } else if (paint->kind == PAINT_IMAGE) {
        on_save(d);
        cut(d, p, m, evenodd);
        pen_state(d, alpha, veil_blend(d, blend), 0, false);
        put_tiles(d, paint, mat_mul(paint_m, paint->xf),
                  rect_intersect(page_box(d), mat_rect(m, path_bounds(p))));
        on_restore(d);
    } else
        grad_fill(d, p, m, evenodd, paint, paint_m, alpha, blend);
}

/**
 * Set the pen for a line.
 * @param d (PdfDoc*)
 * @param s (const Stroke*)
 * @param k (f32) units for one of its own
 * @return (void)
 */
static void pen_line(PdfDoc* d, const Stroke* s, f32 k) {
    Stream* t   = stream_top(d);
    Pen* pen    = &t->pen;
    const f32 w = s->width * k, miter = MAX(s->miter, 1.f);
    if (pen->width != w) {
        put_num(&t->b, w);
        buf_puts(&t->b, S("w "));
        pen->width = w;
    }
    if (pen->cap != s->cap)
        buf_printf(&t->b, "%d J ", pen->cap = s->cap);
    if (pen->join != s->join)
        buf_printf(&t->b, "%d j ", pen->join = s->join);
    if (s->join == JOIN_MITER && pen->miter != miter) {
        put_num(&t->b, miter);
        buf_puts(&t->b, S("M "));
        pen->miter = miter;
    }
    f32 sum = 0;
    for (int i = 0; i < s->ndash; i++)
        sum += s->dash[i];
    Buf dash = {0};
    if (sum > 0) {
        buf_putc(&dash, '[');
        for (int i = 0; i < s->ndash; i++)
            put_num(&dash, MAX(s->dash[i], 0.f) * k);
        buf_putc(&dash, ']');
        put_num(&dash, (s->dash_off < 0 ? s->dash_off + 2 * sum * ceilf(-s->dash_off / (2 * sum))
                                        : s->dash_off) *
                           k);
        buf_puts(&dash, S("d "));
    }
    const u64 h = dash.n ? str_hash(buf_str(&dash)) : 0;
    if (pen->dash != h)
        buf_puts(&t->b, dash.n ? buf_str(&dash) : S("[]0 d "));
    pen->dash = h;
    buf_free(&dash);
}

/**
 * Draw a line; m does not distort it.
 * @param ud (void*)
 * @param p (const Path*)
 * @param m (Mat)
 * @param s (const Stroke*)
 * @param paint (const Paint*)
 * @param alpha (f32)
 * @param blend (Blend)
 * @return (void)
 */
static void on_stroke(void* ud, const Path* p, Mat m, const Stroke* s, const Paint* paint,
                      f32 alpha, Blend blend) {
    PdfDoc* d = ud;
    if (!p->verbs.n || !(s->width > 0))
        return;
    pen_state(d, alpha * paint->color.a, blend, 0, false);
    pen_color(d, paint->color, true);
    m = mat_mul(d->base, m);
    pen_line(d, s, hypotf(m.a, m.b));
    put_path(&stream_top(d)->b, p, m);
    buf_puts(&stream_top(d)->b, S("S\n"));
}

/**
 * Start a group.
 * @param ud (void*)
 * @param opacity (f32)
 * @param blend (Blend)
 * @return (void)
 */
static void on_push(void* ud, f32 opacity, Blend blend) {
    PdfDoc* d       = ud;
    const bool veil = stream_top(d)->veil || blend == BLEND_DST_IN || blend == BLEND_DST_OUT;
    vec_push(&d->streams, (Stream){.opacity = opacity,
                                   .veil    = veil,
                                   .blend   = blend,
                                   .pen     = {.width = 1, .miter = 10}});
}

/**
 * Put all that a stream has so far behind a mask, and go on with the clips that were set.
 * @param d (PdfDoc*)
 * @param mask (int)
 * @param inverse (bool)
 * @return (void)
 */
static void mask_all(PdfDoc* d, int mask, bool inverse) {
    Stream* s     = stream_top(d);
    const Pen new = {.width = 1, .miter = 10};
    for (size_t i = 0; i < s->levels.n; i++)
        if (s->levels.p[i].open)
            buf_puts(&s->b, S("Q "));
    const int all = form_put(d, buf_str(&s->b), page_box(d), "DeviceRGB");
    s->b.n        = 0;
    s->pen        = new;
    buf_puts(&s->b, S("q "));
    pen_state(d, 1, BLEND_SRC_OVER, mask, inverse);
    put_object(d, all);
    buf_puts(&s->b, S("Q\n"));
    s->pen          = new;
    const Str clips = buf_str(&s->clips);
    buf_puts(&s->b, str_sub(clips, 0, s->levels.n ? s->levels.p[0].clips : clips.n));
    for (size_t i = 0; i < s->levels.n; i++) {
        Level* l = &s->levels.p[i];
        l->was   = new;
        if (l->open)
            buf_puts(&s->b, S("q "));
        buf_puts(&s->b, str_sub(clips, l->clips, i + 1 < s->levels.n ? l[1].clips : clips.n));
    }
}

/**
 * End a group and draw it.
 * @param ud (void*)
 * @param mask (const Surface*)
 * @param dst (Rect)
 * @param m (Mat)
 * @param luminance (bool)
 * @return (void)
 */
static void on_pop(void* ud, const Surface* mask, Rect dst, Mat m, bool luminance) {
    PdfDoc* d = ud;
    if (d->streams.n < 2)
        return;
    int form = 0, mask_form = 0;
    Stream s        = vec_pop(&d->streams);
    const bool cuts = s.blend == BLEND_DST_IN || s.blend == BLEND_DST_OUT;
    if (s.b.n || cuts)
        form = form_put(d, buf_str(&s.b), page_box(d), "DeviceRGB");
    if (mask && form) {
        on_push(d, 1, BLEND_SRC_OVER);
        stream_top(d)->veil = !luminance;
        draw_image(d, mask, (Rect){0, 0, (f32)mask->w, (f32)mask->h}, dst, mat_mul(d->base, m),
                   true, 1, BLEND_SRC_OVER);
        Stream v  = vec_pop(&d->streams);
        mask_form = form_put(d, buf_str(&v.b), page_box(d), "DeviceRGB");
        stream_free(&v);
    }
    if (cuts) {
        mask_all(d, form, s.blend == BLEND_DST_OUT);
    } else if (form) {
        pen_state(d, s.opacity, s.blend, mask_form, false);
        put_object(d, form);
        buf_putc(&stream_top(d)->b, '\n');
    }
    stream_free(&s);
}

typedef struct Run {
    PdfDoc* d;
    PdfFont* pf;
    Font* f;
    f32 size, bold, skew;
    const GlyphPos* g;
    int n;
    const GlyphText* t;
    Mat m;
    f32 dots;
} Run;

/**
 * Return where the text of a glyph begins.
 * @param r (const Run*)
 * @param i (int)
 * @return (u32)
 */
static u32 cluster(const Run* r, int i) {
    return *(const u32*)(const void*)((const char*)r->t->cluster + r->t->stride * (size_t)i);
}

/**
 * Return the text a glyph stands for. That of several glyphs belongs to the first of them.
 * @param r (const Run*)
 * @param i (int)
 * @return (Str)
 */
static Str glyph_text(const Run* r, int i) {
    if (!r->t || !r->t->text.n || !r->t->cluster)
        return S("");
    const u32 c = cluster(r, i);
    if (i > 0 && cluster(r, i - 1) == c)
        return S("");
    u32 end = r->t->end;
    int k   = i + 1;
    while (k < r->n && cluster(r, k) == c)
        k++;
    if (k < r->n && cluster(r, k) > c)
        end = cluster(r, k);
    else if (i > 0 && cluster(r, i - 1) > c)
        end = cluster(r, i - 1);
    return end > c ? str_sub(r->t->text, c, end) : S("");
}

/**
 * Set how the characters that follow are drawn.
 * @param r (const Run*)
 * @param size (f32) in units
 * @param mode (u8) 0 filled, 2 with a line around, 3 not at all
 * @return (void)
 */
static void pen_text(const Run* r, f32 size, u8 mode) {
    Stream* s = stream_top(r->d);
    if (s->pen.mode != mode)
        buf_printf(&s->b, "%d Tr ", s->pen.mode = mode);
    if (mode == 2)
        pen_line(r->d, &(Stroke){.width = r->bold, .miter = 4, .join = JOIN_MITER}, size);
    if (s->pen.font == r->pf->obj && s->pen.font_size == size)
        return;
    s->pen.font      = r->pf->obj;
    s->pen.font_size = size;
    page_use(r->d, USED_FONT, r->pf->obj);
    buf_printf(&s->b, "/F%d ", r->pf->obj);
    put_num(&s->b, size);
    buf_puts(&s->b, S("Tf "));
}

/**
 * Write glyphs from a to b as text.
 * @param r (const Run*)
 * @param a (int)
 * @param b (int)
 * @param mode (u8)
 * @return (void)
 */
static void put_text(const Run* r, int a, int b, u8 mode) {
    const Mat m = r->m;
    const f32 k = hypotf(m.a, m.b), size = roundf(r->size * k * 100) / 100;
    if (!(size > 0))
        return;
    Buf* o = &stream_top(r->d)->b;
    pen_text(r, size, mode);
    buf_puts(o, S("BT "));
    const f32 to_em = r->size > 0 ? 1000 * r->size * k / size / r->size : 0;
    for (int i = a; i < b;) {
        const Point at = mat_apply(m, r->g[i].x, r->g[i].y);
        const f32 v[]  = {m.a / k, m.b / k, (r->skew * m.a - m.c) / k, (r->skew * m.b - m.d) / k};
        for (int j = 0; j < 4; j++)
            put_fine(o, v[j]);
        put_num(o, at.x);
        put_num(o, at.y);
        buf_puts(o, S("Tm[<"));
        const f32 x = r->g[i].x, y = r->g[i].y;
        f32 pen = 0;
        for (; i < b && r->g[i].y == y; i++) {
            const u32 cid  = font_cid(r->d, r->pf, r->g[i].gid, glyph_text(r, i));
            const f32 want = (r->g[i].x - x) * to_em, off = roundf(pen - want);
            if (fabsf(off) >= 1) {
                buf_putc(o, '>');
                put_num(o, off);
                buf_putc(o, '<');
                pen -= off;
            }
            buf_printf(o, "%04X", cid);
            pen += r->pf->glyphs.p[cid].adv;
        }
        buf_puts(o, S(">]TJ "));
    }
    buf_puts(o, S("ET\n"));
}

/**
 * Tell whether a glyph has colours of its own.
 * @param r (const Run*)
 * @param i (int)
 * @return (bool)
 */
static bool has_colors(const Run* r, int i) {
    const GlyphSource* src = gfx_glyph_source();
    Rect box;
    u32 gid;
    Color col;
    bool own;
    return src->bitmap(r->f, r->g[i].gid, r->dots, &box) ||
           src->color_layers(r->f, r->g[i].gid, &gid, &col, &own, 1) > 0;
}

/**
 * Draw a glyph that has colours of its own, or a paint that is no colour.
 * @param r (const Run*)
 * @param i (int)
 * @param paint (const Paint*)
 * @param alpha (f32)
 * @param blend (Blend)
 * @return (bool) false: it is an ordinary one
 */
static bool special_glyph(const Run* r, int i, const Paint* paint, f32 alpha, Blend blend) {
    const GlyphSource* src = gfx_glyph_source();
    const GlyphPos* g      = &r->g[i];
    const Mat em = mat_mul(r->m, (Mat){r->size, 0, -r->skew * r->size, r->size, g->x, g->y});
    Rect box;
    u32 gids[64];
    Color cols[64];
    bool own[64];
    const Surface* pic = src->bitmap(r->f, g->gid, r->dots, &box);
    if (pic) {
        draw_image(r->d, pic, (Rect){0, 0, (f32)pic->w, (f32)pic->h}, box, em, true,
                   alpha * (paint->kind == PAINT_COLOR ? paint->color.a : 1), blend);
        return true;
    }
    const int n = src->color_layers(r->f, g->gid, gids, cols, own, 64);
    if (!n && paint->kind == PAINT_COLOR)
        return false;
    for (int k = 0; k < MAX(n, 1); k++) {
        Path o        = {0};
        const Paint p = n && !own[k] ? paint_color(cols[k]) : *paint;
        if (src->outline(r->f, n ? gids[k] : g->gid, &o))
            fill(r->d, &o, em, false, &p, r->m, alpha, blend);
        path_free(&o);
    }
    return true;
}

/**
 * Draw glyphs.
 * @param ud (void*)
 * @param f (Font*)
 * @param size (f32)
 * @param g (const GlyphPos*)
 * @param n (int)
 * @param paint (const Paint*)
 * @param bold (f32)
 * @param skew (f32)
 * @param m (Mat)
 * @param alpha (f32)
 * @param blend (Blend)
 * @param text (const GlyphText*)
 * @return (void)
 */
static void on_glyphs(void* ud, Font* f, f32 size, const GlyphPos* g, int n, const Paint* paint,
                      f32 bold, f32 skew, Mat m, f32 alpha, Blend blend, const GlyphText* text) {
    PdfDoc* d   = ud;
    m           = mat_mul(d->base, m);
    const Run r = {d,
                   font_of(d, f),
                   f,
                   size,
                   bold,
                   skew,
                   g,
                   n,
                   text,
                   m,
                   MIN(size * hypotf(m.a, m.b) * DOTS, 160.f)};
    for (int i = 0, end; i < n; i = end) {
        end = i + 1;
        if (special_glyph(&r, i, paint, alpha, blend)) {
            put_text(&r, i, end, 3);
            continue;
        }
        while (end < n && !has_colors(&r, end))
            end++;
        pen_state(d, alpha * paint->color.a, blend, 0, false);
        pen_color(d, paint->color, false);
        if (bold > 0)
            pen_color(d, paint->color, true);
        put_text(&r, i, end, bold > 0 ? 2 : 0);
    }
}

/**
 * Cut with a path in units.
 * @param ud (void*)
 * @param p (const Path*)
 * @param m (Mat)
 * @param evenodd (bool)
 * @return (void)
 */
static void on_clip(void* ud, const Path* p, Mat m, bool evenodd) {
    PdfDoc* d = ud;
    cut(d, p, mat_mul(d->base, m), evenodd);
}

/**
 * Fill a path in units.
 * @param ud (void*)
 * @param p (const Path*)
 * @param m (Mat)
 * @param evenodd (bool)
 * @param paint (const Paint*)
 * @param paint_m (Mat)
 * @param alpha (f32)
 * @param blend (Blend)
 * @return (void)
 */
static void on_fill(void* ud, const Path* p, Mat m, bool evenodd, const Paint* paint, Mat paint_m,
                    f32 alpha, Blend blend) {
    PdfDoc* d = ud;
    fill(d, p, mat_mul(d->base, m), evenodd, paint, mat_mul(d->base, paint_m), alpha, blend);
}

/**
 * Draw a part of a picture in units.
 * @param ud (void*)
 * @param s (const Surface*)
 * @param src (Rect)
 * @param dst (Rect)
 * @param m (Mat)
 * @param smooth (bool)
 * @param alpha (f32)
 * @param blend (Blend)
 * @return (void)
 */
static void on_image(void* ud, const Surface* s, Rect src, Rect dst, Mat m, bool smooth, f32 alpha,
                     Blend blend) {
    PdfDoc* d = ud;
    draw_image(d, s, src, dst, mat_mul(d->base, m), smooth, alpha, blend);
}

/**
 * Set up the sink of a file.
 * @param d (PdfDoc*)
 * @return (void)
 */
void sink_init(PdfDoc* d) {
    d->sink = (CanvasSink){d,         on_save,  on_restore, on_clip, on_fill,
                           on_stroke, on_image, on_glyphs,  on_push, on_pop};
}
