#include "internal.h"
#include <math.h>
#include <stdio.h>

typedef VEC(Expr*) Exprs;

/**
 * Read arguments up to ')'; '(' was taken. They live in the arena.
 * @param c (Compiler*)
 * @param n (int*)
 * @return (Expr**)
 */
static Expr** arguments(Compiler* c, int* n) {
    Expr* few[8];
    Expr** args = few;
    int cap     = ARRAY_LEN(few);
    *n          = 0;
    if (tok_is(c, "void") && c->toks.p[c->at + 1].s.p[0] == ')')
        c->at++;
    while (!tok_is(c, ")")) {
        if (*n)
            tok_need(c, ",");
        if (*n == cap) {
            Expr** more = arena_array(c->mem, Expr*, cap * 2);
            memcpy(more, args, (size_t)cap * sizeof *args);
            args = more;
            cap *= 2;
        }
        args[(*n)++] = glsl_assignment(c);
    }
    tok_need(c, ")");
    Expr** out = arena_array(c->mem, Expr*, *n + 1);
    memcpy(out, args, (size_t)*n * sizeof *args);
    return out;
}

/**
 * Check a call of one of the shader's own functions.
 * @param c (Compiler*)
 * @param fn (GFunc*)
 * @param args (Expr**)
 * @param n (int)
 * @param line (i32)
 * @return (Expr*)
 */
static Expr* call(Compiler* c, GFunc* fn, Expr** args, int n, i32 line) {
    Expr* e  = expr_new(c, EX_CALL, fn->ret, line);
    e->fn    = fn;
    e->args  = args;
    e->nargs = n;
    for (int i = 0; i < n; i++)
        if (fn->params[i]->pass != PASS_IN)
            check_writable(c, args[i], line);
    if (c->fn)
        vec_push(&c->fn->calls, fn);
    return e;
}

/**
 * Read what follows a name and '(': a function call.
 * @param c (Compiler*)
 * @param name (Str)
 * @param line (i32)
 * @return (Expr*)
 */
static Expr* named_call(Compiler* c, Str name, i32 line) {
    int n;
    bool any    = false;
    Expr** args = arguments(c, &n);
    if (scope_hides_functions(c, name))
        glsl_fail(c, line, name, "function name expected");
    GFunc* fn = scope_overload(c, name, args, n, &any);
    if (fn)
        return call(c, fn, args, n, line);
    Expr* e = any && c->s->es3 ? NULL : check_builtin(c, name, args, n, line);
    if (!e)
        glsl_fail(c, line, name, "no matching overloaded function found");
    return e;
}

/**
 * Read a constructor whose type was read already.
 * @param c (Compiler*)
 * @param t (GType)
 * @param line (i32)
 * @return (Expr*)
 */
static Expr* constructor(Compiler* c, GType t, i32 line) {
    int n;
    if (tok_take(c, "[")) {
        if (!c->s->es3)
            glsl_fail(c, line, S("["), "array constructors need ES 3.00");
        if (tok_take(c, "]"))
            t.len = -1;
        else
            t.len = glsl_array_length(c);
    }
    tok_need(c, "(");
    Expr** args = arguments(c, &n);
    return check_ctor(c, t, args, n, line);
}

/**
 * Read a number.
 * @param c (Compiler*)
 * @return (Expr*)
 */
static Expr* number(Compiler* c) {
    const Tok* t = &c->toks.p[c->at++];
    char z[400];
    snprintf(z, sizeof z, STR_FMT, STR_ARG(str_cut(t->s, sizeof z - 1)));
    const u8 base = t->kind == TK_FLOAT  ? GL_BASE_FLOAT
                    : t->kind == TK_UINT ? GL_BASE_UINT
                                         : GL_BASE_INT;
    Expr* e       = expr_new(c, EX_LIT, TYPE(base, 1, 1), t->line);
    e->constant   = true;
    e->value      = arena_new(c->mem, Cell);
    if (t->kind == TK_UINT && !c->s->es3)
        glsl_fail(c, t->line, t->s, "unsigned integers need ES 3.00");
    if (base == GL_BASE_FLOAT) {
        if (!c->s->es3 && (t->s.p[t->s.n - 1] == 'f' || t->s.p[t->s.n - 1] == 'F'))
            glsl_fail(c, t->line, t->s, "a suffix at a float needs ES 3.00");
        const f64 v = strtod(z, NULL);
        e->value->f = (f32)(c->s->es3 ? v : MIN(v, 3.4028234663852886e38));
        return e;
    }
    bool bad = t->s.n > 40;
    for (size_t i = 1; z[0] == '0' && z[1] != 'x' && z[1] != 'X' && ch_digit(z[i]); i++)
        bad |= z[i] > '7';
    const u64 v = bad ? 0 : strtoull(z, NULL, 0);
    if (bad || v > UINT32_MAX)
        glsl_fail(c, t->line, t->s, "integer constant overflow");
    e->value->u = (u32)v;
    return e;
}

/**
 * Return the use of a variable.
 * @param c (Compiler*)
 * @param name (Str)
 * @param line (i32)
 * @return (Expr*)
 */
static Expr* variable(Compiler* c, Str name, i32 line) {
    GVar* v = scope_var(c, name);
    if (!v)
        glsl_fail(c, line, name, "undeclared identifier");
    if (v->storage == IN_BUILTIN && v->location && !(c->on_extensions & (u32)v->location))
        glsl_fail(c, line, name, "extension is disabled");
    v->used = true;
    c->s->draw_id |= v->location == EXT_MULTI_DRAW && v->storage == IN_BUILTIN;
    if (v->block)
        v->block->used = true;
    Expr* e     = expr_new(c, EX_VAR, v->t, line);
    e->var      = v;
    e->lvalue   = !v->readonly && v->storage != IN_CONST;
    e->constant = v->storage == IN_CONST;
    e->value    = v->value;
    return e;
}

/**
 * Return an expression that does one thing and has the value of another.
 * @param c (Compiler*)
 * @param a (Expr*)
 * @param b (Expr*)
 * @param line (i32)
 * @return (Expr*)
 */
static Expr* after(Compiler* c, Expr* a, Expr* b, i32 line) {
    Expr* e = expr_new(c, EX_COMMA, b->t, line);
    e->a    = a;
    e->b    = b;
    return e;
}

/**
 * Read a name, a number, a constructor, a call or something in parentheses.
 * @param c (Compiler*)
 * @return (Expr*)
 */
static Expr* primary(Compiler* c) {
    const Tok* t = tok(c);
    GType type;
    if (t->kind == TK_INT || t->kind == TK_UINT || t->kind == TK_FLOAT)
        return number(c);
    if (tok_take(c, "(")) {
        Expr* e = glsl_expression(c);
        tok_need(c, ")");
        return e;
    }
    if (tok_is(c, "true") || tok_is(c, "false")) {
        Expr* e     = expr_new(c, EX_LIT, TYPE(GL_BASE_BOOL, 1, 1), t->line);
        e->constant = true;
        e->value    = arena_new(c->mem, Cell);
        e->value->u = tok_is(c, "true");
        c->at++;
        return e;
    }
    if (t->kind != TK_WORD)
        glsl_fail(c, t->line, t->s, "syntax error");
    if (type_name(c, t->s, &type)) {
        c->at++;
        return constructor(c, type, t->line);
    }
    const Str name = t->s;
    const i32 line = t->line;
    const Tok* to  = &c->toks.p[c->at + 1];
    if (to->kind == TK_PUNCT && to->s.p[0] == '(') {
        c->at += 2;
        return named_call(c, name, line);
    }
    c->at++;
    return variable(c, name, line);
}

/**
 * Read what follows a value: indices, members, ++ and --.
 * @param c (Compiler*)
 * @return (Expr*)
 */
static Expr* postfix(Compiler* c) {
    Expr* e = primary(c);
    for (int n = 0;; n++) {
        const i32 line = tok(c)->line;
        if (n > DEPTH_MAX)
            glsl_fail(c, line, S(""), "the expression is too complex");
        if (tok_take(c, "[")) {
            Expr* i = glsl_expression(c);
            tok_need(c, "]");
            e = check_index(c, e, i, line);
        } else if (tok_take(c, ".")) {
            const Str name = tok(c)->s;
            if (tok(c)->kind != TK_WORD)
                glsl_fail(c, line, name, "syntax error");
            c->at++;
            if (c->s->es3 && e->t.len && str_eq(name, S("length")) && tok_take(c, "(")) {
                tok_need(c, ")");
                Expr* len     = expr_new(c, EX_LENGTH, TYPE(GL_BASE_INT, 1, 1), line);
                len->constant = true;
                len->value    = arena_new(c->mem, Cell);
                len->value->i = e->t.len;

                const bool acts = e->kind == EX_CALL || e->kind == EX_ASSIGN;
                e               = acts ? after(c, e, len, line) : len;
            } else {
                e = check_member(c, e, name, line);
            }
        } else if (tok_take(c, "++")) {
            e = check_unary(c, OP_POSTINC, e, line);
        } else if (tok_take(c, "--")) {
            e = check_unary(c, OP_POSTDEC, e, line);
        } else {
            if (e->t.base == GL_BASE_STRUCT && e->t.st->block)
                glsl_fail(c, line, e->t.st->name, "a block is no value");
            return e;
        }
    }
}

/**
 * Count one more level of nesting; what is too deep would need too much of our own stack.
 * @param c (Compiler*)
 * @return (void)
 */
static void deeper(Compiler* c) {
    if (++c->depth > DEPTH_MAX)
        glsl_fail(c, tok(c)->line, tok(c)->s, "the expression is too complex");
}

/**
 * Read operators before a value.
 * @param c (Compiler*)
 * @return (Expr*)
 */
static Expr* unary(Compiler* c) {
    static const struct {
        const char* s;
        u8 op;
    } ops[] = {{"-", OP_NEG},    {"+", OP_POS},     {"!", OP_NOT},
               {"~", OP_BITNOT}, {"++", OP_PREINC}, {"--", OP_PREDEC}};

    const i32 line = tok(c)->line;
    for (size_t i = 0; tok(c)->kind == TK_PUNCT && i < ARRAY_LEN(ops); i++)
        if (tok_take(c, ops[i].s)) {
            deeper(c);
            Expr* e = check_unary(c, ops[i].op, unary(c), line);
            c->depth--;
            return e;
        }
    return postfix(c);
}

/**
 * Return the level and operator of the token here; 0: none between values.
 * @param c (const Compiler*)
 * @param op (Op*)
 * @return (int)
 */
static int binary_op(const Compiler* c, Op* op) {
    static const struct {
        const char* s;
        u8 level, op;
    } ops[] = {{"*", 11, OP_MUL},  {"+", 10, OP_ADD},  {"-", 10, OP_SUB}, {"/", 11, OP_DIV},
               {"%", 11, OP_MOD},  {"<<", 9, OP_SHL},  {">>", 9, OP_SHR}, {"<", 8, OP_LT},
               {">", 8, OP_GT},    {"<=", 8, OP_LE},   {">=", 8, OP_GE},  {"==", 7, OP_EQ},
               {"!=", 7, OP_NE},   {"&", 6, OP_AND},   {"^", 5, OP_XOR},  {"|", 4, OP_OR},
               {"&&", 3, OP_LAND}, {"^^", 2, OP_LXOR}, {"||", 1, OP_LOR}};

    if (tok(c)->kind != TK_PUNCT)
        return 0;
    for (size_t i = 0; i < ARRAY_LEN(ops); i++)
        if (tok_is(c, ops[i].s)) {
            *op = ops[i].op;
            return ops[i].level;
        }
    return 0;
}

/**
 * Count how deep a chain of operators has become: the tree of a + b + c... leans to the left, and
 * whoever walks it goes that deep.
 * @param c (Compiler*)
 * @param e (const Expr*)
 * @param n (int)
 * @return (void)
 */
static void check_chain(Compiler* c, const Expr* e, int n) {
    if (n > 2000)
        glsl_fail(c, e->line, S(""), "the expression is too complex");
}

/**
 * Read operators above this level.
 * @param c (Compiler*)
 * @param above (int)
 * @return (Expr*)
 */
static Expr* binary(Compiler* c, int above) {
    Expr* a = unary(c);
    Op op;
    int level;
    for (int n = 0; (level = binary_op(c, &op)) > above; n++) {
        const i32 line = tok(c)->line;
        c->at++;
        deeper(c);
        Expr* b = binary(c, level);
        c->depth--;
        a = check_binary(c, op, a, b, line);
        check_chain(c, a, n);
    }
    return a;
}

/**
 * Read a ? b : c, or anything that binds tighter.
 * @param c (Compiler*)
 * @return (Expr*)
 */
Expr* glsl_conditional(Compiler* c) {
    Expr* q        = binary(c, 0);
    const i32 line = tok(c)->line;
    if (!tok_take(c, "?"))
        return q;
    deeper(c);
    Expr* a = glsl_expression(c);
    tok_need(c, ":");
    Expr* b = glsl_assignment(c);
    c->depth--;
    return check_cond(c, q, a, b, line);
}

/**
 * Read an assignment, or anything that binds tighter.
 * @param c (Compiler*)
 * @return (Expr*)
 */
Expr* glsl_assignment(Compiler* c) {
    static const struct {
        const char* s;
        u8 op;
    } ops[] = {{"=", OP_NONE}, {"+=", OP_ADD}, {"-=", OP_SUB},  {"*=", OP_MUL},
               {"/=", OP_DIV}, {"%=", OP_MOD}, {"<<=", OP_SHL}, {">>=", OP_SHR},
               {"&=", OP_AND}, {"|=", OP_OR},  {"^=", OP_XOR}};

    deeper(c);
    Expr* a        = glsl_conditional(c);
    const i32 line = tok(c)->line;
    for (size_t i = 0; tok(c)->kind == TK_PUNCT && i < ARRAY_LEN(ops); i++)
        if (tok_take(c, ops[i].s)) {
            a = check_assign(c, ops[i].op, a, glsl_assignment(c), line);
            break;
        }
    c->depth--;
    return a;
}

/**
 * Read expressions with ',' between them.
 * @param c (Compiler*)
 * @return (Expr*)
 */
Expr* glsl_expression(Compiler* c) {
    Expr* a = glsl_assignment(c);
    for (int n = 0; tok_is(c, ","); n++) {
        const i32 line = tok(c)->line;
        c->at++;
        Expr* b = glsl_assignment(c);
        Expr* e = after(c, a, b, line);
        if (c->s->es3 && (a->t.base == GL_BASE_VOID || b->t.base == GL_BASE_VOID ||
                          type_has_array(a->t) || type_has_array(b->t)))
            glsl_fail(c, line, S(","), "neither void nor arrays can stand here");
        if (!c->s->es3) {
            e->constant = a->constant && b->constant;
            e->value    = e->constant ? b->value : NULL;
        }
        a = e;
        check_chain(c, a, n);
    }
    return a;
}
