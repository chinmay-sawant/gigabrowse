#include "internal.h"
#include <math.h>
#include <stdio.h>

#define TURNS_MAX "4000000"

static void emit_expr(Emit* e, Buf* b, const Expr* x);

/**
 * Write a type. Samplers are a texture and a sampler together.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param t (GType)
 * @return (void)
 */
void emit_type(Emit* e, Buf* b, GType t) {
    static const char* const names[]    = {"void", "bool", "int", "uint", "float"};
    static const char* const textures[] = {"texture2d", "texturecube", "texture3d",
                                           "texture2d_array"};
    static const char* const depths[]   = {"depth2d", "depthcube", "", "depth2d_array"};
    if (t.len)
        buf_puts(b, S("Arr<"));
    if (t.base == GL_BASE_STRUCT)
        buf_printf(b, "%cS%d", e->prefix, t.st->id);
    else if (t.base == GL_BASE_SAMPLER)
        buf_printf(b, "Smp<%s<%s>>", (t.smp.shadow ? depths : textures)[t.smp.shape],
                   names[t.smp.gives]);
    else if (t.cols > 1)
        buf_printf(b, "float%dx%d", t.cols, t.rows);
    else if (t.rows > 1)
        buf_printf(b, "%s%d", names[t.base], t.rows);
    else
        buf_puts(b, str_c(names[t.base]));
    if (t.len)
        buf_printf(b, ",%d>", t.len);
}

/**
 * Write the name of a variable as functions see it.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param v (const GVar*)
 * @return (void)
 */
void emit_name(Emit* e, Buf* b, const GVar* v) {
    if (v->in_context)
        buf_puts(b, S("g."));
    if (v->msl)
        buf_puts(b, str_c(v->msl));
    else
        buf_printf(b, "%c%d_" STR_FMT, e->prefix, v->id, STR_ARG(str_cut(v->name, 40)));
}

/**
 * Write a number so that it reads back the same.
 * @param b (Buf*)
 * @param base (u8)
 * @param v (Cell)
 * @return (void)
 */
static void emit_cell(Buf* b, u8 base, Cell v) {
    if (base == GL_BASE_BOOL) {
        buf_puts(b, v.u ? S("true") : S("false"));
    } else if (base == GL_BASE_UINT) {
        buf_printf(b, "%uu", v.u);
    } else if (base == GL_BASE_INT) {
        buf_printf(b, v.i == INT32_MIN ? "int(0x80000000u)" : v.i < 0 ? "(%d)" : "%d", v.i);
    } else if (!isfinite(v.f)) {
        buf_puts(b, isnan(v.f) ? S("as_type<float>(0x7fc00000u)")
                    : v.f > 0  ? S("as_type<float>(0x7f800000u)")
                               : S("as_type<float>(0xff800000u)"));
    } else {
        char z[40];
        snprintf(z, sizeof z, "%.9g", (f64)v.f);
        buf_printf(b, v.f < 0 || signbit(v.f) ? "(%s%sf)" : "%s%sf", z,
                   strpbrk(z, ".e") ? "" : ".0");
    }
}

/**
 * Write a known value.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param t (GType)
 * @param v (const Cell*)
 * @return (void)
 */
static void emit_value(Emit* e, Buf* b, GType t, const Cell* v) {
    const int n = t.rows * t.cols;
    if (n > 1) {
        emit_type(e, b, t);
        buf_putc(b, '(');
    }
    for (int i = 0; i < n; i++) {
        if (i)
            buf_putc(b, ',');
        emit_cell(b, t.base, v[i]);
    }
    if (n > 1)
        buf_putc(b, ')');
}

/**
 * Return the number of the helper that does what key says. *fresh: it has to be written.
 * @param e (Emit*)
 * @param key (Str)
 * @param fresh (bool*)
 * @return (int)
 */
static int helper(Emit* e, Str key, bool* fresh) {
    const void* known = map_get(&e->made, key);
    *fresh            = !known;
    if (known)
        return (int)(intptr_t)known;
    map_set(&e->made, key, (void*)(intptr_t)++e->nhelpers);
    return e->nhelpers;
}

/**
 * Return the number of the function "eN" that compares two structs or arrays.
 * @param e (Emit*)
 * @param t (GType)
 * @return (int)
 */
static int equality(Emit* e, GType t) {
    Buf key = {0}, body = {0};
    bool fresh;
    buf_puts(&key, S("== "));
    emit_type(e, &key, t);
    const int id = helper(e, buf_str(&key), &fresh);
    if (fresh) {
        buf_printf(&body, "static bool %ce%d(", e->prefix, id);
        emit_type(e, &body, t);
        buf_puts(&body, S(" a,"));
        emit_type(e, &body, t);
        buf_puts(&body, S(" b){"));
        const GType in = type_element(t);
        const int n    = t.len ? 1 : t.st->n;
        for (int i = 0; i < n; i++) {
            const GType f = t.len ? in : t.st->f[i].t;
            Buf at        = {0};
            if (t.len)
                buf_printf(&body, "for(int i=0;i<%d;i++)", t.len), buf_puts(&at, S("[i]"));
            else
                buf_printf(&at, ".m_" STR_FMT, STR_ARG(t.st->f[i].name));
            if (type_plain(f))
                buf_puts(&body, f.cols > 1 ? S("if(!mo_eq") : S("if(any"));
            else
                buf_printf(&body, "if(!%ce%d", e->prefix, equality(e, f));
            if (type_scalar(f))
                body.n -= 3;
            buf_printf(&body, "(a" STR_FMT "%sb" STR_FMT "))return false;", STR_ARG(buf_str(&at)),
                       type_plain(f) && f.cols == 1 ? "!=" : ",", STR_ARG(buf_str(&at)));
            buf_free(&at);
        }
        buf_puts(&body, S("return true;}\n"));
        buf_puts(&e->helpers, buf_str(&body));
    }
    buf_free(&key);
    buf_free(&body);
    return id;
}

/**
 * Write how a vector or scalar is read at the pointer p + at.
 * @param b (Buf*)
 * @param t (GType)
 * @param at (int)
 * @return (void)
 */
static void emit_load_vector(Buf* b, GType t, int at) {
    static const char* const names[] = {"", "uint", "int", "uint", "float"};
    if (t.base == GL_BASE_BOOL)
        buf_putc(b, '(');
    if (t.rows == 3)
        buf_printf(b, "%s3(*(constant packed_%s3*)(p+%d))", names[t.base], names[t.base], at);
    else if (t.rows > 1)
        buf_printf(b, "*(constant %s%d*)(p+%d)", names[t.base], t.rows, at);
    else
        buf_printf(b, "*(constant %s*)(p+%d)", names[t.base], at);
    if (t.base == GL_BASE_BOOL)
        buf_puts(b, S("!=0)"));
}

/**
 * Return the number of the function "lN" that reads a uniform of a type.
 * @param e (Emit*)
 * @param t (GType)
 * @param row_major (bool)
 * @return (int)
 */
static int loader(Emit* e, GType t, bool row_major) {
    Buf key = {0}, body = {0};
    bool fresh;
    buf_printf(&key, "load%d ", row_major && t.cols > 1 ? 1 : 0);
    emit_type(e, &key, t);
    const int id = helper(e, buf_str(&key), &fresh);
    if (!fresh) {
        buf_free(&key);
        return id;
    }
    buf_puts(&body, S("static "));
    emit_type(e, &body, t);
    buf_printf(&body, " %cl%d(constant uchar* p){", e->prefix, id);
    if (t.len) {
        const Layout l = layout_of(t, row_major, 0);
        const int in   = loader(e, type_element(t), row_major);
        emit_type(e, &body, t);
        buf_printf(&body, " r;for(int i=0;i<%d;i++)r.v[i]=%cl%d(p+i*%d);return r;", t.len,
                   e->prefix, in, l.array_stride);
    } else if (t.base == GL_BASE_STRUCT) {
        i32 at = 0;
        emit_type(e, &body, t);
        buf_puts(&body, S(" r;"));
        for (int i = 0; i < t.st->n; i++) {
            const GField* f = &t.st->f[i];
            if (type_has_sampler(f->t))
                continue;
            const Layout l = layout_of(f->t, f->row_major, at);
            buf_printf(&body, "r.m_" STR_FMT "=%cl%d(p+%d);", STR_ARG(f->name), e->prefix,
                       loader(e, f->t, f->row_major), l.offset);
            at = l.offset + l.size;
        }
        buf_puts(&body, S("return r;"));
    } else if (t.cols > 1) {
        const int n = row_major ? t.rows : t.cols, m = row_major ? t.cols : t.rows;
        buf_printf(&body, "return %s(float%dx%d(", row_major ? "transpose" : "", n, m);
        for (int i = 0; i < n; i++) {
            if (i)
                buf_putc(&body, ',');
            emit_load_vector(&body, TYPE(GL_BASE_FLOAT, (u8)m, 1), i * 16);
        }
        buf_puts(&body, S("));"));
    } else {
        buf_puts(&body, S("return "));
        emit_load_vector(&body, t, 0);
        buf_putc(&body, ';');
    }
    buf_puts(&body, S("}\n"));
    buf_puts(&e->helpers, buf_str(&body));
    buf_free(&key);
    buf_free(&body);
    return id;
}

/**
 * Write an index that cannot leave 0 to n - 1.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param i (const Expr*)
 * @param n (int)
 * @return (void)
 */
static void emit_index(Emit* e, Buf* b, const Expr* i, int n) {
    if (i->value) {
        buf_printf(b, "%d", CLAMP(i->value->i, 0, n - 1));
        return;
    }
    buf_printf(b, "ix<%d>(", n);
    emit_expr(e, b, i);
    buf_putc(b, ')');
}

typedef struct Place {
    Buf at;
    int slot;
    bool row_major;
} Place;

/**
 * Return the bytes before the field of a struct.
 * @param st (const GStruct*)
 * @param field (int)
 * @param row_major (bool)
 * @return (Layout)
 */
static Layout field_layout(const GStruct* st, int field, bool row_major) {
    i32 at   = 0;
    Layout l = {0};
    for (int i = 0; i <= field; i++) {
        if (type_has_sampler(st->f[i].t) && st->f[i].t.base == GL_BASE_SAMPLER)
            continue;
        l  = layout_of(st->f[i].t, st->f[i].row_major || row_major, at);
        at = l.offset + l.size;
    }
    return l;
}

/**
 * Return the place of a block in this stage.
 * @param e (const Emit*)
 * @param k (const GBlock*)
 * @return (int)
 */
static int block_slot(const Emit* e, const GBlock* k) {
    for (size_t i = 0; i < e->p->blocks.n; i++) {
        const Str name = e->p->blocks.p[i].name;
        if (str_eq(name, k->name) || (k->len && name.n == k->name.n + 3 &&
                                      str_starts(name, k->name) && str_ends(name, S("[0]"))))
            return e->p->blocks.p[i].slot[e->stage];
    }
    return 0;
}

/**
 * Work out where the uniform x is; false when x is not a part of one.
 * @param e (Emit*)
 * @param x (const Expr*)
 * @param p (Place*)
 * @return (bool)
 */
static bool find_place(Emit* e, const Expr* x, Place* p) {
    if (x->kind == EX_VAR && x->var->storage == IN_UNIFORM) {
        const GVar* v = x->var;
        p->slot       = -1;
        if (v->block) {
            p->slot      = block_slot(e, v->block);
            p->row_major = v->field >= 0 && v->block->st->f[v->field].row_major;
            buf_printf(&p->at, "%d",
                       v->field >= 0 ? field_layout(v->block->st, v->field, false).offset : 0);
            return true;
        }
        for (size_t i = 0; i < e->s->globals.n; i++)
            if (e->s->globals.p[i] == v)
                buf_printf(&p->at, "%d", e->uniform_at.p[i]);
        return true;
    }
    if (x->kind == EX_FIELD && find_place(e, x->a, p)) {
        const GField* f = &x->a->t.st->f[x->field];
        p->row_major    = f->row_major;
        buf_printf(&p->at, "+%d", field_layout(x->a->t.st, x->field, false).offset);
        return true;
    }
    if (x->kind != EX_INDEX || !(x->a->t.len || (x->a->t.cols > 1 && x->a->kind != EX_CALL)) ||
        !find_place(e, x->a, p))
        return false;
    if (x->a->kind == EX_VAR && x->a->var->block && x->a->var->field < 0) {
        p->slot += x->b->value ? x->b->value->i : 0;
        return true;
    }
    if (!x->a->t.len && p->row_major)
        return false;
    buf_printf(&p->at, "+%d*", x->a->t.len ? layout_of(x->a->t, p->row_major, 0).array_stride : 16);
    emit_index(e, &p->at, x->b, x->a->t.len ? x->a->t.len : x->a->t.cols);
    return true;
}

/**
 * Write the reading of a uniform; false when x is none.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param x (const Expr*)
 * @return (bool)
 */
static bool emit_uniform(Emit* e, Buf* b, const Expr* x) {
    Place p       = {0};
    const bool ok = find_place(e, x, &p);
    if (ok) {
        buf_printf(b, "%cl%d(g.", e->prefix, loader(e, x->t, p.row_major));
        if (p.slot >= 0)
            buf_printf(b, "b%d+", p.slot);
        else
            buf_puts(b, S("u+"));
        buf_puts(b, buf_str(&p.at));
        buf_putc(b, ')');
    }
    buf_free(&p.at);
    return ok;
}

/**
 * Count the samplers in a type.
 * @param t (GType)
 * @return (int)
 */
static int count_samplers(GType t) {
    int n = t.base == GL_BASE_SAMPLER;
    for (int i = 0; t.base == GL_BASE_STRUCT && i < t.st->n; i++)
        n += count_samplers(t.st->f[i].t);
    return n * MAX(t.len, 1);
}

/**
 * Return the first slot of the sampler x and, for one that a loop chooses, the index and how far
 * apart they are; -1 when x is a parameter.
 * @param e (const Emit*)
 * @param x (const Expr*)
 * @param loop (const Expr**)
 * @param step (int*)
 * @param n (int*)
 * @return (int)
 */
static int find_sampler(const Emit* e, const Expr* x, const Expr** loop, int* step, int* n) {
    if (x->kind == EX_VAR) {
        for (size_t i = 0; x->var->storage == IN_UNIFORM && i < e->s->globals.n; i++)
            if (e->s->globals.p[i] == x->var)
                return e->sampler_at.p[i];
        return -1;
    }
    int at = find_sampler(e, x->a, loop, step, n);
    if (at < 0)
        return -1;
    if (x->kind == EX_FIELD) {
        for (int i = 0; i < x->field; i++)
            at += count_samplers(x->a->t.st->f[i].t);
        return at;
    }
    const int each = count_samplers(x->t);
    if (x->b->value)
        return at + each * CLAMP(x->b->value->i, 0, x->a->t.len - 1);
    *loop = x->b;
    *step = each;
    *n    = x->a->t.len;
    return at;
}

/**
 * Write a sampler: of a uniform, chosen by a loop, a whole array of them, or a parameter.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param x (const Expr*)
 * @return (void)
 */
static void emit_sampler(Emit* e, Buf* b, const Expr* x) {
    const Expr* loop = NULL;
    int step = 0, n = 0;
    const int at = find_sampler(e, x, &loop, &step, &n);
    if (at < 0) {
        if (x->kind == EX_INDEX) {
            emit_sampler(e, b, x->a);
            buf_puts(b, S(".v["));
            emit_index(e, b, x->b, x->a->t.len);
            buf_putc(b, ']');
        } else if (x->kind == EX_FIELD) {
            emit_expr(e, b, x->a);
            buf_printf(b, ".m_" STR_FMT, STR_ARG(x->a->t.st->f[x->field].name));
        } else {
            emit_name(e, b, x->var);
        }
        return;
    }
    if (x->t.len) {
        emit_type(e, b, x->t);
        buf_puts(b, S("{{"));
        for (int i = 0; i < x->t.len; i++)
            buf_printf(b, "%sg.t%d", i ? "," : "", at + i);
        buf_puts(b, S("}}"));
    } else if (loop) {
        bool fresh;
        char key[60];
        snprintf(key, sizeof key, "pick %d %d %d", at, step, n);
        const int id = helper(e, str_c(key), &fresh);
        if (fresh) {
            buf_puts(&e->helpers, S("static "));
            emit_type(e, &e->helpers, x->t);
            buf_printf(&e->helpers, " %cp%d(thread %cC& g,int i){switch(i){", e->prefix, id,
                       e->prefix);
            for (int i = 1; i < n; i++)
                buf_printf(&e->helpers, "case %d:return g.t%d;", i, at + i * step);
            buf_printf(&e->helpers, "default:return g.t%d;}}\n", at);
        }
        buf_printf(b, "%cp%d(g,int(", e->prefix, id);
        emit_expr(e, b, loop);
        buf_puts(b, S("))"));
    } else {
        buf_printf(b, "g.t%d", at);
    }
}

/**
 * Write a uniform struct with samplers in it, or an array of them, piece by piece; false when x is
 * the parameter of a function.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param x (const Expr*)
 * @return (bool)
 */
static bool emit_mixed(Emit* e, Buf* b, const Expr* x) {
    const Expr* loop = NULL;
    int step = 0, n = 0;
    if (find_sampler(e, x, &loop, &step, &n) < 0)
        return false;
    emit_type(e, b, x->t);
    buf_puts(b, x->t.len ? S("{{") : S("{"));
    const int parts = x->t.len ? x->t.len : x->t.st->n;
    for (int i = 0; i < parts; i++) {
        Cell at         = {.i = i};
        const Expr k    = {.kind = EX_LIT, .t = TYPE(GL_BASE_INT, 1, 1), .value = &at};
        const Expr part = {.kind  = x->t.len ? EX_INDEX : EX_FIELD,
                           .field = i,
                           .a     = (Expr*)x,
                           .b     = (Expr*)&k,
                           .t     = x->t.len ? type_element(x->t) : x->t.st->f[i].t};
        if (i)
            buf_putc(b, ',');
        emit_expr(e, b, &part);
    }
    buf_puts(b, x->t.len ? S("}}") : S("}"));
    return true;
}

/**
 * Write the parts of a constructor that has to take its arguments apart, as function "cN".
 * @param e (Emit*)
 * @param x (const Expr*)
 * @return (int)
 */
static int maker(Emit* e, const Expr* x) {
    Buf key = {0}, body = {0};
    bool fresh;
    emit_type(e, &key, x->t);
    for (int i = 0; i < x->nargs; i++) {
        buf_putc(&key, i ? ',' : '(');
        emit_type(e, &key, x->args[i]->t);
        buf_printf(&key, " a%d", i);
    }
    const int id = helper(e, buf_str(&key), &fresh);
    if (!fresh) {
        buf_free(&key);
        return id;
    }
    const GType t = x->t, a = x->args[0]->t;
    const bool matrix = x->nargs == 1 && a.cols > 1 && t.cols > 1;
    buf_puts(&body, S("static "));
    emit_type(e, &body, t);
    buf_printf(&body, " %cc%d" STR_FMT "){return ", e->prefix, id,
               STR_ARG(str_sub(buf_str(&key), (size_t)str_find_ch(buf_str(&key), '('), key.n)));
    emit_type(e, &body, t);
    int arg = 0, used = 0;
    for (int i = 0; i < t.rows * t.cols; i++) {
        const int col = i / t.rows, row = i % t.rows;
        buf_putc(&body, i ? ',' : '(');
        if (matrix) {
            if (col < a.cols && row < a.rows)
                buf_printf(&body, "a0[%d][%d]", col, row);
            else
                buf_puts(&body, col == row ? S("1.0f") : S("0.0f"));
            continue;
        }
        const GType g = x->args[arg]->t;
        emit_type(e, &body, TYPE(t.base, 1, 1));
        if (type_scalar(g))
            buf_printf(&body, "(a%d)", arg);
        else if (g.cols > 1)
            buf_printf(&body, "(a%d[%d][%d])", arg, used / g.rows, used % g.rows);
        else
            buf_printf(&body, "(a%d[%d])", arg, used);
        if (++used == g.rows * g.cols && arg + 1 < x->nargs) {
            arg++;
            used = 0;
        }
    }
    buf_puts(&body, S(");}\n"));
    buf_puts(&e->helpers, buf_str(&body));
    buf_free(&key);
    buf_free(&body);
    return id;
}

/**
 * Write arguments with ',' between them.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param x (const Expr*)
 * @return (void)
 */
static void emit_args(Emit* e, Buf* b, const Expr* x) {
    for (int i = 0; i < x->nargs; i++) {
        if (i)
            buf_putc(b, ',');
        emit_expr(e, b, x->args[i]);
    }
}

/**
 * Write a constructor.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param x (const Expr*)
 * @return (void)
 */
static void emit_ctor(Emit* e, Buf* b, const Expr* x) {
    const GType t = x->t;
    if (t.len || t.base == GL_BASE_STRUCT) {
        emit_type(e, b, t);
        buf_puts(b, t.len ? S("{{") : S("{"));
        emit_args(e, b, x);
        buf_puts(b, t.len ? S("}}") : S("}"));
        return;
    }
    const GType a = x->args[0]->t;

    const bool same = x->nargs == 1 && (type_scalar(a) || (a.rows == t.rows && a.cols == t.cols));
    if (same) {
        emit_type(e, b, t);
        buf_putc(b, '(');
        if (t.cols > 1 && a.base != GL_BASE_FLOAT)
            buf_puts(b, S("float"));
        buf_putc(b, '(');
        emit_args(e, b, x);
        buf_puts(b, S("))"));
        return;
    }
    buf_printf(b, "%cc%d(", e->prefix, maker(e, x));
    emit_args(e, b, x);
    buf_putc(b, ')');
}

/**
 * Tell whether something happens when an expression is worked out, so that it must not be twice.
 * @param x (const Expr*)
 * @return (bool)
 */
static bool acts(const Expr* x) {
    if (!x || x->value)
        return false;
    if (x->kind == EX_ASSIGN || x->kind == EX_CALL || (x->kind == EX_UNARY && x->op >= OP_PREINC))
        return true;
    for (int i = 0; i < x->nargs; i++)
        if (acts(x->args[i]))
            return true;
    return acts(x->a) || acts(x->b) || acts(x->c);
}

/**
 * Return a place to write to whose indices can be read again: those that do something are put into
 * variables first, which are declared at b.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param x (Expr*)
 * @return (Expr*)
 */
static Expr* steady(Emit* e, Buf* b, Expr* x) {
    if (!acts(x) || (x->kind != EX_INDEX && x->kind != EX_FIELD && x->kind != EX_SWIZZLE))
        return x;
    Arena* mem = &e->p->mem;
    Expr* copy = arena_new(mem, Expr);
    *copy      = *x;
    copy->a    = steady(e, b, x->a);
    if (x->kind != EX_INDEX || !acts(x->b))
        return copy;
    GVar* v = arena_new(mem, GVar);
    v->t    = x->b->t;
    v->msl  = arena_printf(mem, "q%d", ++e->nhelpers).p;
    emit_type(e, b, v->t);
    buf_printf(b, " %s=", v->msl);
    emit_expr(e, b, x->b);
    buf_putc(b, ';');
    copy->b  = arena_new(mem, Expr);
    *copy->b = (Expr){.kind = EX_VAR, .t = v->t, .var = v};
    return copy;
}

/**
 * Write a call whose function writes to its parameters: they are copies, which go back after it.
 * callee: what to call, with '('.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param x (const Expr*)
 * @param callee (Str)
 * @return (void)
 */
static void emit_call_out(Emit* e, Buf* b, const Expr* x, Str callee) {
    const int id     = ++e->nhelpers;
    const bool gives = x->t.base != GL_BASE_VOID;
    Expr** to        = arena_array(&e->p->mem, Expr*, x->nargs + 1);
    buf_puts(b, S("({"));
    for (int i = 0; i < x->nargs; i++) {
        const bool back = x->fn ? x->fn->params[i]->pass != PASS_IN : x->builtin->sig[i + 2] == 'g';
        to[i]           = back ? steady(e, b, x->args[i]) : NULL;
        emit_type(e, b, x->args[i]->t);
        buf_printf(b, " t%d_%d=", id, i);
        emit_expr(e, b, back ? to[i] : x->args[i]);
        buf_putc(b, ';');
    }
    if (gives) {
        emit_type(e, b, x->t);
        buf_printf(b, " r%d=", id);
    }
    buf_puts(b, callee);
    for (int i = 0; i < x->nargs; i++)
        buf_printf(b, "%st%d_%d", i ? "," : "", id, i);
    buf_puts(b, S(");"));
    for (int i = 0; i < x->nargs; i++) {
        if (!to[i])
            continue;
        emit_expr(e, b, to[i]);
        buf_printf(b, "=t%d_%d;", id, i);
    }
    if (gives)
        buf_printf(b, "r%d;", id);
    buf_puts(b, S("})"));
}

/**
 * Write a call of a function of the shader or of the language.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param x (const Expr*)
 * @return (void)
 */
static void emit_call(Emit* e, Buf* b, const Expr* x) {
    Buf callee = {0};
    bool out   = false;
    if (x->fn) {
        buf_printf(&callee, "%cf%d(g%s", e->prefix, x->fn->id, x->nargs ? "," : "");
        for (int i = 0; i < x->nargs; i++)
            out |= x->fn->params[i]->pass != PASS_IN;
    } else {
        buf_printf(&callee, "w_%s(", x->builtin->msl ? x->builtin->msl : x->builtin->name);
        out = strchr(x->builtin->sig, 'g') != NULL;
    }
    if (out) {
        emit_call_out(e, b, x, buf_str(&callee));
    } else {
        buf_puts(b, buf_str(&callee));
        emit_args(e, b, x);
        buf_putc(b, ')');
    }
    buf_free(&callee);
}

static const char* const op_text[] = {
    [OP_ADD] = "+",  [OP_SUB] = "-",   [OP_MUL] = "*",   [OP_DIV] = "/",   [OP_MOD] = "%",
    [OP_SHL] = "<<", [OP_SHR] = ">>",  [OP_AND] = "&",   [OP_OR] = "|",    [OP_XOR] = "^",
    [OP_LT] = "<",   [OP_GT] = ">",    [OP_LE] = "<=",   [OP_GE] = ">=",   [OP_EQ] = "==",
    [OP_NE] = "!=",  [OP_LAND] = "&&", [OP_LOR] = "||",  [OP_LXOR] = "!=", [OP_NEG] = "-",
    [OP_POS] = "+",  [OP_NOT] = "!",   [OP_BITNOT] = "~"};

/**
 * Write "a, b" or "a op b" between two pieces of text.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param before (const char*)
 * @param x (const Expr*)
 * @param between (const char*)
 * @param after (const char*)
 * @return (void)
 */
static void emit_pair(Emit* e, Buf* b, const char* before, const Expr* x, const char* between,
                      const char* after) {
    buf_puts(b, str_c(before));
    emit_expr(e, b, x->a);
    buf_puts(b, str_c(between));
    emit_expr(e, b, x->b);
    buf_puts(b, str_c(after));
}

/**
 * Write a == b or a != b.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param x (const Expr*)
 * @return (void)
 */
static void emit_equal(Emit* e, Buf* b, const Expr* x) {
    const GType t   = x->a->t;
    const bool same = x->op == OP_EQ;
    char f[24]      = "mo_eq(";
    if (type_plain(t) && t.cols == 1) {
        emit_pair(e, b, t.rows == 1 ? "(" : same ? "all(" : "any(", x, same ? "==" : "!=", ")");
        return;
    }
    if (!type_plain(t))
        snprintf(f, sizeof f, "%ce%d(", e->prefix, equality(e, t));
    if (!same)
        buf_putc(b, '!');
    emit_pair(e, b, f, x, ",", ")");
}

/**
 * Write a op b, an assignment's as well.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param op (Op)
 * @param x (const Expr*)
 * @return (void)
 */
static void emit_operation(Emit* e, Buf* b, Op op, const Expr* x) {
    static const char* const names[] = {
        [OP_ADD] = "mo_add(", [OP_SUB] = "mo_sub(", [OP_DIV] = "mo_div("};
    const bool matrix = x->a->t.cols > 1 || x->b->t.cols > 1;
    if (matrix && op != OP_MUL && op <= OP_DIV) {
        emit_pair(e, b, names[op], x, ",", ")");
    } else if (op == OP_SHL || op == OP_SHR) {
        buf_putc(b, '(');
        emit_expr(e, b, x->a);
        buf_puts(b, str_c(op_text[op]));
        buf_putc(b, '(');
        emit_type(e, b, type_scalar(x->b->t) ? TYPE(x->a->t.base, 1, 1) : x->a->t);
        buf_putc(b, '(');
        emit_expr(e, b, x->b);
        buf_puts(b, S(")&31))"));
    } else {
        emit_pair(e, b, "(", x, op_text[op], ")");
    }
}

/**
 * Write ++ and --, on any type.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param x (const Expr*)
 * @return (void)
 */
static void emit_step(Emit* e, Buf* b, const Expr* x) {
    const bool up    = x->op == OP_PREINC || x->op == OP_POSTINC;
    const bool after = x->op == OP_POSTINC || x->op == OP_POSTDEC;
    if (x->t.cols > 1) {
        if (after)
            buf_puts(b, up ? S("mo_sub(") : S("mo_add("));
        buf_putc(b, '(');
        emit_expr(e, b, x->a);
        buf_puts(b, up ? S("=mo_add(") : S("=mo_sub("));
        emit_expr(e, b, x->a);
        buf_puts(b, after ? S(",1.0f)),1.0f)") : S(",1.0f))"));
        return;
    }
    if (after)
        buf_putc(b, '(');
    buf_putc(b, '(');
    emit_expr(e, b, x->a);
    buf_puts(b, up ? S("+=") : S("-="));
    emit_type(e, b, x->t);
    buf_puts(b, S("(1))"));
    if (after) {
        buf_putc(b, up ? '-' : '+');
        emit_type(e, b, x->t);
        buf_puts(b, S("(1))"));
    }
}

/**
 * Write an assignment.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param x (const Expr*)
 * @return (void)
 */
static void emit_assign(Emit* e, Buf* b, const Expr* x) {
    const bool plain = x->op != OP_NONE && x->a->t.cols == 1 && x->b->t.cols == 1 &&
                       x->op != OP_SHL && x->op != OP_SHR;
    if (x->op != OP_NONE && !plain && acts(x->a)) {
        Expr again = *x;
        buf_puts(b, S("({"));
        again.a = steady(e, b, x->a);
        if (!acts(again.a))
            emit_assign(e, b, &again);
        buf_puts(b, S(";})"));
        return;
    }
    buf_putc(b, '(');
    emit_expr(e, b, x->a);
    if (plain)
        buf_puts(b, str_c(op_text[x->op]));
    buf_putc(b, '=');
    if (x->op == OP_NONE || plain)
        emit_expr(e, b, x->b);
    else
        emit_operation(e, b, x->op, x);
    buf_putc(b, ')');
}

/**
 * Write an operator on one value.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param x (const Expr*)
 * @return (void)
 */
static void emit_unary(Emit* e, Buf* b, const Expr* x) {
    if (x->op >= OP_PREINC) {
        emit_step(e, b, x);
        return;
    }
    if (x->op == OP_NEG && x->t.cols > 1)
        buf_puts(b, S("mo_neg("));
    else
        buf_printf(b, "(%s", op_text[x->op]);
    emit_expr(e, b, x->a);
    buf_putc(b, ')');
}

/**
 * Write a[i].
 * @param e (Emit*)
 * @param b (Buf*)
 * @param x (const Expr*)
 * @return (void)
 */
static void emit_element(Emit* e, Buf* b, const Expr* x) {
    const GType a = x->a->t;
    emit_expr(e, b, x->a);
    buf_puts(b, a.len ? S(".v[") : S("["));
    emit_index(e, b, x->b, a.len ? a.len : a.cols > 1 ? a.cols : a.rows);
    buf_putc(b, ']');
}

/**
 * Write an expression.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param x (const Expr*)
 * @return (void)
 */
static void emit_expr(Emit* e, Buf* b, const Expr* x) {
    e->cut |= b->n > GLSL_TEXT_MAX;
    if (e->cut)
        return;
    if (x->value && type_plain(x->t)) {
        emit_value(e, b, x->t, x->value);
        return;
    }
    if (x->t.base == GL_BASE_SAMPLER) {
        emit_sampler(e, b, x);
        return;
    }
    if (type_has_sampler(x->t) ? emit_mixed(e, b, x) : emit_uniform(e, b, x))
        return;
    switch ((ExprKind)x->kind) {
    case EX_VAR:
        emit_name(e, b, x->var);
        break;
    case EX_UNARY:
        emit_unary(e, b, x);
        break;
    case EX_BINARY:
        if (x->op == OP_EQ || x->op == OP_NE)
            emit_equal(e, b, x);
        else
            emit_operation(e, b, x->op, x);
        break;
    case EX_ASSIGN:
        emit_assign(e, b, x);
        break;
    case EX_COND:
        buf_putc(b, '(');
        emit_expr(e, b, x->a);
        buf_putc(b, '?');
        emit_expr(e, b, x->b);
        buf_putc(b, ':');
        emit_expr(e, b, x->c);
        buf_putc(b, ')');
        break;
    case EX_COMMA:
        emit_pair(e, b, "(", x, ",", ")");
        break;
    case EX_CALL:
    case EX_BUILTIN:
        emit_call(e, b, x);
        break;
    case EX_CTOR:
        emit_ctor(e, b, x);
        break;
    case EX_FIELD:
        emit_expr(e, b, x->a);
        buf_printf(b, ".m_" STR_FMT, STR_ARG(x->a->t.st->f[x->field].name));
        break;
    case EX_SWIZZLE:
        emit_expr(e, b, x->a);
        buf_putc(b, '.');
        for (int i = 0; i < x->t.rows; i++)
            buf_putc(b, "xyzw"[x->swizzle[i]]);
        break;
    case EX_INDEX:
        emit_element(e, b, x);
        break;
    case EX_LIT:
    case EX_LENGTH:
        break;
    }
}

static void emit_stmt(Emit* e, Buf* b, const GStmt* s);

/**
 * Write a declaration. hoisted: the names were declared before, only values are given.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param s (const GStmt*)
 * @param hoisted (bool)
 * @return (void)
 */
static void emit_decl(Emit* e, Buf* b, const GStmt* s, bool hoisted) {
    for (int i = 0; i < s->nvars; i++) {
        const GVar* v = s->vars[i];
        if (!hoisted) {
            emit_type(e, b, v->t);
            buf_putc(b, ' ');
        }
        emit_name(e, b, v);
        if (v->init) {
            buf_putc(b, '=');
            emit_expr(e, b, v->init);
        } else if (hoisted) {
            buf_putc(b, '=');
            emit_type(e, b, v->t);
            buf_puts(b, S("{}"));
        } else {
            buf_puts(b, S("{}"));
        }
        buf_puts(b, S(";\n"));
    }
}

/**
 * Write a loop. The counter of turns is part of the condition, so that continue counts too.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param s (const GStmt*)
 * @return (void)
 */
static void emit_loop(Emit* e, Buf* b, const GStmt* s) {
    static const char limit[] = "++g.turns<" TURNS_MAX;
    if (s->kind == SM_DO) {
        buf_puts(b, S("do{"));
        emit_stmt(e, b, s->body);
        buf_puts(b, S("}while(("));
        emit_expr(e, b, s->e);
        buf_printf(b, ")&&%s);\n", limit);
        return;
    }
    buf_putc(b, '{');
    if (s->init)
        emit_stmt(e, b, s->init);
    buf_puts(b, S("for(;"));
    if (s->e) {
        buf_putc(b, '(');
        emit_expr(e, b, s->e);
        buf_putc(b, ')');
    }
    if (s->counted)
        buf_printf(b, "%s%s", s->e ? "&&" : "", limit);
    buf_putc(b, ';');
    if (s->step)
        emit_expr(e, b, s->step);
    buf_puts(b, S("){"));
    emit_stmt(e, b, s->body);
    buf_puts(b, S("}}\n"));
}

/**
 * Write a switch. Its declarations come first: a label cannot jump over one.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param s (const GStmt*)
 * @return (void)
 */
static void emit_switch(Emit* e, Buf* b, const GStmt* s) {
    buf_putc(b, '{');
    for (const GStmt* i = s->body->body; i; i = i->next)
        for (int k = 0; i->kind == SM_DECL && k < i->nvars; k++) {
            emit_type(e, b, i->vars[k]->t);
            buf_putc(b, ' ');
            emit_name(e, b, i->vars[k]);
            buf_puts(b, S("{};\n"));
        }
    buf_puts(b, S("switch("));
    emit_expr(e, b, s->e);
    buf_puts(b, S("){"));
    for (const GStmt* i = s->body->body; i; i = i->next)
        if (i->kind == SM_DECL)
            emit_decl(e, b, i, true);
        else
            emit_stmt(e, b, i);
    buf_puts(b, S("}}\n"));
}

/**
 * Write a statement.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param s (const GStmt*)
 * @return (void)
 */
static void emit_stmt(Emit* e, Buf* b, const GStmt* s) {
    switch ((StmtKind)s->kind) {
    case SM_EXPR:
        if (s->e) {
            emit_expr(e, b, s->e);
            buf_puts(b, S(";\n"));
        }
        break;
    case SM_DECL:
        emit_decl(e, b, s, false);
        break;
    case SM_BLOCK:
        buf_putc(b, '{');
        for (const GStmt* i = s->body; i; i = i->next)
            emit_stmt(e, b, i);
        buf_puts(b, S("}\n"));
        break;
    case SM_IF:
        buf_puts(b, S("if("));
        emit_expr(e, b, s->e);
        buf_puts(b, S("){"));
        emit_stmt(e, b, s->body);
        buf_puts(b, S("}"));
        if (s->other) {
            buf_puts(b, S("else{"));
            emit_stmt(e, b, s->other);
            buf_puts(b, S("}"));
        }
        buf_putc(b, '\n');
        break;
    case SM_FOR:
    case SM_WHILE:
    case SM_DO:
        emit_loop(e, b, s);
        break;
    case SM_SWITCH:
        emit_switch(e, b, s);
        break;
    case SM_CASE:
        buf_puts(b, S("case "));
        emit_expr(e, b, s->e);
        buf_puts(b, S(":;\n"));
        break;
    case SM_DEFAULT:
        buf_puts(b, S("default:;\n"));
        break;
    case SM_BREAK:
        buf_puts(b, S("break;\n"));
        break;
    case SM_CONTINUE:
        buf_puts(b, S("continue;\n"));
        break;
    case SM_RETURN:
        buf_puts(b, S("return "));
        if (s->e)
            emit_expr(e, b, s->e);
        buf_puts(b, S(";\n"));
        break;
    case SM_DISCARD:
        buf_puts(b, S("discard_fragment();\n"));
        break;
    }
}

/**
 * Write the head of a function.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param f (const GFunc*)
 * @return (void)
 */
static void emit_head(Emit* e, Buf* b, const GFunc* f) {
    buf_puts(b, S("static "));
    emit_type(e, b, f->ret);
    buf_printf(b, " %cf%d(thread %cC& g", e->prefix, f->id, e->prefix);
    for (int i = 0; i < f->nparams; i++) {
        const GVar* v = f->params[i];
        buf_puts(b, v->pass == PASS_IN ? S(",") : S(",thread "));
        emit_type(e, b, v->t);
        buf_puts(b, v->pass == PASS_IN ? S(" ") : S("& "));
        emit_name(e, b, v);
    }
    buf_putc(b, ')');
}

/**
 * Write the structs of the shader.
 * @param e (Emit*)
 * @return (void)
 */
static void emit_structs(Emit* e) {
    for (size_t i = 0; i < e->s->structs.n; i++) {
        const GStruct* st = e->s->structs.p[i];
        buf_printf(e->out, "struct %cS%d{", e->prefix, st->id);
        for (int k = 0; k < st->n; k++) {
            emit_type(e, e->out, st->f[k].t);
            buf_printf(e->out, " m_" STR_FMT ";", STR_ARG(st->f[k].name));
        }
        buf_puts(e->out, S("};\n"));
    }
}

/**
 * Write the struct of all that is global.
 * @param e (Emit*)
 * @return (void)
 */
static void emit_context(Emit* e) {
    Buf* b = e->out;
    buf_printf(b, "struct %cC{int turns;constant uchar* u;", e->prefix);
    for (size_t i = 0; i < e->p->blocks.n; i++)
        if (e->p->blocks.p[i].slot[e->stage] >= 0)
            buf_printf(b, "constant uchar* b%d;", e->p->blocks.p[i].slot[e->stage]);
    for (i32 i = 0; i < e->p->nsamplers[e->stage]; i++) {
        emit_type(e, b, (GType){.base = GL_BASE_SAMPLER, .smp = e->p->samplers[e->stage][i]});
        buf_printf(b, " t%d;", i);
    }
    for (int i = 0; i < e->s->nbuiltin_vars; i++) {
        const GVar* v = &e->s->builtin_vars[i];
        if (v->storage != IN_BUILTIN)
            continue;
        emit_type(e, b, v->t);
        buf_printf(b, " %s;", v->msl);
    }
    for (size_t i = 0; i < e->s->globals.n; i++) {
        const GVar* v = e->s->globals.p[i];
        if (!v->in_context || v->storage == IN_UNIFORM)
            continue;
        emit_type(e, b, v->t);
        buf_printf(b, " %c%d_" STR_FMT ";", e->prefix, v->id, STR_ARG(str_cut(v->name, 40)));
    }
    buf_puts(b, S("};\n"));
}

/**
 * Write the functions of one stage and all they need. Function "Xf" of main is called by link.c.
 * @param e (Emit*)
 * @return (void)
 */
void emit_stage(Emit* e) {
    Buf body = {0}, constants = {0};
    emit_structs(e);
    emit_context(e);
    for (size_t i = 0; i < e->s->globals.n; i++) {
        const GVar* v = e->s->globals.p[i];
        if (v->storage != IN_CONST || v->in_context || (v->value && type_scalar(v->t)))
            continue;
        buf_puts(&constants, S("constant "));
        emit_type(e, &constants, v->t);
        buf_putc(&constants, ' ');
        emit_name(e, &constants, v);
        buf_putc(&constants, '=');
        emit_expr(e, &constants, v->init);
        buf_puts(&constants, S(";\n"));
    }
    buf_printf(&body, "static void %c_init(thread %cC& g){\n", e->prefix, e->prefix);
    for (size_t i = 0; i < e->s->globals.n; i++) {
        const GVar* v = e->s->globals.p[i];
        if (!v->init || !v->in_context)
            continue;
        emit_name(e, &body, v);
        buf_putc(&body, '=');
        emit_expr(e, &body, v->init);
        buf_puts(&body, S(";\n"));
    }
    buf_puts(&body, S("}\n"));
    for (size_t i = 0; i < e->s->funcs.n; i++) {
        const GFunc* f = e->s->funcs.p[i];
        if (f->mark != 2)
            continue;
        emit_head(e, &constants, f);
        buf_puts(&constants, S(";\n"));
        emit_head(e, &body, f);
        emit_stmt(e, &body, f->body);
    }
    buf_puts(e->out, buf_str(&e->helpers));
    buf_puts(e->out, buf_str(&constants));
    buf_puts(e->out, buf_str(&body));
    buf_free(&body);
    buf_free(&constants);
}
