#include "../../src/shell/video_mac.h"
#define FontVariation MacFontVariation
#define Point MacPoint
#define Rect MacRect
#include <CoreVideo/CoreVideo.h>
#undef FontVariation
#undef Point
#undef Rect
#undef CHECK
#include "../test.h"
#include "layer_shot.h"

enum { W = 80, H = 60, BLUE = 0xff0000ff, GREEN = 0xff00ff00, RED = 0xffff0000 };

/**
 * MediaFrame.release.
 * @param f (MediaFrame*)
 * @return (void)
 */
static void release(MediaFrame* f) {
    surface_free(f->s);
    CVPixelBufferRelease(f->native);
    CVPixelBufferRelease(f->bright);
    free(f);
}

/**
 * Make a pixel buffer of one colour that a layer can show.
 * @param w (int)
 * @param h (int)
 * @param px (u32)
 * @return (CVPixelBufferRef)
 */
static CVPixelBufferRef buffer(int w, int h, u32 px) {
    CVPixelBufferRef b   = NULL;
    const void* key      = kCVPixelBufferIOSurfacePropertiesKey;
    CFDictionaryRef none = CFDictionaryCreate(NULL, NULL, NULL, 0, &kCFTypeDictionaryKeyCallBacks,
                                              &kCFTypeDictionaryValueCallBacks);
    const void* val      = none;
    CFDictionaryRef d    = CFDictionaryCreate(NULL, &key, &val, 1, &kCFTypeDictionaryKeyCallBacks,
                                              &kCFTypeDictionaryValueCallBacks);
    CVPixelBufferCreate(NULL, (size_t)w, (size_t)h, kCVPixelFormatType_32BGRA, d, &b);
    CFRelease(d);
    CFRelease(none);
    CVPixelBufferLockBaseAddress(b, 0);
    u32* p = CVPixelBufferGetBaseAddress(b);
    for (size_t i = 0; i < CVPixelBufferGetBytesPerRow(b) / 4 * (size_t)h; i++)
        p[i] = px;
    CVPixelBufferUnlockBaseAddress(b, 0);
    return b;
}

/**
 * Make what a decoder gives for HDR: 10 bits, grey of 203 nits (PQ), the white of a page.
 * @return (CVPixelBufferRef)
 */
static CVPixelBufferRef hdr(void) {
    CVPixelBufferRef b   = NULL;
    const void* key      = kCVPixelBufferIOSurfacePropertiesKey;
    CFDictionaryRef none = CFDictionaryCreate(NULL, NULL, NULL, 0, &kCFTypeDictionaryKeyCallBacks,
                                              &kCFTypeDictionaryValueCallBacks);
    const void* val      = none;
    CFDictionaryRef d    = CFDictionaryCreate(NULL, &key, &val, 1, &kCFTypeDictionaryKeyCallBacks,
                                              &kCFTypeDictionaryValueCallBacks);
    CVPixelBufferCreate(NULL, 16, 8, kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange, d, &b);
    CFRelease(d);
    CFRelease(none);
    CVPixelBufferLockBaseAddress(b, 0);
    for (size_t k = 0; k < 2; k++) {
        u16* p = CVPixelBufferGetBaseAddressOfPlane(b, k);
        const size_t n =
            CVPixelBufferGetBytesPerRowOfPlane(b, k) / 2 * CVPixelBufferGetHeightOfPlane(b, k);
        for (size_t i = 0; i < n; i++)
            p[i] = (u16)((k ? 512 : 573) << 6);
    }
    CVPixelBufferUnlockBaseAddress(b, 0);
    CVBufferSetAttachment(b, kCVImageBufferColorPrimariesKey,
                          kCVImageBufferColorPrimaries_ITU_R_2020,
                          kCVAttachmentMode_ShouldPropagate);
    CVBufferSetAttachment(b, kCVImageBufferTransferFunctionKey,
                          kCVImageBufferTransferFunction_SMPTE_ST_2084_PQ,
                          kCVAttachmentMode_ShouldPropagate);
    CVBufferSetAttachment(b, kCVImageBufferYCbCrMatrixKey, kCVImageBufferYCbCrMatrix_ITU_R_2020,
                          kCVAttachmentMode_ShouldPropagate);
    return b;
}

/**
 * Make a picture of one colour.
 * @param px (u32)
 * @return (MediaFrame*)
 */
static MediaFrame* frame(u32 px) {
    MediaFrame* f = xcalloc(1, sizeof *f);
    *f            = (MediaFrame){.refs    = 1,
                                 .s       = surface_new(16, 8),
                                 .w       = 16,
                                 .h       = 8,
                                 .native  = buffer(16, 8, px),
                                 .release = release};
    for (int i = 0; i < 8 * f->s->stride; i++)
        f->s->px[i] = px;
    return f;
}

/**
 * Tell whether the pixel at x, y from the top left is of a colour, or nearly.
 * @param px (const u32*) as Core Animation drew them, the first row on top
 * @param x (int)
 * @param y (int)
 * @param want (u32)
 * @return (bool)
 */
static bool at(const u32* px, int x, int y, u32 want) {
    const u32 got = px[y * W + x];
    for (int k = 0; k < 32; k += 8)
        if (abs((int)(got >> k & 255) - (int)(want >> k & 255)) > 70) {
            printf("  %d,%d is %08x, not %08x\n", x, y, got, want);
            return false;
        }
    return true;
}

/**
 * Run the tests.
 * @return (int)
 */
int main(void) {
    void* pool = objc_autoreleasePoolPush();
    id parent = NEW("CALayer"), face = NEW("CALayer");
    static u32 px[W * H];
    VideoLayers s = {0};
    MSG(void, parent, "setFrame:", CGRectMake(0, 0, W, H));
    MSG(void, face, "setFrame:", CGRectMake(0, 0, W, H));
    MSG(void, parent, "addSublayer:", face);
    CVPixelBufferRef page = buffer(W, H, BLUE);
    CVPixelBufferLockBaseAddress(page, 0);
    for (int y = 10; y < 30; y++)
        memset((u8*)CVPixelBufferGetBaseAddress(page) +
                   (size_t)y * CVPixelBufferGetBytesPerRow(page) + 80,
               0, 160);
    CVPixelBufferUnlockBaseAddress(page, 0);
    MSG(void, face, "setContents:", (id)CVPixelBufferGetIOSurface(page));
    MediaFrame *green = frame(GREEN), *red = frame(RED);
    PageVideo v = {.id = &s, .f = green, .at = {20, 10, 40, 20}};
    video_layers_show(&s, parent, face, &v, 1, 1);
    if (layer_shot(parent, W, H, px)) {
        const bool up = (px[40 * W + 40] & 0xff00) > 0x8000;
        const int in = up ? 40 : 20, below = up ? 20 : 40;
        CHECK(at(px, 40, in, GREEN) && at(px, 21, in, GREEN) && at(px, 58, in, GREEN));
        CHECK(at(px, 5, in, BLUE) && at(px, 70, in, BLUE) && at(px, 40, below, BLUE));
        v.f = red;
        video_layers_show(&s, parent, face, &v, 1, 1);
        CHECK(layer_shot(parent, W, H, px) && at(px, 40, in, RED));
        green->bright = hdr();
        v.f           = green;
        video_layers_show(&s, parent, face, &v, 1, 1);
        CHECK(MSG(BOOL, s.v.p[0].layer, "wantsExtendedDynamicRangeContent"));
        CHECK(layer_shot(parent, W, H, px) && at(px, 40, in, 0xffc0c0c0));
        v.f = red;
        video_layers_show(&s, parent, face, &v, 1, 1);
        CHECK(!MSG(BOOL, s.v.p[0].layer, "wantsExtendedDynamicRangeContent"));
        CHECK(layer_shot(parent, W, H, px) && at(px, 40, in, RED));
    } else
        printf("no graphics chip: layers not looked at\n");
    CVPixelBufferLockBaseAddress(page, 0);
    const Surface* f = &(Surface){.px     = CVPixelBufferGetBaseAddress(page),
                                  .w      = W,
                                  .h      = H,
                                  .stride = (int)(CVPixelBufferGetBytesPerRow(page) / 4)};
    v.f              = red;
    video_layers_show(&s, parent, face, &v, 1, 1);
    Surface* both  = surface_new(W, H);
    Canvas* c      = canvas_new(both);
    const Rect all = {0, 0, W, H};
    video_layers_draw(&s, c, 0, 0);
    canvas_draw_image(c, f, all, all, false);
    canvas_free(c);
    CHECK(both->px[20 * both->stride + 40] == RED && both->px[40 * both->stride + 40] == BLUE);
    surface_free(both);
    CVPixelBufferUnlockBaseAddress(page, 0);
    video_layers_show(&s, NULL, NULL, NULL, 0, 1);
    CHECK(!s.v.n && red->refs == 1 && green->refs == 1);
    CHECK(MSG(unsigned long, MSG(id, parent, "sublayers"), "count") == 1);
    media_frame_unref(red);
    media_frame_unref(green);
    CVPixelBufferRelease(page);
    objc_autoreleasePoolPop(pool);
    TEST_DONE();
}
