#include "cssom.h"

typedef struct PropName {
    Str css;
    bool page, face;
} PropName;

static PropName* props;
static u32 nprops;
static Str* computed_names;
static u32 ncomputed;

/**
 * Order property names for getComputedStyle: by name, those with a leading "-" last.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int computed_order(const void* a, const void* b) {
    Str x = *(const Str*)a, y = *(const Str*)b;
    bool p = x.p[0] == '-', q = y.p[0] == '-';
    return p != q ? p - q : str_cmp(x, y);
}

/**
 * Build the tables of property and descriptor names once per process.
 * @return (void)
 */
static void names_init(void) {
    if (props)
        return;
    int n = css_prop_count(), nl = css_prop_longhands(), na = 0;
    static const char* const page[]   = {"size", "page-orientation", "marks", "bleed"};
    static const char* const face[]   = {"src",
                                         "font-family",
                                         "font-style",
                                         "font-weight",
                                         "font-stretch",
                                         "font-width",
                                         "font-size",
                                         "size-adjust",
                                         "unicode-range",
                                         "font-variant",
                                         "font-feature-settings",
                                         "font-variation-settings",
                                         "font-named-instance",
                                         "font-display",
                                         "font-language-override",
                                         "ascent-override",
                                         "descent-override",
                                         "line-gap-override",
                                         "superscript-position-override",
                                         "subscript-position-override",
                                         "superscript-size-override",
                                         "subscript-size-override"};
    static const char* const margin[] = {"margin", "margin-top", "margin-right", "margin-bottom",
                                         "margin-left"};
    while (css_prop_alias(na).p)
        na++;
    props = xcalloc((size_t)(n + na) + ARRAY_LEN(page) + ARRAY_LEN(face) + ARRAY_LEN(margin),
                    sizeof *props);
    computed_names = xcalloc((size_t)nl, sizeof *computed_names);
    for (int i = 0; i < n; i++) {
        props[nprops++].css = css_prop_name(i);
        if (i < nl)
            computed_names[ncomputed++] = css_prop_name(i);
    }
    for (int i = 0; i < na; i++)
        props[nprops++].css = css_prop_alias(i);
    for (size_t i = 0; i < ARRAY_LEN(margin); i++)
        props[nprops++] = (PropName){.css = str_c(margin[i]), .page = true};
    for (size_t i = 0; i < ARRAY_LEN(page); i++)
        props[nprops++] = (PropName){.css = str_c(page[i]), .page = true};
    for (size_t i = 0; i < ARRAY_LEN(face); i++)
        props[nprops++] = (PropName){.css = str_c(face[i]), .face = true};
    qsort(computed_names, ncomputed, sizeof *computed_names, computed_order);
}

/**
 * Write the IDL attribute name of a CSS property to out (64 bytes) and return it.
 * @param css (Str)
 * @param lower_first (bool)
 * @param out (char*)
 * @return (Str)
 */
static Str camel(Str css, bool lower_first, char* out) {
    size_t n = 0;
    for (size_t i = 0; i < css.n && n < 62; i++) {
        if (css.p[i] != '-' || i + 1 >= css.n) {
            out[n++] = css.p[i];
            continue;
        }
        i++;
        out[n] = !n && lower_first ? css.p[i] : (char)(css.p[i] - (ch_alpha(css.p[i]) ? 32 : 0));
        n++;
    }
    return (Str){out, n};
}

/**
 * Return the style engine if e is in the document on show, else NULL; *out is its realm.
 * @param e (Element*)
 * @param out (Web**)
 * @return (StyleEngine*)
 */
StyleEngine* web_style_engine(Element* e, Web** out) {
    Web* w = web_of_node(&e->n);
    if (out)
        *out = w;
    return w && !w->dead && w->page && w->doc == e->n.doc ? page_style(w->page) : NULL;
}

/**
 * Return the element an inline or computed style belongs to, or NULL.
 * @param d (StyleDecl*)
 * @return (Element*)
 */
static Element* owner_el(StyleDecl* d) {
    Node* n = web_unwrap_node(d->owner);
    bool valid;
    if (d->picture && is_el(n))
        return n == (Node*)doc_element(n->doc)
                   ? style_transition_find(n->doc, atom_str(d->picture), &valid)
                   : NULL;
    return is_el(n) ? (Element*)n : NULL;
}

/**
 * Valid until script runs or the attribute is written.
 * @param d (StyleDecl*)
 * @return (Decls*)
 */
static Decls* block(StyleDecl* d) {
    if (d->kind == SD_RULE)
        return rule_decls(d->rule);
    Element* e = d->kind == SD_INLINE ? owner_el(d) : NULL;
    if (!e)
        return NULL;
    StyleEngine* se = web_style_engine(e, NULL);
    if (se)
        return style_inline(se, e);
    Str now = el_get(e, A_style);
    if (!d->own || !str_eq(now, d->own_src)) {
        if (d->own)
            decls_free(d->own);
        free((char*)d->own_src.p);
        d->own     = decls_parse(now, e->n.doc->base_url);
        d->own_src = (Str){str_dupz(now), now.n};
    }
    return d->own;
}

/**
 * Pass on a change of the declarations: to the page's styles or the style attribute.
 * @param d (StyleDecl*)
 * @return (void)
 */
static void block_changed(StyleDecl* d) {
    if (d->kind == SD_RULE) {
        Sheet* s = rule_sheet(d->rule);
        if (s)
            web_sheet_touched(d->o.w, s);
        return;
    }
    Element* e      = owner_el(d);
    StyleEngine* se = web_style_engine(e, NULL);
    if (se) {
        style_inline_changed(se, e);
        return;
    }
    Buf b = {0};
    decls_text(d->own, &b);
    free((char*)d->own_src.p);
    d->own_src = (Str){str_dupz(b.n ? buf_str(&b) : S("")), b.n};
    el_set(e, A_style, d->own_src);
    buf_free(&b);
}

/**
 * Return the PSEUDO_* of "::name" or an old ":name", or -1; *unknown when it names no other.
 * @param s (Str)
 * @param unknown (bool*)
 * @return (int)
 */
int web_parse_pseudo(Str s, bool* unknown) {
    static const struct {
        const char* name;
        int id;
        bool old;
    } known[] = {{"before", PSEUDO_BEFORE, true},
                 {"after", PSEUDO_AFTER, true},
                 {"first-line", PSEUDO_FIRST_LINE, true},
                 {"first-letter", PSEUDO_FIRST_LETTER, true},
                 {"marker", PSEUDO_MARKER, false},
                 {"backdrop", PSEUDO_BACKDROP, false},
                 {"placeholder", PSEUDO_PLACEHOLDER, false},
                 {"selection", PSEUDO_SELECTION, false},
                 {"file-selector-button", PSEUDO_FILE_BUTTON, false}};

    *unknown = false;
    if (!s.n || s.p[0] != ':')
        return -1;
    bool two = s.n > 1 && s.p[1] == ':';
    Str n    = str_sub(s, two ? 2 : 1, s.n);
    for (size_t i = 0; i < ARRAY_LEN(known); i++)
        if ((two || known[i].old) && str_ieq(n, str_c(known[i].name)))
            return known[i].id;
    *unknown = true;
    return -1;
}

/**
 * Return the "::name" of a PSEUDO_* value, "" for other numbers.
 * @param p (int)
 * @return (Str)
 */
Str web_pseudo_name(int p) {
    static const char* const n[] = {"::before",      "::after",      "::marker",
                                    "::backdrop",    "::first-line", "::first-letter",
                                    "::placeholder", "::selection",  "::file-selector-button"};
    return p >= 0 && (size_t)p < ARRAY_LEN(n) ? str_c(n[p]) : S("");
}

/**
 * Values that only layout knows (cssom "resolved value").
 * @param p (Str)
 * @return (bool)
 */
static bool needs_layout(Str p) {
    static const char* const starts[] = {"margin",
                                         "padding",
                                         "inset",
                                         "transform",
                                         "perspective-origin",
                                         "grid-template",
                                         "-webkit-transform",
                                         "-webkit-perspective-origin"};
    static const char* const is[]     = {
        "width",           "height",        "inline-size", "block-size", "top",       "right",
        "bottom",          "left",          "translate",   "grid",       "min-width", "min-height",
        "min-inline-size", "min-block-size"};
    for (size_t i = 0; i < ARRAY_LEN(is); i++)
        if (str_ieq(p, str_c(is[i])))
            return true;
    for (size_t i = 0; i < ARRAY_LEN(starts); i++) {
        Str s = str_c(starts[i]);
        if (p.n >= s.n && str_ieq(str_sub(p, 0, s.n), s))
            return true;
    }
    return false;
}

/**
 * Return the style of a pseudo-element of a view transition that is not there now.
 * @param d (StyleDecl*)
 * @param out (StyleEngine**)
 * @return (ComputedStyle*) NULL when d is about another element than the root
 */
static ComputedStyle* absent_picture(StyleDecl* d, StyleEngine** out) {
    Node* n         = web_unwrap_node(d->owner);
    StyleEngine* se = is_el(n) ? web_style_engine((Element*)n, NULL) : NULL;
    if (!se || n != (Node*)doc_element(n->doc))
        return NULL;
    *out = se;
    return style_transition_any(se, atom_str(d->picture));
}

/**
 * A new reference, or NULL when there is nothing to show: not in a document on show, or an unknown
 * pseudo-element.
 * @param d (StyleDecl*)
 * @param layout (bool)
 * @param out (StyleEngine**)
 * @return (ComputedStyle*)
 */
static ComputedStyle* computed(StyleDecl* d, bool layout, StyleEngine** out) {
    Element* e = d->nothing ? NULL : owner_el(d);
    Web* w;
    if (d->picture && !e)
        return absent_picture(d, out);
    StyleEngine* se = e ? web_style_engine(e, &w) : NULL;
    if (!se || !e->n.in_document)
        return NULL;
    if (layout)
        page_update_rendering(w->page);
    else
        page_update_style(w->page);
    if (w->dead || !(se = web_style_engine(e, NULL)))
        return NULL;
    *out = se;

    for (Node* n = &e->n; n->type != NODE_DOCUMENT; n = flat_parent(n))
        if (!flat_parent(n))
            return NULL;
    ComputedStyle* cs = style_of(se, e);
    if (!cs)
        return NULL;
    if (d->pseudo < 0) {
        style_ref(cs);
        return cs;
    }
    ComputedStyle* p = style_of_pseudo_any(se, e, d->pseudo);
    return p ? p : style_anonymous(cs, DISP_INLINE);
}

/**
 * Tell whether a property is one of the minimum sizes.
 * @param p (Str)
 * @return (bool)
 */
static bool is_min_size(Str p) {
    return str_ieq(p, S("min-width")) || str_ieq(p, S("min-height")) ||
           str_ieq(p, S("min-inline-size")) || str_ieq(p, S("min-block-size"));
}

/**
 * An automatic minimum size resolves to 0px, except where it may be something else: with an aspect
 * ratio, or in a flex or grid container.
 * @param se (StyleEngine*)
 * @param e (Element*)
 * @param pseudo (int)
 * @param cs (const ComputedStyle*)
 * @return (bool)
 */
static bool auto_min_shows(StyleEngine* se, Element* e, int pseudo, const ComputedStyle* cs) {
    Buf b = {0};
    const bool ratio =
        style_serialize(se, cs, S("aspect-ratio"), NULL, &b) && !str_eq(buf_str(&b), S("auto"));
    buf_free(&b);
    if (ratio)
        return true;
    for (Node* n = pseudo >= 0 ? &e->n : flat_parent(&e->n); n && is_el(n); n = flat_parent(n)) {
        const ComputedStyle* p = style_of(se, (Element*)n);
        if (!p)
            return false;
        if (p->display != DISP_CONTENTS)
            return p->display == DISP_FLEX || p->display == DISP_INLINE_FLEX ||
                   p->display == DISP_GRID || p->display == DISP_INLINE_GRID;
    }
    return false;
}

/**
 * Append the resolved value of a property; nothing when it is unknown or not on show.
 * @param d (StyleDecl*)
 * @param name (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void computed_value(StyleDecl* d, Str name, Buf* out) {
    StyleEngine* se;
    bool custom = str_starts(name, S("--"));
    if (!custom && css_prop_id(name) < 0)
        return;
    bool layout       = !custom && needs_layout(name);
    ComputedStyle* cs = computed(d, layout, &se);
    if (!cs)
        return;
    UsedValues u, *used = NULL;
    Arena a    = {0};
    Element* e = owner_el(d);
    if (e && layout && cs->display != DISP_NONE && (d->pseudo >= 0 || e->n.box)) {
        layout_used_values_of(page_layout(web_of_node(&e->n)->page), e, d->pseudo, &u, &a);
        used = &u;
    }
    size_t at = out->n;
    if (!style_serialize(se, cs, name, used, out))
        out->n = at;
    else if (is_min_size(name) && str_eq(str_sub(buf_str(out), at, out->n), S("auto")) &&
             !(e && e->n.box && auto_min_shows(se, e, d->pseudo, cs))) {
        out->n = at;
        buf_puts(out, S("0px"));
    } else if ((d->pseudo == PSEUDO_BEFORE || d->pseudo == PSEUDO_AFTER) &&
               str_ieq(name, S("content")) &&
               str_eq(str_sub(buf_str(out), at, out->n), S("normal"))) {
        out->n = at;
        buf_puts(out, S("none"));
    }
    arena_free(&a);
    style_unref(cs);
}

/**
 * Callback of style_custom_names: store a name.
 * @param ud (void*)
 * @param n (Str)
 * @return (void)
 */
static void add_name(void* ud, Str n) {
    StyleDecl* d          = ud;
    d->names[d->nnames++] = n;
}

/**
 * Callback of style_custom_names: count the names in *ud.
 * @param ud (void*)
 * @param n (Str)
 * @return (void)
 */
static void count_name(void* ud, Str n) { ++*(u32*)ud; }

/**
 * Return the i-th property name of a computed style and the number of names in *len.
 * @param d (StyleDecl*)
 * @param i (u32)
 * @param len (u32*)
 * @return (Str)
 */
static Str computed_name(StyleDecl* d, u32 i, u32* len) {
    StyleEngine* se;
    ComputedStyle* cs = computed(d, false, &se);
    names_init();
    *len = 0;
    if (!cs)
        return (Str){0};
    if (cs != d->names_of) {
        u32 n = 0;
        style_custom_names(cs, count_name, &n);
        arena_free(&d->a);
        d->names  = arena_array(&d->a, Str, n);
        d->nnames = 0;
        style_custom_names(cs, add_name, d);
        style_unref(d->names_of);
        d->names_of = cs;
        style_ref(cs);
    }
    style_unref(cs);
    *len = ncomputed + d->nnames;
    return i < ncomputed ? computed_names[i] : i < *len ? d->names[i - ncomputed] : (Str){0};
}

/**
 * Mark the element or rule the declarations belong to.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void decl_trace(JSTracer* t, void* p) { js_trace(t, ((StyleDecl*)p)->owner); }

/**
 * Free the declarations and names a collected object owns.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void decl_finalize(JSRuntime* rt, void* p) {
    StyleDecl* d = p;
    if (d->own)
        decls_free(d->own);
    free((char*)d->own_src.p);
    if (d->names_of)
        style_unref(d->names_of);
    arena_free(&d->a);
}

/**
 * Return the number of declared, or for computed styles all, properties.
 * @param w (Web*)
 * @param self (void*)
 * @return (u32)
 */
static u32 decl_length(Web* w, void* self) {
    StyleDecl* d = self;
    u32 n        = 0;
    if (d->kind == SD_COMPUTED) {
        computed_name(d, 0, &n);
        return n;
    }
    Decls* b = block(d);
    return b ? (u32)decls_count(b) : 0;
}

/**
 * Return the i-th property name, or JS_EMPTY past the end.
 * @param w (Web*)
 * @param self (void*)
 * @param i (u32)
 * @return (JSValue)
 */
static JSValue decl_item(Web* w, void* self, u32 i) {
    StyleDecl* d = self;
    if (d->kind == SD_COMPUTED) {
        u32 n;
        Str s = computed_name(d, i, &n);
        return i < n ? web_str(w, s) : JS_EMPTY;
    }
    Decls* b = block(d);
    return b && i < (u32)decls_count(b) ? web_str(w, decls_name(b, (int)i)) : JS_EMPTY;
}

static const WebLegacy decl_legacy = {.length = decl_length, .item = decl_item};
WEB_CLASS(CSSStyleDeclaration, .trace = decl_trace, .finalize = decl_finalize,
          .legacy = &decl_legacy);
WEB_CLASS(CSSStyleProperties, .trace = decl_trace, .finalize = decl_finalize,
          .legacy = &decl_legacy);
WEB_CLASS(CSSPageDescriptors, .trace = decl_trace, .finalize = decl_finalize,
          .legacy = &decl_legacy);
WEB_CLASS(CSSFontFaceDescriptors, .trace = decl_trace, .finalize = decl_finalize,
          .legacy = &decl_legacy);
WEB_CLASS(CSSPositionTryDescriptors, .trace = decl_trace, .finalize = decl_finalize,
          .legacy = &decl_legacy);
#define DECL ((StyleDecl*)w->self)

/**
 * Return the value of a property as a string, "" when it is not set.
 * @param w (Web*)
 * @param d (StyleDecl*)
 * @param name (Str)
 * @return (JSValue)
 */
static JSValue get_value(Web* w, StyleDecl* d, Str name) {
    Buf b = {0};
    if (d->kind == SD_COMPUTED)
        computed_value(d, name, &b);
    else {
        Decls* k = block(d);
        if (k)
            decls_get(k, name, &b);
    }
    JSValue v = web_str(w, b.n ? buf_str(&b) : S(""));
    buf_free(&b);
    return v;
}

/**
 * Remove a property and report the change, if it was set.
 * @param d (StyleDecl*)
 * @param name (Str)
 * @return (void)
 */
static void remove_prop(StyleDecl* d, Str name) {
    Decls* k = block(d);
    if (k && decls_remove(k, name))
        block_changed(d);
}

/**
 * Set a property, or remove it for an empty value; an invalid value changes nothing.
 * @param d (StyleDecl*)
 * @param name (Str)
 * @param value (Str)
 * @param important (bool)
 * @return (void)
 */
static void set_value(StyleDecl* d, Str name, Str value, bool important) {
    if (!value.n) {
        remove_prop(d, name);
        return;
    }
    Decls* k = block(d);
    if (!k)
        return;
    if (!str_starts(name, S("--")) && !str_trim(value).n) {
        remove_prop(d, name);
        return;
    }
    const u32 was = decls_version(k);
    if (decls_set(k, name, value, important) && decls_version(k) != was)
        block_changed(d);
}

/**
 * Throw the NoModificationAllowedError of computed styles.
 * @param w (WCall*)
 * @param name (Str)
 * @return (JSValue)
 */
static JSValue read_only(WCall* w, Str name) {
    return web_fail(w, "NoModificationAllowedError",
                    "These styles are computed, and therefore the '" STR_FMT
                    "' property is read-only.",
                    STR_ARG(name));
}

WEB_GET(CSSStyleDeclaration, cssText) {
    Buf b = {0};
    if (DECL->kind != SD_COMPUTED) {
        Decls* k = block(DECL);
        if (k)
            decls_text(k, &b);
    }
    JSValue v = web_str(w->w, b.n ? buf_str(&b) : S(""));
    buf_free(&b);
    return v;
}

WEB_SET(CSSStyleDeclaration, cssText) {
    if (DECL->kind == SD_COMPUTED)
        return web_fail(
            w, "NoModificationAllowedError",
            "These styles are computed, and the 'cssText' property is therefore read-only.");
    Decls* k = block(DECL);
    if (k) {
        decls_set_text(k, w->a[0].s);
        block_changed(DECL);
    }
    return JS_UNDEFINED;
}

WEB_GET(CSSStyleDeclaration, length) { return js_int((i32)decl_length(w->w, DECL)); }

WEB_OP(CSSStyleDeclaration, item) {
    JSValue v = decl_item(w->w, DECL, w->a[0].u);
    return v ? v : web_str(w->w, S(""));
}

WEB_OP(CSSStyleDeclaration, getPropertyValue) { return get_value(w->w, DECL, w->a[0].s); }

WEB_OP(CSSStyleDeclaration, getPropertyPriority) {
    Decls* k = DECL->kind == SD_COMPUTED ? NULL : block(DECL);
    return web_str(w->w, k && decls_important(k, w->a[0].s) ? S("important") : S(""));
}

WEB_OP(CSSStyleDeclaration, setProperty) {
    if (DECL->kind == SD_COMPUTED)
        return read_only(w, w->a[0].s);
    Str prio = w->a[2].s;
    if (prio.n && !str_ieq(prio, S("important")) && w->a[1].s.n)
        return JS_UNDEFINED;
    set_value(DECL, w->a[0].s, w->a[1].s, prio.n > 0);
    return JS_UNDEFINED;
}

WEB_OP(CSSStyleDeclaration, removeProperty) {
    if (DECL->kind == SD_COMPUTED)
        return read_only(w, w->a[0].s);
    JSValue old = get_value(w->w, DECL, w->a[0].s);
    remove_prop(DECL, w->a[0].s);
    return old;
}

WEB_GET(CSSStyleDeclaration, parentRule) { return DECL->kind == SD_RULE ? DECL->owner : JS_NULL; }

WEB_GET(CSSStyleProperties, cssFloat) { return get_value(w->w, DECL, S("float")); }

WEB_SET(CSSStyleProperties, cssFloat) {
    if (DECL->kind == SD_COMPUTED)
        return read_only(w, S("float"));
    set_value(DECL, S("float"), w->a[0].s, false);
    return JS_UNDEFINED;
}

/**
 * The accessors that the IDL gives for every property. They bypass the generic glue: style writes
 * are hot.
 * @param c (JSCall*)
 * @return (StyleDecl*)
 */
static StyleDecl* prop_self(JSCall* c) {
    StyleDecl* d = web_unwrap(c->this_val, WI_CSSStyleDeclaration);
    if (!d || d->o.w->dead) {
        js_throw_error(c->cx, JS_TYPE_ERROR, "Illegal invocation");
        return NULL;
    }
    return d;
}

/**
 * Getter of all property attributes; magic is the index in props.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue prop_get(JSCall* c) {
    StyleDecl* d = prop_self(c);
    return d ? get_value(d->o.w, d, props[c->magic].css) : JS_EXCEPTION;
}

/**
 * Setter of all property attributes; magic is the index in props.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue prop_set(JSCall* c) {
    StyleDecl* d = prop_self(c);
    Str name     = props[c->magic].css;
    if (!d)
        return JS_EXCEPTION;
    JSValue v = js_argn(c, 0);
    Arena a   = {0};
    Str s     = js_is_null(v) ? S("") : js_to_str(c->cx, v, &a);
    if (!s.p) {
        arena_free(&a);
        return JS_EXCEPTION;
    }
    if (d->kind == SD_COMPUTED) {
        arena_free(&a);
        return web_throw_dom(c->cx, "NoModificationAllowedError",
                             "Failed to set the '" STR_FMT
                             "' property on 'CSSStyleDeclaration': These styles are computed, and "
                             "therefore the '" STR_FMT "' property is read-only.",
                             STR_ARG(name), STR_ARG(name));
    }
    WebRT* rt = d->o.w->rt;
    web_ce_push(rt);
    set_value(d, name, s, false);
    web_ce_pop(rt);
    arena_free(&a);
    return JS_UNDEFINED;
}

/**
 * Add the attribute of every property to a style prototype; other interfaces are left alone.
 * @param w (Web*)
 * @param id (WebIfaceId)
 * @param proto (JSValue)
 * @return (void)
 */
void web_style_protos(Web* w, WebIfaceId id, JSValue proto) {
    if (id == WI_FontFace) {
        JSContext* cx   = w->cx;
        const JSValue d = js_call(
            cx, js_get(cx, js_get(cx, js_global(cx), S("Object")), S("getOwnPropertyDescriptor")),
            JS_UNDEFINED, 2, (JSValue[]){proto, js_string(cx, S("width"))});
        if (js_is_object(d))
            js_define_accessor(cx, proto, S("stretch"), js_get(cx, d, S("get")),
                               js_get(cx, d, S("set")), JS_ENUMERABLE | JS_CONFIGURABLE);
    }
    if (id != WI_CSSStyleProperties && id != WI_CSSPageDescriptors &&
        id != WI_CSSFontFaceDescriptors && id != WI_CSSPositionTryDescriptors)
        return;
    names_init();
    JSContext* cx = w->cx;
    for (u32 i = 0; i < nprops; i++) {
        const PropName* p = &props[i];
        if (p->page != (id == WI_CSSPageDescriptors) ||
            p->face != (id == WI_CSSFontFaceDescriptors) ||
            (id == WI_CSSPositionTryDescriptors && !css_prop_places(p->css)))
            continue;
        char tmp[64];
        JSValue get, set;
        if (p->page || p->face) {
            const Str names[] = {camel(p->css, false, tmp), p->css};
            for (int k = 0; k < (str_find_ch(p->css, '-') < 0 ? 1 : 2); k++) {
                char g[80], s[80];
                snprintf(g, sizeof g, "get " STR_FMT, STR_ARG(names[k]));
                snprintf(s, sizeof s, "set " STR_FMT, STR_ARG(names[k]));
                js_define_accessor(cx, proto, names[k],
                                   js_function(cx, str_c(g), prop_get, 0, (int)i, NULL),
                                   js_function(cx, str_c(s), prop_set, 1, (int)i, NULL),
                                   JS_ENUMERABLE | JS_CONFIGURABLE);
            }
            continue;
        }
        get = js_function(cx, p->css, prop_get, 0, (int)i, NULL);
        set = js_function(cx, p->css, prop_set, 1, (int)i, NULL);
        js_define_accessor(cx, proto, camel(p->css, false, tmp), get, set,
                           JS_ENUMERABLE | JS_CONFIGURABLE);
        if (str_find_ch(p->css, '-') < 0)
            continue;
        if (str_starts(p->css, S("-webkit-")))
            js_define_accessor(cx, proto, camel(p->css, true, tmp), get, set,
                               JS_ENUMERABLE | JS_CONFIGURABLE);
        js_define_accessor(cx, proto, p->css, get, set, JS_ENUMERABLE | JS_CONFIGURABLE);
    }
}

/**
 * Create the style object of a rule, which rule_obj keeps alive.
 * @param w (Web*)
 * @param rule_obj (JSValue)
 * @param r (Rule*)
 * @param id (WebIfaceId)
 * @return (JSValue)
 */
JSValue web_rule_style(Web* w, JSValue rule_obj, Rule* r, WebIfaceId id) {
    StyleDecl* d = web_obj_new(w, id, sizeof *d);
    d->kind      = SD_RULE;
    d->pseudo    = -1;
    d->owner     = rule_obj;
    d->rule      = r;
    return d->o.self;
}

WEB_GET(ElementCSSInlineStyle, style) {
    StyleDecl* d = web_obj_new(web_of_node(NODE), WI_CSSStyleProperties, sizeof *d);
    d->kind      = SD_INLINE;
    d->pseudo    = -1;
    d->owner     = w->this_val;
    return d->o.self;
}

WEB_OP(Window, getComputedStyle) {
    StyleDecl* d = web_obj_new(w->w, WI_CSSStyleProperties, sizeof *d);
    d->kind      = SD_COMPUTED;
    d->pseudo    = -1;
    d->owner     = w->a[0].v;
    bool picture = false;
    if (w->a[1].kind == WT_STR)
        style_transition_find(((Node*)w->a[0].p)->doc, w->a[1].s, &picture);
    if (picture)
        d->picture = atom(w->a[1].s);
    else if (w->a[1].kind == WT_STR)
        d->pseudo = web_parse_pseudo(w->a[1].s, &d->nothing);
    return d->o.self;
}

WEB_OP(CSS, escape) {
    Buf b = {0};
    css_escape_ident(w->a[0].s, &b);
    JSValue v = web_str(w->w, b.n ? buf_str(&b) : S(""));
    buf_free(&b);
    return v;
}

WEB_OP(CSS, supports) {
    return js_bool(w->overload == 0 ? css_supports(w->a[0].s, w->a[1].s)
                                    : css_supports_condition(w->a[0].s));
}

WEB_OP(CSS, registerProperty) {
    const WVal* d   = w->a[0].dict;
    StyleEngine* se = w->w->page ? page_style(w->w->page) : NULL;
    if (!se)
        return JS_UNDEFINED;
    const char* exc = NULL;
    bool has        = d[WD_PropertyDefinition_initialValue].has;
    if (!style_register_property(
            se, d[WD_PropertyDefinition_name].s,
            d[WD_PropertyDefinition_syntax].has ? d[WD_PropertyDefinition_syntax].s : S("*"),
            !d[WD_PropertyDefinition_inherits].has || d[WD_PropertyDefinition_inherits].b,
            has ? &d[WD_PropertyDefinition_initialValue].s : NULL, &exc))
        return web_fail(w, exc,
                        str_eq(str_c(exc), S("InvalidModificationError"))
                            ? "The name provided has already been registered."
                            : "The registration is not valid: check the name, the syntax and the "
                              "initial value.");
    page_mark_dirty(w->w->page);
    return JS_UNDEFINED;
}
