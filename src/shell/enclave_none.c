#include "passkeys.h"

/**
 * Make no key.
 * @param blob (Buf*)
 * @param xy (u8[64])
 * @return (bool) false
 */
bool enclave_make(Buf* blob, u8 xy[64]) { return false; }

/**
 * Sign nothing.
 * @param blob (Str)
 * @param digest (const u8[32])
 * @param why (const char*)
 * @param sig (Buf*)
 * @return (bool) false
 */
bool enclave_sign(Str blob, const u8 digest[32], const char* why, Buf* sig) { return false; }
