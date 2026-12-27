#ifndef SHELL_CTAP_H
#define SHELL_CTAP_H
#include "authn.h"
#include <openssl/evp.h>
#include <stdatomic.h>

#define HID_REPORT 64

typedef struct CtapPort {
    void* ud;
    bool (*send)(void* ud, const u8 report[HID_REPORT]);
    int (*recv)(void* ud, u8 report[HID_REPORT], int ms);
    void (*close)(void* ud);
} CtapPort;

typedef struct AuthnAccount {
    Str id, user, name, shown;
} AuthnAccount;

typedef struct CtapUser {
    void* ud;
    atomic_bool* stop;
    void (*touch)(void* ud);
    bool (*several)(void* ud);
    bool (*pin)(void* ud, int left, bool wrong, Buf* out);
    int (*pick)(void* ud, const AuthnAccount* a, int n);
} CtapUser;

typedef enum {
    CTAP_DONE,
    CTAP_NOT_HERE,
    CTAP_KNOWN,
    CTAP_UNFIT,
    CTAP_NO_PIN,
    CTAP_PIN_PAUSED,
    CTAP_PIN_LOCKED,
    CTAP_FULL,
    CTAP_GONE,
    CTAP_STOPPED,
    CTAP_FAILED
} CtapEnd;

CtapEnd ctap_run(const CtapPort* port, const AuthnAsk* ask, const u8 hash[32], const CtapUser* user,
                 AuthnAnswer* out);

enum {
    HID_MSG    = 0x03,
    HID_INIT   = 0x06,
    HID_CBOR   = 0x10,
    HID_CANCEL = 0x11,
    HID_ALIVE  = 0x3B,
    HID_ERROR  = 0x3F
};

enum { HID_CAN_CBOR = 4, HID_NO_MSG = 8 };

typedef struct Channel {
    const CtapPort* port;
    const CtapUser* user;
    u32 id;
    u8 can;
    bool gone;
} Channel;

bool hid_open(Channel* c);
bool hid_call(Channel* c, u8 cmd, Str data, Buf* out);
bool ctap_stopped(const CtapUser* u);

typedef struct PinKeys {
    int protocol;
    u8 aes[32], mac[32];
} PinKeys;

EVP_PKEY* ec_new(void);
void ec_point(EVP_PKEY* key, u8 xy[64]);
EVP_PKEY* ec_from_point(const u8 xy[64]);
void cose_put(Buf* b, int alg, const u8 xy[64]);
bool cose_point(Str cose, u8 xy[64]);
bool pin_agree(PinKeys* k, int protocol, EVP_PKEY* mine, const u8 theirs[64]);
bool pin_seal(const PinKeys* k, Str data, Buf* out);
bool pin_unseal(const PinKeys* k, Str data, Buf* out);
void pin_mac(int protocol, Str key, Str data, Buf* out);
void sha256(Str s, u8 out[32]);
void hmac256(Str key, Str data, u8 out[32]);
void prf_salt(Str input, u8 out[32]);

enum { AUTH_UP = 1, AUTH_UV = 4, AUTH_BE = 8, AUTH_BS = 16, AUTH_AT = 64, AUTH_ED = 128 };

typedef struct AuthData {
    u8 flags;
    Str aaguid, id, cose, ext;
} AuthData;

bool authdata_read(Str s, AuthData* out);
void authdata_put(Buf* b, Str rp, u8 flags, u32 count);
void authdata_put_key(Buf* b, const u8 aaguid[16], Str id, Str cose);
bool answer_made(AuthnAnswer* out, Str authdata);

CtapEnd u2f_run(Channel* c, const AuthnAsk* ask, const u8 hash[32], AuthnAnswer* out);
#endif
