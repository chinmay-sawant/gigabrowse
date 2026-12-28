#include "internal.h"

/**
 * Fail because of a declaration.
 * @param m (WgslModule*)
 * @param d (const Decl*)
 * @param why (const char*)
 * @return (void)
 */
static _Noreturn void bad(WgslModule* m, const Decl* d, const char* why) {
    wgsl_fail(m, d->tok, "'" STR_FMT "' %s", STR_ARG(str_cut(d->name, 60)), why);
}

/**
 * Note that the function being checked uses a variable, an override or a function.
 * @param m (WgslModule*)
 * @param d (Decl*)
 * @return (void)
 */
void ck_use(WgslModule* m, Decl* d) {
    if (!m->fn)
        return;
    Decls* to = d->kind == D_FN ? &m->fn->calls : &m->fn->uses;
    m->work += to->n / 8;
    for (size_t i = 0; i < to->n; i++)
        if (to->p[i] == d)
            return;
    vec_push(to, d);
}

/**
 * Find the type and value of const, override or let, which come from its declaration or from what
 * it is set to.
 * @param m (WgslModule*)
 * @param d (Decl*)
 * @return (void)
 */
static void check_value(WgslModule* m, Decl* d) {
    const Type* t = d->type ? ex_type(m, d->type) : NULL;
    if (d->init) {
        ex_value(m, d->init);
        if (t)
            ex_to(m, d->init, t);
        else if (d->kind != D_CONST)
            ex_settle(m, d->init);
        t = d->init->t;
    }
    if (!t)
        bad(m, d, "needs a type or a value");
    d->t = t;
    if (d->kind == D_LET && t->kind == TY_PTR)
        return;
    if (!t->constructible)
        bad(m, d, "cannot have this type");
    if (d->kind == D_CONST) {
        if (!d->init->v)
            wgsl_fail(m, d->init->tok, "this is not known before the shader runs");
        d->v = d->init->v;
    }
    if (d->kind != D_OVERRIDE)
        return;
    if (!ty_is_scalar(t))
        bad(m, d, "cannot have this type");
    if (d->init && !d->init->v && !d->init->late)
        wgsl_fail(m, d->init->tok, "this is not known when the pipeline is made");
    if (d->attrs->id) {
        const i64 id = ex_count(m, d->attrs->id, "an id");
        if (id < 0 || id > 65535)
            wgsl_fail(m, d->attrs->id->tok, "an id goes from 0 to 65535");
        for (size_t i = 0; i < m->override_decls.n; i++)
            if (m->override_decls.p[i]->given_id == id)
                bad(m, d, "has the id of another override");
        d->given_id = (i32)id;
    }
    d->number = (i32)m->override_decls.n;
    vec_push(&m->override_decls, d);
}

/**
 * Check that memory which others see has a type that fits its address space.
 * @param m (WgslModule*)
 * @param d (const Decl*)
 * @return (void)
 */
static void check_shared(WgslModule* m, const Decl* d) {
    const Type* t = d->t;
    if (!t->shareable)
        bad(m, d, "cannot have this type in memory that others see");
    if (d->space == SP_UNIFORM && (!t->constructible || t->endless || t->has_atomic))
        bad(m, d, "cannot have this type as a uniform");
    if (t->has_atomic && d->access != WGSL_READ_WRITE)
        bad(m, d, "has atomic numbers and needs read_write");
}

/**
 * Check what a variable of the module begins with.
 * @param m (WgslModule*)
 * @param d (Decl*)
 * @return (void)
 */
static void check_beginning(WgslModule* m, Decl* d) {
    if (d->space != SP_PRIVATE)
        bad(m, d, "cannot begin with a value");
    ex_value(m, d->init);
    if (d->t)
        ex_to(m, d->init, d->t);
    else
        ex_settle(m, d->init);
    d->t = d->init->t;
    if (!d->init->v && !d->init->late)
        wgsl_fail(m, d->init->tok, "this is not known when the pipeline is made");
}

/**
 * Find the group and binding of a variable.
 * @param m (WgslModule*)
 * @param d (Decl*)
 * @param bound (bool) it needs them, or cannot have them
 * @return (void)
 */
static void check_place(WgslModule* m, Decl* d, bool bound) {
    const Attrs* a = d->attrs;
    if (bound != (a->group && a->binding) || (!bound && (a->group || a->binding)))
        bad(m, d, bound ? "needs @group and @binding" : "cannot have @group or @binding");
    if (bound) {
        const i64 g = ex_count(m, a->group, "a group"), b = ex_count(m, a->binding, "a binding");
        if (g < 0 || b < 0)
            bad(m, d, "cannot have a negative group or binding");
        d->group   = (u32)MIN(g, UINT32_MAX);
        d->binding = (u32)MIN(b, UINT32_MAX);
    }
}

/**
 * Check a variable of the module.
 * @param m (WgslModule*)
 * @param d (Decl*)
 * @return (void)
 */
static void check_module_var(WgslModule* m, Decl* d) {
    if (d->type)
        d->t = ex_type(m, d->type);
    if (d->space_arg) {
        d->space = (u8)ex_space(m, d->space_arg);
        if (d->space == SP_FUNCTION)
            bad(m, d, "is not in a function");
    }
    d->access = d->space == SP_UNIFORM || d->space == SP_STORAGE ? WGSL_READ : WGSL_READ_WRITE;
    if (d->access_arg) {
        d->access = (u8)ex_access(m, d->access_arg);
        if (d->space != SP_STORAGE || d->access == WGSL_WRITE)
            wgsl_fail(m, d->access_arg->tok, "this access mode is not possible here");
    }
    if (d->init)
        check_beginning(m, d);
    const bool bound = d->space == SP_UNIFORM || d->space == SP_STORAGE || !d->space;
    if (!d->space) {
        if (d->t->kind < TY_SAMPLER)
            bad(m, d, "needs an address space");
        d->space = SP_HANDLE;
    } else if (d->t->kind >= TY_PTR) {
        bad(m, d, "cannot have this type");
    }
    check_place(m, d, bound);
    if (d->space == SP_UNIFORM || d->space == SP_STORAGE)
        check_shared(m, d);
    if (d->space == SP_PRIVATE && !d->t->constructible)
        bad(m, d, "cannot have this type");
    if (d->space == SP_WORKGROUP && d->t->endless)
        bad(m, d, "needs a length");
    if (d->t->sized_late && d->space != SP_WORKGROUP)
        bad(m, d, "needs a length that is known here");
}

/**
 * Check the attributes that make something an input or output.
 * @param m (WgslModule*)
 * @param a (const Attrs*)
 * @param t (const Type*)
 * @param tok (u32)
 * @return (void)
 */
static void check_io(WgslModule* m, const Attrs* a, const Type* t, u32 tok) {
    if (!a->location)
        return;
    const i64 at  = ex_count(m, a->location, "a location");
    const Type* s = t->kind == TY_VEC ? t->of : t;
    if (at < 0 || at > 255)
        wgsl_fail(m, a->location->tok, "there is no such location");
    if (!ty_is_scalar(s) || s->kind == TY_BOOL)
        wgsl_fail(m, tok, "a location holds numbers or vectors of them");
    if (a->blend_src) {
        const i64 b = ex_count(m, a->blend_src, "blend_src");
        if (b < 0 || b > 1 || at)
            wgsl_fail(m, a->blend_src->tok, "blend_src is 0 or 1, at location 0");
    }
}

/**
 * Check a struct.
 * @param m (WgslModule*)
 * @param d (Decl*)
 * @return (void)
 */
static void check_struct(WgslModule* m, Decl* d) {
    Struct* s = d->s;
    if (s->n > 1024)
        bad(m, d, "has too many members");
    for (u32 i = 0; i < s->n; i++) {
        Member* x = &s->m[i];
        for (u32 k = 0; k < i; k++)
            if (str_eq(s->m[k].name, x->name))
                wgsl_fail(m, x->tok, "this member is there twice");
        x->t = ex_type(m, x->type);
        if (x->t->kind > TY_ATOMIC || x->t->kind == TY_VOID)
            wgsl_fail(m, x->tok, "a member cannot have this type");
        if (x->attrs->size) {
            const i64 n = ex_count(m, x->attrs->size, "a size");
            if (n < (i64)x->t->size || n > INT32_MAX)
                wgsl_fail(m, x->attrs->size->tok, "this size is not possible");
            x->size = (u32)n;
        }
        if (x->attrs->align) {
            const i64 n = ex_count(m, x->attrs->align, "an alignment");
            if (n < 1 || (n & (n - 1)) || n > INT32_MAX || n % (i64)x->t->align)
                wgsl_fail(m, x->attrs->align->tok, "this alignment is not possible");
            x->align = (u32)n;
        }
        check_io(m, x->attrs, x->t, x->tok);
    }
    d->t = ty_struct(m, s, d->tok);
}

/**
 * Check what a function takes and gives.
 * @param m (WgslModule*)
 * @param d (Decl*)
 * @return (void)
 */
static void check_signature(WgslModule* m, Decl* d) {
    for (u32 i = 0; i < d->nparams; i++) {
        Decl* p       = d->params[i];
        p->t          = ex_type(m, p->type);
        const bool ok = p->t->constructible || p->t->kind == TY_PTR || p->t->kind >= TY_SAMPLER;
        if (!ok || p->t->sized_late)
            bad(m, p, "cannot have this type");
        for (u32 k = 0; k < i; k++)
            if (str_eq(d->params[k]->name, p->name))
                bad(m, p, "is there twice");
        check_io(m, p->attrs, p->t, p->tok);
    }
    if (!d->gives_type)
        return;
    d->gives = ex_type(m, d->gives_type);
    if (!d->gives->constructible)
        bad(m, d, "cannot give this type");
    check_io(m, d->gives_attrs, d->gives, d->tok);
}

/**
 * Find out what a declaration of the module stands for, if that is not known yet.
 * @param m (WgslModule*)
 * @param d (Decl*)
 * @return (void)
 */
void ck_resolve(WgslModule* m, Decl* d) {
    if (d->state == 2)
        return;
    if (d->state == 1)
        bad(m, d, "depends on itself");
    d->state = 1;
    if (++m->depth > DEPTH_MAX)
        bad(m, d, "depends on too long a chain of others");
    const size_t floor = m->scope_floor;
    Decl* fn           = m->fn;
    m->scope_floor     = m->scope.n;
    m->fn              = NULL;
    switch ((DeclKind)d->kind) {
    case D_STRUCT:
        check_struct(m, d);
        break;
    case D_ALIAS:
        d->t = ex_type(m, d->type);
        break;
    case D_CONST:
    case D_OVERRIDE:
        check_value(m, d);
        break;
    case D_VAR:
        check_module_var(m, d);
        break;
    case D_FN:
        check_signature(m, d);
        break;
    default:
        break;
    }
    m->scope_floor = floor;
    m->fn          = fn;
    m->depth--;
    d->state = 2;
}

static void check_stmt(WgslModule* m, Stmt* s);

enum { ENDS_NEXT = 1, ENDS_BREAK = 2, ENDS_CONTINUE = 4, ENDS_RETURN = 8 };

static u32 behavior(WgslModule* m, const Stmt* s);

/**
 * Let a name be seen from here to the end of the block.
 * @param m (WgslModule*)
 * @param d (Decl*)
 * @return (void)
 */
static void declare(WgslModule* m, Decl* d) {
    for (size_t i = m->scope_base; i < m->scope.n; i++)
        if (str_eq(m->scope.p[i]->name, d->name))
            bad(m, d, "is declared twice");
    vec_push(&m->scope, d);
}

/**
 * Check the statements of a block, whose names end with it.
 * @param m (WgslModule*)
 * @param s (Stmt*)
 * @return (void)
 */
static void check_block(WgslModule* m, Stmt* s) {
    const size_t base = m->scope_base, n = m->scope.n;
    m->scope_base = n;
    for (Stmt* i = s->body; i; i = i->next)
        check_stmt(m, i);
    m->scope.n    = n;
    m->scope_base = base;
}

/**
 * Check a condition.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @return (void)
 */
static void check_condition(WgslModule* m, Expr* e) {
    if (ex_value(m, e)->kind != TY_BOOL)
        wgsl_fail(m, e->tok, "a condition is a bool");
}

/**
 * Check a local declaration.
 * @param m (WgslModule*)
 * @param d (Decl*)
 * @return (void)
 */
static void check_local(WgslModule* m, Decl* d) {
    if (d->kind != D_LOCAL) {
        check_value(m, d);
        declare(m, d);
        return;
    }
    if (d->space_arg && ex_space(m, d->space_arg) != SP_FUNCTION)
        bad(m, d, "is in a function");
    if (d->type)
        d->t = ex_type(m, d->type);
    if (d->init) {
        ex_value(m, d->init);
        if (d->t)
            ex_to(m, d->init, d->t);
        else
            ex_settle(m, d->init);
        d->t = d->init->t;
    }
    if (!d->t->constructible)
        bad(m, d, "cannot have this type");
    declare(m, d);
}

/**
 * Check the target of an assignment and return the type of what is there.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @return (const Type*)
 */
static const Type* check_target(WgslModule* m, Expr* e) {
    ex_check(m, e);
    if (e->t->kind != TY_REF)
        wgsl_fail(m, e->tok, "nothing can be assigned to this");
    if (!(e->t->access & WGSL_WRITE))
        wgsl_fail(m, e->tok, "this memory can only be read");
    if (!e->t->of->constructible)
        wgsl_fail(m, e->tok, "this cannot be assigned as a whole");
    return e->t->of;
}

/**
 * Check an assignment.
 * @param m (WgslModule*)
 * @param s (Stmt*)
 * @return (void)
 */
static void check_assign(WgslModule* m, Stmt* s) {
    if (!s->a) {
        ex_value(m, s->b);
        ex_settle(m, s->b);
        return;
    }
    const Type* t = check_target(m, s->a);
    if (s->op != '=') {
        Expr* old    = arena_new(&m->mem, Expr);
        Expr* both   = arena_new(&m->mem, Expr);
        *old         = *s->a;
        old->t       = t;
        const u32 op = s->op >> 16 ? OP2(s->op & 255, s->op >> 8 & 255) : s->op & 255;
        *both        = (Expr){.kind = EX_BINARY, .tok = s->tok, .op = op, .a = old, .b = s->b};
        ex_value(m, both);
        s->b = both;
    } else {
        ex_value(m, s->b);
    }
    ex_to(m, s->b, t);
}

/**
 * Check a switch.
 * @param m (WgslModule*)
 * @param s (Stmt*)
 * @return (void)
 */
static void check_switch(WgslModule* m, Stmt* s) {
    const Type* t = ex_value(m, s->a);
    int defaults  = 0;
    if (!ty_is_int(t))
        wgsl_fail(m, s->a->tok, "a switch takes a whole number");
    for (Stmt* c = s->body; c; c = c->next)
        for (u32 i = 0; i < c->nsel; i++) {
            const Type* k = ex_value(m, c->sel[i]);
            const Type* u = ty_is_int(k) ? ty_common(t, k) : NULL;
            if (!u || !c->sel[i]->v)
                wgsl_fail(m, c->sel[i]->tok, "a case is a known number of the type of the switch");
            t = u;
        }
    t = ty_concrete(m, t);
    ex_to(m, s->a, t);
    m->switches++;
    for (Stmt* c = s->body; c; c = c->next) {
        defaults += c->is_default;
        for (u32 i = 0; i < c->nsel; i++) {
            ex_to(m, c->sel[i], t);
            for (Stmt* o = s->body; o; o = o == c ? NULL : o->next)
                for (u32 k = 0; k < (o == c ? i : o->nsel); k++)
                    if (++m->work > WORK_MAX || o->sel[k]->v[0].i == c->sel[i]->v[0].i)
                        wgsl_fail(m, c->sel[i]->tok, "this case is there twice");
        }
        check_block(m, c->body);
    }
    m->switches--;
    if (defaults != 1)
        wgsl_fail(m, s->tok, "a switch needs one default");
}

/**
 * Tell whether an expression has the same value on every turn of a loop that does not write to
 * its counter: constants, parameters, let, and uniforms.
 * @param e (const Expr*)
 * @return (bool)
 */
bool ck_steady(const Expr* e) {
    if (e->v || e->late)
        return true;
    switch ((ExprKind)e->kind) {
    case EX_NAME:
        return e->d->kind == D_LET || e->d->kind == D_PARAM || e->d->space == SP_UNIFORM;
    case EX_BINARY:
        return ck_steady(e->a) && ck_steady(e->b);
    case EX_NEG:
    case EX_MEMBER:
        return ck_steady(e->a) && e->a->t->kind != TY_PTR;
    default:
        return false;
    }
}

/**
 * Tell whether a for loop ends by itself: it counts up to something steady, one by one, and nothing
 * else writes to its counter.
 * @param s (const Stmt*)
 * @return (bool)
 */
static bool counts(const Stmt* s) {
    const Decl* d = s->init && s->init->kind == ST_DECL ? s->init->d : NULL;
    const Expr* c = s->a;
    if (!d || d->kind != D_LOCAL || !ty_is_int(d->t) || !c || c->kind != EX_BINARY || !s->step)
        return false;
    const bool up = s->step->kind == ST_STEP && s->step->op == OP2('+', '+') &&
                    s->step->a->kind == EX_NAME && s->step->a->d == d;
    return up && c->op == '<' && c->a->kind == EX_NAME && c->a->d == d && ck_steady(c->b) &&
           !d->writable_seen;
}

/**
 * Mark what the continuing block cannot use: declarations of the body below a continue.
 * @param m (WgslModule*)
 * @param body (const Stmt*)
 * @return (void)
 */
static void note_skipped(WgslModule* m, const Stmt* body) {
    bool past = false;
    for (const Stmt* i = body->body; i; i = i->next) {
        if (i->kind == ST_DECL)
            i->d->skipped = past;
        else
            past |= (behavior(m, i) & ENDS_CONTINUE) != 0;
    }
}

/**
 * Check a loop of any kind.
 * @param m (WgslModule*)
 * @param s (Stmt*)
 * @return (void)
 */
static void check_loop(WgslModule* m, Stmt* s) {
    const size_t base = m->scope_base, n = m->scope.n;
    const int switches = m->switches, continuing = m->continuing;
    m->scope_base = n;
    if (s->init)
        check_stmt(m, s->init);
    if (s->a)
        check_condition(m, s->a);
    if (s->kind == ST_FOR && s->step) {
        check_stmt(m, s->step);
        if (s->init && s->init->kind == ST_DECL)
            s->init->d->writable_seen = false;
    }
    m->loops++;
    m->switches = m->continuing = 0;
    if (s->kind == ST_LOOP) {
        m->scope_base = m->scope.n;
        for (Stmt* i = s->body->body; i; i = i->next)
            check_stmt(m, i);
        if (s->step) {
            note_skipped(m, s->body);
            m->continuing = 1;
            check_block(m, s->step);
        }
    } else {
        check_block(m, s->body);
    }
    m->loops--;
    m->switches   = switches;
    m->continuing = continuing;
    m->scope.n    = n;
    m->scope_base = base;
    s->counted    = s->kind == ST_FOR && counts(s);
}

/**
 * Check a statement that is only a word, and return.
 * @param m (WgslModule*)
 * @param s (Stmt*)
 * @return (void)
 */
static void check_jump(WgslModule* m, Stmt* s) {
    const Type* gives = m->fn->gives;
    switch ((StmtKind)s->kind) {
    case ST_BREAK:
        if (!m->loops && !m->switches)
            wgsl_fail(m, s->tok, "break is not in a loop or switch");
        if (m->continuing && !m->switches)
            wgsl_fail(m, s->tok, "break cannot leave a continuing block");
        break;
    case ST_CONTINUE:
        if (!m->loops || m->continuing)
            wgsl_fail(m, s->tok, "continue is not in a loop");
        break;
    case ST_DISCARD:
        m->fn->only &= 1u << WGSL_FRAGMENT;
        break;
    default:
        if (m->continuing)
            wgsl_fail(m, s->tok, "return cannot leave a continuing block");
        if (!s->a != !gives)
            wgsl_fail(m, s->tok, gives ? "return needs a value" : "this function gives nothing");
        if (s->a) {
            ex_value(m, s->a);
            ex_to(m, s->a, gives);
        }
        break;
    }
}

/**
 * Check const_assert.
 * @param m (WgslModule*)
 * @param e (Expr*)
 * @return (void)
 */
static void check_assert(WgslModule* m, Expr* e) {
    check_condition(m, e);
    if (!e->v)
        wgsl_fail(m, e->tok, "this is not known before the shader runs");
    if (!e->v->i)
        wgsl_fail(m, e->tok, "const_assert failed");
}

/**
 * Note that the variable under an expression is written, or may be.
 * @param e (const Expr*)
 * @return (void)
 */
static void note_written(const Expr* e) {
    Decl* d = ex_root(e);
    if (d)
        d->writable_seen = true;
}

/**
 * Check a statement.
 * @param m (WgslModule*)
 * @param s (Stmt*)
 * @return (void)
 */
static void check_stmt(WgslModule* m, Stmt* s) {
    switch ((StmtKind)s->kind) {
    case ST_BLOCK:
        check_block(m, s);
        break;
    case ST_DECL:
        check_local(m, s->d);
        break;
    case ST_ASSIGN:
        check_assign(m, s);
        if (s->a)
            note_written(s->a);
        break;
    case ST_CALL:
        ex_check(m, s->a);
        if (s->a->call == CALL_MAKE ||
            (s->a->call == CALL_BUILTIN && s->a->t->kind != TY_VOID && *s->a->fn->sig) ||
            (s->a->call == CALL_FN && s->a->d->attrs->must_use))
            wgsl_fail(m, s->tok, "what this gives has to be used");
        break;
    case ST_IF:
        for (; s; s = s->other) {
            if (s->kind == ST_BLOCK) {
                check_block(m, s);
                break;
            }
            check_condition(m, s->a);
            check_block(m, s->body);
        }
        break;
    case ST_SWITCH:
        check_switch(m, s);
        break;
    case ST_LOOP:
    case ST_WHILE:
    case ST_FOR:
        check_loop(m, s);
        break;
    case ST_BREAK_IF:
        check_condition(m, s->a);
        break;
    case ST_STEP:
        if (!ty_is_int(check_target(m, s->a)))
            wgsl_fail(m, s->tok, "only whole numbers count up or down");
        note_written(s->a);
        break;
    case ST_ASSERT:
        check_assert(m, s->a);
        break;
    default:
        check_jump(m, s);
        break;
    }
}

/**
 * Return in which ways the statements of a block can end.
 * @param m (WgslModule*)
 * @param s (const Stmt*)
 * @return (u32)
 */
static u32 behavior_block(WgslModule* m, const Stmt* s) {
    u32 b = ENDS_NEXT;
    for (const Stmt* i = s->body; i; i = i->next) {
        const u32 next = behavior(m, i);
        if (b & ENDS_NEXT)
            b = (b & ~(u32)ENDS_NEXT) | next;
    }
    return b;
}

/**
 * Return in which ways a loop can end.
 * @param m (WgslModule*)
 * @param s (const Stmt*)
 * @return (u32)
 */
static u32 behavior_loop(WgslModule* m, const Stmt* s) {
    u32 b           = behavior_block(m, s->body);
    const Stmt* end = s->kind == ST_LOOP && s->step ? s->step->body : NULL;
    bool leaves     = b & ENDS_BREAK || s->a;
    for (; end; end = end->next)
        leaves |= end->kind == ST_BREAK_IF;
    b &= ~(u32)(ENDS_NEXT | ENDS_BREAK | ENDS_CONTINUE);
    if (!leaves && !b)
        wgsl_fail(m, s->tok, "this loop never ends");
    return b | (leaves ? ENDS_NEXT : 0);
}

/**
 * Return in which ways a statement can end.
 * @param m (WgslModule*)
 * @param s (const Stmt*)
 * @return (u32)
 */
static u32 behavior(WgslModule* m, const Stmt* s) {
    u32 b = 0;
    switch ((StmtKind)s->kind) {
    case ST_BLOCK:
        return behavior_block(m, s);
    case ST_IF:
        for (; s; s = s->other) {
            b |= behavior_block(m, s->kind == ST_BLOCK ? s : s->body);
            if (s->kind == ST_BLOCK)
                return b;
        }
        return b | ENDS_NEXT;
    case ST_SWITCH:
        for (const Stmt* c = s->body; c; c = c->next)
            b |= behavior_block(m, c->body);
        return b & ENDS_BREAK ? (b & ~(u32)ENDS_BREAK) | ENDS_NEXT : b;
    case ST_LOOP:
    case ST_WHILE:
    case ST_FOR:
        return behavior_loop(m, s);
    case ST_BREAK:
        return ENDS_BREAK;
    case ST_CONTINUE:
        return ENDS_CONTINUE;
    case ST_RETURN:
        return ENDS_RETURN;
    default:
        return ENDS_NEXT;
    }
}

/**
 * Check the body of a function.
 * @param m (WgslModule*)
 * @param d (Decl*)
 * @return (void)
 */
static void check_body(WgslModule* m, Decl* d) {
    m->fn         = d;
    m->scope.n    = 0;
    m->scope_base = 0;
    for (u32 i = 0; i < d->nparams; i++)
        vec_push(&m->scope, d->params[i]);
    for (Stmt* i = d->body->body; i; i = i->next)
        check_stmt(m, i);
    m->scope.n = 0;
    if (behavior_block(m, d->body) & ENDS_NEXT && d->gives)
        bad(m, d, "does not always give a value");
    m->fn = NULL;
}

/**
 * Visit all functions that one calls, to find one that calls itself, and pass on in which stages
 * they work.
 * @param m (WgslModule*)
 * @param d (Decl*)
 * @return (void)
 */
static void check_calls(WgslModule* m, Decl* d) {
    if (d->state == 4)
        return;
    if (d->state == 3)
        bad(m, d, "calls itself");
    d->state = 3;
    if (++m->depth > DEPTH_MAX)
        bad(m, d, "calls others too deeply");
    for (size_t i = 0; i < d->calls.n; i++) {
        check_calls(m, d->calls.p[i]);
        d->only &= d->calls.p[i]->only;
    }
    m->depth--;
    d->state = 4;
}

/**
 * Check the whole module.
 * @param m (WgslModule*)
 * @return (void)
 */
void wgsl_check_all(WgslModule* m) {
    m->depth = 0;
    for (size_t i = 0; i < m->decls.n; i++)
        ck_resolve(m, m->decls.p[i]);
    for (size_t i = 0; i < m->decls.n; i++) {
        Decl* d = m->decls.p[i];
        if (d->kind == D_FN)
            check_body(m, d);
        else if (d->kind == D_ASSERT)
            check_assert(m, d->init);
    }
    for (size_t i = 0; i < m->decls.n; i++)
        if (m->decls.p[i]->kind == D_FN)
            check_calls(m, m->decls.p[i]);
}
