#ifndef APART_H
#define APART_H
#include "../sandbox/children.h"
#include "net.h"
#include "../test.h"

/**
 * Tell whether the connections are in another process.
 * @return (bool)
 */
static inline bool is_apart(void) { return getenv("NET_APART") != NULL; }

/**
 * Begin a test, before its first Net.
 * @return (void)
 */
static inline void apart_begin(void) {
    char self[1024];
    if (!is_apart())
        return;
    CHECK(sb_sys_self(self, sizeof self));
    use_program(self, "browser-child");
    CHECK(network_install());
}
#endif
