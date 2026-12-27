#include "dev.h"
#include "aria.h"
#include "layout.h"

enum { VAR_DEPTH = 8, VALUES_MAX = 400, VALUE_LONG = 20000 };

typedef struct Forced {
    int node, session;
    u32 want, real;
} Forced;

static VEC(Forced) g_forced;
static bool g_forcing;

static const struct {
    const char* name;
    u32 bit;
} states[] = {{"hover", EL_HOVER},
              {"active", EL_ACTIVE},
              {"focus", EL_FOCUS},
              {"focus-visible", EL_FOCUS_VISIBLE},
              {"focus-within", EL_FOCUS_WITHIN},
              {"visited", EL_VISITED},
              {"target", EL_TARGET}};

/**
 * Set or clear states of an element without taking that for the user's doing.
 * @param e (Element*)
 * @param bits (u32)
 * @param on (bool)
 * @return (void)
 */
static void put_state(Element* e, u32 bits, bool on) {
    g_forcing = true;
    el_set_state(e, bits, on);
    g_forcing = false;
}

/**
 * DomObserver.state_changed: what is forced stays, and what it would be is noted.
 * @param ud (void*)
 * @param e (Element*)
 * @param old (u32)
 * @return (void)
 */
void dev_look_state(void* ud, Element* e, u32 old) {
    UNUSED(ud);
    if (!g_forced.n || g_forcing)
        return;
    const int id = dev_node_id(&e->n);
    for (size_t i = 0; i < g_forced.n; i++) {
        Forced* f         = &g_forced.p[i];
        const u32 changed = (old ^ e->state) & f->want;
        if (f->node != id || !changed)
            continue;
        f->real         = (f->real & ~changed) | (e->state & changed);
        const u32 lacks = f->want & ~e->state;
        if (lacks)
            put_state(e, lacks, true);
        return;
    }
}

/**
 * Let an element be as it would be.
 * @param i (size_t)
 * @return (void)
 */
static void unforce(size_t i) {
    const Forced f = g_forced.p[i];
    Node* n        = dev_node(f.node);
    vec_remove(&g_forced, i);
    if (n)
        put_state((Element*)n, f.want & ~f.real, false);
    if (!g_forced.n)
        vec_free(&g_forced);
}

/**
 * CSS.forcePseudoState.
 * @param c (DevCall*)
 * @return (void)
 */
static void force(DevCall* c) {
    Node* n = dev_node_of(c);
    if (!n || !is_el(n)) {
        if (n)
            dev_fail(c, "Node is not an Element");
        return;
    }
    const int id  = dev_node_id(n);
    const Json* l = json_get(c->p, "forcedPseudoClasses");
    Forced f      = {.node = id, .session = c->s->serial};
    for (const Json* e = l ? l->child : NULL; e; e = e->next)
        for (size_t i = 0; i < ARRAY_LEN(states); i++)
            if (str_eq(e->text, str_c(states[i].name)))
                f.want |= states[i].bit;
    for (size_t i = g_forced.n; i-- > 0;)
        if (g_forced.p[i].node == id)
            unforce(i);
    f.real = ((Element*)n)->state & f.want;
    if (!f.want)
        return;
    vec_push(&g_forced, f);
    put_state((Element*)n, f.want, true);
}

/**
 * A session ends: nothing is forced for it any more.
 * @param s (const DevSession*)
 * @return (void)
 */
void dev_look_leave(const DevSession* s) {
    for (size_t i = g_forced.n; i-- > 0;)
        if (g_forced.p[i].session == s->serial)
            unforce(i);
}

/**
 * Return the element that a call is about, its styles up to date.
 * @param c (DevCall*) fails when there is none
 * @param p (Page**) that shows it
 * @return (Element*) or NULL
 */
static Element* styled(DevCall* c, Page** p) {
    Node* n = dev_node_of(c);
    if (!n)
        return NULL;
    *p = is_el(n) ? dev_laid_out(c->t, n) : NULL;
    if (*p && page_style(*p))
        return (Element*)n;
    dev_fail(c, "Node is not an element that is shown");
    return NULL;
}

typedef struct Vars {
    StyleEngine* se;
    const ComputedStyle* cs;
} Vars;

/**
 * Return where a bracket is closed.
 * @param s (Str) what follows the opening one
 * @return (size_t) s.n: nowhere
 */
static size_t closes(Str s) {
    char quote = 0;
    int depth  = 1;
    for (size_t i = 0; i < s.n; i++) {
        const char c = s.p[i];
        if (c == '\\')
            i++;
        else if (quote)
            quote = c == quote ? 0 : quote;
        else if (c == '"' || c == '\'')
            quote = c;
        else if (c == '(')
            depth++;
        else if (c == ')' && !--depth)
            return i;
    }
    return s.n;
}

/**
 * Append a value with what its variables stand for.
 * @param v (const Vars*)
 * @param s (Str)
 * @param depth (int)
 * @param out (Buf*)
 * @return (void)
 */
static void put_resolved(const Vars* v, Str s, int depth, Buf* out) {
    while (s.n && out->n < VALUE_LONG) {
        const ptrdiff_t at = str_find(s, S("var("));
        if (at < 0 || depth > VAR_DEPTH) {
            buf_puts(out, s);
            return;
        }
        buf_puts(out, str_sub(s, 0, (size_t)at));
        const Str in_         = str_sub(s, (size_t)at + 4, s.n);
        const size_t end      = closes(in_);
        const Str inner       = str_sub(in_, 0, end);
        const ptrdiff_t comma = str_find_ch(inner, ',');
        const Str name        = str_trim(comma < 0 ? inner : str_sub(inner, 0, (size_t)comma));
        Buf b                 = {0};
        if (str_starts(name, S("--")))
            style_serialize(v->se, v->cs, name, NULL, &b);
        if (str_trim(buf_str(&b)).n)
            put_resolved(v, str_trim(buf_str(&b)), depth + 1, out);
        else if (comma >= 0)
            put_resolved(v, str_trim(str_sub(inner, (size_t)comma + 1, inner.n)), depth + 1, out);
        else
            buf_puts(out, S("?"));
        buf_free(&b);
        s = str_sub(in_, MIN(end + 1, in_.n), in_.n);
    }
}

/**
 * CSS.resolveValues: what values mean for an element, their variables filled in.
 * @param c (DevCall*)
 * @return (void)
 */
static void resolve_values(DevCall* c) {
    Page* p;
    Element* e = styled(c, &p);
    if (!e)
        return;
    const Vars v  = {page_style(p), style_of(page_style(p), e)};
    const Json* l = json_get(c->p, "values");
    int n         = 0;
    buf_puts(&c->out, S("{\"results\":["));
    for (const Json* x = l ? l->child : NULL; x && n < VALUES_MAX; x = x->next) {
        Buf b = {0};
        put_resolved(&v, x->text, 0, &b);
        dev_put(&c->out, "%r%s", n++ ? S(",") : S(""), buf_str(&b));
        buf_free(&b);
    }
    buf_puts(&c->out, S("]}"));
}

/**
 * Append a color.
 * @param k (Color)
 * @param out (Buf*)
 * @return (void)
 */
static void put_color(Color k, Buf* out) {
    buf_printf(out, "\"rgba(%d, %d, %d, %.3g)\"", (int)lroundf(k.r * 255), (int)lroundf(k.g * 255),
               (int)lroundf(k.b * 255), (f64)k.a);
}

/**
 * CSS.getBackgroundColors: the ground that the text of an element is on, and besides what the
 * protocol asks for, its own color, the contrast of the two, and whether a picture or a transparent
 * part leaves that unsure.
 * @param c (DevCall*)
 * @return (void)
 */
static void ground_colors(DevCall* c) {
    Page* p;
    Element* e      = styled(c, &p);
    VEC(Color) over = {0};
    bool unsure = false, solid = false;
    if (!e)
        return;
    const ComputedStyle* own = style_of(page_style(p), e);
    const u8 schemes         = own->color_scheme;
    for (Node* n = &e->n; n && !solid; n = flat_parent(n)) {
        const ComputedStyle* cs = is_el(n) ? style_of(page_style(p), (Element*)n) : NULL;
        if (!cs)
            continue;
        for (int i = 0; i < cs->nbg; i++)
            unsure |= cs->bg[i].img.kind != 0;
        unsure |= cs->opacity < 1;
        if (cs->bg_color.a > 0)
            vec_push(&over, cs->bg_color);
        solid = cs->bg_color.a >= 1;
    }
    Color ground = schemes == 2 ? (Color){.07f, .07f, .07f, 1} : (Color){1, 1, 1, 1};
    for (size_t i = over.n; i-- > 0;)
        ground = color_over(ground, over.p[i]);
    vec_free(&over);
    buf_puts(&c->out, S("{\"backgroundColors\":["));
    put_color(ground, &c->out);
    dev_put(&c->out,
            "],'computedFontSize':'%fpx','computedFontWeight':'%d','contrast':%f,'unsure':%b,"
            "'color':",
            (f64)own->font_size, (int)own->font_weight, (f64)color_contrast(own->color, ground),
            unsure);
    put_color(own->color, &c->out);
    buf_putc(&c->out, '}');
}

const DevMethod dev_look_methods[] = {{"CSS.forcePseudoState", force},
                                      {"CSS.resolveValues", resolve_values},
                                      {"CSS.getBackgroundColors", ground_colors},
                                      {0}};
