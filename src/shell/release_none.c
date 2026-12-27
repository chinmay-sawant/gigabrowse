#include "release.h"
#include "os.h"
#include <stdio.h>

ReleaseInfo release_info;

/**
 * Fill in the version; no server is named.
 * @return (void)
 */
void release_load(void) {
    snprintf(release_info.version, sizeof release_info.version, "%s", APP_VERSION);
}

/**
 * List no places.
 * @param context (void*)
 * @param out (uintptr_t*)
 * @param max (int)
 * @return (int)
 */
int release_frames(void* context, uintptr_t* out, int max) { return 0; }

/**
 * Know no library.
 * @param at (uintptr_t)
 * @param offset (u64*)
 * @return (const char*)
 */
const char* release_image(uintptr_t at, u64* offset) { return NULL; }

/**
 * Learn no libraries.
 * @return (void)
 */
void release_images(void) {}

/**
 * Know no function.
 * @param offset (u64)
 * @return (const char*)
 */
const char* release_symbol(u64 offset) { return NULL; }

/**
 * Say that builds have no number.
 * @param out (char[33])
 * @return (void)
 */
void release_build(char out[33]) { snprintf(out, 33, "0"); }

/**
 * Name the system and the kind of processor.
 * @param out (char*)
 * @param cap (size_t)
 * @return (void)
 */
void release_system(char* out, size_t cap) {
    Buf b = {0};
    os_describe(&b);
    snprintf(out, cap, STR_FMT, STR_ARG(buf_str(&b)));
    buf_free(&b);
}

/**
 * Say that this cannot be the default browser.
 * @return (int)
 */
int release_is_default(void) { return -1; }

/**
 * Do nothing.
 * @return (void)
 */
void release_make_default(void) {}
