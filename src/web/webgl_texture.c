#include "webgl.h"

typedef struct Upload {
    u32 target, internal, format, type;
    i32 level, x, y, z, w, h, d;
    bool sub, three;
    const u8* data;
    size_t n;
    bool own_layout;
    const GLFormat* f;
} Upload;

/**
 * Return the texture bound to a target, and which face it means; NULL, with an error, for none.
 * @param gl (GL*)
 * @param target (u32)
 * @param face (int*)
 * @return (GLTexture*)
 */
GLTexture* gl_bound_texture(GL* gl, u32 target, int* face) {
    GLUnit* u = &gl->unit[gl->active];
    int shape = GLSL_2D;
    int side  = 0;
    if (target >= GL_TEXTURE_CUBE_MAP_POSITIVE_X && target <= GL_TEXTURE_CUBE_MAP_NEGATIVE_Z) {
        shape = GLSL_CUBE;
        side  = (int)(target - GL_TEXTURE_CUBE_MAP_POSITIVE_X);
        if (!face)
            shape = GLSL_SHAPES;
    } else if (target == GL_TEXTURE_CUBE_MAP) {
        shape = face ? GLSL_SHAPES : GLSL_CUBE;
    } else if (target == GL_TEXTURE_3D && gl->webgl2) {
        shape = GLSL_3D;
    } else if (target == GL_TEXTURE_2D_ARRAY && gl->webgl2) {
        shape = GLSL_2D_ARRAY;
    } else if (target != GL_TEXTURE_2D) {
        shape = GLSL_SHAPES;
    }
    if (shape == GLSL_SHAPES) {
        gl_error(gl, GL_INVALID_ENUM, "invalid texture target");
        return NULL;
    }
    if (face)
        *face = side;
    if (!u->t[shape])
        gl_error(gl, GL_INVALID_OPERATION, "no texture bound to target");
    return u->t[shape];
}

/**
 * Check that a target is one with depth, or is not, as the call wants it.
 * @param gl (GL*)
 * @param target (u32)
 * @param three (bool)
 * @return (bool) false, with an error, when it is of the other kind
 */
static bool target_fits(GL* gl, u32 target, bool three) {
    if ((target == GL_TEXTURE_3D || target == GL_TEXTURE_2D_ARRAY) == three)
        return true;
    gl_error(gl, GL_INVALID_ENUM, "invalid texture target");
    return false;
}

/**
 * Return a level of a texture; layer: the face of a cube.
 * @param t (const GLTexture*)
 * @param level (i32)
 * @param layer (i32)
 * @return (const GLLevel*)
 */
const GLLevel* gl_level(const GLTexture* t, i32 level, i32 layer) {
    return &t->level[t->shape == GLSL_CUBE ? CLAMP(layer, 0, 5) : 0]
                    [CLAMP(level, 0, GL_LEVELS - 1)];
}

/**
 * Set sampling to what new textures have.
 * @param s (GLSampling*)
 * @return (void)
 */
void gl_sampling_reset(GLSampling* s) {
    *s = (GLSampling){.min        = GL_NEAREST_MIPMAP_LINEAR,
                      .mag        = GL_LINEAR,
                      .wrap       = {GL_REPEAT, GL_REPEAT, GL_REPEAT},
                      .mode       = GL_NONE,
                      .func       = GL_LEQUAL,
                      .lod_min    = -1000,
                      .lod_max    = 1000,
                      .anisotropy = 1};
}

/**
 * Return how many levels a texture of this size can have.
 * @param w (i32)
 * @param h (i32)
 * @param d (i32)
 * @return (int)
 */
static int full_levels(i32 w, i32 h, i32 d) {
    int n = 1;
    for (i32 side = MAX(w, MAX(h, d)); side > 1; side >>= 1)
        n++;
    return n;
}

/**
 * Tell whether a filter uses smaller levels.
 * @param min (u32)
 * @return (bool)
 */
static bool mips(u32 min) { return min != GL_NEAREST && min != GL_LINEAR; }

/**
 * Tell whether a filter mixes pixels.
 * @param s (const GLSampling*)
 * @return (bool)
 */
static bool mixes(const GLSampling* s) {
    return s->mag == GL_LINEAR || (s->min != GL_NEAREST && s->min != GL_NEAREST_MIPMAP_NEAREST);
}

/**
 * Tell whether the levels from the first one on are there and fit each other.
 * @param t (const GLTexture*)
 * @param base (i32)
 * @param last (i32)
 * @return (bool)
 */
static bool levels_fit(const GLTexture* t, i32 base, i32 last) {
    const int faces      = t->shape == GLSL_CUBE ? 6 : 1;
    const GLLevel* first = &t->level[0][base];
    for (int f = 0; f < faces; f++)
        for (i32 k = base; k <= last; k++) {
            const GLLevel* l = &t->level[f][k];
            const i32 by     = k - base;
            if (l->f != first->f || l->w != MAX(first->w >> by, 1) ||
                l->h != MAX(first->h >> by, 1) ||
                l->d != (t->shape == GLSL_3D ? MAX(first->d >> by, 1) : first->d))
                return false;
        }
    return t->shape != GLSL_CUBE || first->w == first->h;
}

/**
 * Tell whether all levels that are read are there, and this one is among them.
 * @param t (const GLTexture*)
 * @param level (i32)
 * @return (bool)
 */
bool gl_levels_whole(const GLTexture* t, i32 level) {
    const GLLevel* first = t->base < GL_LEVELS ? &t->level[0][t->base] : NULL;
    if (!first || !first->f)
        return false;
    const i32 whole =
        t->base + full_levels(first->w, first->h, t->shape == GLSL_3D ? first->d : 1) - 1;
    const i32 last = MIN(MIN(whole, t->top), GL_LEVELS - 1);
    return level <= last && levels_fit(t, t->base, last);
}

/**
 * Tell whether a filter that mixes may be used with a format.
 * @param gl (const GL*)
 * @param f (const GLFormat*)
 * @param s (const GLSampling*)
 * @return (bool)
 */
static bool may_mix(const GL* gl, const GLFormat* f, const GLSampling* s) {
    if (!gl->webgl2 && (f->type == GL_HALF_FLOAT_OES || f->type == GL_HALF_FLOAT))
        return gl_has(gl, GLX_HALF_LINEAR);
    if (f->flags & GLF_FILTER)
        return true;
    if (f->format == GL_DEPTH_COMPONENT || f->format == GL_DEPTH_STENCIL)
        return !gl->webgl2 || s->mode == GL_COMPARE_REF_TO_TEXTURE;
    return f->base == GL_BASE_FLOAT &&
           (gl_type_bytes(f->type) == 4 && f->type == GL_FLOAT && gl_has(gl, GLX_FLOAT_LINEAR));
}

/**
 * Tell whether WebGL 1 can read a texture like that: with sides that are no powers of two only in
 * the simplest way.
 * @param l (const GLLevel*)
 * @param s (const GLSampling*)
 * @return (bool)
 */
static bool old_rules_fit(const GLLevel* l, const GLSampling* s) {
    const bool odd = (l->w & (l->w - 1)) || (l->h & (l->h - 1));
    return !odd ||
           (!mips(s->min) && s->wrap[0] == GL_CLAMP_TO_EDGE && s->wrap[1] == GL_CLAMP_TO_EDGE);
}

/**
 * Tell whether a texture can be sampled: 1 no, 3 yes.
 * @param gl (GL*)
 * @param t (GLTexture*)
 * @param s (const GLSampling*)
 * @return (int)
 */
int gl_texture_complete(GL* gl, GLTexture* t, const GLSampling* s) {
    const i32 base       = t->immutable ? MIN(t->base, t->immutable_levels - 1) : t->base;
    const GLLevel* first = base < GL_LEVELS ? &t->level[0][base] : NULL;
    if (!t->h.id || !first || !first->f || !first->w || !first->h || !first->d)
        return 1;
    const i32 whole =
        base + full_levels(first->w, first->h, t->shape == GLSL_3D ? first->d : 1) - 1;
    i32 last = mips(s->min) ? MIN(whole, t->top) : base;
    if (t->immutable)
        last = CLAMP(last, base, t->immutable_levels - 1);
    if (last < base || (t->top < base && !t->immutable) || last >= GL_LEVELS ||
        !levels_fit(t, base, last))
        return 1;
    if (mixes(s) && !may_mix(gl, first->f, s))
        return 1;
    if (!gl->webgl2 && !old_rules_fit(first, s))
        return 1;
    return MAX(t->storage[0] >> base, 1) == first->w && MAX(t->storage[1] >> base, 1) == first->h &&
                   last < t->levels && t->holds->mtl == first->f->mtl
               ? 3
               : 1;
}

/**
 * Return the bytes of a texture with so many levels.
 * @param f (const GLFormat*)
 * @param w (i32)
 * @param h (i32)
 * @param d (i32)
 * @param levels (int)
 * @param shape (u8)
 * @return (u64)
 */
static u64 texture_bytes(const GLFormat* f, i32 w, i32 h, i32 d, int levels, u8 shape) {
    u64 sum = 0;
    for (int i = 0; i < levels; i++) {
        const u64 lw = (u64)MAX(w >> i, 1), lh = (u64)MAX(h >> i, 1);
        const u64 ld = (u64)(shape == GLSL_3D ? MAX(d >> i, 1) : shape == GLSL_CUBE ? 6 : d);
        sum += f->flags & GLF_COMPRESSED ? (lw + 3) / 4 * ((lh + 3) / 4) * f->bytes * ld
                                         : lw * lh * ld * f->bytes;
    }
    return sum;
}

/**
 * Make the texture in the child anew; it keeps what fits.
 * @param gl (GL*)
 * @param t (GLTexture*)
 * @param f (const GLFormat*)
 * @param size (const i32[3])
 * @param levels (int)
 * @param zero (bool)
 * @return (bool)
 */
static bool make_storage(GL* gl, GLTexture* t, const GLFormat* f, const i32 size[3], int levels,
                         bool zero) {
    static const u8 orders[][4] = {[GLL_RGBA]            = {0, 0, 0, 0},
                                   [GLL_RGB]             = {2, 3, 4, 1},
                                   [GLL_LUMINANCE]       = {2, 2, 2, 1},
                                   [GLL_LUMINANCE_ALPHA] = {2, 2, 2, 3},
                                   [GLL_ALPHA]           = {0, 0, 0, 2}};
    const u64 bytes             = texture_bytes(f, size[0], size[1], size[2], levels, t->shape);
    if (!gl_affordable(gl, bytes))
        return false;
    const bool keep = t->h.id != 0;
    if (!keep)
        t->h.id = gpu_new_id(gl->share->gpu);
    gl_charge(&t->h, bytes);
    GpuTexture g = {.id         = t->h.id,
                    .format     = f->mtl,
                    .shape      = t->shape,
                    .samples    = 1,
                    .levels     = (u8)levels,
                    .w          = (u32)size[0],
                    .h_         = (u32)size[1],
                    .d          = (u32)size[2],
                    .keep       = keep,
                    .zero       = zero,
                    .renderable = !(f->flags & GLF_COMPRESSED) && f->mtl != 93};
    memcpy(g.swizzle, orders[f->look], 4);
    gpu_put(gl->share->gpu, GPU_TEXTURE_NEW, &g, sizeof g, NULL, 0);
    memcpy(t->storage, size, sizeof t->storage);
    t->levels          = (u8)levels;
    t->holds           = f;
    gl->dirty_target   = true;
    gl->dirty_textures = true;
    return true;
}

/**
 * Tell whether the texture in the child has this level in this size.
 * @param t (const GLTexture*)
 * @param level (i32)
 * @param w (i32)
 * @param h (i32)
 * @param d (i32)
 * @return (bool)
 */
static bool fits(const GLTexture* t, i32 level, i32 w, i32 h, i32 d) {
    return MAX(t->storage[0] >> level, 1) == w && MAX(t->storage[1] >> level, 1) == h &&
           (t->shape == GLSL_3D ? MAX(t->storage[2] >> level, 1) : t->storage[2]) == d;
}

/**
 * Tell whether the child has a level in the size and format that script gave it.
 * @param t (const GLTexture*)
 * @param level (i32)
 * @param layer (i32)
 * @return (bool)
 */
bool gl_level_stored(const GLTexture* t, i32 level, i32 layer) {
    const GLLevel* l = gl_level(t, level, layer);
    return t->h.id && l->f && level < t->levels && t->holds->mtl == l->f->mtl &&
           fits(t, level, l->w, l->h, l->d);
}

/**
 * See to it that the child has room for a level. covered: all of it will be written at once.
 * @param gl (GL*)
 * @param t (GLTexture*)
 * @param f (const GLFormat*)
 * @param level (i32)
 * @param w (i32)
 * @param h (i32)
 * @param d (i32)
 * @param covered (bool)
 * @return (bool)
 */
static bool need_level(GL* gl, GLTexture* t, const GLFormat* f, i32 level, i32 w, i32 h, i32 d,
                       bool covered) {
    const bool same = t->h.id && t->holds->mtl == f->mtl && t->holds->look == f->look;
    const bool fit  = same && fits(t, level, w, h, d);
    if (fit && level < t->levels)
        return true;
    i32 size[3] = {w, h, d};
    if (fit) {
        memcpy(size, t->storage, sizeof size);
    } else if (level) {
        const GLLevel* first = &t->level[0][0];
        const bool known =
            first->f && MAX(first->w >> level, 1) == w && MAX(first->h >> level, 1) == h;
        for (int i = 0; i < 3; i++)
            if (i < 2 || t->shape == GLSL_3D)
                size[i] = MIN((i64)size[i] << level, GL_SIDE_MAX);
        if (known) {
            size[0] = first->w;
            size[1] = first->h;
            size[2] = first->d;
        }
    }
    const int all = full_levels(size[0], size[1], t->shape == GLSL_3D ? size[2] : 1);
    return make_storage(gl, t, f, size, level || (same && t->levels > 1) ? all : 1,
                        !covered || level || t->shape != GLSL_2D);
}

/**
 * Tell whether a level belongs to another texture than the first level that is read: then it has
 * no place, and nothing can be read from it until script sets the others again.
 * @param t (const GLTexture*)
 * @param f (const GLFormat*)
 * @param level (i32)
 * @param w (i32)
 * @param h (i32)
 * @param d (i32)
 * @return (bool)
 */
static bool stray(const GLTexture* t, const GLFormat* f, i32 level, i32 w, i32 h, i32 d) {
    return level != t->base && t->base < GL_LEVELS && t->h.id && t->level[0][t->base].f &&
           (t->holds->mtl != f->mtl || t->holds->look != f->look || !fits(t, level, w, h, d));
}

/**
 * Note what script made of a level.
 * @param gl (GL*)
 * @param t (GLTexture*)
 * @param face (int)
 * @param level (i32)
 * @param w (i32)
 * @param h (i32)
 * @param d (i32)
 * @param f (const GLFormat*)
 * @return (void)
 */
static void set_level(GL* gl, GLTexture* t, int face, i32 level, i32 w, i32 h, i32 d,
                      const GLFormat* f) {
    t->level[face][level] = (GLLevel){w, h, d, f};
    gl->dirty_textures    = true;
    gl->dirty_target      = true;
}

/**
 * Return where the pixels of an upload begin, how far rows and images are apart, and whether all
 * of them are there.
 * @param gl (const GL*)
 * @param u (const Upload*)
 * @param start (size_t*)
 * @param row (size_t*)
 * @param image (size_t*)
 * @return (bool)
 */
static bool measure(const GL* gl, const Upload* u, size_t* start, size_t* row, size_t* image) {
    const size_t pixel = (size_t)gl_pixel_bytes(u->format, u->type);
    if (u->own_layout) {
        *start = 0;
        *row   = pixel * (size_t)u->w;
        *image = *row * (size_t)u->h;
        return true;
    }
    const GLUnpack* k   = &gl->unpack;
    const size_t length = (size_t)(k->row_length ? k->row_length : u->w);
    const size_t height = (size_t)(u->three && k->image_height ? k->image_height : u->h);
    const size_t align  = (size_t)k->alignment;
    *row                = (length * pixel + align - 1) / align * align;
    *image              = *row * height;
    *start              = (size_t)k->skip_pixels * pixel + (size_t)k->skip_rows * *row +
                          (u->three ? (size_t)k->skip_images * *image : 0);
    if (!u->w || !u->h || !u->d)
        return true;
    if (k->skip_pixels + (size_t)u->w > length ||
        (u->three && k->image_height && k->skip_rows + (i64)u->h > k->image_height))
        return false;
    const f64 rows = (f64)k->skip_rows + u->h, row_f = (f64)*row;
    const f64 images = u->three ? (f64)k->skip_images + u->d : 0;
    if (images * row_f * (f64)height + rows * row_f + (f64)(length * pixel) > GL_SPAN_MAX)
        return false;
    const size_t last =
        *start + (size_t)(u->d - 1) * *image + (size_t)(u->h - 1) * *row + (size_t)u->w * pixel;
    return last <= u->n;
}

/**
 * Send pixels of a depth and stencil format: the chip takes one after the other.
 * @param gl (GL*)
 * @param where (const GpuRegion*)
 * @param u (const Upload*)
 * @param start (size_t)
 * @param row (size_t)
 * @return (void)
 */
static void put_depth_stencil(GL* gl, const GpuRegion* where, const Upload* u, size_t start,
                              size_t row) {
    const size_t n = (size_t)u->w * (size_t)u->h, pixel = (size_t)gl_type_bytes(u->type);
    f32* depth  = xcalloc(n + 1, sizeof(f32));
    u8* stencil = xmalloc(n + 1);
    for (size_t y = 0, i = 0; y < (size_t)u->h; y++)
        for (size_t x = 0; x < (size_t)u->w; x++, i++) {
            const u8* p = u->data + start + y * row + x * pixel;
            u32 v;
            memcpy(&v, p + pixel - 4, 4);
            stencil[i] = (u8)v;
            if (pixel == 8)
                memcpy(&depth[i], p, 4);
            else
                depth[i] = (f32)((f64)(v >> 8) / 16777215.0);
        }
    for (int part = 1; part < 3; part++) {
        GpuRegion g   = *where;
        const u32 one = part == 1 ? 4 : 1;
        g.part        = (u8)part;
        g.row_bytes   = (u32)u->w * one;
        g.image_bytes = g.row_bytes * (u32)u->h;
        gpu_put(gl->share->gpu, GPU_TEXTURE_PUT, &g, sizeof g,
                part == 1 ? (const void*)depth : stencil, g.image_bytes);
    }
    free(depth);
    free(stencil);
}

/**
 * Send the pixels of an upload; without data all is zero.
 * @param gl (GL*)
 * @param t (const GLTexture*)
 * @param face (int)
 * @param u (const Upload*)
 * @return (void)
 */
static void put_pixels(GL* gl, const GLTexture* t, int face, const Upload* u) {
    size_t start, row, image;
    const size_t out_row = (size_t)u->w * u->f->bytes, out_image = out_row * (size_t)u->h;
    measure(gl, u, &start, &row, &image);
    const GpuRegion g = {.id          = t->h.id,
                         .level       = (u32)u->level,
                         .x           = (u32)u->x,
                         .y           = (u32)u->y,
                         .w           = (u32)u->w,
                         .h_          = (u32)u->h,
                         .d           = 1,
                         .row_bytes   = (u32)out_row,
                         .image_bytes = (u32)out_image};
    if (!out_image || !u->d)
        return;
    u8* out = xcalloc(1, out_image);
    for (i32 k = 0; k < u->d; k++) {
        GpuRegion one = g;
        one.z         = (u32)(t->shape == GLSL_CUBE ? face : u->z + k);
        if (u->f->format == GL_DEPTH_STENCIL) {
            Upload flat = *u;
            u8* zeros   = u->data ? NULL : xcalloc(1, (size_t)u->w * (size_t)u->h * 8);
            if (zeros)
                flat.data = zeros;
            put_depth_stencil(gl, &one, &flat, u->data ? start + (size_t)k * image : 0,
                              u->data ? row : 0);
            free(zeros);
            continue;
        }
        for (i32 y = 0; u->data && y < u->h; y++) {
            const i32 to = gl->unpack.flip && !u->own_layout ? u->h - 1 - y : y;
            gl_unpack_row(
                u->f, u->format, u->type, u->data + start + (size_t)k * image + (size_t)y * row,
                out + (size_t)to * out_row, u->w, gl->unpack.premultiply && !u->own_layout);
        }
        if (u->f->mtl == 252 && u->type == GL_UNSIGNED_INT && u->data)
            for (size_t i = 0; i < (size_t)u->w * (size_t)u->h; i++)
                ((f32*)(void*)out)[i] = CLAMP(((f32*)(void*)out)[i], 0, 1);
        gpu_put(gl->share->gpu, GPU_TEXTURE_PUT, &one, sizeof one, out, out_image);
    }
    free(out);
}

/**
 * Check level and size of an image.
 * @param gl (GL*)
 * @param u (const Upload*)
 * @param t (const GLTexture*)
 * @return (bool)
 */
static bool check_size(GL* gl, const Upload* u, const GLTexture* t) {
    const i32 side = t->shape == GLSL_3D ? GL_SIDE_3D_MAX : GL_SIDE_MAX;
    const int most = full_levels(side, 1, 1);
    if (u->level < 0 || u->level >= most) {
        gl_error(gl, GL_INVALID_VALUE, "level out of range");
        return false;
    }
    if (u->w < 0 || u->h < 0 || u->d < 0 || u->x < 0 || u->y < 0 || u->z < 0 ||
        (!u->sub && (u->w > side >> u->level || u->h > side >> u->level ||
                     u->d > GL_SIDE_3D_MAX >> (t->shape == GLSL_3D ? u->level : 0)))) {
        gl_error(gl, GL_INVALID_VALUE, "size out of range");
        return false;
    }
    if (!gl->webgl2 && !u->sub && u->level && ((u->w & (u->w - 1)) || (u->h & (u->h - 1)))) {
        gl_error(gl, GL_INVALID_VALUE, "smaller levels need sides that are powers of two");
        return false;
    }
    if (!u->sub && t->shape == GLSL_CUBE && u->w != u->h) {
        gl_error(gl, GL_INVALID_VALUE, "the faces of a cube are square");
        return false;
    }
    return true;
}

/**
 * Check that a part lies inside a level that is there.
 * @param gl (GL*)
 * @param u (const Upload*)
 * @param t (const GLTexture*)
 * @param face (int)
 * @return (bool)
 */
static bool check_part(GL* gl, const Upload* u, const GLTexture* t, int face) {
    const GLLevel* l = &t->level[face][u->level];
    if (!l->f) {
        gl_error(gl, GL_INVALID_OPERATION, "no texture image for this level");
        return false;
    }
    if ((i64)u->x + u->w > l->w || (i64)u->y + u->h > l->h || (i64)u->z + u->d > l->d) {
        gl_error(gl, GL_INVALID_VALUE, "the part is not inside of the texture");
        return false;
    }
    return true;
}

/**
 * Find the format of an upload, and check it against the texture.
 * @param gl (GL*)
 * @param u (Upload*)
 * @param t (const GLTexture*)
 * @param face (int)
 * @return (bool)
 */
static bool check_format(GL* gl, Upload* u, const GLTexture* t, int face) {
    u32 error;
    size_t start, row, all;
    if (u->sub) {
        const GLFormat* has = t->level[face][u->level].f;
        u->internal         = has->internal;
    }
    u->f = gl_format_of(gl, u->internal, u->format, u->type, &error);
    if (!u->f) {
        const bool strange =
            !u->sub && error == GL_INVALID_OPERATION &&
            !gl_format_of(gl, u->internal, u->internal, GL_UNSIGNED_BYTE, &error) &&
            !(gl->webgl2 && gl_format_sized(gl, u->internal)) && !gl->webgl2;
        gl_error(gl, strange ? GL_INVALID_VALUE : error, "invalid format or type for this texture");
        return false;
    }
    const bool depth = u->f->format == GL_DEPTH_COMPONENT || u->f->format == GL_DEPTH_STENCIL;
    if (depth && (t->shape == GLSL_3D ||
                  (!gl->webgl2 && (t->shape != GLSL_2D || u->level || u->sub || u->data)))) {
        gl_error(gl, GL_INVALID_OPERATION, "depth is not possible here");
        return false;
    }
    if (u->sub && (t->level[face][u->level].f->mtl != u->f->mtl ||
                   (!gl->webgl2 && t->level[face][u->level].f != u->f))) {
        gl_error(gl, GL_INVALID_OPERATION, "the type is not that of the texture");
        return false;
    }
    if (!u->sub && t->immutable) {
        gl_error(gl, GL_INVALID_OPERATION, "the texture cannot get another size");
        return false;
    }
    if (u->data && !measure(gl, u, &start, &row, &all)) {
        gl_error(gl, GL_INVALID_OPERATION,
                 "ArrayBufferView not big enough for request, or rows too short");
        return false;
    }
    return true;
}

/**
 * Give a level a size and pixels. false: there is no memory.
 * @param gl (GL*)
 * @param t (GLTexture*)
 * @param face (int)
 * @param u (const Upload*)
 * @return (bool)
 */
static bool fill_level(GL* gl, GLTexture* t, int face, const Upload* u) {
    if (!u->w || !u->h || !u->d || stray(t, u->f, u->level, u->w, u->h, u->d))
        return true;
    const bool there = t->h.id && t->holds->mtl == u->f->mtl && u->level < t->levels &&
                       fits(t, u->level, u->w, u->h, u->d);
    if (!need_level(gl, t, u->f, u->level, u->w, u->h, u->d, u->data != NULL))
        return false;
    if (u->data || there)
        put_pixels(gl, t, face, u);
    return true;
}

/**
 * Do texImage or texSubImage with what script gave.
 * @param gl (GL*)
 * @param u (Upload*)
 * @return (void)
 */
static void image(GL* gl, Upload* u) {
    int face;
    GLTexture* t =
        target_fits(gl, u->target, u->three) ? gl_bound_texture(gl, u->target, &face) : NULL;
    if (!t)
        return;
    if (!check_size(gl, u, t) || (u->sub && !check_part(gl, u, t, face)) ||
        !check_format(gl, u, t, face))
        return;
    if (u->sub && !u->data)
        return;
    gl_use(gl);
    if (u->sub) {
        if (gl_level_stored(t, u->level, face))
            put_pixels(gl, t, face, u);
        return;
    }
    if (fill_level(gl, t, face, u))
        set_level(gl, t, face, u->level, u->w, u->h, u->d, u->f);
}

typedef struct Pixels {
    const Surface* s;
    const u8* rgba;
    size_t row;
    bool as_is;
    bool upright;
    i32 x, y, all, image;
} Pixels;

/**
 * Write a row of a picture as RGBA, premultiplied if script wants that.
 * @param p (const Pixels*)
 * @param y (i32)
 * @param w (i32)
 * @param premultiply (bool)
 * @param line (u8*)
 * @return (void)
 */
static void picture_row(const Pixels* p, i32 y, i32 w, bool premultiply, u8* line) {
    if (p->rgba) {
        memcpy(line, p->rgba + (size_t)y * p->row + (size_t)p->x * 4, (size_t)w * 4);
        for (i32 x = 0; premultiply && x < w; x++)
            for (int k = 0; k < 3; k++)
                line[x * 4 + k] = (u8)((line[x * 4 + k] * line[x * 4 + 3] + 127) / 255);
        return;
    }
    const u32* px = p->s->px + (size_t)y * (size_t)p->s->stride + p->x;
    if (!premultiply && !p->as_is) {
        surface_to_rgba(line, px, (size_t)w);
        return;
    }
    for (i32 x = 0; x < w; x++) {
        line[x * 4]     = (u8)(px[x] >> 16);
        line[x * 4 + 1] = (u8)(px[x] >> 8);
        line[x * 4 + 2] = (u8)px[x];
        line[x * 4 + 3] = (u8)(px[x] >> 24);
    }
}

/**
 * Turn a picture into the bytes that format and type ask for.
 * @param gl (GL*)
 * @param u (Upload*)
 * @param s (const Pixels*)
 * @param out (Buf*)
 * @param w (i32)
 * @param h (i32)
 * @return (bool)
 */
static bool picture(GL* gl, Upload* u, const Pixels* s, Buf* out, i32 w, i32 h) {
    const size_t step = (size_t)gl_pixel_bytes(u->format, u->type);
    u32 error;
    const GLFormat* f = gl_format_of(gl, u->internal, u->format, u->type, &error);
    const bool whole  = f && f->base == GL_BASE_UINT && u->type == GL_UNSIGNED_BYTE;
    if (!step || !f || (f->base != GL_BASE_FLOAT && !whole)) {
        gl_error(gl, GL_INVALID_OPERATION, "a picture cannot have this format and type");
        return false;
    }
    buf_reserve(out, step * (size_t)w * (size_t)h);
    out->n   = step * (size_t)w * (size_t)h;
    u8* line = xmalloc((size_t)w * 4);
    for (i32 y = 0; y < h; y++) {
        const i32 from = s->y + y / u->h * s->image + y % u->h;
        picture_row(s, gl->unpack.flip && !s->upright ? s->all - 1 - from : from, w,
                    gl->unpack.premultiply, line);
        u8* to = (u8*)out->p + (size_t)y * step * (size_t)w;
        if (step == 4 && u->type == GL_UNSIGNED_BYTE)
            memcpy(to, line, (size_t)w * 4);
        else if (whole)
            for (i32 x = 0; x < w; x++)
                memcpy(to + (size_t)x * step, line + x * 4, step);
        else if (!gl_pack_picture_row(u->format, u->type, line, to, w)) {
            gl_error(gl, GL_INVALID_OPERATION, "a picture cannot have this format and type");
            free(line);
            return false;
        }
    }
    free(line);
    u->data       = (const u8*)out->p;
    u->n          = out->n;
    u->own_layout = true;
    return true;
}

/**
 * Find the part of a picture that an upload takes; false, with an error, when it is not inside.
 * sized: script said how large the upload is, and may have said where it begins.
 * @param gl (GL*)
 * @param u (const Upload*)
 * @param sized (bool)
 * @param pw (i32)
 * @param ph (i32)
 * @param p (Pixels*)
 * @return (bool)
 */
static bool picture_part(GL* gl, const Upload* u, bool sized, i32 pw, i32 ph, Pixels* p) {
    const GLUnpack* k = &gl->unpack;
    p->all            = ph;
    p->image          = u->h;
    if (!sized || !gl->webgl2) {
        if (u->w <= pw && u->h <= ph)
            return true;
    } else {
        const i32 lead = u->three ? k->skip_images : 0;
        p->image       = u->three && k->image_height ? k->image_height : u->h;
        p->x           = k->skip_pixels;
        const i64 y    = k->skip_rows + (i64)lead * p->image;
        const i64 rows = u->d > 0 ? (i64)(u->d - 1) * p->image + u->h : 0;
        p->y           = (i32)MIN(y, INT32_MAX);
        if (u->w >= 0 && u->h >= 0 && (i64)p->x + u->w <= pw && y + rows <= ph)
            return true;
    }
    gl_error(gl, GL_INVALID_OPERATION, "the source is smaller than the part that is asked for");
    return false;
}

/**
 * Return the pixels of an ImageData, or NULL, with an error.
 * @param gl (GL*)
 * @param d (const ImageData*)
 * @return (const u8*)
 */
static const u8* image_data(GL* gl, const ImageData* d) {
    u8* p;
    size_t n;
    if (!d->f16 && js_buffer_bytes(d->data, &p, &n, NULL, NULL) && n >= (size_t)d->w * d->h * 4)
        return p;
    gl_error(gl, GL_INVALID_VALUE, "the source data has been detached");
    return NULL;
}

/**
 * Upload the part of a picture that is asked for.
 * @param gl (GL*)
 * @param u (Upload*)
 * @param p (Pixels*)
 * @param sized (bool)
 * @param pw (i32)
 * @param ph (i32)
 * @return (void)
 */
static void upload_part(GL* gl, Upload* u, Pixels* p, bool sized, i32 pw, i32 ph) {
    Buf bytes = {0};
    if (!sized) {
        u->w = pw;
        u->h = ph;
    }
    if (picture_part(gl, u, sized, pw, ph, p) &&
        (!(u->w > 0 && u->h > 0 && u->d > 0) ||
         picture(gl, u, p, &bytes, u->w, (i32)MIN((i64)u->h * u->d, INT32_MAX))))
        image(gl, u);
    buf_free(&bytes);
}

/**
 * Find the format of the level that a part is written into; false, with an error, when no texture
 * is bound.
 * @param gl (GL*)
 * @param u (Upload*)
 * @return (bool)
 */
static bool known_level(GL* gl, Upload* u) {
    int face;
    const GLTexture* t = u->sub ? gl_bound_texture(gl, u->target, &face) : NULL;
    if (!t)
        return !u->sub;
    const GLLevel* l = u->level >= 0 && u->level < GL_LEVELS ? &t->level[face][u->level] : NULL;
    u->internal      = l && l->f ? l->f->internal : u->format;
    return true;
}

/**
 * Do an upload from an ImageBitmap, which script had made the way it wants it: what pixelStorei()
 * says about pictures does not count.
 * @param w (WCall*)
 * @param gl (GL*)
 * @param u (Upload*)
 * @param b (const ImageBitmap*)
 * @param sized (bool)
 * @return (JSValue)
 */
static JSValue from_bitmap(WCall* w, GL* gl, Upload* u, const ImageBitmap* b, bool sized) {
    if (!b->s)
        return web_fail(w, "InvalidStateError", "The image source is detached.");
    if (!b->clean)
        return web_fail(w, "SecurityError", "The bitmap has cross-origin data.");
    if (known_level(gl, u))
        upload_part(gl, u, &(Pixels){.s = b->s, .as_is = true, .upright = true}, sized, b->s->w,
                    b->s->h);
    return JS_UNDEFINED;
}

/**
 * Return an image with its colors as the file has them, if it has the size of what is shown.
 * @param e (Element*)
 * @param shown (const Surface*)
 * @return (Surface*) the caller's, or NULL
 */
static Surface* exact_picture(Element* e, const Surface* shown) {
    Surface* s = page_image_straight(e);
    if (!s || (s->w == shown->w && s->h == shown->h))
        return s;
    surface_free(s);
    return NULL;
}

/**
 * Do an upload whose pixels are a picture. sized: script said how large it is.
 * @param w (WCall*)
 * @param gl (GL*)
 * @param u (Upload*)
 * @param v (const WVal*)
 * @param sized (bool)
 * @return (JSValue)
 */
static JSValue from_picture(WCall* w, GL* gl, Upload* u, const WVal* v, bool sized) {
    ImgSrc src     = {0};
    ImageData* raw = web_unwrap(v->v, WI_ImageData);
    if (!v->v || js_is_null(v->v)) {
        gl_error(gl, GL_INVALID_VALUE, "no source");
        return JS_UNDEFINED;
    }
    if (raw) {
        const u8* p = known_level(gl, u) ? image_data(gl, raw) : NULL;
        if (p)
            upload_part(gl, u, &(Pixels){.rgba = p, .row = (size_t)raw->w * 4}, sized, (i32)raw->w,
                        (i32)raw->h);
        return JS_UNDEFINED;
    }
    if (web_iface_of(v->v) == WI_ImageBitmap)
        return from_bitmap(w, gl, u, v->p, sized);
    const int r = img_source(w, v, &src);
    if (r < 0)
        return JS_EXCEPTION;
    Surface* blank = NULL;
    if (!r && src.bitmap)
        src.s = blank = surface_new((int)MIN(src.w, GL_SIDE_MAX), (int)MIN(src.h, GL_SIDE_MAX));
    if (!src.s) {
        if (!u->sub && !sized) {
            u->w = u->h = 1;
            image(gl, u);
        }
        return JS_UNDEFINED;
    }
    if (!src.clean) {
        img_source_free(&src);
        return web_fail(w, "SecurityError",
                        "The image element contains cross-origin data, and may "
                        "not be loaded.");
    }
    if (web_iface_of(v->v) == WI_HTMLVideoElement && !img_source_resize(&src)) {
        gl_error(gl, GL_OUT_OF_MEMORY, "the video is too large");
        return JS_UNDEFINED;
    }
    Surface* exact = web_iface_of(v->v) == WI_HTMLImageElement && !gl->unpack.premultiply
                         ? exact_picture(v->p, src.s)
                         : NULL;
    if (known_level(gl, u))
        upload_part(gl, u, &(Pixels){.s = exact ? exact : src.s, .as_is = exact != NULL}, sized,
                    src.s->w, src.s->h);
    if (exact)
        surface_free(exact);
    img_source_free(&src);
    if (blank)
        surface_free(blank);
    return JS_UNDEFINED;
}

/**
 * Take the bytes of a view, from an element on; false, with an error, when type and view differ.
 * @param gl (GL*)
 * @param u (Upload*)
 * @param v (const WVal*)
 * @param from (u64)
 * @return (bool)
 */
static bool from_view(GL* gl, Upload* u, const WVal* v, u64 from) {
    u8* p;
    size_t n;
    JSArrayType kind;
    if (!v->v || js_is_null(v->v) || js_is_undefined(v->v))
        return true;
    if (!gl_bytes(v->v, &p, &n, &kind)) {
        gl_error(gl, GL_INVALID_VALUE, "the data has been detached");
        return false;
    }
    bool fits_type = true;
    switch (u->type) {
    case GL_BYTE:
        fits_type = kind == JS_I8;
        break;
    case GL_UNSIGNED_BYTE:
        fits_type = kind == JS_U8 || kind == JS_U8C;
        break;
    case GL_SHORT:
        fits_type = kind == JS_I16;
        break;
    case GL_UNSIGNED_SHORT:
    case GL_UNSIGNED_SHORT_5_6_5:
    case GL_UNSIGNED_SHORT_5_5_5_1:
    case GL_UNSIGNED_SHORT_4_4_4_4:
    case GL_HALF_FLOAT:
    case GL_HALF_FLOAT_OES:
        fits_type = kind == JS_U16;
        break;
    case GL_INT:
        fits_type = kind == JS_I32;
        break;
    case GL_FLOAT:
        fits_type = kind == JS_F32;
        break;
    case GL_FLOAT_32_UNSIGNED_INT_24_8_REV:
        fits_type = false;
        break;
    default:
        fits_type = kind == JS_U32;
        break;
    }
    if (!fits_type) {
        gl_error(gl, GL_INVALID_OPERATION, "the type does not fit the array");
        return false;
    }
    const u64 skip = from * gl_element_bytes(kind);
    if (skip > n) {
        gl_error(gl, GL_INVALID_OPERATION, "srcOffset is too large");
        return false;
    }
    u->data = p + skip;
    u->n    = n - skip;
    if (!u->data)
        u->data = (const u8*)"";
    return true;
}

/**
 * Take the bytes of the buffer for unpacking.
 * @param gl (GL*)
 * @param u (Upload*)
 * @param at (i64)
 * @return (bool)
 */
static bool from_buffer(GL* gl, Upload* u, i64 at) {
    const GLBuffer* b = gl->b_unpack;
    if (!b || at < 0 || at > b->size || at % MAX(gl_type_bytes(u->type), 1)) {
        gl_error(gl, b && at >= 0 && at <= b->size ? GL_INVALID_OPERATION : GL_INVALID_VALUE,
                 "bad offset in the buffer for unpacking");
        return false;
    }
    if (!gl_buffer_apart(gl, b))
        return false;
    gl_use(gl);
    const u64 n = (u64)(b->size - at);
    gpu_put(gl->share->gpu, GPU_BUFFER_READ,
            &(GpuBuffer){.from = b->h.id, .from_at = (u64)at, .size = n}, sizeof(GpuBuffer), NULL,
            0);
    u->data = gl_wait(gl, n);
    u->n    = n;
    gl_check_lost();
    return u->data != NULL;
}

/**
 * Fail for pixels from script while a buffer for unpacking is bound, or the other way round.
 * @param gl (GL*)
 * @param from_a_buffer (bool)
 * @return (bool)
 */
static bool unpack_state(GL* gl, bool from_a_buffer) {
    if (!!gl->b_unpack == from_a_buffer)
        return true;
    gl_error(gl, GL_INVALID_OPERATION, "a buffer for unpacking is bound, or it is not");
    return false;
}

#define I(k) (w->a[k].i)
#define U(k) (w->a[k].u)

/**
 * texImage2D(target, level, internalformat, format, type, source) and the same for a part.
 * @param w (WCall*)
 * @param gl (GL*)
 * @param sub (bool)
 * @return (JSValue)
 */
static JSValue picture_2d(WCall* w, GL* gl, bool sub) {
    const int k = sub ? 4 : 3;
    Upload u    = {.target   = U(0),
                   .level    = I(1),
                   .internal = sub ? 0 : (u32)I(2),
                   .x        = sub ? I(2) : 0,
                   .y        = sub ? I(3) : 0,
                   .d        = 1,
                   .format   = U(k),
                   .type     = U(k + 1),
                   .sub      = sub};
    return unpack_state(gl, false) ? from_picture(w, gl, &u, &w->a[k + 2], false) : JS_UNDEFINED;
}

/**
 * Read the numbers of a call with a size: target, level, then either the internal format or a
 * place, then the size, the border of an image, format and type.
 * @param w (WCall*)
 * @param gl (GL*)
 * @param u (Upload*)
 * @param sub (bool)
 * @param three (bool)
 * @param next (int*)
 * @return (bool)
 */
static bool sized_args(WCall* w, GL* gl, Upload* u, bool sub, bool three, int* next) {
    int k = 2;
    *u    = (Upload){.target = U(0), .level = I(1), .sub = sub, .three = three, .d = 1};
    if (sub) {
        u->x = I(k++);
        u->y = I(k++);
        if (three)
            u->z = I(k++);
    } else {
        u->internal = (u32)I(k++);
    }
    u->w = I(k++);
    u->h = I(k++);
    if (three)
        u->d = I(k++);
    const i32 border = sub ? 0 : I(k++);
    u->format        = U(k++);
    u->type          = U(k++);
    *next            = k;
    if (!border)
        return true;
    gl_error(gl, GL_INVALID_VALUE, "border must be 0");
    return false;
}

/**
 * The calls that take their pixels from an array of script; at: where in it, in elements.
 * @param w (WCall*)
 * @param gl (GL*)
 * @param sub (bool)
 * @param three (bool)
 * @param offset (bool)
 * @return (JSValue)
 */
static JSValue array_call(WCall* w, GL* gl, bool sub, bool three, bool offset) {
    Upload u;
    int k;
    if (!sized_args(w, gl, &u, sub, three, &k) || !unpack_state(gl, false))
        return JS_UNDEFINED;
    if (from_view(gl, &u, &w->a[k], offset && w->argc > k + 1 ? w->a[k + 1].ul : 0)) {
        if (sub && !u.data)
            gl_error(gl, GL_INVALID_VALUE, "no pixels");
        else if (three && u.data && (gl->unpack.flip || gl->unpack.premultiply))
            gl_error(gl, GL_INVALID_OPERATION, "arrays with depth cannot be flipped or multiplied");
        else
            image(gl, &u);
    }
    return JS_UNDEFINED;
}

/**
 * The calls that take their pixels from a buffer.
 * @param w (WCall*)
 * @param gl (GL*)
 * @param sub (bool)
 * @param three (bool)
 * @return (JSValue)
 */
static JSValue buffer_call(WCall* w, GL* gl, bool sub, bool three) {
    Upload u;
    int k;
    if (gl->unpack.flip || gl->unpack.premultiply) {
        gl_error(gl, GL_INVALID_OPERATION, "pixels of a buffer cannot be flipped or multiplied");
        return JS_UNDEFINED;
    }
    if (sized_args(w, gl, &u, sub, three, &k) && unpack_state(gl, true) &&
        from_buffer(gl, &u, w->a[k].l))
        image(gl, &u);
    return JS_UNDEFINED;
}

/**
 * The calls that take a picture and a size.
 * @param w (WCall*)
 * @param gl (GL*)
 * @param sub (bool)
 * @param three (bool)
 * @return (JSValue)
 */
static JSValue sized_picture(WCall* w, GL* gl, bool sub, bool three) {
    Upload u;
    int k;
    if (!sized_args(w, gl, &u, sub, three, &k) || !unpack_state(gl, false))
        return JS_UNDEFINED;
    return from_picture(w, gl, &u, &w->a[k], true);
}

WEB_OP(WebGLRenderingContextOverloads, texImage2D) {
    GL_BEGIN(JS_UNDEFINED);
    return w->overload ? picture_2d(w, gl, false) : array_call(w, gl, false, false, false);
}

WEB_OP(WebGLRenderingContextOverloads, texSubImage2D) {
    GL_BEGIN(JS_UNDEFINED);
    return w->overload ? picture_2d(w, gl, true) : array_call(w, gl, true, false, false);
}

/**
 * The five ways to call texImage2D and texSubImage2D in WebGL 2.
 * @param w (WCall*)
 * @param sub (bool)
 * @return (JSValue)
 */
static JSValue image_2d_2(WCall* w, bool sub) {
    GL_BEGIN(JS_UNDEFINED);
    switch (w->overload) {
    case 0:
        return array_call(w, gl, sub, false, false);
    case 1:
        return picture_2d(w, gl, sub);
    case 2:
        return buffer_call(w, gl, sub, false);
    case 3:
        return sized_picture(w, gl, sub, false);
    default:
        return array_call(w, gl, sub, false, true);
    }
}

WEB_OP(WebGL2RenderingContextOverloads, texImage2D) { return image_2d_2(w, false); }

WEB_OP(WebGL2RenderingContextOverloads, texSubImage2D) { return image_2d_2(w, true); }

/**
 * The ways to call texImage3D and texSubImage3D.
 * @param w (WCall*)
 * @param sub (bool)
 * @return (JSValue)
 */
static JSValue image_3d(WCall* w, bool sub) {
    GL_BEGIN(JS_UNDEFINED);
    switch (w->overload) {
    case 0:
        return buffer_call(w, gl, sub, true);
    case 1:
        return sized_picture(w, gl, sub, true);
    default:
        return array_call(w, gl, sub, true, sub || w->overload == 3);
    }
}

WEB_OP(WebGL2RenderingContextBase, texImage3D) { return image_3d(w, false); }

WEB_OP(WebGL2RenderingContextBase, texSubImage3D) { return image_3d(w, true); }

/**
 * Tell whether a part of a compressed level consists of whole blocks, or goes to its edge.
 * @param u (const Upload*)
 * @param l (const GLLevel*)
 * @return (bool)
 */
static bool whole_blocks(const Upload* u, const GLLevel* l) {
    return u->x % 4 == 0 && u->y % 4 == 0 && (u->w % 4 == 0 || u->x + u->w == l->w) &&
           (u->h % 4 == 0 || u->y + u->h == l->h);
}

/**
 * Check that a part of a compressed texture is there and can be replaced.
 * @param gl (GL*)
 * @param u (const Upload*)
 * @param t (const GLTexture*)
 * @param face (int)
 * @return (bool)
 */
static bool check_compressed_part(GL* gl, const Upload* u, const GLTexture* t, int face) {
    const GLLevel* l = &t->level[face][u->level];
    if (!check_part(gl, u, t, face))
        return false;
    if (l->f == u->f && whole_blocks(u, l))
        return true;
    gl_error(gl, GL_INVALID_OPERATION, "the texture has another format, or a block is cut");
    return false;
}

/**
 * Do compressedTexImage and compressedTexSubImage.
 * @param gl (GL*)
 * @param u (Upload*)
 * @return (void)
 */
static void compressed_image(GL* gl, Upload* u) {
    int face;
    GLTexture* t = gl_bound_texture(gl, u->target, &face);
    if (!t)
        return;
    u->f = gl_format_compressed(gl, u->internal);
    if (!u->f) {
        gl_error(gl, GL_INVALID_ENUM, "invalid compressed format");
        return;
    }
    if (!check_size(gl, u, t) || (u->sub && !check_compressed_part(gl, u, t, face)))
        return;
    const size_t row = (size_t)((u->w + 3) / 4) * u->f->bytes, all = row * (size_t)((u->h + 3) / 4);
    if (all * (size_t)u->d != u->n) {
        gl_error(gl, GL_INVALID_VALUE, "length of ArrayBufferView is not correct for dimensions");
        return;
    }
    if (t->shape == GLSL_3D || (!u->sub && t->immutable)) {
        gl_error(gl, GL_INVALID_OPERATION, "this part or texture cannot be compressed");
        return;
    }
    const bool whole = !(((i64)u->w << u->level | (i64)u->h << u->level) % 4);
    if (!u->sub && !whole && u->f->mtl < 170) {
        gl_error(gl, GL_INVALID_OPERATION, "width or height is not a multiple of 4");
        return;
    }
    gl_use(gl);
    if (!u->sub && (!(u->w && u->h && u->d) || stray(t, u->f, u->level, u->w, u->h, u->d))) {
        set_level(gl, t, face, u->level, u->w, u->h, u->d, u->f);
        return;
    }
    if (u->sub ? !gl_level_stored(t, u->level, face)
               : !need_level(gl, t, u->f, u->level, u->w, u->h, u->d, true))
        return;
    for (i32 k = 0; k < u->d && all; k++)
        gpu_put(gl->share->gpu, GPU_TEXTURE_PUT,
                &(GpuRegion){.id          = t->h.id,
                             .level       = (u32)u->level,
                             .x           = (u32)u->x,
                             .y           = (u32)u->y,
                             .z           = (u32)(t->shape == GLSL_CUBE ? face : u->z + k),
                             .w           = (u32)u->w,
                             .h_          = (u32)u->h,
                             .d           = 1,
                             .row_bytes   = (u32)row,
                             .image_bytes = (u32)all},
                sizeof(GpuRegion), u->data + (size_t)k * all, all);
    if (!u->sub)
        set_level(gl, t, face, u->level, u->w, u->h, u->d, u->f);
}

/**
 * Read the arguments of a compressed call; the data is in a view, or in a buffer.
 * @param w (WCall*)
 * @param sub (bool)
 * @param three (bool)
 * @param buffer (bool)
 * @return (JSValue)
 */
static JSValue compressed_call(WCall* w, bool sub, bool three, bool buffer) {
    GL_BEGIN(JS_UNDEFINED);
    int k    = 2;
    Upload u = {.target = U(0), .level = I(1), .sub = sub, .three = three, .d = 1};
    if (sub) {
        u.x = I(k++);
        u.y = I(k++);
        if (three)
            u.z = I(k++);
    } else {
        u.internal = U(k++);
    }
    u.w = I(k++);
    u.h = I(k++);
    if (three)
        u.d = I(k++);
    const i32 border = sub ? 0 : I(k++);
    if (sub)
        u.internal = U(k++);
    if (border) {
        gl_error(gl, GL_INVALID_VALUE, "border must be 0");
        return JS_UNDEFINED;
    }
    if (gl->webgl2 && !unpack_state(gl, buffer))
        return JS_UNDEFINED;
    u8* p;
    size_t n;
    JSArrayType kind;
    if (buffer) {
        const i32 size = I(k);
        u.type         = GL_UNSIGNED_BYTE;
        if (size < 0 || !from_buffer(gl, &u, w->a[k + 1].l))
            return JS_UNDEFINED;
        if ((size_t)size > u.n) {
            gl_error(gl, GL_INVALID_OPERATION, "the buffer is too small");
            return JS_UNDEFINED;
        }
        u.n = (size_t)size;
    } else if (gl_bytes(w->a[k].v, &p, &n, &kind)) {
        const u64 one = gl_element_bytes(kind), skip = gl->webgl2 ? w->a[k + 1].ul * one : 0;
        const u64 length = gl->webgl2 && w->a[k + 2].u ? w->a[k + 2].u * one : n - MIN(skip, n);
        if (skip > n || length > n - skip) {
            gl_error(gl, GL_INVALID_VALUE, "srcOffset or length is too large");
            return JS_UNDEFINED;
        }
        u.data = p + skip;
        u.n    = length;
    } else {
        gl_error(gl, GL_INVALID_VALUE, "no data");
        return JS_UNDEFINED;
    }
    compressed_image(gl, &u);
    return JS_UNDEFINED;
}

WEB_OP(WebGLRenderingContextOverloads, compressedTexImage2D) {
    return compressed_call(w, false, false, false);
}

WEB_OP(WebGLRenderingContextOverloads, compressedTexSubImage2D) {
    return compressed_call(w, true, false, false);
}

WEB_OP(WebGL2RenderingContextOverloads, compressedTexImage2D) {
    return compressed_call(w, false, false, !w->overload);
}

WEB_OP(WebGL2RenderingContextOverloads, compressedTexSubImage2D) {
    return compressed_call(w, true, false, !w->overload);
}

WEB_OP(WebGL2RenderingContextBase, compressedTexImage3D) {
    return compressed_call(w, false, true, !w->overload);
}

WEB_OP(WebGL2RenderingContextBase, compressedTexSubImage3D) {
    return compressed_call(w, true, true, !w->overload);
}

/**
 * Check what texStorage was asked for.
 * @param gl (GL*)
 * @param t (const GLTexture*)
 * @param f (const GLFormat*)
 * @param levels (i32)
 * @param size (const i32[3])
 * @return (bool)
 */
static bool check_storage(GL* gl, const GLTexture* t, const GLFormat* f, i32 levels,
                          const i32 size[3]) {
    const i32 side = t->shape == GLSL_3D ? GL_SIDE_3D_MAX : GL_SIDE_MAX;
    if (levels < 1 || size[0] < 1 || size[1] < 1 || size[2] < 1 || size[0] > side ||
        size[1] > side || size[2] > GL_SIDE_3D_MAX ||
        (t->shape == GLSL_CUBE && size[0] != size[1])) {
        gl_error(gl, GL_INVALID_VALUE, "size out of range");
        return false;
    }
    const bool flat = f->flags & GLF_COMPRESSED || f->format == GL_DEPTH_COMPONENT ||
                      f->format == GL_DEPTH_STENCIL;
    if (t->immutable || (flat && t->shape == GLSL_3D) ||
        levels > full_levels(size[0], size[1], t->shape == GLSL_3D ? size[2] : 1)) {
        gl_error(gl, GL_INVALID_OPERATION, "the texture has its size, or cannot have this one");
        return false;
    }
    return true;
}

/**
 * Do texStorage2D and texStorage3D.
 * @param w (WCall*)
 * @param three (bool)
 * @return (JSValue)
 */
static JSValue storage(WCall* w, bool three) {
    GL_BEGIN(JS_UNDEFINED);
    const i32 levels = I(1), size[3] = {I(3), I(4), three ? I(5) : 1};
    GLTexture* t = target_fits(gl, U(0), three) ? gl_bound_texture(gl, U(0), NULL) : NULL;
    if (!t)
        return JS_UNDEFINED;
    const GLFormat* f = gl_format_sized(gl, U(2));
    if (!f)
        f = gl_format_compressed(gl, U(2));
    if (!f) {
        gl_error(gl, GL_INVALID_ENUM, "invalid format");
        return JS_UNDEFINED;
    }
    if (!check_storage(gl, t, f, levels, size))
        return JS_UNDEFINED;
    gl_use(gl);
    gl_free_id(&t->h);
    if (!make_storage(gl, t, f, size, levels, true))
        return JS_UNDEFINED;
    t->immutable        = true;
    t->immutable_levels = levels;
    memset(t->level, 0, sizeof t->level);
    for (int face = 0; face < (t->shape == GLSL_CUBE ? 6 : 1); face++)
        for (i32 i = 0; i < levels; i++)
            set_level(gl, t, face, i, MAX(size[0] >> i, 1), MAX(size[1] >> i, 1),
                      t->shape == GLSL_3D ? MAX(size[2] >> i, 1) : size[2], f);
    return JS_UNDEFINED;
}

WEB_OP(WebGL2RenderingContextBase, texStorage2D) { return storage(w, false); }

WEB_OP(WebGL2RenderingContextBase, texStorage3D) { return storage(w, true); }

/**
 * Tell whether a level can be made smaller: its format is one that is mixed and drawn into.
 * @param gl (const GL*)
 * @param l (const GLLevel*)
 * @return (bool)
 */
static bool shrinks(const GL* gl, const GLLevel* l) {
    const GLFormat* f = l->f;
    const bool odd    = (l->w & (l->w - 1)) || (l->h & (l->h - 1));
    if (!l->w || !l->h || (!gl->webgl2 && (odd || f->flags & GLF_SRGB)))
        return false;
    if (f->flags & GLF_COMPRESSED || f->base != GL_BASE_FLOAT || f->bits[4] || f->bits[5] ||
        f->mtl == 93)
        return false;
    if (!gl_format_sized(gl, f->internal))
        return true;
    const bool mixed =
        f->flags & GLF_FILTER || (f->type == GL_FLOAT && gl_has(gl, GLX_FLOAT_LINEAR));
    return mixed && f->flags & GLF_RENDER;
}

WEB_OP(WebGLRenderingContextBase, generateMipmap) {
    GL_BEGIN(JS_UNDEFINED);
    GLTexture* t = gl_bound_texture(gl, U(0), NULL);
    if (!t)
        return JS_UNDEFINED;
    const i32 base       = MIN(t->base, (t->immutable ? t->immutable_levels : GL_LEVELS) - 1);
    const GLLevel* first = &t->level[0][base];
    const GLFormat* f    = first->f;
    if (!f || !shrinks(gl, first) || !levels_fit(t, base, base)) {
        gl_error(gl, GL_INVALID_OPERATION, "this texture cannot have smaller levels made");
        return JS_UNDEFINED;
    }
    gl_use(gl);
    const int all = full_levels(first->w, first->h, t->shape == GLSL_3D ? first->d : 1);
    if (!t->immutable && t->levels < base + all &&
        !make_storage(
            gl, t, f, t->storage,
            full_levels(t->storage[0], t->storage[1], t->shape == GLSL_3D ? t->storage[2] : 1),
            true))
        return JS_UNDEFINED;
    const i32 last = MAX(MIN(base + all - 1, MIN(t->top, t->levels - 1)), base);
    gpu_put(gl->share->gpu, GPU_MIPMAPS,
            &(GpuFree){.id = t->h.id, .levels = (u32)base | (u32)last << 8}, sizeof(GpuFree), NULL,
            0);
    for (int face = 0; face < (t->shape == GLSL_CUBE ? 6 : 1); face++)
        for (i32 i = base + 1; i <= last && i < GL_LEVELS; i++)
            set_level(gl, t, face, i, MAX(first->w >> (i - base), 1),
                      MAX(first->h >> (i - base), 1),
                      t->shape == GLSL_3D ? MAX(first->d >> (i - base), 1) : first->d, f);
    return JS_UNDEFINED;
}

/**
 * Copy a part of what reading reads into a level.
 * @param gl (GL*)
 * @param v (const GLView*)
 * @param t (const GLTexture*)
 * @param face (int)
 * @param u (const Upload*)
 * @param sx (i32)
 * @param sy (i32)
 * @return (void)
 */
static void copy_in(GL* gl, const GLView* v, const GLTexture* t, int face, const Upload* u, i32 sx,
                    i32 sy) {
    i32 x = u->x, y = u->y, w = u->w, h = u->h;
    if ((i64)sx + w <= 0 || (i64)sy + h <= 0)
        return;
    if (sx < 0) {
        w += sx;
        x -= sx;
        sx = 0;
    }
    if (sy < 0) {
        h += sy;
        y -= sy;
        sy = 0;
    }
    w = (i32)MIN((i64)w, (i64)v->w - sx);
    h = (i32)MIN((i64)h, (i64)v->h - sy);
    if (w <= 0 || h <= 0)
        return;
    const GLFormat* to = t->holds;
    const bool plain   = v->f->mtl == to->mtl && v->f->look == to->look;
    GpuCopy c          = {.from       = v->id,
                          .from_level = v->level,
                          .from_z     = v->z,
                          .to         = t->h.id,
                          .to_level   = (u32)u->level,
                          .to_z       = (u32)(t->shape == GLSL_CUBE ? face : u->z),
                          .sx         = sx,
                          .sy         = sy,
                          .x          = x,
                          .y          = y,
                          .w          = (u32)w,
                          .h_         = (u32)h,
                          .clip       = {(u32)x, (u32)y, (u32)w, (u32)h},
                          .base       = to->base,
                          .mask       = 15};
    const f32 rect[8]  = {(f32)sx, (f32)sy, (f32)(sx + w), (f32)(sy + h),
                          (f32)x,  (f32)y,  (f32)(x + w),  (f32)(y + h)};
    memcpy(c.rect, rect, sizeof rect);
    c.look = to->look == GLL_ALPHA                          ? 2
             : to->look == GLL_LUMINANCE_ALPHA              ? 3
             : to->look == GLL_RGB || v->f->look == GLL_RGB ? 1
                                                            : 0;
    gpu_put(gl->share->gpu, plain ? GPU_TEXTURE_COPY : GPU_TEXTURE_DRAW, &c, sizeof c, NULL, 0);
}

/**
 * Tell whether the channels of a framebuffer are enough for a texture.
 * @param from (const GLFormat*)
 * @param to (const GLFormat*)
 * @return (bool)
 */
static bool enough(const GLFormat* from, const GLFormat* to) {
    const bool alpha = to->look == GLL_ALPHA || to->look == GLL_LUMINANCE_ALPHA ||
                       (to->look == GLL_RGBA && to->bits[3]);
    if (to->flags & GLF_COMPRESSED || to->bits[4] || to->bits[5] || to->mtl == 93)
        return false;
    if (to->type == GL_BYTE && to->base == GL_BASE_FLOAT && from != to)
        return false;
    if (from->base != to->base || (alpha && !from->bits[3]) || (to->bits[1] && !from->bits[1]) ||
        (to->bits[2] && !from->bits[2]))
        return false;
    return from->format != GL_DEPTH_COMPONENT && from->format != GL_DEPTH_STENCIL;
}

/**
 * Tell whether the channels that two formats share have the same number of bits: a texture whose
 * size script names has to be as the framebuffer is.
 * @param from (const GLFormat*)
 * @param to (const GLFormat*)
 * @return (bool)
 */
static bool same_bits(const GLFormat* from, const GLFormat* to) {
    for (int i = 0; i < 4; i++)
        if (to->bits[i] && from->bits[i] != to->bits[i])
            return false;
    return true;
}

/**
 * Return the format of a texture that is made from a framebuffer; NULL, with an error, for none.
 * @param gl (GL*)
 * @param internal (u32)
 * @param v (const GLView*)
 * @return (const GLFormat*)
 */
static const GLFormat* copy_format(GL* gl, u32 internal, const GLView* v) {
    u32 error;
    const GLFormat* sized = gl_format_sized(gl, internal);
    const GLFormat* f     = gl->webgl2 && sized
                                ? sized
                                : gl_format_of(gl, internal, internal, GL_UNSIGNED_BYTE, &error);
    if (!f || f->flags & GLF_COMPRESSED) {
        gl_error(gl, GL_INVALID_ENUM, "invalid internal format");
        return NULL;
    }
    if (!v->f || sized || v->f->mtl != 115 || f->base != GL_BASE_FLOAT)
        return f;
    const GLFormat* half = gl_format_of(gl, internal, internal, GL_HALF_FLOAT_OES, &error);
    return half ? half : f;
}

/**
 * Do copyTexImage2D and the calls for parts.
 * @param gl (GL*)
 * @param u (Upload*)
 * @param sx (i32)
 * @param sy (i32)
 * @return (void)
 */
static void copy_call(GL* gl, Upload* u, i32 sx, i32 sy) {
    int face;
    GLTexture* t = gl_bound_texture(gl, u->target, &face);
    if (!t || !check_size(gl, u, t) || (u->sub && !check_part(gl, u, t, face)))
        return;
    if (!gl_fbo_check(gl, gl->read_fb))
        return;
    gl_use(gl);
    const GLView v    = gl_view_read(gl);
    const GLFormat* f = u->sub ? t->level[face][u->level].f : copy_format(gl, u->internal, &v);
    if (!f)
        return;
    const bool exact = !u->sub && gl->webgl2 && gl_format_sized(gl, u->internal);
    if (!v.f || !enough(v.f, f) || (!u->sub && t->immutable) || (exact && !same_bits(v.f, f))) {
        gl_error(gl, GL_INVALID_OPERATION, "the framebuffer has not what the texture needs");
        return;
    }
    if (v.t == t && v.level == (u32)u->level && v.z == (u32)(t->shape == GLSL_CUBE ? face : u->z)) {
        gl_error(gl, GL_INVALID_OPERATION, "the texture is read and written");
        return;
    }
    u->f = f;
    if (!u->sub) {
        if (!fill_level(gl, t, face, u))
            return;
        set_level(gl, t, face, u->level, u->w, u->h, 1, f);
    }
    if (gl_level_stored(t, u->level, face))
        copy_in(gl, &v, t, face, u, sx, sy);
}

WEB_OP(WebGLRenderingContextBase, copyTexImage2D) {
    GL_BEGIN(JS_UNDEFINED);
    Upload u = {.target = U(0), .level = I(1), .internal = U(2), .w = I(5), .h = I(6), .d = 1};
    if (I(7))
        gl_error(gl, GL_INVALID_VALUE, "border must be 0");
    else
        copy_call(gl, &u, I(3), I(4));
    return JS_UNDEFINED;
}

WEB_OP(WebGLRenderingContextBase, copyTexSubImage2D) {
    GL_BEGIN(JS_UNDEFINED);
    Upload u = {.target = U(0),
                .level  = I(1),
                .x      = I(2),
                .y      = I(3),
                .w      = I(6),
                .h      = I(7),
                .d      = 1,
                .sub    = true};
    copy_call(gl, &u, I(4), I(5));
    return JS_UNDEFINED;
}

WEB_OP(WebGL2RenderingContextBase, copyTexSubImage3D) {
    GL_BEGIN(JS_UNDEFINED);
    Upload u = {.target = U(0),
                .level  = I(1),
                .x      = I(2),
                .y      = I(3),
                .z      = I(4),
                .w      = I(7),
                .h      = I(8),
                .d      = 1,
                .sub    = true,
                .three  = true};
    copy_call(gl, &u, I(5), I(6));
    return JS_UNDEFINED;
}
