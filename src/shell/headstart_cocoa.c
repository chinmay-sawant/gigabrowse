#include "shell.h"
#include "text.h"
#include "objc.h"
#include <dlfcn.h>
#include <pthread.h>

/**
 * Look a function of a framework up that is loaded already, but not linked with.
 * @param name (const char*)
 * @return (void*) or NULL
 */
static void* loaded(const char* name) { return dlsym(RTLD_DEFAULT, name); }

/**
 * Have the drivers of the graphics chips loaded, which the window asks for.
 * @return (void)
 */
static void load_drivers(void) {
    CFTypeRef (*devices)(void) = (CFTypeRef (*)(void))loaded("MTLCopyAllDevices");
    CFTypeRef all              = devices ? devices() : NULL;
    if (all)
        CFRelease(all);
}

/**
 * Have the lists of picture formats and the converter of colors ready, for the title bar.
 * @return (void)
 */
static void load_pictures(void) {
    CFArrayRef (*types)(void) = (CFArrayRef (*)(void))loaded("CGImageSourceCopyTypeIdentifiers");
    CFArrayRef all            = types ? types() : NULL;
    if (all)
        CFRelease(all);
    CGColorSpaceRef gray = CGColorSpaceCreateWithName(kCGColorSpaceGenericGrayGamma2_2),
                    rgb  = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGColorRef from      = CGColorCreate(gray, (CGFloat[]){.5, 1});
    CGColorRelease(
        CGColorCreateCopyByMatchingToColorSpace(rgb, kCGRenderingIntentDefault, from, NULL));
    CGColorRelease(from);
    CGColorSpaceRelease(gray);
    CGColorSpaceRelease(rgb);
}

/**
 * Have the frameworks loaded that AppKit takes in for the main menu, whoever the application is.
 * @return (void)
 */
static void load_frameworks(void) {
    static const char* const paths[] = {
        "/System/Library/PrivateFrameworks/WritingToolsUI.framework/WritingToolsUI",
        "/System/Library/Frameworks/AppIntents.framework/AppIntents"};
    for (size_t i = 0; i < ARRAY_LEN(paths); i++)
        dlopen(paths[i], RTLD_LAZY);
}

/**
 * Thread: do all of it.
 * @param arg (void*) unused
 * @return (void*)
 */
static void* run(void* arg) {
    UNUSED(arg);
    text_find_fonts();
    load_drivers();
    load_pictures();
    load_frameworks();
    return NULL;
}

/**
 * Begin with what the first window will need, on a thread of its own.
 * @return (void)
 */
void headstart_begin(void) {
    pthread_t t;
    if (pthread_create(&t, NULL, run, NULL) == 0)
        pthread_detach(t);
}
