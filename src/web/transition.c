#include "streams.h"

typedef enum { VT_DUE, VT_CALLED, VT_MOVING, VT_DONE } TransitionPhase;

typedef struct ViewTransition {
    WebObj o;
    TransitionPhase phase;
    bool called;
    int waiting;
    JSValue update;
    JSValue updated;
    JSValue ready;
    JSValue finished;
    JSValue types;
} ViewTransition;

typedef struct TypeSet {
    WebObj o;
    JSValue set;
    ViewTransition* of;
} TypeSet;

/**
 * Mark what a view transition keeps alive.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void vt_trace(JSTracer* t, void* p) {
    const ViewTransition* v = p;
    js_trace(t, v->update);
    js_trace(t, v->updated);
    js_trace(t, v->ready);
    js_trace(t, v->finished);
    js_trace(t, v->types);
}

/**
 * Mark the Set behind a set of types, and the transition it belongs to.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void types_trace(JSTracer* t, void* p) {
    js_trace(t, ((TypeSet*)p)->set);
    js_trace(t, ((TypeSet*)p)->of->o.self);
}

/**
 * Return the slot of the Set behind a set of types.
 * @param p (void*)
 * @return (JSValue*)
 */
static JSValue* types_set(void* p) { return &((TypeSet*)p)->set; }

typedef VEC(Atom) Atoms;

/**
 * js_iterate callback: collect a type.
 * @param cx (JSContext*)
 * @param item (JSValue)
 * @param ud (void*) the Atoms
 * @return (bool)
 */
static bool add_type(JSContext* cx, JSValue item, void* ud) {
    const Str s = js_is_string(item) ? js_str_atomic(cx, item) : S("none");
    if (!str_ieq(s, S("none")) && !str_ieq(str_sub(s, 0, 4), S("-ua-")))
        vec_push((Atoms*)ud, atom(s));
    return true;
}

/**
 * Tell the document which types its transition has now.
 * @param w (Web*)
 * @param v (const ViewTransition*)
 * @return (void)
 */
static void types_tell(Web* w, const ViewTransition* v) {
    if (w->transition != v || !w->page)
        return;
    const TypeSet* s = web_unwrap(v->types, WI_ViewTransitionTypeSet);
    Atoms a          = {0};
    if (!js_iterate(w->cx, s->set, add_type, &a) && js_has_exception(w->cx))
        js_take_exception(w->cx);
    if (w->transition == v && w->page)
        page_transition_types(w->page, true, a.p, (int)a.n);
    vec_free(&a);
}

/**
 * Follow a change that script made to a set of types.
 * @param w (Web*)
 * @param p (void*)
 * @return (void)
 */
static void types_changed(Web* w, void* p) { types_tell(w, ((TypeSet*)p)->of); }

WEB_CLASS(ViewTransition, .trace = vt_trace);
WEB_CLASS(ViewTransitionTypeSet, .trace = types_trace, .backing = types_set,
          .backing_changed = types_changed);
#define VT ((ViewTransition*)w->self)

/**
 * Stop showing a transition, if it is the one that is shown.
 * @param w (Web*)
 * @param v (ViewTransition*)
 * @return (void)
 */
static void put_away(Web* w, ViewTransition* v) {
    v->phase = VT_DONE;
    if (w->transition != v)
        return;
    w->transition = NULL;
    web_unkeep(w, v);
    if (!w->dead && w->page) {
        page_transition_end(w->page);
        page_transition_types(w->page, false, NULL, 0);
    }
}

static void call_update(Web* w, ViewTransition* v);

/**
 * Settle `finished` of a transition that is over as updateCallbackDone is settled, unless that is
 * still to come: then changed() or failed() does it.
 * @param w (Web*)
 * @param v (ViewTransition*)
 * @return (void)
 */
static void finish(Web* w, ViewTransition* v) {
    JSValue how;
    const int state = js_promise_state(v->updated, &how);
    if (state == 1)
        js_resolve(w->cx, v->finished, JS_UNDEFINED);
    else if (state == 2)
        js_reject(w->cx, v->finished, how);
}

/**
 * Call the callback of a transition that was skipped before its turn came.
 * @param w (Web*)
 * @param self (JSValue)
 * @param unused (void*)
 * @return (void)
 */
static void late_update(Web* w, JSValue self, void* unused) {
    UNUSED(unused);
    call_update(w, web_unwrap(self, WI_ViewTransition));
}

/**
 * End a transition before it is over: the page changes all the same, without the pictures.
 * @param w (Web*)
 * @param v (ViewTransition*)
 * @param reason (JSValue) what `ready` is rejected with, unless it is fulfilled already
 * @return (void)
 */
static void skip(Web* w, ViewTransition* v, JSValue reason) {
    if (v->phase == VT_DONE)
        return;
    const bool due = !v->called;
    put_away(w, v);
    js_reject(w->cx, v->ready, reason);
    if (due) {
        v->called = true;
        web_post_task(w, late_update, v->o.self, NULL, 0);
    }
    finish(w, v);
}

/**
 * The page has changed: show the boxes with the pictures.
 * @param w (Web*)
 * @param self (JSValue)
 * @param unused (JSValue)
 * @return (JSValue)
 */
static JSValue changed(Web* w, JSValue self, JSValue unused) {
    ViewTransition* v = web_unwrap(self, WI_ViewTransition);
    UNUSED(unused);
    js_resolve(w->cx, v->updated, JS_UNDEFINED);
    if (v->phase == VT_DONE)
        finish(w, v);
    if (v->phase == VT_DONE || w->dead || !w->page)
        return JS_UNDEFINED;
    const char* wrong = page_transition_show(w->page);
    if (wrong) {
        skip(w, v, web_dom_exception(w, S("InvalidStateError"), str_c(wrong)));
        return JS_UNDEFINED;
    }
    v->phase = VT_MOVING;
    js_resolve(w->cx, v->ready, JS_UNDEFINED);
    return JS_UNDEFINED;
}

/**
 * The callback failed.
 * @param w (Web*)
 * @param self (JSValue)
 * @param reason (JSValue)
 * @return (JSValue)
 */
static JSValue failed(Web* w, JSValue self, JSValue reason) {
    ViewTransition* v = web_unwrap(self, WI_ViewTransition);
    js_reject(w->cx, v->updated, reason);
    if (v->phase == VT_DONE)
        finish(w, v);
    else
        skip(w, v, reason);
    return JS_UNDEFINED;
}

/**
 * Let the page change itself, and go on when it has.
 * @param w (Web*)
 * @param v (ViewTransition*)
 * @return (void)
 */
static void call_update(Web* w, ViewTransition* v) {
    v->called = true;
    if (v->phase == VT_DUE)
        v->phase = VT_CALLED;
    web_enter(w);
    JSValue r = v->update ? js_call(w->cx, v->update, JS_UNDEFINED, 0, NULL) : JS_UNDEFINED;
    if (!js_is_exception(r))
        r = js_promise_resolve(w->cx, r);
    if (js_is_exception(r))
        r = web_rejected(w, js_take_exception(w->cx));
    web_react(w, r, changed, failed, v->o.self);
    web_leave(w);
}

/**
 * The pictures are taken, or there can be none.
 * @param w (Web*)
 * @param wrong (Str) empty: all is well
 * @return (void)
 */
void web_transition_taken(Web* w, Str wrong) {
    ViewTransition* v = w->transition;
    if (!v || v->phase != VT_DUE)
        return;
    if (wrong.n)
        skip(w, v, web_dom_exception(w, S("InvalidStateError"), wrong));
    else
        call_update(w, v);
    web_microtasks(w);
}

/**
 * All animations of the transition are over, or it cannot go on.
 * @param w (Web*)
 * @param wrong (Str) empty: they are over
 * @return (void)
 */
void web_transition_over(Web* w, Str wrong) {
    ViewTransition* v = w->transition;
    if (!v || (!wrong.n && v->waiting))
        return;
    if (wrong.n)
        skip(w, v,
             web_dom_exception(
                 w, v->phase == VT_CALLED ? S("TimeoutError") : S("InvalidStateError"), wrong));
    else {
        put_away(w, v);
        js_resolve(w->cx, v->finished, JS_UNDEFINED);
    }
    web_microtasks(w);
}

/**
 * Return the exception for a transition that somebody ended, or another took the place of.
 * @param w (Web*)
 * @return (JSValue)
 */
static JSValue skipped(Web* w) {
    return web_dom_exception(w, S("AbortError"), S("Transition was skipped"));
}

/**
 * Give a transition one more type.
 * @param w (Web*)
 * @param v (const ViewTransition*)
 * @param type (Str)
 * @return (bool) false when that threw
 */
static bool vt_add(Web* w, const ViewTransition* v, Str type) {
    const JSValue set = ((const TypeSet*)web_unwrap(v->types, WI_ViewTransitionTypeSet))->set;
    JSValue one       = web_str(w, type);
    return !js_is_exception(js_call(w->cx, js_get(w->cx, set, S("add")), set, 1, &one));
}

/**
 * Make a transition without types.
 * @param w (Web*)
 * @param update (JSValue) callback, or 0
 * @return (ViewTransition*) NULL when that threw
 */
static ViewTransition* vt_new(Web* w, JSValue update) {
    const JSValue set = js_construct(w->cx, js_get(w->cx, js_global(w->cx), S("Set")), 0, NULL);
    if (js_is_exception(set))
        return NULL;
    ViewTransition* v = web_obj_new(w, WI_ViewTransition, sizeof *v);
    v->update         = update;
    v->updated        = js_promise_new(w->cx);
    v->ready          = js_promise_new(w->cx);
    v->finished       = js_promise_new(w->cx);
    TypeSet* s        = web_obj_new(w, WI_ViewTransitionTypeSet, sizeof *s);
    s->set            = set;
    s->of             = v;
    v->types          = s->o.self;
    return v;
}

/**
 * Make a transition the one that is under way in a document.
 * @param w (Web*)
 * @param v (ViewTransition*)
 * @return (void)
 */
static void vt_begin(Web* w, ViewTransition* v) {
    if (w->transition)
        skip(w, w->transition, skipped(w));
    w->transition = v;
    web_keep(w, v);
}

/**
 * Make a transition between two documents and begin it.
 * @param w (Web*)
 * @param types (Str) as CSS has them
 * @return (ViewTransition*) NULL when it cannot be made
 */
static ViewTransition* vt_across(Web* w, Str types) {
    ViewTransition* v = vt_new(w, 0);
    size_t at         = 0;
    for (Atom t; v && (t = css_next_ident(types, &at));)
        if (!vt_add(w, v, atom_str(t)))
            v = NULL;
    if (js_has_exception(w->cx))
        js_take_exception(w->cx);
    if (v) {
        v->called = true;
        vt_begin(w, v);
        types_tell(w, v);
    }
    return v;
}

/**
 * Fire pageswap at a document that another one takes the place of.
 * @param w (Web*)
 * @param s (const PageSwap*)
 * @return (bool) whether pictures of it are wanted
 */
bool web_page_swap(Web* w, const PageSwap* s) {
    web_enter(w);
    if (w->transition)
        skip(w, w->transition, skipped(w));
    ViewTransition* v = s->transition ? vt_across(w, s->types) : NULL;
    WebEvent* e       = web_event_new(w, WI_PageSwapEvent, S("pageswap"), (EventInit){0});
    web_event_set(e, "activation", web_swap_activation(w, s));
    web_event_set(e, "viewTransition", v ? v->o.self : JS_NULL);
    web_dispatch(w, web_window(w), e);
    const bool on = v && !w->dead && w->transition == v;
    web_leave(w);
    return on;
}

/**
 * The transition of a document that is not shown any more goes on without it.
 * @param w (Web*)
 * @return (void)
 */
void web_page_left(Web* w) {
    ViewTransition* v = w->transition;
    if (!v || w->dead)
        return;
    web_enter(w);
    if (!v->update)
        js_resolve(w->cx, v->updated, JS_UNDEFINED);
    skip(w, v, skipped(w));
    web_leave(w);
}

/**
 * Fire pagereveal at a document that is about to be shown, and show the pictures of the one before
 * it.
 * @param w (Web*)
 * @param transition (bool) there are some, and page_transition_show can show them
 * @param types (Str)
 * @return (void)
 */
void web_page_reveal(Web* w, bool transition, Str types) {
    web_enter(w);
    ViewTransition* v = transition ? vt_across(w, types) : NULL;
    if (v)
        v->phase = VT_CALLED;
    else if (transition)
        page_transition_end(w->page);
    WebEvent* e = web_event_new(w, WI_PageRevealEvent, S("pagereveal"), (EventInit){0});
    web_event_set(e, "viewTransition", v ? v->o.self : JS_NULL);
    web_dispatch(w, web_window(w), e);
    if (v)
        changed(w, v->o.self, JS_UNDEFINED);
    web_leave(w);
}

WEB_OP(Document, startViewTransition) {
    const WVal* a = &w->a[0];
    const WVal* d = a->kind == WT_DICT ? a->dict : NULL;
    const WVal* f = d ? &d[WD_StartViewTransitionOptions_update] : a;
    Web* x        = w->w;
    const WVal* t = d ? &d[WD_StartViewTransitionOptions_types] : NULL;

    ViewTransition* v = vt_new(x, f->kind == WT_CALLBACK ? f->v : 0);
    if (!v)
        return JS_EXCEPTION;
    for (u32 i = 0; t && t->kind == WT_SEQ && i < t->seq.n; i++)
        if (!vt_add(x, v, t->seq.v[i].s))
            return JS_EXCEPTION;
    if (!x->page || x->doc != (Document*)NODE || x->dead || page_hidden(x->page)) {
        skip(x, v,
             web_dom_exception(x, S("InvalidStateError"),
                               S("Transition was skipped: the document is not visible")));
        return v->o.self;
    }
    vt_begin(x, v);
    page_transition_begin(x->page);
    types_tell(x, v);
    return v->o.self;
}

WEB_GET(Document, activeViewTransition) {
    const Web* x = w->w;
    return x->transition && x->doc == (Document*)NODE ? x->transition->o.self : JS_NULL;
}

WEB_GET(ViewTransition, updateCallbackDone) { return VT->updated; }

WEB_GET(ViewTransition, ready) { return VT->ready; }

WEB_GET(ViewTransition, finished) { return VT->finished; }

WEB_GET(ViewTransition, types) { return VT->types; }

WEB_GET(ViewTransition, transitionRoot) {
    Element* root = VT->o.w->doc ? doc_element(VT->o.w->doc) : NULL;
    return root ? web_wrap_node(w->w, &root->n) : JS_NULL;
}

WEB_OP(ViewTransition, skipTransition) {
    skip(VT->o.w, VT, skipped(VT->o.w));
    return JS_UNDEFINED;
}

/**
 * A promise that the end of a transition waits for is settled.
 * @param w (Web*)
 * @param self (JSValue)
 * @param unused (JSValue)
 * @return (JSValue)
 */
static JSValue waited(Web* w, JSValue self, JSValue unused) {
    UNUSED(w);
    UNUSED(unused);
    ((ViewTransition*)web_unwrap(self, WI_ViewTransition))->waiting--;
    return JS_UNDEFINED;
}

WEB_OP(ViewTransition, waitUntil) {
    ViewTransition* v = VT;
    v->waiting++;
    web_react(v->o.w, w->a[0].v, waited, waited, v->o.self);
    return JS_UNDEFINED;
}
