#ifndef TEST_BLANK_H
#define TEST_BLANK_H
#include "gfx.h"
#include "os.h"
#include <stdio.h>
#include <unistd.h>

/**
 * Note the pixels of a picture in the file that SUMS names; without it nothing happens.
 * @param name (const char*)
 * @param round (int)
 * @param s (const Surface*) NULL: there is no picture
 * @return (void)
 */
static void blank_note(const char* name, int round, const Surface* s) {
    static FILE* to;
    if (!getenv("SUMS"))
        return;
    if (!to)
        to = fopen(getenv("SUMS"), "w");
    u64 sum = 0;
    for (int y = 0; s && y < s->h; y++)
        for (int x = 0; x < s->w; x++)
            sum = (sum ^ s->px[(size_t)y * (size_t)s->stride + (size_t)x]) * 0x100000001B3ull;
    fprintf(to, "%s %d %016llx\n", name, round, (unsigned long long)sum);
}

/**
 * Run this program twice with the argument "damaged", which has it decode and note, and compare.
 * @param self (const char*) argv[0]
 * @return (int) lines that differ, or -1 when it did not run
 */
static int blank_compare(const char* self) {
    static const char* const fill[2] = {
        "max_malloc_fill_size=1073741824:malloc_fill_byte=17:detect_leaks=0",
        "max_malloc_fill_size=1073741824:malloc_fill_byte=238:detect_leaks=0"};
    Buf sums[2] = {0};
    int code = 0, differ = 0;
    for (int i = 0; i < 2 && !code; i++) {
        char path[64];
        OsChild c;
        snprintf(path, sizeof path, "/tmp/blank-%d-%d.txt", (int)getpid(), i);
        setenv("SUMS", path, 1);
        if (i)
            setenv("MallocPreScribble", "1", 1);
        setenv("ASAN_OPTIONS", fill[i], 1);
        if (!os_spawn((const char* const[]){self, "damaged", NULL}, false, &c))
            return -1;
        while (!os_child_done(&c, 100, &code)) {
        }
        code |= !file_read(path, &sums[i]);
        unlink(path);
    }
    unsetenv("SUMS");
    if (code || sums[0].n != sums[1].n || sums[0].n < 1000)
        return -1;
    for (size_t at = 0; at < sums[0].n;) {
        size_t end = at;
        while (end < sums[0].n && sums[0].p[end] != '\n')
            end++;
        if (memcmp(sums[0].p + at, sums[1].p + at, end - at) && differ++ < 20)
            printf("shows what lay in memory: %.*s\n", (int)(end - at), sums[0].p + at);
        at = end + 1;
    }
    buf_free(&sums[0]);
    buf_free(&sums[1]);
    return differ;
}
#endif
