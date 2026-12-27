#include "webanim.h"

#define EFFECT ((Effect*)w->self)

/**
 * Mark the target and the animation of an effect.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void effect_trace(JSTracer* t, void* p) {
    js_trace(t, ((Effect*)p)->target);
    js_trace(t, ((Effect*)p)->anim);
}

/**
 * Release the engine animation of a dead effect.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void effect_finalize(JSRuntime* rt, void* p) {
    style_anim_unref(((Effect*)p)->a);
    free((char*)((Effect*)p)->pseudo.p);
}

WEB_CLASS(KeyframeEffect, .trace = effect_trace, .finalize = effect_finalize);

/**
 * Create the KeyframeEffect of an engine animation; takes over the reference to a.
 * @param w (Web*)
 * @param a (StyleAnim*)
 * @return (Effect*)
 */
Effect* effect_new(Web* w, StyleAnim* a) {
    Effect* e = web_obj_new(w, WI_KeyframeEffect, sizeof *e);
    AnimInfo i;
    style_anim_info(a, &i);
    e->a         = a;
    e->pseudo_id = i.pseudo;
    if (i.pseudo >= 0) {
        Str n     = web_pseudo_name(i.pseudo);
        e->pseudo = (Str){str_dupz(n), n.n};
    }
    if (i.target && i.target->transition) {
        Buf b = {0};
        style_transition_name(i.target, &b);
        e->pseudo = (Str){str_dupz(buf_str(&b)), b.n};
        buf_free(&b);
        i.target = doc_element(i.target->n.doc);
    }
    if (i.target)
        e->target = web_wrap_node(w, &i.target->n);
    return e;
}

/**
 * Return the CSS name of an IDL property name, a NULL string if it cannot be animated.
 * @param idl (Str)
 * @param a (Arena*)
 * @return (Str)
 */
static Str css_name(Str idl, Arena* a) {
    if (str_starts(idl, S("--")))
        return idl.n > 2 ? idl : (Str){0};
    if (str_eq(idl, S("cssFloat")))
        return S("float");
    if (str_eq(idl, S("cssOffset")))
        return S("offset");
    if (str_eq(idl, S("float")) || str_eq(idl, S("offset")) || !idl.n || idl.n > 60)
        return (Str){0};
    char* p  = arena_alloc(a, idl.n * 2 + 2);
    size_t n = 0;
    if (str_starts(idl, S("webkit")))
        p[n++] = '-';
    for (size_t i = 0; i < idl.n; i++) {
        char c = idl.p[i];
        if (c >= 'A' && c <= 'Z') {
            p[n++] = '-';
            c      = (char)(c + 32);
        } else if (!ch_alpha(c))
            return (Str){0};
        p[n++] = c;
    }
    int id = css_prop_id((Str){p, n});
    if (id < 0)
        return (Str){0};
    Str name = css_prop_name(id);
    if (str_starts(name, S("animation")) || str_starts(name, S("transition")) ||
        str_eq(name, S("all")))
        return (Str){0};
    return name;
}

/**
 * Return the IDL attribute name of a CSS property.
 * @param css (Str)
 * @param a (Arena*)
 * @return (Str)
 */
static Str idl_name(Str css, Arena* a) {
    if (str_starts(css, S("--")))
        return css;
    if (str_eq(css, S("float")))
        return S("cssFloat");
    if (str_eq(css, S("offset")))
        return S("cssOffset");
    char* p  = arena_alloc(a, css.n + 1);
    size_t n = 0;
    for (size_t i = 0; i < css.n; i++) {
        if (css.p[i] == '-' && i + 1 < css.n) {
            i++;
            p[n] = i == 1 ? css.p[i] : (char)(css.p[i] - (ch_alpha(css.p[i]) ? 32 : 0));
            n++;
        } else
            p[n++] = css.p[i];
    }
    return (Str){p, n};
}

typedef struct Pair {
    Str prop, value;
} Pair;

typedef struct Frame {
    f64 offset, at;
    Str easing;
    u8 comp;
    VEC(Pair) p;
} Frame;

typedef struct Frames {
    WCall* w;
    VEC(Frame) f;
    bool failed;
} Frames;

enum { MAX_FRAMES = 100000 };

/**
 * Free the keyframes and their property lists.
 * @param k (Frames*)
 * @return (void)
 */
static void frames_free(Frames* k) {
    for (size_t i = 0; i < k->f.n; i++)
        vec_free(&k->f.p[i].p);
    vec_free(&k->f);
}

/**
 * Read a CompositeOperationOrAuto as its index; false = threw.
 * @param w (WCall*)
 * @param v (JSValue)
 * @param out (u8*)
 * @return (bool)
 */
static bool composite_of(WCall* w, JSValue v, u8* out) {
    static const char* const n[] = {"replace", "add", "accumulate", "auto"};
    Str s                        = js_to_str(w->cx, v, &w->ar);
    if (!s.p)
        return false;
    for (u8 i = 0; i < 4; i++)
        if (str_eq(s, str_c(n[i]))) {
            *out = i;
            return true;
        }
    web_type_error(w,
                   "The provided value '" STR_FMT
                   "' is not a valid enum value of type CompositeOperationOrAuto.",
                   STR_ARG(s));
    return false;
}

/**
 * Read a keyframe offset, NAN for null; false = threw.
 * @param w (WCall*)
 * @param v (JSValue)
 * @param out (f64*)
 * @return (bool)
 */
static bool offset_of(WCall* w, JSValue v, f64* out) {
    *out = NAN;
    if (js_is_nullish(v))
        return true;
    if (!js_to_number(w->cx, v, out))
        return false;
    if (!isfinite(*out)) {
        web_type_error(w, "The provided double value is non-finite.");
        return false;
    }
    return true;
}

/**
 * Own enumerable properties of o that name CSS properties, in order of their names. The array in
 * *keys goes [IDL name, ...].
 * @param w (WCall*)
 * @param o (JSValue)
 * @param out (Pair**)
 * @param n (u32*)
 * @return (bool)
 */
static bool property_keys(WCall* w, JSValue o, Pair** out, u32* n) {
    JSValue keys = js_own_keys(w->cx, o);
    *out         = NULL;
    *n           = 0;
    if (js_is_exception(keys))
        return false;
    i64 len = js_length(w->cx, keys);
    if (len <= 0)
        return len == 0;
    Pair* p = arena_array(&w->ar, Pair, (size_t)len);
    for (i64 i = 0; i < len; i++) {
        Str key = js_to_str(w->cx, js_get_index(w->cx, keys, (u32)i), &w->ar),
            css = css_name(key, &w->ar);
        if (css.p)
            p[(*n)++] = (Pair){css, key};
    }
    for (u32 i = 1; i < *n; i++) {
        Pair x = p[i];
        u32 k  = i;
        while (k && str_cmp(p[k - 1].value, x.value) > 0) {
            p[k] = p[k - 1];
            k--;
        }
        p[k] = x;
    }
    *out = p;
    return true;
}

/**
 * Iteration callback: append the keyframe object item to the Frames in ud; false = threw.
 * @param cx (JSContext*)
 * @param item (JSValue)
 * @param ud (void*)
 * @return (bool)
 */
static bool one_frame(JSContext* cx, JSValue item, void* ud) {
    Frames* k = ud;
    WCall* w  = k->w;
    Frame f   = {.offset = NAN, .easing = S("linear"), .comp = 3};
    k->failed = true;
    if (k->f.n >= MAX_FRAMES) {
        web_type_error(w, "Too many keyframes.");
        return false;
    }
    if (!js_is_nullish(item)) {
        if (!js_is_object(item)) {
            web_type_error(w, "Keyframes must be objects.");
            return false;
        }
        JSValue v = js_get(cx, item, S("composite"));
        if (js_is_exception(v) || (!js_is_undefined(v) && !composite_of(w, v, &f.comp)))
            return false;
        v = js_get(cx, item, S("easing"));
        if (js_is_exception(v) || (!js_is_undefined(v) && !(f.easing = js_to_str(cx, v, &w->ar)).p))
            return false;
        v = js_get(cx, item, S("offset"));
        if (js_is_exception(v) || !offset_of(w, v, &f.offset))
            return false;
        Pair* p;
        u32 n;
        if (!property_keys(w, item, &p, &n))
            return false;
        for (u32 i = 0; i < n; i++) {
            v     = js_get(cx, item, p[i].value);
            Str s = js_is_exception(v) ? (Str){0} : js_to_str(cx, v, &w->ar);
            if (!s.p) {
                vec_free(&f.p);
                return false;
            }
            vec_push(&f.p, ((Pair){p[i].prop, s}));
        }
    }
    vec_push(&k->f, f);
    k->failed = false;
    return true;
}

typedef VEC(Str) Strs;

typedef struct Texts {
    WCall* w;
    Strs* out;
    bool ok;
} Texts;

/**
 * Iteration callback: append v as a string to the Texts in ud; false = threw.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param ud (void*)
 * @return (bool)
 */
static bool one_text(JSContext* cx, JSValue v, void* ud) {
    Texts* t = ud;
    Str s    = js_to_str(cx, v, &t->w->ar);
    if (!s.p)
        return t->ok = false;
    if (t->out->n >= MAX_FRAMES) {
        web_type_error(t->w, "Too many keyframes.");
        return t->ok = false;
    }
    vec_push(t->out, s);
    return true;
}

/**
 * (DOMString or sequence<DOMString>)
 * @param w (WCall*)
 * @param v (JSValue)
 * @param out (Strs*)
 * @return (bool)
 */
static bool texts(WCall* w, JSValue v, Strs* out) {
    Texts t = {w, out, true};
    if (js_is_object(v)) {
        JSValue it = js_get_v(w->cx, v, js_well_known(w->cx, S("iterator")));
        if (js_is_exception(it))
            return false;
        if (!js_is_nullish(it))
            return js_iterate(w->cx, v, one_text, &t) && t.ok;
    }
    return one_text(w->cx, v, &t);
}

typedef struct Nums {
    WCall* w;
    VEC(f64) v;
    bool ok;
} Nums;

/**
 * Iteration callback: append an offset to the Nums in ud; false = threw or too many.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param ud (void*)
 * @return (bool)
 */
static bool one_offset(JSContext* cx, JSValue v, void* ud) {
    Nums* n = ud;
    f64 d;
    if (n->v.n >= MAX_FRAMES || !offset_of(n->w, v, &d))
        return n->ok = false;
    vec_push(&n->v, d);
    return true;
}

/**
 * Compare two frames by computed offset for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_offset(const void* a, const void* b) {
    f64 x = ((const Frame*)a)->at, y = ((const Frame*)b)->at;
    return x < y ? -1 : x > y;
}

/**
 * Read a member that is a string or a list of strings; undefined leaves out empty. False = threw.
 * @param w (WCall*)
 * @param o (JSValue)
 * @param name (Str)
 * @param out (Strs*)
 * @return (bool)
 */
static bool text_list(WCall* w, JSValue o, Str name, Strs* out) {
    JSValue v = js_get(w->cx, o, name);
    return !js_is_exception(v) && (js_is_undefined(v) || texts(w, v, out));
}

/**
 * Read the member offset, a number or a list of them; false = threw.
 * @param w (WCall*)
 * @param o (JSValue)
 * @param off (Nums*)
 * @return (bool)
 */
static bool offset_list(WCall* w, JSValue o, Nums* off) {
    JSValue v = js_get(w->cx, o, S("offset"));
    if (js_is_exception(v))
        return false;
    if (js_is_object(v))
        return js_iterate(w->cx, v, one_offset, off) && off->ok;
    return js_is_undefined(v) || one_offset(w->cx, v, off);
}

/**
 * Add one frame for each value of each animatable property of o; false = threw.
 * @param w (WCall*)
 * @param o (JSValue)
 * @param k (Frames*)
 * @return (bool)
 */
static bool value_frames(WCall* w, JSValue o, Frames* k) {
    Pair* p;
    u32 n;
    if (!property_keys(w, o, &p, &n))
        return false;
    Strs vals = {0};
    bool ok   = true;
    for (u32 i = 0; i < n && ok; i++) {
        JSValue v = js_get(w->cx, o, p[i].value);
        vals.n    = 0;
        ok        = !js_is_exception(v) && texts(w, v, &vals);
        if (ok && k->f.n + vals.n > MAX_FRAMES) {
            web_type_error(w, "Too many keyframes.");
            ok = false;
        }
        for (size_t j = 0; j < vals.n && ok; j++) {
            Frame f = {.offset = NAN,
                       .at     = vals.n > 1 ? (f64)j / (f64)(vals.n - 1) : 1,
                       .easing = S("linear"),
                       .comp   = 3};
            vec_push(&f.p, ((Pair){p[i].prop, vals.p[j]}));
            vec_push(&k->f, f);
        }
    }
    vec_free(&vals);
    return ok;
}

/**
 * Sort the frames by offset and make one of those that fall together.
 * @param k (Frames*)
 * @return (void)
 */
static void merge_frames(Frames* k) {
    sort_stable(k->f.p, k->f.n, sizeof *k->f.p, by_offset);
    size_t m = 0;
    for (size_t i = 0; i < k->f.n; i++) {
        Frame* f = &k->f.p[i];
        if (!m || k->f.p[m - 1].at != f->at) {
            k->f.p[m++] = *f;
            continue;
        }
        for (size_t j = 0; j < f->p.n; j++)
            vec_push(&k->f.p[m - 1].p, f->p.p[j]);
        vec_free(&f->p);
    }
    k->f.n = m;
}

/**
 * Give the frames the composite operations and easings of the lists, repeated as often as needed.
 * @param w (WCall*)
 * @param k (Frames*)
 * @param comp (const Strs*)
 * @param ease (const Strs*)
 * @return (bool) false = threw: an entry is not valid
 */
static bool spread_lists(WCall* w, Frames* k, const Strs* comp, const Strs* ease) {
    for (size_t i = 0; i < k->f.n && ease->n; i++)
        k->f.p[i].easing = ease->p[i % ease->n];
    for (size_t i = 0; i < comp->n; i++) {
        u8 c;
        if (!composite_of(w, js_string(w->cx, comp->p[i]), &c))
            return false;
        for (size_t j = i; j < k->f.n; j += comp->n)
            k->f.p[j].comp = c;
    }
    for (size_t i = k->f.n; i < ease->n; i++)
        if (!css_supports(S("animation-timing-function"), ease->p[i])) {
            web_type_error(w, "'" STR_FMT "' is not a valid value for easing", STR_ARG(ease->p[i]));
            return false;
        }
    return true;
}

/**
 * Read property-indexed keyframes ({opacity: [0, 1], easing: ...}); false = threw.
 * @param w (WCall*)
 * @param o (JSValue)
 * @param k (Frames*)
 * @return (bool)
 */
static bool indexed(WCall* w, JSValue o, Frames* k) {
    Strs comp = {0}, ease = {0};
    Nums off = {.w = w, .ok = true};
    bool ok  = text_list(w, o, S("composite"), &comp) && text_list(w, o, S("easing"), &ease) &&
              offset_list(w, o, &off) && value_frames(w, o, k);
    if (ok) {
        merge_frames(k);
        for (size_t i = 0; i < k->f.n && i < off.v.n; i++)
            k->f.p[i].offset = off.v.p[i];
        ok = spread_lists(w, k, &comp, &ease);
    }
    vec_free(&comp);
    vec_free(&ease);
    vec_free(&off.v);
    return ok;
}

/**
 * false: threw. *out lies in the arena of the call.
 * @param w (WCall*)
 * @param o (JSValue)
 * @param out (AnimKeyframe**)
 * @param n (int*)
 * @return (bool)
 */
static bool read_keyframes(WCall* w, JSValue o, AnimKeyframe** out, int* n) {
    Frames k = {.w = w};
    bool ok  = true;
    *out     = NULL;
    *n       = 0;
    if (js_is_nullish(o))
        return true;
    JSValue it = js_get_v(w->cx, o, js_well_known(w->cx, S("iterator")));
    if (js_is_exception(it))
        return false;
    if (js_is_nullish(it))
        ok = indexed(w, o, &k);
    else
        ok = js_iterate(w->cx, o, one_frame, &k) && !k.failed;
    f64 last = 0;
    for (size_t i = 0; ok && i < k.f.n; i++) {
        f64 at = k.f.p[i].offset;
        if (isnan(at))
            continue;
        if (at < 0 || at > 1) {
            web_type_error(w, "Offsets must be null or in the range [0,1].");
            ok = false;
        } else if (at < last) {
            web_type_error(w, "Offsets must be monotonically non-decreasing.");
            ok = false;
        }
        last = at;
    }
    if (ok) {
        *n   = (int)k.f.n;
        *out = arena_array(&w->ar, AnimKeyframe, k.f.n + 1);
        for (size_t i = 0; i < k.f.n; i++) {
            const Frame* f = &k.f.p[i];
            Str* p         = arena_array(&w->ar, Str, f->p.n * 2 + 1);
            for (size_t j = 0; j < f->p.n; j++) {
                p[j]          = f->p.p[j].prop;
                p[f->p.n + j] = f->p.p[j].value;
            }
            (*out)[i] = (AnimKeyframe){.offset    = f->offset,
                                       .easing    = f->easing.n ? f->easing : S("-"),
                                       .composite = f->comp,
                                       .props     = p,
                                       .values    = p + f->p.n,
                                       .n         = (int)f->p.n};
        }
    }
    frames_free(&k);
    return ok;
}

/**
 * Read a duration in seconds, -1 for "auto"; false = threw.
 * @param w (WCall*)
 * @param v (const WVal*)
 * @param out (f64*)
 * @return (bool)
 */
static bool duration_of(WCall* w, const WVal* v, f64* out) {
    if (v->kind == WT_STR) {
        if (str_eq(v->s, S("auto"))) {
            *out = -1;
            return true;
        }
        web_type_error(w, "duration must be non-negative or auto.");
        return false;
    }
    if (v->kind != WT_IFACE)
        *out = v->d / 1000;
    else if (!anim_seconds(v, out))
        *out = NAN;
    if (*out >= 0)
        return true;
    web_type_error(w, "duration must be non-negative or auto.");
    return false;
}

/**
 * Check iterationStart and iterations; false = threw.
 * @param w (WCall*)
 * @param t (const AnimTiming*)
 * @return (bool)
 */
static bool timing_check(WCall* w, const AnimTiming* t) {
    if (!(t->iter_start >= 0)) {
        web_type_error(w, "iterationStart must be non-negative.");
        return false;
    }
    if (!(t->iters >= 0)) {
        web_type_error(w, "iterationCount must be non-negative.");
        return false;
    }
    return true;
}

/**
 * Throw what the style engine refused: the named exception, or TypeError for the easing.
 * @param w (WCall*)
 * @param exc (const char*)
 * @param easing (Str)
 * @return (JSValue)
 */
static JSValue timing_failed(WCall* w, const char* exc, Str easing) {
    if (exc && !str_eq(str_c(exc), S("TypeError")))
        return web_fail(w, exc, "The animation is not supported.");
    return web_type_error(w, "'" STR_FMT "' is not a valid value for easing", STR_ARG(easing));
}

#define TIMING(D, dict_, t_)                                                                       \
    do {                                                                                           \
        (t_)->delay      = (dict_)[WD_##D##_delay].d / 1000;                                       \
        (t_)->end_delay  = (dict_)[WD_##D##_endDelay].d / 1000;                                    \
        (t_)->fill       = (u8)(dict_)[WD_##D##_fill].e;                                           \
        (t_)->iter_start = (dict_)[WD_##D##_iterationStart].d;                                     \
        (t_)->iters      = (dict_)[WD_##D##_iterations].d;                                         \
        (t_)->dir        = (u8)(dict_)[WD_##D##_direction].e;                                      \
        (t_)->easing     = (dict_)[WD_##D##_easing].s;                                             \
        dur              = &(dict_)[WD_##D##_duration];                                            \
    } while (0)

/**
 * Replace the root element by what stands for its ::view-transition pseudo-element now.
 * @param v (const WVal*) the pseudoElement option
 * @param target (Element**) gets NULL when there is no such pseudo-element
 * @return (bool) false when the option is about something else
 */
static bool picture_of(const WVal* v, Element** target) {
    Element* e = *target;
    bool valid = false;
    if (v->kind != WT_STR || !e)
        return false;
    Element* found = style_transition_find(e->n.doc, v->s, &valid);
    if (valid)
        *target = e == doc_element(e->n.doc) ? found : NULL;
    return valid;
}

/**
 * Read the pseudoElement option as an id, -1 for none; false = threw.
 * @param w (WCall*)
 * @param v (const WVal*)
 * @param id (int*)
 * @return (bool)
 */
static bool pseudo_of(WCall* w, const WVal* v, int* id) {
    bool unknown;
    *id = -1;
    if (v->kind != WT_STR)
        return true;
    *id = web_parse_pseudo(v->s, &unknown);
    if (*id >= 0)
        return true;
    web_fail(w, "SyntaxError", "'" STR_FMT "' is not a valid pseudo-element.", STR_ARG(v->s));
    return false;
}

/**
 * Read the pseudoElement option, whatever kind of pseudo-element it names; false = threw.
 * @param w (WCall*)
 * @param v (const WVal*)
 * @param animated (Element**) see picture_of
 * @param picture (Str*) gets the name when it is one of a view transition
 * @param id (int*) see pseudo_of
 * @return (bool)
 */
static bool part_of(WCall* w, const WVal* v, Element** animated, Str* picture, int* id) {
    if (!picture_of(v, animated))
        return pseudo_of(w, v, id);
    *picture = v->s;
    return true;
}

/**
 * Return the style engine of the page of w, NULL if there is none.
 * @param w (Web*)
 * @return (StyleEngine*)
 */
StyleEngine* anim_engine(Web* w) { return !w->dead && w->page ? page_style(w->page) : NULL; }

/**
 * Create a KeyframeEffect from target, keyframes and options o; NULL = threw.
 * @param w (WCall*)
 * @param target (Element*)
 * @param keyframes (JSValue)
 * @param o (const WVal*)
 * @param ctor (bool)
 * @return (Effect*)
 */
Effect* effect_from_args(WCall* w, Element* target, JSValue keyframes, const WVal* o, bool ctor) {
    AnimTiming t = {.dur = -1, .iters = 1, .fill = 4, .easing = S("linear")};
    u8 comp      = 0;
    bool piles   = false;
    int pseudo   = -1, n;
    AnimKeyframe* k;
    Web* home         = target ? web_of_node(&target->n) : w->w;
    StyleEngine *own  = target ? web_style_engine(target, NULL) : NULL,
                *se   = own                 ? own
                        : anim_engine(home) ? anim_engine(home)
                                            : anim_engine(w->w);
    Element* animated = target;
    Str picture       = {0};
    if (!se) {
        web_fail(w, "InvalidStateError", "The window has no document that could be animated.");
        return NULL;
    }
    if (o->kind == WT_DICT) {
        const WVal *dur, *ps;
        if (o->has && w->m) {
            TIMING(KeyframeAnimationOptions, o->dict, &t);
            comp  = (u8)o->dict[WD_KeyframeAnimationOptions_composite].e;
            piles = o->dict[WD_KeyframeAnimationOptions_iterationComposite].e == 1;
            ps    = &o->dict[WD_KeyframeAnimationOptions_pseudoElement];
        } else {
            TIMING(KeyframeEffectOptions, o->dict, &t);
            comp  = (u8)o->dict[WD_KeyframeEffectOptions_composite].e;
            piles = o->dict[WD_KeyframeEffectOptions_iterationComposite].e == 1;
            ps    = &o->dict[WD_KeyframeEffectOptions_pseudoElement];
        }
        if (!duration_of(w, dur, &t.dur) || !part_of(w, ps, &animated, &picture, &pseudo))
            return NULL;
    } else if (o->has && !duration_of(w, o, &t.dur))
        return NULL;
    if (!timing_check(w, &t) || !read_keyframes(w, keyframes, &k, &n))
        return NULL;
    const char* exc = NULL;

    StyleAnim* a = style_anim_new(se, own ? animated : NULL, pseudo, k, n, &t, comp, &exc);
    if (!a) {
        timing_failed(w, exc, t.easing);
        return NULL;
    }
    if (piles)
        style_anim_set_accumulates(a, true);
    Effect* e =
        ctor ? web_obj_new_ctor(w, sizeof *e) : web_obj_new(home, WI_KeyframeEffect, sizeof *e);
    if (!e) {
        style_anim_unref(a);
        return NULL;
    }
    e->a         = a;
    e->pseudo_id = pseudo;
    if (pseudo >= 0 || picture.n) {
        Str s     = picture.n ? picture : web_pseudo_name(pseudo);
        e->pseudo = (Str){str_dupz(s), s.n};
    }
    if (target)
        e->target = web_wrap_node(home, &target->n);
    return e;
}

WEB_CTOR(KeyframeEffect) {
    if (w->overload == 0) {
        Element* t = w->a[0].kind == WT_IFACE ? w->a[0].p : NULL;
        Effect* e  = effect_from_args(w, t, w->a[1].v, &w->a[2], true);
        return e ? e->o.self : JS_EXCEPTION;
    }
    Effect* from = w->a[0].p;
    AnimTiming t;
    AnimInfo i;
    const AnimKeyframe* k;
    const char* exc = NULL;
    style_anim_info(from->a, &i);
    style_anim_timing(from->a, &t);
    int n           = style_anim_keyframes(from->a, &k);
    StyleEngine* se = anim_engine(w->w);
    StyleAnim* a = se ? style_anim_new(se, i.target, i.pseudo, k, n, &t, i.composite, &exc) : NULL;
    if (!a)
        return web_fail(w, "InvalidStateError", "The effect cannot be copied.");
    style_anim_set_accumulates(a, i.accumulates);
    Effect* e = web_obj_new_ctor(w, sizeof *e);
    if (!e) {
        style_anim_unref(a);
        return JS_EXCEPTION;
    }
    e->a         = a;
    e->target    = from->target;
    e->pseudo_id = from->pseudo_id;
    if (from->pseudo.p)
        e->pseudo = (Str){str_dupz(from->pseudo), from->pseudo.n};
    return e->o.self;
}

static const char *const fills[]        = {"none", "forwards", "backwards", "both", "auto"},
                         *const dirs[]  = {"normal", "reverse", "alternate", "alternate-reverse"},
                         *const comps[] = {"replace", "add", "accumulate", "auto"};

/**
 * Set the property name of o.
 * @param w (WCall*)
 * @param o (JSValue)
 * @param name (const char*)
 * @param v (JSValue)
 * @return (void)
 */
static void put(WCall* w, JSValue o, const char* name, JSValue v) {
    js_set(w->cx, o, str_c(name), v);
}

/**
 * Implement getTiming() and getComputedTiming().
 * @param w (WCall*)
 * @param computed (bool)
 * @return (JSValue)
 */
static JSValue timing(WCall* w, bool computed) {
    if (EFFECT->a) {
        Web* x = EFFECT->o.w;
        AnimInfo k;
        style_anim_info(EFFECT->a, &k);
        if (k.kind != ANIM_SCRIPT && !x->dead && x->page)
            page_update_style(x->page);
    }
    AnimTiming t;
    AnimInfo i;
    style_anim_timing(EFFECT->a, &t);
    style_anim_info(EFFECT->a, &i);
    const bool by_scroll = computed && i.whole > 0;
    const f64 each       = t.iters > 0 && isfinite(t.iters) ? i.active_dur / t.iters : i.whole;
    JSValue o            = js_object(w->cx);
    put(w, o, "delay", js_number(anim_ms(t.delay)));
    put(w, o, "direction", web_str(w->w, str_c(dirs[t.dir & 3])));
    put(w, o, "duration",
        by_scroll   ? anim_time_js(w->w, &i, each)
        : t.dur < 0 ? computed ? js_int(0) : web_str(w->w, S("auto"))
                    : js_number(anim_ms(t.dur)));
    put(w, o, "easing", web_str(w->w, t.easing));
    put(w, o, "endDelay", js_number(anim_ms(t.end_delay)));
    put(w, o, "fill", web_str(w->w, str_c(fills[t.fill == 4 && computed ? 0 : t.fill])));
    put(w, o, "iterationStart", js_number(t.iter_start));
    put(w, o, "iterations", js_number(t.iters));
    if (!computed)
        return o;
    put(w, o, "activeDuration", anim_time_js(w->w, &i, i.active_dur));
    put(w, o, "currentIteration", isnan(i.iteration) ? JS_NULL : js_number(i.iteration));
    put(w, o, "endTime", anim_time_js(w->w, &i, i.end));
    put(w, o, "localTime", anim_time_js(w->w, &i, i.current));
    put(w, o, "progress", isnan(i.progress) ? JS_NULL : js_number(i.progress));
    return o;
}

WEB_OP(AnimationEffect, getTiming) { return timing(w, false); }

WEB_OP(AnimationEffect, getComputedTiming) { return timing(w, true); }

WEB_OP(AnimationEffect, updateTiming) {
    const WVal* d = w->a[0].dict;
    AnimTiming t;
    style_anim_timing(EFFECT->a, &t);
#define HAS(m) d[WD_OptionalEffectTiming_##m].has
#define GET(m) d[WD_OptionalEffectTiming_##m]
    if (HAS(delay))
        t.delay = GET(delay).d / 1000;
    if (HAS(endDelay))
        t.end_delay = GET(endDelay).d / 1000;
    if (HAS(fill))
        t.fill = (u8)GET(fill).e;
    if (HAS(iterationStart))
        t.iter_start = GET(iterationStart).d;
    if (HAS(iterations))
        t.iters = GET(iterations).d;
    if (HAS(direction))
        t.dir = (u8)GET(direction).e;
    if (HAS(easing))
        t.easing = GET(easing).s.n ? GET(easing).s : S("-");
    if (!timing_check(w, &t) || (HAS(duration) && !duration_of(w, &GET(duration), &t.dur)))
        return JS_EXCEPTION;
    const char* exc = NULL;
    if (!style_anim_set_timing(EFFECT->a, &t, &exc))
        return timing_failed(w, exc, t.easing);
    anim_effect_changed(EFFECT);
    return JS_UNDEFINED;
}

WEB_GET(KeyframeEffect, target) { return EFFECT->target ? EFFECT->target : JS_NULL; }

/**
 * Tell the style engine which element, if any, the effect animates now.
 * @param e (Effect*)
 * @return (void)
 */
static void retarget(Effect* e) {
    Node* n = e->target ? web_unwrap_node(e->target) : NULL;
    AnimInfo i;
    style_anim_info(e->a, &i);
    StyleEngine* se = is_el(n) ? web_style_engine((Element*)n, NULL) : NULL;
    style_anim_set_target(e->a, se && se == anim_engine(e->o.w) ? (Element*)n : NULL, e->pseudo_id);
    anim_effect_changed(e);
}

WEB_SET(KeyframeEffect, target) {
    EFFECT->target = w->a[0].kind == WT_IFACE ? w->a[0].v : 0;
    retarget(EFFECT);
    return JS_UNDEFINED;
}

WEB_GET(KeyframeEffect, pseudoElement) { return web_nstr(w->w, EFFECT->pseudo); }

WEB_SET(KeyframeEffect, pseudoElement) {
    int id;
    Effect* e = EFFECT;
    if (!pseudo_of(w, &w->a[0], &id))
        return JS_EXCEPTION;
    if (id > PSEUDO_BACKDROP)
        return web_fail(w, "NotSupportedError", "This pseudo-element cannot be animated.");
    free((char*)e->pseudo.p);
    e->pseudo = (Str){0};
    if (id >= 0) {
        Str s     = web_pseudo_name(id);
        e->pseudo = (Str){str_dupz(s), s.n};
    }
    e->pseudo_id = id;
    retarget(e);
    return JS_UNDEFINED;
}

WEB_GET(KeyframeEffect, iterationComposite) {
    AnimInfo i;
    style_anim_info(EFFECT->a, &i);
    return web_str(w->w, i.accumulates ? S("accumulate") : S("replace"));
}

WEB_SET(KeyframeEffect, iterationComposite) {
    style_anim_set_accumulates(EFFECT->a, w->a[0].e == 1);
    anim_effect_changed(EFFECT);
    return JS_UNDEFINED;
}

WEB_GET(KeyframeEffect, composite) {
    AnimInfo i;
    style_anim_info(EFFECT->a, &i);
    return web_str(w->w, str_c(comps[i.composite & 3]));
}

WEB_SET(KeyframeEffect, composite) {
    style_anim_set_composite(EFFECT->a, (u8)w->a[0].e);
    anim_effect_changed(EFFECT);
    return JS_UNDEFINED;
}

WEB_OP(KeyframeEffect, setKeyframes) {
    AnimKeyframe* k;
    int n;
    const char* exc = NULL;
    if (!read_keyframes(w, w->a[0].v, &k, &n))
        return JS_EXCEPTION;
    if (!style_anim_set_keyframes(EFFECT->a, k, n, &exc)) {
        if (str_eq(str_c(exc), S("TypeError")))
            return web_type_error(w, "A keyframe has an invalid easing.");
        return web_fail(w, exc,
                        "The keyframes of a CSS animation or transition cannot be replaced.");
    }
    anim_effect_changed(EFFECT);
    return JS_UNDEFINED;
}

WEB_OP(KeyframeEffect, getKeyframes) {
    AnimInfo i;
    style_anim_info(EFFECT->a, &i);
    Web* x = EFFECT->o.w;
    if (i.kind != ANIM_SCRIPT && !x->dead && x->page)
        page_update_style(x->page);
    const AnimKeyframe* k;
    int n       = style_anim_keyframes(EFFECT->a, &k);
    JSValue all = js_array(w->cx, NULL, 0);
    for (int f = 0; f < n; f++) {
        JSValue o = js_object(w->cx);
        put(w, o, "offset", isnan(k[f].offset) ? JS_NULL : js_number(k[f].offset));
        put(w, o, "computedOffset", js_number(k[f].computed));
        put(w, o, "easing", web_str(w->w, k[f].easing));
        put(w, o, "composite", web_str(w->w, str_c(comps[k[f].composite & 3])));
        for (int p = 0; p < k[f].n; p++)
            js_set(w->cx, o, idl_name(k[f].props[p], &w->ar), web_str(w->w, k[f].values[p]));
        js_array_push(w->cx, all, o);
    }
    return all;
}
