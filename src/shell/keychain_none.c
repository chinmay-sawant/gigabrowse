#include "vault.h"
#include <stdio.h>

SecretStandIn secret_stand_in = {.owner = true};
static bool live;

/**
 * Have no secrets from now on, for a real run of the browser.
 * @return (void)
 */
void secrets_go_live(void) { live = true; }

/**
 * Tell whether secrets are those of the user, not a script's.
 * @return (bool)
 */
bool secrets_live(void) { return live; }

/**
 * Tell whether secret_owner proves that the owner is there.
 * @return (bool)
 */
bool secret_proves(void) { return !live; }

/**
 * Read a secret.
 * @param name (const char*)
 * @param out (Buf*) empty; free it with secret_free
 * @return (SecretState)
 */
SecretState secret_read(const char* name, Buf* out) {
    if (live)
        return SECRET_NO_STORE;
    if (secret_stand_in.state != SECRET_OK)
        return secret_stand_in.state;
    buf_puts(out, buf_str(secret_stand_for(name)));
    return out->n ? SECRET_OK : SECRET_NONE;
}

/**
 * Store a secret in the place of the one that is there.
 * @param name (const char*)
 * @param data (Str)
 * @return (SecretState)
 */
SecretState secret_write(const char* name, Str data) {
    if (live)
        return SECRET_NO_STORE;
    if (secret_stand_in.state == SECRET_OK) {
        secret_free(secret_stand_for(name));
        buf_puts(secret_stand_for(name), data);
    }
    return secret_stand_in.state;
}

/**
 * Tell that there is no store in a file either.
 * @param path (const char*)
 * @param password (const char*)
 * @return (bool)
 */
bool secret_store_file(const char* path, const char* password) { return false; }

/**
 * Forget the secret that a script copied last.
 * @return (void)
 */
void secret_uncopy(void) { secret_free(&secret_stand_in.clip); }

/**
 * Keep a secret that a script copies. The clipboard never gets one: nothing would clear it again.
 * @param s (Str)
 * @return (bool)
 */
bool secret_copy(Str s) {
    secret_free(&secret_stand_in.clip);
    if (!live)
        buf_puts(&secret_stand_in.clip, s);
    return !live;
}

/**
 * Answer for the owner of the machine, whom nobody can ask: no in a real run.
 * @param why (const char*)
 * @return (bool)
 */
bool secret_owner(const char* why) {
    if (live)
        return false;
    secret_stand_in.asked++;
    snprintf(secret_stand_in.why, sizeof secret_stand_in.why, "%s", why);
    return secret_stand_in.owner;
}

/**
 * Do nothing: nobody tells when the screen is locked.
 * @param locked (void (*)(void))
 * @return (void)
 */
void secret_watch_lock(void (*locked)(void)) {}

/**
 * Do nothing: the clipboard for secrets is a stand-in here anyway.
 * @param name (const char*)
 * @param seconds (f64)
 * @return (void)
 */
void secret_board(const char* name, f64 seconds) {}
