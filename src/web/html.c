#include "forms.h"

WEB_EXPOSE(HTMLUnknownElement, HTMLAnchorElement, HTMLAreaElement, HTMLAudioElement, HTMLBRElement,
           HTMLBaseElement, HTMLBodyElement, HTMLButtonElement, HTMLCanvasElement, HTMLDListElement,
           HTMLDataElement, HTMLDataListElement)
WEB_EXPOSE(HTMLDetailsElement, HTMLDialogElement, HTMLDirectoryElement, HTMLDivElement,
           HTMLEmbedElement, HTMLFieldSetElement, HTMLFontElement, HTMLFormElement,
           HTMLFrameElement, HTMLFrameSetElement, HTMLHRElement, HTMLHeadElement)
WEB_EXPOSE(HTMLHeadingElement, HTMLHtmlElement, HTMLIFrameElement, HTMLImageElement,
           HTMLInputElement, HTMLLIElement, HTMLLabelElement, HTMLLegendElement, HTMLLinkElement,
           HTMLMapElement, HTMLMarqueeElement, HTMLMenuElement)
WEB_EXPOSE(HTMLMetaElement, HTMLMeterElement, HTMLModElement, HTMLOListElement, HTMLObjectElement,
           HTMLOptGroupElement, HTMLOptionElement, HTMLOutputElement, HTMLParagraphElement,
           HTMLParamElement, HTMLPictureElement)
WEB_EXPOSE(HTMLPreElement, HTMLProgressElement, HTMLQuoteElement, HTMLScriptElement,
           HTMLSelectElement, HTMLSelectedContentElement, HTMLSourceElement, HTMLSpanElement,
           HTMLStyleElement, HTMLTableCaptionElement)
WEB_EXPOSE(HTMLTableCellElement, HTMLTableColElement, HTMLTableElement, HTMLTableRowElement,
           HTMLTableSectionElement, HTMLTemplateElement, HTMLTextAreaElement, HTMLTimeElement,
           HTMLTitleElement, HTMLTrackElement, HTMLUListElement, HTMLVideoElement)
WEB_EXPOSE(SVGElement, SVGSVGElement, SVGGElement, SVGDefsElement, SVGDescElement,
           SVGMetadataElement, SVGTitleElement, SVGSymbolElement, SVGUseElement, SVGSwitchElement,
           SVGStyleElement, SVGPathElement, SVGRectElement, SVGCircleElement, SVGEllipseElement)
WEB_EXPOSE(SVGLineElement, SVGPolylineElement, SVGPolygonElement, SVGTextElement, SVGTSpanElement,
           SVGTextPathElement, SVGImageElement, SVGForeignObjectElement, SVGMarkerElement,
           SVGLinearGradientElement, SVGRadialGradientElement)
WEB_EXPOSE(SVGStopElement, SVGPatternElement, SVGScriptElement, SVGAElement, SVGViewElement,
           SVGClipPathElement, SVGMaskElement, SVGFilterElement, MathMLElement)

/**
 * Setter of a keyword attribute with a boolean property: write the keyword on or off.
 * @param w (WCall*)
 * @param attr (const char*)
 * @param on (const char*)
 * @param off (const char*)
 * @return (JSValue)
 */
static JSValue set_flag(WCall* w, const char* attr, const char* on, const char* off) {
    el_set(ELEM, atom(str_c(attr)), str_c(w->a[0].b ? on : off));
    return JS_UNDEFINED;
}

/**
 * on, off: keywords; the empty string counts as on. Inherits from the parent element.
 * @param e (Element*)
 * @param attr (const char*)
 * @param off (const char*)
 * @param dflt (bool)
 * @return (bool)
 */
static bool inherited_flag(Element* e, const char* attr, const char* off, bool dflt) {
    Atom a = atom(str_c(attr));
    for (Node* n = &e->n; is_el(n); n = n->parent ? n->parent : NULL) {
        Str v = el_get((Element*)n, a);
        if (!v.p)
            continue;
        if (str_ieq(v, str_c(off)))
            return false;
        if (!v.n || str_ieq(v, S("true")) || str_ieq(v, S("yes")) || str_ieq(v, S("on")))
            return true;
    }
    return dflt;
}

WEB_GET(HTMLElement, translate) { return js_bool(inherited_flag(ELEM, "translate", "no", true)); }

WEB_SET(HTMLElement, translate) { return set_flag(w, "translate", "yes", "no"); }

WEB_GET(HTMLElement, spellcheck) {
    return js_bool(inherited_flag(ELEM, "spellcheck", "false", true));
}

WEB_SET(HTMLElement, spellcheck) { return set_flag(w, "spellcheck", "true", "false"); }

WEB_GET(HTMLElement, writingSuggestions) {
    return web_str(w->w, inherited_flag(ELEM, "writingsuggestions", "false", true) ? S("true")
                                                                                   : S("false"));
}

WEB_GET(HTMLElement, autocorrect) {
    return js_bool(inherited_flag(ELEM, "autocorrect", "off", true));
}

WEB_SET(HTMLElement, autocorrect) { return set_flag(w, "autocorrect", "on", "off"); }

WEB_GET(HTMLElement, autocapitalize) {
    Str v = el_get(ELEM, ATOM("autocapitalize"));
    if (!v.n)
        return web_str(w->w, S(""));
    if (str_ieq(v, S("off")) || str_ieq(v, S("none")))
        return web_str(w->w, S("none"));
    if (str_ieq(v, S("words")))
        return web_str(w->w, S("words"));
    return web_str(w->w, str_ieq(v, S("characters")) ? S("characters") : S("sentences"));
}

WEB_GET(HTMLElement, draggable) {
    Str v = el_get(ELEM, A_draggable);
    if (str_ieq(v, S("true")))
        return JS_TRUE;
    if (str_ieq(v, S("false")))
        return JS_FALSE;
    return js_bool(el_is(NODE, T_img) || (el_is(NODE, T_a) && el_has(ELEM, A_href)));
}

WEB_SET(HTMLElement, draggable) { return set_flag(w, "draggable", "true", "false"); }

WEB_GET(HTMLElement, hidden) {
    Str v = el_get(ELEM, A_hidden);
    return !v.p                           ? JS_FALSE
           : str_ieq(v, S("until-found")) ? web_str(w->w, S("until-found"))
                                          : JS_TRUE;
}

WEB_SET(HTMLElement, hidden) {
    const WVal* a = &w->a[0];
    bool str      = a->kind == WT_STR;
    if (str && str_ieq(a->s, S("until-found")))
        el_set(ELEM, A_hidden, S("until-found"));
    else if (a->kind == WT_UNDEF || (a->kind == WT_BOOL && !a->b) || (str && !a->s.n) ||
             (a->kind == WT_UDOUBLE && (a->d == 0 || isnan(a->d))))
        el_remove_attr(ELEM, A_hidden);
    else
        el_set(ELEM, A_hidden, S(""));
    return JS_UNDEFINED;
}

WEB_GET(HTMLElement, accessKeyLabel) {
    return web_str(w->w,
                   el_get(ELEM, ATOM("accesskey")).n ? el_get(ELEM, ATOM("accesskey")) : S(""));
}

WEB_GET(HTMLElement, popover) {
    Str v = el_get(ELEM, A_popover);
    if (!v.p)
        return JS_NULL;
    return web_str(w->w, !v.n || str_ieq(v, S("auto")) ? S("auto")
                         : str_ieq(v, S("hint"))       ? S("hint")
                                                       : S("manual"));
}

WEB_SET(HTMLElement, popover) {
    if (w->a[0].kind == WT_UNDEF)
        el_remove_attr(ELEM, A_popover);
    else
        el_set(ELEM, A_popover, w->a[0].s);
    return JS_UNDEFINED;
}

/**
 * 1 on, 0 off, 2 plaintext-only, -1 inherit
 * @param e (const Element*)
 * @return (int)
 */
static int editable_state(const Element* e) {
    Str v = el_get(e, A_contenteditable);
    if (!v.p)
        return -1;
    return !v.n || str_ieq(v, S("true"))     ? 1
           : str_ieq(v, S("false"))          ? 0
           : str_ieq(v, S("plaintext-only")) ? 2
                                             : -1;
}

WEB_GET(ElementContentEditable, contentEditable) {
    static const char* const n[] = {"inherit", "false", "true", "plaintext-only"};
    return web_str(w->w, str_c(n[editable_state(ELEM) + 1]));
}

WEB_SET(ElementContentEditable, contentEditable) {
    Str v                         = w->a[0].s;
    static const char* const ok[] = {"true", "false", "plaintext-only"};
    if (str_ieq(v, S("inherit"))) {
        el_remove_attr(ELEM, A_contenteditable);
        return JS_UNDEFINED;
    }
    for (size_t i = 0; i < 3; i++)
        if (str_ieq(v, str_c(ok[i]))) {
            el_set(ELEM, A_contenteditable, str_c(ok[i]));
            return JS_UNDEFINED;
        }
    return web_fail(w, "SyntaxError",
                    "The value provided ('" STR_FMT
                    "') is not one of 'true', 'false', 'plaintext-only', or 'inherit'.",
                    STR_ARG(v));
}

/**
 * Tell whether e is an editing host, inside one, or in a document in design mode.
 * @param e (const Element*)
 * @return (bool)
 */
bool web_is_editable(const Element* e) {
    for (const Node* n = &e->n; n; n = n->parent) {
        if (n->type == NODE_DOCUMENT)
            return web_doc((Document*)n)->design_mode;
        int s = is_el(n) ? editable_state((const Element*)n) : -1;
        if (s >= 0)
            return s > 0;
    }
    return false;
}

WEB_GET(ElementContentEditable, isContentEditable) { return js_bool(web_is_editable(ELEM)); }

typedef struct Data {
    WebObj o;
    JSValue el;
} Data;

/**
 * Tracer of DOMStringMap: its element.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void data_trace(JSTracer* t, void* p) { js_trace(t, ((Data*)p)->el); }

/**
 * Return the element a DOMStringMap belongs to, NULL when it is gone.
 * @param p (void*)
 * @return (Element*)
 */
static Element* data_el(void* p) { return (Element*)web_unwrap_node(((Data*)p)->el); }

/**
 * Append data-foo-bar for the property fooBar; false when the name cannot be expressed ("-x").
 * @param name (Str)
 * @param out (Buf*)
 * @return (bool)
 */
static bool to_attr(Str name, Buf* out) {
    buf_puts(out, S("data-"));
    for (size_t i = 0; i < name.n; i++) {
        char c = name.p[i];
        if (c == '-' && i + 1 < name.n && name.p[i + 1] >= 'a' && name.p[i + 1] <= 'z')
            return false;
        if (c >= 'A' && c <= 'Z') {
            buf_putc(out, '-');
            c = (char)(c + 32);
        }
        buf_putc(out, c);
    }
    return true;
}

/**
 * Named getter of dataset: the attribute's value or JS_EMPTY.
 * @param w (Web*)
 * @param self (void*)
 * @param name (Str)
 * @return (JSValue)
 */
static JSValue data_named(Web* w, void* self, Str name) {
    Buf b      = {0};
    Element* e = data_el(self);
    Attr* a    = e && to_attr(name, &b) && atom_find(buf_str(&b))
                     ? el_attr_ns(e, 0, atom_find(buf_str(&b)))
                     : NULL;
    buf_free(&b);
    return a ? web_str(w, a->value) : JS_EMPTY;
}

/**
 * Named setter of dataset: 1 when done, -1 when it threw.
 * @param w (Web*)
 * @param self (void*)
 * @param name (Str)
 * @param v (JSValue)
 * @return (int)
 */
static int data_set(Web* w, void* self, Str name, JSValue v) {
    Buf b      = {0};
    Element* e = data_el(self);
    int r      = 1;
    if (!to_attr(name, &b)) {
        web_throw_dom(w->cx, "SyntaxError",
                      "Failed to set a named property '" STR_FMT "' on 'DOMStringMap': '" STR_FMT
                      "' is not a valid property name.",
                      STR_ARG(name), STR_ARG(name));
        r = -1;
    } else if (!web_valid_attr_name(buf_str(&b))) {
        web_throw_dom(w->cx, "InvalidCharacterError",
                      "Failed to set a named property '" STR_FMT "' on 'DOMStringMap': '" STR_FMT
                      "' is not a valid attribute name.",
                      STR_ARG(name), STR_ARG(buf_str(&b)));
        r = -1;
    } else {
        Arena a = {0};
        Str s   = js_to_str(w->cx, v, &a);
        if (!s.p)
            r = -1;
        else if (e) {
            web_ce_push(w->rt);
            el_set_ns(e, 0, atom(buf_str(&b)), s);
            web_ce_pop(w->rt);
        }
        arena_free(&a);
    }
    buf_free(&b);
    return r;
}

/**
 * Named deleter of dataset; returns whether there was such an attribute.
 * @param w (Web*)
 * @param self (void*)
 * @param name (Str)
 * @return (int)
 */
static int data_del(Web* w, void* self, Str name) {
    Buf b      = {0};
    Element* e = data_el(self);
    Atom a     = e && to_attr(name, &b) ? atom_find(buf_str(&b)) : 0;
    bool had   = a && el_attr_ns(e, 0, a);
    if (had) {
        web_ce_push(w->rt);
        el_remove_attr_ns(e, 0, a);
        web_ce_pop(w->rt);
    }
    buf_free(&b);
    return had;
}

/**
 * Report the property names of dataset to add, in attribute order.
 * @param w (Web*)
 * @param self (void*)
 * @param add (WebNameSink)
 * @param ud (void*)
 * @return (void)
 */
static void data_names(Web* w, void* self, WebNameSink add, void* ud) {
    Element* e = data_el(self);
    for (size_t i = 0; e && i < e->attrs.n; i++) {
        Str n = atom_str(e->attrs.p[i].name);
        if (e->attrs.p[i].ns_uri || !str_starts(n, S("data-")))
            continue;
        Buf b   = {0};
        bool ok = true;
        for (size_t k = 5; k < n.n && ok; k++) {
            ok = !(n.p[k] >= 'A' && n.p[k] <= 'Z');
            if (n.p[k] == '-' && k + 1 < n.n && n.p[k + 1] >= 'a' && n.p[k + 1] <= 'z')
                buf_putc(&b, (char)(n.p[++k] - 32));
            else
                buf_putc(&b, n.p[k]);
        }
        if (ok)
            add(ud, b.n ? buf_str(&b) : S(""));
        buf_free(&b);
    }
}

static const WebLegacy data_legacy = {
    .named = data_named, .set_named = data_set, .del_named = data_del, .names = data_names};
WEB_CLASS(DOMStringMap, .trace = data_trace, .legacy = &data_legacy);

WEB_GET(HTMLOrSVGOrMathMLElement, dataset) {
    Data* d = web_obj_new(w->w, WI_DOMStringMap, sizeof *d);
    d->el   = w->this_val;
    return d->o.self;
}

static const char nonce_key;

WEB_GET(HTMLOrSVGOrMathMLElement, nonce) {
    JSValue v = *web_state(w->w, ELEM, &nonce_key);
    return v ? v : web_str(w->w, el_get(ELEM, A_nonce).p ? el_get(ELEM, A_nonce) : S(""));
}

/**
 * Append the nonce that script set on e; false when only the attribute counts.
 * @param e (const Element*)
 * @param out (Buf*)
 * @return (bool)
 */
bool web_nonce_slot(const Element* e, Buf* out) {
    NodeX* x = nodex_get(&e->n);
    for (size_t i = 0; x && i < x->same.n; i++)
        if (x->same.p[i].key == &nonce_key && js_is_string(x->same.p[i].v)) {
            Web* w  = web_doc(e->n.doc)->w;
            Arena a = {0};
            buf_puts(out, js_to_str(w->cx, x->same.p[i].v, &a));
            arena_free(&a);
            return true;
        }
    return false;
}

WEB_SET(HTMLOrSVGOrMathMLElement, nonce) {
    *web_state(w->w, ELEM, &nonce_key) = web_str(w->w, w->a[0].s);
    return JS_UNDEFINED;
}

/**
 * Tell whether e can take focus; by_default: also without a tabindex attribute.
 * @param e (const Element*)
 * @param by_default (bool*)
 * @return (bool)
 */
static bool focusable(const Element* e, bool* by_default) {
    i64 n;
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
            d = !web_el_disabled(e);
            if (!d)
                return false;
            break;
        case T_input:
            if (web_el_disabled(e) || str_ieq(el_get(e, A_type), S("hidden")))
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
            d = e->n.parent && el_is(e->n.parent, T_details);
            break;
        default:
            if (web_ce_is_face(e) && web_el_disabled(e))
                return false;
        }
    else if (el_is_svg(&e->n, T_a))
        d = el_has(e, A_href) || el_has(e, A_xlink_href);
    if (editable_state(e) > 0)
        d = true;
    *by_default = d;
    return d || web_parse_long(el_get(e, A_tabindex), &n);
}

WEB_GET(HTMLOrSVGOrMathMLElement, tabIndex) {
    i64 n;
    bool d = false;
    if (web_parse_long(el_get(ELEM, A_tabindex), &n) && n >= INT32_MIN && n <= INT32_MAX)
        return js_int((i32)n);
    focusable(ELEM, &d);
    if (!d && ELEM->ns == NS_HTML)
        switch (ELEM->tag) {
        case T_a:
        case T_button:
        case T_frame:
        case T_iframe:
        case T_input:
        case T_select:
        case T_textarea:
            d = true;
        }
    return js_int(d ? 0 : -1);
}

/**
 * Find what focus() on e focuses, through shadow hosts that delegate focus; NULL for nothing.
 * @param e (Element*)
 * @return (Element*)
 */
static Element* focus_target(Element* e) {
    bool d;
    for (int hops = 0; e->shadow && ((ShadowRoot*)e->shadow)->delegates_focus && hops < 100;
         hops++) {
        Element* found = NULL;
        for (Node* n = e->shadow; n && !found; n = node_next(n, e->shadow))
            if (is_el(n) &&
                (focusable((Element*)n, &d) ||
                 (((Element*)n)->shadow && ((ShadowRoot*)((Element*)n)->shadow)->delegates_focus)))
                found = (Element*)n;
        if (!found)
            return NULL;
        e = found;
    }
    return focusable(e, &d) ? e : NULL;
}

WEB_OP(HTMLOrSVGOrMathMLElement, focus) {
    Element* e = ELEM;
    Web* me    = web_of_node(&e->n);
    if (!e->n.in_document || !me || !me->page)
        return JS_UNDEFINED;
    page_update_rendering(me->page);
    if (!(e = focus_target(e)))
        return JS_UNDEFINED;
    bool prevent = w->a[0].dict[WD_FocusOptions_preventScroll].b;
    page_set_focus(me->page, e, true);
    if (!prevent && !me->dead && me->page && page_focused(me->page) == e)
        page_scroll_into_view(me->page, e, S("nearest"), S("nearest"), false);
    return JS_UNDEFINED;
}

WEB_OP(HTMLOrSVGOrMathMLElement, blur) {
    Web* me = web_of_node(NODE);
    if (me && me->page && page_focused(me->page) == ELEM)
        page_set_focus(me->page, NULL, false);
    return JS_UNDEFINED;
}

WEB_GET(HTMLScriptElement, src) {
    if (!el_has(ELEM, A_src))
        return web_str(w->w, S(""));
    Buf b = {0};
    web_resolve_url(NODE->doc, el_get(ELEM, A_src), &b);
    JSValue v = web_str(w->w, buf_str(&b));
    buf_free(&b);
    return v;
}

WEB_SET(HTMLScriptElement, src) {
    el_set(ELEM, A_src, w->a[0].s);
    return JS_UNDEFINED;
}

/**
 * Tell whether a script element still has "force async" set.
 * @param e (Element*)
 * @return (bool)
 */
static bool forced(Element* e) {
    NodeX* x = nodex_get(&e->n);
    return x && x->force_async;
}

WEB_GET(HTMLScriptElement, async) { return js_bool(forced(ELEM) || el_has(ELEM, A_async)); }

WEB_SET(HTMLScriptElement, async) {
    nodex(NODE)->force_async = false;
    if (w->a[0].b)
        el_set(ELEM, A_async, S(""));
    else
        el_remove_attr(ELEM, A_async);
    return JS_UNDEFINED;
}

/**
 * Getter of `text`: the element's "child text content".
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue child_text_js(WCall* w) {
    Buf b = {0};
    web_child_text(NODE, &b);
    JSValue v = web_str(w->w, b.n ? buf_str(&b) : S(""));
    buf_free(&b);
    return v;
}

/**
 * Setter of the text properties: replace all children by one text node.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue set_text(WCall* w) {
    web_set_text_content(w->w, NODE, w->a[0].kind == WT_UNDEF ? S("") : w->a[0].s);
    return JS_UNDEFINED;
}

WEB_GET(HTMLScriptElement, text) { return child_text_js(w); }

/**
 * Setter of the text of a script element, which the glue has held against the page's policy.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue set_script(WCall* w) {
    web_trust_text(w->w, NODE, w->a[0].kind == WT_UNDEF ? S("") : w->a[0].s);
    return set_text(w);
}

WEB_SET(HTMLScriptElement, text) { return set_script(w); }

WEB_GET(HTMLScriptElement, innerText) { return child_text_js(w); }

WEB_SET(HTMLScriptElement, innerText) { return set_script(w); }

WEB_GET(HTMLScriptElement, textContent) {
    Buf b = {0};
    node_text_content(NODE, &b);
    JSValue v = web_str(w->w, b.n ? buf_str(&b) : S(""));
    buf_free(&b);
    return v;
}

WEB_SET(HTMLScriptElement, textContent) { return set_script(w); }

WEB_OP(HTMLScriptElement, supports) {
    Str t = w->a[0].s;
    return js_bool(str_eq(t, S("classic")) || str_eq(t, S("module")) || str_eq(t, S("importmap")));
}

WEB_GET(HTMLTemplateElement, content) { return web_wrap_node(w->w, ELEM->content); }

WEB_GET(HTMLTitleElement, text) { return child_text_js(w); }

WEB_SET(HTMLTitleElement, text) { return set_text(w); }

WEB_GET(HTMLAnchorElement, text) {
    Buf b = {0};
    node_text_content(NODE, &b);
    JSValue v = web_str(w->w, b.n ? buf_str(&b) : S(""));
    buf_free(&b);
    return v;
}

WEB_SET(HTMLAnchorElement, text) { return set_text(w); }

/**
 * Return the page inside a frame element that is in its window's active document, else NULL.
 * @param e (Element*)
 * @return (Page*)
 */
static Page* frame_page(Element* e) {
    Web* o = web_of_node(&e->n);
    return o && o->page && e->n.in_document && o->doc == e->n.doc ? page_of_frame(e) : NULL;
}

/**
 * Return the document in the frame `this`, or null when there is none or another origin's.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue frame_document(WCall* w) {
    Page* p = frame_page(ELEM);
    Web* in = p ? page_web(p) : NULL;
    return in && in->doc && web_same_origin(w->w, in) ? web_wrap_node(in, &in->doc->n) : JS_NULL;
}

WEB_GET(HTMLIFrameElement, contentWindow) { return web_window_for(w->w, frame_page(ELEM)); }

WEB_GET(HTMLIFrameElement, contentDocument) { return frame_document(w); }

WEB_GET(HTMLIFrameElement, credentialless) { return js_bool(el_has(ELEM, ATOM("credentialless"))); }

WEB_SET(HTMLIFrameElement, credentialless) {
    if (w->a[0].b)
        el_set(ELEM, ATOM("credentialless"), S(""));
    else
        el_remove_attr(ELEM, ATOM("credentialless"));
    return JS_UNDEFINED;
}

WEB_OP(HTMLIFrameElement, getSVGDocument) { return frame_document(w); }

WEB_GET(HTMLFrameElement, contentWindow) { return web_window_for(w->w, frame_page(ELEM)); }

WEB_GET(HTMLFrameElement, contentDocument) { return frame_document(w); }

WEB_GET(HTMLObjectElement, contentWindow) { return web_window_for(w->w, frame_page(ELEM)); }

WEB_GET(HTMLObjectElement, contentDocument) { return frame_document(w); }

WEB_OP(HTMLObjectElement, getSVGDocument) { return frame_document(w); }

void web_reflect_attr_changed(Web* w, Element* e, Atom attr);

/**
 * React to the open attribute of <details> and <dialog> appearing or going.
 * @param w (Web*)
 * @param e (Element*)
 * @param set (bool)
 * @return (void)
 */
static void open_changed(Web* w, Element* e, bool set) {
    if (el_is(&e->n, T_details))
        web_details_changed(w, e, set);
    else if (el_is(&e->n, T_dialog) && !set)
        web_dialog_attr_removed(w, e);
    else if (el_is(&e->n, T_dialog) && e->n.in_document)
        web_dialog_opened(w, e);
}

/**
 * React to a new src: media and tracks load again, a script runs if it had none before.
 * @param w (Web*)
 * @param e (Element*)
 * @param set (bool) it has one now
 * @param had (bool) it had one before
 * @return (void)
 */
static void src_changed(Web* w, Element* e, bool set, bool had) {
    if (set && (el_is(&e->n, T_video) || el_is(&e->n, T_audio)))
        web_media_src_changed(w, e);
    if (el_is(&e->n, T_track))
        web_track_src_changed(w, e);
    if (set && !had && el_is(&e->n, T_script))
        web_script_inserted(w, &e->n);
}

/**
 * Forget the nonce that script has set, so that the property shows the attribute again.
 * @param e (Element*)
 * @return (void)
 */
static void nonce_changed(Element* e) {
    NodeX* x = nodex_get(&e->n);
    for (size_t i = 0; x && i < x->same.n; i++)
        if (x->same.p[i].key == &nonce_key)
            x->same.p[i].v = 0;
}

/**
 * Tell form-associated custom elements that disabled changed on them or on a fieldset around them.
 * @param w (Web*)
 * @param e (Element*)
 * @return (void)
 */
static void disabled_changed(Web* w, Element* e) {
    if (!w->rt->any_ce)
        return;
    if (!el_is(&e->n, T_fieldset)) {
        if (web_ce_is_face(e))
            web_face_update(w, e, false);
        return;
    }
    for (Node* n = e->n.first; n; n = node_next(n, &e->n))
        if (is_el(n) && web_ce_is_face((Element*)n))
            web_face_update(w, (Element*)n, false);
}

/**
 * Run what the HTML standard ties to attribute a of e; a->value.p is NULL when removed.
 * @param w (Web*)
 * @param e (Element*)
 * @param a (const Attr*)
 * @param old (Str)
 * @param had (bool)
 * @return (void)
 */
void web_attr_changed(Web* w, Element* e, const Attr* a, Str old, bool had) {
    web_reflect_attr_changed(w, e, a->local);
    bool set = a->value.p != NULL;
    switch (a->local) {
    case A_width:
    case A_height:
        if (el_is(&e->n, T_canvas))
            web_canvas_resized(w, e);
        break;
    case A_open:
        if (set != had)
            open_changed(w, e, set);
        break;
    case A_name:
        if (set && el_is(&e->n, T_details))
            web_details_named(w, e);
        break;
    case A_popover:
        web_popover_attr_changed(w, e, old);
        break;
    case A_async:
        if (set && el_is(&e->n, T_script) && nodex_get(&e->n))
            nodex(&e->n)->force_async = false;
        break;
    case A_src:
        src_changed(w, e, set, had);
        break;
    case A_href:
        if (set && !had && el_is_svg(&e->n, T_script))
            web_script_inserted(w, &e->n);
        break;
    case A_nonce:
        nonce_changed(e);
        break;
    case A_disabled:
        disabled_changed(w, e);
        break;
    case A_form:
        if (w->rt->any_ce && web_ce_is_face(e))
            web_face_update(w, e, false);
        break;
    }
}
