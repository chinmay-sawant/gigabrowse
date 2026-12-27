#include "forms.h"

/**
 * Return the script data of a node, created at the first use; freed with the node.
 * @param n (Node*)
 * @return (NodeX*)
 */
NodeX* nodex(Node* n) {
    if (!n->events)
        n->events = xcalloc(1, sizeof(NodeX));
    return n->events;
}

/**
 * Return the script data of a document; that of a template content document is its owner's.
 * @param d (Document*)
 * @return (WebDocData*)
 */
WebDocData* web_doc(Document* d) {
    if (d->template_owner)
        d = d->template_owner;
    NodeX* x = nodex(&d->n);
    if (!x->doc)
        x->doc = xcalloc(1, sizeof(WebDocData));
    return x->doc;
}

/**
 * Return the realm that a node belongs to, as the running script sees it: its window, or the
 * isolated world of the script in there. NULL if its document has none.
 * @param n (const Node*)
 * @return (Web*)
 */
Web* web_of_node(const Node* n) {
    Web* w = web_doc(n->doc)->w;
    return w && UNLIKELY(w->rt->world || w->home) ? web_world_in(w) : w;
}

/**
 * Return the interface of an HTML element name.
 * @param tag (Atom)
 * @return (WebIfaceId)
 */
WebIfaceId web_html_iface(Atom tag) {
    static u16 table[T_view + 1];
    static bool ready;
    if (!ready) {
        ready = true;
        for (u32 i = 0; i <= T_view; i++)
            table[i] = WI_HTMLUnknownElement;
        static const u16 plain[] = {
            T_abbr,     T_address,    T_article, T_aside,   T_b,      T_bdi,     T_bdo,
            T_big,      T_center,     T_cite,    T_code,    T_dd,     T_dfn,     T_dt,
            T_em,       T_figcaption, T_figure,  T_footer,  T_header, T_hgroup,  T_i,
            T_kbd,      T_main,       T_mark,    T_nav,     T_nobr,   T_noembed, T_noframes,
            T_noscript, T_plaintext,  T_rb,      T_rp,      T_rt,     T_rtc,     T_ruby,
            T_s,        T_samp,       T_search,  T_section, T_small,  T_strike,  T_strong,
            T_sub,      T_summary,    T_sup,     T_tt,      T_u,      T_var,     T_wbr,
            T_basefont};
        for (size_t i = 0; i < ARRAY_LEN(plain); i++)
            table[plain[i]] = WI_HTMLElement;
        static const u16 own[][2] = {{T_a, WI_HTMLAnchorElement},
                                     {T_area, WI_HTMLAreaElement},
                                     {T_audio, WI_HTMLAudioElement},
                                     {T_base, WI_HTMLBaseElement},
                                     {T_blockquote, WI_HTMLQuoteElement},
                                     {T_body, WI_HTMLBodyElement},
                                     {T_br, WI_HTMLBRElement},
                                     {T_button, WI_HTMLButtonElement},
                                     {T_canvas, WI_HTMLCanvasElement},
                                     {T_caption, WI_HTMLTableCaptionElement},
                                     {T_col, WI_HTMLTableColElement},
                                     {T_colgroup, WI_HTMLTableColElement},
                                     {T_data, WI_HTMLDataElement},
                                     {T_datalist, WI_HTMLDataListElement},
                                     {T_del, WI_HTMLModElement},
                                     {T_details, WI_HTMLDetailsElement},
                                     {T_dialog, WI_HTMLDialogElement},
                                     {T_dir, WI_HTMLDirectoryElement},
                                     {T_div, WI_HTMLDivElement},
                                     {T_dl, WI_HTMLDListElement},
                                     {T_embed, WI_HTMLEmbedElement},
                                     {T_fieldset, WI_HTMLFieldSetElement},
                                     {T_font, WI_HTMLFontElement},
                                     {T_form, WI_HTMLFormElement},
                                     {T_frame, WI_HTMLFrameElement},
                                     {T_frameset, WI_HTMLFrameSetElement},
                                     {T_h1, WI_HTMLHeadingElement},
                                     {T_h2, WI_HTMLHeadingElement},
                                     {T_h3, WI_HTMLHeadingElement},
                                     {T_h4, WI_HTMLHeadingElement},
                                     {T_h5, WI_HTMLHeadingElement},
                                     {T_h6, WI_HTMLHeadingElement},
                                     {T_head, WI_HTMLHeadElement},
                                     {T_hr, WI_HTMLHRElement},
                                     {T_html, WI_HTMLHtmlElement},
                                     {T_iframe, WI_HTMLIFrameElement},
                                     {T_img, WI_HTMLImageElement},
                                     {T_input, WI_HTMLInputElement},
                                     {T_ins, WI_HTMLModElement},
                                     {T_label, WI_HTMLLabelElement},
                                     {T_legend, WI_HTMLLegendElement},
                                     {T_li, WI_HTMLLIElement},
                                     {T_link, WI_HTMLLinkElement},
                                     {T_listing, WI_HTMLPreElement},
                                     {T_map, WI_HTMLMapElement},
                                     {T_marquee, WI_HTMLMarqueeElement},
                                     {T_menu, WI_HTMLMenuElement},
                                     {T_meta, WI_HTMLMetaElement},
                                     {T_meter, WI_HTMLMeterElement},
                                     {T_object, WI_HTMLObjectElement},
                                     {T_ol, WI_HTMLOListElement},
                                     {T_optgroup, WI_HTMLOptGroupElement},
                                     {T_option, WI_HTMLOptionElement},
                                     {T_output, WI_HTMLOutputElement},
                                     {T_p, WI_HTMLParagraphElement},
                                     {T_param, WI_HTMLParamElement},
                                     {T_picture, WI_HTMLPictureElement},
                                     {T_pre, WI_HTMLPreElement},
                                     {T_progress, WI_HTMLProgressElement},
                                     {T_q, WI_HTMLQuoteElement},
                                     {T_script, WI_HTMLScriptElement},
                                     {T_select, WI_HTMLSelectElement},
                                     {T_selectedcontent, WI_HTMLSelectedContentElement},
                                     {T_slot, WI_HTMLSlotElement},
                                     {T_source, WI_HTMLSourceElement},
                                     {T_span, WI_HTMLSpanElement},
                                     {T_style, WI_HTMLStyleElement},
                                     {T_table, WI_HTMLTableElement},
                                     {T_tbody, WI_HTMLTableSectionElement},
                                     {T_td, WI_HTMLTableCellElement},
                                     {T_template, WI_HTMLTemplateElement},
                                     {T_textarea, WI_HTMLTextAreaElement},
                                     {T_tfoot, WI_HTMLTableSectionElement},
                                     {T_th, WI_HTMLTableCellElement},
                                     {T_thead, WI_HTMLTableSectionElement},
                                     {T_time, WI_HTMLTimeElement},
                                     {T_title, WI_HTMLTitleElement},
                                     {T_tr, WI_HTMLTableRowElement},
                                     {T_track, WI_HTMLTrackElement},
                                     {T_ul, WI_HTMLUListElement},
                                     {T_video, WI_HTMLVideoElement},
                                     {T_xmp, WI_HTMLPreElement}};
        for (size_t i = 0; i < ARRAY_LEN(own); i++)
            table[own[i][0]] = own[i][1];
    }
    if (tag <= T_view)
        return table[tag];
    static Atom acronym;
    if (!acronym)
        acronym = ATOM("acronym");
    return tag == acronym ? WI_HTMLElement : WI_HTMLUnknownElement;
}

/**
 * "SVG" + tag + "Element", ignoring case, for the interfaces that exist; everything else is
 * SVGElement.
 * @param tag (Atom)
 * @return (WebIfaceId)
 */
static WebIfaceId svg_iface(Atom tag) {
    static u16 known[256];
    if (tag < 256 && known[tag])
        return known[tag] - 1;
    Str s                            = atom_str(tag);
    WebIfaceId id                    = WI_SVGElement;
    static const char* const camel[] = {"animateMotion",
                                        "animateTransform",
                                        "clipPath",
                                        "feBlend",
                                        "feColorMatrix",
                                        "feComponentTransfer",
                                        "feComposite",
                                        "feConvolveMatrix",
                                        "feDiffuseLighting",
                                        "feDisplacementMap",
                                        "feDistantLight",
                                        "feDropShadow",
                                        "feFlood",
                                        "feFuncA",
                                        "feFuncB",
                                        "feFuncG",
                                        "feFuncR",
                                        "feGaussianBlur",
                                        "feImage",
                                        "feMerge",
                                        "feMergeNode",
                                        "feMorphology",
                                        "feOffset",
                                        "fePointLight",
                                        "feSpecularLighting",
                                        "feSpotLight",
                                        "feTile",
                                        "feTurbulence",
                                        "foreignObject",
                                        "linearGradient",
                                        "radialGradient",
                                        "textPath"};
    bool ok                          = true;
    for (size_t i = 0; i < ARRAY_LEN(camel); i++)
        if (str_ieq(str_c(camel[i]), s))
            ok = str_eq(str_c(camel[i]), s);
    for (size_t i = 0; i < s.n && ok; i++)
        if (s.p[i] >= 'A' && s.p[i] <= 'Z') {
            ok = false;
            for (size_t k = 0; k < ARRAY_LEN(camel); k++)
                ok |= str_eq(str_c(camel[k]), s);
        }
    if (ok)
        for (int i = WI_SVGElement; i <= web_ifaces[WI_SVGElement].last; i++) {
            Str n = str_c(web_ifaces[i].name);
            if (n.n == s.n + 10 && str_ieq(str_sub(n, 3, n.n - 7), s))
                id = (WebIfaceId)i;
        }
    if (tag < 256)
        known[tag] = id + 1;
    return id;
}

/**
 * Return the interface of the wrapper of a node.
 * @param n (const Node*)
 * @return (WebIfaceId)
 */
WebIfaceId web_node_iface(const Node* n) {
    switch (n->type) {
    case NODE_ELEMENT: {
        const Element* e = (const Element*)n;
        if (e->ns == NS_HTML) {
            if (e->tag > T_view && nodex_get(n) && nodex_get(n)->failed)
                return WI_HTMLUnknownElement;
            if (e->tag > T_view && web_valid_custom_name(atom_str(e->tag)))
                return WI_HTMLElement;
            return web_html_iface(e->tag);
        }
        return e->ns == NS_SVG      ? svg_iface(e->tag)
               : e->ns == NS_MATHML ? WI_MathMLElement
                                    : WI_Element;
    }
    case NODE_ATTR:
        return WI_Attr;
    case NODE_TEXT:
        return WI_Text;
    case NODE_CDATA:
        return WI_CDATASection;
    case NODE_PI:
        return WI_ProcessingInstruction;
    case NODE_COMMENT:
        return WI_Comment;
    case NODE_DOCTYPE:
        return WI_DocumentType;
    case NODE_FRAGMENT:
        return n->is_shadow_root ? WI_ShadowRoot : WI_DocumentFragment;
    case NODE_DOCUMENT: {
        const Document* d = (const Document*)n;
        return web_doc((Document*)(uintptr_t)d)->is_xml_document ? WI_XMLDocument : WI_Document;
    }
    }
    return WI_Node;
}

/**
 * Make obj the wrapper of n and pin the node.
 * @param n (Node*)
 * @param obj (JSValue)
 * @return (void)
 */
void web_node_wrapped(Node* n, JSValue obj) {
    Web* w = web_of_node(n);
    if (w && w->home) {
        web_world_wrapped(w, n, obj);
        return;
    }
    n->wrapper = (void*)(uintptr_t)obj;
    n->pins++;
}

/**
 * Return the wrapper of a node, created on demand in the node's realm; null for NULL.
 * @param w (Web*)
 * @param n (Node*)
 * @return (JSValue)
 */
JSValue web_wrap_node(Web* w, Node* n) {
    if (!n)
        return JS_NULL;
    if (n->type == NODE_ATTR)
        return ((AttrNode*)n)->self;
    if (UNLIKELY(w->rt->world)) {
        JSValue v = web_world_wrapper(web_of_node(n), n);
        if (v)
            return v;
    } else if (n->wrapper) {
        JSValue v = (JSValue)(uintptr_t)n->wrapper;
        if (LIKELY(js_is_live(w->rt->rt, v)))
            return v;
        js_set_opaque(v, NULL);
        n->wrapper = NULL;
        n->pins--;
    }
    if (n->type == NODE_DOCUMENT && ((Document*)n)->template_owner && !nodex(n)->doc) {
        NodeX* x  = nodex(n);
        x->doc    = xcalloc(1, sizeof(WebDocData));
        x->doc->w = web_home_of(n);
    }
    Web* realm = web_of_node(n);
    if (!realm)
        realm = w;
    JSValue v = web_node_object(realm, web_node_iface(n), n, JS_UNDEFINED);
    web_node_wrapped(n, v);
    if (is_el(n))
        web_note_handlers(realm, (Element*)n);
    return v;
}

/**
 * Return the node of a wrapper, NULL if v is none.
 * @param v (JSValue)
 * @return (Node*)
 */
Node* web_unwrap_node(JSValue v) { return web_unwrap(v, WI_Node); }

/**
 * Enter an Attr node into the list of its runtime.
 * @param rt (WebRT*)
 * @param x (AttrNode*)
 * @return (void)
 */
static void attr_link(WebRT* rt, AttrNode* x) {
    x->next = rt->attrs;
    if (x->next)
        x->next->prev = x;
    rt->attrs = x;
}

/**
 * Free the Attr node of a dead wrapper and unlink it.
 * @param rt (WebRT*)
 * @param x (AttrNode*)
 * @return (void)
 */
static void attr_node_free(WebRT* rt, AttrNode* x) {
    if (x->owner) {
        Attr* a = el_attr_ns(x->owner, x->ns_uri, x->local);
        if (a && a->wrapper == x)
            a->wrapper = x->others;
        for (AttrNode* o = a ? a->wrapper : NULL; o; o = o->others)
            if (o->others == x)
                o->others = x->others;
    }
    if (x->prev)
        x->prev->next = x->next;
    else
        rt->attrs = x->next;
    if (x->next)
        x->next->prev = x->prev;
    vec_free(&x->same);
    web_listeners_free(&x->ls);
    free((char*)x->value.p);
    free(x);
}

/**
 * Create an Attr that belongs to no element, with a copy of value.
 * @param w (Web*)
 * @param d (Document*)
 * @param qname (Atom)
 * @param local (Atom)
 * @param prefix (Atom)
 * @param ns (Atom)
 * @param value (Str)
 * @return (JSValue)
 */
JSValue web_attr_new(Web* w, Document* d, Atom qname, Atom local, Atom prefix, Atom ns, Str value) {
    AttrNode* x = xcalloc(1, sizeof *x);
    x->n.type   = NODE_ATTR;
    x->n.doc    = d;
    x->name     = qname;
    x->local    = local;
    x->prefix   = prefix;
    x->ns_uri   = ns;
    x->value    = (Str){str_dupz(value), value.n};
    x->world    = w->rt->world;
    attr_link(w->rt, x);
    return x->self = web_node_object(web_of_node(&d->n), WI_Attr, x, JS_UNDEFINED);
}

/**
 * Return the Attr of an attribute of e, always the same one; null for NULL.
 * @param w (Web*)
 * @param e (Element*)
 * @param a (Attr*)
 * @return (JSValue)
 */
JSValue web_wrap_attr(Web* w, Element* e, Attr* a) {
    if (!a)
        return JS_NULL;
    AttrNode* x = a->wrapper ? web_world_attr(w->rt, a->wrapper) : NULL;
    if (x)
        return x->self;
    x           = xcalloc(1, sizeof *x);
    x->world    = w->rt->world;
    x->n.type   = NODE_ATTR;
    x->n.doc    = e->n.doc;
    x->owner    = e;
    x->name     = a->name;
    x->local    = a->local;
    x->prefix   = a->prefix;
    x->ns_uri   = a->ns_uri;
    x->owner_js = web_wrap_node(w, &e->n);
    attr_link(web_of_node(&e->n)->rt, x);
    x->self                      = web_node_object(web_of_node(&e->n), WI_Attr, x, JS_UNDEFINED);
    a                            = el_attr_ns(e, x->ns_uri, x->local);
    x->others                    = a->wrapper;
    a->wrapper                   = x;
    nodex(&e->n)->has_attr_nodes = true;
    return x->self;
}

/**
 * Separate an Attr, and those of other worlds, from its element; it keeps a copy of the value.
 * @param x (AttrNode*)
 * @param value (Str)
 * @return (void)
 */
static void attr_node_detach(AttrNode* x, Str value) {
    x->owner    = NULL;
    x->owner_js = 0;
    x->value    = (Str){str_dupz(value), value.n};
    if (x->others)
        attr_node_detach(x->others, value);
    x->others = NULL;
}

/**
 * Mark the owner element, listeners and document of an Attr.
 * @param t (JSTracer*)
 * @param x (AttrNode*)
 * @return (void)
 */
static void attr_trace(JSTracer* t, AttrNode* x) {
    js_trace(t, x->owner_js);
    web_same_trace(t, &x->same);
    web_listeners_trace(t, &x->ls);
    Web* w = web_home_of(&x->n);
    if (w)
        web_trace_node(t, &x->n.doc->n);
}

void web_mo_trace(JSTracer* t, NodeX* x);
void web_ce_trace(JSTracer* t, NodeX* x);

/**
 * Mark the wrapper of one node and all that its script data holds.
 * @param t (JSTracer*)
 * @param n (Node*)
 * @return (void)
 */
static void trace_one(JSTracer* t, Node* n) {
    if (n->wrapper)
        js_trace(t, (JSValue)(uintptr_t)n->wrapper);
    NodeX* x = n->events;
    if (!x)
        return;
    web_listeners_trace(t, &x->ls);
    web_same_trace(t, &x->same);
    if (x->worlds)
        web_world_trace(t, x);
    if (x->registry)
        js_trace(t, x->registry);
    if (x->regs.n)
        web_mo_trace(t, x);
    if (x->ce_queue.n)
        web_ce_trace(t, x);
    if (x->has_attr_nodes) {
        Element* e = (Element*)n;
        for (size_t i = 0; i < e->attrs.n; i++)
            for (AttrNode* a = e->attrs.p[i].wrapper; a; a = a->others)
                js_trace(t, a->self);
    }
}

/**
 * Mark the whole tree that n is in, shadow trees included, once a collection.
 * @param t (JSTracer*)
 * @param n (Node*)
 * @return (void)
 */
void web_trace_node(JSTracer* t, Node* n) {
    Web* w = web_home_of(n);
    if (!w)
        return;
    u64 epoch = js_gc_epoch(w->rt->rt);
    Node* r   = n;
    for (;;) {
        while (r->parent)
            r = r->parent;
        Element* h = node_host(r);
        if (!h)
            break;
        r = &h->n;
    }
    if (r->type == NODE_DOCUMENT && ((Document*)r)->template_owner)
        r = &((Document*)r)->template_owner->n;
    bool single = r == n && !n->first && n->type != NODE_DOCUMENT &&
                  !(n->type == NODE_ELEMENT && (((Element*)n)->shadow || ((Element*)n)->content));
    if (!single) {
        NodeX* x = nodex(r);
        if (x->epoch == epoch)
            return;
        x->epoch = epoch;
    }
    for (Node* c = r; c; c = single ? NULL : node_walk(c, r, true))
        trace_one(t, c);
    if (r->type == NODE_DOCUMENT) {
        WebDocData* d = web_doc((Document*)r);
        if (d->location)
            js_trace(t, d->location);
        js_trace(t, js_global(w->cx));
    } else {
        Document* d = r->doc->template_owner ? r->doc->template_owner : r->doc;
        web_trace_node(t, &d->n);
    }
}

/**
 * Trace hook of node wrappers.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
void web_node_trace(JSTracer* t, void* p) {
    Node* n = p;
    if (n->type == NODE_ATTR)
        attr_trace(t, (AttrNode*)n);
    else
        web_trace_node(t, n);
}

/**
 * Detached trees that C code holds on to: their listeners may still fire (an image that is loading,
 * say).
 * @param t (JSTracer*)
 * @param d (Document*)
 * @return (void)
 */
void web_trace_pinned(JSTracer* t, Document* d) {
    for (Node* r = doc_next_detached(d, NULL); r; r = doc_next_detached(d, r))
        for (Node* n = r; n; n = node_walk(n, r, true)) {
            const u32 ours = n->wrapper ? 1 : 0;
            if (n->pins > ours && n->pins > ours + web_world_pins(n->events)) {
                web_trace_node(t, r);
                break;
            }
        }
    if (d->template_doc)
        web_trace_pinned(t, d->template_doc);
}

/**
 * Finalizer of node wrappers: unpin the node, or free an Attr.
 * @param rt (JSRuntime*)
 * @param self (JSValue) the wrapper
 * @param p (void*)
 * @return (void)
 */
void web_node_finalize(JSRuntime* rt, JSValue self, void* p) {
    Node* n = p;
    if (n->type == NODE_ATTR) {
        attr_node_free(web_rt(rt), p);
        return;
    }
    if (n->wrapper == (void*)(uintptr_t)self)
        n->wrapper = NULL;
    else if (!web_world_unwrapped(n->events, self))
        return;
    n->pins--;
}

void web_ranges_node_gone(WebRT* rt, Node* n);
void web_iters_node_gone(WebRT* rt, Node* n);
void web_mo_node_gone(NodeX* x, Node* n);
void web_ce_node_gone(NodeX* x, Node* n);
void web_av_gone(WebRT* rt, Element* e);

/**
 * Free the script data of a node that is about to be freed.
 * @param n (Node*)
 * @return (void)
 */
void web_node_release(Node* n) {
    WebRT* rt = web_rt_any();
    if (rt && n->events && (el_is(n, T_video) || el_is(n, T_audio)))
        web_av_gone(rt, (Element*)n);
    if (n->wrapper) {
        js_set_opaque((JSValue)(uintptr_t)n->wrapper, NULL);
        n->wrapper = NULL;
        n->pins--;
    }
    if (rt && rt->ranges.n)
        web_ranges_node_gone(rt, n);
    if (rt && rt->iters.n)
        web_iters_node_gone(rt, n);
    if (n->type == NODE_ELEMENT) {
        Element* e = (Element*)n;
        for (size_t i = 0; i < e->attrs.n; i++)
            if (e->attrs.p[i].wrapper) {
                attr_node_detach(e->attrs.p[i].wrapper, e->attrs.p[i].value);
                e->attrs.p[i].wrapper = NULL;
            }
    }
    NodeX* x = n->events;
    if (!x)
        return;
    web_world_node_gone(n, x);
    n->events = NULL;
    web_mo_node_gone(x, n);
    web_ce_node_gone(x, n);
    web_listeners_free(&x->ls);
    vec_free(&x->same);
    vec_free(&x->regs);
    if (x->doc) {
        web_names_free(x->doc);
        free((char*)x->doc->fallback_base.p);
        free((char*)x->doc->domain.p);
        if (x->doc->parser)
            html_parser_free(x->doc->parser);
        free(x->doc);
    }
    free(x);
}

void web_ranges_removed(WebRT* rt, Node* n, Node* parent, Node* prev);
void web_ranges_inserted(WebRT* rt, Node* n);
void web_ranges_text(WebRT* rt, Text* t, u32 off, u32 removed, u32 added);
void web_ranges_moved(WebRT* rt, Text* from, u32 from_off, Text* to, u32 to_off);
void web_iters_removing(WebRT* rt, Node* n, Node* parent, Node* prev, Node* next);
void web_mo_attr(Web* w, Element* e, const Attr* a, Str old, bool had);
void web_mo_text(Web* w, Text* t, Str old);
void web_handler_attr(Web* w, Element* e, const Attr* a);
void web_slot_signal(Web* w, Element* slot);
void web_registry_adopt(Web* w, Node* root);

/**
 * Return true if the name attribute makes e a named property of the document.
 * @param e (const Element*)
 * @return (bool)
 */
bool web_names_relevant(const Element* e) {
    return e->ns == NS_HTML && (e->tag == T_img || e->tag == T_form || e->tag == T_embed ||
                                e->tag == T_object || e->tag == T_iframe);
}

/**
 * What a subtree that comes or goes means for named access and the base URL.
 * @param d (Document*)
 * @param root (Node*)
 * @return (void)
 */
static void note_subtree(Document* d, Node* root) {
    WebDocData* x = web_doc(d);
    bool base     = false;
    for (Node* n = root; n; n = node_next(n, root))
        if (is_el(n)) {
            Element* e = (Element*)n;
            if (!x->names_dirty && web_names_relevant(e) && (e->id || el_has(e, A_name)))
                x->names_dirty = true;
            base |= el_is(n, T_base);
        }
    if (base)
        web_update_base(d);
}

/**
 * DOM observer: run the insertion steps that concern script.
 * @param n (Node*)
 * @return (void)
 */
static void inserted_steps(Node* n) {
    web_doc(n->doc)->tree_version++;
    Web* w = web_home_of(n);
    if (!w)
        return;
    if (w->rt->mo_suppress == 0 && web_mo_wanted(w->rt))
        web_mo_child_list(w, n->parent, &n, 1, NULL, 0, n->prev, n->next);
    if (w->rt->ranges.n)
        web_ranges_inserted(w->rt, n);
    if (!w->rt->moving)
        for (Node* c = n; c; c = node_next(c, n)) {
            if (el_is(c, T_source) || el_is(c, T_video) || el_is(c, T_audio))
                web_media_inserted(w, c);
            else if (el_is(c, T_track))
                web_track_inserted(w, (Element*)c);
        }
    if (!n->in_document)
        return;
    note_subtree(n->doc, n);
    for (Node* c = n; c; c = node_walk(c, n, true))
        if (is_el(c) && ((Element*)c)->attrs.n)
            web_note_handlers(w, (Element*)c);
    web_ce_inserted(w, n);
    if (!w->rt->moving)
        web_script_inserted(w, n);
    for (Node* c = n; c; c = node_walk(c, n, true))
        if (el_is(c, T_details) && el_has((Element*)c, A_open))
            web_details_inserted(w, (Element*)c);
        else if (el_is(c, T_dialog) && el_has((Element*)c, A_open))
            web_dialog_opened(w, (Element*)c);
}

/**
 * DOM observer: inserted_steps for the page, also when a script of another world made the change.
 * @param ud (void*)
 * @param n (Node*)
 * @return (void)
 */
static void on_inserted(void* ud, Node* n) {
    Web* w   = web_home_of(n);
    Web* was = w ? web_world_set(w->rt, NULL) : NULL;
    inserted_steps(n);
    if (w)
        w->rt->world = was;
}

/**
 * DOM observer: run the removing steps that concern script.
 * @param n (Node*)
 * @param parent (Node*)
 * @param prev (Node*)
 * @param next (Node*)
 * @return (void)
 */
static void removed_steps(Node* n, Node* parent, Node* prev, Node* next) {
    web_doc(parent->doc)->tree_version++;
    Web* w = web_home_of(parent);
    if (!w)
        return;
    if (el_is(n, T_track))
        web_track_removed(w, (Element*)n, parent);
    if (w->rt->ranges.n)
        web_ranges_removed(w->rt, n, parent, prev);
    if (w->rt->iters.n)
        web_iters_removing(w->rt, n, parent, prev, next);
    if (w->rt->mo_suppress == 0 && web_mo_wanted(w->rt))
        web_mo_child_list(w, parent, NULL, 0, &n, 1, prev, next);
    web_mo_transient(w, n, parent);
    web_forms_removed(n, parent);
    if (!parent->in_document)
        return;
    note_subtree(parent->doc, n);
    web_ce_removed(w, n, parent);
    if (web_av_any(w))
        web_av_removed(w, n);
    if (w->layers && !w->rt->moving)
        for (Node* c = n; c; c = node_walk(c, n, true))
            if (is_el(c))
                web_overlay_removed(w, (Element*)c);
    if (w->fullscreen && !w->rt->moving)
        for (Node* c = n; c; c = node_walk(c, n, true))
            if (is_el(c))
                web_fullscreen_removed(w, (Element*)c);
}

/**
 * DOM observer: removed_steps for the page, also when a script of another world made the change.
 * @param ud (void*)
 * @param n (Node*)
 * @param parent (Node*)
 * @param prev (Node*)
 * @param next (Node*)
 * @return (void)
 */
static void on_removed(void* ud, Node* n, Node* parent, Node* prev, Node* next) {
    Web* w   = web_home_of(parent);
    Web* was = w ? web_world_set(w->rt, NULL) : NULL;
    removed_steps(n, parent, prev, next);
    if (w)
        w->rt->world = was;
}

/**
 * DOM observer: run the attribute change steps; a value with a NULL pointer means removed.
 * @param e (Element*)
 * @param a (const Attr*)
 * @param old (Str)
 * @param had (bool)
 * @return (void)
 */
static void attr_steps(Element* e, const Attr* a, Str old, bool had) {
    Web* w = web_home_of(&e->n);
    if (a->wrapper && !a->value.p)
        attr_node_detach(a->wrapper, old);
    if (w && w->rt->attr_to_link && w->rt->attr_to_link->owner == e && a->value.p) {
        el_attr_ns(e, a->ns_uri, a->local)->wrapper = w->rt->attr_to_link;
        w->rt->attr_to_link                         = NULL;
    }
    if (!w)
        return;
    if (web_mo_wanted(w->rt))
        web_mo_attr(w, e, a, old, had);
    web_ce_attr(w, e, a, old, had);
    if (e->n.in_document && (a->local == A_name || a->local == A_id) && web_names_relevant(e))
        web_doc(e->n.doc)->names_dirty = true;
    if (e->n.in_document && a->local == A_href && el_is(&e->n, T_base))
        web_update_base(e->n.doc);
    if (!a->ns_uri) {
        Str name = atom_str(a->local);
        if (name.n > 2 && name.p[0] == 'o' && name.p[1] == 'n')
            web_handler_attr(w, e, a);
        web_attr_changed(w, e, a, old, had);
    }
}

/**
 * DOM observer: attr_steps for the page, also when a script of another world made the change.
 * @param ud (void*)
 * @param e (Element*)
 * @param a (const Attr*)
 * @param old (Str)
 * @param had (bool)
 * @return (void)
 */
static void on_attr(void* ud, Element* e, const Attr* a, Str old, bool had) {
    Web* w   = web_home_of(&e->n);
    Web* was = w ? web_world_set(w->rt, NULL) : NULL;
    attr_steps(e, a, old, had);
    if (w)
        w->rt->world = was;
}

/**
 * DOM observer: run the steps of "replace data" that concern script.
 * @param ud (void*)
 * @param t (Text*)
 * @param off (u32)
 * @param removed (u32)
 * @param added (u32)
 * @param old (Str)
 * @return (void)
 */
static void on_text(void* ud, Text* t, u32 off, u32 removed, u32 added, Str old) {
    Web* w = web_home_of(&t->n);
    if (!w)
        return;
    if (web_mo_wanted(w->rt))
        web_mo_text(w, t, old);
    if (w->rt->ranges.n)
        web_ranges_text(w->rt, t, off, removed, added);
    if (t->n.parent && el_is(t->n.parent, T_script) && t->n.parent->in_document)
        web_script_inserted(w, t->n.parent);
}

/**
 * DOM observer: keep ranges in place when text moves to another node.
 * @param ud (void*)
 * @param from (Text*)
 * @param from_off (u32)
 * @param to (Text*)
 * @param to_off (u32)
 * @return (void)
 */
static void on_moved(void* ud, Text* from, u32 from_off, Text* to, u32 to_off) {
    Web* w = web_home_of(&from->n);
    if (w && w->rt->ranges.n)
        web_ranges_moved(w->rt, from, from_off, to, to_off);
}

/**
 * DOM observer: signal a slot change.
 * @param ud (void*)
 * @param slot (Element*)
 * @return (void)
 */
static void on_slot(void* ud, Element* slot) {
    Web* w = web_home_of(&slot->n);
    if (w)
        web_slot_signal(w, slot);
}

/**
 * DOM observer: free the script data of the node.
 * @param ud (void*)
 * @param n (Node*)
 * @return (void)
 */
static void on_freed(void* ud, Node* n) { web_node_release(n); }

static const DomObserver observer = {.inserted     = on_inserted,
                                     .removed      = on_removed,
                                     .attr_changed = on_attr,
                                     .text_changed = on_text,
                                     .node_freed   = on_freed,
                                     .slot_changed = on_slot,
                                     .text_moved   = on_moved};

/**
 * Return the key under which the observer of this module is registered.
 * @return (void*)
 */
void* web_observer_id(void) { return (void*)(uintptr_t)&observer; }

/**
 * Attach a document to the realm w and watch its changes.
 * @param w (Web*)
 * @param d (Document*)
 * @return (void)
 */
void web_observe_document(Web* w, Document* d) {
    WebDocData* x = web_doc(d);
    x->w          = w;
    controls_observe(d);
    DomObserver me = observer;
    me.ud          = web_observer_id();
    doc_unobserve(d, me.ud);
    doc_observe(d, me);
}

/**
 * Create a document without a window; it is freed when nothing refers to it.
 * @param w (Web*)
 * @param html (bool)
 * @return (Document*)
 */
Document* web_doc_new(Web* w, bool html) {
    Document* d = doc_new(html);
    web_adopt_document(w, d);
    return d;
}

/**
 * Give a document without a window to the realm w, which frees it when it is unused.
 * @param w (Web*)
 * @param d (Document*)
 * @return (void)
 */
void web_adopt_document(Web* w, Document* d) {
    web_observe_document(w, d);
    WebDocData* x = web_doc(d);
    x->owned      = true;
    x->ready      = S("complete");
    vec_push(&w->rt->docs, d);
}

/**
 * The document and all its nodes go away: wrappers that script still holds become inert.
 * @param rt (WebRT*)
 * @param d (Document*)
 * @param free_it (bool)
 * @return (void)
 */
void web_drop_document(WebRT* rt, Document* d, bool free_it) {
    web_doc(d)->w = NULL;
    for (AttrNode *x = rt->attrs, *next; x; x = next) {
        next = x->next;
        if (x->n.doc == d || (d->template_doc && x->n.doc == d->template_doc)) {
            js_set_opaque(x->self, NULL);
            attr_node_free(rt, x);
        }
    }
    if (d->template_doc)
        web_node_release(&d->template_doc->n);
    web_node_release(&d->n);
    if (free_it)
        doc_free(d);
}

/**
 * Return true if a wrapper or C code still refers to a node of the document.
 * @param d (Document*)
 * @return (bool)
 */
static bool any_pin(Document* d) {
    if (d->n.pins)
        return true;
    for (Node* n = &d->n; n; n = node_walk(n, &d->n, true))
        if (n->pins)
            return true;
    return doc_next_detached(d, NULL) != NULL ||
           (d->template_doc && doc_next_detached(d->template_doc, NULL) != NULL);
}

/**
 * Free detached trees and documents that no script can reach, after a collection.
 * @param w (Web*)
 * @return (void)
 */
void web_collect(Web* w) {
    WebRT* rt = w->rt;
    u64 epoch = js_gc_epoch(rt->rt);

    f64 now = now_ms();
    if (epoch == rt->collected_epoch && !(rt->collect_again && now > rt->collect_again))
        return;
    rt->collect_again   = epoch == rt->collected_epoch ? 0 : now + 1000;
    rt->collected_epoch = epoch;
    for (size_t i = 0; i < rt->webs.n; i++)
        if (rt->webs.p[i]->doc)
            dom_collect_detached(rt->webs.p[i]->doc);
    for (size_t i = rt->docs.n; i-- > 0;) {
        Document* d = rt->docs.p[i];
        dom_collect_detached(d);
        if (any_pin(d))
            continue;
        vec_remove(&rt->docs, i);
        web_drop_document(rt, d, true);
    }
}
