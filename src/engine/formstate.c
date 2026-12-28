#include "internal.h"
#include "far.h"

enum { MAX_STATE = 1 << 22 };

/**
 * Append a length and that many bytes.
 * @param b (Buf*)
 * @param s (Str)
 * @return (void)
 */
static void put_part(Buf* b, Str s) {
    u32 n = (u32)s.n;
    buf_put(b, &n, sizeof n);
    buf_puts(b, s);
}

/**
 * Take what put_part has written off the front of a text.
 * @param from (Str*)
 * @return (Str)
 */
static Str take_part(Str* from) {
    u32 n;
    memcpy(&n, from->p, sizeof n);
    Str s = str_sub(*from, sizeof n, sizeof n + n);
    *from = str_sub(*from, sizeof n + n, from->n);
    return s;
}

/**
 * Tell whether the page asks for a control not to be remembered.
 * @param e (Element*)
 * @return (bool)
 */
static bool forgetful(Element* e) {
    static const Str off = {"off", 3};
    Element* form        = control_hooks.form_owner ? control_hooks.form_owner(e) : NULL;
    return str_ieq(el_get(e, A_autocomplete), off) ||
           (form && str_ieq(el_get(form, A_autocomplete), off));
}

/**
 * Write down the state of a control if it is no longer what the markup says.
 * @param e (Element*)
 * @param type (ControlType)
 * @param b (Buf*)
 * @return (bool) false when there is nothing to keep
 */
static bool state_of(Element* e, ControlType type, Buf* b) {
    Control* c = control_of(e);
    if (!c)
        return false;
    if (type == CTL_CHECKBOX || type == CTL_RADIO) {
        buf_puts(b, control_checked(e) ? S("1") : S("0"));
        return c->on_dirty;
    }
    if (type == CTL_SELECT) {
        bool touched = false;
        for (Element* o = select_next(e, NULL); o; o = select_next(e, o)) {
            bool on = option_selected(o);
            buf_putc(b, on ? '1' : '0');
            touched |= control_of(o)->on_dirty;
        }
        return touched;
    }
    if (!control_is_text(type) && type != CTL_RANGE && type != CTL_COLOR)
        return false;
    buf_puts(b, control_value(e));
    return c->dirty && type != CTL_PASSWORD && !c->secret;
}

/**
 * Say which control it is: its type, its name, and how many like it come before it.
 * @param e (Element*)
 * @param seen (Map*) how many there were so far
 * @param key (Buf*) gets the answer
 * @return (ControlType) CTL_NONE for what is no control, or none with a state of its own
 */
static ControlType key_of(Element* e, Map* seen, Buf* key) {
    ControlType type = control_type(e);
    if (type == CTL_NONE || type == CTL_OPTION || type == CTL_HIDDEN)
        return CTL_NONE;
    key->n = 0;
    buf_putc(key, (char)type);
    buf_puts(key, el_get(e, A_name));
    uintptr_t n = (uintptr_t)map_get(seen, buf_str(key));
    map_set(seen, buf_str(key), (void*)(n + 1));
    buf_put(key, &n, sizeof n);
    return type;
}

/**
 * Write down what is in the fields of the document of a tab.
 * @param p (Page*)
 * @param out (Str*) replaced
 * @return (void)
 */
void formstate_text(Page* p, Str* out) {
    Buf all = {0}, key = {0}, state = {0};
    Map seen = {0};
    for (Node* n = &p->v->doc->n; n; n = node_next(n, NULL)) {
        Element* c       = (Element*)n;
        ControlType type = n->type == NODE_ELEMENT ? key_of(c, &seen, &key) : CTL_NONE;
        state.n          = 0;
        if (type == CTL_NONE || !state_of(c, type, &state) || forgetful(c) ||
            all.n + key.n + state.n > MAX_STATE)
            continue;
        put_part(&all, buf_str(&key));
        put_part(&all, buf_str(&state));
    }
    set_own(out, buf_str(&all));
    buf_free(&all);
    buf_free(&key);
    buf_free(&state);
    map_free(&seen);
}

/**
 * Keep the state of the controls in the current entry of the page.
 * @param p (Page*)
 * @return (void)
 */
void formstate_save(Page* p) {
    Entry* e = page_entry(p);
    if (e->doc != p->v->id || p->b->leave)
        return;
    Buf all    = {0};
    FmResult r = {0};
    if (p->far && far_call(p, (FmCall){.what = FAR_FORMS}, &r, &all, 0)) {
        set_own(&e->forms, str_sub(buf_str(&all), 0, 2 * MAX_STATE));
        e->sx = far_real(r.a);
        e->sy = far_real(r.b);
    } else if (!p->far)
        formstate_text(p, &e->forms);
    buf_free(&all);
}

/**
 * Put a control in a state that state_of has written.
 * @param e (Element*)
 * @param type (ControlType)
 * @param state (Str)
 * @return (void)
 */
static void put_back(Element* e, ControlType type, Str state) {
    if (type == CTL_CHECKBOX || type == CTL_RADIO)
        control_set_checked(e, str_eq(state, S("1")), true);
    else if (type == CTL_SELECT) {
        size_t i = 0;
        for (Element *o = select_next(e, NULL), *next; o; o = next, i++) {
            next    = select_next(e, o);
            bool on = i < state.n && state.p[i] == '1';
            if (option_selected(o) != on && (on || el_has(e, A_multiple)))
                option_set_selected(o, on);
        }
    } else
        control_set_value(e, state);
}

/**
 * Put back what formstate_save has kept into the controls that are like those it came from.
 * @param v (View*)
 * @return (void)
 */
void formstate_restore(View* v) {
    Entry* e = page_entry(v->p);
    if (!e->forms.n || e->doc != v->id)
        return;
    Map seen = {0}, states = {0};
    VEC(Str) list = {0};
    Buf key       = {0};
    for (Str left = e->forms; left.n;) {
        Str name = take_part(&left);
        vec_push(&list, take_part(&left));
        map_set(&states, name, (void*)(uintptr_t)list.n);
    }
    for (Node* n = &v->doc->n; n; n = node_next(n, NULL)) {
        ControlType type = n->type == NODE_ELEMENT ? key_of((Element*)n, &seen, &key) : CTL_NONE;
        uintptr_t at     = type != CTL_NONE ? (uintptr_t)map_get(&states, buf_str(&key)) : 0;
        if (at)
            put_back((Element*)n, type, list.p[at - 1]);
    }
    vec_free(&list);
    buf_free(&key);
    map_free(&seen);
    map_free(&states);
}
