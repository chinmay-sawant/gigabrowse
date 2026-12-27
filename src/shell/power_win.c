#include "win32.h"

#include "power.h"

/**
 * Tell how the computer is powered.
 * @param out (Power*)
 * @param news (bool)
 * @return (bool) false: look again
 */
bool plat_power(Power* out, bool news) {
    enum { NO_BATTERY = 128, UNKNOWN = 255 };

    SYSTEM_POWER_STATUS s;
    UNUSED(news);
    *out = (Power){0};
    if (!GetSystemPowerStatus(&s) || s.BatteryFlag == UNKNOWN || s.BatteryFlag & NO_BATTERY)
        return false;
    out->battery   = true;
    out->drains    = s.ACLineStatus == 0;
    out->percent   = s.BatteryLifePercent == UNKNOWN ? 100 : s.BatteryLifePercent;
    out->low_power = s.SystemStatusFlag == 1;
    return false;
}
