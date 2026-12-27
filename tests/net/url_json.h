#ifndef URL_JSON_H
#define URL_JSON_H
#include "../test.h"

typedef enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ } JKind;

typedef struct J {
    JKind kind;
    Str s;
    f64 num;
    struct J* kids;
    Str* keys;
    size_t n;
} J;

/**
 * Skip white space.
 * @param p (const char**)
 * @return (void)
 */
static void jws(const char** p) {
    while (ch_ws(**p))
        (*p)++;
}

/**
 * Read a JSON string at *p into the arena.
 * @param a (Arena*)
 * @param p (const char**)
 * @return (Str)
 */
static Str jstr(Arena* a, const char** p) {
    Buf b = {0};
    for ((*p)++; **p != '"'; (*p)++) {
        if (**p != '\\') {
            buf_putc(&b, **p);
            continue;
        }
        char c = *++*p;
        if (c != 'u') {
            buf_putc(&b, c == 'n'   ? '\n'
                         : c == 't' ? '\t'
                         : c == 'r' ? '\r'
                         : c == 'b' ? '\b'
                         : c == 'f' ? '\f'
                                    : c);
            continue;
        }
        u32 v = 0, w = 0;
        for (int i = 0; i < 4; i++)
            v = v * 16 + (u32)ch_hex(*++*p);
        if (v >= 0xD800 && v < 0xDC00 && (*p)[1] == '\\' && (*p)[2] == 'u') {
            for (int i = 0; i < 4; i++)
                w = w * 16 + (u32)ch_hex((*p)[3 + i]);
            if (w >= 0xDC00 && w < 0xE000) {
                v = 0x10000 + ((v - 0xD800) << 10) + (w - 0xDC00);
                *p += 6;
            }
        }
        buf_put_cp(&b, v);
    }
    (*p)++;
    Str s = arena_str(a, b.n ? buf_str(&b) : S(""));
    buf_free(&b);
    return s;
}

/**
 * Read one JSON value into the arena; the input is trusted test data.
 * @param a (Arena*)
 * @param p (const char**)
 * @return (J)
 */
static J jparse(Arena* a, const char** p) {
    J j = {0};
    jws(p);
    if (**p == '"') {
        j.kind = J_STR;
        j.s    = jstr(a, p);
    } else if (**p == '[' || **p == '{') {
        bool obj   = *(*p)++ == '{';
        VEC(J) v   = {0};
        VEC(Str) k = {0};
        j.kind     = obj ? J_OBJ : J_ARR;
        for (jws(p); **p != ']' && **p != '}'; jws(p)) {
            if (obj) {
                vec_push(&k, jstr(a, p));
                jws(p);
                (*p)++;
            }
            J x = jparse(a, p);
            vec_push(&v, x);
            jws(p);
            if (**p == ',')
                (*p)++;
        }
        (*p)++;
        j.n    = v.n;
        j.kids = arena_array(a, J, v.n + 1);
        j.keys = arena_array(a, Str, v.n + 1);
        if (v.n)
            memcpy(j.kids, v.p, v.n * sizeof(J));
        if (k.n)
            memcpy(j.keys, k.p, k.n * sizeof(Str));
        vec_free(&v);
        vec_free(&k);
    } else if (**p == 't') {
        j.kind = J_BOOL;
        j.num  = 1;
        *p += 4;
    } else if (**p == 'f') {
        j.kind = J_BOOL;
        *p += 5;
    } else if (**p == 'n')
        *p += 4;
    else {
        char* e;
        j.kind = J_NUM;
        j.num  = strtod(*p, &e);
        *p     = e;
    }
    return j;
}

/**
 * Return the member of an object by key, or NULL.
 * @param o (const J*)
 * @param key (const char*)
 * @return (const J*)
 */
static const J* jget(const J* o, const char* key) {
    for (size_t i = 0; i < o->n; i++)
        if (str_eq(o->keys[i], str_c(key)))
            return &o->kids[i];
    return NULL;
}

/**
 * Returns an empty array (and records a failure) when the file is missing.
 * @param a (Arena*)
 * @param path (const char*)
 * @return (J)
 */
static J jload(Arena* a, const char* path) {
    Buf b   = {0};
    J j     = {.kind = J_ARR};
    bool ok = file_read(path, &b);
    CHECK(ok);
    if (ok) {
        buf_putc(&b, 0);
        const char* p = b.p;
        j             = jparse(a, &p);
    }
    buf_free(&b);
    return j;
}
#endif
