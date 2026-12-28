#include "release.h"
#include "os.h"
#include <stdio.h>

/**
 * List no places.
 * @param context (void*)
 * @param out (uintptr_t*)
 * @param max (int)
 * @return (int)
 */
int release_frames(void* context, uintptr_t* out, int max) { return 0; }

/**
 * Learn no libraries.
 * @return (void)
 */
void release_images(void) {}

/**
 * Say that builds have no number.
 * @param out (char[33])
 * @return (void)
 */
void release_build(char out[33]) { snprintf(out, 33, "0"); }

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
