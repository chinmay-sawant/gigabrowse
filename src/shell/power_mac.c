#include "power.h"
#include "objc.h"
#include <IOKit/ps/IOPSKeys.h>
#include <IOKit/ps/IOPowerSources.h>

/**
 * IOPowerSourceCallbackType: something about the power has changed.
 * @param ud (void*)
 * @return (void)
 */
static void changed(void* ud) {
    UNUSED(ud);
    power_look();
}

/**
 * Have changes of the battery and of Low Power Mode reported until the browser ends.
 * @return (void)
 */
static void watch(void) {
    CFRunLoopSourceRef s = IOPSNotificationCreateRunLoopSource(changed, NULL);
    if (s) {
        CFRunLoopAddSource(CFRunLoopGetMain(), s, kCFRunLoopCommonModes);
        CFRelease(s);
    }
    MSG(id, MSG(id, CLS("NSNotificationCenter"), "defaultCenter"),
        "addObserverForName:object:queue:usingBlock:",
        (id)CFSTR("NSProcessInfoPowerStateDidChangeNotification"), (id)NULL,
        MSG(id, CLS("NSOperationQueue"), "mainQueue"), ^(id note) {
          UNUSED(note);
          power_look();
        });
}

/**
 * Read a number out of the description of a power source.
 * @param d (CFDictionaryRef)
 * @param key (CFStringRef)
 * @return (int) 0 when it is not there
 */
static int number_of(CFDictionaryRef d, CFStringRef key) {
    CFNumberRef n = CFDictionaryGetValue(d, key);
    int v         = 0;
    if (n && CFGetTypeID(n) == CFNumberGetTypeID())
        CFNumberGetValue(n, kCFNumberIntType, &v);
    return v;
}

/**
 * Tell how the Mac is powered.
 * @param out (Power*)
 * @param news (bool)
 * @return (bool) true: macOS tells when it changes
 */
bool plat_power(Power* out, bool news) {
    CFTypeRef info  = IOPSCopyPowerSourcesInfo();
    CFArrayRef list = info ? IOPSCopyPowerSourcesList(info) : NULL;
    *out            = (Power){0};
    if (news)
        watch();
    for (CFIndex i = 0; list && i < CFArrayGetCount(list); i++) {
        CFDictionaryRef d = IOPSGetPowerSourceDescription(info, CFArrayGetValueAtIndex(list, i));
        CFStringRef kind  = d ? CFDictionaryGetValue(d, CFSTR(kIOPSTypeKey)) : NULL;
        CFStringRef state = d ? CFDictionaryGetValue(d, CFSTR(kIOPSPowerSourceStateKey)) : NULL;
        if (!kind || !CFEqual(kind, CFSTR(kIOPSInternalBatteryType)))
            continue;
        const int most = number_of(d, CFSTR(kIOPSMaxCapacityKey));
        out->battery   = true;
        out->drains    = state && CFEqual(state, CFSTR(kIOPSBatteryPowerValue));
        out->percent   = most > 0 ? number_of(d, CFSTR(kIOPSCurrentCapacityKey)) * 100 / most : 100;
    }
    if (list)
        CFRelease(list);
    if (info)
        CFRelease(info);
    out->low_power =
        MSG(BOOL, MSG(id, CLS("NSProcessInfo"), "processInfo"), "isLowPowerModeEnabled");
    return true;
}
