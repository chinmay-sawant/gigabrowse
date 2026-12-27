#include "cbor.h"

/**
 * Write the first bytes of an item.
 * @param b (Buf*)
 * @param major (u8)
 * @param n (u64)
 * @return (void)
 */
void cbor_head(Buf* b, u8 major, u64 n) {
    const int bytes = n < 24 ? 0 : n <= 0xFF ? 1 : n <= 0xFFFF ? 2 : n <= 0xFFFFFFFF ? 4 : 8;
    const u8 low    = bytes == 0 ? (u8)n : bytes == 1 ? 24 : bytes == 2 ? 25 : bytes == 4 ? 26 : 27;
    buf_putc(b, (char)(major << 5 | low));
    for (int i = bytes; i-- > 0;)
        buf_putc(b, (char)(n >> (8 * i)));
}

/**
 * Write a number.
 * @param b (Buf*)
 * @param v (i64)
 * @return (void)
 */
void cbor_int(Buf* b, i64 v) { cbor_head(b, v < 0, v < 0 ? ~(u64)v : (u64)v); }

/**
 * Write a string of bytes.
 * @param b (Buf*)
 * @param s (Str)
 * @return (void)
 */
void cbor_bytes(Buf* b, Str s) {
    cbor_head(b, 2, s.n);
    buf_puts(b, s);
}

/**
 * Write text.
 * @param b (Buf*)
 * @param s (Str)
 * @return (void)
 */
void cbor_texts(Buf* b, Str s) {
    cbor_head(b, 3, s.n);
    buf_puts(b, s);
}

/**
 * Write text that is a constant.
 * @param b (Buf*)
 * @param z (const char*)
 * @return (void)
 */
void cbor_text(Buf* b, const char* z) { cbor_texts(b, str_c(z)); }

/**
 * Write true or false.
 * @param b (Buf*)
 * @param v (bool)
 * @return (void)
 */
void cbor_bool(Buf* b, bool v) { buf_putc(b, v ? (char)0xF5 : (char)0xF4); }

/**
 * Take one item off the front.
 * @param in (Str*)
 * @param out (Cbor*)
 * @param depth (int) of arrays and maps around it
 * @return (bool)
 */
static bool take(Str* in, Cbor* out, int depth) {
    enum { DEEP = 8 };

    const Str from = *in;
    *out           = (Cbor){0};
    if (!in->n || depth > DEEP)
        return false;
    const u8 first = (u8)in->p[0], major = first >> 5, low = first & 31;
    u64 n     = low;
    size_t at = 1;
    if (low >= 24) {
        const size_t more = low < 28 ? (size_t)1 << (low - 24) : 99;
        if (more > 8 || in->n < 1 + more)
            return false;
        n = 0;
        for (; at <= more; at++)
            n = n << 8 | (u8)in->p[at];
    }
    if (n > INT64_MAX)
        return false;
    static const u8 kinds[] = {CB_UINT, CB_NEG, CB_BYTES, CB_TEXT, CB_ARRAY, CB_MAP, 0, CB_OTHER};
    out->kind               = (CborKind)kinds[major];
    out->n                  = (i64)n;
    *in                     = str_sub(*in, at, in->n);
    if (major == 1)
        out->n = -1 - (i64)n;
    if (major == 2 || major == 3) {
        if (n > in->n)
            return false;
        out->s = str_sub(*in, 0, n);
        *in    = str_sub(*in, n, in->n);
    } else if (major == 4 || major == 5) {
        const Str inner = *in;
        if (n > in->n)
            return false;
        for (u64 i = 0; i < n * (major - 3); i++) {
            Cbor one;
            if (!take(in, &one, depth + 1))
                return false;
        }
        out->s = str_sub(inner, 0, inner.n - in->n);
    } else if (major == 7 && (low == 20 || low == 21)) {
        out->kind = CB_BOOL;
        out->n    = low == 21;
    }
    out->all = str_sub(from, 0, from.n - in->n);
    return out->kind != CB_NONE;
}

/**
 * Take one item off the front.
 * @param in (Str*)
 * @param out (Cbor*)
 * @return (bool)
 */
bool cbor_next(Str* in, Cbor* out) { return take(in, out, 0); }

/**
 * Read the first item.
 * @param in (Str)
 * @return (Cbor) kind CB_NONE when it is damaged
 */
Cbor cbor_read(Str in) {
    Cbor c;
    return cbor_next(&in, &c) ? c : (Cbor){0};
}

/**
 * Find a value in a map.
 * @param map (const Cbor*)
 * @param number (i64)
 * @param text (Str) p not NULL: look for this
 * @return (Cbor)
 */
static Cbor find(const Cbor* map, i64 number, Str text) {
    Str rest = map->s;
    Cbor key, value;
    for (i64 i = 0; map->kind == CB_MAP && i < map->n; i++) {
        if (!cbor_next(&rest, &key) || !cbor_next(&rest, &value))
            break;
        if (text.p ? key.kind == CB_TEXT && str_eq(key.s, text)
                   : (key.kind == CB_UINT || key.kind == CB_NEG) && key.n == number)
            return value;
    }
    return (Cbor){0};
}

/**
 * Find a value by its number.
 * @param map (const Cbor*)
 * @param key (i64)
 * @return (Cbor) kind CB_NONE when it is not there
 */
Cbor cbor_get(const Cbor* map, i64 key) { return find(map, key, (Str){0}); }

/**
 * Find a value by its name.
 * @param map (const Cbor*)
 * @param key (const char*)
 * @return (Cbor) kind CB_NONE when it is not there
 */
Cbor cbor_named(const Cbor* map, const char* key) { return find(map, 0, str_c(key)); }

/**
 * Tell whether a value is there and true.
 * @param map (const Cbor*)
 * @param key (const char*)
 * @return (bool)
 */
bool cbor_true(const Cbor* map, const char* key) {
    const Cbor v = cbor_named(map, key);
    return v.kind == CB_BOOL && v.n;
}
