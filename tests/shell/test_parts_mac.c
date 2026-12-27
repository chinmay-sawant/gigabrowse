#include "../../src/shell/parts_mac.h"
#undef CHECK
#include "../test.h"
#include "layer_shot.h"

enum { W = 160, H = 120, PIC_W = 40, PIC_H = 24 };

/**
 * Make a picture with another colour in each corner, so that a wrong turn shows.
 * @return (MediaFrame*)
 */
static MediaFrame* picture(void) {
    static const u32 corners[] = {0xffff0000, 0xff00ff00, 0xff0000ff, 0xffffffff};
    const PartHost* host       = part_layers_host();
    MediaFrame* f              = host->make(PIC_W, PIC_H);
    for (int y = 0; y < PIC_H; y++)
        for (int x = 0; x < PIC_W; x++)
            f->s->px[y * f->s->stride + x] = corners[(y >= PIC_H / 2) * 2 + (x >= PIC_W / 2)];
    host->done(f);
    return f;
}

/**
 * Return the pixel in row y from the top of what Core Animation drew.
 * @param px (const u32*)
 * @param up (bool) it fills the texture from below
 * @param x (int)
 * @param y (int)
 * @return (u32)
 */
static u32 pixel(const u32* px, bool up, int x, int y) { return px[(up ? H - 1 - y : y) * W + x]; }

/**
 * Tell whether two pixels are nearly the same colour; those of the screen are matched to it.
 * @param a (u32)
 * @param b (u32)
 * @return (bool)
 */
static bool alike(u32 a, u32 b) {
    for (int k = 0; k < 24; k += 8)
        if (abs((int)(a >> k & 255) - (int)(b >> k & 255)) > 75)
            return false;
    return true;
}

/**
 * Count the pixels that differ between Core Animation and us, edges aside.
 * @param px (const u32*)
 * @param s (const PartLayers*)
 * @param up (bool)
 * @return (int)
 */
static int differ(const u32* px, const PartLayers* s, bool up) {
    Surface* own = surface_new(W, H);
    Canvas* c    = canvas_new(own);
    int n        = 0;
    canvas_clear(c, (Color){0, 0, 0, 1});
    part_layers_draw(s, c, 0, 0);
    canvas_free(c);
    for (int y = 1; y < H - 1; y++)
        for (int x = 1; x < W - 1; x++) {
            bool same = false;
            for (int k = 0; k < 9 && !same; k++)
                same = alike(pixel(px, up, x, y),
                             own->px[(y + k / 3 - 1) * own->stride + x + k % 3 - 1]);
            n += !same;
        }
    surface_free(own);
    return n;
}

/**
 * Run the tests.
 * @return (int)
 */
int main(void) {
    void* pool = objc_autoreleasePoolPush();
    MSG(void, CLS("CATransaction"), "setDisableActions:", (BOOL)YES);
    static u32 px[W * H];
    PartLayers s = {0};
    id parent = NEW("CALayer"), face = NEW("CALayer");
    MSG(void, parent, "setFrame:", CGRectMake(0, 0, W, H));
    MSG(void, face, "setFrame:", CGRectMake(0, 0, W, H));
    CGColorRef black = CGColorCreateSRGB(0, 0, 0, 1);
    MSG(void, face, "setBackgroundColor:", black);
    CGColorRelease(black);
    MSG(void, parent, "addSublayer:", face);
    const Rect all     = {0, 0, W, H};
    MediaFrame* f      = picture();
    const PagePart v[] = {
        {f, {1, 0, 0, 1, 10, 6}, 1, all},
        {f, {1.5f, 0, 0, 2, 70, 20}, 1, all},
        {f, {.8f, .6f, -.6f, .8f, 60, 40}, 1, all},
        {f, {0, 1, -1, 0, 100, 60}, .5f, all},
        {f, {1, 0, 0, 1, 20, 80}, 1, {30, 70, 20, 24}},
        {f, {-1, 0, .3f, 1, 150, 90}, 1, {0, 0, W, 105}},
    };
    part_layers_show(&s, parent, H, v, 1, 1);
    if (layer_shot(parent, W, H, px)) {
        const bool up = !(px[20 * W + 20] & 0xffffff);
        CHECK(!differ(px, &s, up));
        for (int i = 1; i < (int)ARRAY_LEN(v); i++) {
            MSG(void, CLS("CATransaction"), "setDisableActions:", (BOOL)YES);
            part_layers_show(&s, parent, H, &v[i], 1, 1);
            CHECK(layer_shot(parent, W, H, px));
            const int n = differ(px, &s, up);
            if (n)
                printf("  part %d: %d pixels differ\n", i, n);
            CHECK(!n);
        }
        MSG(void, CLS("CATransaction"), "setDisableActions:", (BOOL)YES);
        part_layers_show(&s, parent, H, v, ARRAY_LEN(v), 1);
        CHECK(layer_shot(parent, W, H, px) && !differ(px, &s, up));
        MSG(void, CLS("CATransaction"), "setDisableActions:", (BOOL)YES);
        part_layers_show(&s, NULL, 0, NULL, 0, 1);
        part_layers_show(&s, parent, H + 30, v, ARRAY_LEN(v), 1);
        part_layers_show(&s, parent, H, v, ARRAY_LEN(v), 1);
        CHECK(layer_shot(parent, W, H, px) && !differ(px, &s, up));
    } else
        printf("no graphics chip: layers not looked at\n");
    part_layers_show(&s, parent, H, v, 2, 1);
    CHECK(s.v.n == 2 && f->refs == 3);
    part_layers_show(&s, NULL, 0, NULL, 0, 1);
    CHECK(!s.v.n && f->refs == 1);
    CHECK(MSG(unsigned long, MSG(id, parent, "sublayers"), "count") == 1);
    media_frame_unref(f);
    objc_autoreleasePoolPop(pool);
    TEST_DONE();
}
