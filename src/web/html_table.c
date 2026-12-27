#include "internal.h"

/**
 * Return the first child of p with this tag, or NULL.
 * @param p (Node*)
 * @param tag (Atom)
 * @return (Element*)
 */
static Element* child_of(Node* p, Atom tag) {
    for (Node* n = p->first; n; n = n->next)
        if (el_is(n, tag))
            return (Element*)n;
    return NULL;
}

/**
 * Tell whether n is a <thead>, <tbody> or <tfoot>.
 * @param n (const Node*)
 * @return (bool)
 */
static bool is_section(const Node* n) {
    return el_is(n, T_thead) || el_is(n, T_tbody) || el_is(n, T_tfoot);
}

/**
 * Make an element, insert it into parent before `before` (NULL: at the end) and return it.
 * @param w (WCall*)
 * @param parent (Node*)
 * @param tag (Atom)
 * @param before (Node*)
 * @return (JSValue)
 */
static JSValue fresh(WCall* w, Node* parent, Atom tag, Node* before) {
    Element* e = el_new(parent->doc, NS_HTML, tag);
    JSValue v  = web_wrap_node(w->w, &e->n);
    web_insert_node(w->w, parent, &e->n, before);
    return v;
}

/**
 * Remove e from its parent; NULL is ignored.
 * @param e (Element*)
 * @return (void)
 */
static void drop(Element* e) {
    if (e)
        node_remove(&e->n);
}

/**
 * Return the node a new <thead> goes before: the first element past caption and colgroups.
 * @param t (Node*)
 * @return (Node*)
 */
static Node* head_spot(Node* t) {
    Node* n = t->first;
    while (n && (!is_el(n) || el_is(n, T_caption) || el_is(n, T_colgroup)))
        n = n->next;
    return n;
}

WEB_GET(HTMLTableElement, caption) { return web_wrap_node(w->w, (Node*)child_of(NODE, T_caption)); }

WEB_SET(HTMLTableElement, caption) {
    Node* n = w->a[0].p;
    if (n && n->parent == NODE && child_of(NODE, T_caption) == (Element*)n)
        return JS_UNDEFINED;
    drop(child_of(NODE, T_caption));
    if (n && !web_insert(w, NODE, n, NODE->first))
        return JS_EXCEPTION;
    return JS_UNDEFINED;
}

WEB_OP(HTMLTableElement, createCaption) {
    Element* c = child_of(NODE, T_caption);
    return c ? web_wrap_node(w->w, &c->n) : fresh(w, NODE, T_caption, NODE->first);
}

WEB_OP(HTMLTableElement, deleteCaption) {
    drop(child_of(NODE, T_caption));
    return JS_UNDEFINED;
}

/**
 * Setter of tHead and tFoot: replace the section, which must have this tag.
 * @param w (WCall*)
 * @param tag (Atom)
 * @return (JSValue)
 */
static JSValue set_section(WCall* w, Atom tag) {
    Node* n = w->a[0].p;
    if (n && !el_is(n, tag))
        return web_fail(w, "HierarchyRequestError", "Not a %s element.",
                        tag == T_thead ? "thead" : "tfoot");
    Element* old = child_of(NODE, tag);
    if (n && old == (Element*)n)
        return JS_UNDEFINED;
    if (n && node_contains(n, NODE))
        return web_fail(w, "HierarchyRequestError", "The new child element contains the parent.");
    drop(old);
    if (n && !web_insert(w, NODE, n, tag == T_thead ? head_spot(NODE) : NULL))
        return JS_EXCEPTION;
    return JS_UNDEFINED;
}

WEB_GET(HTMLTableElement, tHead) { return web_wrap_node(w->w, (Node*)child_of(NODE, T_thead)); }

WEB_SET(HTMLTableElement, tHead) { return set_section(w, T_thead); }

WEB_OP(HTMLTableElement, createTHead) {
    Element* c = child_of(NODE, T_thead);
    return c ? web_wrap_node(w->w, &c->n) : fresh(w, NODE, T_thead, head_spot(NODE));
}

WEB_OP(HTMLTableElement, deleteTHead) {
    drop(child_of(NODE, T_thead));
    return JS_UNDEFINED;
}

WEB_GET(HTMLTableElement, tFoot) { return web_wrap_node(w->w, (Node*)child_of(NODE, T_tfoot)); }

WEB_SET(HTMLTableElement, tFoot) { return set_section(w, T_tfoot); }

WEB_OP(HTMLTableElement, createTFoot) {
    Element* c = child_of(NODE, T_tfoot);
    return c ? web_wrap_node(w->w, &c->n) : fresh(w, NODE, T_tfoot, NULL);
}

WEB_OP(HTMLTableElement, deleteTFoot) {
    drop(child_of(NODE, T_tfoot));
    return JS_UNDEFINED;
}

/**
 * Collect the <tbody> children of a table.
 * @param c (struct Coll*)
 * @param root (Node*)
 * @param a (Atom)
 * @return (void)
 */
static void fill_bodies(struct Coll* c, Node* root, Atom a) {
    for (Node* n = root->first; n; n = n->next)
        if (el_is(n, T_tbody))
            web_coll_add(c, n);
}

WEB_GET(HTMLTableElement, tBodies) {
    return web_collection_fill(w->w, WI_HTMLCollection, NODE, fill_bodies, 0);
}

WEB_OP(HTMLTableElement, createTBody) {
    Node* last = NODE->last;
    while (last && !el_is(last, T_tbody))
        last = last->prev;
    return fresh(w, NODE, T_tbody, last ? last->next : NULL);
}

typedef struct Rows {
    Node* t;
    int phase;
    Node *sec, *at;
} Rows;

/**
 * Tell whether child sec counts in a pass over the rows: 0 heads, 1 bodies and rows, 2 feet.
 * @param sec (const Node*)
 * @param phase (int)
 * @return (bool)
 */
static bool in_phase(const Node* sec, int phase) {
    return phase == 0   ? el_is(sec, T_thead)
           : phase == 2 ? el_is(sec, T_tfoot)
                        : el_is(sec, T_tbody) || el_is(sec, T_tr);
}

/**
 * Return the next row in the order of table.rows, or NULL at the end.
 * @param r (Rows*)
 * @return (Node*)
 */
static Node* next_row(Rows* r) {
    for (;;) {
        if (r->at) {
            r->at = r->at->next;
            while (r->at && !el_is(r->at, T_tr))
                r->at = r->at->next;
            if (r->at)
                return r->at;
        }
        if (!r->sec) {
            if (r->phase > 2)
                return NULL;
            r->sec = r->t->first;
        } else
            r->sec = r->sec->next;
        while (r->sec && !in_phase(r->sec, r->phase))
            r->sec = r->sec->next;
        if (!r->sec) {
            if (++r->phase > 2)
                return NULL;
            continue;
        }
        if (el_is(r->sec, T_tr))
            return r->sec;
        r->at = r->sec->first;
        while (r->at && !el_is(r->at, T_tr))
            r->at = r->at->next;
        if (r->at)
            return r->at;
    }
}

/**
 * Collect all rows of a table, heads first and feet last.
 * @param c (struct Coll*)
 * @param root (Node*)
 * @param a (Atom)
 * @return (void)
 */
static void fill_rows(struct Coll* c, Node* root, Atom a) {
    Rows r = {.t = root};
    for (Node* n; (n = next_row(&r));)
        web_coll_add(c, n);
}

WEB_GET(HTMLTableElement, rows) {
    return web_collection_fill(w->w, WI_HTMLCollection, NODE, fill_rows, 0);
}

WEB_OP(HTMLTableElement, insertRow) {
    i32 i    = w->a[0].i;
    Rows r   = {.t = NODE};
    Node *at = NULL, *last = NULL;
    i32 n = 0;
    for (Node* x; (x = next_row(&r)); n++) {
        if (n == i)
            at = x;
        last = x;
    }
    if (i < -1 || i > n)
        return web_fail(w, "IndexSizeError",
                        "The index provided (%d) is outside the range [-1, %d].", i, n);
    if (at)
        return fresh(w, at->parent, T_tr, at);
    if (last)
        return fresh(w, last->parent, T_tr, NULL);
    Node* body = NODE->last;
    while (body && !el_is(body, T_tbody))
        body = body->prev;
    if (!body) {
        body = &el_new(NODE->doc, NS_HTML, T_tbody)->n;
        web_wrap_node(w->w, body);
        web_insert_node(w->w, NODE, body, NULL);
    }
    return fresh(w, body, T_tr, NULL);
}

WEB_OP(HTMLTableElement, deleteRow) {
    i32 i = w->a[0].i, n = 0;
    Rows r   = {.t = NODE};
    Node *at = NULL, *last = NULL;
    for (Node* x; (x = next_row(&r)); n++) {
        if (n == i)
            at = x;
        last = x;
    }
    if (i == -1)
        at = last;
    if (i < -1 || i >= n)
        return i == -1 && !n
                   ? JS_UNDEFINED
                   : web_fail(w, "IndexSizeError",
                              "The index provided (%d) is outside the range [-1, %d).", i, n);
    if (at)
        node_remove(at);
    return JS_UNDEFINED;
}

/**
 * Tell whether n is a <td> or <th>.
 * @param n (const Node*)
 * @return (bool)
 */
static bool is_cell(const Node* n) { return el_is(n, T_td) || el_is(n, T_th); }

/**
 * Tell whether n is a <tr>.
 * @param n (const Node*)
 * @return (bool)
 */
static bool is_row(const Node* n) { return el_is(n, T_tr); }

/**
 * Insert a new element before the child numbered by the argument; -1 appends.
 * @param w (WCall*)
 * @param is (bool (*)(const Node*))
 * @param tag (Atom)
 * @return (JSValue)
 */
static JSValue insert_nth(WCall* w, bool (*is)(const Node*), Atom tag) {
    i32 i = w->a[0].i, n = 0;
    Node* at = NULL;
    for (Node* c = NODE->first; c; c = c->next)
        if (is(c)) {
            if (n == i)
                at = c;
            n++;
        }
    if (i < -1 || i > n)
        return web_fail(w, "IndexSizeError",
                        "The value provided (%d) is outside the range [-1, %d].", i, n);
    return fresh(w, NODE, tag, at);
}

/**
 * Remove the child numbered by the argument; -1 is the last one, if any.
 * @param w (WCall*)
 * @param is (bool (*)(const Node*))
 * @return (JSValue)
 */
static JSValue delete_nth(WCall* w, bool (*is)(const Node*)) {
    i32 i = w->a[0].i, n = 0;
    Node *at = NULL, *last = NULL;
    for (Node* c = NODE->first; c; c = c->next)
        if (is(c)) {
            if (n == i)
                at = c;
            n++;
            last = c;
        }
    if (i == -1)
        at = last;
    if (i < -1 || i >= n)
        return i == -1 && !n
                   ? JS_UNDEFINED
                   : web_fail(w, "IndexSizeError",
                              "The value provided (%d) is outside the range [0, %d).", i, n);
    if (at)
        node_remove(at);
    return JS_UNDEFINED;
}

/**
 * Collect the row children of a section.
 * @param c (struct Coll*)
 * @param root (Node*)
 * @param a (Atom)
 * @return (void)
 */
static void fill_trs(struct Coll* c, Node* root, Atom a) {
    for (Node* n = root->first; n; n = n->next)
        if (is_row(n))
            web_coll_add(c, n);
}

/**
 * Collect the cell children of a row.
 * @param c (struct Coll*)
 * @param root (Node*)
 * @param a (Atom)
 * @return (void)
 */
static void fill_cells(struct Coll* c, Node* root, Atom a) {
    for (Node* n = root->first; n; n = n->next)
        if (is_cell(n))
            web_coll_add(c, n);
}

WEB_GET(HTMLTableSectionElement, rows) {
    return web_collection_fill(w->w, WI_HTMLCollection, NODE, fill_trs, 0);
}

WEB_OP(HTMLTableSectionElement, insertRow) { return insert_nth(w, is_row, T_tr); }

WEB_OP(HTMLTableSectionElement, deleteRow) { return delete_nth(w, is_row); }

WEB_GET(HTMLTableRowElement, cells) {
    return web_collection_fill(w->w, WI_HTMLCollection, NODE, fill_cells, 0);
}

WEB_OP(HTMLTableRowElement, insertCell) { return insert_nth(w, is_cell, T_td); }

WEB_OP(HTMLTableRowElement, deleteCell) { return delete_nth(w, is_cell); }

WEB_GET(HTMLTableRowElement, rowIndex) {
    Node *p = NODE->parent, *t = p && is_section(p) ? p->parent : p;
    if (!t || !el_is(t, T_table))
        return js_int(-1);
    Rows r = {.t = t};
    i32 i  = 0;
    for (Node* x; (x = next_row(&r)); i++)
        if (x == NODE)
            return js_int(i);
    return js_int(-1);
}

WEB_GET(HTMLTableRowElement, sectionRowIndex) {
    Node* p = NODE->parent;
    if (!p)
        return js_int(-1);
    if (el_is(p, T_table))
        return wi_HTMLTableRowElement_rowIndex_get(w);
    if (!is_section(p))
        return js_int(-1);
    i32 i = 0;
    for (Node* n = p->first; n != NODE; n = n->next)
        i += is_row(n);
    return js_int(i);
}

WEB_GET(HTMLTableCellElement, cellIndex) {
    Node* p = NODE->parent;
    if (!p || !el_is(p, T_tr))
        return js_int(-1);
    i32 i = 0;
    for (Node* n = p->first; n != NODE; n = n->next)
        i += is_cell(n);
    return js_int(i);
}
