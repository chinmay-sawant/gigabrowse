#include "drive.h"
#include "links.h"
#include "linux_app.h"
#include "linux_xlib.h"
#include "release.h"
#include <stdio.h>

#define ANY_LOCK 0x12u

static struct {
    unsigned char code;
    unsigned held;
} grabbed;

/**
 * Take the key of the quick window from the X server, in place of the one before.
 * @param k (const QuickKey*) NULL for none
 * @return (bool) false when another program has it, or the keyboard does not
 */
bool xquick_grab(const QuickKey* k) {
    int f = 0;
    for (unsigned locks = 0; grabbed.code && locks <= ANY_LOCK; locks++)
        if (!(locks & ~ANY_LOCK))
            g_x.XUngrabKey(g_x.d, grabbed.code, grabbed.held | locks, g_x.root);
    grabbed.code = 0;
    if (!k)
        return true;
    unsigned long sym = !strcmp(k->name, "space") ? ' ' : (unsigned char)k->name[0];
    if (k->name[1] && sscanf(k->name, "f%d", &f) == 1)
        sym = 0xffbdul + (unsigned long)f;
    const unsigned char code = g_x.XKeysymToKeycode(g_x.d, sym);
    const unsigned held      = (k->ctrl ? ControlMask : 0u) | (k->alt ? Mod1Mask : 0u) |
                          (k->shift ? ShiftMask : 0u) | (k->cmd ? Mod4Mask : 0u);
    if (!code)
        return false;
    x_failed();
    for (unsigned locks = 0; locks <= ANY_LOCK; locks++)
        if (!(locks & ~ANY_LOCK))
            g_x.XGrabKey(g_x.d, code, held | locks, g_x.root, 0, 1, 1);
    grabbed.code = code;
    grabbed.held = held;
    return !x_failed() || (xquick_grab(NULL), false);
}

/**
 * Take a key from the system for the quick window. Wayland has no way for a program to have one.
 * @param k (const QuickKey*) NULL for none
 * @return (bool) false when it is used for something else, or not on this keyboard
 */
bool plat_quick_key(const QuickKey* k) {
    if (!g_screen || drive_file)
        return true;
    return g_screen->grab ? g_screen->grab(k) : !k;
}

/**
 * Listen for the key that the user has chosen.
 * @return (void)
 */
void quick_listen(void) {
    QuickKey k;
    if (*app.prof.set.quick_key && !quick_key_read(str_c(app.prof.set.quick_key), &k))
        plat_quick_key(&k);
}

/**
 * Tell whether desktops have a use of their own for a combination.
 * @param k (KeyCombo)
 * @return (bool)
 */
bool plat_keys_taken(KeyCombo k) {
    static const KeyCombo always[] = {{KEY_TAB, KEY_ALT},        {KEY_TAB, KEY_ALT | KEY_SHIFT},
                                      {KEY_ESC, KEY_ALT},        {KEY_SPACE, KEY_ALT},
                                      {KEY_F1 + 1, KEY_ALT},     {KEY_F1 + 3, KEY_ALT},
                                      {'t', KEY_CTRL | KEY_ALT}, {KEY_DELETE, KEY_CTRL | KEY_ALT}};
    for (size_t i = 0; i < ARRAY_LEN(always); i++)
        if (always[i].key == k.key && always[i].mods == k.mods)
            return true;
    const bool f = k.key >= KEY_F1 && k.key < KEY_F1 + 12;
    return k.mods & KEY_META || (f && k.mods == (KEY_CTRL | KEY_ALT));
}

/**
 * Do nothing: menus are made when they open, with the shortcuts of then.
 * @return (void)
 */
void plat_keys_changed(void) {}

/**
 * There is no menu bar to make again.
 * @return (void)
 */
void plat_language_changed(void) {}

/**
 * List no programs: a link does not say here which one sent it, so that no rule could go by it.
 * @param each (void (*)(void* ud, Str id, Str name))
 * @param ud (void*)
 * @return (void)
 */
void plat_programs(void (*each)(void* ud, Str id, Str name), void* ud) {}

/**
 * Tell whether links open in this browser by the settings of the desktop.
 * @return (int)
 */
int plat_default_browser(void) { return release_is_default(); }

/**
 * Make this the browser that opens links.
 * @return (void)
 */
void plat_default_browser_ask(void) { release_make_default(); }
