#include "webgpu.h"

enum {
    USE_COPY_SRC  = 1,
    USE_COPY_DST  = 2,
    USE_BIND      = 4,
    USE_STORE     = 8,
    USE_RENDER    = 16,
    USE_TRANSIENT = 32,
    USE_ALL       = 63,
    TYPE_1D       = 0,
    TYPE_2D       = 2,
    TYPE_ARRAY    = 3,
    TYPE_MSAA     = 4,
    TYPE_CUBE     = 5,
    TYPE_CUBES    = 6,
    TYPE_3D       = 7,
    MTL_BOTH      = 260,
    MTL_STENCILS  = 261
};

#define DIM_1D WE_GPUTextureDimension_1d
#define DIM_2D WE_GPUTextureDimension_2d
#define DIM_3D WE_GPUTextureDimension_3d
#define VIEW(name) WE_GPUTextureViewDimension_##name
#define ONLY_STENCIL WE_GPUTextureAspect_stencil_only
#define ONLY_DEPTH WE_GPUTextureAspect_depth_only

/**
 * Mark what a texture refers to.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void texture_trace(JSTracer* t, void* p) {
    wg_object_trace(t, p);
    if (((WgTexture*)p)->whole)
        js_trace(t, ((WgTexture*)p)->whole);
}

/**
 * Free a texture.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void texture_finalize(JSRuntime* rt, void* p) {
    vec_free(&((WgTexture*)p)->also);
    wg_object_finalize(rt, p);
}

/**
 * Mark what a view refers to.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void view_trace(JSTracer* t, void* p) {
    wg_object_trace(t, p);
    wg_trace(t, ((WgView*)p)->texture);
}

/**
 * Free a view.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void view_finalize(JSRuntime* rt, void* p) {
    WgView* v = p;
    if (v->stencil) {
        gpu_put(v->o.share->gpu, GPU_FREE, &(GpuFree){.id = v->stencil}, sizeof(GpuFree), NULL, 0);
        gpu_drop_id(v->o.share->gpu, v->stencil);
    }
    wg_object_finalize(rt, p);
}

WEB_CLASS(GPUTexture, .trace = texture_trace, .finalize = texture_finalize);
WEB_CLASS(GPUTextureView, .trace = view_trace, .finalize = view_finalize);
WEB_CLASS(GPUSampler, .trace = wg_object_trace, .finalize = wg_object_finalize);

/**
 * Read a size or a place, which script gives as a list or by names; false: threw.
 * @param w (WCall*)
 * @param v (const WVal*)
 * @param names (const u8*) indices of the three names
 * @param out (u32*) has what those get that are not given
 * @param least (u32) how many a list needs
 * @return (bool)
 */
static bool triple(WCall* w, const WVal* v, const u8* names, u32* out, u32 least) {
    if (v->kind == WT_SEQ) {
        if (v->seq.n < least || v->seq.n > 3) {
            web_type_error(w, "A size has one to three numbers.");
            return false;
        }
        for (u32 i = 0; i < v->seq.n; i++)
            out[i] = v->seq.v[i].u;
        return true;
    }
    for (int i = 0; v->kind == WT_DICT && i < 3; i++)
        out[i] = v->dict[names[i]].u;
    return true;
}

static const u8 size_names[]  = {WD_GPUExtent3DDict_width, WD_GPUExtent3DDict_height,
                                 WD_GPUExtent3DDict_depthOrArrayLayers};
static const u8 place_names[] = {WD_GPUOrigin3DDict_x, WD_GPUOrigin3DDict_y, WD_GPUOrigin3DDict_z};

/**
 * Return the size of a level, with its depth or layers.
 * @param t (const WgTexture*)
 * @param level (u32)
 * @param out (u32[3])
 * @return (void)
 */
void wg_level_size(const WgTexture* t, u32 level, u32 out[3]) {
    out[0] = MAX(t->w >> level, 1);
    out[1] = MAX(t->h >> level, 1);
    out[2] = t->dim == DIM_3D ? MAX(t->d >> level, 1) : t->d;
}

/**
 * Return the bytes that a texture takes.
 * @param t (const WgTexture*)
 * @return (u64)
 */
static u64 texture_bytes(const WgTexture* t) {
    const WgFormat* f = wg_format(t->format);
    const u64 pixel   = f->bytes ? f->bytes : f->mtl == MTL_BOTH ? 5 : 4;
    u64 sum           = 0;
    for (u32 i = 0; i < t->levels; i++) {
        u32 s[3];
        wg_level_size(t, i, s);
        sum += (f->flags & WGF_BLOCKS ? (u64)((s[0] + 3) / 4) * ((s[1] + 3) / 4) * pixel
                                      : (u64)s[0] * s[1] * pixel) *
               s[2] * t->samples;
    }
    return sum;
}

/**
 * Return what is wrong with the size of a texture, or NULL.
 * @param d (const WgDevice*)
 * @param t (const WgTexture*)
 * @return (const char*)
 */
static const char* size_wrong(const WgDevice* d, const WgTexture* t) {
    const u64 side = d->limit[t->dim == DIM_1D   ? WGL_TEXTURE_1D
                              : t->dim == DIM_2D ? WGL_TEXTURE_2D
                                                 : WGL_TEXTURE_3D];
    const u64 deep = t->dim == DIM_3D ? side : t->dim == DIM_1D ? 1 : d->limit[WGL_LAYERS];
    const u32 most = t->dim == DIM_3D ? MAX(MAX(t->w, t->h), t->d) : MAX(t->w, t->h);
    if (!t->w || !t->h || !t->d || t->w > side || t->h > (t->dim == DIM_1D ? 1 : side) ||
        t->d > deep)
        return "the size of the texture is not possible";
    if (!t->levels || t->levels > (t->dim == DIM_1D ? 1u : 32u - (u32)__builtin_clz(most)))
        return "the texture has too many levels, or none";
    return NULL;
}

/**
 * Return what is wrong with the usage of a texture, or NULL.
 * @param d (const WgDevice*)
 * @param t (const WgTexture*)
 * @return (const char*)
 */
static const char* usage_wrong(const WgDevice* d, const WgTexture* t) {
    const WgFormat* f = wg_format(t->format);
    const bool small  = t->format == WE_GPUTextureFormat_rg11b10ufloat &&
                        wg_has(d, WE_GPUFeatureName_rg11b10ufloat_renderable);
    const bool bgra   = t->format == WE_GPUTextureFormat_bgra8unorm &&
                        wg_has(d, WE_GPUFeatureName_bgra8unorm_storage);
    const bool single = t->dim == DIM_2D && t->levels == 1 && t->d == 1;
    if (t->usage & USE_TRANSIENT && (t->usage != (USE_TRANSIENT | USE_RENDER) || !single))
        return "a transient texture is flat, has one level and is only drawn into";
    if (t->samples != 1 && t->samples != 4)
        return "a texture has 1 sample or 4";
    if (t->samples == 4 && (!single || !(f->flags & WGF_MSAA || small) ||
                            (t->usage & (USE_RENDER | USE_STORE)) != USE_RENDER))
        return "a texture with 4 samples is flat, has one level and is drawn into";
    if (t->usage & USE_RENDER && (!(f->flags & WGF_RENDER || small) || t->dim == DIM_1D))
        return "this format cannot be drawn into";
    return t->usage & USE_STORE && !(f->flags & WGF_WRITE || bgra)
               ? "this format cannot be a storage texture"
               : NULL;
}

/**
 * Return what is wrong with a texture that script describes, or NULL.
 * @param d (const WgDevice*)
 * @param t (const WgTexture*)
 * @return (const char*)
 */
static const char* texture_wrong(const WgDevice* d, const WgTexture* t) {
    const WgFormat* f = wg_format(t->format);
    const char* wrong = size_wrong(d, t);
    if (!t->usage || t->usage & ~(u32)USE_ALL)
        return "the usage of the texture is unknown";
    if (!wrong)
        wrong = usage_wrong(d, t);
    if (wrong)
        return wrong;
    if (f->flags & (WGF_BLOCKS | WGF_DEPTH | WGF_STENCIL) && t->dim != DIM_2D)
        return "this format is only there in two dimensions";
    if (f->flags & WGF_BLOCKS && (t->w % 4 || t->h % 4))
        return "the size of a compressed texture is a multiple of its blocks";
    for (size_t i = 0; i < t->also.n; i++)
        if (!wg_format_on(d, t->also.p[i]) ||
            wg_format_plain(t->also.p[i]) != wg_format_plain(t->format))
            return "a view cannot have this format";
    return NULL;
}

/**
 * Make a texture as it is described; one that is not possible is reported and has nothing.
 * @param d (WgDevice*)
 * @param like (const WgTexture*) its formats for views are taken over
 * @param label (Str)
 * @return (WgTexture*)
 */
WgTexture* wg_texture_new(WgDevice* d, const WgTexture* like, Str label) {
    WgTexture* t      = wg_new(d, WI_GPUTexture, sizeof *t, label);
    const char* wrong = texture_wrong(d, like);
    const WgFormat* f = wg_format(like->format);
    WgObject own      = t->o;
    *t                = *like;
    t->o              = own;
    t->whole          = 0;
    t->o.bad          = wrong != NULL;
    if (wrong) {
        wg_error(d, WG_VALIDATION, "%s", wrong);
        return t;
    }
    if (d->lost || !wg_charge(&t->o, texture_bytes(t)))
        return t;
    const bool target =
        t->usage & USE_RENDER || f->flags & (WGF_DEPTH | WGF_STENCIL) || t->samples > 1;
    t->o.id = gpu_new_id(d->o.share->gpu);
    wg_put(d, GPU_TEXTURE_NEW,
           &(GpuTexture){.id         = t->o.id,
                         .format     = f->mtl,
                         .shape      = t->dim == DIM_3D ? GLSL_3D
                                       : t->d > 1       ? GLSL_2D_ARRAY
                                                        : GLSL_2D,
                         .samples    = (u8)t->samples,
                         .levels     = (u8)t->levels,
                         .w          = t->w,
                         .h_         = t->h,
                         .d          = t->d,
                         .zero       = true,
                         .renderable = target,
                         .line       = t->dim == DIM_1D,
                         .writable   = t->usage & USE_STORE,
                         .viewed     = t->also.n || f->mtl == MTL_BOTH},
           sizeof(GpuTexture), NULL, 0);
    return t;
}

WEB_OP(GPUDevice, createTexture) {
    WgDevice* d   = w->self;
    const WVal* a = w->a[0].dict;
    u32 size[3]   = {1, 1, 1};
    WgTexture t   = {.levels  = a[WD_GPUTextureDescriptor_mipLevelCount].u,
                     .samples = a[WD_GPUTextureDescriptor_sampleCount].u,
                     .usage   = a[WD_GPUTextureDescriptor_usage].u,
                     .format  = a[WD_GPUTextureDescriptor_format].e,
                     .dim     = (u8)a[WD_GPUTextureDescriptor_dimension].e};
    if (!triple(w, &a[WD_GPUTextureDescriptor_size], size_names, size, 1))
        return JS_EXCEPTION;
    t.w               = size[0];
    t.h               = size[1];
    t.d               = size[2];
    const WVal* views = &a[WD_GPUTextureDescriptor_viewFormats];
    if (!wg_format_on(d, t.format))
        return web_type_error(w, "The feature for this format is not on.");
    for (u32 i = 0; i < views->seq.n; i++)
        if (!wg_format_on(d, views->seq.v[i].e))
            return web_type_error(w, "The feature for this format is not on.");
    for (u32 i = 0; i < views->seq.n; i++)
        vec_push(&t.also, views->seq.v[i].e);
    return web_obj_js(wg_texture_new(d, &t, a[WD_GPUTextureDescriptor_label].s));
}

/**
 * Give the memory of a texture back.
 * @param t (WgTexture*)
 * @return (void)
 */
void wg_texture_destroy(WgTexture* t) {
    t->o.destroyed = true;
    wg_free(t);
}

WEB_OP(GPUTexture, destroy) {
    wg_texture_destroy(w->self);
    return JS_UNDEFINED;
}

#define TEXTURE ((WgTexture*)w->self)

WEB_GET(GPUTexture, width) { return js_number(TEXTURE->w); }

WEB_GET(GPUTexture, height) { return js_number(TEXTURE->h); }

WEB_GET(GPUTexture, depthOrArrayLayers) { return js_number(TEXTURE->d); }

WEB_GET(GPUTexture, mipLevelCount) { return js_number(TEXTURE->levels); }

WEB_GET(GPUTexture, sampleCount) { return js_number(TEXTURE->samples); }

WEB_GET(GPUTexture, usage) { return js_number(TEXTURE->usage); }

WEB_GET(GPUTexture, dimension) {
    return web_str(w->w, str_c(wg_enum("GPUTextureDimension")->v[TEXTURE->dim]));
}

WEB_GET(GPUTexture, format) {
    return web_str(w->w, str_c(wg_enum("GPUTextureFormat")->v[TEXTURE->format]));
}

/**
 * Return the format that a part of a texture has for programs.
 * @param t (const WgTexture*)
 * @param aspect (u8)
 * @return (i32)
 */
static i32 aspect_format(const WgTexture* t, u8 aspect) {
    const WgFormat* f = wg_format(t->format);
    if (aspect == ONLY_STENCIL && f->flags & WGF_STENCIL)
        return WE_GPUTextureFormat_stencil8;
    if (aspect == ONLY_DEPTH && f->flags & WGF_DEPTH && f->mtl == MTL_BOTH)
        return f->bytes ? WE_GPUTextureFormat_depth32float : WE_GPUTextureFormat_depth24plus;
    return t->format;
}

/**
 * Return what is wrong with the dimension of a view, or NULL.
 * @param v (const WgView*)
 * @return (const char*)
 */
static const char* dimension_wrong(const WgView* v) {
    const WgTexture* t = v->texture;
    const bool cube    = v->dim == VIEW(cube) || v->dim == VIEW(cube_array);
    const u8 of        = v->dim == VIEW(1d) ? DIM_1D : v->dim == VIEW(3d) ? DIM_3D : DIM_2D;
    if (of != t->dim || (t->samples > 1 && v->dim != VIEW(2d)))
        return "the texture cannot be seen in this dimension";
    if ((cube && (t->w != t->h || v->layers % 6)) || (v->dim == VIEW(cube) && v->layers != 6) ||
        (v->dim == VIEW(2d) && v->layers != 1))
        return "this dimension needs another number of layers";
    return NULL;
}

/**
 * Tell whether a part from one place on is inside of so many.
 * @param at (u32)
 * @param n (u32) at least 1
 * @param all (u32)
 * @return (bool)
 */
static bool within(u32 at, u32 n, u32 all) { return n && at < all && n <= all - at; }

/**
 * Return what is wrong with a view, or NULL.
 * @param v (const WgView*)
 * @return (const char*)
 */
static const char* view_wrong(const WgView* v) {
    const WgTexture* t = v->texture;
    const WgFormat* f  = wg_format(t->format);
    bool known         = v->format == t->format || v->format == aspect_format(t, v->aspect);
    for (size_t i = 0; i < t->also.n; i++)
        known |= t->also.p[i] == v->format;
    if (t->o.bad)
        return "the texture is not valid";
    if (!known)
        return "a view cannot have this format";
    if ((v->aspect == ONLY_STENCIL && !(f->flags & WGF_STENCIL)) ||
        (v->aspect == ONLY_DEPTH && !(f->flags & WGF_DEPTH)))
        return "the texture has no such part";
    if (!within(v->level, v->levels, t->levels))
        return "the texture has no such levels";
    if (!within(v->layer, v->layers, t->dim == DIM_3D ? 1 : t->d))
        return "the texture has no such layers";
    if (v->usage & ~t->usage || (t->usage & USE_TRANSIENT && v->usage != t->usage))
        return "a view has no usage that its texture has not";
    return dimension_wrong(v);
}

/**
 * Have the child make a view.
 * @param v (const WgView*)
 * @param format (u32)
 * @return (u32) its number
 */
static u32 send_view(const WgView* v, u32 format) {
    static const u8 types[] = {TYPE_1D, TYPE_2D, TYPE_ARRAY, TYPE_CUBE, TYPE_CUBES, TYPE_3D};
    WgDevice* d             = v->o.device;
    const u32 id            = gpu_new_id(d->o.share->gpu);
    wg_put(d, GPU_VIEW_NEW,
           &(GpuView){.id      = id,
                      .texture = v->texture->o.id,
                      .format  = format,
                      .type    = v->texture->samples > 1 ? TYPE_MSAA : types[v->dim],
                      .level   = (u8)v->level,
                      .levels  = (u8)v->levels,
                      .layer   = v->layer,
                      .layers  = v->layers},
           sizeof(GpuView), NULL, 0);
    return id;
}

/**
 * Make a view.
 * @param t (WgTexture*)
 * @param like (const WgView*)
 * @param label (Str)
 * @return (WgView*)
 */
static WgView* view_new(WgTexture* t, const WgView* like, Str label) {
    WgDevice* d        = t->o.device;
    WgView* v          = wg_new(d, WI_GPUTextureView, sizeof *v, label);
    const WgObject own = v->o;
    u32 size[3];
    *v         = *like;
    v->o       = own;
    v->texture = t;
    v->usage   = v->usage ? v->usage : t->usage;
    wg_level_size(t, MIN(v->level, 31), size);
    v->w              = size[0];
    v->h              = size[1];
    const char* wrong = wg_same(d, t) ? view_wrong(v) : "the texture belongs to another device";
    v->o.bad          = wrong != NULL;
    if (wrong) {
        wg_error(d, WG_VALIDATION, "%s", wrong);
        return v;
    }
    if (!t->o.id || d->lost)
        return v;
    const WgFormat *f = wg_format(v->format), *whole = wg_format(t->format);
    const bool stencil = whole->mtl == MTL_BOTH && v->aspect == ONLY_STENCIL;
    v->o.id = send_view(v, stencil ? MTL_STENCILS : whole->mtl == MTL_BOTH ? MTL_BOTH : f->mtl);
    return v;
}

/**
 * Return the view that script gave, or the one of a whole texture.
 * @param d (WgDevice*)
 * @param a (const WVal*)
 * @return (WgView*)
 */
WgView* wg_view_of(WgDevice* d, const WVal* a) {
    if (web_iface_of(a->v) != WI_GPUTexture)
        return a->p;
    WgTexture* t = a->p;
    if (!t->whole)
        t->whole = web_obj_js(view_new(t,
                                       &(WgView){.format = t->format,
                                                 .dim    = t->dim == DIM_1D   ? VIEW(1d)
                                                           : t->dim == DIM_3D ? VIEW(3d)
                                                           : t->d > 1         ? VIEW(2d_array)
                                                                              : VIEW(2d),
                                                 .levels = t->levels,
                                                 .layers = t->dim == DIM_3D ? 1 : t->d},
                                       (Str){0}));
    return js_opaque_any(t->whole, NULL);
}

WEB_OP(GPUTexture, createView) {
    WgTexture* t       = TEXTURE;
    const WVal* a      = w->a[0].dict;
    const WVal* dim    = &a[WD_GPUTextureViewDescriptor_dimension];
    const WVal* levels = &a[WD_GPUTextureViewDescriptor_mipLevelCount];
    const WVal* layers = &a[WD_GPUTextureViewDescriptor_arrayLayerCount];
    const WVal* format = &a[WD_GPUTextureViewDescriptor_format];
    WgView v           = {.aspect = (u8)a[WD_GPUTextureViewDescriptor_aspect].e,
                          .usage  = a[WD_GPUTextureViewDescriptor_usage].u,
                          .level  = a[WD_GPUTextureViewDescriptor_baseMipLevel].u,
                          .layer  = a[WD_GPUTextureViewDescriptor_baseArrayLayer].u};
    if (format->has && !wg_format_on(t->o.device, format->e))
        return web_type_error(w, "The feature for this format is not on.");
    v.format = format->has ? format->e : aspect_format(t, v.aspect);
    v.dim    = dim->has           ? (u8)dim->e
               : t->dim == DIM_1D ? VIEW(1d)
               : t->dim == DIM_3D ? VIEW(3d)
               : t->d > 1         ? VIEW(2d_array)
                                  : VIEW(2d);
    v.levels = levels->has ? levels->u : t->levels > v.level ? t->levels - v.level : 0;
    v.layers = layers->has           ? layers->u
               : v.dim == VIEW(cube) ? 6
               : v.dim == VIEW(2d_array) || v.dim == VIEW(cube_array)
                   ? (t->d > v.layer ? t->d - v.layer : 0)
                   : 1;
    if (!str_eq(a[WD_GPUTextureViewDescriptor_swizzle].s, S("rgba"))) {
        wg_error(t->o.device, WG_VALIDATION, "the feature texture-component-swizzle is not there");
        v.levels = 0;
    }
    return web_obj_js(view_new(t, &v, a[WD_GPUTextureViewDescriptor_label].s));
}

WEB_OP(GPUDevice, createSampler) {
    static const u8 wraps[] = {0, 2, 3};
    WgDevice* d             = w->self;
    const WVal* a           = w->a[0].dict;
#define OF(name) a[WD_GPUSamplerDescriptor_##name]
    WgSampler* s = wg_new(d, WI_GPUSampler, sizeof *s, OF(label).s);
    const f64 lo = OF(lodMinClamp).d, hi = OF(lodMaxClamp).d;
    const u32 many = OF(maxAnisotropy).u;
    const bool all = OF(magFilter).e && OF(minFilter).e && OF(mipmapFilter).e;
    s->filters     = OF(magFilter).e || OF(minFilter).e || OF(mipmapFilter).e;
    s->compares    = OF(compare).has;
    s->o.bad       = lo < 0 || hi < lo || !many || (many > 1 && !all);
    if (s->o.bad) {
        wg_error(d, WG_VALIDATION, "the numbers of the sampler are not possible");
        return web_obj_js(s);
    }
    if (d->lost)
        return web_obj_js(s);
    s->o.id = gpu_new_id(d->o.share->gpu);
    wg_put(d, GPU_SAMPLER_NEW,
           &(GpuSamplerNew){.id         = s->o.id,
                            .min        = (u8)OF(minFilter).e,
                            .mag        = (u8)OF(magFilter).e,
                            .mip        = (u8)(OF(mipmapFilter).e + 1),
                            .wrap       = {wraps[OF(addressModeU).e], wraps[OF(addressModeV).e],
                                           wraps[OF(addressModeW).e]},
                            .compare    = s->compares ? (u8)(OF(compare).e + 1) : 0,
                            .anisotropy = (u8)MIN(many, 16),
                            .lod_min    = (f32)lo,
                            .lod_max    = (f32)hi},
           sizeof(GpuSamplerNew), NULL, 0);
#undef OF
    return web_obj_js(s);
}

/**
 * Read which part of a texture script means; false: threw.
 * @param w (WCall*)
 * @param info (const WVal*) a GPUTexelCopyTextureInfo
 * @param size (const WVal*)
 * @param out (WgSpot*)
 * @return (bool)
 */
bool wg_spot(WCall* w, const WVal* info, const WVal* size, WgSpot* out) {
    u32 at[3] = {0}, n[3] = {1, 1, 1};
    if (!triple(w, &info[WD_GPUTexelCopyTextureInfo_origin], place_names, at, 0) ||
        !triple(w, size, size_names, n, 1))
        return false;
    *out = (WgSpot){.t      = info[WD_GPUTexelCopyTextureInfo_texture].p,
                    .level  = info[WD_GPUTexelCopyTextureInfo_mipLevel].u,
                    .aspect = (u8)info[WD_GPUTexelCopyTextureInfo_aspect].e,
                    .x      = at[0],
                    .y      = at[1],
                    .z      = at[2],
                    .w      = n[0],
                    .h      = n[1],
                    .d      = n[2]};
    return true;
}

/**
 * Return what is wrong with a part of a texture that is copied, or NULL.
 * @param d (const WgDevice*)
 * @param s (const WgSpot*)
 * @param usage (u32)
 * @return (const char*)
 */
const char* wg_spot_wrong(const WgDevice* d, const WgSpot* s, u32 usage) {
    const WgTexture* t = s->t;
    const WgFormat* f  = wg_format(t->format);
    u32 all[3];
    if (!wg_same(d, t) || t->o.bad)
        return "the texture is not valid, or belongs to another device";
    if (!(t->usage & usage))
        return "the usage of the texture does not allow a copy";
    if (s->level >= t->levels)
        return "the texture has no such level";
    wg_level_size(t, s->level, all);
    const bool special = f->flags & (WGF_DEPTH | WGF_STENCIL) || t->samples > 1;
    const u32 block    = f->flags & WGF_BLOCKS ? 4 : 1;
    if (block > 1) {
        all[0] = (all[0] + 3) & ~3u;
        all[1] = (all[1] + 3) & ~3u;
    }
    if (s->x > all[0] || s->w > all[0] - s->x || s->y > all[1] || s->h > all[1] - s->y ||
        s->z > all[2] || s->d > all[2] - s->z)
        return "the part is not inside the texture";
    if (special && (s->x || s->y || s->w != all[0] || s->h != all[1]))
        return "this texture is only copied as a whole";
    if (s->x % block || s->y % block || s->w % block || s->h % block)
        return "a part of a compressed texture consists of whole blocks";
    return NULL;
}

/**
 * Read how the bytes of an image lie.
 * @param a (const WVal*) a dictionary
 * @param at (int) index of the offset
 * @param row (int)
 * @param rows (int)
 * @return (WgLines)
 */
WgLines wg_lines(const WVal* a, int at, int row, int rows) {
    return (WgLines){.at       = a[at].ul,
                     .row      = a[row].has ? a[row].u : 0,
                     .rows     = a[rows].has ? a[rows].u : 0,
                     .has_row  = a[row].has,
                     .has_rows = a[rows].has};
}

/**
 * Return why a part of what pixels have cannot be copied to or from bytes, or NULL.
 * @param s (const WgSpot*)
 * @param out (bool) from the texture
 * @param part (u8*) 1: only the depth, 2: only the stencil of a format with both
 * @return (const char*)
 */
static const char* aspect_wrong(const WgSpot* s, bool out, u8* part) {
    const WgFormat* f = wg_format(s->t->format);
    const bool depth = f->flags & WGF_DEPTH, both = depth && f->flags & WGF_STENCIL;
    const bool stencil = s->aspect == ONLY_STENCIL || (f->flags & WGF_STENCIL && !both);
    const bool wide    = s->t->format == WE_GPUTextureFormat_depth32float ||
                         s->t->format == WE_GPUTextureFormat_depth32float_stencil8;
    *part              = !both ? 0 : stencil ? 2 : 1;
    if ((both && s->aspect == WE_GPUTextureAspect_all) || (stencil && !(f->flags & WGF_STENCIL)) ||
        (s->aspect == ONLY_DEPTH && !depth))
        return "this part of the texture cannot be copied";
    return !stencil && depth && (!f->bytes || (wide && !out))
               ? "depth of this format cannot be copied that way"
               : NULL;
}

/**
 * Check the bytes of an image, and fill in what script left out.
 * @param s (const WgSpot*)
 * @param l (WgLines*)
 * @param bytes (u64) of the memory
 * @param out (bool) from the texture
 * @param part (u8*) 1: only the depth, 2: only the stencil of a format with both
 * @return (const char*) what is wrong, or NULL
 */
const char* wg_lines_wrong(const WgSpot* s, WgLines* l, u64 bytes, bool out, u8* part) {
    const WgFormat* f = wg_format(s->t->format);
    const char* wrong = aspect_wrong(s, out, part);
    const u32 block   = f->flags & WGF_BLOCKS ? 4 : 1;
    const bool alone  = f->flags & WGF_STENCIL && *part != 1;
    const u64 row     = (u64)(s->w / block) * (alone ? 1 : f->bytes);
    const u32 rows    = s->h / block;
    if (wrong)
        return wrong;
    if ((!l->has_row && (rows > 1 || s->d > 1)) || (!l->has_rows && s->d > 1))
        return "bytesPerRow or rowsPerImage is missing";
    if ((l->has_row && l->row < row) || (l->has_rows && l->rows < rows))
        return "bytesPerRow or rowsPerImage is too small";
    l->row  = l->has_row ? l->row : (u32)row;
    l->rows = l->has_rows ? l->rows : rows;

    const __uint128_t image = (__uint128_t)l->row * l->rows;
    const u64 last          = rows ? (u64)l->row * (rows - 1) + row : 0;
    const __uint128_t need  = s->d ? image * (s->d - 1) + last : 0;
    return l->at > bytes || need > bytes - l->at ? "the image is not inside the buffer" : NULL;
}

WEB_OP(GPUQueue, writeTexture) {
    WgDevice* d = ((WgObject*)w->self)->device;
    WgSpot s;
    const u8* p;
    size_t n;
    u8 part;
    if (!wg_spot(w, w->a[0].dict, &w->a[3], &s) || !wg_bytes(w, &w->a[1], 0, NULL, &p, &n))
        return JS_EXCEPTION;
    WgLines l =
        wg_lines(w->a[2].dict, WD_GPUTexelCopyBufferLayout_offset,
                 WD_GPUTexelCopyBufferLayout_bytesPerRow, WD_GPUTexelCopyBufferLayout_rowsPerImage);
    if (d->lost)
        return JS_UNDEFINED;
    const char* wrong = wg_spot_wrong(d, &s, USE_COPY_DST);
    if (!wrong && s.t->o.destroyed)
        wrong = "the texture was destroyed";
    if (!wrong)
        wrong = wg_lines_wrong(&s, &l, n, false, &part);
    if (wrong)
        wg_error(d, WG_VALIDATION, "%s", wrong);
    if (wrong || !s.w || !s.h || !s.d || !s.t->o.id)
        return JS_UNDEFINED;
    const WgFormat* f = wg_format(s.t->format);
    const u32 block = f->flags & WGF_BLOCKS ? 4 : 1, rows = s.h / block;
    const u32 row = s.w / block * (part == 2 ? 1 : f->bytes);
    u32 all[3];
    wg_level_size(s.t, s.level, all);
    Buf tight = {0};
    for (u32 z = 0; z < s.d; z++) {
        const u8* from = p + l.at + (u64)z * l.row * l.rows;
        tight.n        = 0;
        for (u32 y = 0; y < rows; y++)
            buf_put(&tight, from + (u64)y * l.row, row);
        wg_put(d, GPU_TEXTURE_PUT,
               &(GpuRegion){.id          = s.t->o.id,
                            .level       = s.level,
                            .x           = s.x,
                            .y           = s.y,
                            .z           = s.z + z,
                            .w           = MIN(s.w, all[0] - s.x),
                            .h_          = MIN(s.h, all[1] - s.y),
                            .d           = 1,
                            .row_bytes   = row,
                            .image_bytes = row * rows,
                            .part        = part},
               sizeof(GpuRegion), tight.p, tight.n);
    }
    buf_free(&tight);
    return JS_UNDEFINED;
}

/**
 * Write a row of pixels, red first and eight bits each, into a format.
 * @param format (i32)
 * @param from (const u8*)
 * @param to (u8*)
 * @param n (u32)
 * @return (bool) false: this format takes no pictures
 */
static bool convert_row(i32 format, const u8* from, u8* to, u32 n) {
    const WgFormat* f = wg_format(format);
    const i32 plain   = wg_format_plain(format);
    for (u32 i = 0; i < n; i++, from += 4, to += f->bytes) {
        switch (plain) {
        case WE_GPUTextureFormat_r8unorm:
        case WE_GPUTextureFormat_rg8unorm:
        case WE_GPUTextureFormat_rgba8unorm:
            memcpy(to, from, f->bytes);
            break;
        case WE_GPUTextureFormat_bgra8unorm:
            to[0] = from[2];
            to[1] = from[1];
            to[2] = from[0];
            to[3] = from[3];
            break;
        case WE_GPUTextureFormat_r16float:
        case WE_GPUTextureFormat_rg16float:
        case WE_GPUTextureFormat_rgba16float:
            for (int k = 0; k < f->channels; k++) {
                const u16 h = half_of((f32)from[k] / 255.0f);
                memcpy(to + k * 2, &h, 2);
            }
            break;
        case WE_GPUTextureFormat_r32float:
        case WE_GPUTextureFormat_rg32float:
        case WE_GPUTextureFormat_rgba32float:
            for (int k = 0; k < f->channels; k++) {
                const f32 x = (f32)from[k] / 255.0f;
                memcpy(to + k * 4, &x, 4);
            }
            break;
        case WE_GPUTextureFormat_rgb10a2unorm: {
            const u32 x = (from[0] * 1023u + 127) / 255 | (from[1] * 1023u + 127) / 255 << 10 |
                          (from[2] * 1023u + 127) / 255 << 20 | (from[3] * 3u + 127) / 255 << 30;
            memcpy(to, &x, 4);
            break;
        }
        default:
            return false;
        }
    }
    return true;
}

typedef struct WgPicture {
    ImgSrc image;
    const ImageData* data;
    const u8* bytes;
    u32 w, h;
} WgPicture;

/**
 * Get a row of a picture, red first; its colors are multiplied by alpha or not, as is wanted.
 * @param p (const WgPicture*)
 * @param x (u32)
 * @param y (u32)
 * @param n (u32)
 * @param premultiplied (bool)
 * @param out (u8*)
 * @return (void)
 */
static void picture_row(const WgPicture* p, u32 x, u32 y, u32 n, bool premultiplied, u8* out) {
    if (p->data) {
        memcpy(out, p->bytes + ((size_t)y * p->w + x) * 4, (size_t)n * 4);
        for (u32 i = 0; premultiplied && i < n; i++)
            for (int k = 0; k < 3; k++)
                out[i * 4 + k] = (u8)((out[i * 4 + k] * out[i * 4 + 3] + 127) / 255);
        return;
    }
    const Surface* s = p->image.s;
    if (!s) {
        memset(out, 0, (size_t)n * 4);
        return;
    }
    const u32* px = s->px + (size_t)y * (size_t)s->stride + x;
    if (!premultiplied) {
        surface_to_rgba(out, px, n);
        return;
    }
    for (u32 i = 0; i < n; i++) {
        out[i * 4]     = (u8)(px[i] >> 16);
        out[i * 4 + 1] = (u8)(px[i] >> 8);
        out[i * 4 + 2] = (u8)px[i];
        out[i * 4 + 3] = (u8)(px[i] >> 24);
    }
}

/**
 * Get the picture that script names.
 * @param w (WCall*)
 * @param v (const WVal*)
 * @param out (WgPicture*)
 * @return (int)
 */
static int picture_of(WCall* w, const WVal* v, WgPicture* out) {
    *out = (WgPicture){0};
    if (web_iface_of(v->v) == WI_ImageData) {
        size_t n;
        u8* p;
        out->data = v->p;
        if (!js_buffer_bytes(out->data->data, &p, &n, NULL, NULL) || out->data->f16 ||
            n < (size_t)out->data->w * out->data->h * 4) {
            web_fail(w, "InvalidStateError", "The ImageData has no bytes.");
            return -1;
        }
        out->bytes = p;
        out->w     = out->data->w;
        out->h     = out->data->h;
        return 1;
    }
    const int got = img_source(w, v, &out->image);
    if (got < 0)
        return got;
    if (!got && out->image.bitmap) {
        out->w = (u32)out->image.w;
        out->h = (u32)out->image.h;
        return 1;
    }
    if (!got || !out->image.s) {
        web_fail(w, "InvalidStateError", "The source has no picture yet.");
        return -1;
    }
    if (!out->image.clean) {
        img_source_free(&out->image);
        web_fail(w, "SecurityError", "The picture comes from another origin.");
        return -1;
    }
    if (web_iface_of(v->v) == WI_HTMLVideoElement && !img_source_resize(&out->image)) {
        web_fail(w, "OperationError", "The picture is too large.");
        return -1;
    }
    out->w = (u32)out->image.s->w;
    out->h = (u32)out->image.s->h;

    Surface* own = surface_masked(w->w, out->image.s, 0, 0, (int)out->w, (int)out->h);
    if (own) {
        img_source_free(&out->image);
        out->image.s   = own;
        out->image.own = true;
    }
    return 1;
}

/**
 * Send a part of a picture.
 * @param d (WgDevice*)
 * @param p (const WgPicture*)
 * @param from (const u32*) x and y in the picture
 * @param flip (bool)
 * @param s (const WgSpot*)
 * @param premultiplied (bool)
 * @return (void)
 */
static void send_picture(WgDevice* d, const WgPicture* p, const u32* from, bool flip,
                         const WgSpot* s, bool premultiplied) {
    const u32 row = s->w * wg_format(s->t->format)->bytes;
    u8* pixels    = xmalloc((size_t)s->w * 4);
    u8* bytes     = xmalloc((size_t)row * s->h);
    for (u32 y = 0; y < s->h; y++) {
        picture_row(p, from[0], from[1] + (flip ? s->h - 1 - y : y), s->w, premultiplied, pixels);
        convert_row(s->t->format, pixels, bytes + (size_t)y * row, s->w);
    }
    wg_put(d, GPU_TEXTURE_PUT,
           &(GpuRegion){.id          = s->t->o.id,
                        .level       = s->level,
                        .x           = s->x,
                        .y           = s->y,
                        .z           = s->z,
                        .w           = s->w,
                        .h_          = s->h,
                        .d           = 1,
                        .row_bytes   = row,
                        .image_bytes = row * s->h},
           sizeof(GpuRegion), bytes, (size_t)row * s->h);
    free(pixels);
    free(bytes);
}

WEB_OP(GPUQueue, copyExternalImageToTexture) {
    static const u8 flat[] = {WD_GPUOrigin2DDict_x, WD_GPUOrigin2DDict_y, WD_GPUOrigin2DDict_y};
    WgDevice* d            = ((WgObject*)w->self)->device;
    const WVal *a = w->a[0].dict, *b = w->a[1].dict;
    u32 from[3] = {0};
    WgPicture p;
    WgSpot s;
    u8 test[16];
    if (!wg_spot(w, b, &w->a[2], &s) ||
        !triple(w, &a[WD_GPUCopyExternalImageSourceInfo_origin], flat, from, 0) ||
        picture_of(w, &a[WD_GPUCopyExternalImageSourceInfo_source], &p) < 0)
        return JS_EXCEPTION;
    if (from[0] > p.w || s.w > p.w - from[0] || from[1] > p.h || s.h > p.h - from[1] || s.d > 1) {
        img_source_free(&p.image);
        return web_fail(w, "OperationError", "The part is not inside the picture.");
    }
    const char* wrong = wg_spot_wrong(d, &s, USE_COPY_DST);
    if (!wrong && s.t->o.destroyed)
        wrong = "the texture was destroyed";
    if (!wrong && (!(s.t->usage & USE_RENDER) || s.t->dim != DIM_2D || s.t->samples > 1))
        wrong = "a texture that takes pictures is flat and has RENDER_ATTACHMENT";
    if (!wrong && !convert_row(s.t->format, (const u8[4]){0}, test, 1))
        wrong = "this format takes no pictures";
    if (wrong)
        wg_error(d, WG_VALIDATION, "%s", wrong);
    else if (s.w && s.h && s.d && s.t->o.id && !d->lost)
        send_picture(d, &p, from, a[WD_GPUCopyExternalImageSourceInfo_flipY].b, &s,
                     b[WD_GPUCopyExternalImageDestInfo_premultipliedAlpha].b);
    img_source_free(&p.image);
    return JS_UNDEFINED;
}
