#include "av.h"

static const char *const kind_names[]        = {"subtitles", "captions", "descriptions", "chapters",
                                                "metadata"},
                         *const mode_names[] = {"disabled", "hidden", "showing"};

enum { MODE_OFF, MODE_HIDDEN, MODE_SHOWING };

enum { READY_NONE, READY_LOADING, READY_LOADED, READY_ERROR };

/**
 * Copy s into a NUL-terminated string that the caller frees.
 * @param s (Str)
 * @return (Str)
 */
static Str own_str(Str s) { return (Str){str_dupz(s), s.n}; }

/**
 * Replace the owned string *d by a copy of s.
 * @param d (Str*)
 * @param s (Str)
 * @return (void)
 */
static void set_str(Str* d, Str s) {
    Str n = own_str(s);
    free((char*)d->p);
    *d = n;
}

typedef struct Cues {
    WebObj o;
    JSValue list;
} Cues;

typedef struct Track {
    WebTarget t;
    Str kind, label, lang, id;
    u8 mode;
    JSValue cues, active, el, media;
    WebOp op;
    NetRequest* r;
    Buf body;
    Str url;
    u8 ready;
    bool loading, queued, chosen, bad;
    u32 gen;
} Track;

typedef struct Cue {
    WebTarget t;
    JSValue track, region;
    Str id, text;
    f64 start, end;
    bool pause, snap, line_auto, pos_auto;
    f64 line, pos, size;
    u8 vertical, line_align, pos_align, align;
    u32 order;
    bool on;
} Cue;

#define TRACK ((Track*)w->self)
#define CUE ((Cue*)w->self)

/**
 * Return the number of cues in a TextTrackCueList.
 * @param w (Web*)
 * @param p (void*)
 * @return (u32)
 */
static u32 cues_n(Web* w, void* p) { return (u32)js_length(w->cx, ((Cues*)p)->list); }

/**
 * Return cue i of a TextTrackCueList, or JS_EMPTY.
 * @param w (Web*)
 * @param p (void*)
 * @param i (u32)
 * @return (JSValue)
 */
static JSValue cues_item(Web* w, void* p, u32 i) {
    return i < cues_n(w, p) ? js_get_index(w->cx, ((Cues*)p)->list, i) : JS_EMPTY;
}

static const WebLegacy cues_legacy = {.length = cues_n, .item = cues_item};

/**
 * Tracer of TextTrackCueList: its array.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void cues_trace(JSTracer* t, void* p) { js_trace(t, ((Cues*)p)->list); }

WEB_CLASS(TextTrackCueList, .trace = cues_trace, .legacy = &cues_legacy);

WEB_GET(TextTrackCueList, length) { return js_number(cues_n(w->w, w->self)); }

WEB_OP(TextTrackCueList, getCueById) {
    if (w->a[0].s.n)
        for (u32 i = 0, n = cues_n(w->w, w->self); i < n; i++) {
            JSValue v = cues_item(w->w, w->self, i);
            if (str_eq(((Cue*)OP(v))->id, w->a[0].s))
                return v;
        }
    return JS_NULL;
}

/**
 * Make an empty TextTrackCueList.
 * @param w (Web*)
 * @return (JSValue)
 */
static JSValue cues_new(Web* w) {
    Cues* c   = web_obj_new(w, WI_TextTrackCueList, sizeof *c);
    JSValue v = SELF(c);
    c->list   = 0;
    JSValue l = js_array(w->cx, NULL, 0);
    c->list   = l;
    return v;
}

/**
 * Tell whether a comes before b in "text track cue order".
 * @param a (const Cue*)
 * @param b (const Cue*)
 * @return (bool)
 */
static bool cue_before(const Cue* a, const Cue* b) {
    return a->start != b->start ? a->start < b->start
           : a->end != b->end   ? a->end > b->end
                                : a->order < b->order;
}

/**
 * Insert a cue into a TextTrackCueList at its place in cue order.
 * @param w (Web*)
 * @param list (JSValue)
 * @param cue (JSValue)
 * @return (void)
 */
static void cues_insert(Web* w, JSValue list, JSValue cue) {
    Cues* l = OP(list);
    Cue* c  = OP(cue);
    u32 n = cues_n(w, l), i = n;
    while (i > 0 && cue_before(c, OP(js_get_index(w->cx, l->list, i - 1))))
        i--;
    for (u32 k = n; k > i; k--)
        js_set_index(w->cx, l->list, k, js_get_index(w->cx, l->list, k - 1));
    js_set_index(w->cx, l->list, i, cue);
}

/**
 * Remove a cue from a TextTrackCueList; false when it was not in it.
 * @param w (Web*)
 * @param list (JSValue)
 * @param cue (JSValue)
 * @return (bool)
 */
static bool cues_remove(Web* w, JSValue list, JSValue cue) {
    Cues* l      = OP(list);
    JSValue left = js_array(w->cx, NULL, 0);
    u32 n        = cues_n(w, l);
    for (u32 i = 0; i < n; i++) {
        JSValue v = js_get_index(w->cx, l->list, i);
        if (v != cue)
            js_array_push(w->cx, left, v);
    }
    l->list = left;
    return js_length(w->cx, left) < n;
}

/**
 * Tracer of cues: listeners, track and region.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void cue_trace(JSTracer* t, void* p) {
    Cue* c = p;
    web_listeners_trace(t, &c->t.ls);
    js_trace(t, c->track);
    js_trace(t, c->region);
}

/**
 * Finalizer of cues: free listeners, id and text.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void cue_free(JSRuntime* rt, void* p) {
    Cue* c = p;
    web_listeners_free(&c->t.ls);
    free((char*)c->id.p);
    free((char*)c->text.p);
}

WEB_CLASS(TextTrackCue, .trace = cue_trace, .finalize = cue_free);
WEB_CLASS(VTTCue, .trace = cue_trace, .finalize = cue_free);

/**
 * Set a new cue to times, text and the default settings.
 * @param c (Cue*)
 * @param start (f64)
 * @param end (f64)
 * @param text (Str)
 * @return (void)
 */
static void cue_init(Cue* c, f64 start, f64 end, Str text) {
    c->start = start;
    c->end   = end;
    c->text  = own_str(text);
    c->id    = own_str(S(""));
    c->snap = c->line_auto = c->pos_auto = true;
    c->size                              = 100;
    c->pos_align                         = 3;
    c->align                             = 1;
}

WEB_CTOR(VTTCue) {
    if (isnan(w->a[1].d) || w->a[1].d == -INFINITY)
        return js_throw_error(w->cx, JS_TYPE_ERROR,
                              "The end time provided is not a number or positive infinity.");
    Cue* c = web_obj_new_ctor(w, sizeof *c);
    if (!c)
        return JS_EXCEPTION;
    cue_init(c, w->a[0].d, w->a[1].d, w->a[2].s);
    return SELF(c);
}

/**
 * Move a cue to its new place in its track's list after its times changed.
 * @param w (Web*)
 * @param c (Cue*)
 * @return (void)
 */
static void resort(Web* w, Cue* c) {
    Track* t = c->track ? OP(c->track) : NULL;
    if (t && cues_remove(w, t->cues, SELF(c)))
        cues_insert(w, t->cues, SELF(c));
}

WEB_GET(TextTrackCue, track) {
    Cue* c = CUE;
    return c->track ? c->track : JS_NULL;
}

WEB_GET(TextTrackCue, id) { return web_str(w->w, CUE->id); }

WEB_SET(TextTrackCue, id) {
    set_str(&CUE->id, w->a[0].s);
    return JS_UNDEFINED;
}

WEB_GET(TextTrackCue, startTime) { return js_number(CUE->start); }

WEB_SET(TextTrackCue, startTime) {
    CUE->start = w->a[0].d;
    resort(w->w, CUE);
    return JS_UNDEFINED;
}

WEB_GET(TextTrackCue, endTime) { return js_number(CUE->end); }

WEB_SET(TextTrackCue, endTime) {
    if (isnan(w->a[0].d) || w->a[0].d == -INFINITY)
        return js_throw_error(w->cx, JS_TYPE_ERROR,
                              "The end time provided is not a number or positive infinity.");
    CUE->end = w->a[0].d;
    resort(w->w, CUE);
    return JS_UNDEFINED;
}

WEB_GET(TextTrackCue, pauseOnExit) { return js_bool(CUE->pause); }

WEB_SET(TextTrackCue, pauseOnExit) {
    CUE->pause = w->a[0].b;
    return JS_UNDEFINED;
}

static const char *const verticals[]          = {"", "rl", "lr"},
                         *const line_aligns[] = {"start", "center", "end"},
                         *const pos_aligns[]  = {"line-left", "center", "line-right", "auto"},
                         *const aligns[]      = {"start", "center", "end", "left", "right"};
#define CUE_ENUM(attr, field, names)                                                               \
    WEB_GET(VTTCue, attr) { return web_str(w->w, str_c(names[CUE->field])); }                      \
    WEB_SET(VTTCue, attr) {                                                                        \
        CUE->field = (u8)w->a[0].e;                                                                \
        return JS_UNDEFINED;                                                                       \
    }

// clang-format off
CUE_ENUM(vertical, vertical, verticals)
CUE_ENUM(lineAlign, line_align, line_aligns)
CUE_ENUM(positionAlign, pos_align, pos_aligns)
CUE_ENUM(align, align, aligns)
// clang-format on

WEB_GET(VTTCue, snapToLines) { return js_bool(CUE->snap); }

WEB_SET(VTTCue, snapToLines) {
    CUE->snap = w->a[0].b;
    return JS_UNDEFINED;
}

WEB_GET(VTTCue, line) { return CUE->line_auto ? web_str(w->w, S("auto")) : js_number(CUE->line); }

WEB_SET(VTTCue, line) {
    CUE->line_auto = w->a[0].kind == WT_ENUM;
    if (!CUE->line_auto)
        CUE->line = w->a[0].d;
    return JS_UNDEFINED;
}

/**
 * Tell whether v is from 0 to 100.
 * @param v (f64)
 * @return (bool)
 */
static bool percent(f64 v) { return v >= 0 && v <= 100; }

/**
 * Throw IndexSizeError for a number outside of 0 to 100.
 * @param w (WCall*)
 * @param v (f64)
 * @return (JSValue)
 */
static JSValue not_percent(WCall* w, f64 v) {
    return web_fail(w, "IndexSizeError", "The value provided (%g) is outside the range [0, 100].",
                    v);
}

WEB_GET(VTTCue, position) { return CUE->pos_auto ? web_str(w->w, S("auto")) : js_number(CUE->pos); }

WEB_SET(VTTCue, position) {
    if (w->a[0].kind == WT_ENUM) {
        CUE->pos_auto = true;
        return JS_UNDEFINED;
    }
    if (!percent(w->a[0].d))
        return not_percent(w, w->a[0].d);
    CUE->pos_auto = false;
    CUE->pos      = w->a[0].d;
    return JS_UNDEFINED;
}

WEB_GET(VTTCue, size) { return js_number(CUE->size); }

WEB_SET(VTTCue, size) {
    if (!percent(w->a[0].d))
        return not_percent(w, w->a[0].d);
    CUE->size = w->a[0].d;
    return JS_UNDEFINED;
}

WEB_GET(VTTCue, text) { return web_str(w->w, CUE->text); }

WEB_SET(VTTCue, text) {
    set_str(&CUE->text, w->a[0].s);
    return JS_UNDEFINED;
}

WEB_GET(VTTCue, region) {
    JSValue r = CUE->region;
    return r ? r : JS_NULL;
}

WEB_SET(VTTCue, region) {
    CUE->region = js_is_object(w->a[0].v) ? w->a[0].v : 0;
    return JS_UNDEFINED;
}

typedef struct Region {
    WebObj o;
    Str id;
    f64 width, ax, ay, vx, vy;
    u32 lines;
    u8 scroll;
} Region;

/**
 * Finalizer of VTTRegion: free the id.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void region_free(JSRuntime* rt, void* p) { free((char*)((Region*)p)->id.p); }

WEB_CLASS(VTTRegion, .finalize = region_free);
#define REGION ((Region*)w->self)

/**
 * Set a new region to the default settings.
 * @param r (Region*)
 * @return (void)
 */
static void region_init(Region* r) {
    r->id    = own_str(S(""));
    r->width = 100;
    r->lines = 3;
    r->ay = r->vy = 100;
}

WEB_CTOR(VTTRegion) {
    Region* r = web_obj_new_ctor(w, sizeof *r);
    if (!r)
        return JS_EXCEPTION;
    region_init(r);
    return SELF(r);
}

WEB_GET(VTTRegion, id) { return web_str(w->w, REGION->id); }

WEB_SET(VTTRegion, id) {
    set_str(&REGION->id, w->a[0].s);
    return JS_UNDEFINED;
}

#define REGION_PCT(attr, field)                                                                    \
    WEB_GET(VTTRegion, attr) { return js_number(REGION->field); }                                  \
    WEB_SET(VTTRegion, attr) {                                                                     \
        if (!percent(w->a[0].d))                                                                   \
            return not_percent(w, w->a[0].d);                                                      \
        REGION->field = w->a[0].d;                                                                 \
        return JS_UNDEFINED;                                                                       \
    }

// clang-format off
REGION_PCT(width, width)
REGION_PCT(regionAnchorX, ax)
REGION_PCT(regionAnchorY, ay)
REGION_PCT(viewportAnchorX, vx)
REGION_PCT(viewportAnchorY, vy)
// clang-format on

WEB_GET(VTTRegion, lines) { return js_number(REGION->lines); }

WEB_SET(VTTRegion, lines) {
    REGION->lines = w->a[0].u;
    return JS_UNDEFINED;
}

WEB_GET(VTTRegion, scroll) { return web_str(w->w, REGION->scroll ? S("up") : S("")); }

WEB_SET(VTTRegion, scroll) {
    REGION->scroll = (u8)w->a[0].e;
    return JS_UNDEFINED;
}

typedef struct Vtt {
    Str s;
    size_t i;
} Vtt;

/**
 * Read the next line without its line break, borrowed from the file; false at the end.
 * @param v (Vtt*)
 * @param out (Str*)
 * @return (bool)
 */
static bool vtt_line(Vtt* v, Str* out) {
    if (v->i >= v->s.n)
        return false;
    size_t e = v->i;
    while (e < v->s.n && v->s.p[e] != '\n' && v->s.p[e] != '\r')
        e++;
    *out = str_sub(v->s, v->i, e);
    if (e < v->s.n)
        e += v->s.p[e] == '\r' && e + 1 < v->s.n && v->s.p[e + 1] == '\n' ? 2 : 1;
    v->i = e;
    return true;
}

/**
 * Read a run of digits: n is their number and v the value; false when there are none.
 * @param p (const char**)
 * @param end (const char*)
 * @param n (int*)
 * @param v (f64*)
 * @return (bool)
 */
static bool digits(const char** p, const char* end, int* n, f64* v) {
    *v = 0;
    for (*n = 0; *p < end && ch_digit(**p); (*p)++, (*n)++)
        *v = *v * 10 + (**p - '0');
    return *n > 0;
}

/**
 * "Collect a WebVTT timestamp" at *p in seconds; false when malformed, with *p moved anyway.
 * @param p (const char**)
 * @param end (const char*)
 * @param out (f64*)
 * @return (bool)
 */
static bool timestamp(const char** p, const char* end, f64* out) {
    f64 a, b, c = 0, ms;
    int n, na;
    bool hours = false;
    if (!digits(p, end, &na, &a))
        return false;
    if (na != 2 || a > 59)
        hours = true;
    if (*p >= end || *(*p)++ != ':' || !digits(p, end, &n, &b) || n != 2)
        return false;
    if (hours || (*p < end && **p == ':')) {
        if (*p >= end || *(*p)++ != ':' || !digits(p, end, &n, &c) || n != 2)
            return false;
    } else {
        c = b;
        b = a;
        a = 0;
    }
    if (*p >= end || *(*p)++ != '.' || !digits(p, end, &n, &ms) || n != 3 || b > 59 || c > 59)
        return false;
    *out = a * 3600 + b * 60 + c + ms / 1000;
    return true;
}

/**
 * Move *p past white space.
 * @param p (const char**)
 * @param end (const char*)
 * @return (void)
 */
static void skip_ws(const char** p, const char* end) {
    while (*p < end && ch_ws(**p))
        (*p)++;
}

/**
 * Parse "12.5%"; false unless well formed and from 0 to 100.
 * @param s (Str)
 * @param out (f64*)
 * @return (bool)
 */
static bool percentage(Str s, f64* out) {
    if (s.n < 2 || s.p[s.n - 1] != '%')
        return false;
    s.n--;
    int dots = 0;
    for (size_t i = 0; i < s.n; i++)
        if (s.p[i] == '.') {
            if (!i || i + 1 == s.n || dots++)
                return false;
        } else if (!ch_digit(s.p[i]))
            return false;
    return web_parse_double(s, out) && percent(*out);
}

/**
 * Return the index of s among n names, or -1.
 * @param s (Str)
 * @param names (const char* const*)
 * @param n (int)
 * @return (int)
 */
static int one_of(Str s, const char* const* names, int n) {
    for (int i = 0; i < n; i++)
        if (str_eq(s, str_c(names[i])))
            return i;
    return -1;
}

/**
 * Apply the `line` setting of a cue: a number or percentage, and perhaps an alignment.
 * @param c (Cue*)
 * @param at (Str) the part before the comma
 * @param align (Str) the part after it, p NULL without one
 * @return (void)
 */
static void line_setting(Cue* c, Str at, Str align) {
    bool pct = at.n && at.p[at.n - 1] == '%', num = false;
    f64 d;
    for (size_t i = 0; i < at.n - pct; i++) {
        if (ch_digit(at.p[i]))
            num = true;
        else if (!(at.p[i] == '-' && !i) && at.p[i] != '.')
            return;
    }
    if (!num || (pct ? !percentage(at, &d) : at.p[at.n - 1] == '.' || !web_parse_double(at, &d)))
        return;
    int e = align.p ? one_of(align, line_aligns, 3) : 0;
    if (e < 0)
        return;
    c->line       = d;
    c->line_auto  = false;
    c->snap       = !pct;
    c->line_align = (u8)e;
    c->region     = 0;
}

/**
 * Apply one setting k:v of a cue; an invalid one is ignored.
 * @param w (Web*)
 * @param c (Cue*)
 * @param k (Str)
 * @param v (Str)
 * @param regions (JSValue)
 * @return (void)
 */
static void setting(Web* w, Cue* c, Str k, Str v, JSValue regions) {
    ptrdiff_t comma = str_find_ch(v, ',');
    Str first       = comma < 0 ? v : str_sub(v, 0, (size_t)comma),
        rest        = comma < 0 ? (Str){0} : str_sub(v, (size_t)comma + 1, v.n);
    f64 d;
    int e;
    if (str_eq(k, S("region"))) {
        for (u32 i = (u32)js_length(w->cx, regions); i-- > 0;) {
            JSValue r = js_get_index(w->cx, regions, i);
            if (str_eq(((Region*)OP(r))->id, v)) {
                c->region = r;
                break;
            }
        }
    } else if (str_eq(k, S("vertical"))) {
        if ((e = one_of(v, verticals, 3)) > 0) {
            c->vertical = (u8)e;
            c->region   = 0;
        }
    } else if (str_eq(k, S("line")))
        line_setting(c, first, rest);
    else if (str_eq(k, S("position"))) {
        e = rest.p ? one_of(rest, pos_aligns, 3) : 3;
        if (e >= 0 && percentage(first, &d)) {
            c->pos       = d;
            c->pos_auto  = false;
            c->pos_align = (u8)e;
        }
    } else if (str_eq(k, S("size"))) {
        if (percentage(v, &d)) {
            c->size = d;
            if (d != 100)
                c->region = 0;
        }
    } else if (str_eq(k, S("align"))) {
        if ((e = one_of(v, aligns, 5)) >= 0)
            c->align = (u8)e;
    }
}

/**
 * Make a VTTRegion from the text of a REGION block; invalid settings are ignored.
 * @param w (Web*)
 * @param text (Str)
 * @return (JSValue)
 */
static JSValue vtt_region(Web* w, Str text) {
    Region* r    = web_obj_new(w, WI_VTTRegion, sizeof *r);
    JSValue self = SELF(r);
    region_init(r);
    for (size_t i = 0; i < text.n;) {
        while (i < text.n && ch_ws(text.p[i]))
            i++;
        size_t b = i;
        while (i < text.n && !ch_ws(text.p[i]))
            i++;
        Str tok     = str_sub(text, b, i);
        ptrdiff_t c = str_find_ch(tok, ':');
        if (c <= 0 || (size_t)c + 1 == tok.n)
            continue;
        Str k = str_sub(tok, 0, (size_t)c), v = str_sub(tok, (size_t)c + 1, tok.n);
        ptrdiff_t m = str_find_ch(v, ',');
        f64 x, y;
        i64 n;
        if (str_eq(k, S("id")))
            set_str(&r->id, v);
        else if (str_eq(k, S("width"))) {
            if (percentage(v, &x))
                r->width = x;
        } else if (str_eq(k, S("lines"))) {
            if (ch_digit(v.p[0]) && web_parse_long(v, &n))
                r->lines = (u32)MIN(n, INT32_MAX);
        } else if (str_eq(k, S("scroll"))) {
            if (str_eq(v, S("up")))
                r->scroll = 1;
        } else if (m > 0 && percentage(str_sub(v, 0, (size_t)m), &x) &&
                   percentage(str_sub(v, (size_t)m + 1, v.n), &y)) {
            if (str_eq(k, S("regionanchor"))) {
                r->ax = x;
                r->ay = y;
            } else if (str_eq(k, S("viewportanchor"))) {
                r->vx = x;
                r->vy = y;
            }
        }
    }
    return self;
}

/**
 * Replace every U+0000 by U+FFFD.
 * @param s (Buf*)
 * @return (void)
 */
static void replace_nul(Buf* s) {
    if (!s->n || !memchr(s->p, 0, s->n))
        return;
    Buf b = {0};
    for (size_t k = 0; k < s->n; k++)
        if (s->p[k])
            buf_putc(&b, s->p[k]);
        else
            buf_puts(&b, S("\xEF\xBF\xBD"));
    buf_free(s);
    *s = b;
}

/**
 * Read a block without timings: a region joins the list, STYLE and comments are skipped.
 * @param w (Web*)
 * @param v (Vtt*)
 * @param l (Str) its first line
 * @param cues (bool) a cue came before, after which there are no more regions
 * @param regions (JSValue)
 * @return (void)
 */
static void vtt_definition(Web* w, Vtt* v, Str l, bool cues, JSValue regions) {
    bool region = !cues && str_starts(l, S("REGION")) && str_trim(l).n == 6;
    Buf text    = {0};
    size_t back;
    while ((back = v->i, vtt_line(v, &l)) && l.n) {
        if (str_find(l, S("-->")) >= 0) {
            v->i   = back;
            region = false;
            break;
        }
        buf_puts(&text, l);
        buf_putc(&text, '\n');
    }
    if (region)
        js_array_push(w->cx, regions, vtt_region(w, text.n ? buf_str(&text) : S("")));
    buf_free(&text);
}

/**
 * "Collect WebVTT cue timings" from a line, and the settings after them; false when malformed.
 * @param l (Str)
 * @param from (f64*) seconds
 * @param to (f64*) seconds
 * @param settings (Str*) borrowed from l
 * @return (bool)
 */
static bool vtt_timings(Str l, f64* from, f64* to, Str* settings) {
    const char *p = l.p, *end = l.p + l.n;
    skip_ws(&p, end);
    if (!timestamp(&p, end, from))
        return false;
    skip_ws(&p, end);
    if (end - p < 3 || memcmp(p, "-->", 3))
        return false;
    p += 3;
    skip_ws(&p, end);
    if (!timestamp(&p, end, to))
        return false;
    *settings = str_n(p, (size_t)(end - p));
    return true;
}

/**
 * Read the text of a cue up to a blank line or the timings of the next cue.
 * @param v (Vtt*)
 * @param text (Buf*) replaced
 * @return (void)
 */
static void vtt_cue_text(Vtt* v, Buf* text) {
    Str l;
    size_t back;
    text->n = 0;
    while ((back = v->i, vtt_line(v, &l)) && l.n) {
        if (str_find(l, S("-->")) >= 0) {
            v->i = back;
            break;
        }
        if (text->n)
            buf_putc(text, '\n');
        buf_puts(text, l);
    }
}

/**
 * Apply the settings of a cue, name:value pairs between white space.
 * @param w (Web*)
 * @param c (Cue*)
 * @param s (Str)
 * @param regions (JSValue)
 * @return (void)
 */
static void vtt_settings(Web* w, Cue* c, Str s, JSValue regions) {
    for (size_t i = 0; i < s.n;) {
        while (i < s.n && ch_ws(s.p[i]))
            i++;
        size_t from = i;
        while (i < s.n && !ch_ws(s.p[i]))
            i++;
        Str tok     = str_sub(s, from, i);
        ptrdiff_t m = str_find_ch(tok, ':');
        if (m > 0 && (size_t)m + 1 < tok.n)
            setting(w, c, str_sub(tok, 0, (size_t)m), str_sub(tok, (size_t)m + 1, tok.n), regions);
    }
}

/**
 * Appends the cues of a file to the track's list. false: not WebVTT.
 * @param w (Web*)
 * @param t (Track*)
 * @param raw (Str)
 * @return (bool)
 */
static bool vtt_parse(Web* w, Track* t, Str raw) {
    Buf clean = {0}, text = {0};
    web_decode_utf8(raw, &clean);
    replace_nul(&clean);
    Vtt v = {.s = buf_str(&clean)};
    Str l;
    bool ok = vtt_line(&v, &l) && str_starts(l, S("WEBVTT")) &&
              (l.n == 6 || l.p[6] == ' ' || l.p[6] == '\t');
    JSValue regions = js_array(w->cx, NULL, 0);
    bool header = true, cues = false;
    u32 order = 0;
    while (ok && vtt_line(&v, &l)) {
        if (header) {
            header = l.n && str_find(l, S("-->")) < 0;
            if (header)
                continue;
        }
        if (!l.n)
            continue;
        Str id = {0}, timing = l;
        if (str_find(l, S("-->")) < 0) {
            size_t back = v.i;
            if (!vtt_line(&v, &timing) || str_find(timing, S("-->")) < 0) {
                v.i = back;
                vtt_definition(w, &v, l, cues, regions);
                continue;
            }
            id = l;
        }
        f64 from = 0, to = 0;
        Str settings = {0};
        bool good    = vtt_timings(timing, &from, &to, &settings);
        vtt_cue_text(&v, &text);
        cues = true;
        if (!good)
            continue;
        Cue* c       = web_obj_new(w, WI_VTTCue, sizeof *c);
        JSValue self = SELF(c);
        cue_init(c, from, to, text.n ? buf_str(&text) : S(""));
        c->order = order++;
        if (id.n)
            set_str(&c->id, id);
        vtt_settings(w, c, settings, regions);
        c->track = SELF(t);
        cues_insert(w, t->cues, self);
    }
    buf_free(&text);
    buf_free(&clean);
    return ok;
}

/**
 * Decode the character reference at s.p[*i], an '&', and move *i past it; else copy the '&'.
 * @param s (Str)
 * @param i (size_t*)
 * @param out (Buf*)
 * @return (void)
 */
static void entity(Str s, size_t* i, Buf* out) {
    static const struct {
        const char* n;
        const char* v;
    } t[] = {{"&amp;", "&"},           {"&lt;", "<"},          {"&gt;", ">"},
             {"&quot;", "\""},         {"&nbsp;", "\xC2\xA0"}, {"&lrm;", "\xE2\x80\x8E"},
             {"&rlm;", "\xE2\x80\x8F"}};

    Str rest = str_sub(s, *i, s.n);
    for (size_t k = 0; k < ARRAY_LEN(t); k++)
        if (str_starts(rest, str_c(t[k].n))) {
            buf_puts(out, str_c(t[k].v));
            *i += strlen(t[k].n);
            return;
        }
    if (rest.n > 3 && rest.p[1] == '#') {
        bool hex = rest.p[2] == 'x' || rest.p[2] == 'X';
        size_t k = hex ? 3 : 2, from = k;
        u32 cp = 0;
        for (; k < rest.n && (hex ? ch_hex(rest.p[k]) >= 0 : ch_digit(rest.p[k])); k++)
            if (cp < 0x200000)
                cp = cp * (hex ? 16 : 10) + (u32)ch_hex(rest.p[k]);
        if (k > from) {
            buf_put_cp(out, !cp || cp > 0x10FFFF || (cp >= 0xD800 && cp < 0xE000) ? CP_BAD : cp);
            *i += k + (k < rest.n && rest.p[k] == ';');
            return;
        }
    }
    buf_putc(out, '&');
    (*i)++;
}

/**
 * Append the text in b to node at, if there is any, and empty b.
 * @param d (Document*)
 * @param at (Node*)
 * @param b (Buf*)
 * @return (void)
 */
static void flush_text(Document* d, Node* at, Buf* b) {
    if (b->n) {
        node_append(at, text_new(d, buf_str(b)));
        b->n = 0;
    }
}

typedef struct CueTree {
    Document* d;
    Node* at;
    Str open[64];
    int n;
    Buf text;
} CueTree;

/**
 * Handle an end tag: it closes the innermost element, or an <rt> together with its <ruby>.
 * @param t (CueTree*)
 * @param name (Str)
 * @return (void)
 */
static void tree_end_tag(CueTree* t, Str name) {
    int close = 0;
    if (t->n && str_eq(t->open[t->n - 1], name))
        close = 1;
    else if (t->n > 1 && str_eq(t->open[t->n - 1], S("rt")) && str_eq(name, S("ruby")))
        close = 2;
    if (close)
        flush_text(t->d, t->at, &t->text);
    for (; close; close--, t->n--)
        t->at = t->at->parent;
}

/**
 * Append a <?timestamp?> for a timestamp tag; an invalid one is dropped.
 * @param t (CueTree*)
 * @param tag (Str)
 * @return (void)
 */
static void tree_timestamp(CueTree* t, Str tag) {
    const char* p = tag.p;
    f64 v;
    if (!timestamp(&p, tag.p + tag.n, &v) || p != tag.p + tag.n)
        return;
    char z[48];
    u64 ms = (u64)llround(v * 1000);
    snprintf(z, sizeof z, "%02llu:%02llu:%02llu.%03llu", (unsigned long long)(ms / 3600000),
             (unsigned long long)(ms / 60000 % 60), (unsigned long long)(ms / 1000 % 60),
             (unsigned long long)(ms % 1000));
    flush_text(t->d, t->at, &t->text);
    node_append(t->at, pi_new(t->d, S("timestamp"), str_c(z)));
}

/**
 * Handle a start tag "name.class.class annotation": append its element; unknown ones are dropped.
 * @param t (CueTree*)
 * @param tag (Str)
 * @return (void)
 */
static void tree_start_tag(CueTree* t, Str tag) {
    static const struct {
        const char *n, *as;
    } known[] = {{"c", "span"},    {"i", "i"},   {"b", "b"},    {"u", "u"},
                 {"ruby", "ruby"}, {"rt", "rt"}, {"v", "span"}, {"lang", "span"}};

    size_t k = 0, which = 0;
    while (k < tag.n && tag.p[k] != '.' && !ch_ws(tag.p[k]))
        k++;
    Str name = str_sub(tag, 0, k), cls = {tag.p + k, 0};
    while (k < tag.n && !ch_ws(tag.p[k]))
        k++;
    cls.n    = (size_t)(tag.p + k - cls.p);
    Str note = str_trim(str_sub(tag, k, tag.n));
    while (which < ARRAY_LEN(known) && !str_eq(name, str_c(known[which].n)))
        which++;
    if (which == ARRAY_LEN(known) || t->n == ARRAY_LEN(t->open) ||
        (str_eq(name, S("rt")) && !(t->n && str_eq(t->open[t->n - 1], S("ruby")))))
        return;
    flush_text(t->d, t->at, &t->text);
    Element* x = el_new(t->d, NS_HTML, atom(str_c(known[which].as)));
    Buf c      = {0};
    for (size_t q = 0; q < cls.n; q++)
        if (cls.p[q] != '.')
            buf_putc(&c, cls.p[q]);
        else if (c.n && c.p[c.n - 1] != ' ')
            buf_putc(&c, ' ');
    if (c.n)
        el_set(x, A_class, str_trim(buf_str(&c)));
    c.n = 0;
    for (size_t q = 0; q < note.n;)
        if (note.p[q] == '&')
            entity(note, &q, &c);
        else
            buf_putc(&c, note.p[q++]);
    if (name.p[0] == 'v')
        el_set(x, A_title, c.n ? buf_str(&c) : S(""));
    else if (str_eq(name, S("lang")))
        el_set(x, A_lang, c.n ? buf_str(&c) : S(""));
    buf_free(&c);
    node_append(t->at, &x->n);
    t->at           = &x->n;
    t->open[t->n++] = name;
}

WEB_OP(VTTCue, getCueAsHTML) {
    Str s        = CUE->text;
    Node* root   = fragment_new(w->w->doc);
    JSValue self = web_wrap_node(w->w, root);
    CueTree t    = {.d = w->w->doc, .at = root};
    for (size_t i = 0; i < s.n;) {
        if (s.p[i] == '&') {
            entity(s, &i, &t.text);
            continue;
        }
        if (s.p[i] != '<') {
            buf_putc(&t.text, s.p[i++]);
            continue;
        }
        size_t e = i + 1;
        while (e < s.n && s.p[e] != '>')
            e++;
        Str tag = str_sub(s, i + 1, e);
        i       = MIN(e + 1, s.n);
        if (tag.n && tag.p[0] == '/')
            tree_end_tag(&t, str_sub(tag, 1, tag.n));
        else if (tag.n && ch_digit(tag.p[0]))
            tree_timestamp(&t, tag);
        else
            tree_start_tag(&t, tag);
    }
    flush_text(t.d, t.at, &t.text);
    buf_free(&t.text);
    return self;
}

/**
 * Tracer of TextTrack: listeners, cue lists, <track> and media element.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void track_trace(JSTracer* t, void* p) {
    Track* x = p;
    web_listeners_trace(t, &x->t.ls);
    js_trace(t, x->cues);
    js_trace(t, x->active);
    js_trace(t, x->el);
    js_trace(t, x->media);
}

/**
 * Finalizer of TextTrack: free listeners, strings and the file read so far.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void track_free(JSRuntime* rt, void* p) {
    Track* x = p;
    web_listeners_free(&x->t.ls);
    free((char*)x->kind.p);
    free((char*)x->label.p);
    free((char*)x->lang.p);
    free((char*)x->id.p);
    free((char*)x->url.p);
    buf_free(&x->body);
}

WEB_CLASS(TextTrack, .trace = track_trace, .finalize = track_free);

/**
 * Make a TextTrack with empty strings and cue lists, in mode "disabled".
 * @param w (Web*)
 * @return (Track*)
 */
static Track* track_new(Web* w) {
    Track* t     = web_obj_new(w, WI_TextTrack, sizeof *t);
    JSValue self = SELF(t);
    t->kind      = own_str(S(""));
    t->label     = own_str(S(""));
    t->lang      = own_str(S(""));
    t->id        = own_str(S(""));
    t->url       = own_str(S(""));
    JSValue c    = cues_new(w);
    t->cues      = c;
    c            = cues_new(w);
    t->active    = c;
    HOLD(self);
    return t;
}

static const char track_key, list_key;

/**
 * Return the TextTrack of a <track>, made on first use.
 * @param w (Web*)
 * @param e (Element*)
 * @return (Track*)
 */
static Track* track_of(Web* w, Element* e) {
    JSValue* slot = web_same(w, e, WI_Element, &track_key);
    if (*slot)
        return OP(*slot);
    Track* t                                = track_new(w);
    JSValue v                               = SELF(t);
    t->el                                   = web_wrap_node(w, &e->n);
    *web_same(w, e, WI_Element, &track_key) = v;
    return t;
}

/**
 * Return the media element a track belongs to, or NULL.
 * @param t (Track*)
 * @return (Element*)
 */
static Element* media_of(Track* t) {
    Node* p = web_unwrap_node(t->el ? t->el : t->media);
    p       = p && t->el ? p->parent : p;
    return p && (el_is(p, T_video) || el_is(p, T_audio)) ? (Element*)p : NULL;
}

typedef struct List {
    WebTarget t;
    JSValue media, added;
    bool change, picking;
} List;

/**
 * Tracer of TextTrackList: listeners, media element and added tracks.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void list_trace(JSTracer* t, void* p) {
    List* l = p;
    web_listeners_trace(t, &l->t.ls);
    js_trace(t, l->media);
    js_trace(t, l->added);
}

/**
 * Finalizer of the track lists: free their listeners.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void list_free(JSRuntime* rt, void* p) { web_listeners_free(&((WebTarget*)p)->ls); }

/**
 * Return <track> child *i of m, or NULL with *i reduced by the number of them.
 * @param m (const Node*) NULL: gone with its document
 * @param i (u32*)
 * @return (Element*)
 */
static Element* nth_track(const Node* m, u32* i) {
    for (Node* n = m ? m->first : NULL; n; n = n->next)
        if (el_is(n, T_track) && !(*i)--)
            return (Element*)n;
    return NULL;
}

/**
 * Return the number of text tracks: <track> children and those of addTextTrack().
 * @param w (Web*)
 * @param p (void*)
 * @return (u32)
 */
static u32 list_n(Web* w, void* p) {
    List* l = p;
    u32 n   = l->added ? (u32)js_length(w->cx, l->added) : 0;
    if (l->media)
        for (Node *m = web_unwrap_node(l->media), *c = m ? m->first : NULL; c; c = c->next)
            n += el_is(c, T_track);
    return n;
}

/**
 * Return text track i, <track> children first, or JS_EMPTY.
 * @param w (Web*)
 * @param p (void*)
 * @param i (u32)
 * @return (JSValue)
 */
static JSValue list_item(Web* w, void* p, u32 i) {
    List* l = p;
    if (!l->media)
        return JS_EMPTY;
    Element* e = nth_track(web_unwrap_node(l->media), &i);
    if (e)
        return SELF(track_of(w, e));
    i++;
    return l->added && i - 1 < (u32)js_length(w->cx, l->added)
               ? js_get_index(w->cx, l->added, i - 1)
               : JS_EMPTY;
}

static const WebLegacy tracks_legacy = {.length = list_n, .item = list_item};
WEB_CLASS(TextTrackList, .trace = list_trace, .finalize = list_free, .legacy = &tracks_legacy);

WEB_GET(TextTrackList, length) { return js_number(list_n(w->w, w->self)); }

/**
 * Return an attribute of the track's <track>, or own when script made the track.
 * @param t (Track*)
 * @param attr (Atom)
 * @param own (Str)
 * @return (Str)
 */
static Str from_el(Track* t, Atom attr, Str own) {
    const Element* e = t->el ? (Element*)web_unwrap_node(t->el) : NULL;
    return e ? el_get(e, attr) : own;
}

/**
 * Return the id of a track, taken from its <track> if it has one.
 * @param t (Track*)
 * @return (Str)
 */
static Str track_id(Track* t) { return from_el(t, A_id, t->id); }

WEB_OP(TextTrackList, getTrackById) {
    if (w->a[0].s.n)
        for (u32 i = 0, n = list_n(w->w, w->self); i < n; i++) {
            JSValue v = list_item(w->w, w->self, i);
            if (v != JS_EMPTY && str_eq(track_id(OP(v)), w->a[0].s))
                return v;
        }
    return JS_NULL;
}

/**
 * Return the TextTrackList of a media element, the same object each time.
 * @param w (Web*)
 * @param media (Element*)
 * @return (JSValue)
 */
static JSValue list_js(Web* w, Element* media) {
    JSValue* slot = web_same(w, media, WI_Element, &list_key);
    if (*slot)
        return *slot;
    List* l                                    = web_obj_new(w, WI_TextTrackList, sizeof *l);
    JSValue v                                  = SELF(l);
    l->media                                   = web_wrap_node(w, &media->n);
    *web_same(w, media, WI_Element, &list_key) = v;
    return v;
}

WEB_GET(HTMLMediaElement, textTracks) { return list_js(w->w, ELEM); }

/**
 * Append the text of a cue without its tags, each line on its own.
 * @param text (Str)
 * @param each (void (*)(void* ud, Str line))
 * @param ud (void*)
 * @return (void)
 */
static void cue_lines(Str text, void (*each)(void* ud, Str line), void* ud) {
    static const struct {
        const char *name, *is;
    } marks[] = {{"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"},   {"&nbsp;", " "},
                 {"&lrm;", ""},  {"&rlm;", ""}, {"&quot;", "\""}};

    Buf b = {0};
    for (size_t i = 0; i <= text.n; i++) {
        if (i == text.n || text.p[i] == '\n') {
            if (str_trim(buf_str(&b)).n)
                each(ud, str_trim(buf_str(&b)));
            b.n = 0;
            continue;
        }
        if (text.p[i] == '<') {
            while (i + 1 < text.n && text.p[i] != '>')
                i++;
            continue;
        }
        size_t k = text.p[i] == '&' ? 0 : ARRAY_LEN(marks);
        while (k < ARRAY_LEN(marks) && !str_starts(str_sub(text, i, text.n), str_c(marks[k].name)))
            k++;
        if (k < ARRAY_LEN(marks)) {
            buf_puts(&b, str_c(marks[k].is));
            i += strlen(marks[k].name) - 1;
        } else
            buf_putc(&b, text.p[i]);
    }
    buf_free(&b);
}

/**
 * Tell whether a track is one that says what is spoken; a kind that nobody knows is not.
 * @param t (Track*)
 * @return (bool)
 */
static bool is_captions(Track* t) {
    const Str kind = from_el(t, ATOM("kind"), t->kind);
    return !kind.p || str_ieq(kind, S("subtitles")) || str_ieq(kind, S("captions"));
}

/**
 * Give out the lines of the captions that are to be seen now.
 * @param e (Element*) video
 * @param each (void (*)(void* ud, Str line))
 * @param ud (void*)
 * @return (void)
 */
void web_av_captions(Element* e, void (*each)(void* ud, Str line), void* ud) {
    Web* w          = web_of_node(&e->n);
    JSValue* slot   = web_same(w, e, WI_Element, &list_key);
    const JSValue l = *slot;
    for (u32 i = 0, n = l ? list_n(w, OP(l)) : 0; i < n; i++) {
        Track* t = OP(list_item(w, OP(l), i));
        if (t->mode != MODE_SHOWING || !t->active || !is_captions(t))
            continue;
        for (u32 k = 0, m = cues_n(w, OP(t->active)); k < m; k++)
            cue_lines(((Cue*)OP(cues_item(w, OP(t->active), k)))->text, each, ud);
    }
}

/**
 * Work out which cues of a track are active, with the events; false when none has changed.
 * @param w (Web*)
 * @param t (Track*)
 * @param now (f64) position of playback
 * @return (bool)
 */
static bool track_tick(Web* w, Track* t, f64 now) {
    bool any = false;
    if (!t->cues)
        return false;
    const u32 n = cues_n(w, OP(t->cues));
    for (u32 i = 0; i < n; i++) {
        Cue* c        = OP(cues_item(w, OP(t->cues), i));
        const bool on = c->start <= now && now < c->end;
        if (on == c->on)
            continue;
        c->on = on;
        any   = true;
        web_post_task(w, av_tell, SELF(c), (void*)(uintptr_t)(on ? "enter" : "exit"), 0);
    }
    if (!any)
        return false;
    if (!t->active) {
        JSValue l = cues_new(w);
        t->active = l;
    }
    Cues* active = OP(t->active);
    JSValue list = js_array(w->cx, NULL, 0);
    active->list = list;
    for (u32 i = 0; i < n; i++) {
        JSValue v = cues_item(w, OP(t->cues), i);
        if (((Cue*)OP(v))->on)
            js_array_push(w->cx, list, v);
    }
    web_post_task(w, av_tell, SELF(t), (void*)(uintptr_t)"cuechange", 0);
    if (t->el)
        web_post_task(w, av_tell, t->el, (void*)(uintptr_t)"cuechange", 0);
    return true;
}

/**
 * Bring the cues of an element up to its position.
 * @param w (Web*)
 * @param e (Element*)
 * @param t (f64)
 * @return (void)
 */
void av_tracks_tick(Web* w, Element* e, f64 t) {
    const JSValue l = *web_same(w, e, WI_Element, &list_key);
    bool any        = false;
    for (u32 i = 0, n = l ? list_n(w, OP(l)) : 0; i < n; i++) {
        Track* k = OP(list_item(w, OP(l), i));
        if (k->mode != MODE_OFF)
            any |= track_tick(w, k, t);
    }
    if (any && w->page)
        page_canvas_changed(w->page, e);
}

typedef struct Empty {
    WebTarget t;
} Empty;

/**
 * Length of an audio or video track list: always 0.
 * @param w (Web*)
 * @param p (void*)
 * @return (u32)
 */
static u32 none_n(Web* w, void* p) { return 0; }

/**
 * Indexed getter of an audio or video track list: always JS_EMPTY.
 * @param w (Web*)
 * @param p (void*)
 * @param i (u32)
 * @return (JSValue)
 */
static JSValue none_item(Web* w, void* p, u32 i) { return JS_EMPTY; }

static const WebLegacy none_legacy = {.length = none_n, .item = none_item};

/**
 * Tracer of audio and video track lists: listeners.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void none_trace(JSTracer* t, void* p) { web_listeners_trace(t, &((WebTarget*)p)->ls); }

WEB_CLASS(AudioTrackList, .trace = none_trace, .finalize = list_free, .legacy = &none_legacy);
WEB_CLASS(VideoTrackList, .trace = none_trace, .finalize = list_free, .legacy = &none_legacy);

WEB_GET(AudioTrackList, length) { return js_int(0); }

WEB_GET(VideoTrackList, length) { return js_int(0); }

WEB_GET(VideoTrackList, selectedIndex) { return js_int(-1); }

WEB_OP(AudioTrackList, getTrackById) { return JS_NULL; }

WEB_OP(VideoTrackList, getTrackById) { return JS_NULL; }

/**
 * Return the audio or video track list of e, the same object each time.
 * @param w (Web*)
 * @param e (Element*)
 * @param id (WebIfaceId)
 * @return (JSValue)
 */
static JSValue none_js(Web* w, Element* e, WebIfaceId id) {
    const void* key = &web_ifaces[id];
    JSValue* slot   = web_same(w, e, WI_Element, key);
    if (*slot)
        return *slot;
    JSValue v                               = SELF(web_obj_new(w, id, sizeof(Empty)));
    return *web_same(w, e, WI_Element, key) = v;
}

WEB_GET(HTMLMediaElement, audioTracks) { return none_js(w->w, ELEM, WI_AudioTrackList); }

WEB_GET(HTMLMediaElement, videoTracks) { return none_js(w->w, ELEM, WI_VideoTrackList); }

/**
 * Task: fire the TrackEvent named by ud; data is [list, track].
 * @param w (Web*)
 * @param data (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void track_event(Web* w, JSValue data, void* ud) {
    WebEvent* ev = web_event_new(w, WI_TrackEvent, str_c(ud), (EventInit){0});
    web_event_set(ev, "track", js_get_index(w->cx, data, 1));
    web_dispatch(w, js_get_index(w->cx, data, 0), ev);
}

/**
 * Queue a TrackEvent, addtrack or removetrack, at the track list of media.
 * @param w (Web*)
 * @param media (Element*)
 * @param track (JSValue)
 * @param type (const char*)
 * @return (void)
 */
static void tell_list(Web* w, Element* media, JSValue track, const char* type) {
    JSValue a[2] = {list_js(w, media), track};
    web_post_task(w, track_event, js_array(w->cx, a, 2), (void*)(uintptr_t)type, 0);
}

/**
 * Task: fire `change` at a track list, after which a new change queues again.
 * @param w (Web*)
 * @param list (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void change_task(Web* w, JSValue list, void* ud) {
    ((List*)OP(list))->change = false;
    web_fire(w, list, S("change"), (EventInit){0});
}

/**
 * Take the finished request of a track off the window's list.
 * @param t (Track*)
 * @return (void)
 */
static void op_done(Track* t) {
    t->r = NULL;
    if (t->loading) {
        t->loading = false;
        web_op_remove(&t->op);
    }
}

/**
 * Cancel the request of a track because its window goes away.
 * @param op (WebOp*)
 * @return (void)
 */
static void track_kill(WebOp* op) {
    Track* t = (Track*)((char*)op - offsetof(Track, op));
    if (t->r)
        web_fetch_cancel(op->w, t->r);
    t->r       = NULL;
    t->loading = false;
    t->gen++;
}

/**
 * Cancel the request of a track, if one is running.
 * @param t (Track*)
 * @return (void)
 */
static void stop(Track* t) {
    NetRequest* r = t->r;
    Web* w        = t->op.w;
    bool on       = t->loading;
    op_done(t);
    t->gen++;
    if (on && r)
        web_fetch_cancel(w, r);
}

/**
 * Note a status that is no success, so that the track fails.
 * @param ud (void*)
 * @param n (const NetResponse*)
 * @return (void)
 */
static void on_headers(void* ud, const NetResponse* n) {
    Track* t = ud;
    if (n->status && (n->status < 200 || n->status > 299))
        t->bad = true;
}

/**
 * Collect the file; what goes past 64 MB is dropped.
 * @param ud (void*)
 * @param s (Str)
 * @return (void)
 */
static void on_data(void* ud, Str s) {
    Track* t = ud;
    if (t->body.n + s.n <= 64u << 20)
        buf_puts(&t->body, s);
}

/**
 * Set the final ready state of a track and fire load or error at its <track>.
 * @param w (Web*)
 * @param t (Track*)
 * @param ok (bool)
 * @return (void)
 */
static void settle(Web* w, Track* t, bool ok) {
    JSValue self = SELF(t);
    t->ready     = ok ? READY_LOADED : READY_ERROR;
    web_fire(w, t->el, ok ? S("load") : S("error"), (EventInit){0});
    HOLD(self);
}

/**
 * Parse the loaded file into cues and settle the track.
 * @param ud (void*)
 * @param err (const char*)
 * @return (void)
 */
static void on_done(void* ud, const char* err) {
    Track* t     = ud;
    Web* w       = t->op.w;
    JSValue self = SELF(t);
    op_done(t);
    web_enter(w);
    bool ok = !err && !t->bad && vtt_parse(w, t, t->body.n ? buf_str(&t->body) : S(""));
    buf_free(&t->body);
    settle(w, t, ok);
    web_leave(w);
    HOLD(self);
}

/**
 * Task: "start the track processing model", unless this URL was loaded or tried before.
 * @param w (Web*)
 * @param v (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void load_task(Web* w, JSValue v, void* ud) {
    Track* t   = OP(v);
    t->queued  = false;
    Element *e = (Element*)web_unwrap_node(t->el), *m = media_of(t);
    if (!m || t->mode == MODE_OFF)
        return;
    Buf u = {0};
    if (el_get(e, A_src).n)
        web_resolve_url(e->n.doc, el_get(e, A_src), &u);
    Str url = u.n ? buf_str(&u) : S("");
    if ((t->ready == READY_LOADED || t->ready == READY_LOADING || t->ready == READY_ERROR) &&
        str_eq(url, t->url)) {
        buf_free(&u);
        return;
    }
    stop(t);
    set_str(&t->url, url);
    t->ready = READY_LOADING;
    t->bad   = false;
    buf_free(&t->body);
    if (!url.n) {
        buf_free(&u);
        settle(w, t, false);
        return;
    }
    Str cors        = el_get(m, A_crossorigin);
    NetFetch f      = {.method = S("GET"),
                       .url    = url,
                       .dest   = S("track"),
                       .mode   = cors.p ? MODE_CORS : MODE_SAME_ORIGIN,
                       .cred   = cors.p && !str_ieq(cors, S("use-credentials")) ? CRED_SAME_ORIGIN
                                                                                : CRED_INCLUDE};
    NetCallbacks cb = {.ud = t, .headers = on_headers, .data = on_data, .done = on_done};
    t->loading      = true;
    web_op_add(w, &t->op, v, track_kill);
    t->r = web_fetch(w, &f, &cb);
    if (!t->r && t->loading) {
        op_done(t);
        settle(w, t, false);
    }
    buf_free(&u);
}

/**
 * Queue loading of a track that is in use, has a <track> and a media element.
 * @param w (Web*)
 * @param t (Track*)
 * @return (void)
 */
static void load_soon(Web* w, Track* t) {
    if (!t->el || t->queued || t->mode == MODE_OFF || !media_of(t))
        return;
    t->queued = true;
    web_post_task(w, load_task, SELF(t), NULL, 0);
}

/**
 * Set the mode of a track: loads its file when needed and queues a change event.
 * @param w (Web*)
 * @param t (Track*)
 * @param mode (int)
 * @return (void)
 */
static void set_mode(Web* w, Track* t, int mode) {
    if (t->mode == mode)
        return;
    t->mode   = (u8)mode;
    t->chosen = true;
    load_soon(w, t);
    Element* m = media_of(t);
    if (!m)
        return;
    JSValue l = list_js(w, m);
    if (((List*)OP(l))->change)
        return;
    ((List*)OP(l))->change = true;
    web_post_task(w, change_task, l, NULL, 0);
}

/**
 * Tell whether a video has captions: 0 none, 1 they are off, 2 they are shown. flip changes that.
 * @param w (Web*)
 * @param e (Element*)
 * @param flip (bool)
 * @return (int)
 */
int av_captions(Web* w, Element* e, bool flip) {
    const JSValue l = *web_same(w, e, WI_Element, &list_key);
    Track* first    = NULL;
    bool shown      = false;
    for (u32 i = 0, n = l ? list_n(w, OP(l)) : 0; i < n; i++) {
        Track* t = OP(list_item(w, OP(l), i));
        if (!is_captions(t))
            continue;
        first = first ? first : t;
        if (t->mode != MODE_SHOWING)
            continue;
        shown = true;
        if (flip)
            set_mode(w, t, MODE_OFF);
    }
    if (flip && first && !shown)
        set_mode(w, first, MODE_SHOWING);
    return first ? 1 + (shown != flip) : 0;
}

/**
 * "Honor user preferences for automatic text track selection", for a user without any: `default`
 * counts.
 * @param w (Web*)
 * @param list (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void pick_task(Web* w, JSValue list, void* ud) {
    List* l      = OP(list);
    l->picking   = false;
    bool showing = false;
    for (int round = 0; round < 2; round++)
        for (Node *m = web_unwrap_node(l->media), *n = m ? m->first : NULL; n; n = n->next)
            if (el_is(n, T_track)) {
                Track* t = track_of(w, (Element*)n);
                Str kind = el_get((Element*)n, ATOM("kind"));
                bool meta =
                    str_ieq(kind, S("metadata")) ||
                    (kind.p && !str_ieq(kind, S("subtitles")) && !str_ieq(kind, S("captions")) &&
                     !str_ieq(kind, S("descriptions")) && !str_ieq(kind, S("chapters")));
                if (!round) {
                    showing |= t->mode == MODE_SHOWING && !meta;
                    continue;
                }
                if (t->chosen || t->mode != MODE_OFF || !el_has((Element*)n, ATOM("default")))
                    continue;
                if (meta)
                    set_mode(w, t, MODE_HIDDEN);
                else if (!showing) {
                    showing = true;
                    set_mode(w, t, MODE_SHOWING);
                }
                t->chosen = true;
            }
}

/**
 * Announce a new <track> to its media element, choose default tracks and load it.
 * @param w (Web*)
 * @param e (Element*)
 * @return (void)
 */
void web_track_inserted(Web* w, Element* e) {
    Track* t   = track_of(w, e);
    Element* m = media_of(t);
    if (!m)
        return;
    tell_list(w, m, SELF(t), "addtrack");
    JSValue l = list_js(w, m);
    if (!((List*)OP(l))->picking) {
        ((List*)OP(l))->picking = true;
        web_post_task(w, pick_task, l, NULL, 0);
    }
    load_soon(w, t);
}

/**
 * Queue removetrack at the media element that a <track> was taken from.
 * @param w (Web*)
 * @param e (Element*)
 * @param parent (Node*)
 * @return (void)
 */
void web_track_removed(Web* w, Element* e, Node* parent) {
    if (el_is(parent, T_video) || el_is(parent, T_audio))
        tell_list(w, (Element*)parent, SELF(track_of(w, e)), "removetrack");
}

/**
 * Drop the cues of a <track> and load its new src.
 * @param w (Web*)
 * @param e (Element*)
 * @return (void)
 */
void web_track_src_changed(Web* w, Element* e) {
    Track* t = track_of(w, e);
    stop(t);
    JSValue self = SELF(t), c = cues_new(w);
    t->cues = c;
    set_str(&t->url, S(""));
    t->ready = READY_NONE;
    load_soon(w, t);
    HOLD(self);
}

WEB_GET(HTMLTrackElement, readyState) { return js_int(track_of(w->w, ELEM)->ready); }

WEB_GET(HTMLTrackElement, track) { return SELF(track_of(w->w, ELEM)); }

WEB_OP(HTMLMediaElement, addTextTrack) {
    Track* t  = track_new(w->w);
    JSValue v = SELF(t);
    set_str(&t->kind, str_c(kind_names[w->a[0].e]));
    set_str(&t->label, w->a[1].s);
    set_str(&t->lang, w->a[2].s);
    t->mode    = MODE_HIDDEN;
    t->ready   = READY_LOADED;
    t->media   = web_wrap_node(w->w, NODE);
    JSValue lv = list_js(w->w, ELEM);
    List* l    = OP(lv);
    if (!l->added) {
        JSValue a = js_array(w->cx, NULL, 0);
        l->added  = a;
    }
    js_array_push(w->cx, l->added, v);
    tell_list(w->w, ELEM, v, "addtrack");
    return v;
}

WEB_GET(TextTrack, kind) {
    Str k = from_el(TRACK, ATOM("kind"), TRACK->kind);
    for (size_t i = 0; i < ARRAY_LEN(kind_names); i++)
        if (str_ieq(k, str_c(kind_names[i])))
            return web_str(w->w, str_c(kind_names[i]));
    return web_str(w->w, k.p ? S("metadata") : S("subtitles"));
}

WEB_GET(TextTrack, label) {
    return web_empty_str(w->w, from_el(TRACK, ATOM("label"), TRACK->label));
}

WEB_GET(TextTrack, language) {
    return web_empty_str(w->w, from_el(TRACK, ATOM("srclang"), TRACK->lang));
}

WEB_GET(TextTrack, id) { return web_empty_str(w->w, track_id(TRACK)); }

WEB_GET(TextTrack, inBandMetadataTrackDispatchType) { return web_str(w->w, S("")); }

WEB_GET(TextTrack, mode) { return web_str(w->w, str_c(mode_names[TRACK->mode])); }

WEB_SET(TextTrack, mode) {
    set_mode(w->w, TRACK, w->a[0].e);
    return JS_UNDEFINED;
}

WEB_GET(TextTrack, cues) { return TRACK->mode == MODE_OFF ? JS_NULL : TRACK->cues; }

WEB_GET(TextTrack, activeCues) { return TRACK->mode == MODE_OFF ? JS_NULL : TRACK->active; }

WEB_OP(TextTrack, addCue) {
    Cue* c                         = w->a[0].p;
    static _Thread_local u32 order = 1u << 24;
    if (c->track)
        cues_remove(w->w, ((Track*)OP(c->track))->cues, SELF(c));
    c->track = TRACK->t.o.self;
    c->order = order++;
    cues_insert(w->w, TRACK->cues, SELF(c));
    return JS_UNDEFINED;
}

WEB_OP(TextTrack, removeCue) {
    Cue* c = w->a[0].p;
    if (!cues_remove(w->w, TRACK->cues, SELF(c)))
        return web_fail(w, "NotFoundError",
                        "The specified cue is not listed in the TextTrack's list of cues.");
    c->track = 0;
    return JS_UNDEFINED;
}
