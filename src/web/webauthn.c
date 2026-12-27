#include "authn.h"
#include "fetch.h"
#include <openssl/crypto.h>

#define DM(dict, D, m) (&(dict)[WD_##D##_##m])

typedef struct Wait {
    u32 token;
    Web* w;
    JSValue *promise, *signal;
    u32 abort_id;
} Wait;

static VEC(Wait*) waits;

/**
 * Forget a request.
 * @param at (size_t)
 * @return (void)
 */
static void wait_drop(size_t at) {
    Wait* q = waits.p[at];
    if (q->signal) {
        if (q->abort_id)
            web_signal_remove(OP(*q->signal), q->abort_id);
        js_unroot(js_runtime(q->w->cx), q->signal);
    }
    js_unroot(js_runtime(q->w->cx), q->promise);
    free(q);
    vec_remove(&waits, at);
    if (!waits.n)
        vec_free(&waits);
}

/**
 * Give up the requests of a window that goes away.
 * @param w (Web*)
 * @return (void)
 */
void web_authn_shutdown(Web* w) {
    for (size_t i = waits.n; i-- > 0;)
        if (waits.p[i]->w == w) {
            if (w->page)
                page_authn_cancel(w->page, waits.p[i]->token);
            waits.p[i]->abort_id = 0;
            wait_drop(i);
        }
}

/**
 * Tell whether a request of a window waits for an answer. Its document may not rest: what the
 * user is asked about goes when the page is left.
 * @param w (const Web*)
 * @return (bool)
 */
bool web_authn_waits(const Web* w) {
    for (size_t i = 0; i < waits.n; i++)
        if (waits.p[i]->w == w)
            return true;
    return false;
}

/**
 * Abort algorithm of the signal of a request.
 * @param w (Web*)
 * @param ud (void*) its token
 * @param keep (JSValue)
 * @return (void)
 */
static void aborted(Web* w, void* ud, JSValue keep) {
    for (size_t i = 0; i < waits.n; i++) {
        Wait* q = waits.p[i];
        if (q->token != (u32)(uintptr_t)ud)
            continue;
        w                     = q->w;
        const JSValue promise = *q->promise, why = web_signal_reason(OP(*q->signal));
        q->abort_id = 0;
        if (w->page)
            page_authn_cancel(w->page, q->token);
        wait_drop(i);
        js_reject(w->cx, promise, why);
        HOLD(promise);
        return;
    }
}

typedef struct Kept {
    int refs;
    AuthnAnswer r;
} Kept;

typedef struct Cred {
    WebObj o;
    Kept* kept;
} Cred;

/**
 * Finalizer: give back the share of the answer.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void cred_free(JSRuntime* rt, void* p) {
    Kept* k = ((Cred*)p)->kept;
    if (k && !--k->refs) {
        authn_answer_free(&k->r);
        free(k);
    }
}

WEB_CLASS(Credential, .finalize = cred_free);
WEB_CLASS(PublicKeyCredential, .finalize = cred_free);
WEB_CLASS(AuthenticatorResponse, .finalize = cred_free);
WEB_CLASS(AuthenticatorAttestationResponse, .finalize = cred_free);
WEB_CLASS(AuthenticatorAssertionResponse, .finalize = cred_free);
WEB_CLASS(CredentialsContainer, .trace = NULL);

/**
 * Return the answer that an object is about.
 * @param self (void*)
 * @return (const AuthnAnswer*)
 */
static const AuthnAnswer* answer_of(void* self) { return &((Cred*)self)->kept->r; }

/**
 * Copy an answer, which belongs to the host.
 * @param r (const AuthnAnswer*)
 * @return (Kept*) without owners
 */
static Kept* keep(const AuthnAnswer* r) {
    Kept* k              = xcalloc(1, sizeof *k);
    const bool named     = r->user.p != NULL;
    Arena mem            = {0};
    k->r                 = *r;
    AuthnAnswer* n       = &k->r;
    Str* const strings[] = {&n->id,  &n->client,    &n->auth,       &n->object, &n->spki,
                            &n->sig, &n->prf_first, &n->prf_second, &n->blob,   &n->user};
    for (size_t i = 0; i < ARRAY_LEN(strings); i++)
        *strings[i] = arena_str(&mem, *strings[i]);
    if (!named)
        n->user = (Str){0};
    n->mem = mem;
    return k;
}

/**
 * Make an object that shares an answer.
 * @param w (Web*)
 * @param id (WebIfaceId)
 * @param k (Kept*)
 * @return (JSValue)
 */
static JSValue share(Web* w, WebIfaceId id, Kept* k) {
    Cred* c = web_obj_new(w, id, sizeof *c);
    c->kept = k;
    k->refs++;
    return SELF(c);
}

/**
 * Make the exception for a request that failed. The text is the same for all that a page is not to
 * tell apart.
 * @param w (Web*)
 * @param r (AuthnResult)
 * @return (JSValue)
 */
static JSValue failure(Web* w, AuthnResult r) {
    static const struct {
        const char *name, *text;
    } of[] = {
        [AUTHN_DENIED]      = {"NotAllowedError",
                               "The operation either timed out or was not allowed. See: "
                                    "https://www.w3.org/TR/webauthn-2/#sctn-privacy-considerations-client."},
        [AUTHN_KNOWN]       = {"InvalidStateError",
                               "The user attempted to register an authenticator that contains one of "
                                     "the credentials already registered with the relying party."},
        [AUTHN_INSECURE]    = {"SecurityError",
                               "The relying party ID is not a registrable domain suffix of, nor "
                                  "equal to the current domain."},
        [AUTHN_UNSUPPORTED] = {"NotSupportedError", "The request is not supported."}};

    return web_dom_exception(w, str_c(of[r].name), str_c(of[r].text));
}

/**
 * Settle the promise of a request.
 * @param token (u32)
 * @param r (const AuthnAnswer*)
 * @return (void)
 */
void page_authn_answer(u32 token, const AuthnAnswer* r) {
    size_t at = 0;
    while (at < waits.n && waits.p[at]->token != token)
        at++;
    if (at == waits.n)
        return;
    Web* w                = waits.p[at]->w;
    const JSValue promise = *waits.p[at]->promise;
    web_enter(w);
    wait_drop(at);
    if (r->result == AUTHN_OK)
        js_resolve(w->cx, promise, share(w, WI_PublicKeyCredential, keep(r)));
    else
        js_reject(w->cx, promise, failure(w, r->result));
    web_leave(w);
    HOLD(promise);
}

/**
 * Make an ArrayBuffer of a string of bytes.
 * @param w (Web*)
 * @param s (Str)
 * @return (JSValue)
 */
static JSValue bytes(Web* w, Str s) { return js_arraybuffer(w->cx, s.n ? s.p : NULL, s.n); }

/**
 * Make a base64url string of bytes.
 * @param w (Web*)
 * @param s (Str)
 * @return (JSValue)
 */
static JSValue text64(Web* w, Str s) {
    Buf b = {0};
    base64url_put(s, &b);
    const JSValue v = web_str(w, b.n ? buf_str(&b) : S(""));
    buf_free(&b);
    return v;
}

WEB_GET(Credential, id) { return text64(w->w, answer_of(w->self)->id); }

WEB_GET(Credential, type) { return web_str(w->w, S("public-key")); }

WEB_OP(Credential, isConditionalMediationAvailable) { return web_resolved(w->w, JS_FALSE); }

WEB_GET(PublicKeyCredential, rawId) { return bytes(w->w, answer_of(w->self)->id); }

WEB_GET(PublicKeyCredential, response) {
    const AuthnAnswer* r = answer_of(w->self);
    return share(
        w->w, r->object.n ? WI_AuthenticatorAttestationResponse : WI_AuthenticatorAssertionResponse,
        ((Cred*)w->self)->kept);
}

/**
 * Return how the authenticator is attached.
 * @param r (const AuthnAnswer*)
 * @return (Str)
 */
static Str attachment(const AuthnAnswer* r) {
    return r->here ? S("platform") : S("cross-platform");
}

WEB_GET(PublicKeyCredential, authenticatorAttachment) {
    return web_str(w->w, attachment(answer_of(w->self)));
}

WEB_GET(AuthenticatorResponse, clientDataJSON) { return bytes(w->w, answer_of(w->self)->client); }

WEB_GET(AuthenticatorAttestationResponse, attestationObject) {
    return bytes(w->w, answer_of(w->self)->object);
}

WEB_OP(AuthenticatorAttestationResponse, getAuthenticatorData) {
    return bytes(w->w, answer_of(w->self)->auth);
}

WEB_OP(AuthenticatorAttestationResponse, getPublicKey) {
    const Str key = answer_of(w->self)->spki;
    return key.n ? bytes(w->w, key) : JS_NULL;
}

WEB_OP(AuthenticatorAttestationResponse, getPublicKeyAlgorithm) {
    return js_int(answer_of(w->self)->alg);
}

static const struct {
    u8 via;
    const char* name;
} vias[] = {{VIA_BLE, "ble"}, {VIA_HYBRID, "hybrid"},   {VIA_INTERNAL, "internal"},
            {VIA_NFC, "nfc"}, {VIA_CARD, "smart-card"}, {VIA_USB, "usb"}};

/**
 * Make the list of the ways to an authenticator.
 * @param w (Web*)
 * @param via (u8)
 * @return (JSValue)
 */
static JSValue transports(Web* w, u8 via) {
    JSValue list = js_array(w->cx, NULL, 0);
    for (size_t i = 0; i < ARRAY_LEN(vias); i++)
        if (via & vias[i].via)
            js_array_push(w->cx, list, web_str(w, str_c(vias[i].name)));
    return list;
}

WEB_OP(AuthenticatorAttestationResponse, getTransports) {
    return transports(w->w, answer_of(w->self)->via);
}

WEB_GET(AuthenticatorAssertionResponse, authenticatorData) {
    return bytes(w->w, answer_of(w->self)->auth);
}

WEB_GET(AuthenticatorAssertionResponse, signature) { return bytes(w->w, answer_of(w->self)->sig); }

WEB_GET(AuthenticatorAssertionResponse, userHandle) {
    const Str user = answer_of(w->self)->user;
    return user.p ? bytes(w->w, user) : JS_NULL;
}

/**
 * Make the results of the extensions.
 * @param w (Web*)
 * @param r (const AuthnAnswer*)
 * @param put (JSValue (*)(Web*, Str)) how bytes are given
 * @return (JSValue)
 */
static JSValue extensions(Web* w, const AuthnAnswer* r, JSValue (*put)(Web*, Str)) {
    JSContext* cx     = w->cx;
    const bool create = r->object.n > 0;
    JSValue all       = js_object(cx);
    if (r->used_appid)
        js_set(cx, all, S("appid"), JS_TRUE);
    if (create && r->asked_props) {
        JSValue props = js_object(cx);
        if (r->resident >= 0)
            js_set(cx, props, S("rk"), js_bool(r->resident));
        js_set(cx, all, S("credProps"), props);
    }
    if (r->asked_prf) {
        JSValue prf = js_object(cx);
        if (create)
            js_set(cx, prf, S("enabled"), js_bool(r->prf_on));
        if (r->prf_first.n) {
            JSValue got = js_object(cx);
            js_set(cx, got, S("first"), put(w, r->prf_first));
            if (r->prf_second.n)
                js_set(cx, got, S("second"), put(w, r->prf_second));
            js_set(cx, prf, S("results"), got);
        }
        js_set(cx, all, S("prf"), prf);
    }
    if (r->asked_blob) {
        JSValue blob = js_object(cx);
        if (create)
            js_set(cx, blob, S("supported"), js_bool(r->blob_can));
        if (r->blob_has)
            js_set(cx, blob, S("blob"), put(w, r->blob));
        if (r->asked_blob == BLOB_WRITE)
            js_set(cx, blob, S("written"), js_bool(r->blob_wrote));
        js_set(cx, all, S("largeBlob"), blob);
    }
    return all;
}

WEB_OP(PublicKeyCredential, getClientExtensionResults) {
    return extensions(w->w, answer_of(w->self), bytes);
}

WEB_OP(PublicKeyCredential, toJSON) {
    JSContext* cx        = w->cx;
    const AuthnAnswer* r = answer_of(w->self);
    JSValue all = js_object(cx), in = js_object(cx);
    js_set(cx, all, S("id"), text64(w->w, r->id));
    js_set(cx, all, S("rawId"), text64(w->w, r->id));
    js_set(cx, in, S("clientDataJSON"), text64(w->w, r->client));
    js_set(cx, in, S("authenticatorData"), text64(w->w, r->auth));
    if (r->object.n) {
        js_set(cx, in, S("transports"), transports(w->w, r->via));
        if (r->spki.n)
            js_set(cx, in, S("publicKey"), text64(w->w, r->spki));
        js_set(cx, in, S("publicKeyAlgorithm"), js_int(r->alg));
        js_set(cx, in, S("attestationObject"), text64(w->w, r->object));
    } else {
        js_set(cx, in, S("signature"), text64(w->w, r->sig));
        if (r->user.p)
            js_set(cx, in, S("userHandle"), text64(w->w, r->user));
    }
    js_set(cx, all, S("response"), in);
    js_set(cx, all, S("authenticatorAttachment"), web_str(w->w, attachment(r)));
    js_set(cx, all, S("clientExtensionResults"), extensions(w->w, r, text64));
    js_set(cx, all, S("type"), web_str(w->w, S("public-key")));
    return all;
}

/**
 * Copy the bytes of a BufferSource into a request.
 * @param a (AuthnAsk*)
 * @param v (const WVal*)
 * @return (Str) p is NULL when there is none
 */
static Str source(AuthnAsk* a, const WVal* v) {
    u8* p;
    size_t n;
    if (!v->has)
        return (Str){0};
    if (!js_buffer_bytes(v->v, &p, &n, NULL, NULL))
        n = 0;
    return arena_str(&a->mem, n ? str_n((char*)p, n) : S(""));
}

/**
 * Read a list of credentials; those of a kind that nobody knows are left out.
 * @param a (AuthnAsk*)
 * @param list (const WVal*) sequence of PublicKeyCredentialDescriptor
 * @return (void)
 */
static void read_ids(AuthnAsk* a, const WVal* list) {
    for (u32 i = 0; i < list->seq.n; i++) {
        const WVal* d = list->seq.v[i].dict;
        if (!str_eq(DM(d, PublicKeyCredentialDescriptor, type)->s, S("public-key")))
            continue;
        AuthnId one     = {source(a, DM(d, PublicKeyCredentialDescriptor, id)), 0};
        const WVal* how = DM(d, PublicKeyCredentialDescriptor, transports);
        for (u32 k = 0; how->has && k < how->seq.n; k++)
            for (size_t n = 0; n < ARRAY_LEN(vias); n++)
                if (str_eq(how->seq.v[k].s, str_c(vias[n].name)))
                    one.via |= vias[n].via;
        vec_push(&a->ids, one);
    }
}

/**
 * Read a wish; words that nobody knows count as if nothing was said.
 * @param v (const WVal*)
 * @param unsaid (AuthnWish)
 * @return (AuthnWish)
 */
static AuthnWish wish(const WVal* v, AuthnWish unsaid) {
    if (!v->has)
        return unsaid;
    return str_eq(v->s, S("required"))      ? WISH_MUST
           : str_eq(v->s, S("preferred"))   ? WISH_MAYBE
           : str_eq(v->s, S("discouraged")) ? WISH_NONE
                                            : unsaid;
}

/**
 * Tell whether an AppID of U2F may be used by a page: it is of the same site, over https.
 * @param w (Web*)
 * @param id (Str)
 * @return (bool)
 */
static bool appid_ok(Web* w, Str id) {
    Url here, u;
    if (!url_parse(page_origin(w->page), NULL, &here))
        return false;
    bool ok = url_parse(id, NULL, &u);
    if (ok) {
        ok = str_eq(u.scheme, S("https")) && url_same_site(&here, &u);
        url_free(&u);
    }
    url_free(&here);
    return ok;
}

/**
 * Read the inputs of prf for one credential or all.
 * @param a (AuthnAsk*)
 * @param d (const WVal*) AuthenticationExtensionsPRFValues
 * @param id (Str)
 * @return (void)
 */
static void read_salts(AuthnAsk* a, const WVal* d, Str id) {
    const WVal* second = DM(d, AuthenticationExtensionsPRFValues, second);
    vec_push(&a->salts, (AuthnSalts){id, source(a, DM(d, AuthenticationExtensionsPRFValues, first)),
                                     source(a, second), second->has});
}

/**
 * Read the prf extension.
 * @param w (WCall*)
 * @param a (AuthnAsk*) with its list of credentials
 * @param d (const WVal*)
 * @return (bool) false: an exception is pending
 */
static bool read_prf(WCall* w, AuthnAsk* a, const WVal* d) {
    const WVal *all = DM(d, AuthenticationExtensionsPRFInputs, eval),
               *by  = DM(d, AuthenticationExtensionsPRFInputs, evalByCredential);
    a->prf          = true;
    if (all->has)
        read_salts(a, all->dict, S(""));
    if (!by->has || (!by->seq.n && !a->create))
        return true;
    if (a->create || !a->ids.n) {
        web_fail(w, "NotSupportedError", "evalByCredential needs a list of allowed credentials.");
        return false;
    }
    for (u32 i = 0; i < by->seq.n; i++) {
        Buf id     = {0};
        bool there = base64url_get(by->seq.v[2 * i].s, &id) && id.n;
        size_t k   = 0;
        while (there && k < a->ids.n && !str_eq(a->ids.p[k].id, buf_str(&id)))
            k++;
        there &= k < a->ids.n;
        buf_free(&id);
        if (!there) {
            web_fail(w, "SyntaxError", "evalByCredential names a credential that is not allowed.");
            return false;
        }
        read_salts(a, by->seq.v[2 * i + 1].dict, a->ids.p[k].id);
    }
    return true;
}

/**
 * Read the largeBlob extension.
 * @param w (WCall*)
 * @param a (AuthnAsk*)
 * @param d (const WVal*)
 * @return (bool) false: an exception is pending
 */
static bool read_blob(WCall* w, AuthnAsk* a, const WVal* d) {
    const WVal *support = DM(d, AuthenticationExtensionsLargeBlobInputs, support),
               *get     = DM(d, AuthenticationExtensionsLargeBlobInputs, read),
               *put     = DM(d, AuthenticationExtensionsLargeBlobInputs, write);
    a->large            = true;
    a->blob_support     = wish(support, WISH_MAYBE);
    a->blob_read        = get->has && get->b;
    a->blob_write       = put->has;
    a->blob             = source(a, put);
    if (a->create
            ? get->has || put->has
            : support->has || (a->blob_read && a->blob_write) || (a->blob_write && a->ids.n != 1)) {
        web_fail(w, "NotSupportedError", "These inputs of largeBlob do not go together.");
        return false;
    }
    return true;
}

/**
 * Read extensions that the interface definitions do not have, as they come from CTAP.
 * @param w (WCall*)
 * @param a (AuthnAsk*)
 * @param in (JSValue) the object of the page
 * @return (bool) false: an exception is pending
 */
static bool read_ctap(WCall* w, AuthnAsk* a, JSValue in) {
    static const char* const levels[] = {"", "userVerificationOptional",
                                         "userVerificationOptionalWithCredentialIDList",
                                         "userVerificationRequired"};
    if (!a->create || !js_is_object(in))
        return true;
    const JSValue level = js_get(w->cx, in, S("credentialProtectionPolicy"));
    const JSValue must  = js_get(w->cx, in, S("enforceCredentialProtectionPolicy"));
    const JSValue pin   = js_get(w->cx, in, S("minPinLength"));
    if (js_is_exception(level) || js_is_exception(must) || js_is_exception(pin))
        return false;
    a->min_pin      = pin == JS_TRUE;
    a->protect_must = must == JS_TRUE;
    if (js_is_undefined(level))
        return true;
    const Str s = js_to_str(w->cx, level, &w->ar);
    if (!s.p)
        return false;
    for (u8 i = 1; i < ARRAY_LEN(levels); i++)
        if (str_eq(s, str_c(levels[i])))
            a->protect = i;
    if (!a->protect)
        web_type_error(w, "unknown credentialProtectionPolicy");
    return a->protect != 0;
}

/**
 * Read all extensions.
 * @param w (WCall*)
 * @param a (AuthnAsk*) with its list of credentials
 * @param v (const WVal*)
 * @return (bool) false: an exception is pending
 */
static bool read_extensions(WCall* w, AuthnAsk* a, const WVal* v) {
    if (!v->has || !v->dict)
        return true;
    const WVal *d = v->dict, *app = DM(d, AuthenticationExtensionsClientInputs, appid),
               *not   = DM(d, AuthenticationExtensionsClientInputs, appidExclude),
               *props = DM(d, AuthenticationExtensionsClientInputs, credProps),
               *prf   = DM(d, AuthenticationExtensionsClientInputs, prf),
               *blob  = DM(d, AuthenticationExtensionsClientInputs, largeBlob);
    const WVal *mine = a->create ? not : app, *other = a->create ? app : not;
    if (other->has || (props->has && !a->create)) {
        web_fail(w, "NotSupportedError", "An extension is of no use for this request.");
        return false;
    }
    if (mine->has) {
        const Str id = mine->s.n ? mine->s : page_origin(w->w->page);
        if (!appid_ok(w->w, id)) {
            web_fail(w, "SecurityError", "The AppID belongs to another site.");
            return false;
        }
        a->appid = arena_str(&a->mem, id);
    }
    a->cred_props = props->has && props->b;
    return (!prf->has || read_prf(w, a, prf->dict)) &&
           (!blob->has || read_blob(w, a, blob->dict)) && read_ctap(w, a, v->v);
}

/**
 * Do what create() and get() begin with.
 * @param w (WCall*)
 * @param signal (const WVal*)
 * @return (bool) false: an exception is pending
 */
static bool begin(WCall* w, const WVal* signal) {
    if (!w->w->page || !web_active(w->w)) {
        web_fail(w, "InvalidStateError", "The document is not active.");
        return false;
    }
    if (signal->has && signal->p && web_signal_aborted(signal->p)) {
        js_throw(w->cx, web_signal_reason(signal->p));
        return false;
    }
    return true;
}

/**
 * Hand a request to the browser, and return the promise of its answer.
 * @param w (WCall*)
 * @param a (AuthnAsk*) used up
 * @param signal (const WVal*)
 * @return (JSValue)
 */
static JSValue ask(WCall* w, AuthnAsk* a, const WVal* signal) {
    u32 token = 0;
    if (!begin(w, signal)) {
        authn_ask_free(a);
        return JS_EXCEPTION;
    }
    const AuthnResult r = page_authn_ask(w->w->page, a, &token);
    authn_ask_free(a);
    JSValue promise = js_promise_new(w->cx);
    if (r != AUTHN_OK) {
        js_reject(w->cx, promise, failure(w->w, r));
        return promise;
    }
    Wait* q  = xcalloc(1, sizeof *q);
    q->token = token;
    q->w     = w->w;
    vec_push(&waits, q);
    q->promise = js_root(js_runtime(w->cx), promise);
    if (signal->has && signal->p) {
        q->signal   = js_root(js_runtime(w->cx), signal->v);
        q->abort_id = web_signal_add(signal->p, aborted, (void*)(uintptr_t)token, JS_UNDEFINED);
    }
    return promise;
}

/**
 * Read the kinds of keys that a page takes.
 * @param w (WCall*)
 * @param a (AuthnAsk*)
 * @param list (const WVal*) sequence of PublicKeyCredentialParameters
 * @return (bool) false: an exception is pending
 */
static bool read_algs(WCall* w, AuthnAsk* a, const WVal* list) {
    enum { ES256 = -7, RS256 = -257 };

    for (u32 i = 0; i < list->seq.n && a->nalgs < AUTHN_ALGS; i++) {
        const WVal* d = list->seq.v[i].dict;
        if (str_eq(DM(d, PublicKeyCredentialParameters, type)->s, S("public-key")))
            a->algs[a->nalgs++] = DM(d, PublicKeyCredentialParameters, alg)->i;
    }
    if (!list->seq.n) {
        a->algs[a->nalgs++] = ES256;
        a->algs[a->nalgs++] = RS256;
    }
    if (!a->nalgs)
        web_fail(w, "NotSupportedError", "None of the kinds of credentials is known.");
    return a->nalgs > 0;
}

/**
 * Tell whether the first hint that is known is for a security key.
 * @param v (const WVal*)
 * @return (bool)
 */
static bool hints_key(const WVal* v) {
    for (u32 i = 0; v->has && i < v->seq.n; i++)
        if (str_eq(v->seq.v[i].s, S("security-key")) || str_eq(v->seq.v[i].s, S("hybrid")) ||
            str_eq(v->seq.v[i].s, S("client-device")))
            return str_eq(v->seq.v[i].s, S("security-key"));
    return false;
}

/**
 * Read what the authenticator has to be like.
 * @param a (AuthnAsk*)
 * @param v (const WVal*)
 * @return (void)
 */
static void read_selection(AuthnAsk* a, const WVal* v) {
    a->verify = WISH_MAYBE;
    if (!v->has)
        return;
    const WVal *d = v->dict, *at = DM(d, AuthenticatorSelectionCriteria, authenticatorAttachment);
    a->attach = !at->has                             ? ATTACH_ANY
                : str_eq(at->s, S("platform"))       ? ATTACH_HERE
                : str_eq(at->s, S("cross-platform")) ? ATTACH_KEY
                                                     : ATTACH_ANY;
    a->resident =
        wish(DM(d, AuthenticatorSelectionCriteria, residentKey),
             DM(d, AuthenticatorSelectionCriteria, requireResidentKey)->b ? WISH_MUST : WISH_NONE);
    a->verify = wish(DM(d, AuthenticatorSelectionCriteria, userVerification), WISH_MAYBE);
}

/**
 * Read the options of create().
 * @param w (WCall*)
 * @param a (AuthnAsk*)
 * @param d (const WVal*) PublicKeyCredentialCreationOptions
 * @return (bool) false: an exception is pending
 */
static bool read_create(WCall* w, AuthnAsk* a, const WVal* d) {
    const WVal* user = DM(d, PublicKeyCredentialCreationOptions, user)->dict;
    const WVal* rp   = DM(d, PublicKeyCredentialCreationOptions, rp)->dict;
    const WVal* id   = DM(rp, PublicKeyCredentialRpEntity, id);
    const WVal* time = DM(d, PublicKeyCredentialCreationOptions, timeout);
    a->create        = true;
    a->user          = source(a, DM(user, PublicKeyCredentialUserEntity, id));
    if (!a->user.n || a->user.n > 64) {
        web_type_error(w, "user.id must be between 1 and 64 bytes long");
        return false;
    }
    a->user_name  = arena_str(&a->mem, DM(user, PublicKeyCredentialUserEntity, name)->s);
    a->user_shown = arena_str(&a->mem, DM(user, PublicKeyCredentialUserEntity, displayName)->s);
    a->rp_name    = arena_str(&a->mem, DM(rp, PublicKeyCredentialRpEntity, name)->s);
    if (id->has)
        a->rp = arena_str(&a->mem, id->s);
    a->challenge = source(a, DM(d, PublicKeyCredentialCreationOptions, challenge));
    a->timeout   = time->has ? MAX((f64)time->u, 1) : 0;
    const Str at = DM(d, PublicKeyCredentialCreationOptions, attestation)->s;
    a->attest    = str_eq(at, S("direct")) || str_eq(at, S("enterprise"));
    a->hint_key  = hints_key(DM(d, PublicKeyCredentialCreationOptions, hints));
    read_selection(a, DM(d, PublicKeyCredentialCreationOptions, authenticatorSelection));
    read_ids(a, DM(d, PublicKeyCredentialCreationOptions, excludeCredentials));
    return read_algs(w, a, DM(d, PublicKeyCredentialCreationOptions, pubKeyCredParams)) &&
           read_extensions(w, a, DM(d, PublicKeyCredentialCreationOptions, extensions));
}

WEB_GET(Navigator, credentials) {
    return SELF(web_obj_new(w->w, WI_CredentialsContainer, sizeof(WebObj)));
}

WEB_OP(CredentialsContainer, create) {
    const WVal *o = w->a[0].dict, *key = DM(o, CredentialCreationOptions, publicKey),
               *signal = DM(o, CredentialCreationOptions, signal);
    if (!begin(w, signal))
        return JS_EXCEPTION;
    if (!key->has || DM(o, CredentialCreationOptions, password)->has ||
        DM(o, CredentialCreationOptions, federated)->has ||
        DM(o, CredentialCreationOptions, mediation)->e ==
            WE_CredentialMediationRequirement_conditional)
        return web_fail(w, "NotSupportedError", "Only publicKey credentials can be created.");
    AuthnAsk a = {0};
    if (read_create(w, &a, key->dict))
        return ask(w, &a, signal);
    authn_ask_free(&a);
    return JS_EXCEPTION;
}

WEB_OP(CredentialsContainer, get) {
    const WVal *o = w->a[0].dict, *key = DM(o, CredentialRequestOptions, publicKey),
               *signal = DM(o, CredentialRequestOptions, signal);
    const i32 how      = DM(o, CredentialRequestOptions, mediation)->e;
    if (!begin(w, signal))
        return JS_EXCEPTION;
    const bool pass = DM(o, CredentialRequestOptions, password)->b;
    if (DM(o, CredentialRequestOptions, federated)->has || pass == key->has)
        return web_fail(w, "NotSupportedError", "Only publicKey credentials can be asked for.");
    const WVal* mode = DM(o, CredentialRequestOptions, uiMode);
    const bool now   = mode->has && str_eq(mode->s, S("immediate"));
    if (now && how == WE_CredentialMediationRequirement_conditional)
        return web_fail(w, "NotSupportedError", "It cannot be both immediate and conditional.");
    if (now && key->has &&
        DM(key->dict, PublicKeyCredentialRequestOptions, allowCredentials)->seq.n)
        return web_fail(w, "NotAllowedError", "An immediate request may not name credentials.");
    if (pass || how == WE_CredentialMediationRequirement_silent)
        return web_resolved(w->w, JS_NULL);
    const WVal *d = key->dict, *rp = DM(d, PublicKeyCredentialRequestOptions, rpId),
               *time = DM(d, PublicKeyCredentialRequestOptions, timeout);
    AuthnAsk a       = {.conditional = how == WE_CredentialMediationRequirement_conditional};
    if (rp->has)
        a.rp = arena_str(&a.mem, rp->s);
    a.challenge = source(&a, DM(d, PublicKeyCredentialRequestOptions, challenge));
    a.timeout   = time->has ? MAX((f64)time->u, 1) : 0;
    a.verify    = wish(DM(d, PublicKeyCredentialRequestOptions, userVerification), WISH_MAYBE);
    a.hint_key  = hints_key(DM(d, PublicKeyCredentialRequestOptions, hints));
    const WVal* allow = DM(d, PublicKeyCredentialRequestOptions, allowCredentials);
    read_ids(&a, allow);
    if (allow->seq.n && !a.ids.n) {
        authn_ask_free(&a);
        return web_fail(w, "NotAllowedError", "None of the kinds of credentials is known.");
    }
    if (read_extensions(w, &a, DM(d, PublicKeyCredentialRequestOptions, extensions)))
        return ask(w, &a, signal);
    authn_ask_free(&a);
    return JS_EXCEPTION;
}

WEB_OP(CredentialsContainer, store) {
    return web_fail(w, "NotSupportedError", "Credentials of this type cannot be stored.");
}

WEB_OP(CredentialsContainer, preventSilentAccess) {
    if (!w->w->page || !web_active(w->w))
        return web_fail(w, "InvalidStateError", "The document is not active.");
    return web_resolved(w->w, JS_UNDEFINED);
}

WEB_OP(PublicKeyCredential, isConditionalMediationAvailable) { return web_resolved(w->w, JS_TRUE); }

WEB_OP(PublicKeyCredential, isUserVerifyingPlatformAuthenticatorAvailable) {
    return web_resolved(w->w, js_bool(!authn_keys_only));
}

WEB_OP(PublicKeyCredential, getClientCapabilities) {
    static const struct {
        const char* name;
        bool can;
    } all[] = {{"conditionalCreate", false},
               {"conditionalGet", true},
               {"extension:appid", true},
               {"extension:appidExclude", true},
               {"extension:credProps", true},
               {"extension:credentialProtectionPolicy", true},
               {"extension:enforceCredentialProtectionPolicy", true},
               {"extension:largeBlob", true},
               {"extension:minPinLength", true},
               {"extension:prf", true},
               {"hybridTransport", false},
               {"passkeyPlatformAuthenticator", true},
               {"relatedOrigins", false},
               {"signalAllAcceptedCredentials", true},
               {"signalCurrentUserDetails", true},
               {"signalUnknownCredential", true},
               {"userVerifyingPlatformAuthenticator", true}};

    JSValue o = js_object(w->cx);
    for (size_t i = 0; i < ARRAY_LEN(all); i++)
        js_set(w->cx, o, str_c(all[i].name), js_bool(all[i].can));
    return web_resolved(w->w, o);
}

/**
 * Decode base64url into the memory of a call.
 * @param w (WCall*)
 * @param text (Str)
 * @param out (Str*)
 * @return (bool) false: a TypeError is pending
 */
static bool decoded(WCall* w, Str text, Str* out) {
    Buf b         = {0};
    const bool ok = base64url_get(text, &b);
    *out          = arena_str(&w->ar, b.n ? buf_str(&b) : S(""));
    buf_free(&b);
    if (!ok)
        web_type_error(w, "a value is not base64url");
    return ok;
}

/**
 * Pass a signal on.
 * @param w (WCall*)
 * @param s (const AuthnSignal*)
 * @return (JSValue)
 */
static JSValue signal_out(WCall* w, const AuthnSignal* s) {
    if (!w->w->page || !web_active(w->w))
        return web_fail(w, "InvalidStateError", "The document is not active.");
    const AuthnResult r = page_authn_signal(w->w->page, s);
    if (r != AUTHN_OK)
        return web_fail(w, "SecurityError", "The relying party ID is not one of this page.");
    return web_resolved(w->w, JS_UNDEFINED);
}

WEB_OP(PublicKeyCredential, signalUnknownCredential) {
    const WVal* d = w->a[0].dict;
    Str id;
    if (!decoded(w, DM(d, UnknownCredentialOptions, credentialId)->s, &id))
        return JS_EXCEPTION;
    return signal_out(w, &(AuthnSignal){.kind = SIGNAL_UNKNOWN,
                                        .rp   = DM(d, UnknownCredentialOptions, rpId)->s,
                                        .ids  = &id,
                                        .n    = 1});
}

WEB_OP(PublicKeyCredential, signalAllAcceptedCredentials) {
    const WVal *d = w->a[0].dict,
               *l = DM(d, AllAcceptedCredentialsOptions, allAcceptedCredentialIds);
    AuthnSignal s = {.kind = SIGNAL_ACCEPTED,
                     .rp   = DM(d, AllAcceptedCredentialsOptions, rpId)->s,
                     .n    = l->seq.n};
    Str* ids      = arena_array(&w->ar, Str, l->seq.n + 1);
    s.ids         = ids;
    if (!decoded(w, DM(d, AllAcceptedCredentialsOptions, userId)->s, &s.user))
        return JS_EXCEPTION;
    for (u32 i = 0; i < l->seq.n; i++)
        if (!decoded(w, l->seq.v[i].s, &ids[i]))
            return JS_EXCEPTION;
    return signal_out(w, &s);
}

WEB_OP(PublicKeyCredential, signalCurrentUserDetails) {
    const WVal* d = w->a[0].dict;
    AuthnSignal s = {.kind  = SIGNAL_DETAILS,
                     .rp    = DM(d, CurrentUserDetailsOptions, rpId)->s,
                     .name  = DM(d, CurrentUserDetailsOptions, name)->s,
                     .shown = DM(d, CurrentUserDetailsOptions, displayName)->s};
    if (!decoded(w, DM(d, CurrentUserDetailsOptions, userId)->s, &s.user))
        return JS_EXCEPTION;
    return signal_out(w, &s);
}
