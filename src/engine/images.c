#include "internal.h"
#include "far.h"
#include "os.h"
#include "media.h"
#include "css_props.h"

struct ImgX {
    ImgRes *res, *pending;
    Str src;
    Str before;
    f32 density, next_density;
    bool queued, waiting, broken;
    bool chosen;
    bool moved;
    bool window;
    f32 auto_w, auto_h;
    u8 auto_fit;
    bool by_dims;
};

#define MAX_RASTER 4096

/**
 * Tell whether a picture has been decoded and can be drawn.
 * @param r (const ImgRes*)
 * @return (bool)
 */
bool res_ready(const ImgRes* r) { return r && (r->im || r->svg); }

/**
 * Free a picture with its pixels, abandoning a decode that is still running.
 * @param r (ImgRes*)
 * @return (void)
 */
static void res_free(ImgRes* r) {
    if (r->job)
        img_job_drop(r->job);
    if (r->im)
        image_free(r->im);
    if (r->svg)
        svg_doc_free(r->svg);
    if (r->raster)
        surface_free(r->raster);
    if (r->stored)
        surface_free(r->stored);
    drop_own(&r->url);
    vec_free(&r->waiting);
    free(r);
}

static void img_settled(View* v, Element* e, ImgRes* r);
#define ASYNC_PIXELS 40000

/**
 * Mark a load as finished, for good or bad, and pass the result to the elements waiting.
 * @param v (View*)
 * @param r (ImgRes*)
 * @param why (const char*)
 * @return (void)
 */
static void res_settle(View* v, ImgRes* r, const char* why) {
    r->loading = false;
    r->failed  = !res_ready(r);
    if (r->failed)
        LOGI("engine", "image %.*s: %s", STR_ARG(str_sub(r->url, 0, 200)),
             why ? why : "not a picture");
    r->t0           = now_ms();
    v->force        = true;
    v->img_dirty    = true;
    VEC(Element*) w = {0};
    memcpy(&w, &r->waiting, sizeof w);
    memset(&r->waiting, 0, sizeof r->waiting);
    for (size_t i = 0; i < w.n; i++) {
        img_settled(v, w.p[i], r);
        w.p[i]->n.pins--;
    }
    vec_free(&w);
}

/**
 * Take the result of a decoding thread, NULL for a broken picture, and settle the load.
 * @param v (View*)
 * @param r (ImgRes*)
 * @param im (Image*)
 * @return (void)
 */
void img_decoded(View* v, ImgRes* r, Image* im) {
    if (!live(v)) {
        if (im)
            image_free(im);
        return;
    }
    r->im = im;
    res_settle(v, r, NULL);
}

/**
 * Decode a response body: large bitmaps, and all when a process does it, on a thread, small ones
 * and SVG at once.
 * @param q (Req*)
 * @param err (const char*)
 * @return (void)
 */
static void res_done(Req* q, const char* err) {
    ImgRes* r  = q->ud;
    View* v    = q->v;
    r->q       = NULL;
    r->loading = false;
    r->cross |= q->opaque;
    if (!live(v))
        return;
    Str body = buf_str(&q->body);
    int w, h;
    if (!err && !str_starts(r->url, S("data:")) && image_size(body, &w, &h) &&
        (image_decode_elsewhere || (i64)w * h >= ASYNC_PIXELS)) {
        r->loading = true;
        r->w       = w;
        r->h       = h;
        img_job_start(v, r, &q->body, img_for_texture(r));
        return;
    }
    prof_enter(PROF_IMAGES);
    if (!err && body.n) {
        r->im = image_decode_for(body, picture_owner(v), false);
        if (!r->im) {
            Str t = q->type, head = str_sub(body, 0, 2048);
            if (str_find(t, S("svg")) >= 0 || str_find(head, S("<svg")) >= 0) {
                ptrdiff_t at = str_find_ch(r->url, '#');
                r->svg =
                    svg_doc_new(body, at < 0 ? S("") : str_sub(r->url, (size_t)at + 1, r->url.n));
                if (r->svg && !svg_doc_size(r->svg, &r->svg_info)) {
                    svg_doc_free(r->svg);
                    r->svg = NULL;
                }
                if (r->svg)
                    svg_doc_root(r->svg)->n.doc->picture_owner = picture_owner(v);
            }
        } else {
            for (int i = 0; i < r->im->nframes; i++)
                if (r->im->frames[i].s)
                    surface_freeze(r->im->frames[i].s);
            if (img_for_texture(r))
                img_keep_file(r->im, &q->body);
        }
    }
    prof_leave();
    res_settle(v, r, err);
}

/**
 * Tell whether a picture fetched without CORS comes from another origin than the document.
 * @param v (const View*)
 * @param url (Str)
 * @return (bool)
 */
static bool cross_origin(const View* v, Str url) {
    Url u;
    if (str_starts(url, S("data:")) || str_starts(url, S("blob:")) || !url_parse(url, NULL, &u))
        return false;
    Site* s    = site_of_url(&u);
    bool cross = !site_same(s, v->site);
    site_unref(s);
    url_free(&u);
    return cross;
}

/**
 * Return the picture for a URL that the source of a page has decoded, see page_set_source.
 * @param v (const View*)
 * @param url (Str)
 * @return (const ImgRes*) or NULL
 */
static const ImgRes* source_has(const View* v, Str url) {
    static const char* const modes[] = {"", " c", " a"};
    const Page* from                 = v->p->source;
    const ImgRes* r                  = NULL;
    for (size_t i = 0; from && i < ARRAY_LEN(modes) && !res_ready(r); i++) {
        Buf key = {0};
        buf_puts(&key, str_c(modes[i]));
        buf_puts(&key, url);
        r = map_get(&from->v->images, buf_str(&key));
        buf_free(&key);
    }
    return res_ready(r) ? r : NULL;
}

/**
 * Give a picture the pixels of another one, which both keep.
 * @param r (ImgRes*)
 * @param from (const ImgRes*)
 * @return (void)
 */
static void res_share(ImgRes* r, const ImgRes* from) {
    r->failed   = false;
    r->cross    = true;
    r->t0       = from->t0;
    r->svg_info = from->svg_info;
    r->svg      = from->svg ? svg_doc_lend(from->svg) : NULL;
    r->im       = from->im;
    if (r->im)
        r->im->lent++;
}

/**
 * Return the picture for a URL and CORS mode, requesting it if new or failed before.
 * @param v (View*)
 * @param url (Str)
 * @param o (const ReqOpts*)
 * @return (ImgRes*)
 */
static ImgRes* res_load(View* v, Str url, const ReqOpts* o) {
    Buf key = {0};
    if (o->mode == MODE_SAME_ORIGIN)
        buf_puts(&key, S(" u"));
    if (o->mode == MODE_CORS)
        buf_puts(&key, o->cred == CRED_INCLUDE ? S(" c") : S(" a"));
    buf_puts(&key, url);
    ImgRes* r = map_get(&v->images, buf_str(&key));
    if (r && !r->failed) {
        buf_free(&key);
        return r;
    }
    if (!r) {
        r        = xcalloc(1, sizeof *r);
        r->url   = own(url);
        r->cross = o->mode == MODE_NO_CORS && cross_origin(v, url);
        map_set(&v->images, buf_str(&key), r);
    }
    buf_free(&key);
    const ImgRes* there = source_has(v, url);
    if (there) {
        res_share(r, there);
        return r;
    }
    r->loading  = true;
    r->failed   = false;
    ReqOpts q   = *o;
    ptrdiff_t h = str_find_ch(url, '#');
    q.url       = h < 0 || str_starts(url, S("data:")) ? url : str_sub(url, 0, (size_t)h);
    q.dest      = S("image");
    r->q        = req_start(v, &q, res_done, r);
    return r;
}

/**
 * Return the picture of a CSS URL, starting a load if start is set; NULL when unknown.
 * @param v (View*)
 * @param url (Str)
 * @param start (bool)
 * @return (ImgRes*)
 */
ImgRes* image_get(View* v, Str url, bool start) {
    ImgRes* r = map_get(&v->images, url);
    if (r || !start || !live(v))
        return r;
    return res_load(
        v, url,
        &(ReqOpts){.mode = MODE_NO_CORS, .cred = CRED_INCLUDE, .priority = 1, .blocks = true});
}

/**
 * The file that a <use> refers to: of the same origin alone, and asked for once. NULL while it
 * loads.
 * @param v (View*)
 * @param url (Str)
 * @return (SvgDoc*)
 */
SvgDoc* image_external(View* v, Str url) {
    Buf key = {0};
    buf_puts(&key, S(" u"));
    buf_puts(&key, url);
    ImgRes* r = map_get(&v->images, buf_str(&key));
    buf_free(&key);
    if (!r && live(v) && !str_starts(url, S("data:")))
        r = res_load(
            v, url,
            &(ReqOpts){
                .mode = MODE_SAME_ORIGIN, .cred = CRED_SAME_ORIGIN, .priority = 1, .blocks = true});
    return r ? r->svg : NULL;
}

/**
 * Store the natural size and ratio of a picture in CSS pixels; 0 for what it does not have.
 * @param r (const ImgRes*)
 * @param w (f32*)
 * @param h (f32*)
 * @param ratio (f32*)
 * @return (void)
 */
static void natural(const ImgRes* r, f32* w, f32* h, f32* ratio) {
    *w = *h = *ratio = 0;
    if (r->im) {
        f32 d = r->im->density > 0 ? r->im->density : 1;
        *w    = (f32)r->im->w / d;
        *h    = (f32)r->im->h / d;
    } else if (r->svg) {
        if (r->svg_info.has_w)
            *w = r->svg_info.w;
        if (r->svg_info.has_h)
            *h = r->svg_info.h;
        *ratio = r->svg_info.ratio;
    }
    if (*w > 0 && *h > 0 && !*ratio)
        *ratio = *w / *h;
}

/**
 * The natural size of an <img>: density corrected, with 300x150 for what an SVG does not say.
 * @param r (const ImgRes*)
 * @param density (f32)
 * @param w (f32*)
 * @param h (f32*)
 * @return (void)
 */
static void natural_size(const ImgRes* r, f32 density, f32* w, f32* h) {
    f32 ratio;
    natural(r, w, h, &ratio);
    *w /= density;
    *h /= density;
    if (r->im || (r->svg_info.has_w && r->svg_info.has_h))
        return;
    if (r->svg_info.has_w)
        *h = ratio > 0 ? *w / ratio : 150;
    else if (r->svg_info.has_h)
        *w = ratio > 0 ? *h * ratio : 300;
    else {
        *w = ratio > 0 ? MIN(300, 150 * ratio) : 300;
        *h = ratio > 0 ? *w / ratio : 150;
    }
}

/**
 * Return the current frame of a bitmap and note that it is being shown; NULL for none.
 * @param r (ImgRes*)
 * @return (Surface*)
 */
static Surface* frame_of(ImgRes* r) {
    if (!r->im || r->im->nframes < 1)
        return NULL;
    r->drawn = true;
    return r->im->frames[CLAMP(r->frame, 0, r->im->nframes - 1)].s;
}

/**
 * Tell whether the EXIF orientation of a picture was applied and can be undone.
 * @param r (const ImgRes*)
 * @return (bool)
 */
static bool turned(const ImgRes* r) {
    return r->im && r->im->orientation > 1 && r->im->nframes == 1 && !r->cross;
}

/**
 * For image-orientation: none. Changes the natural size to go with it; NULL when there is nothing
 * to undo.
 * @param r (ImgRes*)
 * @param w (f32*)
 * @param h (f32*)
 * @param ratio (f32*)
 * @return (Surface*)
 */
Surface* image_as_stored(ImgRes* r, f32* w, f32* h, f32* ratio) {
    if (!turned(r))
        return NULL;
    if (r->im->orientation > 4) {
        const f32 t = *w;
        *w          = *h;
        *h          = t;
        if (*ratio > 0)
            *ratio = 1 / *ratio;
    }
    if (!r->stored && (r->stored = image_unorient(r->im->frames[0].s, r->im->orientation)))
        surface_freeze(r->stored);
    return r->stored;
}

/**
 * Tell whether the style of e has image-orientation: none.
 * @param e (const Element*)
 * @return (bool)
 */
static bool wants_stored(const Element* e) {
    const ComputedStyle* cs = e->style;
    return cs && str_eq(style_text(cs, PROP_image_orientation), S("none"));
}

/**
 * Return an SVG drawn at w x h for the current scale; the picture keeps the pixels.
 * @param v (View*)
 * @param r (ImgRes*)
 * @param w (f32)
 * @param h (f32)
 * @return (Surface*)
 */
static Surface* svg_raster(View* v, ImgRes* r, f32 w, f32 h) {
    f32 s = MAX(1, v->p->dpr * v->p->zoom);
    s     = MIN(s, MAX_RASTER / MAX(1, MAX(w, h)));
    if (r->raster && r->raster_scale == s)
        return r->raster;
    if (r->raster)
        surface_free(r->raster);
    r->raster_scale = s;
    r->raster       = surface_new(MAX(1, (int)ceilf(w * s)), MAX(1, (int)ceilf(h * s)));
    if (!r->raster)
        return NULL;
    r->raster->inked = true;
    Canvas* c        = canvas_new(r->raster);
    svg_doc_paint(r->svg, c, (Rect){0, 0, (f32)r->raster->w, (f32)r->raster->h});
    canvas_free(c);
    surface_freeze(r->raster);
    return r->raster;
}

/**
 * Pixels for CSS. An SVG without a size of its own reports w = h = 0 and its ratio; the pixels are
 * then of a stand-in size.
 * @param v (View*)
 * @param r (ImgRes*)
 * @param w (f32*)
 * @param h (f32*)
 * @param ratio (f32*)
 * @return (Surface*)
 */
Surface* image_surface(View* v, ImgRes* r, f32* w, f32* h, f32* ratio) {
    natural(r, w, h, ratio);
    if (r->im)
        return frame_of(r);
    if (!r->svg)
        return NULL;
    f32 rw = *w, rh = *h, k = *ratio > 0 ? *ratio : 2;
    if (!(rw > 0) && !(rh > 0)) {
        rw = 600;
        rh = rw / k;
    } else if (!(rw > 0))
        rw = rh * k;
    else if (!(rh > 0))
        rh = rw / k;
    return svg_raster(v, r, rw, rh);
}

static void img_update(View* v, Element* e);

/**
 * Describe the viewport of a document for media queries.
 * @param v (View*)
 * @return (MediaEnv)
 */
static MediaEnv env_of(View* v) {
    f32 w, h, d;
    page_viewport(v->p, &w, &h, &d);
    return (MediaEnv){.width          = w,
                      .height         = h,
                      .dpr            = d,
                      .dark           = view_prefers_dark(v),
                      .reduced_motion = v->p->b->less_motion,
                      .more_contrast  = v->p->b->more_contrast,
                      .hover          = !os_brand.mobile,
                      .fine_pointer   = !os_brand.mobile,
                      .page_zoom      = v->p->zoom,
                      .device_w       = page_screen(v->p).x,
                      .device_h       = page_screen(v->p).y};
}

/**
 * Parse a positive whole number without sign, as in a width descriptor of srcset.
 * @param s (Str)
 * @param out (f64*)
 * @return (bool)
 */
static bool whole_number(Str s, f64* out) {
    f64 x = 0;
    for (size_t i = 0; i < s.n; i++) {
        if (!ch_digit(s.p[i]))
            return false;
        x = x * 10 + (s.p[i] - '0');
    }
    *out = x;
    return s.n && x > 0;
}

/**
 * Parse a valid floating-point number that is not negative, as in a density descriptor.
 * @param s (Str)
 * @param out (f64*)
 * @return (bool)
 */
static bool float_number(Str s, f64* out) {
    char z[64];
    size_t i = 0, d;
    if (!s.n || s.n >= sizeof z)
        return false;
    if (s.p[0] == '-')
        i++;
    for (d = i; i < s.n && ch_digit(s.p[i]); i++) {
    }
    bool digits = i > d;
    if (i < s.n && s.p[i] == '.') {
        for (d = ++i; i < s.n && ch_digit(s.p[i]); i++) {
        }
        if (i == d)
            return false;
        digits = true;
    }
    if (!digits)
        return false;
    if (i < s.n && (s.p[i] == 'e' || s.p[i] == 'E')) {
        i++;
        if (i < s.n && (s.p[i] == '+' || s.p[i] == '-'))
            i++;
        for (d = i; i < s.n && ch_digit(s.p[i]); i++) {
        }
        if (i == d)
            return false;
    }
    if (i != s.n)
        return false;
    memcpy(z, s.p, s.n);
    z[s.n] = 0;
    *out   = strtod(z, NULL);
    return *out >= 0;
}

/**
 * The width that the picture will have on the page. aspect: width over height, 0 when unknown.
 * @param z (SourceSize)
 * @param aspect (f64)
 * @return (f64)
 */
static f64 concrete_width(SourceSize z, f64 aspect) {
    if (!z.fit || !(aspect > 0))
        return z.w;
    return z.fit == 1 ? MIN(z.w, z.h * aspect) : MAX(z.w, z.h * aspect);
}

typedef struct {
    Str url;
    f64 w, h, x;
    bool bad;
} Candidate;

/**
 * Take one descriptor, such as 2x or 640w, into a candidate, which is bad if it does not fit.
 * @param c (Candidate*)
 * @param s (Str) not empty
 * @return (void)
 */
static void set_descriptor(Candidate* c, Str s) {
    Str number = str_sub(s, 0, s.n - 1);
    char unit  = s.p[s.n - 1];
    if (unit == 'x')
        c->bad |= c->w > 0 || c->h > 0 || c->x >= 0 || !float_number(number, &c->x);
    else if (unit == 'w' || unit == 'h') {
        f64* to = unit == 'w' ? &c->w : &c->h;
        c->bad |= *to > 0 || c->x >= 0 || !whole_number(number, to);
    } else
        c->bad = true;
}

/**
 * Read the descriptors of a candidate up to and with the comma that ends it.
 * @param set (Str)
 * @param i (size_t)
 * @param c (Candidate*)
 * @return (size_t) index after them
 */
static size_t read_descriptors(Str set, size_t i, Candidate* c) {
    for (;;) {
        while (i < set.n && ch_ws((u8)set.p[i]))
            i++;
        size_t j   = i;
        bool paren = false;
        for (; j < set.n && (paren || (set.p[j] != ',' && !ch_ws((u8)set.p[j]))); j++)
            paren = set.p[j] == '(' || (paren && set.p[j] != ')');
        if (j > i)
            set_descriptor(c, str_sub(set, i, j));
        if (j >= set.n)
            return j;
        if (set.p[j] == ',')
            return j + 1;
        i = j;
    }
}

/**
 * Read the next candidate of a srcset; false at the end.
 * @param set (Str)
 * @param at (size_t*)
 * @param c (Candidate*)
 * @return (bool)
 */
static bool next_candidate(Str set, size_t* at, Candidate* c) {
    size_t i = *at;
    while (i < set.n && (ch_ws((u8)set.p[i]) || set.p[i] == ','))
        i++;
    size_t j = i;
    while (j < set.n && !ch_ws((u8)set.p[j]))
        j++;
    if (j == i)
        return false;
    *c = (Candidate){.url = str_sub(set, i, j), .x = -1};
    if (c->url.p[c->url.n - 1] != ',') {
        *at = read_descriptors(set, j, c);
        return true;
    }
    while (c->url.n && c->url.p[c->url.n - 1] == ',')
        c->url.n--;
    *at = j;
    return true;
}

/**
 * Tell whether density d beats best: the smallest that is dense enough wins, else the densest.
 * @param d (f64)
 * @param best (f64)
 * @param want (f64)
 * @return (bool)
 */
static bool better_density(f64 d, f64 best, f64 want) {
    return best < want ? d > best : d >= want && d < best;
}

/**
 * Run the srcset algorithm: return the best candidate and its density; empty when there is none.
 * @param v (View*)
 * @param set (Str)
 * @param size (SourceSize)
 * @param aspect (f64)
 * @param src (Str)
 * @param density (f32*)
 * @return (Str)
 */
static Str choose(View* v, Str set, SourceSize size, f64 aspect, Str src, f32* density) {
    f64 want = (f64)v->p->dpr * v->p->zoom, best = 0;
    Str pick     = {0};
    bool add_src = src.n != 0;
    size_t i     = 0;
    Candidate c;
    while (next_candidate(set, &i, &c)) {
        if (c.bad || !c.url.n || (c.h > 0 && !(c.w > 0)))
            continue;
        f64 d = c.x >= 0 ? c.x : 1;
        if (c.w > 0) {
            f64 width = concrete_width(size, c.h > 0 ? c.w / c.h : aspect);
            d         = width > 0 ? c.w / width : INFINITY;
        }
        add_src &= !(c.w > 0) && d != 1;
        if (!pick.n || better_density(d, best, want)) {
            pick = c.url;
            best = d;
        }
    }
    if (add_src && (!pick.n || better_density(1, best, want))) {
        pick = src;
        best = 1;
    }
    *density = pick.n && best > 0 ? (f32)best : 1;
    return pick;
}

/**
 * Picks from a srcset (and src). Returns the url as written.
 * @param v (View*)
 * @param set (Str)
 * @param sizes (Str)
 * @param src (Str)
 * @param density (f32*)
 * @return (Str)
 */
Str srcset_choose(View* v, Str set, Str sizes, Str src, f32* density) {
    MediaEnv env = env_of(v);
    SourceSize z;
    if (!css_source_size(sizes, &env, false, &z))
        z = (SourceSize){.w = env.width};
    return choose(v, set, z, 0, src, density);
}

/**
 * Tell whether a type attribute names a picture format we decode; an empty one passes.
 * @param t (Str)
 * @return (bool)
 */
static bool type_known(Str t) {
    static const char* const ok[] = {
        "image/png",     "image/jpeg", "image/jpg",    "image/gif",
        "image/webp",    "image/bmp",  "image/x-icon", "image/vnd.microsoft.icon",
        "image/svg+xml", "image/apng", "image/avif"};
    ptrdiff_t s = str_find_ch(t, ';');
    t           = str_trim(s < 0 ? t : str_sub(t, 0, (size_t)s));
    if (!t.n)
        return true;
    for (size_t i = 0; i < ARRAY_LEN(ok); i++)
        if (str_ieq(t, str_c(ok[i])))
            return true;
    return false;
}

/**
 * Tell whether sizes=auto counts, which it does on lazy images: their box is known by then.
 * @param e (Element*)
 * @return (bool)
 */
static bool auto_sizes(Element* e) {
    Str z = el_get(e, A_sizes);
    return z.n >= 4 && str_ieq(el_get(e, A_loading), S("lazy")) &&
           str_ieq(str_sub(z, 0, 4), S("auto")) && (z.n == 4 || z.p[4] == ',');
}

/**
 * Return width over height from the attributes of e, or 0 when one is missing.
 * @param e (Element*)
 * @return (f64)
 */
static f64 attr_aspect(Element* e) {
    f64 w, h;
    return whole_number(el_get(e, A_width), &w) && whole_number(el_get(e, A_height), &h) ? w / h
                                                                                         : 0;
}

/**
 * from: the <source> or the <img> itself.
 * @param v (View*)
 * @param e (Element*)
 * @param from (Element*)
 * @param env (const MediaEnv*)
 * @param x (ImgX*)
 * @param src (Str)
 * @param density (f32*)
 * @return (Str)
 */
static Str choose_from(View* v, Element* e, Element* from, const MediaEnv* env, ImgX* x, Str src,
                       f32* density) {
    Str set      = el_get(from, A_srcset);
    x->by_dims   = false;
    bool dims    = el_has(from, A_width) || el_has(from, A_height);
    SourceSize z = {.w = env->width};
    if (set.n) {
        Str sizes = el_get(el_has(from, A_sizes) ? from : e, A_sizes);
        bool have = css_source_size(sizes, env, auto_sizes(e) && x->auto_w > 0, &z);
        if (!have)
            z = (SourceSize){.w = env->width};
        else if (z.fit == 3)
            z = (SourceSize){x->auto_w, x->auto_h,
                             x->auto_fit == 1 || x->auto_fit == 4 ? 1
                             : x->auto_fit == 2                   ? 2
                                                                  : 0};
    }
    x->by_dims = z.fit;
    return choose(v, set, z, attr_aspect(dims ? from : e), src, density);
}

/**
 * Pick the URL for an <img>: the first matching <source> of its <picture>, else its own.
 * @param v (View*)
 * @param e (Element*)
 * @param x (ImgX*)
 * @param density (f32*)
 * @return (Str)
 */
static Str select_source(View* v, Element* e, ImgX* x, f32* density) {
    MediaEnv env = env_of(v);
    if (e->n.parent && el_is(e->n.parent, T_picture)) {
        for (Element* s = el_first_child(e->n.parent); s && s != e; s = el_next_sibling(s)) {
            if (!el_is(&s->n, T_source) || !el_get(s, A_srcset).n)
                continue;
            Str m = el_get(s, A_media);
            if ((m.n && !media_matches(m, &env)) || !type_known(el_get(s, A_type)))
                continue;
            Str u = choose_from(v, e, s, &env, x, S(""), density);
            if (u.n)
                return u;
        }
    }
    return choose_from(v, e, e, &env, x, str_trim(el_get(e, A_src)), density);
}

/**
 * Tell whether an element shows a picture that this file loads.
 * @param e (const Element*)
 * @return (bool)
 */
static bool is_img(const Element* e) {
    return e->ns == NS_HTML &&
           (e->tag == T_img || e->tag == T_object || e->tag == T_embed || e->tag == T_video ||
            (e->tag == T_input && str_ieq(el_get(e, A_type), S("image"))));
}

/**
 * Return the picture state of an element, created on first use.
 * @param v (View*)
 * @param e (Element*)
 * @return (ImgX*)
 */
static ImgX* imgx(View* v, Element* e) {
    ElX* x = elx(v, e, true);
    if (!x->img) {
        x->img          = xcalloc(1, sizeof *x->img);
        x->img->density = 1;
    }
    return x->img;
}

/**
 * Queue an element to have its picture chosen again; a <source> stands for its <img>.
 * @param v (View*)
 * @param e (Element*)
 * @return (void)
 */
void img_changed(View* v, Element* e) {
    if (e->ns == NS_HTML && e->tag == T_source) {
        if (!e->n.parent || !el_is(e->n.parent, T_picture))
            return;
        for (Element* s = el_first_child(e->n.parent); s; s = el_next_sibling(s))
            if (el_is(&s->n, T_img))
                img_changed(v, s);
        return;
    }
    if (!is_img(e))
        return;
    ImgX* x  = imgx(v, e);
    x->moved = x->window = false;
    if (x->queued)
        return;
    x->queued = true;
    e->n.pins++;
    vec_push(&v->img_q, e);
}

/**
 * Tell whether a change of the loading attribute can still make a difference.
 * @param v (View*)
 * @param e (Element*)
 * @return (bool)
 */
bool img_loading_counts(View* v, Element* e) {
    ElX* x = elx(v, e, false);
    return !x || !x->img || x->img->waiting || str_starts(el_get(e, A_sizes), S("auto"));
}

/**
 * Tell whether the choice of picture depends on the width and height attributes.
 * @param v (View*)
 * @param e (Element*)
 * @return (bool)
 */
bool img_dims_count(View* v, Element* e) {
    if (e->tag == T_source)
        return true;
    ElX* x = elx(v, e, false);
    return x && x->img && x->img->by_dims;
}

/**
 * Free the picture state of an element; the pictures belong to the document.
 * @param v (View*)
 * @param x (ElX*)
 * @return (void)
 */
void img_x_free(View* v, ElX* x) {
    UNUSED(v);
    drop_own(&x->img->src);
    drop_own(&x->img->before);
    free(x->img);
    x->img = NULL;
}

/**
 * Show a pending picture on its element now that it is loaded or broken, and fire the event.
 * @param v (View*)
 * @param e (Element*)
 * @param r (ImgRes*)
 * @return (void)
 */
static void img_settled(View* v, Element* e, ImgRes* r) {
    ElX* ex = elx(v, e, false);
    ImgX* x = ex ? ex->img : NULL;
    if (!x || x->pending != r)
        return;
    if (x->before.p && r->failed) {
        drop_own(&x->src);
        x->src     = x->before;
        x->before  = (Str){0};
        x->pending = NULL;
        x->waiting = false;
        x->broken  = !x->res || x->res->failed;
        return;
    }
    drop_own(&x->before);
    x->res     = r;
    x->pending = NULL;
    x->density = x->next_density;
    x->broken  = r->failed;
    x->waiting = false;
    node_dirty_layout(&e->n);
    if (e->tag != T_video)
        view_fire(v, e, r->failed ? "error" : "load");
}

/**
 * Pin e and have it told when the picture r is settled.
 * @param r (ImgRes*)
 * @param e (Element*)
 * @return (void)
 */
static void img_wait(ImgRes* r, Element* e) {
    for (size_t i = 0; i < r->waiting.n; i++)
        if (r->waiting.p[i] == e)
            return;
    e->n.pins++;
    vec_push(&r->waiting, e);
}

/**
 * Load url for an element with the options its attributes ask for.
 * @param v (View*)
 * @param e (Element*)
 * @param x (ImgX*)
 * @param url (Str)
 * @param blocks (bool)
 * @return (void)
 */
static void img_fetch(View* v, Element* e, ImgX* x, Str url, bool blocks) {
    ReqOpts o = {.url      = url,
                 .policy   = el_get(e, A_referrerpolicy),
                 .priority = str_ieq(el_get(e, A_fetchpriority), S("high")) ? 5 : 1,
                 .blocks   = blocks};
    cors_attr(v, e, false, &o);
    ImgRes* r  = res_load(v, url, &o);
    x->pending = r;
    if (r->loading)
        img_wait(r, e);
    else
        img_settled(v, e, r);
}

/**
 * The box of a sizes=auto image or the window changed, or an image was inserted again: only another
 * choice makes a difference.
 * @param v (View*)
 * @param e (Element*)
 * @param x (ImgX*)
 * @return (void)
 */
static void img_resized(View* v, Element* e, ImgX* x) {
    f32 density = 1;
    Str pick    = select_source(v, e, x, &density);
    Arena a     = {0};
    Str url     = pick.n ? view_url_of(v, &a, pick) : (Str){0};
    bool same   = url.p ? x->src.p && str_eq(url, x->src) : !x->src.p;
    arena_free(&a);
    if (!same) {
        if (x->window && !x->before.p && !x->pending)
            set_own(&x->before, x->src);
        else if (!x->window)
            drop_own(&x->before);
        x->window = false;
        img_update(v, e);
    } else {
        x->next_density = density;
        if (x->density != density && !x->pending) {
            x->density = density;
            node_dirty_layout(&e->n);
        }
    }
}

/**
 * Choose the picture of an element anew and load it, or wait when it is lazy.
 * @param v (View*)
 * @param e (Element*)
 * @return (void)
 */
static void img_update(View* v, Element* e) {
    ImgX* x     = imgx(v, e);
    f32 density = 1;
    x->chosen   = true;
    if (!e->n.in_document)
        x->auto_w = 0;
    Str pick = e->tag == T_img ? select_source(v, e, x, &density)
                               : str_trim(el_get(e, e->tag == T_object  ? A_data
                                                    : e->tag == T_video ? A_poster
                                                                        : A_src));
    Arena a  = {0};
    Str url  = pick.n ? view_url_of(v, &a, pick) : (Str){0};
    if (!url.p) {
        bool had = e->tag != T_video && (el_has(e, A_src) || el_has(e, A_srcset));
        drop_own(&x->src);
        x->res = x->pending = NULL;
        x->waiting          = false;
        x->broken           = had;
        if (had)
            view_fire(v, e, "error");
        node_dirty_layout(&e->n);
        arena_free(&a);
        return;
    }
    bool same = x->src.p && str_eq(x->src, url);
    set_own(&x->src, url);
    x->next_density = density;
    if (!same)
        x->broken = false;
    ImgRes* have = map_get(&v->images, url);
    bool lazy    = e->tag == T_img && str_ieq(el_get(e, A_loading), S("lazy")) &&
                !(have && !have->loading) && !source_has(v, url) && !str_starts(url, S("data:"));
    if (lazy) {
        x->pending = NULL;
        x->waiting = true;
        if (!res_ready(x->res))
            x->res = NULL;
        v->force = true;
    } else
        img_fetch(v, e, x, url, true);
    node_dirty_layout(&e->n);
    arena_free(&a);
}

/**
 * An element was inserted. That is no reason to load its picture again and to tell the page, whose
 * script may just answer that event by inserting it; only in or out of a <picture> another choice
 * may be due.
 * @param v (View*)
 * @param e (Element*)
 * @return (void)
 */
void img_came(View* v, Element* e) {
    ElX* x = elx(v, e, false);
    if (!x || !x->img || !x->img->chosen || e->tag == T_source)
        img_changed(v, e);
    else if (e->tag == T_img && !x->img->queued) {
        img_changed(v, e);
        x->img->moved = true;
    }
}

/**
 * Tell whether the window may decide about the choice for an element, see select_source.
 * @param e (const Element*)
 * @return (bool)
 */
static bool has_choice(const Element* e) {
    return el_has(e, A_srcset) || (e->n.parent && el_is(e->n.parent, T_picture));
}

/**
 * The window has another size, density or color scheme, for which another picture may be meant.
 * @param v (View*)
 * @param e (Element*) one that shows a picture
 * @return (void)
 */
void img_window_changed(View* v, Element* e) {
    ElX* x = elx(v, e, false);
    if (!x || !x->img || x->img->queued || !has_choice(e))
        return;
    const bool chosen = x->img->chosen;
    img_changed(v, e);
    x->img->window = chosen;
}

/**
 * Tell whether the window may decide about the choice for a queued element.
 * @param v (const View*)
 * @return (bool)
 */
static bool picks_by_window(const View* v) {
    for (size_t i = 0; i < v->img_q.n; i++)
        if (has_choice(v->img_q.p[i]))
            return true;
    return false;
}

/**
 * Update all queued elements; false when there were none.
 * @param v (View*)
 * @return (bool)
 */
bool images_flush(View* v) {
    if (v->img_q.n && !v->dead && v->p->parent && v->p->parent->v && picks_by_window(v))
        view_update(v->p->parent->v);
    if (!v->img_q.n || v->dead)
        return false;
    if (v->base_dirty)
        view_update_base(v);
    VEC(Element*) q = {0};
    memcpy(&q, &v->img_q, sizeof q);
    memset(&v->img_q, 0, sizeof v->img_q);
    for (size_t i = 0; i < q.n; i++) {
        ElX* x = elx(v, q.p[i], false);
        if (x && x->img)
            x->img->queued = false;
        if (x && x->img && (x->img->moved || x->img->window))
            img_resized(v, q.p[i], x->img);
        else if (q.p[i]->n.doc == v->doc) {
            if (x && x->img)
                drop_own(&x->img->before);
            img_update(v, q.p[i]);
        }
        q.p[i]->n.pins--;
    }
    vec_free(&q);
    return true;
}

/**
 * loading=lazy: start those that are near the viewport. Runs after layout and scrolling.
 * @param v (View*)
 * @return (void)
 */
void images_lazy(View* v) {
    frames_lazy(v);
    const f32 near = v->all_images ? INFINITY : 1250;
    f32 w, h;
    page_view_size(v->p, &w, &h);
    for (u32 i = 0; i < v->cx; i++)
        for (ElX* x = v->xs[i]; x; x = x->next) {
            if (!x->img || !x->el->n.in_document)
                continue;
            bool by_box = x->el->tag == T_img && auto_sizes(x->el);
            if (!by_box && (!x->img->waiting || x->img->pending))
                continue;
            Box* b = box_of(&x->el->n);
            if (!b)
                continue;
            if (by_box) {
                Rect c                  = box_content_rect(b);
                const ComputedStyle* cs = x->el->style;
                u8 of                   = cs ? cs->object_fit : 0;
                if (c.w != x->img->auto_w || c.h != x->img->auto_h || of != x->img->auto_fit) {
                    x->img->auto_w   = c.w;
                    x->img->auto_h   = c.h;
                    x->img->auto_fit = of;
                    img_resized(v, x->el, x->img);
                }
                if (!x->img->waiting || x->img->pending)
                    continue;
            }
            Rect r = view_prints(v) ? (Rect){v->sx, v->sy, 0, 0} : box_page_rect(b, true);
            if (r.y > v->sy + h + near || r.y + r.h < v->sy - near || r.x > v->sx + w + near ||
                r.x + r.w < v->sx - near)
                continue;
            x->img->waiting = false;
            Str u           = own(x->img->src);
            img_fetch(v, x->el, x->img, u, false);
            drop_own(&u);
        }
}

/**
 * Return the still picture of a document that a surface belongs to.
 * @param v (const View*)
 * @param s (const Surface*)
 * @return (const Image*) or NULL
 */
static const Image* still_of(const View* v, const Surface* s) {
    const Map* all = &v->images;
    for (size_t i = 0; i < all->cap; i++) {
        const ImgRes* r = all->ents[i].used ? all->ents[i].val : NULL;
        if (r && r->im && r->im->nframes == 1 && r->im->frames[0].s == s)
            return r->im;
    }
    return NULL;
}

/**
 * Return the JPEG file a picture of a document was made from, if it is one.
 * @param v (void*) the View
 * @param s (const Surface*) the decoded picture
 * @return (Str) borrowed
 */
Str image_jpeg(void* v, const Surface* s) {
    const Image* im  = still_of(v, s);
    const Str file   = im ? buf_str(&im->file) : S("");
    const char* type = image_sniff(file);
    return type && !strcmp(type, "image/jpeg") ? file : S("");
}

/**
 * Tell whether a picture of a document comes from a file that lost detail.
 * @param v (void*) the View
 * @param s (const Surface*)
 * @return (bool)
 */
bool image_lossy(void* v, const Surface* s) {
    const Image* im = still_of(v, s);
    return im && im->lossy;
}

/**
 * Load the pictures of a tab that would wait until somebody scrolls near them.
 * @param p (Page*)
 * @return (bool) true while something is still to come
 */
bool page_fetch_images(Page* p) {
    if (!p || p->dead || p->b->depth)
        return false;
    if (p->far)
        return far_fetch_images(p);
    View* v = p->v;
    if (!v->all_images) {
        engine_enter(p->b);
        v->all_images = true;
        images_lazy(v);
        engine_leave(p->b);
    }
    return v->reqs || v->ndecode;
}

/**
 * Free every picture of a document.
 * @param v (View*)
 * @return (void)
 */
void images_free(View* v) {
    for (size_t i = 0; i < v->images.cap; i++)
        if (v->images.ents[i].used)
            res_free(v->images.ents[i].val);
    map_free(&v->images);
    vec_free(&v->img_q);
}

/**
 * Read the size of a <canvas> from its attributes, 300 x 150 by default; always true.
 * @param e (const Element*)
 * @param o (ReplacedInfo*)
 * @return (bool)
 */
static bool canvas_size(const Element* e, ReplacedInfo* o) {
    *o          = (ReplacedInfo){.has_w = true, .has_h = true, .w = 300, .h = 150};
    f32* to[]   = {&o->w, &o->h};
    Atom name[] = {A_width, A_height};
    for (int i = 0; i < 2; i++) {
        Str s       = str_trim(el_get(e, name[i]));
        f32 n       = 0;
        size_t from = s.n && s.p[0] == '+', k = from;
        for (; k < s.n && ch_digit(s.p[k]) && n < 1e6f; k++)
            n = n * 10 + (f32)(s.p[k] - '0');
        if (k > from)
            *to[i] = n;
    }
    return true;
}

/**
 * Get the natural size of a loaded image at its density, cropped to object-view-box.
 * @param e (Element*)
 * @param x (const ImgX*)
 * @param o (ReplacedInfo*)
 * @return (void)
 */
static void loaded_size(Element* e, const ImgX* x, ReplacedInfo* o) {
    ImgRes* r = x->res;
    f32 d     = x->density > 0 ? x->density : 1;
    natural(r, &o->w, &o->h, &o->ratio);
    if (wants_stored(e))
        image_as_stored(r, &o->w, &o->h, &o->ratio);
    o->has_w = r->im || r->svg_info.has_w;
    o->has_h = r->im || r->svg_info.has_h;
    o->w /= d;
    o->h /= d;
    const Rect part = paint_view_box(e->style, o->w, o->h);
    if (part.w > 0 && part.h > 0) {
        o->w     = part.w;
        o->h     = part.h;
        o->ratio = part.w / part.h;
    }
}

/**
 * Tell whether an object or embed without a loaded image is replaced all the same.
 * @param e (const Element*)
 * @param ex (const ElX*) or NULL
 * @return (bool)
 */
static bool object_holds_place(const Element* e, const ElX* ex) {
    if (e->tag == T_embed)
        return true;
    return ex && (ex->obj == OBJ_LOADING || (ex->obj == OBJ_IMAGE && ex->img && !ex->img->broken));
}

/**
 * Tell whether an img or image input without a loaded image is replaced and get its size.
 * @param e (Element*)
 * @param x (const ImgX*) or NULL
 * @param o (ReplacedInfo*)
 * @return (bool) false when it shows its alt text
 */
static bool unloaded_size(Element* e, const ImgX* x, ReplacedInfo* o) {
    if (e->tag == T_input)
        return x && !x->broken;
    if (el_get(e, A_alt).n > 0 && (!x || x->broken || !x->src.p))
        return false;
    *o = (ReplacedInfo){.has_w = true, .has_h = true};
    if (x && x->broken && !el_has(e, A_alt))
        o->w = o->h = 16;
    return true;
}

/**
 * Tell whether the picture of an element is there.
 * @param v (View*)
 * @param e (Element*)
 * @return (bool)
 */
bool img_there(View* v, Element* e) {
    const ElX* x = elx(v, e, false);
    return x && x->img && res_ready(x->img->res);
}

/**
 * Tell layout whether e is a replaced element and store its natural size.
 * @param v (View*)
 * @param e (Element*)
 * @param o (ReplacedInfo*)
 * @return (bool)
 */
bool img_replaced(View* v, Element* e, ReplacedInfo* o) {
    *o = (ReplacedInfo){0};
    if (el_is_svg(&e->n, T_svg))
        return svg_size(e, o);
    if (e->ns != NS_HTML)
        return false;
    if (e->tag == T_canvas)
        return canvas_size(e, o);
    ElX* ex     = elx(v, e, false);
    ImgX* x     = ex ? ex->img : NULL;
    bool loaded = x && res_ready(x->res);
    if (e->tag == T_audio && el_has(e, A_controls)) {
        *o = (ReplacedInfo){.has_w = true, .has_h = true, .w = 300, .h = 54};
        return true;
    }
    if (e->tag == T_video && ex && ex->vw > 0 && ex->vh > 0) {
        *o       = (ReplacedInfo){.has_w = true, .has_h = true, .w = (f32)ex->vw, .h = (f32)ex->vh};
        o->ratio = o->w / o->h;
        return true;
    }
    if ((e->tag == T_video && !loaded) || e->tag == T_iframe || e->tag == T_frame)
        return true;
    if (e->tag == T_object || e->tag == T_embed) {
        if (ex && ex->obj == OBJ_FRAME)
            return true;
        if (!loaded || ex->obj != OBJ_IMAGE) {
            *o = (ReplacedInfo){.has_w = true, .has_h = true};
            return object_holds_place(e, ex);
        }
    }
    if (!is_img(e))
        return false;
    if (!loaded)
        return unloaded_size(e, x, o);
    loaded_size(e, x, o);
    return true;
}

/**
 * Where object-fit and object-position put something of natural size nw x nh.
 * @param v (View*)
 * @param e (Element*)
 * @param r (Rect)
 * @param nw (f32)
 * @param nh (f32)
 * @return (Rect)
 */
Rect img_fit(View* v, Element* e, Rect r, f32 nw, f32 nh) {
    const ComputedStyle* cs = e->style ? e->style : style_of(v->se, e);
    f32 w = r.w, h = r.h;
    if (!cs || !(nw > 0) || !(nh > 0))
        return r;

    enum { FIT_FILL, FIT_CONTAIN, FIT_COVER, FIT_NONE, FIT_DOWN };

    f32 k = MIN(r.w / nw, r.h / nh);
    switch (cs->object_fit) {
    case FIT_CONTAIN:
        w = nw * k;
        h = nh * k;
        break;
    case FIT_COVER:
        k = MAX(r.w / nw, r.h / nh);
        w = nw * k;
        h = nh * k;
        break;
    case FIT_NONE:
        w = nw;
        h = nh;
        break;
    case FIT_DOWN:
        k = MIN(k, 1);
        w = nw * k;
        h = nh * k;
        break;
    default:
        break;
    }
    return (Rect){r.x + len_resolve(cs->object_x, r.w - w),
                  r.y + len_resolve(cs->object_y, r.h - h), w, h};
}

/**
 * Round the edges of a rectangle.
 * @param r (Rect)
 * @return (Rect)
 */
static Rect whole_edges(Rect r) {
    const f32 x = roundf(r.x), y = roundf(r.y);
    return (Rect){x, y, roundf(r.x + r.w) - x, roundf(r.y + r.h) - y};
}

/**
 * Foresee the size of the content box of an image that has none before its picture is there, as
 * most without width and height attributes: its natural size, or as wide as the page lets it be.
 * @param v (View*)
 * @param e (Element*)
 * @param b (const Box*)
 * @param r (const ImgRes*)
 * @param w (f32*)
 * @param h (f32*)
 * @return (bool) false when that takes more than this
 */
static bool foresee(View* v, Element* e, const Box* b, const ImgRes* r, f32* w, f32* h) {
    const ComputedStyle* cs = e->style;
    const ElX* x            = elx(v, e, false);
    Box* around             = b->parent;
    while (around && around->kind == BOX_INLINE)
        around = around->parent;
    if (!cs || !around || !x || !x->img || cs->max_h.kind != LEN_NONE)
        return false;
    const f32 room    = box_content_rect(around).w,
              density = x->img->next_density > 0 ? x->img->next_density : 1;
    *w                = len_is_auto(cs->width) ? (f32)r->w / density : len_resolve(cs->width, room);
    if (cs->max_w.kind != LEN_NONE)
        *w = MIN(*w, len_resolve(cs->max_w, room));
    *h = len_is_auto(cs->height) ? *w * (f32)r->h / (f32)r->w : len_resolve(cs->height, 0);
    return *w >= 1 && *h >= 1;
}

/**
 * Tell the job that decodes r at which size the first element that waits for it will show it, if
 * that is near what is seen: more would only drive pictures in use out of the cache.
 * @param v (View*)
 * @param r (const ImgRes*)
 * @return (void)
 */
void img_job_measure(View* v, const ImgRes* r) {
    Element* e = r->waiting.n ? r->waiting.p[0] : NULL;
    Box* b     = e && e->tag == T_img && e->n.in_document ? box_of(&e->n) : NULL;
    f32 w, h;
    if (!b)
        return;
    page_view_size(v->p, &w, &h);
    const f32 k    = v->p->dpr * v->p->zoom;
    const Rect all = box_page_rect(b, true);
    Rect in        = box_content_rect(b);
    if (all.y > v->sy + 2 * h || all.y + all.h < v->sy - h || all.x > v->sx + w ||
        all.x + all.w < v->sx)
        return;
    if ((!b->is_replaced || in.w < 1 || in.h < 1) && !foresee(v, e, b, r, &in.w, &in.h))
        return;
    const Rect box = whole_edges(
        (Rect){(all.x + in.x - v->sx) * k, (all.y + in.y - v->sy) * k, in.w * k, in.h * k});
    const Rect to = whole_edges(img_fit(v, e, box, (f32)r->w, (f32)r->h));
    if (to.w >= 1 && to.h >= 1 && to.w <= MAX_RASTER && to.h <= MAX_RASTER)
        img_job_size(r->job, (int)to.w, (int)to.h);
}

/**
 * Tell whether the style of e lets a picture be painted outside of its box.
 * @param e (const Element*)
 * @return (bool)
 */
static bool spills(const Element* e) {
    const ComputedStyle* cs = e->style;
    return cs && (cs->overflow_x == OVF_VISIBLE || cs->overflow_y == OVF_VISIBLE);
}

/**
 * Draw pixels of natural size nw x nh into the content box r of e, clipped where needed.
 * @param v (View*)
 * @param e (Element*)
 * @param c (Canvas*)
 * @param s (Surface*)
 * @param r (Rect)
 * @param nw (f32)
 * @param nh (f32)
 * @return (void)
 */
static void draw(View* v, Element* e, Canvas* c, Surface* s, Rect r, f32 nw, f32 nh) {
    const ComputedStyle* cs = e->style;
    const Rect part         = paint_view_box(e->style, nw, nh);
    Rect d                  = canvas_snap(c, img_fit(v, e, r, part.w, part.h));
    canvas_save(c);
    if (part.w > 0 && part.h > 0 && (part.w != nw || part.h != nh)) {
        canvas_clip_rect(c, spills(e) ? d : rect_intersect(r, d));
        d = paint_whole_of(part, d, nw, nh);
    } else if ((d.w > r.w + 0.01f || d.h > r.h + 0.01f) && !spills(e))
        canvas_clip_rect(c, r);
    if (!video_cut(v, e, c, d))
        canvas_draw_image(c, s, (Rect){0, 0, (f32)s->w, (f32)s->h}, d,
                          !cs || cs->image_rendering == 0);
    canvas_restore(c);
}

static void picture_paint(View* v, Element* e, Canvas* c, Rect r, ImgX* x);

/**
 * Paint a video: its picture, or the poster until it has played, and what goes over them.
 * @param v (View*)
 * @param e (Element*)
 * @param c (Canvas*)
 * @param r (Rect)
 * @param ex (ElX*) may be NULL
 * @return (void)
 */
static void video_paint(View* v, Element* e, Canvas* c, Rect r, ElX* ex) {
    AvInfo in         = {0};
    const bool on     = web_av_info(e, &in);
    ImgX* x           = ex ? ex->img : NULL;
    const bool poster = x && res_ready(x->res) && !(on && in.started);
    Surface* s        = ex ? ex->canvas : NULL;
    const Mat m       = canvas_transform(c);
    const f32 k       = hypotf(m.a, m.b);
    web_av_painted(e, (int)(r.w * k), (int)(r.h * k));
    if (poster)
        picture_paint(v, e, c, r, x);
    else if (s)
        draw(v, e, c, s, r, (f32)ex->vw, (f32)ex->vh);
    else if (el_has(e, A_controls)) {
        Paint p = paint_color((Color){0, 0, 0, 1});
        canvas_fill_rect(c, r, &p);
    }
    media_ui_paint(v, e, c, r);
}

/**
 * Paint the picture, canvas or video still of e into its content box r.
 * @param v (View*)
 * @param e (Element*)
 * @param c (Canvas*)
 * @param r (Rect)
 * @return (void)
 */
void img_paint(View* v, Element* e, Canvas* c, Rect r) {
    if (rect_empty(r))
        return;
    ElX* ex = elx(v, e, false);
    if (e->tag == T_canvas) {
        if (ex && ex->canvas)
            draw(v, e, c, ex->canvas, r, (f32)ex->canvas->w, (f32)ex->canvas->h);
        return;
    }
    ImgX* x = ex ? ex->img : NULL;
    if (e->tag == T_audio) {
        media_ui_paint(v, e, c, r);
        return;
    }
    if (e->tag == T_video) {
        video_paint(v, e, c, r, ex);
        return;
    }
    if (!x)
        return;
    if (!res_ready(x->res)) {
        if (x->broken && r.w >= 12 && r.h >= 12) {
            Paint p = paint_color((Color){.6f, .6f, .6f, 1});
            Path q  = {0};
            path_rect(&q, (Rect){r.x + .5f, r.y + .5f, r.w - 1, r.h - 1});
            canvas_stroke_path(c, &q, &(Stroke){.width = 1, .miter = 4}, &p);
            path_free(&q);
        }
        return;
    }
    picture_paint(v, e, c, r, x);
}

/**
 * Paint a loaded picture into the content box of e, an SVG as vectors.
 * @param v (View*)
 * @param e (Element*)
 * @param c (Canvas*)
 * @param r (Rect)
 * @param x (ImgX*)
 * @return (void)
 */
static void picture_paint(View* v, Element* e, Canvas* c, Rect r, ImgX* x) {
    f32 w, h, ratio;
    natural(x->res, &w, &h, &ratio);
    if (x->res->svg) {
        const bool sized = w > 0 && h > 0;
        if (!sized) {
            if (ratio > 0) {
                w = r.h * ratio > r.w ? r.w : r.h * ratio;
                h = w / ratio;
            } else {
                w = r.w;
                h = r.h;
            }
        }
        canvas_save(c);
        const Rect part = paint_view_box(sized ? e->style : NULL, w, h);
        Rect d          = img_fit(v, e, r, part.w, part.h);
        if (!spills(e))
            canvas_clip_rect(c, r);
        if (part.w != w || part.h != h)
            canvas_clip_rect(c, d);
        if (part.w > 0 && part.h > 0)
            d = paint_whole_of(part, d, w, h);
        svg_doc_paint(x->res->svg, c, d);
        canvas_restore(c);
        return;
    }
    Surface* s = wants_stored(e) ? image_as_stored(x->res, &w, &h, &ratio) : NULL;
    if (!s)
        s = frame_of(x->res);
    if (s)
        draw(v, e, c, s, r, w, h);
}

/**
 * Return the pixels of an <img> for script with its natural size; NULL when not loaded.
 * @param p (Page*)
 * @param img (Element*)
 * @param nw (int*)
 * @param nh (int*)
 * @param complete (bool*)
 * @param broken (bool*)
 * @return (Surface*)
 */
Surface* page_image_surface(Page* p, Element* img, int* nw, int* nh, bool* complete, bool* broken) {
    View* v = view_of(img->n.doc);
    int dummy;
    bool db;
    if (!nw)
        nw = &dummy;
    if (!nh)
        nh = &dummy;
    if (!complete)
        complete = &db;
    if (!broken)
        broken = &db;
    *nw = *nh = 0;
    *complete = true;
    *broken   = false;
    if (!v)
        return NULL;
    UNUSED(p);
    images_flush(v);
    ElX* ex = elx(v, img, false);
    ImgX* x = ex ? ex->img : NULL;
    if (!x)
        return NULL;
    *complete = !x->pending && !x->waiting;
    *broken   = x->broken;
    if (!res_ready(x->res))
        return NULL;
    f32 w, h, ratio, d = x->density > 0 ? x->density : 1;
    Surface* s = image_surface(v, x->res, &w, &h, &ratio);
    natural_size(x->res, d, &w, &h);
    *nw = (int)lroundf(w);
    *nh = (int)lroundf(h);
    return s;
}

/**
 * Decode a picture that is partly transparent once more, with the colors as its file has them.
 * @param img (Element*)
 * @return (Surface*) the caller's; NULL: what page_image_surface gives has to do
 */
Surface* page_image_straight(Element* img) {
    View* v     = view_of(img->n.doc);
    ElX* ex     = v ? elx(v, img, false) : NULL;
    ImgRes* r   = ex && ex->img ? ex->img->res : NULL;
    Surface* s  = NULL;
    Image* once = res_ready(r) && r->im && r->im->file.n
                      ? image_decode_for(buf_str(&r->im->file), picture_owner(v), true)
                      : NULL;
    if (once && once->straight && once->nframes == 1) {
        s                 = once->frames[0].s;
        once->frames[0].s = NULL;
    }
    if (once)
        image_free(once);
    return s;
}

/**
 * Return currentSrc of an <img>, or an empty string.
 * @param p (Page*)
 * @param img (Element*)
 * @return (Str)
 */
Str page_image_src(Page* p, Element* img) {
    View* v = view_of(img->n.doc);
    UNUSED(p);
    if (!v)
        return S("");
    images_flush(v);
    ElX* x = elx(v, img, false);
    return x && x->img && x->img->src.p ? x->img->src : S("");
}

/**
 * Tell whether an <img> shows what another origin sent without letting script read it.
 * @param img (Element*)
 * @return (bool)
 */
bool page_image_foreign(Element* img) {
    View* v = view_of(img->n.doc);
    ElX* x  = v ? elx(v, img, false) : NULL;
    return x && x->img && x->img->res && x->img->res->cross;
}

/**
 * Set the pixels an element is drawn with; the caller keeps them, NULL removes them.
 * @param p (Page*)
 * @param e (Element*)
 * @param s (Surface*)
 * @return (void)
 */
void page_set_canvas(Page* p, Element* e, Surface* s) {
    View* v = view_of(e->n.doc);
    UNUSED(p);
    if (!v)
        return;
    ElX* x = elx(v, e, s != NULL);
    if (!x)
        return;
    bool sized = !x->canvas != !s || (s && (x->canvas->w != s->w || x->canvas->h != s->h));
    x->canvas  = s;
    if (sized)
        node_dirty_layout(&e->n);
    v->force = true;
}

/**
 * Set the picture of a video and its natural size, which is that of its box without a picture too.
 * @param p (Page*)
 * @param e (Element*)
 * @param f (MediaFrame*) borrowed until the next one; may be NULL
 * @param w (int)
 * @param h (int)
 * @return (void)
 */
void page_set_video(Page* p, Element* e, MediaFrame* f, int w, int h) {
    View* v = view_of(e->n.doc);
    UNUSED(p);
    ElX* x = v ? elx(v, e, f != NULL || w > 0) : NULL;
    if (!x)
        return;
    x->canvas = f ? f->s : NULL;
    x->film   = f;
    page_stir(v->p);
    if (x->vw == w && x->vh == h && video_next(root_of(v->p), e, f))
        return;
    if (x->vw != w || x->vh != h) {
        x->vw = w;
        x->vh = h;
        node_dirty_layout(&e->n);
    }
    v->force = true;
}

/**
 * Have a canvas painted again after its pixels changed.
 * @param p (Page*)
 * @param e (Element*)
 * @return (void)
 */
void page_canvas_changed(Page* p, Element* e) {
    UNUSED(p);
    View* v = view_of(e->n.doc);
    if (v && e->n.in_document)
        v->force = true;
}

/**
 * Advance animated pictures and return when the next frame is due, or INFINITY.
 * @param v (View*)
 * @param now (f64)
 * @return (f64)
 */
f64 images_frame(View* v, f64 now) {
    f64 next = INFINITY;
    for (size_t i = 0; i < v->images.cap; i++) {
        ImgRes* r = v->images.ents[i].used ? v->images.ents[i].val : NULL;
        if (!r || !r->im || r->im->nframes < 2 || !r->drawn)
            continue;
        Image* m  = r->im;
        f64 total = 0;
        for (int k = 0; k < m->nframes; k++)
            total += MAX(m->frames[k].delay_ms, 10);
        f64 t = MAX(0, now - r->t0);
        int f = m->nframes - 1;
        if (m->loops == 0 || t < total * m->loops) {
            f64 in = fmod(t, total);
            for (f = 0; f < m->nframes - 1 && in >= MAX(m->frames[f].delay_ms, 10); f++)
                in -= MAX(m->frames[f].delay_ms, 10);
            next = MIN(next, now + MAX(m->frames[f].delay_ms, 10) - in);
        }
        if (f != r->frame) {
            r->frame = f;
            r->drawn = false;
            page_mark_dirty(v->p);
        }
    }
    return next;
}

/**
 * Load a CSS image and link its pixels to the style once they are there.
 * @param v (View*)
 * @param im (const CssImage*)
 * @param b (Box*)
 * @param sizes (bool)
 * @return (void)
 */
static void want(View* v, const CssImage* im, Box* b, bool sizes) {
    if (im->kind != IMG_URL || !im->url.n)
        return;
    ImgRes* r = image_get(v, im->url, true);
    if (!r || (!r->im && !r->svg) || im->res || im->vector)
        return;
    CssImage* known = (CssImage*)(uintptr_t)im;
    if (r->im)
        known->res = r->im;
    else
        known->vector = &r->svg_info;
    if (sizes && b->node)
        node_dirty_layout(b->node);
}

/**
 * Load every image that the style of a box refers to.
 * @param v (View*)
 * @param b (Box*)
 * @return (void)
 */
void css_images_scan(View* v, Box* b) {
    const ComputedStyle* cs = b->cs;
    if (!cs)
        return;
    for (int i = 0; i < cs->nbg; i++)
        want(v, &cs->bg[i].img, b, false);
    for (int i = 0; i < cs->nmask; i++)
        want(v, &cs->mask[i].img, b, false);
    want(v, &cs->border_image, b, false);
    want(v, &cs->list_image, b, true);
    for (int i = 0; i < cs->content.n; i++)
        if (cs->content.items[i].kind == CT_IMAGE)
            want(v, &cs->content.items[i].img, b, true);
}

enum { ICONLESS_MOST = 1000 };

/**
 * Decode a favicon, bitmap or SVG, and hand it to the host for the length of the call.
 * @param q (Req*)
 * @param err (const char*)
 * @return (void)
 */
static void icon_done(Req* q, const char* err) {
    View* v = q->v;
    Page* p = v->p;
    if (live(v) && (q->status == 404 || q->status == 410)) {
        if (p->b->iconless.n >= ICONLESS_MOST)
            map_free(&p->b->iconless);
        map_set(&p->b->iconless, q->url, p->b);
    }
    if (!live(v) || !req_ok(q, err) || !p->h.favicon)
        return;
    Image* im = image_decode_for(buf_str(&q->body), picture_owner(v), false);
    if (im && im->nframes)
        p->h.favicon(p->h.ud, im->frames[0].s);
    else if (!im && str_find(str_sub(buf_str(&q->body), 0, 2048), S("<svg")) >= 0) {
        Surface* s = svg_render_image(buf_str(&q->body), 32, 32, 2);
        if (s) {
            p->h.favicon(p->h.ud, s);
            surface_free(s);
        }
    }
    if (im)
        image_free(im);
}

/**
 * Tell whether the icon of a document is still to be found. A test counts requests, and nobody sees
 * the icon there.
 * @param v (const View*)
 * @return (bool)
 */
static bool wants_icon(const View* v) {
    return !v->p->acts && !v->favicon_done && !v->is_error && !v->p->parent && v->p->h.favicon;
}

/**
 * Request the best icon the document links to, or /favicon.ico; once per document. The icon is for
 * the browser, not the page: for a discreet one no other site is asked.
 * @param v (View*)
 * @return (void)
 */
void favicon_load(View* v) {
    Page* p = v->p;
    if (!wants_icon(v))
        return;
    v->favicon_done = true;
    Arena a         = {0};
    bool own_only   = page_discreet(p, v->url.href);
    Str pick        = {0};
    int best        = -1;
    for (Node* n = &v->doc->n; n; n = node_next(n, &v->doc->n)) {
        if (!el_is(n, T_link))
            continue;
        Element* e = (Element*)n;
        Str rel = el_get(e, A_rel), href = el_get(e, A_href);
        if (!href.n || !(str_ieq(rel, S("icon")) || str_ieq(rel, S("shortcut icon"))) ||
            !type_known(el_get(e, A_type)))
            continue;
        if (el_get(e, A_media).n) {
            MediaEnv env = env_of(v);
            if (!media_matches(el_get(e, A_media), &env))
                continue;
        }
        Str at = url_resolve(&a, v->doc->base_url, href);
        if (!at.p || (own_only && !str_starts(at, S("data:")) && view_foreign(v, at)))
            continue;
        int size  = atoi(el_get(e, A_sizes).n ? el_get(e, A_sizes).p : "0"),
            score = size >= 32 && size <= 192 ? 1000 - size : size;
        if (score >= best) {
            best = score;
            pick = at;
        }
    }
    bool http = str_starts(v->url.scheme, S("http"));
    if (!pick.n && http)
        pick = url_resolve(&a, v->url.href, S("/favicon.ico"));
    if (pick.n && !map_has(&v->b->iconless, pick))
        req_start(v,
                  &(ReqOpts){.url       = pick,
                             .dest      = S("image"),
                             .mode      = MODE_NO_CORS,
                             .cred      = CRED_INCLUDE,
                             .same_site = own_only,
                             .priority  = -1},
                  icon_done, NULL);
    arena_free(&a);
}
