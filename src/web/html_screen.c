#include "forms.h"
#include "fetch.h"

/**
 * Return the number of elements in fullscreen, which w->fullscreen lists, the topmost last.
 * @param w (Web*)
 * @return (u32)
 */
static u32 full_count(Web* w) { return w->fullscreen ? (u32)js_length(w->cx, w->fullscreen) : 0; }

/**
 * Return fullscreen element i of the window, counted from the bottom.
 * @param w (Web*)
 * @param i (u32)
 * @return (Element*)
 */
static Element* full_at(Web* w, u32 i) {
    return (Element*)web_unwrap_node(js_get_index(w->cx, w->fullscreen, i));
}

/**
 * Return the topmost fullscreen element of the window, or NULL.
 * @param w (Web*)
 * @return (Element*)
 */
static Element* full_top(Web* w) {
    u32 n = full_count(w);
    return n ? full_at(w, n - 1) : NULL;
}

/**
 * Take e off the window's list of fullscreen elements.
 * @param w (Web*)
 * @param e (const Element*)
 * @return (void)
 */
static void full_drop(Web* w, const Element* e) {
    if (!w->fullscreen)
        return;
    JSValue left = js_array(w->cx, NULL, 0);
    for (u32 i = 0, n = full_count(w); i < n; i++)
        if (full_at(w, i) != e)
            js_array_push(w->cx, left, js_get_index(w->cx, w->fullscreen, i));
    w->fullscreen = js_length(w->cx, left) > 0 ? left : 0;
}

/**
 * Return the window of the frame around w, or NULL at the top and where it is in another process.
 * @param w (Web*)
 * @return (Web*)
 */
static Web* outer(Web* w) {
    Page* up = w->page && !page_is_root(w->page, NULL) ? page_parent(w->page) : NULL;
    return up ? page_web(up) : NULL;
}

/**
 * Return why e cannot enter fullscreen, as a static string, or NULL when it can.
 * @param w (Web*)
 * @param e (Element*)
 * @return (const char*)
 */
static const char* why_not(Web* w, Element* e) {
    if (e->ns == NS_HTML ? e->tag == T_dialog
                         : !el_is_svg(&e->n, T_svg) &&
                               !(e->ns == NS_MATHML && str_eq(atom_str(e->tag), S("math"))))
        return "The element is of a kind that cannot be in fullscreen.";
    if (!e->n.in_document || !w || w->doc != e->n.doc || !web_active(w))
        return "The element is not connected to an active document.";
    if (e->state & EL_POPOVER_OPEN)
        return "The element is showing as a popover.";
    if (!page_feature(w->page, S("fullscreen")))
        return "Disallowed by permissions policy.";
    return NULL;
}

/**
 * Fire fullscreenchange or, without ok, fullscreenerror at e, or at the document when e is gone.
 * @param w (Web*)
 * @param e (Element*)
 * @param ok (bool)
 * @return (void)
 */
static void changed(Web* w, Element* e, bool ok) {
    if (w->dead)
        return;
    bool there = e && e->n.in_document && e->n.doc == w->doc;
    web_fire(w, web_wrap_node(w, there ? &e->n : &w->doc->n),
             ok ? S("fullscreenchange") : S("fullscreenerror"),
             (EventInit){.bubbles = true, .composed = true});
}

/**
 * Make a TypeError object without throwing it.
 * @param w (Web*)
 * @param msg (const char*)
 * @return (JSValue)
 */
static JSValue type_error(Web* w, const char* msg) {
    js_throw_error(w->cx, JS_TYPE_ERROR, "%s", msg);
    return js_take_exception(w->cx);
}

/**
 * Put an element and the frames around it into fullscreen.
 * @param w (Web*)
 * @param e (Element*)
 * @return (void)
 */
static void fill(Web* w, Element* e) {
    Web* chain[32];
    Element* of[32];
    int n = 0;
    for (Web* x = w; x && x->page && n < 32; x = outer(x)) {
        of[n] = n ? page_frame_element(chain[n - 1]->page) : e;
        if (!of[n] || of[n] == full_top(x))
            break;
        chain[n++] = x;
    }
    for (int i = 0; i < n; i++) {
        Web* x = chain[i];
        full_drop(x, of[i]);
        web_popovers_hide_around(x, of[i]);
        JSValue v = web_wrap_node(x, &of[i]->n);
        if (!x->fullscreen)
            x->fullscreen = js_array(x->cx, NULL, 0);
        js_array_push(x->cx, x->fullscreen, v);
        el_set_state(of[i], EL_FULLSCREEN, false);
        el_set_state(of[i], EL_FULLSCREEN, true);
    }
    while (n-- > 0)
        if (!chain[n]->dead)
            changed(chain[n], full_top(chain[n]), true);
}

/**
 * Task: put data's element, [element, promise], and the frames around it into fullscreen.
 * @param w (Web*)
 * @param data (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void enter_task(Web* w, JSValue data, void* ud) {
    JSValue p       = js_get_index(w->cx, data, 1);
    Element* e      = (Element*)web_unwrap_node(js_get_index(w->cx, data, 0));
    const char* bad = ud ? ud : e ? why_not(web_of_node(&e->n), e) : "The element is gone.";
    if (bad) {
        changed(w, e, false);
        if (!w->dead)
            js_reject(w->cx, p, type_error(w, bad));
        return;
    }
    if (full_top(w) != e)
        fill(w, e);
    if (!w->dead)
        js_resolve(w->cx, p, JS_UNDEFINED);
}

WEB_OP(Element, requestFullscreen) {
    Web* me         = web_of_node(NODE);
    JSValue p       = js_promise_new(w->cx);
    const char* bad = why_not(me, ELEM);
    if (!bad && !web_recent_activation(me))
        bad = "API can only be initiated by a user gesture.";
    if (!bad)
        page_consume_activation(me->page);
    if (!me || me->dead) {
        js_reject(w->cx, p, type_error(w->w, "No document."));
        return p;
    }
    JSValue a[2] = {web_wrap_node(me, NODE), p};
    web_post_task(me, enter_task, js_array(w->cx, a, 2), (void*)(uintptr_t)bad, 0);
    return p;
}

/**
 * all: leaves fullscreen altogether; otherwise what was there before comes back.
 * @param w (Web*)
 * @param all (bool)
 * @return (void)
 */
static void leave(Web* w, bool all) {
    Web* top = w;
    if (all || full_count(w) <= 1)
        while (outer(top) && (all ? full_count(outer(top)) > 0 : full_count(outer(top)) == 1))
            top = outer(top);
    for (Web *x = w, *up; x; x = up) {
        up           = x == top ? NULL : outer(x);
        Element* was = full_top(x);
        while (full_count(x)) {
            Element* e = full_top(x);
            full_drop(x, e);
            el_set_state(e, EL_FULLSCREEN, false);
            if (!all)
                break;
        }
        if (was && !x->dead)
            changed(x, was, true);
    }
}

/**
 * Task: leave the topmost fullscreen element and resolve the promise p.
 * @param w (Web*)
 * @param p (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void exit_task(Web* w, JSValue p, void* ud) {
    leave(w, false);
    if (!w->dead && p && js_is_object(p))
        js_resolve(w->cx, p, JS_UNDEFINED);
}

WEB_OP(Document, exitFullscreen) {
    Web* me   = web_of_node(NODE);
    JSValue p = js_promise_new(w->cx);
    if (!me || me->dead || !web_active(me) || !full_count(me)) {
        js_reject(w->cx, p, type_error(w->w, "Document not active"));
        return p;
    }
    web_post_task(me, exit_task, p, NULL, 0);
    return p;
}

/**
 * Put an element into fullscreen for the user, or leave it when it is there.
 * @param w (Web*)
 * @param e (Element*)
 * @return (void)
 */
void web_fullscreen_toggle(Web* w, Element* e) {
    JSValue p    = js_promise_new(w->cx);
    JSValue a[2] = {web_wrap_node(w, &e->n), p};
    if (full_top(w) == e)
        web_post_task(w, exit_task, p, NULL, 0);
    else
        web_post_task(w, enter_task, js_array(w->cx, a, 2), NULL, 0);
    web_handled(w, p);
}

/**
 * Follow a frame whose document is in another process into fullscreen, or out of it.
 * @param w (Web*) around it
 * @param e (Element*) the frame
 * @param on (bool)
 * @return (void)
 */
void web_fullscreen_frame(Web* w, Element* e, bool on) {
    if ((full_top(w) == e) == on)
        return;
    web_enter(w);
    if (on)
        fill(w, e);
    else if (e->state & EL_FULLSCREEN)
        leave(w, false);
    web_leave(w);
}

/**
 * Leave fullscreen in all documents for the Escape key; false when none was in it.
 * @param w (Web*)
 * @return (bool)
 */
bool web_fullscreen_escape(Web* w) {
    if (!full_count(w))
        return false;
    Web* in = w;
    for (int i = 0; i < 32; i++) {
        Page* k = page_of_frame(full_top(in));
        Web* kw = k ? page_web(k) : NULL;
        if (!kw || !full_count(kw))
            break;
        in = kw;
    }
    web_enter(in);
    leave(in, true);
    web_leave(in);
    return true;
}

/**
 * Tell whether an element of a page is in fullscreen, for the host to give the page more room.
 * @param p (Page*)
 * @return (bool)
 */
bool page_fullscreen(Page* p) {
    Web* w = page_web(p);
    return w && full_count(w) > 0;
}

/**
 * Task: fire fullscreenchange at a document whose fullscreen element was removed.
 * @param w (Web*)
 * @param doc (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void gone_task(Web* w, JSValue doc, void* ud) {
    web_fire(w, doc, S("fullscreenchange"), (EventInit){.bubbles = true, .composed = true});
}

/**
 * End fullscreen of an element that left the document.
 * @param w (Web*)
 * @param e (Element*)
 * @return (void)
 */
void web_fullscreen_removed(Web* w, Element* e) {
    if (!(e->state & EL_FULLSCREEN))
        return;
    el_set_state(e, EL_FULLSCREEN, false);
    full_drop(w, e);
    if (!w->dead)
        web_post_task(w, gone_task, web_wrap_node(w, &w->doc->n), NULL, 0);
}

WEB_GET(Document, fullscreenEnabled) {
    Web* me = web_of_node(NODE);
    return js_bool(me && me->doc == NODE->doc && web_active(me) &&
                   page_feature(me->page, S("fullscreen")));
}

WEB_GET(Document, fullscreen) {
    Web* me = web_of_node(NODE);
    return js_bool(me && full_count(me));
}

/**
 * Return an element as a script sees it from a document or shadow root: itself, the host of the
 * shadow tree it is in, or null.
 * @param w (Web*)
 * @param e (Element*) or NULL
 * @param scope (const Node*)
 * @return (JSValue)
 */
JSValue web_seen_from(Web* w, Element* e, const Node* scope) {
    for (Node* n = e ? &e->n : NULL; n;) {
        Node* root = node_root(n);
        if (root == scope)
            return web_wrap_node(w, n);
        n = root->is_shadow_root ? &node_host(root)->n : NULL;
    }
    return JS_NULL;
}

WEB_GET(DocumentOrShadowRoot, fullscreenElement) {
    Web* me = web_of_node(NODE);
    return web_seen_from(w->w, me ? full_top(me) : NULL, NODE);
}

enum { MOUSE_ID = 1 };

/**
 * Throw NotFoundError for an unknown pointer id.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue no_pointer(WCall* w) {
    return web_fail(w, "NotFoundError", "No active pointer with the given id is found.");
}

WEB_OP(Element, setPointerCapture) {
    Web* me = web_of_node(NODE);
    if (w->a[0].i != MOUSE_ID)
        return no_pointer(w);
    if (!NODE->in_document)
        return web_fail(w, "InvalidStateError", "The element is not connected.");
    if (me && me->page && page_button_down(me->page))
        page_set_pointer_capture(me->page, ELEM);
    return JS_UNDEFINED;
}

/**
 * Tell whether e has captured the mouse.
 * @param e (Element*)
 * @return (bool)
 */
static bool captured(Element* e) {
    Web* me = web_of_node(&e->n);
    return me && me->page && page_pointer_capture(me->page) == e;
}

WEB_OP(Element, releasePointerCapture) {
    if (w->a[0].i != MOUSE_ID)
        return no_pointer(w);
    if (captured(ELEM))
        page_set_pointer_capture(web_of_node(NODE)->page, NULL);
    return JS_UNDEFINED;
}

WEB_OP(Element, hasPointerCapture) { return js_bool(w->a[0].i == MOUSE_ID && captured(ELEM)); }
