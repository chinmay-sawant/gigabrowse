#include "webanim.h"
#include "num.h"

typedef struct UnitValue {
    WebObj o;
    f64 value;
    const char* unit;
} UnitValue;

typedef struct ScrollTimeline {
    WebObj o;
    JSValue el;
    bool view, styled;
    u8 axis;
    Str inset;
} ScrollTimeline;

static const char* const unit_names[] = {
    "percent", "px",  "number", "em",   "rem",  "ex",  "rex",  "ch",   "rch",   "ic",    "ric",
    "lh",      "rlh", "cap",    "vw",   "vh",   "vi",  "vb",   "vmin", "vmax",  "svw",   "svh",
    "lvw",     "lvh", "dvw",    "dvh",  "cqw",  "cqh", "cqi",  "cqb",  "cqmin", "cqmax", "cm",
    "mm",      "q",   "in",     "pt",   "pc",   "deg", "grad", "rad",  "turn",  "s",     "ms",
    "hz",      "khz", "dpi",    "dpcm", "dppx", "x",   "fr"};

WEB_CLASS(CSSUnitValue);

/**
 * Return the unit a word names, or NULL.
 * @param s (Str)
 * @return (const char*)
 */
static const char* unit_named(Str s) {
    for (size_t i = 0; i < ARRAY_LEN(unit_names); i++)
        if (str_ieq(s, str_c(unit_names[i])))
            return unit_names[i];
    return str_eq(s, S("%")) ? unit_names[0] : NULL;
}

/**
 * Create a CSSUnitValue.
 * @param w (Web*)
 * @param value (f64)
 * @param unit (Str) a known one
 * @return (JSValue)
 */
static JSValue unit_value(Web* w, f64 value, Str unit) {
    UnitValue* u = web_obj_new(w, WI_CSSUnitValue, sizeof *u);
    u->value     = value;
    u->unit      = unit_named(unit);
    return u->o.self;
}

WEB_CTOR(CSSUnitValue) {
    const char* unit = unit_named(w->a[1].s);
    if (!unit || str_eq(w->a[1].s, S("%")))
        return web_type_error(w, "Invalid unit: " STR_FMT, STR_ARG(w->a[1].s));
    UnitValue* u = web_obj_new_ctor(w, sizeof *u);
    if (!u)
        return JS_EXCEPTION;
    u->value = w->a[0].d;
    u->unit  = unit;
    return u->o.self;
}

WEB_GET(CSSUnitValue, value) { return js_number(((UnitValue*)w->self)->value); }

WEB_SET(CSSUnitValue, value) {
    ((UnitValue*)w->self)->value = w->a[0].d;
    return JS_UNDEFINED;
}

WEB_GET(CSSUnitValue, unit) { return web_str(w->w, str_c(((UnitValue*)w->self)->unit)); }

/**
 * Write a value as CSS does.
 * @param u (const UnitValue*)
 * @param b (Buf*)
 * @return (void)
 */
static void unit_text(const UnitValue* u, Buf* b) {
    char num[NUM_BUF];
    buf_puts(b, str_n(num, (size_t)num_to_str(u->value, 10, num)));
    buf_puts(b, u->unit == unit_names[0]     ? S("%")
                : !strcmp(u->unit, "number") ? S("")
                                             : str_c(u->unit));
}

WEB_OP(CSSStyleValue, toString) {
    Buf b = {0};
    unit_text(w->self, &b);
    const JSValue s = web_str(w->w, buf_str(&b));
    buf_free(&b);
    return s;
}

WEB_OP(CSS, percent) { return unit_value(w->w, w->a[0].d, S("percent")); }

WEB_OP(CSS, px) { return unit_value(w->w, w->a[0].d, S("px")); }

/**
 * Return a time of an animation for script: ms, or a percentage when scrolling drives it.
 * @param w (Web*)
 * @param i (const AnimInfo*)
 * @param s (f64) seconds; NAN: unresolved
 * @return (JSValue)
 */
JSValue anim_time_js(Web* w, const AnimInfo* i, f64 s) {
    if (isnan(s))
        return JS_NULL;
    return i->whole > 0 ? unit_value(w, s / i->whole * (i->to - i->from) * 100, S("percent"))
                        : js_number(anim_ms(s));
}

/**
 * Return a start time for script, which counts along the timeline and not along its range.
 * @param w (Web*)
 * @param i (const AnimInfo*)
 * @param origin (f64) of a timeline that time drives, in seconds
 * @return (JSValue)
 */
JSValue anim_start_js(Web* w, const AnimInfo* i, f64 origin) {
    if (i->whole <= 0)
        return anim_time_js(w, i, i->start - origin);
    const f64 at = i->from + i->start / i->whole * (i->to - i->from);
    return isnan(at) ? JS_NULL : unit_value(w, at * 100, S("percent"));
}

/**
 * Read a CSSNumericValue that is a time; false: it is none.
 * @param v (const WVal*)
 * @param out (f64*) seconds
 * @return (bool)
 */
bool anim_seconds(const WVal* v, f64* out) {
    const UnitValue* u = v->p;
    const bool ms      = !strcmp(u->unit, "ms");
    *out               = ms ? u->value / 1000 : u->value;
    return ms || !strcmp(u->unit, "s");
}

/**
 * Read a time that script gives: ms, or a percentage when scrolling drives the animation.
 * @param w (WCall*)
 * @param i (const AnimInfo*)
 * @param v (const WVal*) null: unresolved
 * @param out (f64*) seconds
 * @return (bool) false: threw
 */
bool anim_time_of(WCall* w, const AnimInfo* i, const WVal* v, f64* out) {
    const UnitValue* u = v->kind == WT_IFACE ? v->p : NULL;
    *out               = NAN;
    if (v->kind == WT_UNDEF)
        return true;
    if (i->whole > 0) {
        if (u && u->unit == unit_names[0])
            *out = u->value / 100 * i->whole / (i->to != i->from ? i->to - i->from : 1);
        else
            web_type_error(w, "A percentage is needed: scrolling drives the animation.");
        return !isnan(*out);
    }
    if (!u)
        *out = v->d / 1000;
    else if (!anim_seconds(v, out)) {
        web_type_error(w, "A time is needed.");
        return false;
    }
    return true;
}

/**
 * Read a start time, which counts along the timeline and not along the range in it.
 * @param w (WCall*)
 * @param i (const AnimInfo*)
 * @param v (const WVal*)
 * @param out (f64*)
 * @return (bool) false: threw
 */
bool anim_start_of(WCall* w, const AnimInfo* i, const WVal* v, f64* out) {
    if (!anim_time_of(w, i, v, out))
        return false;
    if (i->whole > 0 && i->to != i->from)
        *out -= i->from / (i->to - i->from) * i->whole;
    return true;
}

/**
 * Mark the element of a timeline.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void tl_trace(JSTracer* t, void* p) { js_trace(t, ((ScrollTimeline*)p)->el); }

/**
 * Free what a dead timeline holds.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void tl_finalize(JSRuntime* rt, void* p) { free((char*)((ScrollTimeline*)p)->inset.p); }

WEB_CLASS(ScrollTimeline, .trace = tl_trace, .finalize = tl_finalize);
WEB_CLASS(ViewTimeline, .trace = tl_trace, .finalize = tl_finalize);

/**
 * Return the element that scrolls the page, as script sees it.
 * @param d (Document*)
 * @return (Element*) or NULL
 */
static Element* page_scroller(Document* d) {
    return d->quirks == QUIRKS_YES ? doc_body(d) : doc_element(d);
}

WEB_CTOR(ScrollTimeline) {
    const WVal* d     = w->a[0].dict;
    const WVal* s     = &d[WD_ScrollTimelineOptions_source];
    ScrollTimeline* t = web_obj_new_ctor(w, sizeof *t);
    if (!t)
        return JS_EXCEPTION;
    Web* x      = t->o.w;
    Element* by = !s->has && x->doc ? page_scroller(x->doc) : NULL;
    t->el       = s->kind == WT_IFACE ? s->v : by ? web_wrap_node(x, &by->n) : 0;
    t->axis     = (u8)d[WD_ScrollTimelineOptions_axis].e;
    return t->o.self;
}

/**
 * Write the inset of a view timeline that script gives.
 * @param v (const WVal*)
 * @param b (Buf*)
 * @return (void)
 */
static void inset_text(const WVal* v, Buf* b) {
    if (v->kind == WT_STR)
        buf_puts(b, v->s);
    for (u32 i = 0; v->kind == WT_SEQ && i < MIN(v->seq.n, 3); i++) {
        if (i)
            buf_putc(b, ' ');
        unit_text(v->seq.v[i].p, b);
    }
}

WEB_CTOR(ViewTimeline) {
    const WVal* d = w->a[0].dict;
    Buf b         = {0};
    inset_text(&d[WD_ViewTimelineOptions_inset], &b);
    if (!style_inset_ok(buf_str(&b))) {
        buf_free(&b);
        return web_type_error(w, "Invalid inset");
    }
    ScrollTimeline* t = web_obj_new_ctor(w, sizeof *t);
    if (t) {
        t->view  = true;
        t->el    = d[WD_ViewTimelineOptions_subject].v;
        t->axis  = (u8)d[WD_ViewTimelineOptions_axis].e;
        t->inset = (Str){str_dupz(buf_str(&b)), b.n};
    }
    buf_free(&b);
    return t ? t->o.self : JS_EXCEPTION;
}

/**
 * Return a timeline as the style engine takes it.
 * @param t (const ScrollTimeline*)
 * @param doc (Document*) that of the engine; elements of others do not count
 * @return (AnimDriver)
 */
static AnimDriver driver_of(const ScrollTimeline* t, Document* doc) {
    Element* e = t->el ? web_unwrap(t->el, WI_Element) : NULL;
    if (e && e->n.doc != doc)
        e = NULL;
    if (e && !t->view && e == page_scroller(doc))
        e = doc_element(doc);
    return (AnimDriver){.e = e, .view = t->view, .axis = t->axis, .inset = t->inset};
}

/**
 * Look at a timeline, after bringing the layout up to date.
 * @param t (const ScrollTimeline*)
 * @return (DriverReading)
 */
static DriverReading read_now(const ScrollTimeline* t) {
    Web* x          = t->o.w;
    StyleEngine* se = anim_engine(x);
    if (!se || !x->doc)
        return (DriverReading){.at = NAN};
    page_update_rendering(x->page);
    const AnimDriver d = driver_of(t, x->doc);
    return style_driver_read(se, &d);
}

WEB_GET(ScrollTimeline, source) {
    const ScrollTimeline* t = w->self;
    if (!t->view)
        return t->el ? t->el : JS_NULL;
    Element* e = read_now(t).source;
    if (e && e == doc_element(t->o.w->doc))
        e = page_scroller(t->o.w->doc);
    return e ? web_wrap_node(w->w, &e->n) : JS_NULL;
}

WEB_GET(ScrollTimeline, axis) {
    static const char* const names[] = {"block", "inline", "x", "y"};
    return web_str(w->w, str_c(names[((ScrollTimeline*)w->self)->axis & 3]));
}

WEB_GET(ViewTimeline, subject) { return ((ScrollTimeline*)w->self)->el; }

WEB_GET(ViewTimeline, startOffset) {
    const DriverReading r = read_now(w->self);
    return isnan(r.at) ? JS_NULL : unit_value(w->w, r.from, S("px"));
}

WEB_GET(ViewTimeline, endOffset) {
    const DriverReading r = read_now(w->self);
    return isnan(r.at) ? JS_NULL : unit_value(w->w, r.to, S("px"));
}

/**
 * Return the current time of a timeline that scrolling drives.
 * @param v (JSValue)
 * @param out (JSValue*) a percentage or null
 * @return (bool) false: it is no such timeline
 */
bool scroll_timeline_time(JSValue v, JSValue* out) {
    const ScrollTimeline* t = v ? web_unwrap(v, WI_ScrollTimeline) : NULL;
    if (!t)
        return false;
    const f64 at = read_now(t).at;
    *out         = isnan(at) ? JS_NULL : unit_value(t->o.w, at * 100, S("percent"));
    return true;
}

WEB_GET(AnimationTimeline, duration) {
    const WebObj* o = w->self;
    return web_is_a(o->iface, WI_ScrollTimeline) ? unit_value(w->w, 100, S("percent")) : JS_NULL;
}

/**
 * Let the timeline of an Animation drive it.
 * @param a (Anim*)
 * @return (void)
 */
void anim_bind_timeline(Anim* a) {
    const ScrollTimeline* t = a->timeline ? web_unwrap(a->timeline, WI_ScrollTimeline) : NULL;
    Web* x                  = a->t.o.w;
    StyleEngine* se         = anim_engine(x);
    if (t && se && x->doc) {
        page_update_rendering(x->page);
        const AnimDriver d = driver_of(t, x->doc);
        style_anim_drive(a->a, &d);
        return;
    }
    style_anim_set_timeline(a->a, a->timeline != 0);
    if (a->timeline)
        style_anim_drive(a->a, NULL);
}

/**
 * Return the timeline that the style gives an animation, the same object while it is the same.
 * @param a (Anim*)
 * @param out (JSValue*) the timeline; 0: it finds none
 * @return (bool) false: the style gives none, a timeline of an earlier style is over
 */
bool anim_styled_timeline(Anim* a, JSValue* out) {
    ScrollTimeline* t = a->timeline ? web_unwrap(a->timeline, WI_ScrollTimeline) : NULL;
    Web* x            = a->t.o.w;
    AnimDriver d;
    *out = 0;
    if (!x->dead && x->page)
        page_update_rendering(x->page);
    if (x->dead || !x->page || !style_anim_driver(a->a, &d)) {
        *out = t && t->styled ? 0 : a->timeline;
        return !t || !t->styled;
    }
    if (!d.e)
        return true;
    if (!d.view && d.e == doc_element(d.e->n.doc))
        d.e = page_scroller(d.e->n.doc);
    const JSValue el = d.e ? web_wrap_node(x, &d.e->n) : 0;
    if (!t || !t->styled || t->el != el || t->view != d.view || t->axis != d.axis ||
        !str_eq(t->inset, d.inset)) {
        t         = web_obj_new(x, d.view ? WI_ViewTimeline : WI_ScrollTimeline, sizeof *t);
        t->el     = el;
        t->view   = d.view;
        t->axis   = d.axis;
        t->styled = true;
        t->inset  = (Str){str_dupz(d.inset), d.inset.n};
    }
    *out = a->timeline = t->o.self;
    return true;
}

/**
 * Set one end of the range of an animation from what script gives.
 * @param w (WCall*)
 * @param a (StyleAnim*)
 * @param end (bool)
 * @param v (const WVal*)
 * @return (bool) false: threw
 */
bool anim_range_of(WCall* w, StyleAnim* a, bool end, const WVal* v) {
    Buf b = {0};
    if (v->kind == WT_STR)
        buf_puts(&b, v->s);
    else if (v->kind == WT_IFACE)
        unit_text(v->p, &b);
    else if (v->kind == WT_DICT) {
        const WVal *name = &v->dict[WD_TimelineRangeOffset_rangeName],
                   *off  = &v->dict[WD_TimelineRangeOffset_offset];
        if (name->has && name->kind == WT_STR)
            buf_puts(&b, name->s);
        if (off->has && off->kind == WT_IFACE) {
            buf_putc(&b, ' ');
            unit_text(off->p, &b);
        }
    }
    const bool ok = style_anim_set_range(a, end, str_trim(buf_str(&b)));
    if (!ok)
        web_type_error(w, "'" STR_FMT "' is no place in a timeline.", STR_ARG(buf_str(&b)));
    buf_free(&b);
    return ok;
}

/**
 * Read a number that is all of a text.
 * @param s (Str)
 * @param out (f64*)
 * @return (bool)
 */
static bool read_num(Str s, f64* out) {
    size_t used = 0;
    const f64 v = num_parse(s.p, s.n, false, &used);
    if (!used || used != s.n)
        return false;
    *out = v;
    return true;
}

/**
 * Return one end of the range of an animation: "normal", or a name and how far into that range.
 * @param w (Web*)
 * @param a (const StyleAnim*)
 * @param end (bool)
 * @return (JSValue)
 */
static JSValue range_js(Web* w, const StyleAnim* a, bool end) {
    const Str s = style_anim_range(a, end);
    if (str_ieq(s, S("normal")))
        return web_str(w, S("normal"));
    const bool named   = s.n && ch_alpha(s.p[0]) && str_find_ch(s, '(') < 0;
    const ptrdiff_t sp = str_find_ch(s, ' ');
    const Str name     = !named   ? (Str){0}
                         : sp < 0 ? s
                                  : str_sub(s, 0, (size_t)sp),
              rest     = !named   ? s
                         : sp < 0 ? (Str){0}
                                  : str_trim(str_sub(s, (size_t)sp, s.n));
    size_t digits      = rest.n;
    while (digits && (ch_alpha(rest.p[digits - 1]) || rest.p[digits - 1] == '%'))
        digits--;
    const Str unit  = str_sub(rest, digits, rest.n);
    f64 value       = end ? 100 : 0;
    const bool one  = !rest.n || (read_num(str_sub(rest, 0, digits), &value) && unit_named(unit));
    const JSValue o = js_object(w->cx);
    js_set(w->cx, o, S("rangeName"), named ? web_str(w, name) : JS_NULL);
    js_set(w->cx, o, S("offset"),
           one ? unit_value(w, value, rest.n ? unit : S("percent")) : JS_NULL);
    return o;
}

WEB_GET(Animation, rangeStart) {
    anim_flush(w->self);
    return range_js(w->w, ((Anim*)w->self)->a, false);
}

WEB_GET(Animation, rangeEnd) {
    anim_flush(w->self);
    return range_js(w->w, ((Anim*)w->self)->a, true);
}

WEB_SET(Animation, rangeStart) {
    anim_flush(w->self);
    return anim_range_of(w, ((Anim*)w->self)->a, false, &w->a[0]) ? anim_changed(w->self)
                                                                  : JS_EXCEPTION;
}

WEB_SET(Animation, rangeEnd) {
    anim_flush(w->self);
    return anim_range_of(w, ((Anim*)w->self)->a, true, &w->a[0]) ? anim_changed(w->self)
                                                                 : JS_EXCEPTION;
}
