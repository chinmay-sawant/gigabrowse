#ifndef CSS_SELECTOR_IMPL_H
#define CSS_SELECTOR_IMPL_H
#include "selector.h"

typedef enum {
    SS_ANY,
    SS_TAG,
    SS_ID,
    SS_CLASS,
    SS_ATTR,
    SS_PSEUDO,
    SS_NEST,
    SS_SLOTTED,
    SS_PART,
    SS_ANCHOR
} SimpleType;

typedef enum { NSM_ANY, NSM_NULL, NSM_URI } NsMode;

typedef enum { OP_EXISTS, OP_EQ, OP_WORD, OP_DASH, OP_PREFIX, OP_SUFFIX, OP_SUBSTR } AttrOp;

typedef enum { COMB_NONE, COMB_DESC, COMB_CHILD, COMB_ADJ, COMB_SIB, COMB_SLOTTED, COMB_PART } Comb;

typedef enum {
    PC_ROOT,
    PC_EMPTY,
    PC_SCOPE,
    PC_FIRST_CHILD,
    PC_LAST_CHILD,
    PC_ONLY_CHILD,
    PC_FIRST_OF_TYPE,
    PC_LAST_OF_TYPE,
    PC_ONLY_OF_TYPE,
    PC_NTH_CHILD,
    PC_NTH_LAST_CHILD,
    PC_NTH_OF_TYPE,
    PC_NTH_LAST_OF_TYPE,
    PC_IS,
    PC_WHERE,
    PC_NOT,
    PC_HAS,
    PC_HOST,
    PC_HOST_FN,
    PC_HOST_CONTEXT,
    PC_HAS_SLOTTED,
    PC_HAS_SLOTTED_FN,
    PC_LANG,
    PC_DIR,
    PC_HEADING,
    PC_HEADING_FN,
    PC_STATE,
    PC_DEFINED,
    PC_LINK,
    PC_ANY_LINK,
    PC_VISITED,
    PC_HOVER,
    PC_ACTIVE,
    PC_FOCUS,
    PC_FOCUS_VISIBLE,
    PC_FOCUS_WITHIN,
    PC_TARGET,
    PC_FULLSCREEN,
    PC_MODAL,
    PC_TOP_DIALOG,
    PC_POPOVER_OPEN,
    PC_AUTOFILL,
    PC_OPEN,
    PC_ENABLED,
    PC_DISABLED,
    PC_READ_ONLY,
    PC_READ_WRITE,
    PC_PLACEHOLDER_SHOWN,
    PC_DEFAULT,
    PC_CHECKED,
    PC_INDETERMINATE,
    PC_VALID,
    PC_INVALID,
    PC_IN_RANGE,
    PC_OUT_OF_RANGE,
    PC_REQUIRED,
    PC_OPTIONAL,
    PC_USER_VALID,
    PC_USER_INVALID,
    PC_PLAYING,
    PC_PAUSED,
    PC_SEEKING,
    PC_BUFFERING,
    PC_STALLED,
    PC_MUTED,
    PC_VOLUME_LOCKED,
    PC_TRANSITION,
    PC_TRANSITION_TYPE,
    PC_NEVER,
    PC_CURRENT,
    PC_SCROLLBAR_PART
} PseudoClass;

typedef struct SelSimple {
    u8 type, pc;
    u8 nsm;
    bool implied;
    bool escaped_star;
    u8 op;
    char flag;
    bool fold;
    Atom name, low;
    Atom prefix, uri;
    bool any_prefix;
    Str val;
    i32 a, b;
    int nargs;
    Atom* args;
    bool* arg_is_str;
    i32* ints;
    bool has_of;
    SelList list;
} SelSimple;

struct SelCompound {
    SelSimple* s;
    int n;
    u8 comb;
    bool heavy;
    bool bare_hover;
    bool implied;
};

typedef enum { FL_NEVER, FL_FALSE, FL_TRUE } Featureless;

bool sel_compound_hostable(const SelCompound* cp);
SelKey sel_best_key(const SelCompound* cp);
bool sel_folds_value(Atom low);
const char* sel_state_name(u8 pc);
const char* sel_pe_name(u8 id);
u32 sel_state_bits(u8 pc);
bool sel_key_hit(SelKey k, const Element* e);
u32 sel_hash(SelKeyKind kind, Atom low);

/**
 * Return the bit of a hash in the signature of an element.
 * @param h (u32)
 * @return (u64)
 */
static inline u64 sel_bit(u32 h) { return 1ull << (h >> 26); }

#define SEL_ROOT_BIT sel_bit(sel_hash(SEL_KEY_HOST, 0))
#define SEL_STATE_BIT sel_bit(sel_hash(SEL_KEY_HOST, 1))

enum {
    SEL_STATES = EL_VISITED | EL_HOVER | EL_ACTIVE | EL_FOCUS | EL_FOCUS_VISIBLE | EL_FOCUS_WITHIN |
                 EL_TARGET | EL_FULLSCREEN | EL_MODAL | EL_POPOVER_OPEN | EL_AUTOFILL | EL_LEAVING
};

extern SelHooks sel_hooks;

/**
 * Return the host of a shadow root, or NULL when `root` is not one.
 * @param root (const Node*)
 * @return (Element*)
 */
static inline Element* sel_shadow_host(const Node* root) {
    return root->is_shadow_root ? ((const ShadowRoot*)root)->host : NULL;
}

/**
 * Return the next sibling element, or NULL.
 * @param e (const Element*)
 * @return (Element*)
 */
static inline Element* next_el(const Element* e) {
    Node* n = e->n.next;
    while (n && n->type != NODE_ELEMENT)
        n = n->next;
    return (Element*)n;
}
#endif
