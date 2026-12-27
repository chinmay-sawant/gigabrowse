#include "webgl.h"

#define U(k) (w->a[k].u)
#define I(k) (w->a[k].i)
#define L(k) (w->a[k].l)

enum { MULTI_MAX = 1 << 20, CORNERS_MAX = 1 << 30 };

enum { WRITTEN_MAX = 1 << 25 };

enum { PRIMITIVE_POINTS, PRIMITIVE_LINES, PRIMITIVE_STRIP, PRIMITIVE_TRIANGLES, PRIMITIVE_TSTRIP };

/**
 * Return a comparison as the chip counts them.
 * @param f (u32)
 * @return (u8)
 */
static u8 chip_func(u32 f) { return (u8)(f - GL_NEVER); }

/**
 * Return what to do with a stencil as the chip counts it.
 * @param op (u32)
 * @return (u8)
 */
static u8 chip_op(u32 op) {
    switch (op) {
    case GL_ZERO:
        return 1;
    case GL_REPLACE:
        return 2;
    case GL_INCR:
        return 3;
    case GL_DECR:
        return 4;
    case GL_INVERT:
        return 5;
    case GL_INCR_WRAP:
        return 6;
    case GL_DECR_WRAP:
        return 7;
    default:
        return 0;
    }
}

/**
 * Return a factor of blending as the chip counts it.
 * @param f (u32)
 * @param alpha (bool)
 * @return (u8)
 */
static u8 chip_factor(u32 f, bool alpha) {
    switch (f) {
    case GL_ONE:
        return 1;
    case GL_SRC_COLOR:
        return 2;
    case GL_ONE_MINUS_SRC_COLOR:
        return 3;
    case GL_SRC_ALPHA:
        return 4;
    case GL_ONE_MINUS_SRC_ALPHA:
        return 5;
    case GL_DST_COLOR:
        return 6;
    case GL_ONE_MINUS_DST_COLOR:
        return 7;
    case GL_DST_ALPHA:
        return 8;
    case GL_ONE_MINUS_DST_ALPHA:
        return 9;
    case GL_SRC_ALPHA_SATURATE:
        return 10;
    case GL_CONSTANT_COLOR:
        return alpha ? 13 : 11;
    case GL_ONE_MINUS_CONSTANT_COLOR:
        return alpha ? 14 : 12;
    case GL_CONSTANT_ALPHA:
        return 13;
    case GL_ONE_MINUS_CONSTANT_ALPHA:
        return 14;
    default:
        return 0;
    }
}

/**
 * Return how colours are put together as the chip counts it.
 * @param op (u32)
 * @return (u8)
 */
static u8 chip_blend(u32 op) {
    return op == GL_FUNC_SUBTRACT           ? 1
           : op == GL_FUNC_REVERSE_SUBTRACT ? 2
           : op == GL_MIN                   ? 3
           : op == GL_MAX                   ? 4
                                            : 0;
}

/**
 * Return the part of a target of this size that may be changed.
 * @param gl (GL*)
 * @param w (i32)
 * @param h (i32)
 * @param out (u32[4])
 * @return (void)
 */
void gl_clip(GL* gl, i32 w, i32 h, u32 out[4]) {
    i64 x0 = 0, y0 = 0, x1 = w, y1 = h;
    if (gl->on_scissor) {
        x0 = CLAMP(gl->scissor[0], 0, w);
        y0 = CLAMP(gl->scissor[1], 0, h);
        x1 = CLAMP((i64)gl->scissor[0] + gl->scissor[2], x0, w);
        y1 = CLAMP((i64)gl->scissor[1] + gl->scissor[3], y0, h);
    }
    out[0] = (u32)x0;
    out[1] = (u32)y0;
    out[2] = (u32)(x1 - x0);
    out[3] = (u32)(y1 - y0);
}

/**
 * Tell whether the i-th colour of the target is drawn into.
 * @param gl (const GL*)
 * @param i (int)
 * @return (bool)
 */
static bool drawn_into(const GL* gl, int i) {
    return gl->draw_fb ? gl->draw_fb->draw[i] != GL_NONE : !i && gl->fb_draw != GL_NONE;
}

/**
 * Tell the child what is drawn into.
 * @param gl (GL*)
 * @return (void)
 */
void gl_send_target(GL* gl) {
    if (!gl->dirty_target)
        return;
    GpuTarget t = {.samples = 1};
    i32 tw, th;
    GLView v;
    for (int i = 0; i < GL_COLORS; i++) {
        v = gl_view_color(gl, gl->draw_fb, i);
        if (!v.f)
            continue;
        t.color[i] = (GpuAttachment){.id = v.id, .level = v.level, .z = v.z};
        t.samples  = (u32)v.samples;
    }
    v = gl_view_depth(gl, gl->draw_fb);
    if (!v.f)
        v = gl_view_stencil(gl, gl->draw_fb);
    if (!v.f && !gl->draw_fb && gl->fb_depth)
        v = (GLView){.id = gl->fb_depth, .f = &gl_format_drawing_depth, .samples = gl->samples};
    if (v.f) {
        t.depth   = (GpuAttachment){.id = v.id, .level = v.level, .z = v.z};
        t.samples = (u32)v.samples;
        if (v.f->mtl == 260)
            t.stencil = t.depth;
    }
    gl_fbo_size(gl, gl->draw_fb, &tw, &th);
    t.w  = (u32)tw;
    t.h_ = (u32)th;
    gpu_put(gl->share->gpu, GPU_TARGET, &t, sizeof t, NULL, 0);
    gl->dirty_target = false;
    gl->dirty_raster = true;
}

/**
 * Return which channels of the i-th colour are written; RGB textures keep the alpha of one.
 * @param gl (GL*)
 * @param i (int)
 * @return (u8)
 */
static u8 write_mask(GL* gl, int i) {
    const GLView v = gl_view_color(gl, gl->draw_fb, i);
    u8 m           = 0;
    if (!v.f || !drawn_into(gl, i))
        return 0;
    for (int k = 0; k < 4; k++)
        m |= (u8)(gl->color_mask[k] << k);
    return v.f->look == GLL_RGB ? m & 7 : m;
}

/**
 * Tell the child the state that rarely changes.
 * @param gl (GL*)
 * @return (void)
 */
void gl_send_raster(GL* gl) {
    if (!gl->dirty_raster)
        return;
    i32 tw, th;
    gl_fbo_size(gl, gl->draw_fb, &tw, &th);
    const bool depth   = gl_view_depth(gl, gl->draw_fb).f != NULL;
    const bool stencil = gl_view_stencil(gl, gl->draw_fb).f != NULL;
    GpuRaster r = {.viewport = {gl->viewport[0], gl->viewport[1], gl->viewport[2], gl->viewport[3]},
                   .near_z   = (f64)gl->range[0],
                   .far_z    = (f64)gl->range[1],
                   .slope    = gl->on_offset ? gl->offset[0] : 0,
                   .bias     = gl->on_offset ? gl->offset[1] : 0,
                   .ref_front    = (u32)CLAMP(gl->st[0].ref, 0, 255),
                   .ref_back     = (u32)CLAMP(gl->st[1].ref, 0, 255),
                   .blend        = gl->on_blend,
                   .blend_rgb    = chip_blend(gl->blend_op[0]),
                   .blend_alpha  = chip_blend(gl->blend_op[1]),
                   .src_rgb      = chip_factor(gl->blend_f[0], false),
                   .dst_rgb      = chip_factor(gl->blend_f[1], false),
                   .src_alpha    = chip_factor(gl->blend_f[2], true),
                   .dst_alpha    = chip_factor(gl->blend_f[3], true),
                   .depth_test   = gl->on_depth && depth,
                   .depth_write  = gl->depth_mask,
                   .depth_func   = chip_func(gl->depth_func),
                   .stencil_test = gl->on_stencil && stencil,
                   .cull         = !gl->on_cull || gl->cull == GL_FRONT_AND_BACK ? 0
                                   : gl->cull == GL_FRONT                        ? 1
                                                                                 : 2,
                   .clockwise    = gl->front == GL_CW,
                   .discard      = gl->on_discard,
                   .coverage     = gl->on_alpha_coverage};
    gl_clip(gl, tw, th, r.scissor);
    memcpy(r.blend_color, gl->blend_color, sizeof r.blend_color);
    for (int i = 0; i < 2; i++) {
        const GLStencil* s = &gl->st[i];
        r.face[i]          = (GpuFace){.func  = chip_func(s->func),
                                       .fail  = chip_op(s->fail),
                                       .zfail = chip_op(s->zfail),
                                       .pass  = chip_op(s->pass),
                                       .read  = s->read & 255,
                                       .write = s->write & 255};
    }
    for (int i = 0; i < GL_COLORS; i++) {
        r.write[i]     = write_mask(gl, i);
        const GLView v = gl_view_color(gl, gl->draw_fb, i);
        if (v.f && v.f->base != GL_BASE_FLOAT)
            r.blend = 0;
    }
    gpu_put(gl->share->gpu, GPU_RASTER, &r, sizeof r, NULL, 0);
    gl->dirty_raster = false;
}

/**
 * Return how the coordinates outside of a texture are read.
 * @param wrap (u32)
 * @return (u8)
 */
static u8 chip_wrap(u32 wrap) {
    return wrap == GL_CLAMP_TO_EDGE ? 0 : wrap == GL_MIRRORED_REPEAT ? 3 : 2;
}

/**
 * Fill in how the chip is to read a texture.
 * @param gl (GL*)
 * @param u (const GLUnit*)
 * @param want (const GlslSampler*)
 * @return (GpuSampler)
 */
static GpuSampler chip_sampler(GL* gl, const GLUnit* u, const GlslSampler* want) {
    GpuSampler out      = {.base = (u8)(want->shape | want->shadow << 2), .top = want->gives};
    GLTexture* t        = u->t[want->shape];
    const GLSampling* s = !t ? NULL : u->s ? &u->s->s : &t->s;
    if (!t || gl_texture_complete(gl, t, s) == 1)
        return out;
    const i32 base     = t->immutable ? MIN(t->base, t->immutable_levels - 1) : t->base;
    const GLFormat* f  = t->level[0][base].f;
    const bool depth   = f->format == GL_DEPTH_COMPONENT || f->format == GL_DEPTH_STENCIL;
    const u8 gives     = f->base;
    const bool compare = s->mode == GL_COMPARE_REF_TO_TEXTURE;
    if (want->shadow ? !depth || !compare : gives != want->gives)
        return out;
    const bool mips    = s->min != GL_NEAREST && s->min != GL_LINEAR;
    const bool can_mix = f->flags & GLF_FILTER || f->base == GL_BASE_FLOAT;
    const bool smooth  = s->min == GL_LINEAR || s->min == GL_LINEAR_MIPMAP_NEAREST ||
                        s->min == GL_LINEAR_MIPMAP_LINEAR;
    const bool one = s->min == GL_NEAREST_MIPMAP_NEAREST || s->min == GL_LINEAR_MIPMAP_NEAREST;
    out            = (GpuSampler){.texture    = t->h.id,
                                  .min        = can_mix && smooth,
                                  .mag        = can_mix && s->mag == GL_LINEAR,
                                  .mip        = !mips ? 0
                                                : one ? 1
                                                      : 2,
                                  .compare    = want->shadow ? (u8)(1 + chip_func(s->func)) : 0,
                                  .base       = (u8)base,
                                  .top        = (u8)MAX(MIN(t->top, t->levels - 1), base),
                                  .anisotropy = (u8)CLAMP(s->anisotropy, 1, 16),
                                  .lod_min    = s->lod_min,
                                  .lod_max    = s->lod_max};
    for (int i = 0; i < 3; i++)
        out.wrap[i] = chip_wrap(s->wrap[i]);
    return out;
}

/**
 * Tell the child which textures the program reads.
 * @param gl (GL*)
 * @return (void)
 */
static void send_textures(GL* gl) {
    GpuTextures g      = {0};
    const GLProgram* p = gl->program;
    if (!gl->dirty_textures)
        return;
    for (int stage = 0; stage < 2; stage++)
        for (i32 i = 0; i < p->p->nsamplers[stage]; i++)
            g.s[stage][i] =
                chip_sampler(gl, &gl->unit[p->units[stage][i]], &p->p->samplers[stage][i]);
    gpu_put(gl->share->gpu, GPU_TEXTURES, &g, sizeof g, NULL, 0);
    gl->dirty_textures = false;
}

/**
 * Tell the child the buffers of uniform blocks; false, with an error, when one is too small.
 * @param gl (GL*)
 * @return (bool)
 */
static bool send_blocks(GL* gl) {
    GpuBlocks g        = {0};
    const GLProgram* p = gl->program;
    for (size_t i = 0; i < p->p->blocks.n; i++) {
        const GlslBlock* b = &p->p->blocks.p[i];
        const GLRange* r   = &gl->blocks[p->block_at[i]];
        const i64 size     = !r->buffer ? 0
                             : r->size  ? MIN(r->size, r->buffer->size - r->at)
                                        : r->buffer->size - r->at;
        if (size < b->size) {
            gl_error(gl, GL_INVALID_OPERATION, "a uniform block has no buffer, or one too small");
            return false;
        }
        for (int stage = 0; stage < 2; stage++)
            if (b->slot[stage] >= 0) {
                g.b[stage][b->slot[stage]].buffer = r->buffer->h.id;
                g.b[stage][b->slot[stage]].at     = (u64)r->at;
            }
    }
    if (p->p->blocks.n && gl->dirty_blocks)
        gpu_put(gl->share->gpu, GPU_BLOCKS, &g, sizeof g, NULL, 0);
    gl->dirty_blocks = false;
    return true;
}

/**
 * Return the format of an array as the shader wants to know it.
 * @param a (const GLArray*)
 * @param stride (i32)
 * @return (u32)
 */
static u32 fetch_format(const GLArray* a, i32 stride) {
    static const struct {
        u32 type;
        u8 fetch;
    } types[] = {{GL_BYTE, GLSL_FETCH_I8},
                 {GL_UNSIGNED_BYTE, GLSL_FETCH_U8},
                 {GL_SHORT, GLSL_FETCH_I16},
                 {GL_UNSIGNED_SHORT, GLSL_FETCH_U16},
                 {GL_INT, GLSL_FETCH_I32},
                 {GL_UNSIGNED_INT, GLSL_FETCH_U32},
                 {GL_FLOAT, GLSL_FETCH_F32},
                 {GL_HALF_FLOAT, GLSL_FETCH_F16},
                 {GL_INT_2_10_10_10_REV, GLSL_FETCH_I2101010},
                 {GL_UNSIGNED_INT_2_10_10_10_REV, GLSL_FETCH_U2101010}};

    u32 format = 0;
    for (size_t i = 0; i < ARRAY_LEN(types); i++)
        if (types[i].type == a->type)
            format = types[i].fetch;
    const i64 one = gl_type_bytes(a->type);
    return format | (u32)a->size << 8 | (a->normalized ? GLSL_FETCH_NORMALIZED : 0) |
           (a->offset % one || stride % one ? 0 : GLSL_FETCH_ALIGNED);
}

/**
 * Tell whether every array that is on has a buffer, also those that the program does not read.
 * @param gl (GL*)
 * @return (bool)
 */
static bool arrays_have_buffers(GL* gl) {
    for (int i = 0; i < GLSL_ATTRIBS; i++)
        if (gl->vertex_array->a[i].on && !gl->vertex_array->a[i].buffer) {
            gl_error(gl, GL_INVALID_OPERATION, "no buffer is bound to enabled attribute");
            return false;
        }
    return true;
}

/**
 * Check the attributes of the program against a draw, and tell the child where they are.
 * @param gl (GL*)
 * @param vertices (i64)
 * @param instances (i64)
 * @return (bool)
 */
static bool send_arrays(GL* gl, i64 vertices, i64 instances) {
    GpuArrays g        = {0};
    const GLProgram* p = gl->program;
    bool each_vertex = !p->p->attribs.n, divided = false;
    if (!arrays_have_buffers(gl))
        return false;
    for (size_t i = 0; i < p->p->attribs.n; i++)
        for (int c = 0; c < p->p->attribs.p[i].cols; c++) {
            const GlslAttrib* want = &p->p->attribs.p[i];
            const int at           = want->location + c;
            const GLArray* a       = &gl->vertex_array->a[at];
            if (!a->on) {
                if (gl->webgl2 && gl->value_base[at] != want->base) {
                    gl_error(gl, GL_INVALID_OPERATION, "an attribute has a value of another type");
                    return false;
                }
                memcpy(g.a[at].value, gl->value[at].u, 16);
                each_vertex = true;
                continue;
            }
            const bool sign = a->type == GL_BYTE || a->type == GL_SHORT || a->type == GL_INT;
            if (gl->webgl2 && (a->integer ? want->base != (sign ? GL_BASE_INT : GL_BASE_UINT)
                                          : want->base != GL_BASE_FLOAT)) {
                gl_error(gl, GL_INVALID_OPERATION, "an attribute has an array of another type");
                return false;
            }
            const bool packed =
                a->type == GL_INT_2_10_10_10_REV || a->type == GL_UNSIGNED_INT_2_10_10_10_REV;
            const i64 bytes  = gl_type_bytes(a->type) * (packed ? 1 : a->size);
            const i64 stride = a->stride ? a->stride : bytes;
            const i64 room   = a->buffer->size - a->offset - bytes;
            const i64 have   = room < 0 ? 0 : room / stride + 1;
            const i64 need   = a->divisor ? (instances + a->divisor - 1) / a->divisor : vertices;
            divided |= a->divisor != 0;
            each_vertex |= !a->divisor;
            if (need > have) {
                gl_error(gl, GL_INVALID_OPERATION, "attempt to access out of range vertices");
                return false;
            }
            if (!have)
                continue;
            g.format[at] = fetch_format(a, (i32)stride);
            g.buffer[at] = a->buffer->h.id;
            g.a[at]      = (GlslFetchAttrib){.offset  = (u32)a->offset,
                                             .stride  = (u32)stride,
                                             .divisor = a->divisor,
                                             .limit   = (u32)MIN(have - 1, UINT32_MAX)};
        }
    if (!gl->webgl2 && divided && !each_vertex) {
        gl_error(gl, GL_INVALID_OPERATION,
                 "at least one enabled attribute must have a divisor of 0");
        return false;
    }
    if (gl->dirty_arrays)
        gpu_put(gl->share->gpu, GPU_ARRAYS, &g, sizeof g, NULL, 0);
    gl->dirty_arrays = false;
    return true;
}

/**
 * Start the description of a clear of the target.
 * @param gl (GL*)
 * @return (GpuClear)
 */
static GpuClear clear_of(GL* gl) {
    GpuClear c = {.stencil_mask = gl->st[0].write & 255};
    i32 tw, th;
    gl_fbo_size(gl, gl->draw_fb, &tw, &th);
    gl_clip(gl, tw, th, c.scissor);
    return c;
}

/**
 * Ask for one colour to be cleared; an RGB texture gets the alpha that it has to have.
 * @param gl (GL*)
 * @param c (GpuClear*)
 * @param i (int)
 * @param v (const u32[4])
 * @return (void)
 */
static void clear_color(GL* gl, GpuClear* c, int i, const u32 v[4]) {
    const GLView t = gl_view_color(gl, gl->draw_fb, i);
    const f32 one  = 1;
    const u8 mask  = write_mask(gl, i);
    if (!t.f || !mask)
        return;
    memcpy(c->color[i], v, sizeof c->color[i]);
    c->base[i]  = t.f->base;
    c->write[i] = mask;
    if (t.f->look == GLL_RGB && mask == 7) {
        c->write[i] = 15;
        if (t.f->base == GL_BASE_FLOAT)
            memcpy(&c->color[i][3], &one, 4);
        else
            c->color[i][3] = 1;
    }
}

/**
 * Send a clear, and note that something was drawn.
 * @param gl (GL*)
 * @param c (GpuClear*)
 * @return (void)
 */
static void send_clear(GL* gl, GpuClear* c) {
    gl_send_target(gl);
    if (c->scissor[2] && c->scissor[3])
        gpu_put(gl->share->gpu, GPU_CLEAR, c, sizeof *c, NULL, 0);
    if (!gl->draw_fb)
        gl_touch(gl);
}

/**
 * Get ready to change the target.
 * @param gl (GL*)
 * @return (bool)
 */
static bool begin_drawing(GL* gl) {
    if (!gl_fbo_check(gl, gl->draw_fb))
        return false;
    gl_use(gl);
    if (!gl->draw_fb)
        gl_clear_fresh(gl);
    return true;
}

WEB_OP(WebGLRenderingContextBase, clear) {
    GL_BEGIN(JS_UNDEFINED);
    const u32 mask = U(0);
    if (mask & ~(u32)(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT)) {
        gl_error(gl, GL_INVALID_VALUE, "invalid mask");
        return JS_UNDEFINED;
    }
    if (!begin_drawing(gl) || gl->on_discard)
        return JS_UNDEFINED;
    GpuClear c = clear_of(gl);
    for (int i = 0; i < GL_COLORS; i++) {
        const GLView v = gl_view_color(gl, gl->draw_fb, i);
        u32 bits[4];
        if (!(mask & GL_COLOR_BUFFER_BIT) || !v.f || !drawn_into(gl, i))
            continue;
        if (v.f->base != GL_BASE_FLOAT) {
            gl_error(gl, GL_INVALID_OPERATION, "integers are cleared with clearBuffer");
            return JS_UNDEFINED;
        }
        memcpy(bits, gl->clear_color, sizeof bits);
        clear_color(gl, &c, i, bits);
    }
    c.depth      = mask & GL_DEPTH_BUFFER_BIT && gl->depth_mask && gl_view_depth(gl, gl->draw_fb).f;
    c.stencil    = mask & GL_STENCIL_BUFFER_BIT && gl_view_stencil(gl, gl->draw_fb).f;
    c.to_depth   = gl->clear_depth;
    c.to_stencil = (u32)gl->clear_stencil & 255;
    send_clear(gl, &c);
    return JS_UNDEFINED;
}

/**
 * Do clearBufferfv, clearBufferiv and clearBufferuiv.
 * @param w (WCall*)
 * @param base (u8)
 * @return (JSValue)
 */
static JSValue clear_buffer(WCall* w, u8 base) {
    GL_BEGIN(JS_UNDEFINED);
    const u32 what = U(0), n = what == GL_COLOR ? 4 : 1;
    const i32 i = I(1);
    u32 v[4];
    if (!(what == GL_COLOR || (what == GL_DEPTH && base == GL_BASE_FLOAT) ||
          (what == GL_STENCIL && base == GL_BASE_INT))) {
        gl_error(gl, GL_INVALID_ENUM, "invalid buffer");
        return JS_UNDEFINED;
    }
    const size_t have = gl_numbers(&w->a[2], NULL, 0, base);
    if (i < 0 || i >= (what == GL_COLOR ? GL_COLORS : 1) || w->a[3].ul > have ||
        have - w->a[3].ul < n) {
        gl_error(gl, GL_INVALID_VALUE, "index out of range, or not enough numbers");
        return JS_UNDEFINED;
    }
    u32* all = arena_array(&w->ar, u32, have);
    gl_numbers(&w->a[2], all, have, base);
    memcpy(v, all + w->a[3].ul, n * sizeof *v);
    if (!begin_drawing(gl) || gl->on_discard)
        return JS_UNDEFINED;
    GpuClear c = clear_of(gl);
    if (what == GL_COLOR) {
        const GLView t = gl_view_color(gl, gl->draw_fb, i);
        if (t.f && drawn_into(gl, i) && t.f->base != base) {
            gl_error(gl, GL_INVALID_OPERATION, "the buffer has another type");
            return JS_UNDEFINED;
        }
        clear_color(gl, &c, i, v);
    } else if (what == GL_DEPTH) {
        f32 f;
        memcpy(&f, v, 4);
        c.depth    = gl->depth_mask && gl_view_depth(gl, gl->draw_fb).f;
        c.to_depth = isnan(f) ? 0 : CLAMP(f, 0, 1);
    } else {
        c.stencil    = gl_view_stencil(gl, gl->draw_fb).f != NULL;
        c.to_stencil = v[0] & 255;
    }
    send_clear(gl, &c);
    return JS_UNDEFINED;
}

WEB_OP(WebGL2RenderingContextBase, clearBufferfv) { return clear_buffer(w, GL_BASE_FLOAT); }

WEB_OP(WebGL2RenderingContextBase, clearBufferiv) { return clear_buffer(w, GL_BASE_INT); }

WEB_OP(WebGL2RenderingContextBase, clearBufferuiv) { return clear_buffer(w, GL_BASE_UINT); }

WEB_OP(WebGL2RenderingContextBase, clearBufferfi) {
    GL_BEGIN(JS_UNDEFINED);
    if (U(0) != GL_DEPTH_STENCIL) {
        gl_error(gl, GL_INVALID_ENUM, "invalid buffer");
        return JS_UNDEFINED;
    }
    if (I(1)) {
        gl_error(gl, GL_INVALID_VALUE, "index out of range");
        return JS_UNDEFINED;
    }
    if (!begin_drawing(gl) || gl->on_discard)
        return JS_UNDEFINED;
    GpuClear c   = clear_of(gl);
    const f64 d  = w->a[2].d;
    c.depth      = gl->depth_mask && gl_view_depth(gl, gl->draw_fb).f;
    c.stencil    = gl_view_stencil(gl, gl->draw_fb).f != NULL;
    c.to_depth   = isnan(d) ? 0 : (f32)CLAMP(d, 0, 1);
    c.to_stencil = (u32)I(3) & 255;
    send_clear(gl, &c);
    return JS_UNDEFINED;
}

typedef struct Draw {
    u32 mode, type;
    i64 first, count, instances;
    u32 number;
} Draw;

/**
 * Tell whether a mode is one, and what the chip calls it.
 * @param gl (GL*)
 * @param mode (u32)
 * @param out (u32*)
 * @return (bool)
 */
static bool primitive(GL* gl, u32 mode, u32* out) {
    static const u8 kinds[] = {PRIMITIVE_POINTS,   PRIMITIVE_LINES,     PRIMITIVE_STRIP,
                               PRIMITIVE_STRIP,    PRIMITIVE_TRIANGLES, PRIMITIVE_TSTRIP,
                               PRIMITIVE_TRIANGLES};
    if (mode >= ARRAY_LEN(kinds)) {
        gl_error(gl, GL_INVALID_ENUM, "invalid mode");
        return false;
    }
    *out = kinds[mode];
    return true;
}

/**
 * Tell whether every texture that is read has the kind of numbers that its sampler gives.
 * @param gl (GL*)
 * @return (bool)
 */
static bool samplers_fit(GL* gl) {
    const GLProgram* p = gl->program;
    for (int stage = 0; stage < 2; stage++)
        for (i32 i = 0; i < p->p->nsamplers[stage]; i++) {
            const GlslSampler* want = &p->p->samplers[stage][i];
            const GLUnit* u         = &gl->unit[p->units[stage][i]];
            GLTexture* t            = u->t[want->shape];
            const GLSampling* s     = !t ? NULL : u->s ? &u->s->s : &t->s;
            if (!t || gl_texture_complete(gl, t, s) == 1)
                continue;
            const GLFormat* f  = t->holds;
            const bool compare = f->bits[4] && s->mode == GL_COMPARE_REF_TO_TEXTURE;
            if (compare == want->shadow && (compare || f->base == want->gives))
                continue;
            gl_error(gl, GL_INVALID_OPERATION,
                     "a texture has not the format that its sampler needs");
            return false;
        }
    return true;
}

/**
 * Tell whether a buffer that transform feedback may write is read by a draw, also while it does
 * not write.
 * @param gl (const GL*)
 * @return (bool)
 */
static bool reads_feedback(const GL* gl) {
    const GLProgram* p = gl->program;
    for (int i = 0; i < GLSL_FEEDBACKS; i++) {
        const GLBuffer* b = gl->feedback->b[i].buffer;
        for (int k = 0; b && k < GLSL_ATTRIBS; k++)
            if (gl->vertex_array->a[k].on && gl->vertex_array->a[k].buffer == b)
                return true;
        for (size_t k = 0; b && k < p->p->blocks.n; k++)
            if (gl->blocks[p->block_at[k]].buffer == b)
                return true;
    }
    return false;
}

/**
 * Tell whether the stencils of both sides are the same as far as WebGL wants them to be.
 * @param gl (const GL*)
 * @return (bool)
 */
static bool same_stencils(const GL* gl) {
    const GLStencil *a = &gl->st[0], *b = &gl->st[1];
    return (a->read & 255) == (b->read & 255) && (a->write & 255) == (b->write & 255) &&
           CLAMP(a->ref, 0, 255) == CLAMP(b->ref, 0, 255);
}

/**
 * Check the program and all it reads and writes.
 * @param gl (GL*)
 * @return (bool)
 */
static bool check_draw(GL* gl) {
    const GLProgram* p = gl->program;
    if (!p || !p->linked) {
        gl_error(gl, GL_INVALID_OPERATION, "no valid shader program in use");
        return false;
    }
    if (!gl_fbo_check(gl, gl->draw_fb))
        return false;
    if (gl_fbo_reads_itself(gl)) {
        gl_error(gl, GL_INVALID_OPERATION,
                 "Source and destination textures of the draw are the "
                 "same");
        return false;
    }
    for (int i = 0; i < GL_COLORS && !gl->on_discard; i++) {
        const GLView v = gl_view_color(gl, gl->draw_fb, i);
        if (v.f && drawn_into(gl, i) && write_mask(gl, i) && p->p->out_base[i] != v.f->base) {
            gl_error(gl, GL_INVALID_OPERATION,
                     p->p->out_base[i] ? "the shader writes another type than a buffer has"
                                       : "the shader does not write to an active draw buffer");
            return false;
        }
    }
    if (gl->on_stencil && gl_view_stencil(gl, gl->draw_fb).f && !same_stencils(gl)) {
        gl_error(gl, GL_INVALID_OPERATION, "front and back stencils settings do not match");
        return false;
    }
    if (gl->webgl2 && !samplers_fit(gl))
        return false;
    if (reads_feedback(gl)) {
        gl_error(gl, GL_INVALID_OPERATION, "a buffer of transform feedback is read");
        return false;
    }
    for (int s = 0; s < 2; s++)
        for (i32 i = 0; i < p->p->nsamplers[s]; i++)
            for (int t = 0; t < 2; t++)
                for (i32 k = 0; k < p->p->nsamplers[t]; k++)
                    if (p->units[s][i] == p->units[t][k] &&
                        memcmp(&p->p->samplers[s][i], &p->p->samplers[t][k], sizeof(GlslSampler))) {
                        gl_error(gl, GL_INVALID_OPERATION,
                                 "Two textures of different types use the same sampler location");
                        return false;
                    }
    return true;
}

/**
 * Return the number of vertices that n corners of a mode need when written out as triangles or
 * lines.
 * @param mode (u32)
 * @param n (size_t)
 * @return (size_t)
 */
static size_t written_out(u32 mode, size_t n) {
    return mode == GL_TRIANGLE_FAN ? (n < 3 ? 0 : (n - 2) * 3) : n < 2 ? 0 : n + 1;
}

/**
 * Write fans and loops, which the chip does not know, as triangles and strips of lines.
 * @param mode (u32)
 * @param v (const u32*)
 * @param first (u32)
 * @param n (size_t)
 * @param out_n (size_t*)
 * @return (u32*)
 */
static u32* write_out(u32 mode, const u32* v, u32 first, size_t n, size_t* out_n) {
    const size_t need = written_out(mode, n);
    u32* out          = xcalloc(need + 1, sizeof *out);
    size_t k          = 0;
#define AT(i) (v ? v[i] : first + (u32)(i))
    if (mode == GL_TRIANGLE_FAN)
        for (size_t i = 2; i < n; i++) {
            out[k++] = AT(0);
            out[k++] = AT(i - 1);
            out[k++] = AT(i);
        }
    else if (need)
        for (size_t i = 0; i <= n; i++)
            out[k++] = AT(i % n);
#undef AT
    *out_n = k;
    return out;
}

/**
 * Return indices of a draw as numbers of four bytes.
 * @param b (const GLBuffer*)
 * @param d (const Draw*)
 * @param restart (bool)
 * @return (u32*)
 */
static u32* wide_indices(const GLBuffer* b, const Draw* d, bool restart) {
    u32* v         = xcalloc((size_t)d->count + 1, sizeof *v);
    const u8* from = b->shadow + d->first;
    for (i64 i = 0; i < d->count; i++) {
        u16 h;
        if (d->type == GL_UNSIGNED_BYTE) {
            v[i] = from[i] == 0xFF && restart ? UINT32_MAX : from[i];
        } else if (d->type == GL_UNSIGNED_SHORT) {
            memcpy(&h, from + i * 2, 2);
            v[i] = h == 0xFFFF && restart ? UINT32_MAX : h;
        } else {
            memcpy(&v[i], from + i * 4, 4);
        }
    }
    return v;
}

/**
 * Write loops and fans with restarts, and lists with them: each run by itself.
 * @param mode (u32)
 * @param v (u32*)
 * @param n (size_t)
 * @param out_n (size_t*)
 * @return (u32*)
 */
static u32* split_runs(u32 mode, u32* v, size_t n, size_t* out_n) {
    VEC(u32) all = {0};
    for (size_t from = 0, i = 0; i <= n; i++) {
        if (i < n && v[i] != UINT32_MAX)
            continue;
        size_t k;
        if (mode == GL_TRIANGLE_FAN || mode == GL_LINE_LOOP) {
            u32* run = write_out(mode, v + from, 0, i - from, &k);
            for (size_t j = 0; j < k; j++)
                vec_push(&all, run[j]);
            free(run);
            if (mode == GL_LINE_LOOP && k)
                vec_push(&all, UINT32_MAX);
        } else {
            const size_t each = mode == GL_TRIANGLES ? 3 : mode == GL_LINES ? 2 : 1;
            for (size_t j = from; j < from + (i - from) / each * each; j++)
                vec_push(&all, v[j]);
        }
        from = i + 1;
    }
    free(v);
    *out_n = all.n;
    return all.p ? all.p : xcalloc(1, 4);
}

/**
 * Send a draw whose indices this side writes. Takes v.
 * @param gl (GL*)
 * @param g (GpuDraw*)
 * @param v (u32*)
 * @param n (size_t)
 * @return (void)
 */
static void send_written(GL* gl, GpuDraw* g, u32* v, size_t n) {
    g->first       = 0;
    g->count       = (u32)n;
    g->index_bytes = 4;
    if (n)
        gpu_put(gl->share->gpu, GPU_DRAW, g, sizeof *g, v, n * 4);
    free(v);
}

/**
 * Send a draw with indices.
 * @param gl (GL*)
 * @param g (GpuDraw*)
 * @param d (const Draw*)
 * @param r (const GLIndexRange*)
 * @return (void)
 */
static void send_indexed(GL* gl, GpuDraw* g, const Draw* d, const GLIndexRange* r) {
    const GLBuffer* b   = gl->vertex_array->indices;
    const bool strips   = d->mode == GL_LINE_STRIP || d->mode == GL_TRIANGLE_STRIP;
    const bool odd_mode = d->mode == GL_TRIANGLE_FAN || d->mode == GL_LINE_LOOP;
    const bool restart  = r->restarts && gl->webgl2;

    const bool plain = d->type != GL_UNSIGNED_BYTE && !odd_mode &&
                       d->first % gl_type_bytes(d->type) == 0 &&
                       (!r->restarts || (strips && gl->webgl2));
    if (plain) {
        g->index_buffer = b->h.id;
        g->index_bytes  = d->type == GL_UNSIGNED_SHORT ? 2 : 4;
        g->index_at     = (u64)d->first;
        gpu_put(gl->share->gpu, GPU_DRAW, g, sizeof *g, NULL, 0);
        return;
    }
    size_t n = (size_t)d->count;
    u32* v   = wide_indices(b, d, restart);
    if (restart && !strips) {
        v = split_runs(d->mode, v, n, &n);
    } else if (odd_mode) {
        u32* out = write_out(d->mode, v, 0, n, &n);
        free(v);
        v = out;
    }
    send_written(gl, g, v, n);
}

/**
 * Add where transform feedback goes; false, with an error, when there is no room.
 * @param gl (GL*)
 * @param g (GpuDraw*)
 * @param d (const Draw*)
 * @return (bool)
 */
static bool capture(GL* gl, GpuDraw* g, const Draw* d) {
    GLFeedback* f = gl->feedback;
    if (!f->active || f->paused)
        return true;
    const GlslProgram* p = gl->program->p;
    const i64 vertices   = d->count * d->instances;
    if (d->type || d->mode != f->mode || f->program != gl->program || !p->feedback.n) {
        gl_error(gl, GL_INVALID_OPERATION, "this draw cannot be captured");
        return false;
    }
    i32 total = 0;
    for (size_t i = 0; i < p->feedback.n; i++)
        total += p->feedback.p[i].words;
    for (size_t i = 0; i < (p->interleaved ? 1 : p->feedback.n); i++) {
        const GLRange* r = &f->b[i];
        const i64 each   = 4 * (i64)(p->interleaved ? total : p->feedback.p[i].words);
        const i64 room   = !r->buffer ? 0
                           : r->size  ? MIN(r->size, r->buffer->size - r->at)
                                      : r->buffer->size - r->at;
        if (!r->buffer || vertices > room / each - f->written) {
            gl_error(gl, GL_INVALID_OPERATION, "the buffers of transform feedback are too small");
            return false;
        }
        if (!gl_buffer_apart(gl, r->buffer))
            return false;
        g->capture[i]    = r->buffer->h.id;
        g->capture_at[i] = (u64)(r->at + f->written * each);
    }
    g->captures = true;
    f->written += vertices;
    if (gl->queries[1])
        gl->queries[1]->result += (u32)(vertices / (f->mode == GL_POINTS  ? 1
                                                    : f->mode == GL_LINES ? 2
                                                                          : 3));
    return true;
}

/**
 * Check the numbers that a draw came with.
 * @param gl (GL*)
 * @param d (const Draw*)
 * @return (bool)
 */
static bool check_numbers(GL* gl, const Draw* d) {
    if (d->first < 0 || d->count < 0 || d->instances < 0) {
        gl_error(gl, GL_INVALID_VALUE, "negative count");
        return false;
    }
    if (d->type && d->type != GL_UNSIGNED_BYTE && d->type != GL_UNSIGNED_SHORT &&
        !(d->type == GL_UNSIGNED_INT && (gl->webgl2 || gl_has(gl, GLX_UINT_INDEX)))) {
        gl_error(gl, GL_INVALID_ENUM, "invalid type of indices");
        return false;
    }
    if (d->count > WRITTEN_MAX &&
        (d->mode == GL_TRIANGLE_FAN || d->mode == GL_LINE_LOOP || d->type == GL_UNSIGNED_BYTE)) {
        gl_error(gl, GL_OUT_OF_MEMORY, "too many vertices");
        return false;
    }
    return true;
}

/**
 * Check where the indices of a draw are; one without any is fine.
 * @param gl (GL*)
 * @param d (const Draw*)
 * @return (bool)
 */
static bool check_indices(GL* gl, const Draw* d) {
    if (d->type && d->first % gl_type_bytes(d->type)) {
        gl_error(gl, GL_INVALID_OPERATION, "the offset does not fit the type");
        return false;
    }
    if (d->type && !gl->vertex_array->indices) {
        gl_error(gl, GL_INVALID_OPERATION, "no indices");
        return false;
    }
    if (gl->feedback->active && !gl->feedback->paused && d->type) {
        gl_error(gl, GL_INVALID_OPERATION, "indices cannot be captured");
        return false;
    }
    return true;
}

/**
 * Tell whether a draw can be seen at all.
 * @param gl (GL*)
 * @param mode (u32)
 * @return (bool)
 */
static bool shows(GL* gl, u32 mode) {
    i32 tw, th;
    u32 clip[4];
    gl_fbo_size(gl, gl->draw_fb, &tw, &th);
    gl_clip(gl, tw, th, clip);
    const bool culled = gl->on_cull && gl->cull == GL_FRONT_AND_BACK && mode >= GL_TRIANGLES;
    return clip[2] && clip[3] && gl->viewport[2] && gl->viewport[3] && !culled;
}

/**
 * Send a draw whose state the child has.
 * @param gl (GL*)
 * @param g (GpuDraw*)
 * @param d (const Draw*)
 * @param r (const GLIndexRange*)
 * @return (void)
 */
static void send_draw(GL* gl, GpuDraw* g, const Draw* d, const GLIndexRange* r) {
    if (d->type) {
        send_indexed(gl, g, d, r);
    } else if (d->mode == GL_TRIANGLE_FAN || d->mode == GL_LINE_LOOP) {
        size_t n;
        u32* v = write_out(d->mode, NULL, (u32)d->first, (size_t)d->count, &n);
        send_written(gl, g, v, n);
    } else {
        gpu_put(gl->share->gpu, GPU_DRAW, g, sizeof *g, NULL, 0);
    }
}

/**
 * Return how many vertices the arrays need to have for a draw.
 * @param gl (const GL*)
 * @param d (const Draw*)
 * @param r (const GLIndexRange*)
 * @return (i64)
 */
static i64 vertices_of(const GL* gl, const Draw* d, const GLIndexRange* r) {
    if (!d->count || !d->instances)
        return 0;
    if (!d->type)
        return d->first + d->count;
    if (!r->restarts || gl->webgl2)
        return (i64)r->most + 1;
    return d->type == GL_UNSIGNED_BYTE ? 0x100 : d->type == GL_UNSIGNED_SHORT ? 0x10000 : 1ll << 32;
}

/**
 * Draw. When nothing can be seen that is no error.
 * @param gl (GL*)
 * @param d (const Draw*)
 * @return (bool) false: it was refused, for a reason that holds for the draws after it as well
 */
static bool draw(GL* gl, const Draw* d) {
    GLIndexRange r = {0};
    GpuDraw g      = {.first     = (u32)d->first,
                      .count     = (u32)d->count,
                      .instances = (u32)d->instances,
                      .number    = d->number};
    if (!primitive(gl, d->mode, &g.primitive))
        return false;
    if (!check_numbers(gl, d) || !check_draw(gl) || !check_indices(gl, d))
        return false;
    if (d->type && d->count &&
        !gl_index_range(gl, gl->vertex_array->indices, d->type, d->first, (i32)d->count, &r))
        return false;
    gl_use(gl);
    const i64 vertices = vertices_of(gl, d, &r);
    if (vertices > UINT32_MAX || !send_arrays(gl, vertices, d->count ? d->instances : 0) ||
        !send_blocks(gl) || !capture(gl, &g, d))
        return false;
    if (!d->count || !d->instances)
        return true;
    if (!gl->draw_fb)
        gl_clear_fresh(gl);
    gl_send_target(gl);
    gl_send_raster(gl);
    send_textures(gl);
    gl_program_send(gl, gl->program);
    g.program = gl->program->h.id;
    g.query   = gl->queries[0] ? gl->queries[0]->h.id : 0;
    if (!g.captures && !shows(gl, d->mode))
        return true;
    send_draw(gl, &g, d, &r);
    if (!gl->draw_fb)
        gl_touch(gl);
    if (gpu_lost(gl->share->gpu))
        gl_check_lost();
    return !gl->lost;
}

/**
 * Draw without indices, for extensions.
 * @param gl (GL*)
 * @param mode (u32)
 * @param first (i32)
 * @param count (i32)
 * @param instances (i32)
 * @return (void)
 */
void gl_draw_arrays(GL* gl, u32 mode, i32 first, i32 count, i32 instances) {
    draw(gl, &(Draw){.mode = mode, .first = first, .count = count, .instances = instances});
}

/**
 * Draw with indices, for extensions.
 * @param gl (GL*)
 * @param mode (u32)
 * @param count (i32)
 * @param type (u32)
 * @param at (i64)
 * @param instances (i32)
 * @return (void)
 */
void gl_draw_elements(GL* gl, u32 mode, i32 count, u32 type, i64 at, i32 instances) {
    draw(gl, &(Draw){.mode      = mode,
                     .type      = type ? type : UINT32_MAX,
                     .first     = at,
                     .count     = count,
                     .instances = instances});
}

/**
 * Return the length of a list of numbers.
 * @param v (const WVal*)
 * @return (size_t)
 */
static size_t list_length(const WVal* v) { return gl_numbers(v, NULL, 0, GL_BASE_INT); }

/**
 * Return a number of a list that is long enough.
 * @param v (const WVal*)
 * @param at (size_t)
 * @return (i32)
 */
static i32 list_number(const WVal* v, size_t at) {
    u8* p;
    size_t n;
    i32 out = 0;
    if (v->kind == WT_SEQ)
        return v->seq.v[at].i;
    if (js_buffer_bytes(v->v, &p, &n, NULL, NULL) && at < n / 4)
        memcpy(&out, p + at * 4, 4);
    return out;
}

/**
 * Return one of several draws.
 * @param m (const GLMulti*)
 * @param i (i32)
 * @return (Draw)
 */
static Draw one_of(const GLMulti* m, i32 i) {
    const size_t k = (size_t)i;
    return (Draw){.mode      = m->mode,
                  .type      = m->type,
                  .first     = list_number(m->list[0], m->from[0] + k),
                  .count     = list_number(m->list[1], m->from[1] + k),
                  .instances = m->list[2] ? list_number(m->list[2], m->from[2] + k) : 1,
                  .number    = (u32)i};
}

/**
 * Do several draws. None is done when the numbers of one cannot be right.
 * @param gl (GL*)
 * @param m (const GLMulti*)
 * @return (void)
 */
void gl_draw_multi(GL* gl, const GLMulti* m) {
    if (m->n < 0) {
        gl_error(gl, GL_INVALID_VALUE, "negative count");
        return;
    }
    if (m->n > MULTI_MAX) {
        gl_error(gl, GL_OUT_OF_MEMORY, "too many draws in one call");
        return;
    }
    for (int i = 0; i < 3 && m->list[i]; i++) {
        const size_t n = list_length(m->list[i]);
        if (m->from[i] > n || (size_t)m->n > n - m->from[i]) {
            gl_error(gl, GL_INVALID_OPERATION, "a list is too short");
            return;
        }
    }
    i64 corners = 0;
    for (i32 i = 0; i < m->n; i++) {
        const Draw d = one_of(m, i);
        if (!check_numbers(gl, &d))
            return;
        corners += d.type || d.mode == GL_TRIANGLE_FAN || d.mode == GL_LINE_LOOP ? d.count : 0;
    }
    if (corners > CORNERS_MAX) {
        gl_error(gl, GL_OUT_OF_MEMORY, "too many vertices in one call");
        return;
    }
    for (i32 i = 0; i < m->n; i++) {
        const Draw d = one_of(m, i);
        if (!draw(gl, &d))
            return;
    }
}

WEB_OP(WebGLRenderingContextBase, drawArrays) {
    GL_BEGIN(JS_UNDEFINED);
    gl_draw_arrays(gl, U(0), I(1), I(2), 1);
    return JS_UNDEFINED;
}

WEB_OP(WebGLRenderingContextBase, drawElements) {
    GL_BEGIN(JS_UNDEFINED);
    gl_draw_elements(gl, U(0), I(1), U(2), L(3), 1);
    return JS_UNDEFINED;
}

WEB_OP(WebGL2RenderingContextBase, drawArraysInstanced) {
    GL_BEGIN(JS_UNDEFINED);
    gl_draw_arrays(gl, U(0), I(1), I(2), I(3));
    return JS_UNDEFINED;
}

WEB_OP(WebGL2RenderingContextBase, drawElementsInstanced) {
    GL_BEGIN(JS_UNDEFINED);
    gl_draw_elements(gl, U(0), I(1), U(2), L(3), I(4));
    return JS_UNDEFINED;
}

WEB_OP(WebGL2RenderingContextBase, drawRangeElements) {
    GL_BEGIN(JS_UNDEFINED);
    if (U(2) < U(1))
        gl_error(gl, GL_INVALID_VALUE, "end is before start");
    else
        gl_draw_elements(gl, U(0), I(3), U(4), L(5), 1);
    return JS_UNDEFINED;
}
