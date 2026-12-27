#include "procedure.h"
#include "needle.h"
#include "xpath.h"

enum { DEEP_MAX = 6, STEPS_MAX = 24, FOUND_MAX = 20000 };

#define FIND_MS 200.

static f64 g_end;

typedef enum {
    OP_ALL,
    OP_BELOW,
    OP_BESIDE,
    OP_IS,
    OP_TEXT,
    OP_UPWARD,
    OP_CSS,
    OP_PATH,
    OP_ATTR,
    OP_LENGTH,
    OP_XPATH,
    OP_HAS,
    OP_NOT,
    OP_ANY
} StepOp;

typedef struct Step {
    StepOp op;
    Selector* sel;
    Needle needle, name;
    XPathExpr* xpath;
    Procedure* sub;
    char* text;
    int n;
} Step;

struct Procedure {
    VEC(Step) steps;
    ProcedureDo act;
    char* with;
};

static const struct {
    Str name;
    StepOp op;
    int n;
} operators[] = {
    {S("has-text"), OP_TEXT, 0},
    {S("contains"), OP_TEXT, 0},
    {S("-abp-contains"), OP_TEXT, 0},
    {S("upward"), OP_UPWARD, 0},
    {S("nth-ancestor"), OP_UPWARD, 0},
    {S("matches-css"), OP_CSS, 0},
    {S("matches-css-before"), OP_CSS, PSEUDO_BEFORE + 1},
    {S("matches-css-after"), OP_CSS, PSEUDO_AFTER + 1},
    {S("matches-path"), OP_PATH, 0},
    {S("matches-attr"), OP_ATTR, 0},
    {S("min-text-length"), OP_LENGTH, 0},
    {S("xpath"), OP_XPATH, 0},
    {S("has"), OP_HAS, 0},
    {S("-abp-has"), OP_HAS, 0},
    {S("if"), OP_HAS, 0},
    {S("not"), OP_NOT, 0},
    {S("if-not"), OP_NOT, 1},
    {S("watch-attr"), OP_ANY, 0},
    {S("watch-attrs"), OP_ANY, 0},
};

static const struct {
    Str name;
    ProcedureDo act;
} actions[] = {{S("style"), DO_STYLE},
               {S("remove"), DO_REMOVE},
               {S("remove-attr"), DO_REMOVE_ATTR},
               {S("remove-class"), DO_REMOVE_CLASS}};

static Procedure* parse(Str s, int deep, bool inside);

/**
 * Find the end of an argument that is an expression between slashes, which may have anything in it.
 * @param s (Str)
 * @param at (size_t) of the opening parenthesis
 * @return (size_t) of the closing one, 0 when it is another argument
 */
static size_t regex_end(Str s, size_t at) {
    if (s.p[at] != '(' || at + 1 >= s.n || s.p[at + 1] != '/')
        return 0;
    for (size_t i = at + 2; i < s.n; i++) {
        if (s.p[i] == '\\')
            i++;
        if (i >= s.n || s.p[i] != '/' || s.p[i - 1] == '\\')
            continue;
        size_t k = i + 1;
        while (k < s.n && ch_alpha(s.p[k]))
            k++;
        if (k < s.n && s.p[k] == ')')
            return k;
    }
    return 0;
}

/**
 * Find the end of what is in parentheses or brackets.
 * @param s (Str)
 * @param at (size_t) of the opening one
 * @return (size_t) of the closing one, s.n when there is none
 */
static size_t closing(Str s, size_t at) {
    int depth           = 0;
    const size_t behind = regex_end(s, at);
    if (behind)
        return behind;
    char quote = 0;
    for (size_t i = at; i < s.n; i++) {
        const char c = s.p[i];
        if (c == '\\')
            i++;
        else if (quote)
            quote = c == quote ? 0 : quote;
        else if ((c == '"' || c == '\'') && depth > 0)
            quote = c;
        else if (c == '(' || c == '[')
            depth++;
        else if ((c == ')' || c == ']') && --depth == 0)
            return i;
    }
    depth = 0;
    for (size_t i = at; i < s.n; i++) {
        depth += (s.p[i] == '(') - (s.p[i] == ')');
        if (s.p[i] == ')' && !depth)
            return i;
    }
    return s.n;
}

/**
 * Read a name and its argument at a colon.
 * @param s (Str)
 * @param at (size_t) of the colon
 * @param name (Str*)
 * @param arg (Str*)
 * @param next (size_t*) behind it
 * @return (bool) false when it is no function
 */
static bool call_at(Str s, size_t at, Str* name, Str* arg, size_t* next) {
    size_t n = at + 1;
    while (n < s.n && (ch_alpha(s.p[n]) || s.p[n] == '-'))
        n++;
    if (n == at + 1 || n >= s.n || s.p[n] != '(')
        return false;
    const size_t end = closing(s, n);
    *name            = str_sub(s, at + 1, n);
    *arg             = str_trim(str_sub(s, n + 1, end));
    *next            = end + 1;
    return end < s.n;
}

/**
 * Find the operator with a name.
 * @param name (Str)
 * @return (int) index in operators, -1 when it is none
 */
static int operator_of(Str name) {
    for (size_t i = 0; i < ARRAY_LEN(operators); i++)
        if (str_eq(operators[i].name, name))
            return (int)i;
    return -1;
}

/**
 * Find the action with a name.
 * @param name (Str)
 * @return (int) index in actions, -1 when it is none
 */
static int action_of(Str name) {
    for (size_t i = 0; i < ARRAY_LEN(actions); i++)
        if (str_eq(actions[i].name, name))
            return (int)i;
    return -1;
}

/**
 * Tell whether a text has an operator that the selector engine does not know.
 * @param s (Str)
 * @param deep (int)
 * @return (bool)
 */
static bool needs_steps(Str s, int deep) {
    Str name, arg;
    size_t next;
    for (size_t i = 0; i < s.n; i++) {
        if (s.p[i] == '\\') {
            i++;
            continue;
        }
        if (s.p[i] != ':' || !call_at(s, i, &name, &arg, &next))
            continue;
        const int op     = operator_of(name);
        const bool plain = str_eq(name, S("has")) || str_eq(name, S("not"));
        if ((op >= 0 && !plain) || action_of(name) >= 0 ||
            (deep < DEEP_MAX && needs_steps(arg, deep + 1)))
            return true;
        i = next - 1;
    }
    return false;
}

/**
 * Add the plain selector between two operators as a step.
 * @param x (Procedure*)
 * @param s (Str) as it is written, with the space in front
 * @param inside (bool) of :has or :not: the first step starts at an element too
 * @return (bool)
 */
static bool plain_add(Procedure* x, Str s, bool inside) {
    const bool first = !x->steps.n && !inside;
    Str t            = str_trim(s);
    if (!t.n) {
        if (first)
            vec_push(&x->steps, (Step){.op = OP_ALL});
        return true;
    }
    Step step    = {0};
    Buf b        = {0};
    const char c = t.p[0];
    if (first) {
        step.op = OP_ALL;
        buf_puts(&b, t);
    } else if (c == '+' || c == '~') {
        step.op = OP_BESIDE;
        buf_printf(&b, ":scope " STR_FMT, STR_ARG(t));
    } else if (c == '>' || s.p[0] == ' ' || (inside && !x->steps.n)) {
        step.op = OP_BELOW;
        buf_printf(&b, ":scope " STR_FMT, STR_ARG(t));
    } else {
        step.op = OP_IS;
        buf_puts(&b, t);
    }
    step.sel = selector_parse(buf_str(&b), false, false);
    buf_free(&b);
    if (step.sel)
        vec_push(&x->steps, step);
    return step.sel != NULL;
}

/**
 * Take the quotes off a text.
 * @param s (Str)
 * @return (Str)
 */
static Str unquoted(Str s) {
    const bool is = s.n > 1 && (s.p[0] == '"' || s.p[0] == '\'') && s.p[s.n - 1] == s.p[0] &&
                    str_find_ch(str_sub(s, 1, s.n - 1), s.p[0]) < 0;
    return is ? str_sub(s, 1, s.n - 1) : s;
}

/**
 * Read a number.
 * @param s (Str)
 * @return (int) -1 when it is none
 */
static int number_of(Str s) {
    int n = 0;
    for (size_t i = 0; i < s.n; i++) {
        if (!ch_digit(s.p[i]) || n > 100000)
            return -1;
        n = n * 10 + (s.p[i] - '0');
    }
    return s.n ? n : -1;
}

/**
 * Make the step of an operator.
 * @param i (int) index in operators
 * @param arg (Str)
 * @param deep (int)
 * @param out (Step*)
 * @return (bool) false when the argument makes no sense
 */
static bool step_make(int i, Str arg, int deep, Step* out) {
    ptrdiff_t cut;
    const char* exc;
    *out = (Step){.op = operators[i].op, .n = operators[i].n};
    switch (out->op) {
    case OP_TEXT:
    case OP_PATH:
        needle_set(&out->needle, unquoted(arg), false);
        return arg.n && !out->needle.dead;
    case OP_UPWARD:
        out->n = number_of(arg);
        if (out->n < 0)
            out->sel = selector_parse(arg, false, false);
        return out->sel || (out->n > 0 && out->n < 256);
    case OP_CSS:
        if ((cut = str_find_ch(arg, ':')) <= 0)
            return false;
        out->text = str_dupz(str_trim(str_sub(arg, 0, (size_t)cut)));
        needle_set(&out->needle, str_trim(str_sub(arg, (size_t)cut + 1, arg.n)), false);
        return !out->needle.dead;
    case OP_ATTR:
        arg = unquoted(arg);
        cut = arg.n && arg.p[0] == '/' ? str_find(arg, S("/=")) + 1 : str_find_ch(arg, '=');
        needle_set(&out->name, unquoted(cut > 0 ? str_sub(arg, 0, (size_t)cut) : arg), false);
        needle_set(&out->needle, cut > 0 ? unquoted(str_sub(arg, (size_t)cut + 1, arg.n)) : S(""),
                   false);
        return arg.n && !out->name.dead && !out->needle.dead;
    case OP_LENGTH:
        out->n = number_of(arg);
        return out->n > 0;
    case OP_XPATH:
        out->xpath = xpath_compile(arg, NULL, NULL, &exc);
        return out->xpath != NULL;
    case OP_HAS:
    case OP_NOT:
        out->sub = deep < DEEP_MAX ? parse(arg, deep + 1, true) : NULL;
        return out->sub && out->sub->steps.n;
    default:
        return true;
    }
}

/**
 * Free what a step holds.
 * @param s (Step*)
 * @return (void)
 */
static void step_free(Step* s) {
    selector_free(s->sel);
    needle_free(&s->needle);
    needle_free(&s->name);
    xpath_free(s->xpath);
    procedure_free(s->sub);
    free(s->text);
}

/**
 * Free a procedure; NULL is allowed.
 * @param x (Procedure*)
 * @return (void)
 */
void procedure_free(Procedure* x) {
    if (!x)
        return;
    for (size_t i = 0; i < x->steps.n; i++)
        step_free(&x->steps.p[i]);
    vec_free(&x->steps);
    free(x->with);
    free(x);
}

/**
 * Put in :not what stands for "none of these" when the argument begins with a selector: it is about
 * the element itself, and in :has about what is in it.
 * @param sub (Procedure*)
 * @return (void)
 */
static void about_itself(Procedure* sub) {
    Step* s = &sub->steps.p[0];
    if (s->op != OP_BELOW)
        return;
    Buf b = {0};
    selector_text(s->sel, &b);
    Str t         = str_trim(buf_str(&b));
    const Str own = S(":scope ");
    Selector* sel =
        str_starts(t, own) ? selector_parse(str_sub(t, own.n, t.n), false, false) : NULL;
    buf_free(&b);
    if (!sel)
        return;
    selector_free(s->sel);
    s->sel = sel;
    s->op  = OP_IS;
}

/**
 * Add an operator, and the selector in front of it.
 * @param x (Procedure*)
 * @param before (Str)
 * @param op (int) index in operators
 * @param arg (Str)
 * @param deep (int)
 * @param inside (bool) as for parse
 * @return (bool)
 */
static bool operator_add(Procedure* x, Str before, int op, Str arg, int deep, bool inside) {
    Step step;
    const bool bare = !x->steps.n && !inside;
    if ((before.n || bare) && !plain_add(x, before, inside))
        return false;
    if (!step_make(op, arg, deep, &step)) {
        step_free(&step);
        return false;
    }
    if (step.op == OP_NOT && !step.n)
        about_itself(step.sub);
    vec_push(&x->steps, step);
    return true;
}

/**
 * Parse a procedure.
 * @param s (Str)
 * @param deep (int)
 * @param inside (bool) it is the argument of another
 * @return (Procedure*) or NULL
 */
static Procedure* parse(Str s, int deep, bool inside) {
    Procedure* x = xcalloc(1, sizeof *x);
    size_t from  = 0;
    bool ok      = true;
    for (size_t i = 0; i < s.n && ok; i++) {
        Str name, arg;
        size_t next;
        if (s.p[i] == '\\') {
            i++;
            continue;
        }
        if (s.p[i] == '[') {
            i = closing(s, i);
            continue;
        }
        if (s.p[i] == ',' && !inside) {
            ok = needs_steps(str_sub(s, i, s.n), 0) == false && !x->steps.n;
            continue;
        }
        if (s.p[i] != ':' || !call_at(s, i, &name, &arg, &next))
            continue;
        const int op = operator_of(name), act = action_of(name);
        const bool plain =
            (str_eq(name, S("has")) || str_eq(name, S("not"))) && !needs_steps(arg, 0);
        if (act >= 0 && !inside) {
            ok      = plain_add(x, str_sub(s, from, i), inside) && next >= s.n;
            x->act  = actions[act].act;
            x->with = str_dupz(unquoted(arg));
            from    = s.n;
            break;
        }
        if (op >= 0 && !plain) {
            ok   = operator_add(x, str_sub(s, from, i), op, arg, deep, inside);
            from = next;
        }
        i = next - 1;
    }
    if (ok && from < s.n)
        ok = plain_add(x, str_sub(s, from, s.n), inside);
    if (!ok || x->steps.n > STEPS_MAX || !x->steps.n) {
        procedure_free(x);
        return NULL;
    }
    return x;
}

/**
 * Compile a procedure.
 * @param text (Str)
 * @return (Procedure*) NULL when there is something in it that we do not know
 */
Procedure* procedure_new(Str text) { return parse(str_trim(text), 0, false); }

/**
 * Tell what is to be done with what is found.
 * @param x (const Procedure*)
 * @param with (Str*) the style, or the name of what goes
 * @return (ProcedureDo)
 */
ProcedureDo procedure_does(const Procedure* x, Str* with) {
    *with = x->with ? str_c(x->with) : S("");
    return x->act;
}

static void run(Procedure* x, Page* p, Found* set);

/**
 * Selector callback: collect an element.
 * @param ud (void*) Found
 * @param e (Element*)
 * @return (void)
 */
static void take(void* ud, Element* e) {
    Found* f = ud;
    if (f->n < FOUND_MAX)
        vec_push(f, e);
}

/**
 * Compare an element's computed value with what a step looks for.
 * @param s (Step*)
 * @param p (Page*)
 * @param e (Element*)
 * @return (bool)
 */
static bool css_fits(Step* s, Page* p, Element* e) {
    StyleEngine* se   = page_style(p);
    ComputedStyle* cs = !se ? NULL : s->n ? style_of_pseudo(se, e, s->n - 1) : style_of(se, e);
    Buf b             = {0};
    bool fits         = cs && style_serialize(se, cs, str_c(s->text), NULL, &b);
    if (fits)
        fits = s->needle.re ? needle_in(&s->needle, buf_str(&b))
                            : str_eq(buf_str(&b), str_c(s->needle.text));
    buf_free(&b);
    return fits;
}

/**
 * Tell whether a name or a value is what a needle of :matches-attr wants: all of it, unless it is
 * an expression.
 * @param n (Needle*)
 * @param s (Str)
 * @return (bool)
 */
static bool whole_fits(Needle* n, Str s) {
    return n->re ? needle_in(n, s) : !n->text[0] || str_eq(str_c(n->text), s);
}

/**
 * Tell whether an element has the attribute a step looks for.
 * @param s (Step*)
 * @param e (const Element*)
 * @return (bool)
 */
static bool attr_fits(Step* s, const Element* e) {
    for (size_t i = 0; i < e->attrs.n; i++)
        if (whole_fits(&s->name, atom_str(e->attrs.p[i].name)) &&
            whole_fits(&s->needle, e->attrs.p[i].value))
            return true;
    return false;
}

/**
 * Tell whether an element stays in the set at a step that only takes some out.
 * @param s (Step*)
 * @param p (Page*)
 * @param e (Element*)
 * @return (bool)
 */
static bool stays(Step* s, Page* p, Element* e) {
    Buf b     = {0};
    bool is   = true;
    Found sub = {0};
    switch (s->op) {
    case OP_IS:
        return selector_matches(s->sel, e, &e->n);
    case OP_CSS:
        return css_fits(s, p, e);
    case OP_ATTR:
        return attr_fits(s, e);
    case OP_TEXT:
    case OP_LENGTH:
        node_text_content(&e->n, &b);
        is = s->op == OP_TEXT ? needle_in(&s->needle, buf_str(&b)) : b.n >= (size_t)s->n;
        buf_free(&b);
        return is;
    case OP_HAS:
    case OP_NOT:
        vec_push(&sub, e);
        run(s->sub, p, &sub);
        is = (sub.n > 0) == (s->op == OP_HAS);
        vec_free(&sub);
        return is;
    default:
        return true;
    }
}

/**
 * Collect what a step finds from one element on.
 * @param s (const Step*)
 * @param e (Element*)
 * @param out (Found*)
 * @return (void)
 */
static void go_on(const Step* s, Element* e, Found* out) {
    if (s->op == OP_BELOW)
        selector_query_all(s->sel, &e->n, take, out);
    else if (s->op == OP_BESIDE) {
        for (Element* x = el_next_sibling(e); x; x = el_next_sibling(x)) {
            if (selector_matches(s->sel, x, &e->n))
                take(out, x);
            selector_query_all(s->sel, &x->n, take, out);
        }
    } else if (s->op == OP_UPWARD) {
        Node* up = e->n.parent;
        for (int k = 1; is_el(up); up = up->parent, k++)
            if (s->sel ? selector_matches(s->sel, (Element*)up, up) : k == s->n) {
                take(out, (Element*)up);
                break;
            }
    } else if (s->op == OP_XPATH) {
        XPathValue v = {0};
        if (xpath_eval(s->xpath, (XPathNode){.node = &e->n}, &v) && v.type == XPATH_NODESET)
            for (size_t i = 0; i < v.nodes.n; i++)
                if (is_el(v.nodes.p[i].node))
                    take(out, (Element*)v.nodes.p[i].node);
        xpath_value_free(&v);
    }
}

/**
 * Order elements by address, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_address(const void* a, const void* b) {
    const uintptr_t x = (uintptr_t)*(Element* const*)a, y = (uintptr_t)*(Element* const*)b;
    return x < y ? -1 : x > y;
}

/**
 * Leave each element in a set once.
 * @param f (Found*)
 * @return (void)
 */
static void once_each(Found* f) {
    size_t n = 0;
    if (f->n > 1)
        qsort(f->p, f->n, sizeof *f->p, by_address);
    for (size_t i = 0; i < f->n; i++)
        if (!n || f->p[n - 1] != f->p[i])
            f->p[n++] = f->p[i];
    f->n = n;
}

/**
 * Tell whether the address of a page is one a step is about.
 * @param s (Step*)
 * @param p (Page*)
 * @return (bool)
 */
static bool path_fits(Step* s, Page* p) {
    const Url* u = page_url(p);
    Buf b        = {0};
    buf_puts(&b, u->path);
    if (u->query.n)
        buf_printf(&b, "?" STR_FMT, STR_ARG(u->query));
    const bool is = needle_in(&s->needle, buf_str(&b));
    buf_free(&b);
    return is;
}

/**
 * Take a set of elements through all steps.
 * @param x (Procedure*)
 * @param p (Page*)
 * @param set (Found*) to begin with; becomes what is found
 * @return (void)
 */
static void run(Procedure* x, Page* p, Found* set) {
    for (size_t i = 0; i < x->steps.n; i++) {
        Step* s    = &x->steps.p[i];
        Found next = {0};
        if (s->op == OP_ALL) {
            Element* root = doc_element(page_document(p));
            if (s->sel)
                selector_query_all(s->sel, &page_document(p)->n, take, &next);
            else if (root)
                take(&next, root);
        } else if (s->op == OP_PATH) {
            if (!path_fits(s, p))
                set->n = 0;
            continue;
        } else if (s->op == OP_BELOW || s->op == OP_BESIDE || s->op == OP_UPWARD ||
                   s->op == OP_XPATH) {
            for (size_t k = 0; k < set->n && now_ms() < g_end; k++)
                go_on(s, set->p[k], &next);
            once_each(&next);
        } else {
            for (size_t k = 0; k < set->n && now_ms() < g_end; k++)
                if (stays(s, p, set->p[k]))
                    vec_push(&next, set->p[k]);
        }
        vec_free(set);
        *set = next;
        if (!set->n)
            return;
    }
}

/**
 * Find the elements a procedure is about.
 * @param x (Procedure*)
 * @param p (Page*)
 * @param out (Found*) empty
 * @return (bool) false when it took too long, and out is not complete
 */
bool procedure_find(Procedure* x, Page* p, Found* out) {
    g_end = now_ms() + FIND_MS;
    run(x, p, out);
    return now_ms() < g_end;
}
