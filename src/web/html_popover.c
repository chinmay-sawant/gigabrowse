#include "forms.h"

typedef enum { L_MANUAL, L_AUTO, L_HINT, L_DIALOG, L_MODAL } LayerKind;

typedef struct Layer {
    JSValue el, invoker, focus;
    u8 kind;
    bool closing;
} Layer;

typedef struct Late {
    JSValue el;
} Late;

typedef struct Toggle {
    JSValue el, source;
    const char *was, *now;
    u32 id;
} Toggle;

struct WebLayers {
    VEC(Layer) v;
    VEC(Toggle) toggles;
    VEC(Late) late;
    u32 toggle_id;
    JSValue down, down_dialog;
    bool has_down;
};

/**
 * Return the list of open layers of a window, made on first use.
 * @param w (Web*)
 * @return (struct WebLayers*)
 */
static struct WebLayers* layers(Web* w) {
    if (!w->layers)
        w->layers = xcalloc(1, sizeof *w->layers);
    return w->layers;
}

/**
 * Return the element that opened a popover, or NULL.
 * @param popover (const Element*)
 * @return (Element*)
 */
Element* web_popover_invoker(const Element* popover) {
    const Web* w              = web_of_node((Node*)(uintptr_t)&popover->n);
    const struct WebLayers* l = w ? w->layers : NULL;
    for (size_t i = 0; l && i < l->v.n; i++) {
        const JSValue by = l->v.p[i].invoker;
        if (web_unwrap_node(l->v.p[i].el) != &popover->n)
            continue;
        Node* n = by && js_is_object(by) ? web_unwrap_node(by) : NULL;
        return n && is_el(n) ? (Element*)n : NULL;
    }
    return NULL;
}

/**
 * Mark all JS values that the open layers of w hold.
 * @param t (JSTracer*)
 * @param w (Web*)
 * @return (void)
 */
void web_layers_trace(JSTracer* t, Web* w) {
    struct WebLayers* l = w->layers;
    if (!l)
        return;
    for (size_t i = 0; i < l->v.n; i++) {
        js_trace(t, l->v.p[i].el);
        js_trace(t, l->v.p[i].invoker);
        js_trace(t, l->v.p[i].focus);
    }
    for (size_t i = 0; i < l->toggles.n; i++) {
        js_trace(t, l->toggles.p[i].el);
        js_trace(t, l->toggles.p[i].source);
    }
    for (size_t i = 0; i < l->late.n; i++)
        js_trace(t, l->late.p[i].el);
    js_trace(t, l->down);
    js_trace(t, l->down_dialog);
}

/**
 * Free the layer list of a window that goes away.
 * @param w (Web*)
 * @return (void)
 */
void web_layers_free(Web* w) {
    if (w->layers) {
        vec_free(&w->layers->v);
        vec_free(&w->layers->toggles);
        vec_free(&w->layers->late);
        free(w->layers);
        w->layers = NULL;
    }
}

/**
 * Return the layer of an open popover or dialog, or NULL; valid until the list changes.
 * @param w (Web*)
 * @param e (const Element*)
 * @return (Layer*)
 */
static Layer* layer_of(Web* w, const Element* e) {
    if (w->layers)
        for (size_t i = 0; i < w->layers->v.n; i++)
            if (web_unwrap_node(w->layers->v.p[i].el) == &e->n)
                return &w->layers->v.p[i];
    return NULL;
}

/**
 * Forget the layers whose element went to another document, maybe to end with it.
 * @param w (Web*)
 * @return (void)
 */
static void drop_moved(Web* w) {
    for (size_t i = w->layers ? w->layers->v.n : 0; i-- > 0;) {
        const Node* n = web_unwrap_node(w->layers->v.p[i].el);
        if (!n || n->doc != w->doc)
            vec_remove(&w->layers->v, i);
    }
}

/**
 * Tell whether a layer is a popover rather than a dialog.
 * @param l (const Layer*)
 * @return (bool)
 */
static bool is_popover(const Layer* l) { return l->kind <= L_HINT; }

/**
 * Take e off the list of open layers, if it is on it.
 * @param w (Web*)
 * @param e (const Element*)
 * @return (void)
 */
static void drop_layer(Web* w, const Element* e) {
    Layer* l = layer_of(w, e);
    if (l)
        vec_remove(&w->layers->v, l - w->layers->v.p);
}

/**
 * Fire a ToggleEvent (beforetoggle or toggle) at el; false when it was cancelled.
 * @param w (Web*)
 * @param el (JSValue)
 * @param type (const char*)
 * @param was (const char*)
 * @param now (const char*)
 * @param source (JSValue)
 * @param cancelable (bool)
 * @return (bool)
 */
static bool fire_toggle(Web* w, JSValue el, const char* type, const char* was, const char* now,
                        JSValue source, bool cancelable) {
    WebEvent* ev =
        web_event_new(w, WI_ToggleEvent, str_c(type), (EventInit){.cancelable = cancelable});
    web_event_set(ev, "oldState", web_str(w, str_c(was)));
    web_event_set(ev, "newState", web_str(w, str_c(now)));
    web_event_set(ev, "source", source ? source : JS_NULL);
    return web_dispatch(w, el, ev);
}

/**
 * Task: fire the queued toggle event whose id is ud, unless a later one replaced it.
 * @param w (Web*)
 * @param el (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void toggle_task(Web* w, JSValue el, void* ud) {
    struct WebLayers* l = layers(w);
    for (size_t i = 0; i < l->toggles.n; i++)
        if (l->toggles.p[i].id == (u32)(uintptr_t)ud) {
            Toggle t = l->toggles.p[i];
            vec_remove(&l->toggles, i);
            fire_toggle(w, t.el, "toggle", t.was, t.now, t.source, false);
            return;
        }
}

/**
 * Queue a toggle event for el; one still waiting is merged and keeps its old state.
 * @param w (Web*)
 * @param el (JSValue)
 * @param was (const char*)
 * @param now (const char*)
 * @param source (JSValue)
 * @return (void)
 */
static void queue_toggle(Web* w, JSValue el, const char* was, const char* now, JSValue source) {
    struct WebLayers* l = layers(w);
    for (size_t i = 0; i < l->toggles.n; i++)
        if (l->toggles.p[i].el == el) {
            was = l->toggles.p[i].was;
            vec_remove(&l->toggles, i);
            break;
        }
    u32 id = ++l->toggle_id;
    vec_push(&l->toggles, (Toggle){el, source, was, now, id});
    web_post_task(w, toggle_task, el, (void*)(uintptr_t)id, 0);
}

/**
 * Return the focused element of the window's page, or NULL.
 * @param w (Web*)
 * @return (Element*)
 */
static Element* focused(Web* w) { return w->page ? page_focused(w->page) : NULL; }

/**
 * Return the wrapper of the focused element, or null.
 * @param w (Web*)
 * @return (JSValue)
 */
static JSValue focused_js(Web* w) {
    Element* f = focused(w);
    return f ? web_wrap_node(w, &f->n) : JS_NULL;
}

/**
 * Tell whether n is top or lies in it, shadow trees included.
 * @param n (const Node*)
 * @param top (const Node*)
 * @return (bool)
 */
static bool inside(const Node* n, const Node* top) {
    for (; n; n = n->parent ? n->parent : n->is_shadow_root ? &node_host(n)->n : NULL)
        if (n == top)
            return true;
    return false;
}

/**
 * What a dialog gives the focus back to: it may be in another document of the same origin.
 * @param w (Web*)
 * @return (JSValue)
 */
static JSValue focused_anywhere(Web* w) {
    Page* p = w->page ? page_with_focus(w->page) : NULL;
    Web* o  = p && p != w->page ? page_web(p) : w;
    if (!o || o->dead || !web_same_origin(w, o))
        o = w;
    return focused_js(o);
}

/**
 * Find the first focus target in root: with the autofocus attribute, or reachable by Tab.
 * @param w (Web*)
 * @param root (Element*)
 * @param autofocus (bool)
 * @return (Element*)
 */
static Element* first_focusable(Web* w, Element* root, bool autofocus) {
    for (Node* n = node_next(&root->n, &root->n); n; n = node_next(n, &root->n))
        if (is_el(n) && (!autofocus || el_has((Element*)n, A_autofocus))) {
            Element* t = page_focus_target(w->page, (Element*)n);
            if (t && (autofocus || t != (Element*)n || page_is_focusable(w->page, t, true)))
                return t;
        }
    return NULL;
}

/**
 * "Popover or dialog focusing steps": a dialog without a better target takes the focus itself.
 * @param w (Web*)
 * @param e (Element*)
 * @param dialog (bool)
 * @return (void)
 */
static void focus_into(Web* w, Element* e, bool dialog) {
    if (!w->page || !e->n.in_document || e->n.doc != w->doc)
        return;
    page_update_rendering(w->page);
    Element* t = el_has(e, A_autofocus) ? e : first_focusable(w, e, true);
    if (!t && dialog)
        t = first_focusable(w, e, false);
    if (!t && dialog)
        t = e;
    if (dialog)
        page_autofocus_over(w->page);
    if (t)
        page_set_focus(w->page, t, true);
}

/**
 * Give the focus back to the element `to`, if it is still in a live document.
 * @param w (Web*)
 * @param to (JSValue)
 * @return (void)
 */
static void focus_back(Web* w, JSValue to) {
    Node* n = to && js_is_object(to) ? web_unwrap_node(to) : NULL;
    Web* o  = n ? web_of_node(n) : NULL;
    if (w->page && o && !o->dead && o->page && is_el(n) && n->in_document)
        page_set_focus(o->page, (Element*)n, true);
}

/**
 * Return the kind of popover e asks to be; `is` says whether it is one at all.
 * @param e (const Element*)
 * @param is (bool*)
 * @return (LayerKind)
 */
static LayerKind popover_kind(const Element* e, bool* is) {
    Str v = el_get(e, A_popover);
    *is   = v.p && e->ns == NS_HTML;
    return !v.n || str_ieq(v, S("auto")) ? L_AUTO : str_ieq(v, S("hint")) ? L_HINT : L_MANUAL;
}

/**
 * Tell whether the popover e is open.
 * @param e (const Element*)
 * @return (bool)
 */
static bool showing(const Element* e) { return e->state & EL_POPOVER_OPEN; }

/**
 * 1 go on, 0 nothing to do, -1 threw (w given)
 * @param w (WCall*)
 * @param in (const Web*) where e was; a listener may have moved it to another document
 * @param e (Element*)
 * @param want_open (bool)
 * @param forced (bool)
 * @return (int)
 */
static int valid(WCall* w, const Web* in, Element* e, bool want_open, bool forced) {
    bool is;
    popover_kind(e, &is);
    if (!is && !forced) {
        if (w)
            web_fail(w, "NotSupportedError",
                     "Not supported on elements that do not have a valid value for the 'popover' "
                     "attribute.");
        return -1;
    }
    if (showing(e) != want_open)
        return 0;
    Web* me = web_of_node(&e->n);
    if (!e->n.in_document) {
        if (w)
            web_fail(w, "InvalidStateError", "Invalid on disconnected popover elements.");
        return -1;
    }
    if (!me || me->doc != e->n.doc || in->doc != e->n.doc || !web_active(me)) {
        if (w)
            web_fail(w, "InvalidStateError",
                     "Invalid for popovers within documents that are not fully active.");
        return -1;
    }
    if (!want_open && (e->state & (EL_MODAL | EL_FULLSCREEN))) {
        if (w)
            web_fail(w, "InvalidStateError",
                     e->state & EL_MODAL ? "The dialog is already open as modal, and therefore "
                                           "cannot be opened as a popover."
                                         : "The element is already in fullscreen mode, and "
                                           "therefore cannot be opened as a popover.");
        return -1;
    }
    return 1;
}

typedef enum { HIDE_FOCUS = 1, HIDE_EVENTS = 2, HIDE_FORCED = 4 } HideFlags;

static int hide_how(WCall* wc, Web* w, Element* e, int how, JSValue source);

/**
 * "Hide a popover", for a caller with separate flags; returns what hide_how() does.
 * @param wc (WCall*)
 * @param w (Web*)
 * @param e (Element*)
 * @param focus_prev (bool)
 * @param events (bool)
 * @param source (JSValue)
 * @return (int)
 */
static int hide(WCall* wc, Web* w, Element* e, bool focus_prev, bool events, JSValue source) {
    return hide_how(wc, w, e, focus_prev | events << 1, source);
}

/**
 * Return the layer index of the innermost open auto or hint popover around n, or -1.
 * @param w (Web*)
 * @param n (const Node*)
 * @return (ptrdiff_t)
 */
static ptrdiff_t stack_index(Web* w, const Node* n) {
    for (Node* p = (Node*)(uintptr_t)n; p;
         p       = p->parent || !p->is_shadow_root ? flat_parent(p) : &node_host(p)->n)
        if (is_el(p)) {
            Layer* l = layer_of(w, (Element*)p);
            if (l && (l->kind == L_AUTO || l->kind == L_HINT))
                return l - w->layers->v.p;
        }
    return -1;
}

/**
 * Hides auto and hint popovers opened after the one at `keep` (an element, or NULL for all).
 * hints_only: leaves the auto ones.
 * @param w (Web*)
 * @param keep (Element*)
 * @param hints_only (bool)
 * @param focus_prev (bool)
 * @param events (bool)
 * @return (void)
 */
static void hide_until(Web* w, Element* keep, bool hints_only, bool focus_prev, bool events) {
    for (int guard = 0; w->layers && guard < 1000 && !w->dead; guard++) {
        Element* top = NULL;
        drop_moved(w);
        for (size_t i = w->layers->v.n; i-- > 0 && !top;) {
            Layer* l   = &w->layers->v.p[i];
            Element* e = (Element*)web_unwrap_node(l->el);
            if (e == keep)
                return;
            if ((l->kind == L_HINT || (l->kind == L_AUTO && !hints_only)) && !l->closing)
                top = e;
        }
        if (!top)
            return;
        hide(NULL, w, top, focus_prev, events, 0);
        if (showing(top))
            return;
    }
}

/**
 * Hide all auto and hint popovers opened after the innermost one that contains e.
 * @param w (Web*)
 * @param e (Element*)
 * @return (void)
 */
void web_popovers_hide_around(Web* w, Element* e) {
    if (!w->layers)
        return;
    ptrdiff_t at = stack_index(w, &e->n);
    hide_until(w, at >= 0 ? (Element*)web_unwrap_node(w->layers->v.p[at].el) : NULL, false, false,
               true);
}

/**
 * "Show popover": 1 shown, 0 nothing done, -1 refused; it throws only when wc is given.
 * @param wc (WCall*)
 * @param w (Web*)
 * @param e (Element*)
 * @param invoker (JSValue)
 * @return (int)
 */
static int show(WCall* wc, Web* w, Element* e, JSValue invoker) {
    int ok = valid(wc, w, e, false, false);
    if (ok <= 0)
        return ok;
    bool is;
    JSValue self = web_wrap_node(w, &e->n);
    static const char k_showing;
    if (*web_state(w, e, &k_showing))
        return wc ? (web_fail(wc, "InvalidStateError", "The popover is already being shown."), -1)
                  : -1;
    *web_state(w, e, &k_showing) = JS_TRUE;
    bool go = fire_toggle(w, self, "beforetoggle", "closed", "open", invoker, true);
    *web_state(w, e, &k_showing) = 0;
    if (!go)
        return 0;
    ok = valid(wc, w, e, false, false);
    if (ok <= 0)
        return ok;
    LayerKind k  = popover_kind(e, &is);
    bool restore = false;
    if (k != L_MANUAL) {
        Node* inv     = invoker && js_is_object(invoker) ? web_unwrap_node(invoker) : NULL;
        Node* up      = flat_parent(&e->n);
        ptrdiff_t a   = up ? stack_index(w, up) : -1,
                  b   = inv && !inside(inv, &e->n) ? stack_index(w, inv) : -1;
        ptrdiff_t at  = MAX(a, b);
        Element* keep = at >= 0 ? (Element*)web_unwrap_node(w->layers->v.p[at].el) : NULL;
        hide_until(w, keep, k == L_HINT, false, true);
        bool still;
        LayerKind now = popover_kind(e, &still);
        if (!still || now != k) {
            if (wc)
                web_fail(
                    wc, "InvalidStateError",
                    "The value of the popover attribute was changed while hiding the popover.");
            return -1;
        }
        ok = valid(wc, w, e, false, false);
        if (ok <= 0)
            return ok;
        restore = true;
        if (w->layers)
            for (size_t i = 0; i < w->layers->v.n; i++)
                if (w->layers->v.p[i].kind == L_AUTO || w->layers->v.p[i].kind == L_HINT)
                    restore = false;
    }
    JSValue had = focused_js(w);
    vec_push(&layers(w)->v, (Layer){.el = self, .invoker = invoker ? invoker : 0, .kind = (u8)k});
    el_set_state(e, EL_POPOVER_OPEN, true);
    focus_into(w, e, el_is(&e->n, T_dialog));
    Layer* l = layer_of(w, e);
    if (l && restore && is_popover(l))
        l->focus = had;
    queue_toggle(w, self, "closed", "open", invoker);
    return 1;
}

/**
 * "Hide popover" with HideFlags: 1 hidden, 0 nothing done, -1 refused; throws only with wc.
 * @param wc (WCall*)
 * @param w (Web*)
 * @param e (Element*)
 * @param how (int)
 * @param source (JSValue)
 * @return (int)
 */
static int hide_how(WCall* wc, Web* w, Element* e, int how, JSValue source) {
    bool focus_prev = how & HIDE_FOCUS, events = how & HIDE_EVENTS, forced = how & HIDE_FORCED;
    int ok = valid(wc, w, e, true, forced);
    if (ok <= 0)
        return ok;
    Layer* l     = layer_of(w, e);
    JSValue self = web_wrap_node(w, &e->n);
    if (l && l->closing)
        return 0;
    if (l && l->kind != L_MANUAL) {
        hide_until(w, e, false, focus_prev, events);
        ok = valid(wc, w, e, true, forced);
        if (ok <= 0)
            return ok;
        l = layer_of(w, e);
    }
    if (events) {
        if (l)
            l->closing = true;
        fire_toggle(w, self, "beforetoggle", "open", "closed", source, false);
        if (w->dead)
            return 0;
        if ((l = layer_of(w, e)))
            l->closing = false;
        ok = valid(wc, w, e, true, forced);
        if (ok <= 0)
            return ok;
        if (l && l->kind != L_MANUAL) {
            hide_until(w, e, false, focus_prev, false);
            if (!showing(e))
                return 0;
            l = layer_of(w, e);
        }
    }
    JSValue back = l ? l->focus : 0;
    bool had     = focused(w) && inside(&focused(w)->n, &e->n);
    drop_layer(w, e);
    el_set_state(e, EL_POPOVER_OPEN, false);
    if (events)
        queue_toggle(w, self, "open", "closed", source);
    if (focus_prev && had)
        focus_back(w, back);
    return 1;
}

/**
 * Return the `source` member of an options argument, or 0.
 * @param d (const WVal*)
 * @param member (int)
 * @return (JSValue)
 */
static JSValue source_of(const WVal* d, int member) {
    return d->kind == WT_DICT && d->dict[member].has ? d->dict[member].v : 0;
}

WEB_OP(HTMLElement, showPopover) {
    return show(w, web_of_node(NODE), ELEM, source_of(&w->a[0], WD_ShowPopoverOptions_source)) < 0
               ? JS_EXCEPTION
               : JS_UNDEFINED;
}

WEB_OP(HTMLElement, hidePopover) {
    return hide(w, web_of_node(NODE), ELEM, true, true, 0) < 0 ? JS_EXCEPTION : JS_UNDEFINED;
}

WEB_OP(HTMLElement, togglePopover) {
    const WVal* o = &w->a[0];
    int force     = o->kind == WT_BOOL ? o->b : -1;
    if (o->kind == WT_DICT && o->dict[WD_TogglePopoverOptions_force].has)
        force = o->dict[WD_TogglePopoverOptions_force].b;
    Web* me = web_of_node(NODE);
    int r   = 1;
    if (showing(ELEM) && force != 1)
        r = hide(w, me, ELEM, true, true, 0);
    else if (!showing(ELEM) && force != 0)
        r = show(w, me, ELEM,
                 o->kind == WT_DICT ? source_of(o, WD_TogglePopoverOptions_source) : 0);
    else
        r = valid(w, me, ELEM, showing(ELEM), false);
    return r < 0 ? JS_EXCEPTION : js_bool(showing(ELEM));
}

/**
 * The attribute has another state now: an open popover closes. Listeners may not run inside of a
 * DOM change, so this waits for the end of the operation.
 * @param w (Web*)
 * @param e (Element*)
 * @param old (Str)
 * @return (void)
 */
void web_popover_attr_changed(Web* w, Element* e, Str old) {
    if (!showing(e))
        return;
    bool is;
    LayerKind k = popover_kind(e, &is);
    Layer* l    = layer_of(w, e);
    if (is && l && l->kind == k)
        return;
    JSValue self = web_wrap_node(w, &e->n);
    vec_push(&layers(w)->late, (Late){self});
    w->rt->late_layers = true;
    if (!w->rt->ce_stack.n)
        web_layers_settle(w->rt);
}

/**
 * Close the popovers whose attribute changed, now that the DOM operation is over.
 * @param rt (WebRT*)
 * @return (void)
 */
void web_layers_settle(WebRT* rt) {
    rt->late_layers = false;
    for (size_t i = 0; i < rt->webs.n; i++) {
        Web* w = rt->webs.p[i];
        while (!w->dead && w->layers && w->layers->late.n) {
            JSValue v = w->layers->late.p[0].el;
            vec_remove(&w->layers->late, 0);
            Element* e = (Element*)web_unwrap_node(v);
            if (e)
                hide_how(NULL, w, e, HIDE_FOCUS | HIDE_EVENTS | HIDE_FORCED, 0);
        }
    }
}

static const char result_key;

typedef enum { CB_NONE, CB_REQUEST, CB_ANY } ClosedBy;

/**
 * Return the "computed closed-by state" of a dialog.
 * @param e (const Element*)
 * @return (ClosedBy)
 */
static ClosedBy closed_by(const Element* e) {
    Str v = el_get(e, ATOM("closedby"));
    if (str_ieq(v, S("any")))
        return CB_ANY;
    if (str_ieq(v, S("closerequest")))
        return CB_REQUEST;
    if (str_ieq(v, S("none")))
        return CB_NONE;
    return e->state & EL_MODAL ? CB_REQUEST : CB_NONE;
}

WEB_GET(HTMLDialogElement, closedBy) {
    static const char* const n[] = {"none", "closerequest", "any"};
    return web_str(w->w, str_c(n[closed_by(ELEM)]));
}

WEB_GET(HTMLDialogElement, returnValue) {
    JSValue v = *web_state(w->w, ELEM, &result_key);
    return v ? v : web_str(w->w, S(""));
}

WEB_SET(HTMLDialogElement, returnValue) {
    JSValue v                           = web_str(w->w, w->a[0].s);
    *web_state(w->w, ELEM, &result_key) = v;
    return JS_UNDEFINED;
}

/**
 * Return why a dialog cannot be opened, as the message of an InvalidStateError, or NULL.
 * @param w (Web*) that of e
 * @param e (Element*)
 * @param modal (bool)
 * @return (const char*)
 */
static const char* why_not_open(Web* w, Element* e, bool modal) {
    if (el_has(e, A_open))
        return modal ? "The dialog is already open as non-modal, and therefore cannot be opened as "
                       "modal."
                     : "The dialog is already open as modal, and therefore cannot be opened as "
                       "non-modal.";
    if (!modal)
        return NULL;
    if (!web_active(w) || w->doc != e->n.doc)
        return "The element is not in a fully active Document.";
    if (!e->n.in_document)
        return "The element is not in a Document.";
    if (showing(e))
        return "The dialog is already open as a Popover, and therefore cannot be opened as a modal "
               "dialog.";
    return NULL;
}

/**
 * Open a dialog, modal or not; throws only when wc is given, else a refusal is silent.
 * @param wc (WCall*)
 * @param e (Element*)
 * @param modal (bool)
 * @param source (JSValue)
 * @return (JSValue)
 */
static JSValue open_dialog(WCall* wc, Element* e, bool modal, JSValue source) {
    Web* w = web_of_node(&e->n);
    if (el_has(e, A_open) && !!(e->state & EL_MODAL) == modal)
        return JS_UNDEFINED;
    const char* why = why_not_open(w, e, modal);
    if (why)
        return wc ? web_fail(wc, "InvalidStateError", "%s", why) : JS_UNDEFINED;
    JSValue self = web_wrap_node(w, &e->n);
    if (!fire_toggle(w, self, "beforetoggle", "closed", "open", source, true))
        return JS_UNDEFINED;
    if (el_has(e, A_open) || w->dead || e->n.doc != w->doc ||
        (modal && (!e->n.in_document || showing(e))))
        return JS_UNDEFINED;
    queue_toggle(w, self, "closed", "open", source);
    JSValue had = focused_anywhere(w);
    drop_layer(w, e);
    ptrdiff_t at  = e->n.in_document ? stack_index(w, &e->n) : -1;
    Element* keep = at >= 0 ? (Element*)web_unwrap_node(w->layers->v.p[at].el) : NULL;
    vec_push(
        &layers(w)->v,
        (Layer){.el = self, .invoker = source, .focus = had, .kind = modal ? L_MODAL : L_DIALOG});
    el_set(e, A_open, S(""));
    if (modal)
        el_set_state(e, EL_MODAL, true);
    hide_until(w, keep, false, false, true);
    if (!w->dead && el_has(e, A_open))
        focus_into(w, e, true);
    return JS_UNDEFINED;
}

/**
 * Task: fire `close` at a dialog.
 * @param w (Web*)
 * @param el (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void close_task(Web* w, JSValue el, void* ud) {
    web_fire(w, el, S("close"), (EventInit){0});
}

/**
 * "Close the dialog" with an optional result (0: keep the old one) and give the focus back.
 * @param w (Web*)
 * @param e (Element*)
 * @param result (JSValue)
 * @param source (JSValue)
 * @return (void)
 */
static void close_dialog(Web* w, Element* e, JSValue result, JSValue source) {
    if (!el_has(e, A_open))
        return;
    JSValue self = web_wrap_node(w, &e->n);
    fire_toggle(w, self, "beforetoggle", "open", "closed", source, false);
    if (w->dead || !el_has(e, A_open))
        return;
    queue_toggle(w, self, "open", "closed", source);
    Layer* l   = layer_of(w, e);
    bool modal = e->state & EL_MODAL, had = focused(w) && inside(&focused(w)->n, &e->n);
    JSValue back = l && !is_popover(l) ? l->focus : 0;
    if (l && !is_popover(l))
        drop_layer(w, e);
    el_set_state(e, EL_MODAL, false);
    el_remove_attr(e, A_open);
    if (result)
        *web_state(w, e, &result_key) = result;
    if (modal || had)
        focus_back(w, back);
    web_post_task(w, close_task, self, NULL, 0);
}

/**
 * List a dialog as open because its open attribute was set directly.
 * @param w (Web*)
 * @param e (Element*)
 * @return (void)
 */
void web_dialog_opened(Web* w, Element* e) {
    if (!layer_of(w, e))
        vec_push(&layers(w)->v, (Layer){.el = web_wrap_node(w, &e->n), .kind = L_DIALOG});
}

/**
 * removeAttribute("open"): without this a page would stay inert under a dialog that nobody sees
 * @param w (Web*)
 * @param e (Element*)
 * @return (void)
 */
void web_dialog_attr_removed(Web* w, Element* e) {
    Layer* l = layer_of(w, e);
    if (!l || is_popover(l))
        return;
    drop_layer(w, e);
    el_set_state(e, EL_MODAL, false);
}

/**
 * "Request to close": fire cancel and close the dialog unless a listener prevents it.
 * @param w (Web*)
 * @param e (Element*)
 * @param result (JSValue)
 * @param source (JSValue)
 * @return (void)
 */
static void request_close(Web* w, Element* e, JSValue result, JSValue source) {
    if (!el_has(e, A_open) || !e->n.in_document || !web_active(w))
        return;
    JSValue self = web_wrap_node(w, &e->n);
    static const char k;
    if (*web_same(w, e, WI_Element, &k))
        return;
    *web_same(w, e, WI_Element, &k) = JS_TRUE;
    bool go = web_fire(w, self, S("cancel"), (EventInit){.cancelable = true});
    *web_same(w, e, WI_Element, &k) = 0;
    if (go && !w->dead)
        close_dialog(w, e, result, source);
}

WEB_OP(HTMLDialogElement, show) { return open_dialog(w, ELEM, false, 0); }

WEB_OP(HTMLDialogElement, showModal) { return open_dialog(w, ELEM, true, 0); }

WEB_OP(HTMLDialogElement, close) {
    close_dialog(web_of_node(NODE), ELEM, w->a[0].has ? web_str(w->w, w->a[0].s) : 0, 0);
    return JS_UNDEFINED;
}

WEB_OP(HTMLDialogElement, requestClose) {
    request_close(web_of_node(NODE), ELEM, w->a[0].has ? web_str(w->w, w->a[0].s) : 0, 0);
    return JS_UNDEFINED;
}

/**
 * Close the dialog around a form with method=dialog; result counts only when has is set.
 * @param w (Web*)
 * @param d (Element*)
 * @param result (Str)
 * @param has (bool)
 * @param submitter (Element*)
 * @return (void)
 */
void web_dialog_submit(Web* w, Element* d, Str result, bool has, Element* submitter) {
    close_dialog(w, d, has ? web_str(w, result) : 0,
                 submitter ? web_wrap_node(w, &submitter->n) : 0);
}

/**
 * e is not in the document any more.
 * @param w (Web*)
 * @param e (Element*)
 * @return (void)
 */
void web_overlay_removed(Web* w, Element* e) {
    if (!(e->state & (EL_MODAL | EL_POPOVER_OPEN)) && !layer_of(w, e))
        return;
    Layer* l = layer_of(w, e);
    if (l && (l->kind == L_AUTO || l->kind == L_HINT))
        hide_until(w, e, false, false, false);
    drop_layer(w, e);
    if (e->state & (EL_MODAL | EL_POPOVER_OPEN))
        el_set_state(e, EL_MODAL | EL_POPOVER_OPEN, false);
}

/**
 * Handle Escape: leave fullscreen or close the top layer; false when nothing took it.
 * @param p (Page*)
 * @return (bool)
 */
bool web_dialog_close_request(Page* p) {
    Web* w = page_web(p);
    if (!w)
        return false;
    if (web_fullscreen_escape(w))
        return true;
    if (!w->layers)
        return false;
    drop_moved(w);
    for (size_t i = w->layers->v.n; i-- > 0;) {
        Layer* l   = &w->layers->v.p[i];
        Element* e = (Element*)web_unwrap_node(l->el);
        if (l->kind == L_MANUAL)
            continue;
        if (l->kind == L_DIALOG && closed_by(e) == CB_NONE)
            return false;
        web_enter(w);
        if (is_popover(l))
            hide(NULL, w, e, true, true, 0);
        else if (closed_by(e) != CB_NONE)
            request_close(w, e, 0, 0);
        web_leave(w);
        return true;
    }
    return false;
}

static Element* controls_popover(Web* w, Element* button);

/**
 * Return the index of the topmost popover the click belongs to, by lying in it or its button.
 * @param w (Web*)
 * @param target (Node*)
 * @return (ptrdiff_t)
 */
static ptrdiff_t clicked(Web* w, Node* target) {
    ptrdiff_t best = target ? stack_index(w, target) : -1;
    for (Node* n = target; n; n = flat_parent(n))
        if (el_is(n, T_button) || el_is(n, T_input)) {
            Element* t = controls_popover(w, (Element*)n);
            Layer* l   = t ? layer_of(w, t) : NULL;
            if (l && (l->kind == L_AUTO || l->kind == L_HINT))
                best = MAX(best, l - w->layers->v.p);
        }
    return best;
}

/**
 * Return the topmost dialog if a click outside may close it and this click is outside, else 0.
 * @param w (Web*)
 * @param target (Node*)
 * @param m (const MouseInfo*)
 * @return (JSValue)
 */
static JSValue dialog_hit(Web* w, Node* target, const MouseInfo* m) {
    for (size_t i = w->layers->v.n; i-- > 0;) {
        Layer* l = &w->layers->v.p[i];
        if (is_popover(l))
            continue;
        Element* e = (Element*)web_unwrap_node(l->el);
        Box* b     = box_of(&e->n);
        Rect r     = b ? box_page_rect(b, true) : (Rect){0};
        f32 sx = 0, sy = 0;
        page_scroll_pos(w->page, &sx, &sy);
        bool in = target && inside(target, &e->n);
        if (in && target == &e->n)
            in = m->x + sx >= r.x && m->x + sx < r.x + r.w && m->y + sy >= r.y &&
                 m->y + sy < r.y + r.h;
        return in || closed_by(e) != CB_ANY ? 0 : l->el;
    }
    return 0;
}

/**
 * "Light dismiss": close what a mouse press and its release were both outside of.
 * @param p (Page*)
 * @param target (Node*)
 * @param m (const MouseInfo*)
 * @param down (bool)
 * @return (void)
 */
void web_light_dismiss(Page* p, Node* target, const MouseInfo* m, bool down) {
    Web* w = page_web(p);
    if (!w || !w->layers)
        return;
    drop_moved(w);
    struct WebLayers* l = w->layers;
    ptrdiff_t at        = clicked(w, target);
    JSValue pop = at >= 0 ? l->v.p[at].el : JS_NULL, dlg = m ? dialog_hit(w, target, m) : 0;
    if (down) {
        l->down        = pop;
        l->down_dialog = dlg;
        l->has_down    = true;
        return;
    }
    bool same        = l->has_down && l->down == pop,
         same_dialog = l->has_down && dlg && l->down_dialog == dlg;
    l->has_down      = false;
    l->down = l->down_dialog = 0;
    web_enter(w);
    if (same)
        hide_until(w, js_is_null(pop) ? NULL : (Element*)web_unwrap_node(pop), false, false, true);
    if (same_dialog && !w->dead) {
        Element* e = (Element*)web_unwrap_node(dlg);
        if (e)
            request_close(w, e, 0, 0);
    }
    web_leave(w);
}

/**
 * Read an element reference property such as popoverTargetElement; NULL when it is null, or when
 * a getter of the page gives what the browser would not.
 * @param w (Web*)
 * @param b (Element*)
 * @param prop (const char*)
 * @return (Element*)
 */
static Element* ref(Web* w, Element* b, const char* prop) {
    JSValue v = js_get(w->cx, web_wrap_node(w, &b->n), str_c(prop));
    if (js_is_exception(v)) {
        js_take_exception(w->cx);
        return NULL;
    }
    Node* n = js_is_object(v) ? web_unwrap_node(v) : NULL;
    return n && is_el(n) && n->doc == b->n.doc ? (Element*)n : NULL;
}

/**
 * Return the popover that button b opens or closes, or NULL.
 * @param w (Web*)
 * @param b (Element*)
 * @return (Element*)
 */
static Element* controls_popover(Web* w, Element* b) {
    if (web_el_disabled(b))
        return NULL;
    if (b->tag == T_button && el_has(b, ATOM("commandfor"))) {
        Element* t = ref(w, b, "commandForElement");
        if (t)
            return str_ends(el_get(b, ATOM("command")), S("-popover")) ? t : NULL;
    }
    return ref(w, b, "popoverTargetElement");
}

/**
 * Carry out a built-in command of a button on its commandForElement.
 * @param w (Web*)
 * @param b (Element*) the button
 * @param t (Element*)
 * @param c (Str) a command that fits t
 * @return (void)
 */
static void run_command(Web* w, Element* b, Element* t, Str c) {
    JSValue self = web_wrap_node(w, &b->n);
    if (str_eq(c, S("show-popover")) || (str_eq(c, S("toggle-popover")) && !showing(t)))
        show(NULL, w, t, self);
    else if (str_ends(c, S("-popover")))
        hide(NULL, w, t, true, true, self);
    else if (str_eq(c, S("show-modal")))
        open_dialog(NULL, t, true, self);
    else {
        JSValue r = el_has(b, A_value) ? web_empty_str(w, el_get(b, A_value)) : 0;
        if (str_eq(c, S("close")))
            close_dialog(w, t, r, self);
        else
            request_close(w, t, r, self);
    }
}

/**
 * Fire `command` at the commandForElement of a button and do what the command says.
 * @param w (Web*)
 * @param b (Element*) the button
 * @param t (Element*)
 * @return (void)
 */
static void invoke_command(Web* w, Element* b, Element* t) {
    JSValue self = web_wrap_node(w, &b->n);
    JSValue cv   = js_get(w->cx, self, S("command"));
    Arena a      = {0};
    Str c        = js_to_str(w->cx, cv, &a);
    bool is, custom = str_starts(c, S("--"));
    popover_kind(t, &is);
    bool fits = custom || (is && str_ends(c, S("-popover"))) ||
                (el_is(&t->n, T_dialog) && (str_eq(c, S("show-modal")) || str_eq(c, S("close")) ||
                                            str_eq(c, S("request-close"))));
    if (c.n && fits) {
        JSValue tv   = web_wrap_node(w, &t->n);
        WebEvent* ev = web_event_new(w, WI_CommandEvent, S("command"),
                                     (EventInit){.cancelable = true, .composed = true});
        web_event_set(ev, "command", cv);
        web_event_set(ev, "source", self);
        if (web_dispatch(w, tv, ev) && !w->dead && t->n.in_document && !custom)
            run_command(w, b, t, c);
    }
    arena_free(&a);
}

/**
 * Run the command or popover target of a clicked button; false when it has neither.
 * @param w (Web*)
 * @param b (Element*)
 * @param hit (const Node*)
 * @return (bool)
 */
bool web_invoke_button(Web* w, Element* b, const Node* hit) {
    Element* t = b->tag == T_button ? ref(w, b, "commandForElement") : NULL;
    if (t) {
        invoke_command(w, b, t);
        return true;
    }
    t = ref(w, b, "popoverTargetElement");
    if (!t)
        return false;
    if (hit && t != b && inside(hit, &t->n) && inside(&t->n, &b->n))
        return true;
    JSValue self = web_wrap_node(w, &b->n);
    Str act      = el_get(b, ATOM("popovertargetaction"));
    if (showing(t)) {
        if (!str_ieq(act, S("show")))
            hide(NULL, w, t, true, true, self);
    } else if (!str_ieq(act, S("hide")))
        show(NULL, w, t, self);
    return true;
}

static const char told_key;

/**
 * Tell whether n is another open <details> with this name.
 * @param n (Node*)
 * @param d (const Element*)
 * @param name (Str)
 * @return (bool)
 */
static bool group_member(Node* n, const Element* d, Str name) {
    return n != &d->n && el_is(n, T_details) && el_has((Element*)n, A_open) &&
           str_eq(el_get((Element*)n, A_name), name);
}

/**
 * The parser and innerHTML make details that are open from the start.
 * @param w (Web*)
 * @param d (Element*)
 * @return (void)
 */
void web_details_inserted(Web* w, Element* d) {
    JSValue* told = web_state(w, d, &told_key);
    if (!*told) {
        *told = JS_TRUE;
        queue_toggle(w, web_wrap_node(w, &d->n), "closed", "open", 0);
    }
    Str name = el_get(d, A_name);
    if (!name.n)
        return;
    Node* root = node_root(&d->n);
    for (Node* n = root; n; n = node_next(n, root))
        if (group_member(n, d, name)) {
            el_remove_attr(d, A_open);
            return;
        }
}

/**
 * Queue the toggle event of a <details> and, when it opened, close the others of its name.
 * @param w (Web*)
 * @param d (Element*)
 * @param open (bool)
 * @return (void)
 */
void web_details_changed(Web* w, Element* d, bool open) {
    *web_state(w, d, &told_key) = JS_TRUE;
    queue_toggle(w, web_wrap_node(w, &d->n), open ? "closed" : "open", open ? "open" : "closed", 0);
    Str name = el_get(d, A_name);
    if (!open || !name.n)
        return;
    Node* root = node_root(&d->n);
    for (Node* n = root; n; n = node_next(n, root))
        if (group_member(n, d, name)) {
            el_remove_attr((Element*)n, A_open);
            break;
        }
}

/**
 * Close a <details> that got a new name when another one of that name is open.
 * @param w (Web*)
 * @param d (Element*)
 * @return (void)
 */
void web_details_named(Web* w, Element* d) {
    Str name = el_get(d, A_name);
    if (!name.n || !el_has(d, A_open))
        return;
    Node* root = node_root(&d->n);
    for (Node* n = root; n; n = node_next(n, root))
        if (group_member(n, d, name)) {
            el_remove_attr(d, A_open);
            return;
        }
}
