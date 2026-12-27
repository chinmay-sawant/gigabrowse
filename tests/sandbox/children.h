#ifndef CHILDREN_H
#define CHILDREN_H
#include "sandbox.h"
#include <stdio.h>
#include <sys/stat.h>

/**
 * Write the path of a program two directories above that of the test.
 * @param test (const char*)
 * @param name (const char*)
 * @param out (char*)
 * @param cap (size_t)
 * @return (void)
 */
static inline void built_program(const char* test, const char* name, char* out, size_t cap) {
    const char* end   = strrchr(test, '/');
    const char* other = strrchr(test, '\\');
    end               = other > end ? other : end;
    const int dir     = end ? (int)(end - test) : 1;
    snprintf(out, cap, "%.*s/../../%s%s", dir, end ? test : ".", name, other ? ".exe" : "");
}

/**
 * Copy the test itself. Where programs are signed the copy is signed so that it cannot run code it
 * wrote, or only as a compiler may.
 * @param test (const char*)
 * @param suffix (const char*) of the name: see find_program in process.c
 * @return (bool)
 */
static inline bool signed_copy(const char* test, const char* suffix) {
    char child[1024];
    Buf bytes = {0};
    snprintf(child, sizeof child, "%s.child%s", test, suffix);
    bool ok = file_read(test, &bytes) && file_write(child, buf_str(&bytes)) && !chmod(child, 0755);
#ifdef __APPLE__
    char harden[1024], line[2100];
    built_program(test, "harden", harden, sizeof harden);
    snprintf(line, sizeof line, "\"%s\" \"%s\"%s", harden, child,
             !strcmp(suffix, "-jit") ? " --jit" : "");
    ok = ok && system(line) == 0;
#endif
    buf_free(&bytes);
    return ok;
}

/**
 * Start children from copies of the test itself: others are refused.
 * @param test (const char*)
 * @return (bool)
 */
static inline bool use_own_copy(const char* test) {
    char child[1024];
    snprintf(child, sizeof child, "%s.child", test);
    sandbox_set_program(child);
    return signed_copy(test, "") && signed_copy(test, "-jit") && signed_copy(test, "-net");
}

/**
 * Start children from that program from now on.
 * @param test (const char*)
 * @param name (const char*)
 * @return (void)
 */
static inline void use_program(const char* test, const char* name) {
    char path[1024];
    built_program(test, name, path, sizeof path);
    sandbox_set_program(path);
}
#endif
