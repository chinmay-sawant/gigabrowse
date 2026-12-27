#include "internal.h"

/**
 * Tell whether two types are the same.
 * @param a (GType)
 * @param b (GType)
 * @return (bool)
 */
bool type_eq(GType a, GType b) {
    return a.base == b.base && a.len == b.len && a.st == b.st &&
           (a.base == GL_BASE_STRUCT || a.base == GL_BASE_VOID ||
            (a.base == GL_BASE_SAMPLER ? a.smp.shape == b.smp.shape && a.smp.gives == b.smp.gives &&
                                             a.smp.shadow == b.smp.shadow
                                       : a.rows == b.rows && a.cols == b.cols));
}

/**
 * Tell whether a type is a single number or bool.
 * @param t (GType)
 * @return (bool)
 */
bool type_scalar(GType t) { return type_plain(t) && t.rows == 1 && t.cols == 1; }

/**
 * Tell whether a type is a scalar, a vector or a matrix.
 * @param t (GType)
 * @return (bool)
 */
bool type_plain(GType t) { return !t.len && t.base >= GL_BASE_BOOL && t.base <= GL_BASE_FLOAT; }

/**
 * Tell whether there is a sampler anywhere in a type.
 * @param t (GType)
 * @return (bool)
 */
bool type_has_sampler(GType t) {
    return t.base == GL_BASE_SAMPLER || (t.base == GL_BASE_STRUCT && t.st->has_sampler);
}

/**
 * Tell whether there is an array anywhere in a type.
 * @param t (GType)
 * @return (bool)
 */
bool type_has_array(GType t) {
    if (t.len)
        return true;
    for (int i = 0; t.base == GL_BASE_STRUCT && i < t.st->n; i++)
        if (type_has_array(t.st->f[i].t))
            return true;
    return false;
}

/**
 * Count the numbers in a type, structs and arrays included; capped.
 * @param t (GType)
 * @return (int)
 */
int type_cells(GType t) {
    i64 n = 0;
    if (t.base == GL_BASE_STRUCT)
        for (int i = 0; i < t.st->n; i++)
            n += type_cells(t.st->f[i].t);
    else
        n = t.base == GL_BASE_SAMPLER ? 1 : t.rows * t.cols;
    n *= MAX(t.len, 1);
    return (int)MIN(n, 1 << 24);
}

/**
 * Return what an index into a value of this type gives.
 * @param t (GType)
 * @return (GType)
 */
GType type_element(GType t) {
    if (t.len)
        t.len = 0;
    else if (t.cols > 1)
        t.cols = 1;
    else
        t.rows = 1;
    return t;
}

/**
 * Return the number of GL for a plain type or a sampler.
 * @param t (GType)
 * @return (u32)
 */
u32 type_enum(GType t) {
    static const u32 vectors[4][4]  = {{0x8B56, 0x8B57, 0x8B58, 0x8B59},
                                       {0x1404, 0x8B53, 0x8B54, 0x8B55},
                                       {0x1405, 0x8DC6, 0x8DC7, 0x8DC8},
                                       {0x1406, 0x8B50, 0x8B51, 0x8B52}};
    static const u32 matrices[3][3] = {
        {0x8B5A, 0x8B65, 0x8B66}, {0x8B67, 0x8B5B, 0x8B68}, {0x8B69, 0x8B6A, 0x8B5C}};
    static const u32 samplers[3][GLSL_SHAPES] = {{0x8DCA, 0x8DCC, 0x8DCB, 0x8DCF},
                                                 {0x8DD2, 0x8DD4, 0x8DD3, 0x8DD7},
                                                 {0x8B5E, 0x8B60, 0x8B5F, 0x8DC1}};
    if (t.base == GL_BASE_SAMPLER && t.smp.shadow)
        return t.smp.shape == GLSL_2D ? 0x8B62 : t.smp.shape == GLSL_CUBE ? 0x8DC5 : 0x8DC4;
    if (t.base == GL_BASE_SAMPLER)
        return samplers[t.smp.gives - GL_BASE_INT][t.smp.shape];
    if (t.base == GL_BASE_STRUCT || t.base == GL_BASE_VOID)
        return 0;
    return t.cols > 1 ? matrices[t.cols - 2][t.rows - 2]
                      : vectors[t.base - GL_BASE_BOOL][t.rows - 1];
}

/**
 * Write a type as it is written in a shader.
 * @param c (Compiler*)
 * @param t (GType)
 * @return (Str)
 */
Str type_str(Compiler* c, GType t) {
    static const char* const scalars[]  = {"void", "bool", "int", "uint", "float"};
    static const char* const prefixes[] = {"", "b", "i", "u", ""};
    static const char* const shapes[]   = {"2D", "Cube", "3D", "2DArray"};
    Str s;
    if (t.base == GL_BASE_STRUCT)
        s = t.st->name;
    else if (t.base == GL_BASE_SAMPLER)
        s = arena_printf(c->mem, "%ssampler%s%s", prefixes[t.smp.gives], shapes[t.smp.shape],
                         t.smp.shadow ? "Shadow" : "");
    else if (t.cols > 1 && t.cols == t.rows)
        s = arena_printf(c->mem, "mat%d", t.cols);
    else if (t.cols > 1)
        s = arena_printf(c->mem, "mat%dx%d", t.cols, t.rows);
    else if (t.rows > 1)
        s = arena_printf(c->mem, "%svec%d", prefixes[t.base], t.rows);
    else
        s = str_c(scalars[t.base]);
    return t.len > 0   ? arena_printf(c->mem, STR_FMT "[%d]", STR_ARG(s), t.len)
           : t.len < 0 ? arena_printf(c->mem, STR_FMT "[]", STR_ARG(s))
                       : s;
}

/**
 * Make an expression of a type, which can neither be written nor is constant.
 * @param c (Compiler*)
 * @param kind (ExprKind)
 * @param t (GType)
 * @param line (i32)
 * @return (Expr*)
 */
Expr* expr_new(Compiler* c, ExprKind kind, GType t, i32 line) {
    Expr* e = arena_new(c->mem, Expr);
    e->kind = (u8)kind;
    e->t    = t;
    e->line = line;
    return e;
}

/**
 * Report operands that do not fit an operator.
 * @param c (Compiler*)
 * @param a (Expr*)
 * @param b (Expr*)
 * @param line (i32)
 * @return (void)
 */
static _Noreturn void bad_operands(Compiler* c, Expr* a, Expr* b, i32 line) {
    glsl_fail(c, line, S("operator"),
              "wrong operand types: no operation exists that takes '" STR_FMT "'%s" STR_FMT "%s",
              STR_ARG(type_str(c, a->t)), b ? " and '" : "", STR_ARG(b ? type_str(c, b->t) : S("")),
              b ? "'" : "");
}

/**
 * Return the type of an arithmetic operation, void when there is none.
 * @param op (Op)
 * @param a (GType)
 * @param b (GType)
 * @return (GType)
 */
static GType arithmetic(Op op, GType a, GType b) {
    const GType none = {0};
    if (!type_plain(a) || !type_plain(b) || a.base != b.base || a.base == GL_BASE_BOOL)
        return none;
    if (op == OP_MOD && a.base == GL_BASE_FLOAT)
        return none;
    if (op == OP_MUL && (a.cols > 1 || b.cols > 1) && !type_scalar(a) && !type_scalar(b)) {
        if (a.cols == 1)
            return a.rows == b.rows ? TYPE(a.base, b.cols, 1) : none;
        return a.cols == b.rows ? TYPE(a.base, a.rows, b.cols) : none;
    }
    if (type_scalar(b) || type_eq(a, b))
        return a;
    return type_scalar(a) ? b : none;
}

/**
 * Return the type of a bit operation or shift, void when there is none.
 * @param c (const Compiler*)
 * @param op (Op)
 * @param a (GType)
 * @param b (GType)
 * @return (GType)
 */
static GType bitwise(const Compiler* c, Op op, GType a, GType b) {
    const bool ints = type_plain(a) && type_plain(b) && a.cols == 1 && b.cols == 1 &&
                      (a.base == GL_BASE_INT || a.base == GL_BASE_UINT) &&
                      (b.base == GL_BASE_INT || b.base == GL_BASE_UINT);
    if (!c->s->es3 || !ints)
        return (GType){0};
    if (op == OP_SHL || op == OP_SHR)
        return type_scalar(b) || a.rows == b.rows ? a : (GType){0};
    if (a.base != b.base)
        return (GType){0};
    return type_scalar(b) || a.rows == b.rows ? a : type_scalar(a) ? b : (GType){0};
}

/**
 * Check an operator between two values.
 * @param c (Compiler*)
 * @param op (Op)
 * @param a (Expr*)
 * @param b (Expr*)
 * @param line (i32)
 * @return (Expr*)
 */
Expr* check_binary(Compiler* c, Op op, Expr* a, Expr* b, i32 line) {
    const GType truth = TYPE(GL_BASE_BOOL, 1, 1);
    GType t           = {0};
    if (op >= OP_ADD && op <= OP_MOD) {
        if (op != OP_MOD || c->s->es3)
            t = arithmetic(op, a->t, b->t);
    } else if (op >= OP_SHL && op <= OP_XOR) {
        t = bitwise(c, op, a->t, b->t);
    } else if (op >= OP_LT && op <= OP_GE) {
        if (type_scalar(a->t) && type_eq(a->t, b->t) && a->t.base != GL_BASE_BOOL)
            t = truth;
    } else if (op == OP_EQ || op == OP_NE) {
        if (type_eq(a->t, b->t) && a->t.base != GL_BASE_VOID && !type_has_sampler(a->t) &&
            (c->s->es3 || !type_has_array(a->t)))
            t = truth;
    } else if (type_eq(a->t, truth) && type_eq(b->t, truth)) {
        t = truth;
    }
    if (t.base == GL_BASE_VOID)
        bad_operands(c, a, b, line);
    Expr* e     = expr_new(c, EX_BINARY, t, line);
    e->op       = (u8)op;
    e->a        = a;
    e->b        = b;
    e->constant = a->constant && b->constant;
    glsl_fold(c, e);
    return e;
}

/**
 * Fail unless e names something that can be written, and note that it is.
 * @param c (Compiler*)
 * @param e (Expr*)
 * @param line (i32)
 * @return (void)
 */
void check_writable(Compiler* c, Expr* e, i32 line) {
    if (!e->lvalue)
        glsl_fail(c, line, S("assign"), "l-value required");
    for (Expr* v = e; v; v = v->a)
        if (v->kind == EX_VAR)
            v->var->written = true;
        else if (v->kind == EX_SWIZZLE)
            for (int i = 0; i < v->t.rows; i++)
                for (int k = 0; k < i; k++)
                    if (v->swizzle[i] == v->swizzle[k])
                        glsl_fail(c, line, S("assign"), "a component is written twice");
}

/**
 * Check an operator on one value.
 * @param c (Compiler*)
 * @param op (Op)
 * @param a (Expr*)
 * @param line (i32)
 * @return (Expr*)
 */
Expr* check_unary(Compiler* c, Op op, Expr* a, i32 line) {
    const bool number = type_plain(a->t) && a->t.base != GL_BASE_BOOL;
    bool ok           = number;
    if (op == OP_NOT)
        ok = type_scalar(a->t) && a->t.base == GL_BASE_BOOL;
    else if (op == OP_BITNOT)
        ok = c->s->es3 && number && a->t.base != GL_BASE_FLOAT;
    if (!ok)
        bad_operands(c, a, NULL, line);
    if (op >= OP_PREINC)
        check_writable(c, a, line);
    Expr* e     = expr_new(c, EX_UNARY, a->t, line);
    e->op       = (u8)op;
    e->a        = a;
    e->constant = a->constant && op < OP_PREINC;
    glsl_fold(c, e);
    return e;
}

/**
 * Check a = b, or a op= b when op is not OP_NONE.
 * @param c (Compiler*)
 * @param op (Op)
 * @param a (Expr*)
 * @param b (Expr*)
 * @param line (i32)
 * @return (Expr*)
 */
Expr* check_assign(Compiler* c, Op op, Expr* a, Expr* b, i32 line) {
    check_writable(c, a, line);
    if (op != OP_NONE) {
        if (!type_eq(check_binary(c, op, a, b, line)->t, a->t))
            bad_operands(c, a, b, line);
    } else if (!type_eq(a->t, b->t)) {
        glsl_fail(c, line, S("assign"), "cannot convert from '" STR_FMT "' to '" STR_FMT "'",
                  STR_ARG(type_str(c, b->t)), STR_ARG(type_str(c, a->t)));
    }
    if (type_has_sampler(a->t) || (!c->s->es3 && type_has_array(a->t)))
        glsl_fail(c, line, S("assign"), "this type cannot be assigned");
    Expr* e = expr_new(c, EX_ASSIGN, a->t, line);
    e->op   = (u8)op;
    e->a    = a;
    e->b    = b;
    return e;
}

/**
 * Check q ? a : b.
 * @param c (Compiler*)
 * @param q (Expr*)
 * @param a (Expr*)
 * @param b (Expr*)
 * @param line (i32)
 * @return (Expr*)
 */
Expr* check_cond(Compiler* c, Expr* q, Expr* a, Expr* b, i32 line) {
    if (!type_eq(q->t, TYPE(GL_BASE_BOOL, 1, 1)))
        glsl_fail(c, line, S("?:"), "boolean expression expected");
    if (!type_eq(a->t, b->t) || type_has_sampler(a->t) || type_has_array(a->t) ||
        a->t.base == GL_BASE_VOID)
        glsl_fail(c, line, S("?:"), "both values have to be of one type that can be chosen");
    Expr* e     = expr_new(c, EX_COND, a->t, line);
    e->a        = q;
    e->b        = a;
    e->c        = b;
    e->constant = q->constant && a->constant && b->constant;
    glsl_fold(c, e);
    return e;
}

/**
 * Check the arguments that make a struct or an array.
 * @param c (Compiler*)
 * @param t (GType*)
 * @param args (Expr**)
 * @param n (int)
 * @param line (i32)
 * @return (void)
 */
static void ctor_whole(Compiler* c, GType* t, Expr** args, int n, i32 line) {
    if (t->len < 0)
        t->len = n;
    if (n != (t->len ? t->len : t->st->n))
        glsl_fail(c, line, S("constructor"), "wrong number of arguments");
    for (int i = 0; i < n; i++)
        if (!type_eq(args[i]->t, t->len ? type_element(*t) : t->st->f[i].t))
            glsl_fail(c, line, S("constructor"), "wrong type of an argument");
    if (type_has_sampler(*t) || (!c->s->es3 && (t->len || type_has_array(*t))))
        glsl_fail(c, line, S("constructor"), "this type has no constructor");
}

/**
 * Check the constructor of a type.
 * @param c (Compiler*)
 * @param t (GType)
 * @param args (Expr**)
 * @param n (int)
 * @param line (i32)
 * @return (Expr*)
 */
Expr* check_ctor(Compiler* c, GType t, Expr** args, int n, i32 line) {
    if (t.base == GL_BASE_SAMPLER || t.base == GL_BASE_VOID || !n)
        glsl_fail(c, line, S("constructor"), "this type cannot be constructed like that");
    if (t.len || t.base == GL_BASE_STRUCT) {
        ctor_whole(c, &t, args, n, line);
    } else {
        const int need = t.rows * t.cols;
        int have       = 0;
        for (int i = 0; i < n; i++) {
            if (!type_plain(args[i]->t))
                glsl_fail(c, line, S("constructor"), "cannot convert an argument");
            if (have >= need)
                glsl_fail(c, line, S("constructor"), "too many arguments");
            if (args[i]->t.cols > 1 && t.cols > 1 && n > 1)
                glsl_fail(c, line, S("constructor"), "a matrix can only be made of one matrix");
            have += args[i]->t.rows * args[i]->t.cols;
        }
        const bool matrix = n == 1 && t.cols > 1 && args[0]->t.cols > 1;
        if (have < need && !(n == 1 && have == 1) && !matrix)
            glsl_fail(c, line, S("constructor"), "not enough data provided for construction");
    }
    Expr* e     = expr_new(c, EX_CTOR, t, line);
    e->args     = args;
    e->nargs    = n;
    e->constant = true;
    for (int i = 0; i < n; i++)
        e->constant &= args[i]->constant;
    glsl_fold(c, e);
    return e;
}

/**
 * Fail for an index that may not be computed where the language wants to know it.
 * @param c (Compiler*)
 * @param a (const Expr*)
 * @param line (i32)
 * @return (void)
 */
static void check_dynamic(Compiler* c, const Expr* a, i32 line) {
    if (a->t.base == GL_BASE_SAMPLER && c->s->es3)
        glsl_fail(c, line, S("[]"), "arrays of samplers need a constant index");
    const Expr* root = a;
    while (root->a && root->kind != EX_VAR)
        root = root->a;
    if (root->kind != EX_VAR)
        return;
    if (root->var->storage == IN_OUTPUT)
        glsl_fail(c, line, S("[]"), "outputs need a constant index");
}

/**
 * Check a[i].
 * @param c (Compiler*)
 * @param a (Expr*)
 * @param i (Expr*)
 * @param line (i32)
 * @return (Expr*)
 */
Expr* check_index(Compiler* c, Expr* a, Expr* i, i32 line) {
    if (!a->t.len && !(type_plain(a->t) && !type_scalar(a->t)))
        glsl_fail(c, line, S("[]"), "this value has no elements");
    if (!type_scalar(i->t) || (i->t.base != GL_BASE_INT && i->t.base != GL_BASE_UINT))
        glsl_fail(c, line, S("[]"), "integer expression required");
    if (a->t.len < 0)
        glsl_fail(c, line, S("[]"), "array without a size");
    const int n = a->t.len ? a->t.len : a->t.cols > 1 ? a->t.cols : a->t.rows;
    if (i->value &&
        (i->t.base == GL_BASE_INT ? i->value->i < 0 || i->value->i >= n : i->value->u >= (u32)n))
        glsl_fail(c, line, S("[]"), "index out of range");
    if (!i->constant)
        check_dynamic(c, a, line);
    Expr* e     = expr_new(c, EX_INDEX, type_element(a->t), line);
    e->a        = a;
    e->b        = i;
    e->lvalue   = a->lvalue;
    e->constant = a->constant && i->constant;
    glsl_fold(c, e);
    return e;
}

/**
 * Check a.name: a field or a choice of components.
 * @param c (Compiler*)
 * @param a (Expr*)
 * @param name (Str)
 * @param line (i32)
 * @return (Expr*)
 */
Expr* check_member(Compiler* c, Expr* a, Str name, i32 line) {
    static const char sets[3][5] = {"xyzw", "rgba", "stpq"};
    if (a->t.base == GL_BASE_STRUCT && !a->t.len) {
        for (int i = 0; i < a->t.st->n; i++)
            if (str_eq(a->t.st->f[i].name, name)) {
                Expr* e     = expr_new(c, EX_FIELD, a->t.st->f[i].t, line);
                e->a        = a;
                e->field    = i;
                e->lvalue   = a->lvalue;
                e->constant = a->constant;
                return e;
            }
        glsl_fail(c, line, name, "no such field in structure");
    }
    if (!type_plain(a->t) || a->t.cols > 1 || type_scalar(a->t))
        glsl_fail(c, line, name, "field selection requires a structure or a vector");
    if (!name.n || name.n > 4)
        glsl_fail(c, line, name, "illegal vector field selection");
    Expr* e = expr_new(c, EX_SWIZZLE, TYPE(a->t.base, (u8)name.n, 1), line);
    int set = 0;
    while (set < 3 && !strchr(sets[set], name.p[0]))
        set++;
    for (size_t i = 0; i < name.n; i++) {
        const char* at = set < 3 ? strchr(sets[set], name.p[i]) : NULL;
        if (!at || at - sets[set] >= a->t.rows)
            glsl_fail(c, line, name, "illegal vector field selection");
        e->swizzle[i] = (u8)(at - sets[set]);
    }
    e->a        = a;
    e->lvalue   = a->lvalue;
    e->constant = a->constant;
    glsl_fold(c, e);
    return e;
}

typedef struct Match {
    u8 n, n2;
    GType matrix;
    GlslSampler smp;
} Match;

/**
 * Tell whether a sampler is of the kind that a letter stands for.
 * @param code (char)
 * @param t (GType)
 * @param m (Match*)
 * @return (bool)
 */
static bool match_sampler(char code, GType t, Match* m) {
    static const char shapes[] = "scdaSC.A";
    const char* shape          = strchr(shapes, code);
    m->smp                     = t.smp;
    return !t.len && shape && t.smp.shape == (shape - shapes) % 4 &&
           t.smp.shadow == (shape - shapes >= 4);
}

/**
 * Match one argument with the letter of a signature; the letters are explained in builtin.c.
 * @param code (char)
 * @param t (GType)
 * @param m (Match*)
 * @return (bool)
 */
static bool match_arg(char code, GType t, Match* m) {
    static const char generic[] = "GIUBVWXY";
    static const char scalars[] = "f234ijkluwxob";
    static const u8 bases[]     = {GL_BASE_FLOAT, GL_BASE_INT, GL_BASE_UINT, GL_BASE_BOOL};
    static const u8 fixed[][2]  = {{GL_BASE_FLOAT, 1}, {GL_BASE_FLOAT, 2}, {GL_BASE_FLOAT, 3},
                                   {GL_BASE_FLOAT, 4}, {GL_BASE_INT, 1},   {GL_BASE_INT, 2},
                                   {GL_BASE_INT, 3},   {GL_BASE_INT, 4},   {GL_BASE_UINT, 1},
                                   {GL_BASE_UINT, 2},  {GL_BASE_UINT, 3},  {GL_BASE_UINT, 4},
                                   {GL_BASE_BOOL, 1}};
    const char* at              = strchr(generic, code);
    if (t.base == GL_BASE_SAMPLER)
        return match_sampler(code, t, m);
    if (!type_plain(t))
        return false;
    if (at || code == 'g' || code == 'v') {
        const ptrdiff_t k = at ? at - generic : code == 'g' ? 0 : 4;
        u8* n             = code == 'v' ? &m->n2 : &m->n;
        if (t.base != bases[k % 4] || t.cols > 1 || (k >= 4 && t.rows < 2) || (*n && *n != t.rows))
            return false;
        *n = t.rows;
        return true;
    }
    if (code == 'M' || code == 'Q') {
        if (t.cols < 2 || (code == 'Q' && t.cols != t.rows) ||
            (m->matrix.cols && !type_eq(m->matrix, t)))
            return false;
        m->matrix = t;
        return true;
    }
    at = strchr(scalars, code);
    return at && t.cols == 1 && t.base == fixed[at - scalars][0] &&
           t.rows == fixed[at - scalars][1];
}

/**
 * Return the type that the first letter of a signature stands for.
 * @param code (char)
 * @param m (const Match*)
 * @return (GType)
 */
static GType match_result(char code, const Match* m) {
    switch (code) {
    case 'G':
    case 'V':
        return TYPE(GL_BASE_FLOAT, m->n, 1);
    case 'I':
        return TYPE(GL_BASE_INT, m->n, 1);
    case 'U':
        return TYPE(GL_BASE_UINT, m->n, 1);
    case 'Y':
    case 'B':
        return TYPE(GL_BASE_BOOL, m->n, 1);
    case 'f':
        return TYPE(GL_BASE_FLOAT, 1, 1);
    case '2':
        return TYPE(GL_BASE_FLOAT, 2, 1);
    case '3':
        return TYPE(GL_BASE_FLOAT, 3, 1);
    case '4':
        return TYPE(GL_BASE_FLOAT, 4, 1);
    case 'j':
        return TYPE(GL_BASE_INT, 2, 1);
    case 'k':
        return TYPE(GL_BASE_INT, 3, 1);
    case 'u':
        return TYPE(GL_BASE_UINT, 1, 1);
    case 'b':
        return TYPE(GL_BASE_BOOL, 1, 1);
    case 'M':
    case 'Q':
        return m->matrix;
    case 'T':
        return TYPE(GL_BASE_FLOAT, m->matrix.cols, m->matrix.rows);
    case 'P':
        return TYPE(GL_BASE_FLOAT, m->n, m->n2);
    default:
        return TYPE(m->smp.gives, 4, 1);
    }
}

/**
 * Tell whether a function of the language is there for this shader.
 * @param c (const Compiler*)
 * @param b (const Builtin*)
 * @return (bool)
 */
static bool builtin_there(const Compiler* c, const Builtin* b) {
    if (!(b->versions & (c->s->es3 ? 2 : 1)))
        return false;
    switch (b->needs) {
    case NEED_FRAGMENT:
        return c->s->fragment;
    case NEED_VERTEX:
        return !c->s->fragment || c->s->es3;
    case NEED_DERIVATIVES:
        return c->s->fragment && (c->s->es3 || (c->on_extensions & EXT_DERIVATIVES));
    case NEED_LOD:
        return c->s->fragment && (c->on_extensions & EXT_LOD);
    default:
        return true;
    }
}

/**
 * Tell whether the language has a function of this name for this shader.
 * @param c (const Compiler*)
 * @param name (Str)
 * @return (bool)
 */
bool builtin_exists(const Compiler* c, Str name) {
    for (int i = 0; i < glsl_nbuiltins; i++)
        if (str_eq(name, str_c(glsl_builtins[i].name)) && builtin_there(c, &glsl_builtins[i]))
            return true;
    return false;
}

/**
 * Check a call of a function of the language; NULL when it has none of this name.
 * @param c (Compiler*)
 * @param name (Str)
 * @param args (Expr**)
 * @param n (int)
 * @param line (i32)
 * @return (Expr*)
 */
Expr* check_builtin(Compiler* c, Str name, Expr** args, int n, i32 line) {
    bool named = false;
    for (int i = 0; i < glsl_nbuiltins; i++) {
        const Builtin* b = &glsl_builtins[i];
        if (!str_eq(name, str_c(b->name)) || !builtin_there(c, b))
            continue;
        named    = true;
        Match m  = {0};
        bool fit = (int)strlen(b->sig) - 2 == n;
        for (int k = 0; fit && k < n; k++)
            fit = match_arg(b->sig[k + 2], args[k]->t, &m);
        if (!fit)
            continue;
        Expr* e     = expr_new(c, EX_BUILTIN, match_result(b->sig[0], &m), line);
        e->builtin  = b;
        e->args     = args;
        e->nargs    = n;
        e->constant = !strchr("scdaSCA", b->sig[2]);
        for (int k = 0; k < n; k++) {
            e->constant &= args[k]->constant;
            if (b->sig[k + 2] == 'g')
                check_writable(c, args[k], line);
        }
        for (int k = n - 1; str_ends(name, S("Offset")) && k > 1; k--)
            if (args[k]->t.base == GL_BASE_INT && args[k]->t.rows > 1) {
                if (!args[k]->value)
                    glsl_fail(c, line, name, "the offset has to be constant");
                for (int r = 0; r < args[k]->t.rows; r++)
                    if (args[k]->value[r].i < -8 || args[k]->value[r].i > 7)
                        glsl_fail(c, line, name, "the offset is out of range");
                break;
            }
        if (str_eq(name, S("isnan")) || str_eq(name, S("isinf")))
            c->s->strict = true;
        return e;
    }
    if (named)
        glsl_fail(c, line, name, "no matching overloaded function found");
    return NULL;
}
