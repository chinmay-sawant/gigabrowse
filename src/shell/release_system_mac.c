#include "release.h"
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <stdio.h>
#include <string.h>
#include <sys/sysctl.h>

/**
 * Name the system and the kind of processor.
 * @param out (char*)
 * @param cap (size_t)
 * @return (void)
 */
void release_system(char* out, size_t cap) {
    char v[32] = "";
    size_t n   = sizeof v;
    sysctlbyname("kern.osproductversion", v, &n, NULL, 0);
    snprintf(out, cap, "macOS %s, %s", v, strchr(notice_platform(), '-') + 1);
}

/**
 * Name the function of ours that holds an address of a report.
 * @param offset (u64)
 * @return (const char*) or NULL
 */
const char* release_symbol(u64 offset) {
    Dl_info info;
    const char* head = (const char*)_dyld_get_image_header(0);
    return dladdr(head + offset, &info) && info.dli_fbase == head ? info.dli_sname : NULL;
}
