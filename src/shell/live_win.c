#include "win32.h"

#include "live.h"

/**
 * Tell whether nothing is to be fetched now that the user is not waiting for.
 * @return (bool)
 */
bool plat_sparing(void) {
    SYSTEM_POWER_STATUS s;
    return GetSystemPowerStatus(&s) && s.SystemStatusFlag == 1;
}
