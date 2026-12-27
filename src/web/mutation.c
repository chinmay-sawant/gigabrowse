#include "internal.h"

enum {
    MO_CHILD    = 1,
    MO_ATTR     = 2,
    MO_TEXT     = 4,
    MO_SUBTREE  = 8,
    MO_ATTR_OLD = 16,
    MO_TEXT_OLD = 32,
    MO_FILTER   = 64
};

struct WebRegOpts {
    u32 refs;
    u32 flags;
    u32 n;
    Atom filter[];
};

typedef struct WebObserver {
    WebObj o;
    JSValue cb;
    VEC(JSValue) records;
    VEC(Node*) nodes;
    u32 transients;
} WebObserver;

typedef struct Record {
    WebObj o;
    const char* type;
    JSValue target, added, removed, prev, next, name, ns, old;
} Record;

/**
 * Tracer of MutationObserver: callback and undelivered records.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void observer_trace(JSTracer* t, void* p) {
    WebObserver* m = p;
    js_trace(t, m->cb);
    for (size_t i = 0; i < m->records.n; i++)
        js_trace(t, m->records.p[i]);
}

/**
 * Drop a reference to the options of a registration; the last one frees them.
 * @param o (struct WebRegOpts*)
 * @return (void)
 */
static void opts_drop(struct WebRegOpts* o) {
    if (!--o->refs)
        free(o);
}

/**
 * Remove registration i of a node; the observer's list of nodes is left to the caller.
 * @param rt (WebRT*)
 * @param x (NodeX*)
 * @param i (size_t)
 * @return (void)
 */
static void drop_reg(WebRT* rt, NodeX* x, size_t i) {
    if (x->regs.p[i].source)
        x->regs.p[i].mo->transients--;
    opts_drop(x->regs.p[i].opts);
    vec_remove(&x->regs, i);
    rt->mo_regs--;
}

/**
 * Remove all registrations of an observer.
 * @param rt (WebRT*)
 * @param m (WebObserver*)
 * @return (void)
 */
static void forget(WebRT* rt, WebObserver* m) {
    for (size_t i = 0; i < m->nodes.n; i++) {
        NodeX* x = nodex_get(m->nodes.p[i]);
        if (x)
            for (size_t k = x->regs.n; k-- > 0;)
                if (x->regs.p[k].mo == m)
                    drop_reg(rt, x, k);
    }
    m->nodes.n = 0;
}

/**
 * Finalizer of MutationObserver: remove its registrations and free its lists.
 * @param jrt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void observer_finalize(JSRuntime* jrt, void* p) {
    WebObserver* m = p;
    WebRT* rt      = web_rt(jrt);
    forget(rt, m);
    for (size_t i = 0; i < rt->observers.n; i++)
        if (rt->observers.p[i] == m) {
            vec_remove(&rt->observers, i);
            break;
        }
    vec_free(&m->records);
    vec_free(&m->nodes);
}

WEB_CLASS(MutationObserver, .trace = observer_trace, .finalize = observer_finalize);

/**
 * Tracer of MutationRecord.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void record_trace(JSTracer* t, void* p) {
    Record* r   = p;
    JSValue v[] = {r->target, r->added, r->removed, r->prev, r->next, r->name, r->ns, r->old};
    for (size_t i = 0; i < ARRAY_LEN(v); i++)
        js_trace(t, v[i]);
}

WEB_CLASS(MutationRecord, .trace = record_trace);

/**
 * Trace the observers registered at a node: they live as long as it does.
 * @param t (JSTracer*)
 * @param x (NodeX*)
 * @return (void)
 */
void web_mo_trace(JSTracer* t, NodeX* x) {
    for (size_t i = 0; i < x->regs.n; i++)
        js_trace(t, x->regs.p[i].mo->o.self);
}

/**
 * Trace the observers that still have records to deliver.
 * @param t (JSTracer*)
 * @param rt (WebRT*)
 * @return (void)
 */
void web_mo_trace_pending(JSTracer* t, WebRT* rt) {
    for (size_t i = 0; i < rt->observers.n; i++)
        if (rt->observers.p[i]->records.n)
            js_trace(t, rt->observers.p[i]->o.self);
}

/**
 * Remove the registrations of a node that is being freed.
 * @param x (NodeX*)
 * @param n (Node*)
 * @return (void)
 */
void web_mo_node_gone(NodeX* x, Node* n) {
    WebRT* rt = web_rt_any();
    for (size_t i = rt && x->slot_signaled ? rt->signal_slots.n : 0; i-- > 0;)
        if (rt->signal_slots.p[i] == n)
            vec_remove(&rt->signal_slots, i);
    while (x->regs.n) {
        WebReg r = vec_last(&x->regs);
        for (size_t i = 0; i < r.mo->nodes.n; i++)
            if (r.mo->nodes.p[i] == n) {
                vec_remove(&r.mo->nodes, i);
                break;
            }
        rt->mo_regs--;
        if (r.source)
            r.mo->transients--;
        opts_drop(r.opts);
        x->regs.n--;
    }
}

/**
 * Tell whether any node is observed, so that records are worth making.
 * @param rt (WebRT*)
 * @return (bool)
 */
bool web_mo_wanted(WebRT* rt) { return rt->mo_regs > 0; }

WEB_CTOR(MutationObserver) {
    WebObserver* m = web_obj_new_ctor(w, sizeof *m);
    if (!m)
        return JS_EXCEPTION;
    m->cb = w->a[0].v;
    vec_push(&w->w->rt->observers, m);
    return m->o.self;
}

/**
 * Remove the transient registrations of m that stem from source, or all for NULL.
 * @param rt (WebRT*)
 * @param m (WebObserver*)
 * @param source (Node*)
 * @return (void)
 */
static void drop_transients(WebRT* rt, WebObserver* m, Node* source) {
    if (!m->transients)
        return;
    for (size_t i = m->nodes.n; i-- > 0;) {
        Node* n   = m->nodes.p[i];
        NodeX* x  = nodex_get(n);
        bool left = false;
        if (x)
            for (size_t k = x->regs.n; k-- > 0;)
                if (x->regs.p[k].mo == m) {
                    if (x->regs.p[k].source && (!source || x->regs.p[k].source == source))
                        drop_reg(rt, x, k);
                    else
                        left = true;
                }
        if (!left)
            vec_remove(&m->nodes, i);
    }
}

/**
 * Register m at node n; source is the ancestor a transient registration stems from, or NULL.
 * @param rt (WebRT*)
 * @param n (Node*)
 * @param m (WebObserver*)
 * @param o (struct WebRegOpts*)
 * @param source (Node*)
 * @return (void)
 */
static void add_reg(WebRT* rt, Node* n, WebObserver* m, struct WebRegOpts* o, Node* source) {
    NodeX* x   = nodex(n);
    bool known = false;
    for (size_t i = 0; i < x->regs.n; i++)
        known |= x->regs.p[i].mo == m;
    o->refs++;
    vec_push(&x->regs, (WebReg){m, o, source});
    if (source)
        m->transients++;
    rt->mo_regs++;
    if (!known)
        vec_push(&m->nodes, n);
}

/**
 * Check a MutationObserverInit and turn it into options with one reference; NULL when it threw.
 * @param w (WCall*)
 * @param d (const WVal*)
 * @return (struct WebRegOpts*)
 */
static struct WebRegOpts* read_init(WCall* w, const WVal* d) {
    const WVal *attrs  = &d[WD_MutationObserverInit_attributes],
               *old    = &d[WD_MutationObserverInit_attributeOldValue],
               *filter = &d[WD_MutationObserverInit_attributeFilter],
               *text   = &d[WD_MutationObserverInit_characterData],
               *told   = &d[WD_MutationObserverInit_characterDataOldValue];
    bool a = attrs->has ? attrs->b : old->has || filter->has, c = text->has ? text->b : told->has,
         kids = d[WD_MutationObserverInit_childList].b, keep_attr = old->has && old->b,
         keep_text  = told->has && told->b;
    const char* why = NULL;
    if (!kids && !a && !c)
        why = "The options object must set at least one of 'attributes', 'characterData', or "
              "'childList' to true.";
    else if (keep_attr && !a)
        why = "The options object may only set 'attributeOldValue' to true when 'attributes' is "
              "true or not present.";
    else if (filter->has && !a)
        why = "The options object may only set 'attributeFilter' when 'attributes' is true or not "
              "present.";
    else if (keep_text && !c)
        why = "The options object may only set 'characterDataOldValue' to true when "
              "'characterData' is true or not present.";
    if (why) {
        web_type_error(w, "%s", why);
        return NULL;
    }
    u32 nf               = filter->has ? filter->seq.n : 0;
    struct WebRegOpts* o = xcalloc(1, sizeof *o + nf * sizeof(Atom));
    o->refs              = 1;
    o->n                 = nf;
    for (u32 i = 0; i < nf; i++)
        o->filter[i] = atom(filter->seq.v[i].s);
    o->flags = (kids ? MO_CHILD : 0) | (a ? MO_ATTR : 0) | (c ? MO_TEXT : 0) |
               (d[WD_MutationObserverInit_subtree].b ? MO_SUBTREE : 0) |
               (keep_attr ? MO_ATTR_OLD : 0) | (keep_text ? MO_TEXT_OLD : 0) |
               (filter->has ? MO_FILTER : 0);
    return o;
}

WEB_OP(MutationObserver, observe) {
    WebObserver* m       = w->self;
    Node* n              = w->a[0].p;
    struct WebRegOpts* o = read_init(w, w->a[1].dict);
    if (!o)
        return JS_EXCEPTION;
    WebRT* rt = w->w->rt;
    NodeX* x  = nodex(n);
    for (size_t i = 0; i < x->regs.n; i++)
        if (x->regs.p[i].mo == m && !x->regs.p[i].source) {
            opts_drop(x->regs.p[i].opts);
            x->regs.p[i].opts = o;
            drop_transients(rt, m, n);
            return JS_UNDEFINED;
        }
    add_reg(rt, n, m, o, NULL);
    opts_drop(o);
    return JS_UNDEFINED;
}

WEB_OP(MutationObserver, disconnect) {
    WebObserver* m = w->self;
    forget(w->w->rt, m);
    m->records.n = 0;
    return JS_UNDEFINED;
}

/**
 * Return the queued records as an array and empty the queue.
 * @param cx (JSContext*)
 * @param m (WebObserver*)
 * @return (JSValue)
 */
static JSValue take(JSContext* cx, WebObserver* m) {
    JSValue a    = js_array(cx, m->records.p, (u32)m->records.n);
    m->records.n = 0;
    return a;
}

WEB_OP(MutationObserver, takeRecords) { return take(w->cx, w->self); }

#define REC ((Record*)w->self)

/**
 * Return v, or null for an unset value.
 * @param v (JSValue)
 * @return (JSValue)
 */
static JSValue val(JSValue v) { return v ? v : JS_NULL; }

WEB_GET(MutationRecord, type) { return web_str(w->w, str_c(REC->type)); }

WEB_GET(MutationRecord, target) { return REC->target; }

/**
 * Return the node list in *v, set to an empty one on first use.
 * @param w (WCall*)
 * @param v (JSValue*)
 * @return (JSValue)
 */
static JSValue list(WCall* w, JSValue* v) {
    if (!*v) {
        JSValue l = web_node_list(w->w, NULL, 0);
        *v        = l;
    }
    return *v;
}

WEB_GET(MutationRecord, addedNodes) { return list(w, &REC->added); }

WEB_GET(MutationRecord, removedNodes) { return list(w, &REC->removed); }

WEB_GET(MutationRecord, previousSibling) { return val(REC->prev); }

WEB_GET(MutationRecord, nextSibling) { return val(REC->next); }

WEB_GET(MutationRecord, attributeName) { return val(REC->name); }

WEB_GET(MutationRecord, attributeNamespace) { return val(REC->ns); }

WEB_GET(MutationRecord, oldValue) { return val(REC->old); }

/**
 * "Notify mutation observers": deliver all records, then fire `slotchange`.
 * @param rt (WebRT*)
 * @return (void)
 */
void web_run_mutation_observers(WebRT* rt) {
    rt->mo_queued = false;
    typedef VEC(Node*) NodeVec;
    NodeVec slots      = {rt->signal_slots.p, rt->signal_slots.n, rt->signal_slots.cap};
    rt->signal_slots.p = NULL;
    rt->signal_slots.n = rt->signal_slots.cap = 0;
    JSValue hold                              = 0;
    if (slots.n) {
        Web* w = web_of_node(slots.p[0]);
        if (w) {
            hold = js_array(w->cx, NULL, 0);
            for (size_t i = 0; i < slots.n; i++) {
                nodex(slots.p[i])->slot_signaled = false;
                js_array_push(w->cx, hold, web_wrap_node(w, slots.p[i]));
            }
        }
    }
    VEC(WebObserver*) run = {0};
    JSValue keep          = 0;
    for (size_t i = 0; i < rt->observers.n; i++) {
        WebObserver* m = rt->observers.p[i];
        drop_transients(rt, m, NULL);
        if (!m->records.n)
            continue;
        if (!keep)
            keep = js_array(m->o.w->cx, NULL, 0);
        js_array_push(m->o.w->cx, keep, m->o.self);
        vec_push(&run, m);
    }
    for (size_t i = 0; i < run.n; i++) {
        WebObserver* m = run.p[i];
        Web* w         = m->o.w;
        if (!m->records.n)
            continue;
        JSValue args[2] = {take(w->cx, m), m->o.self};
        Web* cw         = web_of(js_function_realm(w->cx, m->cb));
        if (web_active(cw))
            web_call_report(cw, m->cb, m->o.self, 2, args);
    }
    vec_free(&run);
    if (hold)
        for (size_t i = 0; i < slots.n; i++) {
            Web* w = web_of_node(slots.p[i]);
            if (w && web_has_listener(w, S("slotchange")))
                web_fire(w, web_wrap_node(w, slots.p[i]), S("slotchange"),
                         (EventInit){.bubbles = true});
        }
    vec_free(&slots);
    __asm__ volatile("" : : "r"(keep), "r"(hold));
}

/**
 * Microtask that runs the mutation observers.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue mo_job(JSCall* c) {
    Web* w = web_of(c->cx);
    web_run_mutation_observers(w->rt);
    return JS_UNDEFINED;
}

/**
 * "Queue a mutation observer microtask", unless one is queued.
 * @param w (Web*)
 * @return (void)
 */
static void schedule(Web* w) {
    if (w->rt->mo_queued)
        return;
    w->rt->mo_queued = true;
    js_enqueue_job(w->cx, js_function(w->cx, S(""), mo_job, 0, 0, NULL), 0, NULL);
}

/**
 * "Signal a slot change": fire `slotchange` at slot in the next microtask.
 * @param w (Web*)
 * @param slot (Element*)
 * @return (void)
 */
void web_slot_signal(Web* w, Element* slot) {
    NodeX* x = nodex(&slot->n);
    if (x->slot_signaled)
        return;
    x->slot_signaled = true;
    vec_push(&w->rt->signal_slots, &slot->n);
    schedule(w);
}

/**
 * Return the wrapper of n, or 0 for NULL.
 * @param w (Web*)
 * @param n (Node*)
 * @return (JSValue)
 */
static JSValue node_js(Web* w, Node* n) { return n ? web_wrap_node(w, n) : 0; }

typedef struct Change {
    u32 kind;
    Atom name, ns;
    Str old;
    bool has_old;
    Node *const *added, *const *removed;
    u32 nadded, nremoved;
    Node *prev, *next;
} Change;

typedef struct MoHit {
    WebObserver* m;
    bool old;
} MoHit;

/**
 * Tell whether a registration at p asks for this change of target.
 * @param r (const WebReg*)
 * @param c (const Change*)
 * @param inherited (bool) p is an ancestor of the target
 * @return (bool)
 */
static bool interested(const WebReg* r, const Change* c, bool inherited) {
    const struct WebRegOpts* o = r->opts;
    if (!(o->flags & c->kind) || (inherited && !(o->flags & MO_SUBTREE)))
        return false;
    if (c->kind != MO_ATTR || !(o->flags & MO_FILTER))
        return true;
    for (u32 k = 0; k < o->n && !c->ns; k++)
        if (o->filter[k] == c->name)
            return true;
    return false;
}

/**
 * Make the MutationRecord of a change in the realm of observer m.
 * @param w (Web*)
 * @param m (WebObserver*)
 * @param target (Node*)
 * @param c (const Change*)
 * @param lists (JSValue*) the NodeLists of added and removed nodes, shared by all records
 * @return (Record*)
 */
static Record* record_new(Web* w, WebObserver* m, Node* target, const Change* c, JSValue* lists) {
    Web* mw          = m->o.w;
    JSValue apart[2] = {0};
    if (mw->home)
        lists = apart;
    Web* was  = web_world_set(mw->rt, mw);
    Record* r = web_obj_new(mw, WI_MutationRecord, sizeof *r);
    r->type   = c->kind == MO_CHILD  ? "childList"
                : c->kind == MO_ATTR ? "attributes"
                                     : "characterData";
    r->target = web_wrap_node(w, target);
    if (c->kind == MO_CHILD) {
        if (c->nadded && !lists[0])
            lists[0] = web_node_list(mw, c->added, c->nadded);
        if (c->nremoved && !lists[1])
            lists[1] = web_node_list(mw, c->removed, c->nremoved);
        r->added   = lists[0];
        r->removed = lists[1];
        r->prev    = node_js(w, c->prev);
        r->next    = node_js(w, c->next);
    } else if (c->kind == MO_ATTR) {
        r->name = web_atom(mw, c->name);
        if (c->ns)
            r->ns = web_atom(mw, c->ns);
    }
    mw->rt->world = was;
    return r;
}

/**
 * "Queue a mutation record" for every observer interested in the target.
 * @param w (Web*)
 * @param target (Node*)
 * @param c (const Change*)
 * @return (void)
 */
static void queue(Web* w, Node* target, const Change* c) {
    MoHit hit[32], *hits = hit;
    u32 n = 0, cap = 32;
    for (Node* p = target; p; p = p->parent) {
        NodeX* x = nodex_get(p);
        for (size_t i = 0; x && i < x->regs.n; i++) {
            const WebReg* r = &x->regs.p[i];
            if (!interested(r, c, p != target))
                continue;
            u32 k = 0;
            while (k < n && hits[k].m != r->mo)
                k++;
            if (k == n) {
                if (n == cap) {
                    cap *= 2;
                    void* was = hits == hit ? NULL : hits;
                    hits      = xrealloc(was, cap * sizeof *hits);
                    if (!was)
                        memcpy(hits, hit, sizeof hit);
                }
                hits[n++] = (MoHit){.m = r->mo};
            }
            hits[k].old |= (c->kind == MO_ATTR && r->opts->flags & MO_ATTR_OLD) ||
                           (c->kind == MO_TEXT && r->opts->flags & MO_TEXT_OLD);
        }
    }
    JSValue lists[2] = {0};
    for (u32 k = 0; k < n; k++) {
        WebObserver* m = hits[k].m;
        Record* r      = record_new(w, m, target, c, lists);
        if (hits[k].old && c->has_old)
            r->old = web_str(m->o.w, c->old);
        vec_push(&m->records, r->o.self);
        schedule(m->o.w);
    }
    if (hits != hit)
        free(hits);
}

/**
 * Queue a childList record for children added to or removed from target.
 * @param w (Web*)
 * @param target (Node*)
 * @param added (Node* const*)
 * @param na (u32)
 * @param removed (Node* const*)
 * @param nr (u32)
 * @param prev (Node*)
 * @param next (Node*)
 * @return (void)
 */
void web_mo_child_list(Web* w, Node* target, Node* const* added, u32 na, Node* const* removed,
                       u32 nr, Node* prev, Node* next) {
    queue(w, target,
          &(Change){.kind     = MO_CHILD,
                    .added    = added,
                    .nadded   = na,
                    .removed  = removed,
                    .nremoved = nr,
                    .prev     = prev,
                    .next     = next});
}

/**
 * Queue an attributes record; old counts only if the attribute was there before (had).
 * @param w (Web*)
 * @param e (Element*)
 * @param a (const Attr*)
 * @param old (Str)
 * @param had (bool)
 * @return (void)
 */
void web_mo_attr(Web* w, Element* e, const Attr* a, Str old, bool had) {
    queue(
        w, &e->n,
        &(Change){.kind = MO_ATTR, .name = a->local, .ns = a->ns_uri, .old = old, .has_old = had});
}

/**
 * Queue a characterData record with the old text.
 * @param w (Web*)
 * @param t (Text*)
 * @param old (Str)
 * @return (void)
 */
void web_mo_text(Web* w, Text* t, Str old) {
    queue(w, &t->n, &(Change){.kind = MO_TEXT, .old = old.p ? old : S(""), .has_old = true});
}

/**
 * A removed subtree is still observed until the microtask by those that watched it through its old
 * ancestors.
 * @param w (Web*)
 * @param n (Node*)
 * @param parent (Node*)
 * @return (void)
 */
void web_mo_transient(Web* w, Node* n, Node* parent) {
    if (!w->rt->mo_regs)
        return;
    for (Node* p = parent; p; p = p->parent) {
        NodeX* x = nodex_get(p);
        if (!x)
            continue;
        for (size_t i = 0, k = x->regs.n; i < k; i++)
            if (x->regs.p[i].opts->flags & MO_SUBTREE) {
                WebReg r = x->regs.p[i];
                add_reg(w->rt, n, r.mo, r.opts, r.source ? r.source : p);
                schedule(w);
            }
    }
}
