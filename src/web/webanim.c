#include "webanim.h"

#define ANIM ((Anim*)w->self)

/**
 * Mark the effect, timeline and promises of an Animation.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void anim_trace(JSTracer* t, void* p) {
    Anim* a = p;
    js_trace(t, a->effect);
    js_trace(t, a->timeline);
    js_trace(t, a->ready);
    js_trace(t, a->finished);
}

/**
 * Detach a dead Animation from the style engine and free it.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void anim_finalize(JSRuntime* rt, void* p) {
    Anim* a = p;
    if (a->a) {
        if (style_anim_user(a->a) == a)
            style_anim_set_user(a->a, NULL);
        style_anim_unref(a->a);
    }
    free((char*)a->id.p);
}

WEB_CLASS(Animation, .trace = anim_trace, .finalize = anim_finalize);

WEB_EXPOSE(AnimationPlaybackEvent)

typedef struct Timeline {
    WebObj o;
    f64 origin;
} Timeline;

WEB_CLASS(DocumentTimeline);

WEB_CTOR(DocumentTimeline) {
    Timeline* t = web_obj_new_ctor(w, sizeof *t);
    if (!t)
        return JS_EXCEPTION;
    t->origin = w->a[0].dict[WD_DocumentTimelineOptions_originTime].d;
    return t->o.self;
}

/**
 * Return a time in milliseconds, null for an unresolved one.
 * @param s (f64)
 * @return (JSValue)
 */
static JSValue time_js(f64 s) { return isnan(s) ? JS_NULL : js_number(anim_ms(s)); }

/**
 * Return the current time of a timeline in seconds, NAN without a rendered document.
 * @param t (const Timeline*)
 * @return (f64)
 */
static f64 timeline_now(const Timeline* t) {
    StyleEngine* se = anim_engine(t->o.w);
    return se ? style_now(se) - t->origin / 1000 : NAN;
}

WEB_GET(AnimationTimeline, currentTime) {
    JSValue at;
    return scroll_timeline_time(((WebObj*)w->self)->self, &at) ? at
                                                               : time_js(timeline_now(w->self));
}

WEB_GET(Document, timeline) {
    static const char key;
    Web* x     = web_of_node(NODE);
    JSValue at = *web_same(x, NODE, WI_Node, &key);
    if (at)
        return at;
    Timeline* t                              = web_obj_new(x, WI_DocumentTimeline, sizeof *t);
    return *web_same(x, NODE, WI_Node, &key) = t->o.self;
}

/**
 * Return the timeline of the document of w, 0 without one.
 * @param w (Web*)
 * @return (JSValue)
 */
static JSValue default_timeline(Web* w) {
    return w->doc ? js_get(w->cx, web_wrap_node(w, &w->doc->n), S("timeline")) : 0;
}

/**
 * Return the origin time of the timeline of a in seconds.
 * @param a (const Anim*)
 * @return (f64)
 */
static f64 origin_of(const Anim* a) {
    Timeline* t = a->timeline ? web_unwrap(a->timeline, WI_DocumentTimeline) : NULL;
    return t ? t->origin / 1000 : 0;
}

/**
 * Return the current state of the animation from the style engine.
 * @param a (const Anim*)
 * @return (AnimInfo)
 */
static AnimInfo info_of(const Anim* a) {
    AnimInfo i;
    style_anim_info(a->a, &i);
    return i;
}

/**
 * The object must stay while it can still be found through getAnimations() or has news to tell.
 * @param a (Anim*)
 * @param i (const AnimInfo*)
 * @return (void)
 */
static void hold(Anim* a, const AnimInfo* i) {
    bool want =
        !a->t.o.w->dead && (style_anim_in_effect(a->a) || i->pending || i->state == ANIM_RUNNING);
    if (want)
        web_keep(a->t.o.w, a);
    else
        web_unkeep(a->t.o.w, a);
}

static void give_up(Anim* a, JSValue* p, bool* open);

/**
 * Settle the ready and finished promises by the state that the animation has now.
 * @param a (Anim*)
 * @return (void)
 */
static void sync(Anim* a) {
    AnimInfo i = info_of(a);
    if (i.state == ANIM_IDLE && a->ready_open)
        give_up(a, &a->ready, &a->ready_open);
    JSContext* cx = a->t.o.w->cx;
    if (i.pending) {
        if (!a->ready_open)
            a->ready = 0;
    } else if (a->ready_open) {
        a->ready_open = false;
        js_resolve(cx, a->ready, a->t.o.self);
    }
    if (i.state != ANIM_FINISHED || i.pending) {
        if (!a->finished_open)
            a->finished = 0;
    } else if (a->finished_open) {
        a->finished_open = false;
        js_resolve(cx, a->finished, a->t.o.self);
    }
    hold(a, &i);
}

/**
 * Finish an operation on an Animation: settle its promises and ask for a frame.
 * @param a (Anim*)
 * @return (JSValue)
 */
JSValue anim_changed(Anim* a) {
    Web* x = a->t.o.w;
    sync(a);
    if (!x->dead && x->page)
        page_mark_dirty(x->page);
    return JS_UNDEFINED;
}

/**
 * Settle the promises of the animation that has the effect and ask for a frame.
 * @param e (Effect*)
 * @return (void)
 */
void anim_effect_changed(Effect* e) {
    Web* x  = e->o.w;
    Anim* a = e->anim ? web_unwrap(e->anim, WI_Animation) : NULL;
    if (a)
        sync(a);
    if (!x->dead && x->page)
        page_mark_dirty(x->page);
}

/**
 * Settle the promises of the running animations after a frame.
 * @param w (Web*)
 * @return (void)
 */
void web_own_animations_tick(Web* w) {
    if (w->dead)
        return;
    web_enter(w);
    for (size_t i = w->keep.n; i-- > 0;)
        if (i < w->keep.n && web_is_a(w->keep.p[i]->iface, WI_Animation))
            sync((Anim*)w->keep.p[i]);
    web_leave(w);
}

/**
 * Create an Animation of interface id, which takes over the reference to a.
 * @param w (Web*)
 * @param id (WebIfaceId)
 * @param a (StyleAnim*)
 * @return (Anim*)
 */
static Anim* anim_make(Web* w, WebIfaceId id, StyleAnim* a) {
    Anim* x = web_obj_new(w, id, sizeof *x);
    x->a    = a;
    style_anim_set_user(a, x);
    return x;
}

/**
 * NULL, too, when the object is garbage that was not yet swept up.
 * @param w (Web*)
 * @param a (const StyleAnim*)
 * @return (Anim*)
 */
static Anim* anim_of(Web* w, const StyleAnim* a) {
    Anim* x = style_anim_user(a);
    return x && js_is_live(w->rt->rt, x->t.o.self) ? x : NULL;
}

/**
 * Return the Animation object of a style engine animation, the same one while it lives.
 * @param w (Web*)
 * @param a (StyleAnim*)
 * @return (JSValue)
 */
JSValue web_animation_js(Web* w, StyleAnim* a) {
    Anim* x = anim_of(w, a);
    if (x)
        return x->t.o.self;
    AnimInfo i;
    style_anim_info(a, &i);
    style_anim_ref(a);
    x           = anim_make(w,
                  i.kind == ANIM_CSS          ? WI_CSSAnimation
                            : i.kind == ANIM_TRANSITION ? WI_CSSTransition
                                                        : WI_Animation,
                            a);
    x->timeline = default_timeline(w);
    style_anim_ref(a);
    Effect* e = effect_new(w, a);
    x->effect = e->o.self;
    e->anim   = x->t.o.self;
    hold(x, &i);
    return x->t.o.self;
}

/**
 * Create the engine animation of an Animation that has no effect.
 * @param se (StyleEngine*)
 * @return (StyleAnim*)
 */
static StyleAnim* blank(StyleEngine* se) {
    const char* exc;
    AnimTiming t = {.dur = 0, .iters = 1, .fill = 4, .easing = S("linear")};
    return style_anim_new(se, NULL, -1, NULL, 0, &t, 0, &exc);
}

/**
 * a goes on with e's StyleAnim, or without an effect.
 * @param a (Anim*)
 * @param e (Effect*)
 * @param se (StyleEngine*)
 * @return (void)
 */
static void set_effect(Anim* a, Effect* e, StyleEngine* se) {
    Effect* old = a->effect ? web_unwrap(a->effect, WI_KeyframeEffect) : NULL;
    Anim* from  = e && e->anim ? web_unwrap(e->anim, WI_Animation) : NULL;
    if (e && old == e)
        return;
    if (from && info_of(from).kind != ANIM_SCRIPT)
        set_effect(from, NULL, se);
    else if (from) {
        from->effect = 0;
        e->anim      = 0;
        StyleAnim* b = blank(se);
        style_anim_set_user(from->a, NULL);
        style_anim_take(b, from->a);
        style_anim_unref(from->a);
        from->a = b;
        style_anim_set_user(b, from);
        sync(from);
    }
    if (info_of(a).kind != ANIM_SCRIPT) {
        StyleAnim* was = style_anim_swap(a->a, e ? e->a : NULL);
        if (old) {
            style_anim_unref(old->a);
            old->a    = was ? was : blank(se);
            old->anim = 0;
        } else
            style_anim_unref(was);
        if (e) {
            style_anim_unref(e->a);
            style_anim_ref(e->a = a->a);
            e->anim = a->t.o.self;
        }
        a->effect = e ? e->o.self : 0;
        return;
    }
    StyleAnim* n = e ? e->a : blank(se);
    if (e)
        style_anim_ref(n);
    style_anim_set_user(a->a, NULL);
    style_anim_take(n, a->a);
    style_anim_unref(a->a);
    a->a = n;
    style_anim_set_user(n, a);
    if (old)
        old->anim = 0;
    a->effect = e ? e->o.self : 0;
    if (e)
        e->anim = a->t.o.self;
}

WEB_CTOR(Animation) {
    StyleEngine* se = anim_engine(w->w);
    if (!se)
        return web_fail(w, "InvalidStateError", "The window has no document.");
    Anim* a = web_obj_new_ctor(w, sizeof *a);
    if (!a)
        return JS_EXCEPTION;
    a->a = blank(se);
    style_anim_set_user(a->a, a);
    a->timeline = w->a[1].kind == WT_IFACE ? w->a[1].v : w->a[1].has ? 0 : default_timeline(w->w);
    if (w->a[0].kind == WT_IFACE)
        set_effect(a, w->a[0].p, se);
    if (a->timeline != default_timeline(w->w))
        anim_bind_timeline(a);
    return a->t.o.self;
}

/**
 * Update the style of a CSS animation, whose state may depend on it, before it is read.
 * @param a (Anim*)
 * @return (void)
 */
void anim_flush(Anim* a) {
    Web* x = a->t.o.w;
    if (!x->dead && x->page && info_of(a).kind != ANIM_SCRIPT)
        page_update_style(x->page);
}

WEB_GET(Animation, effect) { return ANIM->effect ? ANIM->effect : JS_NULL; }

WEB_SET(Animation, effect) {
    anim_flush(ANIM);
    StyleEngine* se = anim_engine(ANIM->t.o.w);
    if (!se)
        return JS_UNDEFINED;
    set_effect(ANIM, w->a[0].kind == WT_IFACE ? w->a[0].p : NULL, se);
    return anim_changed(ANIM);
}

WEB_GET(Animation, timeline) {
    JSValue t;
    anim_flush(ANIM);
    if (info_of(ANIM).kind == ANIM_SCRIPT)
        t = ANIM->timeline;
    else if (!anim_styled_timeline(ANIM, &t))
        t = ANIM->timeline = default_timeline(ANIM->t.o.w);
    return t ? t : JS_NULL;
}

WEB_SET(Animation, timeline) {
    JSValue t = w->a[0].kind == WT_IFACE ? w->a[0].v : 0;
    if (t == ANIM->timeline)
        return JS_UNDEFINED;
    anim_flush(ANIM);
    ANIM->timeline = t;
    anim_bind_timeline(ANIM);
    return anim_changed(ANIM);
}

WEB_GET(Animation, id) { return web_str(w->w, ANIM->id.p ? ANIM->id : S("")); }

/**
 * Set the id to a copy of the string.
 * @param a (Anim*)
 * @param id (Str)
 * @return (void)
 */
static void set_id(Anim* a, Str id) {
    free((char*)a->id.p);
    a->id = (Str){str_dupz(id), id.n};
}

WEB_SET(Animation, id) {
    set_id(ANIM, w->a[0].s);
    return JS_UNDEFINED;
}

WEB_GET(Animation, startTime) {
    anim_flush(ANIM);
    AnimInfo i = info_of(ANIM);
    return anim_start_js(w->w, &i, origin_of(ANIM));
}

WEB_SET(Animation, startTime) {
    anim_flush(ANIM);
    const AnimInfo i = info_of(ANIM);
    f64 t;
    if (!anim_start_of(w, &i, &w->a[0], &t))
        return JS_EXCEPTION;
    style_anim_set_start(ANIM->a, i.whole > 0 ? t : t + origin_of(ANIM));
    return anim_changed(ANIM);
}

WEB_GET(Animation, currentTime) {
    anim_flush(ANIM);
    const AnimInfo i = info_of(ANIM);
    return anim_time_js(w->w, &i, i.current);
}

/**
 * Throw the exception that the style engine names, InvalidStateError if it names none.
 * @param w (WCall*)
 * @param exc (const char*)
 * @param msg (const char*)
 * @return (JSValue)
 */
static JSValue failed(WCall* w, const char* exc, const char* msg) {
    if (exc && str_eq(str_c(exc), S("TypeError")))
        return web_type_error(w, "currentTime may not be changed from resolved to unresolved");
    return web_fail(w, exc ? exc : "InvalidStateError", "%s", msg);
}

WEB_SET(Animation, currentTime) {
    const char* exc = NULL;
    anim_flush(ANIM);
    const AnimInfo i = info_of(ANIM);
    f64 t;
    if (!anim_time_of(w, &i, &w->a[0], &t))
        return JS_EXCEPTION;
    if (!style_anim_set_current(ANIM->a, t, &exc))
        return failed(w, exc, "The current time cannot be set.");
    return anim_changed(ANIM);
}

WEB_GET(Animation, playbackRate) { return js_number(info_of(ANIM).rate); }

WEB_SET(Animation, playbackRate) {
    anim_flush(ANIM);
    style_anim_set_rate(ANIM->a, w->a[0].d);
    return anim_changed(ANIM);
}

WEB_OP(Animation, updatePlaybackRate) {
    anim_flush(ANIM);
    style_anim_set_rate(ANIM->a, w->a[0].d);
    return anim_changed(ANIM);
}

WEB_GET(Animation, playState) {
    static const char* const n[] = {"idle", "running", "paused", "finished"};
    anim_flush(ANIM);
    return web_str(w->w, str_c(n[info_of(ANIM).state & 3]));
}

WEB_GET(Animation, replaceState) {
    return web_str(w->w, ANIM->persisted ? S("persisted") : S("active"));
}

WEB_OP(Animation, persist) {
    ANIM->persisted = true;
    return JS_UNDEFINED;
}

WEB_GET(Animation, pending) {
    anim_flush(ANIM);
    return js_bool(info_of(ANIM).pending);
}

WEB_GET(Animation, overallProgress) {
    anim_flush(ANIM);
    AnimInfo i = info_of(ANIM);
    if (isnan(i.current) || !ANIM->effect)
        return JS_NULL;
    return i.end == 0     ? js_int(i.current < 0 ? 0 : 1)
           : isinf(i.end) ? js_int(0)
                          : js_number(CLAMP(i.current / i.end, 0, 1));
}

WEB_GET(Animation, ready) {
    Anim* a = ANIM;
    anim_flush(ANIM);
    sync(a);
    if (a->ready)
        return a->ready;
    a->ready      = js_promise_new(a->t.o.w->cx);
    a->ready_open = info_of(a).pending;
    if (!a->ready_open)
        js_resolve(a->t.o.w->cx, a->ready, a->t.o.self);
    return a->ready;
}

WEB_GET(Animation, finished) {
    Anim* a = ANIM;
    anim_flush(ANIM);
    sync(a);
    if (a->finished)
        return a->finished;
    AnimInfo i       = info_of(a);
    a->finished      = js_promise_new(a->t.o.w->cx);
    a->finished_open = i.state != ANIM_FINISHED || i.pending;
    if (!a->finished_open)
        js_resolve(a->t.o.w->cx, a->finished, a->t.o.self);
    return a->finished;
}

/**
 * Rejection handler that does nothing.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue ignore(JSCall* c) { return JS_UNDEFINED; }

/**
 * Drop a ready or finished promise; an open one is rejected with AbortError, unreported.
 * @param a (Anim*)
 * @param p (JSValue*)
 * @param open (bool*)
 * @return (void)
 */
static void give_up(Anim* a, JSValue* p, bool* open) {
    Web* w = a->t.o.w;
    if (*open) {
        JSValue was = *p;
        *open       = false;
        *p          = 0;
        js_promise_then(w->cx, was, JS_UNDEFINED, js_function(w->cx, S(""), ignore, 0, 0, NULL));
        js_reject(w->cx, was,
                  web_dom_exception(w, S("AbortError"), S("The user aborted a request.")));
    }
    *p = 0;
}

WEB_OP(Animation, cancel) {
    Anim* a    = ANIM;
    AnimInfo i = info_of(a);
    if (i.state != ANIM_IDLE) {
        if (i.pending)
            give_up(a, &a->ready, &a->ready_open);
        give_up(a, &a->finished, &a->finished_open);
        a->told = true;
    }
    style_anim_cancel(a->a);
    return anim_changed(ANIM);
}

#define CONTROL(name, call, msg)                                                                   \
    WEB_OP(Animation, name) {                                                                      \
        const char* exc = NULL;                                                                    \
        anim_flush(ANIM);                                                                          \
        if (!call(ANIM->a, &exc))                                                                  \
            return failed(w, exc, msg);                                                            \
        return anim_changed(ANIM);                                                                 \
    }
CONTROL(finish, style_anim_finish,
        "Cannot finish Animation with a playbackRate of 0 or an infinite target effect end.")
CONTROL(play, style_anim_play, "Cannot play reversed Animation with infinite target effect end.")
CONTROL(pause, style_anim_pause, "Cannot play reversed Animation with infinite target effect end.")
CONTROL(reverse, style_anim_reverse,
        "Cannot play reversed Animation with infinite target effect end.")

WEB_OP(Animation, commitStyles) {
    Anim* a    = ANIM;
    AnimInfo i = info_of(a);
    Effect* e  = a->effect ? web_unwrap(a->effect, WI_KeyframeEffect) : NULL;
    if (!e || !e->target)
        return web_fail(w, "InvalidStateError", "Animation does not have a target element.");
    if (e->pseudo.n)
        return web_fail(w, "NoModificationAllowedError",
                        "The styles of a pseudo-element cannot be committed.");
    Web* x;
    if (!i.target || !web_style_engine(i.target, &x))
        return web_fail(w, "InvalidStateError", "Target element is not rendered.");
    page_update_rendering(x->page);
    i = info_of(a);
    if (!i.target || !i.target->n.in_document || !i.target->n.box)
        return web_fail(w, "InvalidStateError", "Target element is not rendered.");
    style_anim_commit(a->a);
    return JS_UNDEFINED;
}

WEB_CLASS(CSSAnimation, .trace = anim_trace, .finalize = anim_finalize);
WEB_CLASS(CSSTransition, .trace = anim_trace, .finalize = anim_finalize);

WEB_GET(CSSAnimation, animationName) { return web_str(w->w, info_of(ANIM).name); }

WEB_GET(CSSTransition, transitionProperty) { return web_str(w->w, info_of(ANIM).name); }

WEB_OP(Animatable, animate) {
    const WVal* o = &w->a[1];
    Effect* e     = effect_from_args(w, ELEM, w->a[0].v, o, false);
    if (!e)
        return JS_EXCEPTION;
    StyleAnim* s = e->a;
    style_anim_ref(s);
    Anim* a       = anim_make(e->o.w, WI_Animation, s);
    a->effect     = e->o.self;
    e->anim       = a->t.o.self;
    const WVal* t = o->kind == WT_DICT ? &o->dict[WD_KeyframeAnimationOptions_timeline] : NULL;
    a->timeline   = t && t->kind == WT_IFACE ? t->v : t && t->has ? 0 : default_timeline(e->o.w);
    if (o->kind == WT_DICT &&
        !(anim_range_of(w, s, false, &o->dict[WD_KeyframeAnimationOptions_rangeStart]) &&
          anim_range_of(w, s, true, &o->dict[WD_KeyframeAnimationOptions_rangeEnd])))
        return JS_EXCEPTION;
    if (t && t->has)
        anim_bind_timeline(a);
    if (o->kind == WT_DICT && o->dict[WD_KeyframeAnimationOptions_id].has)
        set_id(a, o->dict[WD_KeyframeAnimationOptions_id].s);
    const char* exc = NULL;
    style_anim_play(s, &exc);
    sync(a);
    Web* x = a->t.o.w;
    if (!x->dead && x->page)
        page_mark_dirty(x->page);
    return a->t.o.self;
}

/**
 * Return true if root is the root of the tree that n is in.
 * @param n (const Node*)
 * @param root (const Node*)
 * @return (bool)
 */
static bool in_tree(const Node* n, const Node* root) {
    while (n->parent)
        n = n->parent;
    return n == root;
}

/**
 * root: a Document or ShadowRoot, or NULL. pseudo: only that of e, or -2 for all
 * @param w (WCall*)
 * @param x (Web*)
 * @param e (Element*)
 * @param subtree (bool)
 * @param pseudo (int)
 * @param root (const Node*)
 * @return (JSValue)
 */
static JSValue list(WCall* w, Web* x, Element* e, bool subtree, int pseudo, const Node* root) {
    JSValue out = js_array(w->cx, NULL, 0);
    if (x->dead || !x->page)
        return out;
    page_update_style(x->page);
    StyleEngine* se = anim_engine(x);
    int n           = se ? style_anims(se, e, subtree || pseudo > -2, NULL, 0) : 0;
    if (!n)
        return out;
    StyleAnim** v = xcalloc((size_t)n, sizeof *v);
    int got       = style_anims(se, e, subtree || pseudo > -2, v, n);
    for (int i = 0; i < MIN(n, got); i++) {
        AnimInfo in;
        style_anim_info(v[i], &in);
        if (pseudo > -2 && (in.target != e || in.pseudo != pseudo) &&
            !(subtree && in.pseudo == pseudo))
            continue;
        if (root && (!in.target || !in_tree(&in.target->n, root)))
            continue;
        js_array_push(w->cx, out, web_animation_js(x, v[i]));
    }
    free(v);
    return out;
}

WEB_OP(Animatable, getAnimations) {
    const WVal *d = w->a[0].dict, *p = &d[WD_GetAnimationsOptions_pseudoElement];
    Web* x;
    int pseudo = -2;
    bool found = false;
    if (p->kind == WT_STR && (x = web_of_node(NODE)) && x->page && !x->dead) {
        page_update_style(x->page);
        Element* e = style_transition_find(ELEM->n.doc, p->s, &found);
        if (found)
            return e && ELEM == doc_element(ELEM->n.doc)
                       ? list(w, x, e, d[WD_GetAnimationsOptions_subtree].b, -2, NULL)
                       : js_array(w->cx, NULL, 0);
    }
    if (p->kind == WT_STR) {
        bool unknown;
        pseudo = web_parse_pseudo(p->s, &unknown);
        if (pseudo < 0)
            return web_fail(w, "SyntaxError", "'" STR_FMT "' is not a valid pseudo-element.",
                            STR_ARG(p->s));
    }
    if (!web_style_engine(ELEM, &x))
        return js_array(w->cx, NULL, 0);
    return list(w, x, ELEM, d[WD_GetAnimationsOptions_subtree].b, pseudo, NULL);
}

WEB_OP(DocumentOrShadowRoot, getAnimations) {
    Web* x = web_of_node(NODE);
    return x->doc == NODE->doc ? list(w, x, NULL, true, -2, NODE) : js_array(w->cx, NULL, 0);
}

/**
 * finish and cancel, which the engine queues among the events of CSS animations.
 * @param w (Web*)
 * @param ev (const AnimEvent*)
 * @return (void)
 */
void web_animation_event(Web* w, const AnimEvent* ev) {
    Anim* a = w->dead ? NULL : anim_of(w, ev->anim);
    if (!a)
        return;
    bool finish  = *ev->type == 'f';
    AnimInfo i   = info_of(a);
    JSValue self = a->t.o.self;
    web_enter(w);
    if (!finish) {
        if (!a->told) {
            give_up(a, &a->ready, &a->ready_open);
            give_up(a, &a->finished, &a->finished_open);
        }
        a->told = false;
    }
    WebEvent* e = web_event_new(w, WI_AnimationPlaybackEvent, str_c(ev->type), (EventInit){0});
    Timeline* t = a->timeline ? web_unwrap(a->timeline, WI_DocumentTimeline) : NULL;
    JSValue now = t ? time_js(timeline_now(t)) : JS_NULL;
    scroll_timeline_time(a->timeline, &now);
    web_event_set(e, "currentTime", finish ? anim_time_js(w, &i, i.current) : JS_NULL);
    web_event_set(e, "timelineTime", now);
    web_dispatch(w, self, e);
    web_leave(w);
}
