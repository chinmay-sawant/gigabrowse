#include "internal.h"

/**
 * Return the first value of a header, borrowed; a NULL Str when it is absent.
 * @param h (const Headers*)
 * @param name (Str)
 * @return (Str)
 */
Str headers_get(const Headers* h, Str name) {
    for (size_t i = 0; i < h->n; i++)
        if (str_ieq(h->p[i].name, name))
            return h->p[i].value;
    return (Str){0};
}

/**
 * Append all values of a header joined with ", ".
 * @param h (const Headers*)
 * @param name (Str)
 * @param out (Buf*)
 * @return (void)
 */
void headers_get_all(const Headers* h, Str name, Buf* out) {
    bool first = true;
    for (size_t i = 0; i < h->n; i++) {
        if (!str_ieq(h->p[i].name, name))
            continue;
        if (!first)
            buf_puts(out, S(", "));
        buf_puts(out, h->p[i].value);
        first = false;
    }
}

/**
 * Return a malloc'd copy of s.
 * @param s (Str)
 * @return (Str)
 */
static Str own(Str s) { return (Str){str_dupz(s), s.n}; }

/**
 * Append a header with copies of name and value, keeping others of that name.
 * @param h (Headers*)
 * @param name (Str)
 * @param value (Str)
 * @return (void)
 */
void headers_add(Headers* h, Str name, Str value) {
    vec_push(h, ((Header){own(name), own(value)}));
}

/**
 * Free the name and value of one header.
 * @param e (Header*)
 * @return (void)
 */
static void entry_free(Header* e) {
    free((char*)e->name.p);
    free((char*)e->value.p);
}

/**
 * Drop every `name` at index >= from.
 * @param h (Headers*)
 * @param name (Str)
 * @param from (size_t)
 * @return (void)
 */
static void remove_from(Headers* h, Str name, size_t from) {
    size_t w  = from;
    char* key = str_dupz(name);
    for (size_t i = from; i < h->n; i++) {
        if (str_ieq(h->p[i].name, str_n(key, name.n)))
            entry_free(&h->p[i]);
        else
            h->p[w++] = h->p[i];
    }
    h->n = MIN(h->n, w);
    free(key);
}

/**
 * Give a header exactly one value: replaces the first in place, removes the rest, else appends.
 * @param h (Headers*)
 * @param name (Str)
 * @param value (Str)
 * @return (void)
 */
void headers_set(Headers* h, Str name, Str value) {
    size_t i = 0;
    while (i < h->n && !str_ieq(h->p[i].name, name))
        i++;
    if (i == h->n) {
        headers_add(h, name, value);
        return;
    }
    Str v = own(value);
    remove_from(h, name, i + 1);
    free((char*)h->p[i].value.p);
    h->p[i].value = v;
}

/**
 * Remove every header of that name.
 * @param h (Headers*)
 * @param name (Str)
 * @return (void)
 */
void headers_del(Headers* h, Str name) { remove_from(h, name, 0); }

/**
 * Free all headers and leave an empty list.
 * @param h (Headers*)
 * @return (void)
 */
void headers_free(Headers* h) {
    for (size_t i = 0; i < h->n; i++)
        entry_free(&h->p[i]);
    vec_free(h);
}

/**
 * Tell whether s is a non-empty RFC 9110 token.
 * @param s (Str)
 * @return (bool)
 */
bool header_name_ok(Str s) {
    for (size_t i = 0; i < s.n; i++) {
        u8 c = (u8)s.p[i];
        if (!ch_alpha(c) && !ch_digit(c) && (!c || !strchr("!#$%&'*+-.^_`|~", c)))
            return false;
    }
    return s.n > 0;
}

/**
 * Tell whether c is HTTP whitespace: space, tab, CR or LF.
 * @param c (char)
 * @return (bool)
 */
static bool http_ws(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

/**
 * Tell whether s has no NUL, CR or LF and no whitespace at either end.
 * @param s (Str)
 * @return (bool)
 */
bool header_value_ok(Str s) {
    for (size_t i = 0; i < s.n; i++)
        if (!s.p[i] || s.p[i] == '\r' || s.p[i] == '\n')
            return false;
    return !s.n || (!http_ws(s.p[0]) && !http_ws(s.p[s.n - 1]));
}

/**
 * Strip HTTP whitespace from both ends.
 * @param s (Str)
 * @return (Str)
 */
Str http_trim(Str s) {
    while (s.n && http_ws(s.p[0])) {
        s.p++;
        s.n--;
    }
    while (s.n && http_ws(s.p[s.n - 1]))
        s.n--;
    return s;
}

/**
 * Call cb for each comma-separated part, trimmed; commas inside quoted strings do not split.
 * @param in (Str)
 * @param cb (void (*)(void* ud, Str v))
 * @param ud (void*)
 * @return (void)
 */
void header_value_split(Str in, void (*cb)(void* ud, Str v), void* ud) {
    for (size_t i = 0, from = 0;; i++) {
        if (i < in.n && in.p[i] == '"') {
            for (i++; i < in.n && in.p[i] != '"'; i++)
                if (in.p[i] == '\\')
                    i++;
            continue;
        }
        if (i < in.n && in.p[i] != ',')
            continue;
        Str v = str_sub(in, from, i);
        while (v.n && (v.p[0] == ' ' || v.p[0] == '\t')) {
            v.p++;
            v.n--;
        }
        while (v.n && (v.p[v.n - 1] == ' ' || v.p[v.n - 1] == '\t'))
            v.n--;
        cb(ud, v);
        if (i >= in.n)
            return;
        from = i + 1;
    }
}

/**
 * Fetch "get, decode, and split": cb gets each part of the combined value, borrowed.
 * @param h (const Headers*)
 * @param name (Str)
 * @param cb (void (*)(void* ud, Str v))
 * @param ud (void*)
 * @return (void)
 */
void headers_split(const Headers* h, Str name, void (*cb)(void* ud, Str v), void* ud) {
    if (!headers_get(h, name).p)
        return;
    Buf b = {0};
    headers_get_all(h, name, &b);
    header_value_split(buf_str(&b), cb, ud);
    buf_free(&b);
}

typedef struct First {
    bool seen, nosniff;
} First;

/**
 * Remember whether the first list member is "nosniff".
 * @param ud (void*)
 * @param v (Str)
 * @return (void)
 */
static void first_value(void* ud, Str v) {
    First* f = ud;
    if (!f->seen)
        *f = (First){true, str_ieq(v, S("nosniff"))};
}

/**
 * Fetch "determine nosniff" from X-Content-Type-Options.
 * @param h (const Headers*)
 * @return (bool)
 */
bool headers_nosniff(const Headers* h) {
    First f = {0};
    headers_split(h, S("X-Content-Type-Options"), first_value, &f);
    return f.nosniff;
}
