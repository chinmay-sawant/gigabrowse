#include "forms.h"
#include "fetch.h"

/**
 * Task: fire pointerlockchange, or pointerlockerror, at the document.
 * @param w (Web*)
 * @param data (JSValue)
 * @param ok (void*) or NULL
 * @return (void)
 */
static void lock_event(Web* w, JSValue data, void* ok) {
    UNUSED(data);
    web_fire(w, web_wrap_node(w, &w->doc->n), ok ? S("pointerlockchange") : S("pointerlockerror"),
             (EventInit){.bubbles = true});
}

/**
 * The pointer was locked to an element of the document, or is free again, or could not be locked.
 * @param w (Web*)
 * @param ok (bool)
 * @return (void)
 */
void web_pointer_lock_event(Web* w, bool ok) {
    web_post_task(w, lock_event, JS_UNDEFINED, ok ? w : NULL, 0);
}

/**
 * Lock the pointer to an element for script.
 * @param me (Web*) the window of its document, or NULL
 * @param e (Element*)
 * @param raw (bool) movements without the acceleration of the system are asked for
 * @return (const char*) the name of the error, static, or NULL
 */
static const char* lock(Web* me, Element* e, bool raw) {
    if (!me || !me->page || me->doc != e->n.doc || !web_active(me))
        return "WrongDocumentError";
    if (!page_lock_known(me->page) && !web_recent_activation(me))
        return "NotAllowedError";
    if (raw)
        return "NotSupportedError";
    return page_lock_pointer(me->page, e);
}

WEB_OP(Element, requestPointerLock) {
    Web* me         = web_of_node(NODE);
    JSValue p       = js_promise_new(w->cx);
    const char* bad = lock(me, ELEM, w->a[0].dict[WD_PointerLockOptions_unadjustedMovement].b);
    if (!bad) {
        js_resolve(w->cx, p, JS_UNDEFINED);
        return p;
    }
    js_reject(w->cx, p, web_dom_exception(w->w, str_c(bad), S("The pointer could not be locked.")));
    web_handled(w->w, p);
    if (me && !me->dead)
        web_pointer_lock_event(me, false);
    return p;
}

WEB_OP(Document, exitPointerLock) {
    Web* me = web_of_node(NODE);
    if (me && me->page && me->doc == NODE->doc)
        page_unlock_pointer(me->page);
    return JS_UNDEFINED;
}

WEB_GET(DocumentOrShadowRoot, pointerLockElement) {
    Web* me    = web_of_node(NODE);
    Element* e = me && me->page && me->doc == NODE->doc ? page_pointer_locked(me->page) : NULL;
    return web_seen_from(w->w, e, NODE);
}
