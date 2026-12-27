#include "aria.h"
#include "input.h"
#include "far.h"

/**
 * Parse an integer by the HTML rules, clamped to 32 bits; false when there is none.
 * @param s (Str)
 * @param out (int*)
 * @return (bool)
 */
static bool parse_int(Str s, int* out) {
    s        = str_trim(s);
    size_t i = 0;
    i64 v    = 0;
    bool neg = s.n && s.p[0] == '-';
    if (s.n && (s.p[0] == '-' || s.p[0] == '+'))
        i++;
    size_t from = i;
    for (; i < s.n && ch_digit(s.p[i]); i++)
        if (v < INT32_MAX)
            v = v * 10 + (s.p[i] - '0');
    *out = (int)CLAMP(neg ? -v : v, (i64)INT32_MIN, (i64)INT32_MAX);
    return i > from;
}

/**
 * Read contenteditable: 1 true, 2 plaintext-only, 0 false, -1 not said.
 * @param e (const Element*)
 * @return (int)
 */
static int editable_here(const Element* e) {
    if (e->ns != NS_HTML)
        return -1;
    Attr* a = el_attr(e, A_contenteditable);
    if (!a)
        return -1;
    return !a->value.n || str_ieq(a->value, S("true")) ? 1
           : str_ieq(a->value, S("plaintext-only"))    ? 2
           : str_ieq(a->value, S("false"))             ? 0
                                                       : -1;
}

/**
 * Return the outermost editable element around n, the body in design mode, or NULL.
 * @param n (Node*)
 * @return (Element*)
 */
Element* editing_host(Node* n) {
    Element* host = NULL;
    for (; n; n = n->parent) {
        if (n->type == NODE_DOCUMENT) {
            if (control_hooks.design_mode && control_hooks.design_mode((Document*)n))
                return doc_body((Document*)n);
            break;
        }
        int s = is_el(n) ? editable_here((Element*)n) : -1;
        if (s == 0)
            break;
        if (s > 0)
            host = (Element*)n;
    }
    return host;
}

/**
 * Tell whether an editing host takes plain text only.
 * @param h (const Element*)
 * @return (bool)
 */
bool host_plain(const Element* h) { return editable_here(h) == 2; }

/**
 * Find where typed text goes, a field or an editing host; false when it goes nowhere.
 * @param v (View*)
 * @param field (Element**)
 * @param host (Element**)
 * @return (bool)
 */
bool typing_in(View* v, Element** field, Element** host) {
    Element* f = v->focus;
    if (field)
        *field = NULL;
    if (host)
        *host = NULL;
    if (f && control_is_text(control_type(f))) {
        if (field)
            *field = f;
        return true;
    }
    if (f && control_type(f) != CTL_NONE)
        return false;
    Element* h = v->caret.node ? editing_host(v->caret.node) : NULL;
    if (!h && f)
        h = editing_host(&f->n);
    if (!h || (f && !node_contains(&h->n, &f->n) && !node_contains(&f->n, &h->n)))
        return false;
    if (!f && !(control_hooks.design_mode && control_hooks.design_mode(v->doc)))
        return false;
    if (host)
        *host = h;
    return true;
}

/**
 * Return the topmost modal dialog of a page, outside of which nothing can be reached.
 * @param p (Page*)
 * @return (Element*) or NULL
 */
Element* aria_modal(Page* p) {
    Ui* u = p->v ? ui_of(p->v) : NULL;
    return u && u->modals.n ? vec_last(&u->modals) : NULL;
}

/**
 * Tell whether e is inert: by attribute, or outside of the topmost modal dialog.
 * @param v (View*)
 * @param e (Element*)
 * @return (bool)
 */
bool is_inert(View* v, Element* e) {
    Ui* u          = ui_of(v);
    Element* modal = u->modals.n ? vec_last(&u->modals) : NULL;
    for (Node* n = &e->n; n; n = flat_up(n)) {
        if (is_el(n) && ((Element*)n)->ns == NS_HTML && el_has((Element*)n, A_inert))
            return true;
        if (n == (modal ? &modal->n : NULL))
            return false;
    }
    return modal != NULL;
}

/**
 * Tell whether an element is visible enough to have the focus; an area always is.
 * @param e (Element*)
 * @return (bool)
 */
static bool rendered(Element* e) {
    if (el_is(&e->n, T_area))
        return true;
    Box* b = box_of(&e->n);
    return b && b->cs && b->cs->visibility == VIS_VISIBLE;
}

/**
 * Tell whether e is the first summary of its details element.
 * @param e (const Element*)
 * @return (bool)
 */
bool aria_summary(const Element* e) {
    if (!el_is(&e->n, T_summary) || !el_is(e->n.parent, T_details))
        return false;
    for (Node* n = e->n.parent->first; n; n = n->next)
        if (el_is(n, T_summary))
            return n == &e->n;
    return false;
}

/**
 * Focusable, apart from being rendered. *tab: its place in the tab order, < 0 for none.
 * @param e (const Element*)
 * @param tab (int*)
 * @return (bool)
 */
static bool focus_kind(const Element* e, int* tab) {
    bool d = false;
    if (e->ns == NS_HTML)
        switch (e->tag) {
        case T_a:
        case T_area:
            d = el_has(e, A_href);
            break;
        case T_button:
        case T_select:
        case T_textarea:
            d = !sel_is_disabled(e);
            if (!d)
                return false;
            break;
        case T_input:
            if (sel_is_disabled(e) || control_type(e) == CTL_HIDDEN)
                return false;
            d = true;
            break;
        case T_iframe:
        case T_object:
        case T_embed:
            d = true;
            break;
        case T_audio:
        case T_video:
            d = el_has(e, A_controls);
            break;
        case T_summary:
            d = aria_summary(e);
            break;
        default:
            break;
        }
    else if (el_is_svg(&e->n, T_a))
        d = el_has(e, A_href) || el_has(e, A_xlink_href);
    if (editable_here(e) > 0 && !(is_el(e->n.parent) && editing_host(e->n.parent)))
        d = true;
    int t;
    if (parse_int(el_get(e, A_tabindex), &t)) {
        *tab = t;
        return true;
    }
    *tab = d ? 0 : -1;
    return d || (el_is(&e->n, T_dialog) && el_has(e, A_open));
}

/**
 * Tell whether an element can have the focus once it is rendered.
 * @param e (const Element*)
 * @return (bool)
 */
bool aria_focusable(const Element* e) {
    int tab;
    return focus_kind(e, &tab);
}

/**
 * Tell whether e can have the focus now; by_tab also asks for a place in the tab order.
 * @param v (View*)
 * @param e (Element*)
 * @param by_tab (bool)
 * @return (bool)
 */
bool focusable(View* v, Element* e, bool by_tab) {
    int t;
    if (!e || !e->n.in_document || e->n.doc != v->doc || !focus_kind(e, &t) || (by_tab && t < 0))
        return false;
    return rendered(e) && !is_inert(v, e);
}

/**
 * Tell whether e can have the focus, after bringing the rendering up to date.
 * @param p (Page*)
 * @param e (Element*)
 * @param by_tab (bool)
 * @return (bool)
 */
bool page_is_focusable(Page* p, Element* e, bool by_tab) {
    if (!p || p->dead)
        return false;
    page_update_rendering(p);
    return live(p->v) && focusable(p->v, e, by_tab);
}

/**
 * Tell whether e is a shadow host that passes the focus on into its tree.
 * @param e (const Element*)
 * @return (bool)
 */
static bool delegates(const Element* e) {
    return e->shadow && ((ShadowRoot*)e->shadow)->delegates_focus;
}

/**
 * HTML "get the focusable area", without the parts about click focusability of scrollbars.
 * @param v (View*)
 * @param e (Element*)
 * @param how (FocusHow)
 * @return (Element*)
 */
Element* focus_target(View* v, Element* e, FocusHow how) {
    if (!e)
        return NULL;
    if (how == FOCUS_MOUSE && el_is(&e->n, T_dialog) && !el_has(e, A_tabindex))
        return NULL;
    if (!delegates(e))
        return focusable(v, e, false) ? e : NULL;
    if (v->focus)
        for (Node* n = &v->focus->n; n; n = flat_up(n))
            if (n == &e->n)
                return v->focus;
    Element* first = NULL;
    for (Node* n = e->shadow; n; n = node_next(n, e->shadow)) {
        if (!is_el(n))
            continue;
        Element *x = (Element*)n, *t = delegates(x)                        ? focus_target(v, x, how)
                                       : focusable(v, x, how == FOCUS_KEY) ? x
                                                                           : NULL;
        if (!t)
            continue;
        if (el_has(x, A_autofocus))
            return t;
        if (!first)
            first = t;
    }
    return first;
}

/**
 * Return the element that focus() on e would focus, or NULL.
 * @param p (Page*)
 * @param e (Element*)
 * @return (Element*)
 */
Element* page_focus_target(Page* p, Element* e) {
    if (!p || p->dead || !e)
        return NULL;
    page_update_rendering(p);
    return live(p->v) ? focus_target(p->v, e, FOCUS_SCRIPT) : NULL;
}

/**
 * Return the nearest element at or above n that a click focuses, or NULL.
 * @param v (View*)
 * @param n (Node*)
 * @return (Element*)
 */
Element* focus_around(View* v, Node* n) {
    for (; n; n = flat_up(n)) {
        if (!is_el(n))
            continue;
        Element* t = focus_target(v, (Element*)n, FOCUS_MOUSE);
        if (t)
            return t;
        Element* h = editing_host(n);
        if (h && focusable(v, h, false))
            return h;
    }
    return NULL;
}

/**
 * Tell whether a label can be for an element.
 * @param e (const Element*)
 * @return (bool)
 */
static bool labelable(const Element* e) {
    ControlType t = control_type(e);
    if (t > CTL_HIDDEN && t != CTL_OPTION)
        return true;
    return e->ns == NS_HTML && (e->tag == T_meter || e->tag == T_progress || e->tag == T_output);
}

/**
 * Return the element a label is for, or NULL when it has none.
 * @param l (Element*)
 * @return (Element*)
 */
Element* label_control(Element* l) {
    bool named = el_has(l, A_for);
    Atom f     = named ? atom_find(el_get(l, A_for)) : 0;
    Node* root = named ? node_root(&l->n) : &l->n;
    if (named && !f)
        return NULL;
    Element* hit = NULL;
    if (f && root->type == NODE_DOCUMENT)
        hit = doc_by_id((Document*)root, f);
    else
        for (Node* n = node_next(root, root); n && !hit; n = node_next(n, root)) {
            Element* e = as_el(n);
            if (e && e->ns == NS_HTML && (f ? e->id == f : labelable(e)))
                hit = e;
        }
    if (!hit)
        return NULL;
    bool custom = hit->ns == NS_HTML && str_find_ch(atom_str(hit->tag), '-') > 0;
    return custom || labelable(hit) ? hit : NULL;
}

/**
 * Return the innermost page of the tab that holds the focus; NULL for a dead page.
 * @param p (Page*)
 * @return (Page*)
 */
Page* page_with_focus(Page* p) { return !p || p->dead ? NULL : focused_view(root_of(p))->p; }

/**
 * Return the focused element of a page, which may be a frame, or NULL.
 * @param p (Page*)
 * @return (Element*)
 */
Element* page_focused(Page* p) { return p->v ? p->v->focus : NULL; }

/**
 * Return the innermost document on the chain of focused frames of a tab.
 * @param top (Page*)
 * @return (View*)
 */
View* focused_view(Page* top) {
    View* v = top->v;
    for (int i = 0; i < MAX_FRAME_DEPTH && v && v->focus; i++) {
        Page* k = page_of_frame(v->focus);
        if (!k || !live(k->v))
            break;
        v = k->v;
    }
    return v;
}

/**
 * Set or clear :focus-within on e and all its flat tree ancestors.
 * @param e (Element*)
 * @param on (bool)
 * @return (void)
 */
static void set_within(Element* e, bool on) {
    for (Node* n = &e->n; n; n = flat_parent(n))
        if (is_el(n))
            el_set_state((Element*)n, EL_FOCUS_WITHIN, on);
}

/**
 * moveBefore() has taken a tree out of the page, or put it in again: :focus-within goes along with
 * the focus if that is in there.
 * @param v (View*)
 * @param n (Node*) the root of the tree
 * @param parent (Node*) it had, or NULL: it is in again
 * @return (void)
 */
void focus_moved(View* v, Node* n, Node* parent) {
    Node* x = v->focus ? &v->focus->n : NULL;
    while (x && x != n)
        x = flat_up(x);
    if (!x)
        return;
    if (!parent)
        set_within(v->focus, true);
    for (; parent; parent = flat_up(parent))
        if (is_el(parent))
            el_set_state((Element*)parent, EL_FOCUS_WITHIN, false);
}

/**
 * Fire a focus event at t with other as its relatedTarget.
 * @param v (View*)
 * @param t (Element*)
 * @param other (Element*)
 * @param type (const char*)
 * @param bubbles (bool)
 * @return (void)
 */
static void focus_event(View* v, Element* t, Element* other, const char* type, bool bubbles) {
    if (!live(v) || !v->web)
        return;
    JSContext* cx = web_context(v->web);
    JSValue o = js_object(cx), *r = js_root(js_runtime(cx), o);
    js_set(cx, o, S("relatedTarget"), web_wrap_node(v->web, other ? &other->n : NULL));
    web_dispatch_custom(v->web, &t->n, S("FocusEvent"), str_c(type),
                        (EventInit){.bubbles = bubbles, .composed = true}, o);
    js_unroot(js_runtime(cx), r);
}

/**
 * Tell whether the window of a tab has the focus of the system.
 * @param top (Page*)
 * @return (bool)
 */
static bool window_active(Page* top) { return top->focused; }

/**
 * Takes the state away, fires change, blur, focusout.
 * @param v (View*)
 * @param to (Element*)
 * @param events (bool)
 * @return (void)
 */
static void unfocus(View* v, Element* to, bool events) {
    Element* old = v->focus;
    if (!old)
        return;
    keep(old);
    if (events)
        field_blurred(v, old);
    if (live(v) && v->focus == old) {
        v->focus         = NULL;
        v->focus_visible = false;
        set_within(old, false);
        el_set_state(old, EL_FOCUS | EL_FOCUS_VISIBLE, false);
        if (events) {
            focus_event(v, old, to, "blur", false);
            if (live(v) && v->focus == NULL)
                focus_event(v, old, to, "focusout", true);
        }
    }
    drop(old);
}

/**
 * The state of frames that no longer have the focus: everything outside of the chain of v.
 * @param p (Page*)
 * @param v (View*)
 * @param to (Element*)
 * @return (void)
 */
static void unfocus_others(Page* p, View* v, Element* to) {
    if (!live(p->v))
        return;
    bool on_path = false;
    for (Page* q = v->p; q; q = is_inner(q) ? q->parent : NULL)
        on_path |= q == p;
    ViewList kids = {0};
    for (size_t i = 0; i < p->frames.n; i++)
        vec_push(&kids, p->frames.p[i]->v);
    for (size_t i = 0; i < kids.n; i++)
        if (live(kids.p[i]) && kids.p[i] != v)
            unfocus_others(kids.p[i]->p, v, to);
    vec_free(&kids);
    if (!on_path && live(p->v) && p->v->focus) {
        unfocus(p->v, NULL, true);
    }
}

/**
 * Tell whether focusing e shows a ring: text fields always, others by how it came.
 * @param v (View*)
 * @param e (Element*)
 * @param how (FocusHow)
 * @return (bool)
 */
static bool wants_ring(View* v, Element* e, FocusHow how) {
    if (typing_in(v, NULL, NULL) || control_is_text(control_type(e)) || editing_host(&e->n) == e)
        return true;
    return how == FOCUS_KEY || (how == FOCUS_SCRIPT && pointer_of(v->p)->keyboard);
}

static void focus_frames(View* v);
static void settle_popup(Page* top, Element* e);

/**
 * Give the focus to a frame whose document is in another process.
 * @param c (Page*)
 * @return (void)
 */
void focus_away(Page* c) {
    Page* top = root_of(c);
    View* was = focused_view(top);
    if (was == c->v || !live(c->v) || !c->frame_el || !live(c->parent->v))
        return;
    engine_enter(c->b);
    if (was != c->parent->v)
        unfocus_others(top, c->v, NULL);
    focus_frames(c->v);
    if (live(was) && was->web)
        web_dispatch_simple(was->web, NULL, S("blur"), (EventInit){0});
    settle_popup(top, NULL);
    engine_leave(c->b);
}

/**
 * Give the focus to the frame elements on the way down to a page.
 * @param v (View*) the view that gets the focus; the walk ends when it goes away
 * @return (void)
 */
static void focus_frames(View* v) {
    for (Page* q = v->p; live(v) && is_inner(q) && live(q->parent->v); q = q->parent) {
        View* u = q->parent->v;
        if (u->focus == q->frame_el || !q->frame_el)
            continue;
        Element* f = keep(q->frame_el);
        unfocus(u, f, true);
        if (in_view(u, f) && !u->focus) {
            u->focus = f;
            set_within(f, true);
            el_set_state(f, EL_FOCUS, true);
            u->force = true;
        }
        drop(f);
    }
}

/**
 * Make an element the focus of its view, with ring and caret, and fire focus and focusin.
 * @param v (View*)
 * @param e (Element*)
 * @param old (Element*) what had the focus, or NULL
 * @param how (FocusHow)
 * @return (void)
 */
static void focus_element(View* v, Element* e, Element* old, FocusHow how) {
    bool ring          = wants_ring(v, e, how);
    v->focus           = e;
    v->focus_visible   = ring;
    ui_of(v)->nav_from = NULL;
    anchoring_refocus(v);
    set_within(e, true);
    el_set_state(e, EL_FOCUS, true);
    el_set_state(e, EL_FOCUS_VISIBLE, ring);
    field_focused(v, e, how);
    if (how != FOCUS_MOUSE && editing_host(&e->n) == e &&
        !(v->caret.node && node_contains(&e->n, v->caret.node)))
        sel_set(v, (DomPoint){&e->n, 0}, (DomPoint){&e->n, 0});
    focus_event(v, e, old, "focus", false);
    if (live(v) && v->focus == e)
        focus_event(v, e, old, "focusin", true);
}

/**
 * Start the blinking of the caret anew and close a popup that belongs to another element.
 * @param top (Page*)
 * @param e (Element*)
 * @return (void)
 */
static void settle_popup(Page* top, Element* e) {
    if (top->dead)
        return;
    Pointer* m = pointer_of(top);
    m->blink0  = now_ms();
    if (m->popup && popup_owner(top) != e)
        popup_close(top, false);
    away_focused(top, e != NULL);
}

/**
 * Return how often the focus has moved in a page, to tell whether it has.
 * @param p (const Page*)
 * @return (u32)
 */
u32 page_focus_moves(const Page* p) { return p->focus_moves; }

/**
 * Move the focus of the tab to e, or away for NULL, and fire the events on both sides.
 * @param v (View*)
 * @param e (Element*) no frame of another process
 * @param how (FocusHow)
 * @return (void)
 */
static void focus_here(View* v, Element* e, FocusHow how) {
    if (!live(v) || (e && (e->n.doc != v->doc || !e->n.in_document)))
        return;
    Page *p = v->p, *top = root_of(p);
    Browser* b = p->b;
    View* was  = focused_view(top);
    if (v->focus == e && was == v) {
        if (e && how == FOCUS_KEY) {
            v->focus_visible = true;
            el_set_state(e, EL_FOCUS_VISIBLE, true);
        }
        return;
    }
    engine_enter(b);
    keep(e);
    p->focus_moves++;
    Element* old = v->focus;
    if (old == e)
        old = NULL;
    else
        unfocus(v, e, true);
    if (live(v))
        unfocus_others(top, v, e);
    focus_frames(v);
    if (was != v && live(was) && was->web)
        web_dispatch_simple(was->web, NULL, S("blur"), (EventInit){0});
    if (was != v && live(v) && v->web && window_active(top))
        web_dispatch_simple(v->web, NULL, S("focus"), (EventInit){0});
    if (e && live(v) && e->n.in_document && e->n.doc == v->doc && (!v->focus || v->focus == e))
        focus_element(v, e, old, how);
    drop(e);
    if (live(v)) {
        v->force = true;
        page_mark_dirty(p);
    }
    settle_popup(top, e);
    engine_leave(b);
}

/**
 * Move the focus of the tab to e, or away for NULL.
 * @param v (View*)
 * @param e (Element*)
 * @param how (FocusHow)
 * @return (void)
 */
void focus_set(View* v, Element* e, FocusHow how) {
    if (!e || !away_focus(page_of_frame(e), how))
        focus_here(v, e, how);
}

/**
 * Do what focus() or, for a NULL e, blur() does; no change when e cannot have the focus.
 * @param p (Page*)
 * @param e (Element*)
 * @param visible (bool)
 * @return (void)
 */
void page_set_focus(Page* p, Element* e, bool visible) {
    UNUSED(visible);
    if (!p || p->dead || (e && !(e = page_focus_target(p, e))))
        return;
    focus_set(p->v, e, FOCUS_SCRIPT);
}

/**
 * Tell a tab that its window got or lost the focus, firing the events at what has it.
 * @param p (Page*)
 * @param on (bool)
 * @return (void)
 */
void page_focus(Page* p, bool on) {
    if (!p || p->dead || p->focused == on || (!on && page_acts(p)->focused))
        return;
    engine_enter(p->b);
    p->focused = on;
    far_view(p);
    View* v               = focused_view(p);
    Element* e            = keep(v->focus);
    pointer_of(p)->blink0 = now_ms();
    if (!on) {
        page_take_pointer(p);
        popup_close(p, false);
    } else
        page_pads_look(p);
    if (e && v->focus == e) {
        if (!on) {
            focus_event(v, e, NULL, "blur", false);
            focus_event(v, e, NULL, "focusout", true);
        } else {
            focus_event(v, e, NULL, "focus", false);
            focus_event(v, e, NULL, "focusin", true);
        }
    }
    if (live(v) && v->web)
        web_dispatch_simple(v->web, NULL, on ? S("focus") : S("blur"), (EventInit){0});
    drop(e);
    if (live(v))
        page_mark_dirty(v->p);
    engine_leave(p->b);
}

/**
 * Clear the focus of a removed element without events: the "focus fixup" of the Standard.
 * @param v (View*)
 * @param e (Element*)
 * @return (void)
 */
void focus_lost(View* v, Element* e) {
    if (v->focus != e)
        return;
    v->focus         = NULL;
    v->focus_visible = false;
    e->state &= ~(u32)(EL_FOCUS | EL_FOCUS_VISIBLE | EL_FOCUS_WITHIN | EL_ACTIVE);
    if (!ui_of(v)->nav_from)
        ui_of(v)->nav_from = &e->n;
}

/**
 * Take the focus away from an element that can no longer have it. Tab goes on from there.
 * @param v (View*)
 * @return (void)
 */
void focus_check(View* v) {
    if (!v->focus || page_of_frame(v->focus))
        return;
    Element* e = v->focus;
    if (focusable(v, e, false))
        return;
    keep(e);
    focus_set(v, NULL, FOCUS_SCRIPT);
    if (live(v) && !v->focus && e->n.in_document && e->n.doc == v->doc)
        ui_of(v)->nav_from = &e->n;
    drop(e);
}

/**
 * The address names an element now: it gets the focus, or nothing has it any more, and Tab goes on
 * from there. A frame does not take the focus from the page around it.
 * @param v (View*)
 * @param e (Element*)
 * @return (void)
 */
void focus_fragment(View* v, Element* e) {
    if (v == focused_view(root_of(v->p)) || !v->p->parent) {
        keep(e);
        focus_set(v, focus_target(v, e, FOCUS_SCRIPT), FOCUS_SCRIPT);
        drop(e);
    }
    if (!live(v))
        return;
    ui_of(v)->autofocus_done = true;
    if (!v->focus && e->n.in_document)
        ui_of(v)->nav_from = &e->n;
}

typedef struct Stop {
    Element* e;
    int tab;
    Node* scope;
    int order;
} Stop;

typedef VEC(Stop) Stops;
typedef VEC(Element*) Order;

/**
 * Order stops for qsort: positive tabindex ascending, then the rest in tree order.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int stop_cmp(const void* a, const void* b) {
    const Stop *x = a, *y = b;
    int i = x->tab > 0 ? x->tab : INT32_MAX, k = y->tab > 0 ? y->tab : INT32_MAX;
    return i != k ? (i < k ? -1 : 1) : x->order - y->order;
}

static void tab_order(View* v, Node* root, int depth, Order* out);

/**
 * Collect the stops of one focus scope below n; nested scopes become one stop each.
 * @param v (View*)
 * @param n (Node*)
 * @param slotted (bool)
 * @param s (Stops*)
 * @return (void)
 */
static void gather(View* v, Node* n, bool slotted, Stops* s) {
    if (!is_el(n)) {
        if (n->type != NODE_DOCUMENT && !n->is_shadow_root)
            return;
        for (Node* c = n->first; c; c = c->next)
            gather(v, c, false, s);
        return;
    }
    Element* e = (Element*)n;
    if (!slotted && slot_assigned(n))
        return;
    int tab    = -1;
    bool f     = focus_kind(e, &tab),
         scope = e->shadow != NULL || (el_is(n, T_slot) && n->in_shadow && slot_first(e));
    if (!f)
        tab = 0;
    if (f || scope) {
        if (tab >= 0)
            vec_push(s, (Stop){e, tab, scope ? n : NULL, (int)s->n});
        if (scope)
            return;
    }
    if (el_is(n, T_select) || is_el(n) == false)
        return;
    for (Node* c = n->first; c; c = c->next)
        gather(v, c, false, s);
}

/**
 * A slot or shadow host is one stop among its siblings; its content comes there, ordered by itself.
 * @param v (View*)
 * @param root (Node*)
 * @param depth (int)
 * @param out (Order*)
 * @return (void)
 */
static void tab_order(View* v, Node* root, int depth, Order* out) {
    if (depth > 200)
        return;
    Stops s = {0};
    if (el_is(root, T_slot) && root->in_shadow && slot_first((Element*)root))
        for (Node* c = slot_first((Element*)root); c; c = slot_next(c))
            gather(v, c, true, &s);
    else
        gather(v, root, false, &s);
    if (s.n)
        qsort(s.p, s.n, sizeof *s.p, stop_cmp);
    for (size_t i = 0; i < s.n; i++) {
        Element* e = s.p[i].e;
        Page* k    = page_of_frame(e);
        if (k && k->away) {
            if (rendered(e) && !is_inert(v, e))
                vec_push(out, e);
            continue;
        }
        if (k && live(k->v)) {
            if (rendered(e) && !is_inert(v, e)) {
                size_t n = out->n;
                view_update(k->v);
                tab_order(k->v, &k->v->doc->n, depth + 1, out);
                if (out->n == n)
                    vec_push(out, e);
            }
            continue;
        }
        if (s.p[i].scope != root && focusable(v, e, true) && !delegates(e))
            vec_push(out, e);
        if (s.p[i].scope && s.p[i].scope != root)
            tab_order(v, e->shadow ? e->shadow : &e->n, depth + 1, out);
    }
    vec_free(&s);
}

/**
 * Tell whether two elements are radio buttons of one group.
 * @param a (Element*)
 * @param b (Element*)
 * @return (bool)
 */
static bool same_radio_group(Element* a, Element* b) {
    Str name = el_get(b, A_name);
    return control_type(a) == CTL_RADIO && control_type(b) == CTL_RADIO && name.n &&
           str_eq(el_get(a, A_name), name) && control_form(a) == control_form(b);
}

/**
 * Leave one stop in a tab order for each radio group: its checked button, or else the one with
 * the focus, from which Tab leaves the group, or else its first.
 * @param o (Order*)
 * @return (void)
 */
static void one_per_radio_group(Order* o) {
    for (size_t i = 0; i < o->n; i++) {
        if (control_type(o->p[i]) != CTL_RADIO)
            continue;
        const Element* on = control_radio_checked(o->p[i]);
        size_t stop       = i;
        Element* e        = o->p[i];
        for (size_t k = i; k < o->n; k++)
            if (on ? o->p[k] == on : o->p[k]->state & EL_FOCUS && same_radio_group(e, o->p[k]))
                stop = k;
        for (size_t k = o->n; k-- > i;)
            if (k != stop && same_radio_group(e, o->p[k])) {
                vec_remove(o, k);
                stop -= stop > k;
            }
        i -= i < o->n && o->p[i] != e;
    }
}

/**
 * Find the stop nearest to a node that is none itself, in tree order; it may be outside of the
 * shadow tree of the node.
 * @param o (const Order*)
 * @param from (Node*)
 * @param forward (bool)
 * @return (size_t) SIZE_MAX when there is none
 */
static size_t stop_near(const Order* o, Node* from, bool forward) {
    size_t pick = SIZE_MAX;
    while (from && from->type != NODE_DOCUMENT) {
        for (size_t i = 0; i < o->n; i++) {
            Node* n = &o->p[i]->n;
            if (n == from || n->doc != from->doc || node_root(n) != node_root(from))
                continue;
            bool after = node_compare_position(from, n) & 4;
            if (after != forward || (!forward && node_contains(n, from)))
                continue;
            if (pick == SIZE_MAX || !!(node_compare_position(&o->p[pick]->n, n) & 4) != forward)
                pick = i;
        }
        if (pick != SIZE_MAX)
            break;
        Node* root = node_root(from);
        from       = root->is_shadow_root ? &node_host(root)->n : NULL;
    }
    return pick;
}

/**
 * Find the stop that Tab goes to, from the focus or from where the user clicked last.
 * @param v (View*) the view with the focus
 * @param o (const Order*)
 * @param forward (bool)
 * @param around (bool*) set to whether that goes past the end of the page; may be NULL
 * @return (Element*) NULL when there are no stops
 */
static Element* next_stop(View* v, const Order* o, bool forward, bool* around) {
    size_t at = SIZE_MAX, pick;
    for (size_t i = 0; v->focus && i < o->n; i++)
        if (o->p[i] == v->focus)
            at = i;
    Node* from = v->focus ? &v->focus->n : ui_of(v)->nav_from;
    if (at != SIZE_MAX)
        pick = (at + (forward ? 1 : o->n - 1)) % o->n;
    else
        pick = from && (v->focus || from->in_document) ? stop_near(o, from, forward) : SIZE_MAX;
    if (around)
        *around = pick == SIZE_MAX ? from || !forward || !o->n
                                   : at != SIZE_MAX && (forward ? pick <= at : pick >= at);
    if (pick == SIZE_MAX && o->n)
        pick = forward ? 0 : o->n - 1;
    return pick != SIZE_MAX ? o->p[pick] : NULL;
}

/**
 * List the stops of the Tab key.
 * @param top (Page*) of a tab
 * @param out (Element**) valid until scripts run
 * @param cap (int)
 * @return (int) how many there are, at most cap
 */
int page_tab_stops(Page* top, Element** out, int cap) {
    Order o = {0};
    view_update(top->v);
    tab_order(top->v, &top->v->doc->n, 0, &o);
    one_per_radio_group(&o);
    const int n = (int)MIN(o.n, (size_t)cap);
    for (int i = 0; i < n; i++)
        out[i] = o.p[i];
    vec_free(&o);
    return n;
}

/**
 * Move the focus to the next or previous stop of a tab, wrapping; false when it has none.
 * @param top (Page*)
 * @param forward (bool)
 * @return (bool)
 */
bool focus_step(Page* top, bool forward) {
    return focus_step_from(top, focused_view(top), forward, NULL);
}

/**
 * Find the stop after the one that a document has, or that before it.
 * @param top (Page*)
 * @param from (View*)
 * @param forward (bool)
 * @param out (bool*) set to whether that is past the end; or NULL
 * @return (Element*) or NULL
 */
static Element* stop_from(Page* top, View* from, bool forward, bool* out) {
    Order o = {0};
    view_update(top->v);
    tab_order(top->v, &top->v->doc->n, 0, &o);
    one_per_radio_group(&o);
    Element* e = next_stop(from, &o, forward, out);
    vec_free(&o);
    return e;
}

/**
 * Tell whether the Tab key would go past the end of a page.
 * @param top (Page*)
 * @param from (View*) that has the focus
 * @param forward (bool)
 * @return (bool)
 */
bool focus_ends(Page* top, View* from, bool forward) {
    bool out = false;
    if (pointer_of(top)->key_eaten || popup_owner(top))
        return false;
    stop_from(top, from, forward, &out);
    return out;
}

/**
 * Move the focus to the stop after the one that a document has, or to that before it.
 * @param top (Page*)
 * @param from (View*)
 * @param forward (bool)
 * @param out (bool*) set to whether that is past the end, and nothing is done then; NULL: it wraps
 * @return (bool) false: there is no stop
 */
bool focus_step_from(Page* top, View* from, bool forward, bool* out) {
    Element* e = stop_from(top, from, forward, out);
    away_turns(top, forward);
    if (!e || (out && *out))
        return e != NULL;
    View* ev = view_of(e->n.doc);
    if (!live(ev))
        return false;
    keep(e);
    focus_set(ev, e, FOCUS_KEY);
    if (live(ev) && ev->focus == e)
        page_scroll_into_view(ev->p, e, S("nearest"), S("nearest"), false);
    drop(e);
    return true;
}

/**
 * Let the Tab key leave a page whose last stop, or first one when going back, has the focus: the
 * page then has no focus any more. The page may have cancelled the key.
 * @param p (Page*) of a tab
 * @param forward (bool)
 * @return (bool) false when the key goes on in the page
 */
bool page_tab_out(Page* p, bool forward) {
    if (p && !p->dead && p->far)
        return far_tab_out(p, forward);
    if (!p || p->dead || is_inner(p) || pointer_of(p)->key_eaten || popup_owner(p))
        return false;
    bool out = false;
    engine_enter(p->b);
    View* v = focused_view(p);
    v       = v->p->away ? v->p->parent->v : v;
    stop_from(p, v, forward, &out);
    if (out) {
        ui_of(v)->nav_from = NULL;
        focus_set(v, NULL, FOCUS_KEY);
    }
    engine_leave(p->b);
    return out;
}

/**
 * Give the focus to the first stop of a page that the Tab key comes to, or to the last one when
 * going back. One that has the focus already keeps it.
 * @param p (Page*) of a tab
 * @param forward (bool)
 * @return (void)
 */
void page_tab_in(Page* p, bool forward) {
    if (p && !p->dead && p->far) {
        far_call(p, (FmCall){.what = FAR_TAB_IN, .a = forward}, NULL, NULL, 0);
        return;
    }
    if (!p || p->dead || is_inner(p) || focused_view(p)->focus)
        return;
    engine_enter(p->b);
    ui_of(focused_view(p))->nav_from = NULL;
    focus_step(p, forward);
    engine_leave(p->b);
}
