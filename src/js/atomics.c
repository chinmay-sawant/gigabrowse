#include "builtin.h"
#include "os.h"
#include "typed.h"

/**
 * Throw a TypeError saying that v is not `what`; always returns JS_EXCEPTION.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param what (const char*)
 * @return (JSValue)
 */
static JSValue bad_array(JSContext* cx, JSValue v, const char* what) {
    Buf b = {0};
    if (v_class(v, C_TYPEDARRAY))
        buf_printf(&b, "[object %s]", jt_names[as_typed(v)->type]);
    else
        jv_describe(cx, v, &b);
    jerr_type(cx, STR_FMT " is not %s", STR_ARG(buf_str(&b)), what);
    buf_free(&b);
    return JS_EXCEPTION;
}

/**
 * Validate an integer (or waitable) typed array argument; NULL with a TypeError pending.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param waitable (bool)
 * @param method (const char*)
 * @return (JSTyped*)
 */
static JSTyped* int_array(JSContext* cx, JSValue v, bool waitable, const char* method) {
    static const char *const ints         = "an integer typed array.",
                             *const waits = "an int32 or BigInt64 typed array.";
    if (!v_class(v, C_TYPEDARRAY)) {
        bad_array(cx, v, waitable ? waits : ints);
        return NULL;
    }
    JSTyped* t = as_typed(v);
    if (jt_oob(t)) {
        jerr_type(cx, "Cannot perform Atomics.%s on a detached or out-of-bounds ArrayBuffer",
                  method);
        return NULL;
    }
    if (waitable ? t->type != JS_I32 && t->type != JS_BI64
                 : t->type == JS_U8C || (t->type >= JS_F16 && t->type <= JS_F64)) {
        bad_array(cx, v, waitable ? waits : ints);
        return NULL;
    }
    return t;
}

/**
 * Convert v to an element index of t; false with an error pending when out of range.
 * @param cx (JSContext*)
 * @param t (JSTyped*)
 * @param v (JSValue)
 * @param i (size_t*)
 * @return (bool)
 */
static bool access_index(JSContext* cx, JSTyped* t, JSValue v, size_t* i) {
    f64 d, n = (f64)jt_len(t);
    if (!jv_to_integer(cx, v, &d))
        return false;
    if (d < 0 || d >= n) {
        jerr_range(cx, "Invalid atomic access index");
        return false;
    }
    *i = (size_t)d;
    return true;
}

/**
 * Check the element again, as converting the value may have detached or shrunk the buffer.
 * @param cx (JSContext*)
 * @param t (JSTyped*)
 * @param i (size_t)
 * @param method (const char*)
 * @return (u8*)
 */
static u8* revalidate(JSContext* cx, JSTyped* t, size_t i, const char* method) {
    if (jt_oob(t)) {
        jerr_type(cx, "Cannot perform Atomics.%s on a detached or out-of-bounds ArrayBuffer",
                  method);
        return NULL;
    }
    if (i >= jt_len(t)) {
        jerr_range(cx, "Invalid atomic access index");
        return NULL;
    }
    return jt_at(t, i);
}

/**
 * Convert a value to store: ToBigInt for BigInt arrays, ToIntegerOrInfinity for the others.
 * @param cx (JSContext*)
 * @param t (JSTyped*)
 * @param v (JSValue)
 * @return (JSValue)
 */
static JSValue int_value(JSContext* cx, JSTyped* t, JSValue v) {
    if (jt_is_big(t))
        return jv_to_bigint(cx, v);
    f64 d;
    return jv_to_integer(cx, v, &d) ? js_number(d) : JS_EXCEPTION;
}

enum { AT_ADD, AT_AND, AT_XCHG, AT_OR, AT_SUB, AT_XOR, AT_LOAD, AT_STORE, AT_CMPXCHG };

static const char* const op_names[] = {"add",  "and",   "exchange",       "or", "sub", "xor",
                                       "load", "store", "compareExchange"};
#define RMW(T)                                                                                     \
    do {                                                                                           \
        T* p = (T*)(void*)at;                                                                      \
        T o;                                                                                       \
        switch (op) {                                                                              \
        case AT_ADD:                                                                               \
            o = __atomic_fetch_add(p, (T)v, __ATOMIC_SEQ_CST);                                     \
            break;                                                                                 \
        case AT_AND:                                                                               \
            o = __atomic_fetch_and(p, (T)v, __ATOMIC_SEQ_CST);                                     \
            break;                                                                                 \
        case AT_OR:                                                                                \
            o = __atomic_fetch_or(p, (T)v, __ATOMIC_SEQ_CST);                                      \
            break;                                                                                 \
        case AT_SUB:                                                                               \
            o = __atomic_fetch_sub(p, (T)v, __ATOMIC_SEQ_CST);                                     \
            break;                                                                                 \
        case AT_XOR:                                                                               \
            o = __atomic_fetch_xor(p, (T)v, __ATOMIC_SEQ_CST);                                     \
            break;                                                                                 \
        case AT_XCHG:                                                                              \
            o = __atomic_exchange_n(p, (T)v, __ATOMIC_SEQ_CST);                                    \
            break;                                                                                 \
        case AT_STORE:                                                                             \
            __atomic_store_n(p, (T)v, __ATOMIC_SEQ_CST);                                           \
            o = (T)v;                                                                              \
            break;                                                                                 \
        case AT_CMPXCHG:                                                                           \
            o = (T)v;                                                                              \
            __atomic_compare_exchange_n(p, &o, (T)repl, false, __ATOMIC_SEQ_CST,                   \
                                        __ATOMIC_SEQ_CST);                                         \
            break;                                                                                 \
        default:                                                                                   \
            o = __atomic_load_n(p, __ATOMIC_SEQ_CST);                                              \
        }                                                                                          \
        old = o;                                                                                   \
    } while (0)

/**
 * Run atomic operation `op` on the element of 1 << shift bytes at `at`; returns the old bits.
 * @param op (int)
 * @param shift (int)
 * @param at (u8*)
 * @param v (u64)
 * @param repl (u64)
 * @return (u64)
 */
static u64 rmw(int op, int shift, u8* at, u64 v, u64 repl) {
    u64 old = 0;
    switch (shift) {
    case 0:
        RMW(u8);
        break;
    case 1:
        RMW(u16);
        break;
    case 2:
        RMW(u32);
        break;
    default:
        RMW(u64);
    }
    return old;
}

/**
 * Take the low bits of a value from int_value(), as rmw() wants them.
 * @param t (JSTyped*)
 * @param v (JSValue)
 * @return (u64)
 */
static u64 raw_bits(JSTyped* t, JSValue v) {
    if (jt_is_big(t))
        return jbig_to_u64(as_big(v));
    return (u32)jv_f64_to_i32(js_as_number(v));
}

/**
 * Implement Atomics.load, store, compareExchange and the read-modify-writes; magic is AT_*.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue atomic_op(JSCall* c) {
    JSContext* cx = c->cx;
    int op        = c->magic;
    JSTyped* t    = int_array(cx, ARG(0), false, op_names[op]);
    size_t i;
    if (!t || !access_index(cx, t, ARG(1), &i))
        return JS_EXCEPTION;
    JSValue v = op == AT_LOAD ? JS_UNDEFINED : TRY(int_value(cx, t, ARG(2)));
    JSValue r = op == AT_CMPXCHG ? TRY(int_value(cx, t, ARG(3))) : JS_UNDEFINED;
    u8* p     = revalidate(cx, t, i, op_names[op]);
    if (!p)
        return JS_EXCEPTION;
    u64 old = rmw(op, t->shift, p, op == AT_LOAD ? 0 : raw_bits(t, v),
                  op == AT_CMPXCHG ? raw_bits(t, r) : 0);
    return op == AT_STORE ? v : jt_load(cx, t->type, (u8*)&old);
}

/**
 * Implement Atomics.isLockFree: true for element sizes 1, 2, 4 and 8.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue lock_free(JSCall* c) {
    f64 d;
    if (!jv_to_integer(c->cx, ARG(0), &d))
        return JS_EXCEPTION;
    return js_bool(d == 1 || d == 2 || d == 4 || d == 8);
}

/**
 * Implement Atomics.pause: hint to the processor that this is a spin loop.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue pause_(JSCall* c) {
    JSValue n = ARG(0);
    if (!js_is_undefined(n) && !(js_is_number(n) && js_as_number(n) == trunc(js_as_number(n)) &&
                                 isfinite(js_as_number(n))))
        return jerr_type(c->cx, "Atomics.pause: iteration number must be an integer");
#if defined(__aarch64__)
    __asm__ volatile("yield");
#elif defined(__x86_64__)
    __builtin_ia32_pause();
#endif
    return JS_UNDEFINED;
}

typedef struct Waiter {
    struct Waiter *next, *prev;
    const u8* at;
    JSRuntime* rt;
    pthread_cond_t cond;
    bool async, woken;
    f64 deadline;
    JSContext* cx;
    JSValue *promise, *realm;
    SharedMem* mem;
} Waiter;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static Waiter *head, *tail;

/**
 * Append a waiter to the process-wide list; the caller holds `lock`.
 * @param w (Waiter*)
 * @return (void)
 */
static void enlist(Waiter* w) {
    w->prev = tail;
    w->next = NULL;
    if (tail)
        tail->next = w;
    else
        head = w;
    tail = w;
}

/**
 * Remove a waiter from the list; the caller holds `lock`.
 * @param w (Waiter*)
 * @return (void)
 */
static void unlist(Waiter* w) {
    if (w->prev)
        w->prev->next = w->next;
    else
        head = w->next;
    if (w->next)
        w->next->prev = w->prev;
    else
        tail = w->prev;
}

/**
 * Build the { async, value } object that Atomics.waitAsync returns.
 * @param cx (JSContext*)
 * @param async (bool)
 * @param v (JSValue)
 * @return (JSValue)
 */
static JSValue async_result(JSContext* cx, bool async, JSValue v) {
    JSObject* o = jo_new_plain(cx, 2);
    jo_add(cx, o, AK(async), js_bool(async), PA_WEC);
    jo_add(cx, o, AK(value), v, PA_WEC);
    return vcell(o);
}

/**
 * Block the thread until w is woken or its deadline passes; called with the lock held.
 * Returns false when the host stopped the script meanwhile.
 * @param cx (JSContext*)
 * @param w (Waiter*)
 * @return (bool)
 */
static bool block_on(JSContext* cx, Waiter* w) {
    JSRuntime* rt = cx->rt;
    bool stop     = false;
    while (!w->woken && !stop) {
        f64 left = w->deadline - now_ms();
        if (left <= 0)
            break;
        if (rt->interrupt)
            left = MIN(left, 50.0);
        if (isinf(left)) {
            pthread_cond_wait(&w->cond, &lock);
            continue;
        }
        os_cond_wait(&w->cond, &lock, left);
        if (rt->interrupt && !w->woken) {
            pthread_mutex_unlock(&lock);
            stop = !jerr_interrupt(cx);
            pthread_mutex_lock(&lock);
        }
    }
    return !stop || w->woken;
}

/**
 * Read what a waiter compares with.
 * @param at (const u8*)
 * @param wide (bool) 64 bits
 * @return (i64)
 */
static i64 current(const u8* at, bool wide) {
    return wide ? __atomic_load_n((const i64*)(const void*)at, __ATOMIC_SEQ_CST)
                : __atomic_load_n((const i32*)(const void*)at, __ATOMIC_SEQ_CST);
}

/**
 * Block the thread until somebody notifies the address.
 * @param cx (JSContext*)
 * @param at (const u8*) in shared memory
 * @param wide (bool) compare 64 bits
 * @param want (i64) what has to be there
 * @param ms (f64)
 * @return (int) 0 notified, 1 something else is there, 2 timed out, -1 the script is stopped
 */
int jatomics_wait(JSContext* cx, const u8* at, bool wide, i64 want, f64 ms) {
    pthread_mutex_lock(&lock);
    if (current(at, wide) != want) {
        pthread_mutex_unlock(&lock);
        return 1;
    }
    Waiter w = {.at = at, .rt = cx->rt, .deadline = now_ms() + ms};
    pthread_cond_init(&w.cond, NULL);
    enlist(&w);
    bool ok = block_on(cx, &w);
    unlist(&w);
    pthread_mutex_unlock(&lock);
    pthread_cond_destroy(&w.cond);
    return !ok ? -1 : w.woken ? 0 : 2;
}

/**
 * Wake up to `count` of those who wait for an address.
 * @param at (const u8*)
 * @param count (f64)
 * @return (u32) how many
 */
u32 jatomics_notify(const u8* at, f64 count) {
    u32 n = 0;
    pthread_mutex_lock(&lock);
    f64 now = now_ms();
    for (Waiter* w = head; w && n < count; w = w->next) {
        if (w->at != at || w->woken || (w->async && w->deadline <= now))
            continue;
        w->woken = true;
        n++;
        if (!w->async)
            pthread_cond_signal(&w->cond);
        else if (w->rt->wake)
            w->rt->wake(w->rt->wake_ud);
    }
    pthread_mutex_unlock(&lock);
    return n;
}

/**
 * Implement Atomics.wait, which blocks the thread, and waitAsync, which returns a promise.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue wait_(JSCall* c) {
    JSContext* cx = c->cx;
    JSRuntime* rt = cx->rt;
    bool async    = c->magic;
    JSTyped* t    = int_array(cx, ARG(0), true, async ? "waitAsync" : "wait");
    if (!t)
        return JS_EXCEPTION;
    if (!t->buf->shared)
        return bad_array(cx, ARG(0), "a shared typed array.");
    size_t i;
    f64 ms;
    if (!access_index(cx, t, ARG(1), &i))
        return JS_EXCEPTION;
    i64 want;
    if (t->type == JS_BI64)
        want = (i64)jbig_to_u64(as_big(TRY(jv_to_bigint(cx, ARG(2)))));
    else {
        i32 x;
        if (!js_to_i32(cx, ARG(2), &x))
            return JS_EXCEPTION;
        want = x;
    }
    if (!jv_to_num(cx, ARG(3), &ms))
        return JS_EXCEPTION;
    ms = isnan(ms) ? INFINITY : MAX(ms, 0.0);
    if (!async && !rt->can_block)
        return jerr_type(cx, "Atomics.wait cannot be called in this context");
    const u8* at = jt_at(t, i);
    if (!async) {
        static const char* const text[] = {"ok", "not-equal", "timed-out"};
        int r                           = jatomics_wait(cx, at, t->type == JS_BI64, want, ms);
        return r < 0 ? JS_EXCEPTION : vcell(jstr_c(rt, text[r]));
    }
    pthread_mutex_lock(&lock);
    i64 now = current(at, t->type == JS_BI64);
    if (now != want || ms == 0) {
        pthread_mutex_unlock(&lock);
        JSValue s = now != want ? CSTR("not-equal") : CSTR("timed-out");
        return async_result(cx, false, s);
    }
    {
        Waiter* w = xcalloc(1, sizeof *w);
        *w        = (Waiter){.at       = at,
                             .rt       = rt,
                             .async    = true,
                             .deadline = now_ms() + ms,
                             .cx       = cx,
                             .mem      = t->buf->shared};
        atomic_fetch_add(&w->mem->refs, 1);
        enlist(w);
        pthread_mutex_unlock(&lock);
        JSValue p  = vcell(jp_new(cx));
        w->promise = js_root(rt, p);
        w->realm   = js_root(rt, vcell(cx));
        rt->async_waits++;
        return async_result(cx, true, p);
    }
}

/**
 * Implement Atomics.notify: wake up to `count` waiters of an element and return how many.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue notify(JSCall* c) {
    JSContext* cx = c->cx;
    JSTyped* t    = int_array(cx, ARG(0), true, "notify");
    size_t i;
    f64 count = INFINITY;
    if (!t || !access_index(cx, t, ARG(1), &i))
        return JS_EXCEPTION;
    if (!js_is_undefined(ARG(2)) && !jv_to_integer(cx, ARG(2), &count))
        return JS_EXCEPTION;
    if (!t->buf->shared)
        return js_int(0);
    return js_int((i32)jatomics_notify(jt_at(t, i), count));
}

/**
 * Settle the waitAsync promises of rt that were notified or timed out; true if any were.
 * @param rt (JSRuntime*)
 * @return (bool)
 */
bool jatomics_poll(JSRuntime* rt) {
    bool any = false;
    while (rt->async_waits) {
        f64 now = now_ms();
        pthread_mutex_lock(&lock);
        Waiter* w = head;
        while (w && !(w->rt == rt && w->async && (w->woken || w->deadline <= now)))
            w = w->next;
        if (w)
            unlist(w);
        pthread_mutex_unlock(&lock);
        if (!w)
            break;
        rt->async_waits--;
        any = true;
        jp_resolve(w->cx, as_promise(*w->promise),
                   vcell(jstr_c(rt, w->woken ? "ok" : "timed-out")));
        js_unroot(rt, w->promise);
        js_unroot(rt, w->realm);
        shared_release(w->mem);
        free(w);
    }
    return any;
}

/**
 * Milliseconds until the next waitAsync of rt is due, 0 if one is, -1 without any.
 * @param rt (JSRuntime*)
 * @return (f64)
 */
f64 js_async_wait_ms(JSRuntime* rt) {
    if (!rt->async_waits)
        return -1;
    f64 at = INFINITY, now = now_ms();
    pthread_mutex_lock(&lock);
    for (Waiter* w = head; w; w = w->next)
        if (w->rt == rt && w->async)
            at = MIN(at, w->woken ? now : w->deadline);
    pthread_mutex_unlock(&lock);
    return MAX(at - now, 0.0);
}

/**
 * Drop all waitAsync waiters of a dying runtime without settling their promises.
 * @param rt (JSRuntime*)
 * @return (void)
 */
void jatomics_forget(JSRuntime* rt) {
    if (!rt->async_waits)
        return;
    pthread_mutex_lock(&lock);
    for (Waiter *w = head, *n; w; w = n) {
        n = w->next;
        if (w->rt != rt || !w->async)
            continue;
        unlist(w);
        shared_release(w->mem);
        free(w);
    }
    pthread_mutex_unlock(&lock);
    rt->async_waits = 0;
}

/**
 * Allow or forbid Atomics.wait on this runtime; main threads must not block.
 * @param rt (JSRuntime*)
 * @param on (bool)
 * @return (void)
 */
void js_set_can_block(JSRuntime* rt, bool on) { rt->can_block = on; }

/**
 * Set the callback by which Atomics.notify on another thread wakes this runtime's loop.
 * @param rt (JSRuntime*)
 * @param fn (void (*)(void*))
 * @param ud (void*)
 * @return (void)
 */
void js_set_wake(JSRuntime* rt, void (*fn)(void*), void* ud) {
    rt->wake    = fn;
    rt->wake_ud = ud;
}

/**
 * Create the Atomics object and define it as a global.
 * @param cx (JSContext*)
 * @return (void)
 */
void jatomics_init(JSContext* cx) {
#define OP(op, len) JS_METHOD(op_names[op], atomic_op, len, op)
    const JSPropDef defs[] = {
        OP(AT_LOAD, 2),
        OP(AT_STORE, 3),
        OP(AT_ADD, 3),
        OP(AT_SUB, 3),
        OP(AT_AND, 3),
        OP(AT_OR, 3),
        OP(AT_XOR, 3),
        OP(AT_XCHG, 3),
        OP(AT_CMPXCHG, 4),
        JS_METHOD("isLockFree", lock_free, 1, 0),
        JS_METHOD("wait", wait_, 4, 0),
        JS_METHOD("waitAsync", wait_, 4, 1),
        JS_METHOD("notify", notify, 3, 0),
        JS_METHOD("pause", pause_, 0, 0),
        JS_STRC("@@toStringTag", "Atomics"),
    };
    JSValue a = js_object(cx);
    JB_PROPS(cx, a, defs);
    jb_global(cx, "Atomics", a);
}
