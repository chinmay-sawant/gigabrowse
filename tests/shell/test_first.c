#include "../../src/shell/cocoa.c"
#pragma clang diagnostic ignored "-Wunused-function"
#include "hidden.h"
#include "../test.h"
#include "../scratch.h"
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <unistd.h>

static atomic_int g_asks;
static atomic_bool g_quiet;

/**
 * Count one thing that makes the system ask, and say on stderr what it was.
 * @param what (const char*)
 * @return (void)
 */
static void asks(const char* what) {
    atomic_fetch_add(&g_asks, 1);
    if (!atomic_load(&g_quiet))
        fprintf(stderr, "a first start asks: %s\n", what);
}

/**
 * Count a file in a folder that macOS guards: the user is asked when a program opens one there.
 * @param path (const char*)
 * @return (void)
 */
static void opened(const char* path) {
    static const char* const guarded[] = {"/Desktop",
                                          "/Documents",
                                          "/Downloads",
                                          "/Pictures",
                                          "/Movies",
                                          "/Music",
                                          "/Library/Keychains",
                                          "/Library/Containers",
                                          "/Library/Group Containers",
                                          "/Library/Mobile Documents"};
    if (strncmp(path, "/System/", 8) == 0)
        return;
    for (size_t i = 0; i < ARRAY_LEN(guarded); i++)
        if (strstr(path, guarded[i])) {
            asks(path);
            return;
        }
}

/**
 * Stand in for the system's open(): look at the path, then open it.
 * @param path (const char*)
 * @param flags (int)
 * @return (int)
 */
int open(const char* path, int flags, ...) {
    opened(path);
    int mode = 0;
    if (flags & O_CREAT) {
        va_list a;
        va_start(a, flags);
        mode = va_arg(a, int);
        va_end(a);
    }
    int (*real)(const char*, int, ...) = dlsym(RTLD_NEXT, "open");
    return real(path, flags, mode);
}

/**
 * Stand in for the system's fopen(): look at the path, then open it.
 * @param path (const char*)
 * @param mode (const char*)
 * @return (FILE*)
 */
FILE* fopen(const char* path, const char* mode) {
    opened(path);
    FILE* (*real)(const char*, const char*) = dlsym(RTLD_NEXT, "fopen");
    return real(path, mode);
}

/**
 * Stand in for the system's opendir(): look at the path, then open it.
 * @param path (const char*)
 * @return (DIR*)
 */
DIR* opendir(const char* path) {
    opened(path);
#ifdef __x86_64__
    DIR* (*real)(const char*) = dlsym(RTLD_NEXT, "opendir$INODE64");
#else
    DIR* (*real)(const char*) = dlsym(RTLD_NEXT, "opendir");
#endif
    return real(path);
}

/**
 * Stand in for the system's dlopen(): count the frameworks whose use begins with a question.
 * @param path (const char*)
 * @param mode (int)
 * @return (void*)
 */
void* dlopen(const char* path, int mode) {
    static const char* const asking[] = {
        "LocalAuthentication", "UserNotifications", "AVFoundation",
        "CoreLocation",        "Contacts",          "ScreenCaptureKit"};
    for (size_t i = 0; path && i < ARRAY_LEN(asking); i++)
        if (strstr(path, asking[i]))
            asks(path);
    void* (*real)(const char*, int) = dlsym(RTLD_NEXT, "dlopen");
    return real(path, mode);
}

#define KEYCHAIN(name)                                                                             \
    int name(const void* a, const void* b);                                                        \
    int name(const void* a, const void* b) {                                                       \
        UNUSED(a);                                                                                 \
        UNUSED(b);                                                                                 \
        asks(#name);                                                                               \
        return -25300;                                                                             \
    }
KEYCHAIN(SecItemCopyMatching)
KEYCHAIN(SecItemAdd)
KEYCHAIN(SecItemUpdate)
KEYCHAIN(SecItemDelete)
KEYCHAIN(SecKeychainOpen)
KEYCHAIN(SecKeychainUnlock)
KEYCHAIN(SecKeychainCopyDefault)
KEYCHAIN(SecKeychainCreate)
KEYCHAIN(SecKeychainSetUserInteractionAllowed)

/**
 * Stand in for a method that puts something on the screen for the user to answer.
 * @param self (id)
 * @param c (SEL)
 * @return (long) no button
 */
static long method_asks(id self, SEL c) {
    UNUSED(self);
    asks(sel_getName(c));
    return 0;
}

/**
 * Stand in for a method that takes the screen or the focus and is none of the questions.
 * @param self (id)
 * @param c (SEL)
 * @return (void)
 */
static void method_does_nothing(id self, SEL c) {
    UNUSED(self);
    UNUSED(c);
}

/**
 * Put the stand-ins into the classes of AppKit.
 * @return (void)
 */
static void stand_in(void) {
    static const struct {
        const char *cls, *sel;
        bool meta;
    } m[] = {
        {"NSAlert", "runModal", false},
        {"NSAlert", "beginSheetModalForWindow:completionHandler:", false},
        {"NSSavePanel", "runModal", false},
        {"NSSavePanel", "beginSheetModalForWindow:completionHandler:", false},
        {"NSOpenPanel", "runModal", false},
        {"NSOpenPanel", "beginSheetModalForWindow:completionHandler:", false},
        {"NSApplication", "runModalForWindow:", false},
        {"NSApplication", "requestUserAttention:", false},
        {"NSEvent", "addGlobalMonitorForEventsMatchingMask:handler:", true},
        {"NSWorkspace", "openURL:", false},
        {"NSWorkspace", "openURL:configuration:completionHandler:", false},
        {"NSWorkspace",
         "setDefaultApplicationAtURL:toOpenURLsWithScheme:completionHandler:", false},
    };

    for (size_t i = 0; i < ARRAY_LEN(m); i++) {
        Class c = objc_getClass(m[i].cls);
        CHECK(c != NULL);
        SEL s      = sel_registerName(m[i].sel);
        Method old = m[i].meta ? class_getClassMethod(c, s) : class_getInstanceMethod(c, s);
        CHECK(old != NULL);
        if (old)
            class_replaceMethod(m[i].meta ? object_getClass((id)c) : c, s, (IMP)method_asks,
                                method_getTypeEncoding(old));
    }
    class_replaceMethod(objc_getClass("NSApplication"),
                        sel_registerName("activateIgnoringOtherApps:"), (IMP)method_does_nothing,
                        "v@:c");
}

/**
 * Check that the stand-ins do count, or the test would prove nothing.
 * @param home (const char*)
 * @return (void)
 */
static void counters_count(const char* home) {
    atomic_store(&g_quiet, true);
    int n = atomic_load(&g_asks);
    char path[200];
    snprintf(path, sizeof path, "%s/Downloads/x", home);
    Buf b = {0};
    CHECK(!file_read(path, &b));
    buf_free(&b);
    CHECK(atomic_load(&g_asks) == ++n);
    MSG(long, NEW("NSAlert"), "runModal");
    CHECK(atomic_load(&g_asks) == ++n);
    CHECK(SecItemCopyMatching(NULL, NULL) == -25300);
    CHECK(atomic_load(&g_asks) == ++n);
}

/**
 * Walk through the questions of the welcome and the pages a new user sees first.
 * @param w (Win*)
 * @return (void)
 */
static void look_around(Win* w) {
    static const char* const pages[] = {
        "about:welcome?step=1", "about:welcome?step=2", "about:welcome?step=3",
        "about:welcome?step=4", "about:import",         "about:settings",
        "about:shortcuts",      "about:downloads",      "about:newtab"};
    for (size_t i = 0; i < ARRAY_LEN(pages); i++) {
        win_navigate(w, str_c(pages[i]));
        hid_run(150);
        CHECK(win_tab(w)->page && !win_tab(w)->loading);
        CHECK(atomic_load(&g_asks) == 0);
    }
    win_command(w, CMD_LOCATION);
    for (const char* s = "news"; *s; s++)
        hid_key(w, 0, (char[2]){*s, 0}, 0, false);
    hid_run(100);
    hid_key(w, 53, "\x1b", 0, false);
    hid_key(w, 53, "\x1b", 0, false);
    win_command(w, CMD_NEW_TAB);
    hid_run(100);
    CHECK(atomic_load(&g_asks) == 0);
}

/**
 * Test that a first start with an empty home folder asks for nothing.
 * @return (int)
 */
int main(void) {
    alarm(60);
    char home[] = "/tmp/test_first.XXXXXX";
    CHECK(mkdtemp(home) != NULL);
    CHECK(setenv("HOME", home, 1) == 0);
    char* dir = profile_default_dir();
    CHECK(strncmp(dir, home, strlen(home)) == 0);
    bool busy;
    CHECK(app_init(dir, false, &busy));
    CHECK(app.prof.fresh);
    stand_in();
    hid_start();
    did_launch(NULL, NULL, NULL);
    CHECK(app.wins.n == 1);
    Win* w = app.wins.p[0];
    win_set_key(w, true);
    hid_run(1500);
    render(w->plat);
    CHECK_STR(str_c(win_tab(w)->url), S("about:welcome"));
    CHECK(atomic_load(&g_asks) == 0);
    look_around(w);
    counters_count(home);
    running = false;
    app_free();
    free(dir);
    CHECK(scratch_free(home));
    TEST_DONE();
}
