#include "event.h"

/**
 * Return the listener list of an object, or NULL when it is not an EventTarget.
 * @param self (void*)
 * @param id (WebIfaceId)
 * @return (WebListeners*)
 */
WebListeners* web_listeners(void* self, WebIfaceId id) {
    if (!self || id == WI_NONE || !(web_ifaces[id].flags & WIF_TARGET))
        return NULL;
    if (!web_is_a(id, WI_Node))
        return &((WebTarget*)self)->ls;
    Node* n = self;
    return n->type == NODE_ATTR ? &((AttrNode*)n)->ls : &nodex(n)->ls;
}

/**
 * Call fn for what listens to an event target.
 * @param v (JSValue)
 * @param fn (void (*)(void* ud, const WebHeard* h))
 * @param ud (void*)
 * @return (void)
 */
void web_each_listener(JSValue v, void (*fn)(void* ud, const WebHeard* h), void* ud) {
    const WebIfaceId id    = web_unwrap(v, WI_Node) ? WI_Node : WI_EventTarget;
    const WebListeners* ls = web_listeners(web_unwrap(v, id), id);
    for (u32 i = 0; ls && i < ls->n; i++) {
        const WebListener* l = &ls->p[i];
        const WebHeard h     = {.type    = atom_str(l->type),
                                .capture = l->capture,
                                .passive = l->passive,
                                .once    = l->once,
                                .fn      = js_is_object(l->fn) ? l->fn : JS_UNDEFINED};
        fn(ud, &h);
    }
}

/**
 * Mark the callbacks and signals in a listener list.
 * @param t (JSTracer*)
 * @param ls (WebListeners*)
 * @return (void)
 */
void web_listeners_trace(JSTracer* t, WebListeners* ls) {
    for (u32 i = 0; i < ls->n; i++) {
        js_trace(t, ls->p[i].fn);
        if (ls->p[i].signal_js)
            js_trace(t, ls->p[i].signal_js);
    }
}

/**
 * Free the handler text and URL a listener owns.
 * @param l (WebListener*)
 * @return (void)
 */
static void listener_drop(WebListener* l) {
    free((char*)l->code.p);
    free((char*)l->url.p);
}

/**
 * Free a listener list and leave it empty.
 * @param ls (WebListeners*)
 * @return (void)
 */
void web_listeners_free(WebListeners* ls) {
    for (u32 i = 0; i < ls->n; i++)
        listener_drop(&ls->p[i]);
    free(ls->p);
    *ls = (WebListeners){0};
}

/**
 * Remove all listeners and handlers of a target.
 * @param w (Web*)
 * @param self (void*)
 * @param id (WebIfaceId)
 * @return (void)
 */
void web_erase_listeners(Web* w, void* self, WebIfaceId id) {
    WebListeners* ls = web_listeners(self, id);
    if (!ls || !ls->n)
        return;
    web_listeners_free(ls);
    web_target_observed(w, self, id, 0, true);
}

/**
 * Remember that a listener for this event type was once added.
 * @param rt (WebRT*)
 * @param type (Atom)
 * @return (void)
 */
static void note_type(WebRT* rt, Atom type) {
    if (!map_has(&rt->event_types, atom_str(type)))
        map_set(&rt->event_types, atom_str(type), rt);
}

/**
 * Tell whether a listener for this event type was ever added in the runtime.
 * @param w (Web*)
 * @param type (Str)
 * @return (bool)
 */
bool web_has_listener(Web* w, Str type) { return map_has(&w->rt->event_types, type); }

/**
 * Append a listener under a fresh id; the pointer is valid until the list changes.
 * @param w (Web*)
 * @param ls (WebListeners*)
 * @param l (WebListener)
 * @return (WebListener*)
 */
static WebListener* append(Web* w, WebListeners* ls, WebListener l) {
    static _Thread_local u32 ids;
    l.id    = ++ids;
    l.world = w->rt->world;
    note_type(w->rt, l.type);
    if (UNLIKELY(str_eq(atom_str(l.type), S("gamepadconnected"))))
        web_pads_heard(w);
    if (!(ls->n & (ls->n - 1)) || !ls->p)
        ls->p = xreallocarray(ls->p, ls->n ? ls->n * 2 : 1, sizeof *ls->p);
    ls->p[ls->n] = l;
    return &ls->p[ls->n++];
}

/**
 * Find a listener by id; NULL when it was removed.
 * @param ls (WebListeners*)
 * @param id (u32)
 * @return (WebListener*)
 */
static WebListener* by_id(WebListeners* ls, u32 id) {
    for (u32 i = 0; i < ls->n; i++)
        if (ls->p[i].id == id)
            return &ls->p[i];
    return NULL;
}

/**
 * Remove the i-th listener.
 * @param ls (WebListeners*)
 * @param i (u32)
 * @return (void)
 */
static void remove_at(WebListeners* ls, u32 i) {
    listener_drop(&ls->p[i]);
    memmove(&ls->p[i], &ls->p[i + 1], (ls->n - i - 1) * sizeof *ls->p);
    ls->n--;
    if (ls->n && !(ls->n & (ls->n - 1)))
        ls->p = xreallocarray(ls->p, ls->n, sizeof *ls->p);
}

WEB_CLASS(EventTarget, .trace = NULL);

WEB_CTOR(EventTarget) {
    WebTarget* t = web_obj_new_ctor(w, sizeof *t);
    return t ? t->o.self : JS_EXCEPTION;
}

/**
 * Tell whether scrolling waits for the listeners of an event type.
 * @param type (Str)
 * @return (bool)
 */
static bool holds_scrolling(Str type) {
    return str_eq(type, S("touchstart")) || str_eq(type, S("touchmove")) ||
           str_eq(type, S("wheel")) || str_eq(type, S("mousewheel"));
}

/**
 * DOM "default passive value" for an event type on a target.
 * @param w (Web*)
 * @param self (void*)
 * @param id (WebIfaceId)
 * @param type (Str)
 * @return (bool)
 */
static bool default_passive(Web* w, void* self, WebIfaceId id, Str type) {
    if (!holds_scrolling(type))
        return false;
    if (id == WI_Window)
        return true;
    if (!web_is_a(id, WI_Node))
        return false;
    Node* n     = self;
    Document* d = n->doc;
    return n == &d->n || (doc_element(d) && n == &doc_element(d)->n) ||
           (doc_body(d) && n == &doc_body(d)->n);
}

typedef struct AbortRemove {
    JSValue target;
    u32 id;
} AbortRemove;

/**
 * Abort algorithm of the signal option: remove listener id ud from the target keep.
 * @param w (Web*)
 * @param ud (void*)
 * @param keep (JSValue)
 * @return (void)
 */
static void remove_on_abort(Web* w, void* ud, JSValue keep) {
    u32 id = (u32)(uintptr_t)ud;
    u32 c;
    WebListeners* ls = web_listeners(js_opaque_any(keep, &c), web_iface_of(keep));
    if (ls)
        for (u32 i = 0; i < ls->n; i++)
            if (ls->p[i].id == id) {
                remove_at(ls, i);
                return;
            }
}

/**
 * passive -1: the default for this type and target. sig may be NULL.
 * @param w (Web*)
 * @param target (JSValue)
 * @param type (Atom)
 * @param fn (JSValue)
 * @param capture (bool)
 * @param passive (int)
 * @param once (bool)
 * @param sig (WebSignal*)
 * @return (void)
 */
void web_listen(Web* w, JSValue target, Atom type, JSValue fn, bool capture, int passive, bool once,
                WebSignal* sig) {
    u32 c;
    void* self       = js_opaque_any(target, &c);
    WebIfaceId id    = web_iface_of(target);
    WebListeners* ls = web_listeners(self, id);
    if (!ls)
        return;
    for (u32 i = 0; i < ls->n; i++)
        if (ls->p[i].fn == fn && ls->p[i].type == type && ls->p[i].capture == capture &&
            !ls->p[i].handler)
            return;
    if (passive < 0)
        passive = default_passive(w, self, id, atom_str(type));
    WebListener* l =
        append(w, ls,
               (WebListener){
                   .type = type, .fn = fn, .capture = capture, .once = once, .passive = passive});
    if (sig) {
        l->signal_js = web_obj_js(sig);
        web_signal_add(sig, remove_on_abort, (void*)(uintptr_t)l->id, target);
    }
    web_target_observed(w, self, id, type, false);
}

WEB_OP(EventTarget, addEventListener) {
    Atom type     = atom(w->a[0].s);
    JSValue fn    = w->a[1].v;
    const WVal* o = &w->a[2];
    bool capture = o->kind == WT_BOOL && o->b, once = false;
    int passive    = -1;
    WebSignal* sig = NULL;
    if (o->kind == WT_DICT) {
        capture = o->dict[WD_AddEventListenerOptions_capture].b;
        once    = o->dict[WD_AddEventListenerOptions_once].b;
        if (o->dict[WD_AddEventListenerOptions_passive].has)
            passive = o->dict[WD_AddEventListenerOptions_passive].b;
        if (o->dict[WD_AddEventListenerOptions_signal].has)
            sig = o->dict[WD_AddEventListenerOptions_signal].p;
    }
    if ((sig && web_signal_aborted(sig)) || js_is_nullish(fn))
        return JS_UNDEFINED;
    web_listen(w->w, w->this_val, type, fn, capture, passive, once, sig);
    return JS_UNDEFINED;
}

WEB_OP(EventTarget, removeEventListener) {
    Atom type        = atom(w->a[0].s);
    const WVal* o    = &w->a[2];
    bool capture     = o->kind == WT_BOOL
                           ? o->b
                           : o->kind == WT_DICT && o->dict[WD_EventListenerOptions_capture].b;
    WebListeners* ls = web_listeners(w->self, web_iface_of(w->this_val));
    for (u32 i = 0; i < ls->n; i++)
        if (ls->p[i].fn == w->a[1].v && ls->p[i].type == type && ls->p[i].capture == capture &&
            !ls->p[i].handler) {
            remove_at(ls, i);
            break;
        }
    return JS_UNDEFINED;
}

WEB_OP(EventTarget, dispatchEvent) {
    WebEvent* e = w->a[0].p;
    if (e->dispatching || !e->initialized)
        return web_fail(w, "InvalidStateError",
                        e->dispatching ? "The event is already being dispatched."
                                       : "The event provided is uninitialized.");
    e->trusted = false;
    return js_bool(web_dispatch(w->w, w->this_val, e));
}

/**
 * Window-reflecting handlers of body and frameset live on the Window.
 * @param type (Str)
 * @return (bool)
 */
static bool window_reflecting(Str type) {
    static const char* const t[] = {"blur",
                                    "error",
                                    "focus",
                                    "load",
                                    "resize",
                                    "scroll",
                                    "afterprint",
                                    "beforeprint",
                                    "beforeunload",
                                    "hashchange",
                                    "languagechange",
                                    "message",
                                    "messageerror",
                                    "offline",
                                    "online",
                                    "pagehide",
                                    "pagereveal",
                                    "pageshow",
                                    "pageswap",
                                    "popstate",
                                    "rejectionhandled",
                                    "storage",
                                    "unhandledrejection",
                                    "unload"};
    for (size_t i = 0; i < ARRAY_LEN(t); i++)
        if (str_eq(str_c(t[i]), type))
            return true;
    return false;
}

/**
 * Return the list an on* handler belongs to, moving *self and *id to the window if need be.
 * @param w (Web*)
 * @param self (void**)
 * @param id (WebIfaceId*)
 * @param type (Str)
 * @return (WebListeners*)
 */
static WebListeners* handler_home(Web* w, void** self, WebIfaceId* id, Str type) {
    if (web_is_a(*id, WI_Element)) {
        Node* n = *self;
        if ((el_is(n, T_body) || el_is(n, T_frameset)) && window_reflecting(type)) {
            Web* nw = web_of_node(n);
            if (!nw || nw->doc != n->doc)
                return NULL;
            *self = nw;
            *id   = WI_Window;
        }
    }
    return web_listeners(*self, *id);
}

/**
 * The event an on... handler is for: only the prefixed ones have capitals in their type.
 * @param s (Str)
 * @return (Atom)
 */
static Atom handler_event(Str s) {
    static const char* const odd[] = {"webkitAnimationEnd", "webkitAnimationIteration",
                                      "webkitAnimationStart", "webkitTransitionEnd"};
    if (s.n > 6 && s.p[0] == 'w' && s.p[1] == 'e')
        for (int i = 0; i < 4; i++)
            if (str_ieq(s, str_c(odd[i])))
                return atom(str_c(odd[i]));
    return atom(s);
}

/**
 * Find the event handler that a world has for a type; NULL when there is none.
 * @param ls (WebListeners*)
 * @param type (Atom)
 * @param world (const Web*) as WebRT.world
 * @return (WebListener*)
 */
static WebListener* find_handler(WebListeners* ls, Atom type, const Web* world) {
    if (ls)
        for (u32 i = 0; i < ls->n; i++)
            if (ls->p[i].handler && ls->p[i].type == type && ls->p[i].world == world)
                return &ls->p[i];
    return NULL;
}

/**
 * Give up the text of a handler and set it to null.
 * @param l (WebListener*)
 * @return (void)
 */
static void drop_code(WebListener* l) {
    free((char*)l->code.p);
    free((char*)l->url.p);
    l->code = l->url = (Str){0};
    l->fn            = JS_NULL;
}

/**
 * Compiles the attribute text of l. Its scope chain is element, its form, document.
 * @param w (Web*)
 * @param self (void*)
 * @param id (WebIfaceId)
 * @param l (WebListener*)
 * @return (JSValue)
 */
static JSValue compile_handler(Web* w, void* self, WebIfaceId id, WebListener* l) {
    if (!l->code.p)
        return l->fn;
    Str code = l->code, url = l->url;
    int line    = l->line;
    u32 lid     = l->id;
    Element* el = l->from;
    if (el)
        w = web_doc(el->n.doc)->w;
    if (!web_may_run_scripts(el ? el->n.doc : w->doc))
        return JS_NULL;
    Element* of = el ? el : id == WI_Window ? doc_body(w->doc) : NULL;
    if (w->page && !page_csp_inline(w->page, CSP_INLINE_HANDLER, of, code)) {
        drop_code(l);
        return JS_NULL;
    }
    l->code = l->url = (Str){0};
    l->fn            = JS_NULL;
    JSContext* cx    = w->cx;
    char name[80];
    snprintf(name, sizeof name, "on" STR_FMT, STR_ARG(atom_str(l->type)));
    bool err = (id == WI_Window || web_is_a(id, WI_WorkerGlobalScope)) && l->type == ATOM("error");
    Str params[5] = {S("event"), S("source"), S("lineno"), S("colno"), S("error")};
    JSValue scopes[3];
    int nscopes = 0;
    if (el) {
        scopes[nscopes++] = web_wrap_node(w, &el->n.doc->n);
        JSValue form      = web_form_owner_js(w, el);
        if (js_is_object(form))
            scopes[nscopes++] = form;
        scopes[nscopes++] = web_wrap_node(w, &el->n);
    }
    JSValue fn = js_compile_function_in(cx, str_c(name), params, err ? 5 : 1, code, url, line,
                                        scopes, nscopes);
    if (js_is_exception(fn)) {
        web_report_pending(w);
        fn = JS_NULL;
    }
    free((char*)code.p);
    free((char*)url.p);
    l = by_id(web_listeners(self, id), lid);
    if (l)
        l->fn = fn;
    return fn;
}

/**
 * Return the value of an on* attribute, compiling its text on first use.
 * @param w (Web*)
 * @param self (void*)
 * @param id (WebIfaceId)
 * @param m (const WebMember*)
 * @return (JSValue)
 */
JSValue web_handler_get(Web* w, void* self, WebIfaceId id, const WebMember* m) {
    WebListeners* ls = handler_home(w, &self, &id, str_c(m->str));
    WebListener* l   = find_handler(ls, handler_event(str_c(m->str)), w->rt->world);
    if (!l)
        return JS_NULL;
    return compile_handler(id == WI_Window ? (Web*)self : w, self, id, l);
}

/**
 * Set an on* attribute from script.
 * @param w (Web*)
 * @param self (void*)
 * @param id (WebIfaceId)
 * @param m (const WebMember*)
 * @param fn (JSValue)
 * @return (void)
 */
void web_handler_set(Web* w, void* self, WebIfaceId id, const WebMember* m, JSValue fn) {
    web_handler_put(w, self, id, handler_event(str_c(m->str)), fn);
}

/**
 * Set or, for null, remove the handler of an event type.
 * @param w (Web*)
 * @param self (void*)
 * @param id (WebIfaceId)
 * @param type (Atom)
 * @param fn (JSValue)
 * @return (void)
 */
void web_handler_put(Web* w, void* self, WebIfaceId id, Atom type, JSValue fn) {
    WebListeners* ls = handler_home(w, &self, &id, atom_str(type));
    if (!ls)
        return;
    WebListener* l = find_handler(ls, type, w->rt->world);
    if (js_is_nullish(fn)) {
        if (l)
            remove_at(ls, (u32)(l - ls->p));
    } else if (l) {
        listener_drop(l);
        l->code = l->url = (Str){0};
        l->from          = NULL;
        l->fn            = fn;
    } else
        append(w, ls,
               (WebListener){.type    = type,
                             .fn      = fn,
                             .handler = true,
                             .passive = default_passive(w, self, id, atom_str(type))});
    web_target_observed(w, self, id, type, true);
}

/**
 * All on* content attributes: 1 on every element, 2 on body and frameset.
 * @return (const Map*)
 */
static const Map* handler_names(void) {
    static const u16 where[] = {WI_HTMLElement, WI_SVGElement, WI_MathMLElement, WI_HTMLBodyElement,
                                WI_HTMLFrameSetElement};
    static Map names;
    if (!names.n)
        for (size_t i = 0; i < ARRAY_LEN(where); i++)
            for (int k = 0; k < web_ifaces[where[i]].nmembers; k++) {
                const WebMember* m = &web_ifaces[where[i]].members[k];
                if (m->kind == WM_HANDLER)
                    map_set(&names, str_c(m->name),
                            (void*)(uintptr_t)(((uintptr_t)map_get(&names, str_c(m->name))) |
                                               (i < 3 ? 1 : 2)));
            }
    return &names;
}

/**
 * Tell whether name is an on* content attribute of any element.
 * @param name (Str)
 * @return (bool)
 */
bool web_handler_known(Str name) { return map_get(handler_names(), name); }

/**
 * Call each for every on* content attribute.
 * @param each (void (*)(void* ud, Str name))
 * @param ud (void*)
 * @return (void)
 */
void web_handler_names(void (*each)(void* ud, Str name), void* ud) {
    const Map* m = handler_names();
    for (size_t i = 0; i < m->cap; i++)
        if (m->ents[i].used && m->ents[i].val)
            each(ud, m->ents[i].key);
}

/**
 * Tell whether "on" + type is a handler attribute of this element.
 * @param e (Element*)
 * @param type (Str)
 * @return (bool)
 */
static bool is_handler_name(Element* e, Str type) {
    char name[64];
    if (type.n > 60)
        return false;
    snprintf(name, sizeof name, "on" STR_FMT, STR_ARG(type));
    uintptr_t k = (uintptr_t)map_get(handler_names(), str_c(name));
    return k & 1 || (k & 2 && (el_is(&e->n, T_body) || el_is(&e->n, T_frameset)));
}

/**
 * Take over a change of an on* content attribute; without value.p it was removed.
 * @param w (Web*)
 * @param e (Element*)
 * @param a (const Attr*)
 * @return (void)
 */
void web_handler_attr(Web* w, Element* e, const Attr* a) {
    Str type = atom_str(a->local);
    type     = str_sub(type, 2, type.n);
    if (!is_handler_name(e, type))
        return;
    if (w->home) {
        Web* was = web_world_set(w->rt, NULL);
        web_handler_attr(w->home, e, a);
        w->rt->world = was;
        return;
    }
    void* self       = e;
    WebIfaceId id    = web_node_iface(&e->n);
    WebListeners* ls = handler_home(w, &self, &id, type);
    if (!ls)
        return;
    Atom t         = handler_event(type);
    WebListener* l = find_handler(ls, t, NULL);
    if (!a->value.p) {
        if (l)
            remove_at(ls, (u32)(l - ls->p));
        web_target_observed(w, self, id, t, true);
        return;
    }
    if (!l)
        l = append(w, ls,
                   (WebListener){.type    = t,
                                 .fn      = JS_NULL,
                                 .handler = true,
                                 .passive = default_passive(w, self, id, atom_str(t))});
    listener_drop(l);
    l->code = (Str){str_dupz(a->value), a->value.n};
    l->url  = (Str){str_dupz(e->n.doc->url), e->n.doc->url.n};
    l->line = 1;
    l->from = self == e ? e : NULL;
    web_target_observed(w, self, id, t, true);
}

/**
 * Take over the on* attributes the parser gave an element, once per element.
 * @param w (Web*)
 * @param e (Element*)
 * @return (void)
 */
void web_note_handlers(Web* w, Element* e) {
    for (size_t i = 0; i < e->attrs.n; i++) {
        const Attr* a = &e->attrs.p[i];
        Str n         = atom_str(a->local);
        if (n.n < 3 || n.p[0] != 'o' || n.p[1] != 'n' || a->ns_uri)
            continue;
        NodeX* x = nodex(&e->n);
        if (x->handlers_noted)
            return;
        void* self       = e;
        WebIfaceId id    = web_node_iface(&e->n);
        WebListeners* ls = handler_home(w, &self, &id, str_sub(n, 2, n.n));
        if (self != e || !find_handler(ls, handler_event(str_sub(n, 2, n.n)), NULL))
            web_handler_attr(w, e, a);
    }
    if (nodex_get(&e->n))
        nodex(&e->n)->handlers_noted = true;
}

/**
 * Set the text of an on* attribute's handler, as if the attribute had changed.
 * @param w (Web*)
 * @param e (Element*)
 * @param attr (Str)
 * @param code (Str)
 * @return (void)
 */
void web_inline_handler_changed(Web* w, Element* e, Str attr, Str code) {
    web_handler_attr(w, e, &(Attr){.name = atom(attr), .local = atom(attr), .value = code});
}

/**
 * Mark the targets, attribute values and path of an event.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void event_trace(JSTracer* t, void* p) {
    WebEvent* e = p;
    js_trace(t, e->target);
    js_trace(t, e->related);
    js_trace(t, e->current);
    js_trace(t, e->load_target);
    for (int i = 0; i < e->nslots; i++)
        js_trace(t, e->slots[i]);
    for (size_t i = 0; i < e->views.n; i++)
        js_trace(t, e->views.p[i]);
    if (e->path)
        for (size_t i = 0; i < e->path->n; i++) {
            PathItem* x = &e->path->p[i];
            js_trace(t, x->item);
            js_trace(t, x->target);
            js_trace(t, x->related);
        }
}

/**
 * Free the attribute slots and mouse data of an event.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void event_finalize(JSRuntime* rt, void* p) {
    WebEvent* e = p;
    free(e->slots);
    free(e->mouse);
    vec_free(&e->views);
    free((char*)e->from_origin.p);
}

WEB_CLASS(Event, .trace = event_trace, .finalize = event_finalize);

/**
 * Return the init dictionary of an event interface, or NULL.
 * @param id (WebIfaceId)
 * @return (const WebDict*)
 */
static const WebDict* init_dict(WebIfaceId id) {
    const WebIface* i = &web_ifaces[id];
    if (!i->ctor_nsigs || i->ctor_sigs[0].nargs < 2 || i->ctor_sigs[0].args[1].t->kind != WT_DICT)
        return NULL;
    return &web_dicts[i->ctor_sigs[0].args[1].t->ref];
}

/**
 * Fill the attribute slots of an event from its converted init dictionary.
 * @param w (Web*)
 * @param e (WebEvent*)
 * @param init (const WVal*)
 * @return (void)
 */
static void fill_slots(Web* w, WebEvent* e, const WVal* init) {
    const WebDict* d = init_dict(e->o.iface);
    if (!d)
        return;
    for (u32 k = e->o.iface; k != WI_NONE; k = web_ifaces[k].parent)
        for (int i = 0; i < web_ifaces[k].nmembers; i++) {
            const WebMember* m = &web_ifaces[k].members[i];
            if (m->kind != WM_EVSLOT)
                continue;
            int at = m->slot_src;
            if (at >= d->n || strcmp(d->m[at].name, m->name))
                for (at = 0; at < d->n && strcmp(d->m[at].name, m->name); at++) {
                }
            if (at < d->n)
                e->slots[web_ifaces[k].slot_base + m->slot] = web_js(w, &init[at], d->m[at].t);
        }
}

/**
 * Set the common fields of an event and its slots to undefined.
 * @param w (Web*)
 * @param e (WebEvent*)
 * @param type (Str)
 * @param bubbles (bool)
 * @param cancelable (bool)
 * @param composed (bool)
 * @return (void)
 */
static void event_init(Web* w, WebEvent* e, Str type, bool bubbles, bool cancelable,
                       bool composed) {
    e->type        = atom(type);
    e->bubbles     = bubbles;
    e->cancelable  = cancelable;
    e->composed    = composed;
    e->initialized = true;
    e->time        = web_perf_now(w);
    e->nslots      = web_ifaces[e->o.iface].nslots;
    e->slots       = xcalloc(e->nslots, sizeof(JSValue));
    for (int i = 0; i < e->nslots; i++)
        e->slots[i] = JS_UNDEFINED;
}

/**
 * Implement new XEvent(type, init) for all event interfaces.
 * @param w (WCall*)
 * @return (JSValue)
 */
JSValue web_event_constructor(WCall* w) {
    WebEvent* e = web_obj_new_ctor(w, sizeof *e);
    if (!e)
        return JS_EXCEPTION;
    const WVal* d = w->a[1].dict;
    event_init(w->w, e, w->a[0].s, d[WD_EventInit_bubbles].b, d[WD_EventInit_cancelable].b,
               d[WD_EventInit_composed].b);
    fill_slots(w->w, e, d);
    web_event_constructed(w->w, e, d);
    return e->o.self;
}

/**
 * Create a trusted event whose attributes have the defaults of its dictionary.
 * @param w (Web*)
 * @param id (WebIfaceId)
 * @param type (Str)
 * @param i (EventInit)
 * @return (WebEvent*)
 */
WebEvent* web_event_new(Web* w, WebIfaceId id, Str type, EventInit i) {
    WebEvent* e = web_obj_new(w, id, sizeof *e);
    event_init(w, e, type, i.bubbles, i.cancelable, i.composed);
    e->trusted       = true;
    const WebDict* d = init_dict(id);
    if (d) {
        WCall c = {.cx = w->cx, .w = w, .iface = &web_ifaces[id]};
        WVal* m = arena_array(&c.ar, WVal, d->n + 1);
        for (int k = 0; k < d->n; k++) {
            const WebDictMember* x = &d->m[k];
            JSValue v              = x->dk == WD_NULL    ? JS_NULL
                                     : x->dk == WD_TRUE  ? JS_TRUE
                                     : x->dk == WD_FALSE ? JS_FALSE
                                     : x->dk == WD_NUM   ? js_number(x->num)
                                                         : JS_UNDEFINED;
            m[k]                   = (WVal){.v = JS_UNDEFINED, .kind = WT_ANY, .has = true};
            if (x->dk == WD_STR) {
                m[k].kind = WT_STR;
                m[k].s    = str_c(x->str);
            } else if (x->dk == WD_EMPTY && x->t->kind == WT_SEQ)
                m[k].kind = WT_SEQ;
            else
                m[k].v = v;
        }
        fill_slots(w, e, m);
        arena_free(&c.ar);
    }
    return e;
}

/**
 * Return the slot of an event attribute, or NULL.
 * @param e (WebEvent*)
 * @param attr (const char*)
 * @return (JSValue*)
 */
static JSValue* slot_of(WebEvent* e, const char* attr) {
    for (u32 k = e->o.iface; k != WI_NONE; k = web_ifaces[k].parent)
        for (int i = 0; i < web_ifaces[k].nmembers; i++) {
            const WebMember* m = &web_ifaces[k].members[i];
            if (m->kind == WM_EVSLOT && !strcmp(m->name, attr))
                return &e->slots[web_ifaces[k].slot_base + m->slot];
        }
    return NULL;
}

/**
 * Return v, or null when it is not set.
 * @param v (JSValue)
 * @return (JSValue)
 */
static JSValue or_null(JSValue v) { return v ? v : JS_NULL; }

/**
 * Tell whether the event has a `source` that is retargeted (toggle, command).
 * @param e (const WebEvent*)
 * @return (bool)
 */
static bool has_source(const WebEvent* e) {
    return e->o.iface == WI_ToggleEvent || e->o.iface == WI_CommandEvent;
}

/**
 * Set an attribute of an event by its IDL name.
 * @param e (WebEvent*)
 * @param attr (const char*)
 * @param v (JSValue)
 * @return (void)
 */
void web_event_set(WebEvent* e, const char* attr, JSValue v) {
    if (!strcmp(attr, "relatedTarget")) {
        e->related = js_is_nullish(v) ? 0 : v;
        return;
    }
    JSValue* s = slot_of(e, attr);
    if (s)
        *s = v;
    else
        LOGW("web", "%s has no attribute %s", web_ifaces[e->o.iface].name, attr);
}

/**
 * Return an attribute of an event by its IDL name; undefined when it has none.
 * @param e (WebEvent*)
 * @param attr (const char*)
 * @return (JSValue)
 */
JSValue web_event_get(WebEvent* e, const char* attr) {
    JSValue* s = slot_of(e, attr);
    return s ? *s : JS_UNDEFINED;
}

#define EV ((WebEvent*)w->self)

WEB_CTOR(Event) { return web_event_constructor(w); }

WEB_GET(Event, type) { return web_atom(w->w, EV->type); }

WEB_GET(Event, target) { return or_null(EV->target); }

WEB_GET(Event, srcElement) { return or_null(EV->target); }

WEB_GET(Event, currentTarget) { return or_null(EV->current); }

WEB_GET(Event, eventPhase) { return js_int(EV->phase); }

WEB_OP(Event, stopPropagation) {
    EV->stop = true;
    return JS_UNDEFINED;
}

WEB_GET(Event, cancelBubble) { return js_bool(EV->stop); }

WEB_SET(Event, cancelBubble) {
    if (w->a[0].b)
        EV->stop = true;
    return JS_UNDEFINED;
}

WEB_OP(Event, stopImmediatePropagation) {
    EV->stop = EV->stop_now = true;
    return JS_UNDEFINED;
}

WEB_GET(Event, bubbles) { return js_bool(EV->bubbles); }

WEB_GET(Event, cancelable) { return js_bool(EV->cancelable); }

/**
 * DOM "set the canceled flag", which needs a cancelable event and no passive listener.
 * @param e (WebEvent*)
 * @return (void)
 */
static void cancel(WebEvent* e) {
    if (e->cancelable && !e->passive)
        e->canceled = true;
}

WEB_GET(Event, returnValue) { return js_bool(!EV->canceled); }

WEB_SET(Event, returnValue) {
    if (!w->a[0].b)
        cancel(EV);
    return JS_UNDEFINED;
}

WEB_OP(Event, preventDefault) {
    cancel(EV);
    return JS_UNDEFINED;
}

WEB_GET(Event, defaultPrevented) { return js_bool(EV->canceled); }

WEB_GET(Event, composed) { return js_bool(EV->composed); }

WEB_GET(Event, isTrusted) { return js_bool(EV->trusted); }

WEB_GET(Event, timeStamp) { return js_number(EV->time); }

/**
 * Implement initEvent(); false, and nothing changed, during dispatch.
 * @param e (WebEvent*)
 * @param type (Str)
 * @param bubbles (bool)
 * @param cancelable (bool)
 * @return (bool)
 */
bool web_event_reinit(WebEvent* e, Str type, bool bubbles, bool cancelable) {
    if (e->dispatching)
        return false;
    e->initialized = true;
    e->stop = e->stop_now = e->canceled = e->trusted = false;
    e->target                                        = 0;
    e->type                                          = atom(type);
    e->bubbles                                       = bubbles;
    e->cancelable                                    = cancelable;
    return true;
}

WEB_OP(Event, initEvent) {
    web_event_reinit(EV, w->a[0].s, w->a[1].b, w->a[2].b);
    return JS_UNDEFINED;
}

WEB_OP(Event, composedPath) {
    WebEvent* e = EV;
    JSValue out = js_array(w->cx, NULL, 0);
    if (!e->path || !e->path->n || !e->current)
        return out;
    struct WebPath* p = e->path;
    void* at          = js_opaque_any(e->current, NULL);
    if (web_iface_of(e->current) == WI_Window)
        at = js_opaque_any(vec_last(p).item, NULL);
    i64 cur   = -1;
    int level = 0, cur_level = 0;
    for (i64 i = (i64)p->n - 1; i >= 0; i--) {
        if (p->p[i].root_of_closed)
            level++;
        if (js_opaque_any(p->p[i].item, NULL) == at) {
            cur       = i;
            cur_level = level;
            break;
        }
        if (p->p[i].slot_in_closed)
            level--;
    }
    if (cur < 0)
        return out;
    u8* use  = xcalloc(p->n, 1);
    use[cur] = 1;
    level    = cur_level;
    int max  = cur_level;
    for (i64 i = cur - 1; i >= 0; i--) {
        if (p->p[i].root_of_closed)
            level++;
        if (level <= max)
            use[i] = 1;
        if (p->p[i].slot_in_closed) {
            level--;
            if (level < max)
                max = level;
        }
    }
    level = max = cur_level;
    for (size_t i = (size_t)cur + 1; i < p->n; i++) {
        if (p->p[i].slot_in_closed)
            level++;
        if (level <= max)
            use[i] = 1;
        if (p->p[i].root_of_closed) {
            level--;
            if (level < max)
                max = level;
        }
    }
    for (size_t i = 0; i < p->n; i++)
        if (use[i])
            js_array_push(w->cx, out, web_world_view(w->w, p->p[i].item));
    free(use);
    return out;
}

/**
 * Return the node of a JS value, or NULL.
 * @param v (JSValue)
 * @return (Node*)
 */
static Node* node_of(JSValue v) { return v ? web_unwrap_node(v) : NULL; }

/**
 * Tell whether the tree root is a shadow-including inclusive ancestor of n, which may be NULL.
 * @param root (const Node*)
 * @param n (Node*)
 * @return (bool)
 */
static bool encloses(const Node* root, Node* n) {
    while (n) {
        Node* r = node_root(n);
        if (r == root)
            return true;
        Element* h = r->is_shadow_root ? node_host(r) : NULL;
        n          = h ? &h->n : NULL;
    }
    return false;
}

/**
 * DOM "retarget": the JS value of a as seen from b (NULL for a non-node).
 * @param w (Web*)
 * @param a (JSValue)
 * @param b (Node*)
 * @return (JSValue)
 */
static JSValue retarget(Web* w, JSValue a, Node* b) {
    for (;;) {
        Node* n = node_of(a);
        if (!n)
            return a;
        Node* root = node_root(n);
        if (!root->is_shadow_root || encloses(root, b))
            return a;
        a = web_wrap_node(w, &node_host(root)->n);
    }
}

/**
 * Return what the document may know of an element: itself, or the outermost host around it.
 * @param w (Web*)
 * @param e (Element*)
 * @return (JSValue)
 */
JSValue web_outermost(Web* w, Element* e) { return retarget(w, web_wrap_node(w, &e->n), NULL); }

/**
 * DOM "get the parent" of an event target; 0 at the end of the path.
 * @param w (Web*)
 * @param v (JSValue)
 * @param e (WebEvent*)
 * @param first (JSValue)
 * @return (JSValue)
 */
static JSValue get_parent(Web* w, JSValue v, WebEvent* e, JSValue first) {
    Node* n = node_of(v);
    if (!n)
        return web_idb_parent(v);
    if (n->type == NODE_ATTR)
        return 0;
    if (n->type == NODE_DOCUMENT) {
        static Atom load;
        if (!load)
            load = ATOM("load");
        Web* dw = web_of_node(n);
        return e->type == load || !dw || dw->dead || dw->doc != (Document*)n ? 0 : web_window(dw);
    }
    if (n->is_shadow_root) {
        if (!e->composed) {
            Node* f = node_of(first);
            if (f && node_root(f) == n)
                return 0;
        }
        return web_wrap_node(w, &node_host(n)->n);
    }
    Element* slot = slot_assigned(n);
    if (slot)
        return web_wrap_node(w, &slot->n);
    return n->parent ? web_wrap_node(w, n->parent) : 0;
}

/**
 * DOM "append to an event path"; target is 0 where the event is not at its target.
 * @param p (struct WebPath*)
 * @param item (JSValue)
 * @param target (JSValue)
 * @param related (JSValue)
 * @param in_closed (bool)
 * @return (void)
 */
static void path_push(struct WebPath* p, JSValue item, JSValue target, JSValue related,
                      bool in_closed) {
    Node* n     = node_of(item);
    bool closed = n && n->is_shadow_root && ((ShadowRoot*)n)->closed;
    vec_push(p, (PathItem){item, target, related, closed, in_closed, false});
}

/**
 * Call a function or the handleEvent method of an object; exceptions are returned.
 * @param w (Web*)
 * @param l (WebListener*)
 * @param cur (JSValue)
 * @param e (WebEvent*)
 * @param found (bool*)
 * @return (JSValue)
 */
static JSValue call_listener(Web* w, WebListener* l, JSValue cur, WebEvent* e, bool* found) {
    JSContext* cx = w->cx;
    JSValue fn = l->fn, ev = e->o.self, that = cur;
    *found = true;
    if (!js_is_function(fn)) {
        that = fn;
        fn   = js_get(cx, fn, S("handleEvent"));
        if (js_is_exception(fn))
            return fn;
        if (!js_is_function(fn))
            return js_throw_error(cx, JS_TYPE_ERROR,
                                  "The 'handleEvent' property of the listener is not callable.");
    }
    return js_call(cx, fn, that, 1, &ev);
}

/**
 * HTML "event handler processing algorithm"; exceptions are returned.
 * @param w (Web*)
 * @param fn (JSValue)
 * @param cur (JSValue)
 * @param e (WebEvent*)
 * @param id (WebIfaceId)
 * @return (JSValue)
 */
static JSValue call_handler(Web* w, JSValue fn, JSValue cur, WebEvent* e, WebIfaceId id) {
    JSContext* cx = w->cx;
    if (!js_is_function(fn))
        return JS_UNDEFINED;
    bool err = e->o.iface == WI_ErrorEvent &&
               (id == WI_Window || web_is_a(id, WI_WorkerGlobalScope)) && e->type == ATOM("error");
    JSValue args[5] = {e->o.self};
    if (err) {
        args[0] = web_event_get(e, "message");
        args[1] = web_event_get(e, "filename");
        args[2] = web_event_get(e, "lineno");
        args[3] = web_event_get(e, "colno");
        args[4] = web_event_get(e, "error");
    }
    JSValue r = js_call(cx, fn, cur, err ? 5 : 1, args);
    if (js_is_exception(r))
        return r;
    if (e->o.iface == WI_BeforeUnloadEvent && e->type == ATOM("beforeunload")) {
        if (!js_is_nullish(r)) {
            cancel(e);
            JSValue s = js_to_string(cx, r);
            if (js_is_exception(s))
                return s;
            web_beforeunload_value(w, e, s);
        }
        return JS_UNDEFINED;
    }
    if (err ? r == JS_TRUE : r == JS_FALSE)
        cancel(e);
    return JS_UNDEFINED;
}

/**
 * The realm a callback belongs to: its functions report errors and see window.event there.
 * @param w (Web*)
 * @param fn (JSValue)
 * @return (Web*)
 */
Web* web_fn_realm(Web* w, JSValue fn) {
    JSContext* cx = js_is_function(fn) ? js_function_realm(w->cx, fn) : NULL;
    Web* r        = cx ? web_of(cx) : NULL;
    return r && !r->dead ? r : w;
}

/**
 * Call a listener with the event and the current target as its world sees them; exceptions are
 * returned.
 * @param lw (Web*) the realm of the callback
 * @param world (Web*) see WebListener
 * @param fn (JSValue)
 * @param handler (bool)
 * @param cur (JSValue)
 * @param e (WebEvent*)
 * @param id (WebIfaceId)
 * @return (JSValue)
 */
static JSValue call_in_world(Web* lw, Web* world, JSValue fn, bool handler, JSValue cur,
                             WebEvent* e, WebIfaceId id) {
    WebRT* rt       = lw->rt;
    Web* made_in    = e->o.w->home ? e->o.w : NULL;
    WebEvent* seen  = e;
    WebListener tmp = {.fn = fn};
    bool found;
    if (UNLIKELY(world != made_in)) {
        Web* to = world ? world : e->o.w->home;
        seen    = web_event_view(to, e);
        cur     = seen->current;
        if (to != lw && !world)
            to = lw;
    }
    Web* was = web_world_set(rt, world);
    JSValue r =
        handler ? call_handler(lw, fn, cur, seen, id) : call_listener(lw, &tmp, cur, seen, &found);
    rt->world = was;
    if (seen != e)
        web_event_viewed(e, seen);
    return r;
}

/**
 * DOM "inner invoke": call the listeners for type and phase; true if there was one.
 * @param w (Web*)
 * @param cur (JSValue)
 * @param self (void*)
 * @param id (WebIfaceId)
 * @param e (WebEvent*)
 * @param type (Atom)
 * @param capture (bool)
 * @param hide_event (bool)
 * @return (bool)
 */
static bool invoke_list(Web* w, JSValue cur, void* self, WebIfaceId id, WebEvent* e, Atom type,
                        bool capture, bool hide_event) {
    WebListeners* ls = web_listeners(self, id);
    if (!ls || !ls->n)
        return false;
    u32 ids[32], *all = ids, n = 0;
    if (ls->n > 32)
        all = xmalloc(ls->n * sizeof(u32));
    for (u32 i = 0; i < ls->n; i++)
        if (ls->p[i].type == type && ls->p[i].capture == capture)
            all[n++] = ls->p[i].id;
    bool found = false;
    for (u32 i = 0; i < n; i++) {
        ls             = web_listeners(js_opaque_any(cur, NULL), id);
        WebListener* l = ls ? by_id(ls, all[i]) : NULL;
        if (!l)
            continue;
        JSValue r, fn;
        if (l->handler) {
            Web* hw = id == WI_Window ? (Web*)self : w;
            fn      = compile_handler(hw, self, id, l);
            if (js_is_nullish(fn))
                continue;
        } else
            fn = l->fn;
        found   = true;
        Web* lw = web_fn_realm(w, fn);
        Web* tw = web_is_a(id, WI_Node)               ? web_of_node(self)
                  : web_ifaces[id].flags & WIF_GLOBAL ? self
                                                      : ((WebObj*)self)->w;
        if (!web_active(lw) || !web_active(tw))
            continue;
        JSValue saved = lw->event;
        if (!hide_event)
            lw->event = e->o.self;
        bool handler = false, passive = false;
        Web* world = l->world;
        ls         = web_listeners(js_opaque_any(cur, NULL), id);
        l          = ls ? by_id(ls, all[i]) : NULL;
        if (l) {
            handler = l->handler;
            passive = l->passive;
            if (l->once)
                remove_at(ls, (u32)(l - ls->p));
        }
        e->passive = passive;
        r          = call_in_world(lw, world, fn, handler, cur, e, id);
        if (js_is_exception(r)) {
            web_report_pending(lw);
            e->threw = true;
        }
        e->passive = false;
        web_after_callback(w);
        lw->event = saved;
        if (e->stop_now)
            break;
    }
    if (all != ids)
        free(all);
    return found;
}

/**
 * Call the listeners that the same window has in its other worlds; true if there was one.
 * @param w (Web*)
 * @param self (Web*) the window that is in the path
 * @param e (WebEvent*)
 * @param capture (bool)
 * @return (bool)
 */
static bool invoke_worlds(Web* w, Web* self, WebEvent* e, bool capture) {
    Web* home  = self->home ? self->home : self;
    bool found = false;
    for (size_t i = 0; i <= home->worlds.n && !e->stop_now; i++) {
        Web* x = i ? home->worlds.p[i - 1] : home;
        if (x != self && !x->dead)
            found |= invoke_list(w, web_window(x), x, WI_Window, e, e->type, capture, false);
    }
    return found;
}

/**
 * DOM "invoke" for one path item, with a second try under the legacy prefixed type.
 * @param w (Web*)
 * @param e (WebEvent*)
 * @param at (size_t)
 * @param capture (bool)
 * @return (void)
 */
static void invoke(Web* w, WebEvent* e, size_t at, bool capture) {
    struct WebPath* p = e->path;
    for (size_t i = at + 1; i-- > 0;)
        if (p->p[i].target) {
            e->target = e->load_target ? e->load_target : p->p[i].target;
            break;
        }
    if (has_source(e))
        *slot_of(e, "source") = or_null(p->p[at].related);
    else
        e->related = p->p[at].related;
    if (e->stop)
        return;
    JSValue cur = p->p[at].item;
    u32 cls;
    void* self = js_opaque_any(cur, &cls);
    if (!self)
        return;
    WebIfaceId id = web_iface_of(cur);
    e->current    = cur;
    bool hide     = p->p[at].in_shadow;
    bool found    = invoke_list(w, cur, self, id, e, e->type, capture, hide);
    if (id == WI_Window)
        found |= invoke_worlds(w, self, e, capture);
    if (found || !e->trusted)
        return;
    static _Thread_local Atom from[5], to[5];
    if (!from[0]) {
        static const char* const names[5][2] = {{"animationend", "webkitAnimationEnd"},
                                                {"animationiteration", "webkitAnimationIteration"},
                                                {"animationstart", "webkitAnimationStart"},
                                                {"transitionend", "webkitTransitionEnd"},
                                                {"wheel", "mousewheel"}};
        for (int i = 0; i < 5; i++) {
            from[i] = atom(str_c(names[i][0]));
            to[i]   = atom(str_c(names[i][1]));
        }
    }
    for (int i = 0; i < 5; i++)
        if (e->type == from[i]) {
            e->type = to[i];
            invoke_list(w, cur, self, id, e, to[i], capture, hide);
            e->type = from[i];
        }
}

/**
 * Tell whether a node is in a shadow tree; false for NULL and Attr nodes.
 * @param n (Node*)
 * @return (bool)
 */
static bool in_shadow_tree(Node* n) {
    return n && n->type != NODE_ATTR && node_root(n)->is_shadow_root;
}

/**
 * Take node as the one whose activation behavior runs if none is chosen yet and it has one.
 * @param chosen (Element**)
 * @param node (Node*)
 * @return (void)
 */
static void choose_activation(Element** chosen, Node* node) {
    if (!*chosen && node && is_el(node) && web_activation_target((Element*)node))
        *chosen = (Element*)node;
}

/**
 * Collect the event path from target up; returns the element to activate, or NULL.
 * @param w (Web*)
 * @param e (WebEvent*)
 * @param target (JSValue)
 * @param related0 (JSValue)
 * @param path (struct WebPath*)
 * @return (Element*)
 */
static Element* build_path(Web* w, WebEvent* e, JSValue target, JSValue related0,
                           struct WebPath* path) {
    static _Thread_local Atom click;
    if (!click)
        click = ATOM("click");
    bool is_click       = web_is_a(e->o.iface, WI_MouseEvent) && e->type == click;
    Element* activation = NULL;
    Node* tn            = node_of(target);
    path_push(path, target, target, related0 ? retarget(w, related0, tn) : 0, false);
    path->p[0].in_shadow = in_shadow_tree(tn);
    if (is_click)
        choose_activation(&activation, tn);
    bool slottable = tn && slot_assigned(tn), slot_closed = false;
    JSValue tgt = target, parent = get_parent(w, target, e, target);
    while (parent) {
        Node* pn = node_of(parent);
        if (slottable) {
            Node* r     = node_root(pn);
            slot_closed = r->is_shadow_root && ((ShadowRoot*)r)->closed;
        }
        slottable       = pn && slot_assigned(pn);
        JSValue related = related0 ? retarget(w, related0, pn) : 0;
        Node* tgt_node  = node_of(tgt);
        bool inside     = !pn || (tgt_node && encloses(node_root(tgt_node), pn));
        if (!inside && parent == related)
            break;
        if (!inside)
            tgt = parent;
        if (is_click && (!inside || e->bubbles))
            choose_activation(&activation, pn);
        path_push(path, parent, inside ? 0 : tgt, related, slot_closed);
        vec_last(path).in_shadow = in_shadow_tree(pn);
        slot_closed              = false;
        parent                   = get_parent(w, parent, e, target);
    }
    return activation;
}

/**
 * Tell whether the targets of the event must be hidden after dispatch, as they are in shadow trees.
 * @param path (const struct WebPath*)
 * @param sourced (bool)
 * @return (bool)
 */
static bool must_clear(const struct WebPath* path, bool sourced) {
    for (size_t i = path->n; i-- > 0;)
        if (path->p[i].target)
            return in_shadow_tree(node_of(path->p[i].target)) ||
                   (!sourced && in_shadow_tree(node_of(path->p[i].related)));
    return false;
}

/**
 * Call the listeners along e->path, in the capturing and then the bubbling phase.
 * @param w (Web*)
 * @param e (WebEvent*)
 * @return (void)
 */
static void run_path(Web* w, WebEvent* e) {
    const struct WebPath* path = e->path;
    for (size_t i = path->n; i-- > 0;) {
        e->phase = path->p[i].target ? 2 : 1;
        invoke(w, e, i, true);
    }
    for (size_t i = 0; i < path->n; i++) {
        if (!path->p[i].target && !e->bubbles)
            continue;
        e->phase = path->p[i].target ? 2 : 3;
        invoke(w, e, i, false);
    }
    e->phase   = 0;
    e->current = 0;
    e->path    = NULL;
}

/**
 * Tell whether an event target has a listener that may cancel an event, also under its old name.
 * @param ls (const WebListeners*) or NULL
 * @param type (Atom)
 * @param old (Atom)
 * @return (bool)
 */
static bool has_active(const WebListeners* ls, Atom type, Atom old) {
    for (u32 i = 0; ls && i < ls->n; i++)
        if (!ls->p[i].passive && (ls->p[i].type == type || ls->p[i].type == old))
            return true;
    return false;
}

/**
 * Tell whether something on the path of a wheel or touch event may cancel it, scripts of extensions
 * included: with passive listeners alone it cannot be, and says so.
 * @param e (const WebEvent*)
 * @return (bool)
 */
static bool may_cancel(const WebEvent* e) {
    const Atom old = str_eq(atom_str(e->type), S("wheel")) ? atom(S("mousewheel")) : e->type;
    for (size_t i = 0; i < e->path->n; i++) {
        void* self          = js_opaque_any(e->path->p[i].item, NULL);
        const WebIfaceId id = web_iface_of(e->path->p[i].item);
        if (has_active(web_listeners(self, id), e->type, old))
            return true;
        if (!self || id != WI_Window)
            continue;
        Web* home = ((Web*)self)->home ? ((Web*)self)->home : self;
        for (size_t k = 0; k <= home->worlds.n; k++) {
            Web* x = k ? home->worlds.p[k - 1] : home;
            if (!x->dead && has_active(web_listeners(x, id), e->type, old))
                return true;
        }
    }
    return false;
}

/**
 * DOM "dispatch" an event, activation behavior included; false when it was canceled.
 * @param w (Web*)
 * @param target (JSValue)
 * @param e (WebEvent*)
 * @return (bool)
 */
bool web_dispatch(Web* w, JSValue target, WebEvent* e) {
    if (w->dead)
        return true;
    e->dispatching      = true;
    JSValue keep_ev     = e->o.self;
    struct WebPath path = {0};
    Node* tn            = node_of(target);
    bool sourced        = has_source(e);
    JSValue related0    = sourced ? *slot_of(e, "source") : e->related;
    if (related0 && !js_is_object(related0))
        related0 = 0;
    JSValue related = related0 ? retarget(w, related0, tn) : 0;
    if (target != related || target == related0 || sourced) {
        Element* activation = build_path(w, e, target, related0, &path);
        bool clear          = must_clear(&path, sourced);
        JSValue act_js      = activation ? web_wrap_node(w, &activation->n) : 0;
        e->path             = &path;
        if (e->trusted && e->cancelable && holds_scrolling(atom_str(e->type)))
            e->cancelable = may_cancel(e);
        void* pre = activation ? web_pre_activation(w, activation, e) : NULL;
        run_path(w, e);
        activation     = act_js ? (Element*)web_unwrap_node(act_js) : NULL;
        e->dispatching = e->stop = e->stop_now = false;
        if (clear) {
            e->target  = 0;
            e->related = 0;
        }
        if (sourced)
            *slot_of(e, "source") = related0 ? retarget(w, related0, NULL) : JS_NULL;
        if (activation)
            web_activation(w, activation, e, pre, e->canceled);
        else
            free(pre);
    } else if (in_shadow_tree(tn) || in_shadow_tree(node_of(related0))) {
        e->target  = 0;
        e->related = 0;
    }
    e->dispatching = e->stop = e->stop_now = false;
    e->phase                               = 0;
    vec_free(&path);
    UNUSED(keep_ev);
    for (size_t i = 0; i < e->views.n; i++)
        ((WebEvent*)js_opaque_any(e->views.p[i], NULL))->canceled = e->canceled;
    return !e->canceled;
}

/**
 * The window's load event: target is the document, and the document itself is not in the path.
 * @param w (Web*)
 * @param e (WebEvent*)
 * @return (bool)
 */
bool web_dispatch_window_load(Web* w, WebEvent* e) {
    e->load_target = web_wrap_node(w, &w->doc->n);
    return web_dispatch(w, web_window(w), e);
}

/**
 * Dispatch an event at a node in its realm, or at the window when target is NULL.
 * @param w (Web*)
 * @param target (Node*)
 * @param e (WebEvent*)
 * @return (bool)
 */
bool web_dispatch_node(Web* w, Node* target, WebEvent* e) {
    Web* t = target ? web_of_node(target) : w;
    if (!t)
        return true;
    return web_dispatch(t, target ? web_wrap_node(t, target) : web_window(t), e);
}

/**
 * Fire a trusted plain Event; false when it was canceled.
 * @param w (Web*)
 * @param target (JSValue)
 * @param type (Str)
 * @param i (EventInit)
 * @return (bool)
 */
bool web_fire(Web* w, JSValue target, Str type, EventInit i) {
    return web_dispatch(w, target, web_event_new(w, WI_Event, type, i));
}

WEB_GET(Window, event) {
    JSValue e = ((Web*)w->self)->event;
    return e ? e : JS_UNDEFINED;
}
