#include "webgpu.h"

enum { USE_MAP_READ = 1, USE_MAP_WRITE = 2, USE_COPY_SRC = 4, USE_COPY_DST = 8, USE_ALL = 0x3FF };

#define MAPPED WE_GPUBufferMapState_mapped
#define PENDING WE_GPUBufferMapState_pending
#define UNMAPPED WE_GPUBufferMapState_unmapped

/**
 * Mark what a buffer refers to.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void buffer_trace(JSTracer* t, void* p) {
    WgBuffer* b = p;
    wg_object_trace(t, p);
    if (b->promise)
        js_trace(t, b->promise);
    for (size_t i = 0; i < b->ranges.n; i++)
        js_trace(t, b->ranges.p[i].buffer);
}

/**
 * Note whether a buffer is mapped, or will be.
 * @param b (WgBuffer*)
 * @param mapped (bool)
 * @return (void)
 */
static void note_mapped(WgBuffer* b, bool mapped) {
    WgShare* s = b->o.share;
    if (b->noted == mapped)
        return;
    b->noted = mapped;
    if (mapped) {
        vec_push(&s->mapped, b);
        return;
    }
    for (size_t i = 0; i < s->mapped.n; i++)
        if (s->mapped.p[i] == b) {
            vec_remove(&s->mapped, i);
            return;
        }
}

/**
 * Free a buffer.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void buffer_finalize(JSRuntime* rt, void* p) {
    WgBuffer* b = p;
    note_mapped(b, false);
    free(b->memory);
    vec_free(&b->ranges);
    wg_object_finalize(rt, p);
}

WEB_CLASS(GPUBuffer, .trace = buffer_trace, .finalize = buffer_finalize);

/**
 * Return what is wrong with the use that script wants to make of a buffer, or NULL.
 * @param d (const WgDevice*)
 * @param size (u64)
 * @param usage (u32)
 * @param mapped (bool)
 * @return (const char*)
 */
static const char* buffer_wrong(const WgDevice* d, u64 size, u32 usage, bool mapped) {
    if (!usage || usage & ~(u32)USE_ALL)
        return "the usage of a buffer is unknown";
    if (usage & USE_MAP_READ && usage & ~(u32)(USE_MAP_READ | USE_COPY_DST))
        return "a buffer with MAP_READ can only have COPY_DST as well";
    if (usage & USE_MAP_WRITE && usage & ~(u32)(USE_MAP_WRITE | USE_COPY_SRC))
        return "a buffer with MAP_WRITE can only have COPY_SRC as well";
    if (size > d->limit[WGL_BUFFER_SIZE])
        return "the buffer is larger than the limit";
    return mapped && size % 4 ? "a buffer that is mapped at creation has a multiple of 4 bytes"
                              : NULL;
}

WEB_OP(GPUDevice, createBuffer) {
    WgDevice* d       = w->self;
    const WVal* a     = w->a[0].dict;
    const u64 size    = a[WD_GPUBufferDescriptor_size].ul;
    const u32 usage   = a[WD_GPUBufferDescriptor_usage].u;
    const bool mapped = a[WD_GPUBufferDescriptor_mappedAtCreation].b;
    const char* wrong = buffer_wrong(d, size, usage, mapped);
    if (mapped && (size % 4 || size > d->limit[WGL_BUFFER_SIZE]))
        return web_range_error(w, "The size of the buffer is not possible.");
    WgBuffer* b = wg_new(d, WI_GPUBuffer, sizeof *b, a[WD_GPUBufferDescriptor_label].s);
    b->size     = size;
    b->usage    = usage;
    b->o.bad    = wrong != NULL;
    if (wrong)
        wg_error(d, WG_VALIDATION, "%s", wrong);
    else if (!d->lost && wg_charge(&b->o, size)) {
        b->o.id = gpu_new_id(d->o.share->gpu);

        wg_put(d, GPU_BUFFER_NEW, &(GpuBuffer){.id = b->o.id, .size = MAX((size + 3) & ~3ull, 4)},
               sizeof(GpuBuffer), NULL, 0);
    }
    if (mapped) {
        if (size > 3ull << 30 || (b->o.bad && !wrong))
            return web_range_error(w, "There is not so much memory.");
        b->memory = xcalloc(1, MAX(size, 1));
        note_mapped(b, true);
        b->state    = MAPPED;
        b->writes   = true;
        b->map_size = size;
    }
    return b->o.t.o.self;
}

WEB_GET(GPUBuffer, size) { return js_number((f64)((WgBuffer*)w->self)->size); }

WEB_GET(GPUBuffer, usage) { return js_number(((WgBuffer*)w->self)->usage); }

WEB_GET(GPUBuffer, mapState) {
    return web_str(w->w, str_c(wg_enum("GPUBufferMapState")->v[((WgBuffer*)w->self)->state]));
}

/**
 * Take the memory that script has of a buffer away from it. What it wrote goes to the chip.
 * @param b (WgBuffer*)
 * @return (void)
 */
void wg_buffer_unmap(WgBuffer* b) {
    Web* w = b->o.t.o.w;
    note_mapped(b, false);
    if (b->state == PENDING) {
        const JSValue p = b->promise;
        b->promise      = 0;
        b->state        = UNMAPPED;
        b->fails        = false;
        js_reject(w->cx, p,
                  web_dom_exception(w, S("AbortError"), S("The buffer was unmapped before.")));
        return;
    }
    if (b->state != MAPPED)
        return;
    for (size_t i = 0; i < b->ranges.n; i++) {
        const WgRange* r = &b->ranges.p[i];
        u8* p;
        size_t n;
        if (b->writes && js_buffer_bytes(r->buffer, &p, &n, NULL, NULL) && n)
            memcpy(b->memory + r->at, p, MIN(n, r->size));
        js_detach_arraybuffer(w->cx, r->buffer);
    }
    b->ranges.n = 0;
    b->state    = UNMAPPED;
    if (b->writes && b->o.id && b->map_size && !b->o.destroyed)
        wg_put(b->o.device, GPU_BUFFER_PUT, &(GpuBuffer){.id = b->o.id, .at = b->map_at},
               sizeof(GpuBuffer), b->memory + b->map_at, b->map_size);
    if (b->usage & USE_MAP_WRITE && !b->o.destroyed)
        return;
    free(b->memory);
    b->memory = NULL;
}

/**
 * Take what a buffer holds, which script waits for.
 * @param b (WgBuffer*)
 * @param p (const u8*) NULL: the chip is lost
 * @return (void)
 */
void wg_buffer_mapped(WgBuffer* b, const u8* p) {
    Web* w            = b->o.t.o.w;
    const JSValue who = b->promise;
    b->promise        = 0;
    if (!p) {
        note_mapped(b, false);
        b->state = UNMAPPED;
        js_reject(w->cx, who, web_dom_exception(w, S("AbortError"), S("The device is lost.")));
        return;
    }
    if (!b->memory)
        b->memory = xcalloc(1, MAX(b->size, 1));
    if (!b->writes && b->map_size)
        memcpy(b->memory + b->map_at, p, b->map_size);
    b->state = MAPPED;
    js_resolve(w->cx, who, JS_UNDEFINED);
}

/**
 * Return what is wrong with mapping a part of a buffer, or NULL.
 * @param b (const WgBuffer*)
 * @param mode (u32)
 * @param at (u64)
 * @param size (u64)
 * @return (const char*)
 */
static const char* map_wrong(const WgBuffer* b, u32 mode, u64 at, u64 size) {
    if (b->o.bad || b->o.destroyed)
        return "the buffer is not valid";
    if (b->state != UNMAPPED)
        return "the buffer is mapped, or will be";
    if (at % 8 || size % 4)
        return "an offset is a multiple of 8, a size one of 4";
    if (at > b->size || size > b->size - at)
        return "the range is not inside the buffer";
    if (mode != 1 && mode != 2)
        return "the mode is READ or WRITE";
    return b->usage & mode ? NULL : "the usage of the buffer does not allow this mode";
}

/**
 * Reject the promise of a mapping that was not possible.
 * @param w (Web*)
 * @param data (JSValue) the buffer
 * @param ud (void*)
 * @return (void)
 */
static void map_failed(Web* w, JSValue data, void* ud) {
    WgBuffer* b     = js_opaque_any(data, NULL);
    const JSValue p = b->promise;
    if (b->state != PENDING || !b->fails)
        return;
    b->state   = UNMAPPED;
    b->promise = 0;
    b->fails   = false;
    web_enter(w);
    js_reject(w->cx, p,
              web_dom_exception(w, b->o.device->lost ? S("AbortError") : S("OperationError"),
                                S("The buffer cannot be mapped.")));
    web_leave(w);
}

WEB_OP(GPUBuffer, mapAsync) {
    WgBuffer* b       = w->self;
    WgDevice* d       = b->o.device;
    const u64 at      = w->a[1].ul;
    const u64 size    = w->a[2].has ? w->a[2].ul : b->size > at ? b->size - at : 0;
    const char* wrong = map_wrong(b, w->a[0].u, at, size);
    const JSValue p   = js_promise_new(w->cx);
    if (b->state == PENDING) {
        wg_error(d, WG_VALIDATION, "the buffer waits to be mapped already");
        js_reject(w->cx, p, web_dom_exception(w->w, S("OperationError"), S("It waits already.")));
        return p;
    }
    if (wrong || d->lost) {
        if (wrong)
            wg_error(d, WG_VALIDATION, "%s", wrong);
        if (b->state != UNMAPPED) {
            js_reject(w->cx, p,
                      web_dom_exception(w->w, S("OperationError"), S("The buffer is mapped.")));
            return p;
        }
        b->state   = PENDING;
        b->promise = p;
        b->fails   = true;
        web_post_task(w->w, map_failed, b->o.t.o.self, NULL, 0);
        return p;
    }
    note_mapped(b, true);
    b->state    = PENDING;
    b->promise  = p;
    b->writes   = w->a[0].u == 2;
    b->map_at   = at;
    b->map_size = size;
    wg_ask(d, WG_ASK_MAP, b->o.t.o.self, p);
    return p;
}

WEB_OP(GPUBuffer, getMappedRange) {
    WgBuffer* b    = w->self;
    const u64 at   = w->a[0].ul;
    const u64 size = w->a[1].has ? w->a[1].ul : b->size > at ? b->size - at : 0;
    if (b->state != MAPPED || at % 8 || size % 4 || at < b->map_at ||
        at - b->map_at > b->map_size || size > b->map_size - (at - b->map_at))
        return web_fail(w, "OperationError", "This range is not mapped.");
    for (size_t i = 0; i < b->ranges.n; i++) {
        const WgRange* r = &b->ranges.p[i];
        if (at < r->at + r->size && r->at < at + size)
            return web_fail(w, "OperationError", "This range was given before.");
    }
    const JSValue buffer = js_arraybuffer(w->cx, b->memory + at, size);
    if (js_is_exception(buffer))
        return buffer;
    vec_push(&b->ranges, (WgRange){buffer, at, size});
    return buffer;
}

WEB_OP(GPUBuffer, unmap) {
    wg_buffer_unmap(w->self);
    return JS_UNDEFINED;
}

WEB_OP(GPUBuffer, destroy) {
    WgBuffer* b = w->self;
    wg_buffer_unmap(b);
    b->o.destroyed = true;
    wg_free(b);
    return JS_UNDEFINED;
}

/**
 * Find the bytes of script that a write takes. Offset and size count elements of typed arrays.
 * @param w (WCall*)
 * @param data (const WVal*)
 * @param from (u64)
 * @param size (const WVal*) NULL or without a value: up to the end
 * @param p (const u8**)
 * @param n (size_t*)
 * @return (bool) false: threw
 */
bool wg_bytes(WCall* w, const WVal* data, u64 from, const WVal* size, const u8** p, size_t* n) {
    static const u8 each[] = {1, 1, 1, 2, 2, 4, 4, 2, 4, 8, 8, 8, 1};
    JSArrayType type       = JS_U8;
    bool view              = false;
    u8* all;
    size_t have;
    if (!js_buffer_bytes(data->v, &all, &have, &type, &view)) {
        web_type_error(w, "The buffer is detached.");
        return false;
    }
    const u64 unit = view ? each[type] : 1;
    if (from > have / unit || (size && size->has && size->ul > have / unit - from)) {
        web_fail(w, "OperationError", "The range is not inside the data.");
        return false;
    }
    *p = all + from * unit;
    *n = size && size->has ? size->ul * unit : have - from * unit;
    return true;
}

WEB_OP(GPUQueue, writeBuffer) {
    WgDevice* d  = ((WgObject*)w->self)->device;
    WgBuffer* b  = w->a[0].p;
    const u64 at = w->a[1].ul;
    const u8* p;
    size_t n;
    if (!wg_bytes(w, &w->a[2], w->a[3].ul, &w->a[4], &p, &n))
        return JS_EXCEPTION;
    if (n % 4)
        return web_fail(w, "OperationError", "The size is a multiple of 4 bytes.");
    if (d->lost || !wg_usable(d, b, "buffer"))
        return JS_UNDEFINED;
    if (b->o.destroyed || b->state != UNMAPPED || !(b->usage & USE_COPY_DST))
        wg_error(d, WG_VALIDATION, "a buffer that is written needs COPY_DST and is not mapped");
    else if (at % 4 || at > b->size || n > b->size - at)
        wg_error(d, WG_VALIDATION, "the range is not inside the buffer");
    else if (n)
        wg_put(d, GPU_BUFFER_PUT, &(GpuBuffer){.id = b->o.id, .at = at}, sizeof(GpuBuffer), p, n);
    if (d->o.share->unsent && n > 1 << 16)
        wg_flush(d);
    return JS_UNDEFINED;
}
