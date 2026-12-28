#include "svg_int.h"
#include "image.h"
#include "net.h"

typedef struct Cached {
    Str url;
    Image* im;
    SvgDoc* doc;
    Surface* raster;
    f32 rw, rh;
    size_t bytes;
    int busy;
    struct Cached* next;
} Cached;

static Cached* cache;
static size_t cache_bytes;

enum { CACHE_MAX = 48 << 20 };

static int svg_nesting;

/**
 * Free an entry of the cache of data: images with all it owns.
 * @param c (Cached*)
 * @return (void)
 */
static void cached_free(Cached* c) {
    free((void*)c->url.p);
    image_free(c->im);
    svg_doc_free(c->doc);
    surface_free(c->raster);
    free(c);
}

/**
 * Decode base64, also the url-safe kind, up to the first =; false at any other character.
 * @param s (Str)
 * @param out (Buf*)
 * @return (bool)
 */
static bool base64(Str s, Buf* out) {
    u32 acc  = 0;
    int bits = 0;
    buf_reserve(out, s.n / 4 * 3 + 3);
    for (size_t i = 0; i < s.n; i++) {
        int c = (u8)s.p[i], v = c >= 'A' && c <= 'Z'   ? c - 'A'
                                : c >= 'a' && c <= 'z' ? c - 'a' + 26
                                : ch_digit(c)          ? c - '0' + 52
                                : c == '+' || c == '-' ? 62
                                : c == '/' || c == '_' ? 63
                                                       : -1;
        if (v < 0) {
            if (ch_ws(c))
                continue;
            if (c == '=')
                break;
            return false;
        }
        acc = acc << 6 | (u32)v;
        if ((bits += 6) >= 8) {
            bits -= 8;
            buf_putc(out, (char)(acc >> bits));
        }
    }
    return true;
}

/**
 * Decode the body of a data: url and tell whether it is SVG; false when it is malformed.
 * @param u (Str)
 * @param out (Buf*)
 * @param svg (bool*)
 * @return (bool)
 */
static bool data_url(Str u, Buf* out, bool* svg) {
    ptrdiff_t comma = str_find_ch(u, ',');
    if (comma < 0)
        return false;
    Str head = str_sub(u, 5, (size_t)comma), body = str_sub(u, (size_t)comma + 1, u.n);
    bool b64 = head.n >= 6 && str_ieq(str_sub(head, head.n - 6, head.n), S("base64"));
    *svg     = head.n >= 13 && str_ieq(str_sub(head, 0, 13), S("image/svg+xml"));
    if (*svg || !b64) {
        ptrdiff_t h = str_find_ch(body, '#');
        if (h >= 0 && !b64)
            body = str_sub(body, 0, (size_t)h);
    }
    Buf raw = {0};
    if (str_find_ch(body, '%') >= 0) {
        url_percent_decode(body, &raw);
        body = buf_str(&raw);
    }
    bool ok = true;
    if (b64)
        ok = base64(body, out);
    else
        buf_puts(out, body);
    buf_free(&raw);
    return ok;
}

/**
 * Return the cached image of a data: url, decoded if new; never NULL, but it may hold nothing.
 * @param url (Str)
 * @param owner (u64)
 * @return (Cached*)
 */
static Cached* data_image(Str url, u64 owner) {
    for (Cached **p = &cache, *c; (c = *p); p = &c->next)
        if (str_eq(c->url, url)) {
            *p      = c->next;
            c->next = cache;
            cache   = c;
            return c;
        }
    Buf b = {0};
    bool svg;
    Cached* c = xcalloc(1, sizeof *c);
    c->url    = (Str){str_dupz(url), url.n};
    if (data_url(url, &b, &svg)) {
        if (svg)
            c->doc = svg_doc_new(buf_str(&b), (Str){0});
        else
            c->im = image_decode_for(buf_str(&b), owner, false);
        if (c->doc)
            c->doc->d->picture_owner = owner;
    }
    c->bytes = url.n + (c->im ? (size_t)c->im->w * (size_t)c->im->h * 4 : 0);
    buf_free(&b);
    c->next = cache;
    cache   = c;
    cache_bytes += c->bytes;
    while (cache_bytes > CACHE_MAX) {
        Cached** last = NULL;
        for (Cached** p = &cache->next; *p; p = &(*p)->next)
            if (!(*p)->busy)
                last = p;
        if (!last)
            break;
        Cached* o = *last;
        *last     = o->next;
        cache_bytes -= o->bytes;
        cached_free(o);
    }
    return c;
}

/**
 * Forget the data: images of all pages but those that are being painted.
 * @return (size_t) their number
 */
size_t svg_images_forget(void) {
    size_t n = 0;
    for (Cached** p = &cache; *p;) {
        Cached* c = *p;
        if (c->busy) {
            p = &c->next;
            continue;
        }
        *p = c->next;
        cache_bytes -= c->bytes;
        cached_free(c);
        n++;
    }
    return n;
}

/**
 * Get the size of an image shown without one: the ratio is kept, 300 by 150 fills in.
 * @param i (const ReplacedInfo*)
 * @param w (f32*)
 * @param h (f32*)
 * @return (void)
 */
static void natural(const ReplacedInfo* i, f32* w, f32* h) {
    *w = i->has_w ? i->w : i->has_h && i->ratio > 0 ? i->h * i->ratio : 300;
    *h = i->has_h ? i->h : i->ratio > 0 ? *w / i->ratio : 150;
}

/**
 * Return the pixels of an image, still owned by its cache, and its natural size; NULL: none.
 * @param cx (Cx*)
 * @param cs (const ComputedStyle*)
 * @param url (Str)
 * @param tw (f32)
 * @param th (f32)
 * @param w (f32*)
 * @param h (f32*)
 * @return (Surface*)
 */
Surface* sv_image(Cx* cx, const ComputedStyle* cs, Str url, f32 tw, f32 th, f32* w, f32* h) {
    if (!url.n)
        return NULL;
    if (url.n > 5 && str_ieq(str_sub(url, 0, 5), S("data:"))) {
        Cached* c = data_image(url, cx->doc->picture_owner);
        if (c->im && c->im->nframes) {
            *w = (f32)c->im->w;
            *h = (f32)c->im->h;
            return c->im->frames[0].s;
        }
        ReplacedInfo i;
        if (!c->doc || svg_nesting > 4 || !svg_doc_size(c->doc, &i))
            return NULL;
        natural(&i, w, h);
        tw     = tw > 0 ? tw : *w;
        th     = th > 0 ? th : *h;
        f32 rw = CLAMP(ceilf(tw), 1, 4096), rh = CLAMP(ceilf(th), 1, 4096);
        if (c->raster && c->rw == rw && c->rh == rh)
            return c->raster;
        Surface* s = surface_new((int)rw, (int)rh);
        if (!s)
            return NULL;
        Canvas* k = canvas_new(s);
        c->busy++;
        svg_doc_paint(c->doc, k, (Rect){0, 0, rw, rh});
        c->busy--;
        canvas_free(k);
        surface_free(c->raster);
        c->raster = s;
        c->rw     = rw;
        c->rh     = rh;
        return s;
    }
    const SvgHooks* hk = cx->env->hooks;
    if (!hk || !hk->image)
        return NULL;
    CssImage img = {.kind      = IMG_URL,
                    .url       = url_resolve(&cx->sh->a, cx->doc->base_url, url),
                    .as_stored = str_eq(style_text(cs, PROP_image_orientation), S("none"))};
    f32 iw = 0, ih = 0, ratio = 0;
    Surface* s = img.url.n ? hk->image(hk->ud, &img, &iw, &ih, &ratio) : NULL;
    if (!s)
        return NULL;
    *w = iw > 0 ? iw : (f32)s->w;
    *h = ih > 0 ? ih : (f32)s->h;
    return s;
}

/**
 * Get the natural size of an image without drawing vector ones; false: none, or empty.
 * @param cx (Cx*)
 * @param cs (const ComputedStyle*)
 * @param url (Str)
 * @param w (f32*)
 * @param h (f32*)
 * @return (bool)
 */
bool sv_image_size(Cx* cx, const ComputedStyle* cs, Str url, f32* w, f32* h) {
    if (url.n > 5 && str_ieq(str_sub(url, 0, 5), S("data:"))) {
        const Cached* c = data_image(url, cx->doc->picture_owner);
        ReplacedInfo i;
        if (c->doc && !c->im && svg_doc_size(c->doc, &i)) {
            natural(&i, w, h);
            return *w > 0 && *h > 0;
        }
    }
    return sv_image(cx, cs, url, 0, 0, w, h) && *w > 0 && *h > 0;
}

/**
 * Get where an <image> or <foreignObject> lies in user space; false when it is empty.
 * @param cx (const Cx*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @param out (Rect*)
 * @return (bool)
 */
bool sv_image_rect(const Cx* cx, Element* e, const ComputedStyle* cs, Rect* out) {
    Rect r = {sv_prop(cx, cs, PROP_svg_x, AX_X), sv_prop(cx, cs, PROP_svg_y, AX_Y),
              sv_size(cx, cs->width, AX_X, NAN), sv_size(cx, cs->height, AX_Y, NAN)};
    if (e->tag == T_image && (isnan(r.w) || isnan(r.h))) {
        f32 w, h;
        Cx in = *cx;
        if (!sv_image_size(&in, cs, svg_href(e), &w, &h))
            return false;
        if (isnan(r.w) && isnan(r.h)) {
            r.w = w;
            r.h = h;
        } else if (isnan(r.w))
            r.w = r.h * w / h;
        else
            r.h = r.w * h / w;
    }
    *out = r;
    return r.w > 0 && r.h > 0;
}

/**
 * Draw an <image>, fitted by preserveAspectRatio.
 * @param cx (Cx*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @return (void)
 */
void sv_image_paint(Cx* cx, Element* e, const ComputedStyle* cs) {
    Rect r;
    f32 w, h;
    if (!sv_image_rect(cx, e, cs, &r) || !sv_image_size(cx, cs, svg_href(e), &w, &h))
        return;
    bool slice;
    const Str fit = el_get(e, A_preserveAspectRatio);
    Mat m   = mat_mul(mat_translate(r.x, r.y), sv_fit((Rect){0, 0, w, h}, fit, r.w, r.h, &slice)),
        dev = mat_mul(mat_mul(cx->base, cx->m), m);
    Surface* s =
        sv_image(cx, cs, svg_href(e), w * hypotf(dev.a, dev.b), h * hypotf(dev.c, dev.d), &w, &h);
    if (!s)
        return;
    canvas_save(cx->c);
    if (slice && cs->overflow_x != OVF_VISIBLE)
        canvas_clip_rect(cx->c, r);
    canvas_set_alpha(cx->c, cx->alpha);
    canvas_draw_image(cx->c, s, (Rect){0, 0, (f32)s->w, (f32)s->h}, mat_rect(m, (Rect){0, 0, w, h}),
                      cs->image_rendering != 3 && cs->image_rendering != 4);
    canvas_restore(cx->c);
}

/**
 * Get a width or height attribute that is a length and not a percentage; false without one.
 * @param e (const Element*)
 * @param name (Atom)
 * @param out (f32*)
 * @return (bool)
 */
static bool abs_size(const Element* e, Atom name, f32* out) {
    const Attr* a = el_attr(e, name);
    Str s         = a ? str_trim(a->value) : (Str){0};
    Cx none       = {0};
    return s.n && s.p[s.n - 1] != '%' && sv_len(&none, NULL, s, 0, out) && *out >= 0;
}

/**
 * Get what an <svg> says about its size: lengths, and a ratio from them or the viewBox.
 * @param svg (Element*)
 * @param o (ReplacedInfo*)
 * @return (bool)
 */
bool svg_size(Element* svg, ReplacedInfo* o) {
    Rect vb;
    *o = (ReplacedInfo){0};
    if (!svg || !el_is_svg(&svg->n, T_svg))
        return false;
    o->has_w = abs_size(svg, A_width, &o->w);
    o->has_h = abs_size(svg, A_height, &o->h);
    if (o->has_w && o->has_h && o->w > 0 && o->h > 0)
        o->ratio = o->w / o->h;
    else if (sv_view_box(el_get(svg, A_viewBox), &vb) && vb.w > 0 && vb.h > 0)
        o->ratio = vb.w / vb.h;
    return true;
}

/**
 * Parse the <style> elements of a document and give them to its style engine.
 * @param d (SvgDoc*)
 * @return (void)
 */
static void collect_styles(SvgDoc* d) {
    VEC(Sheet*) v = {0};
    for (Node* n = d->d->n.first; n; n = node_next(n, &d->d->n)) {
        if (!is_el(n) || ((Element*)n)->tag != T_style ||
            (((Element*)n)->ns != NS_SVG && ((Element*)n)->ns != NS_HTML))
            continue;
        Element* e = (Element*)n;
        Str type   = str_trim(el_get(e, A_type));
        if (type.n && !str_ieq(type, S("text/css")))
            continue;
        Buf b = {0};
        node_text_content(n, &b);
        Sheet* s = sheet_parse(buf_str(&b), d->d->base_url, ORIGIN_AUTHOR);
        buf_free(&b);
        if (el_has(e, A_media))
            sheet_set_media(s, el_get(e, A_media));
        sheet_set_owner(s, e);
        vec_push(&v, s);
    }
    d->sheets  = v.p;
    d->nsheets = (int)v.n;
    style_set_sheets(d->se, &d->d->n, v.p, (int)v.n);
}

/**
 * Load the @font-face fonts of a document that are in its style sheets themselves, or installed;
 * a picture fetches nothing.
 * @param d (SvgDoc*)
 * @return (void)
 */
static void load_fonts(SvgDoc* d) {
    int n;
    const FontFaceReq* r = style_font_faces(d->se, &n);
    for (int i = 0; i < n; i++) {
        Font* f = NULL;
        for (int k = 0; k < r[i].n && !f; k++) {
            const Str u = r[i].urls[k];
            Buf b       = {0};
            bool svg;
            if (r[i].is_local[k])
                f = font_local(u);
            else if (u.n > 5 && str_ieq(str_sub(u, 0, 5), S("data:")) && data_url(u, &b, &svg))
                f = font_load(buf_str(&b), 0);
            buf_free(&b);
        }
        if (!f)
            continue;
        fontset_set_font(d->fs, r[i].id, f);
        font_unref(f);
    }
}

/**
 * Apply the fragment of an image url: svgView(), a <view>, or a :target element.
 * @param d (SvgDoc*)
 * @param f (Str)
 * @return (void)
 */
static void fragment(SvgDoc* d, Str f) {
    if (f.n && f.p[0] == '#')
        f = str_sub(f, 1, f.n);
    if (!f.n)
        return;
    if (str_starts(f, S("svgView("))) {
        ptrdiff_t a = str_find(f, S("viewBox("));
        if (a >= 0) {
            size_t s = (size_t)a + 8, e = s;
            while (e < f.n && f.p[e] != ')')
                e++;
            d->has_view = sv_view_box(str_sub(f, s, e), &d->view);
        }
        a = str_find(f, S("preserveAspectRatio("));
        if (a >= 0) {
            size_t s = (size_t)a + 20, e = s;
            while (e < f.n && f.p[e] != ')')
                e++;
            d->view_par = arena_str(&d->a, str_sub(f, s, e));
        }
        return;
    }
    Element* e = atom_find(f) ? doc_by_id(d->d, atom_find(f)) : NULL;
    if (!e)
        return;
    el_set_state(e, EL_TARGET, true);
    if (!el_is_svg(&e->n, T_view))
        return;
    d->has_view = sv_view_box(el_get(e, A_viewBox), &d->view);
    if (el_has(e, A_preserveAspectRatio))
        d->view_par = arena_str(&d->a, el_get(e, A_preserveAspectRatio));
}

enum { RASTER_PX = 8 << 20 };

typedef struct SvgRaster {
    Surface* s;
    u64 doc;
    f32 w, h;
    bool toned;
} SvgRaster;

static struct {
    SvgRaster v[64];
    int n;
    i64 px;
} rasters;

/**
 * Take a picture out of those that are kept.
 * @param i (int)
 * @return (SvgRaster) whose pixels are the caller's now
 */
static SvgRaster raster_take(int i) {
    const SvgRaster r = rasters.v[i];
    rasters.n--;
    rasters.px -= (i64)r.s->w * r.s->h;
    memmove(&rasters.v[i], &rasters.v[i + 1], (size_t)(rasters.n - i) * sizeof r);
    return r;
}

/**
 * Keep a picture of at most RASTER_PX pixels, dropping those that were not used for longest.
 * @param r (SvgRaster)
 * @return (Surface*) its pixels, borrowed
 */
static Surface* raster_keep(SvgRaster r) {
    const i64 px = (i64)r.s->w * r.s->h;
    while (rasters.n == ARRAY_LEN(rasters.v) || (rasters.n && rasters.px + px > RASTER_PX))
        surface_free(raster_take(rasters.n - 1).s);
    memmove(&rasters.v[1], &rasters.v[0], (size_t)rasters.n * sizeof r);
    rasters.v[0] = r;
    rasters.n++;
    rasters.px += px;
    return r.s;
}

/**
 * Parse an SVG file, gzipped or not, into a document of its own; NULL when it is not SVG.
 * @param source (Str)
 * @param frag (Str)
 * @return (SvgDoc*)
 */
SvgDoc* svg_doc_new(Str source, Str frag) {
    Buf plain = {0};
    if (source.n > 2 && (u8)source.p[0] == 0x1F && (u8)source.p[1] == 0x8B) {
        if (!inflate_gzip(source, &plain, 64u << 20)) {
            buf_free(&plain);
            return NULL;
        }
        source = buf_str(&plain);
    }
    static u64 ids;
    SvgDoc* d       = xcalloc(1, sizeof *d);
    d->id           = ++ids;
    Str err         = {0};
    d->d            = doc_new(false);
    const char* enc = enc_sniff_xml(source, (Str){0});
    if (enc && !str_ieq(str_c(enc), S("utf-8"))) {
        Buf u           = {0};
        EncDecoder* dec = enc_decoder_new(enc, false, false);
        if (dec) {
            enc_decode(dec, source, true, &u);
            enc_decoder_free(dec);
            buf_free(&plain);
            plain  = u;
            source = buf_str(&u);
        }
    }
    bool ok = xml_parse(d->d, source, &err);
    free((void*)err.p);
    buf_free(&plain);
    Element* root = doc_element(d->d);
    if (!ok || !root || !el_is_svg(&root->n, T_svg)) {
        doc_free(d->d);
        free(d);
        return NULL;
    }
    d->root = root;
    text_init();
    d->fs = fontset_new();
    d->se = style_engine_new(d->d, d->fs, NULL);
    style_set_env(d->se, &(MediaEnv){.width = 300, .height = 150, .dpr = 1, .page_zoom = 1});
    collect_styles(d);
    if (d->nsheets)
        load_fonts(d);
    fragment(d, frag);
    return d;
}

/**
 * Give a document one more holder, who frees it too.
 * @param d (SvgDoc*)
 * @return (SvgDoc*) d
 */
SvgDoc* svg_doc_lend(SvgDoc* d) {
    d->lent++;
    return d;
}

/**
 * Free a document with its styles and fonts; NULL is fine.
 * @param d (SvgDoc*)
 * @return (void)
 */
void svg_doc_free(SvgDoc* d) {
    if (!d || d->lent-- > 0)
        return;
    for (int i = rasters.n; i-- > 0;)
        if (rasters.v[i].doc == d->id)
            surface_free(raster_take(i).s);
    style_engine_free(d->se);
    for (int i = 0; i < d->nsheets; i++)
        sheet_unref(d->sheets[i]);
    free(d->sheets);
    doc_free(d->d);
    fontset_free(d->fs);
    arena_free(&d->a);
    free(d);
}

/**
 * Return the outermost <svg> of a document.
 * @param d (SvgDoc*)
 * @return (Element*)
 */
Element* svg_doc_root(SvgDoc* d) { return d->root; }

/**
 * Get the natural size and ratio of a document, its style sheets and <view> included.
 * @param d (SvgDoc*)
 * @param o (ReplacedInfo*)
 * @return (bool)
 */
bool svg_doc_size(SvgDoc* d, ReplacedInfo* o) {
    if (!svg_size(d->root, o))
        return false;
    const ComputedStyle* cs = style_of(d->se, d->root);
    if (cs && cs->width.kind == LEN_PX) {
        o->has_w = true;
        o->w     = cs->width.v;
    }
    if (cs && cs->height.kind == LEN_PX) {
        o->has_h = true;
        o->h     = cs->height.v;
    }
    if (o->has_w && o->has_h)
        o->ratio = o->w > 0 && o->h > 0 ? o->w / o->h : 0;
    else if (d->has_view && !rect_empty(d->view))
        o->ratio = d->view.w / d->view.h;
    return true;
}

/**
 * Tell whether an outermost <svg> draws only inside its viewport.
 * @param cs (const ComputedStyle*) or NULL
 * @return (bool)
 */
static bool stays_inside(const ComputedStyle* cs) {
    return cs && cs->overflow_x != OVF_VISIBLE && !cs->ntransform && !cs->indiv_transform[0] &&
           !cs->indiv_transform[1] && !cs->indiv_transform[2] && !cs->motion && !cs->nfilter;
}

/**
 * Paint a document scaled to fill dst; nothing when images nest more than 8 deep.
 * @param d (SvgDoc*)
 * @param c (Canvas*)
 * @param dst (Rect)
 * @return (void)
 */
void svg_doc_paint(SvgDoc* d, Canvas* c, Rect dst) {
    ReplacedInfo i;
    Rect vb;
    if (rect_empty(dst) || svg_nesting > 8 || !svg_doc_size(d, &i))
        return;
    bool boxed = d->has_view || sv_view_box(el_get(d->root, A_viewBox), &vb);
    Rect vp    = {0, 0, dst.w, dst.h};
    svg_nesting++;
    canvas_save(c);
    canvas_retone(c, MIN(dst.w, dst.h) <= SMALL_PICTURE ? TONE_ICON : TONE_KEEP);
    canvas_concat(c, mat_translate(dst.x, dst.y));
    if (!boxed && i.has_w && i.has_h && i.w > 0 && i.h > 0) {
        vp = (Rect){0, 0, i.w, i.h};
        canvas_concat(c, (Mat){dst.w / i.w, 0, 0, dst.h / i.h, 0, 0});
    }
    style_set_env(d->se, &(MediaEnv){.width = vp.w, .height = vp.h, .dpr = 1, .page_zoom = 1});
    style_update(d->se);
    const ComputedStyle* cs = style_of(d->se, d->root);
    SvgEnv env              = {.se = d->se, .fs = d->fs, .viewport = vp};
    if (!canvas_note(c, vp, stays_inside(cs), d->id) && cs && cs->display != DISP_NONE &&
        cs->opacity > 0) {
        Shared sh = {0};
        Cx cx;
        cx_init(&cx, &sh, &env, d->root);
        cx.c    = c;
        cx.base = canvas_transform(c);
        Mat t   = sv_css_transform(&cx, d->root, cs);
        if (mat_ok(t)) {
            sv_concat(&cx, t);
            bool fx = cs->opacity < 1 || cs->nfilter || cs->nmask || cs->clip_path.kind;
            Fx* g   = fx ? sv_fx_begin(&cx, d->root, cs, &vp, false, false) : NULL;
            if (!fx || g) {
                if (cs->bg_color.a > 0) {
                    Paint p = paint_color(cs->bg_color);
                    canvas_fill_rect(cx.c, vp, &p);
                }
                svg_paint_view(d->root, &env, cx.c, d->has_view ? &d->view : NULL, d->view_par);
            }
            if (g)
                sv_fx_end(&cx, g);
        }
        shared_free(&sh);
    }
    canvas_restore(c);
    svg_nesting--;
}

/**
 * Return a document drawn w by h into pw by ph pixels, which are kept unless they are very many.
 * @param d (SvgDoc*)
 * @param pw (int)
 * @param ph (int)
 * @param w (f32)
 * @param h (f32)
 * @param tone (Tone) that of the canvas it is for
 * @param own (bool*) set when the caller has to free it
 * @return (Surface*)
 */
Surface* svg_doc_raster(SvgDoc* d, int pw, int ph, f32 w, f32 h, Tone tone, bool* own) {
    const bool toned = tone != TONE_NONE;
    *own             = false;
    for (int i = 0; i < rasters.n; i++) {
        const SvgRaster* k = &rasters.v[i];
        if (k->doc == d->id && k->s->w == pw && k->s->h == ph && k->w == w && k->h == h &&
            k->toned == toned)
            return i ? raster_keep(raster_take(i)) : k->s;
    }
    Surface* s = surface_new(pw, ph);
    if (!s)
        return NULL;
    Canvas* c = canvas_new(s);
    canvas_set_tone(c, tone);
    canvas_set_transform(c, (Mat){(f32)pw / w, 0, 0, (f32)ph / h, 0, 0});
    svg_doc_paint(d, c, (Rect){0, 0, w, h});
    canvas_free(c);
    surface_freeze(s);
    *own = (i64)pw * ph > RASTER_PX / 2;
    return *own ? s : raster_keep((SvgRaster){s, d->id, w, h, toned});
}

/**
 * Render an SVG file w by h at a scale, a size of 0 being its own; NULL on failure.
 * @param source (Str)
 * @param w (f32)
 * @param h (f32)
 * @param scale (f32)
 * @return (Surface*)
 */
Surface* svg_render_image(Str source, f32 w, f32 h, f32 scale) {
    SvgDoc* d = svg_doc_new(source, (Str){0});
    if (!d)
        return NULL;
    if (!(w > 0) || !(h > 0)) {
        ReplacedInfo i;
        svg_doc_size(d, &i);
        f32 nw, nh;
        natural(&i, &nw, &nh);
        if (!(w > 0) && !(h > 0)) {
            w = nw;
            h = nh;
        } else if (!(w > 0))
            w = h * nw / nh;
        else
            h = w * nh / nw;
    }
    if (!(scale > 0))
        scale = 1;
    f32 pw = roundf(w * scale), ph = roundf(h * scale);
    Surface* s = pw >= 0 && ph >= 0 && pw <= 32767 && ph <= 32767
                     ? surface_new((int)MAX(pw, 1), (int)MAX(ph, 1))
                     : NULL;
    if (s) {
        Canvas* c = canvas_new(s);
        canvas_set_transform(c, (Mat){(f32)s->w / w, 0, 0, (f32)s->h / h, 0, 0});
        svg_doc_paint(d, c, (Rect){0, 0, w, h});
        canvas_free(c);
    }
    svg_doc_free(d);
    return s;
}

/**
 * Get the natural size and ratio of an SVG file; false when it does not parse.
 * @param source (Str)
 * @param o (ReplacedInfo*)
 * @return (bool)
 */
bool svg_image_size(Str source, ReplacedInfo* o) {
    *o        = (ReplacedInfo){0};
    SvgDoc* d = svg_doc_new(source, (Str){0});
    if (!d)
        return false;
    svg_doc_size(d, o);
    svg_doc_free(d);
    return true;
}
