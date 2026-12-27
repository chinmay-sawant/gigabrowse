#include "quick_cocoa.h"
#include "release.h"
#include <dlfcn.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

typedef struct HotKeyId {
    u32 signature, id;
} HotKeyId;

typedef struct EventKind {
    u32 class, kind;
} EventKind;

typedef i32 (*EventHandler)(void* next, void* event, void* ud);

#define KEY_EVENTS 0x6b657962u
#define HOT_KEY_PRESSED 5u
#define HELD_CMD 0x100u
#define HELD_SHIFT 0x200u
#define HELD_ALT 0x800u
#define HELD_CTRL 0x1000u
#define SIGNATURE 0x43427177u

#define SENDER_PID 0x73706964u

#define JUST_MS 2000

static void* g_key;
static bool g_unseen;
static int g_other;
static f64 g_active_at;

/**
 * Return a function of the system by its name.
 * @param name (const char*)
 * @return (void*) or NULL
 */
static void* system_call(const char* name) { return dlsym(RTLD_DEFAULT, name); }

/**
 * Return an autoreleased NSString.
 * @param z (const char*)
 * @return (id)
 */
static id text(const char* z) { return MSG(id, CLS("NSString"), "stringWithUTF8String:", z); }

/**
 * Return the shared workspace.
 * @return (id)
 */
static id workspace(void) { return MSG(id, CLS("NSWorkspace"), "sharedWorkspace"); }

/**
 * Return the application, or NULL while it does not run.
 * @return (id)
 */
static id application(void) {
    id* a = system_call("NSApp");
    return a ? *a : NULL;
}

/**
 * Return the code of the key that writes a letter or a digit in the present keyboard layout.
 * @param ch (char)
 * @return (int) -1 when there is none
 */
static int code_of_char(char ch) {
    void* (*layout)(void) = system_call("TISCopyCurrentASCIICapableKeyboardLayoutInputSource");
    void* (*property)(void*, void*) = system_call("TISGetInputSourceProperty");
    void** data_key                 = system_call("kTISPropertyUnicodeKeyLayoutData");
    u8 (*keyboard)(void)            = system_call("LMGetKbdType");
    i32 (*translate)(const void*, u16, u16, u32, u32, u32, u32*, unsigned long, unsigned long*,
                     u16*)          = system_call("UCKeyTranslate");
    if (!layout || !property || !data_key || !keyboard || !translate)
        return -1;
    void* source   = layout();
    CFDataRef data = source ? property(source, *data_key) : NULL;
    int code       = -1;
    for (int k = 0; data && k < 127 && code < 0; k++) {
        u16 out[4];
        u32 dead        = 0;
        unsigned long n = 0;
        if (k == 65 || (k >= 67 && k <= 92))
            continue;
        if (!translate(CFDataGetBytePtr(data), (u16)k, 3, 0, keyboard(), 1, &dead, 4, &n, out) &&
            n == 1 && out[0] == (u16)ch)
            code = k;
    }
    if (source)
        CFRelease(source);
    return code;
}

/**
 * Return the code of a key by its name.
 * @param k (const QuickKey*)
 * @return (int) -1 when the keyboard has no such key
 */
static int code_of(const QuickKey* k) {
    static const u8 fs[] = {122, 120, 99,  118, 96,  97,  98, 100, 101, 109,
                            103, 111, 105, 107, 113, 106, 64, 79,  80,  90};
    if (!strcmp(k->name, "space"))
        return 49;
    int f = 0;
    if (k->name[1] && sscanf(k->name, "f%d", &f) == 1)
        return f >= 1 && f <= (int)ARRAY_LEN(fs) ? fs[f - 1] : -1;
    return code_of_char(k->name[0]);
}

/**
 * Tell whether macOS has a key for something of its own, such as input sources or Spotlight.
 * @param code (int)
 * @param held (u32)
 * @return (bool)
 */
static bool system_uses(int code, u32 held) {
    i32 (*copy)(CFArrayRef*) = system_call("CopySymbolicHotKeys");
    CFArrayRef all           = NULL;
    bool used                = false;
    if (!copy || copy(&all) || !all)
        return false;
    for (CFIndex i = 0; i < CFArrayGetCount(all) && !used; i++) {
        CFDictionaryRef d = CFArrayGetValueAtIndex(all, i);
        CFNumberRef c     = CFDictionaryGetValue(d, CFSTR("kHISymbolicHotKeyCode")),
                    m     = CFDictionaryGetValue(d, CFSTR("kHISymbolicHotKeyModifiers"));
        CFBooleanRef on   = CFDictionaryGetValue(d, CFSTR("kHISymbolicHotKeyEnabled"));
        int cv = -1, mv = -1;
        if (c && m && on && CFBooleanGetValue(on) && CFNumberGetValue(c, kCFNumberIntType, &cv) &&
            CFNumberGetValue(m, kCFNumberIntType, &mv))
            used = cv == code && (u32)mv == held;
    }
    CFRelease(all);
    return used;
}

/**
 * Carbon event handler: the key was pressed, whatever program is active.
 * @param next (void*)
 * @param event (void*)
 * @param ud (void*)
 * @return (i32)
 */
static i32 on_key(void* next, void* event, void* ud) {
    void* pool = objc_autoreleasePoolPush();
    quick_summon();
    plat_wake();
    objc_autoreleasePoolPop(pool);
    return 0;
}

/**
 * Have the system call on_key for our key, from the first time on.
 * @return (void*) the target of its events, or NULL
 */
static void* listen(void) {
    static bool on;
    void* (*target)(void) = system_call("GetApplicationEventTarget");
    i32 (*install)(void*, EventHandler, unsigned long, const EventKind*, void*, void**) =
        system_call("InstallEventHandler");
    if (!target || !install)
        return NULL;
    EventKind kind = {KEY_EVENTS, HOT_KEY_PRESSED};
    if (!on && install(target(), on_key, 1, &kind, NULL, NULL))
        return NULL;
    on = true;
    return target();
}

/**
 * Take a key from the system for the quick window, in place of the one before.
 * @param k (const QuickKey*) NULL for none
 * @return (bool) false when it is used for something else, or not on this keyboard
 */
bool plat_quick_key(const QuickKey* k) {
    i32 (*drop)(void*)                                  = system_call("UnregisterEventHotKey");
    i32 (*take)(u32, u32, HotKeyId, void*, u32, void**) = system_call("RegisterEventHotKey");
    if (!application())
        return true;
    if (g_key && drop)
        drop(g_key);
    g_key = NULL;
    if (!k)
        return true;
    int code = code_of(k);
    u32 held = (k->ctrl ? HELD_CTRL : 0) | (k->alt ? HELD_ALT : 0) | (k->shift ? HELD_SHIFT : 0) |
               (k->cmd ? HELD_CMD : 0);
    if (code < 0 || system_uses(code, held))
        return false;
    void* target = listen();
    if (g_unseen)
        return true;
    return take && target && !take((u32)code, held, (HotKeyId){SIGNATURE, 1}, target, 0, &g_key);
}

/**
 * Return the part of the screen with the pointer that windows can use.
 * @return (CGRect)
 */
static CGRect pointer_screen(void) {
    CGPoint at = MSG(CGPoint, CLS("NSEvent"), "mouseLocation");
    id all     = MSG(id, CLS("NSScreen"), "screens");
    for (unsigned long i = 0, n = MSG(unsigned long, all, "count"); i < n; i++) {
        id s = MSG(id, all, "objectAtIndex:", i);
        if (CGRectContainsPoint(MSG_RECT(s, "frame"), at))
            return MSG_RECT(s, "visibleFrame");
    }
    id main = MSG(id, CLS("NSScreen"), "mainScreen");
    return main ? MSG_RECT(main, "visibleFrame") : CGRectMake(0, 0, 1440, 900);
}

/**
 * Return where a window of a size goes: a little above the middle of the screen with the pointer,
 * and off the quick windows that are there already.
 * @param w (const Win*)
 * @param width (f64)
 * @param height (f64)
 * @return (CGRect)
 */
static CGRect place(const Win* w, f64 width, f64 height) {
    CGRect s = pointer_screen();
    CGSize z = {MIN(width, s.size.width * .94), MIN(height, s.size.height * .94)};
    int n    = 0;
    for (size_t i = 0; i < app.wins.n; i++)
        n += app.wins.p[i]->quick && app.wins.p[i] != w;
    f64 off = 24. * (n % 6);
    f64 x   = MIN(s.origin.x + (s.size.width - z.width) / 2 + off,
                  s.origin.x + s.size.width - z.width),
        y   = MAX(s.origin.y + (s.size.height - z.height) * .6 - off, s.origin.y);
    return (CGRect){{floor(x), floor(y)}, z};
}

/**
 * Return the frame of a new quick window, and note which program was active before.
 * @param w (Win*)
 * @return (CGRect)
 */
CGRect quick_frame(Win* w) {
    bool ours = MSG(BOOL, application(), "isActive"), just = now_ms() - g_active_at < JUST_MS;
    w->before = !ours || just ? g_other : 0;
    return place(w, app.prof.set.quick_w, app.prof.set.quick_h);
}

/**
 * Make a window one that stands over other programs, those in full screen too.
 * @param window (id) an NSPanel
 * @return (void)
 */
void quick_dress(id window) {
    const unsigned long active_space = 1UL << 1, over_full_screen = 1UL << 8;
    MSG(void, window, "setCollectionBehavior:", active_space | over_full_screen);
    MSG(void, window, "setHidesOnDeactivate:", (BOOL)NO);
    MSG(void, window, "setBecomesKeyOnlyIfNeeded:", (BOOL)NO);
    MSG(void, window, "setAnimationBehavior:", 2L);
}

/**
 * Put a quick window on the screen with the pointer and give it the keyboard.
 * @param w (Win*)
 * @param window (id)
 * @return (void)
 */
void quick_show(Win* w, id window) {
    CGRect at = MSG_RECT(window, "frame");
    MSG(void, window, "setCanHide:", (BOOL)!MSG(BOOL, application(), "isHidden"));
    if (MSG(BOOL, window, "isMiniaturized"))
        MSG(void, window, "deminiaturize:", (id)NULL);
    if (!CGRectIntersectsRect(pointer_screen(), at))
        MSG(void, window, "setFrameOrigin:", place(w, at.size.width, at.size.height).origin);
    if (drive_file) {
        MSG(void, window, "orderFrontRegardless");
        return;
    }
    quick_level(window, true);
    MSG(void, window, "orderFrontRegardless");
    MSG(void, window, "makeKeyWindow");
}

/**
 * Keep a quick window above all others while it has the keyboard, and among them otherwise.
 * @param window (id)
 * @param key (bool)
 * @return (void)
 */
void quick_level(id window, bool key) { MSG(void, window, "setLevel:", key ? 3L : 0L); }

/**
 * Go back to the program that was active before a quick window, when ours became active for it.
 * @param w (const Win*) about to close
 * @return (void)
 */
void quick_return(const Win* w) {
    id us = application(), to = NULL;
    if (!w->quick || !w->before || !w->key || g_unseen || !MSG(BOOL, us, "isActive"))
        return;
    to =
        MSG(id, CLS("NSRunningApplication"), "runningApplicationWithProcessIdentifier:", w->before);
    if (!to)
        return;
    if (MSG(BOOL, us, "respondsToSelector:", sel_registerName("yieldActivationToApplication:")))
        MSG(void, us, "yieldActivationToApplication:", to);
    MSG(BOOL, to, "activateWithOptions:", 0UL);
}

/**
 * Do what a shortcut means in a quick window that is over another program, whose menu bar shows.
 * Command-Q cannot be meant for all the windows behind that program: it closes this one.
 * @param w (Win*)
 * @param event (id)
 * @return (bool) false when it is none of ours
 */
bool quick_shortcut(Win* w, id event) {
    const unsigned long held = 1UL << 17 | 1UL << 18 | 1UL << 19 | 1UL << 20;
    id typed                 = MSG(id, event, "charactersIgnoringModifiers");
    if (MSG(BOOL, typed, "isEqualToString:", text("q")) &&
        (MSG(unsigned long, event, "modifierFlags") & held) == 1UL << 20) {
        win_command(w, CMD_CLOSE_TAB);
        return true;
    }
    return MSG(BOOL, MSG(id, application(), "mainMenu"), "performKeyEquivalent:", event);
}

/**
 * Name the menu item for Command-O after what it does in the front window.
 * @param item (id)
 * @param w (Win*) or NULL
 * @return (void)
 */
void quick_title(id item, Win* w) {
    Buf b = {0};
    if (w && w->quick)
        quick_label(w, &b);
    else
        buf_puts(&b, tr_text(S("Open File\xE2\x80\xA6")));
    buf_putc(&b, 0);
    MSG(void, item, "setTitle:", text(b.p));
    buf_free(&b);
}

/**
 * Notification: another program has become active, or ours has.
 * @param self (id)
 * @param c (SEL)
 * @param note (id)
 * @return (void)
 */
static void program_changed(id self, SEL c, id note) {
    id info = MSG(id, note, "userInfo"),
       to   = info ? MSG(id, info, "objectForKey:", text("NSWorkspaceApplicationKey")) : NULL;
    int pid = to ? MSG(int, to, "processIdentifier") : 0;
    if (pid == getpid())
        g_active_at = now_ms();
    else if (pid)
        g_other = pid;
}

/**
 * Listen for the key that the user has chosen, and to which program is active.
 * @param unseen (bool)
 * @return (void)
 */
void quick_begin(bool unseen) {
    QuickKey k;
    g_unseen = unseen;
    if (*app.prof.set.quick_key && !quick_key_read(str_c(app.prof.set.quick_key), &k))
        plat_quick_key(&k);
    if (objc_getClass("CBQuick"))
        return;
    Class q = objc_allocateClassPair((Class)CLS("NSObject"), "CBQuick", 0);
    class_addMethod(q, sel_registerName("cbProgram:"), (IMP)program_changed, "v@:@");
    objc_registerClassPair(q);
    g_active_at = now_ms();
    MSG(void, MSG(id, workspace(), "notificationCenter"),
        "addObserver:selector:name:object:", NEW("CBQuick"), sel_registerName("cbProgram:"),
        text("NSWorkspaceDidActivateApplicationNotification"), (id)NULL);
}

/**
 * Append the identifier of the program whose Apple event is being handled.
 * @param out (Buf*) stays empty when macOS does not tell
 * @return (void)
 */
void quick_sender(Buf* out) {
    id center = MSG(id, CLS("NSAppleEventManager"), "sharedAppleEventManager"),
       event  = center ? MSG(id, center, "currentAppleEvent") : NULL,
       who    = event ? MSG(id, event, "attributeDescriptorForKeyword:", SENDER_PID) : NULL;
    int pid   = who ? MSG(i32, who, "int32Value") : 0;
    id from   = pid > 0 ? MSG(id, CLS("NSRunningApplication"),
                              "runningApplicationWithProcessIdentifier:", pid)
                        : NULL;
    id name   = from ? MSG(id, from, "bundleIdentifier") : NULL;
    if (name)
        buf_puts(out, str_c(MSG(const char*, name, "UTF8String")));
}

/**
 * List the programs with windows that run now, but for this one.
 * @param each (void (*)(void* ud, Str id, Str name)) gets the identifier and the name
 * @param ud (void*)
 * @return (void)
 */
void plat_programs(void (*each)(void* ud, Str id, Str name), void* ud) {
    if (!application())
        return;
    id all = MSG(id, workspace(), "runningApplications");
    for (unsigned long i = 0, n = MSG(unsigned long, all, "count"); i < n; i++) {
        id one = MSG(id, all, "objectAtIndex:", i), key = MSG(id, one, "bundleIdentifier"),
           name = MSG(id, one, "localizedName");
        if (key && name && MSG(long, one, "activationPolicy") == 0 &&
            MSG(int, one, "processIdentifier") != getpid())
            each(ud, str_c(MSG(const char*, key, "UTF8String")),
                 str_c(MSG(const char*, name, "UTF8String")));
    }
}

/**
 * Tell whether links open in this browser by the settings of the system.
 * @return (int) 1 yes, 0 no, -1 when this program cannot be the one
 */
int plat_default_browser(void) { return release_is_default(); }

/**
 * Have macOS ask the user whether this is to be the default browser.
 * @return (void)
 */
void plat_default_browser_ask(void) {
    if (!g_unseen)
        release_make_default();
}
