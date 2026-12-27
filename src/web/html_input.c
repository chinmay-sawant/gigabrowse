#include "forms.h"

/**
 * Make a JS string from s, where a NULL string counts as the empty one.
 * @param w (Web*)
 * @param s (Str)
 * @return (JSValue)
 */
JSValue web_empty_str(Web* w, Str s) { return web_str(w, s.n ? s : S("")); }

/**
 * Make a JS string from b and free b.
 * @param w (Web*)
 * @param b (Buf*)
 * @return (JSValue)
 */
static JSValue buf_js(Web* w, Buf* b) {
    JSValue v = web_empty_str(w, buf_str(b));
    buf_free(b);
    return v;
}

/**
 * Throw InvalidStateError because the input's type does not support what.
 * @param w (WCall*)
 * @param what (const char*)
 * @return (JSValue)
 */
static JSValue bad_state(WCall* w, const char* what) {
    return web_fail(w, "InvalidStateError",
                    "The input element's type ('" STR_FMT "') does not support %s.",
                    STR_ARG(el_get(ELEM, A_type).n ? el_get(ELEM, A_type) : S("text")), what);
}

/**
 * Tell the page that the text of control e changed, if the page shows e.
 * @param w (Web*)
 * @param e (Element*)
 * @return (void)
 */
static void text_changed(Web* w, Element* e) {
    if (w->page && e->n.in_document && w->doc == e->n.doc)
        page_control_text_changed(w->page, e);
}

#define FORM_OF(I)                                                                                 \
    WEB_GET(I, form) { return web_form_owner_js(w->w, ELEM); }

// clang-format off
FORM_OF(HTMLInputElement)
FORM_OF(HTMLButtonElement)
FORM_OF(HTMLSelectElement)
FORM_OF(HTMLTextAreaElement)
FORM_OF(HTMLOutputElement)
FORM_OF(HTMLFieldSetElement)
FORM_OF(HTMLObjectElement)
// clang-format on

WEB_GET(HTMLOptionElement, form) {
    Element* s = option_select(ELEM);
    return s ? web_form_owner_js(w->w, s) : JS_NULL;
}

WEB_GET(HTMLLegendElement, form) {
    Node* p = NODE->parent;
    return p && el_is(p, T_fieldset) ? web_form_owner_js(w->w, (Element*)p) : JS_NULL;
}

WEB_GET(HTMLLabelElement, control) { return web_wrap_node(w->w, (Node*)web_label_control(ELEM)); }

WEB_GET(HTMLLabelElement, form) {
    Element* c = web_label_control(ELEM);
    return c && web_is_listed(c) ? web_form_owner_js(w->w, c) : JS_NULL;
}

/**
 * Collect the <label> elements that label the control `me`.
 * @param c (struct Coll*)
 * @param me (Node*)
 * @param a (Atom)
 * @return (void)
 */
static void fill_labels(struct Coll* c, Node* me, Atom a) {
    if (!web_is_labelable((Element*)me))
        return;
    Node* root = node_root(me);
    for (Node* n = root; n; n = node_next(n, root))
        if (el_is(n, T_label) && web_label_control((Element*)n) == (Element*)me)
            web_coll_add(c, n);
}

/**
 * Return the live `labels` list of a control, the same object each time; null when unlabelable.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue labels(WCall* w) {
    static const char k;
    if (!web_is_labelable(ELEM))
        return JS_NULL;
    JSValue v = *web_same(w->w, ELEM, WI_Element, &k);
    if (!v) {
        v = web_collection_fill(w->w, WI_NodeList, NODE, fill_labels, 0);
        *web_same(w->w, ELEM, WI_Element, &k) = v;
    }
    return v;
}

#define LABELS(I)                                                                                  \
    WEB_GET(I, labels) { return labels(w); }

// clang-format off
LABELS(HTMLInputElement)
LABELS(HTMLButtonElement)
LABELS(HTMLSelectElement)
LABELS(HTMLTextAreaElement)
LABELS(HTMLOutputElement)
LABELS(HTMLMeterElement)
LABELS(HTMLProgressElement)
// clang-format on

/**
 * Tell whether w is one of the words of list, which are separated by spaces; case is ignored.
 * @param list (const char*)
 * @param w (Str)
 * @return (bool)
 */
static bool word_in(const char* list, Str w) {
    for (const char* p = list; *p;) {
        size_t n = strcspn(p, " ");
        if (str_ieq(str_n(p, n), w))
            return true;
        p += n;
        while (*p == ' ')
            p++;
    }
    return false;
}

/**
 * Tell whether the n tokens are a valid "autofill detail tokens" list, read from its end.
 * @param t (const Str*)
 * @param n (int)
 * @return (bool)
 */
static bool autofill_ok(const Str* t, int n) {
    static const char normal[] =
        "name honorific-prefix given-name additional-name family-name honorific-suffix nickname "
        "username new-password current-password one-time-code organization-title organization "
        "street-address address-line1 "
        "address-line2 address-line3 address-level4 address-level3 address-level2 address-level1 "
        "country country-name postal-code cc-name cc-given-name cc-additional-name cc-family-name "
        "cc-number cc-exp cc-exp-month cc-exp-year cc-csc cc-type "
        "transaction-currency transaction-amount language bday bday-day bday-month bday-year sex "
        "url photo";
    static const char contact[] = "tel tel-country-code tel-national tel-area-code tel-local "
                                  "tel-local-prefix tel-local-suffix tel-extension email impp";
    int k                       = n - 1;
    if (str_ieq(t[k], S("webauthn")) && k-- == 0)
        return true;
    bool c = word_in(contact, t[k]);
    if (!c && !word_in(normal, t[k]))
        return false;
    k--;
    if (c && k >= 0 && word_in("home work mobile fax pager", t[k]))
        k--;
    if (k >= 0 && word_in("shipping billing", t[k]))
        k--;
    if (k >= 0 && t[k].n >= 8 && str_ieq(str_sub(t[k], 0, 8), S("section-")))
        k--;
    return k < 0;
}

/**
 * Getter of `autocomplete`: the "autofill detail tokens" in lower case, "" when invalid.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue autofill(WCall* w) {
    Str v = el_get(ELEM, A_autocomplete), t[8];
    int n = 0;
    for (size_t i = 0; i < v.n;) {
        while (i < v.n && ch_ws(v.p[i]))
            i++;
        size_t f = i;
        while (i < v.n && !ch_ws(v.p[i]))
            i++;
        if (i > f) {
            if (n == 8)
                return web_str(w->w, S(""));
            t[n++] = str_sub(v, f, i);
        }
    }
    bool on_off = n == 1 && (str_ieq(t[0], S("on")) || str_ieq(t[0], S("off")));
    if (!n || (on_off ? control_type(ELEM) == CTL_HIDDEN : !autofill_ok(t, n)))
        return web_str(w->w, S(""));
    Buf out = {0};
    for (int i = 0; i < n; i++) {
        if (i)
            buf_putc(&out, ' ');
        for (size_t j = 0; j < t[i].n; j++)
            buf_putc(&out, (char)ch_lower(t[i].p[j]));
    }
    return buf_js(w->w, &out);
}

WEB_GET(HTMLInputElement, autocomplete) { return autofill(w); }

WEB_GET(HTMLSelectElement, autocomplete) { return autofill(w); }

WEB_GET(HTMLTextAreaElement, autocomplete) { return autofill(w); }

WEB_GET(HTMLFormElement, autocomplete) {
    return web_str(w->w, str_ieq(el_get(ELEM, A_autocomplete), S("off")) ? S("off") : S("on"));
}

WEB_SET(HTMLFormElement, autocomplete) {
    el_set(ELEM, A_autocomplete, w->a[0].s);
    return JS_UNDEFINED;
}

/**
 * Getter of action or formaction: the resolved URL, the document's own without the attribute.
 * @param w (WCall*)
 * @param attr (const char*)
 * @return (JSValue)
 */
static JSValue action(WCall* w, const char* attr) {
    Str v       = el_get(ELEM, atom(str_c(attr)));
    Document* d = NODE->doc;
    if (!v.n)
        return web_str(w->w, d->url);
    Buf b = {0};
    web_resolve_url(d, v, &b);
    return buf_js(w->w, &b);
}

WEB_GET(HTMLInputElement, formAction) { return action(w, "formaction"); }

WEB_GET(HTMLButtonElement, formAction) { return action(w, "formaction"); }

WEB_GET(HTMLFormElement, action) { return action(w, "action"); }

WEB_GET(HTMLInputElement, value) { return web_empty_str(w->w, control_value(ELEM)); }

WEB_SET(HTMLInputElement, value) {
    Element* e    = ELEM;
    ControlType t = control_type(e);
    if (t == CTL_FILE && w->a[0].s.n)
        return web_fail(w, "InvalidStateError",
                        "This input element accepts a filename, which may only be programmatically "
                        "set to the empty string.");
    control_set_value(e, w->a[0].s);
    if (control_is_text(t))
        text_changed(w->w, e);
    return JS_UNDEFINED;
}

WEB_GET(HTMLInputElement, checked) { return js_bool(control_checked(ELEM)); }

WEB_SET(HTMLInputElement, checked) {
    control_set_checked(ELEM, w->a[0].b, true);
    return JS_UNDEFINED;
}

WEB_GET(HTMLInputElement, indeterminate) { return js_bool(ELEM->state & EL_INDETERMINATE); }

WEB_SET(HTMLInputElement, indeterminate) {
    el_set_state(ELEM, EL_INDETERMINATE, w->a[0].b);
    if (control_hooks.changed)
        control_hooks.changed(ELEM);
    return JS_UNDEFINED;
}

WEB_GET(HTMLInputElement, colorSpace) {
    return web_str(w->w, str_ieq(el_get(ELEM, ATOM("colorspace")), S("display-p3"))
                             ? S("display-p3")
                             : S("limited-srgb"));
}

WEB_SET(HTMLInputElement, colorSpace) {
    el_set(ELEM, ATOM("colorspace"), w->a[0].s);
    return JS_UNDEFINED;
}

WEB_GET(HTMLInputElement, list) {
    ControlType t = control_type(ELEM);
    Str id        = el_get(ELEM, ATOM("list"));
    if (!id.n || t == CTL_HIDDEN || t == CTL_PASSWORD || t == CTL_CHECKBOX || t == CTL_RADIO ||
        t >= CTL_FILE)
        return JS_NULL;
    Node* root = node_root(NODE);
    for (Node* n = root; n; n = node_next(n, root))
        if (is_el(n) && ((Element*)n)->id && str_eq(atom_str(((Element*)n)->id), id))
            return el_is(n, T_datalist) ? web_wrap_node(w->w, n) : JS_NULL;
    return JS_NULL;
}

/**
 * Tell whether valueAsNumber and stepping apply to an input type.
 * @param t (ControlType)
 * @return (bool)
 */
static bool number_type(ControlType t) { return t >= CTL_DATE && t <= CTL_RANGE; }

WEB_GET(HTMLInputElement, valueAsNumber) {
    f64 v;
    ControlType t = control_type(ELEM);
    return js_number(number_type(t) && web_input_number(t, control_value(ELEM), &v) ? v : NAN);
}

/**
 * Set the value of the input `this` from a number, "" when it is not finite.
 * @param w (WCall*)
 * @param t (ControlType)
 * @param v (f64)
 * @return (JSValue)
 */
static JSValue put_number(WCall* w, ControlType t, f64 v) {
    Buf b = {0};
    if (isfinite(v))
        web_input_string(t, v, &b);
    control_set_value(ELEM, b.n ? buf_str(&b) : S(""));
    text_changed(w->w, ELEM);
    buf_free(&b);
    return JS_UNDEFINED;
}

WEB_SET(HTMLInputElement, valueAsNumber) {
    ControlType t = control_type(ELEM);
    f64 v         = w->a[0].d;
    if (isinf(v))
        return web_type_error(w, "The value provided is infinite.");
    if (!number_type(t))
        return web_fail(w, "InvalidStateError",
                        "This input element does not support Number values.");
    return put_number(w, t, v);
}

/**
 * Tell whether valueAsDate applies to an input type.
 * @param t (ControlType)
 * @return (bool)
 */
static bool date_type(ControlType t) {
    return t == CTL_DATE || t == CTL_MONTH || t == CTL_WEEK || t == CTL_TIME;
}

WEB_GET(HTMLInputElement, valueAsDate) {
    f64 v;
    ControlType t = control_type(ELEM);
    if (!date_type(t) || !web_input_number(t, control_value(ELEM), &v))
        return JS_NULL;
    if (t == CTL_MONTH) {
        Buf b = {0};
        web_input_string(t, v, &b);
        buf_puts(&b, S("-01"));
        bool ok = web_input_number(CTL_DATE, buf_str(&b), &v);
        buf_free(&b);
        if (!ok)
            return JS_NULL;
    }
    return js_date(w->cx, v);
}

WEB_SET(HTMLInputElement, valueAsDate) {
    ControlType t = control_type(ELEM);
    if (!date_type(t))
        return web_fail(w, "InvalidStateError", "This input element does not support Date values.");
    JSValue d = w->a[0].v;
    if (js_is_nullish(d))
        return put_number(w, t, NAN);
    if (!js_is_date(d))
        return web_type_error(w, "The provided value is not a Date.");
    f64 v = js_date_value(d);
    if (t == CTL_MONTH && isfinite(v)) {
        Buf b   = {0};
        bool ok = web_input_string(CTL_DATE, v, &b) &&
                  web_input_number(CTL_MONTH, str_sub(buf_str(&b), 0, b.n - 3), &v);
        buf_free(&b);
        if (!ok)
            v = NAN;
    }
    return put_number(w, t, v);
}

/**
 * Round v to the decimals that step and base have, up to 12, so that 0.1 + 0.2 gives 0.3.
 * @param v (f64)
 * @param step (f64)
 * @param base (f64)
 * @return (f64)
 */
static f64 decimal_round(f64 v, f64 step, f64 base) {
    for (int d = 0; d <= 12; d++) {
        f64 p = pow(10, d), a = step * p, b = base * p;
        if (fabs(a - round(a)) < 1e-6 && fabs(b - round(b)) < 1e-6)
            return round(v * p) / p;
    }
    return v;
}

/**
 * stepUp() and stepDown(): move the value by whole steps within its limits.
 * @param w (WCall*)
 * @param up (bool)
 * @return (JSValue)
 */
static JSValue step(WCall* w, bool up) {
    Element* e    = ELEM;
    ControlType t = control_type(e);
    f64 base, lo, hi, v = 0;
    if (!number_type(t))
        return web_fail(w, "InvalidStateError", "This form element is not steppable.");
    f64 st = web_input_step(e, t, &base);
    if (st <= 0)
        return web_fail(w, "InvalidStateError",
                        "This form element does not have an allowed value step.");
    bool has_lo = web_input_limit(e, t, false, &lo), has_hi = web_input_limit(e, t, true, &hi);
    if (has_lo && has_hi && lo > hi)
        return JS_UNDEFINED;
    if (has_lo && has_hi && ceil((lo - base) / st - 1e-9) * st + base > hi + 1e-9 * fabs(hi))
        return JS_UNDEFINED;
    web_input_number(t, control_value(e), &v);
    f64 before = v, n = w->a[0].i, k = (v - base) / st;
    if (!up)
        n = -n;
    if (fabs(k - round(k)) > 1e-9 * MAX(1, fabs(k))) {
        v = base + (n > 0 ? ceil(k) : floor(k)) * st;
        if (fabs(n) < 1)
            v = before;
    } else
        v = base + (round(k) + n) * st;
    if (has_lo && v < lo)
        v = base + ceil((lo - base) / st - 1e-9) * st;
    if (has_hi && v > hi)
        v = base + floor((hi - base) / st + 1e-9) * st;
    if (control_value(e).n && ((n > 0 && v < before) || (n < 0 && v > before)))
        return JS_UNDEFINED;
    if (t == CTL_NUMBER || t == CTL_RANGE)
        v = decimal_round(v, st, base);
    return put_number(w, t, v);
}

WEB_OP(HTMLInputElement, stepUp) { return step(w, true); }

WEB_OP(HTMLInputElement, stepDown) { return step(w, false); }

/**
 * showPicker(): open the control's picker; needs a user gesture in the last 5 s, and uses it up.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue picker(WCall* w) {
    Element* e = ELEM;
    Web* me    = w->w;
    if (!control_mutable(e))
        return web_fail(w, "InvalidStateError",
                        "showPicker() cannot be used on immutable controls.");
    f64 last = me->page ? page_last_activation(me->page) : 0;
    if (!last || now_ms() - last > 5000)
        return web_fail(w, "NotAllowedError",
                        "HTMLInputElement::showPicker() requires a user gesture.");
    page_consume_activation(me->page);
    if (e->n.in_document)
        page_show_picker(me->page, e);
    return JS_UNDEFINED;
}

WEB_OP(HTMLInputElement, showPicker) { return picker(w); }

WEB_OP(HTMLSelectElement, showPicker) { return picker(w); }

/**
 * Task: fire `select` at a text control.
 * @param w (Web*)
 * @param el (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void select_task(Web* w, JSValue el, void* ud) {
    web_fire(w, el, S("select"), (EventInit){.bubbles = true});
}

/**
 * Set the selection of the control `this`; when it changed, `select` fires in a task.
 * @param w (WCall*)
 * @param start (u32)
 * @param end (u32)
 * @param dir (int)
 * @return (void)
 */
static void set_sel(WCall* w, u32 start, u32 end, int dir) {
    if (control_set_range(ELEM, start, end, dir)) {
        web_post_task(w->w, select_task, w->this_val, NULL, 0);
        text_changed(w->w, ELEM);
    }
}

/**
 * Parse a selection direction: 0 none, 1 forward, 2 backward.
 * @param s (Str)
 * @return (int)
 */
static int dir_of(Str s) { return str_eq(s, S("forward")) ? 1 : str_eq(s, S("backward")) ? 2 : 0; }

/**
 * Tell whether the selection properties apply to the control `this`.
 * @param w (WCall*)
 * @return (bool)
 */
static bool ranged(WCall* w) { return control_has_range(control_type(ELEM)); }

/**
 * Getter of selectionStart (part 0), selectionEnd (1) or selectionDirection (2).
 * @param w (WCall*)
 * @param part (int)
 * @return (JSValue)
 */
static JSValue sel_get(WCall* w, int part) {
    if (!ranged(w))
        return JS_NULL;
    u32 a, b;
    int d;
    control_range(ELEM, &a, &b, &d);
    static const char* const n[] = {"none", "forward", "backward"};
    return part == 2 ? web_str(w->w, str_c(n[d])) : js_number(part ? b : a);
}

/**
 * Setter of selectionStart (part 0), selectionEnd (1) or selectionDirection (2).
 * @param w (WCall*)
 * @param part (int)
 * @return (JSValue)
 */
static JSValue sel_set(WCall* w, int part) {
    if (!ranged(w))
        return bad_state(w, "selection");
    u32 a, b, v = w->a[0].kind == WT_ULONG ? w->a[0].u : 0;
    int d;
    control_range(ELEM, &a, &b, &d);
    if (part == 0) {
        a = v;
        if (b < a)
            b = a;
    } else if (part == 1) {
        b = v;
        if (a > b)
            a = b;
    } else
        d = w->a[0].kind == WT_STR ? dir_of(w->a[0].s) : 0;
    set_sel(w, a, b, d);
    return JS_UNDEFINED;
}

/**
 * select(): select all of the text; does nothing for controls without text.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue select_all(WCall* w) {
    ControlType t = control_type(ELEM);
    if (!control_is_text(t))
        return JS_UNDEFINED;
    set_sel(w, 0, UINT32_MAX, 0);
    return JS_UNDEFINED;
}

/**
 * setSelectionRange(start, end, direction).
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue range_set(WCall* w) {
    if (!ranged(w))
        return bad_state(w, "selection");
    u32 b = w->a[1].u, a = MIN(w->a[0].u, b);
    set_sel(w, a, b, w->a[2].has ? dir_of(w->a[2].s) : 0);
    return JS_UNDEFINED;
}

/**
 * setRangeText(): replace a range of the value and move the selection by the SelectionMode.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue range_text(WCall* w) {
    if (!ranged(w))
        return bad_state(w, "selection");
    Element* e = ELEM;
    u32 s0, e0, start, end, len = (u32)utf8_to_utf16_len(control_value(e)),
                            add = (u32)utf8_to_utf16_len(w->a[0].s);
    int d, mode = WE_SelectionMode_preserve;
    control_range(e, &s0, &e0, &d);
    start = s0;
    end   = e0;
    if (w->overload == 1) {
        start = w->a[1].u;
        end   = w->a[2].u;
        mode  = w->a[3].e;
    }
    if (start > end)
        return web_fail(w, "IndexSizeError",
                        "The provided start value (%u) is larger than the provided end value (%u).",
                        start, end);
    start      = MIN(start, len);
    end        = MIN(end, len);
    Buf before = {0};
    buf_puts(&before, control_value(e));
    control_replace(e, start, end, w->a[0].s);
    u32 stop  = start + add;
    i64 delta = (i64)add - (end - start);
    if (mode == WE_SelectionMode_select) {
        s0 = start;
        e0 = stop;
    } else if (mode == WE_SelectionMode_start)
        s0 = e0 = start;
    else if (mode == WE_SelectionMode_end)
        s0 = e0 = stop;
    else {
        if (s0 > end)
            s0 = (u32)(s0 + delta);
        else if (s0 > start)
            s0 = start;
        if (e0 > end)
            e0 = (u32)(e0 + delta);
        else if (e0 > start)
            e0 = stop;
    }
    bool moved = control_set_range(e, s0, e0, 0);
    if (moved || !str_eq(buf_str(&before), control_value(e)))
        web_post_task(w->w, select_task, w->this_val, NULL, 0);
    buf_free(&before);
    text_changed(w->w, e);
    return JS_UNDEFINED;
}

#define SELECTION(I)                                                                               \
    WEB_GET(I, selectionStart) { return sel_get(w, 0); }                                           \
    WEB_SET(I, selectionStart) { return sel_set(w, 0); }                                           \
    WEB_GET(I, selectionEnd) { return sel_get(w, 1); }                                             \
    WEB_SET(I, selectionEnd) { return sel_set(w, 1); }                                             \
    WEB_GET(I, selectionDirection) { return sel_get(w, 2); }                                       \
    WEB_SET(I, selectionDirection) { return sel_set(w, 2); }                                       \
    WEB_OP(I, select) { return select_all(w); }                                                    \
    WEB_OP(I, setSelectionRange) { return range_set(w); }                                          \
    WEB_OP(I, setRangeText) { return range_text(w); }
SELECTION(HTMLInputElement)
SELECTION(HTMLTextAreaElement)

WEB_GET(HTMLTextAreaElement, type) { return web_str(w->w, S("textarea")); }

WEB_GET(HTMLTextAreaElement, defaultValue) {
    Buf b = {0};
    web_child_text(NODE, &b);
    return buf_js(w->w, &b);
}

WEB_SET(HTMLTextAreaElement, defaultValue) {
    web_set_text_content(w->w, NODE, w->a[0].s);
    return JS_UNDEFINED;
}

WEB_GET(HTMLTextAreaElement, value) { return web_empty_str(w->w, control_value(ELEM)); }

WEB_SET(HTMLTextAreaElement, value) {
    control_set_value(ELEM, w->a[0].s);
    text_changed(w->w, ELEM);
    return JS_UNDEFINED;
}

WEB_GET(HTMLTextAreaElement, textLength) {
    return js_number((f64)utf8_to_utf16_len(control_value(ELEM)));
}

/**
 * Tell whether a <button> submits: type=submit, or no usable type and no command.
 * @param e (const Element*)
 * @return (bool)
 */
static bool submit_button(const Element* e) {
    Str t = el_get(e, A_type);
    if (str_ieq(t, S("submit")))
        return true;
    return !str_ieq(t, S("reset")) && !str_ieq(t, S("button")) && !el_has(e, ATOM("command")) &&
           !el_has(e, ATOM("commandfor"));
}

WEB_GET(HTMLButtonElement, type) {
    return web_str(w->w, submit_button(ELEM)                         ? S("submit")
                         : str_ieq(el_get(ELEM, A_type), S("reset")) ? S("reset")
                                                                     : S("button"));
}

WEB_GET(HTMLButtonElement, command) {
    static const char* const known[] = {"toggle-popover", "show-popover",  "hide-popover",
                                        "close",          "request-close", "show-modal"};
    Str v                            = el_get(ELEM, ATOM("command"));
    if (str_starts(v, S("--")))
        return web_str(w->w, v);
    for (size_t i = 0; i < ARRAY_LEN(known); i++)
        if (str_ieq(v, str_c(known[i])))
            return web_str(w->w, str_c(known[i]));
    return web_str(w->w, S(""));
}

WEB_GET(HTMLOptionElement, value) { return web_empty_str(w->w, control_value(ELEM)); }

WEB_GET(HTMLOptionElement, label) {
    Str a = el_get(ELEM, A_label);
    if (a.p)
        return web_empty_str(w->w, a);
    Buf b = {0};
    option_text(ELEM, &b);
    return buf_js(w->w, &b);
}

WEB_GET(HTMLOptionElement, text) {
    Buf b = {0};
    option_text(ELEM, &b);
    return buf_js(w->w, &b);
}

WEB_SET(HTMLOptionElement, text) {
    web_set_text_content(w->w, NODE, w->a[0].s);
    return JS_UNDEFINED;
}

WEB_GET(HTMLOptionElement, selected) { return js_bool(option_selected(ELEM)); }

WEB_SET(HTMLOptionElement, selected) {
    option_set_selected(ELEM, w->a[0].b);
    return JS_UNDEFINED;
}

WEB_GET(HTMLOptionElement, index) {
    Element* s = option_select(ELEM);
    i32 i      = 0;
    for (Element* o = s ? select_next(s, NULL) : NULL; o; o = select_next(s, o), i++)
        if (o == ELEM)
            return js_int(i);
    return js_int(0);
}

WEB_FACTORY(HTMLOptionElement) {
    Document* d = w->w->doc;
    if (!d)
        return web_type_error(w, "The document is gone.");
    Element* o = el_new(d, NS_HTML, T_option);
    JSValue v  = web_wrap_node(w->w, &o->n);
    if (w->a[0].s.n)
        web_insert_node(w->w, &o->n, text_new(d, w->a[0].s), NULL);
    if (w->a[1].has)
        el_set(o, A_value, w->a[1].s);
    if (w->a[2].b)
        el_set(o, A_selected, S(""));
    if (w->a[3].b) {
        option_set_selected(o, true);
        control_of(o)->on_dirty = false;
    } else if (w->a[2].b)
        option_set_selected(o, false), control_of(o)->on_dirty = false;
    return v;
}

/**
 * Collect all options of the select `me`.
 * @param c (struct Coll*)
 * @param me (Node*)
 * @param a (Atom)
 * @return (void)
 */
static void fill_options(struct Coll* c, Node* me, Atom a) {
    for (Element* o = select_next((Element*)me, NULL); o; o = select_next((Element*)me, o))
        web_coll_add(c, &o->n);
}

/**
 * Collect the selected options of the select `me`.
 * @param c (struct Coll*)
 * @param me (Node*)
 * @param a (Atom)
 * @return (void)
 */
static void fill_selected(struct Coll* c, Node* me, Atom a) {
    for (Element* o = select_next((Element*)me, NULL); o; o = select_next((Element*)me, o))
        if (option_selected(o))
            web_coll_add(c, &o->n);
}

WEB_GET(HTMLSelectElement, options) {
    return web_collection_fill(w->w, WI_HTMLOptionsCollection, NODE, fill_options, 0);
}

WEB_GET(HTMLSelectElement, selectedOptions) {
    return web_collection_fill(w->w, WI_HTMLCollection, NODE, fill_selected, 1);
}

WEB_GET(HTMLSelectElement, type) {
    return web_str(w->w, el_has(ELEM, A_multiple) ? S("select-multiple") : S("select-one"));
}

/**
 * Count the options of a select.
 * @param s (Element*)
 * @return (u32)
 */
static u32 option_count(Element* s) {
    u32 n = 0;
    for (Element* o = select_next(s, NULL); o; o = select_next(s, o))
        n++;
    return n;
}

/**
 * Return option i of a select, or NULL.
 * @param s (Element*)
 * @param i (u32)
 * @return (Element*)
 */
static Element* option_at(Element* s, u32 i) {
    Element* o = select_next(s, NULL);
    while (o && i--)
        o = select_next(s, o);
    return o;
}

/**
 * Give the select `want` options: append empty ones, up to 100000, or remove the last ones.
 * @param w (Web*)
 * @param s (Element*)
 * @param want (u32)
 * @return (void)
 */
static void set_length(Web* w, Element* s, u32 want) {
    u32 have = option_count(s);
    if (want > have) {
        if (want > 100000)
            return;
        Node* f = fragment_new(s->n.doc);
        web_wrap_node(w, f);
        for (; have < want; have++)
            node_append(f, &el_new(s->n.doc, NS_HTML, T_option)->n);
        web_insert_node(w, &s->n, f, NULL);
    } else
        while (have > want) {
            Element* o = option_at(s, --have);
            if (!o)
                break;
            node_remove(&o->n);
        }
}

/**
 * add(element, before): insert an option or optgroup before an element or an index.
 * @param w (WCall*)
 * @param s (Element*)
 * @return (JSValue)
 */
static JSValue add_option(WCall* w, Element* s) {
    Node* n       = w->a[0].p;
    const WVal* b = &w->a[1];
    Node* before  = NULL;
    if (b->kind == WT_IFACE) {
        before = b->p;
        if (before == &s->n || !node_contains(&s->n, before))
            return web_fail(w, "NotFoundError",
                            "The node before which the new node is to be inserted is not a child "
                            "of this node.");
    } else if (b->kind == WT_LONG && b->i >= 0)
        before = (Node*)option_at(s, (u32)b->i);
    if (node_contains(n, &s->n))
        return web_fail(w, "HierarchyRequestError", "The new child element contains the parent.");
    if (n == before)
        return JS_UNDEFINED;
    return web_insert(w, before ? before->parent : &s->n, n, before) ? JS_UNDEFINED : JS_EXCEPTION;
}

/**
 * Remove option i of the select, if there is one.
 * @param s (Element*)
 * @param i (i32)
 * @return (void)
 */
static void remove_option(Element* s, i32 i) {
    Element* o = i >= 0 ? option_at(s, (u32)i) : NULL;
    if (o)
        node_remove(&o->n);
}

/**
 * Set option i of a select, adding empty ones before it; null removes. -1 when it threw.
 * @param w (Web*)
 * @param s (Element*)
 * @param i (u32)
 * @param v (JSValue)
 * @return (int)
 */
static int put_option(Web* w, Element* s, u32 i, JSValue v) {
    if (js_is_nullish(v)) {
        web_ce_push(w->rt);
        remove_option(s, i > INT32_MAX ? -1 : (i32)i);
        web_ce_pop(w->rt);
        return 1;
    }
    Node* n = web_unwrap(v, WI_HTMLOptionElement);
    if (!n) {
        js_throw_error(w->cx, JS_TYPE_ERROR,
                       "Failed to set an indexed property [%u] on 'HTMLSelectElement': parameter 2 "
                       "is not of type 'HTMLOptionElement'.",
                       i);
        return -1;
    }
    web_ce_push(w->rt);
    u32 have = option_count(s);
    if (i > have && i <= 100000) {
        set_length(w, s, i);
        have = i;
    }
    if (i <= have) {
        Element* old = option_at(s, i);
        Node* at     = old ? old->n.parent : &s->n;
        if ((!old || &old->n != n) && node_can_insert(at, n, NULL, old ? &old->n : NULL)) {
            web_ce_pop(w->rt);
            web_throw_dom(w->cx, "HierarchyRequestError",
                          "Failed to set an indexed property [%u] on 'HTMLSelectElement': The new "
                          "child element contains the parent.",
                          i);
            return -1;
        }
        if (!old)
            web_insert_node(w, &s->n, n, NULL);
        else if (&old->n != n) {
            Node *p = old->n.parent, *next = old->n.next;
            node_remove(&old->n);
            web_insert_node(w, p, n, next == n ? n->next : next);
        }
    }
    web_ce_pop(w->rt);
    return 1;
}

/**
 * Return the number of options, for indexed access to a select.
 * @param w (Web*)
 * @param self (void*)
 * @return (u32)
 */
static u32 sel_len(Web* w, void* self) { return option_count(self); }

/**
 * Indexed getter of a select: option i or JS_EMPTY.
 * @param w (Web*)
 * @param self (void*)
 * @param i (u32)
 * @return (JSValue)
 */
static JSValue sel_item(Web* w, void* self, u32 i) {
    Element* o = option_at(self, i);
    return o ? web_wrap_node(w, &o->n) : JS_EMPTY;
}

/**
 * Indexed setter of a select, as put_option().
 * @param w (Web*)
 * @param self (void*)
 * @param i (u32)
 * @param v (JSValue)
 * @return (int)
 */
static int sel_put(Web* w, void* self, u32 i, JSValue v) { return put_option(w, self, i, v); }

static const WebLegacy sel_legacy = {.length = sel_len, .item = sel_item, .set_item = sel_put};
WEB_CLASS(HTMLSelectElement, .legacy = &sel_legacy);

WEB_GET(HTMLSelectElement, length) { return js_number(option_count(ELEM)); }

WEB_SET(HTMLSelectElement, length) {
    set_length(w->w, ELEM, w->a[0].u);
    return JS_UNDEFINED;
}

WEB_OP(HTMLSelectElement, item) { return web_wrap_node(w->w, (Node*)option_at(ELEM, w->a[0].u)); }

WEB_OP(HTMLSelectElement, namedItem) {
    Str s = w->a[0].s;
    if (s.n)
        for (Element* o = select_next(ELEM, NULL); o; o = select_next(ELEM, o))
            if ((o->id && str_eq(atom_str(o->id), s)) || str_eq(el_get(o, A_name), s))
                return web_wrap_node(w->w, &o->n);
    return JS_NULL;
}

WEB_OP(HTMLSelectElement, add) { return add_option(w, ELEM); }

WEB_OP(HTMLSelectElement, remove) {
    if (w->overload == 0) {
        if (NODE->parent)
            node_remove(NODE);
    } else
        remove_option(ELEM, w->a[0].i);
    return JS_UNDEFINED;
}

WEB_GET(HTMLSelectElement, selectedIndex) { return js_int(select_index(ELEM)); }

WEB_SET(HTMLSelectElement, selectedIndex) {
    select_set_index(ELEM, w->a[0].i);
    return JS_UNDEFINED;
}

WEB_GET(HTMLSelectElement, value) { return web_empty_str(w->w, control_value(ELEM)); }

WEB_SET(HTMLSelectElement, value) {
    control_set_value(ELEM, w->a[0].s);
    return JS_UNDEFINED;
}

#define OPTS_SEL ((Element*)web_coll_root(w->self))

/**
 * Indexed setter of HTMLOptionsCollection, as put_option().
 * @param w (Web*)
 * @param self (void*)
 * @param i (u32)
 * @param v (JSValue)
 * @return (int)
 */
static int opts_put(Web* w, void* self, u32 i, JSValue v) {
    return put_option(w, (Element*)web_coll_root(self), i, v);
}

static const WebLegacy opts_legacy = {.length   = web_coll_length,
                                      .item     = web_coll_item,
                                      .set_item = opts_put,
                                      .named    = web_coll_named,
                                      .names    = web_coll_names};
WEB_CLASS(HTMLOptionsCollection, .trace = web_coll_trace, .finalize = web_coll_finalize,
          .legacy = &opts_legacy);

WEB_GET(HTMLOptionsCollection, length) { return js_number(web_collection_length(w->self)); }

WEB_SET(HTMLOptionsCollection, length) {
    set_length(w->w, OPTS_SEL, w->a[0].u);
    return JS_UNDEFINED;
}

WEB_OP(HTMLOptionsCollection, add) { return add_option(w, OPTS_SEL); }

WEB_OP(HTMLOptionsCollection, remove) {
    remove_option(OPTS_SEL, w->a[0].i);
    return JS_UNDEFINED;
}

WEB_GET(HTMLOptionsCollection, selectedIndex) { return js_int(select_index(OPTS_SEL)); }

WEB_SET(HTMLOptionsCollection, selectedIndex) {
    select_set_index(OPTS_SEL, w->a[0].i);
    return JS_UNDEFINED;
}

/**
 * Collection filter: <option> elements.
 * @param e (Element*)
 * @param r (Node*)
 * @param ud (void*)
 * @return (bool)
 */
static bool m_option(Element* e, Node* r, void* ud) { return el_is(&e->n, T_option); }

WEB_GET(HTMLDataListElement, options) {
    return web_collection_filter(w->w, WI_HTMLCollection, NODE, m_option, NULL);
}

/**
 * Collection filter: listed elements.
 * @param e (Element*)
 * @param r (Node*)
 * @param ud (void*)
 * @return (bool)
 */
static bool m_listed(Element* e, Node* r, void* ud) { return web_is_listed(e); }

WEB_GET(HTMLFieldSetElement, elements) {
    return web_collection_filter(w->w, WI_HTMLCollection, NODE, m_listed, NULL);
}

WEB_GET(HTMLFieldSetElement, type) { return web_str(w->w, S("fieldset")); }

static const char output_key;

WEB_GET(HTMLOutputElement, type) { return web_str(w->w, S("output")); }

/**
 * Return the text content of the element `this`.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue text_js(WCall* w) {
    Buf b = {0};
    node_text_content(NODE, &b);
    return buf_js(w->w, &b);
}

WEB_GET(HTMLOutputElement, value) { return text_js(w); }

WEB_SET(HTMLOutputElement, value) {
    if (!*web_state(w->w, ELEM, &output_key)) {
        JSValue t                           = text_js(w);
        *web_state(w->w, ELEM, &output_key) = t;
    }
    web_set_text_content(w->w, NODE, w->a[0].s);
    return JS_UNDEFINED;
}

WEB_GET(HTMLOutputElement, defaultValue) {
    JSValue v = *web_state(w->w, ELEM, &output_key);
    return v ? v : text_js(w);
}

WEB_SET(HTMLOutputElement, defaultValue) {
    if (!*web_state(w->w, ELEM, &output_key))
        web_set_text_content(w->w, NODE, w->a[0].s);
    else {
        JSValue s                           = web_str(w->w, w->a[0].s);
        *web_state(w->w, ELEM, &output_key) = s;
    }
    return JS_UNDEFINED;
}

/**
 * Reset an <output>: its default value becomes its text again.
 * @param w (Web*)
 * @param e (Element*)
 * @return (void)
 */
void web_output_reset(Web* w, Element* e) {
    JSValue v = *web_state(w, e, &output_key);
    if (!v)
        return;
    Buf b = {0};
    buf_puts(&b, js_str_atomic(w->cx, v));
    *web_state(w, e, &output_key) = 0;
    web_set_text_content(w, &e->n, b.n ? buf_str(&b) : S(""));
    buf_free(&b);
}

/**
 * Parse attribute a as a number; dflt when it is missing or invalid.
 * @param e (const Element*)
 * @param a (Atom)
 * @param dflt (f64)
 * @return (f64)
 */
static f64 num_attr(const Element* e, Atom a, f64 dflt) {
    f64 v;
    Str s = el_get(e, a);
    return s.p && web_parse_double(s, &v) ? v : dflt;
}

typedef struct Gauge {
    f64 min, max, value, low, high, optimum;
} Gauge;

/**
 * Read the six numbers of a <meter>, each clamped as the standard says.
 * @param e (const Element*)
 * @return (Gauge)
 */
static Gauge gauge(const Element* e) {
    Gauge g;
    g.min     = num_attr(e, A_min, 0);
    g.max     = MAX(num_attr(e, A_max, 1), g.min);
    g.value   = CLAMP(num_attr(e, A_value, 0), g.min, g.max);
    g.low     = CLAMP(num_attr(e, ATOM("low"), g.min), g.min, g.max);
    g.high    = CLAMP(num_attr(e, ATOM("high"), g.max), g.low, g.max);
    g.optimum = CLAMP(num_attr(e, ATOM("optimum"), (g.min + g.max) / 2), g.min, g.max);
    return g;
}

#define GAUGE(p)                                                                                   \
    WEB_GET(HTMLMeterElement, p) { return js_number(gauge(ELEM).p); }

// clang-format off
GAUGE(value)
GAUGE(min)
GAUGE(max)
GAUGE(low)
GAUGE(high)
GAUGE(optimum)
// clang-format on

/**
 * Return the max of a <progress>, 1 without a usable attribute.
 * @param e (const Element*)
 * @return (f64)
 */
static f64 progress_max(const Element* e) {
    f64 m = num_attr(e, A_max, 1);
    return m > 0 ? m : 1;
}

WEB_GET(HTMLProgressElement, value) {
    return js_number(CLAMP(num_attr(ELEM, A_value, 0), 0, progress_max(ELEM)));
}

WEB_GET(HTMLProgressElement, position) {
    f64 m = progress_max(ELEM);
    return js_number(el_has(ELEM, A_value) ? CLAMP(num_attr(ELEM, A_value, 0), 0, m) / m : -1);
}

WEB_GET(HTMLInputElement, size) {
    i64 n;
    return js_number(web_parse_long(el_get(ELEM, A_size), &n) && n > 0 && n <= INT32_MAX ? (f64)n
                                                                                         : 20);
}

WEB_SET(HTMLInputElement, size) {
    if (!w->a[0].u)
        return web_fail(w, "IndexSizeError", "The value provided is 0, which is an invalid size.");
    char b[16];
    snprintf(b, sizeof b, "%u", w->a[0].u > INT32_MAX ? 20 : w->a[0].u);
    el_set(ELEM, A_size, str_c(b));
    return JS_UNDEFINED;
}
