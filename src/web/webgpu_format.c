#include "webgpu.h"

#define COLOR (WGF_RENDER | WGF_BLEND | WGF_MSAA | WGF_RESOLVE | WGF_FILTER)
#define WHOLE (WGF_RENDER | WGF_MSAA)
#define STORE (WGF_WRITE | WGF_READ)
#define BC WE_GPUFeatureName_texture_compression_bc
#define ETC WE_GPUFeatureName_texture_compression_etc2
#define F(name) [WE_GPUTextureFormat_##name]

/* clang-format off */
static const WgFormat formats[] = {
    F(r8unorm)        = {10, 1, WGSL_F32, 1, 1, 1, COLOR, -1},
    F(r8snorm)        = {12, 1, WGSL_F32, 1, 1, 1, WGF_FILTER, -1},
    F(r8uint)         = {13, 1, WGSL_U32, 1, 1, 1, WHOLE, -1},
    F(r8sint)         = {14, 1, WGSL_I32, 1, 1, 1, WHOLE, -1},
    F(r16uint)        = {23, 2, WGSL_U32, 1, 2, 2, WHOLE, -1},
    F(r16sint)        = {24, 2, WGSL_I32, 1, 2, 2, WHOLE, -1},
    F(r16float)       = {25, 2, WGSL_F32, 1, 2, 2, COLOR, -1},
    F(rg8unorm)       = {30, 2, WGSL_F32, 2, 2, 1, COLOR, -1},
    F(rg8snorm)       = {32, 2, WGSL_F32, 2, 2, 1, WGF_FILTER, -1},
    F(rg8uint)        = {33, 2, WGSL_U32, 2, 2, 1, WHOLE, -1},
    F(rg8sint)        = {34, 2, WGSL_I32, 2, 2, 1, WHOLE, -1},
    F(r32uint)        = {53, 4, WGSL_U32, 1, 4, 4, WGF_RENDER | STORE | WGF_BOTH, -1},
    F(r32sint)        = {54, 4, WGSL_I32, 1, 4, 4, WGF_RENDER | STORE | WGF_BOTH, -1},
    F(r32float)       = {55, 4, WGSL_F32, 1, 4, 4, WHOLE | STORE | WGF_BOTH, -1},
    F(rg16uint)       = {63, 4, WGSL_U32, 2, 4, 2, WHOLE, -1},
    F(rg16sint)       = {64, 4, WGSL_I32, 2, 4, 2, WHOLE, -1},
    F(rg16float)      = {65, 4, WGSL_F32, 2, 4, 2, COLOR, -1},
    F(rgba8unorm)     = {70, 4, WGSL_F32, 4, 8, 1, COLOR | STORE, -1},
    F(rgba8unorm_srgb) = {71, 4, WGSL_F32, 4, 8, 1, COLOR | WGF_SRGB, -1},
    F(rgba8snorm)     = {72, 4, WGSL_F32, 4, 8, 1, WGF_FILTER | STORE, -1},
    F(rgba8uint)      = {73, 4, WGSL_U32, 4, 4, 1, WHOLE | STORE, -1},
    F(rgba8sint)      = {74, 4, WGSL_I32, 4, 4, 1, WHOLE | STORE, -1},
    F(bgra8unorm)     = {80, 4, WGSL_F32, 4, 8, 1, COLOR, -1},
    F(bgra8unorm_srgb) = {81, 4, WGSL_F32, 4, 8, 1, COLOR | WGF_SRGB, -1},
    F(rgb9e5ufloat)   = {93, 4, WGSL_F32, 3, 0, 0, WGF_FILTER, -1},
    F(rgb10a2uint)    = {91, 4, WGSL_U32, 4, 8, 4, WHOLE, -1},
    F(rgb10a2unorm)   = {90, 4, WGSL_F32, 4, 8, 4, COLOR, -1},
    F(rg11b10ufloat)  = {92, 4, WGSL_F32, 3, 8, 4, WGF_FILTER, -1},
    F(rg32uint)       = {103, 8, WGSL_U32, 2, 8, 4, WGF_RENDER | STORE, -1},
    F(rg32sint)       = {104, 8, WGSL_I32, 2, 8, 4, WGF_RENDER | STORE, -1},
    F(rg32float)      = {105, 8, WGSL_F32, 2, 8, 4, WGF_RENDER | STORE, -1},
    F(rgba16uint)     = {113, 8, WGSL_U32, 4, 8, 2, WHOLE | STORE, -1},
    F(rgba16sint)     = {114, 8, WGSL_I32, 4, 8, 2, WHOLE | STORE, -1},
    F(rgba16float)    = {115, 8, WGSL_F32, 4, 8, 2, COLOR | STORE, -1},
    F(rgba32uint)     = {123, 16, WGSL_U32, 4, 16, 4, WGF_RENDER | STORE, -1},
    F(rgba32sint)     = {124, 16, WGSL_I32, 4, 16, 4, WGF_RENDER | STORE, -1},
    F(rgba32float)    = {125, 16, WGSL_F32, 4, 16, 4, WGF_RENDER | STORE, -1},
    F(stencil8)       = {253, 1, WGSL_U32, 1, 0, 0, WHOLE | WGF_STENCIL, -1},
    F(depth16unorm)   = {250, 2, WGSL_F32, 1, 0, 0, WHOLE | WGF_DEPTH, -1},
    F(depth24plus)    = {252, 0, WGSL_F32, 1, 0, 0, WHOLE | WGF_DEPTH, -1},
    F(depth24plus_stencil8) = {260, 0, WGSL_F32, 1, 0, 0, WHOLE | WGF_DEPTH | WGF_STENCIL, -1},
    F(depth32float)   = {252, 4, WGSL_F32, 1, 0, 0, WHOLE | WGF_DEPTH, -1},
    F(depth32float_stencil8) = {260, 4, WGSL_F32, 1, 0, 0, WHOLE | WGF_DEPTH | WGF_STENCIL,
                                WE_GPUFeatureName_depth32float_stencil8},
    F(bc1_rgba_unorm)      = {130, 8, WGSL_F32, 4, 0, 0, WGF_FILTER | WGF_BLOCKS, BC},
    F(bc1_rgba_unorm_srgb) = {131, 8, WGSL_F32, 4, 0, 0, WGF_FILTER | WGF_BLOCKS | WGF_SRGB, BC},
    F(bc2_rgba_unorm)      = {132, 16, WGSL_F32, 4, 0, 0, WGF_FILTER | WGF_BLOCKS, BC},
    F(bc2_rgba_unorm_srgb) = {133, 16, WGSL_F32, 4, 0, 0, WGF_FILTER | WGF_BLOCKS | WGF_SRGB, BC},
    F(bc3_rgba_unorm)      = {134, 16, WGSL_F32, 4, 0, 0, WGF_FILTER | WGF_BLOCKS, BC},
    F(bc3_rgba_unorm_srgb) = {135, 16, WGSL_F32, 4, 0, 0, WGF_FILTER | WGF_BLOCKS | WGF_SRGB, BC},
    F(bc4_r_unorm)         = {140, 8, WGSL_F32, 1, 0, 0, WGF_FILTER | WGF_BLOCKS, BC},
    F(bc4_r_snorm)         = {141, 8, WGSL_F32, 1, 0, 0, WGF_FILTER | WGF_BLOCKS, BC},
    F(bc5_rg_unorm)        = {142, 16, WGSL_F32, 2, 0, 0, WGF_FILTER | WGF_BLOCKS, BC},
    F(bc5_rg_snorm)        = {143, 16, WGSL_F32, 2, 0, 0, WGF_FILTER | WGF_BLOCKS, BC},
    F(bc6h_rgb_ufloat)     = {151, 16, WGSL_F32, 3, 0, 0, WGF_FILTER | WGF_BLOCKS, BC},
    F(bc6h_rgb_float)      = {150, 16, WGSL_F32, 3, 0, 0, WGF_FILTER | WGF_BLOCKS, BC},
    F(bc7_rgba_unorm)      = {152, 16, WGSL_F32, 4, 0, 0, WGF_FILTER | WGF_BLOCKS, BC},
    F(bc7_rgba_unorm_srgb) = {153, 16, WGSL_F32, 4, 0, 0, WGF_FILTER | WGF_BLOCKS | WGF_SRGB, BC},
    F(etc2_rgb8unorm)      = {180, 8, WGSL_F32, 3, 0, 0, WGF_FILTER | WGF_BLOCKS, ETC},
    F(etc2_rgb8unorm_srgb) = {181, 8, WGSL_F32, 3, 0, 0, WGF_FILTER | WGF_BLOCKS | WGF_SRGB, ETC},
    F(etc2_rgb8a1unorm)    = {182, 8, WGSL_F32, 4, 0, 0, WGF_FILTER | WGF_BLOCKS, ETC},
    F(etc2_rgb8a1unorm_srgb) = {183, 8, WGSL_F32, 4, 0, 0, WGF_FILTER | WGF_BLOCKS | WGF_SRGB, ETC},
    F(etc2_rgba8unorm)     = {178, 16, WGSL_F32, 4, 0, 0, WGF_FILTER | WGF_BLOCKS, ETC},
    F(etc2_rgba8unorm_srgb) = {179, 16, WGSL_F32, 4, 0, 0, WGF_FILTER | WGF_BLOCKS | WGF_SRGB, ETC},
    F(eac_r11unorm)        = {170, 8, WGSL_F32, 1, 0, 0, WGF_FILTER | WGF_BLOCKS, ETC},
    F(eac_r11snorm)        = {172, 8, WGSL_F32, 1, 0, 0, WGF_FILTER | WGF_BLOCKS, ETC},
    F(eac_rg11unorm)       = {174, 16, WGSL_F32, 2, 0, 0, WGF_FILTER | WGF_BLOCKS, ETC},
    F(eac_rg11snorm)       = {176, 16, WGSL_F32, 2, 0, 0, WGF_FILTER | WGF_BLOCKS, ETC}};
/* clang-format on */

/**
 * Return what is known of a format, or NULL for one that is not offered.
 * @param format (i32)
 * @return (const WgFormat*)
 */
const WgFormat* wg_format(i32 format) {
    return format >= 0 && format < (i32)ARRAY_LEN(formats) && formats[format].mtl ? &formats[format]
                                                                                  : NULL;
}

/**
 * Tell whether textures of a format can be made with a device.
 * @param d (const WgDevice*)
 * @param format (i32)
 * @return (bool)
 */
bool wg_format_on(const WgDevice* d, i32 format) {
    const WgFormat* f = wg_format(format);
    return f && (f->feature < 0 || wg_has(d, f->feature));
}

/**
 * Return the format of a name, or -1.
 * @param name (Str)
 * @return (i32)
 */
i32 wg_format_named(Str name) {
    const WebEnum* e = wg_enum("GPUTextureFormat");
    for (u16 i = 0; i < e->n; i++)
        if (str_eq(name, str_c(e->v[i])))
            return i;
    return -1;
}

/**
 * Return the bytes that a sample takes in all colors of a pass, by the rules of the standard.
 * @param color (const i32*) as many as there are targets; -1: none
 * @return (u64)
 */
u64 wg_color_bytes(const i32* color) {
    u64 bytes = 0;
    for (int i = 0; i < GPU_TARGETS; i++) {
        const WgFormat* f = wg_format(color[i]);
        if (f && f->align)
            bytes = (bytes + f->align - 1) / f->align * f->align + f->cost;
    }
    return bytes;
}

/**
 * Return the format with the same bits that does not know of sRGB.
 * @param format (i32)
 * @return (i32)
 */
i32 wg_format_plain(i32 format) {
    const WgFormat* f = wg_format(format);
    return f && f->flags & WGF_SRGB ? format - 1 : format;
}
