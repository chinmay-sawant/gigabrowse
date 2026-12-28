#include "internal.h"
#include <stdio.h>

/**
 * Change path to that of an open file, which the new process has as well until its program runs.
 * @param which (size_t)
 * @param file (int) -1: nothing was made for earlier ones
 * @param path (char*)
 * @param cap (size_t)
 * @return (void)
 */
void sb_sys_again(size_t which, int file, char* path, size_t cap) {
    if (file >= 0)
        snprintf(path, cap, "/proc/self/fd/%d", file);
}
