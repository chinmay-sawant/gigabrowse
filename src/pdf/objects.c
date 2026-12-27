#include "internal.h"

#define PACK_MAX 200

/**
 * Reserve the number of an object that is written later.
 * @param d (PdfDoc*)
 * @return (int)
 */
int obj_new(PdfDoc* d) {
    vec_push(&d->objs, (Obj){.packed = -1});
    return (int)d->objs.n - 1;
}

/**
 * Append a number with as many digits as it needs, two after the point at most.
 * @param b (Buf*)
 * @param v (f32)
 * @return (void)
 */
void put_num(Buf* b, f32 v) {
    if (!isfinite(v))
        v = 0;
    const i64 k = llround((f64)CLAMP(v, -1e7f, 1e7f) * 100);
    const u64 a = (u64)(k < 0 ? -k : k);
    if (k < 0)
        buf_putc(b, '-');
    if (a >= 100 || !a)
        buf_printf(b, "%llu", (unsigned long long)(a / 100));
    if (a % 100) {
        buf_putc(b, '.');
        buf_putc(b, (char)('0' + a % 100 / 10));
        if (a % 10)
            buf_putc(b, (char)('0' + a % 10));
    }
    buf_putc(b, ' ');
}

/**
 * Append a number with five digits after the point.
 * @param b (Buf*)
 * @param v (f32)
 * @return (void)
 */
void put_fine(Buf* b, f32 v) {
    if (!isfinite(v))
        v = 0;
    buf_printf(b, "%.5f", (f64)CLAMP(v, -1e7f, 1e7f));
    while (b->p[b->n - 1] == '0')
        b->n--;
    if (b->p[b->n - 1] == '.')
        b->n--;
    buf_putc(b, ' ');
}

/**
 * Append numbers.
 * @param b (Buf*)
 * @param v (const f32*)
 * @param n (int)
 * @return (void)
 */
void put_nums(Buf* b, const f32* v, int n) {
    for (int i = 0; i < n; i++)
        put_num(b, v[i]);
}

/**
 * Append a text string: UTF-16 in hexadecimal digits.
 * @param b (Buf*)
 * @param s (Str)
 * @return (void)
 */
void obj_text(Buf* b, Str s) {
    u16* w         = xreallocarray(NULL, s.n + 1, sizeof *w);
    const size_t n = utf8_to_utf16(s, w);
    buf_puts(b, S("<FEFF"));
    for (size_t i = 0; i < n; i++)
        buf_printf(b, "%04X", w[i]);
    buf_putc(b, '>');
    free(w);
}

/**
 * Write a stream whose data are encoded already; dict has the entries beside the length.
 * @param d (PdfDoc*)
 * @param n (int)
 * @param dict (Str)
 * @param data (Str)
 * @return (void)
 */
void obj_stream_raw(PdfDoc* d, int n, Str dict, Str data) {
    d->objs.p[n].at = d->file.n;
    buf_printf(&d->file, "%d 0 obj\n<<", n);
    buf_puts(&d->file, dict);
    buf_printf(&d->file, "/Length %zu>>stream\n", data.n);
    buf_puts(&d->file, data);
    buf_puts(&d->file, S("\nendstream\nendobj\n"));
}

/**
 * Write a stream, compressed.
 * @param d (PdfDoc*)
 * @param n (int)
 * @param dict (Str)
 * @param data (Str)
 * @return (void)
 */
void obj_stream(PdfDoc* d, int n, Str dict, Str data) {
    Buf z = {0}, head = {0};
    deflate_zlib(data, &z);
    buf_puts(&head, dict);
    buf_puts(&head, S("/Filter/FlateDecode"));
    obj_stream_raw(d, n, buf_str(&head), buf_str(&z));
    buf_free(&z);
    buf_free(&head);
}

/**
 * Write the objects that wait as one stream.
 * @param d (PdfDoc*)
 * @return (void)
 */
static void pack_flush(PdfDoc* d) {
    if (!d->waiting.n)
        return;
    const int n = obj_new(d);
    Buf b = {0}, dict = {0};
    for (size_t i = 0; i < d->waiting.n; i++) {
        buf_printf(&b, "%d %zu ", d->waiting.p[i], d->waiting_at.p[i]);
        d->objs.p[d->waiting.p[i]] = (Obj){(size_t)n, (int)i};
    }
    buf_printf(&dict, "/Type/ObjStm/N %zu/First %zu", d->waiting.n, b.n);
    buf_puts(&b, buf_str(&d->pack));
    obj_stream(d, n, buf_str(&dict), buf_str(&b));
    buf_free(&b);
    buf_free(&dict);
    d->waiting.n = d->waiting_at.n = d->pack.n = 0;
}

/**
 * Write an object without a stream.
 * @param d (PdfDoc*)
 * @param n (int)
 * @param dict (Str) the whole object
 * @return (void)
 */
void obj_put(PdfDoc* d, int n, Str dict) {
    vec_push(&d->waiting, n);
    vec_push(&d->waiting_at, d->pack.n);
    buf_puts(&d->pack, dict);
    buf_putc(&d->pack, '\n');
    if (d->waiting.n == PACK_MAX)
        pack_flush(d);
}

/**
 * Append a big-endian number.
 * @param b (Buf*)
 * @param v (u64)
 * @param bytes (int)
 * @return (void)
 */
static void put_be(Buf* b, u64 v, int bytes) {
    while (bytes--)
        buf_putc(b, (char)(v >> (8 * bytes)));
}

/**
 * End the file with the table of its objects.
 * @param d (PdfDoc*)
 * @param catalog (int)
 * @param info (int)
 * @return (void)
 */
void obj_end(PdfDoc* d, int catalog, int info) {
    pack_flush(d);
    const int n     = obj_new(d);
    const size_t at = d->file.n;
    Buf b = {0}, dict = {0};
    d->objs.p[n].at = at;
    put_be(&b, 0, 1);
    put_be(&b, 0, 5);
    put_be(&b, 0xFFFF, 2);
    for (size_t i = 1; i < d->objs.n; i++) {
        const Obj* o = &d->objs.p[i];
        put_be(&b, o->packed >= 0 ? 2 : 1, 1);
        put_be(&b, o->at, 5);
        put_be(&b, o->packed >= 0 ? (u64)o->packed : 0, 2);
    }
    const u64 id = str_hash(buf_str(&d->file));
    buf_printf(&dict,
               "/Type/XRef/Size %zu/W[1 5 2]/Root %d 0 R/Info %d 0 R/ID[<%016llX%016llX>"
               "<%016llX%016llX>]",
               d->objs.n, catalog, info, (unsigned long long)id, (unsigned long long)at,
               (unsigned long long)id, (unsigned long long)at);
    obj_stream(d, n, buf_str(&dict), buf_str(&b));
    buf_printf(&d->file, "startxref\n%zu\n%%%%EOF\n", at);
    buf_free(&b);
    buf_free(&dict);
}
