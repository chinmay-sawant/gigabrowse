#include "aria.h"
#include "css.h"
#include "dev.h"
#include <string.h>

enum { NODES_MAX = 60000, DEPTH_MAX = 1000, TREE_MS = 4000 };

typedef struct AxWalk {
    Page* p;
    Buf* out;
    int n;
    f64 until;
    Str name, role;
    bool named, picking;
} AxWalk;

/**
 * Append a value under a key: "KEY":{"type":TYPE,"value":...}.
 * @param out (Buf*)
 * @param key (const char*)
 * @param type (const char*)
 * @param v (Str)
 * @return (void)
 */
static void put_value(Buf* out, const char* key, const char* type, Str v) {
    dev_put(out, ",%z:{'type':%z,'value':%s}", key, type, v);
}

/**
 * Append a property that is true or false.
 * @param out (Buf*)
 * @param n (int*) how many there are
 * @param name (const char*)
 * @param is (bool)
 * @return (void)
 */
static void put_flag(Buf* out, int* n, const char* name, bool is) {
    dev_put(out, "%r{'name':%z,'value':{'type':'booleanOrUndefined','value':%b}}",
            (*n)++ ? S(",") : S(""), name, is);
}

/**
 * Append a property that is a text.
 * @param out (Buf*)
 * @param n (int*)
 * @param name (const char*)
 * @param v (Str) empty: it is left out
 * @return (void)
 */
static void put_word(Buf* out, int* n, const char* name, Str v) {
    if (v.n)
        dev_put(out, "%r{'name':%z,'value':{'type':'token','value':%s}}", (*n)++ ? S(",") : S(""),
                name, v);
}

/**
 * Append a property that is a number.
 * @param out (Buf*)
 * @param n (int*)
 * @param name (const char*)
 * @param v (f64)
 * @return (void)
 */
static void put_number(Buf* out, int* n, const char* name, f64 v) {
    dev_put(out, "%r{'name':%z,'value':{'type':'number','value':%f}}", (*n)++ ? S(",") : S(""),
            name, v);
}

/**
 * Append the states that ARIA attributes give an element.
 * @param e (Element*)
 * @param out (Buf*)
 * @param n (int*)
 * @return (void)
 */
static void put_aria(Element* e, Buf* out, int* n) {
    static const struct {
        const char *attr, *name;
        bool flag;
    } all[] = {{"aria-busy", "busy", true},
               {"aria-modal", "modal", true},
               {"aria-multiselectable", "multiselectable", true},
               {"aria-live", "live", false},
               {"aria-keyshortcuts", "keyshortcuts", false},
               {"aria-orientation", "orientation", false},
               {"aria-autocomplete", "autocomplete", false},
               {"aria-valuetext", "valuetext", false},
               {"aria-roledescription", "roledescription", false}};

    for (size_t i = 0; i < ARRAY_LEN(all); i++) {
        const Str v = str_trim(el_get(e, atom(str_c(all[i].attr))));
        if (all[i].flag && str_ieq(v, S("true")))
            put_flag(out, n, all[i].name, true);
        else if (!all[i].flag &&
                 (strcmp(all[i].name, "roledescription") != 0 || aria_role(e) != ARIA_generic))
            put_word(out, n, all[i].name, v);
    }
    const Str wrong = el_get(e, ATOM("aria-invalid"));
    if (wrong.n)
        put_word(out, n, "invalid", wrong);
}

/**
 * Append what is on, pressed, chosen or open.
 * @param e (Element*)
 * @param role (AriaRole)
 * @param out (Buf*)
 * @param n (int*)
 * @return (void)
 */
static void put_choice(Element* e, AriaRole role, Buf* out, int* n) {
    const ControlType t = control_type(e);
    const Str pressed = el_get(e, ATOM("aria-pressed")), pop = el_get(e, ATOM("aria-haspopup"));
    if (t == CTL_CHECKBOX || t == CTL_RADIO)
        put_word(out, n, "checked",
                 e->state & EL_INDETERMINATE ? S("mixed")
                 : control_checked(e)        ? S("true")
                                             : S("false"));
    else if (role == ARIA_checkbox || role == ARIA_radio || role == ARIA_switch ||
             role == ARIA_menuitemcheckbox || role == ARIA_menuitemradio)
        put_word(out, n, "checked",
                 el_get(e, ATOM("aria-checked")).n ? el_get(e, ATOM("aria-checked")) : S("false"));
    put_word(out, n, "pressed", pressed);
    if (t == CTL_OPTION || aria_is(e, ATOM("aria-selected"), "true") ||
        aria_is(e, ATOM("aria-selected"), "false"))
        put_flag(out, n, "selected",
                 t == CTL_OPTION ? option_selected(e) : aria_is(e, ATOM("aria-selected"), "true"));
    const bool drops = t == CTL_SELECT && !select_is_list(e);
    if (el_has(e, ATOM("aria-expanded")) || drops)
        put_flag(out, n, "expanded", aria_is(e, ATOM("aria-expanded"), "true"));
    else if (aria_summary(e) && is_el(e->n.parent))
        put_flag(out, n, "expanded", el_has(as_el(e->n.parent), A_open));
    put_word(out, n, "hasPopup",
             drops                      ? S("menu")
             : str_ieq(pop, S("true"))  ? S("menu")
             : str_ieq(pop, S("false")) ? S("")
                                        : pop);
    if (t == CTL_SELECT && el_has(e, A_multiple))
        put_flag(out, n, "multiselectable", true);
}

/**
 * Return the level of a heading.
 * @param e (const Element*)
 * @return (int)
 */
static int level_of(const Element* e) {
    const Str said  = el_get(e, ATOM("aria-level"));
    const char* tag = atom_str(e->tag).p;
    if (said.n == 1 && said.p[0] >= '1' && said.p[0] <= '9')
        return said.p[0] - '0';
    return e->ns == NS_HTML && tag[0] == 'h' && tag[1] >= '1' && tag[1] <= '6' ? tag[1] - '0' : 2;
}

/**
 * Append the properties of an element.
 * @param w (const AxWalk*)
 * @param e (Element*)
 * @param role (AriaRole)
 * @return (void)
 */
static void put_properties(const AxWalk* w, Element* e, AriaRole role) {
    int n               = 0;
    const ControlType t = control_type(e);
    const bool types    = control_is_text(t);
    Buf* out            = w->out;
    buf_puts(out, S(",\"properties\":["));
    if (sel_is_disabled(e) || aria_is(e, ATOM("aria-disabled"), "true"))
        put_flag(out, &n, "disabled", true);
    if (aria_focusable(e))
        put_flag(out, &n, "focusable", true);
    if (page_focused(w->p) == e)
        put_flag(out, &n, "focused", true);
    if (types)
        put_word(out, &n, "editable", S("plaintext"));
    if (t == CTL_TEXTAREA || aria_is(e, ATOM("aria-multiline"), "true"))
        put_flag(out, &n, "multiline", true);
    if ((types && el_has(e, A_readonly)) || aria_is(e, ATOM("aria-readonly"), "true"))
        put_flag(out, &n, "readonly", true);
    if ((t != CTL_NONE && el_has(e, A_required)) || aria_is(e, ATOM("aria-required"), "true"))
        put_flag(out, &n, "required", true);
    if (role == ARIA_heading)
        put_number(out, &n, "level", level_of(e));
    if (role == ARIA_link && e->ns == NS_HTML && el_has(e, A_href)) {
        Arena a       = {0};
        const Str url = url_resolve(&a, e->n.doc->base_url, el_get(e, A_href));
        put_word(out, &n, "url", url.p ? url : S(""));
        arena_free(&a);
    }
    put_choice(e, role, out, &n);
    put_aria(e, out, &n);
    buf_putc(out, ']');
}

/**
 * Return what a text node says.
 * @param n (const Node*)
 * @return (Str)
 */
static Str text_of(const Node* n) { return buf_str(&as_text((Node*)n)->data); }

/**
 * Return the role of a node as tools call it.
 * @param n (const Node*)
 * @param role (AriaRole) of an element
 * @return (const char*)
 */
static const char* role_of(const Node* n, AriaRole role) {
    if (n->type == NODE_DOCUMENT)
        return "RootWebArea";
    if (!is_el(n))
        return "StaticText";
    return role == ARIA_html_iframe ? "Iframe" : role == ARIA_term ? "term" : aria_role_name(role);
}

/**
 * Read the name of a node.
 * @param n (Node*)
 * @param out (Buf*)
 * @return (void)
 */
static void name_of(Node* n, Buf* out) {
    if (n->type == NODE_DOCUMENT) {
        for (Node* t = n; t; t = node_next(t, n))
            if (el_is(t, T_title)) {
                for (Node* k = t->first; k; k = k->next)
                    if (is_text(k))
                        aria_squeeze(text_of(k), out, NODES_MAX);
                return;
            }
    } else if (is_el(n))
        aria_name(as_el(n), out);
    else
        aria_squeeze(text_of(n), out, NODES_MAX);
}

/**
 * Append the value of a control.
 * @param e (Element*)
 * @param out (Buf*)
 * @return (void)
 */
static void put_control(Element* e, Buf* out) {
    const ControlType t = control_type(e);
    Buf b               = {0};
    if (t == CTL_PASSWORD) {
        for (size_t i = utf8_to_utf16_len(control_value(e)); i > 0; i--)
            buf_puts(&b, S("\xE2\x80\xA2"));
    } else if (t == CTL_SELECT && !select_is_list(e)) {
        for (Node* k = &e->n; k; k = node_next(k, &e->n))
            if (el_is(k, T_option) && option_selected(as_el(k))) {
                option_text(as_el(k), &b);
                break;
            }
    } else if (control_is_text(t) || t == CTL_RANGE || t == CTL_COLOR) {
        buf_puts(&b, control_value(e));
    } else
        buf_puts(&b, el_get(e, ATOM("aria-valuenow")));
    if (b.n)
        put_value(out, "value", "string", buf_str(&b));
    buf_free(&b);
}

/**
 * Tell whether a node has a place in the tree.
 * @param n (Node*)
 * @return (bool)
 */
static bool counts(Node* n) {
    if (is_text(n)) {
        Node* up = flat_parent(n);
        return str_trim(text_of(n)).n && up && is_el(up) && aria_seen(as_el(up));
    }
    return is_el(n) && !aria_hidden(as_el(n)) && as_el(n)->style;
}

/**
 * Tell whether an element is only passed through: it says nothing by itself.
 * @param n (Node*)
 * @param role (AriaRole)
 * @return (bool)
 */
static bool ignored(Node* n, AriaRole role) {
    if (!is_el(n))
        return false;
    Element* e = as_el(n);
    return !aria_seen(e) || role == ARIA_none ||
           (role == ARIA_generic && !aria_focusable(e) && !aria_author_name(e));
}

/**
 * Append a node, unless it is not one of those that are wanted.
 * @param w (AxWalk*)
 * @param n (Node*)
 * @param up (const Node*) what it is in, or NULL
 * @return (void)
 */
static void put_node(AxWalk* w, Node* n, const Node* up) {
    const AriaRole role = is_el(n) ? aria_role(as_el(n)) : ARIA_generic;
    const char* called  = role_of(n, role);
    const bool passed   = ignored(n, role);
    Buf name            = {0};
    if (!passed)
        name_of(n, &name);
    const bool fits = !w->picking || (!passed && (!w->role.n || str_eq(w->role, str_c(called))) &&
                                      (!w->named || str_eq(w->name, buf_str(&name))));
    if (!fits) {
        buf_free(&name);
        return;
    }
    dev_put(w->out, "%r{'nodeId':'%d','ignored':%b,'backendDOMNodeId':%d", w->n++ ? S(",") : S(""),
            dev_node_id(n), passed, dev_node_id(n));
    put_value(w->out, "role", "role", passed ? S("none") : str_c(called));
    if (up)
        dev_put(w->out, ",'parentId':'%d'", dev_node_id((Node*)up));
    if (!passed) {
        put_value(w->out, "name", "computedString", buf_str(&name));
        if (n->type == NODE_DOCUMENT) {
            int k = 0;
            buf_puts(w->out, S(",\"properties\":["));
            put_flag(w->out, &k, "focusable", true);
            if (!page_focused(w->p))
                put_flag(w->out, &k, "focused", true);
            buf_putc(w->out, ']');
        }
        if (is_el(n)) {
            name.n = 0;
            aria_description(as_el(n), &name);
            if (name.n)
                put_value(w->out, "description", "computedString", buf_str(&name));
            put_control(as_el(n), w->out);
            put_properties(w, as_el(n), role);
        }
    }
    int k = 0;
    buf_puts(w->out, S(",\"childIds\":["));
    for (Node* c = flat_first(n); c; c = flat_next(c))
        if (counts(c))
            dev_put(w->out, "%r'%d'", k++ ? S(",") : S(""), dev_node_id(c));
    buf_puts(w->out, S("]}"));
    buf_free(&name);
}

/**
 * Append a node and what is in it, as long as there is time and room.
 * @param w (AxWalk*)
 * @param n (Node*)
 * @param up (const Node*)
 * @param depth (int) how much deeper to go
 * @return (void)
 */
static void walk(AxWalk* w, Node* n, const Node* up, int depth) {
    if (w->n >= NODES_MAX || now_ms() > w->until)
        return;
    put_node(w, n, up);
    for (Node* c = depth > 0 ? flat_first(n) : NULL; c; c = flat_next(c))
        if (counts(c))
            walk(w, c, n, depth - 1);
}

/**
 * Accessibility.getFullAXTree.
 * @param c (DevCall*)
 * @return (void)
 */
static void full_tree(DevCall* c) {
    Page* p = dev_frame(c->t, json_text(c->p, "frameId"));
    if (!p || !page_document(p)) {
        dev_fail(c, "Frame with the given frameId is not found.");
        return;
    }
    const f64 depth = json_num(c->p, "depth", DEPTH_MAX);
    AxWalk w        = {.p = p, .out = &c->out, .until = now_ms() + TREE_MS};
    DEV_PG(page_update_rendering(p));
    if (!page_document(p))
        return;
    buf_puts(&c->out, S("{\"nodes\":["));
    walk(&w, &page_document(p)->n, NULL, (int)CLAMP(depth, 0, DEPTH_MAX));
    buf_puts(&c->out, S("]}"));
}

/**
 * Accessibility.queryAXTree: the nodes in one that have a name, a role or both.
 * @param c (DevCall*)
 * @return (void)
 */
static void query(DevCall* c) {
    Node* n = dev_node_of(c);
    if (!n)
        return;
    const int id = dev_node_id(n);
    Page* p      = dev_page_with(c->t, n->doc);
    DEV_PG(page_update_rendering(p));
    n        = dev_node(id);
    AxWalk w = {.p       = p,
                .out     = &c->out,
                .until   = now_ms() + TREE_MS,
                .name    = json_text(c->p, "accessibleName"),
                .role    = json_text(c->p, "role"),
                .named   = json_get(c->p, "accessibleName") != NULL,
                .picking = true};
    buf_puts(&c->out, S("{\"nodes\":["));
    if (n)
        walk(&w, n, NULL, DEPTH_MAX);
    buf_puts(&c->out, S("]}"));
}

/**
 * Accessibility.getPartialAXTree: the node itself.
 * @param c (DevCall*)
 * @return (void)
 */
static void partial_tree(DevCall* c) {
    Node* n = dev_node_of(c);
    Page* p = n ? dev_laid_out(c->t, n) : NULL;
    if (!p) {
        if (n)
            dev_fail(c, "Node is not in a document that is shown");
        return;
    }
    AxWalk w = {.p = p, .out = &c->out, .until = now_ms() + TREE_MS};
    buf_puts(&c->out, S("{\"nodes\":["));
    put_node(&w, n, NULL);
    buf_puts(&c->out, S("]}"));
}

/**
 * Accessibility.enable, Accessibility.disable: the tree is there anyway.
 * @param c (DevCall*)
 * @return (void)
 */
static void nothing(DevCall* c) { UNUSED(c); }

const DevMethod dev_ax_methods[] = {{"Accessibility.enable", nothing},
                                    {"Accessibility.disable", nothing},
                                    {"Accessibility.getFullAXTree", full_tree},
                                    {"Accessibility.queryAXTree", query},
                                    {"Accessibility.getPartialAXTree", partial_tree},
                                    {0}};
