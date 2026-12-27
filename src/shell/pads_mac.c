#include "shell.h"
#include "objc.h"
#include <dlfcn.h>

/**
 * A controller was plugged in or has gone.
 * @param center (CFNotificationCenterRef)
 * @param ud (void*)
 * @param name (CFNotificationName)
 * @param from (const void*)
 * @param info (CFDictionaryRef)
 * @return (void)
 */
static void changed(CFNotificationCenterRef center, void* ud, CFNotificationName name,
                    const void* from, CFDictionaryRef info) {
    pads_changed();
}

/**
 * Load the framework once and listen for controllers.
 * @return (Class) GCController, or Nil without it
 */
static Class controllers(void) {
    static bool asked;
    if (!asked) {
        asked = true;
        dlopen("/System/Library/Frameworks/GameController.framework/GameController",
               RTLD_LAZY | RTLD_LOCAL);
        static const CFStringRef names[] = {CFSTR("GCControllerDidConnectNotification"),
                                            CFSTR("GCControllerDidDisconnectNotification")};
        for (size_t i = 0; i < ARRAY_LEN(names); i++)
            CFNotificationCenterAddObserver(CFNotificationCenterGetLocalCenter(), NULL, changed,
                                            names[i], NULL,
                                            CFNotificationSuspensionBehaviorDeliverImmediately);
    }
    return objc_getClass("GCController");
}

/**
 * Read a button; one that this controller does not have is up.
 * @param s (PadState*)
 * @param i (int) its number in the standard layout
 * @param button (id) or nil
 * @return (void)
 */
static void read_button(PadState* s, int i, id button) {
    if (!button)
        return;
    s->button[i] = MSG(f32, button, "value");
    if (MSG(BOOL, button, "isPressed"))
        s->pressed |= 1u << i;
}

/**
 * Read a controller with two sticks.
 * @param g (id) its GCExtendedGamepad
 * @return (PadState)
 */
static PadState read_pad(id g) {
    static const char* const buttons[] = {"buttonA",
                                          "buttonB",
                                          "buttonX",
                                          "buttonY",
                                          "leftShoulder",
                                          "rightShoulder",
                                          "leftTrigger",
                                          "rightTrigger",
                                          "buttonOptions",
                                          "buttonMenu",
                                          "leftThumbstickButton",
                                          "rightThumbstickButton"};
    static const char *const ways[] = {"up", "down", "left", "right"}, *const sticks[] = {
                                                                           "leftThumbstick",
                                                                           "rightThumbstick"};
    PadState s = {0};
    for (int i = 0; i < (int)ARRAY_LEN(buttons); i++)
        read_button(&s, i, MSG(id, g, buttons[i]));
    id cross = MSG(id, g, "dpad");
    for (int i = 0; i < 4; i++)
        read_button(&s, 12 + i, MSG(id, cross, ways[i]));
    read_button(&s, 16, MSG(id, g, "buttonHome"));
    for (int i = 0; i < 2; i++) {
        id stick          = MSG(id, g, sticks[i]);
        s.axis[2 * i]     = MSG(f32, MSG(id, stick, "xAxis"), "value");
        s.axis[2 * i + 1] = -MSG(f32, MSG(id, stick, "yAxis"), "value");
    }
    return s;
}

/**
 * Read all controllers that have the usual layout.
 * @param out (PadState*) PADS of them
 * @return (u32) a bit for each that is there
 */
u32 plat_pads(PadState* out) {
    Class c = controllers();
    if (!c)
        return 0;
    u32 there = 0;
    id all    = MSG(id, (id)c, "controllers");
    long n    = all ? MSG(long, all, "count") : 0;
    for (long i = 0, k = 0; i < n && k < PADS; i++) {
        id g = MSG(id, MSG(id, all, "objectAtIndex:", i), "extendedGamepad");
        if (!g)
            continue;
        out[k] = read_pad(g);
        there |= 1u << k++;
    }
    return there;
}
