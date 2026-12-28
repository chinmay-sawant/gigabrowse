#include "pack.h"
#include "net.h"
#include <math.h>

/**
 * Write or read plain bytes.
 * @param p (Pack*)
 * @param at (void*)
 * @param n (size_t)
 * @return (void)
 */
void pack_raw(Pack* p, void* at, size_t n) {
    if (p->out) {
        buf_put(p->out, at, n);
        return;
    }
    p->bad |= p->in.n < n;
    if (p->bad) {
        memset(at, 0, n);
        return;
    }
    memcpy(at, p->in.p, n);
    p->in = str_sub(p->in, n, p->in.n);
}

/**
 * Write or read a number that has a largest value.
 * @param p (Pack*)
 * @param v (u32) to be written
 * @param most (u32)
 * @return (u32)
 */
u32 pack_u32(Pack* p, u32 v, u32 most) {
    pack_raw(p, &v, sizeof v);
    p->bad |= v > most;
    return p->bad ? 0 : v;
}

/**
 * Write or read a number with a fraction.
 * @param p (Pack*)
 * @param v (f32)
 * @return (f32) 0 for what is no number
 */
f32 pack_f32(Pack* p, f32 v) {
    pack_raw(p, &v, sizeof v);
    return isfinite(v) ? v : 0;
}

/**
 * Write or read a string, which may be the one that is not there.
 * @param p (Pack*)
 * @param s (Str*)
 * @return (void)
 */
void pack_bytes(Pack* p, Str* s) {
    const u32 n = pack_u32(p, s->p ? (u32)s->n + 1 : 0, UINT32_MAX);
    if (p->out) {
        buf_puts(p->out, *s);
        return;
    }
    *s = (Str){0};
    p->bad |= n && p->in.n < n - 1;
    if (p->bad || !n)
        return;
    *s    = arena_str(p->mem, str_sub(p->in, 0, n - 1));
    p->in = str_sub(p->in, n - 1, p->in.n);
}

/**
 * Write or read a text that somebody may get to see.
 * @param p (Pack*)
 * @param s (Str*)
 * @return (void)
 */
void pack_text(Pack* p, Str* s) {
    pack_bytes(p, s);
    p->bad |= !p->out && !utf8_valid(*s);
}

/**
 * Write or read a text that ends with a zero.
 * @param p (Pack*)
 * @param s (const char**) read: in the arena
 * @return (void)
 */
void pack_z(Pack* p, const char** s) {
    Str t = p->out && *s ? str_c(*s) : (Str){0};
    pack_text(p, &t);
    p->bad |= !p->out && t.n && memchr(t.p, 0, t.n);
    if (!p->out)
        *s = p->bad ? NULL : t.p;
}

/**
 * Write or read a rectangle.
 * @param p (Pack*)
 * @param r (Rect*)
 * @return (void)
 */
void pack_rect(Pack* p, Rect* r) {
    r->x = pack_f32(p, r->x);
    r->y = pack_f32(p, r->y);
    r->w = pack_f32(p, r->w);
    r->h = pack_f32(p, r->h);
}
