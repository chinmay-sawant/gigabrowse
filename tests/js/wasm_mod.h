#ifndef WASM_MOD_H
#define WASM_MOD_H
#include "../test.h"

static Arena ar;

enum { SEC_TYPE = 1, SEC_IMPORT, SEC_FUNC, SEC_TABLE, SEC_MEM, SEC_GLOBAL, SEC_EXPORT, SEC_START };

enum { SEC_ELEM = 9, SEC_CODE, SEC_DATA, SEC_DCOUNT, SEC_TAG, SEC_COUNT };

typedef struct Mod {
    Buf sec[SEC_COUNT];
    u32 n[SEC_COUNT];
    u32 nfuncs;
} Mod;

/**
 * Append an unsigned LEB128 number.
 * @param b (Buf*)
 * @param v (u32)
 * @return (void)
 */
static void leb(Buf* b, u32 v) {
    for (; v > 127; v >>= 7)
        buf_putc(b, (char)(v | 128));
    buf_putc(b, (char)v);
}

/**
 * Append a value type by letter: i l f d v (numbers), F funcref, x externref.
 * @param b (Buf*)
 * @param c (char)
 * @return (void)
 */
static void type_byte(Buf* b, char c) {
    static const char from[] = "ilfdvFx";
    buf_putc(b, "\x7f\x7e\x7d\x7c\x7b\x70\x6f"[strchr(from, c) - from]);
}

/**
 * Append a raw entry to a section.
 * @param m (Mod*)
 * @param sec (int)
 * @param bytes (Str)
 * @return (void)
 */
static inline void entry(Mod* m, int sec, Str bytes) {
    buf_puts(&m->sec[sec], bytes);
    m->n[sec]++;
}

/**
 * Add a function type like "ii:i" and return its index.
 * @param m (Mod*)
 * @param sig (const char*)
 * @return (u32)
 */
static u32 type(Mod* m, const char* sig) {
    Buf* b          = &m->sec[SEC_TYPE];
    const char* mid = strchr(sig, ':');
    buf_putc(b, 0x60);
    leb(b, (u32)(mid - sig));
    for (const char* p = sig; p < mid; p++)
        type_byte(b, *p);
    leb(b, (u32)strlen(mid + 1));
    for (const char* p = mid + 1; *p; p++)
        type_byte(b, *p);
    return m->n[SEC_TYPE]++;
}

/**
 * Export something under a name; "" exports nothing.
 * @param m (Mod*)
 * @param name (const char*)
 * @param kind (char)
 * @param index (u32)
 * @return (void)
 */
static void export(Mod* m, const char* name, char kind, u32 index) {
    if (!*name)
        return;
    leb(&m->sec[SEC_EXPORT], (u32)strlen(name));
    buf_puts(&m->sec[SEC_EXPORT], str_c(name));
    buf_putc(&m->sec[SEC_EXPORT], kind);
    leb(&m->sec[SEC_EXPORT], index);
    m->n[SEC_EXPORT]++;
}

/**
 * Add and export a function; the body has no end, locals are type letters.
 * @param m (Mod*)
 * @param name (const char*)
 * @param sig (const char*)
 * @param locals (const char*)
 * @param body (Str)
 * @return (void)
 */
static void func(Mod* m, const char* name, const char* sig, const char* locals, Str body) {
    leb(&m->sec[SEC_FUNC], type(m, sig));
    m->n[SEC_FUNC]++;
    Buf b = {0};
    leb(&b, (u32)strlen(locals));
    for (; *locals; locals++) {
        leb(&b, 1);
        type_byte(&b, *locals);
    }
    buf_puts(&b, body);
    buf_putc(&b, 0x0B);
    leb(&m->sec[SEC_CODE], (u32)b.n);
    buf_puts(&m->sec[SEC_CODE], buf_str(&b));
    m->n[SEC_CODE]++;
    buf_free(&b);
    export(m, name, 0, m->nfuncs++);
}

#define FUNC(m, name, sig, locals, body) func(m, name, sig, locals, S(body))

/**
 * Import function `name` of module "m"; before all functions of the module's own.
 * @param m (Mod*)
 * @param name (const char*)
 * @param sig (const char*)
 * @return (void)
 */
static inline void import_func(Mod* m, const char* name, const char* sig) {
    u32 t  = type(m, sig);
    Buf* b = &m->sec[SEC_IMPORT];
    buf_puts(b, S("\1m"));
    leb(b, (u32)strlen(name));
    buf_puts(b, str_c(name));
    buf_putc(b, 0);
    leb(b, t);
    m->n[SEC_IMPORT]++;
    m->nfuncs++;
}

/**
 * Put the sections together and free the builder.
 * @param m (Mod*)
 * @return (Str)
 */
static Str finish(Mod* m) {
    static const u8 order[] = {SEC_TYPE,   SEC_IMPORT, SEC_FUNC,   SEC_TABLE, SEC_MEM,
                               SEC_TAG,    SEC_GLOBAL, SEC_EXPORT, SEC_START, SEC_ELEM,
                               SEC_DCOUNT, SEC_CODE,   SEC_DATA};
    Buf out                 = {0};
    buf_put(&out, "\0asm\1\0\0\0", 8);
    for (size_t i = 0; i < sizeof order; i++) {
        int s = order[i];
        if (!m->n[s])
            continue;
        Buf body = {0};
        if (s != SEC_START && s != SEC_DCOUNT)
            leb(&body, m->n[s]);
        buf_puts(&body, buf_str(&m->sec[s]));
        buf_putc(&out, (char)s);
        leb(&out, (u32)body.n);
        buf_puts(&out, buf_str(&body));
        buf_free(&body);
        buf_free(&m->sec[s]);
    }
    Str r = arena_str(&ar, buf_str(&out));
    buf_free(&out);
    *m = (Mod){0};
    return r;
}

/**
 * A module of n functions; f, the last, calls the one before. The bodies are long enough for
 * several threads.
 * @param n (u32)
 * @param bad (u32) the function that is not valid, or n
 * @return (Str)
 */
static inline Str large(u32 n, u32 bad) {
    Mod m = {0};
    for (u32 i = 0; i < n; i++) {
        Buf b = {0};
        for (u32 k = 0; k < 20; k++)
            buf_puts(&b, S("\x20\0\x41\1\x6A\x21\0"));
        buf_puts(&b, i == bad ? S("\x43\0\0\0\0") : S("\x20\0"));
        if (i && i == n - 1) {
            buf_putc(&b, 0x10);
            leb(&b, i - 1);
        }
        func(&m, i == n - 1 ? "f" : "", "i:i", "", buf_str(&b));
        buf_free(&b);
    }
    return finish(&m);
}
#endif
