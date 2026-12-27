#ifndef AUTHN_H
#define AUTHN_H
#include "base.h"

typedef struct Page Page;

enum { VIA_USB = 1, VIA_NFC = 2, VIA_BLE = 4, VIA_CARD = 8, VIA_HYBRID = 16, VIA_INTERNAL = 32 };

typedef enum { WISH_NONE, WISH_MAYBE, WISH_MUST } AuthnWish;

typedef enum { ATTACH_ANY, ATTACH_HERE, ATTACH_KEY } AuthnAttach;

typedef struct AuthnId {
    Str id;
    u8 via;
} AuthnId;

typedef struct AuthnSalts {
    Str id, first, second;
    bool two;
} AuthnSalts;

#define AUTHN_ALGS 24

typedef struct AuthnAsk {
    Arena mem;
    u32 token;
    bool create;
    bool conditional;
    bool acted;
    bool foreign;
    Str origin, top;
    Str rp, rp_name, challenge;
    Str user, user_name, user_shown;
    i32 algs[AUTHN_ALGS];
    int nalgs;
    VEC(AuthnId) ids;
    u8 attach;
    u8 resident;
    u8 verify;
    bool attest;
    bool hint_key;
    f64 timeout;
    Str appid;
    bool cred_props, min_pin, prf, large;
    AuthnWish blob_support;
    u8 protect;
    bool protect_must;
    VEC(AuthnSalts) salts;
    bool blob_read, blob_write;
    Str blob;
} AuthnAsk;

typedef enum { AUTHN_OK, AUTHN_DENIED, AUTHN_KNOWN, AUTHN_INSECURE, AUTHN_UNSUPPORTED } AuthnResult;

typedef struct AuthnAnswer {
    Arena mem;
    AuthnResult result;
    Str id, client;
    Str auth;
    Str object;
    Str spki;
    Str make;
    i32 alg;
    Str sig, user;
    u8 via;
    bool here;
    bool asked_prf, asked_props;

    enum { BLOB_NONE, BLOB_ASKED, BLOB_WRITE } asked_blob;

    bool used_appid;
    i8 resident;
    bool prf_on;
    Str prf_first, prf_second;
    bool blob_can, blob_has, blob_wrote;
    Str blob;
} AuthnAnswer;

extern bool authn_keys_only;
void authn_ask_free(AuthnAsk* a);
AuthnAsk authn_ask_copy(const AuthnAsk* a);
void authn_answer_free(AuthnAnswer* r);
void authn_answer_for(const AuthnAsk* a, AuthnAnswer* r);
bool authn_rp_ok(Str origin, Str rp);
void base64url_put(Str bytes, Buf* out);
bool base64url_get(Str text, Buf* out);
void authn_client_data(const AuthnAsk* a, Buf* out);

AuthnResult page_authn_ask(Page* p, AuthnAsk* a, u32* token);
void page_authn_cancel(Page* p, u32 token);
void page_authn_answer(u32 token, const AuthnAnswer* r);
void page_authn_done(Page* page, u32 token, const AuthnAnswer* r);
u32 page_authn_token(void);

typedef enum { SIGNAL_UNKNOWN, SIGNAL_ACCEPTED, SIGNAL_DETAILS } AuthnSignalKind;

typedef struct AuthnSignal {
    AuthnSignalKind kind;
    Str rp, user, name, shown;
    const Str* ids;
    size_t n;
} AuthnSignal;

AuthnResult page_authn_signal(Page* p, const AuthnSignal* s);
#endif
