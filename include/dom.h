#ifndef DOM_H
#define DOM_H
#include "base.h"

typedef enum {
    NODE_ELEMENT  = 1,
    NODE_ATTR     = 2,
    NODE_TEXT     = 3,
    NODE_CDATA    = 4,
    NODE_PI       = 7,
    NODE_COMMENT  = 8,
    NODE_DOCUMENT = 9,
    NODE_DOCTYPE  = 10,
    NODE_FRAGMENT = 11
} NodeType;

typedef enum {
    NS_NONE,
    NS_HTML,
    NS_SVG,
    NS_MATHML,
    NS_XLINK,
    NS_XML,
    NS_XMLNS,
    NS_OTHER
} Namespace;

Str ns_uri(Namespace ns);
typedef struct Node Node;
typedef struct Element Element;
typedef struct Document Document;

struct Node {
    u8 type;
    u8 dirty_style : 1, dirty_child_style : 1, dirty_layout : 1, dirty_child_layout : 1,
        dirty_tree : 1, dirty_child_tree : 1;
    u8 in_document : 1;
    u8 in_shadow : 1;
    u8 is_shadow_root : 1, already_started : 1, parser_inserted : 1, defined : 1;
    u8 has_tested : 1;
    u8 emigrated : 1;
    u8 restyled : 1, child_restyled : 1;
    u8 from_source : 1;
    u32 pins;
    Document* doc;
    Node *parent, *first, *last, *prev, *next;
    void* wrapper;
    void* events;
    void* box;
};

typedef struct Attr {
    Atom name;
    Atom local, prefix;
    Atom ns_uri;
    u8 ns;
    Str value;
    void* wrapper;
} Attr;

struct Element {
    Node n;
    Atom tag;
    Atom prefix, ns_other;
    u8 ns;
    u8 transition;
    VEC(Attr) attrs;
    Atom id;
    Atom* classes;
    int nclasses;
    Node* shadow;
    Node* content;
    void* style;
    void* pseudo_style[4];
    void* inline_style;
    void* data;
    void (*data_free)(void*);
    u32 state;
    Atom slot_name;
    u32 top_order;
};

enum {
    EL_HOVER         = 1,
    EL_ACTIVE        = 2,
    EL_FOCUS         = 4,
    EL_FOCUS_VISIBLE = 8,
    EL_FOCUS_WITHIN  = 16,
    EL_CHECKED       = 32,
    EL_INDETERMINATE = 64,
    EL_VISITED       = 128,
    EL_TARGET        = 256,
    EL_FULLSCREEN    = 512,
    EL_OPEN          = 1024,
    EL_MODAL         = 2048,
    EL_POPOVER_OPEN  = 4096,
    EL_USER_INVALID  = 8192,
    EL_PLACEHOLDER   = 16384,
    EL_AUTOFILL      = 32768,
    EL_STYLE_SET     = 65536,
    EL_CAPTURED      = 131072,
    EL_OVERLAY       = 262144,
    EL_LEAVING       = 524288,
    EL_TOP_LAYER     = EL_FULLSCREEN | EL_MODAL | EL_POPOVER_OPEN,
    EL_ON_TOP        = EL_TOP_LAYER | EL_LEAVING
};

enum {
    TRANSITION_NOT,
    TRANSITION_ROOT,
    TRANSITION_GROUP,
    TRANSITION_PAIR,
    TRANSITION_OLD,
    TRANSITION_NEW
};

typedef struct Text {
    Node n;
    Buf data;
} Text;

typedef struct ProcInst {
    Text t;
    Str target;
} ProcInst;

typedef struct Doctype {
    Node n;
    Str name, public_id, system_id;
} Doctype;

typedef struct ShadowRoot {
    Node n;
    Element* host;
    bool closed, delegates_focus, manual_slots, clonable, serializable;
    void* sheets;
    bool declarative;
} ShadowRoot;

typedef enum { QUIRKS_NO, QUIRKS_LIMITED, QUIRKS_YES } Quirks;

typedef struct DomObserver {
    void* ud;
    void (*inserted)(void* ud, Node* n);
    void (*removed)(void* ud, Node* n, Node* old_parent, Node* old_prev, Node* old_next);
    void (*attr_changed)(void* ud, Element* e, const Attr* a, Str old_value, bool had_old);
    void (*text_changed)(void* ud, Text* t, u32 offset, u32 removed_units, u32 added_units,
                         Str old_data);
    void (*state_changed)(void* ud, Element* e, u32 old_state);
    void (*node_freed)(void* ud, Node* n);
    void (*slot_changed)(void* ud, Element* slot);
    void (*text_moved)(void* ud, Text* from, u32 from_off, Text* to, u32 to_off);
    void (*moved_out)(void* ud, Node* n);
} DomObserver;

struct Document {
    Node n;
    bool is_html, is_xhtml;
    Quirks quirks;
    Str url, base_url, encoding, content_type;
    Map ids;
    VEC(DomObserver) observers;
    u64 version;
    void* view;
    void* sheets;
    Node* all;
    Document *template_doc, *template_owner;
    bool scripting;
    bool mode_locked;
    bool no_declarative_shadow;
    Element* transition;
    bool in_transition;
    bool moving;
    Atom* transition_types;
    int ntransition_types;
    u64 picture_owner;
};

/**
 * Tell whether n is an element; NULL is not.
 * @param n (const Node*)
 * @return (bool)
 */
static inline bool is_el(const Node* n) { return n && n->type == NODE_ELEMENT; }

/**
 * Tell whether n is a text or CDATA node; NULL is not.
 * @param n (const Node*)
 * @return (bool)
 */
static inline bool is_text(const Node* n) {
    return n && (n->type == NODE_TEXT || n->type == NODE_CDATA);
}

/**
 * Return n as an element, or NULL when it is NULL or another node type.
 * @param n (Node*)
 * @return (Element*)
 */
static inline Element* as_el(Node* n) { return is_el(n) ? (Element*)n : NULL; }

/**
 * Cast character data (text, CDATA, comment, PI) to Text without checking the type.
 * @param n (Node*)
 * @return (Text*)
 */
static inline Text* as_text(Node* n) { return (Text*)n; }

Document* doc_new(bool is_html);
void doc_free(Document* d);
void doc_observe(Document* d, DomObserver o);
void doc_unobserve(Document* d, void* ud);
size_t dom_collect_detached(Document* d);
Element* doc_element(Document* d);
void doc_set_transition(Document* d, Element* e);
Element* doc_head(Document* d);
Element* doc_body(Document* d);
Element* doc_by_id(Document* d, Atom id);
u64 doc_id_count(Document* d, Atom id);

Element* el_new(Document* d, Namespace ns, Atom tag);
Node* text_new(Document* d, Str s);
Node* comment_new(Document* d, Str s);
Node* cdata_new(Document* d, Str s);
Node* pi_new(Document* d, Str target, Str s);
Node* doctype_new(Document* d, Str name, Str pub, Str sys);
Node* fragment_new(Document* d);
Node* shadow_attach(Element* host, bool closed);
void node_insert(Node* parent, Node* child, Node* before);
void node_remove(Node* n);

/**
 * Insert child after the last child of parent, with the effects of node_insert.
 * @param parent (Node*)
 * @param child (Node*)
 * @return (void)
 */
static inline void node_append(Node* parent, Node* child) { node_insert(parent, child, NULL); }

const char* node_can_insert(Node* parent, Node* child, Node* before, Node* replacing);
Node* node_clone(Node* n, Document* d, bool deep);
void node_adopt(Node* n, Document* d);
void node_normalize(Node* n);
bool node_is_equal(const Node* a, const Node* b);
bool node_contains(const Node* a, const Node* b);
u32 node_compare_position(const Node* a, const Node* b);
Node* node_root(Node* n);
Node* node_root_composed(Node* n);
Node* node_next(Node* n, const Node* root);
Node* node_next_skip(Node* n, const Node* root);
Node* node_prev(Node* n, const Node* root);
u32 node_index(const Node* n);
void node_text_content(const Node* n, Buf* out);
void node_set_text_content(Node* n, Str s);
void select_update_selectedcontent(Element* select, Element* option);
Node* flat_parent(Node* n);
Node* flat_first(Node* n);
Node* flat_next(Node* n);
Element* slot_assigned(Node* n);
Node* slot_first(Element* slot);
Node* slot_next(Node* n);
void slot_assign(Element* slot, Node* const* nodes, size_t n);

Attr* el_attr(const Element* e, Atom name);
Attr* el_attr_ns(const Element* e, Atom ns_uri, Atom local);
Str el_get(const Element* e, Atom name);

/**
 * Tell whether e has an attribute with this qualified name, even an empty one.
 * @param e (const Element*)
 * @param name (Atom)
 * @return (bool)
 */
static inline bool el_has(const Element* e, Atom name) { return el_attr(e, name) != NULL; }

void el_set(Element* e, Atom name, Str value);
void el_set_ns(Element* e, Atom ns_uri, Atom qname, Str value);
void el_remove_attr(Element* e, Atom name);
void el_remove_attr_ns(Element* e, Atom ns_uri, Atom local);
bool el_has_class(const Element* e, Atom cls);
void el_set_state(Element* e, u32 bits, bool on);

/**
 * Tell whether n is an HTML element with this local name; NULL is not.
 * @param n (const Node*)
 * @param tag (Atom)
 * @return (bool)
 */
static inline bool el_is(const Node* n, Atom tag) {
    return is_el(n) && ((const Element*)n)->ns == NS_HTML && ((const Element*)n)->tag == tag;
}

/**
 * Tell whether n is an SVG element with this local name; NULL is not.
 * @param n (const Node*)
 * @param tag (Atom)
 * @return (bool)
 */
static inline bool el_is_svg(const Node* n, Atom tag) {
    return is_el(n) && ((const Element*)n)->ns == NS_SVG && ((const Element*)n)->tag == tag;
}

Element* el_next_sibling(const Element* e);
Element* el_prev_sibling(const Element* e);
Element* el_first_child(const Node* n);

size_t text_len16(const Text* t);
void text_replace(Text* t, size_t off16, size_t count16, Str with);
void text_set(Text* t, Str s);
Node* text_split(Text* t, size_t off16);
bool pi_attr(const ProcInst* pi, Str name, Buf* out);

typedef struct HtmlParser HtmlParser;

typedef struct HtmlParserHooks {
    void* ud;
    bool (*script)(void* ud, Element* script);
    void (*element_done)(void* ud, Element* e);
    void (*form_owner)(void* ud, Element* control, Element* form);
    void (*root)(void* ud);
} HtmlParserHooks;

HtmlParser* html_parser_new(Document* d, const HtmlParserHooks* h, bool scripting);
void html_parser_feed(HtmlParser* p, Str utf8);
void html_parser_finish(HtmlParser* p);
void html_parser_write(HtmlParser* p, Str s);
void html_parser_resume(HtmlParser* p);
bool html_parser_done(const HtmlParser* p);
Element* html_parser_current(const HtmlParser* p);
int html_parser_line(HtmlParser* p);
void html_parser_free(HtmlParser* p);
void html_parse(Document* d, Str utf8, bool scripting);
Node* html_parse_fragment(Document* d, Element* context, Str utf8, bool scripting,
                          bool declarative_shadow);
bool xml_parse(Document* d, Str utf8, Str* err);
typedef struct XmlParser XmlParser;
XmlParser* xml_parser_new(Document* d, Str utf8, const HtmlParserHooks* h);
bool xml_parser_run(XmlParser* p);
const char* xml_parser_error(const XmlParser* p);
void xml_parser_free(XmlParser* p);
Node* xml_parse_fragment(Document* d, Element* context, Str utf8, Str* err);
Str xml_html_entity(Str name);
void html_serialize(const Node* n, bool outer, Buf* out);
void html_serialize_shadow(const Node* n, bool outer, bool serializable, Node* const* roots,
                           size_t nroots, Buf* out);
bool xml_serialize(const Node* n, bool outer, bool well_formed, Buf* out);
const char* enc_for_label(Str label);
const char* enc_sniff_html(Str bytes, Str content_type);
const char* enc_sniff_html_or(Str bytes, Str content_type, const char* fallback);
typedef struct EncDecoder EncDecoder;
EncDecoder* enc_decoder_new(const char* name, bool fatal, bool ignore_bom);
bool enc_decode(EncDecoder* d, Str in, bool flush, Buf* out_utf8);
void enc_decoder_free(EncDecoder* d);
void enc_encode(const char* name, Str utf8, bool html_escape, Buf* out);
void enc_percent_encode(const char* name, Str utf8, bool (*in_set)(u8 byte), bool space_as_plus,
                        Buf* out);
const char* enc_sniff_xml(Str bytes, Str content_type);
void dom_dump(const Node* n, Buf* out);

Node* node_walk(Node* n, const Node* root, bool contents);
bool pi_attrs(const ProcInst* pi, void (*each)(void* ud, Str name, Str value), void* ud);
bool pi_attr_valid(Str name, Str value);
Element* node_host(const Node* n);
Node* doc_next_detached(Document* d, const Node* prev);

// clang-format off
#define DOM_TAGS(X) X(a) X(abbr) X(address) X(applet) X(area) X(article) X(aside) X(audio) X(b) X(base) X(basefont) X(bdi) X(bdo) \
 X(bgsound) X(big) X(blockquote) X(body) X(br) X(button) X(canvas) X(caption) X(center) X(cite) X(code) X(col) X(colgroup) X(data) X(datalist) \
 X(dd) X(del) X(details) X(dfn) X(dialog) X(dir) X(div) X(dl) X(dt) X(em) X(embed) X(fieldset) X(figcaption) X(figure) X(font) X(footer) \
 X(form) X(frame) X(frameset) X(h1) X(h2) X(h3) X(h4) X(h5) X(h6) X(head) X(header) X(hgroup) X(hr) X(html) X(i) X(iframe) X(img) X(image) X(input) X(ins) \
 X(kbd) X(keygen) X(label) X(legend) X(li) X(link) X(listing) X(main) X(map) X(mark) X(marquee) X(math) X(menu) X(meta) X(meter) X(nav) X(nobr) \
 X(noembed) X(noframes) X(noscript) X(object) X(ol) X(optgroup) X(option) X(output) X(p) X(param) X(picture) X(plaintext) X(pre) X(progress) \
 X(q) X(rb) X(rp) X(rt) X(rtc) X(ruby) X(s) X(samp) X(script) X(search) X(section) X(select) X(selectedcontent) X(slot) X(small) X(source) X(span) X(strike) X(strong) \
 X(style) X(sub) X(summary) X(sup) X(svg) X(table) X(tbody) X(td) X(template) X(textarea) X(tfoot) X(th) X(thead) X(time) X(title) X(tr) X(track) \
 X(tt) X(u) X(ul) X(var) X(video) X(wbr) X(xmp) X(circle) X(clipPath) X(defs) X(desc) X(ellipse) X(filter) X(foreignObject) X(g) X(line) \
 X(linearGradient) X(marker) X(mask) X(path) X(pattern) X(polygon) X(polyline) X(radialGradient) X(rect) X(stop) X(symbol) X(text) X(tspan) X(textPath) X(use) X(view)
// clang-format on
// clang-format off
#define DOM_ATTRS(X) X(id) X(name) X(href) X(src) X(type) X(value) X(rel) X(media) X(width) X(height) X(alt) X(action) X(method) X(target) \
 X(checked) X(selected) X(disabled) X(readonly) X(required) X(multiple) X(placeholder) X(maxlength) X(minlength) X(min) X(max) X(step) X(size) X(rows) X(cols) \
 X(colspan) X(rowspan) X(align) X(valign) X(bgcolor) X(background) X(color) X(face) X(border) X(cellpadding) X(cellspacing) X(hidden) X(tabindex) \
 X(async) X(defer) X(nomodule) X(crossorigin) X(integrity) X(charset) X(content) X(lang) X(srcset) X(sizes) X(loading) X(start) X(reversed) X(open) \
 X(autofocus) X(contenteditable) X(draggable) X(download) X(enctype) X(novalidate) X(autoplay) X(controls) X(loop) X(muted) X(poster) X(srcdoc) X(sandbox) \
 X(allow) X(shadowrootmode) X(is) X(part) X(exportparts) X(popover) X(inert) X(nonce) X(viewBox) X(transform) X(fill) X(stroke) X(x) X(y) X(cx) X(cy) X(r) X(rx) X(ry) \
 X(x1) X(y1) X(x2) X(y2) X(points) X(offset) X(preserveAspectRatio) X(gradientUnits) X(gradientTransform)
// clang-format on
// clang-format off
#define DOM_ATTRS_ODD(X) X(class, "class") X(for, "for") X(d, "d") X(http_equiv, "http-equiv") X(accept_charset, "accept-charset") \
 X(accept, "accept") X(autocomplete, "autocomplete") X(role, "role") X(xmlns, "xmlns") X(xlink_href, "xlink:href") X(fetchpriority, "fetchpriority") X(referrerpolicy, "referrerpolicy")
// clang-format on

enum {
    T__first = 0,

#define X(t) T_##t,
    DOM_TAGS(X)
#undef X
#define X(t) A_##t,
        DOM_ATTRS(X)
#undef X
#define X(t, s) A_##t,
            DOM_ATTRS_ODD(X)
#undef X
                A__last,
    A_style   = T_style,
    A_label   = T_label,
    A_span    = T_span,
    A_title   = T_title,
    A_cite    = T_cite,
    A_form    = T_form,
    A_data    = T_data,
    A_slot    = T_slot,
    A_dir     = T_dir,
    A_summary = T_summary
};
void dom_init(void);
#endif
