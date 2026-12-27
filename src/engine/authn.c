#include "authn.h"
#include "internal.h"

#define ACTED_MS 5000

/**
 * Tell whether an allow attribute lets a frame of another origin use a feature.
 * @param allow (Str)
 * @param name (Str) of the feature
 * @param origin (Str) of the document in the frame
 * @return (bool)
 */
static bool allows(Str allow, Str name, Str origin) {
    while (allow.n) {
        const ptrdiff_t end = str_find_ch(allow, ';');
        const Str one       = str_trim(end < 0 ? allow : str_sub(allow, 0, (size_t)end));
        allow               = end < 0 ? S("") : str_sub(allow, (size_t)end + 1, allow.n);
        if (!str_starts(one, name) || (one.n > name.n && !ch_ws(one.p[name.n])))
            continue;
        const Str to = str_trim(str_sub(one, name.n, one.n));
        return !to.n || str_find_ch(to, '*') >= 0 || str_find(to, S("'src'")) >= 0 ||
               str_find(to, origin) >= 0;
    }
    return false;
}

/**
 * Tell whether the frames around a page let it use passkeys: those of its own origin do, others
 * must say so in the allow attribute.
 * @param p (Page*)
 * @param create (bool)
 * @param foreign (bool*) set when some page above it has another origin
 * @return (bool)
 */
static bool permitted(Page* p, bool create, bool* foreign) {
    const Str name = create ? S("publickey-credentials-create") : S("publickey-credentials-get");
    bool ok        = true;
    for (Page* q = p; q->parent; q = q->parent) {
        *foreign |= !page_same_origin(p, q->parent);
        const Element* f = page_frame_element(q);
        if (!page_same_origin(q, q->parent))
            ok &= f && allows(el_get(f, ATOM("allow")), name, page_origin(q));
    }
    return ok;
}

/**
 * Tell whether a page may ask at all, and note where it is.
 * @param p (Page*)
 * @param a (AuthnAsk*)
 * @return (AuthnResult)
 */
static AuthnResult admit(Page* p, AuthnAsk* a) {
    Page* top = top_of(p);
    if (top->dead || !p->v || p->v->in_unload || !permitted(p, a->create, &a->foreign))
        return AUTHN_DENIED;
    a->origin        = arena_str(&a->mem, page_origin(p));
    a->top           = arena_str(&a->mem, page_origin(top));
    const f64 active = page_last_activation(p);
    a->acted         = active > 0 && now_ms() - active < ACTED_MS;
    if (a->create && a->foreign) {
        if (!a->acted)
            return AUTHN_DENIED;
        page_consume_activation(p);
    }
    if (page_sandboxed_origin(p) || str_eq(a->origin, S("null")))
        return AUTHN_DENIED;
    return authn_rp_ok(a->origin, a->rp) ? AUTHN_OK : AUTHN_INSECURE;
}

/**
 * Return a number for a request that no other one has.
 * @return (u32)
 */
u32 page_authn_token(void) {
    static u32 last;
    return ++last ? last : ++last;
}

/**
 * Hand a request over to the host.
 * @param p (Page*)
 * @param a (AuthnAsk*) emptied when that worked
 * @param token (u32*) stands for it from now on
 * @return (AuthnResult) why not
 */
AuthnResult page_authn_ask(Page* p, AuthnAsk* a, u32* token) {
    if (!a->rp.p) {
        Url u;
        if (url_parse(page_origin(p), NULL, &u)) {
            a->rp = arena_str(&a->mem, u.host);
            url_free(&u);
        }
    }
    const AuthnResult ok = admit(p, a);
    Page* top            = root_of(p);
    if (ok != AUTHN_OK)
        return ok;
    if (!top->h.authn)
        return AUTHN_DENIED;
    *token = a->token = page_authn_token();
    if (!top->h.authn(top->h.ud, a))
        return AUTHN_DENIED;
    *a = (AuthnAsk){0};
    return AUTHN_OK;
}

/**
 * Tell the host that a page has given up.
 * @param p (Page*)
 * @param token (u32)
 * @return (void)
 */
void page_authn_cancel(Page* p, u32 token) {
    Page* top = root_of(p);
    if (top->h.authn_cancel)
        top->h.authn_cancel(top->h.ud, token);
}

/**
 * Pass on what a page says about the passkeys it knows.
 * @param p (Page*)
 * @param s (const AuthnSignal*)
 * @return (AuthnResult)
 */
AuthnResult page_authn_signal(Page* p, const AuthnSignal* s) {
    Page* top = root_of(p);
    if (!authn_rp_ok(page_origin(p), s->rp))
        return AUTHN_INSECURE;
    if (top->h.authn_signal && !top->dead)
        top->h.authn_signal(top->h.ud, s);
    return AUTHN_OK;
}
