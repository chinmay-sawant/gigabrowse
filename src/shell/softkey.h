#ifndef SHELL_SOFTKEY_H
#define SHELL_SOFTKEY_H
#include "ctap.h"
#include <pthread.h>

typedef struct SoftCred {
    char *id, *rp, *user, *name, *shown;
    size_t nid, nuser;
    bool stored;
    u8 app[32];
    EVP_PKEY* key;
    u32 count;
    u8 protect;
    u8 secret[2][32];
} SoftCred;

typedef enum { SOFT_U2F, SOFT_CTAP2, SOFT_CTAP21 } SoftKind;

typedef struct SoftKey {
    SoftKind kind;
    bool store;
    bool verifies;
    bool verified;
    bool touched;
    bool prf, protect, min_pin;
    bool blinks;
    bool gone;
    int busy;
    u8 via;
    int protocol;
    char pin[64];
    int tries, streak;
    size_t list_max;
    VEC(SoftCred) creds;
    pthread_mutex_t lock;
    Buf in, out;
    size_t want, sent;
    u8 cmd, seq;
    u32 channel;
    EVP_PKEY* pair;
    u8 token[32], perms;
    size_t matches[32];
    int nmatch, at_match;
    Buf asked;
    bool verify_next;
    u8 hash_next[32];
    Buf ext_next;
} SoftKey;

SoftKey* soft_new(SoftKind kind);
CtapPort soft_port(SoftKey* k);
void soft_free(SoftKey* k);
bool soft_add(SoftKey* k, Str id, Str rp, Str user, bool stored, Str pkcs8, u32 count);
void soft_remove(SoftKey* k, size_t i);
#endif
