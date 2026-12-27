#include "base.h"
#include <windows.h>

/**
 * Find bytes in bytes.
 * @param hay (const void*)
 * @param n (size_t)
 * @param needle (const void*)
 * @param m (size_t)
 * @return (void*) the first place, or NULL
 */
void* memmem(const void* hay, size_t n, const void* needle, size_t m) {
    const u8 *p = hay, *q = needle;
    u8 skip[256];
    if (!m)
        return (void*)p;
    if (n < m)
        return NULL;
    if (m == 1)
        return memchr(p, q[0], n);
    const size_t most = MIN(m, 255);
    memset(skip, (int)most, sizeof skip);
    for (size_t i = m - most; i + 1 < m; i++)
        skip[q[i]] = (u8)(m - 1 - i);
    for (const u8* last = p + (n - m); p <= last; p += skip[p[m - 1]])
        if (p[m - 1] == q[m - 1] && p[0] == q[0] && !memcmp(p, q, m))
            return (void*)p;
    return NULL;
}

/**
 * Find a text in another, letters of ASCII in either case.
 * @param hay (const char*)
 * @param needle (const char*)
 * @return (char*) the first place, or NULL
 */
char* strcasestr(const char* hay, const char* needle) {
    size_t m = strlen(needle);
    for (;; hay++) {
        size_t i = 0;
        while (i < m && ch_lower((u8)hay[i]) == ch_lower((u8)needle[i]))
            i++;
        if (i == m)
            return (char*)hay;
        if (!*hay)
            return NULL;
    }
}

/**
 * Set a variable of the environment.
 * @param name (const char*)
 * @param value (const char*)
 * @param replace (int) 0 leaves one that is set as it is
 * @return (int) 0 when done
 */
int setenv(const char* name, const char* value, int replace) {
    return !replace && getenv(name) ? 0 : _putenv_s(name, value);
}

/**
 * Take a variable out of the environment.
 * @param name (const char*)
 * @return (int) 0 when done
 */
int unsetenv(const char* name) { return _putenv_s(name, ""); }

/**
 * Have a function that knows the years 1970 to 3000 work for any year: dates and weekdays come
 * again every 400 years.
 * @param t (struct tm*)
 * @param f (time_t (*)(struct tm*))
 * @return (time_t) -1 when there is no such time
 */
static time_t any_year(struct tm* t, time_t (*f)(struct tm*)) {
    int ages = t->tm_year < 71     ? (t->tm_year - 470) / 400
               : t->tm_year > 1000 ? t->tm_year / 400
                                   : 0;
    t->tm_year -= ages * 400;
    time_t s = f(t);
    t->tm_year += ages * 400;
    return s == -1 ? -1 : s + ages * (time_t)146097 * 86400;
}

/**
 * Return the time that a date and a time of day in UTC mean.
 * @param t (struct tm*)
 * @return (time_t)
 */
time_t timegm(struct tm* t) { return any_year(t, _mkgmtime64); }

/**
 * Write a moment as a date in UTC.
 * @param t (const time_t*)
 * @param out (struct tm*)
 * @return (struct tm*) out, or NULL
 */
struct tm* gmtime_r(const time_t* t, struct tm* out) { return gmtime_s(out, t) ? NULL : out; }

/**
 * Return the time that a date and a time of day here mean.
 * @param t (struct tm*)
 * @return (time_t)
 */
time_t mktime_any(struct tm* t) { return any_year(t, _mktime64); }

/**
 * Cut the next piece off a text.
 * @param s (char**) moves on behind the piece, NULL after the last
 * @param ends (const char*) the characters that end one
 * @return (char*) NULL when nothing is left
 */
char* strsep(char** s, const char* ends) {
    char* from = *s;
    if (from) {
        *s = strpbrk(from, ends);
        if (*s)
            *(*s)++ = 0;
    }
    return from;
}

/**
 * Append a text to another in a buffer.
 * @param to (char*)
 * @param from (const char*)
 * @param cap (size_t) of the buffer
 * @return (size_t) how long it would have become
 */
size_t strlcat(char* to, const char* from, size_t cap) {
    size_t n = strnlen(to, cap), m = strlen(from);
    if (n < cap) {
        size_t k = MIN(m, cap - n - 1);
        memcpy(to + n, from, k);
        to[n + k] = 0;
    }
    return n + m;
}

#undef clock_gettime

/**
 * Read a clock; the date as finely as the others.
 * @param clock (clockid_t)
 * @param t (struct timespec*)
 * @return (int) 0, or -1 for a clock that is not there
 */
int clock_gettime_fine(clockid_t clock, struct timespec* t) {
    static const u64 to_1970 = 116444736000000000;
    FILETIME f;
    if (clock != CLOCK_REALTIME)
        return clock_gettime(clock, t);
    GetSystemTimePreciseAsFileTime(&f);
    u64 at = ((u64)f.dwHighDateTime << 32 | f.dwLowDateTime) - to_1970;
    *t     = (struct timespec){(time_t)(at / 10000000), (long)(at % 10000000 * 100)};
    return 0;
}
