#include "cbor.h"
#include "ctap.h"
#include <time.h>

enum { REGISTER = 1, SIGN = 2 };

enum { TOUCH_AND_SIGN = 3, ONLY_LOOK = 7 };

enum { SW_OK = 0x9000, SW_NOT_TOUCHED = 0x6985, SW_LOST = 0 };

#define POLL_MS 200

/**
 * Send a command and return the status of the answer.
 * @param c (Channel*)
 * @param ins (u8)
 * @param p1 (u8)
 * @param data (Str)
 * @param out (Buf*) the answer without its status
 * @return (int) SW_LOST when there is none
 */
static int apdu(Channel* c, u8 ins, u8 p1, Str data, Buf* out) {
    Buf b = {0};
    buf_put(&b, (u8[]){0, ins, p1, 0, 0, (u8)(data.n >> 8), (u8)data.n}, 7);
    buf_puts(&b, data);
    buf_put(&b, (u8[]){0, 0}, 2);
    const bool ok = hid_call(c, HID_MSG, buf_str(&b), out);
    buf_free(&b);
    if (!ok || out->n < 2)
        return SW_LOST;
    out->n -= 2;
    return (int)(u8)out->p[out->n] << 8 | (u8)out->p[out->n + 1];
}

/**
 * Repeat a command until the key has been touched.
 * @param c (Channel*)
 * @param ins (u8)
 * @param data (Str)
 * @param out (Buf*)
 * @return (int) the last status, SW_LOST also when it was stopped
 */
static int until_touched(Channel* c, u8 ins, Str data, Buf* out) {
    if (c->user->touch)
        c->user->touch(c->user->ud);
    for (;;) {
        const int sw = apdu(c, ins, TOUCH_AND_SIGN, data, out);
        if (sw != SW_NOT_TOUCHED)
            return sw;
        nanosleep(&(struct timespec){0, POLL_MS * 1000000L}, NULL);
        if (ctap_stopped(c->user))
            return SW_LOST;
    }
}

/**
 * Return how it ended when a command failed.
 * @param c (const Channel*)
 * @return (CtapEnd)
 */
static CtapEnd failed(const Channel* c) {
    return ctap_stopped(c->user) ? CTAP_STOPPED : c->gone ? CTAP_GONE : CTAP_FAILED;
}

/**
 * Write what a signature is asked for with: the client data, the site and the credential.
 * @param b (Buf*) replaced
 * @param hash (const u8[32])
 * @param app (const u8[32]) hash of the relying party or the AppID
 * @param id (Str)
 * @return (void)
 */
static void put_request(Buf* b, const u8 hash[32], const u8 app[32], Str id) {
    b->n = 0;
    buf_put(b, hash, 32);
    buf_put(b, app, 32);
    buf_putc(b, (char)id.n);
    buf_puts(b, id);
}

/**
 * Find the first credential of a request that the key has made.
 * @param c (Channel*)
 * @param a (const AuthnAsk*)
 * @param req (Buf*) the request to sign, when one was found
 * @param hash (const u8[32])
 * @param by_app (bool*) it was made for the AppID
 * @return (const AuthnId*) or NULL
 */
static const AuthnId* find(Channel* c, const AuthnAsk* a, Buf* req, const u8 hash[32],
                           bool* by_app) {
    u8 rp[32], app[32];
    Buf out = {0};
    sha256(a->rp, rp);
    sha256(a->appid, app);
    const AuthnId* found = NULL;
    for (size_t i = 0; i < a->ids.n && !found; i++)
        for (int k = 0; k < (a->appid.n ? 2 : 1) && !found; k++) {
            if (!a->ids.p[i].id.n || a->ids.p[i].id.n > 255)
                continue;
            put_request(req, hash, k ? app : rp, a->ids.p[i].id);
            const int sw = apdu(c, SIGN, ONLY_LOOK, buf_str(req), &out);
            if (sw == SW_NOT_TOUCHED || sw == SW_OK) {
                found   = &a->ids.p[i];
                *by_app = k;
            }
        }
    buf_free(&out);
    return found;
}

/**
 * Make a credential.
 * @param c (Channel*)
 * @param a (const AuthnAsk*)
 * @param hash (const u8[32])
 * @param r (AuthnAnswer*)
 * @return (CtapEnd)
 */
static CtapEnd make(Channel* c, const AuthnAsk* a, const u8 hash[32], AuthnAnswer* r) {
    enum { POINT = 65, HEAD = 1 + POINT + 1 };

    static const u8 no_make[16] = {0};
    u8 rp[32];
    Buf req = {0}, out = {0}, cose = {0}, data = {0};
    bool es256 = false, by_app = false, known;
    for (int i = 0; i < a->nalgs; i++)
        es256 |= a->algs[i] == -7;
    if (!es256 || a->resident == WISH_MUST || a->verify == WISH_MUST ||
        (a->protect_must && a->protect > 1))
        return CTAP_UNFIT;
    known = find(c, a, &req, hash, &by_app) != NULL;
    req.n = 0;
    sha256(a->rp, rp);
    buf_put(&req, hash, 32);
    buf_put(&req, rp, 32);
    const int sw = until_touched(c, REGISTER, buf_str(&req), &out);
    const u8* p  = (const u8*)out.p;
    CtapEnd end  = failed(c);
    if (sw == SW_OK && known)
        end = CTAP_KNOWN;
    else if (sw == SW_OK && out.n > HEAD && p[0] == 5 && p[1] == 4 && p[POINT + 1] &&
             out.n > HEAD + (size_t)p[POINT + 1]) {
        cose_put(&cose, -7, p + 2);
        authdata_put(&data, a->rp, AUTH_UP | AUTH_AT, 0);
        authdata_put_key(&data, no_make, str_n(out.p + HEAD, p[POINT + 1]), buf_str(&cose));
        end         = answer_made(r, buf_str(&data)) ? CTAP_DONE : CTAP_FAILED;
        r->via      = VIA_USB;
        r->resident = 0;
    }
    buf_free(&req);
    buf_free(&out);
    buf_free(&cose);
    buf_free(&data);
    return end;
}

/**
 * Sign in with a credential.
 * @param c (Channel*)
 * @param a (const AuthnAsk*)
 * @param hash (const u8[32])
 * @param r (AuthnAnswer*)
 * @return (CtapEnd)
 */
static CtapEnd sign(Channel* c, const AuthnAsk* a, const u8 hash[32], AuthnAnswer* r) {
    Buf req = {0}, out = {0}, data = {0};
    if (a->verify == WISH_MUST)
        return CTAP_UNFIT;
    const AuthnId* id = find(c, a, &req, hash, &r->used_appid);
    CtapEnd end       = CTAP_NOT_HERE;
    if (id) {
        const int sw = until_touched(c, SIGN, buf_str(&req), &out);
        const u8* p  = (const u8*)out.p;
        end          = failed(c);
        if (sw == SW_OK && out.n > 5) {
            const u32 count = (u32)p[1] << 24 | (u32)p[2] << 16 | (u32)p[3] << 8 | p[4];
            authdata_put(&data, r->used_appid ? a->appid : a->rp, p[0] & AUTH_UP, count);
            r->auth = arena_str(&r->mem, buf_str(&data));
            r->sig  = arena_str(&r->mem, str_n(out.p + 5, out.n - 5));
            r->id   = arena_str(&r->mem, id->id);
            end     = CTAP_DONE;
        }
    } else if (ctap_stopped(c->user) || c->gone)
        end = failed(c);
    buf_free(&req);
    buf_free(&out);
    buf_free(&data);
    return end;
}

/**
 * Have a key that knows only U2F do what is asked for.
 * @param c (Channel*)
 * @param a (const AuthnAsk*)
 * @param hash (const u8[32])
 * @param r (AuthnAnswer*)
 * @return (CtapEnd)
 */
CtapEnd u2f_run(Channel* c, const AuthnAsk* a, const u8 hash[32], AuthnAnswer* r) {
    return a->create ? make(c, a, hash, r) : sign(c, a, hash, r);
}
