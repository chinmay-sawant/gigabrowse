#include "authn.h"
#include "fetch.h"

#define DM(dict, D, m) (&(dict)[WD_##D##_##m])

typedef struct Maker {
    WCall* w;
    bool ok;
} Maker;

/**
 * Decode a member that is base64url, or note an EncodingError.
 * @param m (Maker*)
 * @param text (Str)
 * @return (JSValue) a Uint8Array's buffer
 */
static JSValue unpack(Maker* m, Str text) {
    Buf b = {0};
    if (m->ok && !base64url_get(text, &b)) {
        web_fail(m->w, "EncodingError", "'" STR_FMT "' is not valid base64url.",
                 STR_ARG(str_cut(text, 60)));
        m->ok = false;
    }
    const JSValue v = js_arraybuffer(m->w->cx, b.p, b.n);
    buf_free(&b);
    return v;
}

/**
 * Set a member of an object when it has a value.
 * @param m (Maker*)
 * @param o (JSValue)
 * @param name (const char*)
 * @param v (const WVal*)
 * @param bytes (bool) it is base64url
 * @return (void)
 */
static void copy(Maker* m, JSValue o, const char* name, const WVal* v, bool bytes) {
    if (v->has)
        js_set(m->w->cx, o, str_c(name), bytes ? unpack(m, v->s) : v->v ? v->v : JS_UNDEFINED);
}

/**
 * Set a member that is a string, with its default when nothing was said.
 * @param m (Maker*)
 * @param o (JSValue)
 * @param name (const char*)
 * @param v (const WVal*)
 * @return (void)
 */
static void copy_text(Maker* m, JSValue o, const char* name, const WVal* v) {
    if (v->has)
        js_set(m->w->cx, o, str_c(name), web_str(m->w->w, v->s));
}

/**
 * Make a list of strings.
 * @param m (Maker*)
 * @param o (JSValue)
 * @param name (const char*)
 * @param v (const WVal*)
 * @return (void)
 */
static void copy_texts(Maker* m, JSValue o, const char* name, const WVal* v) {
    if (!v->has)
        return;
    JSValue list = js_array(m->w->cx, NULL, 0);
    for (u32 i = 0; i < v->seq.n; i++)
        js_array_push(m->w->cx, list, web_str(m->w->w, v->seq.v[i].s));
    js_set(m->w->cx, o, str_c(name), list);
}

/**
 * Make a list of credentials.
 * @param m (Maker*)
 * @param o (JSValue)
 * @param name (const char*)
 * @param v (const WVal*)
 * @return (void)
 */
static void copy_ids(Maker* m, JSValue o, const char* name, const WVal* v) {
    JSValue list = js_array(m->w->cx, NULL, 0);
    for (u32 i = 0; v->has && i < v->seq.n; i++) {
        const WVal* d = v->seq.v[i].dict;
        JSValue one   = js_object(m->w->cx);
        copy(m, one, "id", DM(d, PublicKeyCredentialDescriptorJSON, id), true);
        copy_text(m, one, "type", DM(d, PublicKeyCredentialDescriptorJSON, type));
        copy_texts(m, one, "transports", DM(d, PublicKeyCredentialDescriptorJSON, transports));
        js_array_push(m->w->cx, list, one);
    }
    js_set(m->w->cx, o, str_c(name), list);
}

/**
 * Make the two inputs of prf.
 * @param m (Maker*)
 * @param d (const WVal*)
 * @return (JSValue)
 */
static JSValue prf_values(Maker* m, const WVal* d) {
    JSValue o = js_object(m->w->cx);
    copy(m, o, "first", DM(d, AuthenticationExtensionsPRFValuesJSON, first), true);
    copy(m, o, "second", DM(d, AuthenticationExtensionsPRFValuesJSON, second), true);
    return o;
}

/**
 * Make the inputs of the extensions. Unknown ones are left out, as the standard has it.
 * @param m (Maker*)
 * @param o (JSValue) the options
 * @param v (const WVal*)
 * @return (void)
 */
static void copy_extensions(Maker* m, JSValue o, const WVal* v) {
    if (!v->has || !v->dict)
        return;
    JSContext* cx = m->w->cx;
    const WVal *d = v->dict, *prf = DM(d, AuthenticationExtensionsClientInputsJSON, prf),
               *blob = DM(d, AuthenticationExtensionsClientInputsJSON, largeBlob);
    JSValue all      = js_object(cx);
    copy_text(m, all, "appid", DM(d, AuthenticationExtensionsClientInputsJSON, appid));
    copy_text(m, all, "appidExclude",
              DM(d, AuthenticationExtensionsClientInputsJSON, appidExclude));
    copy(m, all, "credProps", DM(d, AuthenticationExtensionsClientInputsJSON, credProps), false);
    if (prf->has) {
        const WVal *every = DM(prf->dict, AuthenticationExtensionsPRFInputsJSON, eval),
                   *by    = DM(prf->dict, AuthenticationExtensionsPRFInputsJSON, evalByCredential);
        JSValue p         = js_object(cx);
        if (every->has)
            js_set(cx, p, S("eval"), prf_values(m, every->dict));
        if (by->has) {
            JSValue map = js_object(cx);
            for (u32 i = 0; i < by->seq.n; i++)
                js_set(cx, map, by->seq.v[2 * i].s, prf_values(m, by->seq.v[2 * i + 1].dict));
            js_set(cx, p, S("evalByCredential"), map);
        }
        js_set(cx, all, S("prf"), p);
    }
    if (blob->has) {
        JSValue b = js_object(cx);
        copy_text(m, b, "support",
                  DM(blob->dict, AuthenticationExtensionsLargeBlobInputsJSON, support));
        copy(m, b, "read", DM(blob->dict, AuthenticationExtensionsLargeBlobInputsJSON, read),
             false);
        copy(m, b, "write", DM(blob->dict, AuthenticationExtensionsLargeBlobInputsJSON, write),
             true);
        js_set(cx, all, S("largeBlob"), b);
    }
    js_set(cx, o, S("extensions"), all);
}

WEB_OP(PublicKeyCredential, parseCreationOptionsFromJSON) {
    const WVal* d    = w->a[0].dict;
    const WVal* user = DM(d, PublicKeyCredentialCreationOptionsJSON, user)->dict;
    const WVal* rp   = DM(d, PublicKeyCredentialCreationOptionsJSON, rp)->dict;
    const WVal* algs = DM(d, PublicKeyCredentialCreationOptionsJSON, pubKeyCredParams);
    JSContext* cx    = w->cx;
    Maker m          = {w, true};
    JSValue o = js_object(cx), who = js_object(cx), site = js_object(cx),
            list = js_array(cx, NULL, 0);
    copy_text(&m, site, "id", DM(rp, PublicKeyCredentialRpEntity, id));
    copy_text(&m, site, "name", DM(rp, PublicKeyCredentialRpEntity, name));
    js_set(cx, o, S("rp"), site);
    copy(&m, who, "id", DM(user, PublicKeyCredentialUserEntityJSON, id), true);
    copy_text(&m, who, "name", DM(user, PublicKeyCredentialUserEntityJSON, name));
    copy_text(&m, who, "displayName", DM(user, PublicKeyCredentialUserEntityJSON, displayName));
    js_set(cx, o, S("user"), who);
    copy(&m, o, "challenge", DM(d, PublicKeyCredentialCreationOptionsJSON, challenge), true);
    for (u32 i = 0; i < algs->seq.n; i++) {
        const WVal* p = algs->seq.v[i].dict;
        JSValue one   = js_object(cx);
        copy_text(&m, one, "type", DM(p, PublicKeyCredentialParameters, type));
        js_set(cx, one, S("alg"), js_int(DM(p, PublicKeyCredentialParameters, alg)->i));
        js_array_push(cx, list, one);
    }
    js_set(cx, o, S("pubKeyCredParams"), list);
    const WVal* time = DM(d, PublicKeyCredentialCreationOptionsJSON, timeout);
    if (time->has)
        js_set(cx, o, S("timeout"), js_number(time->u));
    copy_ids(&m, o, "excludeCredentials",
             DM(d, PublicKeyCredentialCreationOptionsJSON, excludeCredentials));
    const WVal* sel = DM(d, PublicKeyCredentialCreationOptionsJSON, authenticatorSelection);
    if (sel->has) {
        JSValue s = js_object(cx);
        copy_text(&m, s, "authenticatorAttachment",
                  DM(sel->dict, AuthenticatorSelectionCriteria, authenticatorAttachment));
        copy_text(&m, s, "residentKey", DM(sel->dict, AuthenticatorSelectionCriteria, residentKey));
        js_set(cx, s, S("requireResidentKey"),
               js_bool(DM(sel->dict, AuthenticatorSelectionCriteria, requireResidentKey)->b));
        copy_text(&m, s, "userVerification",
                  DM(sel->dict, AuthenticatorSelectionCriteria, userVerification));
        js_set(cx, o, S("authenticatorSelection"), s);
    }
    copy_texts(&m, o, "hints", DM(d, PublicKeyCredentialCreationOptionsJSON, hints));
    copy_text(&m, o, "attestation", DM(d, PublicKeyCredentialCreationOptionsJSON, attestation));
    copy_texts(&m, o, "attestationFormats",
               DM(d, PublicKeyCredentialCreationOptionsJSON, attestationFormats));
    copy_extensions(&m, o, DM(d, PublicKeyCredentialCreationOptionsJSON, extensions));
    return m.ok ? o : JS_EXCEPTION;
}

WEB_OP(PublicKeyCredential, parseRequestOptionsFromJSON) {
    const WVal* d = w->a[0].dict;
    Maker m       = {w, true};
    JSValue o     = js_object(w->cx);
    copy(&m, o, "challenge", DM(d, PublicKeyCredentialRequestOptionsJSON, challenge), true);
    const WVal* time = DM(d, PublicKeyCredentialRequestOptionsJSON, timeout);
    if (time->has)
        js_set(w->cx, o, S("timeout"), js_number(time->u));
    copy_text(&m, o, "rpId", DM(d, PublicKeyCredentialRequestOptionsJSON, rpId));
    copy_ids(&m, o, "allowCredentials",
             DM(d, PublicKeyCredentialRequestOptionsJSON, allowCredentials));
    copy_text(&m, o, "userVerification",
              DM(d, PublicKeyCredentialRequestOptionsJSON, userVerification));
    copy_texts(&m, o, "hints", DM(d, PublicKeyCredentialRequestOptionsJSON, hints));
    copy_extensions(&m, o, DM(d, PublicKeyCredentialRequestOptionsJSON, extensions));
    return m.ok ? o : JS_EXCEPTION;
}
