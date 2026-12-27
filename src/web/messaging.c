#include "event.h"
#include "link.h"
#include <pthread.h>
#include <stdatomic.h>

typedef struct CloneJob {
    WCall* w;
    Web* to;
    JSValue made;
    const WSeq* move;
} CloneJob;

/**
 * Clone hook: throw a DataCloneError in place of the engine's error.
 * @param cx (JSContext*)
 * @param msg (const char*)
 * @param ud (void*)
 * @return (void)
 */
static void clone_error(JSContext* cx, const char* msg, void* ud) {
    js_take_exception(cx);
    web_fail(((CloneJob*)ud)->w, "DataCloneError", "%s", msg);
}

/**
 * Return the class operations of a web object, or NULL for any other value.
 * @param v (JSValue)
 * @return (const WebClassOps*)
 */
static const WebClassOps* host_ops(JSValue v) {
    WebIfaceId id = web_iface_of(v);
    return id == WI_NONE ? NULL : web_ifaces[id].ops;
}

/**
 * Clone hook: write a web object as its index in `made`, cloning it unless transferred.
 * @param cx (JSContext*)
 * @param obj (JSValue)
 * @param out (Buf*)
 * @param ud (void*)
 * @return (bool)
 */
static bool write_host(JSContext* cx, JSValue obj, Buf* out, void* ud) {
    CloneJob* j = ud;
    u32 at = 0, n = j->move ? j->move->n : 0;
    while (at < n && j->move->v[at].v != obj)
        at++;
    if (at == n) {
        const WebClassOps* ops = host_ops(obj);
        if (!ops || !ops->clone)
            return false;
        JSValue v = ops->clone(j->to, js_opaque_any(obj, NULL));
        if (js_is_exception(v))
            return false;
        at = (u32)js_length(cx, j->made);
        js_array_push(cx, j->made, v);
    }
    buf_printf(out, "%u", at);
    return true;
}

/**
 * Clone hook: return the object in `made` at the index that write_host() wrote.
 * @param cx (JSContext*)
 * @param bytes (Str)
 * @param ud (void*)
 * @return (JSValue)
 */
static JSValue read_host(JSContext* cx, Str bytes, void* ud) {
    u32 i = 0;
    for (size_t k = 0; k < bytes.n; k++)
        i = i * 10 + (u32)(bytes.p[k] - '0');
    return js_get_index(cx, ((CloneJob*)ud)->made, i);
}

/**
 * Clone v into the realm of `to`, moving the objects in `move`; *ports gets the moved ports.
 * @param w (WCall*)
 * @param to (Web*)
 * @param v (JSValue)
 * @param move (const WSeq*)
 * @param ports (JSValue*)
 * @return (JSValue)
 */
JSValue web_clone(WCall* w, Web* to, JSValue v, const WSeq* move, JSValue* ports) {
    JSContext* cx = w->cx;
    u32 n         = move ? move->n : 0;
    CloneJob j    = {w, to, js_array(cx, NULL, 0), move};
    JSValue *raw  = arena_array(&w->ar, JSValue, n + 1),
            list  = ports ? js_array(to->cx, NULL, 0) : 0;
    for (u32 i = 0; i < n; i++) {
        raw[i] = move->v[i].v;
        js_array_push(cx, j.made, JS_NULL);
        if (!js_opaque_any(raw[i], NULL))
            continue;
        const WebClassOps* ops = host_ops(raw[i]);
        if (!ops || !ops->transfer)
            return web_fail(w, "DataCloneError",
                            "Value at index %u does not have a transferable type.", i);
        for (u32 k = 0; k < i; k++)
            if (raw[k] == raw[i])
                return web_fail(w, "DataCloneError",
                                "Port at index %u is a duplicate of an earlier port.", i);
    }
    JSCloneHooks h = {
        .write_host = write_host, .read_host = read_host, .throw_error = clone_error, .ud = &j};
    JSCloned* c = js_clone_write(cx, v, raw, (int)n, &h);
    if (!c)
        return JS_EXCEPTION;
    Web* from = web_caller(w);
    if (web_unshared(from) && js_clone_shares(c)) {
        js_clone_free(c);
        return web_fail(w, "DataCloneError",
                        "SharedArrayBuffer transfer requires self.crossOriginIsolated.");
    }
    JSValue r = 0;
    for (u32 i = 0; i < n; i++)
        if (js_opaque_any(raw[i], NULL)) {
            void* self = js_opaque_any(raw[i], NULL);
            JSValue x =
                host_ops(raw[i])->transfer(to, self, true)
                    ? host_ops(raw[i])->transfer(to, self, false)
                    : web_fail(w, "DataCloneError", "Port at index %u is already neutered.", i);
            if (js_is_exception(x)) {
                r = x;
                break;
            }
            js_set_index(cx, j.made, i, x);
            if (ports && web_unwrap(x, WI_MessagePort))
                js_array_push(to->cx, list, x);
        }
    if (ports)
        *ports = web_frozen(to, list);
    if (!r && ports && to != from && js_clone_bound(c) && web_cluster(to) != web_cluster(from)) {
        *ports = JS_UNDEFINED;
        r      = JS_NULL;
    }
    if (!r)
        r = js_clone_read(to->cx, c, &h);
    js_clone_free(c);
    __asm__ volatile("" : : "r"(j.made));
    return r;
}

WEB_OP(WindowOrWorkerGlobalScope, structuredClone) {
    return web_clone(w, w->w, w->a[0].v, &w->a[1].dict[WD_StructuredSerializeOptions_transfer].seq,
                     NULL);
}

/**
 * Make a `message` event; ports 0 means none, undefined makes it a `messageerror`.
 * @param w (Web*)
 * @param data (JSValue)
 * @param origin (Str)
 * @param ports (JSValue)
 * @param source (JSValue)
 * @return (WebEvent*)
 */
WebEvent* web_message_event(Web* w, JSValue data, Str origin, JSValue ports, JSValue source) {
    const bool lost = js_is_undefined(ports);
    WebEvent* e =
        web_event_new(w, WI_MessageEvent, lost ? S("messageerror") : S("message"), (EventInit){0});
    web_event_set(e, "data", data);
    web_event_set(e, "origin", web_str(w, origin));
    web_event_set(e, "lastEventId", web_str(w, S("")));
    web_event_set(e, "ports", ports && !lost ? ports : web_frozen(w, js_array(w->cx, NULL, 0)));
    web_event_set(e, "source", source);
    return e;
}

/**
 * Task: fire a window message, unless the document no longer has the target origin.
 * @param w (Web*)
 * @param msg (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void window_message(Web* w, JSValue msg, void* ud) {
    JSContext* cx  = w->cx;
    JSValue target = js_get_index(cx, msg, 4);
    if (js_is_string(target)) {
        Buf o = {0};
        web_origin(w, &o);
        bool ok = str_eq(js_str_atomic(cx, target), buf_str(&o)) && !str_eq(buf_str(&o), S("null"));
        buf_free(&o);
        if (!ok)
            return;
    }
    Arena a     = {0};
    Str origin  = arena_str(&a, js_str_atomic(cx, js_get_index(cx, msg, 2)));
    WebEvent* e = web_message_event(w, js_get_index(cx, msg, 0), origin, js_get_index(cx, msg, 1),
                                    js_get_index(cx, msg, 3));
    Str from    = js_str_atomic(cx, js_get_index(cx, msg, 2));
    e->from_origin    = (Str){str_dupz(from), from.n};
    e->from_origin_id = (u64)js_as_number(js_get_index(cx, msg, 5));
    web_dispatch(w, web_window(w), e);
    arena_free(&a);
}

/**
 * Queue a message for a window.
 * @param to (Web*)
 * @param items (const JSValue[6]) data, ports, origin, source, the origin it is for or null, and
 * the number of the origin
 * @return (void)
 */
void web_window_message(Web* to, const JSValue items[6]) {
    web_post_task(to, window_message, js_array(to->cx, items, 6), NULL, 0);
}

/**
 * Append the origin that a message is for, nothing when any may have it.
 * @param w (WCall*)
 * @param from (Web*) who sends it
 * @param target (Str) as the script gave it
 * @param out (Buf*)
 * @return (bool) false: it is no address, and the error is pending
 */
bool web_target_origin(WCall* w, Web* from, Str target, Buf* out) {
    Url u;
    if (str_eq(target, S("/"))) {
        web_origin(from, out);
        return true;
    }
    if (str_eq(target, S("*")))
        return true;
    if (!url_parse(target, NULL, &u)) {
        web_fail(w, "SyntaxError",
                 "Invalid target origin '" STR_FMT "' in a call to 'postMessage'.",
                 STR_ARG(target));
        return false;
    }
    url_origin(&u, out);
    url_free(&u);
    return true;
}

WEB_OP(Window, postMessage) {
    Web *from = web_caller(w), *to = w->self;
    const WVal* opt = &w->a[1];
    Str target;
    const WSeq* move;
    if (w->overload == 0) {
        target = w->a[1].s;
        move   = w->a[2].has ? &w->a[2].seq : NULL;
    } else {
        target = opt->dict[WD_WindowPostMessageOptions_targetOrigin].s;
        move   = &opt->dict[WD_WindowPostMessageOptions_transfer].seq;
    }
    JSValue want = JS_NULL;
    Buf o        = {0};
    if (!web_target_origin(w, from, target, &o))
        return JS_EXCEPTION;
    if (o.n)
        want = web_str(from, buf_str(&o));
    o.n = 0;
    if (to->dead)
        return JS_UNDEFINED;
    JSValue ports = 0, data = web_clone(w, to, w->a[0].v, move, &ports);
    if (js_is_exception(data))
        return data;
    web_origin(from, &o);
    JSValue items[6] = {data,
                        ports,
                        web_str(to, buf_str(&o)),
                        from->page ? web_window_for(to, from->page) : JS_NULL,
                        want,
                        js_number((f64)web_origin_id(from))};
    if (from == to && str_eq(target, S("/")))
        items[4] = JS_NULL;
    buf_free(&o);
    web_window_message(to, items);
    return JS_UNDEFINED;
}

/**
 * Call postMessage() of window `to` as script of `from` would; returns or throws as it does.
 * @param from (Web*)
 * @param to (Web*)
 * @param argc (int)
 * @param argv (const JSValue*)
 * @return (JSValue)
 */
JSValue web_post_to_window(Web* from, Web* to, int argc, const JSValue* argv) {
    const WebIface* f = &web_ifaces[WI_Window];
    for (int i = 0; i < f->nmembers; i++)
        if (f->members[i].kind == WM_OP && !strcmp(f->members[i].name, "postMessage")) {
            const WebMember* m = &f->members[i];
            WCall w            = {.cx       = from->cx,
                                  .w        = to,
                                  .self     = to,
                                  .this_val = web_window(from),
                                  .m        = m,
                                  .iface    = f};
            JSValue r          = web_invoke(&w, m->sigs, m->nsigs, m->fn, argc, argv);
            arena_free(&w.ar);
            return r;
        }
    return JS_UNDEFINED;
}

typedef struct Port {
    WebTarget t;
    JSValue peer;
    bool started, closed, detached;
    VEC(JSValue) q;
    Link* link;
    int end;
} Port;

/**
 * Tracer of MessagePort: the other end and the waiting messages.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void port_trace(JSTracer* t, void* p) {
    Port* x = p;
    js_trace(t, x->peer);
    for (size_t i = 0; i < x->q.n; i++)
        js_trace(t, x->q.p[i]);
}

/**
 * Drop a reference to a link, from any thread; the last one frees its messages.
 * @param l (Link*)
 * @return (void)
 */
void web_link_unref(Link* l) {
    if (atomic_fetch_sub(&l->refs, 1) != 1)
        return;
    for (int i = 0; i < 2; i++) {
        for (size_t k = 0; k < l->side[i].q.n; k++)
            web_msg_free(l->side[i].q.p[k]);
        vec_free(&l->side[i].q);
        web_inbox_unref(l->side[i].in);
    }
    pthread_mutex_destroy(&l->mu);
    free(l);
}

/**
 * Free a note and its reference to the link.
 * @param p (void*)
 * @return (void)
 */
void web_note_drop(void* p) {
    web_link_unref(((Note*)p)->l);
    free(p);
}

/**
 * Make a note for one end of a link, with a reference to it.
 * @param l (Link*)
 * @param end (int)
 * @return (Note*)
 */
Note* web_note(Link* l, int end) {
    Note* n = xmalloc(sizeof *n);
    atomic_fetch_add(&l->refs, 1);
    *n = (Note){l, end};
    return n;
}

static void link_run(Web* w, void* p);

/**
 * With l->mu held.
 * @param l (Link*)
 * @param end (int)
 * @return (void)
 */
void web_link_ring(Link* l, int end) {
    if (l->side[end].in)
        web_inbox_post(l->side[end].in, 0, l->side[end].wire ? web_wire_run : link_run,
                       web_note_drop, web_note(l, end));
}

/**
 * Detach a port from its link; messages then stay in the mailbox for its successor.
 * @param p (Port*)
 * @return (void)
 */
static void link_leave(Port* p) {
    Link* l = p->link;
    if (!l)
        return;
    pthread_mutex_lock(&l->mu);
    WebInbox* in         = l->side[p->end].in;
    l->side[p->end].port = NULL;
    l->side[p->end].in   = NULL;
    pthread_mutex_unlock(&l->mu);
    web_inbox_unref(in);
    p->link = NULL;
    web_link_unref(l);
}

/**
 * Attach a port to one end of a link, taking over the caller's reference.
 * @param p (Port*)
 * @param l (Link*)
 * @param end (int)
 * @return (void)
 */
static void link_join(Port* p, Link* l, int end) {
    p->link = l;
    p->end  = end;
    pthread_mutex_lock(&l->mu);
    l->side[end].in   = web_inbox_ref(web_inbox(p->t.o.w));
    l->side[end].port = p;
    if (l->side[end].q.n || l->side[1 - end].closed)
        web_link_ring(l, end);
    pthread_mutex_unlock(&l->mu);
}

/**
 * Mark one end of a link as closed and let the other end know.
 * @param l (Link*)
 * @param end (int)
 * @return (void)
 */
void web_link_close(Link* l, int end) {
    pthread_mutex_lock(&l->mu);
    l->side[end].closed = true;
    web_link_ring(l, 1 - end);
    pthread_mutex_unlock(&l->mu);
}

/**
 * Finalizer of MessagePort: free the queue and leave the link.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void port_finalize(JSRuntime* rt, void* p) {
    UNUSED(rt);
    vec_free(&((Port*)p)->q);
    link_leave(p);
}

/**
 * Return the MessagePort behind v, or NULL.
 * @param v (JSValue)
 * @return (Port*)
 */
static Port* port_of(JSValue v) { return web_unwrap(v, WI_MessagePort); }

/**
 * Task: fire the first waiting message at a port that is open and started.
 * @param w (Web*)
 * @param pv (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void deliver(Web* w, JSValue pv, void* ud) {
    Port* p = port_of(pv);
    if (!p || p->closed || p->detached || !p->started || !p->q.n)
        return;
    JSValue m = p->q.p[0];
    vec_remove(&p->q, 0);
    web_dispatch(
        w, pv,
        web_message_event(w, js_get_index(w->cx, m, 0), S(""), js_get_index(w->cx, m, 1), JS_NULL));
}

/**
 * "Start" a port: deliver what waits and what comes; no effect the second time.
 * @param p (Port*)
 * @return (void)
 */
static void start(Port* p) {
    if (p->started || p->closed || p->detached)
        return;
    p->started = true;
    if (p->link) {
        web_keep(p->t.o.w, p);
        pthread_mutex_lock(&p->link->mu);
        if (p->link->side[p->end].q.n)
            web_link_ring(p->link, p->end);
        pthread_mutex_unlock(&p->link->mu);
    }
    for (size_t i = 0; i < p->q.n; i++)
        web_post_task(p->t.o.w, deliver, p->t.o.self, NULL, 0);
}

/**
 * Inbox message: fire all messages waiting at one end of a link, and `close` if the other shut.
 * @param w (Web*)
 * @param data (void*)
 * @return (void)
 */
static void link_run(Web* w, void* data) {
    Note* n     = data;
    Link* l     = n->l;
    LinkSide* s = &l->side[n->end];
    for (;;) {
        pthread_mutex_lock(&l->mu);
        Port* p = s->in == w->inbox ? s->port : NULL;
        if (p && !js_is_live(w->rt->rt, p->t.o.self))
            p = NULL;
        bool over = p && !s->q.n && l->side[1 - n->end].closed;
        WebMsg* m = p && p->started && !p->closed && s->q.n ? s->q.p[0] : NULL;
        if (m)
            vec_remove(&s->q, 0);
        pthread_mutex_unlock(&l->mu);
        JSValue pv = p ? p->t.o.self : 0;
        if (over && !p->closed) {
            p->closed = true;
            web_unkeep(w, p);
            web_fire(w, pv, S("close"), (EventInit){0});
        }
        if (!m)
            break;
        JSValue ports = 0, v = web_msg_read(w, m, &ports);
        web_msg_free(m);
        if (js_is_exception(v)) {
            js_take_exception(w->cx);
            web_dispatch(w, pv,
                         web_event_new(w, WI_MessageEvent, S("messageerror"), (EventInit){0}));
        } else
            web_dispatch(w, pv, web_message_event(w, v, S(""), ports, JS_NULL));
        __asm__ volatile("" : : "r"(pv));
        if (w->dead)
            break;
        web_microtasks(w);
    }
    web_note_drop(n);
}

/**
 * Return the ports of a waiting message, to be sent on.
 * @param w (WCall*)
 * @param m (JSValue) [data, ports]
 * @return (WSeq)
 */
static WSeq ports_of(WCall* w, JSValue m) {
    JSValue list = js_get_index(w->cx, m, 1);
    u32 n        = js_is_object(list) ? (u32)js_length(w->cx, list) : 0;
    WSeq s       = {arena_array(&w->ar, WVal, n + 1), n};
    memset(s.v, 0, (n + 1) * sizeof *s.v);
    for (u32 i = 0; i < n; i++)
        s.v[i].v = js_get_index(w->cx, list, i);
    return s;
}

/**
 * A port goes to another thread: the pair becomes a link, with the messages that wait at this end.
 * NULL: threw, or (nothing pending) already moved.
 * @param w (WCall*)
 * @param port (void*)
 * @return (void*)
 */
void* web_port_detach(WCall* w, void* port) {
    Port *p = port, *o = port_of(p->peer);
    if (p->detached)
        return NULL;
    if (!p->link) {
        Link* l = xcalloc(1, sizeof *l);
        pthread_mutex_init(&l->mu, NULL);
        l->refs = 1;
        for (size_t i = 0; i < p->q.n; i++) {
            const WSeq move = ports_of(w, p->q.p[i]);
            WebMsg* m       = web_msg_write(w, js_get_index(w->cx, p->q.p[i], 0), &move);
            if (m && js_is_undefined(js_get_index(w->cx, p->q.p[i], 1)))
                web_msg_lose(m);
            if (!m) {
                web_link_unref(l);
                return NULL;
            }
            vec_push(&l->side[0].q, m);
        }
        p->q.n            = 0;
        l->side[0].closed = p->closed;
        if (o && !o->closed) {
            atomic_fetch_add(&l->refs, 1);
            link_join(o, l, 1);
            o->peer = 0;
            if (o->started)
                web_keep(o->t.o.w, o);
        } else
            l->side[1].closed = true;
        p->peer = 0;
        p->link = l;
        p->end  = 0;
    }
    Note* n = web_note(p->link, p->end);
    link_leave(p);
    web_unkeep(p->t.o.w, p);
    p->detached = true;
    return n;
}

/**
 * Make the port for a token of web_port_detach() in realm `to`; frees the token.
 * @param to (Web*)
 * @param token (void*)
 * @return (JSValue)
 */
JSValue web_port_attach(Web* to, void* token) {
    Note* t = token;
    Port* n = web_obj_new(to, WI_MessagePort, sizeof *n);
    link_join(n, t->l, t->end);
    free(t);
    return n->t.o.self;
}

/**
 * Free the token of a port that never arrived; the other end sees it closed.
 * @param token (void*)
 * @return (void)
 */
void web_port_discard(void* token) {
    Note* t = token;
    web_link_close(t->l, t->end);
    web_note_drop(t);
}

/**
 * Copy a waiting message for a port that goes to another agent cluster.
 * @param from (Web*)
 * @param to (Web*)
 * @param m (JSValue) [data, ports]
 * @return (JSValue) the same in the other realm
 */
static JSValue sent_on(Web* from, Web* to, JSValue m) {
    if (js_is_undefined(js_get_index(from->cx, m, 1)))
        return js_array(to->cx, (JSValue[]){JS_NULL, JS_UNDEFINED}, 2);
    WCall w         = {.cx = from->cx, .w = from};
    const WSeq move = ports_of(&w, m);
    JSValue ports = JS_UNDEFINED, data = web_clone(&w, to, js_get_index(w.cx, m, 0), &move, &ports);
    if (js_is_exception(data)) {
        js_take_exception(w.cx);
        data  = JS_NULL;
        ports = JS_UNDEFINED;
    }
    arena_free(&w.ar);
    return js_array(to->cx, (JSValue[]){data, ports}, 2);
}

/**
 * check: may it be transferred? Then: its successor in the target realm.
 * @param to (Web*)
 * @param self (void*)
 * @param check (bool)
 * @return (JSValue)
 */
static JSValue port_transfer(Web* to, void* self, bool check) {
    Port* p = self;
    if (check)
        return p->detached ? 0 : JS_TRUE;
    Port* n = web_obj_new(to, WI_MessagePort, sizeof *n);
    if (p->link) {
        Link* l = p->link;
        int end = p->end;
        atomic_fetch_add(&l->refs, 1);
        link_leave(p);
        web_unkeep(p->t.o.w, p);
        link_join(n, l, end);
        n->closed   = p->closed;
        p->detached = true;
        return n->t.o.self;
    }
    n->peer     = p->peer;
    n->closed   = p->closed;
    Port* other = port_of(p->peer);
    if (other)
        other->peer = n->t.o.self;
    Web* from       = p->t.o.w;
    const bool away = p->q.n && web_cluster(from) != web_cluster(to);
    for (size_t i = 0; i < p->q.n; i++)
        vec_push(&n->q, away ? sent_on(from, to, p->q.p[i]) : p->q.p[i]);
    p->q.n      = 0;
    p->peer     = 0;
    p->detached = true;
    return n->t.o.self;
}

WEB_CLASS(MessagePort, .trace = port_trace, .finalize = port_finalize, .transfer = port_transfer);
#define PORT ((Port*)w->self)

WEB_OP(MessagePort, postMessage) {
    Port *p = PORT, *to = port_of(p->peer);
    const WSeq* move =
        w->overload == 0 ? &w->a[1].seq : &w->a[1].dict[WD_StructuredSerializeOptions_transfer].seq;
    for (u32 i = 0; i < move->n; i++)
        if (move->v[i].v == w->this_val)
            return web_fail(w, "DataCloneError", "Port at index %u contains the source port.", i);
    if (p->link) {
        WebMsg* m = web_msg_write(w, w->a[0].v, move);
        if (!m)
            return JS_EXCEPTION;
        Link* l     = p->link;
        LinkSide* s = &l->side[1 - p->end];
        pthread_mutex_lock(&l->mu);
        bool gone = p->closed || s->closed;
        if (!gone) {
            vec_push(&s->q, m);
            web_link_ring(l, 1 - p->end);
        }
        pthread_mutex_unlock(&l->mu);
        if (gone)
            web_msg_free(m);
        return JS_UNDEFINED;
    }
    bool doomed = false;
    if (to)
        for (u32 i = 0; i < move->n; i++)
            doomed |= move->v[i].v == p->peer;
    Web* tw       = to && !to->t.o.w->dead ? to->t.o.w : w->w;
    JSValue ports = 0, data = web_clone(w, tw, w->a[0].v, move, &ports);
    if (js_is_exception(data))
        return data;
    if (!to || doomed || to->closed || tw->dead)
        return JS_UNDEFINED;
    JSValue items[2] = {data, ports}, m = js_array(tw->cx, items, 2);
    vec_push(&to->q, m);
    if (to->started)
        web_post_task(tw, deliver, to->t.o.self, NULL, 0);
    return JS_UNDEFINED;
}

WEB_OP(MessagePort, start) {
    start(PORT);
    return JS_UNDEFINED;
}

/**
 * Task: close a port whose other end was closed and fire `close`.
 * @param w (Web*)
 * @param pv (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void closed_task(Web* w, JSValue pv, void* ud) {
    Port* p = port_of(pv);
    if (p) {
        p->closed = true;
        web_fire(w, pv, S("close"), (EventInit){0});
    }
}

WEB_OP(MessagePort, close) {
    Port *p = PORT, *o = port_of(p->peer);
    if (p->closed || p->detached)
        return JS_UNDEFINED;
    p->closed = true;
    if (p->link) {
        web_link_close(p->link, p->end);
        web_unkeep(w->w, p);
        return JS_UNDEFINED;
    }
    p->peer = 0;
    if (o) {
        o->peer = 0;
        web_post_task(o->t.o.w, closed_task, o->t.o.self, NULL, 0);
    }
    return JS_UNDEFINED;
}

/**
 * Make two entangled ports; out must be visible to the collector.
 * @param w (Web*)
 * @param out (JSValue[2])
 * @return (void)
 */
void web_port_pair(Web* w, JSValue out[2]) {
    Port* a = web_obj_new(w, WI_MessagePort, sizeof *a);
    out[0]  = a->t.o.self;
    Port* b = web_obj_new(w, WI_MessagePort, sizeof *b);
    a->peer = out[1] = b->t.o.self;
    b->peer          = out[0];
}

typedef struct Channel {
    WebObj o;
    JSValue p[2];
} Channel;

/**
 * Tracer of MessageChannel: both ports.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void channel_trace(JSTracer* t, void* p) {
    js_trace(t, ((Channel*)p)->p[0]);
    js_trace(t, ((Channel*)p)->p[1]);
}

WEB_CLASS(MessageChannel, .trace = channel_trace);

WEB_CTOR(MessageChannel) {
    Channel* c = web_obj_new_ctor(w, sizeof *c);
    if (!c)
        return JS_EXCEPTION;
    web_port_pair(w->w, c->p);
    return c->o.self;
}

WEB_GET(MessageChannel, port1) { return ((Channel*)w->self)->p[0]; }

WEB_GET(MessageChannel, port2) { return ((Channel*)w->self)->p[1]; }

typedef struct BroadcastPort {
    WebTarget t;
    Atom name;
    Str origin;
    bool closed;
    bool resting, missed;
    u64 id;
} BroadcastPort;

/**
 * Return the origin in a storage key, without what follows the `^`.
 * @param key (Str)
 * @return (Str)
 */
static Str plain(Str key) {
    ptrdiff_t i = str_find_ch(key, '^');
    return i < 0 ? key : str_sub(key, 0, (size_t)i);
}

typedef struct Station {
    WebRT* rt;
    BroadcastPort* b;
    WebInbox* in;
    Atom name;
    Str origin;
} Station;

static struct {
    pthread_mutex_t mu;
    VEC(Station) v;
} air = {.mu = PTHREAD_MUTEX_INITIALIZER};

/**
 * Take a channel off the list that other threads look at.
 * @param b (BroadcastPort*)
 * @return (void)
 */
static void off_air(BroadcastPort* b) {
    pthread_mutex_lock(&air.mu);
    for (size_t i = 0; i < air.v.n; i++)
        if (air.v.p[i].b == b) {
            web_inbox_unref(air.v.p[i].in);
            vec_remove(&air.v, i);
            break;
        }
    if (!air.v.n)
        vec_free(&air.v);
    pthread_mutex_unlock(&air.mu);
}

/**
 * Put a channel on the list that other threads look at.
 * @param b (BroadcastPort*)
 * @return (void)
 */
static void on_air(BroadcastPort* b) {
    Web* w = b->t.o.w;
    pthread_mutex_lock(&air.mu);
    vec_push(&air.v, (Station){w->rt, b, web_inbox_ref(web_inbox(w)), b->name, b->origin});
    pthread_mutex_unlock(&air.mu);
}

/**
 * Tell whether the window of a channel rests; it then missed a message.
 * @param b (BroadcastPort*)
 * @return (bool)
 */
static bool miss(BroadcastPort* b) {
    pthread_mutex_lock(&air.mu);
    bool rests = b->resting;
    b->missed |= rests;
    pthread_mutex_unlock(&air.mu);
    return rests;
}

typedef struct Wave {
    u64 to;
    WebMsg* m;
} Wave;

/**
 * Free a broadcast and its message.
 * @param p (void*)
 * @return (void)
 */
static void wave_drop(void* p) {
    web_msg_free(((Wave*)p)->m);
    free(p);
}

/**
 * Inbox message: fire a broadcast from another thread at its channel, if that still exists.
 * @param w (Web*)
 * @param p (void*)
 * @return (void)
 */
static void wave_run(Web* w, void* p) {
    Wave* x = p;
    for (size_t i = 0; i < w->rt->channels.n; i++) {
        const BroadcastPort* b = w->rt->channels.p[i];
        if (b->id == x->to && !b->closed && js_is_live(w->rt->rt, b->t.o.self)) {
            JSValue bv = b->t.o.self, v = web_msg_read(w, x->m, NULL);
            const bool lost = js_is_exception(v);
            if (lost)
                js_take_exception(w->cx);
            web_dispatch(w, bv,
                         web_message_event(w, lost ? JS_NULL : v, plain(b->origin),
                                           lost ? JS_UNDEFINED : 0, JS_NULL));
            __asm__ volatile("" : : "r"(bv));
            break;
        }
    }
    wave_drop(x);
}

/**
 * Take a channel off the lists of its thread and of all threads.
 * @param rt (WebRT*)
 * @param b (BroadcastPort*)
 * @return (void)
 */
static void unlist(WebRT* rt, BroadcastPort* b) {
    off_air(b);
    for (size_t i = 0; i < rt->channels.n; i++)
        if (rt->channels.p[i] == b) {
            vec_remove(&rt->channels, i);
            return;
        }
}

/**
 * Finalizer of BroadcastChannel: take it off the lists.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void bc_finalize(JSRuntime* rt, void* p) {
    unlist(web_rt(rt), p);
    free((char*)((BroadcastPort*)p)->origin.p);
}

WEB_CLASS(BroadcastChannel, .finalize = bc_finalize);
#define BC ((BroadcastPort*)w->self)

WEB_CTOR(BroadcastChannel) {
    BroadcastPort* b = web_obj_new_ctor(w, sizeof *b);
    if (!b)
        return JS_EXCEPTION;
    static _Atomic u64 ids;
    b->id   = ++ids;
    b->name = atom(w->a[0].s);
    Buf o   = {0};
    web_storage_key(w->w, &o);
    b->origin = buf_str(&o);
    vec_push(&w->w->rt->channels, b);
    on_air(b);
    return b->t.o.self;
}

WEB_GET(BroadcastChannel, name) { return web_atom(w->w, BC->name); }

/**
 * Task: fire a message at a channel, m being [channel, data, ports].
 * @param w (Web*)
 * @param m (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void broadcast(Web* w, JSValue m, void* ud) {
    JSValue bv       = js_get_index(w->cx, m, 0);
    BroadcastPort* b = web_unwrap(bv, WI_BroadcastChannel);
    if (b && !b->closed)
        web_dispatch(w, bv,
                     web_message_event(w, js_get_index(w->cx, m, 1), plain(b->origin),
                                       js_get_index(w->cx, m, 2), JS_NULL));
}

WEB_OP(BroadcastChannel, postMessage) {
    BroadcastPort* b = BC;
    WebRT* rt        = w->w->rt;
    if (b->closed)
        return web_fail(w, "InvalidStateError", "Channel is closed");
    if (js_is_exception(web_clone(w, w->w, w->a[0].v, NULL, NULL)))
        return JS_EXCEPTION;
    for (size_t i = 0; i < rt->channels.n; i++) {
        BroadcastPort* o = rt->channels.p[i];
        if (o == b || o->closed || o->name != b->name || !str_eq(o->origin, b->origin) ||
            (o->t.o.w != b->t.o.w && str_eq(b->origin, S("null"))))
            continue;
        Web* ow = web_of_live(rt, o->t.o.w);
        if (!ow || !js_is_live(rt->rt, o->t.o.self) || miss(o))
            continue;
        JSValue items[3] = {o->t.o.self};
        items[1]         = web_clone(w, ow, w->a[0].v, NULL, &items[2]);
        if (js_is_exception(items[1]))
            return JS_EXCEPTION;
        web_post_task(ow, broadcast, js_array(ow->cx, items, 3), NULL, 0);
    }
    pthread_mutex_lock(&air.mu);
    size_t others = 0;
#define ELSEWHERE(s)                                                                               \
    ((s).rt != rt && (s).name == b->name && str_eq((s).origin, b->origin) &&                       \
     !str_eq(b->origin, S("null")))
    for (size_t i = 0; i < air.v.n; i++)
        others += ELSEWHERE(air.v.p[i]);
    pthread_mutex_unlock(&air.mu);
    WebMsg** copies = arena_array(&w->ar, WebMsg*, others + 1);
    size_t n        = 0;
    for (size_t i = 0; i < others; i++) {
        copies[n] = web_msg_write(w, w->a[0].v, NULL);
        if (copies[n])
            n++;
        else
            js_take_exception(w->cx);
    }
    pthread_mutex_lock(&air.mu);
    for (size_t i = 0; i < air.v.n && n; i++)
        if (ELSEWHERE(air.v.p[i])) {
            BroadcastPort* o = air.v.p[i].b;
            o->missed |= o->resting;
            if (o->resting)
                continue;
            Wave* x = xmalloc(sizeof *x);
            *x      = (Wave){o->id, copies[--n]};
            web_inbox_post(air.v.p[i].in, 0, wave_run, wave_drop, x);
        }
    pthread_mutex_unlock(&air.mu);
    while (n)
        web_msg_free(copies[--n]);
    return JS_UNDEFINED;
}

WEB_OP(BroadcastChannel, close) {
    BC->closed = true;
    unlist(w->w->rt, BC);
    web_unkeep(w->w, BC);
    return JS_UNDEFINED;
}

/**
 * React to a new listener or handler: some targets start or stay alive only then.
 * @param w (Web*)
 * @param self (void*)
 * @param id (WebIfaceId)
 * @param type (Atom)
 * @param handler (bool)
 * @return (void)
 */
void web_target_observed(Web* w, void* self, WebIfaceId id, Atom type, bool handler) {
    static _Thread_local Atom msg;
    if (!msg)
        msg = ATOM("message");
    if (id == WI_BroadcastChannel && type == msg && !((BroadcastPort*)self)->closed)
        web_keep(w, self);
    else if (id == WI_MessagePort && type == msg && handler)
        start(self);
    else if (id == WI_AbortSignal)
        web_signal_observed(self);
    else if (id == WI_MediaQueryList || id == WI_PermissionStatus)
        web_keep(w, self);
}

/**
 * Close all broadcast channels of a window or worker that goes away.
 * @param w (Web*)
 * @return (void)
 */
void web_messaging_shutdown(Web* w) {
    WebRT* rt = w->rt;
    for (size_t i = rt->channels.n; i-- > 0;)
        if (rt->channels.p[i]->t.o.w == w) {
            rt->channels.p[i]->closed = true;
            off_air(rt->channels.p[i]);
            vec_remove(&rt->channels, i);
        }
}

/**
 * Let the broadcast channels of a window hear nothing while it rests.
 * @param w (Web*)
 * @param on (bool)
 * @return (void)
 */
void web_messaging_rest(Web* w, bool on) {
    WebRT* rt = w->rt;
    pthread_mutex_lock(&air.mu);
    for (size_t i = 0; i < rt->channels.n; i++)
        if (rt->channels.p[i]->t.o.w == w)
            rt->channels.p[i]->resting = on;
    pthread_mutex_unlock(&air.mu);
}

/**
 * Tell whether a message went to a window while it rested.
 * @param w (const Web*)
 * @return (bool)
 */
bool web_messaging_missed(const Web* w) {
    bool missed     = false;
    const WebRT* rt = w->rt;
    pthread_mutex_lock(&air.mu);
    for (size_t i = 0; i < rt->channels.n; i++)
        missed |= rt->channels.p[i]->t.o.w == w && rt->channels.p[i]->missed;
    pthread_mutex_unlock(&air.mu);
    return missed;
}

/**
 * Return w if it still exists in this runtime, else NULL.
 * @param rt (WebRT*)
 * @param w (Web*)
 * @return (Web*)
 */
Web* web_of_live(WebRT* rt, Web* w) {
    for (size_t i = 0; i < rt->webs.n; i++)
        if (rt->webs.p[i] == w)
            return w;
    return NULL;
}
