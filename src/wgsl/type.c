#include "internal.h"

enum { TYPES_MAX = 20000, NESTING_MAX = 15 };

/* clang-format off */
const Texel wgsl_texels[] = {
    {"rgba8unorm", TY_F32, false},   {"rgba8snorm", TY_F32, false},  {"rgba8uint", TY_U32, false},
    {"rgba8sint", TY_I32, false},    {"rgba16unorm", TY_F32, false}, {"rgba16snorm", TY_F32, false},
    {"rgba16uint", TY_U32, false},   {"rgba16sint", TY_I32, false},  {"rgba16float", TY_F32, false},
    {"rg8unorm", TY_F32, false},     {"rg8snorm", TY_F32, false},    {"rg8uint", TY_U32, false},
    {"rg8sint", TY_I32, false},      {"rg16unorm", TY_F32, false},   {"rg16snorm", TY_F32, false},
    {"rg16uint", TY_U32, false},     {"rg16sint", TY_I32, false},    {"rg16float", TY_F32, false},
    {"r32uint", TY_U32, true},       {"r32sint", TY_I32, true},      {"r32float", TY_F32, true},
    {"rg32uint", TY_U32, false},     {"rg32sint", TY_I32, false},    {"rg32float", TY_F32, false},
    {"rgba32uint", TY_U32, false},   {"rgba32sint", TY_I32, false},  {"rgba32float", TY_F32, false},
    {"bgra8unorm", TY_F32, false},   {"r8unorm", TY_F32, false},     {"r8snorm", TY_F32, false},
    {"r8uint", TY_U32, false},       {"r8sint", TY_I32, false},      {"r16unorm", TY_F32, false},
    {"r16snorm", TY_F32, false},     {"r16uint", TY_U32, false},     {"r16sint", TY_I32, false},
    {"r16float", TY_F32, false},     {"rgb10a2unorm", TY_F32, false}, {"rgb10a2uint", TY_U32, false},
    {"rg11b10ufloat", TY_F32, false}};
/* clang-format on */
const size_t wgsl_ntexels = ARRAY_LEN(wgsl_texels);

/**
 * Return the one type that is like t, which is copied if there is none yet.
 * @param m (WgslModule*)
 * @param t (const Type*)
 * @return (const Type*)
 */
static const Type* intern(WgslModule* m, const Type* t) {
    m->work += m->types.n;
    for (size_t i = 0; i < m->types.n; i++) {
        const Type* o = m->types.p[i];
        if (o->kind == t->kind && o->of == t->of && o->n == t->n && o->rows == t->rows &&
            o->space == t->space && o->access == t->access && o->dim == t->dim &&
            o->texel == t->texel && o->depth == t->depth && o->multisampled == t->multisampled &&
            o->compare == t->compare && o->count == t->count && o->late == t->late && o->s == t->s)
            return o;
    }
    if (m->types.n >= TYPES_MAX || m->work > WORK_MAX)
        wgsl_fail(m, m->at, "too many types");
    Type* n = arena_new(&m->mem, Type);
    *n      = *t;
    vec_push(&m->types, n);
    return n;
}

/**
 * Return a type without parts.
 * @param m (WgslModule*)
 * @param k (TypeKind)
 * @return (const Type*)
 */
const Type* ty_of(WgslModule* m, TypeKind k) {
    const bool value = k >= TY_BOOL && k <= TY_F16;
    const bool open  = k == TY_BOOL || k == TY_AINT || k == TY_AFLOAT;
    return intern(m, &(Type){.kind          = (u8)k,
                             .constructible = value,
                             .shareable     = value && !open,
                             .has_bool      = k == TY_BOOL,
                             .size          = k == TY_F16 ? 2
                                              : value     ? 4
                                                          : 0,
                             .align         = k == TY_F16 ? 2
                                              : value     ? 4
                                                          : 0});
}

/**
 * Return a vector.
 * @param m (WgslModule*)
 * @param of (const Type*)
 * @param n (int)
 * @return (const Type*)
 */
const Type* ty_vec(WgslModule* m, const Type* of, int n) {
    return intern(m, &(Type){.kind          = TY_VEC,
                             .n             = (u8)n,
                             .of            = of,
                             .constructible = true,
                             .shareable     = of->shareable,
                             .has_bool      = of->has_bool,
                             .size          = of->size * (u64)n,
                             .align         = of->size * (n == 2 ? 2 : 4)});
}

/**
 * Return a matrix.
 * @param m (WgslModule*)
 * @param of (const Type*)
 * @param cols (int)
 * @param rows (int)
 * @return (const Type*)
 */
const Type* ty_mat(WgslModule* m, const Type* of, int cols, int rows) {
    const u64 column = of->size * (rows == 2 ? 2 : 4);
    return intern(m, &(Type){.kind          = TY_MAT,
                             .n             = (u8)cols,
                             .rows          = (u8)rows,
                             .of            = of,
                             .constructible = true,
                             .shareable     = of->shareable,
                             .size          = column * (u64)cols,
                             .align         = column});
}

/**
 * Return a type of the same shape with other numbers in it.
 * @param m (WgslModule*)
 * @param like (const Type*)
 * @param of (const Type*)
 * @return (const Type*)
 */
const Type* ty_shape(WgslModule* m, const Type* like, const Type* of) {
    return like->kind == TY_VEC   ? ty_vec(m, of, like->n)
           : like->kind == TY_MAT ? ty_mat(m, of, like->n, like->rows)
                                  : of;
}

/**
 * Return an array. count 0 and no late: it has as many elements as there is memory.
 * @param m (WgslModule*)
 * @param of (const Type*)
 * @param count (u32)
 * @param late (Expr*)
 * @param tok (u32)
 * @return (const Type*)
 */
const Type* ty_array(WgslModule* m, const Type* of, u32 count, Expr* late, u32 tok) {
    if (of->kind > TY_ATOMIC || of->kind == TY_VOID || of->endless || of->sized_late)
        wgsl_fail(m, tok, "an array cannot have elements of this type");
    if (of->nesting + 1 > NESTING_MAX)
        wgsl_fail(m, tok, "this type is nested too deeply");
    const u64 stride = (of->size + of->align - 1) / of->align * of->align;
    if (stride * count > UINT32_MAX)
        wgsl_fail(m, tok, "this array is too large");
    return intern(m, &(Type){.kind          = TY_ARRAY,
                             .of            = of,
                             .count         = count,
                             .late          = late,
                             .constructible = of->constructible && count,
                             .shareable     = of->shareable && !late,
                             .has_atomic    = of->has_atomic,
                             .has_bool      = of->has_bool,
                             .endless       = !count && !late,
                             .sized_late    = late != NULL,
                             .nesting       = (u8)(of->nesting + 1),
                             .size          = stride * MAX(count, 1),
                             .align         = of->align});
}

/**
 * Return an atomic number.
 * @param m (WgslModule*)
 * @param of (const Type*)
 * @return (const Type*)
 */
const Type* ty_atomic(WgslModule* m, const Type* of) {
    return intern(m, &(Type){.kind       = TY_ATOMIC,
                             .of         = of,
                             .shareable  = true,
                             .has_atomic = true,
                             .size       = 4,
                             .align      = 4});
}

/**
 * Return a pointer, or a reference: what a variable is before it is read.
 * @param m (WgslModule*)
 * @param ref (bool)
 * @param of (const Type*)
 * @param space (Space)
 * @param access (WgslAccess)
 * @return (const Type*)
 */
const Type* ty_pointer(WgslModule* m, bool ref, const Type* of, Space space, WgslAccess access) {
    return intern(
        m,
        &(Type){.kind = ref ? TY_REF : TY_PTR, .of = of, .space = (u8)space, .access = (u8)access});
}

/**
 * Lay out a struct whose members have their types, and return its type.
 * @param m (WgslModule*)
 * @param s (Struct*)
 * @param tok (u32)
 * @return (const Type*)
 */
const Type* ty_struct(WgslModule* m, Struct* s, u32 tok) {
    Type t = {.kind = TY_STRUCT, .s = s, .constructible = true, .shareable = true, .align = 1};
    u64 at = 0;
    for (u32 i = 0; i < s->n; i++) {
        Member* x        = &s->m[i];
        const u64 align  = MAX(x->align, x->t->align);
        const u64 size   = MAX(x->size, x->t->size);
        const bool array = x->t->kind == TY_ARRAY;
        if (x->t->endless && (i + 1 < s->n || !array))
            wgsl_fail(m, x->tok, "only the last member can be an array without a length");
        at        = (at + align - 1) / align * align;
        x->offset = (u32)at;
        x->align  = (u32)align;
        x->size   = (u32)size;
        at += size;
        if (at > UINT32_MAX / 2)
            wgsl_fail(m, x->tok, "this struct is too large");
        t.align   = MAX(t.align, align);
        t.nesting = MAX(t.nesting, (u8)(x->t->nesting + 1));
        t.constructible &= x->t->constructible;
        t.shareable &= x->t->shareable;
        t.has_atomic |= x->t->has_atomic;
        t.has_bool |= x->t->has_bool;
        t.endless |= x->t->endless;
        if (x->t->sized_late)
            wgsl_fail(m, x->tok, "the length of this array has to be known here");
    }
    if (t.nesting > NESTING_MAX)
        wgsl_fail(m, tok, "this type is nested too deeply");
    t.size = (at + t.align - 1) / t.align * t.align;
    return intern(m, &t);
}

/**
 * Return a struct that some function of the language gives.
 * @param m (WgslModule*)
 * @param name (const char*) with its types, so that it stands for just one
 * @param a (const Type*)
 * @param an (const char*)
 * @param b (const Type*)
 * @param bn (const char*)
 * @return (const Type*)
 */
const Type* ty_struct_of(WgslModule* m, const char* name, const Type* a, const char* an,
                         const Type* b, const char* bn) {
    for (size_t i = 0; i < m->types.n; i++) {
        const Struct* s = m->types.p[i]->s;
        if (s && s->n == 2 && str_eq(s->name, str_c(name)) && s->m[0].t == a && s->m[1].t == b)
            return m->types.p[i];
    }
    Struct* s = arena_new(&m->mem, Struct);
    s->id     = ++m->ids;
    s->name   = str_c(name);
    s->n      = 2;
    s->m      = arena_array(&m->mem, Member, 2);
    s->m[0]   = (Member){.name = str_c(an), .t = a};
    s->m[1]   = (Member){.name = str_c(bn), .t = b};
    return ty_struct(m, s, m->at);
}

/**
 * Return a texture or a sampler like this one.
 * @param m (WgslModule*)
 * @param like (const Type*)
 * @return (const Type*)
 */
const Type* ty_texture(WgslModule* m, const Type* like) { return intern(m, like); }

/**
 * Write the name of a type as the language has it.
 * @param t (const Type*)
 * @param b (Buf*)
 * @return (void)
 */
void ty_name(const Type* t, Buf* b) {
    static const char* const plain[] = {[TY_VOID]     = "nothing",
                                        [TY_BOOL]     = "bool",
                                        [TY_AINT]     = "abstract-int",
                                        [TY_AFLOAT]   = "abstract-float",
                                        [TY_I32]      = "i32",
                                        [TY_U32]      = "u32",
                                        [TY_F32]      = "f32",
                                        [TY_F16]      = "f16",
                                        [TY_EXTERNAL] = "texture_external"};
    switch ((TypeKind)t->kind) {
    case TY_VEC:
        buf_printf(b, "vec%d<", t->n);
        break;
    case TY_MAT:
        buf_printf(b, "mat%dx%d<", t->n, t->rows);
        break;
    case TY_ARRAY:
        buf_puts(b, S("array<"));
        break;
    case TY_STRUCT:
        buf_puts(b, str_cut(t->s->name, 60));
        return;
    case TY_ATOMIC:
        buf_puts(b, S("atomic<"));
        break;
    case TY_PTR:
        buf_puts(b, S("ptr<"));
        break;
    case TY_REF:
        ty_name(t->of, b);
        return;
    case TY_SAMPLER:
        buf_puts(b, t->compare ? S("sampler_comparison") : S("sampler"));
        return;
    case TY_TEXTURE:
        buf_puts(b, t->depth ? S("texture_depth") : S("texture"));
        return;
    case TY_STORAGE_TEXTURE:
        buf_puts(b, S("texture_storage"));
        return;
    default:
        buf_puts(b, str_c(plain[t->kind]));
        return;
    }
    ty_name(t->of, b);
    if (t->kind == TY_ARRAY && t->count)
        buf_printf(b, ", %u", t->count);
    buf_putc(b, '>');
}

/**
 * Return how many numbers a value has; more than LEAVES_MAX when they are too many to keep.
 * @param t (const Type*)
 * @return (u64)
 */
u64 ty_leaves(const Type* t) {
    u64 n = 0;
    switch ((TypeKind)t->kind) {
    case TY_VEC:
        return t->n;
    case TY_MAT:
        return (u64)t->n * t->rows;
    case TY_ARRAY:
        n = ty_leaves(t->of);
        return n > LEAVES_MAX || !t->count ? LEAVES_MAX + 1 : MIN(n * t->count, LEAVES_MAX + 1);
    case TY_STRUCT:
        for (u32 i = 0; i < t->s->n && n <= LEAVES_MAX; i++)
            n += ty_leaves(t->s->m[i].t);
        return n;
    default:
        return t->kind >= TY_BOOL && t->kind <= TY_F16 ? 1 : LEAVES_MAX + 1;
    }
}

/**
 * Tell whether a type is a number or a boolean.
 * @param t (const Type*)
 * @return (bool)
 */
bool ty_is_scalar(const Type* t) { return t->kind >= TY_BOOL && t->kind <= TY_F16; }

/**
 * Tell whether a type is a number.
 * @param t (const Type*)
 * @return (bool)
 */
bool ty_is_number(const Type* t) { return t->kind >= TY_AINT && t->kind <= TY_F16; }

/**
 * Tell whether a type is a number with a fraction.
 * @param t (const Type*)
 * @return (bool)
 */
bool ty_is_float(const Type* t) {
    return t->kind == TY_AFLOAT || t->kind == TY_F32 || t->kind == TY_F16;
}

/**
 * Tell whether a type is a whole number.
 * @param t (const Type*)
 * @return (bool)
 */
bool ty_is_int(const Type* t) {
    return t->kind == TY_AINT || t->kind == TY_I32 || t->kind == TY_U32;
}

/**
 * Return the scalar that a type consists of, or the type itself.
 * @param t (const Type*)
 * @return (const Type*)
 */
const Type* ty_scalar(const Type* t) {
    while (t->kind == TY_VEC || t->kind == TY_MAT || t->kind == TY_ARRAY)
        t = t->of;
    return t;
}

/**
 * Tell whether a type has numbers that have none yet.
 * @param t (const Type*)
 * @return (bool)
 */
bool ty_is_abstract(const Type* t) {
    t = ty_scalar(t);
    if (t->kind == TY_STRUCT)
        return ty_is_abstract(t->s->m[0].t);
    return t->kind == TY_AINT || t->kind == TY_AFLOAT;
}

/**
 * Return a type with other scalars in it.
 * @param m (WgslModule*)
 * @param t (const Type*)
 * @param of (const Type*)
 * @return (const Type*)
 */
static const Type* rebuild(WgslModule* m, const Type* t, const Type* of) {
    if (t->kind == TY_ARRAY)
        return ty_array(m, rebuild(m, t->of, of), t->count, t->late, m->at);
    return ty_shape(m, t, of);
}

/**
 * Return the type that a value gets when nothing asks for another one.
 * @param m (WgslModule*)
 * @param t (const Type*)
 * @return (const Type*)
 */
const Type* ty_concrete(WgslModule* m, const Type* t) {
    if (!ty_is_abstract(t))
        return t;
    if (t->kind == TY_STRUCT)
        return ty_struct_of(m, t->s->name.p, ty_concrete(m, t->s->m[0].t), t->s->m[0].name.p,
                            ty_concrete(m, t->s->m[1].t), t->s->m[1].name.p);
    return rebuild(m, t, ty_of(m, ty_scalar(t)->kind == TY_AINT ? TY_I32 : TY_F32));
}

/**
 * Tell whether a value of one type becomes one of another by itself.
 * @param from (const Type*)
 * @param to (const Type*)
 * @return (bool)
 */
bool ty_becomes(const Type* from, const Type* to) {
    if (from == to)
        return true;
    if (from->kind == TY_AINT)
        return ty_is_number(to);
    if (from->kind == TY_AFLOAT)
        return ty_is_float(to);
    if (from->kind == TY_STRUCT && to->kind == TY_STRUCT && ty_is_abstract(from))
        return from->s->n == to->s->n && str_eq(from->s->name, to->s->name) &&
               ty_becomes(from->s->m[0].t, to->s->m[0].t) &&
               ty_becomes(from->s->m[1].t, to->s->m[1].t);
    return from->kind == to->kind && from->n == to->n && from->rows == to->rows &&
           from->count == to->count && from->of && to->of && !from->late && !to->late &&
           from->kind >= TY_VEC && from->kind <= TY_ARRAY && ty_becomes(from->of, to->of);
}

/**
 * Return the type that values of two types can both become, or NULL.
 * @param a (const Type*)
 * @param b (const Type*)
 * @return (const Type*)
 */
const Type* ty_common(const Type* a, const Type* b) {
    return ty_becomes(a, b) ? b : ty_becomes(b, a) ? a : NULL;
}
