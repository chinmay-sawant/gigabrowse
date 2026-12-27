#include "authn.h"
#include "far.h"
#include "pack.h"

enum { IDS_MOST = 1000, WAITS_MOST = 100, USER_MOST = 64 };

/**
 * Write or read what a page asks.
 * @param p (Pack*)
 * @param a (AuthnAsk*)
 * @return (void)
 */
static void pack_ask(Pack* p, AuthnAsk* a) {
    PACK_NUM(p, a->token, UINT32_MAX);
    PACK_FLAG(p, a->create);
    PACK_FLAG(p, a->conditional);
    PACK_FLAG(p, a->foreign);
    pack_text(p, &a->origin);
    pack_text(p, &a->rp);
    pack_text(p, &a->rp_name);
    pack_bytes(p, &a->challenge);
    pack_bytes(p, &a->user);
    pack_text(p, &a->user_name);
    pack_text(p, &a->user_shown);
    PACK_NUM(p, a->nalgs, AUTHN_ALGS);
    pack_raw(p, a->algs, sizeof a->algs);
    const u32 ids = pack_u32(p, (u32)a->ids.n, IDS_MOST);
    for (u32 i = 0; i < ids && !p->bad; i++) {
        if (!p->out)
            vec_push(&a->ids, (AuthnId){0});
        pack_bytes(p, &a->ids.p[i].id);
        PACK_NUM(p, a->ids.p[i].via, 255);
    }
    PACK_NUM(p, a->attach, ATTACH_KEY);
    PACK_NUM(p, a->resident, WISH_MUST);
    PACK_NUM(p, a->verify, WISH_MUST);
    PACK_FLAG(p, a->attest);
    PACK_FLAG(p, a->hint_key);
    pack_raw(p, &a->timeout, sizeof a->timeout);
    pack_text(p, &a->appid);
    PACK_FLAG(p, a->cred_props);
    PACK_FLAG(p, a->min_pin);
    PACK_FLAG(p, a->prf);
    PACK_FLAG(p, a->large);
    PACK_NUM(p, a->blob_support, WISH_MUST);
    PACK_NUM(p, a->protect, 3);
    PACK_FLAG(p, a->protect_must);
    const u32 salts = pack_u32(p, (u32)a->salts.n, IDS_MOST);
    for (u32 i = 0; i < salts && !p->bad; i++) {
        if (!p->out)
            vec_push(&a->salts, (AuthnSalts){0});
        AuthnSalts* s = &a->salts.p[i];
        pack_bytes(p, &s->id);
        pack_bytes(p, &s->first);
        pack_bytes(p, &s->second);
        PACK_FLAG(p, s->two);
    }
    PACK_FLAG(p, a->blob_read);
    PACK_FLAG(p, a->blob_write);
    pack_bytes(p, &a->blob);
}

/**
 * Write or read what a page is told.
 * @param p (Pack*)
 * @param r (AuthnAnswer*)
 * @return (void)
 */
static void pack_answer(Pack* p, AuthnAnswer* r) {
    Str* const strings[] = {&r->id,  &r->client, &r->auth,      &r->object,     &r->spki,
                            &r->sig, &r->user,   &r->prf_first, &r->prf_second, &r->blob};
    PACK_NUM(p, r->result, AUTHN_UNSUPPORTED);
    for (size_t i = 0; i < ARRAY_LEN(strings); i++)
        pack_bytes(p, strings[i]);
    pack_raw(p, &r->alg, sizeof r->alg);
    PACK_NUM(p, r->via, 255);
    PACK_FLAG(p, r->here);
    PACK_FLAG(p, r->asked_prf);
    PACK_FLAG(p, r->asked_props);
    PACK_NUM(p, r->asked_blob, BLOB_WRITE);
    PACK_FLAG(p, r->used_appid);
    r->resident = (i8)((i32)pack_u32(p, (u32)(r->resident + 1), 2) - 1);
    PACK_FLAG(p, r->prf_on);
    PACK_FLAG(p, r->blob_can);
    PACK_FLAG(p, r->blob_has);
    PACK_FLAG(p, r->blob_wrote);
}

/**
 * PageHost.authn in a renderer.
 * @param ud (void*) FarView
 * @param a (AuthnAsk*) emptied when the browser asks the user
 * @return (bool)
 */
bool far_authn(void* ud, AuthnAsk* a) {
    Buf b = {0};
    pack_ask(&(Pack){.out = &b}, a);
    const bool asked = far_child_ask(ud, (FmAsk){.what = FAR_AUTHN, .b = buf_str(&b)}, NULL);
    buf_free(&b);
    if (asked)
        authn_ask_free(a);
    return asked;
}

/**
 * PageHost.authn_cancel in a renderer.
 * @param ud (void*) FarView
 * @param token (u32)
 * @return (void)
 */
void far_authn_cancel(void* ud, u32 token) {
    far_child_tell(ud, FAR_AUTHN_OVER, token, S(""), S(""));
}

/**
 * PageHost.authn_signal in a renderer.
 * @param ud (void*) FarView
 * @param s (const AuthnSignal*)
 * @return (void)
 */
void far_authn_signal(void* ud, const AuthnSignal* s) {
    Buf b         = {0};
    Pack p        = {.out = &b};
    AuthnSignal o = *s;
    pack_u32(&p, o.kind, SIGNAL_DETAILS);
    pack_text(&p, &o.rp);
    pack_bytes(&p, &o.user);
    pack_text(&p, &o.name);
    pack_text(&p, &o.shown);
    pack_u32(&p, (u32)MIN(o.n, (size_t)IDS_MOST), IDS_MOST);
    for (size_t i = 0; i < MIN(o.n, (size_t)IDS_MOST); i++)
        pack_bytes(&p, &(Str){o.ids[i].p, o.ids[i].n});
    far_child_tell(ud, FAR_AUTHN_SIGNAL, 0, S(""), buf_str(&b));
    buf_free(&b);
}

/**
 * Pass an answer of the browser on to the page that waits for it.
 * @param token (u32)
 * @param bytes (Str)
 * @return (void)
 */
void far_authn_answered(u32 token, Str bytes) {
    AuthnAnswer r = {0};
    Pack p        = {.in = bytes, .mem = &r.mem};
    pack_answer(&p, &r);
    if (p.bad)
        r.result = AUTHN_DENIED;
    page_authn_answer(token, &r);
    authn_answer_free(&r);
}

/**
 * Find who the user is asked for.
 * @param f (const Far*)
 * @param token (u32) of the host, or of the renderer
 * @param there (bool) of the renderer
 * @return (int) -1: nobody
 */
static int waiting(const Far* f, u32 token, bool there) {
    for (size_t i = 0; i < f->authn.n; i++)
        if ((there ? f->authn.p[i].there : f->authn.p[i].here) == token)
            return (int)i;
    return -1;
}

/**
 * Hold a request against what the browser knows, as admit of authn.c does in its own process, and
 * fill in what only the browser can know.
 * @param f (Far*)
 * @param a (AuthnAsk*)
 * @return (bool)
 */
static bool admit(Far* f, AuthnAsk* a) {
    const Str top = page_origin(page_top(f->p));
    if (f->p->parent && !page_feature(f->p, a->create ? S("publickey-credentials-create")
                                                      : S("publickey-credentials-get")))
        return false;
    if (!str_starts(a->origin, S("http")) || !far_speaks_for(f->pr, a->origin) ||
        !authn_rp_ok(a->origin, a->rp) || f->authn.n >= WAITS_MOST || !isfinite(a->timeout) ||
        a->user.n > USER_MOST)
        return false;
    a->top     = arena_str(&a->mem, top);
    a->acted   = far_acted(f);
    a->foreign = a->foreign || !str_eq(a->origin, top);
    if (a->create && a->foreign && !a->acted)
        return false;
    if (a->create && a->foreign)
        f->acted = 0;
    return true;
}

/**
 * Ask the user for a passkey, for a page.
 * @param f (Far*)
 * @param bytes (Str)
 * @return (bool) false: nobody is asked
 */
bool far_authn_asked(Far* f, Str bytes) {
    PageHost* h = far_host(f);
    AuthnAsk a  = {0};
    Pack p      = {.in = bytes, .mem = &a.mem};
    pack_ask(&p, &a);
    if (p.bad || p.in.n || !h->authn || !admit(f, &a)) {
        authn_ask_free(&a);
        return false;
    }
    const u32 there = a.token, here = page_authn_token();
    a.token = here;
    if (!h->authn(h->ud, &a)) {
        authn_ask_free(&a);
        return false;
    }
    vec_push(&f->authn, ((FarAuthn){.here = here, .there = there}));
    return true;
}

/**
 * Do what a page says about its requests and its passkeys.
 * @param f (Far*)
 * @param m (const FmAsk*)
 * @param bytes (Str)
 * @return (void)
 */
void far_authn_said(Far* f, const FmAsk* m, Str bytes) {
    PageHost* h = far_host(f);
    if (m->what == FAR_AUTHN_OVER) {
        const int at = waiting(f, m->n, true);
        if (at < 0)
            return;
        const u32 here = f->authn.p[at].here;
        vec_remove(&f->authn, (size_t)at);
        if (h->authn_cancel)
            h->authn_cancel(h->ud, here);
        return;
    }
    Arena mem     = {0};
    AuthnSignal s = {0};
    Pack p        = {.in = bytes, .mem = &mem};
    s.kind        = (AuthnSignalKind)pack_u32(&p, 0, SIGNAL_DETAILS);
    pack_text(&p, &s.rp);
    pack_bytes(&p, &s.user);
    pack_text(&p, &s.name);
    pack_text(&p, &s.shown);
    s.n      = pack_u32(&p, 0, IDS_MOST);
    Str* ids = arena_alloc(&mem, (s.n + 1) * sizeof *ids);
    for (size_t i = 0; i < s.n; i++)
        pack_bytes(&p, &ids[i]);
    s.ids = ids;
    if (!p.bad && h->authn_signal && authn_rp_ok(page_origin(f->p), s.rp))
        h->authn_signal(h->ud, &s);
    arena_free(&mem);
}

/**
 * Take back all requests of a page that is left.
 * @param f (Far*)
 * @return (void)
 */
void far_authn_end(Far* f) {
    while (f->authn.n) {
        const u32 here = vec_pop(&f->authn).here;
        if (far_host(f)->authn_cancel)
            far_host(f)->authn_cancel(far_host(f)->ud, here);
    }
    vec_free(&f->authn);
}

/**
 * Answer a request, wherever the page is.
 * @param page (Page*)
 * @param token (u32)
 * @param r (const AuthnAnswer*)
 * @return (void)
 */
void page_authn_done(Page* page, u32 token, const AuthnAnswer* r) {
    if (!page_is_far(page)) {
        page_authn_answer(token, r);
        return;
    }
    Far* f       = page->far;
    const int at = waiting(f, token, false);
    if (at < 0)
        return;
    const u32 there = f->authn.p[at].there;
    vec_remove(&f->authn, (size_t)at);
    Buf b         = {0};
    AuthnAnswer a = *r;
    pack_answer(&(Pack){.out = &b}, &a);
    far_call(page, (FmCall){.what = FAR_AUTHN_DONE, .a = there, .text = buf_str(&b)}, NULL, NULL,
             0);
    buf_free(&b);
}
