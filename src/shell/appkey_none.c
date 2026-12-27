#include "vault.h"

/**
 * Tell that programs cannot share secrets here.
 * @return (bool)
 */
bool secret_shares(void) { return false; }

/**
 * Say that there is no way to a secret of another program.
 * @param service (const char*)
 * @param account (const char*)
 * @param out (Buf*)
 * @return (SecretState)
 */
SecretState secret_of_app(const char* service, const char* account, Buf* out) {
    return SECRET_NO_STORE;
}
