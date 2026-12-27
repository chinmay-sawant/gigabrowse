#ifndef CHILD_PROXY_H
#define CHILD_PROXY_H
#include "os.h"

#ifdef __APPLE__
/**
 * Name none.
 * @param tls (bool)
 * @param host (const char*)
 * @param out (OsProxy*)
 * @return (void)
 */
void os_proxy(bool tls, const char* host, OsProxy* out) { *out = (OsProxy){0}; }

/**
 * Tell of no change.
 * @return (u32)
 */
u32 os_proxy_round(void) { return 0; }
#endif
#endif
