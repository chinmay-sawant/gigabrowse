#ifndef LAYER_SHOT_H
#define LAYER_SHOT_H
#include "objc.h"
#include "base.h"
#include <dlfcn.h>
#include <unistd.h>

/**
 * Have Core Animation draw a layer.
 * @param layer (id) w by h
 * @param w (int)
 * @param h (int)
 * @param out (u32*) w * h pixels
 * @return (bool) false: this computer has no graphics chip to do it with
 */
static bool layer_shot(id layer, int w, int h, u32* out) {
    void* metal        = dlopen("/System/Library/Frameworks/Metal.framework/Metal", RTLD_LAZY);
    id (*device)(void) = metal ? (id (*)(void))dlsym(metal, "MTLCreateSystemDefaultDevice") : NULL;
    id gpu             = device ? device() : NULL;
    if (!gpu)
        return false;

    enum { BGRA8 = 80, RENDER_TARGET = 4, SHARED = 0 };

    typedef struct Region {
        unsigned long x, y, z, wide, high, deep;
    } Region;

    id d = MSG(id, CLS("MTLTextureDescriptor"),
               "texture2DDescriptorWithPixelFormat:width:height:mipmapped:", (unsigned long)BGRA8,
               (unsigned long)w, (unsigned long)h, (BOOL)NO);
    MSG(void, d, "setUsage:", (unsigned long)RENDER_TARGET);
    MSG(void, d, "setStorageMode:", (unsigned long)SHARED);
    id t = MSG(id, gpu, "newTextureWithDescriptor:", d);
    id r = MSG(id, CLS("CARenderer"), "rendererWithMTLTexture:options:", t, (id)NULL);
    MSG(void, r, "setLayer:", layer);
    MSG(void, r, "setBounds:", CGRectMake(0, 0, w, h));
    MSG(void, CLS("CATransaction"), "flush");
    MSG(void, r, "beginFrameAtTime:timeStamp:", (f64)0, (void*)NULL);
    MSG(void, r, "addUpdateRect:", CGRectMake(0, 0, w, h));
    MSG(void, r, "render");
    MSG(void, r, "endFrame");
    id queue = MSG(id, gpu, "newCommandQueue"), work = MSG(id, queue, "commandBuffer");
    MSG(void, work, "commit");
    MSG(void, work, "waitUntilCompleted");
    usleep(100000);
    ((void (*)(id, SEL, void*, unsigned long, Region, unsigned long))objc_msgSend)(
        t, sel_registerName("getBytes:bytesPerRow:fromRegion:mipmapLevel:"), out,
        (unsigned long)w * 4, (Region){0, 0, 0, (unsigned long)w, (unsigned long)h, 1}, 0UL);
    MSG(void, queue, "release");
    MSG(void, t, "release");
    return true;
}
#endif
