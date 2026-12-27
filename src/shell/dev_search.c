#include "dev.h"
#include <stdio.h>
#include <stdlib.h>

enum { FOUND_MAX = 5000, SEARCHES_MAX = 20 };

typedef struct Search {
    int id, session;
    VEC(int) nodes;
} Search;

static VEC(Search) searches;

/**
 * Forget a search.
 * @param i (size_t)
 * @return (void)
 */
static void drop(size_t i) {
    vec_free(&searches.p[i].nodes);
    vec_remove(&searches, i);
    if (!searches.n)
        vec_free(&searches);
}

/**
 * Forget the searches of a session that ends.
 * @param s (const DevSession*)
 * @return (void)
 */
void dev_search_leave(const DevSession* s) {
    for (size_t i = searches.n; i-- > 0;)
        if (searches.p[i].session == s->serial)
            drop(i);
}

/**
 * Tell whether a text has another one in it, whatever the case.
 * @param s (Str)
 * @param what (Str) not empty
 * @return (bool)
 */
static bool has(Str s, Str what) {
    for (size_t i = 0; i + what.n <= s.n; i++)
        if (str_ieq(str_sub(s, i, i + what.n), what))
            return true;
    return false;
}

/**
 * Tell whether a node is one that a text looks for: by its name, an attribute or what it says.
 * @param n (Node*)
 * @param what (Str)
 * @return (bool)
 */
static bool says(Node* n, Str what) {
    if (is_text(n) || n->type == NODE_COMMENT)
        return has(buf_str(&as_text(n)->data), what);
    if (!is_el(n))
        return false;
    const Element* e = (const Element*)n;
    Str tag          = what;
    const bool begin = str_starts(tag, S("<")), end = str_ends(tag, S(">"));
    tag = str_sub(tag, begin, MAX((size_t)begin, tag.n - end));
    if (begin || end)
        return begin && end ? str_ieq(atom_str(e->tag), tag) : tag.n && has(atom_str(e->tag), tag);
    if (has(atom_str(e->tag), what))
        return true;
    for (size_t i = 0; i < e->attrs.n; i++)
        if (has(atom_str(e->attrs.p[i].name), what) || has(e->attrs.p[i].value, what))
            return true;
    return false;
}

/**
 * Add the nodes of a tree that are looked for, those in shadow trees and frames as well.
 * @param s (Search*)
 * @param root (Node*)
 * @param what (Str)
 * @param sel (const Selector*) or NULL when it is none
 * @param depth (int)
 * @return (void)
 */
static void look(Search* s, Node* root, Str what, const Selector* sel, int depth) {
    for (Node* n = root; n && s->nodes.n < FOUND_MAX; n = node_next(n, root)) {
        Element* e = is_el(n) ? (Element*)n : NULL;
        if (says(n, what) || (sel && e && selector_matches(sel, e, root)))
            vec_push(&s->nodes, dev_node_id(n));
        if (e && e->shadow && depth < 50)
            look(s, e->shadow, what, sel, depth + 1);
        Page* f = e ? page_of_frame(e) : NULL;
        if (f && page_document(f) && depth < 50)
            look(s, &page_document(f)->n, what, sel, depth + 1);
    }
}

/**
 * DOM.performSearch.
 * @param c (DevCall*)
 * @return (void)
 */
static void search(DevCall* c) {
    static int made;
    const Str what = str_trim(json_text(c->p, "query"));
    Search s       = {.id = ++made, .session = c->s->serial};
    if (what.n && page_document(c->t->page)) {
        Selector* sel = selector_parse(what, false, false);
        look(&s, &page_document(c->t->page)->n, what, sel, 0);
        if (sel)
            selector_free(sel);
    }
    if (searches.n >= SEARCHES_MAX)
        drop(0);
    vec_push(&searches, s);
    dev_put(&c->out, "{'searchId':'%d','resultCount':%d}", s.id, (int)s.nodes.n);
}

/**
 * Find the search that a call is about.
 * @param c (DevCall*)
 * @return (size_t) searches.n: there is none
 */
static size_t search_of(DevCall* c) {
    char id[16];
    size_t i = 0;
    snprintf(id, sizeof id, STR_FMT, STR_ARG(str_cut(json_text(c->p, "searchId"), 12)));
    while (i < searches.n &&
           (searches.p[i].id != atoi(id) || searches.p[i].session != c->s->serial))
        i++;
    return i;
}

/**
 * DOM.getSearchResults: some of them, in a tree that the tool knows from then on.
 * @param c (DevCall*)
 * @return (void)
 */
static void results(DevCall* c) {
    const size_t i = search_of(c);
    if (i >= searches.n) {
        dev_fail(c, "No search session with given id found");
        return;
    }
    const f64 most = (f64)searches.p[i].nodes.n;
    const int from = (int)CLAMP(json_num(c->p, "fromIndex", 0), 0, most);
    const int to   = (int)CLAMP(json_num(c->p, "toIndex", 0), 0, most);
    buf_puts(&c->out, S("{\"nodeIds\":["));
    for (int k = from; k < to; k++) {
        const int id = searches.p[i].nodes.p[k];
        Node* n      = id ? dev_node(id) : NULL;
        dev_put(&c->out, "%r%d", k > from ? S(",") : S(""), n ? dev_push_node(c, n) : 0);
    }
    buf_puts(&c->out, S("]}"));
}

/**
 * DOM.discardSearchResults.
 * @param c (DevCall*)
 * @return (void)
 */
static void discard(DevCall* c) {
    const size_t i = search_of(c);
    if (i < searches.n)
        drop(i);
}

const DevMethod dev_search_methods[] = {{"DOM.performSearch", search},
                                        {"DOM.getSearchResults", results},
                                        {"DOM.discardSearchResults", discard},
                                        {0}};
