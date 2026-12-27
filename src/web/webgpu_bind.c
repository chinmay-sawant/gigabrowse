#include "webgpu.h"

enum {
    BUFFER_UNIFORM = 0x40,
    BUFFER_STORAGE = 0x80,
    TEXTURE_BIND   = 4,
    TEXTURE_STORE  = 8,
    STAGE_VERTEX   = 1
};

/**
 * Free a layout of a group.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void group_layout_finalize(JSRuntime* rt, void* p) {
    vec_free(&((WgGroupLayout*)p)->entries);
    wg_object_finalize(rt, p);
}

/**
 * Mark the groups of a layout.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void layout_trace(JSTracer* t, void* p) {
    wg_object_trace(t, p);
    for (int i = 0; i < WG_GROUPS; i++)
        wg_trace(t, ((WgLayout*)p)->group[i]);
}

/**
 * Free a layout.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void layout_finalize(JSRuntime* rt, void* p) {
    for (int i = 0; i < WG_GROUPS; i++)
        free(((WgLayout*)p)->slots[i]);
    wg_object_finalize(rt, p);
}

/**
 * Mark what a group has.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void group_trace(JSTracer* t, void* p) {
    const WgGroup* g = p;
    wg_object_trace(t, p);
    wg_trace(t, g->layout);
    for (size_t i = 0; g->bound && i < g->layout->entries.n; i++)
        wg_trace(t, g->bound[i].object);
}

/**
 * Free a group.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void group_finalize(JSRuntime* rt, void* p) {
    free(((WgGroup*)p)->bound);
    wg_object_finalize(rt, p);
}

WEB_CLASS(GPUBindGroupLayout, .trace = wg_object_trace, .finalize = group_layout_finalize);
WEB_CLASS(GPUPipelineLayout, .trace = layout_trace, .finalize = layout_finalize);
WEB_CLASS(GPUBindGroup, .trace = group_trace, .finalize = group_finalize);

/**
 * Tell whether two layouts are the same for a pipeline.
 * @param a (const WgGroupLayout*)
 * @param b (const WgGroupLayout*)
 * @return (bool)
 */
bool wg_layout_same(const WgGroupLayout* a, const WgGroupLayout* b) {
    if (a == b)
        return true;
    const size_t n = a ? a->entries.n : 0;
    if (n != (b ? b->entries.n : 0) || (a && b && a->own != b->own))
        return false;
    return !n || !memcmp(a->entries.p, b->entries.p, n * sizeof *a->entries.p);
}

/**
 * Compare two entries by their number.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_binding(const void* a, const void* b) {
    const u32 x = ((const WgEntry*)a)->binding, y = ((const WgEntry*)b)->binding;
    return x < y ? -1 : x > y;
}

/**
 * Return what is wrong with an entry, or NULL.
 * @param d (const WgDevice*)
 * @param e (const WgEntry*)
 * @return (const char*)
 */
static const char* entry_wrong(const WgDevice* d, const WgEntry* e) {
    const WgFormat* f = e->kind == WGSL_BIND_STORAGE_TEXTURE ? wg_format(e->format) : NULL;
    const bool writes = e->kind == WGSL_BIND_STORAGE || (f && e->access & WGSL_WRITE);
    if (e->visibility > 7)
        return "the visibility is unknown";
    if (e->binding >= d->limit[WGL_BINDINGS])
        return "the number of the binding is above the limit";
    if (writes && e->visibility & STAGE_VERTEX)
        return "a vertex shader cannot write to what it is given";
    if (e->multisampled &&
        (e->dim != WE_GPUTextureViewDimension_2d || e->sample == WE_GPUTextureSampleType_float))
        return "a texture with samples is flat and cannot be filtered";
    if (!f)
        return NULL;
    if (e->dim == WE_GPUTextureViewDimension_cube ||
        e->dim == WE_GPUTextureViewDimension_cube_array)
        return "a storage texture cannot be a cube";
    const bool bgra = e->format == WE_GPUTextureFormat_bgra8unorm && e->access == WGSL_WRITE &&
                      wg_has(d, WE_GPUFeatureName_bgra8unorm_storage);
    const u32 need = e->access == WGSL_WRITE  ? WGF_WRITE
                     : e->access == WGSL_READ ? WGF_READ
                                              : WGF_BOTH;
    return bgra || f->flags & need ? NULL : "this format cannot be used that way";
}

/**
 * Return what is wrong with how many things there are, or NULL.
 * @param d (const WgDevice*)
 * @param groups (WgGroupLayout* const*)
 * @param n (u32)
 * @return (const char*)
 */
static const char* counts_wrong(const WgDevice* d, WgGroupLayout* const* groups, u32 n) {
    static const WgLimit most[]     = {[WGSL_BIND_UNIFORM]         = WGL_UNIFORM_BUFFERS,
                                       [WGSL_BIND_STORAGE]         = WGL_STORAGE_BUFFERS,
                                       [WGSL_BIND_STORAGE_READ]    = WGL_STORAGE_BUFFERS,
                                       [WGSL_BIND_SAMPLER]         = WGL_SAMPLERS,
                                       [WGSL_BIND_TEXTURE]         = WGL_SAMPLED,
                                       [WGSL_BIND_STORAGE_TEXTURE] = WGL_STORAGE_TEXTURES};
    u32 count[WG_STAGES][WGL_COUNT] = {0}, uniform = 0, storage = 0;
    for (u32 g = 0; g < n; g++)
        for (size_t i = 0; groups[g] && i < groups[g]->entries.n; i++) {
            const WgEntry* e = &groups[g]->entries.p[i];
            uniform += e->dynamic && e->kind == WGSL_BIND_UNIFORM;
            storage += e->dynamic && e->kind != WGSL_BIND_UNIFORM;
            for (int s = 0; s < WG_STAGES; s++)
                if (e->visibility >> s & 1 && ++count[s][most[e->kind]] > d->limit[most[e->kind]])
                    return "there are more bindings for one stage than the limit";
        }
    return uniform > d->limit[WGL_DYNAMIC_UNIFORM] || storage > d->limit[WGL_DYNAMIC_STORAGE]
               ? "there are more dynamic offsets than the limit"
               : NULL;
}

/**
 * Make a layout of a group; one that is not possible is reported.
 * @param d (WgDevice*)
 * @param entries (const WgEntry*)
 * @param n (size_t)
 * @param label (Str)
 * @param out (const char**) NULL: what is wrong is reported
 * @return (WgGroupLayout*)
 */
WgGroupLayout* wg_group_layout(WgDevice* d, const WgEntry* entries, size_t n, Str label,
                               const char** out) {
    WgGroupLayout* l  = wg_new(d, WI_GPUBindGroupLayout, sizeof *l, label);
    const char* wrong = NULL;
    for (size_t i = 0; i < n; i++) {
        vec_push(&l->entries, entries[i]);
        l->dynamic += entries[i].dynamic;
        wrong = wrong ? wrong : entry_wrong(d, &entries[i]);
    }
    if (n)
        sort_stable(l->entries.p, n, sizeof *l->entries.p, by_binding);
    for (size_t i = 1; i < n; i++)
        if (l->entries.p[i].binding == l->entries.p[i - 1].binding)
            wrong = "two entries have the same number";
    if (!wrong)
        wrong = counts_wrong(d, &l, 1);
    l->o.bad = wrong != NULL;
    if (out)
        *out = wrong;
    else if (wrong)
        wg_error(d, WG_VALIDATION, "%s", wrong);
    return l;
}

/**
 * Read an entry of a layout. Returns false when it does not have just one kind.
 * @param a (const WVal*) the dictionary
 * @param e (WgEntry*) all zero
 * @return (bool)
 */
static bool read_entry(const WVal* a, WgEntry* e) {
    static const u8 buffers[]  = {WGSL_BIND_UNIFORM, WGSL_BIND_STORAGE, WGSL_BIND_STORAGE_READ};
    static const u8 accesses[] = {WGSL_WRITE, WGSL_READ, WGSL_READ_WRITE};
    const WVal *buffer         = &a[WD_GPUBindGroupLayoutEntry_buffer],
               *sampler        = &a[WD_GPUBindGroupLayoutEntry_sampler],
               *texture        = &a[WD_GPUBindGroupLayoutEntry_texture],
               *storage        = &a[WD_GPUBindGroupLayoutEntry_storageTexture];
    e->binding                 = a[WD_GPUBindGroupLayoutEntry_binding].u;
    e->visibility              = (u8)MIN(a[WD_GPUBindGroupLayoutEntry_visibility].u, 255);
    if (buffer->has) {
        e->kind     = buffers[buffer->dict[WD_GPUBufferBindingLayout_type].e];
        e->dynamic  = buffer->dict[WD_GPUBufferBindingLayout_hasDynamicOffset].b;
        e->min_size = buffer->dict[WD_GPUBufferBindingLayout_minBindingSize].ul;
    }
    if (sampler->has) {
        e->kind   = WGSL_BIND_SAMPLER;
        e->sample = (u8)sampler->dict[WD_GPUSamplerBindingLayout_type].e;
    }
    if (texture->has) {
        e->kind         = WGSL_BIND_TEXTURE;
        e->sample       = (u8)texture->dict[WD_GPUTextureBindingLayout_sampleType].e;
        e->dim          = (u8)texture->dict[WD_GPUTextureBindingLayout_viewDimension].e;
        e->multisampled = texture->dict[WD_GPUTextureBindingLayout_multisampled].b;
    }
    if (storage->has) {
        e->kind   = WGSL_BIND_STORAGE_TEXTURE;
        e->access = accesses[storage->dict[WD_GPUStorageTextureBindingLayout_access].e];
        e->format = storage->dict[WD_GPUStorageTextureBindingLayout_format].e;
        e->dim    = (u8)storage->dict[WD_GPUStorageTextureBindingLayout_viewDimension].e;
    }
    return buffer->has + sampler->has + texture->has + storage->has == 1;
}

WEB_OP(GPUDevice, createBindGroupLayout) {
    WgDevice* d    = w->self;
    const WVal* a  = w->a[0].dict;
    const WSeq all = a[WD_GPUBindGroupLayoutDescriptor_entries].seq;
    WgEntry* e     = arena_array(&w->ar, WgEntry, all.n + 1);
    bool ok        = true;
    for (u32 i = 0; i < all.n; i++) {
        ok &= read_entry(all.v[i].dict, &e[i]);
        if (e[i].kind == WGSL_BIND_STORAGE_TEXTURE && !wg_format_on(d, e[i].format))
            return web_type_error(w, "The feature for this format is not on.");
    }
    const Str label  = a[WD_GPUBindGroupLayoutDescriptor_label].s;
    WgGroupLayout* l = wg_group_layout(d, e, ok ? all.n : 0, label, NULL);
    if (!ok) {
        l->o.bad = true;
        wg_error(d, WG_VALIDATION, "an entry of a layout has one kind that is supported");
    }
    return web_obj_js(l);
}

/**
 * Give every binding its slots in the stages that see it.
 * @param l (WgLayout*)
 * @return (void)
 */
static void assign_slots(WgLayout* l) {
    u8 next[WG_STAGES][3] = {0};
    for (u32 g = 0; g < l->ngroups; g++) {
        const WgGroupLayout* b = l->group[g];
        const size_t n         = b ? b->entries.n : 0;
        l->slots[g]            = xcalloc(n + 1, WG_STAGES);
        for (size_t i = 0; i < n; i++) {
            const u8 kind = b->entries.p[i].kind;
            const int k   = kind <= WGSL_BIND_STORAGE_READ ? GPU_BIND_BUFFER
                            : kind == WGSL_BIND_SAMPLER    ? GPU_BIND_SAMPLER
                                                           : GPU_BIND_TEXTURE;
            for (int s = 0; s < WG_STAGES; s++)
                if (b->entries.p[i].visibility >> s & 1)
                    l->slots[g][i * WG_STAGES + (size_t)s] = next[s][k]++;
        }
    }
}

/**
 * Make a layout of a pipeline; one that is not possible is reported.
 * @param d (WgDevice*)
 * @param groups (WgGroupLayout* const*) NULL among them: nothing is there
 * @param n (u32)
 * @param label (Str)
 * @param out (const char**) NULL: what is wrong is reported
 * @return (WgLayout*)
 */
WgLayout* wg_layout(WgDevice* d, WgGroupLayout* const* groups, u32 n, Str label, const char** out) {
    WgLayout* l = wg_new(d, WI_GPUPipelineLayout, sizeof *l, label);
    if (n > d->limit[WGL_GROUPS]) {
        if (out)
            *out = "there are more groups than the limit";
        else
            wg_error(d, WG_VALIDATION, "there are more groups than the limit");
        l->o.bad = true;
        return l;
    }
    l->ngroups = n;
    for (u32 i = 0; i < n; i++) {
        l->group[i] = groups[i];
        l->o.bad |=
            out ? groups[i] && groups[i]->o.bad : !wg_usable(d, groups[i], "layout of a group");
    }
    const char* wrong = l->o.bad ? NULL : counts_wrong(d, groups, n);
    if (out && wrong)
        *out = wrong;
    else if (wrong)
        wg_error(d, WG_VALIDATION, "%s", wrong);
    l->o.bad |= wrong != NULL;
    if (!l->o.bad)
        assign_slots(l);
    return l;
}

WEB_OP(GPUDevice, createPipelineLayout) {
    WgDevice* d            = w->self;
    const WVal* a          = w->a[0].dict;
    const WSeq all         = a[WD_GPUPipelineLayoutDescriptor_bindGroupLayouts].seq;
    WgGroupLayout** groups = arena_array(&w->ar, WgGroupLayout*, all.n + 1);
    for (u32 i = 0; i < all.n; i++) {
        groups[i] = all.v[i].kind == WT_IFACE ? all.v[i].p : NULL;
        if (groups[i] && groups[i]->own) {
            WgLayout* l = wg_layout(d, NULL, 0, (Str){0}, NULL);
            l->o.bad    = true;
            wg_error(d, WG_VALIDATION, "a layout that a pipeline made is only for that one");
            return web_obj_js(l);
        }
    }
    return web_obj_js(wg_layout(d, groups, all.n, a[WD_GPUPipelineLayoutDescriptor_label].s, NULL));
}

/**
 * Take a buffer for an entry; returns what is wrong, or NULL.
 * @param d (const WgDevice*)
 * @param e (const WgEntry*)
 * @param v (const WVal*) a buffer, or a part of one
 * @param out (WgBound*)
 * @return (const char*)
 */
static const char* bind_buffer(const WgDevice* d, const WgEntry* e, const WVal* v, WgBound* out) {
    const bool part = v->kind == WT_DICT;
    if (e->kind > WGSL_BIND_STORAGE_READ || (!part && web_iface_of(v->v) != WI_GPUBuffer))
        return "a binding is of another kind than its layout says";
    WgBuffer* b      = part ? v->dict[WD_GPUBufferBinding_buffer].p : v->p;
    const u64 at     = part ? v->dict[WD_GPUBufferBinding_offset].ul : 0;
    const bool sized = part && v->dict[WD_GPUBufferBinding_size].has;
    const u64 size = sized ? v->dict[WD_GPUBufferBinding_size].ul : b->size > at ? b->size - at : 0;
    const bool uniform = e->kind == WGSL_BIND_UNIFORM;
    *out               = (WgBound){&b->o, at, size};
    if (!wg_same(d, b) || b->o.bad)
        return "a buffer is not valid, or belongs to another device";
    if (!(b->usage & (uniform ? BUFFER_UNIFORM : BUFFER_STORAGE)))
        return "the usage of a buffer does not allow this binding";
    if (at > b->size || size > b->size - at || !size)
        return "a binding is not inside its buffer, or empty";
    if (at % d->limit[uniform ? WGL_UNIFORM_ALIGN : WGL_STORAGE_ALIGN] || (!uniform && size % 4))
        return "the offset or size of a binding is not aligned";
    if (size > d->limit[uniform ? WGL_UNIFORM_SIZE : WGL_STORAGE_SIZE])
        return "a binding is larger than the limit";
    return size < e->min_size ? "a binding is smaller than its layout says" : NULL;
}

/**
 * Tell whether a texture gives what a layout says.
 * @param d (const WgDevice*)
 * @param v (const WgView*)
 * @param e (const WgEntry*)
 * @return (bool)
 */
static bool gives_it(const WgDevice* d, const WgView* v, const WgEntry* e) {
    const WgFormat* f = wg_format(v->format);
    const bool wide   = f->mtl == 55 || f->mtl == 105 || f->mtl == 125;
    const bool filter =
        f->flags & WGF_FILTER || (wide && wg_has(d, WE_GPUFeatureName_float32_filterable));
    switch (e->sample) {
    case WE_GPUTextureSampleType_float:
        return f->gives == WGSL_F32 && filter;
    case WE_GPUTextureSampleType_unfilterable_float:
        return f->gives == WGSL_F32;
    case WE_GPUTextureSampleType_depth:
        return f->flags & WGF_DEPTH && v->aspect != WE_GPUTextureAspect_stencil_only;
    case WE_GPUTextureSampleType_sint:
        return f->gives == WGSL_I32;
    default:
        return f->gives == WGSL_U32;
    }
}

/**
 * Take a texture for an entry; returns what is wrong, or NULL.
 * @param d (WgDevice*)
 * @param e (const WgEntry*)
 * @param a (const WVal*)
 * @param out (WgBound*)
 * @return (const char*)
 */
static const char* bind_texture(WgDevice* d, const WgEntry* e, const WVal* a, WgBound* out) {
    const WebIfaceId id = web_iface_of(a->v);
    if (id != WI_GPUTexture && id != WI_GPUTextureView)
        return "a binding is of another kind than its layout says";
    const WgView* v    = wg_view_of(d, a);
    const WgFormat* f  = wg_format(v->format);
    const bool storage = e->kind == WGSL_BIND_STORAGE_TEXTURE;
    out->object        = (WgObject*)v;
    if (!wg_same(d, v) || v->o.bad)
        return "a view is not valid, or belongs to another device";
    if (!(v->usage & (storage ? TEXTURE_STORE : TEXTURE_BIND)))
        return "the usage of a texture does not allow this binding";
    if (v->dim != e->dim)
        return "a texture has another dimension than its layout says";
    if (storage)
        return v->format != e->format ? "a storage texture has another format than its layout says"
               : v->levels != 1       ? "a storage texture has one level"
                                      : NULL;
    if (e->multisampled != (v->texture->samples > 1))
        return "a texture has another number of samples than its layout says";
    if (f->flags & WGF_DEPTH && f->flags & WGF_STENCIL && v->aspect == WE_GPUTextureAspect_all)
        return "a view for programs has the depth or the stencil, not both";
    return gives_it(d, v, e) ? NULL : "a texture gives something else than its layout says";
}

/**
 * Take a sampler for an entry; returns what is wrong, or NULL.
 * @param d (const WgDevice*)
 * @param e (const WgEntry*)
 * @param a (const WVal*)
 * @param out (WgBound*)
 * @return (const char*)
 */
static const char* bind_sampler(const WgDevice* d, const WgEntry* e, const WVal* a, WgBound* out) {
    if (web_iface_of(a->v) != WI_GPUSampler)
        return "a binding is of another kind than its layout says";
    WgSampler* s = a->p;
    out->object  = &s->o;
    if (!wg_same(d, s) || s->o.bad)
        return "a sampler is not valid, or belongs to another device";
    if (s->compares != (e->sample == WE_GPUSamplerBindingType_comparison) ||
        (s->filters && e->sample == WE_GPUSamplerBindingType_non_filtering))
        return "a sampler does something else than its layout says";
    return NULL;
}

/**
 * Take all that a group has; returns what is wrong, or NULL.
 * @param d (WgDevice*)
 * @param g (WgGroup*)
 * @param all (WSeq)
 * @return (const char*)
 */
static const char* bind_all(WgDevice* d, WgGroup* g, WSeq all) {
    const WgGroupLayout* l = g->layout;
    if (all.n != l->entries.n)
        return "a group has as many entries as its layout";
    for (u32 i = 0; i < all.n; i++) {
        const WVal* a = all.v[i].dict;
        const WVal* r = &a[WD_GPUBindGroupEntry_resource];
        const u32 at  = a[WD_GPUBindGroupEntry_binding].u;
        size_t k      = 0;
        while (k < l->entries.n && l->entries.p[k].binding != at)
            k++;
        if (k == l->entries.n || g->bound[k].object)
            return "an entry of a group is not in its layout, or there twice";
        const WgEntry* e  = &l->entries.p[k];
        const char* wrong = e->kind <= WGSL_BIND_STORAGE_READ ? bind_buffer(d, e, r, &g->bound[k])
                            : e->kind == WGSL_BIND_SAMPLER    ? bind_sampler(d, e, r, &g->bound[k])
                                                              : bind_texture(d, e, r, &g->bound[k]);
        if (wrong)
            return wrong;
    }
    return NULL;
}

WEB_OP(GPUDevice, createBindGroup) {
    WgDevice* d   = w->self;
    const WVal* a = w->a[0].dict;
    WgGroup* g    = wg_new(d, WI_GPUBindGroup, sizeof *g, a[WD_GPUBindGroupDescriptor_label].s);
    g->layout     = a[WD_GPUBindGroupDescriptor_layout].p;
    g->bound      = xcalloc(g->layout->entries.n + 1, sizeof *g->bound);
    if (!wg_usable(d, g->layout, "layout")) {
        g->o.bad = true;
        return web_obj_js(g);
    }
    const char* wrong = bind_all(d, g, a[WD_GPUBindGroupDescriptor_entries].seq);
    g->o.bad          = wrong != NULL;
    if (wrong)
        wg_error(d, WG_VALIDATION, "%s", wrong);
    return web_obj_js(g);
}
