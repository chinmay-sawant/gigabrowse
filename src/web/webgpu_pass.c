#include "webgpu.h"

enum {
    BUFFER_INDEX      = 0x10,
    BUFFER_VERTEX     = 0x20,
    BUFFER_INDIRECT   = 0x100,
    TEXTURE_RENDER    = 0x10,
    TEXTURE_TRANSIENT = 0x20,
    LOAD              = WE_GPULoadOp_load
};

WEB_CLASS(GPURenderPassEncoder, .trace = wg_encoder_trace, .finalize = wg_encoder_finalize);
WEB_CLASS(GPUComputePassEncoder, .trace = wg_encoder_trace, .finalize = wg_encoder_finalize);
WEB_CLASS(GPURenderBundleEncoder, .trace = wg_encoder_trace, .finalize = wg_encoder_finalize);

/**
 * Tell whether two uses concern the same part of an object.
 * @param a (const WgUse*)
 * @param b (const WgUse*)
 * @return (bool)
 */
static bool meet(const WgUse* a, const WgUse* b) {
    return a->object == b->object && (!a->aspects || a->aspects & b->aspects) &&
           (!a->levels || (a->level < b->level + b->levels && b->level < a->level + a->levels &&
                           a->layer < b->layer + b->layers && b->layer < a->layer + a->layers));
}

/**
 * Note how something is used in a pass.
 * @param s (WgPassState*)
 * @param u (WgUse)
 * @return (bool) false: it does not go together with another use
 */
bool wg_uses_add(WgPassState* s, WgUse u) {
    u32* head = &s->bucket[(uintptr_t)u.object >> 5 & (WG_BUCKETS - 1)];
    for (u32 i = *head; i; i = s->uses.p[i - 1].next) {
        const WgUse* o = &s->uses.p[i - 1];
        if (!meet(o, &u))
            continue;
        if (o->only || u.only || o->writes != u.writes)
            return false;
        if (o->level == u.level && o->levels == u.levels && o->layer == u.layer &&
            o->layers == u.layers && o->aspects == u.aspects)
            return true;
    }
    u.next = *head;
    vec_push(&s->uses, u);
    *head = (u32)s->uses.n;
    return true;
}

/**
 * Forget how things are used: another dispatch has its own rules.
 * @param s (WgPassState*)
 * @return (void)
 */
static void uses_clear(WgPassState* s) {
    s->uses.n = 0;
    memset(s->bucket, 0, sizeof s->bucket);
}

/**
 * Forget what was set in a pass.
 * @param s (WgPassState*)
 * @return (void)
 */
void wg_pass_forget(WgPassState* s) {
    s->pipeline     = NULL;
    s->index        = NULL;
    s->dirty_groups = s->dirty_buffers = UINT32_MAX;
    s->dirty_pipeline                  = true;
    memset(s->group, 0, sizeof s->group);
    memset(s->vertex, 0, sizeof s->vertex);
}

/**
 * Free what a pass has.
 * @param s (WgPassState*)
 * @return (void)
 */
void wg_pass_free(WgPassState* s) {
    for (int i = 0; i < WG_GROUPS; i++)
        free(s->offsets[i]);
    vec_free(&s->counted);
    vec_free(&s->uses);
    buf_free(&s->binds);
}

/**
 * Make the encoder of a pass.
 * @param e (WgEncoder*)
 * @param iface (WebIfaceId)
 * @param label (Str)
 * @return (WgEncoder*)
 */
static WgEncoder* pass_new(WgEncoder* e, WebIfaceId iface, Str label) {
    WgEncoder* p    = wg_new(e->o.device, iface, sizeof *p, label);
    WgPassState* s  = &p->pass;
    p->parent       = e;
    s->counting     = -1;
    s->depth        = -1;
    s->samples      = 1;
    s->dirty_groups = s->dirty_buffers = UINT32_MAX;
    s->dirty_pipeline                  = true;
    memset(s->color, -1, sizeof s->color);
    if (wg_encoding(e))
        e->busy = true;
    else
        p->ended = true;
    return p;
}

WEB_OP(GPUDevice, createRenderBundleEncoder) {
    WgDevice* d    = w->self;
    const WVal* a  = w->a[0].dict;
    const WSeq all = a[WD_GPURenderBundleEncoderDescriptor_colorFormats].seq;
    const WVal* z  = &a[WD_GPURenderBundleEncoderDescriptor_depthStencilFormat];
    bool on        = !z->has || wg_format_on(d, z->e);
    for (u32 i = 0; i < all.n; i++)
        on &= all.v[i].kind != WT_ENUM || wg_format_on(d, all.v[i].e);
    if (!on)
        return web_type_error(w, "The feature for a format is not on.");
    WgEncoder* e     = wg_new(d, WI_GPURenderBundleEncoder, sizeof *e,
                              a[WD_GPURenderBundleEncoderDescriptor_label].s);
    WgPassState* s   = &e->pass;
    s->draws         = true;
    s->counting      = -1;
    s->depth         = z->has ? z->e : -1;
    s->samples       = a[WD_GPURenderBundleEncoderDescriptor_sampleCount].u;
    s->keeps_depth   = a[WD_GPURenderBundleEncoderDescriptor_depthReadOnly].b;
    s->keeps_stencil = a[WD_GPURenderBundleEncoderDescriptor_stencilReadOnly].b;
    s->left          = UINT64_MAX;
    wg_pass_forget(s);
    memset(s->color, -1, sizeof s->color);
    bool any = z->has;
    bool ok  = all.n <= d->limit[WGL_COLORS] && (s->samples == 1 || s->samples == 4);
    for (u32 i = 0; ok && i < all.n; i++) {
        if (all.v[i].kind != WT_ENUM)
            continue;
        const WgFormat* f = wg_format(all.v[i].e);
        s->color[i]       = all.v[i].e;
        any               = true;
        ok                = f && f->flags & WGF_RENDER && !(f->flags & (WGF_DEPTH | WGF_STENCIL));
    }
    ok &= wg_color_bytes(s->color) <= d->limit[WGL_COLOR_BYTES];
    if (!ok || !any ||
        (z->has && !(wg_format(z->e) && wg_format(z->e)->flags & (WGF_DEPTH | WGF_STENCIL)))) {
        e->o.bad = true;
        wg_error(d, WG_VALIDATION, "a bundle cannot be drawn into these formats");
        wg_broken(e, "the encoder is not valid");
    }
    return web_obj_js(e);
}

typedef struct Begin {
    WgEncoder *e, *p;
    GpuPass g;
    bool any;
} Begin;

/**
 * Check a view that a pass draws into, and that all have one size and number of samples.
 * @param b (Begin*)
 * @param v (WgView*)
 * @return (bool)
 */
static bool take_view(Begin* b, WgView* v) {
    WgPassState* s = &b->p->pass;
    if (!wg_same(b->e->o.device, v) || v->o.bad || !(v->usage & TEXTURE_RENDER) || v->levels != 1 ||
        (v->layers != 1 && v->dim != WE_GPUTextureViewDimension_3d)) {
        wg_broken(b->e, "a view cannot be drawn into");
        return false;
    }
    if (b->any && (s->w != v->w || s->h != v->h || s->samples != v->texture->samples)) {
        wg_broken(b->e, "what a pass draws into has different sizes, or numbers of samples");
        return false;
    }
    b->any     = true;
    s->w       = v->w;
    s->h       = v->h;
    s->samples = v->texture->samples;
    wg_work_note(&b->e->work, v);
    return true;
}

/**
 * Note that a pass draws into a view.
 * @param b (Begin*)
 * @param v (WgView*)
 * @param plane (u32)
 * @param aspects (u8)
 * @param reads (bool) it is only looked at
 * @return (void)
 */
static void use_target(Begin* b, WgView* v, u32 plane, u8 aspects, bool reads) {
    const WgUse u = {.object  = &v->texture->o,
                     .level   = v->level,
                     .levels  = 1,
                     .layer   = v->layer + plane,
                     .layers  = 1,
                     .aspects = aspects,
                     .writes  = !reads,
                     .only    = !reads};
    if (!wg_uses_add(&b->p->pass, u))
        wg_broken(b->e, "a pass draws into the same place twice");
}

/**
 * Read a color.
 * @param v (const WVal*)
 * @param out (f64*) four
 * @return (bool) false: it has not four numbers
 */
static bool take_color(const WVal* v, f64* out) {
    if (v->kind == WT_DICT) {
        out[0] = v->dict[WD_GPUColorDict_r].d;
        out[1] = v->dict[WD_GPUColorDict_g].d;
        out[2] = v->dict[WD_GPUColorDict_b].d;
        out[3] = v->dict[WD_GPUColorDict_a].d;
        return true;
    }
    if (v->kind != WT_SEQ)
        return true;
    for (u32 i = 0; i < 4 && v->seq.n == 4; i++)
        out[i] = v->seq.v[i].d;
    return v->seq.n == 4;
}

/**
 * Read one color that a pass draws into.
 * @param b (Begin*)
 * @param a (const WVal*)
 * @param i (u32)
 * @return (void)
 */
static void take_target(Begin* b, const WVal* a, u32 i) {
    WgDevice* d         = b->e->o.device;
    WgView* v           = wg_view_of(d, &a[WD_GPURenderPassColorAttachment_view]);
    const WVal* resolve = &a[WD_GPURenderPassColorAttachment_resolveTarget];
    const WVal* slice   = &a[WD_GPURenderPassColorAttachment_depthSlice];
    GpuPassTarget* t    = &b->g.color[i];
    if (!take_view(b, v))
        return;
    const WgFormat* f = wg_format(v->format);
    const bool deep   = v->dim == WE_GPUTextureViewDimension_3d;
    if (f->flags & (WGF_DEPTH | WGF_STENCIL) || deep != slice->has ||
        (deep && slice->u >= MAX(v->texture->d >> v->level, 1))) {
        wg_broken(b->e, "a view cannot be a color of a pass");
        return;
    }
    *t = (GpuPassTarget){.view  = v->o.id,
                         .plane = deep ? slice->u : 0,
                         .load  = a[WD_GPURenderPassColorAttachment_loadOp].e == LOAD,
                         .store =
                             a[WD_GPURenderPassColorAttachment_storeOp].e == WE_GPUStoreOp_store};
    if (v->texture->usage & TEXTURE_TRANSIENT && (t->load || t->store))
        wg_broken(b->e, "a transient texture is cleared and discarded");
    take_color(&a[WD_GPURenderPassColorAttachment_clearValue], t->clear);
    b->p->pass.color[i] = v->format;
    use_target(b, v, t->plane, 1, false);
    if (!resolve->has)
        return;
    WgView* r = wg_view_of(d, resolve);
    if (!wg_same(d, r) || r->o.bad || !(r->usage & TEXTURE_RENDER) || r->levels != 1 ||
        r->layers != 1 || r->texture->samples != 1 || v->texture->samples == 1 || r->w != v->w ||
        r->h != v->h || r->format != v->format ||
        !(f->flags & WGF_RESOLVE || v->format == WE_GPUTextureFormat_rg11b10ufloat)) {
        wg_broken(b->e, "samples cannot be resolved into this view");
        return;
    }
    wg_work_note(&b->e->work, r);
    use_target(b, r, 0, 1, false);
    t->resolve = r->o.id;
}

/**
 * Tell whether script says what happens before and after a pass just where it has to.
 * @param load (const WVal*)
 * @param store (const WVal*)
 * @param wanted (bool)
 * @return (bool)
 */
static bool ops_fit(const WVal* load, const WVal* store, bool wanted) {
    return load->has == wanted && store->has == wanted;
}

/**
 * Read the depth and stencil that a pass draws into.
 * @param b (Begin*)
 * @param a (const WVal*)
 * @return (void)
 */
static void take_depth(Begin* b, const WVal* a) {
#define OF(name) a[WD_GPURenderPassDepthStencilAttachment_##name]
    WgView* v      = wg_view_of(b->e->o.device, &OF(view));
    WgPassState* s = &b->p->pass;
    if (!take_view(b, v))
        return;
    const WgFormat* f = wg_format(v->texture->format);
    const bool depth = f->flags & WGF_DEPTH, stencil = f->flags & WGF_STENCIL;
    const bool keeps_depth = OF(depthReadOnly).b, keeps_stencil = OF(stencilReadOnly).b;
    const bool clears = OF(depthLoadOp).has && OF(depthLoadOp).e != LOAD;
    const f64 to      = OF(depthClearValue).d;
    if ((!depth && !stencil) || (depth && stencil && v->aspect != WE_GPUTextureAspect_all) ||
        !ops_fit(&OF(depthLoadOp), &OF(depthStoreOp), depth && !keeps_depth) ||
        !ops_fit(&OF(stencilLoadOp), &OF(stencilStoreOp), stencil && !keeps_stencil) ||
        (clears && (!OF(depthClearValue).has || !(to >= 0 && to <= 1)))) {
        wg_broken(b->e, "the depth or stencil of a pass is not described as its format needs");
        return;
    }
    s->depth         = v->texture->format;
    s->keeps_depth   = keeps_depth || !depth;
    s->keeps_stencil = keeps_stencil || !stencil;
    if (depth)
        b->g.depth =
            (GpuPassTarget){.view  = v->o.id,
                            .load  = !clears,
                            .store = keeps_depth || OF(depthStoreOp).e == WE_GPUStoreOp_store,
                            .clear = {to}};
    if (stencil)
        b->g.stencil =
            (GpuPassTarget){.view  = v->o.id,
                            .load  = keeps_stencil || OF(stencilLoadOp).e == LOAD,
                            .store = keeps_stencil || OF(stencilStoreOp).e == WE_GPUStoreOp_store,
                            .clear = {OF(stencilClearValue).u & 255}};
    if (depth)
        use_target(b, v, 0, 1, keeps_depth);
    if (stencil)
        use_target(b, v, 0, 2, keeps_stencil);
#undef OF
}

/**
 * Begin a pass that draws.
 * @param w (WCall*)
 * @param e (WgEncoder*)
 * @return (JSValue)
 */
JSValue wg_pass_render(WCall* w, WgEncoder* e) {
    const WVal* a      = w->a[0].dict;
    const WSeq all     = a[WD_GPURenderPassDescriptor_colorAttachments].seq;
    const WVal* depth  = &a[WD_GPURenderPassDescriptor_depthStencilAttachment];
    const WVal* counts = &a[WD_GPURenderPassDescriptor_occlusionQuerySet];
    f64 unused[4];
    for (u32 i = 0; i < all.n; i++)
        if (all.v[i].kind == WT_DICT &&
            !take_color(&all.v[i].dict[WD_GPURenderPassColorAttachment_clearValue], unused))
            return web_type_error(w, "A color has four numbers.");
    WgEncoder* p  = pass_new(e, WI_GPURenderPassEncoder, a[WD_GPURenderPassDescriptor_label].s);
    Begin b       = {.e = e, .p = p};
    p->pass.draws = true;
    p->pass.left  = a[WD_GPURenderPassDescriptor_maxDrawCount].ul;
    if (p->ended)
        return web_obj_js(p);
    if (all.n > e->o.device->limit[WGL_COLORS])
        wg_broken(e, "a pass has too many colors");
    if (a[WD_GPURenderPassDescriptor_timestampWrites].has)
        wg_broken(e, "timestamps need the feature timestamp-query");
    for (u32 i = 0; i < all.n && !e->broken; i++)
        if (all.v[i].kind == WT_DICT)
            take_target(&b, all.v[i].dict, i);
    if (wg_color_bytes(p->pass.color) > e->o.device->limit[WGL_COLOR_BYTES])
        wg_broken(e, "the colors of a pass take more bytes than the limit");
    if (depth->has && !e->broken)
        take_depth(&b, depth->dict);
    if (!b.any)
        wg_broken(e, "a pass draws into nothing");
    if (counts->has && counts->p) {
        WgQuerySet* q = counts->p;
        if (!wg_same(e->o.device, q) || q->o.bad)
            wg_broken(e, "the query set is not valid, or belongs to another device");
        p->pass.seen = q;
        b.g.seen     = q->o.id;
        wg_work_note(&e->work, q);
    }
    wg_work_put(&e->work, GPU_PASS, &b.g, sizeof b.g, NULL, 0);
    return web_obj_js(p);
}

/**
 * Begin a pass that computes.
 * @param w (WCall*)
 * @param e (WgEncoder*)
 * @return (JSValue)
 */
JSValue wg_pass_compute(WCall* w, WgEncoder* e) {
    const WVal* a = w->a[0].dict;
    WgEncoder* p  = pass_new(e, WI_GPUComputePassEncoder, a[WD_GPUComputePassDescriptor_label].s);
    if (p->ended)
        return web_obj_js(p);
    if (a[WD_GPUComputePassDescriptor_timestampWrites].has)
        wg_broken(e, "timestamps need the feature timestamp-query");
    wg_work_put(&e->work, GPU_COMPUTE, &(GpuWork){0}, sizeof(GpuWork), NULL, 0);
    return web_obj_js(p);
}

/**
 * End a pass.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue pass_end(WCall* w) {
    WgEncoder* p = w->self;
    if (!wg_encoding(p))
        return JS_UNDEFINED;
    if (p->debug)
        wg_broken(p, "a debug group is still open");
    if (p->pass.counting >= 0)
        wg_broken(p, "an occlusion query is still open");
    p->ended        = true;
    p->parent->busy = false;
    wg_work_put(&p->parent->work, GPU_END, &(GpuWork){0}, sizeof(GpuWork), NULL, 0);
    wg_pass_forget(&p->pass);
    return JS_UNDEFINED;
}

WEB_OP(GPURenderPassEncoder, end) { return pass_end(w); }

WEB_OP(GPUComputePassEncoder, end) { return pass_end(w); }

/**
 * Make a pipeline the current one.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue set_pipeline(WCall* w) {
    WgEncoder* e   = w->self;
    WgPassState* s = &e->pass;
    WgPipeline* p  = w->a[0].p;
    if (!wg_encoding(e))
        return JS_UNDEFINED;
    if (!wg_same(e->o.device, p) || p->o.bad) {
        wg_broken(e, "a pipeline is not valid, or belongs to another device");
        return JS_UNDEFINED;
    }
    if (s->draws && (memcmp(p->color, s->color, sizeof p->color) || p->depth != s->depth ||
                     p->samples != s->samples || (p->writes_depth && s->keeps_depth) ||
                     (p->writes_stencil && s->keeps_stencil)))
        wg_broken(e, "a pipeline draws into other formats than the pass has");
    if (s->pipeline == p)
        return JS_UNDEFINED;
    if (!s->pipeline || s->pipeline->layout != p->layout)
        s->dirty_groups = UINT32_MAX;
    s->pipeline       = p;
    s->dirty_pipeline = true;
    s->dirty_buffers  = UINT32_MAX;
    wg_work_note(wg_work_of(e), p);
    return JS_UNDEFINED;
}

WEB_OP(GPURenderCommandsMixin, setPipeline) { return set_pipeline(w); }

WEB_OP(GPUComputePassEncoder, setPipeline) { return set_pipeline(w); }

/**
 * Check the dynamic offsets of a group.
 * @param g (const WgGroup*)
 * @param offsets (const u32*)
 * @return (bool)
 */
static bool offsets_ok(const WgGroup* g, const u32* offsets) {
    const WgDevice* d = g->o.device;
    for (size_t i = 0; i < g->layout->entries.n; i++) {
        const WgEntry* e = &g->layout->entries.p[i];
        const WgBound* b = &g->bound[i];
        if (!e->dynamic)
            continue;
        const WgLimit align = e->kind == WGSL_BIND_UNIFORM ? WGL_UNIFORM_ALIGN : WGL_STORAGE_ALIGN;
        const u64 left      = ((const WgBuffer*)b->object)->size - b->at - b->size;
        if (*offsets % d->limit[align] || *offsets > left)
            return false;
        offsets++;
    }
    return true;
}

/**
 * Note a group and all that it has, which must not go before the commands run.
 * @param e (WgEncoder*)
 * @param g (WgGroup*)
 * @return (void)
 */
static void note_group(WgEncoder* e, WgGroup* g) {
    wg_work_note(wg_work_of(e), g);
    for (size_t i = 0; i < g->layout->entries.n; i++)
        wg_work_note(wg_work_of(e), g->bound[i].object);
}

/**
 * Note how the things of a group are used.
 * @param e (WgEncoder*)
 * @param g (const WgGroup*)
 * @return (void)
 */
static void use_group(WgEncoder* e, const WgGroup* g) {
    for (size_t i = 0; i < g->layout->entries.n; i++) {
        const WgEntry* n = &g->layout->entries.p[i];
        WgObject* o      = g->bound[i].object;
        WgUse u          = {.object = o, .writes = n->kind == WGSL_BIND_STORAGE};
        if (n->kind == WGSL_BIND_SAMPLER || !n->visibility)
            continue;
        if (n->kind >= WGSL_BIND_TEXTURE) {
            const WgView* v = (const WgView*)o;
            u.object        = &v->texture->o;
            u.level         = v->level;
            u.levels        = v->levels;
            u.layer         = v->layer;
            u.layers        = v->dim == WE_GPUTextureViewDimension_3d ? UINT16_MAX : v->layers;
            u.writes        = n->kind != WGSL_BIND_STORAGE_TEXTURE ? 0
                              : n->access == WGSL_READ             ? 0
                              : n->access == WGSL_READ_WRITE       ? 2
                                                                   : 1;
            u.aspects       = v->aspect == WE_GPUTextureAspect_stencil_only ||
                                v->format == WE_GPUTextureFormat_stencil8
                                  ? 2
                                  : 1;
        }
        if (!wg_uses_add(&e->pass, u))
            wg_broken(e, "something is written in a pass and used in another way as well");
    }
}

WEB_OP(GPUBindingCommandsMixin, setBindGroup) {
    WgEncoder* e    = w->self;
    WgPassState* s  = &e->pass;
    const u32 i     = w->a[0].u;
    WgGroup* g      = w->a[1].p;
    u32 n           = w->overload == 0 ? w->a[2].seq.n : 0;
    const u32* from = NULL;
    if (w->overload == 1) {
        size_t bytes;
        u8* p;
        if (!js_buffer_bytes(w->a[2].v, &p, &bytes, NULL, NULL))
            return web_type_error(w, "The offsets are detached.");
        if (w->a[3].ul > bytes / 4 || w->a[4].u > bytes / 4 - w->a[3].ul)
            return web_range_error(w, "The offsets are not inside the array.");
        from = (const u32*)(const void*)p + w->a[3].ul;
        n    = w->a[4].u;
    }
    if (!wg_encoding(e))
        return JS_UNDEFINED;
    if (i >= e->o.device->limit[WGL_GROUPS] || n != (g ? g->layout->dynamic : 0) ||
        (g && (!wg_same(e->o.device, g) || g->o.bad))) {
        wg_broken(e, "a group is not valid, or its offsets are not as many as its layout has");
        return JS_UNDEFINED;
    }
    free(s->offsets[i]);
    s->offsets[i] = n ? xmalloc(n * sizeof(u32)) : NULL;
    for (u32 k = 0; k < n; k++)
        s->offsets[i][k] = from ? from[k] : w->a[2].seq.v[k].u;
    s->group[i] = NULL;
    if (g && !offsets_ok(g, s->offsets[i])) {
        wg_broken(e, "a dynamic offset is not aligned, or goes beyond the buffer");
        return JS_UNDEFINED;
    }
    s->group[i] = g;
    s->dirty_groups |= 1u << i;
    if (g)
        note_group(e, g);
    if (g && s->draws)
        use_group(e, g);
    return JS_UNDEFINED;
}

/**
 * Check a buffer that a pass uses.
 * @param e (WgEncoder*)
 * @param b (WgBuffer*)
 * @param usage (u32)
 * @param at (u64)
 * @param size (u64)
 * @return (bool)
 */
static bool pass_buffer(WgEncoder* e, WgBuffer* b, u32 usage, u64 at, u64 size) {
    if (!wg_same(e->o.device, b) || b->o.bad || !(b->usage & usage) || at > b->size ||
        size > b->size - at) {
        wg_broken(e, "a buffer is not valid here, or too short");
        return false;
    }
    wg_work_note(wg_work_of(e), b);
    if (!wg_uses_add(&e->pass, (WgUse){.object = &b->o}))
        wg_broken(e, "a buffer is written and read in the same pass");
    return true;
}

WEB_OP(GPURenderCommandsMixin, setVertexBuffer) {
    WgEncoder* e   = w->self;
    WgPassState* s = &e->pass;
    const u32 i    = w->a[0].u;
    WgBuffer* b    = w->a[1].p;
    const u64 at   = w->a[2].ul;
    const u64 size = w->a[3].has ? w->a[3].ul : b && b->size > at ? b->size - at : 0;
    if (!wg_encoding(e))
        return JS_UNDEFINED;
    if (i >= e->o.device->limit[WGL_VERTEX_BUFFERS] || at % 4 || (!b && (at || size))) {
        wg_broken(e, "there is no such place for a vertex buffer");
        return JS_UNDEFINED;
    }
    if (b && !pass_buffer(e, b, BUFFER_VERTEX, at, size))
        return JS_UNDEFINED;
    s->vertex[i]      = b;
    s->vertex_at[i]   = at;
    s->vertex_size[i] = size;
    s->dirty_buffers |= 1u << i;
    return JS_UNDEFINED;
}

WEB_OP(GPURenderCommandsMixin, setIndexBuffer) {
    WgEncoder* e   = w->self;
    WgPassState* s = &e->pass;
    WgBuffer* b    = w->a[0].p;
    const u64 at   = w->a[2].ul;
    const u64 size = w->a[3].has ? w->a[3].ul : b->size > at ? b->size - at : 0;
    const u8 bytes = w->a[1].e == WE_GPUIndexFormat_uint32 ? 4 : 2;
    if (!wg_encoding(e) || !pass_buffer(e, b, BUFFER_INDEX, at, size))
        return JS_UNDEFINED;
    if (at % bytes)
        wg_broken(e, "the offset of an index buffer is not aligned");
    s->index       = b;
    s->index_at    = at;
    s->index_size  = size;
    s->index_bytes = bytes;
    return JS_UNDEFINED;
}

/**
 * Send a state of a pass that draws.
 * @param e (WgEncoder*)
 * @param st (GpuState)
 * @return (void)
 */
static void put_state(WgEncoder* e, GpuState st) {
    wg_work_put(wg_work_of(e), GPU_STATE, &st, sizeof st, NULL, 0);
}

WEB_OP(GPURenderPassEncoder, setViewport) {
    WgEncoder* e   = w->self;
    const f64 most = (f64)e->o.device->limit[WGL_TEXTURE_2D];
    GpuState st    = {.kind = GPU_STATE_VIEWPORT};
    for (int i = 0; i < 6; i++)
        st.f[i] = (f32)w->a[i].d;
    if (!wg_encoding(e))
        return JS_UNDEFINED;
    const f64 x = w->a[0].d, y = w->a[1].d, vw = w->a[2].d, vh = w->a[3].d;
    if (x < -2 * most || y < -2 * most || vw < 0 || vh < 0 || vw > most || vh > most ||
        x + vw > 2 * most - 1 || y + vh > 2 * most - 1 || !(st.f[4] >= 0 && st.f[4] <= 1) ||
        !(st.f[5] >= 0 && st.f[5] <= 1) || st.f[4] > st.f[5]) {
        wg_broken(e, "this viewport is not possible");
        return JS_UNDEFINED;
    }
    put_state(e, st);
    return JS_UNDEFINED;
}

WEB_OP(GPURenderPassEncoder, setScissorRect) {
    WgEncoder* e         = w->self;
    const WgPassState* s = &e->pass;
    const u32 x = w->a[0].u, y = w->a[1].u, sw = w->a[2].u, sh = w->a[3].u;
    if (!wg_encoding(e))
        return JS_UNDEFINED;
    if (x > s->w || sw > s->w - x || y > s->h || sh > s->h - y) {
        wg_broken(e, "the scissor is not inside of what is drawn into");
        return JS_UNDEFINED;
    }
    e->pass.empty = !sw || !sh;
    if (!e->pass.empty)
        put_state(e, (GpuState){.kind = GPU_STATE_SCISSOR, .u = {x, y, sw, sh}});
    return JS_UNDEFINED;
}

WEB_OP(GPURenderPassEncoder, setBlendConstant) {
    f64 c[4] = {0};
    if (!take_color(&w->a[0], c))
        return web_type_error(w, "A color has four numbers.");
    if (wg_encoding(w->self))
        put_state(w->self, (GpuState){.kind = GPU_STATE_BLEND,
                                      .f    = {(f32)c[0], (f32)c[1], (f32)c[2], (f32)c[3]}});
    return JS_UNDEFINED;
}

WEB_OP(GPURenderPassEncoder, setStencilReference) {
    if (wg_encoding(w->self))
        put_state(w->self, (GpuState){.kind = GPU_STATE_STENCIL, .u = {w->a[0].u & 255}});
    return JS_UNDEFINED;
}

WEB_OP(GPURenderPassEncoder, beginOcclusionQuery) {
    WgEncoder* e   = w->self;
    WgPassState* s = &e->pass;
    const u32 i    = w->a[0].u;
    if (!wg_encoding(e))
        return JS_UNDEFINED;
    bool twice = false;
    for (size_t k = 0; k < s->counted.n; k++)
        twice |= s->counted.p[k] == i;
    if (!s->seen || i >= s->seen->count || s->counting >= 0 || twice) {
        wg_broken(e, "this occlusion query cannot begin");
        return JS_UNDEFINED;
    }
    vec_push(&s->counted, i);
    s->counting = i;
    put_state(e, (GpuState){.kind = GPU_STATE_SEEN, .u = {i + 1}});
    return JS_UNDEFINED;
}

WEB_OP(GPURenderPassEncoder, endOcclusionQuery) {
    WgEncoder* e = w->self;
    if (!wg_encoding(e))
        return JS_UNDEFINED;
    if (e->pass.counting < 0)
        wg_broken(e, "no occlusion query is open");
    e->pass.counting = -1;
    put_state(e, (GpuState){.kind = GPU_STATE_SEEN});
    return JS_UNDEFINED;
}

/**
 * Append what a group binds.
 * @param s (WgPassState*)
 * @param i (u32)
 * @return (void)
 */
static void bind_group(WgPassState* s, u32 i) {
    const WgGroup* g   = s->group[i];
    const u8* slots    = s->pipeline->layout->slots[i];
    const u32* offsets = s->offsets[i];
    for (size_t k = 0; k < g->layout->entries.n; k++) {
        const WgEntry* n   = &g->layout->entries.p[k];
        const WgBound* b   = &g->bound[k];
        const u64 more     = n->dynamic ? *offsets++ : 0;
        const bool buffers = n->kind <= WGSL_BIND_STORAGE_READ;
        for (u8 stage = s->draws ? 0 : 2; stage < (s->draws ? 2 : 3); stage++) {
            if (!(n->visibility >> stage & 1))
                continue;
            const GpuBind one = {.stage   = stage,
                                 .kind    = buffers                        ? GPU_BIND_BUFFER
                                            : n->kind == WGSL_BIND_SAMPLER ? GPU_BIND_SAMPLER
                                                                           : GPU_BIND_TEXTURE,
                                 .slot    = slots[k * WG_STAGES + stage],
                                 .written = n->kind == WGSL_BIND_STORAGE,
                                 .id      = b->object->id,
                                 .at      = b->at + more,
                                 .size    = b->size};
            buf_put(&s->binds, &one, sizeof one);
        }
    }
}

/**
 * Check that the groups are what the pipeline wants, and bind those that are new.
 * @param e (WgEncoder*)
 * @return (bool)
 */
static bool send_groups(WgEncoder* e) {
    WgPassState* s    = &e->pass;
    const WgLayout* l = s->pipeline->layout;
    for (u32 i = 0; i < l->ngroups; i++) {
        const WgGroup* g   = s->group[i];
        const bool nothing = !l->group[i] || !l->group[i]->entries.n;
        if (!(s->dirty_groups >> i & 1) || nothing)
            continue;
        if (!g || !wg_layout_same(g->layout, l->group[i])) {
            wg_broken(e, "group %u is missing, or has another layout than the pipeline", i);
            return false;
        }
        if (!s->draws)
            use_group(e, g);
        bind_group(s, i);
    }
    s->dirty_groups = 0;
    return !wg_root(e)->broken;
}

/**
 * Check that the buffers are as large as the pipeline needs them. Shaders count on that, and two
 * pipelines with one layout may differ in it.
 * @param e (WgEncoder*)
 * @return (bool)
 */
static bool needs_met(WgEncoder* e) {
    const WgPassState* s = &e->pass;
    for (size_t i = 0; i < s->pipeline->needs.n; i++) {
        const WgNeed* n = &s->pipeline->needs.p[i];
        if (s->group[n->group]->bound[n->entry].size < n->size) {
            wg_broken(e, "a buffer of group %u is smaller than the shader needs", n->group);
            return false;
        }
    }
    return true;
}

/**
 * Bind the vertex buffers that are new.
 * @param e (WgEncoder*)
 * @return (bool)
 */
static bool send_buffers(WgEncoder* e) {
    WgPassState* s = &e->pass;
    for (u32 i = 0; i < WG_VERTEX_BUFFERS; i++) {
        if (!(s->pipeline->nbuffers >> i & 1) || !(s->dirty_buffers >> i & 1))
            continue;
        if (!s->vertex[i]) {
            wg_broken(e, "vertex buffer %u is missing", i);
            return false;
        }
        const GpuBind one = {.stage = GPU_STAGE_VERTEX,
                             .kind  = GPU_BIND_BUFFER,
                             .slot  = (u8)(WG_VERTEX_SLOT - i),
                             .id    = s->vertex[i]->o.id,
                             .at    = s->vertex_at[i],
                             .size  = s->vertex_size[i]};
        buf_put(&s->binds, &one, sizeof one);
        s->dirty_buffers &= ~(1u << i);
    }
    return true;
}

/**
 * See to it that the pass has all that the next draw or dispatch needs.
 * @param e (WgEncoder*)
 * @return (bool) false: nothing can be drawn, and why is noted
 */
static bool get_ready(WgEncoder* e) {
    WgPassState* s = &e->pass;
    if (!wg_encoding(e) || wg_root(e)->broken)
        return false;
    if (!s->pipeline) {
        wg_broken(e, "there is no pipeline");
        return false;
    }
    s->binds.n = 0;
    if (!s->draws) {
        uses_clear(s);
        for (u32 i = 0; i < s->pipeline->layout->ngroups; i++)
            if (s->group[i] && !(s->dirty_groups >> i & 1))
                use_group(e, s->group[i]);
    }
    const bool other = s->dirty_groups || s->dirty_pipeline;
    if ((s->dirty_groups && !send_groups(e)) || (other && !needs_met(e)) ||
        (s->draws && s->dirty_buffers && !send_buffers(e)))
        return false;
    if (s->dirty_pipeline)
        wg_work_put(wg_work_of(e), GPU_USE, &(GpuUse){.id = s->pipeline->o.id}, sizeof(GpuUse),
                    NULL, 0);
    s->dirty_pipeline = false;
    if (s->binds.n)
        wg_work_put(wg_work_of(e), GPU_BIND, &(GpuBinds){0}, sizeof(GpuBinds), s->binds.p,
                    s->binds.n);
    if (s->draws && !s->left--) {
        s->left = 0;
        wg_broken(e, "the pass draws more often than maxDrawCount");
    }
    return !wg_root(e)->broken;
}

/**
 * Tell whether the vertex buffers have so many vertices and instances.
 * @param e (WgEncoder*)
 * @param vertices (u64) 0: not known
 * @param instances (u64)
 * @return (bool)
 */
static bool buffers_last(WgEncoder* e, u64 vertices, u64 instances) {
    const WgPassState* s = &e->pass;
    for (u32 i = 0; i < WG_VERTEX_BUFFERS; i++) {
        const WgVertexBuffer* b = &s->pipeline->buffers[i];
        const u64 n             = b->instance ? instances : vertices;
        if (!(s->pipeline->nbuffers >> i & 1) || !n || !b->last)
            continue;
        if ((n - 1) * b->stride + b->last > s->vertex_size[i]) {
            wg_broken(e, "vertex buffer %u is too short for this draw", i);
            return false;
        }
    }
    return true;
}

/**
 * Append a draw.
 * @param e (WgEncoder*)
 * @param g (GpuShapes)
 * @return (void)
 */
static void put_shapes(WgEncoder* e, GpuShapes g) {
    if (!e->pass.empty)
        wg_work_put(wg_work_of(e), GPU_SHAPES, &g, sizeof g, NULL, 0);
}

WEB_OP(GPURenderCommandsMixin, draw) {
    WgEncoder* e = w->self;
    const u32 n = w->a[0].u, many = w->a[1].u, first = w->a[2].u, base = w->a[3].u;
    if (!get_ready(e) || !buffers_last(e, (u64)first + n, (u64)base + many))
        return JS_UNDEFINED;
    if (n && many)
        put_shapes(
            e, (GpuShapes){.count = n, .instances = many, .first = first, .first_instance = base});
    return JS_UNDEFINED;
}

/**
 * Check the index buffer for a draw.
 * @param e (WgEncoder*)
 * @return (bool)
 */
static bool index_ready(WgEncoder* e) {
    const WgPassState* s = &e->pass;
    const u8 want        = s->pipeline->strip_index == WE_GPUIndexFormat_uint32 ? 4 : 2;
    if (!s->index)
        wg_broken(e, "there is no index buffer");
    else if (s->pipeline->strip && want != s->index_bytes)
        wg_broken(e, "a strip needs indices of the format in stripIndexFormat");
    else
        return true;
    return false;
}

WEB_OP(GPURenderCommandsMixin, drawIndexed) {
    WgEncoder* e         = w->self;
    const WgPassState* s = &e->pass;
    const u32 n = w->a[0].u, many = w->a[1].u, first = w->a[2].u, base = w->a[4].u;
    if (!get_ready(e) || !index_ready(e) || !buffers_last(e, 0, (u64)base + many))
        return JS_UNDEFINED;
    if (((u64)first + n) * s->index_bytes > s->index_size) {
        wg_broken(e, "the index buffer is too short for this draw");
        return JS_UNDEFINED;
    }
    if (n && many)
        put_shapes(e, (GpuShapes){.count          = n,
                                  .instances      = many,
                                  .base           = w->a[3].i,
                                  .first_instance = base,
                                  .index_buffer   = s->index->o.id,
                                  .index_bytes    = s->index_bytes,
                                  .index_at       = s->index_at + (u64)first * s->index_bytes});
    return JS_UNDEFINED;
}

/**
 * Draw as numbers in a buffer say.
 * @param w (WCall*)
 * @param indexed (bool)
 * @return (JSValue)
 */
static JSValue draw_indirect(WCall* w, bool indexed) {
    WgEncoder* e         = w->self;
    const WgPassState* s = &e->pass;
    WgBuffer* b          = w->a[0].p;
    const u64 at         = w->a[1].ul;
    if (!get_ready(e) || (indexed && !index_ready(e)) ||
        !pass_buffer(e, b, BUFFER_INDIRECT, at, indexed ? 20 : 16))
        return JS_UNDEFINED;
    if (at % 4)
        wg_broken(e, "the offset of the numbers is a multiple of 4");
    else
        put_shapes(e, (GpuShapes){.indirect     = b->o.id,
                                  .indirect_at  = at,
                                  .index_buffer = indexed ? s->index->o.id : 0,
                                  .index_bytes  = indexed ? s->index_bytes : 0,
                                  .index_at     = indexed ? s->index_at : 0});
    return JS_UNDEFINED;
}

WEB_OP(GPURenderCommandsMixin, drawIndirect) { return draw_indirect(w, false); }

WEB_OP(GPURenderCommandsMixin, drawIndexedIndirect) { return draw_indirect(w, true); }

WEB_OP(GPURenderPassEncoder, executeBundles) {
    WgEncoder* e   = w->self;
    WgPassState* s = &e->pass;
    const WSeq all = w->a[0].seq;
    if (!wg_encoding(e))
        return JS_UNDEFINED;
    for (u32 i = 0; i < all.n; i++) {
        const WgCommands* c = all.v[i].p;
        if (!wg_same(e->o.device, c) || c->o.bad || memcmp(c->color, s->color, sizeof c->color) ||
            c->depth != s->depth || c->samples != s->samples ||
            (s->keeps_depth && !c->keeps_depth && s->depth >= 0 &&
             wg_format(s->depth)->flags & WGF_DEPTH) ||
            (s->keeps_stencil && !c->keeps_stencil && s->depth >= 0 &&
             wg_format(s->depth)->flags & WGF_STENCIL)) {
            wg_broken(e, "a bundle is not valid, or for other formats");
            return JS_UNDEFINED;
        }
        for (size_t k = 0; k < c->uses.n; k++)
            if (!wg_uses_add(s, c->uses.p[k]))
                wg_broken(e, "a bundle uses something that the pass uses in another way");
        for (size_t k = 0; k < c->work.objects.n; k++)
            wg_work_note(wg_work_of(e), c->work.objects.p[k]);
        if (!s->empty)
            buf_puts(&wg_work_of(e)->commands, buf_str(&c->work.commands));
    }
    wg_pass_forget(s);
    return JS_UNDEFINED;
}

WEB_OP(GPUComputePassEncoder, dispatchWorkgroups) {
    WgEncoder* e   = w->self;
    const u64 most = e->o.device->limit[WGL_DISPATCH];
    const u32 n[3] = {w->a[0].u, w->a[1].u, w->a[2].u};
    if (!get_ready(e))
        return JS_UNDEFINED;
    if (n[0] > most || n[1] > most || n[2] > most)
        wg_broken(e, "there are more workgroups than the limit");
    else if (n[0] && n[1] && n[2])
        wg_work_put(wg_work_of(e), GPU_DISPATCH, &(GpuDispatch){.n = {n[0], n[1], n[2]}},
                    sizeof(GpuDispatch), NULL, 0);
    return JS_UNDEFINED;
}

WEB_OP(GPUComputePassEncoder, dispatchWorkgroupsIndirect) {
    WgEncoder* e = w->self;
    WgBuffer* b  = w->a[0].p;
    const u64 at = w->a[1].ul;
    if (!get_ready(e) || !pass_buffer(e, b, BUFFER_INDIRECT, at, 12))
        return JS_UNDEFINED;
    if (at % 4)
        wg_broken(e, "the offset of the numbers is a multiple of 4");
    else
        wg_work_put(wg_work_of(e), GPU_DISPATCH,
                    &(GpuDispatch){.indirect = b->o.id, .indirect_at = at}, sizeof(GpuDispatch),
                    NULL, 0);
    return JS_UNDEFINED;
}
