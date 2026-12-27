#include "release.h"
#include <math.h>

const char* install_from;

/**
 * Do nothing: the application is where it belongs.
 * @param now (f64)
 * @return (f64)
 */
f64 install_pump(f64 now) {
    UNUSED(now);
    return INFINITY;
}

/**
 * Start nothing, as nothing has moved.
 * @param bundle (const char*)
 * @param from (const char*)
 * @param args (char* const*)
 * @return (bool) false
 */
bool install_start(const char* bundle, const char* from, char* const* args) {
    UNUSED(bundle);
    UNUSED(from);
    UNUSED(args);
    return false;
}
