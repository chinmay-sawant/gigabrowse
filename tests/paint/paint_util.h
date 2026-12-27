#ifndef PAINT_UTIL_H
#define PAINT_UTIL_H
#include "../layout/page.h"
#include "paint.h"
#include "css_props.h"

static struct PuSvg {
    Page* p;
    Str url;
    SvgDoc* doc;
    Surface* px;
} pu_svgs[64];

static int pu_nsvgs;

/**
 * Return the SVG picture at a URL, cached with the page; NULL for anything else.
 * @param p (Page*)
 * @param url (Str)
 * @return (struct PuSvg*)
 */
PG struct PuSvg* pu_svg(Page* p, Str url) {
    ptrdiff_t hash = str_find_ch(url, '#');
    Str bare       = hash < 0 ? url : str_sub(url, 0, (size_t)hash),
        frag       = hash < 0 ? S("") : str_sub(url, (size_t)hash + 1, url.n);
    if (!str_ends(bare, S(".svg")) && !str_starts(url, S("data:image/svg")))
        return NULL;
    for (int i = 0; i < pu_nsvgs; i++)
        if (pu_svgs[i].p == p && str_eq(pu_svgs[i].url, url))
            return pu_svgs[i].doc ? &pu_svgs[i] : NULL;
    Buf b = {0};
    if (pu_nsvgs == 64 || !page_fetch(p, str_starts(url, S("data:")) ? bare : url, &b)) {
        buf_free(&b);
        return NULL;
    }
    pu_svgs[pu_nsvgs++] =
        (struct PuSvg){p, arena_str(&p->a, url), svg_doc_new(buf_str(&b), frag), NULL};
    buf_free(&b);
    return pu_svgs[pu_nsvgs - 1].doc ? &pu_svgs[pu_nsvgs - 1] : NULL;
}

static struct PuStored {
    Page* p;
    const Image* im;
    Surface* s;
} pu_stores[32];

static int pu_nstores;

/**
 * Return the first frame of an image without its EXIF orientation; owned by the cache.
 * @param p (Page*)
 * @param m (Image*)
 * @return (Surface*)
 */
PG Surface* pu_stored(Page* p, Image* m) {
    if (m->orientation < 2)
        return m->frames[0].s;
    for (int i = 0; i < pu_nstores; i++)
        if (pu_stores[i].im == m)
            return pu_stores[i].s;
    Surface* s = pu_nstores < 32 ? image_unorient(m->frames[0].s, m->orientation) : NULL;
    if (!s)
        return m->frames[0].s;
    pu_stores[pu_nstores++] = (struct PuStored){p, m, s};
    return s;
}

/**
 * Tell whether an element has image-orientation: none.
 * @param e (const Element*)
 * @return (bool)
 */
PG bool pu_wants_stored(const Element* e) {
    return e->style && str_eq(style_text(e->style, PROP_image_orientation), S("none"));
}

/**
 * Return the picture of a CSS image and its natural size (PaintHooks.image).
 * @param ud (void*)
 * @param im (const CssImage*)
 * @param w (f32*)
 * @param h (f32*)
 * @param ratio (f32*)
 * @return (Surface*)
 */
PG Surface* pu_image(void* ud, const CssImage* im, f32* w, f32* h, f32* ratio) {
    Page* p         = ud;
    struct PuSvg* v = pu_svg(p, im->url);
    ReplacedInfo ri;
    if (v) {
        if (!svg_doc_size(v->doc, &ri))
            return NULL;
        *w     = ri.has_w ? ri.w : 0;
        *h     = ri.has_h ? ri.h : 0;
        *ratio = ri.ratio;
        if (!v->px) {
            v->px     = surface_new(64, 64);
            Canvas* c = canvas_new(v->px);
            svg_doc_paint(v->doc, c, (Rect){0, 0, 64, 64});
            canvas_free(c);
        }
        return v->px;
    }
    Image* m = page_image(p, im->url);
    if (!m || !m->nframes)
        return NULL;
    Surface* s = im->as_stored ? pu_stored(p, m) : m->frames[0].s;
    *w         = (f32)s->w;
    *h         = (f32)s->h;
    *ratio     = s->h ? *w / *h : 0;
    return s;
}

/**
 * Return the SVG document of a CSS image, or NULL (PaintHooks.vector).
 * @param ud (void*)
 * @param im (const CssImage*)
 * @return (SvgDoc*)
 */
PG SvgDoc* pu_vector(void* ud, const CssImage* im) {
    struct PuSvg* v = pu_svg(ud, im->url);
    return v ? v->doc : NULL;
}

/**
 * Of a srcset with densities the smallest that is enough at 1x, or else the largest; the first one
 * when there are widths.
 * @param s (Str)
 * @param density (f32*)
 * @return (Str)
 */
PG Str pu_srcset(Str s, f32* density) {
    Str best = {0};
    f32 have = 0;
    for (size_t i = 0; i < s.n;) {
        while (i < s.n && (ch_ws((u8)s.p[i]) || s.p[i] == ','))
            i++;
        size_t from = i;
        while (i < s.n && !ch_ws((u8)s.p[i]))
            i++;
        Str url   = str_sub(s, from, i);
        bool bare = false;
        if (!str_starts(url, S("data:"))) {
            const ptrdiff_t c = str_find_ch(url, ',');
            if (c >= 0) {
                url  = str_sub(url, 0, (size_t)c);
                i    = from + (size_t)c;
                bare = true;
            }
        }
        from = i;
        while (!bare && i < s.n && s.p[i] != ',')
            i++;
        const Str d = str_trim(str_sub(s, from, i));
        char num[32];
        snprintf(num, sizeof num, "%.*s", (int)MIN(d.n, 31), d.p ? d.p : "");
        const f32 x = d.n && d.p[d.n - 1] == 'x' ? strtof(num, NULL) : 1;
        if (url.n && x > 0 && (!best.n || (have < 1 ? x > have : x >= 1 && x < have))) {
            best = url;
            have = x;
        }
    }
    if (best.n)
        *density = have;
    return best;
}

/**
 * Return the image URL of an element and the pixel density of the chosen source.
 * @param e (Element*)
 * @param density (f32*)
 * @return (Str)
 */
PG Str pu_src(Element* e, f32* density) {
    *density = 1;
    if (el_is(&e->n, T_object))
        return el_get(e, A_data);
    if (el_is(&e->n, T_img)) {
        for (Element* s = e->n.parent && el_is(e->n.parent, T_picture) ? el_first_child(e->n.parent)
                                                                       : NULL;
             s && s != e; s = el_next_sibling(s))
            if (el_is(&s->n, T_source) && el_get(s, A_srcset).n)
                return pu_srcset(el_get(s, A_srcset), density);
        if (el_get(e, A_srcset).n)
            return pu_srcset(el_get(e, A_srcset), density);
    }
    return el_is(&e->n, T_video) ? el_get(e, A_poster) : el_get(e, A_src);
}

/**
 * Get the natural size of an image element; false when it has no image.
 * @param p (Page*)
 * @param e (Element*)
 * @param out (ReplacedInfo*)
 * @return (bool)
 */
PG bool pu_info(Page* p, Element* e, ReplacedInfo* out) {
    if (e->ns != NS_HTML ||
        (e->tag != T_img && e->tag != T_object && e->tag != T_embed && e->tag != T_video))
        return false;
    f32 x;
    Str src         = pu_src(e, &x);
    struct PuSvg* v = src.n ? pu_svg(p, src) : NULL;
    if (v) {
        if (!svg_doc_size(v->doc, out))
            return false;
    } else {
        Image* m = src.n ? page_image(p, src) : NULL;
        if (!m)
            return false;
        const bool turn = m->orientation > 4 && pu_wants_stored(e);
        const f32 w = (f32)(turn ? m->h : m->w), h = (f32)(turn ? m->w : m->h);
        *out = (ReplacedInfo){true, true, w, h, h > 0 ? w / h : 0};
    }
    out->w /= x;
    out->h /= x;
    const Rect part = paint_view_box(e->style, out->w, out->h);
    if (part.w > 0 && part.h > 0) {
        out->w     = part.w;
        out->h     = part.h;
        out->ratio = part.w / part.h;
    }
    return true;
}

/**
 * Compute the shape-outside of a float with images from the page.
 * @param ud (void*)
 * @param s (FloatShape*)
 * @return (bool)
 */
PG bool pu_float_shape(void* ud, FloatShape* s) {
    const PaintHooks h = {.ud = ud, .image = pu_image, .vector = pu_vector};
    return paint_float_shape(&h, s);
}

/**
 * Give the layout test pages image sizes and float shapes, before main() runs.
 * @return (void)
 */
__attribute__((constructor)) static void pu_hook(void) {
    page_more_replaced = pu_info;
    page_float_shape   = pu_float_shape;
}

static int pu_depth;
PG void pu_free(Page* p);
PG void pu_frame(Page* p, Element* e, Canvas* c, Rect r);

/**
 * Paint an image, video poster or frame into its content box (PaintHooks.replaced).
 * @param ud (void*)
 * @param e (Element*)
 * @param c (Canvas*)
 * @param r (Rect)
 * @return (void)
 */
PG void pu_replaced(void* ud, Element* e, Canvas* c, Rect r) {
    Page* p                 = ud;
    const ComputedStyle* cs = e->style;
    if (el_is(&e->n, T_iframe)) {
        pu_frame(p, e, c, r);
        return;
    }
    if (el_is(&e->n, T_canvas) || !cs)
        return;
    f32 x;
    Str src           = pu_src(e, &x);
    struct PuSvg* v   = src.n ? pu_svg(p, src) : NULL;
    Image* m          = v || !src.n ? NULL : page_image(p, src);
    const Surface* px = NULL;
    f32 w = r.w, h = r.h, nw, nh;
    if (v) {
        ReplacedInfo ri;
        if (!svg_doc_size(v->doc, &ri))
            return;
        f32 ratio = ri.ratio > 0 ? ri.ratio : ri.has_w && ri.has_h && ri.h > 0 ? ri.w / ri.h : 0;
        nw        = ri.has_w ? ri.w : 0;
        nh        = ri.has_h ? ri.h : 0;
        if (nw > 0 && !(nh > 0))
            nh = ratio > 0 ? nw / ratio : r.h;
        else if (nh > 0 && !(nw > 0))
            nw = ratio > 0 ? nh * ratio : r.w;
        else if (!(nw > 0)) {
            if (ratio > 0) {
                nw = MIN(r.w, r.h * ratio);
                nh = nw / ratio;
            } else {
                nw = r.w;
                nh = r.h;
            }
        }
    } else if (m && m->nframes) {
        px = pu_wants_stored(e) ? pu_stored(p, m) : m->frames[0].s;
        nw = (f32)px->w / x;
        nh = (f32)px->h / x;
    } else
        return;
    const Rect part = paint_view_box(cs, nw, nh);
    const f32 all_w = nw, all_h = nh;
    nw    = part.w;
    nh    = part.h;
    f32 k = MIN(w / nw, h / nh);
    switch (cs->object_fit) {
    case 1:
        w = nw * k;
        h = nh * k;
        break;
    case 2:
        k = MAX(r.w / nw, r.h / nh);
        w = nw * k;
        h = nh * k;
        break;
    case 3:
        w = nw;
        h = nh;
        break;
    case 4:
        k = MIN(k, 1);
        w = nw * k;
        h = nh * k;
        break;
    default:
        break;
    }
    Rect d = {r.x + len_resolve(cs->object_x, r.w - w), r.y + len_resolve(cs->object_y, r.h - h), w,
              h};
    d      = canvas_snap(c, d);
    canvas_save(c);
    if (nw != all_w || nh != all_h) {
        canvas_clip_rect(c, d);
        d = paint_whole_of(part, d, all_w, all_h);
    }
    if (v)
        svg_doc_paint(v->doc, c, d);
    else
        canvas_draw_image(c, px, (Rect){0, 0, (f32)px->w, (f32)px->h}, d, cs->image_rendering == 0);
    canvas_restore(c);
}

/**
 * Return the paint hooks of a test page.
 * @param p (Page*)
 * @return (PaintHooks)
 */
PG PaintHooks pu_hooks(Page* p) {
    return (PaintHooks){.ud = p, .image = pu_image, .replaced = pu_replaced, .vector = pu_vector};
}

/**
 * Load and paint the document of an iframe, at most four levels deep.
 * @param p (Page*)
 * @param e (Element*)
 * @param c (Canvas*)
 * @param r (Rect)
 * @return (void)
 */
PG void pu_frame(Page* p, Element* e, Canvas* c, Rect r) {
    Str doc = el_get(e, A_srcdoc), src = el_get(e, A_src);
    if (pu_depth > 3 || r.w < 1 || r.h < 1)
        return;
    Page* f  = NULL;
    Buf path = {0}, data = {0};
    if (doc.p) {
        char* d = str_dupz(p->dir);
        f       = page_open(doc, d, false, r.w, r.h, false);
        free(d);
    } else if (str_starts(src, S("data:")) && page_fetch(p, src, &data))
        f = page_open(buf_str(&data), ".", false, r.w, r.h, false);
    else {
        page_path(p, src, &path);
        if (path.n && !str_ends(buf_str(&path), S(".png")))
            f = page_file(path.p, r.w, r.h, false);
    }
    buf_free(&path);
    buf_free(&data);
    if (!f)
        return;
    pu_depth++;
    canvas_save(c);
    canvas_clip_rect(c, r);
    canvas_concat(c, (Mat){1, 0, 0, 1, r.x, r.y});
    PaintHooks h = pu_hooks(f);
    paint_page(f->l, c, &(PaintOpts){.hooks = &h, .scale = 1, .clip = {0, 0, r.w, r.h}});
    canvas_restore(c);
    pu_depth--;
    pu_free(f);
}

/**
 * Paint a page from a scroll offset; h may be NULL. The caller frees the surface.
 * @param p (Page*)
 * @param scale (f32)
 * @param sx (f32)
 * @param sy (f32)
 * @param h (PaintHooks*)
 * @return (Surface*)
 */
PG Surface* pu_paint(Page* p, f32 scale, f32 sx, f32 sy, PaintHooks* h) {
    PaintHooks k = pu_hooks(p);
    if (!h)
        h = &k;
    Surface* s = surface_new((int)(p->vw * scale), (int)(p->vh * scale));
    Canvas* c  = canvas_new(s);
    canvas_clear(c, (Color){1, 1, 1, 1});
    paint_page(p->l, c,
               &(PaintOpts){.hooks    = h,
                            .scale    = scale,
                            .clip     = {sx, sy, p->vw, p->vh},
                            .scroll_x = sx,
                            .scroll_y = sy});
    canvas_free(c);
    return s;
}

/**
 * Free a page and its cached pictures.
 * @param p (Page*)
 * @return (void)
 */
PG void pu_free(Page* p) {
    for (int i = pu_nstores; i-- > 0;)
        if (pu_stores[i].p == p) {
            surface_free(pu_stores[i].s);
            pu_stores[i] = pu_stores[--pu_nstores];
        }
    for (int i = pu_nsvgs; i-- > 0;)
        if (pu_svgs[i].p == p) {
            svg_doc_free(pu_svgs[i].doc);
            surface_free(pu_svgs[i].px);
            pu_svgs[i] = pu_svgs[--pu_nsvgs];
        }
    paint_invalidate(p->l, NULL);
    page_free(p);
}
#endif
