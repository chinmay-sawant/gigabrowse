#include "clone.h"

enum { DEPTH_MAX = 1500, MOVED_MAX = 4096 };

typedef struct Walk {
    char* p;
    size_t n, at;
    VEC(u64)
    objs;
    bool (*may)(void* ud, Str host);
    void* ud;
    int depth;
} Walk;

#define GROWS (1ull << 63)

static bool value(Walk* w);

/**
 * Go over n bytes.
 * @param w (Walk*)
 * @param n (u64)
 * @return (bool) false: there are not so many
 */
static bool skip(Walk* w, u64 n) {
    if (n > w->n - w->at)
        return false;
    w->at += (size_t)n;
    return true;
}

/**
 * Read a byte.
 * @param w (Walk*)
 * @param most (int)
 * @param out (int*)
 * @return (bool) false: there is none, or it is larger
 */
static bool byte(Walk* w, int most, int* out) {
    if (w->at >= w->n)
        return false;
    *out = (u8)w->p[w->at++];
    return *out <= most;
}

/**
 * Read a number as clone.c writes it.
 * @param w (Walk*)
 * @param most (u64)
 * @param out (u64*)
 * @return (bool)
 */
static bool number(Walk* w, u64 most, u64* out) {
    int b = 128;
    *out  = 0;
    for (int shift = 0; b >= 128; shift += 7) {
        if (shift > 56 || !byte(w, 255, &b))
            return false;
        *out |= (u64)(b & 127) << shift;
    }
    return *out <= most;
}

/**
 * Go over a double. A NaN could stand for an address in a value: only the common one stays.
 * @param w (Walk*)
 * @return (bool)
 */
static bool real(Walk* w) {
    f64 d;
    if (!skip(w, sizeof d))
        return false;
    memcpy(&d, w->p + w->at - sizeof d, sizeof d);
    if (isnan(d)) {
        d = NAN;
        memcpy(w->p + w->at - sizeof d, &d, sizeof d);
    }
    return true;
}

/**
 * Go over a string whose tag was read.
 * @param w (Walk*)
 * @param tag (int)
 * @return (bool) false: also when the tag is of something else
 */
static bool string(Walk* w, int tag) {
    u64 n;
    return (tag == T_STR8 || tag == T_STR16) && number(w, UINT32_MAX >> 2, &n) &&
           skip(w, n << (tag == T_STR16));
}

/**
 * Go over a string, or undefined where that may be in its place.
 * @param w (Walk*)
 * @param or_none (bool)
 * @return (bool)
 */
static bool string_value(Walk* w, bool or_none) {
    int tag;
    return byte(w, T_STR16, &tag) && ((or_none && tag == T_UNDEF) || string(w, tag));
}

/**
 * Go over a BigInt: it has no zeros in front, and is no zero below zero.
 * @param w (Walk*)
 * @return (bool)
 */
static bool big(Walk* w) {
    int negative;
    u64 n;
    u32 top;
    if (!byte(w, 1, &negative) || !number(w, 1 << 25, &n) || !skip(w, n * sizeof top))
        return false;
    if (!n)
        return !negative;
    memcpy(&top, w->p + w->at - sizeof top, sizeof top);
    return top != 0;
}

/**
 * Go over the properties of an object.
 * @param w (Walk*)
 * @return (bool)
 */
static bool props(Walk* w) {
    int tag;
    u64 index;
    while (byte(w, T_KEY_IDX, &tag)) {
        if (tag == T_STOP)
            return true;
        if (!(tag == T_KEY_IDX ? number(w, UINT32_MAX - 1, &index) : string(w, tag)) || !value(w))
            return false;
    }
    return false;
}

/**
 * Give what was gone over the next number.
 * @param w (Walk*)
 * @param is (u64) as in Walk.objs
 * @return (bool)
 */
static bool keep(Walk* w, u64 is) {
    vec_push(&w->objs, is);
    return true;
}

/**
 * Go over the bytes of an ArrayBuffer.
 * @param w (Walk*)
 * @return (bool)
 */
static bool buffer(Walk* w) {
    int grows;
    u64 max, n;
    return byte(w, 1, &grows) && number(w, JBUF_MAX, &max) && number(w, JBUF_MAX, &n) &&
           (grows ? max >= n : max == n) && skip(w, n) && keep(w, (n + 1) | (grows ? GROWS : 0));
}

/**
 * Go over a typed array or DataView: it is within its buffer, and at a place that fits its type.
 * @param w (Walk*)
 * @return (bool)
 */
static bool view(Walk* w) {
    int tag, type, track;
    u64 of, off, len;
    if (!byte(w, T_BUF, &tag))
        return false;
    if (tag == T_BUF) {
        if (!buffer(w))
            return false;
        of = vec_last(&w->objs);
    } else {
        if (tag != T_REF || !number(w, w->objs.n, &of) || of >= w->objs.n)
            return false;
        of = w->objs.p[of];
    }
    if (!of || !byte(w, JS_DATAVIEW, &type) || !byte(w, 1, &track) || !number(w, JBUF_MAX, &off) ||
        !number(w, JBUF_MAX, &len))
        return false;
    const u64 have = (of & ~GROWS) - 1;
    const bool in  = track ? (of & GROWS) != 0 && !len && off <= have
                           : off <= have && len <= (have - off) >> jt_shifts[type];
    return in && !(off & ((1u << jt_shifts[type]) - 1)) && keep(w, 0);
}

/**
 * Go over a Map or Set.
 * @param w (Walk*)
 * @param map (bool)
 * @return (bool)
 */
static bool entries(Walk* w, bool map) {
    u64 n;
    keep(w, 0);
    if (!number(w, w->n - w->at, &n) || (map && n & 1))
        return false;
    while (n--)
        if (!value(w))
            return false;
    return true;
}

/**
 * Go over an Error.
 * @param w (Walk*)
 * @return (bool)
 */
static bool error(Walk* w) {
    int type;
    if (!byte(w, 6, &type) || !string_value(w, true) || !string_value(w, true))
        return false;
    keep(w, 0);
    if (w->at < w->n && w->p[w->at] == T_STOP)
        return skip(w, 1);
    return value(w);
}

/**
 * Go over the object around a primitive value.
 * @param w (Walk*)
 * @return (bool)
 */
static bool boxed(Walk* w) {
    return w->at < w->n && (u8)w->p[w->at] >= T_TRUE && (u8)w->p[w->at] <= T_BIG && value(w) &&
           keep(w, 0);
}

/**
 * Go over what an object of the host was written as.
 * @param w (Walk*)
 * @return (bool)
 */
static bool host(Walk* w) {
    u64 n;
    return number(w, UINT32_MAX, &n) && skip(w, n) && w->may &&
           w->may(w->ud, str_n(w->p + w->at - n, (size_t)n)) && keep(w, 0);
}

/**
 * Go over an object whose tag was read.
 * @param w (Walk*)
 * @param tag (int)
 * @return (bool)
 */
static bool object(Walk* w, int tag) {
    u64 n;
    switch (tag) {
    case T_OBJ:
        return keep(w, 0) && props(w);
    case T_ARR:
        return keep(w, 0) && number(w, UINT32_MAX, &n) && props(w);
    case T_DATE_:
        return real(w) && keep(w, 0);
    case T_RE:
        return string_value(w, false) && string_value(w, false) && keep(w, 0);
    case T_BOXED:
        return boxed(w);
    case T_MAP_:
    case T_SET_:
        return entries(w, tag == T_MAP_);
    case T_ERR:
        return error(w);
    case T_BUF:
        return buffer(w);
    case T_VIEW:
        return view(w);
    case T_HOST_BYTES:
        return host(w);
    default:
        return false;
    }
}

/**
 * Go over a value.
 * @param w (Walk*)
 * @return (bool)
 */
static bool value(Walk* w) {
    int tag;
    u64 n;
    if (!byte(w, T_WASM, &tag))
        return false;
    if (tag <= T_FALSE)
        return true;
    if (tag == T_INT)
        return skip(w, sizeof(i32));
    if (tag == T_F64)
        return real(w);
    if (tag <= T_STR16)
        return string(w, tag);
    if (tag == T_BIG)
        return big(w);
    if (tag == T_REF)
        return number(w, UINT32_MAX, &n) && n < w->objs.n;
    if (w->depth >= DEPTH_MAX)
        return false;
    w->depth++;
    const bool ok = object(w, tag);
    w->depth--;
    return ok;
}

/**
 * Write a clone for another process.
 * @param c (const JSCloned*)
 * @param out (Buf*)
 * @return (bool) false: it shares something that stays in this one
 */
bool js_clone_pack(const JSCloned* c, Buf* out) {
    if (c->shared.n || c->hosts.n || c->mods.n || c->moved.n > MOVED_MAX)
        return false;
    const u32 n = (u32)c->moved.n;
    buf_put(out, &n, sizeof n);
    for (u32 i = 0; i < n; i++) {
        const Moved* m    = &c->moved.p[i];
        const u64 head[3] = {m->len, m->max, m->resizable};
        buf_put(out, head, sizeof head);
        buf_put(out, m->data, m->len);
    }
    buf_puts(out, buf_str(&c->b));
    return true;
}

/**
 * Read the buffers that were transferred.
 * @param bytes (Str*) loses them
 * @param c (JSCloned*)
 * @param w (Walk*)
 * @return (bool)
 */
static bool take_moved(Str* bytes, JSCloned* c, Walk* w) {
    u32 n;
    if (bytes->n < sizeof n)
        return false;
    memcpy(&n, bytes->p, sizeof n);
    *bytes = str_sub(*bytes, sizeof n, bytes->n);
    if (n > MOVED_MAX)
        return false;
    for (u32 i = 0; i < n; i++) {
        u64 head[3];
        if (bytes->n < sizeof head)
            return false;
        memcpy(head, bytes->p, sizeof head);
        *bytes = str_sub(*bytes, sizeof head, bytes->n);
        if (head[0] > bytes->n || head[1] > JBUF_MAX || head[2] > 1 ||
            (head[2] ? head[1] < head[0] : head[1] != head[0]))
            return false;
        Moved m = {.data      = xmalloc(MAX((size_t)head[0], 1)),
                   .len       = (size_t)head[0],
                   .max       = (size_t)head[1],
                   .resizable = head[2]};
        if (m.len)
            memcpy(m.data, bytes->p, m.len);
        vec_push(&c->moved, m);
        *bytes = str_sub(*bytes, m.len, bytes->n);
        keep(w, (head[0] + 1) | (head[2] ? GROWS : 0));
    }
    return true;
}

/**
 * Make a clone out of bytes from another process, if js_clone_pack could have written them.
 * @param bytes (Str)
 * @param may (bool (*)(void* ud, Str host)) tells whether an object of the host may be there
 * @param ud (void*)
 * @return (JSCloned*) free it with js_clone_free; NULL: they are something else
 */
JSCloned* js_clone_unpack(Str bytes, bool (*may)(void* ud, Str host), void* ud) {
    JSCloned* c = xcalloc(1, sizeof *c);
    Walk w      = {.may = may, .ud = ud};
    bool ok     = take_moved(&bytes, c, &w);
    if (ok) {
        buf_puts(&c->b, bytes);
        w.p = c->b.p;
        w.n = c->b.n;
        ok  = value(&w) && w.at == w.n;
    }
    vec_free(&w.objs);
    if (!ok) {
        js_clone_free(c);
        return NULL;
    }
    return c;
}
