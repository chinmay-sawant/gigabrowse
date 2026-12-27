#include "package.h"
#include <stdio.h>

#define LIST_HEAD "signed-list 1\n"

/**
 * Tell whether a head says all that it has to.
 * @param h (const ListHead*)
 * @return (bool)
 */
static bool head_ok(const ListHead* h) {
    for (const char* p = h->name; *p; p++)
        if (!(*p >= 'a' && *p <= 'z'))
            return false;
    return h->name[0] && h->serial && h->until > 0;
}

/**
 * Write a list and sign it.
 * @param h (const ListHead*)
 * @param list (Str)
 * @param secret (const u8[32])
 * @param out (Buf*)
 * @return (bool)
 */
bool list_write(const ListHead* h, Str list, const u8 secret[32], Buf* out) {
    Buf t = {0};
    buf_reserve(&t, list.n + 200);
    buf_printf(&t, LIST_HEAD "list %s\nserial %llu\nuntil %lld\n\n", h->name,
               (unsigned long long)h->serial, (long long)h->until);
    buf_puts(&t, list);
    const bool ok = head_ok(h) && signed_write(buf_str(&t), secret, out);
    buf_free(&t);
    return ok;
}

/**
 * Take the next line off a text.
 * @param s (Str*)
 * @param line (Str*) without its end
 * @return (bool) false when there is none
 */
static bool take_line(Str* s, Str* line) {
    const ptrdiff_t end = str_find_ch(*s, '\n');
    if (end < 0)
        return false;
    *line = str_sub(*s, 0, (size_t)end);
    *s    = str_sub(*s, (size_t)end + 1, s->n);
    return true;
}

/**
 * Check the signature of a list and read its head.
 * @param file (Str)
 * @param open (const u8[32])
 * @param out (ListHead*)
 * @param list (Str*) what follows the head, in file
 * @param why (const char**) a static text when it returns false
 * @return (bool)
 */
bool list_read(Str file, const u8 open[32], ListHead* out, Str* list, const char** why) {
    Str s, line;
    *out = (ListHead){0};
    *why = "The list is not signed by the makers of this browser.";
    if (!signed_open(file, open, &s))
        return false;
    *why = "This browser is too old to read the list.";
    if (!str_starts(s, S(LIST_HEAD)))
        return false;
    *why = "The head of the list is damaged.";
    s    = str_sub(s, sizeof LIST_HEAD - 1, s.n);
    while (take_line(&s, &line) && line.n) {
        const ptrdiff_t sp = str_find_ch(line, ' ');
        const Str key = str_sub(line, 0, (size_t)MAX(sp, 0)), v = str_sub(line, key.n + 1, line.n);
        const i64 n = whole_number(v);
        if (str_eq(key, S("list")) && v.n < sizeof out->name && !memchr(v.p, 0, v.n))
            snprintf(out->name, sizeof out->name, STR_FMT, STR_ARG(v));
        else if (str_eq(key, S("serial")) && n > 0)
            out->serial = (u64)n;
        else if (str_eq(key, S("until")) && n > 0)
            out->until = n;
    }
    if (!head_ok(out))
        return false;
    *list = s;
    *why  = NULL;
    return true;
}

/**
 * Decide about a list whose signature is good: that of another list, or an old one, is signed too.
 * @param h (const ListHead*)
 * @param name (const char*) the list that was asked for
 * @param serial (u64) of the one that is here; 0: none
 * @param now (i64) seconds since 1970
 * @return (const char*) why it is refused, or NULL
 */
const char* list_judge(const ListHead* h, const char* name, u64 serial, i64 now) {
    return strcmp(h->name, name) ? "The server sent another list."
           : now > h->until     ? "The list is out of date, or the clock of this computer is wrong."
           : h->serial < serial ? "The list is older than the one that is here."
                                : NULL;
}
