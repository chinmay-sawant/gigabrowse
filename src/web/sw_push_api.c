#include "authn.h"
#include "event.h"
#include "permissions.h"
#include "sw_push.h"
#include <stdlib.h>

typedef struct Push {
    WebObj o;
    u64 reg;
    Str endpoint;
    SwSub sub;
    JSValue key, options;
} Push;

typedef struct Message {
    WebObj o;
    Buf b;
} Message;

/**
 * Mark what has been made for script.
 * @param t (JSTracer*)
 * @param p (void*) Push*
 * @return (void)
 */
static void push_trace(JSTracer* t, void* p) {
    js_trace(t, ((Push*)p)->key);
    js_trace(t, ((Push*)p)->options);
}

/**
 * Finalizer of what is about a subscription.
 * @param rt (JSRuntime*)
 * @param p (void*) Push*
 * @return (void)
 */
static void push_done(JSRuntime* rt, void* p) { free((char*)((Push*)p)->endpoint.p); }

/**
 * Finalizer of PushMessageData.
 * @param rt (JSRuntime*)
 * @param p (void*) Message*
 * @return (void)
 */
static void message_done(JSRuntime* rt, void* p) { buf_free(&((Message*)p)->b); }

WEB_CLASS(PushManager, .trace = push_trace, .finalize = push_done);
WEB_CLASS(PushSubscription, .trace = push_trace, .finalize = push_done);
WEB_CLASS(PushSubscriptionOptions, .trace = push_trace, .finalize = push_done);
WEB_CLASS(PushMessageData, .finalize = message_done);

#define PUSH ((Push*)w->self)

WEB_GET(ServiceWorkerRegistration, pushManager) {
    Push* p = web_obj_new(w->w, WI_PushManager, sizeof *p);
    p->reg  = sw_reg_id(w->this_val);
    return SELF(p);
}

WEB_GET(PushManager, supportedContentEncodings) {
    WebSw* s = web_sw(w->w);
    if (!s->encodings) {
        JSValue name = web_str(w->w, S("aes128gcm"));
        s->encodings = web_frozen(w->w, js_array(w->cx, &name, 1));
    }
    return s->encodings;
}

typedef struct Wish {
    WebState s;
    JSValue promise;
    SwCmd* c;
} Wish;

/**
 * Mark the promise of a wish.
 * @param t (JSTracer*)
 * @param p (void*) Wish*
 * @return (void)
 */
static void wish_trace(JSTracer* t, void* p) { js_trace(t, ((Wish*)p)->promise); }

/**
 * Free the command of a wish that came to nothing.
 * @param p (void*) Wish*
 * @return (void)
 */
static void wish_free(void* p) {
    if (((Wish*)p)->c)
        sw_cmd_free(((Wish*)p)->c);
}

/**
 * WebAskFn of subscribe(): the user has answered.
 * @param w (Web*)
 * @param data (JSValue) Wish
 * @param granted (u32)
 * @return (void)
 */
static void subscribe_answer(Web* w, JSValue data, u32 granted) {
    Wish* x  = OP(data);
    SwCmd* c = x->c;
    if (granted == (PERM_BIT(PERM_NOTIFY) | PERM_BIT(PERM_PUSH))) {
        x->c = NULL;
        sw_ask_for(w, c, x->promise);
    } else
        js_reject(w->cx, x->promise,
                  web_dom_exception(w, S("NotAllowedError"),
                                    S("Registration failed - permission denied")));
}

/**
 * Read the key of the site's server.
 * @param w (WCall*)
 * @param v (const WVal*) BufferSource or base64url
 * @param c (SwCmd*) gets it
 * @return (bool) false: threw
 */
static bool app_key(WCall* w, const WVal* v, SwCmd* c) {
    Buf b    = {0};
    bool raw = v->kind == WT_BUFFER || v->kind == WT_VIEW, read = true;
    if (!raw)
        read = base64url_get(v->s, &b);
    Str key = raw ? web_buffer_arg(v) : buf_str(&b);
    bool ok = read && sw_push_app_ok(key);
    c->has  = ok;
    c->a    = sw_own(ok ? key : S(""));
    buf_free(&b);
    if (!read)
        web_fail(w, "InvalidCharacterError",
                 "The provided applicationServerKey is not encoded as base64url without padding.");
    else if (!ok)
        web_fail(w, "InvalidAccessError",
                 "The provided applicationServerKey must contain a valid P-256 public key.");
    return ok;
}

WEB_OP(PushManager, subscribe) {
    const WVal* o   = w->a[0].dict;
    const WVal* key = &o[WD_PushSubscriptionOptionsInit_applicationServerKey];
    SwCmd* c        = sw_cmd(SWC_PUSH);
    c->reg          = PUSH->reg;
    c->flag         = o[WD_PushSubscriptionOptionsInit_userVisibleOnly].b;
    if (key->has && key->kind != WT_UNDEF && !js_is_nullish(key->v) && !app_key(w, key, c)) {
        sw_cmd_free(c);
        return JS_EXCEPTION;
    }
    if (w->w->page && !*browser_push_service(page_browser(w->w->page))) {
        sw_cmd_free(c);
        return web_rejected(
            w->w, web_dom_exception(w->w, S("AbortError"),
                                    S("Registration failed - push service not available")));
    }
    if (!w->w->page)
        return sw_ask(w->w, c);
    Wish* x    = web_state_new(w->w, sizeof *x, wish_trace, wish_free);
    x->c       = c;
    x->promise = js_promise_new(w->cx);
    web_ask(w->w, PERM_BIT(PERM_NOTIFY) | PERM_BIT(PERM_PUSH), subscribe_answer, x->s.self);
    return x->promise;
}

/**
 * Ask the host about the subscription of a registration.
 * @param w (WCall*) on something about it
 * @param kind (SwCmdKind)
 * @return (JSValue) a promise
 */
static JSValue ask(WCall* w, SwCmdKind kind) {
    SwCmd* c = sw_cmd(kind);
    c->reg   = PUSH->reg;
    c->a     = sw_own(PUSH->endpoint.p ? PUSH->endpoint : S(""));
    return sw_ask(w->w, c);
}

WEB_OP(PushManager, getSubscription) { return ask(w, SWC_PUSH_GET); }

WEB_OP(PushManager, permissionState) {
    return w->w->page ? web_resolved(w->w, web_str(w->w, web_push_state(w->w)))
                      : ask(w, SWC_PUSH_STATE);
}

/**
 * Make the object for a subscription.
 * @param w (Web*)
 * @param t (const SwTell*)
 * @return (JSValue) null when there is none
 */
JSValue sw_push_object(Web* w, const SwTell* t) {
    if (!t->sub)
        return JS_NULL;
    Push* p     = web_obj_new(w, WI_PushSubscription, sizeof *p);
    p->reg      = t->event;
    p->sub      = *t->sub;
    p->endpoint = sw_own(t->text);
    return SELF(p);
}

WEB_GET(PushSubscription, endpoint) { return web_str(w->w, PUSH->endpoint); }

WEB_GET(PushSubscription, expirationTime) { return JS_NULL; }

WEB_GET(PushSubscription, options) {
    if (!PUSH->options) {
        Push* o       = web_obj_new(w->w, WI_PushSubscriptionOptions, sizeof *o);
        o->sub        = PUSH->sub;
        PUSH->options = SELF(o);
    }
    return PUSH->options;
}

WEB_GET(PushSubscriptionOptions, userVisibleOnly) { return js_bool(PUSH->sub.visible); }

WEB_GET(PushSubscriptionOptions, applicationServerKey) {
    if (!PUSH->key)
        PUSH->key = PUSH->sub.has_app ? js_arraybuffer(w->cx, PUSH->sub.app, PUSH_POINT) : JS_NULL;
    return PUSH->key;
}

WEB_OP(PushSubscription, getKey) {
    const SwKeys* k = &PUSH->sub.keys;
    bool auth       = w->a[0].e == WE_PushEncryptionKeyName_auth;
    return js_arraybuffer(w->cx, auth ? k->auth : k->point, auth ? PUSH_AUTH : PUSH_POINT);
}

WEB_OP(PushSubscription, unsubscribe) { return ask(w, SWC_PUSH_END); }

WEB_OP(PushSubscription, toJSON) {
    const SwKeys* k = &PUSH->sub.keys;
    JSValue o = js_object(w->cx), keys = js_object(w->cx);
    Buf point = {0}, auth = {0};
    base64url_put(str_n((const char*)k->point, PUSH_POINT), &point);
    base64url_put(str_n((const char*)k->auth, PUSH_AUTH), &auth);
    js_set(w->cx, o, S("endpoint"), web_str(w->w, PUSH->endpoint));
    js_set(w->cx, o, S("expirationTime"), JS_NULL);
    js_set(w->cx, keys, S("p256dh"), web_str(w->w, buf_str(&point)));
    js_set(w->cx, keys, S("auth"), web_str(w->w, buf_str(&auth)));
    js_set(w->cx, o, S("keys"), keys);
    buf_free(&point);
    buf_free(&auth);
    return o;
}

/**
 * Make the object for what a message says.
 * @param w (Web*)
 * @param text (Str)
 * @return (JSValue)
 */
static JSValue message(Web* w, Str text) {
    Message* m = web_obj_new(w, WI_PushMessageData, sizeof *m);
    buf_puts(&m->b, text);
    return SELF(m);
}

/**
 * Make the event for a message.
 * @param w (Web*)
 * @param e (SwEvent*)
 * @return (WebEvent*)
 */
WebEvent* sw_push_event(Web* w, SwEvent* e) {
    WebEvent* v = web_event_new(w, WI_PushEvent, S("push"), (EventInit){0});
    web_event_set(v, "data", e->has ? message(w, buf_str(&e->data)) : JS_NULL);
    return v;
}

WEB_CTOR(PushEvent) {
    const WVal* d = &w->a[1].dict[WD_PushEventInit_data];
    JSValue e     = web_event_constructor(w);
    if (!js_is_exception(e) && d->has && !js_is_nullish(d->v))
        web_event_set(
            OP(e), "data",
            message(w->w, d->kind == WT_BUFFER || d->kind == WT_VIEW ? web_buffer_arg(d) : d->s));
    return e;
}

#define TEXT buf_str(&((Message*)w->self)->b)

WEB_OP(PushMessageData, arrayBuffer) {
    Str t = TEXT;
    return js_arraybuffer(w->cx, t.n ? t.p : NULL, t.n);
}

WEB_OP(PushMessageData, bytes) { return web_u8(w->w, TEXT); }

WEB_OP(PushMessageData, blob) {
    Buf copy = {0};
    buf_puts(&copy, TEXT);
    return web_blob(w->w, &copy, S(""));
}

WEB_OP(PushMessageData, text) {
    Buf t = {0};
    web_decode_utf8(TEXT, &t);
    JSValue v = web_str(w->w, buf_str(&t));
    buf_free(&t);
    return v;
}

WEB_OP(PushMessageData, json) {
    Buf t = {0};
    web_decode_utf8(TEXT, &t);
    JSValue v = js_json_parse(w->cx, t.n ? buf_str(&t) : S(""));
    buf_free(&t);
    return v;
}
