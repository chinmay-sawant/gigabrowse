#ifndef SHELL_PASSKEYS_H
#define SHELL_PASSKEYS_H
#include "authn.h"
#include "vault.h"

typedef struct Passkey {
    char *rp, *name, *shown;
    Str id, user;
    f64 made, used;
    bool refused;
} Passkey;

void passkeys_open(const char* dir);
void passkeys_close(void);
SecretState passkeys_state(void);
void passkeys_retry(void);
size_t passkeys_count(void);
const Passkey* passkey_at(size_t i);
size_t passkeys_for(const AuthnAsk* a, const Passkey** out, size_t max);
bool passkeys_excluded(const AuthnAsk* a);
bool passkeys_can(const AuthnAsk* a);
AuthnResult passkey_make(const AuthnAsk* a, Str client, bool (*wanted)(const void* ud),
                         const void* ud, AuthnAnswer* out);
AuthnResult passkey_sign(const AuthnAsk* a, Str id, Str client, AuthnAnswer* out);
bool passkey_remove(Str id);
bool passkey_undo(void);
void passkeys_signal(const AuthnSignal* s);

bool enclave_make(Buf* blob, u8 xy[64]);
bool enclave_sign(Str blob, const u8 digest[32], const char* why, Buf* sig);
#endif
