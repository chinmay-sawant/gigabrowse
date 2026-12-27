#include "fetch.h"
#include "os.h"

typedef enum { LOCK_GRANTED, LOCK_REFUSED, LOCK_STOLEN } Fate;

typedef struct Entry {
    u64 id;
    Str origin, name;
    char client[40];
    Web* w;
    WebInbox* in;
    bool shared, held;
} Entry;

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static VEC(Entry*) all;
static u64 last_id;

typedef struct Lock {
    WebObj o;
    JSValue name, fn, promise, signal;
    u64 id;
    u32 abort_id;
    bool shared, pending, over;
} Lock;

struct WebLocks {
    char client[40];
    VEC(Lock*) live;
};

/**
 * Tracer of Lock: name, callback, promise and signal.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void lock_trace(JSTracer* t, void* p) {
    Lock* l = p;
    js_trace(t, l->name);
    js_trace(t, l->fn);
    js_trace(t, l->promise);
    js_trace(t, l->signal);
}

WEB_CLASS(Lock, .trace = lock_trace);
WEB_CLASS(LockManager, .trace = NULL);

WEB_GET(NavigatorLocks, locks) { return SELF(web_obj_new(w->w, WI_LockManager, sizeof(WebObj))); }

WEB_GET(Lock, name) { return ((Lock*)w->self)->name; }

WEB_GET(Lock, mode) {
    return web_str(w->w, ((Lock*)w->self)->shared ? S("shared") : S("exclusive"));
}

typedef struct Note {
    u64 id;
    Fate fate;
} Note;

static void lock_told(Web* w, u64 id, Fate f);

/**
 * Inbox message: pass the fate of a request on to lock_told(); frees p.
 * @param w (Web*)
 * @param p (void*)
 * @return (void)
 */
static void note_run(Web* w, void* p) {
    Note n = *(Note*)p;
    free(p);
    lock_told(w, n.id, n.fate);
}

/**
 * Post the fate of a request to the thread that made it; call with mu held.
 * @param e (Entry*)
 * @param f (Fate)
 * @return (void)
 */
static void tell(Entry* e, Fate f) {
    Note* n = xmalloc(sizeof *n);
    *n      = (Note){e->id, f};
    web_inbox_post(e->in, 0, note_run, free, n);
}

/**
 * Remove entry i from the table and free it; call with mu held.
 * @param i (size_t)
 * @return (void)
 */
static void entry_drop(size_t i) {
    Entry* e = all.p[i];
    vec_remove(&all, i);
    if (!all.n)
        vec_free(&all);
    free((char*)e->origin.p);
    free((char*)e->name.p);
    web_inbox_unref(e->in);
    free(e);
}

/**
 * Tell whether two entries are for the same name and origin.
 * @param a (const Entry*)
 * @param b (const Entry*)
 * @return (bool)
 */
static bool same(const Entry* a, const Entry* b) {
    return str_eq(a->name, b->name) && str_eq(a->origin, b->origin);
}

/**
 * Tell whether entry i conflicts with no held lock and no earlier request; needs mu.
 * @param i (size_t)
 * @return (bool)
 */
static bool may_have(size_t i) {
    for (size_t k = 0; k < all.n; k++)
        if (k != i && same(all.p[k], all.p[i]) && (k < i || all.p[k]->held) &&
            !(all.p[k]->shared && all.p[i]->shared))
            return false;
    return true;
}

/**
 * Grant every waiting request that may have its lock, in order; call with mu held.
 * @return (void)
 */
static void serve(void) {
    for (size_t i = 0; i < all.n; i++)
        if (!all.p[i]->held && may_have(i)) {
            all.p[i]->held = true;
            tell(all.p[i], LOCK_GRANTED);
        }
}

/**
 * Remove the entry with this id, if there is one, and serve those behind it; needs mu.
 * @param id (u64)
 * @return (void)
 */
static void entry_over(u64 id) {
    for (size_t i = 0; i < all.n; i++)
        if (all.p[i]->id == id) {
            entry_drop(i);
            serve();
            return;
        }
}

/**
 * Return the Web Locks state of w, made on first use with a random client id (a UUID).
 * @param w (Web*)
 * @return (struct WebLocks*)
 */
static struct WebLocks* state(Web* w) {
    if (!w->locks) {
        u8 b[16];
        w->locks = xcalloc(1, sizeof *w->locks);
        os_random(b, sizeof b);
        for (int i = 0, n = 0; i < 16; i++)
            n += snprintf(w->locks->client + n, sizeof w->locks->client - (size_t)n,
                          i == 4 || i == 6 || i == 8 || i == 10 ? "-%02x" : "%02x", b[i]);
    }
    return w->locks;
}

/**
 * Give up a lock or request: take it off the table and let the collector have it.
 * @param w (Web*)
 * @param l (Lock*)
 * @return (void)
 */
static void lock_done(Web* w, Lock* l) {
    if (l->over)
        return;
    l->over = true;
    pthread_mutex_lock(&mu);
    entry_over(l->id);
    pthread_mutex_unlock(&mu);
    for (size_t i = 0; w->locks && i < w->locks->live.n; i++)
        if (w->locks->live.p[i] == l) {
            vec_remove(&w->locks->live, i);
            break;
        }
    web_unkeep(w, l);
}

/**
 * Release all locks and requests of a window or worker that goes away.
 * @param w (Web*)
 * @return (void)
 */
void web_locks_shutdown(Web* w) {
    if (!w->locks)
        return;
    pthread_mutex_lock(&mu);
    for (size_t i = all.n; i-- > 0;)
        if (all.p[i]->w == w)
            entry_drop(i);
    serve();
    pthread_mutex_unlock(&mu);
    vec_free(&w->locks->live);
    free(w->locks);
    w->locks = NULL;
}

/**
 * The callback's promise was fulfilled: release the lock and resolve with the same value.
 * @param w (Web*)
 * @param lv (JSValue)
 * @param v (JSValue)
 * @return (JSValue)
 */
static JSValue released(Web* w, JSValue lv, JSValue v) {
    Lock* l = OP(lv);
    lock_done(w, l);
    js_resolve(w->cx, l->promise, v);
    return JS_UNDEFINED;
}

/**
 * The callback failed or the lock was stolen: release it and reject with e.
 * @param w (Web*)
 * @param lv (JSValue)
 * @param e (JSValue)
 * @return (JSValue)
 */
static JSValue broken(Web* w, JSValue lv, JSValue e) {
    Lock* l = OP(lv);
    lock_done(w, l);
    js_reject(w->cx, l->promise, e);
    return JS_UNDEFINED;
}

/**
 * Abort algorithm of the signal option: drop a request that is still waiting.
 * @param w (Web*)
 * @param ud (void*)
 * @param lv (JSValue)
 * @return (void)
 */
static void aborted(Web* w, void* ud, JSValue lv) {
    Lock* l     = OP(lv);
    l->abort_id = 0;
    if (!l->pending)
        return;
    l->pending = false;
    lock_done(w, l);
    js_reject(w->cx, l->promise, web_signal_reason(OP(l->signal)));
}

/**
 * Act on the fate of a request: call the callback, with null if refused, or reject if stolen.
 * @param w (Web*)
 * @param id (u64)
 * @param f (Fate)
 * @return (void)
 */
static void lock_told(Web* w, u64 id, Fate f) {
    Lock* l = NULL;
    for (size_t i = 0; w->locks && i < w->locks->live.n; i++)
        if (w->locks->live.p[i]->id == id)
            l = w->locks->live.p[i];
    if (!l || w->dead)
        return;
    JSValue lv = SELF(l);
    if (l->abort_id)
        web_signal_remove(OP(l->signal), l->abort_id);
    l->abort_id = 0;
    l->pending  = false;
    if (f == LOCK_STOLEN) {
        broken(w, lv,
               web_dom_exception(w, S("AbortError"),
                                 S("Lock broken by another request with the 'steal' option.")));
        web_after_callback(w);
        return;
    }
    JSValue arg = f == LOCK_GRANTED ? lv : JS_NULL;
    web_enter(w);
    JSValue r = js_call(w->cx, l->fn, JS_UNDEFINED, 1, &arg);
    if (js_is_exception(r))
        broken(w, lv, web_take(w));
    else {
        r = js_promise_resolve(w->cx, r);
        if (js_is_exception(r))
            broken(w, lv, web_take(w));
        else
            web_react(w, r, released, broken, lv);
    }
    web_leave(w);
    HOLD(lv);
}

/**
 * Put the storage key into o; false when it threw, for an opaque origin or inactive document.
 * @param w (WCall*)
 * @param o (Buf*)
 * @return (bool)
 */
static bool lock_origin(WCall* w, Buf* o) {
    web_storage_key(w->w, o);
    if (w->w->worker || web_active(w->w)) {
        if (!str_eq(buf_str(o), S("null")) || str_starts(web_url(w->w), S("file:")))
            return true;
        web_fail(w, "SecurityError", "Access to the Locks API is denied in this context.");
    } else
        web_fail(w, "InvalidStateError", "The document is not active.");
    buf_free(o);
    return false;
}

/**
 * Return why a request's name and options do not go together, or NULL when they do.
 * @param name (Str)
 * @param steal (bool)
 * @param if_free (bool)
 * @param shared (bool)
 * @param signal (bool) one was given
 * @return (const char*)
 */
static const char* bad_options(Str name, bool steal, bool if_free, bool shared, bool signal) {
    if (name.n && name.p[0] == '-')
        return "Names cannot start with '-'.";
    if (steal && if_free)
        return "The 'steal' and 'ifAvailable' options cannot be used together.";
    if (steal && shared)
        return "The 'steal' option may only be used with 'exclusive' locks.";
    if (signal && (steal || if_free))
        return "The 'signal' and 'ifAvailable' or 'steal' options cannot be used together.";
    return NULL;
}

/**
 * "Request a lock": put a request in the table and serve what can be; the owner hears by message.
 * @param e (Entry*) gets its id here; the table owns it from now on
 * @param steal (bool) take the lock from those that hold it
 * @param if_free (bool) refuse the request rather than let it wait
 * @return (u64) the id
 */
static u64 entry_add(Entry* e, bool steal, bool if_free) {
    pthread_mutex_lock(&mu);
    u64 id = e->id = ++last_id;
    if (steal) {
        for (size_t i = all.n; i-- > 0;)
            if (all.p[i]->held && same(all.p[i], e)) {
                tell(all.p[i], LOCK_STOLEN);
                entry_drop(i);
            }
        vec_insert(&all, 0, e);
    } else
        vec_push(&all, e);
    if (if_free && !may_have(all.n - 1)) {
        tell(e, LOCK_REFUSED);
        entry_drop(all.n - 1);
    } else
        serve();
    pthread_mutex_unlock(&mu);
    return id;
}

WEB_OP(LockManager, request) {
    Str name      = w->a[0].s;
    const WVal* d = w->overload ? w->a[1].dict : NULL;
    bool shared   = d && d[WD_LockOptions_mode].e == WE_LockMode_shared,
         steal = d && d[WD_LockOptions_steal].b, if_free = d && d[WD_LockOptions_ifAvailable].b;
    WebSignal* sig = d && d[WD_LockOptions_signal].has ? d[WD_LockOptions_signal].p : NULL;
    Buf o          = {0};
    if (!lock_origin(w, &o))
        return JS_EXCEPTION;
    const char* why = bad_options(name, steal, if_free, shared, sig != NULL);
    if (why || (sig && web_signal_aborted(sig))) {
        buf_free(&o);
        return why ? web_fail(w, "NotSupportedError", "%s", why)
                   : js_throw(w->cx, web_signal_reason(sig));
    }
    Lock* l    = web_obj_new(w->w, WI_Lock, sizeof *l);
    JSValue lv = SELF(l);
    l->name    = web_str(w->w, name);
    l->fn      = w->a[w->overload ? 2 : 1].v;
    JSValue p = l->promise = js_promise_new(w->cx);
    l->shared              = shared;
    l->pending             = true;
    if (sig) {
        l->signal   = d[WD_LockOptions_signal].v;
        l->abort_id = web_signal_add(sig, aborted, NULL, lv);
    }
    struct WebLocks* st = state(w->w);
    vec_push(&st->live, l);
    web_keep(w->w, l);
    Entry* e  = xcalloc(1, sizeof *e);
    e->origin = str_n(str_dupz(buf_str(&o)), o.n);
    e->name   = str_n(str_dupz(name), name.n);
    memcpy(e->client, st->client, sizeof e->client);
    e->w      = w->w;
    e->in     = web_inbox_ref(web_inbox(w->w));
    e->shared = shared;
    buf_free(&o);
    l->id = entry_add(e, steal, if_free);
    HOLD(lv);
    return p;
}

WEB_OP(LockManager, query) {
    typedef struct Row {
        Str name;
        char client[40];
        bool shared, held;
    } Row;

    VEC(Row) rows = {0};
    Buf o         = {0};
    if (!lock_origin(w, &o))
        return JS_EXCEPTION;
    pthread_mutex_lock(&mu);
    for (size_t i = 0; i < all.n; i++)
        if (str_eq(all.p[i]->origin, buf_str(&o))) {
            Row r = {.name   = arena_str(&w->ar, all.p[i]->name),
                     .shared = all.p[i]->shared,
                     .held   = all.p[i]->held};
            memcpy(r.client, all.p[i]->client, sizeof r.client);
            vec_push(&rows, r);
        }
    pthread_mutex_unlock(&mu);
    buf_free(&o);
    JSValue list[2] = {js_array(w->cx, NULL, 0), js_array(w->cx, NULL, 0)}, out = js_object(w->cx);
    for (size_t i = 0; i < rows.n; i++) {
        JSValue x = js_object(w->cx);
        js_array_push(w->cx, list[!rows.p[i].held], x);
        js_set(w->cx, x, S("clientId"), web_str(w->w, str_c(rows.p[i].client)));
        js_set(w->cx, x, S("mode"), web_str(w->w, rows.p[i].shared ? S("shared") : S("exclusive")));
        js_set(w->cx, x, S("name"), web_str(w->w, rows.p[i].name));
    }
    vec_free(&rows);
    js_set(w->cx, out, S("held"), list[0]);
    js_set(w->cx, out, S("pending"), list[1]);
    return web_resolved(w->w, out);
}
