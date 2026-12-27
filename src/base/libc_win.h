#ifndef BASE_LIBC_WIN_H
#define BASE_LIBC_WIN_H
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

void* memmem(const void* hay, size_t n, const void* needle, size_t m);
char* strcasestr(const char* hay, const char* needle);
char* strsep(char** s, const char* ends);
size_t strlcat(char* to, const char* from, size_t cap);
FILE* fopen_utf8(const char* path, const char* mode);
#define fopen fopen_utf8
int setenv(const char* name, const char* value, int replace);
int unsetenv(const char* name);
struct tm* gmtime_r(const time_t* t, struct tm* out);
#ifndef EDQUOT
#define EDQUOT 122
#endif
time_t timegm(struct tm* t);
time_t mktime_any(struct tm* t);
#define mktime mktime_any
int clock_gettime_fine(clockid_t clock, struct timespec* t);
#define clock_gettime clock_gettime_fine
#endif
