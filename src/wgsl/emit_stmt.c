#include "emit.h"

static void statement(Emit* e, Buf* b, const Stmt* s);

/**
 * Write the statements of a block without its braces.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param s (const Stmt*)
 * @return (void)
 */
static void inner(Emit* e, Buf* b, const Stmt* s) {
    for (const Stmt* i = s->body; i && !e->cut; i = i->next)
        statement(e, b, i);
}

/**
 * Write a block.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param s (const Stmt*)
 * @return (void)
 */
static void block(Emit* e, Buf* b, const Stmt* s) {
    buf_puts(b, S("{\n"));
    inner(e, b, s);
    buf_puts(b, S("}\n"));
}

/**
 * Write an assignment as an expression. When the target calls something and is read as well, it is
 * found once and used through a pointer.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param s (const Stmt*)
 * @return (void)
 */
static void assignment(Emit* e, Buf* b, const Stmt* s) {
    if (!s->a) {
        buf_puts(b, S("(void)("));
        em_val(e, b, s->b);
        buf_putc(b, ')');
        return;
    }
    const bool part = (s->a->kind == EX_MEMBER && s->a->nswizzle) ||
                      (s->a->kind == EX_INDEX && s->a->a->t->of && s->a->t->of->kind <= TY_F16 &&
                       ty_loaded(s->a->a->t)->kind == TY_VEC);
    if (s->op != '=' && !part && em_calls(s->a)) {
        buf_puts(b, S("({auto p="));
        em_address(e, b, s->a);
        buf_puts(b, S(";*p="));
        e->twice = s->b->a;
        em_val(e, b, s->b);
        e->twice = NULL;
        buf_puts(b, S(";})"));
        return;
    }
    em_ref(e, b, s->a);
    buf_putc(b, '=');
    em_val(e, b, s->b);
}

/**
 * Write a step up or down as an expression.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param s (const Stmt*)
 * @return (void)
 */
static void step(Emit* e, Buf* b, const Stmt* s) {
    const Type* t   = s->a->t->of;
    const bool part = (s->a->kind == EX_MEMBER && s->a->nswizzle) ||
                      (s->a->kind == EX_INDEX && ty_loaded(s->a->a->t)->kind == TY_VEC);
    if (!part && em_calls(s->a)) {
        buf_puts(b, S("({auto p="));
        em_address(e, b, s->a);
        buf_printf(b, ";*p=%s(uint(*p)%c1u);})", t->kind == TY_I32 ? "int" : "uint", (char)s->op);
        return;
    }
    em_ref(e, b, s->a);
    buf_printf(b, "=%s(uint(", t->kind == TY_I32 ? "int" : "uint");
    em_ref(e, b, s->a);
    buf_printf(b, ")%c1u)", (char)s->op);
}

/**
 * Write a statement that can stand in the head of a loop, without a semicolon.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param s (const Stmt*)
 * @return (void)
 */
static void simple(Emit* e, Buf* b, const Stmt* s) {
    if (s->kind == ST_ASSIGN)
        assignment(e, b, s);
    else if (s->kind == ST_STEP)
        step(e, b, s);
    else
        em_val(e, b, s->a);
}

/**
 * Write a local declaration. Constants stand wherever they are used.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param d (const Decl*)
 * @return (void)
 */
static void declaration(Emit* e, Buf* b, const Decl* d) {
    if (d->kind == D_CONST)
        return;
    em_type(e, b, d->t);
    buf_printf(b, " v%u", d->id);
    if (d->init) {
        buf_putc(b, '=');
        em_val(e, b, d->init);
        buf_puts(b, S(";\n"));
    } else {
        buf_puts(b, S("{};\n"));
    }
}

/**
 * Write what a loop does between two turns: its continuing block, whose break ends it.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param s (const Stmt*)
 * @param id (u32)
 * @return (void)
 */
static void continuing(Emit* e, Buf* b, const Stmt* s, u32 id) {
    if (!s->step || s->kind != ST_LOOP)
        return;
    const Loop* up = e->loop;
    e->loop        = NULL;
    buf_puts(b, S("{\n"));
    for (const Stmt* i = s->step->body; i && !e->cut; i = i->next) {
        if (i->kind != ST_BREAK_IF) {
            statement(e, b, i);
            continue;
        }
        buf_printf(b, "b%u=", id);
        em_val(e, b, i->a);
        buf_puts(b, S(";\n"));
    }
    buf_puts(b, S("}\n"));
    e->loop = up;
}

/**
 * Write a loop. Turns are counted in its condition, so that continue counts too.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param s (const Stmt*)
 * @return (void)
 */
static void loop(Emit* e, Buf* b, const Stmt* s) {
    const Loop here = {.up = e->loop, .s = s, .id = ++e->ids};
    buf_puts(b, S("{\n"));
    if (s->init)
        statement(e, b, s->init);
    if (s->kind == ST_LOOP)
        buf_printf(b, "bool b%u=false;\n", here.id);
    buf_puts(b, S("for(;"));
    if (s->kind == ST_LOOP)
        buf_printf(b, "!b%u&&", here.id);
    if (s->a) {
        em_val(e, b, s->a);
        buf_puts(b, s->counted ? S("") : S("&&"));
    }
    if (!s->counted)
        buf_puts(b, S("++g.turns<" TURNS_MAX));
    buf_putc(b, ';');
    if (s->kind == ST_FOR && s->step)
        simple(e, b, s->step);
    buf_puts(b, S("){\n"));
    e->loop = &here;
    inner(e, b, s->body);
    e->loop = here.up;
    continuing(e, b, s, here.id);
    buf_puts(b, S("}\n}\n"));
}

/**
 * Write a switch.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param s (const Stmt*)
 * @return (void)
 */
static void choice(Emit* e, Buf* b, const Stmt* s) {
    buf_puts(b, S("switch("));
    em_val(e, b, s->a);
    buf_puts(b, S("){\n"));
    for (const Stmt* c = s->body; c; c = c->next) {
        for (u32 i = 0; i < c->nsel; i++) {
            buf_puts(b, S("case "));
            em_number(b, c->sel[i]->t, c->sel[i]->v[0]);
            buf_puts(b, S(":\n"));
        }
        if (c->is_default)
            buf_puts(b, S("default:\n"));
        block(e, b, c->body);
        buf_puts(b, S("break;\n"));
    }
    buf_puts(b, S("}\n"));
}

/**
 * Write a statement.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param s (const Stmt*)
 * @return (void)
 */
static void statement(Emit* e, Buf* b, const Stmt* s) {
    e->cut |= b->n > WGSL_MSL_MAX;
    if (e->cut)
        return;
    switch ((StmtKind)s->kind) {
    case ST_BLOCK:
        block(e, b, s);
        break;
    case ST_DECL:
        declaration(e, b, s->d);
        break;
    case ST_IF:
        for (; s; s = s->other) {
            if (s->kind == ST_BLOCK) {
                block(e, b, s);
                break;
            }
            buf_puts(b, S("if("));
            em_val(e, b, s->a);
            buf_putc(b, ')');
            block(e, b, s->body);
            if (s->other)
                buf_puts(b, S("else "));
        }
        break;
    case ST_SWITCH:
        choice(e, b, s);
        break;
    case ST_LOOP:
    case ST_WHILE:
    case ST_FOR:
        loop(e, b, s);
        break;
    case ST_BREAK:
        buf_puts(b, S("break;\n"));
        break;
    case ST_CONTINUE:
        buf_puts(b, S("{\n"));
        if (e->loop)
            continuing(e, b, e->loop->s, e->loop->id);
        buf_puts(b, S("continue;\n}\n"));
        break;
    case ST_RETURN:
        buf_puts(b, S("return"));
        if (s->a) {
            buf_putc(b, ' ');
            em_val(e, b, s->a);
        }
        buf_puts(b, S(";\n"));
        break;
    case ST_DISCARD:
        buf_puts(b, S("discard_fragment();\n"));
        break;
    case ST_ASSERT:
    case ST_CASE:
    case ST_BREAK_IF:
        break;
    default:
        simple(e, b, s);
        buf_puts(b, S(";\n"));
        break;
    }
}

/**
 * Write a function.
 * @param e (Emit*)
 * @param b (Buf*)
 * @param d (const Decl*)
 * @return (void)
 */
void em_function(Emit* e, Buf* b, const Decl* d) {
    buf_puts(b, S("static "));
    if (d->gives)
        em_type(e, b, d->gives);
    else
        buf_puts(b, S("void"));
    buf_printf(b, " f%u(thread G& g", d->id);
    for (u32 i = 0; i < d->nparams; i++) {
        buf_putc(b, ',');
        em_type(e, b, d->params[i]->t);
        buf_printf(b, " v%u", d->params[i]->id);
        if (em_measured(d->params[i]->t))
            buf_printf(b, ",uint n%u", d->params[i]->id);
    }
    buf_puts(b, S("){\n"));
    inner(e, b, d->body);
    if (d->gives) {
        buf_puts(b, S("return "));
        em_type(e, b, d->gives);
        buf_puts(b, S("{};\n"));
    }
    buf_puts(b, S("}\n"));
}
