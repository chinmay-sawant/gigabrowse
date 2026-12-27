#ifndef TOOLS_ICNS_H
#define TOOLS_ICNS_H
#include "gfx.h"
#include "image.h"

/**
 * Append a big-endian 32-bit number.
 * @param b (Buf*)
 * @param v (u32)
 * @return (void)
 */
static inline void put32(Buf* b, u32 v) {
    for (int i = 24; i >= 0; i -= 8)
        buf_putc(b, (char)(v >> i));
}

/**
 * Draw an icon in all sizes.
 * @param draw (void (*)(Canvas* c, f32 size))
 * @param out (Buf*) gets the file
 * @return (bool) false when there is no memory for it
 */
static inline bool icns_make(void (*draw)(Canvas* c, f32 size), Buf* out) {
    static const struct {
        char type[5];
        int px;
    } e[] = {{"icp4", 16},  {"ic11", 32},  {"icp5", 32},  {"ic12", 64},  {"ic07", 128},
             {"ic13", 256}, {"ic08", 256}, {"ic14", 512}, {"ic09", 512}, {"ic10", 1024}};

    Buf body = {0};
    bool ok  = true;
    for (size_t i = 0; ok && i < ARRAY_LEN(e); i++) {
        Surface* s = surface_new(e[i].px, e[i].px);
        Buf png    = {0};
        if (s) {
            Canvas* c = canvas_new(s);
            draw(c, (f32)e[i].px);
            canvas_free(c);
        }
        ok = s && png_encode(s, &png);
        buf_puts(&body, str_n(e[i].type, 4));
        put32(&body, (u32)png.n + 8);
        buf_puts(&body, buf_str(&png));
        buf_free(&png);
        surface_free(s);
    }
    buf_puts(out, S("icns"));
    put32(out, (u32)body.n + 8);
    buf_puts(out, buf_str(&body));
    buf_free(&body);
    return ok;
}
#endif
