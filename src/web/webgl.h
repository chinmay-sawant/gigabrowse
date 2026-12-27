#ifndef WEB_WEBGL_H
#define WEB_WEBGL_H
#include "canvas.h"
#include "gpu.h"
#include "webgl_enum.h"

typedef struct GL GL;

typedef struct GLShare {
    int refs;
    Gpu* gpu;
    Web* w;
    GL* current;
    u64 bytes;
    bool asked;
    bool behind;
    u8 overlaps;
    bool counted;
} GLShare;

typedef struct GLObject {
    WebObj o;
    GLShare* share;
    u32 context;
    u32 id;
    u64 bytes;
    int uses;
    bool deleted;
    bool bound;
} GLObject;

#define GL_SPAN_MAX 0x1p52

enum { GL_LEVELS = 15, GL_SIDE_MAX = 8192, GL_SIDE_3D_MAX = 2048, GL_UNITS = GLSL_SAMPLERS * 2 };

typedef struct GLIndexRange {
    u32 type;
    i64 at;
    i32 count;
    u32 most;
    bool restarts;
} GLIndexRange;

typedef struct GLBuffer {
    GLObject h;
    i64 size;
    u32 usage;
    u8 holds;
    u8* shadow;
    GLIndexRange ranges[8];
    u32 nranges;
    bool captures;
} GLBuffer;

typedef struct GLFormat {
    u32 internal;
    u32 format, type;
    u32 also[2];
    u16 mtl;
    u8 base;
    u8 bytes;
    u8 flags;
    u8 look;
    u8 bits[6];
} GLFormat;

enum {
    GLF_RENDER     = 1,
    GLF_FILTER     = 2,
    GLF_COMPRESSED = 4,
    GLF_SRGB       = 8,
    GLF_FLOAT      = 16,
    GLF_WEBGL2     = 32
};

enum { GLL_RGBA, GLL_RGB, GLL_LUMINANCE, GLL_LUMINANCE_ALPHA, GLL_ALPHA };

typedef struct GLLevel {
    i32 w, h, d;
    const GLFormat* f;
} GLLevel;

typedef struct GLSampling {
    u32 min, mag, wrap[3], mode, func;
    f32 lod_min, lod_max, anisotropy;
} GLSampling;

typedef struct GLTexture {
    GLObject h;
    u32 target;
    u8 shape;
    GLLevel level[6][GL_LEVELS];
    i32 storage[3];
    u8 levels;
    const GLFormat* holds;
    bool immutable;
    i32 immutable_levels, base, top;
    GLSampling s;
    u32 stencil_mode;
} GLTexture;

typedef struct GLRenderbuffer {
    GLObject h;
    i32 w, hh, samples;
    const GLFormat* f;
} GLRenderbuffer;

typedef struct GLAttachment {
    GLTexture* t;
    GLRenderbuffer* r;
    i32 level, layer;
    u32 textarget;
} GLAttachment;

enum { GL_COLORS = GPU_TARGETS };

typedef struct GLFramebuffer {
    GLObject h;
    GLAttachment color[GL_COLORS], depth, stencil, both;
    u32 draw[GL_COLORS], read;
} GLFramebuffer;

typedef struct GLShader {
    GLObject h;
    u32 type;
    Str source, log;
    GlslShader* s;
    bool compiled;
} GLShader;

typedef struct GLProgram {
    GLObject h;
    GLShader* shader[2];
    VEC(GlslBind) binds;
    VEC(Str) feedback;
    bool interleaved, linked, validated;
    u32 links;
    GlslProgram* p;
    Str log;
    u8* mem[2];
    i32 units[2][GLSL_SAMPLERS];
    u32 block_at[GLSL_BLOCKS * 2];
    bool changed;
} GLProgram;

typedef struct GLLocation {
    WebObj o;
    GLProgram* program;
    u32 links;
    i32 index, element;
} GLLocation;

typedef struct GLArray {
    GLBuffer* buffer;
    i32 size, stride;
    i64 offset;
    u32 type, divisor;
    bool on, normalized, integer;
} GLArray;

typedef struct GLVertexArray {
    GLObject h;
    GLArray a[GLSL_ATTRIBS];
    GLBuffer* indices;
} GLVertexArray;

typedef struct GLRange {
    GLBuffer* buffer;
    i64 at, size;
} GLRange;

typedef struct GLQuery {
    GLObject h;
    u32 target;
    bool active, known, asked;
    u32 result;
} GLQuery;

typedef struct GLSamplerObject {
    GLObject h;
    GLSampling s;
} GLSamplerObject;

typedef struct GLSync {
    GLObject h;
    bool done;
} GLSync;

typedef struct GLFeedback {
    GLObject h;
    GLRange b[GLSL_FEEDBACKS];
    bool active, paused;
    u32 mode;
    i64 written;
    GLProgram* program;
} GLFeedback;

typedef struct GLUnit {
    GLTexture* t[GLSL_SHAPES];
    GLSamplerObject* s;
} GLUnit;

typedef struct GLStencil {
    u32 func, read, write, fail, zfail, pass;
    i32 ref;
} GLStencil;

typedef struct GLUnpack {
    i32 alignment, row_length, image_height, skip_pixels, skip_rows, skip_images;
    bool flip, premultiply;
    u32 colorspace;
} GLUnpack;

enum {
    GLX_INSTANCED,
    GLX_BLEND_MINMAX,
    GLX_COLOR_FLOAT,
    GLX_COLOR_HALF,
    GLX_FLOAT_BLEND,
    GLX_FRAG_DEPTH,
    GLX_SRGB,
    GLX_TEXTURE_LOD,
    GLX_ANISOTROPIC,
    GLX_BPTC,
    GLX_RGTC,
    GLX_UINT_INDEX,
    GLX_DERIVATIVES,
    GLX_TEXTURE_FLOAT,
    GLX_FLOAT_LINEAR,
    GLX_TEXTURE_HALF,
    GLX_HALF_LINEAR,
    GLX_VERTEX_ARRAY,
    GLX_COLOR_FLOAT_1,
    GLX_S3TC,
    GLX_S3TC_SRGB,
    GLX_RENDERER,
    GLX_DEPTH_TEXTURE,
    GLX_DRAW_BUFFERS,
    GLX_LOSE,
    GLX_MULTI_DRAW,
    GLX_ETC,
    GLX_ASTC,
    GLX_COUNT
};

struct GL {
    CanvasCtx c;
    GLShare* share;
    GL *next, **prev;
    u32 number;
    bool webgl2, lost, lost_by_script, restorable, restoring;
    bool alpha, depth, stencil, antialias, premultiplied, preserve;
    u8 power;
    u32 errors;
    int told;
    bool has[GLX_COUNT];
    JSValue ext[GLX_COUNT];
    u32 fb_color, fb_samples, fb_depth;
    int samples;
    bool drawn;
    bool showing;
    u64 room;
    int shown_w, shown_h;
    bool resolved;
    bool fresh;
    u64 fb_bytes;
    u32 fb_draw, fb_read;
    bool on_blend, on_cull, on_depth, on_dither, on_offset, on_alpha_coverage, on_coverage,
        on_scissor, on_stencil, on_discard;
    f32 clear_color[4], clear_depth, blend_color[4], range[2], offset[2], line_width;
    i32 clear_stencil;
    bool color_mask[4], depth_mask;
    u32 blend_op[2], blend_f[4];
    u32 depth_func, cull, front;
    GLStencil st[2];
    i32 viewport[4], scissor[4];
    f32 coverage;
    bool coverage_invert;
    GLUnpack unpack;
    GLUnpack pack;
    u32 hint_mipmap, hint_derivative;
    GLUnit unit[GL_UNITS];
    u32 active;
    GLBuffer *b_array, *b_copy_read, *b_copy_write, *b_pack, *b_unpack, *b_uniform, *b_feedback;
    GLRange blocks[GLSL_BLOCKS * 2];
    GLRenderbuffer* renderbuffer;
    GLFramebuffer *draw_fb, *read_fb;
    GLProgram* program;
    GLVertexArray *vertex_array, *own_array;
    GLFeedback *feedback, *own_feedback;
    GLQuery* queries[2];

    union {
        f32 f[4];
        u32 u[4];
    } value[GLSL_ATTRIBS];

    u8 value_base[GLSL_ATTRIBS];
    bool dirty_raster, dirty_textures, dirty_blocks, dirty_arrays, dirty_target;
    GLProgram* sent_program;
};

void gl_error(GL* gl, u32 code, const char* fmt, ...) PRINTF_LIKE(3, 4);
void gl_dirty(GL* gl);
void gl_use(GL* gl);
void gl_touch(GL* gl);
void* gl_object_new(GL* gl, WebIfaceId id, size_t size);
bool gl_owns(GL* gl, const void* object);
bool gl_usable(GL* gl, const void* object);
void gl_free_id(GLObject* o);
void gl_charge(GLObject* o, u64 bytes);
bool gl_affordable(GL* gl, u64 bytes);
void gl_release(GLObject* o);
void gl_trace(JSTracer* t, const void* object);
void gl_object_finalize(JSRuntime* rt, void* p);
bool gl_has(const GL* gl, int ext);
void gl_lose(GL* gl, bool by_script);
void gl_restore_soon(GL* gl);
void gl_drawing_buffer(GL* gl, int w, int h);
void gl_resolve(GL* gl);
void gl_clear_fresh(GL* gl);
void gl_reset(GL* gl);
void gl_check_lost(void);
const u8* gl_wait(GL* gl, size_t room);
JSValue gl_extension(GL* gl, Str name);
JSValue gl_extension_names(GL* gl);
void gl_ext_trace(JSTracer* t, GL* gl);
bool gl_ext_format(const GL* gl, u32 internal);
const GLFormat* gl_format_of(const GL* gl, u32 internal, u32 format, u32 type, u32* error);
const GLFormat* gl_format_sized(const GL* gl, u32 internal);
const GLFormat* gl_format_compressed(const GL* gl, u32 internal);
int gl_pixel_bytes(u32 format, u32 type);
int gl_type_bytes(u32 type);
void gl_unpack_row(const GLFormat* f, u32 format, u32 type, const u8* from, u8* to, i32 n,
                   bool premultiply);
bool gl_pack_row(const GLFormat* f, u32 format, u32 type, const u8* from, u8* to, i32 n);
bool gl_pack_picture_row(u32 format, u32 type, const u8* from, u8* to, i32 n);
extern const GLFormat gl_format_drawing, gl_format_drawing_rgb, gl_format_drawing_depth;
GLTexture* gl_bound_texture(GL* gl, u32 target, int* face);
int gl_texture_complete(GL* gl, GLTexture* t, const GLSampling* s);
bool gl_levels_whole(const GLTexture* t, i32 level);
const GLLevel* gl_level(const GLTexture* t, i32 level, i32 layer);
bool gl_level_stored(const GLTexture* t, i32 level, i32 layer);
void gl_sampling_reset(GLSampling* s);
bool gl_sampling_set(GL* gl, GLSampling* s, u32 name, f32 f, i32 i, bool texture);
JSValue gl_sampling_get(GL* gl, const GLSampling* s, u32 name);

typedef struct GLView {
    u32 id, level, z;
    i32 w, h, samples;
    const GLFormat* f;
    GLTexture* t;
} GLView;

u32 gl_fbo_status(GL* gl, GLFramebuffer* fb);
bool gl_fbo_check(GL* gl, GLFramebuffer* fb);
GLView gl_view_color(GL* gl, GLFramebuffer* fb, int i);
GLView gl_view_depth(GL* gl, GLFramebuffer* fb);
GLView gl_view_stencil(GL* gl, GLFramebuffer* fb);
GLView gl_view_read(GL* gl);
void gl_fbo_size(GL* gl, GLFramebuffer* fb, i32* w, i32* h);
void gl_fbo_drop(GLFramebuffer* fb, const GLObject* o);
void gl_draw_buffers(GL* gl, const WVal* names);
bool gl_fbo_reads_itself(GL* gl);
bool gl_index_range(GL* gl, GLBuffer* b, u32 type, i64 at, i32 count, GLIndexRange* out);
GLBuffer** gl_buffer_slot(GL* gl, u32 target);
bool gl_buffer_apart(GL* gl, const GLBuffer* b);
void gl_array_drop(GLVertexArray* v, const GLBuffer* b);
void gl_set_divisor(GL* gl, u32 index, u32 divisor);
size_t gl_numbers(const WVal* v, u32* to, size_t most, u8 base);
JSValue gl_vertex_array_new(GL* gl, WebIfaceId iface);
void gl_vertex_array_delete(GL* gl, GLVertexArray* v);
void gl_vertex_array_bind(GL* gl, GLVertexArray* v);
bool gl_vertex_array_is(const GL* gl, const GLVertexArray* v);
void gl_program_send(GL* gl, GLProgram* p);
void gl_send_target(GL* gl);
void gl_send_raster(GL* gl);
void gl_clip(GL* gl, i32 w, i32 h, u32 out[4]);
void gl_draw_arrays(GL* gl, u32 mode, i32 first, i32 count, i32 instances);
void gl_draw_elements(GL* gl, u32 mode, i32 count, u32 type, i64 at, i32 instances);

typedef struct GLMulti {
    u32 mode, type;
    const WVal* list[3];
    u64 from[3];
    i32 n;
} GLMulti;

void gl_draw_multi(GL* gl, const GLMulti* m);
bool gl_bytes(JSValue v, u8** p, size_t* n, JSArrayType* type);
size_t gl_element_bytes(JSArrayType t);
#define GL_BEGIN(value)                                                                            \
    GL* gl = w->self;                                                                              \
    if (gl->lost)                                                                                  \
    return value
#endif
