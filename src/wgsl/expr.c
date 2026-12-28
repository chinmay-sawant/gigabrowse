#include "internal.h"
#include <stdio.h>

/**
 * Fail because a type does not fit.
 * @param m (WgslModule*)
 * @param tok (u32)
 * @param what (const char*)
 * @param got (const Type*)
 * @param wanted (const Type*) NULL: nothing special
 * @return (void)
 */
static _Noreturn void mismatch(WgslModule* m, u32 tok, const char* what, const Type* got,
                               const Type* wanted) {
    Buf b = {0};
    char text[200];
    ty_name(got, &b);
    if (wanted) {
        buf_puts(&b, S("' where '"));
        ty_name(wanted, &b);
        buf_puts(&b, S("' is needed"));
    } else {
        buf_putc(&b, '\'');
    }
    snprintf(text, sizeof text, STR_FMT, STR_ARG(buf_str(&b)));
    buf_free(&b);
    wgsl_fail(m, tok, "%s: '%s", what, text);
}

/**
 * Return what is there when a reference is read; other types stay as they are.
 * @param t (const Type*)
 * @return (const Type*)
 */
const Type* ty_loaded(const Type* t) { return t->kind == TY_REF ? t->of : t; }

/**
 * Find what a name was declared as, or NULL.
 * @param m (WgslModule*)
 * @param name (Str)
 * @return (Decl*)
 */
Decl* ex_find(WgslModule* m, Str name) {
    m->work += m->scope.n / 8;
    for (size_t i = m->scope.n; i-- > m->scope_floor;)
        if (str_eq(m->scope.p[i]->name, name))
            return m->scope.p[i];
    Decl* d = map_get(&m->names, name);
    if (d)
        ck_resolve(m, d);
    return d;
}

/**
 * Turn an expression that was checked into one of a certain type.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @param t (const Type*)
 * @return (void)
 */
void ex_to(WgslModule* m, Expr* e, const Type* t) {
    if (e->t == t)
        return;
    if (!ty_becomes(e->t, t))
        mismatch(m, e->tok, "wrong type", e->t, t);
    if (e->v)
        e->v = val_convert(m, e->v, e->t, t, e->tok, false);
    e->t = t;
}

/**
 * Give numbers that have no type yet the usual one.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @return (void)
 */
void ex_settle(WgslModule* m, Expr* e) { ex_to(m, e, ty_concrete(m, e->t)); }

/**
 * Check an expression whose value is needed, and return the type of that.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @return (const Type*)
 */
const Type* ex_value(WgslModule* m, Expr* e) {
    ex_check(m, e);
    if (e->t->kind == TY_VOID)
        wgsl_fail(m, e->tok, "this function gives nothing");
    if (e->t->kind != TY_REF)
        return e->t;
    if (!(e->t->access & WGSL_READ))
        wgsl_fail(m, e->tok, "this memory can only be written");
    if (!e->t->of->constructible)
        mismatch(m, e->tok, "this cannot be read as a whole", e->t, NULL);
    return e->t = e->t->of;
}

/**
 * Return a whole number that has to be known.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @param what (const char*)
 * @return (i64)
 */
i64 ex_count(WgslModule* m, Expr* e, const char* what) {
    const Type* t = ex_value(m, e);
    if (!ty_is_int(t) || !e->v)
        wgsl_fail(m, e->tok, "%s has to be a whole number that is known", what);
    ex_settle(m, e);
    return e->v[0].i;
}

/**
 * Return the variable or parameter whose memory an expression names or points to, or NULL.
 * @param e (const Expr*)
 * @return (Decl*)
 */
Decl* ex_root(const Expr* e) {
    for (;;) {
        switch ((ExprKind)e->kind) {
        case EX_INDEX:
        case EX_MEMBER:
        case EX_ADDRESS:
        case EX_DEREF:
            e = e->a;
            break;
        case EX_NAME:
            if (e->d && e->d->kind == D_LET && e->d->t->kind == TY_PTR) {
                e = e->d->init;
                break;
            }
            return e->d;
        default:
            return NULL;
        }
    }
}

/**
 * Return the scalar of a short name's last letter, or NULL.
 * @param m (WgslModule*)
 * @param c (char)
 * @return (const Type*)
 */
static const Type* by_letter(WgslModule* m, char c) {
    return c == 'i'             ? ty_of(m, TY_I32)
           : c == 'u'           ? ty_of(m, TY_U32)
           : c == 'f'           ? ty_of(m, TY_F32)
           : c == 'h' && m->f16 ? ty_of(m, TY_F16)
                                : NULL;
}

/**
 * Return the only type in the list of a template.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @return (const Type*)
 */
static const Type* inner(WgslModule* m, Expr* e) {
    if (e->ntargs != 1)
        wgsl_fail(m, e->tok, "this needs one type between < and >");
    return ex_type(m, e->targs[0]);
}

/**
 * Return a vector or matrix by its name; NULL: it is none, or *open is set and its numbers are not
 * named.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @param open (Type*) kind, n and rows
 * @return (const Type*)
 */
static const Type* vector_type(WgslModule* m, Expr* e, Type* open) {
    const Str s       = e->name;
    const bool vector = str_starts(s, S("vec")) && s.n >= 4, matrix = str_starts(s, S("mat"));
    const size_t base = vector ? 4 : 6;
    if ((!vector && !matrix) || s.n < base || s.n > base + 1)
        return NULL;
    const int n = s.p[3] - '0', rows = matrix ? s.p[5] - '0' : 0;
    if (n < 2 || n > 4 || (matrix && (s.p[4] != 'x' || rows < 2 || rows > 4)))
        return NULL;
    const Type* of = NULL;
    if (s.n > base) {
        of = by_letter(m, s.p[base]);
        if (!of || e->templated || (matrix && !ty_is_float(of)))
            return NULL;
    } else if (e->templated) {
        of = inner(m, e);
        if (!ty_is_scalar(of) || (matrix && !ty_is_float(of)))
            mismatch(m, e->tok, "this cannot be made of", of, NULL);
    } else {
        *open = (Type){.kind = vector ? TY_VEC : TY_MAT, .n = (u8)n, .rows = (u8)rows};
        return NULL;
    }
    return vector ? ty_vec(m, of, n) : ty_mat(m, of, n, rows);
}

/**
 * Return array<of, count>.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @return (const Type*)
 */
static const Type* array_type(WgslModule* m, Expr* e) {
    if (e->ntargs < 1 || e->ntargs > 2)
        wgsl_fail(m, e->tok, "an array takes a type and a length");
    const Type* of = ex_type(m, e->targs[0]);
    if (e->ntargs == 1)
        return ty_array(m, of, 0, NULL, e->tok);
    Expr* n       = e->targs[1];
    const Type* t = ex_value(m, n);
    if (!ty_is_int(t) || (!n->v && !n->late))
        wgsl_fail(m, n->tok, "the length of an array is a whole number that is known");
    ex_settle(m, n);
    if (!n->v)
        return ty_array(m, of, 0, n, e->tok);
    if (n->v[0].i < 1)
        wgsl_fail(m, n->tok, "an array has at least one element");
    return ty_array(m, of, (u32)n->v[0].i, NULL, e->tok);
}

/**
 * Return the word that an argument of a template is.
 * @param m (WgslModule*)
 * @param e (const Expr*)
 * @return (Str)
 */
static Str word_of(WgslModule* m, const Expr* e) {
    if (e->kind != EX_NAME || e->templated)
        wgsl_fail(m, e->tok, "expected a word");
    return e->name;
}

/**
 * Return the access mode of a name.
 * @param m (WgslModule*)
 * @param e (const Expr*)
 * @return (WgslAccess)
 */
WgslAccess ex_access(WgslModule* m, const Expr* e) {
    const Str s = word_of(m, e);
    if (SAME(s, "read"))
        return WGSL_READ;
    if (SAME(s, "write"))
        return WGSL_WRITE;
    if (!SAME(s, "read_write"))
        wgsl_fail(m, e->tok, "expected read, write or read_write");
    return WGSL_READ_WRITE;
}

/**
 * Return the address space of a name.
 * @param m (WgslModule*)
 * @param e (const Expr*)
 * @return (Space)
 */
Space ex_space(WgslModule* m, const Expr* e) {
    static const char* const names[] = {[SP_FUNCTION]  = "function",
                                        [SP_PRIVATE]   = "private",
                                        [SP_WORKGROUP] = "workgroup",
                                        [SP_UNIFORM]   = "uniform",
                                        [SP_STORAGE]   = "storage"};
    const Str s                      = word_of(m, e);
    for (size_t i = 1; i < ARRAY_LEN(names); i++)
        if (str_eq(s, str_c(names[i])))
            return (Space)i;
    wgsl_fail(m, e->tok, "expected an address space");
}

/**
 * Return ptr<space, type, access>.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @return (const Type*)
 */
static const Type* pointer_type(WgslModule* m, Expr* e) {
    if (e->ntargs < 2 || e->ntargs > 3)
        wgsl_fail(m, e->tok, "ptr takes an address space and a type");
    const Space space = ex_space(m, e->targs[0]);
    const Type* of    = ex_type(m, e->targs[1]);
    WgslAccess access = space == SP_UNIFORM || space == SP_STORAGE ? WGSL_READ : WGSL_READ_WRITE;
    if (e->ntargs == 3) {
        if (space != SP_STORAGE)
            wgsl_fail(m, e->targs[2]->tok, "only storage has an access mode");
        access = ex_access(m, e->targs[2]);
        if (access == WGSL_WRITE)
            wgsl_fail(m, e->targs[2]->tok, "storage cannot be only for writing");
    }
    if (of->kind == TY_PTR || of->kind >= TY_SAMPLER || (of->endless && space != SP_STORAGE) ||
        of->sized_late)
        wgsl_fail(m, e->targs[1]->tok, "a pointer cannot point to this");
    return ty_pointer(m, false, of, space, access);
}

/**
 * Return a texture or sampler by its name, or NULL.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @return (const Type*)
 */
static const Type* texture_type(WgslModule* m, Expr* e) {
    static const struct {
        const char* name;
        Type t;
    } rows[] = {
        {"sampler", {.kind = TY_SAMPLER}},
        {"sampler_comparison", {.kind = TY_SAMPLER, .compare = true}},
        {"texture_external", {.kind = TY_EXTERNAL, .dim = WGSL_2D}},
        {"texture_1d", {.kind = TY_TEXTURE, .dim = WGSL_1D}},
        {"texture_2d", {.kind = TY_TEXTURE, .dim = WGSL_2D}},
        {"texture_2d_array", {.kind = TY_TEXTURE, .dim = WGSL_2D_ARRAY}},
        {"texture_3d", {.kind = TY_TEXTURE, .dim = WGSL_3D}},
        {"texture_cube", {.kind = TY_TEXTURE, .dim = WGSL_CUBE}},
        {"texture_cube_array", {.kind = TY_TEXTURE, .dim = WGSL_CUBE_ARRAY}},
        {"texture_multisampled_2d", {.kind = TY_TEXTURE, .dim = WGSL_2D, .multisampled = true}},
        {"texture_depth_2d", {.kind = TY_TEXTURE, .dim = WGSL_2D, .depth = true}},
        {"texture_depth_2d_array", {.kind = TY_TEXTURE, .dim = WGSL_2D_ARRAY, .depth = true}},
        {"texture_depth_cube", {.kind = TY_TEXTURE, .dim = WGSL_CUBE, .depth = true}},
        {"texture_depth_cube_array", {.kind = TY_TEXTURE, .dim = WGSL_CUBE_ARRAY, .depth = true}},
        {"texture_depth_multisampled_2d",
         {.kind = TY_TEXTURE, .dim = WGSL_2D, .depth = true, .multisampled = true}},
        {"texture_storage_1d", {.kind = TY_STORAGE_TEXTURE, .dim = WGSL_1D}},
        {"texture_storage_2d", {.kind = TY_STORAGE_TEXTURE, .dim = WGSL_2D}},
        {"texture_storage_2d_array", {.kind = TY_STORAGE_TEXTURE, .dim = WGSL_2D_ARRAY}},
        {"texture_storage_3d", {.kind = TY_STORAGE_TEXTURE, .dim = WGSL_3D}}};

    for (size_t i = 0; i < ARRAY_LEN(rows); i++) {
        if (!str_eq(e->name, str_c(rows[i].name)))
            continue;
        Type t = rows[i].t;
        if (t.kind == TY_TEXTURE && !t.depth) {
            t.of = inner(m, e);
            if (t.of->kind != TY_F32 && t.of->kind != TY_I32 && t.of->kind != TY_U32)
                wgsl_fail(m, e->tok, "a texture gives f32, i32 or u32");
        } else if (t.kind == TY_STORAGE_TEXTURE) {
            if (e->ntargs != 2)
                wgsl_fail(m, e->tok, "a storage texture takes a format and an access mode");
            const Str s = word_of(m, e->targs[0]);
            while (t.texel < wgsl_ntexels && !str_eq(s, str_c(wgsl_texels[t.texel].name)))
                t.texel++;
            if (t.texel == wgsl_ntexels)
                wgsl_fail(m, e->targs[0]->tok, "there is no such format");
            t.access = (u8)ex_access(m, e->targs[1]);
            t.of     = ty_of(m, (TypeKind)wgsl_texels[t.texel].base);
        } else if (e->templated) {
            wgsl_fail(m, e->tok, "this type takes no template");
        } else {
            t.of = ty_of(m, TY_F32);
        }
        return ty_texture(m, &t);
    }
    return NULL;
}

/**
 * Return the type that a name stands for, or NULL: it is no type, or *open says what it is made of
 * without its numbers.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @param open (Type*)
 * @return (const Type*)
 */
static const Type* find_type(WgslModule* m, Expr* e, Type* open) {
    static const struct {
        const char* name;
        TypeKind k;
    } plain[] = {{"bool", TY_BOOL}, {"i32", TY_I32}, {"u32", TY_U32}, {"f32", TY_F32}};

    Decl* d = ex_find(m, e->name);
    if (d) {
        if (d->kind != D_STRUCT && d->kind != D_ALIAS)
            return NULL;
        if (e->templated)
            wgsl_fail(m, e->tok, "this type takes no template");
        return d->t;
    }
    for (size_t i = 0; i < ARRAY_LEN(plain); i++)
        if (str_eq(e->name, str_c(plain[i].name))) {
            if (e->templated)
                wgsl_fail(m, e->tok, "this type takes no template");
            return ty_of(m, plain[i].k);
        }
    if (SAME(e->name, "f16")) {
        if (!m->f16)
            wgsl_fail(m, e->tok, "f16 needs 'enable f16;'");
        return ty_of(m, TY_F16);
    }
    if (SAME(e->name, "array")) {
        if (e->templated)
            return array_type(m, e);
        *open = (Type){.kind = TY_ARRAY};
        return NULL;
    }
    if (SAME(e->name, "ptr"))
        return pointer_type(m, e);
    if (SAME(e->name, "atomic")) {
        const Type* of = inner(m, e);
        if (of->kind != TY_I32 && of->kind != TY_U32)
            wgsl_fail(m, e->tok, "only i32 and u32 can be atomic");
        return ty_atomic(m, of);
    }
    const Type* t = vector_type(m, e, open);
    return t || open->kind ? t : texture_type(m, e);
}

/**
 * Return the type that an expression names, or fail.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @return (const Type*)
 */
const Type* ex_type(WgslModule* m, Expr* e) {
    Type open = {0};
    if (++m->depth > DEPTH_MAX)
        wgsl_fail(m, e->tok, "this is nested too deeply");
    const Type* t = e->kind == EX_NAME ? find_type(m, e, &open) : NULL;
    m->depth--;
    if (!t)
        wgsl_fail(m, e->tok, "'" STR_FMT "' is no type%s", STR_ARG(str_cut(e->name, 60)),
                  open.kind ? " without what it is made of" : "");
    return t;
}

/**
 * Tell how much is known of all arguments: sets late, and returns whether all have values.
 * @param e (Expr*)
 * @return (bool)
 */
static bool all_known(Expr* e) {
    bool known = true, late = true;
    for (u32 i = 0; i < e->nargs; i++) {
        known &= e->args[i]->v != NULL;
        late &= e->args[i]->v || e->args[i]->late;
    }
    e->late = late && !known;
    return known;
}

/**
 * Return the type that the scalars of all arguments can become.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @return (const Type*)
 */
static const Type* common_scalar(WgslModule* m, Expr* e) {
    const Type* s = NULL;
    for (u32 i = 0; i < e->nargs; i++) {
        const Type* t = ty_scalar(e->args[i]->t);
        if (!ty_is_scalar(t))
            mismatch(m, e->args[i]->tok, "this cannot be part of it", t, NULL);
        s = s ? ty_common(s, t) : t;
        if (!s)
            mismatch(m, e->args[i]->tok, "the parts have different types", t, NULL);
    }
    return s;
}

/**
 * Check the arguments of a vector or matrix that is put together.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @param t (const Type*)
 * @return (void)
 */
static void check_parts(WgslModule* m, Expr* e, const Type* t) {
    const bool matrix = t->kind == TY_MAT;
    u32 have          = 0;
    for (u32 i = 0; i < e->nargs; i++) {
        Expr* a = e->args[i];
        if (a->t->kind == TY_VEC) {
            if (matrix && a->t->n != t->rows)
                wgsl_fail(m, a->tok, "this column has the wrong length");
            have += a->t->n;
        } else if (ty_is_scalar(a->t)) {
            if (matrix && e->nargs != (u32)t->n * t->rows)
                wgsl_fail(m, e->tok, "wrong number of arguments for this matrix");
            have++;
        } else {
            mismatch(m, a->tok, "this cannot be part of it", a->t, NULL);
        }
        ex_to(m, a, ty_shape(m, a->t, t->of));
    }
    if (have != (matrix ? (u32)t->n * t->rows : t->n))
        wgsl_fail(m, e->tok, "wrong number of arguments: %u values", have);
}

/**
 * Find out of what a vector, matrix or array is made whose template was left out.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @param open (const Type*)
 * @return (const Type*)
 */
static const Type* complete(WgslModule* m, Expr* e, const Type* open) {
    if (open->kind == TY_ARRAY) {
        if (!e->nargs)
            wgsl_fail(m, e->tok, "the type of the elements is not known");
        const Type* t = e->args[0]->t;
        for (u32 i = 1; i < e->nargs; i++) {
            const Type* c = ty_common(t, e->args[i]->t);
            if (!c)
                mismatch(m, e->args[i]->tok, "the elements have different types", e->args[i]->t, t);
            t = c;
        }
        if (!t->constructible)
            mismatch(m, e->tok, "an array cannot have these elements", t, NULL);
        return ty_array(m, t, e->nargs, NULL, e->tok);
    }
    const Type* s = e->nargs ? common_scalar(m, e) : ty_of(m, TY_AINT);
    if (open->kind == TY_MAT && !ty_is_float(s)) {
        if (s->kind != TY_AINT)
            mismatch(m, e->tok, "a matrix cannot be made of", s, NULL);
        s = ty_of(m, TY_AFLOAT);
    }
    return open->kind == TY_VEC ? ty_vec(m, s, open->n) : ty_mat(m, s, open->n, open->rows);
}

/**
 * Work out a value that is put together.
 * @param m (WgslModule*)
 * @param e (const Expr*)
 * @return (Num*)
 */
static Num* make_value(WgslModule* m, const Expr* e) {
    const Type* t = e->t;
    Num* r        = val_new(m, t);
    u64 at        = 0;
    if (!r || !e->nargs)
        return r;
    const Type* first = e->args[0]->t;
    if (e->nargs == 1 && t->kind != TY_ARRAY && t->kind != TY_STRUCT) {
        if (t->kind == first->kind || (ty_is_scalar(t) && ty_is_scalar(first)))
            return val_convert(m, e->args[0]->v, first, t, e->tok, true);
        for (u32 i = 0; i < t->n; i++)
            r[i] = e->args[0]->v[0];
        return r;
    }
    for (u32 i = 0; i < e->nargs; i++) {
        const u64 n = ty_leaves(e->args[i]->t);
        memcpy(r + at, e->args[i]->v, n * sizeof *r);
        at += n;
    }
    return r;
}

/**
 * Check the only argument of a call that turns a number, vector or matrix into another; false: it
 * is not of the same shape.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @param t (const Type*)
 * @return (bool)
 */
static bool check_conversion(WgslModule* m, Expr* e, const Type* t) {
    Expr* a           = e->args[0];
    const bool scalar = ty_is_scalar(a->t);
    if (!scalar && (a->t->kind != t->kind || a->t->n != t->n || a->t->rows != t->rows))
        return false;
    if (t->kind == TY_MAT && scalar)
        wgsl_fail(m, e->tok, "a matrix is not made of one number");
    if (scalar && t->kind == TY_VEC)
        ex_to(m, a, t->of);
    else if (ty_is_abstract(a->t) && ty_becomes(a->t, t))
        ex_to(m, a, t);
    else if (!a->v)
        ex_settle(m, a);
    return true;
}

/**
 * Check the arguments of a call that makes a value.
 * @param m (WgslModule*)
 * @param e (Expr*) it has some
 * @param t (const Type*)
 * @return (void)
 */
static void check_make_args(WgslModule* m, Expr* e, const Type* t) {
    if (t->kind == TY_ARRAY || t->kind == TY_STRUCT) {
        const u32 want = t->kind == TY_ARRAY ? t->count : t->s->n;
        if (e->nargs != want)
            wgsl_fail(m, e->tok, "%u values are needed, not %u", want, e->nargs);
        for (u32 i = 0; i < want; i++)
            ex_to(m, e->args[i], t->kind == TY_ARRAY ? t->of : t->s->m[i].t);
    } else if (e->nargs > 1 || !check_conversion(m, e, t)) {
        if (ty_is_scalar(t))
            wgsl_fail(m, e->tok, "wrong number of arguments");
        check_parts(m, e, t);
    }
}

/**
 * Check a call that makes a value of a type.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @param t (const Type*) NULL: open says what is known
 * @param open (const Type*)
 * @return (void)
 */
static void check_make(WgslModule* m, Expr* e, const Type* t, const Type* open) {
    if (!t)
        t = complete(m, e, open);
    e->call = CALL_MAKE;
    e->make = t;
    e->t    = t;
    if (!t->constructible)
        mismatch(m, e->tok, "no value of this type can be made", t, NULL);
    if (e->nargs)
        check_make_args(m, e, t);
    if (all_known(e))
        e->v = make_value(m, e);
    if (!e->v && ty_is_abstract(t)) {
        for (u32 i = 0; i < e->nargs; i++)
            ex_settle(m, e->args[i]);
        e->make = e->t = ty_concrete(m, t);
    }
}

/**
 * Check a call of a function of the shader.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @param d (Decl*)
 * @return (void)
 */
static void check_user_call(WgslModule* m, Expr* e, Decl* d) {
    if (e->templated)
        wgsl_fail(m, e->tok, "this function takes no template");
    if (d->attrs->stage >= 0)
        wgsl_fail(m, e->tok, "an entry point cannot be called");
    if (e->nargs != d->nparams)
        wgsl_fail(m, e->tok, "%u arguments are needed, not %u", d->nparams, e->nargs);
    for (u32 i = 0; i < e->nargs; i++)
        ex_to(m, e->args[i], d->params[i]->t);
    e->call = CALL_FN;
    e->d    = d;
    e->t    = d->gives ? d->gives : ty_of(m, TY_VOID);
    ck_use(m, d);
}

/**
 * Check a call.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @return (void)
 */
static void check_call(WgslModule* m, Expr* e) {
    Type open         = {0};
    const Type* t     = find_type(m, e, &open);
    Decl* d           = t || open.kind ? NULL : ex_find(m, e->name);
    const Builtin* fn = t || open.kind || d ? NULL : bi_find(e->name);
    if (!t && !open.kind && !fn && (!d || d->kind != D_FN))
        wgsl_fail(m, e->tok, "'" STR_FMT "' is no function", STR_ARG(str_cut(e->name, 60)));
    for (u32 i = 0; i < e->nargs; i++)
        ex_value(m, e->args[i]);
    if (d) {
        check_user_call(m, e, d);
    } else if (fn) {
        e->call = CALL_BUILTIN;
        e->fn   = fn;
        bi_check(m, e);
        if (all_known(e) && e->nargs)
            e->v = val_call(m, e);
        if (!e->v && ty_is_abstract(e->t)) {
            for (u32 i = 0; i < e->nargs; i++)
                ex_settle(m, e->args[i]);
            bi_check(m, e);
        }
    } else {
        check_make(m, e, t, &open);
    }
}

/**
 * Check a shift.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @return (void)
 */
static void check_shift(WgslModule* m, Expr* e) {
    const Type *a = e->a->t, *b = e->b->t;
    if (!ty_is_int(ty_scalar(a)) || !ty_is_int(ty_scalar(b)) || a->kind == TY_MAT ||
        ty_is_scalar(a) != ty_is_scalar(b) || a->n != b->n)
        mismatch(m, e->tok, "this cannot be shifted", a, NULL);
    if (!e->b->v)
        ex_settle(m, e->a);
    ex_to(m, e->b, ty_shape(m, b, ty_of(m, TY_U32)));
    if (e->b->v && ty_scalar(e->a->t)->kind != TY_AINT)
        for (u64 i = 0; i < ty_leaves(e->b->t); i++)
            if (e->b->v[i].i > 31)
                wgsl_fail(m, e->tok, "shifting by so many places is not possible");
    e->t = e->a->t;
}

/**
 * Return the type of a product with a matrix in it, or NULL.
 * @param m (WgslModule*)
 * @param op (u32)
 * @param a (const Type*)
 * @param b (const Type*)
 * @return (const Type*)
 */
static const Type* matrix_result(WgslModule* m, u32 op, const Type* a, const Type* b) {
    const bool ma = a->kind == TY_MAT, mb = b->kind == TY_MAT;
    if (op == '+' || op == '-')
        return a == b ? a : NULL;
    if (op != '*')
        return NULL;
    if (ma && mb)
        return a->n == b->rows ? ty_mat(m, a->of, b->n, a->rows) : NULL;
    if (ty_is_scalar(a) || ty_is_scalar(b))
        return ma ? a : b;
    if (ma)
        return b->n == a->n ? ty_vec(m, a->of, a->rows) : NULL;
    return a->n == b->rows ? ty_vec(m, a->of, b->n) : NULL;
}

/**
 * Tell whether an operator goes with numbers of this kind.
 * @param op (u32)
 * @param s (const Type*)
 * @return (bool)
 */
static bool suits(u32 op, const Type* s) {
    switch (op) {
    case '+':
    case '-':
    case '*':
    case '/':
    case '%':
    case '<':
    case '>':
    case OP2('<', '='):
    case OP2('>', '='):
        return ty_is_number(s);
    case '&':
    case '|':
        return ty_is_int(s) || s->kind == TY_BOOL;
    case '^':
        return ty_is_int(s);
    case OP2('&', '&'):
    case OP2('|', '|'):
        return s->kind == TY_BOOL;
    default:
        return true;
    }
}

/**
 * Check an operator between two values that are checked already.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @return (void)
 */
static void check_operands(WgslModule* m, Expr* e) {
    const u32 op = e->op;
    if (op == OP2('<', '<') || op == OP2('>', '>')) {
        check_shift(m, e);
        return;
    }
    const Type *a = e->a->t, *b = e->b->t, *s = ty_common(ty_scalar(a), ty_scalar(b));
    const bool shapes = a->kind <= TY_MAT && b->kind <= TY_MAT;
    if (!s || !shapes || !suits(op, s))
        mismatch(m, e->tok, "this operator does not go with these types", a, b);
    const bool matrix = a->kind == TY_MAT || b->kind == TY_MAT;
    if (matrix && !ty_is_float(s))
        s = ty_common(s, ty_of(m, TY_AFLOAT));
    if (!s)
        mismatch(m, e->tok, "this operator does not go with these types", a, b);
    ex_to(m, e->a, a = ty_shape(m, a, s));
    ex_to(m, e->b, b = ty_shape(m, b, s));
    const bool arithmetic = strchr("+-*/%", (char)op) && op < 128;
    const bool relative   = op == '<' || op == '>' || (op > 255 && op >> 8 == '=');
    if (matrix) {
        e->t = matrix_result(m, op, a, b);
    } else if (a == b) {
        e->t = a;
    } else {
        e->t = !arithmetic ? NULL : ty_is_scalar(a) ? b : ty_is_scalar(b) ? a : NULL;
    }
    if (!e->t || (op > 255 && !relative && !ty_is_scalar(a)))
        mismatch(m, e->tok, "this operator does not go with these types", a, b);
    if (relative)
        e->t = ty_shape(m, e->t, ty_of(m, TY_BOOL));
}

/**
 * Check a binary operation.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @return (void)
 */
static void check_binary(WgslModule* m, Expr* e) {
    ex_value(m, e->a);
    ex_value(m, e->b);
    check_operands(m, e);
    if (e->a->v && e->b->v)
        e->v = val_binary(m, e);
    else
        e->late = (e->a->v || e->a->late) && (e->b->v || e->b->late);
    if ((e->op == '/' || e->op == '%') && e->b->v && ty_is_int(ty_scalar(e->b->t)))
        for (u64 i = 0; i < ty_leaves(e->b->t); i++)
            if (!e->b->v[i].i)
                wgsl_fail(m, e->tok, "division by zero");
}

/**
 * Check an operator before a value.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @return (void)
 */
static void check_unary(WgslModule* m, Expr* e) {
    const Type* t = ex_value(m, e->a);
    const Type* s = t->kind == TY_VEC ? t->of : t;
    const bool ok = e->kind == EX_NOT      ? s->kind == TY_BOOL
                    : e->kind == EX_BITNOT ? ty_is_int(s)
                                           : ty_is_number(s) && s->kind != TY_U32;
    if (!ok)
        mismatch(m, e->tok, "this operator does not go with this type", t, NULL);
    e->t    = t;
    e->late = e->a->late;
    if (e->a->v)
        e->v = val_unary(m, e);
}

/**
 * Check & and *.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @return (void)
 */
static void check_pointer(WgslModule* m, Expr* e) {
    ex_check(m, e->a);
    const Type* t = e->a->t;
    if (e->kind == EX_DEREF) {
        if (t->kind != TY_PTR)
            mismatch(m, e->tok, "only a pointer has something behind it", t, NULL);
        e->t = ty_pointer(m, true, t->of, (Space)t->space, (WgslAccess)t->access);
        return;
    }
    if (t->kind != TY_REF)
        mismatch(m, e->tok, "only memory has an address", t, NULL);
    const Expr* a = e->a;
    if ((a->kind == EX_MEMBER && a->nswizzle) ||
        (a->kind == EX_INDEX && ty_loaded(a->a->t)->kind == TY_VEC))
        wgsl_fail(m, e->tok, "a part of a vector has no address");
    if (t->space == SP_HANDLE)
        wgsl_fail(m, e->tok, "this has no address");
    Decl* root = ex_root(a);
    if (root)
        root->writable_seen = true;
    e->t = ty_pointer(m, false, t->of, (Space)t->space, (WgslAccess)t->access);
}

/**
 * Return the type of a part: a reference if the whole is one.
 * @param m (WgslModule*)
 * @param whole (const Type*)
 * @param part (const Type*)
 * @return (const Type*)
 */
static const Type* part_type(WgslModule* m, const Type* whole, const Type* part) {
    return whole->kind == TY_REF || whole->kind == TY_PTR
               ? ty_pointer(m, true, part, (Space)whole->space, (WgslAccess)whole->access)
               : part;
}

/**
 * Return what a type refers or points to, or the type.
 * @param t (const Type*)
 * @return (const Type*)
 */
static const Type* behind(const Type* t) {
    return t->kind == TY_REF || t->kind == TY_PTR ? t->of : t;
}

/**
 * Check a[i].
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @return (void)
 */
static void check_index(WgslModule* m, Expr* e) {
    ex_check(m, e->a);
    const Type* i = ex_value(m, e->b);
    const Type* t = behind(e->a->t);
    if (!ty_is_int(i))
        mismatch(m, e->b->tok, "an index is a whole number", i, NULL);
    if (t->kind != TY_VEC && t->kind != TY_MAT && t->kind != TY_ARRAY)
        mismatch(m, e->tok, "this has no elements", t, NULL);
    ex_settle(m, e->b);
    if (!e->b->v && e->a->v && ty_is_abstract(e->a->t)) {
        ex_settle(m, e->a);
        t = e->a->t;
    }
    const u32 n    = t->kind == TY_ARRAY ? t->count : t->n;
    const Type* of = t->kind == TY_MAT ? ty_vec(m, t->of, t->rows) : t->of;
    e->t           = part_type(m, e->a->t, of);
    if (e->b->v && (e->b->v[0].i < 0 || (n && e->b->v[0].i >= n)))
        wgsl_fail(m, e->b->tok, "the index %lld is out of bounds", (long long)e->b->v[0].i);
    if (e->a->v && e->b->v)
        e->v = val_part(m, of, e->a->v, (u64)e->b->v[0].i);
    else
        e->late = (e->a->v || e->a->late) && (e->b->v || e->b->late);
}

/**
 * Check a.xyz.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @param t (const Type*) the vector
 * @return (void)
 */
static void check_swizzle(WgslModule* m, Expr* e, const Type* t) {
    static const char* const sets[] = {"xyzw", "rgba"};
    const Str s                     = e->name;
    const char* set                 = s.p[0] && strchr(sets[0], s.p[0]) ? sets[0] : sets[1];
    bool ok                         = s.n >= 1 && s.n <= 4;
    for (size_t i = 0; ok && i < s.n; i++) {
        const char* at = strchr(set, s.p[i]);
        ok             = at && at - set < t->n;
        if (ok)
            e->swizzle[i] = (u8)(at - set);
    }
    if (!ok)
        wgsl_fail(m, e->tok, "a vector has no '" STR_FMT "'", STR_ARG(str_cut(s, 40)));
    e->nswizzle = (u8)s.n;
    if (s.n == 1) {
        e->t = part_type(m, e->a->t, t->of);
    } else {
        if (e->a->t->kind != TY_PTR)
            ex_value(m, e->a);
        e->t = ty_vec(m, t->of, (int)s.n);
    }
    e->late = e->a->late;
    if (!e->a->v)
        return;
    e->v = val_new(m, e->t);
    for (size_t i = 0; i < s.n; i++)
        e->v[i] = e->a->v[e->swizzle[i]];
}

/**
 * Check a.b.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @return (void)
 */
static void check_member(WgslModule* m, Expr* e) {
    ex_check(m, e->a);
    const Type* t = behind(e->a->t);
    if (t->kind == TY_VEC) {
        check_swizzle(m, e, t);
        return;
    }
    if (t->kind != TY_STRUCT)
        mismatch(m, e->tok, "this has no members", t, NULL);
    const Struct* s = t->s;
    u64 at          = 0;
    u32 i           = 0;
    for (; i < s->n && !str_eq(s->m[i].name, e->name); i++)
        at += e->a->v ? ty_leaves(s->m[i].t) : 0;
    if (i == s->n)
        wgsl_fail(m, e->tok, "'" STR_FMT "' has no member '" STR_FMT "'",
                  STR_ARG(str_cut(s->name, 60)), STR_ARG(str_cut(e->name, 60)));
    e->member = i;
    e->t      = part_type(m, e->a->t, s->m[i].t);
    e->late   = e->a->late;
    if (e->a->v) {
        e->v = val_new(m, s->m[i].t);
        memcpy(e->v, e->a->v + at, ty_leaves(s->m[i].t) * sizeof *e->v);
    }
}

/**
 * Check a name that stands for a value.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @return (void)
 */
static void check_name(WgslModule* m, Expr* e) {
    Decl* d = ex_find(m, e->name);
    e->d    = d;
    if (!d || e->templated || d->kind == D_FN || d->kind == D_STRUCT || d->kind == D_ALIAS)
        wgsl_fail(m, e->tok, "'" STR_FMT "' is %s", STR_ARG(str_cut(e->name, 60)),
                  d || bi_find(e->name) ? "no value" : "not declared");
    if (d->skipped)
        wgsl_fail(m, e->tok, "a continue above skips '" STR_FMT "'", STR_ARG(str_cut(d->name, 60)));
    e->t = d->t;
    e->v = d->v;
    if (d->kind == D_OVERRIDE) {
        e->late = true;
        ck_use(m, d);
    } else if (d->kind == D_LOCAL) {
        e->t = ty_pointer(m, true, d->t, SP_FUNCTION, WGSL_READ_WRITE);
    } else if (d->kind == D_VAR) {
        ck_use(m, d);
        if (d->space != SP_HANDLE)
            e->t = ty_pointer(m, true, d->t, (Space)d->space, (WgslAccess)d->access);
    }
}

/**
 * Check a number.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @return (void)
 */
static void check_number(WgslModule* m, Expr* e) {
    const Tok* t = &m->toks.p[e->tok];
    if (t->suffix == 'h' && !m->f16)
        wgsl_fail(m, e->tok, "f16 needs 'enable f16;'");
    const Type* open = ty_of(m, t->is_float ? TY_AFLOAT : TY_AINT);
    Num x            = {0};
    if (t->is_float)
        x.f = t->f;
    else
        x.i = t->i;
    e->t  = open;
    e->v  = val_new(m, open);
    *e->v = val_check(m, open, x, e->tok);
    if (t->suffix)
        ex_to(m, e, by_letter(m, t->suffix));
}

/**
 * Find the type of an expression and of all in it, and its value if that is known.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @return (void)
 */
void ex_check(WgslModule* m, Expr* e) {
    if (e->checked)
        return;
    e->checked = true;
    if (++m->work > WORK_MAX)
        wgsl_fail(m, e->tok, "the shader is too large");
    switch ((ExprKind)e->kind) {
    case EX_NUMBER:
        check_number(m, e);
        break;
    case EX_BOOL:
        e->t    = ty_of(m, TY_BOOL);
        e->v    = val_new(m, e->t);
        e->v->i = e->op;
        break;
    case EX_NAME:
        check_name(m, e);
        break;
    case EX_CALL:
        check_call(m, e);
        break;
    case EX_BINARY:
        check_binary(m, e);
        break;
    case EX_NEG:
    case EX_NOT:
    case EX_BITNOT:
        check_unary(m, e);
        break;
    case EX_DEREF:
    case EX_ADDRESS:
        check_pointer(m, e);
        break;
    case EX_INDEX:
        check_index(m, e);
        break;
    case EX_MEMBER:
        check_member(m, e);
        break;
    }
}

/**
 * Return a copy of an expression with its value.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @return (Expr*) NULL: it has none
 */
static Expr* with_value(WgslModule* m, Expr* e) {
    Num* v = ex_late(m, e);
    if (!v)
        return NULL;
    Expr* c = arena_new(&m->mem, Expr);
    *c      = *e;
    c->v    = v;
    return c;
}

/**
 * Return the value of an expression once the overrides have theirs, or NULL: it has none before
 * the shader runs.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @return (Num*)
 */
Num* ex_late(WgslModule* m, Expr* e) {
    if (e->v || !e->late)
        return e->v;
    if (e->kind == EX_NAME)
        return e->d->kind == D_OVERRIDE ? (Num*)m->late_values[e->d->number] : NULL;
    Expr c = *e;
    if (e->kind == EX_CALL) {
        c.args = arena_array(&m->mem, Expr*, e->nargs + 1);
        for (u32 i = 0; i < e->nargs; i++)
            if (!(c.args[i] = with_value(m, e->args[i])))
                return NULL;
        return e->call == CALL_MAKE ? make_value(m, &c) : val_call(m, &c);
    }
    c.a = with_value(m, e->a);
    c.b = e->b ? with_value(m, e->b) : NULL;
    if (!c.a || (e->b && !c.b))
        return NULL;
    switch ((ExprKind)e->kind) {
    case EX_BINARY:
        return val_binary(m, &c);
    case EX_NEG:
    case EX_NOT:
    case EX_BITNOT:
        return val_unary(m, &c);
    case EX_INDEX:
    case EX_MEMBER:
        c.checked = false;
        ex_check(m, &c);
        return c.v;
    default:
        return NULL;
    }
}
