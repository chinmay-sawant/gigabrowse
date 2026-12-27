#include "power.h"

/**
 * Tell how the computer is powered.
 * @param out (Power*) says that it has no battery
 * @param news (bool)
 * @return (bool) true: nothing to look for
 */
bool plat_power(Power* out, bool news) {
    UNUSED(news);
    *out = (Power){0};
    return true;
}
