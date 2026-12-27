#include "vault.h"
#include <stdio.h>

static const char* const starts[SECRET__N] = {[SECRET_LOGINS]   = "",
                                              [SECRET_CARDS]    = "cards ",
                                              [SECRET_PASSKEYS] = "passkeys:",
                                              [SECRET_SYNC]     = "sync:",
                                              [SECRET_LOCKS]    = "locks:"};

/**
 * Tell what a secret of a name holds.
 * @param name (const char*)
 * @param folder (const char**) gets the folder of the profile that it is for; may be NULL
 * @return (SecretKind)
 */
SecretKind secret_kind(const char* name, const char** folder) {
    SecretKind kind = SECRET_LOGINS;
    for (int i = SECRET_CARDS; i < SECRET__N; i++)
        if (str_starts(str_c(name), str_c(starts[i])))
            kind = (SecretKind)i;
    if (folder)
        *folder = name + strlen(starts[kind]);
    return kind;
}

/**
 * Make the name of a secret.
 * @param kind (SecretKind)
 * @param folder (const char*) of the profile
 * @param out (char*)
 * @param cap (size_t)
 * @return (const char*) out
 */
const char* secret_named(SecretKind kind, const char* folder, char* out, size_t cap) {
    snprintf(out, cap, "%s%s", starts[kind], folder);
    return out;
}

/**
 * Return what stands in for a secret while the store of the system is not to be used.
 * @param name (const char*)
 * @return (Buf*)
 */
Buf* secret_stand_for(const char* name) {
    Buf* const all[SECRET__N] = {[SECRET_LOGINS]   = &secret_stand_in.data,
                                 [SECRET_CARDS]    = &secret_stand_in.cards,
                                 [SECRET_PASSKEYS] = &secret_stand_in.keys,
                                 [SECRET_SYNC]     = &secret_stand_in.sync,
                                 [SECRET_LOCKS]    = &secret_stand_in.locks};
    return all[secret_kind(name, NULL)];
}
