#include "event.h"
#include "forms.h"

typedef enum {
    CB_CONNECTED,
    CB_DISCONNECTED,
    CB_ADOPTED,
    CB_MOVED,
    CB_ATTR,
    CB_FORM_ASSOC,
    CB_FORM_DISABLED,
    CB_FORM_RESET,
    CB_FORM_STATE,
    CB_COUNT
} Callback;

static const char* const cb_names[CB_COUNT] = {
    "connectedCallback",     "disconnectedCallback",     "adoptedCallback",
    "connectedMoveCallback", "attributeChangedCallback", "formAssociatedCallback",
    "formDisabledCallback",  "formResetCallback",        "formStateRestoreCallback"};

typedef struct CEDef {
    struct CERegistry* reg;
    Atom name, local;
    JSValue ctor, cb[CB_COUNT];
    VEC(Atom) observed;
    bool form, no_internals, no_shadow;
    VEC(JSValue)
    building;
} CEDef;

typedef struct CERegistry {
    WebObj o;
    bool scoped, defining;
    VEC(CEDef*) defs;

    struct {
        Atom name;
        JSValue promise;
    }* waiting;

    u32 nwaiting;
} CERegistry;

typedef struct CEReaction {
    CEDef* def;
    u8 cb;
    bool upgrade;
    u8 argc;
    JSValue args[4];
} CEReaction;

typedef struct CEQueue {
    VEC(Node*) els;
} CEQueue;

typedef struct CEBackup {
    CEQueue q;
    bool scheduled;
} CEBackup;

/**
 * Mark the constructors, callbacks, construction stacks and whenDefined promises.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void registry_trace(JSTracer* t, void* p) {
    CERegistry* r = p;
    for (size_t i = 0; i < r->defs.n; i++) {
        CEDef* d = r->defs.p[i];
        js_trace(t, d->ctor);
        for (int k = 0; k < CB_COUNT; k++)
            js_trace(t, d->cb[k]);
        for (size_t k = 0; k < d->building.n; k++)
            js_trace(t, d->building.p[k]);
    }
    for (u32 i = 0; i < r->nwaiting; i++)
        js_trace(t, r->waiting[i].promise);
}

/**
 * Free the definitions and the list of waiting promises.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void registry_finalize(JSRuntime* rt, void* p) {
    CERegistry* r = p;
    for (size_t i = 0; i < r->defs.n; i++) {
        vec_free(&r->defs.p[i]->observed);
        vec_free(&r->defs.p[i]->building);
        free(r->defs.p[i]);
    }
    vec_free(&r->defs);
    free(r->waiting);
}

WEB_CLASS(CustomElementRegistry, .trace = registry_trace, .finalize = registry_finalize);

/**
 * Return the registry of the window, made on first use.
 * @param w (Web*)
 * @return (CERegistry*)
 */
static CERegistry* global_registry(Web* w) {
    if (!w->registry) {
        CERegistry* r = web_obj_new(w, WI_CustomElementRegistry, sizeof *r);
        w->registry   = r;
    }
    return w->registry;
}

/**
 * Return the customElements object of the realm, made on first use.
 * @param w (Web*)
 * @return (JSValue)
 */
JSValue web_registry_js(Web* w) { return global_registry(w)->o.self; }

/**
 * Mark the window's registry, if it exists.
 * @param t (JSTracer*)
 * @param w (Web*)
 * @return (void)
 */
void web_registry_trace(JSTracer* t, Web* w) {
    if (w->registry)
        js_trace(t, w->registry->o.self);
}

WEB_CTOR(CustomElementRegistry) {
    CERegistry* r = web_obj_new_ctor(w, sizeof *r);
    if (!r)
        return JS_EXCEPTION;
    r->scoped        = true;
    w->w->rt->any_ce = true;
    return r->o.self;
}

WEB_GET(Window, customElements) { return web_registry_js(w->w); }

/**
 * The registry of a node: its own, or its document's. NULL = none.
 * @param d (Document*)
 * @return (CERegistry*)
 */
static CERegistry* doc_registry(Document* d) {
    if (d->template_owner)
        return NULL;
    NodeX* x = nodex_get(&d->n);
    if (x && x->registry)
        return web_unwrap(x->registry, WI_CustomElementRegistry);
    Web* w = web_home_of(&d->n);
    return w && w->doc == d ? w->registry : NULL;
}

/**
 * Return the registry of a node: its own, or its document's. NULL when there is none.
 * @param n (const Node*)
 * @return (CERegistry*)
 */
static CERegistry* registry_of(const Node* n) {
    NodeX* x = nodex_get(n);
    return x && x->registry ? web_unwrap(x->registry, WI_CustomElementRegistry)
                            : doc_registry(n->doc);
}

/**
 * Return the customElementRegistry attribute of a node, or null.
 * @param w (WCall*)
 * @param n (Node*)
 * @return (JSValue)
 */
static JSValue registry_get(WCall* w, Node* n) {
    NodeX* x = nodex_get(n);
    if (x && x->registry)
        return x->registry;
    x = nodex_get(&n->doc->n);
    if (x && x->registry)
        return x->registry;
    Web* nw = web_of_node(n);
    return nw && nw->doc == n->doc ? web_registry_js(nw) : JS_NULL;
}

WEB_GET(Element, customElementRegistry) { return registry_get(w, NODE); }

WEB_GET(DocumentOrShadowRoot, customElementRegistry) { return registry_get(w, NODE); }

/**
 * Find the definition with this name and local name; NULL when there is none.
 * @param r (CERegistry*)
 * @param name (Atom)
 * @param local (Atom)
 * @return (CEDef*)
 */
static CEDef* find_def(CERegistry* r, Atom name, Atom local) {
    if (r)
        for (size_t i = 0; i < r->defs.n; i++)
            if (r->defs.p[i]->name == name && r->defs.p[i]->local == local)
                return r->defs.p[i];
    return NULL;
}

/**
 * DOM "look up a custom element definition"; NULL when there is none.
 * @param r (CERegistry*)
 * @param ns (u8)
 * @param local (Atom)
 * @param is (Atom)
 * @return (CEDef*)
 */
static CEDef* lookup(CERegistry* r, u8 ns, Atom local, Atom is) {
    if (!r || ns != NS_HTML)
        return NULL;
    CEDef* d = find_def(r, local, local);
    return d ? d : is ? find_def(r, is, local) : NULL;
}

/**
 * Tell whether s is a valid custom element name.
 * @param s (Str)
 * @return (bool)
 */
bool web_valid_custom_name(Str s) {
    if (!s.n || s.p[0] < 'a' || s.p[0] > 'z' || str_find_ch(s, '-') < 0)
        return false;
    for (size_t i = 0; i < s.n; i++) {
        u8 c = (u8)s.p[i];
        if (c == 0 || ch_ws(c) || c == '/' || c == '>' || (c >= 'A' && c <= 'Z'))
            return false;
    }
    static const char* const no[] = {"annotation-xml", "color-profile", "font-face",
                                     "font-face-src",  "font-face-uri", "font-face-format",
                                     "font-face-name", "missing-glyph"};
    for (size_t i = 0; i < ARRAY_LEN(no); i++)
        if (str_eq(s, str_c(no[i])))
            return false;
    return true;
}

/**
 * Convert v to sequence<DOMString> as a JS array in *out; what names it in the error.
 * @param w (WCall*)
 * @param v (JSValue)
 * @param what (const char*)
 * @param out (JSValue*)
 * @return (bool)
 */
static bool strings_of(WCall* w, JSValue v, const char* what, JSValue* out) {
    static const WebType str = {.kind = WT_STR}, seq = {.kind = WT_SEQ, .sub = &str};
    WVal a;
    if (!web_convert(w, v, &seq, &a, what))
        return false;
    *out = js_array(w->cx, NULL, 0);
    for (u32 i = 0; i < a.seq.n; i++)
        js_array_push(w->cx, *out, web_str(w->w, a.seq.v[i].s));
    return true;
}

/**
 * Tell whether a JS array of strings contains s.
 * @param w (Web*)
 * @param arr (JSValue)
 * @param s (const char*)
 * @return (bool)
 */
static bool has_string(Web* w, JSValue arr, const char* s) {
    for (i64 i = 0, n = js_length(w->cx, arr); i < n; i++)
        if (str_eq(js_str_atomic(w->cx, js_get_index(w->cx, arr, (u32)i)), str_c(s)))
            return true;
    return false;
}

static void enqueue_upgrade(Web* w, Element* e, CEDef* d);

#define BAD(name, ...) (web_fail(w, name, __VA_ARGS__), false)

/**
 * Check name, constructor and the extends option of define(), which gives *local; false: threw.
 * @param w (WCall*)
 * @param r (CERegistry*)
 * @param local (Atom*)
 * @return (bool)
 */
static bool definition_allowed(WCall* w, CERegistry* r, Atom* local) {
    Str s        = w->a[0].s;
    Atom name    = atom(s);
    JSValue ctor = w->a[1].v;
    *local       = name;
    if (!js_is_constructor(ctor)) {
        web_type_error(w, "parameter 2 is not of type 'Function'.");
        return false;
    }
    if (!web_valid_custom_name(s))
        return BAD("SyntaxError", "\"" STR_FMT "\" is not a valid custom element name", STR_ARG(s));
    for (size_t i = 0; i < r->defs.n; i++) {
        if (r->defs.p[i]->name == name)
            return BAD("NotSupportedError",
                       "the name \"" STR_FMT "\" has already been used with this registry",
                       STR_ARG(s));
        if (r->defs.p[i]->ctor == ctor)
            return BAD("NotSupportedError",
                       "this constructor has already been used with this registry");
    }
    const WVal* ext = &w->a[2].dict[WD_ElementDefinitionOptions_extends];
    if (!ext->has)
        return true;
    if (r->scoped)
        return BAD("NotSupportedError",
                   "customized built-in elements are not supported in scoped registries");
    if (web_valid_custom_name(ext->s))
        return BAD("NotSupportedError", "\"" STR_FMT "\" is a valid custom element name",
                   STR_ARG(ext->s));
    *local = atom(ext->s);
    if (web_html_iface(*local) == WI_HTMLUnknownElement)
        return BAD("NotSupportedError", "\"" STR_FMT "\" is an HTMLUnknownElement",
                   STR_ARG(ext->s));
    return true;
}

/**
 * Read the callbacks from up to before to off the prototype, keeping them alive in hold.
 * @param cx (JSContext*)
 * @param d (CEDef*)
 * @param proto (JSValue)
 * @param from (int)
 * @param to (int)
 * @param hold (JSValue)
 * @return (bool)
 */
static bool read_callbacks(JSContext* cx, CEDef* d, JSValue proto, int from, int to, JSValue hold) {
    for (int i = from; i < to; i++) {
        JSValue f = js_get(cx, proto, str_c(cb_names[i]));
        if (js_is_exception(f))
            return false;
        if (js_is_undefined(f))
            continue;
        if (!js_is_function(f)) {
            js_throw_error(
                cx, JS_TYPE_ERROR,
                "Failed to execute 'define' on 'CustomElementRegistry': \"%s\" is not a function",
                cb_names[i]);
            return false;
        }
        d->cb[i] = f;
        js_array_push(cx, hold, f);
    }
    return true;
}

/**
 * Read an optional static field of the constructor as strings; *out is 0 without one.
 * @param w (WCall*)
 * @param ctor (JSValue)
 * @param name (const char*)
 * @param out (JSValue*)
 * @return (bool)
 */
static bool static_strings(WCall* w, JSValue ctor, const char* name, JSValue* out) {
    JSValue v = js_get(w->cx, ctor, str_c(name));
    *out      = 0;
    return !js_is_exception(v) && (js_is_undefined(v) || strings_of(w, v, name, out));
}

/**
 * Fill in a definition from its constructor, in the order of the specification; false: threw.
 * @param w (WCall*)
 * @param d (CEDef*)
 * @param hold (JSValue)
 * @return (bool)
 */
static bool read_definition(WCall* w, CEDef* d, JSValue hold) {
    JSContext* cx = w->cx;
    JSValue proto = js_get(cx, d->ctor, S("prototype")), observed = 0, disabled;
    if (js_is_exception(proto))
        return false;
    if (!js_is_object(proto)) {
        js_throw_error(cx, JS_TYPE_ERROR,
                       "Failed to execute 'define' on 'CustomElementRegistry': constructor "
                       "prototype is not an object");
        return false;
    }
    if (!read_callbacks(cx, d, proto, 0, CB_FORM_ASSOC, hold))
        return false;
    if (d->cb[CB_ATTR] && !static_strings(w, d->ctor, "observedAttributes", &observed))
        return false;
    for (i64 i = 0, n = observed ? js_length(cx, observed) : 0; i < n; i++)
        vec_push(&d->observed, atom(js_str_atomic(cx, js_get_index(cx, observed, (u32)i))));
    if (!static_strings(w, d->ctor, "disabledFeatures", &disabled))
        return false;
    d->no_internals = disabled && has_string(w->w, disabled, "internals");
    d->no_shadow    = disabled && has_string(w->w, disabled, "shadow");
    JSValue form    = js_get(cx, d->ctor, S("formAssociated"));
    if (js_is_exception(form))
        return false;
    d->form = js_to_bool(cx, form);
    return !d->form || read_callbacks(cx, d, proto, CB_FORM_ASSOC, CB_COUNT, hold);
}

/**
 * Queue upgrades for the elements of the window's document that a new definition is for.
 * @param w (Web*)
 * @param d (CEDef*)
 * @return (void)
 */
static void upgrade_document(Web* w, CEDef* d) {
    Node* doc = w->doc ? &w->doc->n : NULL;
    for (Node* n = doc; n; n = node_walk(n, doc, false)) {
        Element* e = (Element*)n;
        if (is_el(n) && e->ns == NS_HTML && e->tag == d->local && registry_of(n) == d->reg &&
            (d->local == d->name || web_is_value(e) == d->name))
            enqueue_upgrade(w, e, d);
    }
}

WEB_OP(CustomElementRegistry, define) {
    CERegistry* r = w->self;
    JSContext* cx = w->cx;
    Atom local;
    if (!definition_allowed(w, r, &local))
        return JS_EXCEPTION;
    if (r->defining)
        return web_fail(w, "NotSupportedError", "this registry is already defining an element");
    CEDef* d     = xcalloc(1, sizeof *d);
    *d           = (CEDef){.reg = r, .name = atom(w->a[0].s), .local = local, .ctor = w->a[1].v};
    JSValue hold = js_array(cx, NULL, 0);
    r->defining  = true;
    bool ok      = read_definition(w, d, hold);
    r->defining  = false;
    UNUSED(hold);
    if (!ok) {
        vec_free(&d->observed);
        free(d);
        return JS_EXCEPTION;
    }
    vec_push(&r->defs, d);
    w->w->rt->any_ce = true;
    upgrade_document(w->w, d);
    for (u32 i = 0; i < r->nwaiting; i++)
        if (r->waiting[i].name == d->name) {
            JSValue p     = r->waiting[i].promise;
            r->waiting[i] = r->waiting[--r->nwaiting];
            js_resolve(cx, p, d->ctor);
            break;
        }
    return JS_UNDEFINED;
}

WEB_OP(CustomElementRegistry, get) {
    CERegistry* r = w->self;
    Atom a        = atom_find(w->a[0].s);
    for (size_t i = 0; a && i < r->defs.n; i++)
        if (r->defs.p[i]->name == a)
            return r->defs.p[i]->ctor;
    return JS_UNDEFINED;
}

WEB_OP(CustomElementRegistry, getName) {
    CERegistry* r = w->self;
    for (size_t i = 0; i < r->defs.n; i++)
        if (r->defs.p[i]->ctor == w->a[0].v)
            return web_atom(w->w, r->defs.p[i]->name);
    return JS_NULL;
}

WEB_OP(CustomElementRegistry, whenDefined) {
    CERegistry* r = w->self;
    if (!web_valid_custom_name(w->a[0].s))
        return web_rejected(
            w->w, web_dom_exception(
                      w->w, S("SyntaxError"),
                      arena_printf(&w->ar,
                                   "Failed to execute 'whenDefined' on 'CustomElementRegistry': "
                                   "Invalid element name: '" STR_FMT "'",
                                   STR_ARG(w->a[0].s))));
    Atom a = atom(w->a[0].s);
    for (size_t i = 0; i < r->defs.n; i++)
        if (r->defs.p[i]->name == a)
            return js_promise_resolve(w->cx, r->defs.p[i]->ctor);
    for (u32 i = 0; i < r->nwaiting; i++)
        if (r->waiting[i].name == a)
            return r->waiting[i].promise;
    JSValue p                    = js_promise_new(w->cx);
    r->waiting                   = xreallocarray(r->waiting, r->nwaiting + 1, sizeof *r->waiting);
    r->waiting[r->nwaiting].name = a;
    r->waiting[r->nwaiting++].promise = p;
    return p;
}

WEB_OP(CustomElementRegistry, upgrade) {
    web_ce_upgrade_tree(w->w, w->a[0].p);
    return JS_UNDEFINED;
}

WEB_OP(CustomElementRegistry, initialize) {
    CERegistry* r = w->self;
    Node* root    = w->a[0].p;
    if (!r->scoped && (root->type == NODE_DOCUMENT || registry_of(root) != r) &&
        !(root->type == NODE_DOCUMENT && doc_registry((Document*)root) == r))
        if (!r->scoped && r != web_home_of(root)->registry)
            return web_fail(w, "NotSupportedError", "The registry is not scoped.");
    for (Node* n = root; n; n = node_next(n, root)) {
        if (!is_el(n) && !n->is_shadow_root && n->type != NODE_DOCUMENT)
            continue;
        if (registry_of(n) ||
            (nodex_get(n) && nodex_get(n)->registry && nodex_get(n)->registry != JS_NULL))
            continue;
        nodex(n)->registry = r->o.self;
    }
    web_ce_upgrade_tree(w->w, root);
    return JS_UNDEFINED;
}

/**
 * Return the "is" value an element was created with, or 0.
 * @param e (const Element*)
 * @return (Atom)
 */
Atom web_is_value(const Element* e) {
    NodeX* x = nodex_get(&e->n);
    if (x && x->is)
        return x->is;
    if (x && x->is_ignored)
        return 0;
    const Attr* a = el_attr_ns(e, 0, A_is);
    return a && a->value.n ? atom(a->value) : 0;
}

/**
 * Return the custom element state, worked out from the element while none is stored.
 * @param e (const Element*)
 * @return (CEState)
 */
static CEState state_of(const Element* e) {
    NodeX* x = nodex_get(&e->n);
    if (x && x->ce_state)
        return x->ce_state;
    return e->n.defined && !(e->ns == NS_HTML && el_attr_ns(e, 0, A_is) && web_is_value(e))
               ? CE_NONE
               : CE_UNDEFINED;
}

/**
 * Store state and definition of an element and restyle when :defined changes.
 * @param w (Web*)
 * @param e (Element*)
 * @param s (CEState)
 * @param d (CEDef*)
 * @return (void)
 */
static void set_state(Web* w, Element* e, CEState s, CEDef* d) {
    NodeX* x    = nodex(&e->n);
    bool def    = s == CE_NONE || s == CE_CUSTOM;
    x->ce_state = (u8)s;
    x->ce       = d;
    if (e->n.defined == def)
        return;
    e->n.defined = def;
    if (e->n.in_document && w->page && w->doc == e->n.doc && page_style(w->page))
        style_state_changed(page_style(w->page), e);
}

/**
 * Tell whether the element's definition disables "shadow" or "internals".
 * @param e (Element*)
 * @param feature (const char*)
 * @return (bool)
 */
bool web_ce_disables(Element* e, const char* feature) {
    NodeX* x = nodex_get(&e->n);
    CEDef* d = x && x->ce ? x->ce : lookup(registry_of(&e->n), e->ns, e->tag, web_is_value(e));
    return d && (feature[0] == 's' ? d->no_shadow : d->no_internals);
}

/**
 * Open a level of the custom element reactions stack; web_ce_pop closes it.
 * @param rt (WebRT*)
 * @return (void)
 */
void web_ce_push(WebRT* rt) { vec_push(&rt->ce_stack, (CEQueue){0}); }

static void run_upgrade(Web* w, Element* e, CEDef* d);

/**
 * Run the reactions of all elements in the queue, in order, and free the queue. A reaction that
 * calls into the DOM runs what that queues for its own element first, in a run_queue of its own:
 * that is why the element, and not this call, knows how far it has come.
 * @param rt (WebRT*)
 * @param q (CEQueue*)
 * @return (void)
 */
static void run_queue(WebRT* rt, CEQueue* q) {
    vec_push(&rt->ce_running, *q);
    for (size_t i = 0; i < q->els.n; i++) {
        Node* n    = q->els.p[i];
        NodeX* x   = nodex(n);
        Web* w     = web_of_node(n);
        JSValue el = w ? web_wrap_node(w, n) : 0;
        while (x->ce_at < x->ce_queue.n) {
            CEReaction r = x->ce_queue.p[x->ce_at++];
            if (!w || w->dead)
                continue;
            if (r.upgrade) {
                run_upgrade(w, (Element*)n, r.def);
                continue;
            }
            JSValue fn    = r.def->cb[r.cb];
            JSContext* cx = js_function_realm(w->cx, fn);
            Web* fw       = cx && web_of(cx) && !web_of(cx)->dead ? web_of(cx) : w;
            web_call_report(fw, fn, el, r.argc, r.args);
        }
        x->ce_queue.n = x->ce_at = 0;
    }
    rt->ce_running.n--;
    vec_free(&q->els);
}

/**
 * Run the reactions queued since web_ce_push and close the level.
 * @param rt (WebRT*)
 * @return (void)
 */
void web_ce_pop(WebRT* rt) {
    if (rt->pending.n && rt->webs.n)
        web_run_pending_scripts(rt->webs.p[0]);
    Web* was = web_world_set(rt, NULL);
    if (rt->late_layers && rt->ce_stack.n == 1)
        web_layers_settle(rt);
    size_t at = rt->ce_stack.n - 1;
    if (rt->ce_stack.p[at].els.n) {
        CEQueue q          = rt->ce_stack.p[at];
        rt->ce_stack.p[at] = (CEQueue){0};
        run_queue(rt, &q);
        while (rt->ce_stack.p[at].els.n) {
            q                  = rt->ce_stack.p[at];
            rt->ce_stack.p[at] = (CEQueue){0};
            run_queue(rt, &q);
        }
    }
    rt->ce_stack.n = at;
    rt->world      = was;
}

/**
 * Microtask: run the reactions that were queued outside of any API call.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue backup_job(JSCall* c) {
    Web* w                   = web_of(c->cx);
    WebRT* rt                = w->rt;
    CEQueue q                = rt->ce_backup->q;
    rt->ce_backup->q         = (CEQueue){0};
    rt->ce_backup->scheduled = false;
    run_queue(rt, &q);
    return JS_UNDEFINED;
}

/**
 * Have the reactions of an element run at the end of the innermost level, or in a microtask when no
 * level is open; those that an outer level was going to run as well.
 * @param w (Web*)
 * @param e (Element*)
 * @return (void)
 */
static void schedule(Web* w, Element* e) {
    WebRT* rt = w->rt;
    if (rt->ce_stack.n) {
        CEQueue* q = &vec_last(&rt->ce_stack);
        if (!q->els.n || vec_last(&q->els) != &e->n)
            vec_push(&q->els, &e->n);
        return;
    }
    if (!rt->ce_backup)
        rt->ce_backup = xcalloc(1, sizeof(CEBackup));
    vec_push(&rt->ce_backup->q.els, &e->n);
    if (rt->ce_backup->scheduled)
        return;
    rt->ce_backup->scheduled = true;
    js_enqueue_job(w->cx, js_function(w->cx, S(""), backup_job, 0, 0, NULL), 0, NULL);
}

/**
 * Queue a reaction for the innermost level, or for a microtask when no level is open.
 * @param w (Web*)
 * @param e (Element*)
 * @param r (CEReaction)
 * @return (void)
 */
static void enqueue(Web* w, Element* e, CEReaction r) {
    vec_push(&nodex(&e->n)->ce_queue, r);
    schedule(w, e);
}

/**
 * Queue the upgrade of an undefined element, once per definition.
 * @param w (Web*)
 * @param e (Element*)
 * @param d (CEDef*)
 * @return (void)
 */
static void enqueue_upgrade(Web* w, Element* e, CEDef* d) {
    if (state_of(e) != CE_UNDEFINED)
        return;
    NodeX* x = nodex_get(&e->n);
    if (x)
        for (size_t i = x->ce_at; i < x->ce_queue.n; i++)
            if (x->ce_queue.p[i].upgrade && x->ce_queue.p[i].def == d) {
                schedule(w, e);
                return;
            }
    enqueue(w, e, (CEReaction){.def = d, .upgrade = true});
}

/**
 * Queue a lifecycle callback of a custom element that has one; copies up to 4 arguments.
 * @param w (Web*)
 * @param e (Element*)
 * @param cb (Callback)
 * @param argc (int)
 * @param argv (const JSValue*)
 * @return (void)
 */
static void callback(Web* w, Element* e, Callback cb, int argc, const JSValue* argv) {
    NodeX* x = nodex_get(&e->n);
    if (!x || x->ce_state != CE_CUSTOM || !x->ce)
        return;
    CEDef* d = x->ce;
    if (cb == CB_MOVED && !d->cb[cb]) {
        callback(w, e, CB_DISCONNECTED, 0, NULL);
        callback(w, e, CB_CONNECTED, 0, NULL);
        return;
    }
    if (!d->cb[cb])
        return;
    CEReaction r = {.def = d, .cb = cb, .argc = (u8)argc};
    for (int i = 0; i < argc; i++)
        r.args[i] = argv[i];
    enqueue(w, e, r);
}

/**
 * Free the backup queue of the runtime.
 * @param rt (WebRT*)
 * @return (void)
 */
void web_custom_rt_free(WebRT* rt) {
    if (rt->ce_backup)
        vec_free(&rt->ce_backup->q.els);
    free(rt->ce_backup);
}

/**
 * Mark the elements in a queue.
 * @param t (JSTracer*)
 * @param q (const CEQueue*)
 * @return (void)
 */
static void queue_trace(JSTracer* t, const CEQueue* q) {
    for (size_t i = 0; i < q->els.n; i++)
        web_trace_node(t, q->els.p[i]);
}

/**
 * Elements with pending reactions stay alive, attached or not.
 * @param t (JSTracer*)
 * @param rt (WebRT*)
 * @return (void)
 */
void web_ce_trace_queues(JSTracer* t, WebRT* rt) {
    for (size_t i = 0; i < rt->ce_stack.n; i++)
        queue_trace(t, &rt->ce_stack.p[i]);
    for (size_t i = 0; i < rt->ce_running.n; i++)
        queue_trace(t, &rt->ce_running.p[i]);
    if (rt->ce_backup)
        queue_trace(t, &rt->ce_backup->q);
}

/**
 * Mark the arguments of a node's queued reactions.
 * @param t (JSTracer*)
 * @param x (NodeX*)
 * @return (void)
 */
void web_ce_trace(JSTracer* t, NodeX* x) {
    for (size_t i = 0; i < x->ce_queue.n; i++)
        for (int k = 0; k < x->ce_queue.p[i].argc; k++)
            js_trace(t, x->ce_queue.p[i].args[k]);
}

/**
 * Free the reaction queue of a node that is going away.
 * @param x (NodeX*)
 * @param n (Node*)
 * @return (void)
 */
void web_ce_node_gone(NodeX* x, Node* n) { vec_free(&x->ce_queue); }

/**
 * Run the constructor of a definition in its own realm; exceptions end up pending in w.
 * @param w (Web*)
 * @param d (CEDef*)
 * @return (JSValue)
 */
static JSValue construct_on(Web* w, CEDef* d) {
    JSContext* cx = js_function_realm(w->cx, d->ctor);
    if (!cx)
        cx = w->cx;
    vec_push(&w->rt->ce_active, d);
    w->rt->depth++;
    JSValue r = js_construct(cx, d->ctor, 0, NULL);
    w->rt->depth--;
    w->rt->ce_active.n--;
    if (js_is_exception(r) && cx != w->cx)
        js_throw(w->cx, js_take_exception(cx));
    return r;
}

/**
 * HTML "upgrade an element"; false when it failed, with the exception pending.
 * @param w (Web*)
 * @param e (Element*)
 * @param d (CEDef*)
 * @return (bool)
 */
static bool do_upgrade(Web* w, Element* e, CEDef* d) {
    NodeX* x  = nodex(&e->n);
    CEState s = state_of(e);
    if (s != CE_UNDEFINED)
        return true;
    if (!x->is)
        x->is = d->name != d->local ? d->name : 0;
    set_state(w, e, CE_FAILED, d);
    for (size_t i = 0; i < e->attrs.n; i++) {
        const Attr* a = &e->attrs.p[i];
        for (size_t k = 0; k < d->observed.n; k++)
            if (d->observed.p[k] == a->local) {
                JSValue args[4] = {web_atom(w, a->local), JS_NULL, web_str(w, a->value),
                                   a->ns_uri ? web_atom(w, a->ns_uri) : JS_NULL};
                CEReaction r    = {.def = d, .cb = CB_ATTR, .argc = 4};
                memcpy(r.args, args, sizeof args);
                vec_push(&nodex(&e->n)->ce_queue, r);
                break;
            }
    }
    if (e->n.in_document && d->cb[CB_CONNECTED])
        vec_push(&nodex(&e->n)->ce_queue, (CEReaction){.def = d, .cb = CB_CONNECTED});
    JSValue el = web_wrap_node(w, &e->n), r = JS_EXCEPTION;
    vec_push(&d->building, el);
    if (d->no_shadow && e->shadow)
        web_throw_dom(w->cx, "NotSupportedError",
                      "The element already has a ShadowRoot though it is disabled by "
                      "disabledFeatures static field.");
    else {
        set_state(w, e, CE_PRECUSTOM, d);
        r = construct_on(w, d);
        if (!js_is_exception(r) && r != el)
            r = js_throw_error(
                w->cx, JS_TYPE_ERROR,
                "The custom element constructor did not produce the element being upgraded.");
    }
    d->building.n--;
    if (js_is_exception(r)) {
        set_state(w, e, CE_FAILED, NULL);
        x->ce_queue.n = x->ce_at = 0;
        return false;
    }
    set_state(w, e, CE_CUSTOM, d);
    if (d->form)
        web_face_update(w, e, true);
    return true;
}

/**
 * Upgrade an element and report the exception when that fails.
 * @param w (Web*)
 * @param e (Element*)
 * @param d (CEDef*)
 * @return (void)
 */
static void run_upgrade(Web* w, Element* e, CEDef* d) {
    if (!do_upgrade(w, e, d))
        web_report_pending(w);
}

/**
 * Queue upgrades for all undefined elements in root, shadow trees included.
 * @param w (Web*)
 * @param root (Node*)
 * @return (void)
 */
void web_ce_upgrade_tree(Web* w, Node* root) {
    if (!w->rt->any_ce)
        return;
    for (Node* n = root; n; n = node_walk(n, root, false))
        if (is_el(n) && state_of((Element*)n) == CE_UNDEFINED) {
            CEDef* d = lookup(registry_of(n), ((Element*)n)->ns, ((Element*)n)->tag,
                              web_is_value((Element*)n));
            if (d)
                enqueue_upgrade(w, (Element*)n, d);
        }
}

/**
 * Return the Namespace of a URI, NS_NONE for 0 and NS_OTHER when it is not built in.
 * @param uri (Atom)
 * @return (u8)
 */
static u8 ns_enum(Atom uri) {
    static Atom known[NS_OTHER];
    if (!uri)
        return NS_NONE;
    if (!known[NS_HTML])
        for (int i = NS_HTML; i < NS_OTHER; i++)
            known[i] = atom(ns_uri((Namespace)i));
    for (u8 i = NS_HTML; i < NS_OTHER; i++)
        if (known[i] == uri)
            return i;
    return NS_OTHER;
}

/**
 * Create an element of a qualified name, without custom element processing.
 * @param d (Document*)
 * @param q (const WebQName*)
 * @return (Element*)
 */
static Element* plain(Document* d, const WebQName* q) {
    u8 ns      = ns_enum(q->ns);
    Element* e = el_new(d, (Namespace)ns, q->local);
    e->prefix  = q->prefix;
    if (ns == NS_OTHER)
        e->ns_other = q->ns;
    if (q->local == T_script)
        nodex(&e->n)->force_async = true;
    return e;
}

/**
 * DOM "create an element"; never NULL, as constructor errors are reported here.
 * @param w (Web*)
 * @param d (Document*)
 * @param q (const WebQName*)
 * @param is (Atom)
 * @param registry (JSValue)
 * @param sync (bool)
 * @return (Element*)
 */
Element* web_create_element(Web* w, Document* d, const WebQName* q, Atom is, JSValue registry,
                            bool sync) {
    CERegistry* r = registry ? web_unwrap(registry, WI_CustomElementRegistry) : doc_registry(d);
    CEDef* def    = w->rt->any_ce ? lookup(r, ns_enum(q->ns), q->local, is) : NULL;
    if (def && def->name == def->local && sync) {
        JSValue v  = construct_on(w, def);
        Element* e = NULL;
        if (!js_is_exception(v)) {
            Node* n         = web_unwrap(v, WI_HTMLElement);
            const char* bad = NULL;
            if (!n) {
                js_throw_error(w->cx, JS_TYPE_ERROR,
                               "Failed to execute 'createElement' on 'Document': The result must "
                               "implement HTMLElement interface");
            } else {
                e = (Element*)n;
                if (e->attrs.n)
                    bad = "The result must not have attributes";
                else if (n->first)
                    bad = "The result must not have children";
                else if (n->parent)
                    bad = "The result must not have a parent";
                else if (n->doc != d)
                    bad = "The result must be in the same document";
                else if (e->tag != q->local)
                    bad = "The result must have the same localName";
                if (bad) {
                    web_throw_dom(w->cx, "NotSupportedError",
                                  "Failed to execute 'createElement' on 'Document': %s", bad);
                    e = NULL;
                }
            }
        }
        if (e) {
            e->prefix = q->prefix;
            if (registry)
                nodex(&e->n)->registry = registry;
            return e;
        }
        web_report_pending(w);
        e                    = plain(d, q);
        nodex(&e->n)->failed = true;
        set_state(w, e, CE_FAILED, NULL);
        return e;
    }
    Element* e = plain(d, q);
    if (registry && registry != JS_UNDEFINED)
        nodex(&e->n)->registry = registry;
    if (is) {
        nodex(&e->n)->is = is;
        set_state(w, e, CE_UNDEFINED, NULL);
        w->rt->any_is = true;
    }
    if (!def)
        return e;
    if (sync) {
        if (!do_upgrade(w, e, def))
            web_report_pending(w);
    } else
        enqueue_upgrade(w, e, def);
    return e;
}

/**
 * Carry the "is" value and the registry of a node over to its clone, and queue its upgrade.
 * @param w (Web*)
 * @param a (Node*)
 * @param b (Node*) the clone, of the same type
 * @param fallback (JSValue)
 * @return (void)
 */
static void cloned_one(Web* w, Node* a, Node* b, JSValue fallback) {
    NodeX* x = nodex_get(a);
    if (!is_el(a)) {
        if (a->is_shadow_root && x && x->registry)
            nodex(b)->registry = x->registry;
        return;
    }
    Element* e = (Element*)b;
    Atom is    = web_is_value((Element*)a);
    if (is) {
        nodex(b)->is = is;
        set_state(w, e, CE_UNDEFINED, NULL);
    }
    if (x && x->is_ignored)
        nodex(b)->is_ignored = true;
    if (x && x->registry && x->registry != JS_NULL)
        nodex(b)->registry = x->registry;
    else if (js_is_object(fallback) && !registry_of(a))
        nodex(b)->registry = fallback;
    CEDef* d = lookup(registry_of(b), e->ns, e->tag, is);
    if (d)
        enqueue_upgrade(w, e, d);
}

typedef struct ClonePair {
    Node *a, *b;
} ClonePair;

/**
 * Carry "is" values and registries over to a cloned tree and queue its upgrades. The clone may have
 * less than what it was made of: no children, no contents of templates, and only the shadow trees
 * that can be cloned. So what is there says how to go on, and never the original alone.
 * @param w (Web*)
 * @param from (Node*)
 * @param copy (Node*)
 * @param fallback (JSValue)
 * @return (void)
 */
void web_ce_cloned(Web* w, Node* from, Node* copy, JSValue fallback) {
    WebRT* rt = w->rt;
    if (!rt->any_ce && !rt->any_is)
        return;
    VEC(ClonePair) todo = {0};
    vec_push(&todo, ((ClonePair){from, copy}));
    while (todo.n) {
        const ClonePair p = vec_pop(&todo);
        cloned_one(w, p.a, p.b, fallback);
        if (p.b != copy && p.b->next)
            vec_push(&todo, ((ClonePair){p.a->next, p.b->next}));
        if (p.b->first)
            vec_push(&todo, ((ClonePair){p.a->first, p.b->first}));
        if (!is_el(p.b))
            continue;
        const Element *a = (Element*)p.a, *b = (Element*)p.b;
        if (b->content && b->content->first)
            vec_push(&todo, ((ClonePair){a->content->first, b->content->first}));
        if (b->shadow)
            vec_push(&todo, ((ClonePair){a->shadow, b->shadow}));
    }
    vec_free(&todo);
}

/**
 * Interfaces whose constructor may be extended for a local name: HTMLElement's for autonomous
 * elements.
 * @param w (WCall*)
 * @return (JSValue)
 */
JSValue web_html_constructor(WCall* w) {
    WebIfaceId id = (WebIfaceId)(w->iface - web_ifaces);
    WebRT* rt     = w->w->rt;
    if (w->new_target == w->w->ctors[id])
        return js_throw_error(w->cx, JS_TYPE_ERROR, "Illegal constructor");
    CEDef* d = NULL;
    for (size_t i = rt->ce_active.n; i-- > 0 && !d;)
        if (rt->ce_active.p[i]->ctor == w->new_target)
            d = rt->ce_active.p[i];
    CERegistry* r = w->w->registry;
    if (!d && r)
        for (size_t i = 0; i < r->defs.n; i++)
            if (r->defs.p[i]->ctor == w->new_target)
                d = r->defs.p[i];
    if (!d)
        return js_throw_error(w->cx, JS_TYPE_ERROR, "Illegal constructor");
    if (d->name == d->local ? id != WI_HTMLElement : web_html_iface(d->local) != id)
        return js_throw_error(w->cx, JS_TYPE_ERROR, "Illegal constructor");
    JSValue proto = web_ctor_proto(w);
    if (js_is_exception(proto))
        return proto;
    if (!d->building.n) {
        Element* e = el_new(w->w->doc, NS_HTML, d->local);
        JSValue v  = web_node_object(w->w, id, e, proto);
        web_node_wrapped(&e->n, v);
        nodex(&e->n)->is = d->name != d->local ? d->name : 0;
        if (d->reg->scoped)
            nodex(&e->n)->registry = d->reg->o.self;
        set_state(w->w, e, CE_CUSTOM, d);
        if (nodex(&e->n)->is)
            rt->any_is = true;
        return v;
    }
    JSValue el = vec_last(&d->building);
    if (el == JS_TRUE)
        return js_throw_error(w->cx, JS_TYPE_ERROR, "This instance is already constructed");
    if (!js_set_proto(w->cx, el, proto))
        return JS_EXCEPTION;
    vec_last(&d->building) = JS_TRUE;
    return el;
}

/**
 * After insertion of root: queue connectedCallback or an upgrade for its elements.
 * @param w (Web*)
 * @param root (Node*)
 * @return (void)
 */
void web_ce_inserted(Web* w, Node* root) {
    if (!w->rt->any_ce || w->rt->moving)
        return;
    for (Node* n = root; n; n = node_walk(n, root, false)) {
        if (!is_el(n))
            continue;
        Element* e = (Element*)n;
        NodeX* x   = nodex_get(n);
        if (x && x->ce_state == CE_CUSTOM) {
            callback(w, e, CB_CONNECTED, 0, NULL);
            if (x->ce && x->ce->form)
                web_face_update(w, e, false);
        } else if (state_of(e) == CE_UNDEFINED) {
            CEDef* d = lookup(registry_of(n), e->ns, e->tag, web_is_value(e));
            if (d)
                enqueue_upgrade(w, e, d);
        }
    }
}

/**
 * After removal of root: queue disconnectedCallback for its custom elements.
 * @param w (Web*)
 * @param root (Node*)
 * @param old_parent (Node*)
 * @return (void)
 */
void web_ce_removed(Web* w, Node* root, Node* old_parent) {
    if (!w->rt->any_ce || w->rt->moving)
        return;
    for (Node* n = root; n; n = node_walk(n, root, false)) {
        NodeX* x = nodex_get(n);
        if (!is_el(n) || !x || x->ce_state != CE_CUSTOM)
            continue;
        callback(w, (Element*)n, CB_DISCONNECTED, 0, NULL);
        if (x->ce && x->ce->form)
            web_face_update(w, (Element*)n, false);
    }
}

/**
 * After moveBefore() on root: queue connectedMoveCallback for its custom elements.
 * @param w (Web*)
 * @param root (Node*)
 * @return (void)
 */
void web_ce_moved(Web* w, Node* root) {
    if (!w->rt->any_ce || !root->in_document)
        return;
    for (Node* n = root; n; n = node_walk(n, root, false))
        if (is_el(n))
            callback(w, (Element*)n, CB_MOVED, 0, NULL);
}

/**
 * After root changed documents: queue adoptedCallback for its custom elements.
 * @param w (Web*)
 * @param root (Node*)
 * @param from (Document*)
 * @param to (Document*)
 * @return (void)
 */
void web_ce_adopted(Web* w, Node* root, Document* from, Document* to) {
    if (!w->rt->any_ce)
        return;
    JSValue args[2] = {0};
    for (Node* n = root; n; n = node_walk(n, root, false)) {
        NodeX* x = nodex_get(n);
        if (!is_el(n) || !x)
            continue;
        if (x->registry == JS_NULL)
            x->registry = 0;
        if (x->ce_state != CE_CUSTOM)
            continue;
        if (!args[0]) {
            args[0] = web_wrap_node(w, &from->n);
            args[1] = web_wrap_node(w, &to->n);
        }
        callback(w, (Element*)n, CB_ADOPTED, 2, args);
    }
}

/**
 * After an attribute change: queue attributeChangedCallback if it is observed.
 * @param w (Web*)
 * @param e (Element*)
 * @param a (const Attr*)
 * @param old (Str)
 * @param had (bool)
 * @return (void)
 */
void web_ce_attr(Web* w, Element* e, const Attr* a, Str old, bool had) {
    if (!a->ns_uri && a->local == A_is && !had) {
        NodeX* y = nodex(&e->n);
        if (!y->is)
            y->is_ignored = true;
    }
    NodeX* x = nodex_get(&e->n);
    if (!x || x->ce_state != CE_CUSTOM || !x->ce)
        return;
    CEDef* d = x->ce;
    for (size_t i = 0; i < d->observed.n; i++)
        if (d->observed.p[i] == a->local) {
            JSValue args[4] = {web_atom(w, a->local), had ? web_str(w, old) : JS_NULL,
                               a->value.p ? web_str(w, a->value) : JS_NULL,
                               a->ns_uri ? web_atom(w, a->ns_uri) : JS_NULL};
            callback(w, e, CB_ATTR, 4, args);
            break;
        }
    if (d->form && !a->ns_uri && (a->local == A_form || a->local == A_disabled))
        web_face_update(w, e, false);
}

/**
 * Tell whether e is an upgraded form-associated custom element.
 * @param e (const Element*)
 * @return (bool)
 */
bool web_ce_is_face(const Element* e) {
    NodeX* x = nodex_get(&e->n);
    return x && x->ce && x->ce->form && x->ce_state == CE_CUSTOM;
}

/**
 * Queue the form callback called name for a form-associated custom element.
 * @param e (Element*)
 * @param name (const char*)
 * @param argc (int)
 * @param argv (const JSValue*)
 * @return (void)
 */
void web_ce_form(Element* e, const char* name, int argc, const JSValue* argv) {
    Web* w = web_of_node(&e->n);
    if (w && web_ce_is_face(e))
        for (int i = CB_FORM_ASSOC; i < CB_COUNT; i++)
            if (!strcmp(cb_names[i], name))
                callback(w, e, (Callback)i, argc, argv);
}

static const char* const flag_names[] = {
    "valueMissing",   "typeMismatch",  "patternMismatch", "tooLong",  "tooShort",
    "rangeUnderflow", "rangeOverflow", "stepMismatch",    "badInput", "customError"};

/**
 * Mark the values an ElementInternals holds.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void internals_trace(JSTracer* t, void* p) {
    WebInternals* i = p;
    js_trace(t, i->el);
    js_trace(t, i->value);
    js_trace(t, i->state);
    js_trace(t, i->states);
    js_trace(t, i->anchor);
    js_trace(t, i->form);
    js_trace(t, i->message);
}

WEB_CLASS(ElementInternals, .trace = internals_trace);
static const char internals_key;

/**
 * Return the internals of an element, or NULL when none were made.
 * @param e (const Element*)
 * @return (WebInternals*)
 */
WebInternals* web_internals(const Element* e) {
    NodeX* x = nodex_get(&e->n);
    if (!x || !x->internals_attached)
        return NULL;
    return web_unwrap(*web_state(NULL, (void*)(uintptr_t)e, &internals_key), WI_ElementInternals);
}

/**
 * Return the internals of an element, made on first use.
 * @param w (Web*)
 * @param e (Element*)
 * @return (WebInternals*)
 */
static WebInternals* make_internals(Web* w, Element* e) {
    WebInternals* i = web_internals(e);
    if (i)
        return i;
    i        = web_obj_new(w, WI_ElementInternals, sizeof *i);
    i->el    = web_wrap_node(w, &e->n);
    i->value = i->state = i->form    = JS_NULL;
    i->message                       = js_string(w->cx, S(""));
    nodex(&e->n)->internals_attached = true;
    *web_state(w, e, &internals_key) = i->o.self;
    return i;
}

WEB_OP(HTMLElement, attachInternals) {
    NodeX* x = nodex(NODE);
    if (web_is_value(ELEM))
        return web_fail(w, "NotSupportedError",
                        "Unable to attach ElementInternals to a customized built-in element.");
    CEDef* d = x->ce ? x->ce : lookup(registry_of(NODE), ELEM->ns, ELEM->tag, 0);
    if (!d)
        return web_fail(w, "NotSupportedError",
                        "Unable to attach ElementInternals to non-custom elements.");
    if (d->no_internals)
        return web_fail(w, "NotSupportedError",
                        "ElementInternals is disabled by disabledFeature static field.");
    if (x->internals_taken)
        return web_fail(w, "NotSupportedError",
                        "ElementInternals for the specified element was already attached.");
    if (x->ce_state != CE_CUSTOM && x->ce_state != CE_PRECUSTOM)
        return web_fail(w, "NotSupportedError",
                        "The attachInternals() function cannot be called prior to the execution of "
                        "the custom element constructor.");
    x->internals_taken = true;
    return make_internals(w->w, ELEM)->o.self;
}

#define INT ((WebInternals*)w->self)

/**
 * Return the element of an ElementInternals.
 * @param i (WebInternals*)
 * @return (Element*)
 */
static Element* int_el(WebInternals* i) { return (Element*)web_unwrap_node(i->el); }

/**
 * Return the element of `this` if it is form-associated; else throw and return NULL.
 * @param w (WCall*)
 * @return (Element*)
 */
static Element* face(WCall* w) {
    Element* e = int_el(INT);
    NodeX* x   = e ? nodex_get(&e->n) : NULL;
    if (x && x->ce && x->ce->form)
        return e;
    web_fail(w, "NotSupportedError", "The target element is not a form-associated custom element.");
    return NULL;
}

WEB_GET(ElementInternals, shadowRoot) {
    Element* e = int_el(INT);
    return e && e->shadow ? web_wrap_node(w->w, e->shadow) : JS_NULL;
}

WEB_OP(ElementInternals, setFormValue) {
    if (!face(w))
        return JS_EXCEPTION;
    INT->value = w->a[0].kind == WT_UNDEF  ? JS_NULL
                 : js_is_object(w->a[0].v) ? w->a[0].v
                                           : web_str(w->w, w->a[0].s);
    INT->state = !w->a[1].has               ? INT->value
                 : w->a[1].kind == WT_UNDEF ? JS_NULL
                 : js_is_object(w->a[1].v)  ? w->a[1].v
                                            : web_str(w->w, w->a[1].s);
    return JS_UNDEFINED;
}

WEB_GET(ElementInternals, form) {
    Element* e = face(w);
    return e ? web_form_owner_js(w->w, e) : JS_EXCEPTION;
}

/**
 * Restyle an element after its validity or custom states changed.
 * @param w (Web*)
 * @param e (Element*)
 * @return (void)
 */
static void face_restyle(Web* w, Element* e) {
    if (e->n.in_document && w->page && w->doc == e->n.doc && page_style(w->page))
        style_state_changed(page_style(w->page), e);
}

WEB_OP(ElementInternals, setValidity) {
    Element* e = face(w);
    if (!e)
        return JS_EXCEPTION;
    const WVal* f = w->a[0].dict;
    u16 bits      = 0;

    const WebDict* dict = &web_dicts[w->m->sigs[0].args[0].t->ref];
    for (int i = 0; i < dict->n; i++)
        if (f[i].b)
            for (int k = 0; k < 10; k++)
                if (!strcmp(dict->m[i].name, flag_names[k]))
                    bits |= (u16)(1 << k);
    if (bits && !(w->a[1].has && w->a[1].s.n))
        return web_type_error(w, "The second argument should not be empty if one or more flags in "
                                 "the first argument are true.");
    Element* anchor = w->a[2].has ? w->a[2].p : NULL;
    if (anchor) {
        bool in = false;
        for (Node* n = &anchor->n; n; n = n->parent           ? n->parent
                                          : n->is_shadow_root ? &node_host(n)->n
                                                              : NULL)
            if (n == &e->n && &anchor->n != n)
                in = true;
        if (!in)
            return web_fail(
                w, "NotFoundError",
                "The Element provided is not a shadow-including descendant of this element.");
    }
    INT->validity = bits;
    INT->message  = bits ? web_str(w->w, w->a[1].s) : js_string(w->cx, S(""));
    INT->anchor   = anchor ? w->a[2].v : JS_NULL;
    face_restyle(w->w, e);
    return JS_UNDEFINED;
}

/**
 * Tell whether the element is barred from constraint validation.
 * @param e (Element*)
 * @return (bool)
 */
static bool barred(Element* e) {
    if (web_el_disabled(e) || el_has(e, A_readonly))
        return true;
    for (Node* p = e->n.parent; p; p = p->parent)
        if (el_is(p, T_datalist))
            return true;
    return false;
}

WEB_GET(ElementInternals, willValidate) {
    Element* e = face(w);
    return e ? js_bool(!barred(e)) : JS_EXCEPTION;
}

WEB_GET(ElementInternals, validationMessage) { return face(w) ? INT->message : JS_EXCEPTION; }

/**
 * Tell whether the element is valid, firing "invalid" at it when it is not.
 * @param w (WCall*)
 * @param e (Element*)
 * @return (bool)
 */
static bool check(WCall* w, Element* e) {
    if (barred(e) || !INT->validity)
        return true;
    web_dispatch_simple(w->w, &e->n, S("invalid"), (EventInit){.cancelable = true});
    return false;
}

WEB_OP(ElementInternals, checkValidity) {
    Element* e = face(w);
    return e ? js_bool(check(w, e)) : JS_EXCEPTION;
}

WEB_OP(ElementInternals, reportValidity) {
    Element* e = face(w);
    return e ? js_bool(check(w, e)) : JS_EXCEPTION;
}

/**
 * Collection filter: labels whose labeled control is the element ud.
 * @param l (Element*)
 * @param root (Node*)
 * @param ud (void*)
 * @return (bool)
 */
static bool labels_match(Element* l, Node* root, void* ud) {
    Element* e = ud;
    if (!el_is(&l->n, T_label))
        return false;
    const Attr* f = el_attr_ns(l, 0, A_for);
    if (f)
        return e->id && str_eq(f->value, atom_str(e->id));
    return node_contains(&l->n, &e->n) && web_label_control(l) == e;
}

WEB_GET(ElementInternals, labels) {
    Element* e = face(w);
    return e ? web_collection_filter(w->w, WI_NodeList, node_root(&e->n), labels_match, e)
             : JS_EXCEPTION;
}

typedef struct States {
    WebObj o;
    JSValue set, el;
} States;

/**
 * Mark the backing Set and the element.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void states_trace(JSTracer* t, void* p) {
    js_trace(t, ((States*)p)->set);
    js_trace(t, ((States*)p)->el);
}

/**
 * Return the slot of the Set behind a CustomStateSet, filled on first use.
 * @param p (void*)
 * @return (JSValue*)
 */
static JSValue* states_set(void* p) {
    States* s = p;
    if (!s->set)
        s->set = js_map_new(s->o.w->cx, true);
    return &s->set;
}

/**
 * Restyle the element after its state set changed.
 * @param w (Web*)
 * @param p (void*)
 * @return (void)
 */
static void states_changed(Web* w, void* p) {
    Element* e = (Element*)web_unwrap_node(((States*)p)->el);
    if (e)
        face_restyle(w, e);
}

WEB_CLASS(CustomStateSet, .trace = states_trace, .backing = states_set,
          .backing_changed = states_changed);
WEB_EXPOSE(CustomStateSet)

WEB_GET(ElementInternals, states) {
    States* s          = web_obj_new(w->w, WI_CustomStateSet, sizeof *s);
    s->el              = INT->el;
    return INT->states = s->o.self;
}

/**
 * Tell whether :state(name) matches the element.
 * @param e (const Element*)
 * @param name (Str)
 * @return (bool)
 */
bool web_custom_state(const Element* e, Str name) {
    WebInternals* i = web_internals(e);
    States* s       = i && i->states ? web_unwrap(i->states, WI_CustomStateSet) : NULL;
    if (!s || !s->set)
        return false;
    JSContext* cx = s->o.w->cx;
    JSValue k = js_string(cx, name), r = js_call(cx, js_get(cx, s->set, S("has")), s->set, 1, &k);
    if (js_is_exception(r))
        js_take_exception(cx);
    return r == JS_TRUE;
}

typedef struct Validity {
    WebObj o;
    JSValue owner;
    u16 (*flags)(JSValue owner);
} Validity;

/**
 * Mark the object the flags are asked from.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void validity_trace(JSTracer* t, void* p) { js_trace(t, ((Validity*)p)->owner); }

WEB_CLASS(ValidityState, .trace = validity_trace);

/**
 * Create a ValidityState that asks flags(owner) at every access.
 * @param w (Web*)
 * @param owner (JSValue)
 * @param flags (u16 (*)(JSValue))
 * @return (JSValue)
 */
JSValue web_validity_state(Web* w, JSValue owner, u16 (*flags)(JSValue)) {
    Validity* v = web_obj_new(w, WI_ValidityState, sizeof *v);
    v->owner    = owner;
    v->flags    = flags;
    return v->o.self;
}

/**
 * Return the validity flags set through ElementInternals.
 * @param owner (JSValue)
 * @return (u16)
 */
static u16 internals_flags(JSValue owner) {
    WebInternals* i = web_unwrap(owner, WI_ElementInternals);
    return i ? i->validity : 0;
}

static const char validity_key;

WEB_GET(ElementInternals, validity) {
    if (!face(w))
        return JS_EXCEPTION;
    JSValue v = *web_same(w->w, INT, WI_ElementInternals, &validity_key);
    if (!v) {
        v = web_validity_state(w->w, INT->o.self, internals_flags);
        *web_same(w->w, INT, WI_ElementInternals, &validity_key) = v;
    }
    return v;
}

/**
 * Return the current flags of `this`, one bit per name in flag_names.
 * @param w (WCall*)
 * @return (u16)
 */
static u16 validity_bits(WCall* w) {
    Validity* v = w->self;
    return v->flags(v->owner);
}

#define FLAG(name, bit)                                                                            \
    WEB_GET(ValidityState, name) { return js_bool(validity_bits(w) >> bit & 1); }

FLAG(valueMissing, 0)

FLAG(typeMismatch, 1)

FLAG(patternMismatch, 2)

FLAG(tooLong, 3)

FLAG(tooShort, 4)

FLAG(rangeUnderflow, 5)

FLAG(rangeOverflow, 6)

FLAG(stepMismatch, 7)

FLAG(badInput, 8)

FLAG(customError, 9)

WEB_GET(ValidityState, valid) { return js_bool(!validity_bits(w)); }

/**
 * Form owner or disabled state may have changed: tell a form-associated custom element.
 * @param w (Web*)
 * @param e (Element*)
 * @param upgraded (bool)
 * @return (void)
 */
void web_face_update(Web* w, Element* e, bool upgraded) {
    WebInternals* i = make_internals(w, e);
    JSValue form    = web_form_owner_js(w, e);
    if (form != i->form) {
        i->form = form;
        callback(w, e, CB_FORM_ASSOC, 1, &form);
    }
    bool dis = web_el_disabled(e);
    if (dis != i->disabled) {
        i->disabled = dis;
        JSValue v   = js_bool(dis);
        callback(w, e, CB_FORM_DISABLED, 1, &v);
    }
}
