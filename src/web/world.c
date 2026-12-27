#include "event.h"

struct WorldNode {
    Web* w;
    JSValue wrapper;
    WebSames same;
    struct WorldNode* next;
};

/**
 * Return the window that a node belongs to, whichever world is running; NULL if there is none.
 * @param n (const Node*)
 * @return (Web*)
 */
Web* web_home_of(const Node* n) {
    Web* w = web_doc(n->doc)->w;
    return w && w->home ? w->home : w;
}

/**
 * Return the world of the running script in another window, or that script's own when it has none
 * there.
 * @param w (Web*) a window
 * @return (Web*)
 */
Web* web_world_in(Web* w) {
    Web* cur = w->rt->world;
    if (w->home)
        w = w->home;
    if (!cur || cur->home == w)
        return cur ? cur : w;
    for (size_t i = 0; i < w->worlds.n; i++)
        if (w->worlds.p[i]->world_key == cur->world_key)
            return w->worlds.p[i];
    return cur;
}

/**
 * Return the entry of a node in the world w, made on demand.
 * @param w (Web*)
 * @param n (Node*)
 * @return (struct WorldNode*)
 */
static struct WorldNode* entry(Web* w, Node* n) {
    NodeX* x = nodex(n);
    for (struct WorldNode* e = x->worlds; e; e = e->next)
        if (e->w == w)
            return e;
    struct WorldNode* e = xcalloc(1, sizeof *e);
    e->w                = w;
    e->next             = x->worlds;
    return x->worlds    = e;
}

/**
 * Return the live wrapper that a world has for a node, or 0.
 * @param w (Web*)
 * @param n (Node*)
 * @return (JSValue)
 */
JSValue web_world_wrapper(Web* w, Node* n) {
    struct WorldNode* e = entry(w, n);
    if (e->wrapper && !js_is_live(w->rt->rt, e->wrapper)) {
        js_set_opaque(e->wrapper, NULL);
        e->wrapper = 0;
        n->pins--;
    }
    return e->wrapper;
}

/**
 * Make obj the wrapper of a node in a world.
 * @param w (Web*)
 * @param n (Node*)
 * @param obj (JSValue)
 * @return (void)
 */
void web_world_wrapped(Web* w, Node* n, JSValue obj) {
    entry(w, n)->wrapper = obj;
    n->pins++;
}

/**
 * Return the cached [SameObject] values of a node in a world.
 * @param w (Web*)
 * @param n (Node*)
 * @return (WebSames*)
 */
WebSames* web_world_sames(Web* w, Node* n) { return &entry(w, n)->same; }

/**
 * Mark what worlds hold of a node.
 * @param t (JSTracer*)
 * @param x (const NodeX*)
 * @return (void)
 */
void web_world_trace(JSTracer* t, const NodeX* x) {
    for (struct WorldNode* e = x->worlds; e; e = e->next) {
        if (e->wrapper)
            js_trace(t, e->wrapper);
        web_same_trace(t, &e->same);
    }
}

/**
 * Count the wrappers that worlds have for a node.
 * @param x (const NodeX*) may be NULL
 * @return (u32)
 */
u32 web_world_pins(const NodeX* x) {
    u32 n = 0;
    for (struct WorldNode* e = x ? x->worlds : NULL; e; e = e->next)
        n += e->wrapper != 0;
    return n;
}

/**
 * Forget a wrapper that was collected; false when no world made it.
 * @param x (NodeX*) may be NULL
 * @param obj (JSValue)
 * @return (bool)
 */
bool web_world_unwrapped(NodeX* x, JSValue obj) {
    for (struct WorldNode* e = x ? x->worlds : NULL; e; e = e->next)
        if (e->wrapper == obj) {
            e->wrapper = 0;
            return true;
        }
    return false;
}

/**
 * Free what worlds know of a node that goes away; their wrappers become inert.
 * @param n (Node*)
 * @param x (NodeX*)
 * @return (void)
 */
void web_world_node_gone(Node* n, NodeX* x) {
    while (x->worlds) {
        struct WorldNode* e = x->worlds;
        x->worlds           = e->next;
        if (e->wrapper) {
            js_set_opaque(e->wrapper, NULL);
            n->pins--;
        }
        vec_free(&e->same);
        free(e);
    }
}

/**
 * Return the Attr that the running world has among those of one attribute, or NULL.
 * @param rt (const WebRT*)
 * @param x (AttrNode*) the first of them
 * @return (AttrNode*)
 */
AttrNode* web_world_attr(const WebRT* rt, AttrNode* x) {
    while (x && x->world != rt->world)
        x = x->others;
    return x;
}

/**
 * Copy plain data into another realm; null for what cannot be copied.
 * @param to (Web*)
 * @param v (JSValue)
 * @return (JSValue)
 */
static JSValue copy_of(Web* to, JSValue v) {
    bool list = js_is_array(to->cx, v);
    WCall c   = {.cx = to->cx, .w = to};
    JSValue r = web_clone(&c, to, v, NULL, NULL);
    arena_free(&c.ar);
    if (!js_is_exception(r))
        return r;
    js_take_exception(to->cx);
    return list ? js_array(to->cx, NULL, 0) : JS_NULL;
}

/**
 * Tell whether an event target, which is no node or window, was made in a world.
 * @param v (JSValue)
 * @param w (const Web*)
 * @return (bool)
 */
static bool is_of(JSValue v, const Web* w) {
    const WebIfaceId id = web_iface_of(v);
    if (id == WI_NONE || !web_is_a(id, WI_EventTarget) || web_is_a(id, WI_Node) ||
        web_ifaces[id].flags & WIF_GLOBAL)
        return false;
    const WebObj* o = js_opaque_any(v, NULL);
    return o && o->w && !o->w->home == !w->home && o->w->world_key == w->world_key;
}

/**
 * Return a value as another world of the same runtime may see it: nodes and windows are its own
 * views of the same things, data is copied, other objects of other worlds are null.
 * @param to (Web*)
 * @param v (JSValue) may be 0
 * @return (JSValue)
 */
JSValue web_world_view(Web* to, JSValue v) {
    if (!js_is_object(v))
        return v;
    WebRT* rt   = to->rt;
    Web* was    = web_world_set(rt, to);
    Node* n     = web_unwrap_node(v);
    JSValue r   = 0;
    Page* other = n ? NULL : web_xwin_page(rt, v);
    if (n && n->type != NODE_ATTR)
        r = web_wrap_node(to, n);
    else if (web_iface_of(v) == WI_Window) {
        Web* from = web_unwrap(v, WI_Window);
        r         = from->page ? web_window_for(to, from->page) : JS_NULL;
    } else if (other)
        r = web_window_for(to, other);
    else if (is_of(v, to))
        r = v;
    else
        r = copy_of(to, v);
    rt->world = was;
    return r;
}

/**
 * Return an event as listeners of another world get it: a second object that lives as long.
 * @param to (Web*) the realm of the listener
 * @param e (WebEvent*)
 * @return (WebEvent*)
 */
WebEvent* web_event_view(Web* to, WebEvent* e) {
    WebEvent* v = NULL;
    for (size_t i = 0; i < e->views.n && !v; i++) {
        WebEvent* have = js_opaque_any(e->views.p[i], NULL);
        if (have->o.w == to)
            v = have;
    }
    if (!v) {
        v              = web_obj_new(to, e->o.iface, sizeof *v);
        v->type        = e->type;
        v->bubbles     = e->bubbles;
        v->cancelable  = e->cancelable;
        v->composed    = e->composed;
        v->trusted     = e->trusted;
        v->initialized = true;
        v->is_click    = e->is_click;
        v->time        = e->time;
        v->mods        = e->mods;
        v->which       = e->which;
        v->slots       = xcalloc(e->nslots, sizeof(JSValue));
        v->nslots      = e->nslots;
        vec_push(&e->views, v->o.self);
        for (u16 i = 0; i < e->nslots; i++)
            v->slots[i] = web_world_view(to, e->slots[i]);
    }
    v->phase       = e->phase;
    v->canceled    = e->canceled;
    v->stop        = e->stop;
    v->stop_now    = e->stop_now;
    v->passive     = e->passive;
    v->dispatching = true;
    v->path        = e->path;
    v->target      = web_world_view(to, e->target);
    v->related     = web_world_view(to, e->related);
    v->current     = web_world_view(to, e->current);
    return v;
}

/**
 * Take over what a listener did to its view of an event.
 * @param e (WebEvent*)
 * @param v (WebEvent*)
 * @return (void)
 */
void web_event_viewed(WebEvent* e, WebEvent* v) {
    e->canceled    = v->canceled;
    e->stop        = v->stop;
    e->stop_now    = v->stop_now;
    v->dispatching = false;
    v->path        = NULL;
}

/**
 * Run native code of a tool in a realm or an isolated world.
 * @param w (Web*)
 * @param fn (void (*)(Web* w, JSContext* cx, void* ud)) leaves no exception pending
 * @param ud (void*)
 * @return (void)
 */
void web_tool_run(Web* w, void (*fn)(Web* w, JSContext* cx, void* ud), void* ud) {
    if (w->dead)
        return;
    web_enter(w);
    Web* was     = web_world_set(w->rt, w);
    JSValue hold = web_window(w);
    fn(w, w->cx, ud);
    w->rt->world = was;
    web_leave(w);
    __asm__ volatile("" : : "r"(hold));
}

/**
 * Return the isolated world of a window that belongs to key, made on first use; NULL when the
 * window is gone. eval: its scripts may compile text.
 * @param w (Web*)
 * @param key (const void*) only compared
 * @param eval (bool)
 * @return (Web*)
 */
Web* web_world(Web* w, const void* key, bool eval) {
    if (!w || w->dead || !w->page || w->home)
        return NULL;
    for (size_t i = 0; i < w->worlds.n; i++)
        if (w->worlds.p[i]->world_key == key)
            return w->worlds.p[i];
    Web* x        = web_world_make(w);
    x->world_key  = key;
    x->world_eval = eval;
    vec_push(&w->worlds, x);
    return x;
}

/**
 * Tell whether script of an isolated world is running.
 * @param rt (JSRuntime*)
 * @return (bool)
 */
bool web_in_world(JSRuntime* rt) { return web_rt(rt)->world != NULL; }

/**
 * Shut down the worlds of a window.
 * @param w (Web*)
 * @return (void)
 */
void web_worlds_free(Web* w) {
    while (w->worlds.n)
        web_free(vec_pop(&w->worlds));
    vec_free(&w->worlds);
}

/**
 * Return when a window or one of its worlds needs web_run_timers next; INFINITY if idle.
 * @param w (Web*)
 * @return (f64)
 */
f64 web_next_timer(Web* w) {
    f64 at = web_own_next_timer(w);
    for (size_t i = 0; i < w->worlds.n; i++)
        at = MIN(at, web_own_next_timer(w->worlds.p[i]));
    return at;
}

/**
 * Run the messages, tasks, timers and idle callbacks due at now; true if any ran.
 * @param w (Web*)
 * @param now (f64)
 * @return (bool)
 */
bool web_run_timers(Web* w, f64 now) {
    WebRT* rt    = w->rt;
    JSValue hold = js_global(w->cx);
    bool any     = web_own_timers(w, now);
    for (size_t i = 0; i < w->worlds.n; i++) {
        Web* was = web_world_set(rt, w->worlds.p[i]);
        any |= web_own_timers(w->worlds.p[i], now);
        rt->world = was;
    }
    __asm__ volatile("" : : "r"(hold));
    return any;
}

/**
 * Tell whether a window or one of its worlds has something to do in the next frame.
 * @param w (Web*)
 * @return (bool)
 */
bool web_wants_frame(Web* w) {
    bool wants = web_own_wants_frame(w) || web_webgl_waiting(w) || web_webgpu_waiting(w);
    for (size_t i = 0; i < w->worlds.n && !wants; i++)
        wants = web_own_wants_frame(w->worlds.p[i]);
    return wants;
}

/**
 * Run the animation frame callbacks that were there at the call; false if there were none.
 * @param w (Web*)
 * @param now (f64)
 * @return (bool)
 */
bool web_run_animation_frames(Web* w, f64 now) {
    WebRT* rt    = w->rt;
    JSValue hold = js_global(w->cx);
    if (web_webgl_busy(w) || web_webgpu_busy(w))
        return false;
    bool any = web_own_animation_frames(w, now);
    for (size_t i = 0; i < w->worlds.n; i++) {
        Web* was = web_world_set(rt, w->worlds.p[i]);
        any |= web_own_animation_frames(w->worlds.p[i], now);
        rt->world = was;
    }
    __asm__ volatile("" : : "r"(hold));
    return any;
}

/**
 * Tell whether observers of a window or its worlds wait for the next frame.
 * @param w (Web*)
 * @return (bool)
 */
bool web_observers_waiting(Web* w) {
    bool waits = web_own_observers_waiting(w);
    for (size_t i = 0; i < w->worlds.n && !waits; i++)
        waits = web_own_observers_waiting(w->worlds.p[i]);
    return waits;
}

/**
 * Do a step of the frame for a window and then for each of its worlds.
 * @param w (Web*)
 * @param step (void (*)(Web*))
 * @return (void)
 */
static void each_world(Web* w, void (*step)(Web*)) {
    WebRT* rt    = w->rt;
    JSValue hold = js_global(w->cx);
    step(w);
    for (size_t i = 0; i < w->worlds.n; i++) {
        Web* was = web_world_set(rt, w->worlds.p[i]);
        step(w->worlds.p[i]);
        rt->world = was;
    }
    __asm__ volatile("" : : "r"(hold));
}

/**
 * Deliver the sizes and intersections that observers wait for.
 * @param w (Web*)
 * @return (void)
 */
void web_run_observers(Web* w) { each_world(w, web_own_observers); }

/**
 * Fire the change events of media queries.
 * @param w (Web*)
 * @return (void)
 */
void web_media_update(Web* w) { each_world(w, web_own_media_update); }

/**
 * Settle the promises of animations.
 * @param w (Web*)
 * @return (void)
 */
void web_animations_tick(Web* w) { each_world(w, web_own_animations_tick); }

/**
 * Settle the promises of fonts and fire the events of document.fonts.
 * @param w (Web*)
 * @return (void)
 */
void web_fonts_tick(Web* w) { each_world(w, web_own_fonts_tick); }
