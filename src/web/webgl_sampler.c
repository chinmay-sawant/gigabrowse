#include "webgl.h"

#define U(k) (w->a[k].u)
#define TARGETS 4

static const u32 targets[TARGETS] = {GL_TEXTURE_2D, GL_TEXTURE_CUBE_MAP, GL_TEXTURE_3D,
                                     GL_TEXTURE_2D_ARRAY};

/**
 * Forget the pointers of a texture; what it had goes.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void texture_finalize(JSRuntime* rt, void* p) { gl_object_finalize(rt, p); }

WEB_CLASS(WebGLTexture, .finalize = texture_finalize);

WEB_OP(WebGLRenderingContextBase, createTexture) {
    GL* gl       = w->self;
    GLTexture* t = gl_object_new(gl, WI_WebGLTexture, sizeof *t);
    t->h.deleted = gl->lost;
    t->top       = 1000;
    gl_sampling_reset(&t->s);
    t->stencil_mode = GL_DEPTH_COMPONENT;
    return t->h.o.self;
}

WEB_OP(WebGLRenderingContextBase, deleteTexture) {
    GL* gl       = w->self;
    GLTexture* t = w->a[0].p;
    if (gl->lost || !t || !gl_usable(gl, t) || t->h.deleted)
        return JS_UNDEFINED;
    for (int i = 0; i < GL_UNITS; i++)
        for (int k = 0; k < GLSL_SHAPES; k++)
            if (gl->unit[i].t[k] == t)
                gl->unit[i].t[k] = NULL;
    gl_fbo_drop(gl->draw_fb, &t->h);
    gl_fbo_drop(gl->read_fb, &t->h);
    t->h.deleted       = true;
    gl->dirty_textures = gl->dirty_target = true;
    if (!t->h.uses)
        gl_free_id(&t->h);
    return JS_UNDEFINED;
}

WEB_OP(WebGLRenderingContextBase, isTexture) {
    const GLTexture* t = w->a[0].p;
    const GL* gl       = w->self;
    return js_bool(!gl->lost && t && t->h.context == gl->number && t->h.bound && !t->h.deleted);
}

WEB_OP(WebGLRenderingContextBase, activeTexture) {
    GL_BEGIN(JS_UNDEFINED);
    const u32 unit = U(0) - GL_TEXTURE0;
    if (unit >= GL_UNITS)
        gl_error(gl, GL_INVALID_ENUM, "texture unit out of range");
    else
        gl->active = unit;
    return JS_UNDEFINED;
}

WEB_OP(WebGLRenderingContextBase, bindTexture) {
    GL_BEGIN(JS_UNDEFINED);
    GLTexture* t = w->a[1].p;
    int shape    = 0;
    if (!gl_owns(gl, t))
        return JS_UNDEFINED;
    while (shape < TARGETS && targets[shape] != U(0))
        shape++;
    if (shape == TARGETS || (shape >= GLSL_3D && !gl->webgl2)) {
        gl_error(gl, GL_INVALID_ENUM, "invalid target");
        return JS_UNDEFINED;
    }
    if (t && t->target && t->target != U(0)) {
        gl_error(gl, GL_INVALID_OPERATION, "textures can not be used with multiple targets");
        return JS_UNDEFINED;
    }
    if (t && !t->target) {
        t->target  = U(0);
        t->shape   = (u8)shape;
        t->h.bound = true;
    }
    gl->unit[gl->active].t[shape] = t;
    gl->dirty_textures            = true;
    return JS_UNDEFINED;
}

/**
 * Tell whether a number is one of a list that ends with 0.
 * @param v (u32)
 * @param list (const u32*)
 * @return (bool)
 */
static bool among(u32 v, const u32* list) {
    while (*list && *list != v)
        list++;
    return *list != 0;
}

/**
 * Set one property of how a texture is read; false, with an error, when it cannot be this.
 * @param gl (GL*)
 * @param s (GLSampling*)
 * @param name (u32)
 * @param f (f32)
 * @param i (i32)
 * @param texture (bool)
 * @return (bool)
 */
bool gl_sampling_set(GL* gl, GLSampling* s, u32 name, f32 f, i32 i, bool texture) {
    static const u32 mins[]  = {GL_NEAREST,
                                GL_LINEAR,
                                GL_NEAREST_MIPMAP_NEAREST,
                                GL_LINEAR_MIPMAP_NEAREST,
                                GL_NEAREST_MIPMAP_LINEAR,
                                GL_LINEAR_MIPMAP_LINEAR,
                                0};
    static const u32 mags[]  = {GL_NEAREST, GL_LINEAR, 0};
    static const u32 wraps[] = {GL_REPEAT, GL_CLAMP_TO_EDGE, GL_MIRRORED_REPEAT, 0};
    static const u32 funcs[] = {GL_LEQUAL,   GL_GEQUAL, GL_LESS,  GL_GREATER, GL_EQUAL,
                                GL_NOTEQUAL, GL_ALWAYS, GL_NEVER, 0};
    static const u32 modes[] = {GL_COMPARE_REF_TO_TEXTURE, 0};
    const u32 v              = (u32)i;
    bool ok                  = true;
    u32* to                  = NULL;
    switch (name) {
    case GL_TEXTURE_MIN_FILTER:
        ok = among(v, mins), to = &s->min;
        break;
    case GL_TEXTURE_MAG_FILTER:
        ok = among(v, mags), to = &s->mag;
        break;
    case GL_TEXTURE_WRAP_S:
        ok = among(v, wraps), to = &s->wrap[0];
        break;
    case GL_TEXTURE_WRAP_T:
        ok = among(v, wraps), to = &s->wrap[1];
        break;
    case GL_TEXTURE_WRAP_R:
        ok = gl->webgl2 && among(v, wraps), to = &s->wrap[2];
        break;
    case GL_TEXTURE_COMPARE_MODE:
        ok = gl->webgl2 && (!v || among(v, modes)), to = &s->mode;
        break;
    case GL_TEXTURE_COMPARE_FUNC:
        ok = gl->webgl2 && among(v, funcs), to = &s->func;
        break;
    case GL_TEXTURE_MIN_LOD:
        ok = gl->webgl2, s->lod_min = ok ? f : s->lod_min;
        break;
    case GL_TEXTURE_MAX_LOD:
        ok = gl->webgl2, s->lod_max = ok ? f : s->lod_max;
        break;
    case GL_TEXTURE_MAX_ANISOTROPY_EXT:
        ok = gl_has(gl, GLX_ANISOTROPIC);
        if (ok && !(f >= 1)) {
            gl_error(gl, GL_INVALID_VALUE, "anisotropy is at least 1");
            return false;
        }
        if (ok)
            s->anisotropy = MIN(f, 16);
        break;
    default:
        ok = false;
    }
    if (!ok) {
        gl_error(gl, GL_INVALID_ENUM, "invalid parameter or value");
        return false;
    }
    if (to)
        *to = v;
    gl->dirty_textures = true;
    return true;
}

/**
 * Set a property of the texture that is bound.
 * @param w (WCall*)
 * @param gl (GL*)
 * @param f (f32)
 * @param i (i32)
 * @return (JSValue)
 */
static JSValue texture_parameter(WCall* w, GL* gl, f32 f, i32 i) {
    GLTexture* t = U(0) >= GL_TEXTURE_CUBE_MAP_POSITIVE_X && U(0) <= GL_TEXTURE_CUBE_MAP_NEGATIVE_Z
                       ? (gl_error(gl, GL_INVALID_ENUM, "invalid target"), NULL)
                       : gl_bound_texture(gl, U(0), NULL);
    if (!t)
        return JS_UNDEFINED;
    const u32 name = U(1);
    if (gl->webgl2 && (name == GL_TEXTURE_BASE_LEVEL || name == GL_TEXTURE_MAX_LEVEL)) {
        if (i < 0) {
            gl_error(gl, GL_INVALID_VALUE, "a level is not negative");
            return JS_UNDEFINED;
        }
        *(name == GL_TEXTURE_BASE_LEVEL ? &t->base : &t->top) = i;
        gl->dirty_textures                                    = true;
        return JS_UNDEFINED;
    }
    gl_sampling_set(gl, &t->s, name, f, i, true);
    return JS_UNDEFINED;
}

WEB_OP(WebGLRenderingContextBase, texParameterf) {
    GL_BEGIN(JS_UNDEFINED);
    const f64 d = w->a[2].d;
    return texture_parameter(w, gl, (f32)d, isfinite(d) ? (i32)CLAMP(d, -2e9, 2e9) : 0);
}

WEB_OP(WebGLRenderingContextBase, texParameteri) {
    GL_BEGIN(JS_UNDEFINED);
    return texture_parameter(w, gl, (f32)w->a[2].i, w->a[2].i);
}

/**
 * Return a property of how something is read; undefined for a name that is none.
 * @param gl (GL*)
 * @param s (const GLSampling*)
 * @param name (u32)
 * @return (JSValue)
 */
JSValue gl_sampling_get(GL* gl, const GLSampling* s, u32 name) {
    switch (name) {
    case GL_TEXTURE_MIN_FILTER:
        return js_number(s->min);
    case GL_TEXTURE_MAG_FILTER:
        return js_number(s->mag);
    case GL_TEXTURE_WRAP_S:
        return js_number(s->wrap[0]);
    case GL_TEXTURE_WRAP_T:
        return js_number(s->wrap[1]);
    default:
        break;
    }
    if (name == GL_TEXTURE_MAX_ANISOTROPY_EXT && gl_has(gl, GLX_ANISOTROPIC))
        return js_number((f64)s->anisotropy);
    if (!gl->webgl2)
        return JS_UNDEFINED;
    switch (name) {
    case GL_TEXTURE_WRAP_R:
        return js_number(s->wrap[2]);
    case GL_TEXTURE_COMPARE_MODE:
        return js_number(s->mode);
    case GL_TEXTURE_COMPARE_FUNC:
        return js_number(s->func);
    case GL_TEXTURE_MIN_LOD:
        return js_number((f64)s->lod_min);
    case GL_TEXTURE_MAX_LOD:
        return js_number((f64)s->lod_max);
    default:
        return JS_UNDEFINED;
    }
}

WEB_OP(WebGLRenderingContextBase, getTexParameter) {
    GL_BEGIN(JS_NULL);
    const GLTexture* t = gl_bound_texture(gl, U(0), NULL);
    if (!t)
        return JS_NULL;
    if (gl->webgl2)
        switch (U(1)) {
        case GL_TEXTURE_BASE_LEVEL:
            return js_int(t->base);
        case GL_TEXTURE_MAX_LEVEL:
            return js_int(t->top);
        case GL_TEXTURE_IMMUTABLE_FORMAT:
            return js_bool(t->immutable);
        case GL_TEXTURE_IMMUTABLE_LEVELS:
            return js_int(t->immutable_levels);
        default:
            break;
        }
    const JSValue v = gl_sampling_get(gl, &t->s, U(1));
    if (!js_is_undefined(v))
        return v;
    gl_error(gl, GL_INVALID_ENUM, "invalid parameter name");
    return JS_NULL;
}

WEB_OP(WebGL2RenderingContextBase, createSampler) {
    GL* gl             = w->self;
    GLSamplerObject* s = gl_object_new(gl, WI_WebGLSampler, sizeof *s);
    s->h.deleted       = gl->lost;
    s->h.bound         = true;
    gl_sampling_reset(&s->s);
    return s->h.o.self;
}

WEB_OP(WebGL2RenderingContextBase, deleteSampler) {
    GL* gl             = w->self;
    GLSamplerObject* s = w->a[0].p;
    if (gl->lost || !s || !gl_usable(gl, s))
        return JS_UNDEFINED;
    s->h.deleted = true;
    for (int i = 0; i < GL_UNITS; i++)
        if (gl->unit[i].s == s)
            gl->unit[i].s = NULL;
    gl->dirty_textures = true;
    return JS_UNDEFINED;
}

WEB_OP(WebGL2RenderingContextBase, isSampler) {
    const GLSamplerObject* s = w->a[0].p;
    const GL* gl             = w->self;
    return js_bool(!gl->lost && s && s->h.context == gl->number && !s->h.deleted);
}

WEB_OP(WebGL2RenderingContextBase, bindSampler) {
    GL_BEGIN(JS_UNDEFINED);
    GLSamplerObject* s = w->a[1].p;
    if (!gl_owns(gl, s))
        return JS_UNDEFINED;
    if (U(0) >= GL_UNITS) {
        gl_error(gl, GL_INVALID_VALUE, "texture unit out of range");
        return JS_UNDEFINED;
    }
    gl->unit[U(0)].s   = s;
    gl->dirty_textures = true;
    return JS_UNDEFINED;
}

WEB_OP(WebGL2RenderingContextBase, samplerParameteri) {
    GL_BEGIN(JS_UNDEFINED);
    GLSamplerObject* s = w->a[0].p;
    if (gl_owns(gl, s))
        gl_sampling_set(gl, &s->s, U(1), (f32)w->a[2].i, w->a[2].i, false);
    return JS_UNDEFINED;
}

WEB_OP(WebGL2RenderingContextBase, samplerParameterf) {
    GL_BEGIN(JS_UNDEFINED);
    GLSamplerObject* s = w->a[0].p;
    const f64 d        = w->a[2].d;
    if (gl_owns(gl, s))
        gl_sampling_set(gl, &s->s, U(1), (f32)d, isfinite(d) ? (i32)CLAMP(d, -2e9, 2e9) : 0, false);
    return JS_UNDEFINED;
}

WEB_OP(WebGL2RenderingContextBase, getSamplerParameter) {
    GL_BEGIN(JS_NULL);
    const GLSamplerObject* s = w->a[0].p;
    if (!gl_owns(gl, s))
        return JS_NULL;
    const JSValue v = gl_sampling_get(gl, &s->s, U(1));
    if (!js_is_undefined(v))
        return v;
    gl_error(gl, GL_INVALID_ENUM, "invalid parameter name");
    return JS_NULL;
}
