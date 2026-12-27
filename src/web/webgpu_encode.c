#include "webgpu.h"

enum {
    BUFFER_COPY_SRC = 4,
    BUFFER_COPY_DST = 8,
    BUFFER_RESOLVE  = 0x200,
    TEXTURE_SRC     = 1,
    TEXTURE_DST     = 2,
    QUERIES_MAX     = 4096
};

/**
 * Append a command to a list.
 * @param k (WgWork*)
 * @param op (u32)
 * @param fixed (void*)
 * @param n (size_t)
 * @param data (const void*)
 * @param ndata (size_t)
 * @return (void)
 */
void wg_work_put(WgWork* k, u32 op, void* fixed, size_t n, const void* data, size_t ndata) {
    gpu_append(&k->commands, op, fixed, n, data, ndata);
}

/**
 * Note an object that commands use.
 * @param k (WgWork*)
 * @param object (void*)
 * @return (void)
 */
void wg_work_note(WgWork* k, void* object) {
    const size_t at = (uintptr_t)object >> 5 & (ARRAY_LEN(k->last) - 1);
    if (!object || k->last[at] == object)
        return;
    k->last[at] = object;
    vec_push(&k->objects, object);
}

/**
 * Free a list of commands.
 * @param k (WgWork*)
 * @return (void)
 */
void wg_work_free(WgWork* k) {
    buf_free(&k->commands);
    vec_free(&k->objects);
}

/**
 * Mark all that a list of commands uses.
 * @param t (JSTracer*)
 * @param k (const WgWork*)
 * @return (void)
 */
static void work_trace(JSTracer* t, const WgWork* k) {
    for (size_t i = 0; i < k->objects.n; i++)
        wg_trace(t, k->objects.p[i]);
}

/**
 * Mark what an encoder uses.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
void wg_encoder_trace(JSTracer* t, void* p) {
    const WgEncoder* e   = p;
    const WgPassState* s = &e->pass;
    wg_object_trace(t, p);
    wg_trace(t, e->parent);
    work_trace(t, &e->work);
    wg_trace(t, s->pipeline);
    wg_trace(t, s->index);
    wg_trace(t, s->seen);
    for (int i = 0; i < WG_GROUPS; i++)
        wg_trace(t, s->group[i]);
    for (int i = 0; i < WG_VERTEX_BUFFERS; i++)
        wg_trace(t, s->vertex[i]);
    for (size_t i = 0; i < s->uses.n; i++)
        wg_trace(t, s->uses.p[i].object);
}

/**
 * Free an encoder.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
void wg_encoder_finalize(JSRuntime* rt, void* p) {
    WgEncoder* e = p;
    wg_work_free(&e->work);
    wg_pass_free(&e->pass);
    free((char*)e->why.p);
    wg_object_finalize(rt, p);
}

/**
 * Mark what commands use.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void commands_trace(JSTracer* t, void* p) {
    const WgCommands* c = p;
    wg_object_trace(t, p);
    work_trace(t, &c->work);
    for (size_t i = 0; i < c->uses.n; i++)
        wg_trace(t, c->uses.p[i].object);
}

/**
 * Free commands.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void commands_finalize(JSRuntime* rt, void* p) {
    wg_work_free(&((WgCommands*)p)->work);
    vec_free(&((WgCommands*)p)->uses);
    wg_object_finalize(rt, p);
}

WEB_CLASS(GPUCommandEncoder, .trace = wg_encoder_trace, .finalize = wg_encoder_finalize);
WEB_CLASS(GPUCommandBuffer, .trace = commands_trace, .finalize = commands_finalize);
WEB_CLASS(GPURenderBundle, .trace = commands_trace, .finalize = commands_finalize);
WEB_CLASS(GPUQuerySet, .trace = wg_object_trace, .finalize = wg_object_finalize);

/**
 * Return the encoder that gets the commands of a pass, or the encoder.
 * @param e (WgEncoder*)
 * @return (WgEncoder*)
 */
WgEncoder* wg_root(WgEncoder* e) { return e->parent ? e->parent : e; }

/**
 * Return the list that an encoder writes into.
 * @param e (WgEncoder*)
 * @return (WgWork*)
 */
WgWork* wg_work_of(WgEncoder* e) { return &wg_root(e)->work; }

/**
 * Note that something was wrong. It is reported when the encoder is finished.
 * @param e (WgEncoder*)
 * @param fmt (const char*)
 * @return (void)
 */
void wg_broken(WgEncoder* e, const char* fmt, ...) {
    char text[400];
    va_list ap;
    WgEncoder* r = wg_root(e);
    if (r->broken)
        return;
    va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    r->broken = true;
    r->why    = str_n(str_dupz(str_c(text)), strlen(text));
}

/**
 * Tell whether an encoder takes commands now; if not, that is an error.
 * @param e (WgEncoder*)
 * @return (bool)
 */
bool wg_encoding(WgEncoder* e) {
    if (e->ended || (e->parent && e->parent->ended))
        wg_error(e->o.device, WG_VALIDATION, "this encoder has ended");
    else if (e->busy)
        wg_broken(e, "a pass is still open");
    else
        return true;
    return false;
}

WEB_OP(GPUDevice, createCommandEncoder) {
    WgDevice* d = w->self;
    return web_obj_js(wg_new(d, WI_GPUCommandEncoder, sizeof(WgEncoder),
                             w->a[0].dict[WD_GPUCommandEncoderDescriptor_label].s));
}

/**
 * Check a buffer that commands use; false: it cannot be used, and that is noted.
 * @param e (WgEncoder*)
 * @param b (WgBuffer*)
 * @param usage (u32)
 * @return (bool)
 */
static bool take_buffer(WgEncoder* e, WgBuffer* b, u32 usage) {
    if (!wg_same(e->o.device, b) || b->o.bad)
        wg_broken(e, "a buffer is not valid, or belongs to another device");
    else if (!(b->usage & usage))
        wg_broken(e, "the usage of a buffer does not allow this");
    else {
        wg_work_note(wg_work_of(e), b);
        return true;
    }
    return false;
}

WEB_OP(GPUCommandEncoder, copyBufferToBuffer) {
    WgEncoder* e     = w->self;
    const bool brief = w->overload == 0;
    WgBuffer *from = w->a[0].p, *to = w->a[brief ? 1 : 2].p;
    const u64 a = brief ? 0 : w->a[1].ul, b = brief ? 0 : w->a[3].ul;
    const WVal* n  = &w->a[brief ? 2 : 4];
    const u64 size = n->has ? n->ul : from->size > a ? from->size - a : 0;
    if (!wg_encoding(e) || !take_buffer(e, from, BUFFER_COPY_SRC) ||
        !take_buffer(e, to, BUFFER_COPY_DST))
        return JS_UNDEFINED;
    if (a % 4 || b % 4 || size % 4 || from == to || a > from->size || size > from->size - a ||
        b > to->size || size > to->size - b)
        wg_broken(e, "this copy between buffers is not possible");
    else if (size)
        wg_work_put(
            &e->work, GPU_BUFFER_COPY,
            &(GpuBuffer){.id = to->o.id, .from = from->o.id, .at = b, .from_at = a, .size = size},
            sizeof(GpuBuffer), NULL, 0);
    return JS_UNDEFINED;
}

WEB_OP(GPUCommandEncoder, clearBuffer) {
    WgEncoder* e   = w->self;
    WgBuffer* b    = w->a[0].p;
    const u64 at   = w->a[1].ul;
    const u64 size = w->a[2].has ? w->a[2].ul : b->size > at ? b->size - at : 0;
    if (!wg_encoding(e) || !take_buffer(e, b, BUFFER_COPY_DST))
        return JS_UNDEFINED;
    if (at % 4 || size % 4 || at > b->size || size > b->size - at)
        wg_broken(e, "this part of the buffer cannot be cleared");
    else if (size)
        wg_work_put(&e->work, GPU_FILL, &(GpuFill){.id = b->o.id, .at = at, .size = size},
                    sizeof(GpuFill), NULL, 0);
    return JS_UNDEFINED;
}

/**
 * Append a copy between a buffer and a texture that was found to be right.
 * @param e (WgEncoder*)
 * @param s (const WgSpot*)
 * @param l (WgLines)
 * @param b (const WgBuffer*)
 * @param out (bool) from the texture
 * @param part (u8)
 * @return (void)
 */
static void put_picture(WgEncoder* e, const WgSpot* s, WgLines l, const WgBuffer* b, bool out,
                        u8 part) {
    u32 all[3];
    wg_level_size(s->t, s->level, all);
    const WgFormat* f = wg_format(s->t->format);
    const bool blocks = f->flags & WGF_BLOCKS;
    const u32 used    = blocks ? (s->h + 3) / 4 : s->h;
    if (used == 1 && s->d == 1)
        l.row = (blocks ? s->w / 4 : s->w) * (part == 2 || !f->bytes ? 1 : f->bytes);
    const u32 image = l.row * (s->d > 1 ? MAX(l.rows, used) : used);
    wg_work_put(&e->work, GPU_PICTURE,
                &(GpuPicture){.r      = {.id          = s->t->o.id,
                                         .level       = s->level,
                                         .x           = s->x,
                                         .y           = s->y,
                                         .z           = s->z,
                                         .w           = MIN(s->w, all[0] - s->x),
                                         .h_          = MIN(s->h, all[1] - s->y),
                                         .d           = s->d,
                                         .row_bytes   = l.row,
                                         .image_bytes = image,
                                         .part        = part},
                              .buffer = b->o.id,
                              .out    = out,
                              .at     = l.at},
                sizeof(GpuPicture), NULL, 0);
}

/**
 * Copy between a buffer and a texture.
 * @param w (WCall*)
 * @param out (bool) from the texture
 * @return (JSValue)
 */
static JSValue copy_picture(WCall* w, bool out) {
    WgEncoder* e      = w->self;
    const WVal* bytes = w->a[out ? 1 : 0].dict;
    WgBuffer* b       = bytes[WD_GPUTexelCopyBufferInfo_buffer].p;
    WgLines l =
        wg_lines(bytes, WD_GPUTexelCopyBufferInfo_offset, WD_GPUTexelCopyBufferInfo_bytesPerRow,
                 WD_GPUTexelCopyBufferInfo_rowsPerImage);
    u8 part = 0;
    WgSpot s;
    if (!wg_spot(w, w->a[out ? 0 : 1].dict, &w->a[2], &s))
        return JS_EXCEPTION;
    if (!wg_encoding(e) || !take_buffer(e, b, out ? BUFFER_COPY_DST : BUFFER_COPY_SRC))
        return JS_UNDEFINED;
    const char* wrong = wg_spot_wrong(e->o.device, &s, out ? TEXTURE_SRC : TEXTURE_DST);
    if (!wrong && s.t->samples > 1)
        wrong = "a texture with samples is not copied to a buffer";
    if (!wrong && l.has_row && l.row % 256)
        wrong = "bytesPerRow is a multiple of 256";
    if (!wrong)
        wrong = wg_lines_wrong(&s, &l, b->size, out, &part);
    const WgFormat* f = wg_format(s.t->format);
    const u32 unit    = f->flags & (WGF_DEPTH | WGF_STENCIL) ? 4 : f->bytes;
    if (!wrong && l.at % unit)
        wrong = "the offset of the image is not aligned";
    if (wrong) {
        wg_broken(e, "%s", wrong);
        return JS_UNDEFINED;
    }
    wg_work_note(&e->work, s.t);
    if (!s.w || !s.h || !s.d)
        return JS_UNDEFINED;
    put_picture(e, &s, l, b, out, part);
    return JS_UNDEFINED;
}

WEB_OP(GPUCommandEncoder, copyBufferToTexture) { return copy_picture(w, false); }

WEB_OP(GPUCommandEncoder, copyTextureToBuffer) { return copy_picture(w, true); }

/**
 * Tell whether a part means all that a pixel has.
 * @param s (const WgSpot*)
 * @return (bool)
 */
static bool whole_aspect(const WgSpot* s) {
    const u32 has = wg_format(s->t->format)->flags & (WGF_DEPTH | WGF_STENCIL);
    return s->aspect == WE_GPUTextureAspect_all ||
           (s->aspect == WE_GPUTextureAspect_depth_only && has == WGF_DEPTH) ||
           (s->aspect == WE_GPUTextureAspect_stencil_only && has == WGF_STENCIL);
}

WEB_OP(GPUCommandEncoder, copyTextureToTexture) {
    WgEncoder* e = w->self;
    WgDevice* d  = e->o.device;
    WgSpot a, b;
    if (!wg_spot(w, w->a[0].dict, &w->a[2], &a) || !wg_spot(w, w->a[1].dict, &w->a[2], &b))
        return JS_EXCEPTION;
    if (!wg_encoding(e))
        return JS_UNDEFINED;
    const char* wrong = wg_spot_wrong(d, &a, TEXTURE_SRC);
    wrong             = wrong ? wrong : wg_spot_wrong(d, &b, TEXTURE_DST);
    if (!wrong && (wg_format_plain(a.t->format) != wg_format_plain(b.t->format) ||
                   a.t->samples != b.t->samples || !whole_aspect(&a) || !whole_aspect(&b)))
        wrong = "the textures of a copy have different formats";
    if (!wrong && a.t == b.t && a.level == b.level &&
        (a.t->dim == WE_GPUTextureDimension_3d || (a.z < b.z + b.d && b.z < a.z + a.d)))
        wrong = "a copy goes to where it comes from";
    if (wrong) {
        wg_broken(e, "%s", wrong);
        return JS_UNDEFINED;
    }
    wg_work_note(&e->work, a.t);
    wg_work_note(&e->work, b.t);
    u32 all[3], to[3];
    wg_level_size(a.t, a.level, all);
    wg_level_size(b.t, b.level, to);
    for (u32 i = 0; i < a.d && a.w && a.h; i++)
        wg_work_put(&e->work, GPU_TEXTURE_COPY,
                    &(GpuCopy){.from       = a.t->o.id,
                               .from_level = a.level,
                               .from_z     = a.z + i,
                               .to         = b.t->o.id,
                               .to_level   = b.level,
                               .to_z       = b.z + i,
                               .sx         = (i32)a.x,
                               .sy         = (i32)a.y,
                               .x          = (i32)b.x,
                               .y          = (i32)b.y,
                               .w          = MIN(a.w, MIN(all[0] - a.x, to[0] - b.x)),
                               .h_         = MIN(a.h, MIN(all[1] - a.y, to[1] - b.y))},
                    sizeof(GpuCopy), NULL, 0);
    return JS_UNDEFINED;
}

WEB_OP(GPUDevice, createQuerySet) {
    WgDevice* d   = w->self;
    const WVal* a = w->a[0].dict;
    if (a[WD_GPUQuerySetDescriptor_type].e == WE_GPUQueryType_timestamp)
        return web_type_error(w, "The feature timestamp-query is not on.");
    WgQuerySet* q = wg_new(d, WI_GPUQuerySet, sizeof *q, a[WD_GPUQuerySetDescriptor_label].s);
    q->count      = a[WD_GPUQuerySetDescriptor_count].u;
    q->o.bad      = q->count > QUERIES_MAX;
    if (q->o.bad) {
        wg_error(d, WG_VALIDATION, "a query set has at most %d queries", QUERIES_MAX);
    } else if (!d->lost && wg_charge(&q->o, q->count * 8ull)) {
        q->o.id = gpu_new_id(d->o.share->gpu);
        wg_put(d, GPU_BUFFER_NEW, &(GpuBuffer){.id = q->o.id, .size = MAX(q->count, 1) * 8ull},
               sizeof(GpuBuffer), NULL, 0);
    }
    return web_obj_js(q);
}

WEB_GET(GPUQuerySet, type) { return web_str(w->w, S("occlusion")); }

WEB_GET(GPUQuerySet, count) { return js_number(((WgQuerySet*)w->self)->count); }

WEB_OP(GPUQuerySet, destroy) {
    ((WgObject*)w->self)->destroyed = true;
    wg_free(w->self);
    return JS_UNDEFINED;
}

WEB_OP(GPUCommandEncoder, resolveQuerySet) {
    WgEncoder* e    = w->self;
    WgQuerySet* q   = w->a[0].p;
    const u32 first = w->a[1].u, n = w->a[2].u;
    WgBuffer* b  = w->a[3].p;
    const u64 at = w->a[4].ul;
    if (!wg_encoding(e) || !take_buffer(e, b, BUFFER_RESOLVE))
        return JS_UNDEFINED;
    if (!wg_same(e->o.device, q) || q->o.bad || first > q->count || n > q->count - first ||
        at % 256 || at > b->size || n * 8ull > b->size - at) {
        wg_broken(e, "these queries cannot be resolved into this buffer");
        return JS_UNDEFINED;
    }
    wg_work_note(&e->work, q);
    if (n)
        wg_work_put(&e->work, GPU_BUFFER_COPY,
                    &(GpuBuffer){.id      = b->o.id,
                                 .from    = q->o.id,
                                 .at      = at,
                                 .from_at = first * 8ull,
                                 .size    = n * 8ull},
                    sizeof(GpuBuffer), NULL, 0);
    return JS_UNDEFINED;
}

WEB_OP(GPUDebugCommandsMixin, pushDebugGroup) {
    WgEncoder* e = w->self;
    if (wg_encoding(e))
        e->debug++;
    return JS_UNDEFINED;
}

WEB_OP(GPUDebugCommandsMixin, popDebugGroup) {
    WgEncoder* e = w->self;
    if (wg_encoding(e) && --e->debug < 0)
        wg_broken(e, "there is no debug group to pop");
    return JS_UNDEFINED;
}

WEB_OP(GPUDebugCommandsMixin, insertDebugMarker) {
    wg_encoding(w->self);
    return JS_UNDEFINED;
}

WEB_OP(GPUCommandEncoder, beginRenderPass) { return wg_pass_render(w, w->self); }

WEB_OP(GPUCommandEncoder, beginComputePass) { return wg_pass_compute(w, w->self); }

/**
 * Make commands of what an encoder was given, and end it.
 * @param e (WgEncoder*)
 * @param iface (WebIfaceId)
 * @param label (Str)
 * @return (WgCommands*)
 */
static WgCommands* finish(WgEncoder* e, WebIfaceId iface, Str label) {
    WgDevice* d   = e->o.device;
    WgCommands* c = wg_new(d, iface, sizeof *c, label);
    if (!e->ended && e->busy)
        wg_broken(e, "a pass is still open");
    if (!e->ended && e->debug > 0)
        wg_broken(e, "a debug group is still open");
    c->o.bad = e->ended || e->broken;
    if (e->ended)
        wg_error(d, WG_VALIDATION, "this encoder has ended");
    else if (e->broken)
        wg_error(d, WG_VALIDATION, STR_FMT, STR_ARG(e->why));
    if (!c->o.bad) {
        c->work = e->work;
        e->work = (WgWork){0};
    }
    e->ended = true;
    return c;
}

WEB_OP(GPUCommandEncoder, finish) {
    return web_obj_js(
        finish(w->self, WI_GPUCommandBuffer, w->a[0].dict[WD_GPUCommandBufferDescriptor_label].s));
}

WEB_OP(GPURenderBundleEncoder, finish) {
    WgEncoder* e   = w->self;
    WgPassState* s = &e->pass;
    WgCommands* c =
        finish(e, WI_GPURenderBundle, w->a[0].dict[WD_GPURenderBundleDescriptor_label].s);
    c->depth         = s->depth;
    c->samples       = s->samples;
    c->keeps_depth   = s->keeps_depth;
    c->keeps_stencil = s->keeps_stencil;
    memcpy(c->color, s->color, sizeof c->color);
    for (size_t i = 0; i < s->uses.n; i++)
        vec_push(&c->uses, s->uses.p[i]);
    return web_obj_js(c);
}

/**
 * Return why commands cannot run now, or NULL.
 * @param d (const WgDevice*)
 * @param c (const WgCommands*)
 * @return (const char*)
 */
static const char* submit_wrong(const WgDevice* d, const WgCommands* c) {
    if (!wg_same(d, c) || c->o.bad)
        return "the commands are not valid, or belong to another device";
    if (c->used)
        return "the commands were submitted before";
    for (size_t i = 0; i < c->work.objects.n; i++) {
        const WgObject* o   = c->work.objects.p[i];
        const WebIfaceId id = o->t.o.iface;
        if (o->destroyed || (id == WI_GPUTextureView && ((const WgView*)o)->texture->o.destroyed))
            return "the commands use something that was destroyed";
        if (id == WI_GPUBuffer && ((const WgBuffer*)o)->state != WE_GPUBufferMapState_unmapped)
            return "the commands use a buffer that is mapped";
    }
    return NULL;
}

WEB_OP(GPUQueue, submit) {
    WgDevice* d       = ((WgObject*)w->self)->device;
    const WSeq all    = w->a[0].seq;
    const char* wrong = NULL;
    if (d->lost)
        return JS_UNDEFINED;
    for (u32 i = 0; i < all.n && !wrong; i++) {
        wrong = submit_wrong(d, all.v[i].p);
        for (u32 k = 0; k < i && !wrong; k++)
            wrong = all.v[k].p == all.v[i].p ? "the same commands are submitted twice" : NULL;
    }
    for (u32 i = 0; i < all.n; i++) {
        WgCommands* c = all.v[i].p;
        if (!wrong && c->work.commands.n)
            wg_put(d, GPU_WORK, &(GpuWork){0}, sizeof(GpuWork), c->work.commands.p,
                   c->work.commands.n);
        c->used = true;
        if (!wrong)
            wg_work_free(&c->work);
    }
    if (wrong)
        wg_error(d, WG_VALIDATION, "%s", wrong);
    wg_flush(d);
    return JS_UNDEFINED;
}
