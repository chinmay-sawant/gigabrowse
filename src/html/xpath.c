#include "xpath.h"
#include "num.h"
#include "xml_int.h"
#include <math.h>

enum { MAX_HEIGHT = 1500, MAX_NESTING = 500 };

typedef enum {
    OP_OR,
    OP_AND,
    OP_EQ,
    OP_NE,
    OP_LT,
    OP_LE,
    OP_GT,
    OP_GE,
    OP_ADD,
    OP_SUB,
    OP_MUL,
    OP_DIV,
    OP_MOD,
    OP_NEG,
    OP_UNION,
    OP_LITERAL,
    OP_NUMBER,
    OP_VARIABLE,
    OP_CALL,
    OP_FILTER,
    OP_PATH
} Op;

typedef enum {
    AX_CHILD,
    AX_DESCENDANT,
    AX_PARENT,
    AX_ANCESTOR,
    AX_FOLLOWING_SIBLING,
    AX_PRECEDING_SIBLING,
    AX_FOLLOWING,
    AX_PRECEDING,
    AX_ATTRIBUTE,
    AX_NAMESPACE,
    AX_SELF,
    AX_DESCENDANT_OR_SELF,
    AX_ANCESTOR_OR_SELF,
    AX_COUNT
} Axis;

typedef enum { NT_NAME, NT_ANY_NAME, NT_NS_ANY, NT_NODE, NT_TEXT, NT_COMMENT, NT_PI } NodeTest;

typedef enum {
    FN_LAST,
    FN_POSITION,
    FN_COUNT,
    FN_ID,
    FN_LOCAL_NAME,
    FN_NAMESPACE_URI,
    FN_NAME,
    FN_STRING,
    FN_CONCAT,
    FN_STARTS_WITH,
    FN_CONTAINS,
    FN_SUBSTRING_BEFORE,
    FN_SUBSTRING_AFTER,
    FN_SUBSTRING,
    FN_STRING_LENGTH,
    FN_NORMALIZE_SPACE,
    FN_TRANSLATE,
    FN_BOOLEAN,
    FN_NOT,
    FN_TRUE,
    FN_FALSE,
    FN_LANG,
    FN_NUMBER,
    FN_SUM,
    FN_FLOOR,
    FN_CEILING,
    FN_ROUND
} Fn;

static const struct {
    const char* name;
    Fn fn;
    int min, max;
    XPathType ret;
    bool node_arg;
} fns[] = {{"last", FN_LAST, 0, 0, XPATH_NUMBER, 0},
           {"position", FN_POSITION, 0, 0, XPATH_NUMBER, 0},
           {"count", FN_COUNT, 1, 1, XPATH_NUMBER, 1},
           {"id", FN_ID, 1, 1, XPATH_NODESET, 0},
           {"local-name", FN_LOCAL_NAME, 0, 1, XPATH_STRING, 1},
           {"namespace-uri", FN_NAMESPACE_URI, 0, 1, XPATH_STRING, 1},
           {"name", FN_NAME, 0, 1, XPATH_STRING, 1},
           {"string", FN_STRING, 0, 1, XPATH_STRING, 0},
           {"concat", FN_CONCAT, 2, 1 << 30, XPATH_STRING, 0},
           {"starts-with", FN_STARTS_WITH, 2, 2, XPATH_BOOLEAN, 0},
           {"contains", FN_CONTAINS, 2, 2, XPATH_BOOLEAN, 0},
           {"substring-before", FN_SUBSTRING_BEFORE, 2, 2, XPATH_STRING, 0},
           {"substring-after", FN_SUBSTRING_AFTER, 2, 2, XPATH_STRING, 0},
           {"substring", FN_SUBSTRING, 2, 3, XPATH_STRING, 0},
           {"string-length", FN_STRING_LENGTH, 0, 1, XPATH_NUMBER, 0},
           {"normalize-space", FN_NORMALIZE_SPACE, 0, 1, XPATH_STRING, 0},
           {"translate", FN_TRANSLATE, 3, 3, XPATH_STRING, 0},
           {"boolean", FN_BOOLEAN, 1, 1, XPATH_BOOLEAN, 0},
           {"not", FN_NOT, 1, 1, XPATH_BOOLEAN, 0},
           {"true", FN_TRUE, 0, 0, XPATH_BOOLEAN, 0},
           {"false", FN_FALSE, 0, 0, XPATH_BOOLEAN, 0},
           {"lang", FN_LANG, 1, 1, XPATH_BOOLEAN, 0},
           {"number", FN_NUMBER, 0, 1, XPATH_NUMBER, 0},
           {"sum", FN_SUM, 1, 1, XPATH_NUMBER, 1},
           {"floor", FN_FLOOR, 1, 1, XPATH_NUMBER, 0},
           {"ceiling", FN_CEILING, 1, 1, XPATH_NUMBER, 0},
           {"round", FN_ROUND, 1, 1, XPATH_NUMBER, 0}};

static const char* const axis_names[AX_COUNT] = {"child",
                                                 "descendant",
                                                 "parent",
                                                 "ancestor",
                                                 "following-sibling",
                                                 "preceding-sibling",
                                                 "following",
                                                 "preceding",
                                                 "attribute",
                                                 "namespace",
                                                 "self",
                                                 "descendant-or-self",
                                                 "ancestor-or-self"};

typedef struct Expr Expr;

typedef struct Step {
    Axis axis;
    NodeTest test;
    Atom ns, local, lower;
    bool prefixed;
    Str target;
    Expr** preds;
    int npreds;
    bool counts;
} Step;

struct Expr {
    Op op;
    XPathType type;
    int height;
    bool positional;
    Expr *a, *b;
    f64 num;
    Str str;
    Fn fn;
    Expr** args;
    int nargs;
    bool absolute;
    Step* steps;
    int nsteps;
};

struct XPathExpr {
    Arena mem;
    Expr* root;
};

typedef struct Parser {
    Arena* mem;
    const char *p, *end;
    XPathNsResolver ns;
    void* ud;
    const char* exc;
    int depth;
} Parser;

typedef VEC(Expr*) ExprList;

/**
 * Record the exception name unless there is one already; always returns NULL.
 * @param p (Parser*)
 * @param exc (const char*)
 * @return (void*)
 */
static void* fail(Parser* p, const char* exc) {
    if (!p->exc)
        p->exc = exc;
    return NULL;
}

#define SYNTAX(p) return fail(p, "SyntaxError")

/**
 * Skip white space.
 * @param p (Parser*)
 * @return (void)
 */
static void ws(Parser* p) {
    while (p->p < p->end && xml_ws(*p->p))
        p->p++;
}

/**
 * Tell whether the input continues with s.
 * @param p (const Parser*)
 * @param s (Str)
 * @return (bool)
 */
static bool at(const Parser* p, Str s) {
    return (size_t)(p->end - p->p) >= s.n && !memcmp(p->p, s.p, s.n);
}

/**
 * Skip white space and then s; false when s is not there.
 * @param p (Parser*)
 * @param s (Str)
 * @return (bool)
 */
static bool eat(Parser* p, Str s) {
    ws(p);
    if (!at(p, s))
        return false;
    p->p += s.n;
    return true;
}

/**
 * NCName at s, without consuming it
 * @param s (const char*)
 * @param end (const char*)
 * @return (Str)
 */
static Str ncname_at(const char* s, const char* end) {
    const char* q = s;
    while (q < end) {
        const char* was = q;
        u32 c           = utf8_next(&q, end);
        if (!(was == s ? xml_name_start(c) : xml_name_char(c))) {
            q = was;
            break;
        }
    }
    return str_n(s, (size_t)(q - s));
}

/**
 * Create a syntax tree node; NULL when the tree gets too high.
 * @param p (Parser*)
 * @param op (Op)
 * @param type (XPathType)
 * @param a (Expr*)
 * @param b (Expr*)
 * @return (Expr*)
 */
static Expr* node(Parser* p, Op op, XPathType type, Expr* a, Expr* b) {
    Expr* e       = arena_new(p->mem, Expr);
    e->op         = op;
    e->type       = type;
    e->a          = a;
    e->b          = b;
    e->height     = 1 + MAX(a ? a->height : 0, b ? b->height : 0);
    e->positional = (a && a->positional) || (b && b->positional);
    if (e->height > MAX_HEIGHT)
        return fail(p, "SyntaxError");
    return e;
}

/**
 * Move a list of expressions into the arena and set *n to its length.
 * @param p (Parser*)
 * @param l (ExprList*)
 * @param n (int*)
 * @return (Expr**)
 */
static Expr** keep(Parser* p, ExprList* l, int* n) {
    Expr** a = arena_array(p->mem, Expr*, l->n + 1);
    if (l->n)
        memcpy(a, l->p, l->n * sizeof *a);
    *n = (int)l->n;
    vec_free(l);
    return a;
}

static Expr* parse_expr(Parser* p, int min);

/**
 * Zero or more [predicates], added to owner's height.
 * @param p (Parser*)
 * @param n (int*)
 * @param height (int*)
 * @return (Expr**)
 */
static Expr** predicates(Parser* p, int* n, int* height) {
    ExprList l = {0};
    while (!p->exc && eat(p, S("["))) {
        Expr* e = parse_expr(p, 0);
        if (e && eat(p, S("]"))) {
            vec_push(&l, e);
            *height = MAX(*height, e->height);
        } else
            fail(p, "SyntaxError");
    }
    return keep(p, &l, n);
}

/**
 * Resolves an optional prefix: "a:b" or "b" with the cursor on it. any is set for "a:*".
 * @param p (Parser*)
 * @param local (Str*)
 * @param ns (Atom*)
 * @param prefixed (bool*)
 * @param any (bool*)
 * @return (bool)
 */
static bool qname(Parser* p, Str* local, Atom* ns, bool* prefixed, bool* any) {
    Str n = ncname_at(p->p, p->end);
    *any = *prefixed = false;
    *ns              = 0;
    if (!n.n)
        return fail(p, "SyntaxError");
    p->p += n.n;
    *local = n;
    if (p->end - p->p < 2 || p->p[0] != ':' || p->p[1] == ':')
        return true;
    Str l = ncname_at(p->p + 1, p->end);
    *any  = p->p[1] == '*';
    if (!l.n && !*any)
        return fail(p, "SyntaxError");
    p->p += 1 + (*any ? 1 : l.n);
    *local    = l;
    *prefixed = true;
    if (!p->ns || !p->ns(p->ud, n, ns))
        return fail(p, "NamespaceError");
    if (*ns && !atom_str(*ns).n)
        *ns = 0;
    return true;
}

/**
 * Read a quoted literal into the arena; false when malformed.
 * @param p (Parser*)
 * @param out (Str*)
 * @return (bool)
 */
static bool literal(Parser* p, Str* out) {
    ws(p);
    if (p->p >= p->end || (*p->p != '"' && *p->p != '\''))
        return fail(p, "SyntaxError");
    const char* e = memchr(p->p + 1, *p->p, (size_t)(p->end - p->p - 1));
    if (!e)
        return fail(p, "SyntaxError");
    *out = arena_str(p->mem, str_n(p->p + 1, (size_t)(e - p->p - 1)));
    p->p = e + 1;
    return true;
}

/**
 * The node type names, when followed by '('.
 * @param p (const Parser*)
 * @param n (Str)
 * @param t (NodeTest*)
 * @return (bool)
 */
static bool node_type(const Parser* p, Str n, NodeTest* t) {
    static const struct {
        const char* name;
        NodeTest t;
    } types[] = {{"node", NT_NODE},
                 {"text", NT_TEXT},
                 {"comment", NT_COMMENT},
                 {"processing-instruction", NT_PI}};

    const char* s = n.p + n.n;
    while (s < p->end && xml_ws(*s))
        s++;
    if (s >= p->end || *s != '(')
        return false;
    for (size_t i = 0; i < ARRAY_LEN(types); i++)
        if (str_eq(n, str_c(types[i].name))) {
            *t = types[i].t;
            return true;
        }
    return false;
}

/**
 * Tell whether a location step can start here.
 * @param p (Parser*)
 * @return (bool)
 */
static bool step_starts(Parser* p) {
    ws(p);
    if (p->p >= p->end)
        return false;
    char c = *p->p;
    return c == '*' || c == '@' || (c == '.' && !(p->p + 1 < p->end && ch_digit(p->p[1]))) ||
           ncname_at(p->p, p->end).n;
}

/**
 * Tell whether a predicate may depend on the context position.
 * @param e (const Expr*)
 * @return (bool)
 */
static bool numeric_or_positional(const Expr* e) {
    return e->type == XPATH_NUMBER || !e->type || e->positional;
}

/**
 * Parse a location step with its predicates and raise *height to theirs.
 * @param p (Parser*)
 * @param s (Step*)
 * @param height (int*)
 * @return (bool)
 */
static bool parse_step(Parser* p, Step* s, int* height) {
    *s = (Step){.axis = AX_CHILD, .test = NT_NODE};
    ws(p);
    if (eat(p, S(".."))) {
        s->axis = AX_PARENT;
        return true;
    }
    if (eat(p, S("."))) {
        s->axis = AX_SELF;
        return true;
    }
    if (eat(p, S("@"))) {
        s->axis = AX_ATTRIBUTE;
        ws(p);
    } else {
        Str n         = ncname_at(p->p, p->end);
        const char* q = n.p + n.n;
        while (q < p->end && xml_ws(*q))
            q++;
        if (n.n && p->end - q >= 2 && q[0] == ':' && q[1] == ':') {
            int a = 0;
            while (a < AX_COUNT && !str_eq(n, str_c(axis_names[a])))
                a++;
            if (a == AX_COUNT)
                return fail(p, "SyntaxError");
            s->axis = (Axis)a;
            p->p    = q + 2;
            ws(p);
        }
    }
    if (at(p, S("*"))) {
        p->p++;
        s->test = NT_ANY_NAME;
    } else {
        Str n = ncname_at(p->p, p->end);
        if (n.n && node_type(p, n, &s->test)) {
            p->p += n.n;
            eat(p, S("("));
            ws(p);
            if (s->test == NT_PI && !at(p, S(")")) && !literal(p, &s->target))
                return false;
            if (!eat(p, S(")")))
                return fail(p, "SyntaxError");
        } else {
            bool any;
            if (!qname(p, &n, &s->ns, &s->prefixed, &any))
                return false;
            s->test = any ? NT_NS_ANY : NT_NAME;
            if (!any) {
                s->local = atom(n);
                s->lower = atom_lower(n);
            }
        }
    }
    s->preds = predicates(p, &s->npreds, height);
    for (int i = 0; i < s->npreds; i++)
        s->counts |= numeric_or_positional(s->preds[i]);
    return !p->exc;
}

/**
 * RelativeLocationPath, after an optional start. double_slash: "//" came before it.
 * @param p (Parser*)
 * @param start (Expr*)
 * @param absolute (bool)
 * @param double_slash (bool)
 * @return (Expr*)
 */
static Expr* parse_path(Parser* p, Expr* start, bool absolute, bool double_slash) {
    VEC(Step) steps = {0};
    int height      = 0;
    for (;;) {
        Step s;
        if (!parse_step(p, &s, &height))
            break;
        if (double_slash) {
            if (s.axis == AX_CHILD && !s.counts)
                s.axis = AX_DESCENDANT;
            else
                vec_push(&steps, (Step){.axis = AX_DESCENDANT_OR_SELF, .test = NT_NODE});
        }
        vec_push(&steps, s);
        if (eat(p, S("//")))
            double_slash = true;
        else if (eat(p, S("/")))
            double_slash = false;
        else
            break;
    }
    Expr* e = p->exc ? NULL : node(p, OP_PATH, XPATH_NODESET, start, NULL);
    if (e) {
        e->absolute = absolute;
        e->height   = MAX(e->height, height + 1);
        if (e->height > MAX_HEIGHT)
            e = fail(p, "SyntaxError");
        else {
            e->nsteps = (int)steps.n;
            e->steps  = arena_array(p->mem, Step, steps.n);
            memcpy(e->steps, steps.p, steps.n * sizeof(Step));
        }
    }
    vec_free(&steps);
    return e;
}

/**
 * Parse a function call and check the number and type of its arguments.
 * @param p (Parser*)
 * @return (Expr*)
 */
static Expr* parse_call(Parser* p) {
    Str name;
    Atom ns;
    bool prefixed, any;
    if (!qname(p, &name, &ns, &prefixed, &any))
        return NULL;
    size_t f = 0;
    while (f < ARRAY_LEN(fns) && !str_eq(name, str_c(fns[f].name)))
        f++;
    if (prefixed || f == ARRAY_LEN(fns))
        SYNTAX(p);
    ExprList l = {0};
    int height = 0;
    eat(p, S("("));
    if (!eat(p, S(")"))) {
        do {
            Expr* a = parse_expr(p, 0);
            if (!a)
                break;
            vec_push(&l, a);
            height = MAX(height, a->height);
        } while (eat(p, S(",")));
        if (!p->exc && !eat(p, S(")")))
            fail(p, "SyntaxError");
    }
    Expr* e = p->exc ? NULL : node(p, OP_CALL, fns[f].ret, NULL, NULL);
    if (e) {
        e->fn         = fns[f].fn;
        e->height     = height + 1;
        e->positional = e->fn == FN_LAST || e->fn == FN_POSITION;
        for (size_t i = 0; i < l.n; i++)
            e->positional |= l.p[i]->positional;
        if (e->height > MAX_HEIGHT || (int)l.n < fns[f].min || l.n > (size_t)fns[f].max ||
            (fns[f].node_arg && l.n && l.p[0]->type != XPATH_NODESET))
            e = fail(p, "SyntaxError");
    }
    int n;
    Expr** args = keep(p, &l, &n);
    if (e) {
        e->args  = args;
        e->nargs = n;
    }
    return e;
}

/**
 * Parse a number literal.
 * @param p (Parser*)
 * @return (Expr*)
 */
static Expr* parse_number(Parser* p) {
    const char* s = p->p;
    size_t used;
    while (p->p < p->end && ch_digit(*p->p))
        p->p++;
    if (p->p < p->end && *p->p == '.')
        p->p++;
    while (p->p < p->end && ch_digit(*p->p))
        p->p++;
    Expr* e = node(p, OP_NUMBER, XPATH_NUMBER, NULL, NULL);
    if (e)
        e->num = num_parse(s, (size_t)(p->p - s), false, &used);
    return e;
}

/**
 * Parse a variable reference; it compiles, but evaluating it fails.
 * @param p (Parser*)
 * @return (Expr*)
 */
static Expr* parse_variable(Parser* p) {
    Str n;
    Atom ns;
    bool prefixed, any;
    p->p++;
    ws(p);
    if (!qname(p, &n, &ns, &prefixed, &any) || any)
        SYNTAX(p);
    return node(p, OP_VARIABLE, 0, NULL, NULL);
}

/**
 * Tell whether a function call starts here: a QName and '(', but no node type.
 * @param p (const Parser*)
 * @return (bool)
 */
static bool calls_function(const Parser* p) {
    Str n         = ncname_at(p->p, p->end);
    const char* q = n.p + n.n;
    NodeTest t;
    if (n.n && q + 1 < p->end && *q == ':' && q[1] != ':') {
        Str l = ncname_at(q + 1, p->end);
        if (l.n)
            q = l.p + l.n;
    }
    while (q < p->end && xml_ws(*q))
        q++;
    return n.n && q < p->end && *q == '(' && !node_type(p, n, &t);
}

/**
 * Parse the predicates behind a primary expression and return it filtered by them.
 * @param p (Parser*)
 * @param e (Expr*)
 * @return (Expr*)
 */
static Expr* parse_filter(Parser* p, Expr* e) {
    int height   = 0, n;
    Expr** preds = predicates(p, &n, &height);
    if (p->exc)
        return NULL;
    if (!n)
        return e;
    if (e->type && e->type != XPATH_NODESET)
        SYNTAX(p);
    Expr* f = node(p, OP_FILTER, XPATH_NODESET, e, NULL);
    if (!f)
        return NULL;
    f->args   = preds;
    f->nargs  = n;
    f->height = MAX(f->height, height + 1);
    if (f->height > MAX_HEIGHT)
        SYNTAX(p);
    return f;
}

/**
 * Parse a PathExpr: a location path, or a primary with predicates and steps.
 * @param p (Parser*)
 * @return (Expr*)
 */
static Expr* parse_path_expr(Parser* p) {
    ws(p);
    if (p->p >= p->end)
        SYNTAX(p);
    if (at(p, S("//"))) {
        p->p += 2;
        return parse_path(p, NULL, true, true);
    }
    if (at(p, S("/"))) {
        p->p++;
        if (step_starts(p))
            return parse_path(p, NULL, true, false);
        Expr* e = node(p, OP_PATH, XPATH_NODESET, NULL, NULL);
        if (e)
            e->absolute = true;
        return e;
    }
    Expr* e = NULL;
    char c  = *p->p;
    if (c == '(') {
        p->p++;
        e = parse_expr(p, 0);
        if (e && !eat(p, S(")")))
            SYNTAX(p);
    } else if (c == '"' || c == '\'') {
        Str s;
        if (literal(p, &s) && (e = node(p, OP_LITERAL, XPATH_STRING, NULL, NULL)))
            e->str = s;
    } else if (ch_digit(c) || (c == '.' && p->p + 1 < p->end && ch_digit(p->p[1]))) {
        e = parse_number(p);
    } else if (c == '$') {
        e = parse_variable(p);
    } else if (calls_function(p)) {
        e = parse_call(p);
    } else {
        return step_starts(p) ? parse_path(p, NULL, false, false) : fail(p, "SyntaxError");
    }
    if (!e)
        return NULL;
    if (!(e = parse_filter(p, e)))
        return NULL;
    bool dbl = eat(p, S("//"));
    if (dbl || eat(p, S("/"))) {
        if (e->type && e->type != XPATH_NODESET)
            SYNTAX(p);
        return parse_path(p, e, false, dbl);
    }
    return e;
}

/**
 * Parse a union with any minus signs in front.
 * @param p (Parser*)
 * @return (Expr*)
 */
static Expr* parse_unary(Parser* p) {
    int minus = 0;
    while (eat(p, S("-")))
        minus++;
    Expr* e = parse_path_expr(p);
    while (e && eat(p, S("|"))) {
        Expr* r = parse_path_expr(p);
        if (!r)
            return NULL;
        if ((e->type && e->type != XPATH_NODESET) || (r->type && r->type != XPATH_NODESET))
            SYNTAX(p);
        e = node(p, OP_UNION, XPATH_NODESET, e, r);
    }
    if (!e || !minus)
        return e;
    e = node(p, OP_NEG, XPATH_NUMBER, e, NULL);
    return !e || minus % 2 ? e : node(p, OP_NEG, XPATH_NUMBER, e, NULL);
}

/**
 * The binary operator at the cursor and its precedence, or 0.
 * @param p (Parser*)
 * @param op (Op*)
 * @param len (size_t*)
 * @return (int)
 */
static int binary_op(Parser* p, Op* op, size_t* len) {
    static const struct {
        const char* s;
        Op op;
        int prec;
    } ops[] = {{"!=", OP_NE, 3},  {"<=", OP_LE, 4}, {">=", OP_GE, 4},   {"=", OP_EQ, 3},
               {"<", OP_LT, 4},   {">", OP_GT, 4},  {"+", OP_ADD, 5},   {"-", OP_SUB, 5},
               {"*", OP_MUL, 6},  {"or", OP_OR, 1}, {"and", OP_AND, 2}, {"div", OP_DIV, 6},
               {"mod", OP_MOD, 6}};

    ws(p);
    Str n = ncname_at(p->p, p->end);
    for (size_t i = 0; i < ARRAY_LEN(ops); i++) {
        Str s = str_c(ops[i].s);
        if (n.n ? !str_eq(n, s) : !at(p, s))
            continue;
        *op  = ops[i].op;
        *len = s.n;
        return ops[i].prec;
    }
    return 0;
}

/**
 * Parse binary operators that bind tighter than min.
 * @param p (Parser*)
 * @param min (int)
 * @return (Expr*)
 */
static Expr* parse_expr(Parser* p, int min) {
    if (++p->depth > MAX_NESTING)
        SYNTAX(p);
    Expr* l = parse_unary(p);
    Op op;
    size_t len;
    int prec;
    while (l && (prec = binary_op(p, &op, &len)) > min) {
        p->p += len;
        Expr* r = parse_expr(p, prec);
        l       = r ? node(p, op, op <= OP_GE ? XPATH_BOOLEAN : XPATH_NUMBER, l, r) : NULL;
    }
    p->depth--;
    return l;
}

/**
 * Compile an expression; NULL on error, with the DOMException name in *exc.
 * @param src (Str)
 * @param ns (XPathNsResolver)
 * @param ud (void*)
 * @param exc (const char**)
 * @return (XPathExpr*)
 */
XPathExpr* xpath_compile(Str src, XPathNsResolver ns, void* ud, const char** exc) {
    XPathExpr* x = xcalloc(1, sizeof *x);
    Parser p     = {.mem = &x->mem, .p = src.p, .end = src.p + src.n, .ns = ns, .ud = ud};
    x->root      = parse_expr(&p, 0);
    ws(&p);
    if (x->root && p.p != p.end)
        fail(&p, "SyntaxError");
    if (exc)
        *exc = p.exc;
    if (p.exc) {
        xpath_free(x);
        return NULL;
    }
    return x;
}

/**
 * Free a compiled expression; NULL is allowed.
 * @param e (XPathExpr*)
 * @return (void)
 */
void xpath_free(XPathExpr* e) {
    if (!e)
        return;
    arena_free(&e->mem);
    free(e);
}

typedef VEC(XPathNode) NodeList;

/**
 * Free the contents of a value and clear it.
 * @param v (XPathValue*)
 * @return (void)
 */
void xpath_value_free(XPathValue* v) {
    buf_free(&v->string);
    vec_free(&v->nodes);
    *v = (XPathValue){0};
}

/**
 * Append the string-value of a node or attribute.
 * @param n (XPathNode)
 * @param out (Buf*)
 * @return (void)
 */
static void node_string(XPathNode n, Buf* out) {
    if (n.attr) {
        buf_puts(out, n.attr->value);
        return;
    }
    if (n.node->type == NODE_TEXT || n.node->type == NODE_CDATA || n.node->type == NODE_COMMENT ||
        n.node->type == NODE_PI) {
        buf_puts(out, buf_str(&((Text*)n.node)->data));
        return;
    }
    for (Node* t = n.node; t; t = node_next(t, n.node))
        if (is_text(t))
            buf_puts(out, buf_str(&((Text*)t)->data));
}

/**
 * Convert a string as number() does; NaN when it is no XPath number.
 * @param s (Str)
 * @return (f64)
 */
static f64 string_number(Str s) {
    while (s.n && xml_ws(s.p[0]))
        s = str_sub(s, 1, s.n);
    while (s.n && xml_ws(s.p[s.n - 1]))
        s.n--;
    bool neg = s.n && s.p[0] == '-';
    if (neg)
        s = str_sub(s, 1, s.n);

    size_t digits = 0, dots = 0, used;
    for (size_t i = 0; i < s.n; i++) {
        if (ch_digit(s.p[i]))
            digits++;
        else if (s.p[i] == '.')
            dots++;
        else
            return NAN;
    }
    if (!digits || dots > 1)
        return NAN;
    f64 v = num_parse(s.p, s.n, false, &used);
    return neg ? -v : v;
}

/**
 * Append a number as string() does, without exponents.
 * @param v (f64)
 * @param out (Buf*)
 * @return (void)
 */
static void number_string(f64 v, Buf* out) {
    char b[NUM_BUF];
    if (v == 0) {
        buf_putc(out, '0');
        return;
    }
    int n   = num_to_str(v, 10, b);
    char* e = memchr(b, 'e', (size_t)n);
    if (!e) {
        buf_put(out, b, (size_t)n);
        return;
    }
    char* p = b;
    if (*p == '-')
        buf_putc(out, *p++);
    int exp = 0;
    for (char* q = e + 2; q < b + n; q++)
        exp = exp * 10 + *q - '0';
    if (e[1] == '-')
        exp = -exp;
    char digits[32];
    int nd = 0;
    for (char* q = p; q < e && nd < 31; q++)
        if (*q != '.')
            digits[nd++] = *q;
    if (exp < 0) {
        buf_puts(out, S("0."));
        for (int i = 1; i < -exp; i++)
            buf_putc(out, '0');
        buf_put(out, digits, (size_t)nd);
    } else
        for (int i = 0; i <= exp || i < nd; i++) {
            if (i == exp + 1)
                buf_putc(out, '.');
            buf_putc(out, i < nd ? digits[i] : '0');
        }
}

/**
 * Append the value converted as string() does.
 * @param v (const XPathValue*)
 * @param out (Buf*)
 * @return (void)
 */
void xpath_to_string(const XPathValue* v, Buf* out) {
    switch (v->type) {
    case XPATH_STRING:
        buf_puts(out, buf_str(&v->string));
        break;
    case XPATH_NUMBER:
        number_string(v->number, out);
        break;
    case XPATH_BOOLEAN:
        buf_puts(out, v->boolean ? S("true") : S("false"));
        break;
    case XPATH_NODESET:
        if (v->nodes.n)
            node_string(v->nodes.p[0], out);
        break;
    }
}

/**
 * Return the string-value of a node as a number; tmp is a scratch buffer.
 * @param n (XPathNode)
 * @param tmp (Buf*)
 * @return (f64)
 */
static f64 node_number(XPathNode n, Buf* tmp) {
    tmp->n = 0;
    node_string(n, tmp);
    return string_number(buf_str(tmp));
}

/**
 * Return the value converted as number() does.
 * @param v (const XPathValue*)
 * @return (f64)
 */
f64 xpath_to_number(const XPathValue* v) {
    if (v->type == XPATH_NUMBER)
        return v->number;
    if (v->type == XPATH_BOOLEAN)
        return v->boolean;
    if (v->type == XPATH_STRING)
        return string_number(buf_str(&v->string));
    if (!v->nodes.n)
        return NAN;
    Buf b = {0};
    f64 r = node_number(v->nodes.p[0], &b);
    buf_free(&b);
    return r;
}

/**
 * Return the value converted as boolean() does.
 * @param v (const XPathValue*)
 * @return (bool)
 */
bool xpath_to_boolean(const XPathValue* v) {
    switch (v->type) {
    case XPATH_NUMBER:
        return v->number != 0 && !isnan(v->number);
    case XPATH_STRING:
        return v->string.n > 0;
    case XPATH_BOOLEAN:
        return v->boolean;
    default:
        return v->nodes.n > 0;
    }
}

typedef struct Eval {
    bool failed;
    Document* doc;
    U64Map order;
} Eval;

typedef struct Ctx {
    XPathNode node;
    size_t pos, size;
} Ctx;

/**
 * Return the 1-based position of a node in document order, indexing its tree on first use.
 * @param ev (Eval*)
 * @param n (const Node*)
 * @return (u32)
 */
static u32 node_order(Eval* ev, const Node* n) {
    u32 o = u64map_get(&ev->order, (uintptr_t)n);
    if (o)
        return o;
    Node* root = node_root((Node*)(uintptr_t)n);
    u32 i      = (u32)ev->order.n;
    for (Node* t = root; t; t = node_next(t, root))
        *u64map_at(&ev->order, (uintptr_t)t) = ++i;
    return u64map_get(&ev->order, (uintptr_t)n);
}

typedef struct Keyed {
    u64 key;
    XPathNode n;
} Keyed;

/**
 * Order keyed nodes for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_key(const void* a, const void* b) {
    u64 x = ((const Keyed*)a)->key, y = ((const Keyed*)b)->key;
    return x < y ? -1 : x > y;
}

/**
 * Negative when a comes first.
 * @param a (XPathNode)
 * @param b (XPathNode)
 * @return (int)
 */
static int compare_nodes(XPathNode a, XPathNode b) {
    if (a.node == b.node)
        return a.attr == b.attr ? 0 : !a.attr ? -1 : !b.attr ? 1 : a.attr < b.attr ? -1 : 1;
    if (!a.node || !b.node)
        return a.node ? 1 : -1;
    return node_compare_position(a.node, b.node) & 4 ? -1 : 1;
}

/**
 * Sort nodes into document order and remove duplicates.
 * @param ev (Eval*)
 * @param l (NodeList*)
 * @return (void)
 */
static void sort_nodes(Eval* ev, NodeList* l) {
    size_t i = 1, w = 0;
    if (l->n < 2)
        return;
    if (l->n <= 32) {
        for (; i < l->n; i++) {
            XPathNode x = l->p[i];
            size_t j    = i;
            for (; j && compare_nodes(x, l->p[j - 1]) < 0; j--)
                l->p[j] = l->p[j - 1];
            l->p[j] = x;
        }
    } else {
        Keyed* k = xreallocarray(NULL, l->n, sizeof *k);
        for (i = 0; i < l->n; i++) {
            XPathNode x = l->p[i];
            k[i].n      = x;
            k[i].key    = !x.node ? 0
                                  : (u64)node_order(ev, x.node) << 32 |
                                     (x.attr ? (u64)(x.attr - ((Element*)x.node)->attrs.p) + 1 : 0);
        }
        qsort(k, l->n, sizeof *k, by_key);
        for (i = 0; i < l->n; i++)
            l->p[i] = k[i].n;
        free(k);
    }
    for (i = 0; i < l->n; i++)
        if (!w || l->p[i].node != l->p[w - 1].node || l->p[i].attr != l->p[w - 1].attr)
            l->p[w++] = l->p[i];
    l->n = w;
}

/**
 * Tell whether a node passes the node test of a step.
 * @param s (const Step*)
 * @param n (XPathNode)
 * @return (bool)
 */
static bool matches(const Step* s, XPathNode n) {
    if (s->test == NT_NODE)
        return n.attr || n.node->type != NODE_DOCTYPE;
    if (s->test == NT_TEXT)
        return !n.attr && is_text(n.node);
    if (s->test == NT_COMMENT)
        return !n.attr && n.node->type == NODE_COMMENT;
    if (s->test == NT_PI)
        return !n.attr && n.node->type == NODE_PI &&
               (!s->target.p || str_eq(((ProcInst*)n.node)->target, s->target));
    if ((n.attr != NULL) != (s->axis == AX_ATTRIBUTE))
        return false;
    if (n.attr) {
        if (s->test == NT_ANY_NAME)
            return true;
        if (n.attr->ns_uri != s->ns)
            return false;
        const Node* o = n.node;
        bool html     = o && ((const Element*)o)->ns == NS_HTML && o->doc->is_html;
        return s->test == NT_NS_ANY || n.attr->local == (html && !s->ns ? s->lower : s->local);
    }
    if (!is_el(n.node))
        return false;
    if (s->test == NT_ANY_NAME)
        return true;
    const Element* e = (const Element*)n.node;
    if (e->ns == NS_HTML && e->n.doc->is_html && !s->prefixed)
        return s->test == NT_NAME && e->tag == s->lower;
    if (s->test == NT_NAME && e->tag != s->local)
        return false;
    Atom uri = e->ns == NS_OTHER  ? e->ns_other
               : e->ns == NS_NONE ? 0
                                  : atom(ns_uri((Namespace)e->ns));
    return uri == s->ns;
}

/**
 * Append a node when it passes the node test.
 * @param s (const Step*)
 * @param out (NodeList*)
 * @param n (Node*)
 * @return (void)
 */
static void take(const Step* s, NodeList* out, Node* n) {
    XPathNode x = {n, NULL};
    if (matches(s, x))
        vec_push(out, x);
}

/**
 * Walk along siblings or ancestors from n up to a node that seen (may be NULL) has.
 * @param s (const Step*)
 * @param n (Node*)
 * @param seen (U64Map*)
 * @param out (NodeList*)
 * @return (void)
 */
static void walk_chain(const Step* s, Node* n, U64Map* seen, NodeList* out) {
    while (n) {
        if (seen) {
            u32* was = u64map_at(seen, (uintptr_t)n);
            if (*was)
                return;
            *was = 1;
        }
        take(s, out, n);
        n = s->axis == AX_FOLLOWING_SIBLING   ? n->next
            : s->axis == AX_PRECEDING_SIBLING ? n->prev
                                              : n->parent;
    }
}

/**
 * Appends the nodes on s->axis from c that pass the node test, nearest first. With seen, the axes
 * made of a chain of nodes stop at the first node an earlier context went through, since everything
 * behind it was taken then.
 * @param s (const Step*)
 * @param c (XPathNode)
 * @param seen (U64Map*)
 * @param out (NodeList*)
 * @return (void)
 */
static void walk_axis(const Step* s, XPathNode c, U64Map* seen, NodeList* out) {
    Node* n = c.node;
    switch (s->axis) {
    case AX_SELF:
        if (matches(s, c))
            vec_push(out, c);
        return;
    case AX_CHILD:
        if (!c.attr)
            for (n = n->first; n; n = n->next)
                take(s, out, n);
        return;
    case AX_DESCENDANT:
    case AX_DESCENDANT_OR_SELF:
        if (s->axis == AX_DESCENDANT_OR_SELF && matches(s, c))
            vec_push(out, c);
        if (!c.attr)
            while ((n = node_next(n, c.node)))
                take(s, out, n);
        return;
    case AX_ATTRIBUTE:
        if (c.attr || !is_el(n))
            return;
        for (size_t i = 0; i < ((Element*)n)->attrs.n; i++) {
            XPathNode a = {n, &((Element*)n)->attrs.p[i]};
            if (a.attr->ns != NS_XMLNS && matches(s, a))
                vec_push(out, a);
        }
        return;
    case AX_PARENT:
        if (!c.attr)
            n = n->parent;
        if (n)
            take(s, out, n);
        return;
    case AX_ANCESTOR_OR_SELF:
    case AX_ANCESTOR:
        if (c.attr && s->axis == AX_ANCESTOR_OR_SELF && matches(s, c))
            vec_push(out, c);
        walk_chain(s, c.attr || s->axis == AX_ANCESTOR_OR_SELF ? n : n->parent, seen, out);
        return;
    case AX_FOLLOWING_SIBLING:
    case AX_PRECEDING_SIBLING:
        if (!c.attr)
            walk_chain(s, s->axis == AX_FOLLOWING_SIBLING ? n->next : n->prev, seen, out);
        return;
    case AX_FOLLOWING:
        for (n = c.attr ? node_next(n, NULL) : node_next_skip(n, NULL); n; n = node_next(n, NULL))
            take(s, out, n);
        return;
    case AX_PRECEDING: {
        Node* up = n->parent;
        while ((n = node_prev(n, NULL))) {
            if (n == up)
                up = n->parent;
            else
                take(s, out, n);
        }
        return;
    }
    case AX_NAMESPACE:
    case AX_COUNT:
        return;
    }
}

/**
 * Tell whether n is root or one of its descendants.
 * @param n (const Node*)
 * @param root (const Node*)
 * @return (bool)
 */
static bool inside(const Node* n, const Node* root) {
    while (n && n != root)
        n = n->parent;
    return n != NULL;
}

/**
 * Leaves out contexts (in document order) whose nodes on the axis another context has too, so that
 * a step over many contexts is not quadratic. Only right when no predicate counts.
 * @param axis (Axis)
 * @param l (NodeList*)
 * @return (void)
 */
static void prune_contexts(Axis axis, NodeList* l) {
    size_t w = 1;
    if (l->n < 2)
        return;
    if (axis == AX_PRECEDING)
        l->p[0] = l->p[l->n - 1];
    else if (axis == AX_FOLLOWING) {
        for (size_t i = 1; i < l->n && !l->p[0].attr && inside(l->p[i].node, l->p[0].node); i++)
            l->p[0] = l->p[i];
    } else if (axis == AX_DESCENDANT || axis == AX_DESCENDANT_OR_SELF) {
        U64Map known    = {0};
        const Node* top = NULL;
        w               = 0;
        for (size_t i = 0; i < l->n; i++) {
            XPathNode x = l->p[i];
            if (!x.attr) {
                const Node* n = x.node;
                while (n && n != top && !u64map_get(&known, (uintptr_t)n))
                    n = n->parent;
                u32 where = !n ? 2 : n == top ? 1 : u64map_get(&known, (uintptr_t)n);
                for (const Node* m = x.node; m != n; m = m->parent)
                    *u64map_at(&known, (uintptr_t)m) = where;
                if (where == 1)
                    continue;
                top = x.node;
            }
            l->p[w++] = x;
        }
        u64map_free(&known);
    } else
        return;
    l->n = w;
}

/**
 * Tell whether an axis counts positions backwards.
 * @param a (Axis)
 * @return (bool)
 */
static bool reverse_axis(Axis a) {
    return a == AX_ANCESTOR || a == AX_ANCESTOR_OR_SELF || a == AX_PRECEDING ||
           a == AX_PRECEDING_SIBLING;
}

static bool eval(Eval* ev, const Expr* e, const Ctx* c, XPathValue* out);

/**
 * Filters l[from..] by the predicates in turn.
 * @param ev (Eval*)
 * @param preds (Expr* const*)
 * @param npreds (int)
 * @param l (NodeList*)
 * @param from (size_t)
 * @return (bool)
 */
static bool apply_predicates(Eval* ev, Expr* const* preds, int npreds, NodeList* l, size_t from) {
    for (int k = 0; k < npreds; k++) {
        const Expr* e = preds[k];
        size_t n = l->n - from, w = from;
        if (e->op == OP_NUMBER) {
            if (e->num >= 1 && e->num <= (f64)n && e->num == floor(e->num))
                l->p[w++] = l->p[from + (size_t)e->num - 1];
            l->n = w;
            continue;
        }
        for (size_t i = 0; i < n; i++) {
            Ctx c        = {l->p[from + i], i + 1, n};
            XPathValue v = {0};
            bool ok      = eval(ev, e, &c, &v);
            if (ok && (v.type == XPATH_NUMBER ? v.number == (f64)(i + 1) : xpath_to_boolean(&v)))
                l->p[w++] = c.node;
            xpath_value_free(&v);
            if (!ok)
                return false;
        }
        l->n = w;
    }
    return true;
}

/**
 * Replace the context nodes in cur by the result of the location steps.
 * @param ev (Eval*)
 * @param e (const Expr*)
 * @param cur (NodeList*)
 * @return (bool)
 */
static bool eval_steps(Eval* ev, const Expr* e, NodeList* cur) {
    bool ok = true;
    for (int i = 0; ok && i < e->nsteps; i++) {
        const Step* s = &e->steps[i];
        NodeList next = {0};
        U64Map seen   = {0};
        size_t tidy   = 1 << 16;
        if (!s->counts)
            prune_contexts(s->axis, cur);
        for (size_t k = 0; ok && k < cur->n; k++) {
            XPathNode c = cur->p[k];
            size_t from = next.n;
            if (c.node)
                walk_axis(s, c, cur->n > 1 && !s->counts ? &seen : NULL, &next);
            else if ((s->axis == AX_SELF || s->axis == AX_ANCESTOR_OR_SELF ||
                      s->axis == AX_DESCENDANT_OR_SELF) &&
                     matches(s, c))
                vec_push(&next, c);
            ok = apply_predicates(ev, s->preds, s->npreds, &next, from);
            if (cur->n > 1 && next.n > tidy) {
                sort_nodes(ev, &next);
                tidy = MAX(tidy, next.n * 2);
            }
        }
        if (cur->n == 1) {
            if (reverse_axis(s->axis))
                for (size_t a = 0, b = next.n; a + 1 < b; a++) {
                    b--;
                    XPathNode t = next.p[a];
                    next.p[a]   = next.p[b];
                    next.p[b]   = t;
                }
        } else if (s->axis != AX_SELF && s->axis != AX_ATTRIBUTE &&
                   (s->counts || (s->axis != AX_DESCENDANT && s->axis != AX_DESCENDANT_OR_SELF))) {
            sort_nodes(ev, &next);
        }
        u64map_free(&seen);
        vec_free(cur);
        *cur = next;
    }
    return ok;
}

/**
 * Evaluate an expression and append or move its string value to out.
 * @param ev (Eval*)
 * @param e (const Expr*)
 * @param c (const Ctx*)
 * @param out (Buf*)
 * @return (bool)
 */
static bool eval_string(Eval* ev, const Expr* e, const Ctx* c, Buf* out) {
    XPathValue v = {0};
    bool ok      = eval(ev, e, c, &v);
    if (ok && v.type == XPATH_STRING) {
        buf_free(out);
        *out     = v.string;
        v.string = (Buf){0};
    } else if (ok)
        xpath_to_string(&v, out);
    xpath_value_free(&v);
    return ok;
}

/**
 * Evaluate an expression and convert it to a number.
 * @param ev (Eval*)
 * @param e (const Expr*)
 * @param c (const Ctx*)
 * @param out (f64*)
 * @return (bool)
 */
static bool eval_number(Eval* ev, const Expr* e, const Ctx* c, f64* out) {
    XPathValue v = {0};
    bool ok      = eval(ev, e, c, &v);
    if (ok)
        *out = xpath_to_number(&v);
    xpath_value_free(&v);
    return ok;
}

/**
 * Evaluate an expression and convert it to a boolean.
 * @param ev (Eval*)
 * @param e (const Expr*)
 * @param c (const Ctx*)
 * @param out (bool*)
 * @return (bool)
 */
static bool eval_boolean(Eval* ev, const Expr* e, const Ctx* c, bool* out) {
    XPathValue v = {0};
    bool ok      = eval(ev, e, c, &v);
    if (ok)
        *out = xpath_to_boolean(&v);
    xpath_value_free(&v);
    return ok;
}

/**
 * Apply a comparison operator to two numbers.
 * @param op (Op)
 * @param a (f64)
 * @param b (f64)
 * @return (bool)
 */
static bool compare_numbers(Op op, f64 a, f64 b) {
    switch (op) {
    case OP_EQ:
        return a == b;
    case OP_NE:
        return a != b;
    case OP_LT:
        return a < b;
    case OP_LE:
        return a <= b;
    case OP_GT:
        return a > b;
    default:
        return a >= b;
    }
}

/**
 * Two node-sets: is there a pair whose string-values compare so? Never quadratic.
 * @param op (Op)
 * @param a (const XPathValue*)
 * @param b (const XPathValue*)
 * @return (bool)
 */
static bool compare_sets(Op op, const XPathValue* a, const XPathValue* b) {
    if (!a->nodes.n || !b->nodes.n)
        return false;
    Buf t  = {0};
    bool r = false;
    if (op == OP_EQ || op == OP_NE) {
        Map seen = {0};
        for (size_t i = 0; i < a->nodes.n; i++) {
            t.n = 0;
            node_string(a->nodes.p[i], &t);
            map_set(&seen, buf_str(&t), &t);
        }
        for (size_t i = 0; !r && i < b->nodes.n; i++) {
            t.n = 0;
            node_string(b->nodes.p[i], &t);
            bool has = map_has(&seen, buf_str(&t));
            r        = op == OP_EQ ? has : !has || seen.n > 1;
        }
        map_free(&seen);
    } else {
        bool less = op == OP_LT || op == OP_LE;
        f64 x = less ? INFINITY : -INFINITY, y = -x;
        bool hx = false, hy = false;
        for (size_t i = 0; i < a->nodes.n; i++) {
            f64 v = node_number(a->nodes.p[i], &t);
            if (!isnan(v)) {
                hx = true;
                x  = less ? fmin(x, v) : fmax(x, v);
            }
        }
        for (size_t i = 0; i < b->nodes.n; i++) {
            f64 v = node_number(b->nodes.p[i], &t);
            if (!isnan(v)) {
                hy = true;
                y  = less ? fmax(y, v) : fmin(y, v);
            }
        }
        r = hx && hy && compare_numbers(op, x, y);
    }
    buf_free(&t);
    return r;
}

/**
 * Compare two values by the rules for their types.
 * @param op (Op)
 * @param a (const XPathValue*)
 * @param b (const XPathValue*)
 * @return (bool)
 */
static bool compare(Op op, const XPathValue* a, const XPathValue* b) {
    bool sa = a->type == XPATH_NODESET, sb = b->type == XPATH_NODESET,
         equality = op == OP_EQ || op == OP_NE;
    if (sa && sb)
        return compare_sets(op, a, b);
    if ((sa || sb) && a->type != XPATH_BOOLEAN && b->type != XPATH_BOOLEAN) {
        const XPathValue *set = sa ? a : b, *other = sa ? b : a;
        bool strings = equality && other->type == XPATH_STRING, r = false;
        f64 n = strings ? 0 : xpath_to_number(other);
        Buf t = {0};
        for (size_t i = 0; !r && i < set->nodes.n; i++) {
            if (strings) {
                t.n = 0;
                node_string(set->nodes.p[i], &t);
                r = str_eq(buf_str(&t), buf_str(&other->string)) == (op == OP_EQ);
            } else {
                f64 v = node_number(set->nodes.p[i], &t);
                r     = sa ? compare_numbers(op, v, n) : compare_numbers(op, n, v);
            }
        }
        buf_free(&t);
        return r;
    }
    if (equality && (a->type == XPATH_BOOLEAN || b->type == XPATH_BOOLEAN))
        return (xpath_to_boolean(a) == xpath_to_boolean(b)) == (op == OP_EQ);
    if (equality && a->type == XPATH_STRING && b->type == XPATH_STRING)
        return str_eq(buf_str(&a->string), buf_str(&b->string)) == (op == OP_EQ);
    f64 x = sa ? xpath_to_boolean(a) : xpath_to_number(a),
        y = sb ? xpath_to_boolean(b) : xpath_to_number(b);
    return compare_numbers(op, x, y);
}

/**
 * Round to an integer with halves towards positive infinity, keeping the sign of zero.
 * @param v (f64)
 * @return (f64)
 */
static f64 round_half_up(f64 v) {
    if (!isfinite(v))
        return v;
    f64 f = floor(v);
    return copysign(v - f >= 0.5 ? f + 1 : f, v);
}

/**
 * Append s with white space trimmed and collapsed to single spaces.
 * @param s (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void normalize_space(Str s, Buf* out) {
    size_t i = 0;
    while (i < s.n) {
        while (i < s.n && xml_ws(s.p[i]))
            i++;
        size_t start = i;
        while (i < s.n && !xml_ws(s.p[i]))
            i++;
        if (i == start)
            break;
        if (out->n)
            buf_putc(out, ' ');
        buf_put(out, s.p + start, i - start);
    }
}

/**
 * Ids are looked up in the tree of the context node, and then, for a node outside of any document,
 * in the document it belongs to.
 * @param ev (const Eval*)
 * @param ctx (XPathNode)
 * @param ids (Str)
 * @param out (NodeList*)
 * @return (void)
 */
static void add_ids(const Eval* ev, XPathNode ctx, Str ids, NodeList* out) {
    Node* root = ctx.node ? node_root(ctx.node) : NULL;
    for (size_t i = 0; i < ids.n;) {
        while (i < ids.n && xml_ws(ids.p[i]))
            i++;
        size_t start = i;
        while (i < ids.n && !xml_ws(ids.p[i]))
            i++;
        Atom id = i > start ? atom_find(str_sub(ids, start, i)) : 0;
        if (!id)
            continue;
        Node* hit = NULL;
        if (root && root->type == NODE_DOCUMENT)
            hit = (Node*)doc_by_id((Document*)root, id);
        else
            for (Node* n = root; n && !hit; n = node_next(n, root))
                if (is_el(n) && ((Element*)n)->id == id)
                    hit = n;
        if (!hit && ev->doc && !(root && root->is_shadow_root))
            hit = (Node*)doc_by_id(ev->doc, id);
        if (hit)
            vec_push(out, (XPathNode){hit, NULL});
    }
}

/**
 * Tell whether the nearest xml:lang is the wanted language or a sublanguage.
 * @param c (XPathNode)
 * @param want (Str)
 * @return (bool)
 */
static bool lang_matches(XPathNode c, Str want) {
    Atom xml = atom(ns_uri(NS_XML));
    for (Node* n = c.node; n; n = n->parent) {
        Attr* a = is_el(n) ? el_attr_ns((Element*)n, xml, A_lang) : NULL;
        if (!a)
            continue;
        return str_ieq(str_sub(a->value, 0, want.n), want) &&
               (a->value.n == want.n || a->value.p[want.n] == '-');
    }
    return false;
}

/**
 * Append the name, local name or namespace URI of a node, as fn says.
 * @param fn (Fn)
 * @param n (XPathNode)
 * @param out (Buf*)
 * @return (void)
 */
static void node_name(Fn fn, XPathNode n, Buf* out) {
    if (n.attr) {
        buf_puts(out, atom_str(fn == FN_NAME         ? n.attr->name
                               : fn == FN_LOCAL_NAME ? n.attr->local
                                                     : n.attr->ns_uri));
        return;
    }
    if (n.node->type == NODE_PI) {
        if (fn != FN_NAMESPACE_URI)
            buf_puts(out, ((ProcInst*)n.node)->target);
        return;
    }
    if (!is_el(n.node))
        return;
    const Element* e = (const Element*)n.node;
    if (fn == FN_NAMESPACE_URI) {
        buf_puts(out, e->ns == NS_OTHER ? atom_str(e->ns_other) : ns_uri((Namespace)e->ns));
        return;
    }
    if (fn == FN_NAME && e->prefix) {
        buf_puts(out, atom_str(e->prefix));
        buf_putc(out, ':');
    }
    buf_puts(out, atom_str(e->tag));
}

/**
 * Characters, not UTF-16 units, as XPath has it.
 * @param s (Str)
 * @return (size_t)
 */
static size_t char_count(Str s) {
    size_t n = 0;
    for (const char *p = s.p, *end = s.p + s.n; p < end; n++)
        utf8_next(&p, end);
    return n;
}

/**
 * Append the characters at 1-based positions from <= i < to.
 * @param s (Str)
 * @param from (f64)
 * @param to (f64)
 * @param out (Buf*)
 * @return (void)
 */
static void substring(Str s, f64 from, f64 to, Buf* out) {
    f64 i = 1;
    for (const char *p = s.p, *end = s.p + s.n; p < end; i++) {
        const char* was = p;
        utf8_next(&p, end);
        if (i >= from && i < to)
            buf_put(out, was, (size_t)(p - was));
    }
}

/**
 * Append s with characters of from replaced by those of to, or dropped.
 * @param s (Str)
 * @param from (Str)
 * @param to (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void translate(Str s, Str from, Str to, Buf* out) {
    U64Map m      = {0};
    const char *t = to.p, *te = to.p + to.n;
    for (const char *f = from.p, *fe = from.p + from.n; f < fe;) {
        u32 *slot = u64map_at(&m, utf8_next(&f, fe)), v = t < te ? utf8_next(&t, te) + 2 : 1;
        if (!*slot)
            *slot = v;
    }
    for (const char *p = s.p, *end = s.p + s.n; p < end;) {
        u32 c = utf8_next(&p, end), v = u64map_get(&m, c);
        if (v != 1)
            buf_put_cp(out, v ? v - 2 : c);
    }
    u64map_free(&m);
}

/**
 * Evaluate a function that takes a node-set, or any value in the case of id().
 * @param ev (Eval*)
 * @param e (const Expr*)
 * @param c (const Ctx*)
 * @param out (XPathValue*)
 * @return (bool)
 */
static bool call_with_nodes(Eval* ev, const Expr* e, const Ctx* c, XPathValue* out) {
    XPathValue v = {0};
    Buf a        = {0};
    if (e->nargs) {
        if (!eval(ev, e->args[0], c, &v)) {
            xpath_value_free(&v);
            return false;
        }
    } else {
        v.type = XPATH_NODESET;
        vec_push(&v.nodes, c->node);
    }
    if (e->fn == FN_COUNT)
        out->number = (f64)v.nodes.n;
    else if (e->fn == FN_SUM)
        for (size_t i = 0; i < v.nodes.n; i++)
            out->number += node_number(v.nodes.p[i], &a);
    else if (e->fn != FN_ID) {
        if (v.nodes.n)
            node_name(e->fn, v.nodes.p[0], &out->string);
    } else {
        NodeList l = {0};
        if (v.type == XPATH_NODESET)
            for (size_t i = 0; i < v.nodes.n; i++) {
                a.n = 0;
                node_string(v.nodes.p[i], &a);
                add_ids(ev, c->node, buf_str(&a), &l);
            }
        else {
            xpath_to_string(&v, &a);
            add_ids(ev, c->node, buf_str(&a), &l);
        }
        sort_nodes(ev, &l);
        vec_reserve(&out->nodes, l.n);
        for (size_t i = 0; i < l.n; i++)
            vec_push(&out->nodes, l.p[i]);
        vec_free(&l);
    }
    xpath_value_free(&v);
    buf_free(&a);
    return true;
}

/**
 * Evaluate a function of one string, by default the string-value of the context node.
 * @param ev (Eval*)
 * @param e (const Expr*)
 * @param c (const Ctx*)
 * @param out (XPathValue*)
 * @return (bool)
 */
static bool call_with_string(Eval* ev, const Expr* e, const Ctx* c, XPathValue* out) {
    Buf a = {0};
    if (e->nargs) {
        if (e->fn == FN_NUMBER)
            return eval_number(ev, e->args[0], c, &out->number);
        if (!eval_string(ev, e->args[0], c, &a)) {
            buf_free(&a);
            return false;
        }
    } else
        node_string(c->node, &a);
    if (e->fn == FN_NUMBER)
        out->number = string_number(buf_str(&a));
    else if (e->fn == FN_STRING_LENGTH)
        out->number = (f64)char_count(buf_str(&a));
    else if (e->fn == FN_NORMALIZE_SPACE)
        normalize_space(buf_str(&a), &out->string);
    else if (e->fn == FN_LANG)
        out->boolean = lang_matches(c->node, buf_str(&a));
    else {
        out->string = a;
        a           = (Buf){0};
    }
    buf_free(&a);
    return true;
}

/**
 * Evaluate a function that looks for t in s.
 * @param fn (int)
 * @param s (Str)
 * @param t (Str)
 * @param out (XPathValue*)
 * @return (void)
 */
static void find_string(int fn, Str s, Str t, XPathValue* out) {
    ptrdiff_t at_ = t.n ? str_find(s, t) : 0;
    if (fn == FN_STARTS_WITH)
        out->boolean = str_starts(s, t);
    else if (fn == FN_CONTAINS)
        out->boolean = at_ >= 0;
    else if (at_ >= 0)
        buf_puts(&out->string, fn == FN_SUBSTRING_BEFORE ? str_sub(s, 0, (size_t)at_)
                                                         : str_sub(s, (size_t)at_ + t.n, s.n));
}

/**
 * Evaluate a core library function; false on failure.
 * @param ev (Eval*)
 * @param e (const Expr*)
 * @param c (const Ctx*)
 * @param out (XPathValue*)
 * @return (bool)
 */
static bool call(Eval* ev, const Expr* e, const Ctx* c, XPathValue* out) {
    Buf a = {0}, b = {0}, d = {0};
    bool ok = true;
    f64 x, y;
    out->type = e->type;
    switch (e->fn) {
    case FN_LAST:
        out->number = (f64)c->size;
        return true;
    case FN_POSITION:
        out->number = (f64)c->pos;
        return true;
    case FN_TRUE:
    case FN_FALSE:
        out->boolean = e->fn == FN_TRUE;
        return true;
    case FN_COUNT:
    case FN_SUM:
    case FN_LOCAL_NAME:
    case FN_NAMESPACE_URI:
    case FN_NAME:
    case FN_ID:
        return call_with_nodes(ev, e, c, out);
    case FN_STRING:
    case FN_NUMBER:
    case FN_STRING_LENGTH:
    case FN_NORMALIZE_SPACE:
    case FN_LANG:
        return call_with_string(ev, e, c, out);
    case FN_CONCAT:
        for (int i = 0; ok && i < e->nargs; i++) {
            a.n = 0;
            if ((ok = eval_string(ev, e->args[i], c, &a)))
                buf_puts(&out->string, buf_str(&a));
        }
        break;
    case FN_STARTS_WITH:
    case FN_CONTAINS:
    case FN_SUBSTRING_BEFORE:
    case FN_SUBSTRING_AFTER:
        if ((ok = eval_string(ev, e->args[0], c, &a) && eval_string(ev, e->args[1], c, &b)))
            find_string(e->fn, buf_str(&a), buf_str(&b), out);
        break;
    case FN_SUBSTRING:
        if (!(ok = eval_string(ev, e->args[0], c, &a) && eval_number(ev, e->args[1], c, &x)))
            break;
        x = round_half_up(x);
        y = INFINITY;
        if (e->nargs > 2) {
            if (!(ok = eval_number(ev, e->args[2], c, &y)))
                break;
            y = x + round_half_up(y);
        }
        substring(buf_str(&a), x, y, &out->string);
        break;
    case FN_TRANSLATE:
        ok = eval_string(ev, e->args[0], c, &a) && eval_string(ev, e->args[1], c, &b) &&
             eval_string(ev, e->args[2], c, &d);
        if (ok)
            translate(buf_str(&a), buf_str(&b), buf_str(&d), &out->string);
        break;
    case FN_BOOLEAN:
    case FN_NOT:
        if ((ok = eval_boolean(ev, e->args[0], c, &out->boolean)) && e->fn == FN_NOT)
            out->boolean = !out->boolean;
        break;
    case FN_FLOOR:
    case FN_CEILING:
    case FN_ROUND:
        if ((ok = eval_number(ev, e->args[0], c, &x)))
            out->number = e->fn == FN_FLOOR     ? floor(x)
                          : e->fn == FN_CEILING ? ceil(x)
                                                : round_half_up(x);
        break;
    }
    buf_free(&a);
    buf_free(&b);
    buf_free(&d);
    return ok;
}

/**
 * Evaluate an expression into *out; false on failure (only variables fail).
 * @param ev (Eval*)
 * @param e (const Expr*)
 * @param c (const Ctx*)
 * @param out (XPathValue*)
 * @return (bool)
 */
static bool eval(Eval* ev, const Expr* e, const Ctx* c, XPathValue* out) {
    *out         = (XPathValue){.type = e->type};
    XPathValue a = {0}, b = {0};
    NodeList l = {0};
    f64 x, y;
    bool ok = false;
    switch (e->op) {
    case OP_LITERAL:
        buf_puts(&out->string, e->str);
        return true;
    case OP_NUMBER:
        out->number = e->num;
        return true;
    case OP_VARIABLE:
        return false;
    case OP_CALL:
        return call(ev, e, c, out);
    case OP_OR:
    case OP_AND:
        if (!eval_boolean(ev, e->a, c, &out->boolean))
            return false;
        return out->boolean == (e->op == OP_OR) || eval_boolean(ev, e->b, c, &out->boolean);
    case OP_EQ:
    case OP_NE:
    case OP_LT:
    case OP_LE:
    case OP_GT:
    case OP_GE:
        if ((ok = eval(ev, e->a, c, &a) && eval(ev, e->b, c, &b)))
            out->boolean = compare(e->op, &a, &b);
        xpath_value_free(&a);
        xpath_value_free(&b);
        return ok;
    case OP_NEG:
        if (!eval_number(ev, e->a, c, &x))
            return false;
        out->number = -x;
        return true;
    case OP_ADD:
    case OP_SUB:
    case OP_MUL:
    case OP_DIV:
    case OP_MOD:
        if (!eval_number(ev, e->a, c, &x) || !eval_number(ev, e->b, c, &y))
            return false;
        out->number = e->op == OP_ADD   ? x + y
                      : e->op == OP_SUB ? x - y
                      : e->op == OP_MUL ? x * y
                      : e->op == OP_DIV ? x / y
                                        : fmod(x, y);
        return true;
    case OP_UNION:
        if ((ok = eval(ev, e->a, c, &a) && eval(ev, e->b, c, &b))) {
            for (size_t i = 0; i < a.nodes.n; i++)
                vec_push(&l, a.nodes.p[i]);
            for (size_t i = 0; i < b.nodes.n; i++)
                vec_push(&l, b.nodes.p[i]);
            sort_nodes(ev, &l);
        }
        break;
    case OP_FILTER:
    case OP_PATH:
        ok = true;
        if (e->a) {
            if ((ok = eval(ev, e->a, c, &a)))
                for (size_t i = 0; i < a.nodes.n; i++)
                    vec_push(&l, a.nodes.p[i]);
        } else if (e->absolute) {
            if (c->node.node)
                vec_push(&l, (XPathNode){node_root(c->node.node), NULL});
        } else
            vec_push(&l, c->node);
        ok = ok && (e->op == OP_PATH ? eval_steps(ev, e, &l)
                                     : apply_predicates(ev, e->args, e->nargs, &l, 0));
        break;
    }
    xpath_value_free(&a);
    xpath_value_free(&b);
    out->nodes.p   = l.p;
    out->nodes.n   = l.n;
    out->nodes.cap = l.cap;
    return ok;
}

/**
 * Evaluate with a context node; false on failure. Free out with xpath_value_free.
 * @param e (const XPathExpr*)
 * @param context (XPathNode)
 * @param out (XPathValue*)
 * @return (bool)
 */
bool xpath_eval(const XPathExpr* e, XPathNode context, XPathValue* out) {
    return xpath_eval_in(e, context, context.node ? context.node->doc : NULL, out);
}

/**
 * Evaluate with a document for id() when the context node is not in one.
 * @param e (const XPathExpr*)
 * @param context (XPathNode)
 * @param doc (Document*)
 * @param out (XPathValue*)
 * @return (bool)
 */
bool xpath_eval_in(const XPathExpr* e, XPathNode context, Document* doc, XPathValue* out) {
    Eval ev = {.doc = doc};
    Ctx c   = {context, 1, 1};
    bool ok = eval(&ev, e->root, &c, out);
    if (!ok)
        xpath_value_free(out);
    u64map_free(&ev.order);
    return ok;
}
