#include "dev.h"
#include <math.h>
#include <stdlib.h>

enum { STEPS_MAX = 300, NODES_MAX = 2000 };

typedef enum { U_ATTR, U_VALUE, U_NODES, U_STYLE } UndoKind;

typedef struct UndoStep {
    u8 kind;
    int session;
    f64 call;
    int node;
    char *name, *text;
    int next;
    VEC(int) there, away;
    int sheet;
    Decls* d;
} UndoStep;

static VEC(UndoStep) g_steps;
static size_t g_done;
static bool g_busy;

/**
 * Let go of a node that a step has kept from being freed.
 * @param id (int)
 * @return (void)
 */
static void unpin(int id) {
    Node* n = dev_node(id);
    if (n)
        n->pins--;
}

/**
 * Forget a step.
 * @param i (size_t)
 * @return (void)
 */
static void step_drop(size_t i) {
    UndoStep s = g_steps.p[i];
    for (size_t k = 0; k < s.away.n; k++)
        unpin(s.away.p[k]);
    for (size_t k = 0; k < s.there.n; k++)
        unpin(s.there.p[k]);
    vec_free(&s.away);
    vec_free(&s.there);
    free(s.name);
    free(s.text);
    vec_remove(&g_steps, i);
    g_done -= i < g_done;
    if (!g_steps.n)
        vec_free(&g_steps);
}

/**
 * Forget what a session has changed.
 * @param s (const DevSession*)
 * @return (void)
 */
void dev_undo_leave(const DevSession* s) {
    for (size_t i = g_steps.n; i-- > 0;)
        if (g_steps.p[i].session == s->serial) {
            if (g_busy)
                g_steps.p[i].session = 0;
            else
                step_drop(i);
        }
}

/**
 * Add a step. Those that were taken back before cannot be done again after that.
 * @param c (const DevCall*)
 * @param kind (UndoKind)
 * @param node (int)
 * @return (UndoStep*) valid until the next one; NULL: nothing is to be noted now
 */
static UndoStep* step_add(const DevCall* c, UndoKind kind, int node) {
    if (g_busy)
        return NULL;
    while (g_steps.n > g_done)
        step_drop(g_steps.n - 1);
    if (g_steps.n >= STEPS_MAX)
        step_drop(0);
    vec_push(&g_steps,
             ((UndoStep){.kind = (u8)kind, .session = c->s->serial, .call = c->id, .node = node}));
    g_done = g_steps.n;
    return &vec_last(&g_steps);
}

/**
 * Note an attribute before it is changed.
 * @param c (const DevCall*)
 * @param e (Element*)
 * @param name (Str)
 * @return (void)
 */
void dev_undo_attribute(const DevCall* c, Element* e, Str name) {
    UndoStep* s   = step_add(c, U_ATTR, dev_node_id(&e->n));
    const Attr* a = el_attr(e, atom_lower(name));
    if (!s)
        return;
    s->name = str_dupz(name);
    s->text = a ? str_dupz(a->value) : NULL;
}

/**
 * Note the text of a node before it is changed.
 * @param c (const DevCall*)
 * @param n (Node*)
 * @return (void)
 */
void dev_undo_value(const DevCall* c, Node* n) {
    UndoStep* s = n->type == NODE_TEXT || n->type == NODE_COMMENT
                      ? step_add(c, U_VALUE, dev_node_id(n))
                      : NULL;
    if (s)
        s->text = str_dupz(buf_str(&((Text*)n)->data));
}

/**
 * Note the declarations of a rule before they are changed.
 * @param c (const DevCall*)
 * @param sheet (int) DevSheet.id
 * @param d (Decls*)
 * @param text (Str)
 * @return (void)
 */
void dev_undo_style(const DevCall* c, int sheet, Decls* d, Str text) {
    UndoStep* s = step_add(c, U_STYLE, 0);
    if (!s)
        return;
    s->sheet = sheet;
    s->d     = d;
    s->text  = str_dupz(text);
}

/**
 * Keep a node from being freed.
 * @param n (Node*)
 * @return (int) its number
 */
static int pinned(Node* n) {
    n->pins++;
    return dev_node_id(n);
}

/**
 * Note a node that is about to be taken away, or to be replaced by others.
 * @param c (const DevCall*)
 * @param n (Node*) in a parent
 * @return (void)
 */
void dev_undo_nodes(const DevCall* c, Node* n) {
    UndoStep* s = n->parent ? step_add(c, U_NODES, dev_node_id(n->parent)) : NULL;
    if (!s)
        return;
    s->next = n->next ? dev_node_id(n->next) : 0;
    vec_push(&s->away, pinned(n));
}

/**
 * After dev_undo_nodes and the change: note what has come in the place of the node.
 * @param c (const DevCall*)
 * @param before (int) the node before it, or 0
 * @return (void)
 */
void dev_undo_came(const DevCall* c, int before) {
    if (g_busy || !g_steps.n || vec_last(&g_steps).call != c->id ||
        vec_last(&g_steps).kind != U_NODES)
        return;
    UndoStep* s = &vec_last(&g_steps);
    Node *up = dev_node(s->node), *end = dev_node(s->next), *from = dev_node(before);
    for (Node* n                                    = from ? from->next
                                                      : up ? up->first
                                                           : NULL;
         n && n != end && s->there.n < NODES_MAX; n = n->next)
        vec_push(&s->there, pinned(n));
}

typedef struct Move {
    Node *up, *n, *next;
    bool in_;
} Move;

/**
 * Put a node into its parent, or take it out.
 * @param w (Web*)
 * @param cx (JSContext*)
 * @param ud (void*) Move
 * @return (void)
 */
static void move_in(Web* w, JSContext* cx, void* ud) {
    const Move* m   = ud;
    JSValue up      = web_wrap_node(w, m->up);
    JSValue argv[2] = {web_wrap_node(w, m->n), m->next ? web_wrap_node(w, m->next) : JS_NULL};
    JSValue f       = js_get(cx, up, m->in_ ? S("insertBefore") : S("removeChild"));
    if (js_is_exception(f) || js_is_exception(js_call(cx, f, up, m->in_ ? 2 : 1, argv)))
        js_take_exception(cx);
}

/**
 * Change the nodes of a step that are in the page for those that are not.
 * @param c (DevCall*)
 * @param s (UndoStep*)
 * @return (void)
 */
static void flip_nodes(DevCall* c, UndoStep* s) {
    Node* up = dev_node(s->node);
    Page* p  = up ? dev_page_with(c->t, up->doc) : NULL;
    if (!p || !page_web(p)) {
        dev_fail(c, "The node is not in the page any more");
        return;
    }
    for (int in_ = 0; in_ < 2; in_++) {
        const size_t count = in_ ? s->away.n : s->there.n;
        for (size_t i = 0; i < count; i++) {
            Node *n = dev_node(in_ ? s->away.p[i] : s->there.p[i]), *next = dev_node(s->next);
            up     = dev_node(s->node);
            Move m = {up, n, next && next->parent == up ? next : NULL, in_};
            if (up && n && (in_ || n->parent == up) && page_web(p))
                DEV_PG(page_call_in(p, page_web(p), move_in, &m));
        }
    }
    int* const p_  = s->there.p;
    const size_t n = s->there.n, cap = s->there.cap;
    s->there.p   = s->away.p;
    s->there.n   = s->away.n;
    s->there.cap = s->away.cap;
    s->away.p    = p_;
    s->away.n    = n;
    s->away.cap  = cap;
}

/**
 * Take a step back, or do it again.
 * @param c (DevCall*)
 * @param s (UndoStep*)
 * @return (void)
 */
static void flip(DevCall* c, UndoStep* s) {
    Node* n   = s->node ? dev_node(s->node) : NULL;
    char* old = NULL;
    if (s->kind == U_NODES) {
        flip_nodes(c, s);
        return;
    }
    if (s->kind == U_STYLE) {
        old = dev_style_swap(c, s->sheet, s->d, str_c(s->text));
    } else if (!n) {
        dev_fail(c, "The node is not in the page any more");
        return;
    } else if (s->kind == U_VALUE) {
        old = str_dupz(buf_str(&((Text*)n)->data));
        dev_set_value(c, n, str_c(s->text));
    } else {
        const Attr* a = el_attr((Element*)n, atom_lower(str_c(s->name)));
        old           = a ? str_dupz(a->value) : NULL;
        if (s->text)
            dev_set_attribute(c, n, str_c(s->name), str_c(s->text));
        else
            dev_drop_attribute(c, n, str_c(s->name));
    }
    free(s->text);
    s->text = old;
}

/**
 * Take back the last change of a tool, or do again the last one that was taken back.
 * @param c (DevCall*)
 * @param back (bool)
 * @return (void)
 */
static void go(DevCall* c, bool back) {
    f64 call = NAN;
    if (g_busy)
        return;
    g_busy = true;
    while (back ? g_done > 0 : g_done < g_steps.n) {
        const size_t i = back ? g_done - 1 : g_done;
        UndoStep* s    = &g_steps.p[i];
        if (s->session != c->s->serial || (!isnan(call) && s->call != call))
            break;
        call   = s->call;
        g_done = back ? i : i + 1;
        flip(c, s);
    }
    g_busy = false;
    for (size_t i = g_steps.n; i-- > 0;)
        if (!g_steps.p[i].session)
            step_drop(i);
    dev_put(&c->out, "{'done':%b}", !isnan(call));
}

/**
 * DOM.undo.
 * @param c (DevCall*)
 * @return (void)
 */
static void undo(DevCall* c) { go(c, true); }

/**
 * DOM.redo.
 * @param c (DevCall*)
 * @return (void)
 */
static void redo(DevCall* c) { go(c, false); }

/**
 * DOM.markUndoableState: each call is a step of its own already.
 * @param c (DevCall*)
 * @return (void)
 */
static void mark(DevCall* c) { UNUSED(c); }

const DevMethod dev_undo_methods[] = {
    {"DOM.undo", undo}, {"DOM.redo", redo}, {"DOM.markUndoableState", mark}, {0}};
