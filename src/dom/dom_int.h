#ifndef DOM_INT_H
#define DOM_INT_H
#include "dom.h"

typedef struct AtomMap {
    struct AtomEnt {
        u32 key;
        u64 val;
    }* p;

    u32 n, cap;
} AtomMap;

u64* amap_get(const AtomMap* m, u32 key);
u64* amap_put(AtomMap* m, u32 key);
void amap_free(AtomMap* m);

typedef union NodeHdr {
    struct {
        Node *prev, *next;
    } root;

    struct {
        Element* slot;
        Node* next;
    } light;
} NodeHdr;

/**
 * Return the private words in front of a node; not valid for a Document.
 * @param n (const Node*)
 * @return (NodeHdr*)
 */
static inline NodeHdr* node_hdr(const Node* n) { return (NodeHdr*)(uintptr_t)n - 1; }

typedef struct ElementX {
    Element e;
    Node *slot_first, *slot_last;
    Node** manual;
    u32 nmanual;
    bool on_stack, in_formatting;
} ElementX;

typedef struct TextX {
    Text t;
    size_t len16, bytes;
} TextX;

typedef struct Marker {
    Node* n;
    Atom name;
} Marker;

typedef struct ProcInstX {
    ProcInst pi;
    u32 marker;
} ProcInstX;

typedef struct Fragment {
    Node n;
    Element* host;
} Fragment;

typedef struct ShadowX {
    ShadowRoot s;
    bool slots_dirty, assign_dirty;
    AtomMap by_name;
    VEC(Element*) slots;
} ShadowX;

typedef struct DocumentX {
    Document d;
    AtomMap id_count;
    VEC(Marker) markers;
} DocumentX;

/**
 * Return the private part of a document made by doc_new.
 * @param d (Document*)
 * @return (DocumentX*)
 */
static inline DocumentX* docx(Document* d) { return (DocumentX*)d; }

/**
 * Return the host of a shadow root or the template of a contents fragment, else NULL.
 * @param n (const Node*)
 * @return (Element*)
 */
static inline Element* fragment_host(const Node* n) {
    return n->type == NODE_FRAGMENT ? ((const Fragment*)n)->host : NULL;
}

#define DOM_NOTIFY(doc, fn, ...)                                                                   \
    do {                                                                                           \
        Document* o_ = (doc)->template_owner ? (doc)->template_owner : (doc);                      \
        for (size_t i_ = 0; i_ < o_->observers.n; i_++) {                                          \
            const DomObserver ob_ = o_->observers.p[i_];                                           \
            if (ob_.fn)                                                                            \
                ob_.fn(ob_.ud, __VA_ARGS__);                                                       \
        }                                                                                          \
    } while (0)

Node* dom_walk(Node* n, const Node* root, bool contents);
Document* dom_template_doc(Document* d);
void dom_free_tree(Node* root);
void dom_link(Node* parent, Node* child, Node* before);
void dom_append_raw(Node* parent, Node* child);
void dom_forget_root(Node* n);

enum { MARK_STYLE = 1, MARK_LAYOUT = 2, MARK_TREE = 4, MARK_ALL = 7 };

void dom_mark(Node* n, unsigned bits);
void dom_id_add(Document* d, Atom id, Element* e);
void dom_id_remove(Document* d, Atom id, Element* e);

ShadowX* slot_shadow(const Element* slot);
void slots_child_inserted(Element* host, Node* child);
void slots_fallback_changed(Element* slot);
void slots_child_removed(Element* host, Element* old_slot);
void slots_child_renamed(Element* host, Node* child);
void slots_changed(ShadowX* s);
void slots_node_freed(Node* n);

void el_attr_append(Element* e, Atom name, Atom local, Atom prefix, Atom ns_uri, Str value);
Namespace ns_from_atom(Atom uri);
Atom ns_atom(Namespace ns);

void wtf8_append(Buf* b, Str s);
void pi_track(Node* n, bool on);

/**
 * Forget the cached marker name of a processing instruction whose data changes.
 * @param n (Node*)
 * @return (void)
 */
static inline void pi_renamed(Node* n) {
    u32 i = ((ProcInstX*)n)->marker;
    if (i)
        docx(n->doc)->markers.p[i - 1].name = 0;
}
#endif
