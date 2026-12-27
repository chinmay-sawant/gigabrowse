#ifndef WPTRUN_KEYS_H
#define WPTRUN_KEYS_H
#include "../src/shell/keyrun.h"
#include "js.h"
#include <math.h>

typedef struct KeyAsk {
    AuthnAsk ask;
    KeyRun* run;
    f64 end;
} KeyAsk;

static VEC(KeyAsk) key_asks;

/**
 * PageHost.authn.
 * @param ud (void*)
 * @param a (AuthnAsk*)
 * @return (bool)
 */
static bool keys_asked(void* ud, AuthnAsk* a) {
    const f64 end = a->timeout > 0 && !a->conditional ? now_ms() + a->timeout : INFINITY;
    vec_push(&key_asks, (KeyAsk){*a, keyrun_start(a), end});
    return true;
}

/**
 * End a request.
 * @param i (size_t)
 * @return (void)
 */
static void key_ask_end(size_t i) {
    keyrun_stop(key_asks.p[i].run);
    authn_ask_free(&key_asks.p[i].ask);
    vec_remove(&key_asks, i);
}

/**
 * PageHost.authn_cancel.
 * @param ud (void*)
 * @param token (u32)
 * @return (void)
 */
static void keys_called_off(void* ud, u32 token) {
    for (size_t i = key_asks.n; i-- > 0;)
        if (key_asks.p[i].ask.token == token)
            key_ask_end(i);
}

/**
 * PageHost.authn_signal: the keys do at once what a site says.
 * @param ud (void*)
 * @param s (const AuthnSignal*)
 * @return (void)
 */
static void keys_signal(void* ud, const AuthnSignal* s) {
    for (int slot = 0; slot < SOFT_MAX; slot++) {
        SoftKey* k = soft_plugged[slot];
        for (size_t i = k ? k->creds.n : 0; i-- > 0;) {
            SoftCred* c     = &k->creds.p[i];
            const Str id    = str_n(c->id, c->nid);
            const bool same = str_eq(str_n(c->user, c->nuser), s->user);
            bool listed     = false;
            for (size_t n = 0; n < s->n; n++)
                listed |= str_eq(s->ids[n], id);
            if (!str_eq(str_c(c->rp), s->rp))
                continue;
            if (s->kind == SIGNAL_DETAILS && same) {
                free(c->name);
                free(c->shown);
                c->name  = str_dupz(s->name);
                c->shown = str_dupz(s->shown);
            } else if (s->kind == SIGNAL_UNKNOWN ? listed
                                                 : s->kind == SIGNAL_ACCEPTED && same && !listed)
                soft_remove(k, i);
        }
    }
}

/**
 * Answer the first request that is done.
 * @return (bool) false: none is
 */
static bool keys_answer(void) {
    for (size_t i = 0; i < key_asks.n; i++) {
        KeyAsk* k       = &key_asks.p[i];
        const RunView v = keyrun_look(k->run);
        AuthnAnswer r   = {.result = AUTHN_DENIED};
        if (v.state == RUN_PICK)
            keyrun_pick(k->run, 0);
        if (v.state == RUN_DONE)
            keyrun_take(k->run, &r);
        else if (v.state == RUN_FAILED && v.end == CTAP_KNOWN)
            r.result = AUTHN_KNOWN;
        else if (v.state != RUN_FAILED && v.state != RUN_PIN && now_ms() < k->end)
            continue;
        if (r.result == AUTHN_OK && k->ask.attest && r.make.n)
            r.object = r.make;
        authn_answer_for(&k->ask, &r);
        const u32 token = k->ask.token;
        key_ask_end(i);
        page_authn_answer(token, &r);
        authn_answer_free(&r);
        return true;
    }
    return false;
}

/**
 * Return when to look at the keys again.
 * @return (f64)
 */
static f64 keys_wake(void) { return key_asks.n ? now_ms() + 5 : INFINITY; }

/**
 * Read a member as a truth value.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param name (Str)
 * @param missing (bool) what it is when it is not there
 * @return (bool)
 */
static bool key_flag(JSContext* cx, JSValue o, Str name, bool missing) {
    const JSValue v = js_get(cx, o, name);
    return js_is_exception(v) || js_is_nullish(v) ? missing : js_to_bool(cx, v);
}

/**
 * Read a member as text.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param name (Str)
 * @param a (Arena*)
 * @return (Str) empty when it is not there
 */
static Str key_text(JSContext* cx, JSValue o, Str name, Arena* a) {
    const JSValue v = js_get(cx, o, name);
    const Str s     = js_is_exception(v) || js_is_nullish(v) ? S("") : js_to_str(cx, v, a);
    return s.p ? s : S("");
}

/**
 * Read a member that has bytes in base64url.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param name (Str)
 * @param a (Arena*)
 * @return (Str)
 */
static Str key_bytes(JSContext* cx, JSValue o, Str name, Arena* a) {
    Buf b = {0};
    Str s = key_text(cx, o, name, a);
    while (s.n && s.p[s.n - 1] == '=')
        s.n--;
    const Str got = base64url_get(s, &b) && b.n ? arena_str(a, buf_str(&b)) : S("");
    buf_free(&b);
    return got;
}

/**
 * Return a promise that is fulfilled with a value.
 * @param c (JSCall*)
 * @param v (JSValue)
 * @return (JSValue)
 */
static JSValue key_done(JSCall* c, JSValue v) { return js_promise_resolve(c->cx, v); }

/**
 * Return the key that the first argument names, or NULL.
 * @param c (JSCall*)
 * @param slot (int*)
 * @return (SoftKey*)
 */
static SoftKey* key_named(JSCall* c, int* slot) {
    i32 i = -1;
    *slot = js_to_i32(c->cx, js_argn(c, 0), &i) && i >= 0 && i < SOFT_MAX ? i : 0;
    return i < 0 || i >= SOFT_MAX ? NULL : soft_plugged[i];
}

/**
 * Note an extension that a key is to have (js_iterate callback).
 * @param cx (JSContext*)
 * @param item (JSValue)
 * @param ud (void*) SoftKey
 * @return (bool)
 */
static bool key_extension(JSContext* cx, JSValue item, void* ud) {
    Arena a     = {0};
    SoftKey* k  = ud;
    const Str s = js_to_str(cx, item, &a);
    k->prf |= str_eq(s, S("prf")) || str_eq(s, S("hmac-secret"));
    k->min_pin |= str_eq(s, S("minPinLength"));
    k->protect |= str_eq(s, S("credProtect"));
    arena_free(&a);
    return !js_has_exception(cx);
}

/**
 * Implement add_virtual_authenticator(config).
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue driver_key_new(JSCall* c) {
    static const struct {
        const char* name;
        u8 via;
    } ways[] = {
        {"nfc", VIA_NFC}, {"ble", VIA_BLE}, {"hybrid", VIA_HYBRID}, {"internal", VIA_INTERNAL}};

    const JSValue o = js_argn(c, 0);
    Arena a         = {0};
    int slot        = 0;
    while (slot < SOFT_MAX && soft_plugged[slot])
        slot++;
    if (slot == SOFT_MAX)
        return js_throw_error(c->cx, JS_ERROR, "wptrun: too many authenticators");
    const Str protocol = key_text(c->cx, o, S("protocol"), &a),
              way      = key_text(c->cx, o, S("transport"), &a);
    SoftKey* k         = soft_new(str_eq(protocol, S("ctap1/u2f")) ? SOFT_U2F
                                  : str_eq(protocol, S("ctap2"))   ? SOFT_CTAP2
                                                                   : SOFT_CTAP21);
    k->store           = key_flag(c->cx, o, S("hasResidentKey"), false);
    k->verifies        = key_flag(c->cx, o, S("hasUserVerification"), false);
    k->touched         = key_flag(c->cx, o, S("isUserConsenting"), true);
    k->verified        = key_flag(c->cx, o, S("isUserVerified"), false);
    k->via             = VIA_USB;
    for (size_t i = 0; i < ARRAY_LEN(ways); i++)
        if (str_eq(way, str_c(ways[i].name)))
            k->via = ways[i].via;
    const JSValue more = js_get(c->cx, o, S("extensions"));
    if (js_is_object(more))
        js_iterate(c->cx, more, key_extension, k);
    arena_free(&a);
    if (js_has_exception(c->cx)) {
        soft_free(k);
        return JS_EXCEPTION;
    }
    soft_plugged[slot] = k;
    return key_done(c, js_int(slot));
}

/**
 * Implement remove_virtual_authenticator(id).
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue driver_key_gone(JSCall* c) {
    int slot;
    SoftKey* k = key_named(c, &slot);
    if (k) {
        soft_plugged[slot] = NULL;
        soft_free(k);
    }
    return key_done(c, JS_UNDEFINED);
}

/**
 * Implement set_user_verified(id, on).
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue driver_key_verified(JSCall* c) {
    int slot;
    SoftKey* k = key_named(c, &slot);
    if (k)
        k->verified = js_to_bool(c->cx, js_argn(c, 1));
    return key_done(c, JS_UNDEFINED);
}

/**
 * Implement add_credential(id, credential).
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue driver_credential_new(JSCall* c) {
    int slot;
    SoftKey* k      = key_named(c, &slot);
    const JSValue o = js_argn(c, 1);
    Arena a         = {0};
    f64 count       = 0;
    const JSValue n = js_get(c->cx, o, S("signCount"));
    const bool ok =
        k && !js_is_exception(n) && (js_is_nullish(n) || js_to_number(c->cx, n, &count)) &&
        soft_add(k, key_bytes(c->cx, o, S("credentialId"), &a), key_text(c->cx, o, S("rpId"), &a),
                 key_bytes(c->cx, o, S("userHandle"), &a),
                 key_flag(c->cx, o, S("isResidentCredential"), false),
                 key_bytes(c->cx, o, S("privateKey"), &a), (u32)count);
    arena_free(&a);
    return ok ? key_done(c, JS_UNDEFINED)
              : js_throw_error(c->cx, JS_ERROR, "wptrun: the credential cannot be added");
}

/**
 * Put bytes into an object, in base64url.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param name (Str)
 * @param s (Str)
 * @return (void)
 */
static void key_put(JSContext* cx, JSValue o, Str name, Str s) {
    Buf b = {0};
    base64url_put(s, &b);
    js_set(cx, o, name, js_string(cx, b.n ? buf_str(&b) : S("")));
    buf_free(&b);
}

/**
 * Implement get_credentials(id).
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue driver_credentials(JSCall* c) {
    int slot;
    const SoftKey* k = key_named(c, &slot);
    JSValue all      = js_array(c->cx, NULL, 0);
    for (size_t i = 0; k && i < k->creds.n; i++) {
        const SoftCred* s = &k->creds.p[i];
        JSValue o         = js_object(c->cx);
        key_put(c->cx, o, S("credentialId"), str_n(s->id, s->nid));
        key_put(c->cx, o, S("userHandle"), str_n(s->user, s->nuser));
        js_set(c->cx, o, S("rpId"), js_string(c->cx, str_c(s->rp)));
        js_set(c->cx, o, S("userName"), js_string(c->cx, str_c(s->name)));
        js_set(c->cx, o, S("userDisplayName"), js_string(c->cx, str_c(s->shown)));
        js_set(c->cx, o, S("isResidentCredential"), s->stored ? JS_TRUE : JS_FALSE);
        js_set(c->cx, o, S("signCount"), js_int((i32)s->count));
        js_array_push(c->cx, all, o);
    }
    return key_done(c, all);
}

/**
 * Implement remove_credential(id, credential) and remove_all_credentials(id).
 * @param c (JSCall*) magic: all of them
 * @return (JSValue)
 */
static JSValue driver_credential_gone(JSCall* c) {
    int slot;
    SoftKey* k   = key_named(c, &slot);
    Arena a      = {0};
    Buf id       = {0};
    const Str at = c->magic ? S("") : js_to_str(c->cx, js_argn(c, 1), &a);
    if (at.p)
        base64url_get(at, &id);
    for (size_t i = k ? k->creds.n : 0; i-- > 0;)
        if (c->magic || str_eq(str_n(k->creds.p[i].id, k->creds.p[i].nid), buf_str(&id)))
            soft_remove(k, i);
    buf_free(&id);
    arena_free(&a);
    return key_done(c, JS_UNDEFINED);
}
#endif
