#include "tree_int.h"
#include <limits.h>

enum { MAX_DEPTH = 512 };

/**
 * Return the state of an open template, or NULL.
 * @param p (P*)
 * @param t (const Element*)
 * @return (Tmpl*)
 */
static Tmpl* tmpl_of(P* p, const Element* t) {
    for (size_t i = p->tmpls.n; i-- > 0;)
        if (p->tmpls.p[i].e == t)
            return &p->tmpls.p[i];
    return NULL;
}

/**
 * Return the place behind the last child of an element or template contents.
 * @param p (P*)
 * @param e (Element*)
 * @return (Place)
 */
static Place place_in(P* p, Element* e) {
    if (el_is(&e->n, T_template)) {
        Tmpl* m = tmpl_of(p, e);
        if (m && m->target)
            return (Place){m->target, m->end && m->end->parent == m->target ? m->end : NULL};
        return (Place){e->content, NULL};
    }
    if (p->frag && e == p->stack.p[0].e)
        return (Place){p->frag, NULL};
    return (Place){&e->n, NULL};
}

/**
 * Tell whether an element takes no text directly: table, its sections and rows.
 * @param e (const Element*)
 * @return (bool)
 */
static bool is_table_part(const Element* e) {
    return e->ns == NS_HTML && (e->tag == T_table || e->tag == T_tbody || e->tag == T_tfoot ||
                                e->tag == T_thead || e->tag == T_tr);
}

/**
 * The appropriate place for inserting a node.
 * @param p (P*)
 * @param target (Element*)
 * @return (Place)
 */
static Place place_for(P* p, Element* target) {
    if (p->foster && is_table_part(target)) {
        i32 table = stack_last(p, T_table), tmpl = stack_last(p, T_template);
        if (table < 0 && tmpl < 0)
            return place_in(p, p->stack.p[0].e);
        if (tmpl > table)
            return place_in(p, p->stack.p[tmpl].e);
        Node* t = &p->stack.p[table].e->n;
        if (t->parent)
            return el_is(t->parent, T_template) ? place_in(p, (Element*)t->parent)
                                                : (Place){t->parent, t};
        do
            table--;
        while (!p->stack.p[table].e);
        return place_in(p, p->stack.p[table].e);
    }
    return place_in(p, target);
}

/**
 * Return the insertion place for stack entry i, moved up beyond the depth limit.
 * @param p (P*)
 * @param i (i32)
 * @return (Place)
 */
static Place place_at(P* p, i32 i) {
    Element* c = p->stack.p[i].e;
    Place at   = place_for(p, c);
    if (i < MAX_DEPTH || !c->n.parent || c->n.parent->type == NODE_DOCUMENT)
        return at;
    if (at.parent == &c->n || (at.parent == c->content && c->n.parent->type == NODE_FRAGMENT &&
                               fragment_host(c->n.parent)))
        return (Place){c->n.parent, NULL};
    return at;
}

/**
 * Return the insertion place for the current node.
 * @param p (P*)
 * @return (Place)
 */
static Place place_here(P* p) { return place_at(p, top(p)); }

/**
 * Insert a node at a place; dropped when the place is gone or the document has a root.
 * @param at (Place)
 * @param n (Node*)
 * @return (void)
 */
static void insert_node(Place at, Node* n) {
    if (at.before && at.before->parent != at.parent)
        return;
    if (n->type == NODE_ELEMENT && at.parent->type == NODE_DOCUMENT && el_first_child(at.parent))
        return;
    node_insert(at.parent, n, at.before);
}

/**
 * Move the pending text into the tree, joining it with a text node before the place.
 * @param p (P*)
 * @return (void)
 */
static void flush_text(P* p) {
    if (!p->text.n)
        return;
    Place at = p->text_at;
    Str s    = buf_str(&p->text);
    if (!at.before || at.before->parent == at.parent) {
        Node* prev = at.before ? at.before->prev : at.parent->last;
        if (prev && prev->type == NODE_TEXT)
            text_replace((Text*)prev, SIZE_MAX, 0, s);
        else
            node_insert(at.parent, text_new(at.parent->doc, s), at.before);
    }
    p->text.n = 0;
    unpin(at.parent);
    unpin(at.before);
}

/**
 * Append text at the current place; it reaches the tree with flush_text.
 * @param p (P*)
 * @param s (Str)
 * @return (void)
 */
static void insert_text(P* p, Str s) {
    Place at = place_here(p);
    if (at.parent->type == NODE_DOCUMENT)
        return;
    if (p->text.n && (at.parent != p->text_at.parent || at.before != p->text_at.before))
        flush_text(p);
    if (!p->text.n) {
        p->text_at = at;
        pin(at.parent);
        pin(at.before);
    }
    wtf8_append(&p->text, s);
}

/**
 * Create an element for a token, with its attributes adjusted for the namespace.
 * @param p (P*)
 * @param ns (Namespace)
 * @param tag (Atom)
 * @param a (const TokAttr*)
 * @param n (size_t)
 * @param parent (Node*)
 * @return (Element*)
 */
static Element* make(P* p, Namespace ns, Atom tag, const TokAttr* a, size_t n, Node* parent) {
    Element* e       = el_new(parent->doc, ns, tag);
    e->n.from_source = !p->frag;
    if (tag == T_script && ns != NS_MATHML) {
        if (p->frag || !p->hooks.script)
            e->n.already_started = 1;
        else
            e->n.parser_inserted = 1;
    }
    if (n)
        vec_reserve(&e->attrs, n);
    for (size_t i = 0; i < n; i++) {
        if (ns == NS_HTML)
            el_attr_append(e, a[i].name, a[i].name, 0, 0, a[i].value);
        else
            foreign_attr(e, a[i].name, a[i].value);
    }
    return e;
}

/**
 * Tell whether the parser is inside a template or parses the contents of one.
 * @param p (P*)
 * @return (bool)
 */
static bool in_template(P* p) {
    return stack_last(p, T_template) >= 0 || (p->ctx && el_is(&p->ctx->n, T_template));
}

/**
 * Controls whose form is not an ancestor: tell src/web, since nothing in the tree shows it.
 * @param p (P*)
 * @param e (Element*)
 * @param at (Place)
 * @return (void)
 */
static void note_form(P* p, Element* e, Place at) {
    if (!p->form || !p->hooks.form_owner || p->ctx)
        return;
    switch (e->tag) {
    case T_button:
    case T_fieldset:
    case T_input:
    case T_object:
    case T_output:
    case T_select:
    case T_textarea:
        if (el_has(e, A_form))
            return;
        break;
    case T_img:
        break;
    default:
        return;
    }
    if (in_template(p) || node_contains(&p->form->n, at.parent) ||
        node_root(&p->form->n) != node_root(at.parent))
        return;
    p->hooks.form_owner(p->hooks.ud, e, p->form);
}

/**
 * Create an element, insert it at the current place and push it onto the stack.
 * @param p (P*)
 * @param ns (Namespace)
 * @param tag (Atom)
 * @param a (const TokAttr*)
 * @param n (size_t)
 * @return (Element*)
 */
static Element* insert_el(P* p, Namespace ns, Atom tag, const TokAttr* a, size_t n) {
    flush_text(p);
    Place at   = place_here(p);
    Element* e = make(p, ns, tag, a, n, at.parent);
    insert_node(at, &e->n);
    stack_push(p, e);
    if (ns == NS_HTML)
        note_form(p, e, at);
    return e;
}

/**
 * Insert an HTML element for a start tag token and push it.
 * @param p (P*)
 * @param t (const Token*)
 * @return (Element*)
 */
static Element* insert_tok(P* p, const Token* t) {
    return insert_el(p, NS_HTML, t->tag, t->attrs, t->nattrs);
}

/**
 * Insert an HTML element without attributes and push it.
 * @param p (P*)
 * @param tag (Atom)
 * @return (Element*)
 */
static Element* insert_bare(P* p, Atom tag) { return insert_el(p, NS_HTML, tag, NULL, 0); }

/**
 * Insert an HTML element for a token without leaving it open.
 * @param p (P*)
 * @param t (const Token*)
 * @return (void)
 */
static void insert_void(P* p, const Token* t) {
    insert_tok(p, t);
    stack_pop(p);
}

/**
 * Insert an HTML element and add it to the active formatting elements.
 * @param p (P*)
 * @param t (const Token*)
 * @return (void)
 */
static void insert_formatting(P* p, const Token* t) {
    Element* e = insert_tok(p, t);
    fmt_push(p, e, saved_tag(t->tag, t->attrs, t->nattrs));
}

/**
 * Point a slot at an element, pinning the new one and unpinning the old one.
 * @param slot (Element**)
 * @param e (Element*)
 * @return (void)
 */
static void set_ptr(Element** slot, Element* e) {
    pin(e);
    unpin(*slot);
    *slot = e;
}

/**
 * Pop up to and including the topmost element with this tag; no-op when none is open.
 * @param p (P*)
 * @param tag (Atom)
 * @return (void)
 */
static void pop_to_tag(P* p, Atom tag) {
    i32 i = stack_last(p, tag);
    if (i >= 0)
        stack_pop_to(p, i);
}

/**
 * Generate implied end tags, except for one tag (0 for none).
 * @param p (P*)
 * @param except (Atom)
 * @return (void)
 */
static void implied_end_tags(P* p, Atom except) {
    while (cur(p)->cls & C_IMPLIED && cur(p)->e->tag != except)
        stack_pop(p);
}

/**
 * Close the open p element.
 * @param p (P*)
 * @return (void)
 */
static void close_p(P* p) {
    implied_end_tags(p, T_p);
    pop_to_tag(p, T_p);
}

/**
 * Close a p element when one is in button scope.
 * @param p (P*)
 * @return (void)
 */
static void close_p_in_button_scope(P* p) {
    if (in_scope_of(p, T_p, B_BUTTON))
        close_p(p);
}

/**
 * Pop until a table, table body or table row context, named by keep.
 * @param p (P*)
 * @param keep (u32)
 * @return (void)
 */
static void clear_to(P* p, u32 keep) {
    for (;;) {
        const Element* e = cur(p)->e;
        if (e->ns == NS_HTML) {
            if (e->tag == T_html || e->tag == T_template)
                return;
            if (keep == T_table && e->tag == T_table)
                return;
            if (keep == T_tbody && (e->tag == T_tbody || e->tag == T_thead || e->tag == T_tfoot))
                return;
            if (keep == T_tr && e->tag == T_tr)
                return;
        }
        stack_pop(p);
    }
}

/**
 * Reconstruct the active formatting elements.
 * @param p (P*)
 * @return (void)
 */
static void reconstruct(P* p) {
    size_t i = p->fmt.n;
    while (i > 0 && p->fmt.p[i - 1].e && !((ElementX*)p->fmt.p[i - 1].e)->on_stack)
        i--;
    for (; i < p->fmt.n; i++) {
        SavedTag* t = p->fmt.p[i].tok;
        Element *e = insert_el(p, NS_HTML, t->tag, t->attrs, t->n), *old = p->fmt.p[i].e;
        pin(e);
        ((ElementX*)e)->in_formatting   = true;
        ((ElementX*)old)->in_formatting = false;
        unpin(old);
        p->fmt.p[i].e = e;
    }
}

/**
 * Handle "any other end tag" of the in body mode.
 * @param p (P*)
 * @param tag (Atom)
 * @return (void)
 */
static void any_other_end(P* p, Atom tag) {
    i32 i = stack_last(p, tag);
    if (i < 0 || i < cur(p)->near[B_SPECIAL])
        return;
    implied_end_tags(p, tag);
    stack_pop_to(p, i);
}

/**
 * Reset the insertion mode appropriately.
 * @param p (P*)
 * @return (void)
 */
static void reset_mode(P* p) {
    for (i32 i = cur(p)->near[B_MODE];; i = p->stack.p[i - 1].near[B_MODE]) {
        bool last        = i <= 0;
        const Element* e = last && p->ctx ? p->ctx : p->stack.p[last ? 0 : i].e;
        if (e->ns == NS_HTML)
            switch (e->tag) {
            case T_td:
            case T_th:
                if (last)
                    break;
                p->mode = M_IN_CELL;
                return;
            case T_tr:
                p->mode = M_IN_ROW;
                return;
            case T_tbody:
            case T_thead:
            case T_tfoot:
                p->mode = M_IN_TABLE_BODY;
                return;
            case T_caption:
                p->mode = M_IN_CAPTION;
                return;
            case T_colgroup:
                p->mode = M_IN_COLGROUP;
                return;
            case T_table:
                p->mode = M_IN_TABLE;
                return;
            case T_template:
                p->mode = vec_last(&p->tmpls).mode;
                return;
            case T_head:
                if (last)
                    break;
                p->mode = M_IN_HEAD;
                return;
            case T_body:
                p->mode = M_IN_BODY;
                return;
            case T_frameset:
                p->mode = M_IN_FRAMESET;
                return;
            case T_html:
                p->mode = p->head ? M_AFTER_HEAD : M_BEFORE_HEAD;
                return;
            }
        if (last) {
            p->mode = M_IN_BODY;
            return;
        }
    }
}

/**
 * Create a new element from the token of formatting entry f.
 * @param p (P*)
 * @param f (i32)
 * @param parent (Node*)
 * @return (Element*)
 */
static Element* remake(P* p, i32 f, Node* parent) {
    const SavedTag* t = p->fmt.p[f].tok;
    return make(p, NS_HTML, t->tag, t->attrs, t->n, parent);
}

/**
 * Make formatting entry f refer to another element.
 * @param p (P*)
 * @param f (i32)
 * @param e (Element*)
 * @return (void)
 */
static void fmt_replace(P* p, i32 f, Element* e) {
    Element* old                    = p->fmt.p[f].e;
    ((ElementX*)old)->in_formatting = false;
    unpin(old);
    pin(e);
    ((ElementX*)e)->in_formatting = true;
    p->fmt.p[f].e                 = e;
}

/**
 * Run the adoption agency algorithm for an end tag.
 * @param p (P*)
 * @param tag (Atom)
 * @return (void)
 */
static void adoption_agency(P* p, Atom tag) {
    if (cur_is(p, tag) && !((ElementX*)cur(p)->e)->in_formatting) {
        stack_pop(p);
        return;
    }
    for (int outer = 0; outer < 8; outer++) {
        i32 f = fmt_last(p, tag);
        if (f < 0) {
            any_other_end(p, tag);
            return;
        }
        Element* fe = p->fmt.p[f].e;
        i32 si      = open_stack_find(p, fe);
        if (si < 0) {
            fmt_remove(p, (size_t)f);
            return;
        }
        if (si < cur(p)->near[B_SCOPE])
            return;
        i32 g = si + 1;
        while (g <= top(p) && !(p->stack.p[g].cls & C_SPECIAL))
            g++;
        if (g > top(p)) {
            stack_pop_to(p, si);
            fmt_remove(p, (size_t)f);
            return;
        }
        Element* block = p->stack.p[g].e;
        i32 ca         = si - 1;
        while (!p->stack.p[ca].e)
            ca--;
        Element* kept[5];
        size_t at  = ARRAY_LEN(kept) - 2;
        kept[at]   = block;
        Node *last = &block->n, *ancestor_at = place_at(p, ca).parent;
        i32 bookmark = f;
        int inner    = 0;
        for (i32 i = g - 1; i > si; i--) {
            Element* node = p->stack.p[i].e;
            if (!node)
                continue;
            inner++;
            i32 fi = fmt_index(p, node);
            if (inner > 3 && fi >= 0) {
                fmt_remove(p, (size_t)fi);
                if (fi < f)
                    f--;
                if (fi < bookmark)
                    bookmark--;
                fi = -1;
            }
            if (fi < 0)
                continue;
            Element* copy = remake(p, fi, ancestor_at);
            fmt_replace(p, fi, copy);
            if (last == &block->n)
                bookmark = fi + 1;
            node_insert(&copy->n, last, NULL);
            last       = &copy->n;
            kept[--at] = copy;
        }
        Place to = place_at(p, ca);

        bool cycle = false;
        for (const Node* n = to.parent; n && !cycle; n = n->parent          ? n->parent
                                                         : fragment_host(n) ? &fragment_host(n)->n
                                                                            : NULL)
            cycle = n == last;
        if (to.before != last) {
            node_remove(last);
            if (!cycle)
                insert_node(to, last);
        }
        Element* fresh = remake(p, f, &block->n);
        for (Node* c; (c = block->n.first);)
            node_insert(&fresh->n, c, NULL);
        node_insert(&block->n, &fresh->n, NULL);
        kept[ARRAY_LEN(kept) - 1] = fresh;
        SavedTag* tok             = p->fmt.p[f].tok;
        tok->refs++;
        fmt_remove(p, (size_t)f);
        if (f < bookmark)
            bookmark--;
        vec_insert(&p->fmt, (size_t)bookmark, (Fmt){fresh, tok});
        pin(fresh);
        ((ElementX*)fresh)->in_formatting = true;
        stack_rearrange(p, si, g, kept + at, ARRAY_LEN(kept) - at);
    }
}

/**
 * Tell whether parsing has to wait for a script, or has ended.
 * @param p (const P*)
 * @return (bool)
 */
static bool blocked(const P* p) { return p->dead || p->pauses > p->ext_pauses; }

/**
 * Push an input segment that document.write can add to and return its index.
 * @param p (P*)
 * @return (ptrdiff_t)
 */
static ptrdiff_t open_segment(P* p) {
    vec_push(&p->tok.segs, (Segment){.open = true});
    return (ptrdiff_t)p->tok.segs.n - 1;
}

/**
 * Call the script hook with a finished script and pause the parser when it asks to.
 * @param p (P*)
 * @param s (Element*)
 * @return (void)
 */
static void run_script(P* p, Element* s) {
    if (p->ctx || p->frag || !p->hooks.script || p->dead)
        return;
    flush_text(p);
    ptrdiff_t outer = p->write_seg, seg = p->write_seg = open_segment(p);
    p->hook_depth++;
    pin(s);
    bool pause = p->hooks.script(p->hooks.ud, s);
    unpin(s);
    p->hook_depth--;
    p->tok.segs.p[seg].open = false;
    p->write_seg            = outer;
    if (pause)
        p->pauses++;
    p->tok.stop = blocked(p);
}

/**
 * Call the root hook; what it writes comes before the rest of the input.
 * @param p (P*)
 * @return (void)
 */
static void root_made(P* p) {
    if (p->ctx || p->frag || !p->hooks.root)
        return;
    ptrdiff_t outer = p->write_seg, seg = p->write_seg = open_segment(p);
    p->hook_depth++;
    p->hooks.root(p->hooks.ud);
    p->hook_depth--;
    p->tok.segs.p[seg].open = false;
    p->write_seg            = outer;
    p->tok.stop             = blocked(p);
}

/**
 * Return the length of the leading white space.
 * @param s (Str)
 * @return (size_t)
 */
static size_t ws_prefix(Str s) {
    size_t i = 0;
    while (i < s.n && ch_ws((u8)s.p[i]))
        i++;
    return i;
}

/**
 * Tell whether text is only white space.
 * @param s (Str)
 * @return (bool)
 */
static bool all_ws(Str s) { return ws_prefix(s) == s.n; }

/**
 * Insert text as the in body mode does; NUL is dropped.
 * @param p (P*)
 * @param s (Str)
 * @return (void)
 */
static void body_chars(P* p, Str s) {
    if (!s.n || !s.p[0])
        return;
    reconstruct(p);
    insert_text(p, s);
    if (p->frameset_ok && !all_ws(s))
        p->frameset_ok = false;
}

/**
 * Insert an implied head and switch to the in head mode.
 * @param p (P*)
 * @return (void)
 */
static void to_head(P* p) {
    set_ptr(&p->head, insert_bare(p, T_head));
    p->mode = M_IN_HEAD;
}

/**
 * Create the html element from the attributes and switch to the before head mode.
 * @param p (P*)
 * @param a (const TokAttr*)
 * @param n (size_t)
 * @return (void)
 */
static void to_html(P* p, const TokAttr* a, size_t n) {
    Element* e = make(p, NS_HTML, T_html, a, n, &p->doc->n);
    insert_node((Place){&p->doc->n, NULL}, &e->n);
    stack_push(p, e);
    p->mode = M_BEFORE_HEAD;
    root_made(p);
}

/**
 * Leave the initial mode without a doctype, which means quirks mode.
 * @param p (P*)
 * @return (void)
 */
static void no_doctype(P* p) {
    if (!p->doc->mode_locked)
        p->doc->quirks = QUIRKS_YES;
    p->mode = M_BEFORE_HTML;
}

/**
 * Insert an implied body and switch to the in body mode.
 * @param p (P*)
 * @return (void)
 */
static void to_body(P* p) {
    insert_bare(p, T_body);
    p->frameset_ok = true;
    p->mode        = M_IN_BODY;
}

/**
 * Do what text that is not white space leads to in this mode and return the text to go on with.
 * @param p (P*)
 * @param s (Str)
 * @return (Str)
 */
static Str leave_mode_at_text(P* p, Str s) {
    switch (p->mode) {
    case M_INITIAL:
        no_doctype(p);
        break;
    case M_BEFORE_HTML:
        to_html(p, NULL, 0);
        break;
    case M_BEFORE_HEAD:
        to_head(p);
        break;
    case M_IN_HEAD:
        flush_text(p);
        stack_pop(p);
        p->mode = M_AFTER_HEAD;
        break;
    case M_IN_HEAD_NOSCRIPT:
        flush_text(p);
        stack_pop(p);
        p->mode = M_IN_HEAD;
        break;
    case M_AFTER_HEAD:
        to_body(p);
        break;
    case M_AFTER_BODY:
    case M_AFTER_AFTER_BODY:
        p->mode = M_IN_BODY;
        break;
    case M_IN_COLGROUP:
        if (cur_is(p, T_colgroup)) {
            flush_text(p);
            stack_pop(p);
            p->mode = M_IN_TABLE;
            break;
        }
    case M_IN_FRAMESET:
    case M_AFTER_FRAMESET:
    case M_AFTER_AFTER_FRAMESET: {
        size_t i = 0;
        while (i < s.n && !ch_ws((u8)s.p[i]))
            i++;
        s = str_sub(s, i, s.n);
        break;
    }
    default:
        break;
    }
    return s;
}

/**
 * Process text by the insertion mode, HTML content rules.
 * @param p (P*)
 * @param s (Str)
 * @return (void)
 */
static void html_chars(P* p, Str s) {
    while (s.n) {
        size_t ws = 0;
        switch (p->mode) {
        case M_IN_BODY:
        case M_IN_CAPTION:
        case M_IN_CELL:
        case M_IN_TEMPLATE:
            body_chars(p, s);
            return;
        case M_TEXT:
            insert_text(p, s);
            return;
        case M_IN_TABLE:
        case M_IN_TABLE_BODY:
        case M_IN_ROW:
            if (!is_table_part(cur(p)->e) && !cur_is(p, T_template)) {
                p->foster = true;
                body_chars(p, s);
                p->foster = false;
                return;
            }
            p->table_text.n = 0;
            p->orig         = p->mode;
            p->mode         = M_TABLE_TEXT;
            break;
        case M_TABLE_TEXT:
            if (s.p[0])
                buf_puts(&p->table_text, s);
            return;
        default:
            ws = ws_prefix(s);
            break;
        }
        Str space = str_n(s.p, ws);
        switch (p->mode) {
        case M_IN_HEAD:
        case M_IN_HEAD_NOSCRIPT:
        case M_AFTER_HEAD:
        case M_IN_COLGROUP:
        case M_IN_FRAMESET:
        case M_AFTER_FRAMESET:
            if (ws)
                insert_text(p, space);
            break;
        case M_AFTER_BODY:
        case M_AFTER_AFTER_BODY:
        case M_AFTER_AFTER_FRAMESET:
            body_chars(p, space);
            break;
        default:
            break;
        }
        s = str_sub(s, ws, s.n);
        if (!s.n)
            return;
        s = leave_mode_at_text(p, s);
    }
}

/**
 * Insert the pending table text, foster-parented unless it is white space.
 * @param p (P*)
 * @return (void)
 */
static void end_table_text(P* p) {
    if (p->mode != M_TABLE_TEXT)
        return;
    Str s = buf_str(&p->table_text);
    if (all_ws(s)) {
        if (s.n)
            insert_text(p, s);
    } else {
        p->foster = true;
        body_chars(p, s);
        p->foster = false;
    }
    flush_text(p);
    p->mode = p->orig;
}

/**
 * Return the adjusted current node: the context element at the bottom of a fragment.
 * @param p (const P*)
 * @return (Open)
 */
static Open adjusted_current(const P* p) {
    if (p->ctx && top(p) == 0)
        return (Open){.e = p->ctx, .cls = p->ctx_cls};
    return *cur(p);
}

/**
 * Return the namespace that children of an element are parsed in.
 * @param p (P*)
 * @param e (const Element*)
 * @return (Namespace)
 */
static Namespace parser_ns(P* p, const Element* e) {
    if (e->ns == NS_HTML && e->tag == T_template) {
        Tmpl* m = tmpl_of(p, e);
        return m ? m->ns : NS_HTML;
    }
    return e->ns;
}

/**
 * Tell the tokenizer whether the adjusted current node is outside HTML.
 * @param ud (void*)
 * @return (bool)
 */
static bool in_foreign(void* ud) {
    P* p = ud;
    if (!p->stack.n)
        return false;
    if (cur(p)->cls & C_HTML && !p->ctx && cur(p)->e->tag != T_template)
        return false;
    return parser_ns(p, adjusted_current(p).e) != NS_HTML;
}

/**
 * Receive text from the tokenizer.
 * @param ud (void*)
 * @param s (Str)
 * @return (void)
 */
static void on_chars(void* ud, Str s) {
    P* p = ud;
    if (p->dead || p->done)
        return;
    if (p->ignore_lf) {
        p->ignore_lf = false;
        if (s.p[0] == '\n')
            s = str_sub(s, 1, s.n);
    }
    if (!s.n)
        return;
    if (in_foreign(p) && !(adjusted_current(p).cls & (C_MATH_TEXT | C_HTML_POINT))) {
        insert_text(p, s.p[0] ? s : S("\xEF\xBF\xBD"));
        if (s.p[0] && !all_ws(s))
            p->frameset_ok = false;
        return;
    }
    html_chars(p, s);
}

static bool in_body(P* p, const Token* t);
static bool in_head(P* p, const Token* t);
static bool in_table(P* p, const Token* t);

/**
 * Return the value of a token's attribute, or NULL.
 * @param t (const Token*)
 * @param name (Atom)
 * @return (const Str*)
 */
static const Str* tok_attr(const Token* t, Atom name) {
    for (size_t i = 0; i < t->nattrs; i++)
        if (t->attrs[i].name == name)
            return &t->attrs[i].value;
    return NULL;
}

/**
 * Tell whether an input tag has type hidden.
 * @param t (const Token*)
 * @return (bool)
 */
static bool is_hidden_input(const Token* t) {
    const Str* v = tok_attr(t, A_type);
    return v && str_ieq(*v, S("hidden"));
}

/**
 * Switch to the text mode with this tokenizer state, remembering the insertion mode.
 * @param p (P*)
 * @param s (TokState)
 * @return (void)
 */
static void text_mode(P* p, TokState s) {
    p->tok.state = s;
    p->orig      = p->mode;
    p->mode      = M_TEXT;
}

/**
 * Insert an element whose content is read in tokenizer state s.
 * @param p (P*)
 * @param t (const Token*)
 * @param s (TokState)
 * @return (void)
 */
static void raw_element(P* p, const Token* t, TokState s) {
    insert_tok(p, t);
    text_mode(p, s);
}

/**
 * Tell whether a public identifier asks for quirks mode.
 * @param pub (Str)
 * @param has_sys (bool)
 * @return (bool)
 */
static bool quirky_id(Str pub, bool has_sys) {
    static const char* const prefix[] = {
        "+//Silmaril//dtd html Pro v0r11 19970101//",
        "-//AS//DTD HTML 3.0 asWedit + extensions//",
        "-//AdvaSoft Ltd//DTD HTML 3.0 asWedit + extensions//",
        "-//IETF//DTD HTML 2.0 Level 1//",
        "-//IETF//DTD HTML 2.0 Level 2//",
        "-//IETF//DTD HTML 2.0 Strict Level 1//",
        "-//IETF//DTD HTML 2.0 Strict Level 2//",
        "-//IETF//DTD HTML 2.0 Strict//",
        "-//IETF//DTD HTML 2.0//",
        "-//IETF//DTD HTML 2.1E//",
        "-//IETF//DTD HTML 3.0//",
        "-//IETF//DTD HTML 3.2 Final//",
        "-//IETF//DTD HTML 3.2//",
        "-//IETF//DTD HTML 3//",
        "-//IETF//DTD HTML Level 0//",
        "-//IETF//DTD HTML Level 1//",
        "-//IETF//DTD HTML Level 2//",
        "-//IETF//DTD HTML Level 3//",
        "-//IETF//DTD HTML Strict Level 0//",
        "-//IETF//DTD HTML Strict Level 1//",
        "-//IETF//DTD HTML Strict Level 2//",
        "-//IETF//DTD HTML Strict Level 3//",
        "-//IETF//DTD HTML Strict//",
        "-//IETF//DTD HTML//",
        "-//Metrius//DTD Metrius Presentational//",
        "-//Microsoft//DTD Internet Explorer 2.0 HTML Strict//",
        "-//Microsoft//DTD Internet Explorer 2.0 HTML//",
        "-//Microsoft//DTD Internet Explorer 2.0 Tables//",
        "-//Microsoft//DTD Internet Explorer 3.0 HTML Strict//",
        "-//Microsoft//DTD Internet Explorer 3.0 HTML//",
        "-//Microsoft//DTD Internet Explorer 3.0 Tables//",
        "-//Netscape Comm. Corp.//DTD HTML//",
        "-//Netscape Comm. Corp.//DTD Strict HTML//",
        "-//O'Reilly and Associates//DTD HTML 2.0//",
        "-//O'Reilly and Associates//DTD HTML Extended 1.0//",
        "-//O'Reilly and Associates//DTD HTML Extended Relaxed 1.0//",
        "-//SQ//DTD HTML 2.0 HoTMetaL + extensions//",
        "-//SoftQuad Software//DTD HoTMetaL PRO 6.0::19990601::extensions to HTML 4.0//",
        "-//SoftQuad//DTD HoTMetaL PRO 4.0::19971010::extensions to HTML 4.0//",
        "-//Spyglass//DTD HTML 2.0 Extended//",
        "-//Sun Microsystems Corp.//DTD HotJava HTML//",
        "-//Sun Microsystems Corp.//DTD HotJava Strict HTML//",
        "-//W3C//DTD HTML 3 1995-03-24//",
        "-//W3C//DTD HTML 3.2 Draft//",
        "-//W3C//DTD HTML 3.2 Final//",
        "-//W3C//DTD HTML 3.2//",
        "-//W3C//DTD HTML 3.2S Draft//",
        "-//W3C//DTD HTML 4.0 Frameset//",
        "-//W3C//DTD HTML 4.0 Transitional//",
        "-//W3C//DTD HTML Experimental 19960712//",
        "-//W3C//DTD HTML Experimental 970421//",
        "-//W3C//DTD W3 HTML//",
        "-//W3O//DTD W3 HTML 3.0//",
        "-//WebTechs//DTD Mozilla HTML 2.0//",
        "-//WebTechs//DTD Mozilla HTML//"};
    static const char* const exact[] = {"-//W3O//DTD W3 HTML Strict 3.0//EN//",
                                        "-/W3C/DTD HTML 4.0 Transitional/EN", "HTML"};
    for (size_t i = 0; i < ARRAY_LEN(exact); i++)
        if (str_ieq(pub, str_c(exact[i])))
            return true;
    for (size_t i = 0; i < ARRAY_LEN(prefix); i++)
        if (str_ieq(str_sub(pub, 0, strlen(prefix[i])), str_c(prefix[i])))
            return true;
    return false;
}

/**
 * Tell whether an identifier starts with prefix, without case.
 * @param pub (Str)
 * @param prefix (Str)
 * @return (bool)
 */
static bool id_starts(Str pub, Str prefix) { return str_ieq(str_sub(pub, 0, prefix.n), prefix); }

/**
 * Add the doctype and set the document's quirks mode.
 * @param p (P*)
 * @param t (const Token*)
 * @return (void)
 */
static void doctype(P* p, const Token* t) {
    Document* d = p->doc;
    bool taken  = el_first_child(&d->n);
    for (Node* c = d->n.first; c; c = c->next)
        taken |= c->type == NODE_DOCTYPE;
    if (!taken)
        node_append(&d->n, doctype_new(d, t->name, t->pub, t->sys));
    if (!d->mode_locked) {
        bool transitional = id_starts(t->pub, S("-//W3C//DTD HTML 4.01 Frameset//")) ||
                            id_starts(t->pub, S("-//W3C//DTD HTML 4.01 Transitional//"));
        if (t->force_quirks || !str_eq(t->name, S("html")) || quirky_id(t->pub, t->sys.p) ||
            (transitional && !t->sys.n) ||
            str_ieq(t->sys, S("http://www.ibm.com/data/dtd/v11/ibmxhtml1-transitional.dtd")))
            d->quirks = QUIRKS_YES;
        else if (transitional || id_starts(t->pub, S("-//W3C//DTD XHTML 1.0 Frameset//")) ||
                 id_starts(t->pub, S("-//W3C//DTD XHTML 1.0 Transitional//")))
            d->quirks = QUIRKS_LIMITED;
    }
    p->mode = M_BEFORE_HTML;
}

/**
 * Tell whether an end tag is one of those that imply html and head.
 * @param t (const Token*)
 * @return (bool)
 */
static bool end_is_head_body_html_br(const Token* t) {
    return t->tag == T_head || t->tag == T_body || t->tag == T_html || t->tag == T_br;
}

/**
 * Process a token in the before html mode.
 * @param p (P*)
 * @param t (const Token*)
 * @return (bool)
 */
static bool before_html(P* p, const Token* t) {
    if (t->type == TK_START && t->tag == T_html) {
        to_html(p, t->attrs, t->nattrs);
        return false;
    }
    if (t->type == TK_END && !end_is_head_body_html_br(t))
        return false;
    to_html(p, NULL, 0);
    return !p->dead;
}

/**
 * Process a token in the before head mode.
 * @param p (P*)
 * @param t (const Token*)
 * @return (bool)
 */
static bool before_head(P* p, const Token* t) {
    if (t->type == TK_START && t->tag == T_html)
        return in_body(p, t);
    if (t->type == TK_START && t->tag == T_head) {
        set_ptr(&p->head, insert_tok(p, t));
        p->mode = M_IN_HEAD;
        return false;
    }
    if (t->type == TK_END && !end_is_head_body_html_br(t))
        return false;
    to_head(p);
    return true;
}

/**
 * Open a template, which may turn into a shadow root or patch a range.
 * @param p (P*)
 * @param t (const Token*)
 * @return (void)
 */
static void start_template(P* p, const Token* t) {
    fmt_marker(p);
    p->frameset_ok = false;
    p->mode        = M_IN_TEMPLATE;
    flush_text(p);
    Place at   = place_here(p);
    Element* e = make(p, NS_HTML, T_template, t->attrs, t->nattrs, at.parent);
    vec_push(&p->tmpls, (Tmpl){.e = e, .mode = M_IN_TEMPLATE, .ns = NS_HTML});
    stack_push(p, e);
    if (!template_prepare(p, e, at))
        insert_node(at, &e->n);
}

/**
 * Pops through the last <template>, whose contents may have left elements open.
 * @param p (P*)
 * @return (void)
 */
static void pop_template(P* p) {
    i32 i = stack_last(p, T_template);
    template_finish(p, p->stack.p[i].e);
    stack_pop_to(p, i);
    fmt_clear_to_marker(p);
    if (p->tmpls.n)
        p->tmpls.n--;
    reset_mode(p);
}

/**
 * Process a template end tag; ignored when none is open.
 * @param p (P*)
 * @return (void)
 */
static void end_template(P* p) {
    if (stack_last(p, T_template) < 0)
        return;
    while (cur(p)->cls & C_THOROUGH)
        stack_pop(p);
    pop_template(p);
}

/**
 * Process a token in the in head mode.
 * @param p (P*)
 * @param t (const Token*)
 * @return (bool)
 */
static bool in_head(P* p, const Token* t) {
    if (t->type == TK_START)
        switch (t->tag) {
        case T_html:
            return in_body(p, t);
        case T_base:
        case T_basefont:
        case T_bgsound:
        case T_link:
        case T_meta:
            insert_void(p, t);
            return false;
        case T_title:
            raw_element(p, t, S_RCDATA);
            return false;
        case T_noscript:
            if (p->scripting) {
                raw_element(p, t, S_RAWTEXT);
                return false;
            }
            insert_tok(p, t);
            p->mode = M_IN_HEAD_NOSCRIPT;
            return false;
        case T_noframes:
        case T_style:
            raw_element(p, t, S_RAWTEXT);
            return false;
        case T_script:
            raw_element(p, t, S_SCRIPT);
            return false;
        case T_template:
            start_template(p, t);
            return false;
        case T_head:
            return false;
        }
    if (t->type == TK_END)
        switch (t->tag) {
        case T_head:
            stack_pop(p);
            p->mode = M_AFTER_HEAD;
            return false;
        case T_template:
            end_template(p);
            return false;
        case T_body:
        case T_html:
        case T_br:
            break;
        default:
            return false;
        }
    stack_pop(p);
    p->mode = M_AFTER_HEAD;
    return true;
}

/**
 * Process a token in the in head noscript mode.
 * @param p (P*)
 * @param t (const Token*)
 * @return (bool)
 */
static bool in_head_noscript(P* p, const Token* t) {
    if (t->type == TK_START)
        switch (t->tag) {
        case T_html:
            return in_body(p, t);
        case T_basefont:
        case T_bgsound:
        case T_link:
        case T_meta:
        case T_noframes:
        case T_style:
            return in_head(p, t);
        case T_head:
        case T_noscript:
            return false;
        }
    if (t->type == TK_END) {
        if (t->tag == T_noscript) {
            stack_pop(p);
            p->mode = M_IN_HEAD;
            return false;
        }
        if (t->tag != T_br)
            return false;
    }
    stack_pop(p);
    p->mode = M_IN_HEAD;
    return true;
}

/**
 * Process a token in the after head mode.
 * @param p (P*)
 * @param t (const Token*)
 * @return (bool)
 */
static bool after_head(P* p, const Token* t) {
    if (t->type == TK_START)
        switch (t->tag) {
        case T_html:
            return in_body(p, t);
        case T_body:
            insert_tok(p, t);
            p->frameset_ok = false;
            p->mode        = M_IN_BODY;
            return false;
        case T_frameset:
            insert_tok(p, t);
            p->mode = M_IN_FRAMESET;
            return false;
        case T_base:
        case T_basefont:
        case T_bgsound:
        case T_link:
        case T_meta:
        case T_noframes:
        case T_script:
        case T_style:
        case T_template:
        case T_title: {
            Element* head = p->head;
            stack_push(p, head);
            in_head(p, t);
            i32 i = open_stack_find(p, head);
            if (i >= 0)
                stack_drop(p, i);
            return false;
        }
        case T_head:
            return false;
        }
    if (t->type == TK_END) {
        if (t->tag == T_template)
            return in_head(p, t);
        if (t->tag != T_body && t->tag != T_html && t->tag != T_br)
            return false;
    }
    to_body(p);
    return true;
}

/**
 * Set the attributes of a token that the element does not have yet.
 * @param e (Element*)
 * @param t (const Token*)
 * @return (void)
 */
static void add_missing_attrs(Element* e, const Token* t) {
    for (size_t i = 0; i < t->nattrs; i++)
        if (!el_has(e, t->attrs[i].name))
            el_set(e, t->attrs[i].name, t->attrs[i].value);
}

/**
 * Return the stack index of the body when it is the second open element, or -1.
 * @param p (const P*)
 * @return (i32)
 */
static i32 body_index(const P* p) {
    for (i32 i = 1; i <= top(p); i++)
        if (p->stack.p[i].e)
            return el_is(&p->stack.p[i].e->n, T_body) ? i : -1;
    return -1;
}

/**
 * Return the index of the topmost open h1 to h6, or -1.
 * @param p (const P*)
 * @return (i32)
 */
static i32 last_heading(const P* p) {
    static const Atom h[] = {T_h1, T_h2, T_h3, T_h4, T_h5, T_h6};
    i32 best              = -1;
    for (int i = 0; i < 6; i++) {
        i32 k = stack_last(p, h[i]);
        if (k > best)
            best = k;
    }
    return best;
}

/**
 * Open a list item with tag a or b, closing an open one first.
 * @param p (P*)
 * @param t (const Token*)
 * @param a (Atom)
 * @param b (Atom)
 * @return (void)
 */
static void start_list_item(P* p, const Token* t, Atom a, Atom b) {
    p->frameset_ok = false;
    i32 ia = stack_last(p, a), ib = stack_last(p, b), i = ia > ib ? ia : ib;
    if (i >= 0 && i >= cur(p)->near[B_LI_STOP]) {
        implied_end_tags(p, p->stack.p[i].e->tag);
        stack_pop_to(p, i);
    }
    close_p_in_button_scope(p);
    insert_tok(p, t);
}

/**
 * Insert a math or svg element, closed at once when self-closing.
 * @param p (P*)
 * @param t (const Token*)
 * @param ns (Namespace)
 * @param tag (Atom)
 * @return (void)
 */
static void start_foreign(P* p, const Token* t, Namespace ns, Atom tag) {
    insert_el(p, ns, tag, t->attrs, t->nattrs);
    if (t->self_closing)
        stack_pop(p);
}

/**
 * Tell whether the context element of a fragment is an HTML element with this tag.
 * @param p (const P*)
 * @param tag (Atom)
 * @return (bool)
 */
static bool ctx_is(const P* p, Atom tag) { return p->ctx && el_is(&p->ctx->n, tag); }

/**
 * Process a start tag in the in body mode.
 * @param p (P*)
 * @param t (const Token*)
 * @return (bool)
 */
static bool body_start(P* p, const Token* t) {
    switch (t->tag) {
    case T_html:
        if (stack_last(p, T_template) < 0)
            add_missing_attrs(p->stack.p[0].e, t);
        return false;
    case T_base:
    case T_basefont:
    case T_bgsound:
    case T_link:
    case T_meta:
    case T_noframes:
    case T_script:
    case T_style:
    case T_template:
    case T_title:
        return in_head(p, t);
    case T_body: {
        i32 b = body_index(p);
        if (b < 0 || stack_last(p, T_template) >= 0)
            return false;
        p->frameset_ok = false;
        add_missing_attrs(p->stack.p[b].e, t);
        return false;
    }
    case T_frameset: {
        i32 b = body_index(p);
        if (b < 0 || !p->frameset_ok)
            return false;
        node_remove(&p->stack.p[b].e->n);
        stack_pop_to(p, 1);
        insert_tok(p, t);
        p->mode = M_IN_FRAMESET;
        return false;
    }
    case T_address:
    case T_article:
    case T_aside:
    case T_blockquote:
    case T_center:
    case T_details:
    case T_dialog:
    case T_dir:
    case T_div:
    case T_dl:
    case T_fieldset:
    case T_figcaption:
    case T_figure:
    case T_footer:
    case T_header:
    case T_hgroup:
    case T_main:
    case T_menu:
    case T_nav:
    case T_ol:
    case T_p:
    case T_search:
    case T_section:
    case T_summary:
    case T_ul:
        close_p_in_button_scope(p);
        insert_tok(p, t);
        return false;
    case T_h1:
    case T_h2:
    case T_h3:
    case T_h4:
    case T_h5:
    case T_h6:
        close_p_in_button_scope(p);
        if (last_heading(p) == top(p))
            stack_pop(p);
        insert_tok(p, t);
        return false;
    case T_pre:
    case T_listing:
        close_p_in_button_scope(p);
        insert_tok(p, t);
        p->ignore_lf   = true;
        p->frameset_ok = false;
        return false;
    case T_form: {
        bool in_tmpl = in_template(p);
        if (p->form && !in_tmpl)
            return false;
        close_p_in_button_scope(p);
        Element* e = insert_tok(p, t);
        if (!in_tmpl)
            set_ptr(&p->form, e);
        return false;
    }
    case T_li:
        start_list_item(p, t, T_li, T_li);
        return false;
    case T_dd:
    case T_dt:
        start_list_item(p, t, T_dd, T_dt);
        return false;
    case T_plaintext:
        close_p_in_button_scope(p);
        insert_tok(p, t);
        p->tok.state = S_PLAINTEXT;
        return false;
    case T_button:
        if (in_scope_of(p, T_button, B_SCOPE)) {
            implied_end_tags(p, 0);
            pop_to_tag(p, T_button);
        }
        reconstruct(p);
        insert_tok(p, t);
        p->frameset_ok = false;
        return false;
    case T_a: {
        i32 f = fmt_last(p, T_a);
        if (f >= 0) {
            Element* old = p->fmt.p[f].e;
            pin(old);
            adoption_agency(p, T_a);
            if ((f = fmt_index(p, old)) >= 0)
                fmt_remove(p, (size_t)f);
            i32 s = open_stack_find(p, old);
            if (s >= 0)
                stack_drop(p, s);
            unpin(old);
        }
    }
    case T_b:
    case T_big:
    case T_code:
    case T_em:
    case T_font:
    case T_i:
    case T_s:
    case T_small:
    case T_strike:
    case T_strong:
    case T_tt:
    case T_u:
        reconstruct(p);
        insert_formatting(p, t);
        return false;
    case T_nobr:
        reconstruct(p);
        if (in_scope_of(p, T_nobr, B_SCOPE)) {
            adoption_agency(p, T_nobr);
            reconstruct(p);
        }
        insert_formatting(p, t);
        return false;
    case T_applet:
    case T_marquee:
    case T_object:
        reconstruct(p);
        insert_tok(p, t);
        fmt_marker(p);
        p->frameset_ok = false;
        return false;
    case T_table:
        if (p->doc->quirks != QUIRKS_YES)
            close_p_in_button_scope(p);
        insert_tok(p, t);
        p->frameset_ok = false;
        p->mode        = M_IN_TABLE;
        return false;
    case T_area:
    case T_br:
    case T_embed:
    case T_img:
    case T_keygen:
    case T_wbr:
        reconstruct(p);
        insert_void(p, t);
        p->frameset_ok = false;
        return false;
    case T_input:
        if (ctx_is(p, T_select))
            return false;
        if (in_scope_of(p, T_select, B_SCOPE))
            pop_to_tag(p, T_select);
        reconstruct(p);
        insert_void(p, t);
        if (!is_hidden_input(t))
            p->frameset_ok = false;
        return false;
    case T_param:
    case T_source:
    case T_track:
        insert_void(p, t);
        return false;
    case T_hr:
        close_p_in_button_scope(p);
        if (in_scope_of(p, T_select, B_SCOPE))
            implied_end_tags(p, 0);
        insert_void(p, t);
        p->frameset_ok = false;
        return false;
    case T_image: {
        Token img = *t;
        img.tag   = T_img;
        return body_start(p, &img);
    }
    case T_textarea:
        insert_tok(p, t);
        p->ignore_lf   = true;
        p->frameset_ok = false;
        text_mode(p, S_RCDATA);
        return false;
    case T_xmp:
        close_p_in_button_scope(p);
        reconstruct(p);
        p->frameset_ok = false;
        raw_element(p, t, S_RAWTEXT);
        return false;
    case T_iframe:
        p->frameset_ok = false;
        raw_element(p, t, S_RAWTEXT);
        return false;
    case T_noembed:
        raw_element(p, t, S_RAWTEXT);
        return false;
    case T_noscript:
        if (p->scripting) {
            raw_element(p, t, S_RAWTEXT);
            return false;
        }
        break;
    case T_select:
        if (ctx_is(p, T_select))
            return false;
        if (in_scope_of(p, T_select, B_SCOPE)) {
            pop_to_tag(p, T_select);
            return false;
        }
        reconstruct(p);
        insert_tok(p, t);
        p->frameset_ok = false;
        return false;
    case T_option:
    case T_optgroup:
        if (in_scope_of(p, T_select, B_SCOPE))
            implied_end_tags(p, t->tag == T_option ? T_optgroup : 0);
        else if (cur_is(p, T_option))
            stack_pop(p);
        break;
    case T_rb:
    case T_rtc:
    case T_rp:
    case T_rt:
        if (in_scope_of(p, T_ruby, B_SCOPE))
            implied_end_tags(p, t->tag == T_rp || t->tag == T_rt ? T_rtc : 0);
        insert_tok(p, t);
        return false;
    case T_math:
        reconstruct(p);
        start_foreign(p, t, NS_MATHML, T_math);
        return false;
    case T_svg:
        reconstruct(p);
        start_foreign(p, t, NS_SVG, T_svg);
        return false;
    case T_caption:
    case T_col:
    case T_colgroup:
    case T_frame:
    case T_head:
    case T_tbody:
    case T_td:
    case T_tfoot:
    case T_th:
    case T_thead:
    case T_tr:
        return false;
    }
    reconstruct(p);
    insert_tok(p, t);
    return false;
}

/**
 * Process an end tag in the in body mode.
 * @param p (P*)
 * @param t (const Token*)
 * @return (bool)
 */
static bool body_end(P* p, const Token* t) {
    Atom tag = t->tag;
    switch (tag) {
    case T_template:
        return in_head(p, t);
    case T_body:
    case T_html:
        if (!in_scope_of(p, T_body, B_SCOPE))
            return false;
        p->mode = M_AFTER_BODY;
        return tag == T_html;
    case T_applet:
    case T_marquee:
    case T_object:
    case T_address:
    case T_article:
    case T_aside:
    case T_blockquote:
    case T_button:
    case T_center:
    case T_details:
    case T_dialog:
    case T_dir:
    case T_div:
    case T_dl:
    case T_fieldset:
    case T_figcaption:
    case T_figure:
    case T_footer:
    case T_header:
    case T_hgroup:
    case T_listing:
    case T_main:
    case T_menu:
    case T_nav:
    case T_ol:
    case T_pre:
    case T_search:
    case T_section:
    case T_select:
    case T_summary:
    case T_ul:
        if (!in_scope_of(p, tag, B_SCOPE))
            return false;
        implied_end_tags(p, 0);
        pop_to_tag(p, tag);
        if (tag == T_applet || tag == T_marquee || tag == T_object)
            fmt_clear_to_marker(p);
        return false;
    case T_form:
        if (!in_template(p)) {
            Element* form = p->form;
            p->form       = NULL;
            i32 i         = form ? open_stack_find(p, form) : -1;
            if (i >= 0 && i >= cur(p)->near[B_SCOPE]) {
                implied_end_tags(p, 0);
                stack_drop(p, i);
            }
            unpin(form);
            return false;
        }
        if (!in_scope_of(p, T_form, B_SCOPE))
            return false;
        implied_end_tags(p, 0);
        pop_to_tag(p, T_form);
        return false;
    case T_p:
        if (!in_scope_of(p, T_p, B_BUTTON))
            insert_bare(p, T_p);
        close_p(p);
        return false;
    case T_li:
    case T_dd:
    case T_dt:
        if (!in_scope_of(p, tag, tag == T_li ? B_LIST : B_SCOPE))
            return false;
        implied_end_tags(p, tag);
        pop_to_tag(p, tag);
        return false;
    case T_h1:
    case T_h2:
    case T_h3:
    case T_h4:
    case T_h5:
    case T_h6: {
        i32 i = last_heading(p);
        if (i < 0 || i < cur(p)->near[B_SCOPE])
            return false;
        implied_end_tags(p, 0);
        stack_pop_to(p, i);
        return false;
    }
    case T_a:
    case T_b:
    case T_big:
    case T_code:
    case T_em:
    case T_font:
    case T_i:
    case T_nobr:
    case T_s:
    case T_small:
    case T_strike:
    case T_strong:
    case T_tt:
    case T_u:
        adoption_agency(p, tag);
        return false;
    case T_br:
        return body_start(p, &(Token){.type = TK_START, .tag = T_br});
    }
    any_other_end(p, tag);
    return false;
}

/**
 * Pop all open elements and end the parse.
 * @param p (P*)
 * @return (void)
 */
static void stop_parsing(P* p) {
    while (p->stack.n)
        stack_pop(p);
    p->done = true;
}

/**
 * Process a token in the in body mode.
 * @param p (P*)
 * @param t (const Token*)
 * @return (bool)
 */
static bool in_body(P* p, const Token* t) {
    if (t->type == TK_START)
        return body_start(p, t);
    if (t->type == TK_END)
        return body_end(p, t);
    if (p->tmpls.n && stack_last(p, T_template) >= 0) {
        pop_template(p);
        return true;
    }
    stop_parsing(p);
    return false;
}

/**
 * End a raw text element, running it when it is a script.
 * @param p (P*)
 * @param t (const Token*)
 * @return (bool)
 */
static bool text_token(P* p, const Token* t) {
    Element* e = cur(p)->e;
    if (t->type == TK_EOF && el_is(&e->n, T_script))
        e->n.already_started = e->n.parser_inserted = 1;
    bool script = t->type == TK_END && t->tag == T_script;
    pin(e);
    stack_pop(p);
    p->mode = p->orig;
    if (script)
        run_script(p, e);
    unpin(e);
    return t->type == TK_EOF;
}

/**
 * Process a token by the in body rules with foster parenting on.
 * @param p (P*)
 * @param t (const Token*)
 * @return (bool)
 */
static bool foster_body(P* p, const Token* t) {
    p->foster  = true;
    bool again = in_body(p, t);
    p->foster  = false;
    return again;
}

/**
 * Process a start tag in the in table mode.
 * @param p (P*)
 * @param t (const Token*)
 * @return (bool)
 */
static bool in_table_start(P* p, const Token* t) {
    switch (t->tag) {
    case T_caption:
        clear_to(p, T_table);
        fmt_marker(p);
        insert_tok(p, t);
        p->mode = M_IN_CAPTION;
        return false;
    case T_colgroup:
        clear_to(p, T_table);
        insert_tok(p, t);
        p->mode = M_IN_COLGROUP;
        return false;
    case T_col:
        clear_to(p, T_table);
        insert_bare(p, T_colgroup);
        p->mode = M_IN_COLGROUP;
        return true;
    case T_tbody:
    case T_tfoot:
    case T_thead:
        clear_to(p, T_table);
        insert_tok(p, t);
        p->mode = M_IN_TABLE_BODY;
        return false;
    case T_td:
    case T_th:
    case T_tr:
        clear_to(p, T_table);
        insert_bare(p, T_tbody);
        p->mode = M_IN_TABLE_BODY;
        return true;
    case T_table:
        if (!in_scope_of(p, T_table, B_TABLE))
            return false;
        pop_to_tag(p, T_table);
        reset_mode(p);
        return true;
    case T_style:
    case T_script:
    case T_template:
        return in_head(p, t);
    case T_input:
        if (!is_hidden_input(t))
            break;
        insert_void(p, t);
        return false;
    case T_form: {
        bool in_tmpl = in_template(p);
        if (p->form && !in_tmpl)
            return false;
        Element* e = insert_tok(p, t);
        if (!in_tmpl)
            set_ptr(&p->form, e);
        stack_pop(p);
        return false;
    }
    }
    return foster_body(p, t);
}

/**
 * Process a token in the in table mode.
 * @param p (P*)
 * @param t (const Token*)
 * @return (bool)
 */
static bool in_table(P* p, const Token* t) {
    if (t->type == TK_EOF)
        return in_body(p, t);
    if (t->type == TK_START)
        return in_table_start(p, t);
    if (t->type == TK_END)
        switch (t->tag) {
        case T_table:
            if (!in_scope_of(p, T_table, B_TABLE))
                return false;
            pop_to_tag(p, T_table);
            reset_mode(p);
            return false;
        case T_body:
        case T_caption:
        case T_col:
        case T_colgroup:
        case T_html:
        case T_tbody:
        case T_td:
        case T_tfoot:
        case T_th:
        case T_thead:
        case T_tr:
            return false;
        case T_template:
            return in_head(p, t);
        }
    return foster_body(p, t);
}

/**
 * Tell whether a tag is a part of a table other than the table itself.
 * @param tag (Atom)
 * @return (bool)
 */
static bool is_table_struct(Atom tag) {
    switch (tag) {
    case T_caption:
    case T_col:
    case T_colgroup:
    case T_tbody:
    case T_td:
    case T_tfoot:
    case T_th:
    case T_thead:
    case T_tr:
        return true;
    }
    return false;
}

/**
 * Process a token in the in caption mode.
 * @param p (P*)
 * @param t (const Token*)
 * @return (bool)
 */
static bool in_caption(P* p, const Token* t) {
    bool end = t->type == TK_END;
    if ((end && (t->tag == T_caption || t->tag == T_table)) ||
        (t->type == TK_START && is_table_struct(t->tag))) {
        if (!in_scope_of(p, T_caption, B_TABLE))
            return false;
        implied_end_tags(p, 0);
        pop_to_tag(p, T_caption);
        fmt_clear_to_marker(p);
        p->mode = M_IN_TABLE;
        return !(end && t->tag == T_caption);
    }
    if (end && (t->tag == T_body || t->tag == T_html || is_table_struct(t->tag)))
        return false;
    return in_body(p, t);
}

/**
 * Process a token in the in column group mode.
 * @param p (P*)
 * @param t (const Token*)
 * @return (bool)
 */
static bool in_colgroup(P* p, const Token* t) {
    if (t->type == TK_EOF)
        return in_body(p, t);
    if (t->type == TK_START)
        switch (t->tag) {
        case T_html:
            return in_body(p, t);
        case T_col:
            insert_void(p, t);
            return false;
        case T_template:
            return in_head(p, t);
        }
    if (t->type == TK_END) {
        if (t->tag == T_col)
            return false;
        if (t->tag == T_template)
            return in_head(p, t);
    }
    if (!cur_is(p, T_colgroup))
        return false;
    stack_pop(p);
    p->mode = M_IN_TABLE;
    return !(t->type == TK_END && t->tag == T_colgroup);
}

/**
 * Tell whether a tag is tbody, thead or tfoot.
 * @param t (Atom)
 * @return (bool)
 */
static bool is_section(Atom t) { return t == T_tbody || t == T_thead || t == T_tfoot; }

/**
 * Process a token in the in table body mode.
 * @param p (P*)
 * @param t (const Token*)
 * @return (bool)
 */
static bool in_table_body(P* p, const Token* t) {
    Atom g = t->tag;
    if (t->type == TK_START) {
        if (g == T_tr) {
            clear_to(p, T_tbody);
            insert_tok(p, t);
            p->mode = M_IN_ROW;
            return false;
        }
        if (g == T_th || g == T_td) {
            clear_to(p, T_tbody);
            insert_bare(p, T_tr);
            p->mode = M_IN_ROW;
            return true;
        }
    }
    if (t->type == TK_END && is_section(g)) {
        if (!in_scope_of(p, g, B_TABLE))
            return false;
        clear_to(p, T_tbody);
        stack_pop(p);
        p->mode = M_IN_TABLE;
        return false;
    }
    if ((t->type == TK_START &&
         (g == T_caption || g == T_col || g == T_colgroup || is_section(g))) ||
        (t->type == TK_END && g == T_table)) {
        if (!in_scope_of(p, T_tbody, B_TABLE) && !in_scope_of(p, T_thead, B_TABLE) &&
            !in_scope_of(p, T_tfoot, B_TABLE))
            return false;
        clear_to(p, T_tbody);
        stack_pop(p);
        p->mode = M_IN_TABLE;
        return true;
    }
    if (t->type == TK_END && (g == T_body || g == T_html || is_table_struct(g)))
        return false;
    return in_table(p, t);
}

/**
 * Process a token in the in row mode.
 * @param p (P*)
 * @param t (const Token*)
 * @return (bool)
 */
static bool in_row(P* p, const Token* t) {
    Atom g     = t->tag;
    bool start = t->type == TK_START, end = t->type == TK_END;
    if (start && (g == T_th || g == T_td)) {
        clear_to(p, T_tr);
        insert_tok(p, t);
        p->mode = M_IN_CELL;
        fmt_marker(p);
        return false;
    }
    if ((end && (g == T_tr || g == T_table || is_section(g))) || (start && is_table_struct(g))) {
        if (end && is_section(g) && !in_scope_of(p, g, B_TABLE))
            return false;
        if (!in_scope_of(p, T_tr, B_TABLE))
            return false;
        clear_to(p, T_tr);
        stack_pop(p);
        p->mode = M_IN_TABLE_BODY;
        return !(end && g == T_tr);
    }
    if (end && (g == T_body || g == T_html || is_table_struct(g)))
        return false;
    return in_table(p, t);
}

/**
 * Close the open td or th and return to the in row mode.
 * @param p (P*)
 * @return (void)
 */
static void close_cell(P* p) {
    implied_end_tags(p, 0);
    i32 td = stack_last(p, T_td), th = stack_last(p, T_th);
    if (td >= 0 || th >= 0)
        stack_pop_to(p, td > th ? td : th);
    fmt_clear_to_marker(p);
    p->mode = M_IN_ROW;
}

/**
 * Process a token in the in cell mode.
 * @param p (P*)
 * @param t (const Token*)
 * @return (bool)
 */
static bool in_cell(P* p, const Token* t) {
    Atom g = t->tag;
    if (t->type == TK_END) {
        if (g == T_td || g == T_th) {
            if (!in_scope_of(p, g, B_TABLE))
                return false;
            implied_end_tags(p, 0);
            pop_to_tag(p, g);
            fmt_clear_to_marker(p);
            p->mode = M_IN_ROW;
            return false;
        }
        if (g == T_table || g == T_tr || is_section(g)) {
            if (!in_scope_of(p, g, B_TABLE))
                return false;
            close_cell(p);
            return true;
        }
        if (g == T_body || g == T_html || is_table_struct(g))
            return false;
    }
    if (t->type == TK_START && is_table_struct(g)) {
        close_cell(p);
        return true;
    }
    return in_body(p, t);
}

/**
 * Process a token in the in template mode.
 * @param p (P*)
 * @param t (const Token*)
 * @return (bool)
 */
static bool in_template_mode(P* p, const Token* t) {
    if (t->type == TK_EOF)
        return in_body(p, t);
    if (t->type == TK_END)
        return t->tag == T_template ? in_head(p, t) : false;
    Mode m = M_IN_BODY;
    switch (t->tag) {
    case T_base:
    case T_basefont:
    case T_bgsound:
    case T_link:
    case T_meta:
    case T_noframes:
    case T_script:
    case T_style:
    case T_template:
    case T_title:
        return in_head(p, t);
    case T_caption:
    case T_colgroup:
    case T_tbody:
    case T_tfoot:
    case T_thead:
        m = M_IN_TABLE;
        break;
    case T_col:
        m = M_IN_COLGROUP;
        break;
    case T_tr:
        m = M_IN_TABLE_BODY;
        break;
    case T_td:
    case T_th:
        m = M_IN_ROW;
        break;
    }
    if (p->tmpls.n)
        vec_last(&p->tmpls).mode = m;
    p->mode = m;
    return true;
}

/**
 * Process a token in the after body and after after body modes.
 * @param p (P*)
 * @param t (const Token*)
 * @return (bool)
 */
static bool after_body(P* p, const Token* t) {
    if (t->type == TK_EOF) {
        stop_parsing(p);
        return false;
    }
    if (t->type == TK_START && t->tag == T_html)
        return in_body(p, t);
    if (t->type == TK_END && t->tag == T_html && p->mode == M_AFTER_BODY) {
        if (!p->frag)
            p->mode = M_AFTER_AFTER_BODY;
        return false;
    }
    p->mode = M_IN_BODY;
    return true;
}

/**
 * Process a token in the in frameset and after frameset modes.
 * @param p (P*)
 * @param t (const Token*)
 * @return (bool)
 */
static bool frameset_modes(P* p, const Token* t) {
    if (t->type == TK_EOF) {
        stop_parsing(p);
        return false;
    }
    if (t->type == TK_START) {
        if (t->tag == T_html)
            return in_body(p, t);
        if (t->tag == T_noframes)
            return in_head(p, t);
        if (p->mode != M_IN_FRAMESET)
            return false;
        if (t->tag == T_frameset)
            insert_tok(p, t);
        if (t->tag == T_frame)
            insert_void(p, t);
        return false;
    }
    if (p->mode == M_AFTER_FRAMESET && t->tag == T_html)
        p->mode = M_AFTER_AFTER_FRAMESET;
    if (p->mode == M_IN_FRAMESET && t->tag == T_frameset && top(p) > 0) {
        stack_pop(p);
        if (!p->frag && !cur_is(p, T_frameset))
            p->mode = M_AFTER_FRAMESET;
    }
    return false;
}

/**
 * Process a token by the insertion mode until it is used up.
 * @param p (P*)
 * @param t (const Token*)
 * @return (void)
 */
static void html_token(P* p, const Token* t) {
    for (bool again = true; again && !p->done;) {
        switch (p->mode) {
        case M_INITIAL:
            no_doctype(p);
            break;
        case M_BEFORE_HTML:
            again = before_html(p, t);
            break;
        case M_BEFORE_HEAD:
            again = before_head(p, t);
            break;
        case M_IN_HEAD:
            again = in_head(p, t);
            break;
        case M_IN_HEAD_NOSCRIPT:
            again = in_head_noscript(p, t);
            break;
        case M_AFTER_HEAD:
            again = after_head(p, t);
            break;
        case M_IN_BODY:
            again = in_body(p, t);
            break;
        case M_TEXT:
            again = text_token(p, t);
            break;
        case M_TABLE_TEXT:
            end_table_text(p);
            break;
        case M_IN_TABLE:
            again = in_table(p, t);
            break;
        case M_IN_CAPTION:
            again = in_caption(p, t);
            break;
        case M_IN_COLGROUP:
            again = in_colgroup(p, t);
            break;
        case M_IN_TABLE_BODY:
            again = in_table_body(p, t);
            break;
        case M_IN_ROW:
            again = in_row(p, t);
            break;
        case M_IN_CELL:
            again = in_cell(p, t);
            break;
        case M_IN_TEMPLATE:
            again = in_template_mode(p, t);
            break;
        case M_AFTER_BODY:
        case M_AFTER_AFTER_BODY:
            again = after_body(p, t);
            break;
        case M_IN_FRAMESET:
        case M_AFTER_FRAMESET:
        case M_AFTER_AFTER_FRAMESET:
            again = frameset_modes(p, t);
            break;
        }
    }
}

/**
 * Tell whether a tag ends foreign content.
 * @param t (const Token*)
 * @return (bool)
 */
static bool breaks_out(const Token* t) {
    if (t->type == TK_END)
        return t->tag == T_br || t->tag == T_p;
    switch (t->tag) {
    case T_b:
    case T_big:
    case T_blockquote:
    case T_body:
    case T_br:
    case T_center:
    case T_code:
    case T_dd:
    case T_div:
    case T_dl:
    case T_dt:
    case T_em:
    case T_embed:
    case T_h1:
    case T_h2:
    case T_h3:
    case T_h4:
    case T_h5:
    case T_h6:
    case T_head:
    case T_hr:
    case T_i:
    case T_img:
    case T_li:
    case T_listing:
    case T_menu:
    case T_meta:
    case T_nobr:
    case T_ol:
    case T_p:
    case T_pre:
    case T_ruby:
    case T_s:
    case T_small:
    case T_span:
    case T_strong:
    case T_strike:
    case T_sub:
    case T_sup:
    case T_table:
    case T_tt:
    case T_u:
    case T_ul:
    case T_var:
        return true;
    case T_font:
        return tok_attr(t, A_color) || tok_attr(t, A_face) || tok_attr(t, A_size);
    }
    return false;
}

/**
 * Process a tag by the rules for foreign content.
 * @param p (P*)
 * @param t (const Token*)
 * @return (void)
 */
static void foreign_token(P* p, const Token* t) {
    Element* c = cur(p)->e;
    if (breaks_out(t)) {
        i32 i = top(p);
        while (!p->stack.p[i].e || !(p->stack.p[i].cls & (C_HTML | C_MATH_TEXT | C_HTML_POINT)))
            i--;
        if (el_is(&p->stack.p[i].e->n, T_template) && parser_ns(p, p->stack.p[i].e) != NS_HTML)
            return;
        stack_pop_to(p, i + 1);
        html_token(p, t);
        return;
    }
    if (t->type == TK_START) {
        Namespace ns = parser_ns(p, adjusted_current(p).e);
        Element* e = insert_el(p, ns, ns == NS_SVG ? svg_tag(t->tag) : t->tag, t->attrs, t->nattrs);
        if (!t->self_closing)
            return;
        pin(e);
        stack_pop(p);
        if (ns == NS_SVG && t->tag == T_script)
            run_script(p, e);
        unpin(e);
        return;
    }
    if (t->tag == T_script && el_is_svg(&c->n, T_script)) {
        pin(c);
        stack_pop(p);
        run_script(p, c);
        unpin(c);
        return;
    }
    i32 h = cur(p)->near[B_HTML], match = stack_last_foreign(p, t->tag);
    if (h != top(p) && match > h) {
        stack_pop_to(p, match);
        return;
    }
    if (el_is(&p->stack.p[h].e->n, T_template)) {
        if (t->tag == T_template)
            in_head(p, t);
        return;
    }
    if (h != top(p))
        html_token(p, t);
}

/**
 * Tell whether the rules for foreign content apply to a token.
 * @param p (P*)
 * @param t (const Token*)
 * @return (bool)
 */
static bool use_foreign_rules(P* p, const Token* t) {
    if (t->type == TK_EOF || !in_foreign(p))
        return false;
    if (t->type != TK_START)
        return true;
    Open a = adjusted_current(p);
    if (a.cls & C_MATH_TEXT && !str_eq(atom_str(t->tag), S("mglyph")) &&
        !str_eq(atom_str(t->tag), S("malignmark")))
        return false;
    if (a.cls & C_ANNOTATION && t->tag == T_svg)
        return false;
    return !(a.cls & C_HTML_POINT);
}

/**
 * Receive a token from the tokenizer and dispatch it.
 * @param ud (void*)
 * @param t (const Token*)
 * @return (void)
 */
static void on_token(void* ud, const Token* t) {
    P* p = ud;
    if (p->dead || p->done)
        return;
    flush_text(p);
    p->ignore_lf = false;
    end_table_text(p);
    if (t->type == TK_DOCTYPE) {
        if (p->mode == M_INITIAL)
            doctype(p, t);
        return;
    }
    bool foreign = use_foreign_rules(p, t);
    if (t->type == TK_COMMENT || t->type == TK_PI) {
        Place at = {&p->doc->n, NULL};
        if (!foreign && p->mode == M_AFTER_BODY)
            at = place_in(p, p->stack.p[0].e);
        else if (foreign || (p->mode > M_BEFORE_HTML && p->mode < M_AFTER_AFTER_BODY))
            at = place_here(p);
        insert_node(at, t->type == TK_PI ? pi_new(at.parent->doc, t->name, t->data)
                                         : comment_new(at.parent->doc, t->data));
        return;
    }
    if (foreign)
        foreign_token(p, t);
    else
        html_token(p, t);
}

/**
 * Allocate a parser with its tokenizer; h may be NULL.
 * @param d (Document*)
 * @param h (const HtmlParserHooks*)
 * @param scripting (bool)
 * @return (P*)
 */
static P* parser_new(Document* d, const HtmlParserHooks* h, bool scripting) {
    P* p   = xcalloc(1, sizeof *p);
    p->doc = d;
    if (h)
        p->hooks = *h;
    p->scripting   = scripting;
    p->frameset_ok = true;
    p->write_seg = p->ext_seg = -1;
    tok_init(&p->tok, (TokSink){p, on_chars, on_token, in_foreign});
    while (p->tags.n <= T_view)
        vec_push(&p->tags, (IdxList){0});
    return p;
}

/**
 * Create a parser that fills d; hooks are copied. Free it with html_parser_free.
 * @param d (Document*)
 * @param h (const HtmlParserHooks*)
 * @param scripting (bool)
 * @return (HtmlParser*)
 */
HtmlParser* html_parser_new(Document* d, const HtmlParserHooks* h, bool scripting) {
    P* p            = parser_new(d, h, scripting);
    p->allow_shadow = !d->no_declarative_shadow;
    d->scripting    = scripting;
    return p;
}

/**
 * Unpin all nodes and free the parser.
 * @param p (P*)
 * @return (void)
 */
static void release(P* p) {
    p->hooks = (HtmlParserHooks){0};
    p->text.n ? (unpin(p->text_at.parent), unpin(p->text_at.before)) : (void)0;
    while (p->tmpls.n) {
        Tmpl m = vec_pop(&p->tmpls);
        unpin(m.target);
        unpin(m.start);
        unpin(m.end);
    }
    while (p->stack.n)
        stack_pop(p);
    while (p->fmt.n)
        fmt_remove(p, p->fmt.n - 1);
    unpin(p->head);
    unpin(p->form);
    tok_free(&p->tok);
    vec_free(&p->stack);
    for (size_t i = 0; i < p->tags.n; i++)
        vec_free(&p->tags.p[i]);
    vec_free(&p->tags);
    amap_free(&p->html_tids);
    amap_free(&p->foreign_tids);
    vec_free(&p->fmt);
    vec_free(&p->tmpls);
    buf_free(&p->text);
    buf_free(&p->table_text);
    free(p);
}

/**
 * Inside a hook (document.open from a script) the callers up the stack still use p; the outermost
 * pump frees it.
 * @param p (HtmlParser*)
 * @return (void)
 */
void html_parser_free(HtmlParser* p) {
    if (!p)
        return;
    p->dead     = true;
    p->tok.stop = true;
    if (!p->tok.depth && !p->hook_depth)
        release(p);
}

/**
 * Run the tokenizer as far as possible, and the end of input once everything is read.
 * @param p (P*)
 * @return (void)
 */
static void pump(P* p) {
    if (p->done || p->dead)
        return;
    p->tok.stop = blocked(p);
    p->tok.depth++;
    tok_run(&p->tok);
    p->tok.depth--;
    if (p->eof && !blocked(p) && !p->hook_depth && !p->tok.depth && p->ext_seg < 0 &&
        tok_at_end(&p->tok)) {
        p->eof = false;
        p->tok.depth++;
        tok_eof(&p->tok);
        p->tok.depth--;
        p->done = true;
    }
    if (!p->dead)
        flush_text(p);
    if (p->dead && !p->tok.depth && !p->hook_depth)
        release(p);
}

/**
 * Parse more UTF-8 input; ignored after the end.
 * @param p (HtmlParser*)
 * @param s (Str)
 * @return (void)
 */
void html_parser_feed(HtmlParser* p, Str s) {
    if (p->done || p->dead)
        return;
    tok_feed(&p->tok, s);
    pump(p);
}

/**
 * Tell the parser that the input is complete.
 * @param p (HtmlParser*)
 * @return (void)
 */
void html_parser_finish(HtmlParser* p) {
    if (!p->done && !p->dead) {
        p->eof = true;
        pump(p);
    }
}

/**
 * Insert text at the insertion point, as document.write does.
 * @param p (HtmlParser*)
 * @param s (Str)
 * @return (void)
 */
void html_parser_write(HtmlParser* p, Str s) {
    if (p->done || p->dead)
        return;
    if (!p->hook_depth && p->pauses && p->ext_seg < 0) {
        p->ext_pauses = p->pauses;
        p->ext_seg = p->write_seg = open_segment(p);
    }
    if (p->write_seg >= 0)
        buf_puts(&p->tok.segs.p[p->write_seg].b, s);
    else
        tok_feed(&p->tok, s);
    if (!blocked(p))
        pump(p);
}

/**
 * Continue after a script that paused the parser has run.
 * @param p (HtmlParser*)
 * @return (void)
 */
void html_parser_resume(HtmlParser* p) {
    if (p->done || p->dead || !p->pauses)
        return;
    if (p->ext_seg >= 0) {
        p->tok.segs.p[p->ext_seg].open = false;
        p->ext_seg = p->write_seg = -1;
        p->ext_pauses             = 0;
    }
    p->pauses--;
    pump(p);
}

/**
 * Tell whether the whole document has been parsed.
 * @param p (const HtmlParser*)
 * @return (bool)
 */
bool html_parser_done(const HtmlParser* p) { return p->done; }

/**
 * Return the current node, or NULL when no element is open.
 * @param p (const HtmlParser*)
 * @return (Element*)
 */
Element* html_parser_current(const HtmlParser* p) {
    return p->stack.n ? vec_last(&p->stack).e : NULL;
}

/**
 * Return the 1-based line of the input that was reached.
 * @param p (HtmlParser*)
 * @return (int)
 */
int html_parser_line(HtmlParser* p) { return (int)MIN(tok_line(&p->tok), (u32)INT_MAX); }

/**
 * Parse a complete document into d without hooks.
 * @param d (Document*)
 * @param s (Str)
 * @param scripting (bool)
 * @return (void)
 */
void html_parse(Document* d, Str s, bool scripting) {
    HtmlParser* p = html_parser_new(d, NULL, scripting);
    html_parser_feed(p, s);
    html_parser_finish(p);
    html_parser_free(p);
}

/**
 * Parse s as the content of ctx (may be NULL) into a new fragment.
 * @param d (Document*)
 * @param ctx (Element*)
 * @param s (Str)
 * @param scripting (bool)
 * @param declarative_shadow (bool)
 * @return (Node*)
 */
Node* html_parse_fragment(Document* d, Element* ctx, Str s, bool scripting,
                          bool declarative_shadow) {
    P* p            = parser_new(d, NULL, scripting);
    p->allow_shadow = declarative_shadow;
    p->frag         = fragment_new(d);
    p->frag->pins++;
    Element* root = el_new(d, NS_HTML, T_html);
    stack_push(p, root);
    p->ctx = ctx;
    if (ctx) {
        ctx->n.pins++;
        p->ctx_cls = tree_class(ctx);
        if (ctx->ns == NS_HTML)
            switch (ctx->tag) {
            case T_title:
            case T_textarea:
                p->tok.state = S_RCDATA;
                break;
            case T_style:
            case T_xmp:
            case T_iframe:
            case T_noembed:
            case T_noframes:
                p->tok.state = S_RAWTEXT;
                break;
            case T_script:
                p->tok.state = S_SCRIPT;
                break;
            case T_noscript:
                if (scripting)
                    p->tok.state = S_RAWTEXT;
                break;
            case T_plaintext:
                p->tok.state = S_PLAINTEXT;
                break;
            case T_template:
                vec_push(&p->tmpls, (Tmpl){.mode = M_IN_TEMPLATE, .ns = NS_HTML});
                break;
            }
        reset_mode(p);
        for (Node* n = &ctx->n; n && !p->form; n = n->parent)
            if (el_is(n, T_form))
                set_ptr(&p->form, (Element*)n);
    } else
        p->mode = M_IN_BODY;
    html_parser_feed(p, s);
    html_parser_finish(p);
    Node* f = p->frag;
    html_parser_free(p);
    f->pins--;
    if (ctx)
        ctx->n.pins--;
    dom_free_tree(&root->n);
    return f;
}
