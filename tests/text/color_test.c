#include "../test.h"
#include "../../src/text/internal.h"
#include "image.h"

typedef struct Table {
    u32 tag, n;
    u8 bytes[60];
} Table;

static u64 owners[4];
static int nowners;

/**
 * Stand in for the confined decoder.
 * @param data (Str)
 * @param owner (u64)
 * @param straight (bool)
 * @return (Image*)
 */
static Image* elsewhere(Str data, u64 owner, bool straight) {
    if (nowners < (int)ARRAY_LEN(owners))
        owners[nowners++] = owner;
    return image_decode(data);
}

/**
 * Append a number with the highest byte first.
 * @param b (Buf*)
 * @param v (u32)
 * @param bytes (int)
 * @return (void)
 */
static void put(Buf* b, u32 v, int bytes) {
    while (bytes--)
        buf_putc(b, (char)(v >> 8 * bytes));
}

/**
 * Make a font of one glyph that is a picture of 8 x 8 for a size of 16.
 * @return (Font*)
 */
static Font* picture_font(void) {
    static const Table tables[] = {
        {TAG('c', 'm', 'a', 'p'), 4, {0}},
        {TAG('h', 'e', 'a', 'd'), 54, {[18] = 1000 >> 8, [19] = 1000 & 255}},
        {TAG('h', 'h', 'e', 'a'), 36, {[35] = 1}},
        {TAG('h', 'm', 't', 'x'), 4, {0}},
        {TAG('m', 'a', 'x', 'p'), 6, {[5] = 1}},
    };
    const u32 ntables = ARRAY_LEN(tables) + 1;
    Buf b = {0}, sbix = {0}, png = {0};
    Surface* s = surface_new(8, 8);
    CHECK(png_encode(s, &png));
    surface_free(s);
    put(&sbix, 0x00010001, 4), put(&sbix, 1, 4), put(&sbix, 12, 4);
    put(&sbix, 16, 2), put(&sbix, 72, 2), put(&sbix, 12, 4), put(&sbix, (u32)(20 + png.n), 4);
    put(&sbix, 0, 4), put(&sbix, TAG('p', 'n', 'g', ' '), 4);
    buf_puts(&sbix, buf_str(&png));
    u32 at = 12 + 16 * ntables;
    put(&b, 0x00010000, 4), put(&b, ntables, 2), put(&b, 0, 4), put(&b, 0, 2);
    for (size_t i = 0; i < ARRAY_LEN(tables); i++, at += 60)
        put(&b, tables[i].tag, 4), put(&b, 0, 4), put(&b, at, 4), put(&b, tables[i].n, 4);
    put(&b, TAG('s', 'b', 'i', 'x'), 4), put(&b, 0, 4), put(&b, at, 4), put(&b, (u32)sbix.n, 4);
    for (size_t i = 0; i < ARRAY_LEN(tables); i++)
        buf_put(&b, tables[i].bytes, 60);
    buf_puts(&b, buf_str(&sbix));
    Font* f = font_load(buf_str(&b), 0);
    buf_free(&b);
    buf_free(&sbix);
    buf_free(&png);
    return f;
}

/**
 * Run the test.
 * @return (int)
 */
int main(void) {
    image_decode_elsewhere = elsewhere;
    for (int i = 0; i < 2; i++) {
        Font* f = picture_font();
        Rect box;
        CHECK(f);
        const Surface* s = f ? font_bitmap(f, 0, 16, &box) : NULL;
        CHECK(s && s->w == 8 && s->h == 8);
        font_unref(f);
    }
    CHECK(nowners == 2 && owners[0] && owners[1] && owners[0] != owners[1]);
    TEST_DONE();
}
