#ifndef HTML_TREE_INT_H
#define HTML_TREE_INT_H
#include "tokenizer.h"

typedef enum {
    M_INITIAL,
    M_BEFORE_HTML,
    M_BEFORE_HEAD,
    M_IN_HEAD,
    M_IN_HEAD_NOSCRIPT,
    M_AFTER_HEAD,
    M_IN_BODY,
    M_TEXT,
    M_IN_TABLE,
    M_TABLE_TEXT,
    M_IN_CAPTION,
    M_IN_COLGROUP,
    M_IN_TABLE_BODY,
    M_IN_ROW,
    M_IN_CELL,
    M_IN_TEMPLATE,
    M_AFTER_BODY,
    M_IN_FRAMESET,
    M_AFTER_FRAMESET,
    M_AFTER_AFTER_BODY,
    M_AFTER_AFTER_FRAMESET
} Mode;

enum { B_SCOPE, B_LIST, B_BUTTON, B_TABLE, B_SPECIAL, B_LI_STOP, B_MODE, B_HTML, B_COUNT };

enum {
    C_SCOPE      = 1 << B_SCOPE,
    C_LIST       = 1 << B_LIST,
    C_BUTTON     = 1 << B_BUTTON,
    C_TABLE      = 1 << B_TABLE,
    C_SPECIAL    = 1 << B_SPECIAL,
    C_LI_STOP    = 1 << B_LI_STOP,
    C_MODE       = 1 << B_MODE,
    C_HTML       = 1 << B_HTML,
    C_IMPLIED    = 1 << 8,
    C_THOROUGH   = 1 << 9,
    C_MATH_TEXT  = 1 << 10,
    C_HTML_POINT = 1 << 11,
    C_ANNOTATION = 1 << 12
};

typedef struct Open {
    Element* e;
    u32 tid;
    u16 cls;
    i32 near[B_COUNT];
} Open;

typedef struct IdxList {
    i32* p;
    size_t n, cap;
} IdxList;

typedef struct SavedTag {
    u32 refs;
    Atom tag;
    u64 hash;
    size_t n;
    TokAttr attrs[];
} SavedTag;

typedef struct Fmt {
    Element* e;
    SavedTag* tok;
} Fmt;

typedef struct Tmpl {
    Element* e;
    Mode mode;
    Namespace ns;
    Node *target, *start, *end;
} Tmpl;

typedef struct Place {
    Node *parent, *before;
} Place;

struct HtmlParser {
    Tokenizer tok;
    Document* doc;
    HtmlParserHooks hooks;
    bool scripting, allow_shadow, frameset_ok, foster, ignore_lf, eof, done, dead;
    Mode mode, orig;
    VEC(Open) stack;
    VEC(IdxList) tags;
    AtomMap html_tids, foreign_tids;
    VEC(Fmt) fmt;
    VEC(Tmpl) tmpls;
    Element *head, *form;
    Buf text;
    Place text_at;
    Buf table_text;
    Element* ctx;
    u16 ctx_cls;
    Node* frag;
    int hook_depth;
    u32 pauses, ext_pauses;
    ptrdiff_t write_seg, ext_seg;
};

typedef HtmlParser P;

u16 tree_class(const Element* e);
void stack_push(P* p, Element* e);
void stack_pop(P* p);
void stack_pop_to(P* p, i32 i);
void stack_drop(P* p, i32 i);
i32 open_stack_find(const P* p, const Element* e);
i32 stack_last(const P* p, Atom tag);
i32 stack_last_foreign(const P* p, Atom lower_tag);
void stack_rearrange(P* p, i32 lo, i32 hi, Element* const* kept, size_t nkept);

/**
 * Return the top stack entry; the stack must not be empty.
 * @param p (const P*)
 * @return (Open*)
 */
static inline Open* cur(const P* p) { return &p->stack.p[p->stack.n - 1]; }

/**
 * Return the index of the top stack entry, -1 for an empty stack.
 * @param p (const P*)
 * @return (i32)
 */
static inline i32 top(const P* p) { return (i32)p->stack.n - 1; }

/**
 * Tell whether the current node is an HTML element with this tag.
 * @param p (const P*)
 * @param tag (Atom)
 * @return (bool)
 */
static inline bool cur_is(const P* p, Atom tag) { return p->stack.n && el_is(&cur(p)->e->n, tag); }

/**
 * Tell whether an element with this tag is open above the nearest boundary (B_*).
 * @param p (const P*)
 * @param tag (Atom)
 * @param boundary (int)
 * @return (bool)
 */
static inline bool in_scope_of(const P* p, Atom tag, int boundary) {
    i32 i = stack_last(p, tag);
    return i >= 0 && i >= cur(p)->near[boundary];
}

SavedTag* saved_tag(Atom tag, const TokAttr* a, size_t n);
void saved_unref(SavedTag* t);
void fmt_push(P* p, Element* e, SavedTag* t);
void fmt_marker(P* p);
void fmt_remove(P* p, size_t i);
void fmt_clear_to_marker(P* p);
i32 fmt_index(const P* p, const Element* e);
i32 fmt_last(const P* p, Atom tag);

bool template_prepare(P* p, Element* t, Place at);
void template_finish(P* p, Element* t);
bool tree_html_point(const Element* e);

void foreign_attr(Element* e, Atom name, Str value);
Atom svg_tag(Atom lower);

/**
 * Keep a node alive while the parser refers to it; NULL is allowed.
 * @param n (void*)
 * @return (void)
 */
static inline void pin(void* n) {
    if (n)
        ((Node*)n)->pins++;
}

/**
 * Release a pin; NULL is allowed.
 * @param n (void*)
 * @return (void)
 */
static inline void unpin(void* n) {
    if (n)
        ((Node*)n)->pins--;
}

void select_parsed(Element* select);
#endif
