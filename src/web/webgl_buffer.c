#include "webgl.h"

#define U(k) (w->a[k].u)
#define L(k) (w->a[k].l)

/**
 * Free the indices that this side keeps.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void buffer_finalize(JSRuntime* rt, void* p) {
    free(((GLBuffer*)p)->shadow);
    gl_object_finalize(rt, p);
}

/**
 * Mark the buffers of a vertex array.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void array_trace(JSTracer* t, void* p) {
    const GLVertexArray* v = p;
    gl_trace(t, v->indices);
    for (int i = 0; i < GLSL_ATTRIBS; i++)
        gl_trace(t, v->a[i].buffer);
}

WEB_CLASS(WebGLBuffer, .finalize = buffer_finalize);
WEB_CLASS(WebGLVertexArrayObject, .trace = array_trace, .finalize = gl_object_finalize);
WEB_CLASS(WebGLVertexArrayObjectOES, .trace = array_trace, .finalize = gl_object_finalize);

/**
 * Return the bytes behind an ArrayBuffer or a view; false when it was detached.
 * @param v (JSValue)
 * @param p (u8**)
 * @param n (size_t*)
 * @param type (JSArrayType*)
 * @return (bool)
 */
bool gl_bytes(JSValue v, u8** p, size_t* n, JSArrayType* type) {
    JSArrayType kind = JS_U8;
    bool view        = false;
    const bool ok    = js_buffer_bytes(v, p, n, &kind, &view);
    if (type)
        *type = view ? kind : JS_U8;
    return ok;
}

/**
 * Return the bytes of an element of a typed array.
 * @param t (JSArrayType)
 * @return (size_t)
 */
size_t gl_element_bytes(JSArrayType t) {
    switch (t) {
    case JS_I16:
    case JS_U16:
    case JS_F16:
        return 2;
    case JS_I32:
    case JS_U32:
    case JS_F32:
        return 4;
    case JS_F64:
    case JS_BI64:
    case JS_BU64:
        return 8;
    default:
        return 1;
    }
}

/**
 * Return where the buffer of a target is bound, or NULL, with an error.
 * @param gl (GL*)
 * @param target (u32)
 * @return (GLBuffer**)
 */
GLBuffer** gl_buffer_slot(GL* gl, u32 target) {
    switch (target) {
    case GL_ARRAY_BUFFER:
        return &gl->b_array;
    case GL_ELEMENT_ARRAY_BUFFER:
        return &gl->vertex_array->indices;
    default:
        break;
    }
    if (gl->webgl2)
        switch (target) {
        case GL_COPY_READ_BUFFER:
            return &gl->b_copy_read;
        case GL_COPY_WRITE_BUFFER:
            return &gl->b_copy_write;
        case GL_PIXEL_PACK_BUFFER:
            return &gl->b_pack;
        case GL_PIXEL_UNPACK_BUFFER:
            return &gl->b_unpack;
        case GL_UNIFORM_BUFFER:
            return &gl->b_uniform;
        case GL_TRANSFORM_FEEDBACK_BUFFER:
            return &gl->b_feedback;
        default:
            break;
        }
    gl_error(gl, GL_INVALID_ENUM, "invalid target");
    return NULL;
}

/**
 * Return the buffer of a target; NULL, with an error, when there is none.
 * @param gl (GL*)
 * @param target (u32)
 * @return (GLBuffer*)
 */
static GLBuffer* bound(GL* gl, u32 target) {
    GLBuffer** at = gl_buffer_slot(gl, target);
    if (at && !*at)
        gl_error(gl, GL_INVALID_OPERATION, "no buffer");
    return at ? *at : NULL;
}

/**
 * Check that a buffer which transform feedback may write is bound nowhere else.
 * @param gl (GL*)
 * @param b (const GLBuffer*)
 * @return (bool)
 */
bool gl_buffer_apart(GL* gl, const GLBuffer* b) {
    const GLBuffer* const others[] = {
        gl->b_array,  gl->b_copy_read, gl->b_copy_write,         gl->b_pack,
        gl->b_unpack, gl->b_uniform,   gl->vertex_array->indices};
    bool captures = false, elsewhere = false;
    for (int i = 0; i < GLSL_FEEDBACKS; i++)
        captures |= gl->feedback->b[i].buffer == b;
    for (size_t i = 0; captures && i < ARRAY_LEN(others); i++)
        elsewhere |= others[i] == b;
    if (elsewhere)
        gl_error(gl, GL_INVALID_OPERATION, "a buffer of transform feedback is bound twice");
    return !elsewhere;
}

WEB_OP(WebGLRenderingContextBase, createBuffer) {
    GL* gl       = w->self;
    GLBuffer* b  = gl_object_new(gl, WI_WebGLBuffer, sizeof *b);
    b->h.deleted = gl->lost;
    b->usage     = GL_STATIC_DRAW;
    return b->h.o.self;
}

/**
 * Take a buffer out of a vertex array.
 * @param v (GLVertexArray*)
 * @param b (const GLBuffer*)
 * @return (void)
 */
void gl_array_drop(GLVertexArray* v, const GLBuffer* b) {
    if (v->indices == b)
        v->indices = NULL;
    for (int i = 0; i < GLSL_ATTRIBS; i++)
        if (v->a[i].buffer == b)
            v->a[i].buffer = NULL;
}

WEB_OP(WebGLRenderingContextBase, deleteBuffer) {
    GL* gl      = w->self;
    GLBuffer* b = w->a[0].p;
    if (gl->lost || !b || !gl_usable(gl, b) || b->h.deleted)
        return JS_UNDEFINED;
    GLBuffer** const slots[] = {&gl->b_array,  &gl->b_copy_read, &gl->b_copy_write, &gl->b_pack,
                                &gl->b_unpack, &gl->b_uniform,   &gl->b_feedback};
    for (size_t i = 0; i < ARRAY_LEN(slots); i++)
        if (*slots[i] == b)
            *slots[i] = NULL;
    for (size_t i = 0; i < ARRAY_LEN(gl->blocks); i++)
        if (gl->blocks[i].buffer == b)
            gl->blocks[i] = (GLRange){0};
    for (int i = 0; i < GLSL_FEEDBACKS; i++)
        if (gl->feedback->b[i].buffer == b)
            gl->feedback->b[i] = (GLRange){0};
    gl_array_drop(gl->vertex_array, b);
    b->h.deleted     = true;
    gl->dirty_arrays = gl->dirty_blocks = true;
    if (gl->vertex_array == gl->own_array && !gl->webgl2 && !gl_has(gl, GLX_VERTEX_ARRAY))
        gl_free_id(&b->h);
    return JS_UNDEFINED;
}

WEB_OP(WebGLRenderingContextBase, isBuffer) {
    const GLBuffer* b = w->a[0].p;
    const GL* gl      = w->self;
    return js_bool(!gl->lost && b && b->h.context == gl->number && b->h.bound && !b->h.deleted);
}

/**
 * Check that a buffer may be bound here: one with indices holds nothing else. Where it is bound
 * first decides.
 * @param gl (GL*)
 * @param b (GLBuffer*)
 * @param target (u32)
 * @return (bool)
 */
static bool may_bind(GL* gl, GLBuffer* b, u32 target) {
    const bool neutral = target == GL_COPY_READ_BUFFER || target == GL_COPY_WRITE_BUFFER;
    const u8 holds     = target == GL_ELEMENT_ARRAY_BUFFER ? 1 : 2;
    if (!b)
        return true;
    if (!neutral && b->holds && b->holds != holds) {
        gl_error(gl, GL_INVALID_OPERATION, "buffers of indices can not be used for something else");
        return false;
    }
    if (!b->holds)
        b->holds = holds;
    b->h.bound = true;
    return true;
}

WEB_OP(WebGLRenderingContextBase, bindBuffer) {
    GL_BEGIN(JS_UNDEFINED);
    GLBuffer* b = w->a[1].p;
    if (!gl_owns(gl, b))
        return JS_UNDEFINED;
    GLBuffer** at = gl_buffer_slot(gl, U(0));
    if (at && may_bind(gl, b, U(0)))
        *at = b;
    return JS_UNDEFINED;
}

/**
 * Give a buffer new contents: so many bytes, from data or zero.
 * @param gl (GL*)
 * @param target (u32)
 * @param data (const u8*)
 * @param size (u64)
 * @param usage (u32)
 * @return (void)
 */
static void set_data(GL* gl, u32 target, const u8* data, u64 size, u32 usage) {
    static const u32 usages[] = {GL_STREAM_DRAW, GL_STATIC_DRAW, GL_DYNAMIC_DRAW,
                                 GL_STREAM_READ, GL_STATIC_READ, GL_DYNAMIC_READ,
                                 GL_STREAM_COPY, GL_STATIC_COPY, GL_DYNAMIC_COPY};
    GLBuffer* b               = bound(gl, target);
    size_t i                  = 0;
    if (!b)
        return;
    while (i < ARRAY_LEN(usages) && usages[i] != usage)
        i++;
    if (i >= (gl->webgl2 ? ARRAY_LEN(usages) : 3)) {
        gl_error(gl, GL_INVALID_ENUM, "invalid usage");
        return;
    }
    if (b->captures) {
        gl_error(gl, GL_INVALID_OPERATION, "transform feedback writes the buffer");
        return;
    }
    if (!gl_buffer_apart(gl, b))
        return;
    if (!gl_affordable(gl, size) || size > 1u << 30) {
        if (size > 1u << 30)
            gl_error(gl, GL_OUT_OF_MEMORY, "the buffer is too large");
        return;
    }
    gl_use(gl);
    if (!b->h.id)
        b->h.id = gpu_new_id(gl->share->gpu);
    gl_charge(&b->h, size);
    gpu_put(gl->share->gpu, GPU_BUFFER_NEW, &(GpuBuffer){.id = b->h.id, .size = size},
            sizeof(GpuBuffer), data, data ? size : 0);
    b->size    = (i64)size;
    b->usage   = usage;
    b->nranges = 0;
    free(b->shadow);
    b->shadow = NULL;
    if (b->holds == 1) {
        b->shadow = xcalloc(1, size + 1);
        if (data)
            memcpy(b->shadow, data, size);
    }
    gl->dirty_arrays = gl->dirty_blocks = true;
}

/**
 * Do bufferData; the overloads: a size, an array, a part of an array.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue buffer_data(WCall* w) {
    GL_BEGIN(JS_UNDEFINED);
    u8* p;
    size_t n;
    JSArrayType kind;
    if (w->overload == 0) {
        if (L(1) < 0)
            gl_error(gl, GL_INVALID_VALUE, "size is negative");
        else
            set_data(gl, U(0), NULL, (u64)L(1), U(2));
        return JS_UNDEFINED;
    }
    if (js_is_null(w->a[1].v) || !gl_bytes(w->a[1].v, &p, &n, &kind)) {
        gl_error(gl, GL_INVALID_VALUE, "no data");
        return JS_UNDEFINED;
    }
    if (w->overload == 2) {
        const u64 one = gl_element_bytes(kind), skip = w->a[3].ul * one;
        const u64 want = U(4) ? U(4) * one : n - MIN(skip, n);
        if (w->a[3].ul > n || skip > n || want > n - skip) {
            gl_error(gl, GL_INVALID_VALUE, "srcOffset or length is too large");
            return JS_UNDEFINED;
        }
        p += skip;
        n = want;
    }
    set_data(gl, U(0), n ? p : (const u8*)"", n, U(2));
    return JS_UNDEFINED;
}

WEB_OP(WebGLRenderingContextOverloads, bufferData) { return buffer_data(w); }

WEB_OP(WebGL2RenderingContextOverloads, bufferData) { return buffer_data(w); }

/**
 * Do bufferSubData; the overloads: an array, a part of an array.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue buffer_sub_data(WCall* w) {
    GL_BEGIN(JS_UNDEFINED);
    u8* p;
    size_t n;
    JSArrayType kind;
    GLBuffer* b = bound(gl, U(0));
    if (!b)
        return JS_UNDEFINED;
    if (!gl_bytes(w->a[2].v, &p, &n, &kind)) {
        gl_error(gl, GL_INVALID_VALUE, "no data");
        return JS_UNDEFINED;
    }
    if (w->overload == 1) {
        const u64 one = gl_element_bytes(kind), skip = w->a[3].ul * one;
        const u64 want = U(4) ? U(4) * one : n - MIN(skip, n);
        if (w->a[3].ul > n || skip > n || want > n - skip) {
            gl_error(gl, GL_INVALID_VALUE, "srcOffset or length is too large");
            return JS_UNDEFINED;
        }
        p += skip;
        n = want;
    }
    if (L(1) < 0 || L(1) > b->size || (i64)n > b->size - L(1)) {
        gl_error(gl, GL_INVALID_VALUE, "the data does not fit into the buffer");
        return JS_UNDEFINED;
    }
    if (!gl_buffer_apart(gl, b) || !n)
        return JS_UNDEFINED;
    gl_use(gl);
    gpu_put(gl->share->gpu, GPU_BUFFER_PUT, &(GpuBuffer){.id = b->h.id, .at = (u64)L(1)},
            sizeof(GpuBuffer), p, n);
    if (b->shadow)
        memcpy(b->shadow + L(1), p, n);
    b->nranges = 0;
    return JS_UNDEFINED;
}

WEB_OP(WebGLRenderingContextOverloads, bufferSubData) { return buffer_sub_data(w); }

WEB_OP(WebGL2RenderingContextOverloads, bufferSubData) { return buffer_sub_data(w); }

WEB_OP(WebGLRenderingContextBase, getBufferParameter) {
    GL_BEGIN(JS_NULL);
    const GLBuffer* b = bound(gl, U(0));
    if (!b)
        return JS_NULL;
    if (U(1) == GL_BUFFER_SIZE)
        return js_number((f64)b->size);
    if (U(1) == GL_BUFFER_USAGE)
        return js_number(b->usage);
    gl_error(gl, GL_INVALID_ENUM, "invalid parameter name");
    return JS_NULL;
}

WEB_OP(WebGL2RenderingContextBase, copyBufferSubData) {
    GL_BEGIN(JS_UNDEFINED);
    const GLBuffer* from = bound(gl, U(0));
    GLBuffer* to         = from ? bound(gl, U(1)) : NULL;
    const i64 a = L(2), b = L(3), n = L(4);
    if (!from || !to)
        return JS_UNDEFINED;
    if (a < 0 || b < 0 || n < 0 || a > from->size || n > from->size - a || b > to->size ||
        n > to->size - b || (from == to && a < b + n && b < a + n)) {
        gl_error(gl, GL_INVALID_VALUE, "the parts are not there, or meet");
        return JS_UNDEFINED;
    }
    if (from->holds != to->holds) {
        gl_error(gl, GL_INVALID_OPERATION, "buffers of indices can not be used for something else");
        return JS_UNDEFINED;
    }
    if (!gl_buffer_apart(gl, from) || !gl_buffer_apart(gl, to) || !n)
        return JS_UNDEFINED;
    gl_use(gl);
    if (from->shadow && to->shadow)
        memcpy(to->shadow + b, from->shadow + a, (size_t)n);
    to->nranges = 0;

    const u32 between = from == to ? gpu_new_id(gl->share->gpu) : 0;
    if (between) {
        gpu_put(gl->share->gpu, GPU_BUFFER_NEW, &(GpuBuffer){.id = between, .size = (u64)n},
                sizeof(GpuBuffer), NULL, 0);
        gpu_put(gl->share->gpu, GPU_BUFFER_COPY,
                &(GpuBuffer){.id = between, .from = from->h.id, .from_at = (u64)a, .size = (u64)n},
                sizeof(GpuBuffer), NULL, 0);
    }
    gpu_put(gl->share->gpu, GPU_BUFFER_COPY,
            &(GpuBuffer){.id      = to->h.id,
                         .from    = between ? between : from->h.id,
                         .at      = (u64)b,
                         .from_at = between ? 0 : (u64)a,
                         .size    = (u64)n},
            sizeof(GpuBuffer), NULL, 0);
    if (between) {
        gpu_put(gl->share->gpu, GPU_FREE, &(GpuFree){.id = between}, sizeof(GpuFree), NULL, 0);
        gpu_drop_id(gl->share->gpu, between);
    }
    return JS_UNDEFINED;
}

WEB_OP(WebGL2RenderingContextBase, getBufferSubData) {
    GL_BEGIN(JS_UNDEFINED);
    const GLBuffer* b = bound(gl, U(0));
    u8* p;
    size_t n;
    JSArrayType kind;
    if (!b || !gl_bytes(w->a[2].v, &p, &n, &kind))
        return JS_UNDEFINED;
    const u64 one = gl_element_bytes(kind), skip = w->a[3].ul * one;
    const u64 want = U(4) ? U(4) * one : n - MIN(skip, n);
    if (w->a[3].ul > n || skip > n || want > n - skip || L(1) < 0 || L(1) > b->size ||
        (i64)want > b->size - L(1)) {
        gl_error(gl, GL_INVALID_VALUE, "the part is not there");
        return JS_UNDEFINED;
    }
    if (b == gl->b_feedback && gl->feedback->active && !gl->feedback->paused) {
        gl_error(gl, GL_INVALID_OPERATION, "the buffer is being written");
        return JS_UNDEFINED;
    }
    if (!gl_buffer_apart(gl, b) || !want)
        return JS_UNDEFINED;
    gl_use(gl);
    gpu_put(gl->share->gpu, GPU_BUFFER_READ,
            &(GpuBuffer){.from = b->h.id, .from_at = (u64)L(1), .size = want}, sizeof(GpuBuffer),
            NULL, 0);
    const u8* got = gl_wait(gl, want);
    if (got)
        memcpy(p + skip, got, want);
    gl_check_lost();
    return JS_UNDEFINED;
}

/**
 * Return an index out of those that this side keeps.
 * @param b (const GLBuffer*)
 * @param type (u32)
 * @param at (i64)
 * @return (u32)
 */
static u32 index_at(const GLBuffer* b, u32 type, i64 at) {
    u16 h;
    u32 v;
    if (type == GL_UNSIGNED_BYTE)
        return b->shadow[at];
    if (type == GL_UNSIGNED_SHORT) {
        memcpy(&h, b->shadow + at, 2);
        return h;
    }
    memcpy(&v, b->shadow + at, 4);
    return v;
}

/**
 * Find the largest index of a draw, and whether one of them begins a new strip. False, with an
 * error, when the buffer does not have so many.
 * @param gl (GL*)
 * @param b (GLBuffer*)
 * @param type (u32)
 * @param at (i64)
 * @param count (i32)
 * @param out (GLIndexRange*)
 * @return (bool)
 */
bool gl_index_range(GL* gl, GLBuffer* b, u32 type, i64 at, i32 count, GLIndexRange* out) {
    const i64 one   = gl_type_bytes(type);
    const u32 begin = type == GL_UNSIGNED_BYTE    ? 0xFF
                      : type == GL_UNSIGNED_SHORT ? 0xFFFF
                                                  : 0xFFFFFFFF;
    if (at < 0 || at > b->size || (i64)count > (b->size - at) / one || !b->shadow) {
        gl_error(gl, GL_INVALID_OPERATION, "the buffer has not so many indices");
        return false;
    }
    for (u32 i = 0; i < MIN(b->nranges, ARRAY_LEN(b->ranges)); i++) {
        const GLIndexRange* r = &b->ranges[i];
        if (r->type == type && r->at == at && r->count == count) {
            *out = *r;
            return true;
        }
    }
    *out = (GLIndexRange){.type = type, .at = at, .count = count};
    for (i32 i = 0; i < count; i++) {
        const u32 v = index_at(b, type, at + i * one);
        if (v == begin)
            out->restarts = true;
        else
            out->most = MAX(out->most, v);
    }
    b->ranges[b->nranges++ % ARRAY_LEN(b->ranges)] = *out;
    return true;
}

/**
 * Tell whether an array of attributes can have numbers of this type.
 * @param type (u32)
 * @param integer (bool)
 * @param webgl2 (bool)
 * @return (bool)
 */
static bool array_type(u32 type, bool integer, bool webgl2) {
    switch (type) {
    case GL_BYTE:
    case GL_UNSIGNED_BYTE:
    case GL_SHORT:
    case GL_UNSIGNED_SHORT:
        return true;
    case GL_FLOAT:
        return !integer;
    case GL_INT:
    case GL_UNSIGNED_INT:
        return webgl2;
    case GL_HALF_FLOAT:
    case GL_INT_2_10_10_10_REV:
    case GL_UNSIGNED_INT_2_10_10_10_REV:
        return webgl2 && !integer;
    default:
        return false;
    }
}

/**
 * Do vertexAttribPointer and vertexAttribIPointer.
 * @param gl (GL*)
 * @param index (u32)
 * @param size (i32)
 * @param type (u32)
 * @param normalized (bool)
 * @param stride (i32)
 * @param offset (i64)
 * @param integer (bool)
 * @return (void)
 */
static void pointer(GL* gl, u32 index, i32 size, u32 type, bool normalized, i32 stride, i64 offset,
                    bool integer) {
    const int bytes = gl_type_bytes(type);
    const bool four = type == GL_INT_2_10_10_10_REV || type == GL_UNSIGNED_INT_2_10_10_10_REV;
    if (!array_type(type, integer, gl->webgl2)) {
        gl_error(gl, GL_INVALID_ENUM, "invalid type");
        return;
    }
    if (index >= GLSL_ATTRIBS || size < 1 || size > 4 || stride < 0 || stride > 255 || offset < 0) {
        gl_error(gl, GL_INVALID_VALUE, "index, size, stride or offset out of range");
        return;
    }
    if (stride % bytes || offset % bytes || (four && size != 4) || (!gl->b_array && offset)) {
        gl_error(gl, GL_INVALID_OPERATION, "stride or offset does not fit the type");
        return;
    }
    if (offset > INT32_MAX) {
        gl_error(gl, GL_INVALID_VALUE, "the offset is too large");
        return;
    }
    if (!gl->b_array && gl->vertex_array != gl->own_array && offset) {
        gl_error(gl, GL_INVALID_OPERATION, "no buffer");
        return;
    }
    GLArray* a       = &gl->vertex_array->a[index];
    *a               = (GLArray){.buffer     = gl->b_array,
                                 .size       = size,
                                 .stride     = stride,
                                 .offset     = offset,
                                 .type       = type,
                                 .divisor    = a->divisor,
                                 .on         = a->on,
                                 .normalized = normalized,
                                 .integer    = integer};
    gl->dirty_arrays = true;
}

WEB_OP(WebGLRenderingContextBase, vertexAttribPointer) {
    GL_BEGIN(JS_UNDEFINED);
    pointer(gl, U(0), w->a[1].i, U(2), w->a[3].b, w->a[4].i, L(5), false);
    return JS_UNDEFINED;
}

WEB_OP(WebGL2RenderingContextBase, vertexAttribIPointer) {
    GL_BEGIN(JS_UNDEFINED);
    pointer(gl, U(0), w->a[1].i, U(2), false, w->a[3].i, L(4), true);
    return JS_UNDEFINED;
}

/**
 * Switch the array of an attribute on or off.
 * @param w (WCall*)
 * @param on (bool)
 * @return (JSValue)
 */
static JSValue enable_array(WCall* w, bool on) {
    GL_BEGIN(JS_UNDEFINED);
    if (U(0) >= GLSL_ATTRIBS) {
        gl_error(gl, GL_INVALID_VALUE, "index out of range");
        return JS_UNDEFINED;
    }
    gl->vertex_array->a[U(0)].on = on;
    gl->dirty_arrays             = true;
    return JS_UNDEFINED;
}

WEB_OP(WebGLRenderingContextBase, enableVertexAttribArray) { return enable_array(w, true); }

WEB_OP(WebGLRenderingContextBase, disableVertexAttribArray) { return enable_array(w, false); }

/**
 * Set how many instances share an element of an array.
 * @param gl (GL*)
 * @param index (u32)
 * @param divisor (u32)
 * @return (void)
 */
void gl_set_divisor(GL* gl, u32 index, u32 divisor) {
    if (index >= GLSL_ATTRIBS) {
        gl_error(gl, GL_INVALID_VALUE, "index out of range");
        return;
    }
    gl->vertex_array->a[index].divisor = divisor;
    gl->dirty_arrays                   = true;
}

WEB_OP(WebGL2RenderingContextBase, vertexAttribDivisor) {
    GL_BEGIN(JS_UNDEFINED);
    gl_set_divisor(gl, U(0), U(1));
    return JS_UNDEFINED;
}

/**
 * Set the value that an attribute has without an array.
 * @param gl (GL*)
 * @param index (u32)
 * @param v (const u32[4])
 * @param base (u8)
 * @return (JSValue)
 */
static JSValue set_value(GL* gl, u32 index, const u32 v[4], u8 base) {
    if (index >= GLSL_ATTRIBS) {
        gl_error(gl, GL_INVALID_VALUE, "index out of range");
        return JS_UNDEFINED;
    }
    memcpy(gl->value[index].u, v, sizeof gl->value[index]);
    gl->value_base[index] = base;
    gl->dirty_arrays      = true;
    return JS_UNDEFINED;
}

/**
 * Do vertexAttrib1f to vertexAttrib4f.
 * @param w (WCall*)
 * @param n (int)
 * @return (JSValue)
 */
static JSValue value_floats(WCall* w, int n) {
    GL_BEGIN(JS_UNDEFINED);
    f32 v[4] = {0, 0, 0, 1};
    u32 bits[4];
    for (int i = 0; i < n; i++)
        v[i] = (f32)w->a[i + 1].d;
    memcpy(bits, v, sizeof bits);
    return set_value(gl, U(0), bits, GL_BASE_FLOAT);
}

WEB_OP(WebGLRenderingContextBase, vertexAttrib1f) { return value_floats(w, 1); }

WEB_OP(WebGLRenderingContextBase, vertexAttrib2f) { return value_floats(w, 2); }

WEB_OP(WebGLRenderingContextBase, vertexAttrib3f) { return value_floats(w, 3); }

WEB_OP(WebGLRenderingContextBase, vertexAttrib4f) { return value_floats(w, 4); }

/**
 * Copy the first numbers of an array or a list; how many there are.
 * @param v (const WVal*)
 * @param to (u32*)
 * @param most (size_t)
 * @param base (u8)
 * @return (size_t)
 */
size_t gl_numbers(const WVal* v, u32* to, size_t most, u8 base) {
    u8* p;
    size_t n;
    if (v->kind == WT_SEQ) {
        for (size_t i = 0; i < MIN(v->seq.n, most); i++) {
            const f32 f = base == GL_BASE_FLOAT ? (f32)v->seq.v[i].d : 0;
            if (base == GL_BASE_FLOAT)
                memcpy(&to[i], &f, 4);
            else
                to[i] = v->seq.v[i].u;
        }
        return v->seq.n;
    }
    if (!js_buffer_bytes(v->v, &p, &n, NULL, NULL))
        return 0;
    if (most)
        memcpy(to, p, MIN(n / 4, most) * 4);
    return n / 4;
}

/**
 * Do vertexAttrib1fv to vertexAttrib4fv and the ones for integers.
 * @param w (WCall*)
 * @param n (size_t)
 * @param base (u8)
 * @return (JSValue)
 */
static JSValue value_array(WCall* w, size_t n, u8 base) {
    GL_BEGIN(JS_UNDEFINED);
    const f32 one = 1;
    u32 v[4]      = {0, 0, 0, 1};
    if (base == GL_BASE_FLOAT)
        memcpy(&v[3], &one, 4);
    if (gl_numbers(&w->a[1], v, n, base) < n) {
        gl_error(gl, GL_INVALID_VALUE, "not enough numbers");
        return JS_UNDEFINED;
    }
    return set_value(gl, U(0), v, base);
}

WEB_OP(WebGLRenderingContextBase, vertexAttrib1fv) { return value_array(w, 1, GL_BASE_FLOAT); }

WEB_OP(WebGLRenderingContextBase, vertexAttrib2fv) { return value_array(w, 2, GL_BASE_FLOAT); }

WEB_OP(WebGLRenderingContextBase, vertexAttrib3fv) { return value_array(w, 3, GL_BASE_FLOAT); }

WEB_OP(WebGLRenderingContextBase, vertexAttrib4fv) { return value_array(w, 4, GL_BASE_FLOAT); }

WEB_OP(WebGL2RenderingContextBase, vertexAttribI4iv) { return value_array(w, 4, GL_BASE_INT); }

WEB_OP(WebGL2RenderingContextBase, vertexAttribI4uiv) { return value_array(w, 4, GL_BASE_UINT); }

/**
 * Do vertexAttribI4i and vertexAttribI4ui.
 * @param w (WCall*)
 * @param base (u8)
 * @return (JSValue)
 */
static JSValue value_ints(WCall* w, u8 base) {
    GL_BEGIN(JS_UNDEFINED);
    const u32 v[4] = {U(1), U(2), U(3), U(4)};
    return set_value(gl, U(0), v, base);
}

WEB_OP(WebGL2RenderingContextBase, vertexAttribI4i) { return value_ints(w, GL_BASE_INT); }

WEB_OP(WebGL2RenderingContextBase, vertexAttribI4ui) { return value_ints(w, GL_BASE_UINT); }

WEB_OP(WebGLRenderingContextBase, getVertexAttrib) {
    GL_BEGIN(JS_NULL);
    if (U(0) >= GLSL_ATTRIBS) {
        gl_error(gl, GL_INVALID_VALUE, "index out of range");
        return JS_NULL;
    }
    const GLArray* a = &gl->vertex_array->a[U(0)];
    switch (U(1)) {
    case GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING:
        return web_obj_js(a->buffer);
    case GL_VERTEX_ATTRIB_ARRAY_ENABLED:
        return js_bool(a->on);
    case GL_VERTEX_ATTRIB_ARRAY_SIZE:
        return js_int(a->size);
    case GL_VERTEX_ATTRIB_ARRAY_STRIDE:
        return js_int(a->stride);
    case GL_VERTEX_ATTRIB_ARRAY_TYPE:
        return js_number(a->type);
    case GL_VERTEX_ATTRIB_ARRAY_NORMALIZED:
        return js_bool(a->normalized);
    case GL_CURRENT_VERTEX_ATTRIB: {
        const u8 base = gl->value_base[U(0)];
        return js_typed_array(w->cx,
                              base == GL_BASE_FLOAT ? JS_F32
                              : base == GL_BASE_INT ? JS_I32
                                                    : JS_U32,
                              js_arraybuffer(w->cx, gl->value[U(0)].u, 16), 0, 4);
    }
    case GL_VERTEX_ATTRIB_ARRAY_DIVISOR:
        if (gl->webgl2 || gl_has(gl, GLX_INSTANCED))
            return js_number(a->divisor);
        break;
    case GL_VERTEX_ATTRIB_ARRAY_INTEGER:
        if (gl->webgl2)
            return js_bool(a->integer);
        break;
    default:
        break;
    }
    gl_error(gl, GL_INVALID_ENUM, "invalid parameter name");
    return JS_NULL;
}

WEB_OP(WebGLRenderingContextBase, getVertexAttribOffset) {
    GL_BEGIN(js_int(0));
    if (U(0) >= GLSL_ATTRIBS)
        gl_error(gl, GL_INVALID_VALUE, "index out of range");
    else if (U(1) != GL_VERTEX_ATTRIB_ARRAY_POINTER)
        gl_error(gl, GL_INVALID_ENUM, "invalid parameter name");
    else
        return js_number((f64)gl->vertex_array->a[U(0)].offset);
    return js_int(0);
}

/**
 * Make a vertex array.
 * @param gl (GL*)
 * @param iface (WebIfaceId)
 * @return (JSValue)
 */
JSValue gl_vertex_array_new(GL* gl, WebIfaceId iface) {
    GLVertexArray* v = gl_object_new(gl, iface, sizeof *v);
    v->h.deleted     = gl->lost;
    for (int i = 0; i < GLSL_ATTRIBS; i++)
        v->a[i] = (GLArray){.size = 4, .type = GL_FLOAT};
    return v->h.o.self;
}

/**
 * Delete a vertex array.
 * @param gl (GL*)
 * @param v (GLVertexArray*)
 * @return (void)
 */
void gl_vertex_array_delete(GL* gl, GLVertexArray* v) {
    if (gl->lost || !v || !gl_usable(gl, v))
        return;
    if (gl->vertex_array == v)
        gl->vertex_array = gl->own_array;
    v->h.deleted     = true;
    gl->dirty_arrays = true;
}

/**
 * Bind a vertex array, or the one without a name for NULL.
 * @param gl (GL*)
 * @param v (GLVertexArray*)
 * @return (void)
 */
void gl_vertex_array_bind(GL* gl, GLVertexArray* v) {
    if (gl->lost || !gl_owns(gl, v))
        return;
    if (v)
        v->h.bound = true;
    gl->vertex_array = v ? v : gl->own_array;
    gl->dirty_arrays = true;
}

/**
 * Tell whether something is a vertex array of this context that was bound.
 * @param gl (const GL*)
 * @param v (const GLVertexArray*)
 * @return (bool)
 */
bool gl_vertex_array_is(const GL* gl, const GLVertexArray* v) {
    return !gl->lost && v && v->h.context == gl->number && v->h.bound && !v->h.deleted;
}

WEB_OP(WebGL2RenderingContextBase, createVertexArray) {
    return gl_vertex_array_new(w->self, WI_WebGLVertexArrayObject);
}

WEB_OP(WebGL2RenderingContextBase, deleteVertexArray) {
    gl_vertex_array_delete(w->self, w->a[0].p);
    return JS_UNDEFINED;
}

WEB_OP(WebGL2RenderingContextBase, isVertexArray) {
    return js_bool(gl_vertex_array_is(w->self, w->a[0].p));
}

WEB_OP(WebGL2RenderingContextBase, bindVertexArray) {
    gl_vertex_array_bind(w->self, w->a[0].p);
    return JS_UNDEFINED;
}
