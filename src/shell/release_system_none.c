#include "os.h"
#include "release.h"
#include <stdio.h>

/**
 * Fill in the version; no server is named.
 * @return (void)
 */
void release_load(void) {
    snprintf(release_info.version, sizeof release_info.version, "%s", APP_VERSION);
}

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
 * Know no function: names are in the file of symbols, not in the program.
 * @param offset (u64)
 * @return (const char*)
 */
const char* release_symbol(u64 offset) { return NULL; }
