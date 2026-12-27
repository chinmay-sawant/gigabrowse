#include "remove.h"
#include <math.h>

/**
 * Tell whether the browser can remove itself.
 * @return (RemoveCan)
 */
RemoveCan remove_can(void) { return REMOVE_NOT_HERE; }

/**
 * List nothing.
 * @param bundle (const char*)
 * @param home (const char*)
 * @param data (bool)
 * @param out (RemoveList*)
 * @return (void)
 */
void remove_list(const char* bundle, const char* home, bool data, RemoveList* out) {
    UNUSED(bundle);
    UNUSED(home);
    UNUSED(data);
    UNUSED(out);
}

/**
 * Do nothing: no page offers it.
 * @param data (bool)
 * @return (void)
 */
void remove_ask(bool data) { UNUSED(data); }

/**
 * Have nothing to do.
 * @return (f64)
 */
f64 remove_pump(void) { return INFINITY; }
