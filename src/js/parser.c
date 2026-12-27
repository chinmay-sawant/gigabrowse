#include "parser.h"

static Node* parse_assign(Parser* P);
static Node* parse_assign_cover(Parser* P);
static Node* parse_expression(Parser* P);
static Node* parse_unary(Parser* P);
static Node* parse_statement(Parser* P, bool list_item);
static Node* parse_class(Parser* P, bool is_decl, JSValue* name_out);
static Node* parse_function(Parser* P, u32 fflags, u32 start, bool is_decl);
static void parse_function_rest(Parser* P, Func* f);
static Node* parse_binding(Parser* P, VarKind kind);
static Node* parse_block(Parser* P);
static void to_pattern(Parser* P, Node* n, bool declare);

#define T (P->tok.type)
#define RT_ATOM(n) (P->rt->atoms[A_##n])

/**
 * Abort the parse with a stack overflow error when the C stack is nearly used up.
 * @param P (Parser*)
 * @return (void)
 */
static void check_depth(Parser* P) {
    if (UNLIKELY((char*)__builtin_frame_address(0) < P->rt->stack_limit)) {
        P->too_deep = true;
        perr(P, P->tok.pos, "Maximum call stack size exceeded");
    }
}

/**
 * Allocate a zeroed node of the given type at source offset pos in the parser's arena.
 * @param P (Parser*)
 * @param t (NodeType)
 * @param pos (u32)
 * @return (Node*)
 */
static Node* node(Parser* P, NodeType t, u32 pos) {
    Node* n = arena_new(&P->arena, Node);
    n->type = (u8)t;
    n->pos = n->end = pos;
    return n;
}

/**
 * Allocate a node with its first two child slots filled.
 * @param P (Parser*)
 * @param t (NodeType)
 * @param pos (u32)
 * @param a (Node*)
 * @param b (Node*)
 * @return (Node*)
 */
static Node* node_ab(Parser* P, NodeType t, u32 pos, Node* a, Node* b) {
    Node* n = node(P, t, pos);
    n->a    = a;
    n->b    = b;
    return n;
}

/**
 * Source offset where the whole expression begins, which for calls and members is not pos.
 * @param n (const Node*)
 * @return (u32)
 */
static u32 node_start(const Node* n) {
    switch (n->type) {
    case N_CALL:
    case N_DOT:
    case N_INDEX:
    case N_PRIVDOT:
    case N_OPTCHAIN:
    case N_TAGGED:
        return n->end;
    default:
        return n->pos;
    }
}

typedef struct NodeList {
    Node *head, *tail;
    u32 n;
} NodeList;

/**
 * Append a node to a sibling list in constant time.
 * @param l (NodeList*)
 * @param n (Node*)
 * @return (void)
 */
static void list_add(NodeList* l, Node* n) {
    if (l->tail)
        l->tail->next = n;
    else
        l->head = n;
    l->tail = n;
    l->n++;
}

/**
 * Consume the current token if it has type t; true when it did.
 * @param P (Parser*)
 * @param t (int)
 * @return (bool)
 */
static bool eat(Parser* P, int t) {
    if (T != t)
        return false;
    lex_next(P);
    return true;
}

/**
 * Consume a token of type t or abort with a syntax error at the current token.
 * @param P (Parser*)
 * @param t (int)
 * @return (void)
 */
static void expect(Parser* P, int t) {
    if (T != t)
        perr_tok(P);
    lex_next(P);
}

/**
 * Test for a contextual keyword, given by keyword id, written without escapes.
 * @param P (Parser*)
 * @param a (AtomId)
 * @return (bool)
 */
static bool is_kw(Parser* P, AtomId a) {
    return T == TK_IDENT && P->tok.kw == a && !P->tok.escaped;
}

/**
 * Test for an identifier equal to the given atom, written without escapes.
 * @param P (Parser*)
 * @param a (AtomId)
 * @return (bool)
 */
static bool is_ctx(Parser* P, AtomId a) {
    return T == TK_IDENT && P->tok.val == P->rt->atoms[a] && !P->tok.escaped;
}

/**
 * Consume a `;` or apply automatic semicolon insertion; anything else is a syntax error.
 * @param P (Parser*)
 * @return (void)
 */
static void semicolon(Parser* P) {
    if (T == TK_SEMI) {
        lex_next(P);
        return;
    }
    if (T == TK_RBRACE || T == TK_EOF || P->tok.nl)
        return;
    perr_tok(P);
}

typedef struct LexState {
    const char* p;
    Token tok;
    u32 prev_end;
} LexState;

/**
 * Record the lexer position and current token for lex_restore.
 * @param P (Parser*)
 * @return (LexState)
 */
static LexState lex_save(Parser* P) { return (LexState){P->p, P->tok, P->prev_end}; }

/**
 * Return the lexer to a position recorded by lex_save.
 * @param P (Parser*)
 * @param s (LexState)
 * @return (void)
 */
static void lex_restore(Parser* P, LexState s) {
    P->p        = s.p;
    P->tok      = s.tok;
    P->prev_end = s.prev_end;
}

/**
 * Return the token after the current one without consuming anything.
 * @param P (Parser*)
 * @return (Token)
 */
static Token peek(Parser* P) {
    LexState s = lex_save(P);
    lex_next(P);
    Token t = P->tok;
    lex_restore(P, s);
    return t;
}

/**
 * Test whether `var` declarations stop at this scope instead of hoisting further out.
 * @param s (const Scope*)
 * @return (bool)
 */
static bool scope_is_var(const Scope* s) {
    return s->kind == SC_FUNC || s->kind == SC_BODY || s->kind == SC_SCRIPT ||
           s->kind == SC_MODULE || s->kind == SC_EVAL;
}

/**
 * Allocate a scope below parent without making it the current one.
 * @param P (Parser*)
 * @param k (ScopeKind)
 * @param parent (Scope*)
 * @return (Scope*)
 */
static Scope* scope_new(Parser* P, ScopeKind k, Scope* parent) {
    Scope* s   = arena_new(&P->arena, Scope);
    s->kind    = (u8)k;
    s->parent  = parent;
    s->fn      = P->fn;
    s->strict  = P->strict;
    s->env_reg = -1;
    if (parent) {
        s->sibling       = parent->children;
        parent->children = s;
    }
    return s;
}

/**
 * Open a scope inside the current one and make it current.
 * @param P (Parser*)
 * @param k (ScopeKind)
 * @return (Scope*)
 */
static Scope* scope_push(Parser* P, ScopeKind k) { return P->scope = scope_new(P, k, P->scope); }

/**
 * Hash an interned name by its address for the scope tables.
 * @param v (JSValue)
 * @return (u32)
 */
static u32 atom_hash(JSValue v) { return as_str(v)->hash; }

/**
 * Find a variable declared directly in this scope; NULL if there is none.
 * @param s (Scope*)
 * @param name (JSValue)
 * @return (Var*)
 */
Var* scope_find(Scope* s, JSValue name) {
    if (!s->hash) {
        for (Var* v = s->vars; v; v = v->next)
            if (v->name == name)
                return v;
        return NULL;
    }
    for (u32 i = atom_hash(name) & (s->hash_cap - 1); s->hash[i]; i = (i + 1) & (s->hash_cap - 1))
        if (s->hash[i]->name == name)
            return s->hash[i];
    return NULL;
}

/**
 * Insert a variable into the scope's hash table, which must have a free slot.
 * @param s (Scope*)
 * @param v (Var*)
 * @return (void)
 */
static void hash_var(Scope* s, Var* v) {
    u32 i = atom_hash(v->name) & (s->hash_cap - 1);
    while (s->hash[i])
        i = (i + 1) & (s->hash_cap - 1);
    s->hash[i] = v;
}

/**
 * Append a variable to the scope without checking for an earlier declaration.
 * @param P (Parser*)
 * @param s (Scope*)
 * @param name (JSValue)
 * @param kind (VarKind)
 * @return (Var*)
 */
static Var* var_add(Parser* P, Scope* s, JSValue name, VarKind kind) {
    Var* v   = arena_new(&P->arena, Var);
    v->name  = name;
    v->kind  = (u8)kind;
    v->scope = s;
    v->reg = v->slot = -1;
    if (s->vars_tail)
        s->vars_tail->next = v;
    else
        s->vars = v;
    s->vars_tail = v;
    if (++s->nvars > 8) {
        if (s->nvars * 2 > s->hash_cap) {
            s->hash_cap = s->hash_cap ? s->hash_cap * 2 : 32;
            s->hash     = arena_array(&P->arena, Var*, s->hash_cap);
            for (Var* w = s->vars; w; w = w->next)
                hash_var(s, w);
        } else
            hash_var(s, v);
    }
    return v;
}

/**
 * Abort with "Identifier 'x' has already been declared"; does not return.
 * @param P (Parser*)
 * @param name (JSValue)
 * @param pos (u32)
 * @return (void)
 */
static _Noreturn void err_redeclared(Parser* P, JSValue name, u32 pos) {
    Buf b = {0};
    jstr_to_buf(P->rt, as_str(name), &b);
    char t[128];
    snprintf(t, sizeof t, STR_FMT, (int)MIN(b.n, (size_t)100), b.p);
    buf_free(&b);
    perr(P, pos, "Identifier '%s' has already been declared", t);
}

/**
 * Declare a let, const, class or block function; a clash in the scope is a syntax error.
 * @param P (Parser*)
 * @param s (Scope*)
 * @param name (JSValue)
 * @param kind (VarKind)
 * @param pos (u32)
 * @return (Var*)
 */
static Var* declare_lex(Parser* P, Scope* s, JSValue name, VarKind kind, u32 pos) {
    Var* e = scope_find(s, name);
    if (e) {
        if (kind == VK_BLOCKFN && e->kind == VK_BLOCKFN && !P->strict && !e->dup)
            return e;
        err_redeclared(P, name, pos);
    }
    if (s->kind == SC_BODY && (e = scope_find(s->parent, name)) && e->kind == VK_PARAM)
        err_redeclared(P, name, pos);
    if (s->kind == SC_BLOCK && s->parent && s->parent->kind == SC_CATCH &&
        scope_find(s->parent, name))
        err_redeclared(P, name, pos);
    Var* v = var_add(P, s, name, kind);
    if (kind == VK_CONST)
        v->vflags |= VF_CONST;
    v->decl_end = UINT32_MAX;
    return v;
}

/**
 * Hoist a var or function to the nearest var scope; clashes with lexical names are errors.
 * @param P (Parser*)
 * @param name (JSValue)
 * @param kind (VarKind)
 * @param pos (u32)
 * @return (Var*)
 */
static Var* declare_var(Parser* P, JSValue name, VarKind kind, u32 pos) {
    for (Scope* s = P->scope;; s = s->parent) {
        Var* e = scope_find(s, name);
        if (scope_is_var(s)) {
            if (!e)
                return var_add(P, s, name, kind);
            if (VK_IS_LEX(e->kind))
                err_redeclared(P, name, pos);
            if (e->kind == VK_IMPORT)
                err_redeclared(P, name, pos);
            if (kind == VK_FUNC && e->kind == VK_VAR)
                e->kind = VK_FUNC;
            return e;
        }
        if (!e) {
            if (s->kind != SC_WITH)
                var_add(P, s, name, VK_MARK);
        } else if (e->kind != VK_MARK && !(e->kind == VK_CATCH && s->simple_catch))
            err_redeclared(P, name, pos);
    }
}

/**
 * Record an identifier node as a reference to resolve when the current scope closes.
 * @param P (Parser*)
 * @param id (Node*)
 * @return (void)
 */
static void add_ref(Parser* P, Node* id) {
    Ref* r         = arena_new(&P->arena, Ref);
    r->id          = id;
    r->next        = P->scope->refs;
    P->scope->refs = r;
}

/**
 * Create an identifier node and record it as an unresolved reference.
 * @param P (Parser*)
 * @param name (JSValue)
 * @param pos (u32)
 * @return (Node*)
 */
static Node* ident_node(Parser* P, JSValue name, u32 pos) {
    Node* n = node(P, N_IDENT, pos);
    n->val  = name;
    add_ref(P, n);
    return n;
}

/**
 * Create a reference to an implicit binding such as `this` or `new.target`.
 * @param P (Parser*)
 * @param a (AtomId)
 * @param pos (u32)
 * @return (Node*)
 */
static Node* pseudo(Parser* P, AtomId a, u32 pos) { return ident_node(P, P->rt->atoms[a], pos); }

/**
 * Point a reference at its variable and note captures, assignments and needed TDZ checks.
 * @param s (Scope*)
 * @param r (Ref*)
 * @param v (Var*)
 * @return (void)
 */
static void bind_ref(Scope* s, Ref* r, Var* v) {
    Node* id = r->id;
    id->var  = v;
    if (r->dyn)
        id->flags |= NF_DYN;
    if (r->crossed)
        v->captured = true;
    if (id->flags & NF_ASSIGN)
        v->assigned = true;
    if (id->flags & NF_DECL)
        return;
    bool lex =
        v->kind == VK_LET || v->kind == VK_CONST || v->kind == VK_CLASS || v->kind == VK_IMPORT;
    bool check = false;
    if (lex)
        check = r->crossed || r->dyn || id->pos < v->decl_end || s->kind == SC_SWITCH;
    else if (v->kind == VK_PARAM && s->fn->has_param_exprs)
        check = id->pos < v->decl_end;
    else if (v->kind == VK_PSEUDO && v->vflags & VF_TDZ)
        check = true;
    if (check) {
        id->flags |= NF_CHECK;
        v->vflags |= VF_TDZ;
    }
}

/**
 * Declare an implicit function binding such as `this` in the scope unless it is there.
 * @param P (Parser*)
 * @param s (Scope*)
 * @param a (AtomId)
 * @return (Var*)
 */
static Var* add_pseudo(Parser* P, Scope* s, AtomId a) {
    JSValue name = P->rt->atoms[a];
    Var* v       = scope_find(s, name);
    if (v)
        return v;
    v = var_add(P, s, name, VK_PSEUDO);
    if (a == A_this_ && s->fn->fflags & FN_DERIVED)
        v->vflags |= VF_TDZ;
    if (a == A_arguments)
        s->fn->uses_args = true;
    return v;
}

/**
 * Which implicit bindings does this (non-arrow) function provide?
 * @param f (const Func*)
 * @param rt (JSRuntime*)
 * @param name (JSValue)
 * @return (bool)
 */
static bool provides(const Func* f, JSRuntime* rt, JSValue name) {
    if (name == rt->atoms[A_this_] || name == rt->atoms[A_new_target])
        return true;
    if (name == rt->atoms[A_v_home])
        return f->fflags & (FN_METHOD | FN_FIELDS | FN_STATIC_BLOCK | FN_CLASS_CTOR);
    if (name == rt->atoms[A_v_func])
        return f->fflags & FN_CLASS_CTOR;
    if (name == rt->atoms[A_arguments])
        return !f->no_arguments;
    return false;
}

/**
 * Resolve a name in the already compiled enclosing code; otherwise it is a global.
 * @param P (Parser*)
 * @param r (Ref*)
 * @return (void)
 */
static void lookup_outer(Parser* P, Ref* r) {
    Node* id = r->id;
    i32 hops = 0;
    for (ScopeInfo* si = P->outer; si; si = si->parent) {
        for (u32 i = 0; i < si->n; i++) {
            if (si->v[i].name != id->val)
                continue;
            Var* v    = arena_new(&P->arena, Var);
            v->name   = id->val;
            v->kind   = si->v[i].kind;
            v->vflags = si->v[i].flags;
            v->ext = v->captured = true;
            v->slot              = si->v[i].slot;
            v->hops              = hops;
            v->reg               = -1;
            id->var              = v;
            if (r->dyn)
                id->flags |= NF_DYN;
            if (!(id->flags & NF_DECL) && (v->vflags & VF_TDZ || v->kind == VK_IMPORT))
                id->flags |= NF_CHECK;
            return;
        }
        if (si->kind == SC_WITH || si->sloppy_eval_vars)
            r->dyn = true;
        if (si->has_env)
            hops++;
    }
    id->var = NULL;
    if (r->dyn)
        id->flags |= NF_DYN;
    JSString* s = as_str(id->val);
    if (jstr_len(s) > 1 && jstr_at(s, 0) == '#') {
        Buf b = {0};
        jstr_to_buf(P->rt, s, &b);
        char t[100];
        snprintf(t, sizeof t, STR_FMT, (int)MIN(b.n, (size_t)90), b.p);
        buf_free(&b);
        perr(P, id->pos, "Private field '%s' must be declared in an enclosing class", t);
    }
}

/**
 * Bind block functions to the `var` Annex B.3.3 gives them, or pass them on to the parent scope.
 * @param P (Parser*)
 * @param s (Scope*)
 * @return (void)
 */
static void close_candidates(Parser* P, Scope* s) {
    FnList* keep = NULL;
    for (FnList *c = s->cands, *nx; c; c = nx) {
        nx           = c->next;
        JSValue name = c->fn->fn->name;
        Var* e       = scope_find(s, name);
        if (e && (VK_IS_LEX(e->kind) || e->kind == VK_IMPORT) &&
            !(e->kind == VK_CATCH && s->simple_catch))
            continue;
        if (scope_is_var(s)) {
            if (e && e->kind == VK_PARAM)
                continue;
            if (s->kind == SC_BODY && (e = scope_find(s->parent, name)) && e->kind == VK_PARAM)
                continue;
            e = scope_find(s, name);
            if (!e) {
                e      = var_add(P, s, name, VK_VAR);
                e->dup = true;
            }
            c->fn->hoist = e;
            continue;
        }
        c->next = keep;
        keep    = c;
    }
    s->cands = keep;
    if (scope_is_var(s))
        return;
    if (!s->strict)
        for (FnList* f = s->funcs; f; f = f->next) {
            if (f->fn->fn->fflags & (FN_ASYNC | FN_GEN))
                continue;
            FnList* c = arena_new(&P->arena, FnList);
            c->fn     = f->fn;
            c->next   = s->cands;
            s->cands  = c;
        }
    for (FnList *c = s->cands, *nx; c; c = nx) {
        nx               = c->next;
        c->next          = s->parent->cands;
        s->parent->cands = c;
    }
    s->cands = NULL;
}

/**
 * Declare the implicit bindings a finished function scope needs for `arguments` and eval.
 * @param P (Parser*)
 * @param s (Scope*)
 * @return (void)
 */
static void declare_implicit(Parser* P, Scope* s) {
    Func* f    = s->fn;
    bool arrow = f->fflags & FN_ARROW;
    if (s->kind == SC_BODY) {
        Var* v = scope_find(s, RT_ATOM(arguments));
        if (v && v->kind == VK_VAR && !arrow && !scope_find(s->parent, v->name))
            add_pseudo(P, s->parent, A_arguments);
    }
    if (s->kind != SC_FUNC)
        return;
    if (!arrow) {
        Var* v = scope_find(s, RT_ATOM(arguments));
        if (v && v->kind == VK_VAR && !f->no_arguments)
            f->uses_args = true;
        if (s->has_eval) {
            add_pseudo(P, s, A_this_);
            add_pseudo(P, s, A_new_target);
            if (!f->no_arguments && !v)
                add_pseudo(P, s, A_arguments);
            if (provides(f, P->rt, RT_ATOM(v_home)))
                add_pseudo(P, s, A_v_home);
            if (provides(f, P->rt, RT_ATOM(v_func)))
                add_pseudo(P, s, A_v_func);
        }
    }
    if (s->has_eval && f->fflags & FN_EXPR && f->name && !scope_find(s, f->name))
        var_add(P, s, f->name, VK_SELF)->vflags |= VF_CONST | VF_SELF;
}

/**
 * Test for a variable that sloppy eval code creates in its caller instead of its own scope.
 * @param s (const Scope*)
 * @param v (const Var*)
 * @return (bool)
 */
static bool is_eval_var(const Scope* s, const Var* v) {
    return s->kind == SC_EVAL && !s->strict && (v->kind == VK_VAR || v->kind == VK_FUNC);
}

/**
 * Find or create the variable of scope s that a reference means; NULL if it lies further out.
 * @param P (Parser*)
 * @param s (Scope*)
 * @param r (Ref*)
 * @return (Var*)
 */
static Var* ref_target(Parser* P, Scope* s, Ref* r) {
    Func* f      = s->fn;
    JSValue name = r->id->val;
    Var* v       = scope_find(s, name);
    if (v && (v->kind == VK_MARK || r->skip == s || s->kind == SC_SCRIPT))
        v = NULL;
    if (v && is_eval_var(s, v)) {
        v      = NULL;
        r->dyn = true;
    }
    if (!v && (s->kind == SC_WITH || s->eval_vars) &&
        !(jstr_len(as_str(name)) && strchr("#%", (int)jstr_at(as_str(name), 0))) &&
        name != RT_ATOM(this_) && name != RT_ATOM(new_target))
        r->dyn = true;
    if (v || s->kind != SC_FUNC)
        return v;
    if (!(f->fflags & FN_ARROW) && provides(f, P->rt, name)) {
        AtomId a = name == RT_ATOM(this_)        ? A_this_
                   : name == RT_ATOM(new_target) ? A_new_target
                   : name == RT_ATOM(v_home)     ? A_v_home
                   : name == RT_ATOM(v_func)     ? A_v_func
                                                 : A_arguments;
        return add_pseudo(P, s, a);
    }
    if (f->fflags & FN_EXPR && f->name == name) {
        v = var_add(P, s, name, VK_SELF);
        v->vflags |= VF_CONST | VF_SELF;
    }
    return v;
}

/**
 * Bind the references of a finished scope and pass those it does not declare on outwards.
 * @param P (Parser*)
 * @param s (Scope*)
 * @return (void)
 */
static void resolve_refs(Parser* P, Scope* s) {
    for (Ref *r = s->refs, *nx; r; r = nx) {
        nx     = r->next;
        Var* v = ref_target(P, s, r);
        if (v) {
            bind_ref(s, r, v);
            continue;
        }
        if (s->kind == SC_FUNC) {
            r->crossed         = true;
            s->fn->needs_outer = true;
        }
        if (s->parent) {
            r->next         = s->parent->refs;
            s->parent->refs = r;
        } else
            lookup_outer(P, r);
    }
    s->refs = NULL;
}

/**
 * Give every captured variable of the scope a slot in its environment.
 * @param P (Parser*)
 * @param s (Scope*)
 * @return (void)
 */
static void assign_slots(Parser* P, Scope* s) {
    s->nslots = s->eval_vars || s->kind == SC_WITH;
    if (s->kind == SC_SCRIPT)
        return;
    for (Var* v = s->vars; v; v = v->next) {
        if (v->kind == VK_MARK || is_eval_var(s, v))
            continue;
        if (s->has_eval || (s->kind == SC_MODULE && v->kind != VK_PSEUDO))
            v->captured = true;
        if ((s->has_eval || s->kind == SC_MODULE) &&
            (v->kind == VK_LET || v->kind == VK_CONST || v->kind == VK_CLASS))
            v->vflags |= VF_TDZ;
        if (v->captured && v->kind != VK_IMPORT) {
            v->slot      = (i32)s->nslots++;
            s->needs_env = true;
        }
    }
    if (s->nslots > 65535)
        perr(P, 0, "Too many variables declared (only 65535 allowed)");
}

/**
 * Resolve the references of a finished scope, pass on the rest and assign variable slots.
 * @param P (Parser*)
 * @param s (Scope*)
 * @return (void)
 */
static void scope_close(Parser* P, Scope* s) {
    Func* f = s->fn;
    if (P->rt->debug)
        s->has_eval = true;
    if (s->cands || s->funcs)
        close_candidates(P, s);
    declare_implicit(P, s);
    resolve_refs(P, s);
    if (s->kind == SC_FUNC) {
        if (f->uses_args && !f->strict && f->simple_params)
            for (Var* v = s->vars; v; v = v->next)
                if (v->kind == VK_PARAM)
                    v->captured = true;
        if (s->has_eval || f->has_inner)
            f->needs_outer = true;
    }
    if (s->eval_vars || s->kind == SC_WITH || s->kind == SC_MODULE)
        s->needs_env = true;
    assign_slots(P, s);
    if (s->needs_env)
        f->needs_outer = true;
    s->closed = true;
    if (s->has_eval && s->parent && !P->rt->debug)
        s->parent->has_eval = true;
}

/**
 * Close the current scope and make its parent current.
 * @param P (Parser*)
 * @return (void)
 */
static void scope_pop(Parser* P) {
    Scope* s = P->scope;
    scope_close(P, s);
    P->scope = s->parent;
}

/**
 * Allocate a function record inside the current function, inheriting its strictness.
 * @param P (Parser*)
 * @param fflags (u32)
 * @param start (u32)
 * @return (Func*)
 */
static Func* func_new(Parser* P, u32 fflags, u32 start) {
    Func* f          = arena_new(&P->arena, Func);
    f->fflags        = fflags;
    f->outer         = P->fn;
    f->def_scope     = P->scope;
    f->strict        = P->strict;
    f->simple_params = true;
    f->src_start     = start;
    f->name          = 0;
    if (P->fn)
        P->fn->has_inner = true;
    if (fflags & FN_ARROW && P->fn)
        f->no_arguments = P->fn->no_arguments;
    if (fflags & (FN_FIELDS | FN_STATIC_BLOCK))
        f->no_arguments = true;
    return f;
}

typedef struct FnSave {
    Func* fn;
    Scope* scope;
    Label* labels;
    u32 loops, switches;
    bool strict, no_in;
    u32 ly, la, li;
} FnSave;

/**
 * Make f the current function and return the per-function parser state to restore later.
 * @param P (Parser*)
 * @param f (Func*)
 * @return (FnSave)
 */
static FnSave fn_enter(Parser* P, Func* f) {
    FnSave s      = {P->fn,     P->scope, P->labels,     P->loop_depth, P->switch_depth,
                     P->strict, P->no_in, P->last_yield, P->last_await, P->last_await_ident};
    P->fn         = f;
    P->labels     = NULL;
    P->loop_depth = P->switch_depth = 0;
    P->no_in                        = false;
    return s;
}

/**
 * Restore the parser state that fn_enter returned.
 * @param P (Parser*)
 * @param s (FnSave)
 * @return (void)
 */
static void fn_leave(Parser* P, FnSave s) {
    P->fn               = s.fn;
    P->scope            = s.scope;
    P->labels           = s.labels;
    P->loop_depth       = s.loops;
    P->switch_depth     = s.switches;
    P->strict           = s.strict;
    P->no_in            = s.no_in;
    P->last_yield       = s.ly;
    P->last_await       = s.la;
    P->last_await_ident = s.li;
}

/**
 * Test whether `yield` is an operator at this point.
 * @param P (Parser*)
 * @return (bool)
 */
static bool in_gen(Parser* P) { return P->fn->fflags & FN_GEN; }

/**
 * Test whether `await` is an operator because of the enclosing function.
 * @param P (Parser*)
 * @return (bool)
 */
static bool in_async(Parser* P) { return P->fn->fflags & FN_ASYNC; }

/**
 * The function whose `this`/new.target/super apply here.
 * @param P (Parser*)
 * @return (Func*)
 */
static Func* this_fn(Parser* P) {
    Func* f = P->fn;
    while (f && f->fflags & FN_ARROW)
        f = f->outer;
    return f;
}

/**
 * Test whether f is top-level script, module or eval code, or there is no function at all.
 * @param f (const Func*)
 * @return (bool)
 */
static bool is_toplevel(const Func* f) { return !f || (f->scope && f->scope->kind != SC_FUNC); }

/**
 * Test whether `await` may not be used as an identifier here.
 * @param P (Parser*)
 * @return (bool)
 */
static bool await_reserved(Parser* P) {
    return P->module || in_async(P) || P->fn->fflags & FN_STATIC_BLOCK;
}

/**
 * Is the current token usable as an identifier here? Errors otherwise.
 * @param P (Parser*)
 * @param binding (bool)
 * @return (JSValue)
 */
static JSValue identifier(Parser* P, bool binding) {
    Token* t = &P->tok;
    if (T != TK_IDENT) {
        if (T > TK_KW && t->escaped)
            perr(P, t->pos, "Keyword must not contain escaped characters");
        perr_tok(P);
    }
    u8 k = t->kw;
    if (k) {
        if (k == A_yield_ && (P->strict || in_gen(P)))
            perr(P, t->pos,
                 P->strict ? "Unexpected strict mode reserved word"
                           : "Unexpected identifier 'yield'");
        else if (k == A_await_) {
            if (await_reserved(P))
                perr(P, t->pos, "Unexpected reserved word");
            P->last_await_ident = t->pos + 1;
        } else if (P->strict && k != A_yield_)
            perr(P, t->pos, "Unexpected strict mode reserved word");
    }
    if (P->strict && binding && (t->val == RT_ATOM(eval) || t->val == RT_ATOM(arguments)))
        perr(P, t->pos, "Unexpected eval or arguments in strict mode");
    if (!binding && P->fn->no_arguments && t->val == RT_ATOM(arguments))
        perr(
            P, t->pos,
            "'arguments' is not allowed in class field initializer or static initialization block");
    return t->val;
}

/**
 * Consume an IdentifierName, reserved words included, and return its atom.
 * @param P (Parser*)
 * @return (JSValue)
 */
static JSValue ident_name(Parser* P) {
    if (T != TK_IDENT && T < TK_KW)
        perr_tok(P);
    JSValue v = P->tok.val;
    lex_next(P);
    return v;
}

/**
 * Abort with msg at an invalid assignment target; does not return.
 * @param P (Parser*)
 * @param n (Node*)
 * @param what (const char*)
 * @return (void)
 */
static _Noreturn void bad_target(Parser* P, Node* n, const char* what) {
    perr(P, node_start(n), "%s", what);
}

/**
 * Require an identifier or member as assignment target and mark it as assigned.
 * @param P (Parser*)
 * @param n (Node*)
 * @param msg (const char*)
 * @return (void)
 */
static void check_simple_target(Parser* P, Node* n, const char* msg) {
    if (n->type == N_IDENT) {
        if (P->strict && (n->val == RT_ATOM(eval) || n->val == RT_ATOM(arguments)))
            perr(P, n->pos, "Unexpected eval or arguments in strict mode");
        if (n->val == RT_ATOM(this_) || n->val == RT_ATOM(new_target))
            bad_target(P, n, msg);
        n->flags |= NF_ASSIGN;
        return;
    }
    if (n->type == N_DOT || n->type == N_INDEX || n->type == N_PRIVDOT)
        return;
    if (n->type == N_CALL && !P->strict && !(n->flags & NF_OPTIONAL) && n->a->type != N_SUPER)
        return;
    bad_target(P, n, msg);
}

/**
 * Turn a spread element into a rest element, which must come last.
 * @param P (Parser*)
 * @param e (Node*)
 * @return (void)
 */
static void spread_to_rest(Parser* P, Node* e) {
    if (e->next || e->flags & NF_TRAILING_COMMA)
        perr(P, e->pos, "Rest element must be last element");
    e->type = N_REST;
}

/**
 * Convert the elements of an array literal that turned out to be a pattern.
 * @param P (Parser*)
 * @param n (Node*)
 * @param declare (bool)
 * @return (void)
 */
static void array_to_pattern(Parser* P, Node* n, bool declare) {
    n->type = N_ARRPAT;
    for (Node* e = n->a; e; e = e->next) {
        if (e->type == N_HOLE)
            continue;
        if (e->type != N_SPREAD) {
            to_pattern(P, e, declare);
            continue;
        }
        spread_to_rest(P, e);
        if (e->a->type == N_ASSIGN)
            bad_target(P, e->a, "Invalid destructuring assignment target");
        to_pattern(P, e->a, declare);
    }
}

/**
 * Convert the properties of an object literal that turned out to be a pattern.
 * @param P (Parser*)
 * @param n (Node*)
 * @param declare (bool)
 * @return (void)
 */
static void object_to_pattern(Parser* P, Node* n, bool declare) {
    n->type = N_OBJPAT;
    for (Node* e = n->a; e; e = e->next) {
        if (e->type != N_SPREAD) {
            bool method_or_accessor = e->op;
            if (method_or_accessor)
                bad_target(P, e, "Invalid destructuring assignment target");
            to_pattern(P, e->b, declare);
            continue;
        }
        spread_to_rest(P, e);
        NodeType t  = e->a->type;
        bool member = t == N_DOT || t == N_INDEX || t == N_PRIVDOT;
        if (t != N_IDENT && (declare || !member))
            perr(P, e->a->pos, "`...` must be followed by an %s in %s contexts",
                 declare ? "identifier" : "assignable reference",
                 declare ? "declaration" : "assignment");
        to_pattern(P, e->a, declare);
    }
}

/**
 * Turns an expression into a pattern. declare: as arrow parameters, else assignment targets.
 * @param P (Parser*)
 * @param n (Node*)
 * @param declare (bool)
 * @return (void)
 */
static void to_pattern(Parser* P, Node* n, bool declare) {
    check_depth(P);
    switch (n->type) {
    case N_IDENT:
        if (declare) {
            if (n->flags & NF_PAREN || n->val == RT_ATOM(this_) || n->val == RT_ATOM(new_target))
                break;
            n->flags |= NF_DECL;
            return;
        }
        check_simple_target(P, n, "Invalid destructuring assignment target");
        return;
    case N_DOT:
    case N_INDEX:
    case N_PRIVDOT:
        if (declare)
            break;
        return;
    case N_ARRAY:
        if (n->flags & NF_PAREN)
            break;
        array_to_pattern(P, n, declare);
        return;
    case N_OBJECT:
        if (n->flags & NF_PAREN)
            break;
        object_to_pattern(P, n, declare);
        return;
    case N_ASSIGN:
        if (n->flags & NF_PAREN || n->op != TK_ASSIGN)
            break;
        n->type = N_DEFAULT;
        if (n->a->type == N_ARRPAT || n->a->type == N_OBJPAT) {
            if (!declare)
                return;
            n->a->type = n->a->type == N_ARRPAT ? N_ARRAY : N_OBJECT;
        }
        to_pattern(P, n->a, declare);
        return;
    case N_ARRPAT:
    case N_OBJPAT:
        if (!declare)
            return;
        break;
    case N_DEFAULT:
        to_pattern(P, n->a, declare);
        return;
    default:
        break;
    }
    bad_target(P, n, "Invalid destructuring assignment target");
}

/**
 * Patterns nested in an already converted assignment pattern must be revisited when it turns out to
 * be a parameter.
 * @param n (Node*)
 * @return (void)
 */
static void unpattern(Node* n) {
    if (n->type == N_ARRPAT || n->type == N_ARRAY) {
        n->type = N_ARRAY;
        for (Node* e = n->a; e; e = e->next) {
            if (e->type == N_REST) {
                e->type = N_SPREAD;
                unpattern(e->a);
            } else
                unpattern(e);
        }
    } else if (n->type == N_OBJPAT || n->type == N_OBJECT) {
        n->type = N_OBJECT;
        for (Node* e = n->a; e; e = e->next) {
            if (e->type == N_REST) {
                e->type = N_SPREAD;
                unpattern(e->a);
            } else if (e->type == N_PROP && e->b)
                unpattern(e->b);
        }
    } else if (n->type == N_DEFAULT) {
        n->type = N_ASSIGN;
        n->op   = TK_ASSIGN;
        unpattern(n->a);
    } else if (n->type == N_ASSIGN && n->op == TK_ASSIGN)
        unpattern(n->a);
}

/**
 * Declare one formal parameter in the function's scope, noting duplicates.
 * @param P (Parser*)
 * @param leaf (Node*)
 * @param allow_dup (bool)
 * @return (void)
 */
static void declare_param(Parser* P, Node* leaf, bool allow_dup) {
    JSValue name = leaf->val;
    Func* f      = P->fn;
    Var* e       = scope_find(f->scope, name);
    if (e) {
        if (!allow_dup)
            perr(P, leaf->pos, "Duplicate parameter name not allowed in this context");
        e->dup = true;
        return;
    }
    var_add(P, f->scope, name, VK_PARAM)->decl_end = UINT32_MAX;
}

/**
 * Call fn for every identifier that a binding pattern declares, in source order.
 * @param P (Parser*)
 * @param n (Node*)
 * @param fn (void (*)(Parser*, Node*, void*))
 * @param ud (void*)
 * @return (void)
 */
static void each_leaf(Parser* P, Node* n, void (*fn)(Parser*, Node*, void*), void* ud) {
    switch (n->type) {
    case N_IDENT:
        fn(P, n, ud);
        break;
    case N_ARRPAT:
        for (Node* e = n->a; e; e = e->next)
            if (e->type != N_HOLE)
                each_leaf(P, e, fn, ud);
        break;
    case N_OBJPAT:
        for (Node* e = n->a; e; e = e->next)
            each_leaf(P, e->type == N_REST ? e : e->b, fn, ud);
        break;
    case N_DEFAULT:
    case N_REST:
        each_leaf(P, n->a, fn, ud);
        break;
    default:
        break;
    }
}

/**
 * End the temporal dead zone of a declared identifier at the current source position.
 * @param P (Parser*)
 * @param leaf (Node*)
 * @param ud (void*)
 * @return (void)
 */
static void set_decl_end(Parser* P, Node* leaf, void* ud) {
    Var* v = scope_find(ud ? ud : P->scope, leaf->val);
    if (v && v->decl_end == UINT32_MAX)
        v->decl_end = P->prev_end;
}

/**
 * Binding pattern or identifier; declares names of the given kind in the current scope.
 * @param P (Parser*)
 * @param id (Node*)
 * @param kind (VarKind)
 * @return (void)
 */
static void declare_name(Parser* P, Node* id, VarKind kind) {
    if (kind == VK_PARAM)
        declare_param(P, id, true);
    else if (kind == VK_VAR)
        declare_var(P, id->val, VK_VAR, id->pos);
    else {
        if (id->val == RT_ATOM(let_))
            perr(P, id->pos, "let is disallowed as a lexically bound name");
        declare_lex(P, P->scope, id->val, kind, id->pos);
    }
}

/**
 * Parse a binding target with an optional `= default`.
 * @param P (Parser*)
 * @param kind (VarKind)
 * @return (Node*)
 */
static Node* parse_binding_elem(Parser* P, VarKind kind) {
    Node* t = parse_binding(P, kind);
    if (T != TK_ASSIGN)
        return t;
    lex_next(P);
    if (kind == VK_PARAM)
        P->fn->has_param_exprs = true;
    bool ni  = P->no_in;
    P->no_in = false;
    Node* n  = node_ab(P, N_DEFAULT, t->pos, t, parse_assign(P));
    P->no_in = ni;
    return n;
}

static Node* parse_prop_key(Parser* P, bool* computed);

/**
 * Parse an array binding pattern from `[` on.
 * @param P (Parser*)
 * @param kind (VarKind)
 * @return (Node*)
 */
static Node* parse_array_binding(Parser* P, VarKind kind) {
    u32 pos    = P->tok.pos;
    NodeList l = {0};
    lex_next(P);
    while (T != TK_RBRACK) {
        if (T == TK_COMMA) {
            list_add(&l, node(P, N_HOLE, P->tok.pos));
            lex_next(P);
            continue;
        }
        if (T == TK_ELLIPSIS) {
            Node* r = node(P, N_REST, P->tok.pos);
            lex_next(P);
            r->a = parse_binding(P, kind);
            list_add(&l, r);
            if (T != TK_RBRACK)
                perr(P, r->pos, "Rest element must be last element");
            break;
        }
        list_add(&l, parse_binding_elem(P, kind));
        if (T != TK_RBRACK)
            expect(P, TK_COMMA);
    }
    lex_next(P);
    return node_ab(P, N_ARRPAT, pos, l.head, NULL);
}

/**
 * Parse one property of an object binding pattern: `name`, `name = default` or `key: target`.
 * @param P (Parser*)
 * @param kind (VarKind)
 * @return (Node*)
 */
static Node* parse_binding_prop(Parser* P, VarKind kind) {
    Node* p = node(P, N_PROP, P->tok.pos);
    Token t = P->tok;
    if (T == TK_IDENT && peek(P).type != TK_COLON) {
        p->a      = node(P, N_STR, t.pos);
        p->a->val = t.val;
        p->b      = parse_binding_elem(P, kind);
        return p;
    }
    bool computed = false;
    p->a          = parse_prop_key(P, &computed);
    if (computed) {
        p->flags |= NF_COMPUTED;
        if (kind == VK_PARAM)
            P->fn->has_param_exprs = true;
    }
    if (T != TK_COLON && t.type > TK_KW) {
        P->tok = t;
        perr_tok(P);
    }
    expect(P, TK_COLON);
    p->b = parse_binding_elem(P, kind);
    return p;
}

/**
 * Parse an object binding pattern from `{` on.
 * @param P (Parser*)
 * @param kind (VarKind)
 * @return (Node*)
 */
static Node* parse_object_binding(Parser* P, VarKind kind) {
    u32 pos    = P->tok.pos;
    NodeList l = {0};
    lex_next(P);
    while (T != TK_RBRACE) {
        if (T == TK_ELLIPSIS) {
            Node* r = node(P, N_REST, P->tok.pos);
            lex_next(P);
            if (T != TK_IDENT)
                perr(P, P->tok.pos,
                     "`...` must be followed by an identifier in declaration contexts");
            r->a = parse_binding(P, kind);
            list_add(&l, r);
            if (T != TK_RBRACE)
                perr(P, r->pos, "Rest element must be last element");
            break;
        }
        list_add(&l, parse_binding_prop(P, kind));
        if (T != TK_RBRACE)
            expect(P, TK_COMMA);
    }
    lex_next(P);
    return node_ab(P, N_OBJPAT, pos, l.head, NULL);
}

/**
 * Parse a binding identifier or pattern and declare its names with the given kind.
 * @param P (Parser*)
 * @param kind (VarKind)
 * @return (Node*)
 */
static Node* parse_binding(Parser* P, VarKind kind) {
    check_depth(P);
    if (T == TK_LBRACK)
        return parse_array_binding(P, kind);
    if (T == TK_LBRACE)
        return parse_object_binding(P, kind);
    u32 pos      = P->tok.pos;
    JSValue name = identifier(P, true);
    lex_next(P);
    Node* id = ident_node(P, name, pos);
    id->flags |= NF_DECL;
    declare_name(P, id, kind);
    return id;
}

/**
 * Reject a name parsed as sloppy code that a later "use strict" makes invalid.
 * @param P (Parser*)
 * @param leaf (Node*)
 * @param ud (void*)
 * @return (void)
 */
static void recheck_strict_name(Parser* P, Node* leaf, void* ud) {
    JSValue n = leaf->val;
    if (n == RT_ATOM(eval) || n == RT_ATOM(arguments))
        perr(P, leaf->pos, "Unexpected eval or arguments in strict mode");
    u8 k = as_str(n)->h.cls;
    if (k >= A_yield_ && k != A_await_)
        perr(P, leaf->pos, "Unexpected strict mode reserved word");
}

/**
 * Test whether the current token would continue an expression that began on the line before.
 * @param P (Parser*)
 * @return (bool)
 */
static bool continues_expression(Parser* P) {
    switch (T) {
    case TK_DOT:
    case TK_LPAREN:
    case TK_LBRACK:
    case TK_TEMPLATE:
    case TK_QDOT:
    case TK_QUESTION:
    case TK_COMMA:
    case KW(in_):
    case KW(instanceof_):
        return true;
    case TK_INC:
    case TK_DEC:
    case TK_NOT:
    case TK_BNOT:
        return false;
    default:
        return T >= TK_LT && T <= TK_QQ_A;
    }
}

/**
 * Directive prologue. Returns the statements parsed so far (they are ordinary expression
 * statements).
 * @param P (Parser*)
 * @param l (NodeList*)
 * @return (bool)
 */
static bool parse_directives(Parser* P, NodeList* l) {
    bool strict = false;
    u32 octal   = 0;
    while (T == TK_STR) {
        Token t     = P->tok;
        LexState st = lex_save(P);
        lex_next(P);
        bool ended = T == TK_SEMI || T == TK_RBRACE || T == TK_EOF;
        if (!ended && (!P->tok.nl || continues_expression(P))) {
            lex_restore(P, st);
            break;
        }
        if (t.legacy_octal && !octal)
            octal = t.pos + 1;
        if (t.end - t.pos == 12 && !memcmp(P->src + t.pos + 1, "use strict", 10)) {
            strict    = true;
            P->strict = true;
            if (P->scope)
                P->scope->strict = true;
        }
        if (P->strict && octal)
            perr(P, octal - 1, "Octal escape sequences are not allowed in strict mode.");
        Node* s = node(P, N_STR, t.pos);
        s->val  = t.val;
        list_add(l, node_ab(P, N_EXPR, t.pos, s, NULL));
        eat(P, TK_SEMI);
    }
    return strict;
}

/**
 * Parse directives and statements up to `}`, which stays the current token.
 * @param P (Parser*)
 * @param f (Func*)
 * @param l (NodeList*)
 * @return (void)
 */
static void parse_function_body(Parser* P, Func* f, NodeList* l) {
    bool was = P->strict;
    if (parse_directives(P, l)) {
        if (!f->simple_params)
            perr(P, l->head->pos,
                 "Illegal 'use strict' directive in function with non-simple parameter list");
    }
    if (P->strict) {
        f->strict        = true;
        f->scope->strict = true;
    }
    if (f->has_param_exprs) {
        f->body_scope = scope_push(P, SC_BODY);
    } else
        f->body_scope = f->scope;
    if (P->strict && !was) {
        for (Node* p = f->params; p; p = p->next)
            each_leaf(P, p, recheck_strict_name, NULL);
        for (Var* v = f->scope->vars; v; v = v->next)
            if (v->dup)
                perr(P, f->params->pos, "Duplicate parameter name not allowed in this context");
        if (f->name && !(f->fflags & (FN_METHOD | FN_ARROW))) {
            Node t = {.type = N_IDENT, .pos = f->src_start, .val = f->name};
            recheck_strict_name(P, &t, NULL);
        }
    }
    while (T != TK_RBRACE) {
        if (T == TK_EOF)
            perr_tok(P);
        list_add(l, parse_statement(P, true));
    }
    f->src_end = P->tok.end;
}

/**
 * Store the body in the function record and close its scopes.
 * @param P (Parser*)
 * @param f (Func*)
 * @param body (Node*)
 * @return (void)
 */
static void finish_function(Parser* P, Func* f, Node* body) {
    f->body = body;
    if (f->body_scope != f->scope)
        scope_pop(P);
    scope_pop(P);
}

/**
 * Parameters and body, with f already the current function and its scope pushed.
 * @param P (Parser*)
 * @param f (Func*)
 * @return (void)
 */
static void parse_params(Parser* P, Func* f) {
    NodeList l = {0};
    expect(P, TK_LPAREN);
    bool counting = true;
    while (T != TK_RPAREN) {
        u32 pos = P->tok.pos;
        Node* n;
        if (T == TK_ELLIPSIS) {
            lex_next(P);
            n                = node(P, N_REST, pos);
            n->a             = parse_binding(P, VK_PARAM);
            f->simple_params = false;
            each_leaf(P, n->a, set_decl_end, f->scope);
            list_add(&l, n);
            if (T == TK_ASSIGN)
                perr(P, P->tok.pos, "Rest parameter may not have a default initializer");
            if (T != TK_RPAREN)
                perr(P, P->tok.pos, "Rest parameter must be last formal parameter");
            break;
        }
        n = parse_binding_elem(P, VK_PARAM);
        each_leaf(P, n, set_decl_end, f->scope);
        if (n->type != N_IDENT)
            f->simple_params = false;
        if (n->type == N_DEFAULT)
            counting = false;
        if (counting)
            f->length++;
        list_add(&l, n);
        f->nparams++;
        if (T != TK_RPAREN)
            expect(P, TK_COMMA);
    }
    f->params = l.head;
    if (f->nparams > 65000)
        perr(P, P->tok.pos, "Too many parameters in function definition (only 65534 allowed)");
}

/**
 * Reject duplicate parameters where strict code or complex parameters forbid them.
 * @param P (Parser*)
 * @param f (Func*)
 * @return (void)
 */
static void check_dup_params(Parser* P, Func* f) {
    if (!f->strict && f->simple_params && !(f->fflags & (FN_ARROW | FN_METHOD)))
        return;
    for (Var* v = f->scope->vars; v; v = v->next)
        if (v->kind == VK_PARAM && v->dup)
            perr(P, f->params ? f->params->pos : 0,
                 "Duplicate parameter name not allowed in this context");
}

/**
 * Remember what a finished function needs from the scope around it, which is the current one.
 * @param P (Parser*)
 * @param f (const Func*)
 * @param before (const Ref*) the newest reference of that scope when the function began
 * @return (void)
 */
static void keep_known(Parser* P, const Func* f, const Ref* before) {
    if (P->whole && !fn_eager(f) && !f->scope->has_eval)
        preparse_keep(P->script, f, P->scope->refs, before);
}

/**
 * Pass over a function that was parsed before; its text ends at the current token afterwards.
 * @param P (Parser*)
 * @param f (Func*) with its flags and the place of its parameters
 * @param in (Scope*) the scope around it
 * @return (bool) false when it has to be parsed
 */
static bool pass_known(Parser* P, Func* f, Scope* in) {
    u32 n;
    const JSValue* names =
        P->wanted && P->wanted != f->params_start + 1 ? preparse_find(P->script, f, &n) : NULL;
    if (!names)
        return false;
    P->scope = in;
    f->scope = f->body_scope = scope_new(P, SC_FUNC, in);
    f->scope->closed         = true;
    for (u32 i = 0; i < n; i++) {
        Node* id = ident_node(P, names[i] & ~(u64)PRE_BITS, f->params_start);
        id->flags |= names[i] & PRE_ASSIGN ? NF_ASSIGN : 0;
        in->refs->crossed = true;
        in->refs->dyn     = names[i] & PRE_DYN;
    }
    P->p       = P->src + f->src_end;
    P->tok.end = f->src_end;
    return true;
}

/**
 * Parse parameters and body of a non-arrow function; `}` stays current.
 * @param P (Parser*)
 * @param f (Func*)
 * @return (void)
 */
static void parse_function_rest(Parser* P, Func* f) {
    f->params_start   = P->tok.pos;
    const Ref* before = P->scope->refs;
    if (pass_known(P, f, P->scope))
        return;
    f->scope      = scope_push(P, SC_FUNC);
    P->last_yield = P->last_await = 0;
    parse_params(P, f);
    if (P->last_yield && in_gen(P))
        perr(P, P->last_yield - 1, "Yield expression not allowed in formal parameter");
    if (P->last_await && in_async(P))
        perr(P, P->last_await - 1,
             "Illegal await-expression in formal parameters of async function");
    lex_next(P);
    if (f->fflags & FN_GETTER && (f->nparams || f->params))
        perr(P, f->params_start, "Getter must not have any formal parameters.");
    if (f->fflags & FN_SETTER && (f->nparams != 1 || f->params->type == N_REST))
        perr(P, f->params_start, "Setter must have exactly one formal parameter.");
    if (T != TK_LBRACE)
        perr_tok(P);
    lex_next(P);
    NodeList l = {0};
    parse_function_body(P, f, &l);
    check_dup_params(P, f);
    finish_function(P, f, l.head);
    keep_known(P, f, before);
}

/**
 * `function` already consumed (and `async` before it).
 * @param P (Parser*)
 * @param fflags (u32)
 * @param start (u32)
 * @param is_decl (bool)
 * @return (Node*)
 */
static Node* parse_function(Parser* P, u32 fflags, u32 start, bool is_decl) {
    if (eat(P, TK_MUL))
        fflags |= FN_GEN;
    if (!is_decl)
        fflags |= FN_EXPR;
    Func* f    = func_new(P, fflags, start);
    Node* n    = node(P, is_decl ? N_FUNCDECL : N_FUNC, start);
    n->fn      = f;
    Func* save = P->fn;
    if (T == TK_IDENT || T > TK_KW) {
        if (!is_decl)
            P->fn = f;
        if (is_decl || T != TK_LPAREN)
            f->name = identifier(P, true);
        P->fn = save;
        lex_next(P);
        if (P->alone && is_toplevel(save))
            f->fflags &= ~(u32)FN_EXPR;
    } else if (is_decl) {
        if (T == TK_LPAREN)
            perr(P, P->tok.pos, "Function statements require a function name");
        perr_tok(P);
    }
    FnSave s = fn_enter(P, f);
    parse_function_rest(P, f);
    fn_leave(P, s);
    lex_next(P);
    return n;
}

/**
 * Private names in `extends` belong to the code around the class.
 * @param P (Parser*)
 * @param s (Scope*)
 * @return (void)
 */
static void skip_private(Parser* P, Scope* s) {
    for (Ref* r = s->refs; r; r = r->next)
        if (jstr_len(as_str(r->id->val)) > 1 && jstr_at(as_str(r->id->val), 0) == '#')
            r->skip = s;
}

typedef struct Mark {
    Ref* refs;
    Scope* children;
    bool has_eval;
} Mark;

/**
 * Remember the open references and scopes before what may be an arrow parameter list.
 * @param P (Parser*)
 * @return (Mark)
 */
static Mark mark(Parser* P) {
    Mark m             = {P->scope->refs, P->scope->children, P->scope->has_eval};
    P->scope->has_eval = false;
    return m;
}

/**
 * Drop a mark because no arrow function followed.
 * @param P (Parser*)
 * @param m (Mark)
 * @return (void)
 */
static void unmark(Parser* P, Mark m) {
    if (m.has_eval)
        P->scope->has_eval = true;
}

/**
 * Declare an arrow parameter name after the strict-mode name checks.
 * @param P (Parser*)
 * @param leaf (Node*)
 * @param ud (void*)
 * @return (void)
 */
static void declare_leaf(Parser* P, Node* leaf, void* ud) {
    Token t = P->tok;
    P->tok  = (Token){.type = TK_IDENT,
                      .pos  = leaf->pos,
                      .end  = leaf->pos,
                      .val  = leaf->val,
                      .kw   = as_str(leaf->val)->h.cls};
    u32 li  = P->last_await_ident;
    identifier(P, true);
    P->last_await_ident = li;
    if (leaf->val == RT_ATOM(await_))
        P->await_param = leaf->pos + 1;
    P->tok = t;
    declare_param(P, leaf, false);
}

/**
 * Test whether a pattern contains expressions, that is defaults or computed keys.
 * @param n (Node*)
 * @return (bool)
 */
static bool has_exprs(Node* n) {
    switch (n->type) {
    case N_DEFAULT:
        return true;
    case N_ARRPAT:
        for (Node* e = n->a; e; e = e->next)
            if (e->type != N_HOLE && has_exprs(e))
                return true;
        return false;
    case N_OBJPAT:
        for (Node* e = n->a; e; e = e->next)
            if (e->type != N_REST && (e->flags & NF_COMPUTED || has_exprs(e->b)))
                return true;
        return false;
    case N_REST:
        return has_exprs(n->a);
    default:
        return false;
    }
}

/**
 * Reject what may not occur inside the parameters of an arrow function that began at start.
 * @param P (Parser*)
 * @param start (u32)
 * @param fflags (u32)
 * @param m (Mark)
 * @return (void)
 */
static void check_arrow_head(Parser* P, u32 start, u32 fflags, Mark m) {
    if (P->tok.nl)
        perr_tok(P);
    if (P->last_yield > start)
        perr(P, P->last_yield - 1, "Yield expression not allowed in formal parameter");
    if (P->last_await > start)
        perr(P, P->last_await - 1,
             "Illegal await-expression in formal parameters of async function");
    if (fflags & FN_ASYNC && P->last_await_ident > start) {
        for (Ref* r = P->scope->refs; r != m.refs; r = r->next)
            if (r->id->val == RT_ATOM(await_) && !r->crossed)
                perr(P, r->id->pos, "Unexpected reserved word");
    }
    if (fflags & FN_ASYNC && P->await_param > start)
        perr(P, P->await_param - 1, "Unexpected reserved word");
    if (P->last_await_ident > start)
        P->await_param = P->last_await_ident;
}

/**
 * Open the scope of arrow function f, taking over all that outer recorded since the mark.
 * @param P (Parser*)
 * @param f (Func*)
 * @param outer (Scope*)
 * @param m (Mark)
 * @return (void)
 */
static void adopt_since_mark(Parser* P, Func* f, Scope* outer, Mark m) {
    Scope* kids         = outer->children;
    outer->children     = m.children;
    f->scope            = scope_push(P, SC_FUNC);
    f->scope->has_eval  = outer->has_eval;
    f->scope->eval_vars = outer->has_eval && !P->strict;
    f->scope->children  = kids == m.children ? NULL : kids;
    for (Scope* k = f->scope->children; k; k = k->sibling) {
        k->parent = f->scope;
        if (k->sibling == m.children)
            k->sibling = NULL;
        if (k->kind != SC_FUNC)
            k->fn = f;
        else if (k->fn->outer == f->outer) {
            k->fn->outer     = f;
            k->fn->def_scope = f->scope;
        }
    }
    if (outer->refs != m.refs) {
        Ref* tail = f->scope->refs = outer->refs;
        while (tail->next != m.refs)
            tail = tail->next;
        tail->next  = NULL;
        outer->refs = m.refs;
    }
}

/**
 * Convert covered expressions into the parameters of f and declare their names.
 * @param P (Parser*)
 * @param f (Func*)
 * @param params (Node*)
 * @return (void)
 */
static void convert_params(Parser* P, Func* f, Node* params) {
    bool counting = true;
    for (Node* p = params; p; p = p->next) {
        if (p->type == N_SPREAD) {
            p->type = N_REST;
            if (p->a->type == N_ASSIGN)
                perr(P, p->pos, "Rest parameter may not have a default initializer");
            unpattern(p->a);
            to_pattern(P, p->a, true);
        } else {
            unpattern(p);
            to_pattern(P, p, true);
        }
        if (p->type != N_IDENT)
            f->simple_params = false;
        if (p->type == N_DEFAULT || p->type == N_REST)
            counting = false;
        if (counting)
            f->length++;
        if (p->type != N_REST)
            f->nparams++;
        if (has_exprs(p))
            f->has_param_exprs = true;
        each_leaf(P, p, declare_leaf, NULL);
        u32 pe      = P->prev_end;
        P->prev_end = p->next ? node_start(p->next) : P->tok.pos;
        each_leaf(P, p, set_decl_end, f->scope);
        P->prev_end = pe;
    }
    f->params = params;
}

/**
 * Pass over an arrow function that was parsed before, forgetting what its parameters recorded.
 * @param P (Parser*)
 * @param f (Func*)
 * @param m (Mark)
 * @return (bool) false when it has to be parsed
 */
static bool pass_known_arrow(Parser* P, Func* f, Mark m) {
    Scope* in    = P->scope;
    Ref* refs    = in->refs;
    Scope* kid   = in->children;
    in->refs     = m.refs;
    in->children = m.children;
    if (pass_known(P, f, in)) {
        in->has_eval = m.has_eval;
        return true;
    }
    in->refs     = refs;
    in->children = kid;
    return false;
}

/**
 * Turn a covered parameter list into parameters and parse the arrow function's body.
 * @param P (Parser*)
 * @param params (Node*)
 * @param start (u32)
 * @param params_start (u32)
 * @param fflags (u32)
 * @param m (Mark)
 * @return (Node*)
 */
static Node* parse_arrow(Parser* P, Node* params, u32 start, u32 params_start, u32 fflags, Mark m) {
    check_arrow_head(P, start, fflags, m);
    Func* f         = func_new(P, FN_ARROW | fflags, start);
    f->params_start = params_start;
    Node* n         = node(P, N_FUNC, start);
    n->fn           = f;
    Scope* outer    = P->scope;
    FnSave s        = fn_enter(P, f);
    if (P->wanted && pass_known_arrow(P, f, m)) {
        fn_leave(P, s);
        lex_next(P);
        return n;
    }
    adopt_since_mark(P, f, outer, m);
    convert_params(P, f, params);
    unmark(P, (Mark){0});
    outer->has_eval = m.has_eval;
    lex_next(P);
    P->last_yield = P->last_await = 0;
    if (T == TK_LBRACE) {
        lex_next(P);
        NodeList l = {0};
        parse_function_body(P, f, &l);
        finish_function(P, f, l.head);
        keep_known(P, f, m.refs);
        fn_leave(P, s);
        lex_next(P);
    } else {
        f->body_scope = f->has_param_exprs ? scope_push(P, SC_BODY) : f->scope;
        f->expr_body  = true;
        P->no_in      = s.no_in;
        Node* e       = parse_assign(P);
        f->src_end    = P->prev_end;
        finish_function(P, f, e);
        keep_known(P, f, m.refs);
        fn_leave(P, s);
    }
    return n;
}

/**
 * Parse a property name; *computed tells whether it was `[expression]`.
 * @param P (Parser*)
 * @param computed (bool*)
 * @return (Node*)
 */
static Node* parse_prop_key(Parser* P, bool* computed) {
    Token t = P->tok;
    Node* n;
    switch (t.type) {
    case TK_STR:
        if (t.legacy_octal && P->strict)
            perr(P, t.pos, "Octal escape sequences are not allowed in strict mode.");
        n      = node(P, N_STR, t.pos);
        n->val = t.val;
        break;
    case TK_NUM:
        if (t.legacy_octal && P->strict)
            perr(P, t.pos, "Octal literals are not allowed in strict mode.");
        n      = node(P, N_STR, t.pos);
        n->val = jv_num_to_str(P->rt, t.num);
        break;
    case TK_BIGINT:
        n      = node(P, N_STR, t.pos);
        n->val = jbig_to_string(P->cx, as_big(t.val), 10);
        break;
    case TK_LBRACK: {
        lex_next(P);
        *computed = true;
        bool ni   = P->no_in;
        P->no_in  = false;
        n         = parse_assign(P);
        P->no_in  = ni;
        if (T != TK_RBRACK)
            perr_tok(P);
        break;
    }
    default:
        if (t.type != TK_IDENT && t.type < TK_KW)
            perr_tok(P);
        n      = node(P, N_STR, t.pos);
        n->val = t.val;
    }
    lex_next(P);
    return n;
}

/**
 * Parse the parameters and body of a method into an N_FUNC node.
 * @param P (Parser*)
 * @param fflags (u32)
 * @param start (u32)
 * @return (Node*)
 */
static Node* parse_method(Parser* P, u32 fflags, u32 start) {
    Func* f  = func_new(P, FN_METHOD | fflags, start);
    Node* n  = node(P, N_FUNC, start);
    n->fn    = f;
    FnSave s = fn_enter(P, f);
    parse_function_rest(P, f);
    fn_leave(P, s);
    lex_next(P);
    return n;
}

/**
 * Test whether the token after a modifier such as `get` starts a property name.
 * @param P (Parser*)
 * @return (bool)
 */
static bool prop_name_follows(Parser* P) {
    return T == TK_IDENT || T > TK_KW || T == TK_STR || T == TK_NUM || T == TK_BIGINT ||
           T == TK_LBRACK;
}

/**
 * Remember the first error that only counts if the literal never becomes a pattern.
 * @param P (Parser*)
 * @param pos (u32)
 * @param msg (const char*)
 * @return (void)
 */
static void cover(Parser* P, u32 pos, const char* msg) {
    if (!P->cover_err) {
        P->cover_err = pos + 1;
        P->cover_msg = msg;
    }
}

/**
 * Report the error remembered by cover, now that the literal is an expression.
 * @param P (Parser*)
 * @return (void)
 */
static void check_cover(Parser* P) {
    if (P->cover_err) {
        u32 at       = P->cover_err - 1;
        P->cover_err = 0;
        perr(P, at, "%s", P->cover_msg);
    }
}

/**
 * Parse `...expression` in an object literal, with the comma after it.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_object_spread(Parser* P) {
    Node* s = node(P, N_SPREAD, P->tok.pos);
    lex_next(P);
    s->a = parse_assign_cover(P);
    if (eat(P, TK_COMMA))
        s->flags |= NF_TRAILING_COMMA;
    else if (T != TK_RBRACE)
        perr_tok(P);
    return s;
}

/**
 * Consume `async`, `get`, `set` and `*` before a property name; returns MD_GETTER, MD_SETTER or 0.
 * @param P (Parser*)
 * @param fflags (u32*)
 * @return (int)
 */
static int parse_prop_modifiers(Parser* P, u32* fflags) {
    int accessor = 0;
    if (is_ctx(P, A_async) || is_ctx(P, A_get) || is_ctx(P, A_set)) {
        JSValue word = P->tok.val;
        LexState st  = lex_save(P);
        lex_next(P);
        if (word == RT_ATOM(async)) {
            if (!P->tok.nl && (prop_name_follows(P) || T == TK_MUL))
                *fflags |= FN_ASYNC;
            else
                lex_restore(P, st);
        } else if (prop_name_follows(P))
            accessor = word == RT_ATOM(get) ? MD_GETTER : MD_SETTER;
        else
            lex_restore(P, st);
    }
    if (eat(P, TK_MUL))
        *fflags |= FN_GEN;
    return accessor;
}

/**
 * Value of the property `{name}` or, only valid in a pattern, `{name = default}`.
 * @param P (Parser*)
 * @param key (Token)
 * @return (Node*)
 */
static Node* parse_shorthand(Parser* P, Token key) {
    if (key.type != TK_IDENT) {
        if (key.type > TK_KW)
            P->tok = key;
        perr_tok(P);
    }
    Token cur    = P->tok;
    P->tok       = key;
    JSValue name = identifier(P, false);
    P->tok       = cur;
    Node* id     = ident_node(P, name, key.pos);
    if (T != TK_ASSIGN)
        return id;
    cover(P, P->tok.pos, "Invalid shorthand property initializer");
    lex_next(P);
    Node* as     = node_ab(P, N_ASSIGN, key.pos, id, NULL);
    as->op       = TK_ASSIGN;
    u32 ce       = P->cover_err;
    as->b        = parse_assign(P);
    P->cover_err = ce;
    return as;
}

/**
 * Parse an object literal that may still turn out to be a destructuring pattern.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_object(Parser* P) {
    Node* o = node(P, N_OBJECT, P->tok.pos);
    lex_next(P);
    NodeList l     = {0};
    bool has_proto = false;
    while (T != TK_RBRACE) {
        if (T == TK_ELLIPSIS) {
            list_add(&l, parse_object_spread(P));
            continue;
        }
        u32 pos       = P->tok.pos;
        Node* p       = node(P, N_PROP, pos);
        u32 fflags    = 0;
        int accessor  = parse_prop_modifiers(P, &fflags);
        Token key     = P->tok;
        bool computed = false;
        p->a          = parse_prop_key(P, &computed);
        if (computed)
            p->flags |= NF_COMPUTED;
        if (accessor) {
            p->op = (u8)accessor;
            p->b  = parse_method(P, accessor == MD_GETTER ? FN_GETTER : FN_SETTER, pos);
        } else if (fflags || T == TK_LPAREN) {
            p->op = MD_METHOD;
            p->b  = parse_method(P, fflags, pos);
        } else if (eat(P, TK_COLON)) {
            if (!computed && p->a->val == RT_ATOM(proto)) {
                if (has_proto)
                    cover(P, pos, "Duplicate __proto__ fields are not allowed in object literals");
                has_proto = true;
                p->flags |= NF_STAR;
            }
            p->b = parse_assign_cover(P);
        } else {
            p->flags |= NF_SHORTHAND;
            p->b = parse_shorthand(P, key);
        }
        list_add(&l, p);
        if (T != TK_RBRACE)
            expect(P, TK_COMMA);
    }
    lex_next(P);
    o->a = l.head;
    return o;
}

/**
 * Parse an array literal that may still turn out to be a destructuring pattern.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_array(Parser* P) {
    Node* a = node(P, N_ARRAY, P->tok.pos);
    lex_next(P);
    NodeList l = {0};
    while (T != TK_RBRACK) {
        if (T == TK_COMMA) {
            list_add(&l, node(P, N_HOLE, P->tok.pos));
            lex_next(P);
            continue;
        }
        if (T == TK_ELLIPSIS) {
            Node* s = node(P, N_SPREAD, P->tok.pos);
            lex_next(P);
            s->a = parse_assign_cover(P);
            if (T == TK_COMMA)
                s->flags |= NF_TRAILING_COMMA;
            list_add(&l, s);
        } else
            list_add(&l, parse_assign_cover(P));
        if (T != TK_RBRACK)
            expect(P, TK_COMMA);
    }
    lex_next(P);
    a->a = l.head;
    return a;
}

/**
 * Parse a template literal; tagged ones may contain invalid escape sequences.
 * @param P (Parser*)
 * @param tagged (bool)
 * @return (Node*)
 */
static Node* parse_template(Parser* P, bool tagged) {
    Node* n    = node(P, N_TEMPLATE, P->tok.pos);
    NodeList l = {0};
    for (;;) {
        Token t = P->tok;
        if (js_is_undefined(t.val) && !tagged)
            perr(P, t.pos, "Invalid escape sequence in template");
        Node* q = node(P, N_STR, t.pos);
        q->val  = t.val;
        list_add(&l, q);
        if (tagged) {
            Node* r = node(P, N_STR, t.pos);
            r->val  = t.raw;
            list_add(&l, r);
        }
        if (t.tail)
            break;
        lex_next(P);
        bool ni  = P->no_in;
        P->no_in = false;
        list_add(&l, parse_expression(P));
        P->no_in = ni;
        if (T != TK_RBRACE)
            perr(P, P->tok.pos,
                 T == TK_EOF ? "Unterminated template literal"
                             : "Missing } in template expression");
        lex_template_tail(P);
    }
    lex_next(P);
    n->a = l.head;
    return n;
}

/**
 * Parse `(`: a parenthesized expression or the parameters of an arrow function.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_paren(Parser* P) {
    u32 start            = P->tok.pos;
    Mark m               = mark(P);
    bool ni              = P->no_in;
    P->no_in             = false;
    u32 cover_save       = P->cover_err;
    const char* msg_save = P->cover_msg;
    P->cover_err         = 0;
    lex_next(P);
    NodeList l   = {0};
    u32 trailing = 0;
    bool rest    = false;
    while (T != TK_RPAREN) {
        if (T == TK_ELLIPSIS) {
            Node* s = node(P, N_SPREAD, P->tok.pos);
            lex_next(P);
            s->a = T == TK_LBRACK   ? parse_assign_cover(P)
                   : T == TK_LBRACE ? parse_assign_cover(P)
                                    : NULL;
            if (!s->a) {
                u32 ip     = P->tok.pos;
                JSValue nm = identifier(P, false);
                lex_next(P);
                s->a = ident_node(P, nm, ip);
                if (T == TK_ASSIGN)
                    perr(P, P->tok.pos, "Rest parameter may not have a default initializer");
            }
            list_add(&l, s);
            rest = true;
            if (T != TK_RPAREN)
                perr(P, P->tok.pos, "Rest parameter must be last formal parameter");
            break;
        }
        list_add(&l, parse_assign_cover(P));
        trailing = 0;
        if (T == TK_RPAREN)
            break;
        trailing = P->tok.pos + 1;
        if (T != TK_COMMA)
            perr_tok(P);
        lex_next(P);
    }
    lex_next(P);
    P->no_in = ni;
    if (T == TK_ARROW && !P->tok.nl) {
        P->cover_err = cover_save;
        P->cover_msg = msg_save;
        return parse_arrow(P, l.head, start, start, 0, m);
    }
    unmark(P, m);
    check_cover(P);
    P->cover_err = cover_save;
    P->cover_msg = msg_save;
    if (!l.n || rest) {
        if (T == TK_ARROW || rest)
            perr_tok(P);
        perr(P, P->prev_end - 1, "Unexpected token ')'");
    }
    if (trailing)
        perr(P, P->prev_end - 1, "Unexpected token ')'");
    Node* e = l.head;
    if (l.n > 1)
        e = node_ab(P, N_SEQ, l.head->pos, l.head, NULL);
    if (e->type == N_FUNC) {
        e->flags |= NF_IIFE;
        e->fn->iife = true;
        preparse_drop(P->script, e->fn->params_start);
    }
    e->flags |= NF_PAREN;
    return e;
}

/**
 * Parse call arguments; as a cover grammar they may become async arrow parameters.
 * @param P (Parser*)
 * @param cover_ok (bool)
 * @param trailing (bool*)
 * @return (Node*)
 */
static Node* parse_args(Parser* P, bool cover_ok, bool* trailing) {
    NodeList l = {0};
    bool ni    = P->no_in;
    P->no_in   = false;
    lex_next(P);
    if (trailing)
        *trailing = false;
    while (T != TK_RPAREN) {
        if (T == TK_ELLIPSIS) {
            Node* s = node(P, N_SPREAD, P->tok.pos);
            lex_next(P);
            s->a = cover_ok ? parse_assign_cover(P) : parse_assign(P);
            if (T == TK_COMMA)
                s->flags |= NF_TRAILING_COMMA;
            list_add(&l, s);
        } else
            list_add(&l, cover_ok ? parse_assign_cover(P) : parse_assign(P));
        if (T == TK_RPAREN)
            break;
        if (T != TK_COMMA)
            perr(P, P->tok.pos, "missing ) after argument list");
        lex_next(P);
        if (trailing && T == TK_RPAREN)
            *trailing = true;
    }
    if (l.n > 65000)
        perr(P, P->tok.pos, "Too many arguments in function call (only 65535 allowed)");
    lex_next(P);
    P->no_in = ni;
    return l.head;
}

/**
 * Parse `async function` or `async x =>`; NULL without consuming if `async` is a mere name.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_async_primary(Parser* P) {
    u32 start   = P->tok.pos;
    LexState st = lex_save(P);
    lex_next(P);
    if (T == KW(function_) && !P->tok.nl && !P->tok.escaped) {
        lex_next(P);
        return parse_function(P, FN_ASYNC, start, false);
    }
    if (T == TK_IDENT && !P->tok.nl) {
        Token param = P->tok;
        Token nx    = peek(P);
        if (nx.type == TK_ARROW && !nx.nl) {
            Mark m = mark(P);
            if (param.kw == A_await_)
                perr(P, param.pos, "Unexpected reserved word");
            JSValue name = identifier(P, true);
            lex_next(P);
            Node* params = ident_node(P, name, param.pos);
            return parse_arrow(P, params, start, param.pos, FN_ASYNC, m);
        }
    }
    lex_restore(P, st);
    return NULL;
}

/**
 * Parse an identifier reference or an arrow function whose only parameter it is.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_ident_primary(Parser* P) {
    if (is_ctx(P, A_async)) {
        Node* fn = parse_async_primary(P);
        if (fn)
            return fn;
    }
    u32 pos      = P->tok.pos;
    Mark m       = mark(P);
    JSValue name = identifier(P, false);
    lex_next(P);
    Node* n = ident_node(P, name, pos);
    if (T == TK_ARROW && !P->tok.nl) {
        if (P->strict && (name == RT_ATOM(eval) || name == RT_ATOM(arguments)))
            perr(P, pos, "Unexpected eval or arguments in strict mode");
        return parse_arrow(P, n, pos, pos, 0, m);
    }
    unmark(P, m);
    return n;
}

/**
 * Parse `super` before a call or member access, which must be allowed by the enclosing method.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_super(Parser* P) {
    u32 pos = P->tok.pos;
    lex_next(P);
    Func* f = this_fn(P);
    Node* n = node(P, N_SUPER, pos);
    if (T == TK_LPAREN) {
        if (!(f && f->fflags & FN_DERIVED) && !(is_toplevel(f) && P->eval_super_call))
            perr(P, pos, "'super' keyword unexpected here");
        n->a = pseudo(P, A_v_func, pos);
        n->b = pseudo(P, A_new_target, pos);
        n->c = pseudo(P, A_this_, pos);
        n->c->flags |= NF_DECL;
        return n;
    }
    bool member = T == TK_DOT || T == TK_LBRACK;
    bool ok     = f && f->fflags & (FN_METHOD | FN_FIELDS | FN_STATIC_BLOCK | FN_CLASS_CTOR);
    if (!member || (!ok && !(is_toplevel(f) && P->eval_super_prop)))
        perr(P, pos, "'super' keyword unexpected here");
    n->a = pseudo(P, A_v_home, pos);
    n->b = pseudo(P, A_this_, pos);
    return n;
}

/**
 * Parse a regular expression literal, whose first token was read as a division operator.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_regex_literal(Parser* P) {
    u32 pos = P->tok.pos;
    JSValue pat, fl;
    lex_regex(P, &pat, &fl);
    Node* n   = node_ab(P, N_REGEX, pos, node(P, N_STR, pos), node(P, N_STR, pos));
    n->a->val = pat;
    n->b->val = fl;
    lex_next(P);
    return n;
}

/**
 * Parse a number, string or BigInt literal.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_literal(Parser* P) {
    Token t = P->tok;
    if (t.legacy_octal && P->strict)
        perr(P, t.pos,
             t.type == TK_STR ? "Octal escape sequences are not allowed in strict mode."
             : t.noctal89     ? "Decimals with leading zeros are not allowed in strict mode."
                              : "Octal literals are not allowed in strict mode.");
    Node* n = node(P, t.type == TK_NUM ? N_NUM : t.type == TK_STR ? N_STR : N_BIGINT, t.pos);
    if (t.type == TK_NUM)
        n->num = t.num;
    else
        n->val = t.val;
    lex_next(P);
    return n;
}

/**
 * Parse a PrimaryExpression, including functions, classes and one-name arrows.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_primary(Parser* P) {
    u32 pos = P->tok.pos;
    if (T > TK_KW && P->tok.escaped)
        perr(P, pos, "Keyword must not contain escaped characters");
    switch (T) {
    case TK_NUM:
    case TK_STR:
    case TK_BIGINT:
        return parse_literal(P);
    case TK_TEMPLATE:
        return parse_template(P, false);
    case TK_LPAREN:
        return parse_paren(P);
    case TK_LBRACK:
    case TK_LBRACE: {
        bool ni   = P->no_in;
        P->no_in  = false;
        Node* lit = T == TK_LBRACK ? parse_array(P) : parse_object(P);
        P->no_in  = ni;
        return lit;
    }
    case TK_DIV:
    case TK_DIV_A:
        return parse_regex_literal(P);
    case TK_IDENT:
        return parse_ident_primary(P);
    case KW(this_):
        lex_next(P);
        return pseudo(P, A_this_, pos);
    case KW(null_):
        lex_next(P);
        return node(P, N_NULL, pos);
    case KW(true_):
        lex_next(P);
        return node(P, N_TRUE, pos);
    case KW(false_):
        lex_next(P);
        return node(P, N_FALSE, pos);
    case KW(function_):
        lex_next(P);
        return parse_function(P, 0, pos, false);
    case KW(class_):
        return parse_class(P, false, NULL);
    case KW(super_):
        return parse_super(P);
    default:
        perr_tok(P);
    }
}

/**
 * Parse a dynamic `import()` call or `import.meta`.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_import_expr(Parser* P) {
    u32 pos = P->tok.pos;
    if (P->tok.escaped)
        perr(P, pos, "Keyword must not contain escaped characters");
    lex_next(P);
    if (T == TK_DOT) {
        lex_next(P);
        if (!is_ctx(P, A_meta))
            perr_tok(P);
        if (!P->module)
            perr(P, pos, "Cannot use 'import.meta' outside a module");
        lex_next(P);
        return node(P, N_IMPORTMETA, pos);
    }
    if (T != TK_LPAREN)
        perr_tok(P);
    lex_next(P);
    bool ni  = P->no_in;
    P->no_in = false;
    if (T == TK_RPAREN || T == TK_ELLIPSIS)
        perr_tok(P);
    Node* n = node(P, N_IMPORTCALL, pos);
    n->a    = parse_assign(P);
    if (eat(P, TK_COMMA) && T != TK_RPAREN) {
        if (T == TK_ELLIPSIS)
            perr_tok(P);
        n->b = parse_assign(P);
        eat(P, TK_COMMA);
    }
    if (T != TK_RPAREN)
        perr_tok(P);
    P->no_in = ni;
    lex_next(P);
    return n;
}

/**
 * Consume a private name and record a reference to it.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* private_ref(Parser* P) {
    Node* n = ident_node(P, P->tok.val, P->tok.pos);
    lex_next(P);
    return n;
}

/**
 * Parse `new` with its callee and optional arguments, or `new.target`.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_new(Parser* P) {
    u32 pos = P->tok.pos;
    if (P->tok.escaped)
        perr(P, pos, "Keyword must not contain escaped characters");
    lex_next(P);
    if (T == TK_DOT) {
        lex_next(P);
        if (!is_ctx(P, A_target))
            perr_tok(P);
        Func* f = this_fn(P);
        if (!(f && f->scope && (f->scope->kind == SC_FUNC)) && !P->eval_new_target)
            perr(P, pos, "new.target expression is not allowed here");
        lex_next(P);
        return pseudo(P, A_new_target, pos);
    }
    check_depth(P);
    if (T == KW(import_)) {
        Token t = peek(P);
        if (t.type != TK_DOT)
            perr(P, P->tok.pos, "Cannot use new with import");
    }
    Node* c = T == KW(new_)      ? parse_new(P)
              : T == KW(import_) ? parse_import_expr(P)
                                 : parse_primary(P);
    if (c->type == N_SUPER && T == TK_LPAREN)
        perr(P, c->pos, "'super' keyword unexpected here");
    for (;;) {
        u32 at = P->tok.pos;
        if (T == TK_DOT) {
            lex_next(P);
            Node* d;
            if (T == TK_PRIVATE) {
                if (c->type == N_SUPER)
                    perr(P, P->tok.pos, "Unexpected private field");
                d    = node_ab(P, N_PRIVDOT, P->tok.pos, c, NULL);
                d->b = private_ref(P);
            } else {
                d       = node(P, N_DOT, P->tok.pos);
                d->obj  = c;
                d->name = ident_name(P);
            }
            d->end = node_start(c);
            c      = d;
        } else if (T == TK_LBRACK) {
            lex_next(P);
            bool ni  = P->no_in;
            P->no_in = false;
            Node* k  = parse_expression(P);
            P->no_in = ni;
            if (T != TK_RBRACK)
                perr_tok(P);
            lex_next(P);
            Node* d = node_ab(P, N_INDEX, at, c, k);
            d->end  = node_start(c);
            c       = d;
        } else if (T == TK_TEMPLATE) {
            Node* d = node_ab(P, N_TAGGED, P->tok.pos, c, NULL);
            d->b    = parse_template(P, true);
            d->end  = node_start(c);
            c       = d;
        } else if (T == TK_QDOT)
            perr(P, at, "Invalid optional chain from new expression");
        else
            break;
    }
    Node* n = node(P, N_NEW, pos);
    n->a    = c;
    if (T == TK_LPAREN)
        n->b = parse_args(P, false, NULL);
    return n;
}

/**
 * Where stack traces place a call: at the last name of the callee, else at the parenthesis (the
 * current token).
 * @param P (Parser*)
 * @param e (const Node*)
 * @param name (u32)
 * @return (u32)
 */
static u32 call_site(Parser* P, const Node* e, u32 name) {
    if (e->flags & NF_PAREN || (e->type != N_IDENT && e->type != N_DOT && e->type != N_SUPER))
        return P->tok.pos;
    if (e->type == N_DOT) {
        int kw = vptr(e->name)->cls;
        return kw >= A_break_ && kw <= A_with_ && kw != A_super_ ? P->tok.pos : name;
    }
    return e->pos;
}

/**
 * Test for an arrow function without parentheses around it, which no operator may follow.
 * @param n (const Node*)
 * @return (bool)
 */
static bool is_bare_arrow(const Node* n) {
    return n->type == N_FUNC && n->fn->fflags & FN_ARROW && !(n->flags & NF_PAREN);
}

/**
 * Parse the parentheses after `async`: an async arrow function or a call of that name.
 * @param P (Parser*)
 * @param callee (Node*)
 * @param start (u32)
 * @param m (Mark)
 * @return (Node*)
 */
static Node* parse_async_call(Parser* P, Node* callee, u32 start, Mark m) {
    u32 params_start = P->tok.pos;
    bool trailing;
    u32 cs         = P->cover_err;
    const char* cm = P->cover_msg;
    P->cover_err   = 0;
    Node* args     = parse_args(P, true, &trailing);
    if (T == TK_ARROW && !P->tok.nl) {
        P->cover_err = cs;
        P->cover_msg = cm;
        for (Node* a = args; a; a = a->next)
            if (a->type == N_SPREAD && (a->next || trailing || a->flags & NF_TRAILING_COMMA))
                perr(P, a->pos, "Rest parameter must be last formal parameter");
        Ref** pp = &P->scope->refs;
        while (*pp && (*pp)->id != callee)
            pp = &(*pp)->next;
        if (*pp)
            *pp = (*pp)->next;
        return parse_arrow(P, args, start, params_start, FN_ASYNC, m);
    }
    check_cover(P);
    P->cover_err = cs;
    P->cover_msg = cm;
    unmark(P, m);
    Node* call = node_ab(P, N_CALL, callee->pos, callee, args);
    call->end  = start;
    return call;
}

/**
 * Parse `[expression]` as a member access on base, positioned at offset at.
 * @param P (Parser*)
 * @param base (Node*)
 * @param at (u32)
 * @return (Node*)
 */
static Node* parse_index(Parser* P, Node* base, u32 at) {
    lex_next(P);
    bool ni  = P->no_in;
    P->no_in = false;
    Node* k  = parse_expression(P);
    P->no_in = ni;
    expect(P, TK_RBRACK);
    return node_ab(P, N_INDEX, at, base, k);
}

/**
 * Parse the plain or private name after a dot as a member access on base.
 * @param P (Parser*)
 * @param base (Node*)
 * @return (Node*)
 */
static Node* parse_dot_name(Parser* P, Node* base) {
    u32 pos = P->tok.pos;
    if (T == TK_PRIVATE) {
        if (base->type == N_SUPER)
            perr(P, pos, "Unexpected private field");
        Node* n = node_ab(P, N_PRIVDOT, pos, base, NULL);
        n->b    = private_ref(P);
        return n;
    }
    Node* n = node(P, N_DOT, pos);
    n->obj  = base;
    n->name = ident_name(P);
    return n;
}

/**
 * Parse `?.` with the call, index or name after it.
 * @param P (Parser*)
 * @param base (Node*)
 * @return (Node*)
 */
static Node* parse_optional_link(Parser* P, Node* base) {
    if (base->type == N_SUPER)
        perr_tok(P);
    u32 at = P->tok.pos;
    lex_next(P);
    Node* n;
    if (T == TK_LPAREN) {
        n    = node(P, N_CALL, P->tok.pos);
        n->a = base;
        n->b = parse_args(P, false, NULL);
    } else if (T == TK_LBRACK)
        n = parse_index(P, base, at);
    else if (T == TK_TEMPLATE)
        perr(P, P->tok.pos, "Invalid tagged template on optional chain");
    else
        n = parse_dot_name(P, base);
    n->flags |= NF_OPTIONAL;
    return n;
}

/**
 * Mark a call as direct eval, which may read and in sloppy mode add variables around it.
 * @param P (Parser*)
 * @param call (Node*)
 * @return (void)
 */
static void note_direct_eval(Parser* P, Node* call) {
    call->flags |= NF_STAR;
    P->scope->has_eval = true;
    P->fn->direct_eval = true;
    if (P->strict)
        return;
    Scope* s = P->scope;
    while (!scope_is_var(s))
        s = s->parent;
    if (s->kind == SC_FUNC || s->kind == SC_BODY)
        s->eval_vars = true;
}

/**
 * Parse the arguments of a call of callee, reported at offset at; `eval(...)` is a direct eval.
 * @param P (Parser*)
 * @param callee (Node*)
 * @param at (u32)
 * @param in_chain (bool)
 * @return (Node*)
 */
static Node* parse_call(Parser* P, Node* callee, u32 at, bool in_chain) {
    Node* n = node(P, N_CALL, at);
    n->a    = callee;
    n->b    = parse_args(P, false, NULL);
    if (callee->type == N_IDENT && callee->val == RT_ATOM(eval) && !in_chain)
        note_direct_eval(P, n);
    return n;
}

/**
 * Calls, member access and optional chains.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_lhs(Parser* P) {
    check_depth(P);
    u32 start        = P->tok.pos;
    Mark m           = {0};
    bool maybe_async = is_ctx(P, A_async);
    if (maybe_async)
        m = mark(P);
    Node* e = T == KW(new_)      ? parse_new(P)
              : T == KW(import_) ? parse_import_expr(P)
                                 : parse_primary(P);
    if (is_bare_arrow(e)) {
        if (maybe_async)
            unmark(P, m);
        return e;
    }
    if (maybe_async && e->type == N_IDENT && !(e->flags & NF_PAREN) && T == TK_LPAREN &&
        !P->tok.nl) {
        e = parse_async_call(P, e, start, m);
        if (e->type == N_FUNC)
            return e;
    } else if (m.has_eval)
        unmark(P, m);
    bool chain  = false;
    u32 name    = e->pos;
    bool called = e->type == N_CALL;
    for (;;) {
        Node* n;
        u32 at = P->tok.pos;
        switch (T) {
        case TK_QDOT:
            chain = called = true;
            n              = parse_optional_link(P, e);
            if (n->type == N_DOT)
                name = n->pos;
            break;
        case TK_DOT:
            lex_next(P);
            n = parse_dot_name(P, e);
            if (n->type == N_DOT)
                name = n->pos;
            if (called)
                n->pos = at;
            break;
        case TK_LBRACK:
            n = parse_index(P, e, at);
            break;
        case TK_LPAREN:
            called = true;
            n      = parse_call(P, e, call_site(P, e, name), chain);
            break;
        case TK_TEMPLATE:
            if (chain)
                perr(P, P->tok.pos, "Invalid tagged template on optional chain");
            n    = node(P, N_TAGGED, P->tok.pos);
            n->a = e;
            n->b = parse_template(P, true);
            break;
        default:
            if (!chain)
                return e;
            n      = node(P, N_OPTCHAIN, e->pos);
            n->a   = e;
            n->end = start;
            return n;
        }
        n->end = start;
        e      = n;
    }
}

/**
 * Parse an UpdateExpression, prefix or postfix.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_update(Parser* P) {
    u32 pos = P->tok.pos;
    if (T == TK_INC || T == TK_DEC) {
        int op = T;
        lex_next(P);
        Node* a = parse_unary(P);
        check_simple_target(P, a, "Invalid left-hand side expression in prefix operation");
        Node* n = node_ab(P, N_UPDATE, pos, a, NULL);
        n->op   = (u8)op;
        n->flags |= NF_PREFIX;
        return n;
    }
    Node* e = parse_lhs(P);
    if ((T == TK_INC || T == TK_DEC) && !P->tok.nl) {
        check_simple_target(P, e, "Invalid left-hand side expression in postfix operation");
        Node* n = node_ab(P, N_UPDATE, pos, e, NULL);
        n->op   = (u8)T;
        n->end  = P->tok.pos;
        lex_next(P);
        return n;
    }
    return e;
}

/**
 * Reject `**` right after a unary expression, where the grammar demands parentheses.
 * @param P (Parser*)
 * @return (void)
 */
static void reject_exponent(Parser* P) {
    if (T == TK_EXP)
        perr(P, P->tok.pos,
             "Unary operator used immediately before exponentiation expression. Parenthesis "
             "must be used to disambiguate operator precedence");
}

/**
 * Parse a unary operator with its operand; a negated number literal is folded.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_prefix_op(Parser* P) {
    u32 pos = P->tok.pos;
    int op  = T;
    lex_next(P);
    Node* a = parse_unary(P);
    reject_exponent(P);
    if (op == KW(delete_)) {
        if (P->strict && a->type == N_IDENT && a->val != RT_ATOM(this_) &&
            a->val != RT_ATOM(new_target))
            perr(P, a->pos, "Delete of an unqualified identifier in strict mode.");
        Node* t = a->type == N_OPTCHAIN ? a->a : a;
        if (t->type == N_PRIVDOT)
            perr(P, t->pos, "Private fields can not be deleted");
    }
    if (op == TK_SUB && a->type == N_NUM) {
        a->num = -a->num;
        a->pos = pos;
        a->flags &= (u16)~NF_PAREN;
        return a;
    }
    Node* n = node_ab(P, N_UNARY, pos, a, NULL);
    n->op   = (u8)op;
    return n;
}

/**
 * Parse an await expression; NULL without consuming where `await` is an ordinary name.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_await(Parser* P) {
    u32 pos  = P->tok.pos;
    bool top = !P->fn->outer && P->module && !(P->fn->fflags & FN_ARROW) &&
               P->fn->scope->kind == SC_MODULE;
    if (in_async(P) || top) {
        if (P->tok.escaped)
            perr(P, pos, "Keyword must not contain escaped characters");
        lex_next(P);
        P->fn->has_await = true;
        Node* a          = parse_unary(P);
        P->last_await    = pos + 1;
        reject_exponent(P);
        return node_ab(P, N_AWAIT, pos, a, NULL);
    }
    Token nx     = peek(P);
    bool operand = nx.type == TK_IDENT || nx.type == KW(new_) || nx.type == KW(this_) ||
                   nx.type == TK_STR || nx.type == TK_NUM;
    if (!nx.nl && operand && !await_reserved(P))
        perr(P, pos, "await is only valid in async functions and the top level bodies of modules");
    return NULL;
}

/**
 * Parse a UnaryExpression or `await`; a negated number literal is folded.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_unary(Parser* P) {
    check_depth(P);
    if (P->tok.escaped && T > TK_KW)
        return parse_update(P);
    switch (T) {
    case TK_NOT:
    case TK_BNOT:
    case TK_ADD:
    case TK_SUB:
    case KW(typeof_):
    case KW(void_):
    case KW(delete_):
        return parse_prefix_op(P);
    default:
        break;
    }
    bool is_await = is_kw(P, A_await_) ||
                    (T == TK_IDENT && P->tok.kw == A_await_ && (in_async(P) || P->module));
    Node* n = is_await ? parse_await(P) : NULL;
    return n ? n : parse_update(P);
}

/**
 * Precedence of a binary operator token, 0 if it is none; `in` counts only where allowed.
 * @param P (Parser*)
 * @param t (int)
 * @return (int)
 */
static int prec_of(Parser* P, int t) {
    switch (t) {
    case TK_QQ:
        return 1;
    case TK_OROR:
        return 2;
    case TK_ANDAND:
        return 3;
    case TK_BOR:
        return 4;
    case TK_BXOR:
        return 5;
    case TK_BAND:
        return 6;
    case TK_EQ:
    case TK_NE:
    case TK_SEQ:
    case TK_SNE:
        return 7;
    case TK_LT:
    case TK_GT:
    case TK_LE:
    case TK_GE:
    case KW(instanceof_):
        return 8;
    case KW(in_):
        return P->no_in ? 0 : 8;
    case TK_SHL:
    case TK_SHR:
    case TK_USHR:
        return 9;
    case TK_ADD:
    case TK_SUB:
        return 10;
    case TK_MUL:
    case TK_DIV:
    case TK_MOD:
        return 11;
    case TK_EXP:
        return 12;
    default:
        return 0;
    }
}

/**
 * Test whether `??` meets `||` or `&&` without parentheses, which is a syntax error.
 * @param op (int)
 * @param l (const Node*)
 * @param r (const Node*)
 * @return (bool)
 */
static bool mixes_nullish(int op, const Node* l, const Node* r) {
    const Node* sides[] = {l, r};
    for (u32 i = 0; i < ARRAY_LEN(sides); i++)
        if (sides[i]->type == N_LOGICAL && !(sides[i]->flags & NF_PAREN) &&
            (sides[i]->op == TK_QQ) != (op == TK_QQ))
            return true;
    return false;
}

/**
 * Parse binary operators that bind tighter than min by precedence climbing.
 * @param P (Parser*)
 * @param min (int)
 * @return (Node*)
 */
static Node* parse_binary(Parser* P, int min) {
    Node* l;
    if (T == TK_PRIVATE) {
        u32 pos  = P->tok.pos;
        Node* id = private_ref(P);
        if (T != KW(in_) || P->no_in || min >= 8)
            perr(P, pos, "Unexpected identifier '#'");
        lex_next(P);
        l = node_ab(P, N_PRIVIN, pos, id, parse_binary(P, 8));
        if (is_bare_arrow(l->b))
            perr(P, l->b->pos, "Malformed arrow function parameter list");
    } else
        l = parse_unary(P);
    for (;;) {
        int op = T, pr = prec_of(P, op);
        if (!pr || pr <= min || (P->tok.escaped && op > TK_KW))
            return l;
        u32 pos = P->tok.pos;
        lex_next(P);
        Node* r      = parse_binary(P, op == TK_EXP ? pr - 1 : pr);
        bool logical = pr <= 3;
        if (logical && mixes_nullish(op, l, r))
            perr(P, pos, "Unexpected token '%s'", tok_name(op));
        Node* n = node_ab(P, logical ? N_LOGICAL : N_BINARY, l->pos, l, r);
        n->op   = (u8)op;
        n->end  = pos;
        l       = n;
    }
}

/**
 * Parse `yield`, `yield expression` or `yield* expression` in a generator.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_yield(Parser* P) {
    u32 pos = P->tok.pos;
    if (P->tok.escaped)
        perr(P, pos, "Keyword must not contain escaped characters");
    P->last_yield = pos + 1;
    lex_next(P);
    Node* n = node(P, N_YIELD, pos);
    if (P->tok.nl)
        return n;
    if (T == TK_MUL) {
        lex_next(P);
        n->flags |= NF_STAR;
        n->a = parse_assign(P);
    } else
        switch (T) {
        case TK_RPAREN:
        case TK_RBRACK:
        case TK_RBRACE:
        case TK_COMMA:
        case TK_COLON:
        case TK_SEMI:
        case TK_EOF:
        case KW(in_):
            break;
        default:
            n->a = parse_assign(P);
        }
    P->last_yield = pos + 1;
    return n;
}

/**
 * Parse an AssignmentExpression whose cover errors are left for the caller.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_assign_cover(Parser* P) {
    check_depth(P);
    if (T == TK_IDENT && P->tok.kw == A_yield_ && in_gen(P))
        return parse_yield(P);
    u32 pos                = P->tok.pos;
    u32 cover_before       = P->cover_err;
    const char* msg_before = P->cover_msg;
    P->cover_err           = 0;
    Node* l                = parse_binary(P, 0);
    if (l->type == N_FUNC && l->fn->fflags & FN_ARROW && !(l->flags & NF_PAREN)) {
        P->cover_err = cover_before;
        P->cover_msg = msg_before;
        return l;
    }
    if (T == TK_QUESTION) {
        check_cover(P);
        lex_next(P);
        bool ni  = P->no_in;
        P->no_in = false;
        Node* b  = parse_assign(P);
        P->no_in = ni;
        expect(P, TK_COLON);
        Node* n      = node_ab(P, N_COND, pos, l, b);
        n->c         = parse_assign(P);
        P->cover_err = cover_before;
        P->cover_msg = msg_before;
        return n;
    }
    bool is_pat = (l->type == N_ARRAY || l->type == N_OBJECT) && !(l->flags & NF_PAREN);
    if (T >= TK_ASSIGN && T <= TK_QQ_A) {
        int op = T;
        u32 at = P->tok.pos;
        if (op == TK_ASSIGN && is_pat) {
            to_pattern(P, l, false);
            P->cover_err = 0;
        } else {
            check_cover(P);
            const char* msg = "Invalid left-hand side in assignment";
            if (op >= TK_ANDAND_A && l->type == N_CALL)
                bad_target(P, l, msg);
            check_simple_target(P, l, msg);
        }
        lex_next(P);
        u32 ce       = P->cover_err;
        Node* n      = node_ab(P, N_ASSIGN, pos, l, parse_assign(P));
        n->op        = (u8)op;
        n->end       = at;
        P->cover_err = ce ? ce : cover_before;
        if (!ce)
            P->cover_msg = msg_before;
        return n;
    }
    if (P->cover_err && !is_pat)
        check_cover(P);
    if (cover_before) {
        P->cover_err = cover_before;
        P->cover_msg = msg_before;
    }
    return l;
}

/**
 * Parse an AssignmentExpression that cannot become a pattern any more.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_assign(Parser* P) {
    u32 before      = P->cover_err;
    const char* msg = P->cover_msg;
    P->cover_err    = 0;
    Node* n         = parse_assign_cover(P);
    check_cover(P);
    P->cover_err = before;
    P->cover_msg = msg;
    return n;
}

/**
 * Parse a comma-separated Expression; more than one part becomes an N_SEQ node.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_expression(Parser* P) {
    Node* e = parse_assign(P);
    if (T != TK_COMMA)
        return e;
    NodeList l = {0};
    list_add(&l, e);
    while (eat(P, TK_COMMA))
        list_add(&l, parse_assign(P));
    return node_ab(P, N_SEQ, e->pos, l.head, NULL);
}

/**
 * Create the function that runs a class's field or static initializers, once per slot.
 * @param P (Parser*)
 * @param slot (Func**)
 * @param is_static (bool)
 * @return (void)
 */
static void begin_init_fn(Parser* P, Func** slot, bool is_static) {
    if (*slot)
        return;
    Func* f = *slot = func_new(P, FN_METHOD | FN_FIELDS | (is_static ? FN_STATIC : 0), P->tok.pos);
    f->name         = is_static ? RT_ATOM(static_init) : RT_ATOM(fields_init);
    f->needs_outer  = true;
    Func* save      = P->fn;
    P->fn           = f;
    f->scope = f->body_scope = scope_new(P, SC_FUNC, P->scope);
    P->fn                    = save;
}

/**
 * A class-scope variable without a source name, reachable from the class's initializer functions.
 * @param P (Parser*)
 * @param s (Scope*)
 * @param pos (u32)
 * @return (Node*)
 */
static Node* hidden_var(Parser* P, Scope* s, u32 pos) {
    char nm[24];
    snprintf(nm, sizeof nm, "%%hidden%u", P->nhidden++);
    Var* hv      = var_add(P, s, atom_c(P->rt, nm), VK_HIDDEN);
    hv->captured = true;
    Node* n      = node(P, N_IDENT, pos);
    n->val       = hv->name;
    n->var       = hv;
    return n;
}

typedef struct ClassParse {
    ClassNode* cls;
    NodeList members;
    NodeList privs;
    bool derived;
} ClassParse;

typedef struct MemberHead {
    u32 pos;
    u32 fflags;
    int accessor;
    bool is_static, is_block;
    Token key;
    JSValue plain;
} MemberHead;

/**
 * Test whether the word before the current token was the member's name and not a modifier.
 * @param P (Parser*)
 * @return (bool)
 */
static bool ends_member_name(Parser* P) {
    return T == TK_LPAREN || T == TK_ASSIGN || T == TK_SEMI || T == TK_RBRACE || T == TK_EOF;
}

/**
 * Consume the modifiers of a class member; for `static {` the brace becomes the current token.
 * @param P (Parser*)
 * @return (MemberHead)
 */
static MemberHead parse_member_head(Parser* P) {
    MemberHead h = {.pos = P->tok.pos};
    if (is_kw(P, A_static_)) {
        LexState st = lex_save(P);
        lex_next(P);
        if (ends_member_name(P))
            lex_restore(P, st);
        else {
            h.is_static = true;
            h.is_block  = T == TK_LBRACE;
            if (h.is_block)
                return h;
            h.pos = P->tok.pos;
        }
    }
    if (is_ctx(P, A_async)) {
        LexState st = lex_save(P);
        lex_next(P);
        if (ends_member_name(P) || P->tok.nl)
            lex_restore(P, st);
        else
            h.fflags |= FN_ASYNC;
    } else if (is_ctx(P, A_get) || is_ctx(P, A_set)) {
        int accessor = is_ctx(P, A_get) ? MD_GETTER : MD_SETTER;
        LexState st  = lex_save(P);
        lex_next(P);
        if (T == TK_MUL && !P->tok.nl)
            perr_tok(P);
        if (ends_member_name(P) || T == TK_MUL)
            lex_restore(P, st);
        else
            h.accessor = accessor;
    }
    if (T == TK_MUL) {
        if (h.accessor)
            perr_tok(P);
        lex_next(P);
        h.fflags |= FN_GEN;
    }
    return h;
}

/**
 * Parse a `static {}` block into a function that the static initializer calls.
 * @param P (Parser*)
 * @param cp (ClassParse*)
 * @param m (Node*)
 * @param pos (u32)
 * @return (void)
 */
static void parse_static_block(Parser* P, ClassParse* cp, Node* m, u32 pos) {
    ClassNode* c = cp->cls;
    begin_init_fn(P, &c->stat, true);
    Func* pf        = P->fn;
    Scope* ps       = P->scope;
    P->fn           = c->stat;
    P->scope        = c->stat->scope;
    Func* f         = func_new(P, FN_METHOD | FN_STATIC_BLOCK, pos);
    Node* fnn       = node(P, N_FUNC, pos);
    fnn->fn         = f;
    FnSave s        = fn_enter(P, f);
    f->params_start = P->tok.pos;
    f->scope = f->body_scope = scope_push(P, SC_FUNC);
    lex_next(P);
    NodeList body = {0};
    while (T != TK_RBRACE) {
        if (T == TK_EOF)
            perr_tok(P);
        list_add(&body, parse_statement(P, true));
    }
    f->src_end = P->tok.end;
    finish_function(P, f, body.head);
    fn_leave(P, s);
    m->op = 255;
    m->a  = node_ab(P, N_STATICBLOCK, pos, fnn, pseudo(P, A_this_, pos));
    m->flags |= NF_STATIC;
    P->fn    = pf;
    P->scope = ps;
    lex_next(P);
    list_add(&cp->members, m);
}

/**
 * Parse the key of a member; a private one is recorded as a declaring reference.
 * @param P (Parser*)
 * @param m (Node*)
 * @param h (MemberHead*)
 * @return (void)
 */
static void parse_member_key(Parser* P, Node* m, MemberHead* h) {
    h->key = P->tok;
    if (T != TK_PRIVATE) {
        bool computed = false;
        m->a          = parse_prop_key(P, &computed);
        if (computed)
            m->flags |= NF_COMPUTED;
        else
            h->plain = m->a->val;
        return;
    }
    if (key_eq_c(h->key.val, "#constructor"))
        perr(P, h->key.pos, "Classes may not have a private field named '#constructor'");
    m->flags |= NF_CONST;
    m->a      = node(P, N_IDENT, h->key.pos);
    m->a->val = h->key.val;
    m->a->flags |= NF_DECL;
    add_ref(P, m->a);
    lex_next(P);
}

/**
 * Declare a private name; only a getter and a setter of the same kind may share one.
 * @param P (Parser*)
 * @param s (Scope*)
 * @param h (const MemberHead*)
 * @param is_method (bool)
 * @return (void)
 */
static void declare_private(Parser* P, Scope* s, const MemberHead* h, bool is_method) {
    u8 vf = h->is_static ? VF_PRIV_STATIC : 0;
    if (is_method)
        vf |= h->accessor == MD_GETTER   ? VF_PRIV_GET
              : h->accessor == MD_SETTER ? VF_PRIV_SET
                                         : VF_PRIV_METHOD;
    Var* e = scope_find(s, h->key.val);
    if (!e) {
        var_add(P, s, h->key.val, VK_PRIV)->vflags = vf;
        return;
    }
    u8 acc    = VF_PRIV_GET | VF_PRIV_SET;
    bool pair = (e->vflags & acc) && (vf & acc) && (e->vflags & acc) != (vf & acc) &&
                (e->vflags & acc) != acc && ((e->vflags ^ vf) & VF_PRIV_STATIC) == 0;
    if (!pair)
        err_redeclared(P, h->key.val, h->key.pos);
    e->vflags |= vf;
}

/**
 * Let the instance initializer add a private method, whose function the class scope keeps.
 * @param P (Parser*)
 * @param cp (ClassParse*)
 * @param m (Node*)
 * @param h (const MemberHead*)
 * @return (void)
 */
static void install_private_method(Parser* P, ClassParse* cp, Node* m, const MemberHead* h) {
    ClassNode* c = cp->cls;
    begin_init_fn(P, &c->inst, false);
    m->c      = hidden_var(P, c->scope, h->key.pos);
    Func* pf  = P->fn;
    Scope* ps = P->scope;
    P->fn     = c->inst;
    P->scope  = c->inst->scope;
    Node* fi  = node_ab(P, N_FIELDINIT, h->pos, pseudo(P, A_this_, h->pos), m->c);
    fi->c     = ident_node(P, h->key.val, h->key.pos);
    fi->c->flags |= NF_DECL;
    fi->flags = NF_CONST | NF_STAR;
    fi->op    = m->op;
    P->fn     = pf;
    P->scope  = ps;
    list_add(&cp->privs, fi);
}

/**
 * Parse the rest of a method, accessor or constructor after its key.
 * @param P (Parser*)
 * @param cp (ClassParse*)
 * @param m (Node*)
 * @param h (const MemberHead*)
 * @return (void)
 */
static void parse_class_method(Parser* P, ClassParse* cp, Node* m, const MemberHead* h) {
    ClassNode* c = cp->cls;
    u32 at       = h->key.pos;
    bool ctor    = !h->is_static && h->plain == RT_ATOM(constructor);
    if (ctor) {
        if (h->accessor)
            perr(P, at, "Class constructor may not be an accessor");
        if (h->fflags)
            perr(P, at,
                 h->fflags & FN_GEN ? "Class constructor may not be a generator"
                                    : "Class constructor may not be an async method");
        if (c->ctor)
            perr(P, at, "A class may only have one constructor");
    }
    if (h->is_static && h->plain == RT_ATOM(prototype))
        perr(P, at, "Classes may not have a static property named 'prototype'");
    m->op      = (u8)(h->accessor ? h->accessor : MD_METHOD);
    u32 fflags = h->fflags;
    if (h->accessor)
        fflags |= h->accessor == MD_GETTER ? FN_GETTER : FN_SETTER;
    if (ctor)
        fflags |= FN_CLASS_CTOR | (cp->derived ? FN_DERIVED : 0);
    m->b = parse_method(P, fflags, h->pos);
    if (ctor) {
        c->ctor = m->b;
        return;
    }
    if (m->flags & NF_CONST && !h->is_static)
        install_private_method(P, cp, m, h);
    list_add(&cp->members, m);
}

/**
 * Parse the optional initializer of a field, which runs inside the initializer function.
 * @param P (Parser*)
 * @param cp (ClassParse*)
 * @param m (Node*)
 * @param h (const MemberHead*)
 * @return (void)
 */
static void parse_class_field(Parser* P, ClassParse* cp, Node* m, const MemberHead* h) {
    ClassNode* c = cp->cls;
    u32 at       = h->key.pos;
    if (h->plain == RT_ATOM(constructor))
        perr(P, at, "Classes may not have a field named 'constructor'");
    if (h->is_static && h->plain == RT_ATOM(prototype))
        perr(P, at, "Classes may not have a static property named 'prototype'");
    Func** slot = h->is_static ? &c->stat : &c->inst;
    begin_init_fn(P, slot, h->is_static);
    if (m->flags & NF_COMPUTED)
        m->c = hidden_var(P, c->scope, at);
    Func* f    = *slot;
    Func* pf   = P->fn;
    Scope* ps  = P->scope;
    P->fn      = f;
    P->scope   = f->scope;
    Node* init = NULL;
    Node* self = pseudo(P, A_this_, h->pos);
    Node* key  = m->flags & NF_COMPUTED ? m->c : m->a;
    if (m->flags & NF_CONST) {
        key      = node(P, N_IDENT, at);
        key->val = h->key.val;
        add_ref(P, key);
    }
    if (eat(P, TK_ASSIGN)) {
        FnSave s = fn_enter(P, f);
        P->scope = f->scope;
        init     = parse_assign(P);
        fn_leave(P, s);
    }
    P->fn    = pf;
    P->scope = ps;
    semicolon(P);
    Node* fi  = node_ab(P, N_FIELDINIT, h->pos, self, init);
    fi->c     = key;
    fi->flags = m->flags;
    m->op     = 0;
    m->b      = fi;
    list_add(&cp->members, m);
}

/**
 * Parse one member of a class body, starting at anything but `}` and `;`.
 * @param P (Parser*)
 * @param cp (ClassParse*)
 * @return (void)
 */
static void parse_member(Parser* P, ClassParse* cp) {
    if (T == TK_EOF)
        perr_tok(P);
    Node* m      = node(P, N_MEMBER, P->tok.pos);
    MemberHead h = parse_member_head(P);
    if (h.is_block) {
        parse_static_block(P, cp, m, h.pos);
        return;
    }
    parse_member_key(P, m, &h);
    if (h.is_static)
        m->flags |= NF_STATIC;
    bool is_method = h.accessor || h.fflags || T == TK_LPAREN;
    if (m->flags & NF_CONST)
        declare_private(P, cp->cls->scope, &h, is_method);
    if (is_method)
        parse_class_method(P, cp, m, &h);
    else
        parse_class_field(P, cp, m, &h);
}

/**
 * Close the initializer functions and give them the member initializers in source order.
 * @param P (Parser*)
 * @param cp (ClassParse*)
 * @param end (u32)
 * @return (void)
 */
static void finish_init_fns(Parser* P, ClassParse* cp, u32 end) {
    Func* fns[2] = {cp->cls->inst, cp->cls->stat};
    for (int i = 0; i < 2; i++) {
        if (!fns[i])
            continue;
        Scope* s        = P->scope;
        P->scope        = fns[i]->scope;
        fns[i]->src_end = end;
        scope_pop(P);
        P->scope      = s;
        NodeList body = i == 0 ? cp->privs : (NodeList){0};
        for (Node* m = cp->members.head; m; m = m->next) {
            if (!!(m->flags & NF_STATIC) != (i == 1))
                continue;
            Node* x = m->op == 255 ? m->a : m->op == 0 ? m->b : NULL;
            if (x)
                list_add(&body, x);
        }
        fns[i]->body = body.head;
    }
}

/**
 * Parse the superclass expression after `extends`.
 * @param P (Parser*)
 * @param class_scope (Scope*)
 * @return (Node*)
 */
static Node* parse_heritage(Parser* P, Scope* class_scope) {
    if (P->tok.escaped)
        perr_tok(P);
    lex_next(P);
    u32 ce       = P->cover_err;
    P->cover_err = 0;
    Node* e      = parse_lhs(P);
    skip_private(P, class_scope);
    if (is_bare_arrow(e))
        perr(P, e->pos, "Unexpected token '=>'");
    check_cover(P);
    P->cover_err = ce;
    return e;
}

/**
 * Parse a class; name_out, if given, receives the name and makes it optional.
 * @param P (Parser*)
 * @param is_decl (bool)
 * @param name_out (JSValue*)
 * @return (Node*)
 */
static Node* parse_class(Parser* P, bool is_decl, JSValue* name_out) {
    u32 start   = P->tok.pos;
    bool strict = P->strict;
    lex_next(P);
    P->strict    = true;
    Node* n      = node(P, is_decl ? N_CLASSDECL : N_CLASS, start);
    ClassNode* c = n->cls = arena_new(&P->arena, ClassNode);
    if (T == TK_IDENT) {
        c->name = identifier(P, true);
        lex_next(P);
    } else if (is_decl && !name_out)
        perr_tok(P);
    if (name_out)
        *name_out = c->name;
    c->scope         = scope_push(P, SC_CLASS);
    c->scope->strict = true;
    if (c->name)
        c->name_var = declare_lex(P, c->scope, c->name, VK_CONST, start);
    ClassParse cp = {.cls = c, .derived = T == KW(extends_)};
    if (cp.derived)
        n->a = parse_heritage(P, c->scope);
    expect(P, TK_LBRACE);
    while (T != TK_RBRACE)
        if (!eat(P, TK_SEMI))
            parse_member(P, &cp);
    u32 end = P->tok.end;
    finish_init_fns(P, &cp, end);
    if (c->name_var)
        c->name_var->decl_end = end;
    n->b   = cp.members.head;
    n->end = end;
    scope_pop(P);
    P->strict = strict;
    lex_next(P);
    return n;
}

/**
 * Append a function declaration to those the scope instantiates on entry.
 * @param P (Parser*)
 * @param s (Scope*)
 * @param fn (Node*)
 * @return (void)
 */
static void add_function(Parser* P, Scope* s, Node* fn) {
    FnList* f = arena_new(&P->arena, FnList);
    f->fn     = fn;
    if (s->funcs_tail)
        s->funcs_tail->next = f;
    else
        s->funcs = f;
    s->funcs_tail = f;
}

/**
 * Parse a function declaration after `function` and declare its name.
 * @param P (Parser*)
 * @param fflags (u32)
 * @param start (u32)
 * @return (Node*)
 */
static Node* parse_function_decl(Parser* P, u32 fflags, u32 start) {
    Scope* s = P->scope;
    Node* n  = parse_function(P, fflags, start, true);
    if (scope_is_var(s) && s->kind != SC_MODULE)
        declare_var(P, n->fn->name, VK_FUNC, start);
    else if (s->kind == SC_MODULE) {
        Var* e = scope_find(s, n->fn->name);
        if (e)
            err_redeclared(P, n->fn->name, start);
        var_add(P, s, n->fn->name, VK_FUNC)->dup = true;
    } else {
        Var* v = declare_lex(P, s, n->fn->name, VK_BLOCKFN, start);
        if (n->fn->fflags & (FN_ASYNC | FN_GEN)) {
            for (FnList* f = s->funcs; f; f = f->next)
                if (f->fn->fn->name == n->fn->name)
                    err_redeclared(P, n->fn->name, start);
            v->dup = true;
        }
    }
    add_function(P, s, n);
    return n;
}

/**
 * Parse the declarators of var, let, const or using (using_kind 2 is `await using`).
 * @param P (Parser*)
 * @param kind (VarKind)
 * @param pos (u32)
 * @param in_for (bool)
 * @param using_kind (int)
 * @return (Node*)
 */
static Node* parse_var_list(Parser* P, VarKind kind, u32 pos, bool in_for, int using_kind) {
    Node* n = node(P, N_VAR, pos);
    n->op   = (u8)kind;
    if (using_kind) {
        n->flags |= NF_STAR;
        if (using_kind == 2)
            n->flags |= NF_AWAIT;
    }
    NodeList l = {0};
    do {
        u32 dp = P->tok.pos;
        if (using_kind && T != TK_IDENT)
            perr_tok(P);
        Node* t    = parse_binding(P, kind);
        Node* d    = node_ab(P, N_DECL, dp, t, NULL);
        bool of_in = in_for && !l.n && (T == KW(in_) || is_ctx(P, A_of));
        if (T == TK_ASSIGN) {
            lex_next(P);
            d->b = parse_assign(P);
        } else if (!of_in) {
            if (t->type != N_IDENT)
                perr(P, P->tok.pos, "Missing initializer in destructuring declaration");
            if (kind == VK_CONST)
                perr(P, P->tok.pos,
                     using_kind ? "Missing initializer in using declaration"
                                : "Missing initializer in const declaration");
        }
        if (kind != VK_VAR && !of_in)
            each_leaf(P, t, set_decl_end, NULL);
        list_add(&l, d);
    } while (eat(P, TK_COMMA));
    n->a = l.head;
    return n;
}

/**
 * 1 `using x`, 2 `await using x`, 0 neither. Does not consume.
 * @param P (Parser*)
 * @param in_for (bool)
 * @return (int)
 */
static int using_follows(Parser* P, bool in_for) {
    LexState st = lex_save(P);
    int r       = 0;
    bool aw     = false;
    if (is_kw(P, A_await_) && (in_async(P) || P->module)) {
        lex_next(P);
        aw = true;
        if (P->tok.nl)
            goto out;
    }
    if (is_ctx(P, A_using)) {
        lex_next(P);
        if (T == TK_IDENT && !P->tok.nl) {
            if (in_for && !aw && P->tok.val == RT_ATOM(of) && !P->tok.escaped) {
                lex_next(P);
                r = T == TK_ASSIGN || T == TK_SEMI || T == TK_COMMA ? 1 : 0;
            } else
                r = aw ? 2 : 1;
        }
    }
out:
    lex_restore(P, st);
    return r;
}

/**
 * Decide by the next token whether a sloppy `let` starts a declaration.
 * @param P (Parser*)
 * @param list_item (bool)
 * @return (bool)
 */
static bool let_is_decl(Parser* P, bool list_item) {
    Token t = peek(P);
    if (t.type == TK_LBRACK)
        return true;
    if (!list_item && t.nl)
        return false;
    if (t.type == TK_LBRACE)
        return true;
    if (t.type == TK_IDENT)
        return true;
    return t.type > TK_KW && t.type != KW(in_) && t.type != KW(instanceof_) ? list_item || !t.nl
                                                                            : false;
}

/**
 * Parse a braced block with a lexical scope of its own.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_block(Parser* P) {
    Node* b = node(P, N_BLOCK, P->tok.pos);
    expect(P, TK_LBRACE);
    b->scope   = scope_push(P, SC_BLOCK);
    NodeList l = {0};
    while (T != TK_RBRACE) {
        if (T == TK_EOF)
            perr_tok(P);
        list_add(&l, parse_statement(P, true));
    }
    b->a = l.head;
    scope_pop(P);
    lex_next(P);
    return b;
}

/**
 * Parse the parenthesized expression after `if`, `while`, `switch` or `with`.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_paren_expr(Parser* P) {
    expect(P, TK_LPAREN);
    Node* e = parse_expression(P);
    if (T != TK_RPAREN)
        perr_tok(P);
    lex_next(P);
    return e;
}

/**
 * Parse a loop body, in which `break` and `continue` are allowed.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_body(Parser* P) {
    P->loop_depth++;
    Node* b = parse_statement(P, false);
    P->loop_depth--;
    return b;
}

/**
 * `if (x) function f(){}` behaves as if wrapped in a block.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_if_branch(Parser* P) {
    if (T == KW(function_) && !P->strict && !P->tok.escaped) {
        u32 pos = P->tok.pos;
        Token t = peek(P);
        if (t.type == TK_MUL)
            perr(P, pos, "Generators can only be declared in a block.");
        Node* b  = node(P, N_BLOCK, pos);
        b->scope = scope_push(P, SC_BLOCK);
        lex_next(P);
        b->a = parse_function_decl(P, 0, pos);
        scope_pop(P);
        return b;
    }
    return parse_statement(P, false);
}

/**
 * Validate the target of a for-in or for-of head that declares nothing.
 * @param P (Parser*)
 * @param l (Node*)
 * @param is_of (bool)
 * @return (void)
 */
static void check_for_target(Parser* P, Node* l, bool is_of) {
    if (l->flags & NF_PAREN && (l->type == N_ARRAY || l->type == N_OBJECT))
        perr(P, l->pos, "Invalid destructuring assignment target");
    if (l->type == N_ARRAY || l->type == N_OBJECT) {
        to_pattern(P, l, false);
        P->cover_err = 0;
        return;
    }
    check_cover(P);
    if (l->type == N_ASSIGN || l->type == N_DEFAULT)
        perr(P, l->pos,
             is_of ? "Invalid left-hand side in for-loop"
                   : "Invalid left-hand side in for-in loop: Must have a single binding.");
    check_simple_target(P, l,
                        is_of ? "Invalid left-hand side in for-loop"
                              : "Invalid left-hand side in for-in loop");
}

typedef struct ForHead {
    u32 pos, init_pos;
    Scope* scope;
    Node* init;
    bool is_decl, is_await, starts_let, starts_async;
} ForHead;

/**
 * Parse what follows the parenthesis of a for statement up to `;`, `in` or `of`.
 * @param P (Parser*)
 * @param h (ForHead*)
 * @return (void)
 */
static void parse_for_init(Parser* P, ForHead* h) {
    h->init_pos = P->tok.pos;
    if (T == TK_SEMI)
        return;
    int uk       = 0;
    VarKind kind = VK_CONST;
    h->is_decl   = true;
    if (T == KW(var_) && !P->tok.escaped)
        kind = VK_VAR;
    else if (is_kw(P, A_let_) && (P->strict || let_is_decl(P, true)))
        kind = VK_LET;
    else if (T != KW(const_) || P->tok.escaped) {
        uk         = using_follows(P, true);
        h->is_decl = uk;
    }
    if (h->is_decl) {
        if (uk == 2) {
            lex_next(P);
            P->fn->has_await = true;
        }
        lex_next(P);
        P->no_in = true;
        h->init  = parse_var_list(P, kind, h->init_pos, true, uk);
        if (uk && T == KW(in_))
            perr(P, P->tok.pos, "Invalid left-hand side in for-in loop");
    } else {
        h->starts_let   = is_kw(P, A_let_);
        h->starts_async = is_ctx(P, A_async);
        P->no_in        = true;
        P->cover_err    = 0;
        h->init         = parse_assign_cover(P);
        if (T == TK_COMMA) {
            check_cover(P);
            NodeList l = {0};
            list_add(&l, h->init);
            while (eat(P, TK_COMMA))
                list_add(&l, parse_assign(P));
            h->init = node_ab(P, N_SEQ, h->init->pos, l.head, NULL);
        }
    }
    P->no_in = false;
}

/**
 * Validate the left side of for-in or for-of: one binding or a valid assignment target.
 * @param P (Parser*)
 * @param h (const ForHead*)
 * @param is_of (bool)
 * @return (void)
 */
static void check_for_each_head(Parser* P, const ForHead* h, bool is_of) {
    Node* init = h->init;
    if (!h->is_decl) {
        if (is_of && h->starts_let)
            perr(P, h->init_pos, "The left-hand side of a for-of loop may not be 'let'.");
        if (is_of && h->starts_async && !h->is_await && init->type == N_IDENT &&
            P->tok.pos > init->pos && init->val == RT_ATOM(async) && !(init->flags & NF_PAREN))
            perr(P, h->init_pos, "The left-hand side of a for-of loop may not be 'async'.");
        check_for_target(P, init, is_of);
        return;
    }
    const char* loop = is_of ? "for-of" : "for-in";
    if (init->a->next)
        perr(P, init->pos, "Invalid left-hand side in %s loop: Must have a single binding.", loop);
    bool legacy = !is_of && !P->strict && init->op == VK_VAR && init->a->a->type == N_IDENT;
    if (init->a->b && !legacy)
        perr(P, init->pos, "%s loop variable declaration may not have an initializer.", loop);
}

/**
 * Parse the rest of a for-in or for-of statement from the keyword on.
 * @param P (Parser*)
 * @param h (const ForHead*)
 * @param is_of (bool)
 * @return (Node*)
 */
static Node* parse_for_each(Parser* P, const ForHead* h, bool is_of) {
    if (h->is_await && !is_of)
        perr_tok(P);
    Node* n = node(P, is_of ? N_FOROF : N_FORIN, h->pos);
    if (h->is_await)
        n->flags |= NF_AWAIT;
    check_for_each_head(P, h, is_of);
    lex_next(P);
    n->a = h->init;
    n->b = is_of ? parse_assign(P) : parse_expression(P);
    if (h->is_decl && h->init->op != VK_VAR)
        each_leaf(P, h->init->a->a, set_decl_end, NULL);
    expect(P, TK_RPAREN);
    n->scope = h->scope;
    n->c     = parse_body(P);
    return n;
}

/**
 * Require an initializer from the declarators that need one in a three-part for statement.
 * @param P (Parser*)
 * @param decl (Node*)
 * @return (void)
 */
static void check_for_declarators(Parser* P, Node* decl) {
    for (Node* d = decl->a; d; d = d->next) {
        if (d->b)
            continue;
        if (d->a->type != N_IDENT)
            perr(P, P->tok.pos, "Missing initializer in destructuring declaration");
        if (decl->op == VK_CONST)
            perr(P, P->tok.pos, "Missing initializer in const declaration");
        if (decl->op != VK_VAR)
            each_leaf(P, d->a, set_decl_end, NULL);
    }
}

/**
 * Parse the rest of a for statement with three parts from the first semicolon on.
 * @param P (Parser*)
 * @param h (const ForHead*)
 * @return (Node*)
 */
static Node* parse_for_loop(Parser* P, const ForHead* h) {
    if (h->is_await)
        perr_tok(P);
    check_cover(P);
    if (h->is_decl)
        check_for_declarators(P, h->init);
    expect(P, TK_SEMI);
    Node* n    = node(P, N_FOR, h->pos);
    n->scope   = h->scope;
    n->a       = h->init;
    Node *test = NULL, *upd = NULL;
    if (T != TK_SEMI)
        test = parse_expression(P);
    expect(P, TK_SEMI);
    if (T != TK_RPAREN)
        upd = parse_expression(P);
    expect(P, TK_RPAREN);
    n->b = parse_body(P);
    n->c = node_ab(P, N_EMPTY, h->pos, test, upd);
    return n;
}

/**
 * Parse every form of `for`, including for-in, for-of and for await.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_for(Parser* P) {
    ForHead h = {.pos = P->tok.pos};
    lex_next(P);
    if (is_kw(P, A_await_)) {
        bool top = !P->fn->outer && P->module && P->fn->scope->kind == SC_MODULE;
        if (!in_async(P) && !top)
            perr_tok(P);
        h.is_await       = true;
        P->fn->has_await = true;
        P->last_await    = P->tok.pos + 1;
        lex_next(P);
    }
    expect(P, TK_LPAREN);
    h.scope = scope_push(P, SC_FOR);
    parse_for_init(P, &h);
    bool is_of = is_ctx(P, A_of);
    bool each  = h.init && (T == KW(in_) || is_of);
    Node* n    = each ? parse_for_each(P, &h, is_of) : parse_for_loop(P, &h);
    scope_pop(P);
    return n;
}

/**
 * Parse a try statement; without catch or finally it is a syntax error.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_try(Parser* P) {
    Node* n = node(P, N_TRY, P->tok.pos);
    lex_next(P);
    if (T != TK_LBRACE)
        perr_tok(P);
    n->a = parse_block(P);
    if (T == KW(catch_)) {
        Node* c = node(P, N_BLOCK, P->tok.pos);
        lex_next(P);
        c->scope = scope_push(P, SC_CATCH);
        if (eat(P, TK_LPAREN)) {
            bool simple            = T == TK_IDENT;
            c->scope->simple_catch = simple;
            c->a                   = parse_binding(P, VK_CATCH);
            if (T != TK_RPAREN)
                perr_tok(P);
            lex_next(P);
        }
        if (T != TK_LBRACE)
            perr_tok(P);
        c->b = parse_block(P);
        scope_pop(P);
        n->b = c;
    }
    if (eat(P, KW(finally_))) {
        if (T != TK_LBRACE)
            perr_tok(P);
        n->c = parse_block(P);
    } else if (!n->b)
        perr(P, P->tok.pos, "Missing catch or finally after try");
    return n;
}

/**
 * Parse a switch statement, whose cases share one lexical scope.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_switch(Parser* P) {
    Node* n = node(P, N_SWITCH, P->tok.pos);
    lex_next(P);
    n->a = parse_paren_expr(P);
    expect(P, TK_LBRACE);
    n->scope = scope_push(P, SC_SWITCH);
    P->switch_depth++;
    NodeList cases = {0};
    bool dflt      = false;
    while (T != TK_RBRACE) {
        Node* c = node(P, N_CASE, P->tok.pos);
        if (eat(P, KW(case_)))
            c->a = parse_expression(P);
        else {
            if (T != KW(default_))
                perr_tok(P);
            if (dflt)
                perr(P, P->tok.pos, "More than one default clause in switch statement");
            dflt = true;
            lex_next(P);
        }
        expect(P, TK_COLON);
        NodeList l = {0};
        while (T != KW(case_) && T != KW(default_) && T != TK_RBRACE) {
            if (T == TK_EOF)
                perr_tok(P);
            list_add(&l, parse_statement(P, true));
        }
        c->b = l.head;
        list_add(&cases, c);
    }
    P->switch_depth--;
    n->b = cases.head;
    scope_pop(P);
    lex_next(P);
    return n;
}

/**
 * Copy a label as UTF-8 into out for an error message, cut to cap bytes.
 * @param P (Parser*)
 * @param v (JSValue)
 * @param out (char*)
 * @param cap (size_t)
 * @return (void)
 */
static void label_text(Parser* P, JSValue v, char* out, size_t cap) {
    Buf b = {0};
    jstr_to_buf(P->rt, as_str(v), &b);
    snprintf(out, cap, STR_FMT, (int)MIN(b.n, cap - 1), b.p ? b.p : "");
    buf_free(&b);
}

/**
 * Return the current token as a label; `arguments` is allowed as one.
 * @param P (Parser*)
 * @return (JSValue)
 */
static JSValue label_name(Parser* P) {
    return P->tok.val == RT_ATOM(arguments) ? P->tok.val : identifier(P, false);
}

/**
 * Parse `break` or `continue` and check that its label or loop exists.
 * @param P (Parser*)
 * @param is_break (bool)
 * @return (Node*)
 */
static Node* parse_jump(Parser* P, bool is_break) {
    u32 pos = P->tok.pos;
    Node* n = node(P, is_break ? N_BREAK : N_CONTINUE, pos);
    lex_next(P);
    if (T == TK_IDENT && !P->tok.nl) {
        JSValue name = label_name(P);
        Label* l     = P->labels;
        while (l && l->name != name)
            l = l->next;
        char t[80];
        label_text(P, name, t, sizeof t);
        if (!l)
            perr(P, P->tok.pos, "Undefined label '%s'", t);
        if (!is_break && !l->loop)
            perr(P, P->tok.pos,
                 "Illegal continue statement: '%s' does not denote an iteration statement", t);
        n->name = name;
        lex_next(P);
    } else {
        if (is_break ? !P->loop_depth && !P->switch_depth : !P->loop_depth)
            perr(P, pos,
                 is_break ? "Illegal break statement"
                          : "Illegal continue statement: no surrounding iteration statement");
    }
    semicolon(P);
    return n;
}

/**
 * Parse a labelled statement; labels stacked on one loop may all be continued.
 * @param P (Parser*)
 * @param list_item (bool)
 * @param outer (const Label*)
 * @return (Node*)
 */
static Node* parse_labelled(Parser* P, bool list_item, const Label* outer) {
    u32 pos      = P->tok.pos;
    JSValue name = label_name(P);
    lex_next(P);
    lex_next(P);
    for (Label* l = P->labels; l; l = l->next)
        if (l->name == name) {
            char t[80];
            label_text(P, name, t, sizeof t);
            perr(P, pos, "Label '%s' has already been declared", t);
        }
    Label* l  = arena_new(&P->arena, Label);
    l->name   = name;
    l->next   = P->labels;
    P->labels = l;
    if (outer)
        l->loop = outer->loop;
    else {
        LexState st = lex_save(P);
        while (T == TK_IDENT) {
            lex_next(P);
            if (T != TK_COLON)
                break;
            lex_next(P);
        }
        l->loop = T == KW(for_) || T == KW(while_) || T == KW(do_);
        lex_restore(P, st);
    }
    Node* n = node(P, N_LABEL, pos);
    n->name = name;
    if (T == KW(function_) && !P->strict && !P->tok.escaped) {
        Token t = peek(P);
        if (t.type == TK_MUL)
            perr(P, P->tok.pos, "Generators can only be declared in a block.");
        if (!list_item)
            perr(P, P->tok.pos,
                 "In sloppy mode code, functions can only be declared at top level, inside a "
                 "block, or as the body of an if statement.");
        u32 fp = P->tok.pos;
        lex_next(P);
        n->obj = parse_function_decl(P, 0, fp);
    } else if (T == TK_IDENT && peek(P).type == TK_COLON) {
        check_depth(P);
        n->obj = parse_labelled(P, list_item, l);
    } else
        n->obj = parse_statement(P, false);
    P->labels = l->next;
    return n;
}

static Node* parse_module_item(Parser* P);

/**
 * Require a statement list around a lexical declaration at pos.
 * @param P (Parser*)
 * @param list_item (bool)
 * @param pos (u32)
 * @return (void)
 */
static void need_list_item(Parser* P, bool list_item, u32 pos) {
    if (!list_item)
        perr(P, pos, "Lexical declaration cannot appear in a single-statement context");
}

/**
 * Parse the declarators after `var`, `let`, `const` or `using` and the end of the statement.
 * @param P (Parser*)
 * @param kind (VarKind)
 * @param pos (u32)
 * @param using_kind (int)
 * @return (Node*)
 */
static Node* parse_var_statement(Parser* P, VarKind kind, u32 pos, int using_kind) {
    lex_next(P);
    Node* n = parse_var_list(P, kind, pos, false, using_kind);
    semicolon(P);
    return n;
}

/**
 * Parse a class declaration and declare its name in the current scope.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_class_decl(Parser* P) {
    u32 pos  = P->tok.pos;
    Node* n  = parse_class(P, true, NULL);
    Node* id = ident_node(P, n->cls->name, pos);
    id->flags |= NF_DECL;
    declare_name(P, id, VK_CLASS);
    scope_find(P->scope, n->cls->name)->decl_end = n->end;
    n->c                                         = id;
    return n;
}

/**
 * Parse a return statement, which only function bodies may contain.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_return(Parser* P) {
    u32 pos = P->tok.pos;
    if (!P->fn || P->fn->scope->kind != SC_FUNC || P->fn->fflags & (FN_STATIC_BLOCK | FN_FIELDS))
        perr(P, pos, "Illegal return statement");
    lex_next(P);
    Node* n = node(P, N_RETURN, pos);
    if (T != TK_SEMI && T != TK_RBRACE && T != TK_EOF && !P->tok.nl)
        n->a = parse_expression(P);
    semicolon(P);
    return n;
}

/**
 * Parse a with statement, whose body sees the object's properties as variables.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_with(Parser* P) {
    u32 pos = P->tok.pos;
    if (P->strict)
        perr(P, pos, "Strict mode code may not include a with statement");
    lex_next(P);
    Node* n  = node(P, N_WITH, pos);
    n->a     = parse_paren_expr(P);
    n->scope = scope_push(P, SC_WITH);
    n->b     = parse_statement(P, false);
    scope_pop(P);
    return n;
}

/**
 * Parse an async function declaration; NULL without consuming if `async` starts something else.
 * @param P (Parser*)
 * @param list_item (bool)
 * @return (Node*)
 */
static Node* parse_async_decl(Parser* P, bool list_item) {
    u32 pos     = P->tok.pos;
    LexState st = lex_save(P);
    lex_next(P);
    if (T != KW(function_) || P->tok.nl || P->tok.escaped) {
        lex_restore(P, st);
        return NULL;
    }
    if (!list_item)
        perr(P, pos, "Async functions can only be declared at the top level or inside a block.");
    lex_next(P);
    return parse_function_decl(P, FN_ASYNC, pos);
}

/**
 * Parse a using declaration, already recognized; await_using also consumes the `await`.
 * @param P (Parser*)
 * @param list_item (bool)
 * @param await_using (bool)
 * @return (Node*)
 */
static Node* parse_using_decl(Parser* P, bool list_item, bool await_using) {
    u32 pos = P->tok.pos;
    need_list_item(P, list_item, pos);
    ScopeKind k = P->scope->kind;
    if (k == SC_SCRIPT || k == SC_SWITCH || k == SC_EVAL)
        perr(P, pos, "Unexpected identifier 'using'");
    if (await_using) {
        lex_next(P);
        P->fn->has_await = true;
        P->last_await    = pos + 1;
    }
    return parse_var_statement(P, VK_CONST, pos, await_using ? 2 : 1);
}

/**
 * Parse a statement that a contextual keyword or label starts; NULL if it is an expression.
 * @param P (Parser*)
 * @param list_item (bool)
 * @return (Node*)
 */
static Node* parse_ident_statement(Parser* P, bool list_item) {
    if (is_ctx(P, A_async)) {
        Node* fn = parse_async_decl(P, list_item);
        if (fn)
            return fn;
    }
    if (is_kw(P, A_let_) && let_is_decl(P, list_item)) {
        need_list_item(P, list_item, P->tok.pos);
        return parse_var_statement(P, VK_LET, P->tok.pos, 0);
    }
    int using_kind = using_follows(P, false);
    if (using_kind)
        return parse_using_decl(P, list_item, using_kind == 2);
    return peek(P).type == TK_COLON ? parse_labelled(P, list_item, NULL) : NULL;
}

/**
 * Parse a statement; declarations are only allowed when list_item is set.
 * @param P (Parser*)
 * @param list_item (bool)
 * @return (Node*)
 */
static Node* parse_statement(Parser* P, bool list_item) {
    check_depth(P);
    u32 pos          = P->tok.pos;
    bool module_item = P->module && P->scope->kind == SC_MODULE && list_item;
    Node* n;
    if (P->tok.escaped && T > TK_KW)
        perr(P, pos, "Keyword must not contain escaped characters");
    switch (T) {
    case TK_LBRACE:
        return parse_block(P);
    case TK_SEMI:
        lex_next(P);
        return node(P, N_EMPTY, pos);
    case KW(var_):
        return parse_var_statement(P, VK_VAR, pos, 0);
    case KW(const_):
        need_list_item(P, list_item, pos);
        return parse_var_statement(P, VK_CONST, pos, 0);
    case KW(function_):
        if (!list_item)
            perr(P, pos,
                 P->strict ? "In strict mode code, functions can only be declared at top level or "
                             "inside a block."
                           : "In sloppy mode code, functions can only be declared at top level, "
                             "inside a block, or as the body of an if statement.");
        lex_next(P);
        return parse_function_decl(P, 0, pos);
    case KW(class_):
        if (!list_item)
            perr_tok(P);
        return parse_class_decl(P);
    case KW(if_):
        lex_next(P);
        n    = node(P, N_IF, pos);
        n->a = parse_paren_expr(P);
        n->b = parse_if_branch(P);
        if (eat(P, KW(else_)))
            n->c = parse_if_branch(P);
        return n;
    case KW(for_):
        return parse_for(P);
    case KW(while_):
        lex_next(P);
        n    = node(P, N_WHILE, pos);
        n->a = parse_paren_expr(P);
        n->b = parse_body(P);
        return n;
    case KW(do_):
        lex_next(P);
        n    = node(P, N_DOWHILE, pos);
        n->b = parse_body(P);
        expect(P, KW(while_));
        n->a = parse_paren_expr(P);
        eat(P, TK_SEMI);
        return n;
    case KW(return_):
        return parse_return(P);
    case KW(break_):
        return parse_jump(P, true);
    case KW(continue_):
        return parse_jump(P, false);
    case KW(throw_):
        lex_next(P);
        if (P->tok.nl)
            perr(P, P->tok.pos, "Illegal newline after throw");
        n = node_ab(P, N_THROW, pos, parse_expression(P), NULL);
        semicolon(P);
        return n;
    case KW(try_):
        return parse_try(P);
    case KW(switch_):
        return parse_switch(P);
    case KW(with_):
        return parse_with(P);
    case KW(debugger_):
        lex_next(P);
        semicolon(P);
        return node(P, N_DEBUGGER, pos);
    case KW(import_): {
        Token t = peek(P);
        if (t.type == TK_LPAREN || t.type == TK_DOT)
            break;
        if (module_item)
            return parse_module_item(P);
        perr(P, pos,
             P->module ? "Unexpected token 'import'"
                       : "Cannot use import statement outside a module");
    }
    case KW(export_):
        if (module_item)
            return parse_module_item(P);
        perr_tok(P);
    case TK_IDENT:
        n = parse_ident_statement(P, list_item);
        if (n)
            return n;
        break;
    default:
        break;
    }
    n = node_ab(P, N_EXPR, pos, parse_expression(P), NULL);
    semicolon(P);
    return n;
}

/**
 * Test whether a string contains no unpaired surrogates.
 * @param s (JSString*)
 * @return (bool)
 */
static bool well_formed(JSString* s) {
    for (u32 i = 0; i < jstr_len(s); i++) {
        u32 c = jstr_at(s, i);
        if ((c & 0xFC00) == 0xD800) {
            if (i + 1 >= jstr_len(s) || (jstr_at(s, i + 1) & 0xFC00) != 0xDC00)
                return false;
            i++;
        } else if ((c & 0xFC00) == 0xDC00)
            return false;
    }
    return true;
}

/**
 * Consume a ModuleExportName; *is_str tells whether it was a string literal.
 * @param P (Parser*)
 * @param is_str (bool*)
 * @return (JSValue)
 */
static JSValue module_name(Parser* P, bool* is_str) {
    if (T == TK_STR) {
        if (!well_formed(as_str(P->tok.val)))
            perr(P, P->tok.pos,
                 "Invalid module export name: contains unpaired surrogate character");
        *is_str   = true;
        JSValue v = vcell(jstr_atomize(P->rt, as_str(P->tok.val)));
        lex_next(P);
        return v;
    }
    *is_str = false;
    return ident_name(P);
}

/**
 * Parse a module specifier with attributes and return its index among the requests.
 * @param P (Parser*)
 * @return (i32)
 */
static i32 module_request(Parser* P) {
    if (T != TK_STR)
        perr_tok(P);
    JSValue spec = P->tok.val, type = JS_UNDEFINED;
    lex_next(P);
    if (T == KW(with_)) {
        lex_next(P);
        expect(P, TK_LBRACE);
        JList seen = {0};
        while (T != TK_RBRACE) {
            u32 kp = P->tok.pos;
            JSValue k;
            if (T == TK_STR) {
                k = vcell(jstr_atomize(P->rt, as_str(P->tok.val)));
                lex_next(P);
            } else
                k = ident_name(P);
            for (u32 i = 0; i < seen.n; i++)
                if (seen.a->v[i] == k)
                    perr(P, kp, "Import attributes has a duplicate key 'type'");
            jlist_push_rt(P->rt, &seen, k);
            expect(P, TK_COLON);
            if (T != TK_STR)
                perr_tok(P);
            if (k == RT_ATOM(type))
                type = P->tok.val;
            else
                perr(P, kp, "Import attribute has an unsupported key");
            lex_next(P);
            if (T != TK_RBRACE)
                expect(P, TK_COMMA);
        }
        lex_next(P);
    }
    i32 i           = 0;
    ModRequest** pp = &P->requests;
    for (; *pp; pp = &(*pp)->next, i++)
        if (jstr_eq(P->rt, as_str((*pp)->spec), as_str(spec)) &&
            ((*pp)->type == type || (type != JS_UNDEFINED && (*pp)->type != JS_UNDEFINED &&
                                     jstr_eq(P->rt, as_str((*pp)->type), as_str(type)))))
            return i;
    *pp         = arena_new(&P->arena, ModRequest);
    (*pp)->spec = spec;
    (*pp)->type = type;
    P->nrequests++;
    return i;
}

/**
 * Append an empty import or export entry for the module record.
 * @param P (Parser*)
 * @param is_export (bool)
 * @return (ModEntry*)
 */
static ModEntry* mod_entry(Parser* P, bool is_export) {
    ModEntry* e     = arena_new(&P->arena, ModEntry);
    e->request      = -1;
    e->pos          = P->tok.pos;
    ModEntry** tail = is_export ? &P->exports_tail : &P->imports_tail;
    if (*tail)
        (*tail)->next = e;
    else
        *(is_export ? &P->exports : &P->imports) = e;
    *tail = e;
    return e;
}

/**
 * Record an export; the same exported name twice is a syntax error.
 * @param P (Parser*)
 * @param export_name (JSValue)
 * @param local (JSValue)
 * @param import_name (JSValue)
 * @param req (i32)
 * @param pos (u32)
 * @return (void)
 */
static void add_export(Parser* P, JSValue export_name, JSValue local, JSValue import_name, i32 req,
                       u32 pos) {
    if (export_name)
        for (ModEntry* e = P->exports; e; e = e->next)
            if (e->export_name == export_name) {
                char t[80];
                label_text(P, export_name, t, sizeof t);
                perr(P, pos, "Duplicate export of '%s'", t);
            }
    ModEntry* e    = mod_entry(P, true);
    e->export_name = export_name;
    e->local_name  = local;
    e->import_name = import_name;
    e->request     = req;
    e->pos         = pos;
}

/**
 * Export an identifier of a declaration under its own name, as an each_leaf callback.
 * @param P (Parser*)
 * @param leaf (Node*)
 * @param ud (void*)
 * @return (void)
 */
static void export_leaf(Parser* P, Node* leaf, void* ud) {
    add_export(P, leaf->val, leaf->val, 0, -1, leaf->pos);
}

/**
 * Declare the local name of the newest import entry as a constant binding.
 * @param P (Parser*)
 * @param local (JSValue)
 * @param pos (u32)
 * @return (void)
 */
static void declare_import(Parser* P, JSValue local, u32 pos) {
    if (local == RT_ATOM(eval) || local == RT_ATOM(arguments))
        perr(P, pos, "Unexpected eval or arguments in strict mode");
    if (scope_find(P->scope, local))
        err_redeclared(P, local, pos);
    Var* v = var_add(P, P->scope, local, VK_IMPORT);
    v->vflags |= VF_CONST;
    i32 i = 0;
    for (ModEntry* e = P->imports; e && e->next; e = e->next)
        i++;
    v->slot = i;
}

/**
 * Parse an import declaration into module entries; it leaves an empty statement.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_import(Parser* P) {
    u32 pos = P->tok.pos;
    lex_next(P);
    if (T == TK_STR) {
        module_request(P);
        semicolon(P);
        return node(P, N_EMPTY, pos);
    }
    ModEntry* first = NULL;
#define IMPORT(l, im, at)                                                                          \
    do {                                                                                           \
        ModEntry* e_ = mod_entry(P, false);                                                        \
        if (!first)                                                                                \
            first = e_;                                                                            \
        e_->local_name  = (l);                                                                     \
        e_->import_name = (im);                                                                    \
        e_->pos         = (at);                                                                    \
        declare_import(P, (l), (at));                                                              \
    } while (0)
    bool more = true;
    if (T == TK_IDENT) {
        u32 at     = P->tok.pos;
        JSValue nm = identifier(P, true);
        lex_next(P);
        IMPORT(nm, RT_ATOM(dflt), at);
        more = eat(P, TK_COMMA);
    }
    if (more) {
        if (eat(P, TK_MUL)) {
            if (!is_ctx(P, A_as))
                perr_tok(P);
            lex_next(P);
            u32 at     = P->tok.pos;
            JSValue nm = identifier(P, true);
            lex_next(P);
            IMPORT(nm, RT_ATOM(v_ns), at);
        } else {
            expect(P, TK_LBRACE);
            while (T != TK_RBRACE) {
                Token t = P->tok;
                bool is_str;
                JSValue im = module_name(P, &is_str), local = im;
                u32 at = t.pos;
                if (is_ctx(P, A_as)) {
                    lex_next(P);
                    at    = P->tok.pos;
                    local = identifier(P, true);
                    lex_next(P);
                } else {
                    if (is_str)
                        perr_tok(P);
                    Token cur = P->tok;
                    P->tok    = t;
                    identifier(P, true);
                    P->tok = cur;
                }
                IMPORT(local, im, at);
                if (T != TK_RBRACE)
                    expect(P, TK_COMMA);
            }
            lex_next(P);
        }
    }
    if (!is_ctx(P, A_from))
        perr_tok(P);
    lex_next(P);
    i32 req = module_request(P);
    for (ModEntry* e = first; e; e = e->next)
        e->request = req;
    semicolon(P);
    return node(P, N_EMPTY, pos);
}

/**
 * Parse `* from` or `* as name from` after `export`.
 * @param P (Parser*)
 * @return (void)
 */
static void parse_export_star(Parser* P) {
    lex_next(P);
    JSValue name = 0;
    u32 at       = P->tok.pos;
    bool is_str;
    if (is_ctx(P, A_as)) {
        lex_next(P);
        at   = P->tok.pos;
        name = module_name(P, &is_str);
    }
    if (!is_ctx(P, A_from))
        perr_tok(P);
    lex_next(P);
    i32 req = module_request(P);
    add_export(P, name, 0, name ? RT_ATOM(v_ns) : RT_ATOM(star), req, at);
    semicolon(P);
}

typedef struct ExportSpec {
    JSValue local, exported;
    Token tok;
    bool is_str;
    struct ExportSpec* next;
} ExportSpec;

/**
 * Parse `{a, b as c}` after `export`; without `from` the names must be valid local ones.
 * @param P (Parser*)
 * @return (void)
 */
static void parse_export_list(Parser* P) {
    lex_next(P);
    ExportSpec *head = NULL, **tail = &head;
    while (T != TK_RBRACE) {
        ExportSpec* s = arena_new(&P->arena, ExportSpec);
        s->tok        = P->tok;
        s->local = s->exported = module_name(P, &s->is_str);
        if (is_ctx(P, A_as)) {
            lex_next(P);
            bool is_str;
            s->exported = module_name(P, &is_str);
        }
        *tail = s;
        tail  = &s->next;
        if (T != TK_RBRACE)
            expect(P, TK_COMMA);
    }
    lex_next(P);
    i32 req = -1;
    if (is_ctx(P, A_from)) {
        lex_next(P);
        req = module_request(P);
    }
    for (ExportSpec* s = head; s; s = s->next) {
        if (req >= 0) {
            add_export(P, s->exported, 0, s->local, req, s->tok.pos);
            continue;
        }
        Token cur = P->tok;
        P->tok    = s->tok;
        if (s->is_str || T != TK_IDENT)
            perr_tok(P);
        identifier(P, false);
        P->tok = cur;
        add_export(P, s->exported, s->local, 0, -1, s->tok.pos);
    }
    semicolon(P);
}

/**
 * Parse a default-exported function from after `function`; at is where the declaration began.
 * @param P (Parser*)
 * @param fflags (u32)
 * @param at (u32)
 * @return (Node*)
 */
static Node* parse_export_function(Parser* P, u32 fflags, u32 at) {
    LexState st = lex_save(P);
    eat(P, TK_MUL);
    bool anon = T == TK_LPAREN;
    lex_restore(P, st);
    if (!anon) {
        Node* n = parse_function_decl(P, fflags, at);
        add_export(P, RT_ATOM(dflt), n->fn->name, 0, -1, at);
        return n;
    }
    Node* n = parse_function(P, fflags, at, false);
    n->type = N_FUNCDECL;
    n->fn->fflags &= ~(u32)FN_EXPR;
    n->fn->name = RT_ATOM(star_default);
    var_add(P, P->scope, RT_ATOM(star_default), VK_FUNC);
    add_function(P, P->scope, n);
    add_export(P, RT_ATOM(dflt), RT_ATOM(star_default), 0, -1, at);
    return n;
}

/**
 * Parse `export default` from `default` on: a function, a class or an expression.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_export_default(Parser* P) {
    if (P->tok.escaped)
        perr(P, P->tok.pos, "Keyword must not contain escaped characters");
    lex_next(P);
    u32 at = P->tok.pos;
    if (is_ctx(P, A_async)) {
        Token t = peek(P);
        if (t.type == KW(function_) && !t.nl) {
            lex_next(P);
            lex_next(P);
            return parse_export_function(P, FN_ASYNC, at);
        }
    }
    if (eat(P, KW(function_)))
        return parse_export_function(P, 0, at);
    if (T == KW(class_)) {
        JSValue name = 0;
        Node* n      = parse_class(P, true, &name);
        JSValue bind = name ? name : RT_ATOM(star_default);
        Node* id     = ident_node(P, bind, at);
        id->flags |= NF_DECL;
        declare_lex(P, P->scope, bind, VK_CLASS, at)->decl_end = n->end;
        n->c                                                   = id;
        add_export(P, RT_ATOM(dflt), bind, 0, -1, at);
        return n;
    }
    Node* e  = parse_assign(P);
    Node* id = ident_node(P, RT_ATOM(star_default), at);
    id->flags |= NF_DECL;
    declare_lex(P, P->scope, RT_ATOM(star_default), VK_LET, at)->decl_end = P->prev_end;
    add_export(P, RT_ATOM(dflt), RT_ATOM(star_default), 0, -1, at);
    semicolon(P);
    return node_ab(P, N_EXPORTDEF, at, id, e);
}

/**
 * Parse an export declaration and return the statement it leaves to run.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_export(Parser* P) {
    u32 pos = P->tok.pos;
    lex_next(P);
    if (T == TK_MUL) {
        parse_export_star(P);
        return node(P, N_EMPTY, pos);
    }
    if (T == TK_LBRACE) {
        parse_export_list(P);
        return node(P, N_EMPTY, pos);
    }
    if (T == KW(default_))
        return parse_export_default(P);
    bool ok = T == KW(var_) || T == KW(const_) || T == KW(class_) || T == KW(function_) ||
              is_kw(P, A_let_) || is_ctx(P, A_async);
    if (!ok)
        perr_tok(P);
    Node* n = parse_statement(P, true);
    if (n->type == N_VAR)
        for (Node* d = n->a; d; d = d->next)
            each_leaf(P, d->a, export_leaf, NULL);
    else if (n->type == N_FUNCDECL)
        add_export(P, n->fn->name, n->fn->name, 0, -1, pos);
    else if (n->type == N_CLASSDECL)
        add_export(P, n->cls->name, n->cls->name, 0, -1, pos);
    else
        perr(P, pos, "Unexpected token 'export'");
    return n;
}

/**
 * Parse an import or export declaration at the top level of a module.
 * @param P (Parser*)
 * @return (Node*)
 */
static Node* parse_module_item(Parser* P) {
    return T == KW(import_) ? parse_import(P) : parse_export(P);
}

/**
 * Set up a parser for the script's source; garbage collection is off until parser_free.
 * @param P (Parser*)
 * @param cx (JSContext*)
 * @param s (Script*)
 * @return (void)
 */
void parser_init(Parser* P, JSContext* cx, Script* s) {
    memset(P, 0, sizeof *P);
    P->cx     = cx;
    P->rt     = cx->rt;
    P->script = s;
    P->src = P->p = s->src;
    P->end        = s->src + s->len;
    P->rt->gc_off++;
}

/**
 * Free the syntax tree and allow garbage collection again.
 * @param P (Parser*)
 * @return (void)
 */
void parser_free(Parser* P) {
    arena_free(&P->arena);
    P->rt->gc_off--;
}

/**
 * Parse a whole script, module or eval source; syntax errors jump to the handler.
 * @param P (Parser*)
 * @param k (CompileKind)
 * @return (Func*)
 */
Func* parse_program(Parser* P, CompileKind k) {
    P->module = k == CK_MODULE;
    P->alone  = k == CK_FUNCTION;
    if (P->module)
        P->strict = true;
    if (P->end - P->p >= 2 && k != CK_FUNCTION && P->p[0] == '#' && P->p[1] == '!')
        while (P->p < P->end && *P->p != '\n' && *P->p != '\r' &&
               !(P->end - P->p >= 3 && (u8)P->p[0] == 0xE2 && (u8)P->p[1] == 0x80 &&
                 ((u8)P->p[2] & 0xFE) == 0xA8))
            P->p++;
    Func* f          = arena_new(&P->arena, Func);
    f->fflags        = P->module ? FN_ASYNC : 0;
    f->strict        = P->strict;
    f->simple_params = true;
    f->no_arguments  = P->eval_no_args;
    P->fn            = f;
    f->scope = f->body_scope = scope_push(P, k == CK_MODULE ? SC_MODULE
                                             : k == CK_EVAL ? SC_EVAL
                                                            : SC_SCRIPT);
    bool start_nl            = true;
    P->tok.nl                = start_nl;
    lex_next(P);
    NodeList l = {0};
    parse_directives(P, &l);
    f->strict = f->scope->strict = P->strict;
    while (T != TK_EOF)
        list_add(&l, parse_statement(P, true));
    f->body    = l.head;
    f->src_end = (u32)(P->end - P->src);
    if (P->module)
        for (ModEntry* e = P->exports; e; e = e->next)
            if (e->request < 0 && !scope_find(f->scope, e->local_name)) {
                char t[80];
                label_text(P, e->local_name, t, sizeof t);
                perr(P, e->pos, "Export '%s' is not defined in module", t);
            }
    f->has_inner = true;
    scope_pop(P);
    return f;
}

/**
 * Parse again a function that was only checked before, using its saved outer scopes.
 * @param P (Parser*)
 * @param c (FnCode*)
 * @return (Func*)
 */
Func* parse_lazy(Parser* P, FnCode* c) {
    P->module          = js_is_cell(c->script->mod);
    P->strict          = c->strict;
    P->outer           = c->outer;
    P->wanted          = c->params_start + 1;
    P->eval_new_target = P->eval_super_prop = P->eval_super_call = true;

    Func* root          = arena_new(&P->arena, Func);
    root->fflags        = FN_ARROW;
    root->simple_params = true;
    P->fn               = root;
    root->scope = root->body_scope = scope_push(P, SC_SCRIPT);
    P->p                           = P->src + c->params_start;
    lex_next(P);
    Func* f;
    if (c->fflags & FN_ARROW) {
        Mark m       = mark(P);
        u32 start    = P->tok.pos;
        Node* params = NULL;
        if (T == TK_LPAREN) {
            lex_next(P);
            NodeList l = {0};
            while (T != TK_RPAREN) {
                if (T == TK_ELLIPSIS) {
                    Node* s = node(P, N_SPREAD, P->tok.pos);
                    lex_next(P);
                    s->a = parse_assign_cover(P);
                    list_add(&l, s);
                } else
                    list_add(&l, parse_assign_cover(P));
                if (T != TK_RPAREN)
                    expect(P, TK_COMMA);
            }
            P->cover_err = 0;
            lex_next(P);
            params = l.head;
        } else {
            params = ident_node(P, P->tok.val, P->tok.pos);
            lex_next(P);
        }
        P->last_await_ident = P->last_yield = P->last_await = 0;
        f         = parse_arrow(P, params, start, start, c->fflags & FN_ASYNC, m)->fn;
        f->fflags = c->fflags;
    } else {
        f       = func_new(P, c->fflags, c->src_start);
        f->name = c->name;
        fn_enter(P, f);
        if (c->fflags & FN_STATIC_BLOCK) {
            f->scope = f->body_scope = scope_push(P, SC_FUNC);
            lex_next(P);
            NodeList body = {0};
            while (T != TK_RBRACE)
                list_add(&body, parse_statement(P, true));
            finish_function(P, f, body.head);
        } else
            parse_function_rest(P, f);
        P->fn    = root;
        P->scope = root->scope;
    }
    scope_close(P, root->scope);
    return f;
}

/**
 * Parse one unary expression at the start of the source for an error text.
 * @param P (Parser*)
 * @return (Node*)
 */
Node* parse_call_expr_for_message(Parser* P) {
    Func* root   = arena_new(&P->arena, Func);
    P->fn        = root;
    root->fflags = FN_ASYNC | FN_GEN | FN_METHOD | FN_DERIVED;
    root->scope = root->body_scope = scope_push(P, SC_FUNC);
    P->eval_new_target = P->eval_super_prop = P->eval_super_call = true;
    lex_next(P);
    return parse_unary(P);
}
