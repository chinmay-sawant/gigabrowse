#include "forms.h"
#include "geometry.h"

typedef struct Watch {
    JSWeak* el;
    int box;
    f64 w, h;
    int idx;
    bool in;
} Watch;

typedef struct Margin {
    f32 v;
    bool pct;
} Margin;

typedef struct Observer {
    WebObj o;
    bool sizer, queued;
    JSValue fn;
    VEC(Watch) v;
    JSValue records;
    JSValue root, thresholds_js;
    Margin margin[4], scroll_margin[4];
    VEC(f64) th;
    f64 delay;
    bool track;
} Observer;

static _Thread_local VEC(Observer*) all;

/**
 * Tracer of both observers: callback, records, root and thresholds.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void ob_trace(JSTracer* t, void* p) {
    Observer* o = p;
    js_trace(t, o->fn);
    js_trace(t, o->records);
    js_trace(t, o->root);
    js_trace(t, o->thresholds_js);
}

/**
 * Finalizer of both observers: take it off the list and free its targets.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void ob_finalize(JSRuntime* rt, void* p) {
    Observer* o = p;
    for (size_t i = 0; i < all.n; i++)
        if (all.p[i] == o) {
            vec_remove(&all, i);
            break;
        }
    if (!all.n)
        vec_free(&all);
    for (size_t i = 0; i < o->v.n; i++)
        js_weak_free(rt, o->v.p[i].el);
    vec_free(&o->v);
    vec_free(&o->th);
}

WEB_CLASS(ResizeObserver, .trace = ob_trace, .finalize = ob_finalize);
WEB_CLASS(IntersectionObserver, .trace = ob_trace, .finalize = ob_finalize);

/**
 * Make an observer for a constructor call and list it; NULL when it threw.
 * @param w (WCall*)
 * @param sizer (bool)
 * @return (Observer*)
 */
static Observer* make(WCall* w, bool sizer) {
    Observer* o = web_obj_new_ctor(w, sizeof *o);
    if (!o)
        return NULL;
    o->sizer = sizer;
    o->fn    = w->a[0].v;
    vec_push(&all, o);
    return o;
}

/**
 * Return the element of a target entry, or NULL when it was collected.
 * @param x (const Watch*)
 * @return (Element*)
 */
static Element* watched(const Watch* x) {
    JSValue v = js_weak_get(x->el);
    return js_is_object(v) ? (Element*)web_unwrap_node(v) : NULL;
}

/**
 * Stop observing target i.
 * @param o (Observer*)
 * @param i (size_t)
 * @return (void)
 */
static void unwatch(Observer* o, size_t i) {
    Element* e = watched(&o->v.p[i]);
    if (e)
        *web_same(o->o.w, e, WI_Element, o) = 0;
    js_weak_free(js_runtime(o->o.w->cx), o->v.p[i].el);
    vec_remove(&o->v, i);
}

/**
 * Return the index of e among the targets, or -1.
 * @param o (Observer*)
 * @param e (const Element*)
 * @return (ptrdiff_t)
 */
static ptrdiff_t find(Observer* o, const Element* e) {
    for (size_t i = 0; i < o->v.n; i++)
        if (watched(&o->v.p[i]) == e)
            return (ptrdiff_t)i;
    return -1;
}

/**
 * Tell whether any observer of w has a target.
 * @param w (Web*)
 * @return (bool)
 */
static bool observing(Web* w) {
    for (size_t i = 0; i < all.n; i++)
        if (all.p[i]->o.w == w && all.p[i]->v.n)
            return true;
    return false;
}

/**
 * Add the element in argument 0 as a target and ask for a frame that looks at it.
 * @param w (WCall*)
 * @param x (Watch)
 * @return (void)
 */
static void watch(WCall* w, Watch x) {
    Observer* o = w->self;
    Element* e  = w->a[0].p;
    x.el        = js_weak_new(js_runtime(w->cx), w->a[0].v);
    vec_push(&o->v, x);
    *web_same(o->o.w, e, WI_Element, o) = o->o.self;
    Web* me                             = web_of_node(&e->n);
    o->o.w->observe_new                 = true;
    if (me && me != o->o.w)
        me->observe_new = true;
    if (o->o.w->page)
        page_mark_dirty(o->o.w->page);
}

/**
 * Stop observing all targets.
 * @param o (Observer*)
 * @return (void)
 */
static void disconnect(Observer* o) {
    while (o->v.n)
        unwatch(o, o->v.n - 1);
}

WEB_CTOR(ResizeObserver) {
    Observer* o = make(w, true);
    return o ? o->o.self : JS_EXCEPTION;
}

WEB_OP(ResizeObserver, observe) {
    Observer* o = w->self;
    int box     = w->a[1].dict[WD_ResizeObserverOptions_box].e;
    ptrdiff_t i = find(o, w->a[0].p);
    if (i >= 0) {
        if (o->v.p[i].box == box)
            return JS_UNDEFINED;
        unwatch(o, (size_t)i);
    }
    watch(w, (Watch){.box = box});
    return JS_UNDEFINED;
}

WEB_OP(ResizeObserver, unobserve) {
    ptrdiff_t i = find(w->self, w->a[0].p);
    if (i >= 0)
        unwatch(w->self, (size_t)i);
    return JS_UNDEFINED;
}

WEB_OP(ResizeObserver, disconnect) {
    disconnect(w->self);
    return JS_UNDEFINED;
}

typedef struct Sizes {
    Rect content;
    f64 bw, bh, dpr;
    bool vertical;
} Sizes;

/**
 * Measure the content and border box of an element; zeros without a box or for inline ones.
 * @param w (Web*)
 * @param e (Element*)
 * @return (Sizes)
 */
static Sizes sizes(Web* w, Element* e) {
    Sizes s = {0};
    f32 a, b, d = 1;
    if (!web_page_ready(w, &e->n))
        return s;
    page_viewport(w->page, &a, &b, &d);
    s.dpr  = (f64)d;
    Box* x = box_of(&e->n);
    if (!x || x->kind == BOX_INLINE)
        return s;
    if (x->kind == BOX_TABLE_WRAPPER)
        for (Box* c = x->first; c; c = c->next)
            if (c->kind == BOX_TABLE) {
                x = c;
                break;
            }
    Rect r     = box_content_rect(x);
    s.content  = (Rect){x->pl, x->pt, r.w, r.h};
    s.bw       = (f64)x->w;
    s.bh       = (f64)x->h;
    s.vertical = x->cs && x->cs->writing_mode != 0;
    return s;
}

/**
 * Return the size of one kind of box, in CSS pixels, or device pixels for that kind.
 * @param s (const Sizes*)
 * @param box (int)
 * @param w (f64*)
 * @param h (f64*)
 * @return (void)
 */
static void pick(const Sizes* s, int box, f64* w, f64* h) {
    f64 cw = (f64)s->content.w, ch = (f64)s->content.h;
    if (box == WE_ResizeObserverBoxOptions_border_box) {
        *w = s->bw;
        *h = s->bh;
    } else if (box == WE_ResizeObserverBoxOptions_device_pixel_content_box) {
        *w = round(cw * s->dpr);
        *h = round(ch * s->dpr);
    } else {
        *w = cw;
        *h = ch;
    }
}

typedef struct Entry {
    WebObj o;
    JSValue target, rect, box[3];
} Entry;

/**
 * Tracer of ResizeObserverEntry: target, rectangle and sizes.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void entry_trace(JSTracer* t, void* p) {
    Entry* e = p;
    js_trace(t, e->target);
    js_trace(t, e->rect);
    for (int i = 0; i < 3; i++)
        js_trace(t, e->box[i]);
}

WEB_CLASS(ResizeObserverEntry, .trace = entry_trace);
#define ENTRY ((Entry*)w->self)

WEB_GET(ResizeObserverEntry, target) { return ENTRY->target; }

WEB_GET(ResizeObserverEntry, contentRect) { return ENTRY->rect; }

WEB_GET(ResizeObserverEntry, contentBoxSize) {
    return ENTRY->box[WE_ResizeObserverBoxOptions_content_box];
}

WEB_GET(ResizeObserverEntry, borderBoxSize) {
    return ENTRY->box[WE_ResizeObserverBoxOptions_border_box];
}

WEB_GET(ResizeObserverEntry, devicePixelContentBoxSize) {
    return ENTRY->box[WE_ResizeObserverBoxOptions_device_pixel_content_box];
}

typedef struct BoxSize {
    WebObj o;
    f64 inl, block;
} BoxSize;

WEB_CLASS(ResizeObserverSize, .trace = NULL);

WEB_GET(ResizeObserverSize, inlineSize) { return js_number(((BoxSize*)w->self)->inl); }

WEB_GET(ResizeObserverSize, blockSize) { return js_number(((BoxSize*)w->self)->block); }

/**
 * Make a DOMRectReadOnly.
 * @param w (Web*)
 * @param x (f64)
 * @param y (f64)
 * @param width (f64)
 * @param height (f64)
 * @return (JSValue)
 */
static JSValue ro_rect(Web* w, f64 x, f64 y, f64 width, f64 height) {
    return web_geo_new(w, WI_DOMRectReadOnly, (f64[4]){x, y, width, height})->o.self;
}

/**
 * Make a ResizeObserverEntry with the sizes of all boxes.
 * @param w (Web*)
 * @param e (Element*)
 * @param s (const Sizes*)
 * @return (JSValue)
 */
static JSValue entry(Web* w, Element* e, const Sizes* s) {
    Entry* x     = web_obj_new(w, WI_ResizeObserverEntry, sizeof *x);
    JSValue self = x->o.self;
    x->target    = web_wrap_node(w, &e->n);
    x->rect =
        ro_rect(w, (f64)s->content.x, (f64)s->content.y, (f64)s->content.w, (f64)s->content.h);
    for (int i = 0; i < 3; i++) {
        BoxSize* z = web_obj_new(w, WI_ResizeObserverSize, sizeof *z);
        f64 a, b;
        pick(s, i, &a, &b);
        z->inl    = s->vertical ? b : a;
        z->block  = s->vertical ? a : b;
        x->box[i] = web_frozen(w, js_array(w->cx, &z->o.self, 1));
    }
    return self;
}

/**
 * "Calculate depth for node": count n and its ancestors, through shadow roots.
 * @param n (const Node*)
 * @return (int)
 */
static int depth(const Node* n) {
    int d = 0;
    for (; n; n = n->parent ? n->parent : n->is_shadow_root ? &node_host(n)->n : NULL)
        d++;
    return d;
}

/**
 * The observers of w as a JS array, so that script may drop them meanwhile. The list also has those
 * that the last collection found dead and has not swept yet: they are not to come back.
 * @param w (Web*)
 * @param sizer (bool)
 * @return (JSValue)
 */
static JSValue snapshot(Web* w, bool sizer) {
    JSValue a = js_array(w->cx, NULL, 0);
    for (size_t i = 0; i < all.n; i++)
        if (all.p[i]->o.w == w && all.p[i]->sizer == sizer && all.p[i]->v.n &&
            js_is_live(w->rt->rt, all.p[i]->o.self))
            js_array_push(w->cx, a, all.p[i]->o.self);
    return a;
}

/**
 * Drop the targets that were collected.
 * @param o (Observer*)
 * @return (void)
 */
static void prune(Observer* o) {
    for (size_t i = o->v.n; i-- > 0;)
        if (!watched(&o->v.p[i]))
            unwatch(o, i);
}

/**
 * Run the ResizeObserver loop: deliver ever deeper targets, with new layout in between.
 * @param w (Web*)
 * @return (void)
 */
static void run_sizers(Web* w) {
    int above = 0;
    for (int round = 0; round < 100 && !w->dead; round++) {
        JSValue obs    = snapshot(w, true);
        u32 n          = (u32)js_length(w->cx, obs);
        int shallowest = INT32_MAX;
        bool skipped = false, any = false;
        for (u32 i = 0; i < n; i++) {
            Observer* o = js_opaque_any(js_get_index(w->cx, obs, i), NULL);
            prune(o);
            o->records = js_array(w->cx, NULL, 0);
            for (size_t k = 0; k < o->v.n; k++) {
                Element* e = watched(&o->v.p[k]);
                if (!e)
                    continue;
                Web* me = web_of_node(&e->n);
                f64 a, b;
                Sizes s = sizes(me, e);
                pick(&s, o->v.p[k].box, &a, &b);
                if (a == o->v.p[k].w && b == o->v.p[k].h)
                    continue;
                int d = depth(&e->n);
                if (d <= above) {
                    skipped = true;
                    continue;
                }
                shallowest  = MIN(shallowest, d);
                o->v.p[k].w = a;
                o->v.p[k].h = b;
                js_array_push(w->cx, o->records, entry(w, e, &s));
                any = true;
            }
        }
        for (u32 i = 0; i < n && !w->dead; i++) {
            JSValue self = js_get_index(w->cx, obs, i);
            Observer* o  = js_opaque_any(self, NULL);
            JSValue a[2] = {o->records, self};
            o->records   = 0;
            if (a[0] && js_length(w->cx, a[0]) > 0)
                web_call_report(w, o->fn, self, 2, a);
        }
        if (w->dead)
            return;
        if (!any) {
            if (skipped) {
                w->observe_new = true;
                page_mark_dirty(w->page);
                WebEvent* ev =
                    web_event_new(w, WI_ErrorEvent, S("error"), (EventInit){.cancelable = true});
                web_event_set(
                    ev, "message",
                    web_str(w, S("ResizeObserver loop completed with undelivered notifications.")));
                web_dispatch(w, web_window(w), ev);
            }
            return;
        }
        above = shallowest;
        page_update_frame(w->page);
    }
}

/**
 * "Parse a margin" of 1 to 4 px or percent values into all 4 sides; false when invalid.
 * @param s (Str)
 * @param out (Margin[4])
 * @return (bool)
 */
static bool parse_margin(Str s, Margin out[4]) {
    int n       = 0;
    Margin m[4] = {0};
    for (size_t i = 0; i < s.n;) {
        while (i < s.n && ch_ws(s.p[i]))
            i++;
        size_t f = i;
        while (i < s.n && !ch_ws(s.p[i]))
            i++;
        if (i == f)
            break;
        if (n == 4)
            return false;
        Str t = str_sub(s, f, i);
        f64 v;
        size_t u = t.n;
        while (u && (ch_alpha(t.p[u - 1]) || t.p[u - 1] == '%'))
            u--;
        if (!u || !web_parse_double(str_sub(t, 0, u), &v))
            return false;
        Str unit = str_sub(t, u, t.n);
        if (str_eq(unit, S("%")))
            m[n].pct = true;
        else if (!str_ieq(unit, S("px")) && !(v == 0 && !unit.n))
            return false;
        m[n++].v = (f32)v;
    }
    if (n == 1)
        m[1] = m[2] = m[3] = m[0];
    if (n == 2) {
        m[2] = m[0];
        m[3] = m[1];
    }
    if (n == 3)
        m[3] = m[1];
    memcpy(out, m, sizeof m);
    return true;
}

/**
 * Serialize a margin as four values.
 * @param w (WCall*)
 * @param m (const Margin[4])
 * @return (JSValue)
 */
static JSValue margin_js(WCall* w, const Margin m[4]) {
    Buf b = {0};
    for (int i = 0; i < 4; i++) {
        if (i)
            buf_putc(&b, ' ');
        buf_printf(&b, "%g%s", (f64)m[i].v, m[i].pct ? "%" : "px");
    }
    JSValue v = web_str(w->w, buf_str(&b));
    buf_free(&b);
    return v;
}

/**
 * Compare two f64, for sorting.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_value(const void* a, const void* b) {
    f64 x = *(const f64*)a, y = *(const f64*)b;
    return x < y ? -1 : x > y;
}

WEB_CTOR(IntersectionObserver) {
    const WVal *d = w->a[1].dict, *th = &d[WD_IntersectionObserverInit_threshold];
    Margin m[4], sm[4];
    if (!parse_margin(d[WD_IntersectionObserverInit_rootMargin].s, m))
        return web_fail(w, "SyntaxError", "rootMargin must be specified in pixels or percent.");
    if (!parse_margin(d[WD_IntersectionObserverInit_scrollMargin].s, sm))
        return web_fail(w, "SyntaxError", "scrollMargin must be specified in pixels or percent.");
    u32 n = th->kind == WT_SEQ ? th->seq.n : 1;
    for (u32 i = 0; i < n; i++) {
        f64 v = th->kind == WT_SEQ ? th->seq.v[i].d : th->d;
        if (!(v >= 0 && v <= 1))
            return web_range_error(w, "Threshold values must be numbers between 0 and 1");
    }
    Observer* o = make(w, false);
    if (!o)
        return JS_EXCEPTION;
    memcpy(o->margin, m, sizeof m);
    memcpy(o->scroll_margin, sm, sizeof sm);
    for (u32 i = 0; i < n; i++)
        vec_push(&o->th, th->kind == WT_SEQ ? th->seq.v[i].d : th->d);
    if (!o->th.n)
        vec_push(&o->th, 0);
    qsort(o->th.p, o->th.n, sizeof *o->th.p, by_value);
    const WVal* r = &d[WD_IntersectionObserverInit_root];
    o->root       = r->kind == WT_IFACE && r->p ? r->v : JS_NULL;
    o->delay      = d[WD_IntersectionObserverInit_delay].i;
    o->track      = d[WD_IntersectionObserverInit_trackVisibility].b;
    if (o->track && o->delay < 100)
        o->delay = 100;
    JSValue self     = o->o.self;
    o->thresholds_js = js_array(w->cx, NULL, 0);
    for (size_t i = 0; i < o->th.n; i++)
        js_array_push(w->cx, o->thresholds_js, js_number(o->th.p[i]));
    o->thresholds_js = web_frozen(w->w, o->thresholds_js);
    return self;
}

#define IO ((Observer*)w->self)

WEB_GET(IntersectionObserver, root) { return IO->root; }

WEB_GET(IntersectionObserver, rootMargin) { return margin_js(w, IO->margin); }

WEB_GET(IntersectionObserver, scrollMargin) { return margin_js(w, IO->scroll_margin); }

WEB_GET(IntersectionObserver, thresholds) { return IO->thresholds_js; }

WEB_GET(IntersectionObserver, delay) { return js_number(IO->delay); }

WEB_GET(IntersectionObserver, trackVisibility) { return js_bool(IO->track); }

WEB_OP(IntersectionObserver, observe) {
    if (find(IO, w->a[0].p) < 0)
        watch(w, (Watch){.idx = -1});
    return JS_UNDEFINED;
}

WEB_OP(IntersectionObserver, unobserve) {
    ptrdiff_t i = find(IO, w->a[0].p);
    if (i >= 0)
        unwatch(IO, (size_t)i);
    return JS_UNDEFINED;
}

WEB_OP(IntersectionObserver, disconnect) {
    disconnect(IO);
    return JS_UNDEFINED;
}

WEB_OP(IntersectionObserver, takeRecords) {
    JSValue r   = IO->records;
    IO->records = 0;
    return r ? r : js_array(w->cx, NULL, 0);
}

typedef struct Sect {
    WebObj o;
    f64 time, ratio;
    JSValue root, bounds, rect, target;
    bool in;
} Sect;

/**
 * Tracer of IntersectionObserverEntry: root, target and rectangles.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void sect_trace(JSTracer* t, void* p) {
    Sect* s = p;
    js_trace(t, s->root);
    js_trace(t, s->bounds);
    js_trace(t, s->rect);
    js_trace(t, s->target);
}

WEB_CLASS(IntersectionObserverEntry, .trace = sect_trace);
#define SECT ((Sect*)w->self)

/**
 * Make a DOMRectReadOnly from a DOMRectInit argument, or null.
 * @param w (Web*)
 * @param v (const WVal*)
 * @return (JSValue)
 */
static JSValue init_rect(Web* w, const WVal* v) {
    if (v->kind != WT_DICT)
        return JS_NULL;
    const WVal* d = v->dict;
    return ro_rect(w, d[WD_DOMRectInit_x].d, d[WD_DOMRectInit_y].d, d[WD_DOMRectInit_width].d,
                   d[WD_DOMRectInit_height].d);
}

WEB_CTOR(IntersectionObserverEntry) {
    const WVal* d = w->a[0].dict;
    Sect* s       = web_obj_new_ctor(w, sizeof *s);
    if (!s)
        return JS_EXCEPTION;
    JSValue self = s->o.self;
    s->time      = d[WD_IntersectionObserverEntryInit_time].d;
    s->ratio     = d[WD_IntersectionObserverEntryInit_intersectionRatio].d;
    s->in        = d[WD_IntersectionObserverEntryInit_isIntersecting].b;
    s->target    = d[WD_IntersectionObserverEntryInit_target].v;
    s->root      = init_rect(w->w, &d[WD_IntersectionObserverEntryInit_rootBounds]);
    s->bounds    = init_rect(w->w, &d[WD_IntersectionObserverEntryInit_boundingClientRect]);
    s->rect      = init_rect(w->w, &d[WD_IntersectionObserverEntryInit_intersectionRect]);
    return self;
}

WEB_GET(IntersectionObserverEntry, time) { return js_number(SECT->time); }

WEB_GET(IntersectionObserverEntry, rootBounds) { return SECT->root; }

WEB_GET(IntersectionObserverEntry, boundingClientRect) { return SECT->bounds; }

WEB_GET(IntersectionObserverEntry, intersectionRect) { return SECT->rect; }

WEB_GET(IntersectionObserverEntry, isIntersecting) { return js_bool(SECT->in); }

WEB_GET(IntersectionObserverEntry, isVisible) { return JS_FALSE; }

WEB_GET(IntersectionObserverEntry, intersectionRatio) { return js_number(SECT->ratio); }

WEB_GET(IntersectionObserverEntry, target) { return SECT->target; }

/**
 * Expand a rectangle by a margin; percentages are of its own size.
 * @param r (Rect)
 * @param m (const Margin[4])
 * @return (Rect)
 */
static Rect grow(Rect r, const Margin m[4]) {
    f32 t = m[0].pct ? r.h * m[0].v / 100 : m[0].v, ri = m[1].pct ? r.w * m[1].v / 100 : m[1].v,
        b = m[2].pct ? r.h * m[2].v / 100 : m[2].v, l = m[3].pct ? r.w * m[3].v / 100 : m[3].v;
    return (Rect){r.x - l, r.y - t, MAX(0, r.w + l + ri), MAX(0, r.h + t + b)};
}

/**
 * Touching edges count: *hit stays true, with an empty rectangle.
 * @param a (Rect)
 * @param c (Rect)
 * @param hit (bool*)
 * @return (Rect)
 */
static Rect clip(Rect a, Rect c, bool* hit) {
    f32 x0 = MAX(a.x, c.x), y0 = MAX(a.y, c.y), x1 = MIN(a.x + a.w, c.x + c.w),
        y1 = MIN(a.y + a.h, c.y + c.h);
    if (x1 < x0 || y1 < y0) {
        *hit = false;
        return (Rect){0};
    }
    return (Rect){x0, y0, x1 - x0, y1 - y0};
}

/**
 * Return the padding box of b in viewport coordinates.
 * @param w (Web*)
 * @param b (Box*)
 * @return (Rect)
 */
static Rect padding_view(Web* w, Box* b) {
    Rect r = box_page_rect(b, true), p = box_padding_rect(b);
    f32 x, y;
    page_scroll_pos(w->page, &x, &y);
    return (Rect){r.x + p.x - x, r.y + p.y - y, p.w, p.h};
}

/**
 * Return the viewport of w, with its origin at 0, 0.
 * @param w (Web*)
 * @return (Rect)
 */
static Rect viewport_rect(Web* w) {
    f32 a, b, d;
    page_viewport(w->page, &a, &b, &d);
    return (Rect){0, 0, a, b};
}

/**
 * Tell whether a box clips its overflow.
 * @param b (const Box*)
 * @return (bool)
 */
static bool clips(const Box* b) {
    return b->cs && !b->anonymous && b->kind != BOX_INLINE &&
           (b->cs->overflow_x || b->cs->overflow_y);
}

/**
 * Move a rectangle from page to viewport coordinates.
 * @param w (Web*)
 * @param r (Rect)
 * @return (Rect)
 */
static Rect to_view(Web* w, Rect r) {
    f32 x, y;
    page_scroll_pos(w->page, &x, &y);
    return (Rect){r.x - x, r.y - y, r.w, r.h};
}

/**
 * Get the "root intersection rectangle" of an explicit root, with margins; false: no box or layout.
 * @param o (Observer*)
 * @param root (Node*) an element or document
 * @param bounds (Rect*)
 * @return (bool)
 */
static bool root_bounds(Observer* o, Node* root, Rect* bounds) {
    Web* w = web_of_node(root);
    if (!web_page_ready(w, root))
        return false;
    bool found = true;
    if (is_el(root)) {
        Box* b = box_of(root);
        found  = b != NULL;
        if (b)
            *bounds = clips(b) ? padding_view(w, b) : to_view(w, box_page_rect(b, true));
    } else
        *bounds = viewport_rect(w);
    *bounds = grow(*bounds, o->margin);
    return found;
}

/**
 * Clip r by the boxes around e up to the root or the viewport; false when the root is not there.
 * @param o (Observer*)
 * @param e (Element*)
 * @param root (Node*) NULL for the implicit root
 * @param r (Rect*) in viewport coordinates of e's document
 * @param hit (bool*) false when nothing is left
 * @return (bool)
 */
static bool clip_to_root(Observer* o, Element* e, Node* root, Rect* r, bool* hit) {
    Web* w = web_of_node(&e->n);
    Box* b = box_of(&e->n);
    Box* p = b ? (b->oof && b->cb ? b->cb : b->parent) : NULL;
    for (; p && p->kind != BOX_VIEWPORT; p = p->oof && p->cb ? p->cb : p->parent) {
        if (root && p->node == root && !p->anonymous)
            return true;
        if (!clips(p) || (e->n.doc == p->node->doc && (Element*)p->node == doc_element(e->n.doc)))
            continue;
        Rect view = padding_view(w, p);
        *r        = clip(*r, box_is_scroller(p) ? grow(view, o->scroll_margin) : view, hit);
    }
    return !root || root->type == NODE_DOCUMENT;
}

/**
 * Move r out of the frame that w is in, into the viewport of the document around it.
 * @param w (Web*)
 * @param r (Rect*)
 * @param hit (bool*) false when nothing is left
 * @return (Element*) the frame, or NULL when it has no box
 */
static Element* out_of_frame(Web* w, Rect* r, bool* hit) {
    *r         = clip(*r, viewport_rect(w), hit);
    Element* f = page_frame_element(w->page);
    Web* up    = page_web(page_parent(w->page));
    Box* b     = f && up && web_page_ready(up, &f->n) ? box_of(&f->n) : NULL;
    if (!b)
        return NULL;
    Rect c = box_content_rect(b), at = to_view(up, box_page_rect(b, true));
    r->x += at.x + c.x;
    r->y += at.y + c.y;
    return f;
}

/**
 * The visible part of e in the coordinates of its root. root: element, or NULL for the viewport of
 * the topmost document that may be asked.
 * @param o (Observer*)
 * @param e (Element*)
 * @param target (Rect*)
 * @param seen (Rect*)
 * @param bounds (Rect*)
 * @param has_bounds (bool*)
 * @return (bool)
 */
static bool intersect(Observer* o, Element* e, Rect* target, Rect* seen, Rect* bounds,
                      bool* has_bounds) {
    Web* w      = web_of_node(&e->n);
    Node* root  = js_is_object(o->root) ? web_unwrap_node(o->root) : NULL;
    *has_bounds = true;
    *target = *seen = *bounds = (Rect){0};
    bool hit                  = web_client_rect(w, e, target);
    Rect r                    = *target;
    if (root && (!root_bounds(o, root, bounds) || web_of_node(root) != w))
        return false;
    for (int hops = 0; w && hops < 32; hops++) {
        if (!clip_to_root(o, e, root, &r, &hit)) {
            hit = false;
            break;
        }
        if (root)
            break;
        Rect sight;
        if (page_is_root(w->page, &sight)) {
            *has_bounds = false;
            *bounds     = sight;
            r           = clip(r, viewport_rect(w), &hit);
            break;
        }
        if (!page_parent(w->page)) {
            *bounds = grow(viewport_rect(w), o->margin);
            break;
        }
        e = out_of_frame(w, &r, &hit);
        if (!e) {
            hit = false;
            break;
        }
        Web* up = web_of_node(&e->n);
        if (!web_same_origin(w, up))
            *has_bounds = false;
        w = up;
    }
    if (!root && !*has_bounds && !page_is_root(w->page, NULL))
        *bounds = viewport_rect(w);
    r = clip(r, *bounds, &hit);
    if (hit)
        *seen = r;
    return hit;
}

/**
 * Return the position of w's viewport in the topmost document, as x and y.
 * @param w (Web*)
 * @return (Rect)
 */
static Rect frame_offset(Web* w) {
    Rect o = {0};
    for (int hops = 0; w && w->page && page_parent(w->page) && hops < 32; hops++) {
        Element* f = page_frame_element(w->page);
        Page* up   = page_parent(w->page);
        Box* b     = f ? box_of(&f->n) : NULL;
        if (!b)
            break;
        Rect c = box_content_rect(b), r = box_page_rect(b, true);
        f32 x, y;
        page_scroll_pos(up, &x, &y);
        o.x += r.x + c.x - x;
        o.y += r.y + c.y - y;
        w = page_web(up);
    }
    return o;
}

/**
 * Make a DOMRectReadOnly from a Rect.
 * @param w (Web*)
 * @param r (Rect)
 * @return (JSValue)
 */
static JSValue rjs(Web* w, Rect r) { return ro_rect(w, (f64)r.x, (f64)r.y, (f64)r.w, (f64)r.h); }

/**
 * Task: call an IntersectionObserver with its queued entries.
 * @param w (Web*)
 * @param self (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void deliver(Web* w, JSValue self, void* ud) {
    Observer* o  = js_opaque_any(self, NULL);
    o->queued    = false;
    JSValue a[2] = {o->records, self};
    o->records   = 0;
    if (a[0] && js_length(w->cx, a[0]) > 0)
        web_call_report(w, o->fn, self, 2, a);
}

/**
 * "Run the update intersection observations steps": queue entries for what changed.
 * @param w (Web*)
 * @return (void)
 */
static void run_sections(Web* w) {
    JSValue obs = snapshot(w, false);
    for (u32 i = 0, n = (u32)js_length(w->cx, obs); i < n; i++) {
        JSValue self = js_get_index(w->cx, obs, i);
        Observer* o  = js_opaque_any(self, NULL);
        prune(o);
        for (size_t k = 0; k < o->v.n; k++) {
            Watch* x   = &o->v.p[k];
            Element* e = watched(x);
            if (!e)
                continue;
            Rect t, s, b;
            bool has;
            bool in  = intersect(o, e, &t, &s, &b, &has);
            f64 area = (f64)t.w * (f64)t.h, ratio = area > 0 ? MIN(1, (f64)s.w * (f64)s.h / area)
                                                    : in     ? 1
                                                             : 0;
            if (ratio > 1 - 1e-6)
                ratio = in ? 1 : 0;
            int idx = 0;
            if (in)
                while (idx < (int)o->th.n && o->th.p[idx] <= ratio)
                    idx++;
            in = idx > 0;
            if (idx == x->idx && in == x->in)
                continue;
            x->idx = idx;
            x->in  = in;
            if (in && !js_is_object(o->root)) {
                Rect f = frame_offset(web_of_node(&e->n));
                s.x -= f.x;
                s.y -= f.y;
            }
            Sect* q    = web_obj_new(w, WI_IntersectionObserverEntry, sizeof *q);
            JSValue qv = q->o.self;
            q->time    = web_perf_now(w);
            q->target  = web_wrap_node(w, &e->n);
            q->bounds  = rjs(w, t);
            q->rect    = rjs(w, s);
            q->root    = has ? rjs(w, b) : JS_NULL;
            q->in      = in;
            q->ratio   = ratio;
            if (!o->records)
                o->records = js_array(w->cx, NULL, 0);
            js_array_push(w->cx, o->records, qv);
            if (!o->queued) {
                o->queued = true;
                web_post_task(w, deliver, self, NULL, 0);
            }
        }
    }
}

/**
 * Tell whether a new target waits for its first look, which needs a frame.
 * @param w (Web*)
 * @return (bool)
 */
bool web_own_observers_waiting(Web* w) { return w->observe_new || w->highlights_stale; }

/**
 * Run both kinds of observers of w; call after layout, once per frame.
 * @param w (Web*)
 * @return (void)
 */
void web_own_observers(Web* w) {
    if (w->dead || !w->page)
        return;
    w->observe_new = false;
    if (w->highlights_stale) {
        web_enter(w);
        web_highlights_sync(w);
        web_leave(w);
    }
    if (w->dead || !w->page || !observing(w))
        return;
    web_enter(w);
    run_sizers(w);
    web_leave(w);
    if (w->dead || !w->page)
        return;
    web_enter(w);
    run_sections(w);
    web_leave(w);
}
