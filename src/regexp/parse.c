#include "internal.h"
#include "unicode.h"
#include <stdio.h>

typedef struct Str32 {
    const u32* p;
    u32 n;
} Str32;

typedef VEC(Str32) StrList;

typedef struct ClassSet {
    SetBuf cs;
    StrList strs;
} ClassSet;

typedef struct NameEnt {
    u32 id;
    bool visible;
    VEC(u32) groups;
    const u32* refs;
} NameEnt;

typedef struct NameRef {
    Node* node;
    NameEnt* name;
} NameRef;

typedef struct Parser {
    const u16* s;
    size_t n, i;
    Arena* arena;
    bool uni, sets, named;
    bool icase, multi, dotall;
    bool backward;
    const char* err;
    u32 nnodes, set_words;
    u32 ngroups;
    i64 total_groups;
    Map names;
    VEC(NameEnt*) ents;
    VEC(NameEnt*) scope;
    VEC(GroupName) group_names;
    VEC(NameRef) refs;
    Map prop_cache;
} Parser;

typedef enum { PROP_BAD, PROP_CHARS, PROP_STRINGS } PropKind;

#define FAIL(m)                                                                                    \
    do {                                                                                           \
        if (!p->err)                                                                               \
            p->err = (m);                                                                          \
        return 0;                                                                                  \
    } while (0)

enum { END = -1 };

/**
 * Return the code unit at index i, or END beyond the pattern.
 * @param p (const Parser*)
 * @param i (size_t)
 * @return (int)
 */
static int at(const Parser* p, size_t i) { return i < p->n ? p->s[i] : END; }

/**
 * Return the current code unit, or END.
 * @param p (const Parser*)
 * @return (int)
 */
static int cur(const Parser* p) { return at(p, p->i); }

/**
 * Consume the current unit if it is c.
 * @param p (Parser*)
 * @param c (int)
 * @return (bool)
 */
static bool eat(Parser* p, int c) {
    if (cur(p) != c)
        return false;
    p->i++;
    return true;
}

/**
 * Consumes one source character: a code point with u/v, else a code unit.
 * @param p (Parser*)
 * @param uni (bool)
 * @return (u32)
 */
static u32 next_char(Parser* p, bool uni) {
    u32 c = p->s[p->i++];
    if (uni && is_lead(c) && p->i < p->n && is_trail(p->s[p->i]))
        c = join_pair(c, p->s[p->i++]);
    return c;
}

/**
 * Allocate a node in the arena; sets the error when the pattern has too many.
 * @param p (Parser*)
 * @param type (NodeType)
 * @return (Node*)
 */
static Node* node_new(Parser* p, NodeType type) {
    if (++p->nnodes > RE_MAX_NODES && !p->err)
        p->err = RE_ERR_TOO_LARGE;
    Node* nd = arena_new(p->arena, Node);
    nd->type = (u8)type;
    return nd;
}

/**
 * Make a node that matches one character.
 * @param p (Parser*)
 * @param c (u32)
 * @param icase (bool)
 * @return (Node*)
 */
static Node* node_char(Parser* p, u32 c, bool icase) {
    Node* nd  = node_new(p, N_CHAR);
    nd->ch    = c;
    nd->icase = icase;
    return nd;
}

/**
 * Make a node that matches one character of s, which is copied; charges the size limit.
 * @param p (Parser*)
 * @param s (CharSet)
 * @return (Node*)
 */
static Node* node_set(Parser* p, CharSet s) {
    Node* nd   = node_new(p, N_SET);
    CharSet* c = arena_new(p->arena, CharSet);
    p->set_words += 2 * s.n;
    if (p->set_words > RE_MAX_SET_WORDS) {
        if (!p->err)
            p->err = RE_ERR_TOO_LARGE;
        s.n = 0;
    }
    u32* r = arena_array(p->arena, u32, 2 * (size_t)s.n + 1);
    if (s.n)
        memcpy(r, s.r, 8 * (size_t)s.n);
    *c      = (CharSet){r, s.n};
    nd->set = c;
    return nd;
}

/**
 * Compute nd's height from its children; sets the error when nested too deep.
 * @param p (Parser*)
 * @param nd (Node*)
 * @return (void)
 */
static void set_height(Parser* p, Node* nd) {
    u32 h = 0;
    for (Node* k = nd->kid; k; k = k->next)
        h = MAX(h, k->height);
    if (h >= 4 * RE_MAX_NEST) {
        if (!p->err)
            p->err = RE_ERR_TOO_LARGE;
        h--;
    }
    nd->height = (u16)(h + 1);
}

typedef struct NodeList {
    Node *head, *tail;
} NodeList;

/**
 * Append a node to the sibling list.
 * @param l (NodeList*)
 * @param nd (Node*)
 * @return (void)
 */
static void list_add(NodeList* l, Node* nd) {
    if (l->tail)
        l->tail->next = nd;
    else
        l->head = nd;
    l->tail = nd;
}

/**
 * Wraps a list as one node; a single element stands for itself.
 * @param p (Parser*)
 * @param type (NodeType)
 * @param l (NodeList)
 * @return (Node*)
 */
static Node* node_wrap(Parser* p, NodeType type, NodeList l) {
    if (!l.head)
        return node_new(p, N_EMPTY);
    if (l.head == l.tail)
        return l.head;
    Node* nd = node_new(p, type);
    nd->kid  = l.head;
    set_height(p, nd);
    return nd;
}

/**
 * Read exactly count hex digits; on failure the position is unchanged.
 * @param p (Parser*)
 * @param count (int)
 * @param out (u32*)
 * @return (bool)
 */
static bool hex_digits(Parser* p, int count, u32* out) {
    u32 v = 0;
    for (int k = 0; k < count; k++) {
        int c = at(p, p->i + (size_t)k), h = c < 0 || c > 127 ? -1 : ch_hex(c);
        if (h < 0)
            return false;
        v = v * 16 + (u32)h;
    }
    p->i += (size_t)count;
    *out = v;
    return true;
}

/**
 * After "\u". On failure the position is unchanged.
 * @param p (Parser*)
 * @param uni (bool)
 * @param out (u32*)
 * @return (bool)
 */
static bool unicode_escape(Parser* p, bool uni, u32* out) {
    size_t start = p->i;
    if (uni && eat(p, '{')) {
        u32 v      = 0;
        int digits = 0;
        for (;; digits++) {
            int c = cur(p), h = c < 0 || c > 127 ? -1 : ch_hex(c);
            if (h < 0)
                break;
            v = v * 16 + (u32)h;
            if (v > 0x10FFFF) {
                p->i = start;
                return false;
            }
            p->i++;
        }
        if (!digits || !eat(p, '}')) {
            p->i = start;
            return false;
        }
        *out = v;
        return true;
    }
    if (!hex_digits(p, 4, out))
        return false;
    u32 lo;
    size_t save = p->i;
    if (uni && is_lead(*out) && cur(p) == '\\' && at(p, p->i + 1) == 'u') {
        p->i += 2;
        if (hex_digits(p, 4, &lo) && is_trail(lo))
            *out = join_pair(*out, lo);
        else
            p->i = save;
    }
    return true;
}

/**
 * Tell whether c is a SyntaxCharacter or '/', which u and v mode allow to be escaped.
 * @param c (int)
 * @return (bool)
 */
static bool is_syntax_char(int c) { return c > 0 && c < 128 && strchr("^$\\.*+?()[]{}|/", c); }

/**
 * Parse a CharacterEscape after the backslash into *out; false with p->err set on error.
 * @param p (Parser*)
 * @param in_class (bool)
 * @param out (u32*)
 * @return (bool)
 */
static bool char_escape(Parser* p, bool in_class, u32* out) {
    u32 c = next_char(p, p->uni);
    switch (c) {
    case 'f':
        *out = '\f';
        return true;
    case 'n':
        *out = '\n';
        return true;
    case 'r':
        *out = '\r';
        return true;
    case 't':
        *out = '\t';
        return true;
    case 'v':
        *out = '\v';
        return true;
    case 'c': {
        int l = cur(p);
        if (l > 0 && l < 128 &&
            (ch_alpha(l) || (in_class && !p->uni && (ch_digit(l) || l == '_')))) {
            p->i++;
            *out = (u32)l & 0x1F;
            return true;
        }
        if (p->uni)
            FAIL("Invalid Unicode escape");
        p->i--;
        *out = '\\';
        return true;
    }
    case '0':
        if (!ch_digit(cur(p))) {
            *out = 0;
            return true;
        }
    case '1':
    case '2':
    case '3':
    case '4':
    case '5':
    case '6':
    case '7': {
        if (p->uni)
            FAIL("Invalid decimal escape");
        u32 v = c - '0';
        for (int k = 0; k < 2 && cur(p) >= '0' && cur(p) <= '7'; k++) {
            u32 w = v * 8 + (u32)(cur(p) - '0');
            if (w > 255)
                break;
            v = w;
            p->i++;
        }
        *out = v;
        return true;
    }
    case 'x':
        if (hex_digits(p, 2, out))
            return true;
        if (p->uni)
            FAIL("Invalid escape");
        *out = 'x';
        return true;
    case 'u':
        if (unicode_escape(p, p->uni, out))
            return true;
        if (p->uni)
            FAIL("Invalid Unicode escape");
        *out = 'u';
        return true;
    default:
        if (p->uni ? !(is_syntax_char((int)c) || (in_class && c == '-')) : c == 'k' && p->named)
            FAIL("Invalid escape");
        *out = c;
        return true;
    }
}

/**
 * Free the buffers of a class; the strings themselves live in the arena.
 * @param c (ClassSet*)
 * @return (void)
 */
static void class_free(ClassSet* c) {
    vec_free(&c->cs);
    vec_free(&c->strs);
}

/**
 * Add the class of \d \s \w, or its complement for an upper case letter, to b.
 * @param p (Parser*)
 * @param b (SetBuf*)
 * @param c (int)
 * @return (void)
 */
static void add_shorthand(Parser* p, SetBuf* b, int c) {
    CharSet s = ch_lower(c) == 'd'   ? re_set_digit
                : ch_lower(c) == 's' ? re_set_space
                : p->uni && p->icase ? re_set_word_fold
                                     : re_set_word;
    if (c >= 'a') {
        set_add_set(b, s);
        return;
    }
    SetBuf t = {0};
    set_add_set(&t, s);
    set_invert(&t, 0x10FFFF);
    set_add_set(b, set_view(&t));
    vec_free(&t);
}

/**
 * Copy n words into the arena.
 * @param p (Parser*)
 * @param s (const u32*)
 * @param n (size_t)
 * @return (u32*)
 */
static u32* copy32(Parser* p, const u32* s, size_t n) {
    u32* q = arena_array(p->arena, u32, n + 1);
    if (n)
        memcpy(q, s, 4 * n);
    return q;
}

/**
 * Fold a character of a class string when the i flag is on.
 * @param p (const Parser*)
 * @param c (u32)
 * @return (u32)
 */
static u32 fold_v(const Parser* p, u32 c) { return p->icase ? re_canon(c, true) : c; }

/**
 * Adds a property of strings. words: {length, code points...} repeated.
 * @param p (Parser*)
 * @param out (ClassSet*)
 * @param us (const UcStrings*)
 * @return (void)
 */
static void add_string_prop(Parser* p, ClassSet* out, const UcStrings* us) {
    set_add_set(&out->cs, (CharSet){us->ranges, (u32)us->npairs});
    u32* copy = copy32(p, us->words, us->nwords);
    for (size_t i = 0; i < us->nwords;) {
        u32 n = copy[i++];
        for (u32 k = 0; k < n; k++)
            copy[i + k] = fold_v(p, copy[i + k]);
        vec_push(&out->strs, (Str32){copy + i, n});
        i += n;
    }
}

/**
 * Read a property name in braces and return its length, 0 when it is malformed.
 * @param p (Parser*)
 * @param name (char*)
 * @param cap (size_t)
 * @return (size_t)
 */
static size_t property_name(Parser* p, char* name, size_t cap) {
    size_t n = 0;
    if (!eat(p, '{'))
        return 0;
    for (;; p->i++) {
        int c = cur(p);
        if (c == '}')
            break;
        if (!(c > 0 && c < 128 && (ch_alpha(c) || ch_digit(c) || c == '_' || c == '=')) ||
            n + 1 >= cap)
            return 0;
        name[n++] = (char)c;
    }
    p->i++;
    name[n] = 0;
    return n;
}

/**
 * At 'p' or 'P' after the backslash; u or v mode. The result is what a class atom contributes: with
 * v and i it is closed under case folding, with u and i the caller closes the whole class.
 * @param p (Parser*)
 * @param out (ClassSet*)
 * @return (PropKind)
 */
static PropKind property_escape(Parser* p, ClassSet* out) {
    bool negate = p->s[p->i++] == 'P';
    char name[96];
    size_t n = property_name(p, name, sizeof name);
    if (!n)
        return PROP_BAD;
    if (p->sets) {
        UcStrings us;
        if (uc_property_strings(str_n(name, n), &us)) {
            if (negate)
                return PROP_BAD;
            add_string_prop(p, out, &us);
            p->nnodes += (u32)out->strs.n;
            if (p->nnodes > RE_MAX_NODES && !p->err)
                p->err = RE_ERR_TOO_LARGE;
            set_norm(&out->cs);
            if (p->icase)
                set_close(&out->cs, true);
            return PROP_STRINGS;
        }
    }
    size_t np    = 0;
    const u32* r = uc_property_ranges(str_n(name, n), &np);
    if (!r)
        return PROP_BAD;
    CharSet s = {r, (u32)np};
    if (!negate && !(p->sets && p->icase)) {
        set_add_set(&out->cs, s);
        return PROP_CHARS;
    }
    char key[128];
    int kn    = snprintf(key, sizeof key, "%d%d%s", negate, p->sets && p->icase, name);
    SetBuf* c = map_get(&p->prop_cache, str_n(key, (size_t)kn));
    if (!c) {
        c = xcalloc(1, sizeof *c);
        set_add_set(c, s);
        set_norm(c);
        if (p->sets && p->icase)
            set_close(c, true);
        if (negate)
            set_invert(c, 0x10FFFF);
        map_set(&p->prop_cache, str_n(key, (size_t)kn), c);
    }
    set_add_set(&out->cs, set_view(c));
    return PROP_CHARS;
}

/**
 * Order strings by character, a prefix first, for qsort and bsearch.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int cmp_str32(const void* a, const void* b) {
    const Str32 *x = a, *y = b;
    for (u32 i = 0; i < x->n && i < y->n; i++)
        if (x->p[i] != y->p[i])
            return x->p[i] < y->p[i] ? -1 : 1;
    return x->n < y->n ? -1 : x->n > y->n;
}

/**
 * Sort the strings and remove duplicates.
 * @param l (StrList*)
 * @return (void)
 */
static void strs_norm(StrList* l) {
    if (l->n < 2)
        return;
    qsort(l->p, l->n, sizeof *l->p, cmp_str32);
    size_t w = 1;
    for (size_t i = 1; i < l->n; i++)
        if (cmp_str32(&l->p[i], &l->p[w - 1]))
            l->p[w++] = l->p[i];
    l->n = w;
}

/**
 * Keeps the strings of a that are (or are not) in b.
 * @param a (StrList*)
 * @param b (StrList*)
 * @param keep_common (bool)
 * @return (void)
 */
static void strs_filter(StrList* a, StrList* b, bool keep_common) {
    strs_norm(b);
    size_t w = 0;
    for (size_t i = 0; i < a->n; i++) {
        bool in = b->n && bsearch(&a->p[i], b->p, b->n, sizeof *b->p, cmp_str32);
        if (in == keep_common)
            a->p[w++] = a->p[i];
    }
    a->n = w;
}

/**
 * Trie over sorted strings l[0..n), which share their first `skip` characters: alternatives with
 * the longest first. The strings matching at one position are prefixes of each other, so depth
 * order is length order.
 * @param p (Parser*)
 * @param l (const Str32*)
 * @param n (size_t)
 * @param skip (u32)
 * @param level (u32)
 * @return (Node*)
 */
static Node* strs_tree(Parser* p, const Str32* l, size_t n, u32 skip, u32 level) {
    if (level > RE_MAX_NEST) {
        if (!p->err)
            p->err = RE_ERR_TOO_LARGE;
        return node_new(p, N_EMPTY);
    }
    NodeList seq = {0};
    while (l[0].n > skip && l[n - 1].n > skip && l[0].p[skip] == l[n - 1].p[skip]) {
        list_add(&seq, node_char(p, l[0].p[skip], p->icase));
        skip++;
    }
    bool terminal = l[0].n == skip;
    if (terminal) {
        l++;
        n--;
    }
    if (n) {
        NodeList alts = {0};
        for (size_t i = 0; i < n && !p->err;) {
            size_t j = i + 1;
            while (j < n && l[j].p[skip] == l[i].p[skip])
                j++;
            list_add(&alts, strs_tree(p, l + i, j - i, skip, level + 1));
            i = j;
        }
        if (terminal)
            list_add(&alts, node_new(p, N_EMPTY));
        list_add(&seq, node_wrap(p, N_ALT, alts));
    }
    return node_wrap(p, N_CAT, seq);
}

/**
 * Build the node of a class: longer strings first, then single characters, then empty.
 * @param p (Parser*)
 * @param c (ClassSet*)
 * @return (Node*)
 */
static Node* class_node(Parser* p, ClassSet* c) {
    Node* singles = node_set(p, set_view(&c->cs));
    if (!c->strs.n)
        return singles;
    strs_norm(&c->strs);
    Str32* l   = c->strs.p;
    size_t n   = c->strs.n;
    bool empty = l[0].n == 0;
    if (empty) {
        l++;
        n--;
    }
    NodeList alts = {0};
    if (n) {
        if (p->backward) {
            for (size_t i = 0; i < n; i++) {
                u32* q = arena_array(p->arena, u32, l[i].n);
                for (u32 k = 0; k < l[i].n; k++)
                    q[k] = l[i].p[l[i].n - 1 - k];
                l[i].p = q;
            }
            qsort(l, n, sizeof *l, cmp_str32);
        }
        for (size_t i = 0; i < n && !p->err;) {
            size_t j = i + 1;
            while (j < n && l[j].p[0] == l[i].p[0])
                j++;
            Node* t = strs_tree(p, l + i, j - i, 0, 0);
            if (p->backward) {
                VEC(Node*) stack = {0};
                vec_push(&stack, t);
                while (stack.n) {
                    Node *nd = vec_pop(&stack), *rev = NULL;
                    for (Node *k = nd->kid, *nx; k; k = nx) {
                        nx = k->next;
                        vec_push(&stack, k);
                        if (nd->type == N_CAT) {
                            k->next = rev;
                            rev     = k;
                        }
                    }
                    if (nd->type == N_CAT)
                        nd->kid = rev;
                }
                vec_free(&stack);
            }
            list_add(&alts, t);
            i = j;
        }
    }
    if (c->cs.n)
        list_add(&alts, singles);
    if (empty)
        list_add(&alts, node_new(p, N_EMPTY));
    return node_wrap(p, N_ALT, alts);
}

/**
 * One atom of a non-v class. Returns 0 on error, 1 for a character (in *ch), 2 for a set (added to
 * c).
 * @param p (Parser*)
 * @param c (ClassSet*)
 * @param ch (u32*)
 * @return (int)
 */
static int class_atom(Parser* p, ClassSet* c, u32* ch) {
    if (cur(p) != '\\') {
        *ch = next_char(p, p->uni);
        return 1;
    }
    int e = at(p, p->i + 1);
    switch (e) {
    case END:
        FAIL("\\ at end of pattern");
    case 'b':
        p->i += 2;
        *ch = '\b';
        return 1;
    case '-':
        if (!p->uni)
            break;
        p->i += 2;
        *ch = '-';
        return 1;
    case 'd':
    case 'D':
    case 's':
    case 'S':
    case 'w':
    case 'W':
        p->i += 2;
        add_shorthand(p, &c->cs, e);
        return 2;
    case 'p':
    case 'P':
        if (!p->uni)
            break;
        p->i++;
        if (property_escape(p, c) == PROP_BAD)
            FAIL("Invalid property name in character class");
        return 2;
    }
    p->i++;
    return char_escape(p, true, ch) ? 1 : 0;
}

/**
 * Parse a class without the v flag, after '['; NULL with p->err set on error.
 * @param p (Parser*)
 * @return (Node*)
 */
static Node* parse_class_plain(Parser* p) {
    bool negate  = eat(p, '^');
    ClassSet c   = {0};
    size_t limit = 1 << 16;
    while (!p->err && cur(p) != END && cur(p) != ']') {
        u32 a, b;
        int ka = class_atom(p, &c, &a);
        if (!ka)
            break;
        if (cur(p) == '-') {
            p->i++;
            if (cur(p) == END)
                break;
            if (cur(p) == ']') {
                if (ka == 1)
                    set_add(&c.cs, a, a);
                set_add(&c.cs, '-', '-');
                break;
            }
            int kb = class_atom(p, &c, &b);
            if (!kb)
                break;
            if (ka == 2 || kb == 2) {
                if (p->uni) {
                    p->err = "Invalid character class";
                    break;
                }
                if (ka == 1)
                    set_add(&c.cs, a, a);
                if (kb == 1)
                    set_add(&c.cs, b, b);
                set_add(&c.cs, '-', '-');
            } else {
                if (a > b) {
                    p->err = "Range out of order in character class";
                    break;
                }
                set_add(&c.cs, a, b);
            }
        } else if (ka == 1)
            set_add(&c.cs, a, a);
        if (c.cs.n > limit) {
            set_norm(&c.cs);
            limit = MAX(limit, 2 * c.cs.n);
        }
    }
    if (!p->err && !eat(p, ']'))
        p->err = "Unterminated character class";
    Node* nd = NULL;
    if (!p->err) {
        set_norm(&c.cs);
        if (p->icase)
            set_close(&c.cs, p->uni);
        if (negate)
            set_invert(&c.cs, 0x10FFFF);
        nd = node_set(p, set_view(&c.cs));
    }
    class_free(&c);
    return nd;
}

/**
 * Tell whether c is a ClassSetSyntaxCharacter.
 * @param c (int)
 * @return (bool)
 */
static bool set_syntax_char(int c) { return c > 0 && c < 128 && strchr("()[]{}/-\\|", c); }

/**
 * Tell whether c doubled is a ClassSetReservedDoublePunctuator.
 * @param c (int)
 * @return (bool)
 */
static bool set_double_punct(int c) { return c > 0 && c < 128 && strchr("&!#$%*+,.:;<=>?@^`~", c); }

/**
 * Tell whether c is a ClassSetReservedPunctuator, which may be escaped.
 * @param c (int)
 * @return (bool)
 */
static bool set_punct(int c) { return c > 0 && c < 128 && strchr("&-!#%,:;<=>@`~", c); }

/**
 * Parse one ClassSetCharacter of a v-mode class; false with p->err set on error.
 * @param p (Parser*)
 * @param out (u32*)
 * @return (bool)
 */
static bool class_set_char(Parser* p, u32* out) {
    int c = cur(p), d = at(p, p->i + 1);
    if (c == '\\') {
        if (d == END)
            FAIL("\\ at end of pattern");
        p->i++;
        if (d == 'b') {
            p->i++;
            *out = '\b';
            return true;
        }
        if (set_punct(d)) {
            p->i++;
            *out = (u32)d;
            return true;
        }
        return char_escape(p, true, out);
    }
    if (set_syntax_char(c))
        FAIL("Invalid character in character class");
    if (c == d && set_double_punct(c))
        FAIL("Invalid set operation in character class");
    *out = next_char(p, true);
    return true;
}

typedef enum { OPND_ERR, OPND_CHAR, OPND_SET, OPND_STRINGS } Operand;

static bool parse_class_set(Parser* p, ClassSet* out, int depth, bool* strings);

/**
 * Parse \q{...} after its brace: single characters go to the set, the rest to strs.
 * @param p (Parser*)
 * @param out (ClassSet*)
 * @return (Operand)
 */
static Operand class_strings(Parser* p, ClassSet* out) {
    VEC(u32) cur_s = {0};
    bool strings   = false;
    for (;;) {
        int c = cur(p);
        if (c == '}' || c == '|' || c == END) {
            if (cur_s.n == 1)
                set_add(&out->cs, cur_s.p[0], cur_s.p[0]);
            else {
                for (size_t k = 0; k < cur_s.n; k++)
                    cur_s.p[k] = fold_v(p, cur_s.p[k]);
                vec_push(&out->strs, (Str32){copy32(p, cur_s.p, cur_s.n), (u32)cur_s.n});
                strings = true;
            }
            cur_s.n = 0;
            if (c == END)
                break;
            p->i++;
            if (c == '}')
                break;
            continue;
        }
        u32 ch;
        if (!class_set_char(p, &ch)) {
            vec_free(&cur_s);
            return OPND_ERR;
        }
        vec_push(&cur_s, ch);
    }
    vec_free(&cur_s);
    set_norm(&out->cs);
    if (p->icase)
        set_close(&out->cs, true);
    return strings ? OPND_STRINGS : OPND_SET;
}

/**
 * Parses one operand into *out, which must be empty. For OPND_CHAR the character is in *ch and out
 * stays empty.
 * @param p (Parser*)
 * @param out (ClassSet*)
 * @param ch (u32*)
 * @param depth (int)
 * @return (Operand)
 */
static Operand class_operand(Parser* p, ClassSet* out, u32* ch, int depth) {
    int c = cur(p), d = at(p, p->i + 1);
    bool strings = false;
    if (c == '[') {
        p->i++;
        return parse_class_set(p, out, depth + 1, &strings) ? strings ? OPND_STRINGS : OPND_SET
                                                            : OPND_ERR;
    }
    if (c == '\\') {
        switch (d) {
        case 'd':
        case 'D':
        case 's':
        case 'S':
        case 'w':
        case 'W':
            p->i += 2;
            add_shorthand(p, &out->cs, d);
            return OPND_SET;
        case 'p':
        case 'P':
            p->i++;
            switch (property_escape(p, out)) {
            case PROP_BAD:
                FAIL("Invalid property name in character class");
            case PROP_CHARS:
                return OPND_SET;
            case PROP_STRINGS:
                return OPND_STRINGS;
            }
            break;
        case 'q':
            if (at(p, p->i + 2) != '{')
                FAIL("Invalid escape");
            p->i += 3;
            return class_strings(p, out);
        }
    }
    return class_set_char(p, ch) ? OPND_CHAR : OPND_ERR;
}

/**
 * Add the range lo..hi to a v-mode operand, closed under case folding with the i flag.
 * @param p (Parser*)
 * @param s (ClassSet*)
 * @param lo (u32)
 * @param hi (u32)
 * @return (void)
 */
static void operand_char(Parser* p, ClassSet* s, u32 lo, u32 hi) {
    if (!p->icase) {
        set_add(&s->cs, lo, hi);
        return;
    }
    SetBuf t = {0};
    set_add(&t, lo, hi);
    set_close(&t, true);
    set_add_set(&s->cs, set_view(&t));
    vec_free(&t);
}

/**
 * Parse the rest of a range that starts with a and add it to t; false at an error or the end.
 * @param p (Parser*)
 * @param t (ClassSet*)
 * @param k (Operand)
 * @param a (u32)
 * @param depth (int)
 * @return (bool)
 */
static bool class_set_range(Parser* p, ClassSet* t, Operand k, u32 a, int depth) {
    u32 b = 0;
    p->i++;
    if (cur(p) == END)
        return false;
    if (k != OPND_CHAR)
        FAIL("Invalid character class");
    ClassSet t2 = {0};
    Operand k2  = class_operand(p, &t2, &b, depth);
    class_free(&t2);
    if (k2 == OPND_ERR)
        return false;
    if (k2 != OPND_CHAR)
        FAIL("Invalid character class");
    if (a > b)
        FAIL("Range out of order in character class");
    operand_char(p, t, a, b);
    if (cur(p) == '-' && at(p, p->i + 1) != '-' && at(p, p->i + 1) != END)
        FAIL("Invalid character class");
    return true;
}

/**
 * Read an operator and check that it goes with the ones before; false when it does not.
 * @param p (Parser*)
 * @param op (int*)
 * @param count (int)
 * @param negated_strings (bool)
 * @return (bool)
 */
static bool class_set_operator(Parser* p, int* op, int count, bool negated_strings) {
    int c = cur(p);
    if (count && c == at(p, p->i + 1) && (c == '&' || c == '-')) {
        if (*op && *op != c)
            FAIL("Invalid set operation in character class");
        *op = c;
        p->i += 2;
        if (*op == '-' && negated_strings)
            FAIL("Negated character class may contain strings");
        if (*op == '&' && cur(p) == '&')
            FAIL("Invalid character in character class");
    } else if (*op == '&' || *op == '-')
        FAIL("Invalid set operation in character class");
    else if (count)
        *op = 'u';
    return true;
}

/**
 * After '['. Fills *out with a normalized set. *strings: whether the class may contain strings, by
 * syntax.
 * @param p (Parser*)
 * @param out (ClassSet*)
 * @param depth (int)
 * @param strings (bool*)
 * @return (bool)
 */
static bool parse_class_set(Parser* p, ClassSet* out, int depth, bool* strings) {
    if (depth > RE_MAX_NEST)
        FAIL(RE_ERR_TOO_LARGE);
    bool negate  = eat(p, '^');
    int op       = 0;
    int count    = 0;
    size_t limit = 1 << 16;
    *strings     = false;
    ClassSet t   = {0};
    while (!p->err && cur(p) != END && cur(p) != ']') {
        if (!class_set_operator(p, &op, count, negate && *strings))
            break;
        if (cur(p) == END)
            break;
        u32 a  = 0;
        t.cs.n = t.strs.n = 0;
        Operand k         = class_operand(p, &t, &a, depth);
        if (k == OPND_ERR)
            break;
        if ((op == 0 || op == 'u') && cur(p) == '-' && at(p, p->i + 1) != '-') {
            if (!class_set_range(p, &t, k, a, depth))
                break;
            op = 'u';
        } else if (k == OPND_CHAR)
            operand_char(p, &t, a, a);
        set_norm(&t.cs);
        if (op == '&') {
            set_intersect(&out->cs, set_view(&t.cs));
            strs_filter(&out->strs, &t.strs, true);
            *strings = *strings && k == OPND_STRINGS;
        } else if (op == '-') {
            set_subtract(&out->cs, set_view(&t.cs));
            strs_filter(&out->strs, &t.strs, false);
        } else {
            set_add_set(&out->cs, set_view(&t.cs));
            for (size_t i = 0; i < t.strs.n; i++)
                vec_push(&out->strs, t.strs.p[i]);
            *strings |= k == OPND_STRINGS;
            if (count == 0 || out->cs.n > limit) {
                set_norm(&out->cs);
                limit = MAX(limit, 2 * out->cs.n);
            }
        }
        count++;
    }
    class_free(&t);
    if (p->err)
        return false;
    if (!eat(p, ']'))
        FAIL("Unterminated character class");
    set_norm(&out->cs);
    if (negate) {
        if (*strings)
            FAIL("Negated character class may contain strings");
        set_invert(&out->cs, 0x10FFFF);
    }
    return true;
}

/**
 * Parse a character class after '['; NULL with p->err set on error.
 * @param p (Parser*)
 * @return (Node*)
 */
static __attribute__((noinline)) Node* parse_class(Parser* p) {
    if (!p->sets)
        return parse_class_plain(p);
    ClassSet c = {0};
    bool strings;
    Node* nd = parse_class_set(p, &c, 0, &strings) ? class_node(p, &c) : NULL;
    class_free(&c);
    return nd;
}

/**
 * Counts capture groups and looks for named ones, without judging the syntax.
 * @param p (Parser*)
 * @return (void)
 */
static void prescan(Parser* p) {
    i64 count    = 1;
    int in_class = 0;
    for (size_t i = 0; i < p->n; i++) {
        switch (p->s[i]) {
        case '\\':
            i++;
            break;
        case '[':
            if (p->sets || !in_class)
                in_class++;
            break;
        case ']':
            if (in_class)
                in_class--;
            break;
        case '(':
            if (in_class)
                break;
            if (at(p, i + 1) != '?') {
                count++;
                break;
            }
            if (at(p, i + 2) == '<' && at(p, i + 3) != '=' && at(p, i + 3) != '!') {
                count++;
                p->named = true;
            }
            break;
        }
    }
    p->total_groups = count;
}

/**
 * After '<': GroupName without its opening bracket.
 * @param p (Parser*)
 * @return (NameEnt*)
 */
static NameEnt* parse_name(Parser* p) {
    VEC(u16) name   = {0};
    const char* err = NULL;
    for (;;) {
        if (cur(p) == END) {
            err = "Invalid capture group name";
            break;
        }
        u32 c = next_char(p, true);
        if (c == '\\') {
            if (!eat(p, 'u')) {
                err = "Invalid capture group name";
                break;
            }
            if (!unicode_escape(p, true, &c)) {
                err = "Invalid Unicode escape";
                break;
            }
        } else if (c == '>')
            break;
        bool ok = c == '$' || c == '_' ||
                  (name.n ? uc_id_continue(c) || c == 0x200C || c == 0x200D : uc_id_start(c));
        if (!ok) {
            err = "Invalid capture group name";
            break;
        }
        if (c >= 0x10000) {
            vec_push(&name, (u16)(0xD800 + ((c - 0x10000) >> 10)));
            c = 0xDC00 + ((c - 0x10000) & 0x3FF);
        }
        vec_push(&name, (u16)c);
    }
    if (!err && !name.n)
        err = "Invalid capture group name";
    NameEnt* e = NULL;
    if (err)
        p->err = err;
    else {
        Str key = {(const char*)name.p, 2 * name.n};
        e       = map_get(&p->names, key);
        if (!e) {
            e     = xcalloc(1, sizeof *e);
            e->id = (u32)p->ents.n;
            vec_push(&p->ents, e);
            map_set(&p->names, key, e);
            vec_push(&p->group_names, (GroupName){name.p, name.n});
            return e;
        }
    }
    vec_free(&name);
    return e;
}

static Node* parse_disjunction(Parser* p, int depth);

typedef enum { G_GROUP, G_CAPTURE, G_LOOK } GroupKind;

/**
 * Parse the flags of a (?i-ms: group into the parser and skip the colon.
 * @param p (Parser*)
 * @return (bool)
 */
static bool parse_group_flags(Parser* p) {
    bool off = false;
    u32 seen = 0;
    for (int c; (c = cur(p)) != ':'; p->i++) {
        if (c == '-') {
            if (off)
                FAIL("Multiple dashes in flag group");
            off = true;
            continue;
        }
        if (c != 'i' && c != 'm' && c != 's')
            FAIL("Invalid group");
        if (seen >> (c - 'a') & 1)
            FAIL("Repeated flag in flag group");
        seen |= 1u << (c - 'a');
        if (c == 'i')
            p->icase = !off;
        else if (c == 'm')
            p->multi = !off;
        else
            p->dotall = !off;
    }
    if (!seen)
        FAIL("Invalid flag group");
    p->i++;
    return true;
}

/**
 * After '('. Parses through the matching ')'. *quantifiable: whether a quantifier may follow.
 * @param p (Parser*)
 * @param depth (int)
 * @param quantifiable (bool*)
 * @return (Node*)
 */
static __attribute__((noinline)) Node* parse_group(Parser* p, int depth, bool* quantifiable) {
    if (depth > RE_MAX_NEST)
        FAIL(RE_ERR_TOO_LARGE);
    GroupKind kind = G_CAPTURE;
    bool neg = false, behind = false;
    bool icase = p->icase, multi = p->multi, dotall = p->dotall, backward = p->backward;
    bool named = false, duplicate = false;
    *quantifiable = true;
    if (eat(p, '?')) {
        int c = cur(p);
        kind  = G_GROUP;
        switch (c) {
        case ':':
            p->i++;
            break;
        case '=':
        case '!':
            p->i++;
            kind          = G_LOOK;
            neg           = c == '!';
            *quantifiable = !p->uni;
            break;
        case '<':
            p->i++;
            c = cur(p);
            if (c == '=' || c == '!') {
                p->i++;
                kind          = G_LOOK;
                neg           = c == '!';
                behind        = true;
                *quantifiable = false;
            } else {
                kind  = G_CAPTURE;
                named = true;
            }
            break;
        case '-':
        case 'i':
        case 'm':
        case 's':
            if (!parse_group_flags(p))
                return NULL;
            break;
        default:
            FAIL("Invalid group");
        }
    }
    u32 index = 0, cap_lo = p->ngroups;
    if (kind == G_CAPTURE) {
        if (p->ngroups > RE_MAX_CAPS)
            FAIL("Too many captures");
        index = p->ngroups++;
        if (named) {
            NameEnt* e = parse_name(p);
            if (!e)
                return NULL;
            duplicate = e->visible;
            if (!duplicate) {
                e->visible = true;
                vec_push(&p->scope, e);
            }
            vec_push(&e->groups, index);
        }
    }
    if (kind == G_LOOK)
        p->backward = behind;
    Node* body  = parse_disjunction(p, depth + 1);
    p->icase    = icase;
    p->multi    = multi;
    p->dotall   = dotall;
    p->backward = backward;
    if (p->err)
        return NULL;
    if (!eat(p, ')'))
        FAIL("Unterminated group");
    if (duplicate)
        FAIL("Duplicate capture group name");
    if (kind == G_GROUP)
        return body;
    Node* nd   = node_new(p, kind == G_LOOK ? N_LOOK : N_GROUP);
    nd->ch     = index;
    nd->neg    = neg;
    nd->behind = behind;
    nd->cap_lo = cap_lo;
    nd->cap_hi = p->ngroups;
    nd->kid    = body;
    set_height(p, nd);
    return nd;
}

/**
 * Consume digits and return their range without leading zeros; false when there are none.
 * @param p (Parser*)
 * @param from (size_t*)
 * @param to (size_t*)
 * @return (bool)
 */
static bool parse_decimal(Parser* p, size_t* from, size_t* to) {
    size_t s = p->i;
    while (ch_digit(cur(p)))
        p->i++;
    if (p->i == s)
        return false;
    *from = s;
    *to   = p->i;
    while (*from + 1 < *to && p->s[*from] == '0')
        ++*from;
    return true;
}

/**
 * Return the number written in from..to, or RE_INF from 2^31-1 up.
 * @param p (const Parser*)
 * @param from (size_t)
 * @param to (size_t)
 * @return (u32)
 */
static u32 decimal_value(const Parser* p, size_t from, size_t to) {
    u64 v = 0;
    for (size_t i = from; i < to; i++) {
        v = v * 10 + (p->s[i] - '0');
        if (v >= 0x7FFFFFFF)
            return RE_INF;
    }
    return (u32)v;
}

/**
 * At '{'. Position is unchanged when this is not a quantifier.
 * @param p (Parser*)
 * @param min (u32*)
 * @param max (u32*)
 * @param ordered (bool*)
 * @return (bool)
 */
static bool parse_interval(Parser* p, u32* min, u32* max, bool* ordered) {
    size_t start = p->i, a, b, c, d;
    p->i++;
    if (!parse_decimal(p, &a, &b))
        goto no;
    *min = *max = decimal_value(p, a, b);
    *ordered    = true;
    if (eat(p, ',')) {
        if (cur(p) == '}')
            *max = RE_INF;
        else {
            if (!parse_decimal(p, &c, &d))
                goto no;
            *max = decimal_value(p, c, d);
            if (b - a != d - c)
                *ordered = b - a < d - c;
            else
                for (size_t k = 0; k < b - a; k++)
                    if (p->s[a + k] != p->s[c + k]) {
                        *ordered = p->s[a + k] < p->s[c + k];
                        break;
                    }
        }
    }
    if (!eat(p, '}'))
        goto no;
    if (*min == RE_INF)
        *min = 0x7FFFFFFE;
    return true;
no:
    p->i = start;
    return false;
}

/**
 * At the first digit after the backslash.
 * @param p (Parser*)
 * @param index (u32*)
 * @return (bool)
 */
static bool parse_backref_index(Parser* p, u32* index) {
    size_t start = p->i;
    u32 v        = 0;
    while (ch_digit(cur(p))) {
        v = v * 10 + (u32)(cur(p) - '0');
        p->i++;
        if (v > RE_MAX_CAPS)
            break;
    }
    if (v < p->total_groups && v <= RE_MAX_CAPS) {
        *index = v;
        return true;
    }
    p->i = start;
    return false;
}

/**
 * Make the node of a \d \s \w class escape outside a class.
 * @param p (Parser*)
 * @param c (int)
 * @return (Node*)
 */
static Node* node_shorthand(Parser* p, int c) {
    ClassSet s = {0};
    add_shorthand(p, &s.cs, c);
    set_norm(&s.cs);
    if (p->icase)
        set_close(&s.cs, p->uni);
    Node* nd = node_set(p, set_view(&s.cs));
    class_free(&s);
    return nd;
}

/**
 * Parse a \p or \P escape in unicode mode.
 * @param p (Parser*)
 * @return (Node*)
 */
static Node* property_node(Parser* p) {
    p->i++;
    ClassSet s = {0};
    Node* nd   = NULL;
    if (property_escape(p, &s) == PROP_BAD)
        p->err = "Invalid property name";
    else {
        set_norm(&s.cs);
        if (p->icase)
            set_close(&s.cs, true);
        nd = class_node(p, &s);
    }
    class_free(&s);
    return nd;
}

/**
 * Parse a \k<name> reference, which may come before its group.
 * @param p (Parser*)
 * @return (Node*)
 */
static Node* named_backref(Parser* p) {
    p->i += 2;
    if (!eat(p, '<'))
        FAIL("Invalid named reference");
    NameEnt* e = parse_name(p);
    if (!e)
        return NULL;
    Node* nd  = node_new(p, N_BACKREF);
    nd->icase = p->icase;
    vec_push(&p->refs, (NameRef){nd, e});
    return nd;
}

/**
 * At a backslash.
 * @param p (Parser*)
 * @return (Node*)
 */
static __attribute__((noinline)) Node* parse_escape(Parser* p) {
    int c = at(p, p->i + 1);
    Node* nd;
    u32 ch;
    switch (c) {
    case END:
        FAIL("\\ at end of pattern");
    case 'b':
    case 'B':
        p->i += 2;
        nd        = node_new(p, N_WORDB);
        nd->neg   = c == 'B';
        nd->icase = p->icase;
        return nd;
    case 'd':
    case 'D':
    case 's':
    case 'S':
    case 'w':
    case 'W':
        p->i += 2;
        return node_shorthand(p, c);
    case 'p':
    case 'P':
        if (!p->uni)
            break;
        return property_node(p);
    case 'k':
        if (!p->uni && !p->named)
            break;
        return named_backref(p);
    case '1':
    case '2':
    case '3':
    case '4':
    case '5':
    case '6':
    case '7':
    case '8':
    case '9': {
        u32 index;
        p->i++;
        if (parse_backref_index(p, &index)) {
            nd        = node_new(p, N_BACKREF);
            nd->icase = p->icase;
            nd->ch    = 1;
            nd->refs  = copy32(p, &index, 1);
            return nd;
        }
        if (p->uni)
            FAIL("Invalid escape");
        p->i--;
        break;
    }
    }
    p->i++;
    return char_escape(p, false, &ch) ? node_char(p, ch, p->icase) : NULL;
}

/**
 * Is this a node that always consumes exactly one character?
 * @param nd (const Node*)
 * @return (bool)
 */
static bool one_char(const Node* nd) { return nd->type == N_CHAR || nd->type == N_SET; }

/**
 * Join alternatives; those that are all one character or set become a single set.
 * @param p (Parser*)
 * @param alts (NodeList)
 * @return (Node*)
 */
static __attribute__((noinline)) Node* merge_alternatives(Parser* p, NodeList alts) {
    bool empty = false;
    for (Node *k = alts.head, *prev = NULL; k; k = k->next) {
        if (k->type == N_EMPTY && empty) {
            prev->next = k->next;
            if (!k->next)
                alts.tail = prev;
        } else {
            empty |= k->type == N_EMPTY;
            prev = k;
        }
    }
    if (alts.head == alts.tail)
        return node_wrap(p, N_ALT, alts);
    for (Node* k = alts.head; k; k = k->next)
        if (!one_char(k))
            return node_wrap(p, N_ALT, alts);
    SetBuf b = {0};
    for (Node* k = alts.head; k; k = k->next) {
        if (k->type == N_SET)
            set_add_set(&b, *k->set);
        else if (!k->icase)
            set_add(&b, k->ch, k->ch);
        else {
            u32 o[RE_MAX_ORBIT];
            int n = re_orbit(k->ch, p->uni, o);
            for (int i = 0; i < n; i++)
                set_add(&b, o[i], o[i]);
        }
    }
    set_norm(&b);
    Node* nd = node_set(p, set_view(&b));
    vec_free(&b);
    return nd;
}

/**
 * Parse a quantifier if there is one and return nd, or a loop around it.
 * @param p (Parser*)
 * @param nd (Node*)
 * @param cap_lo (u32)
 * @param quantifiable (bool)
 * @return (Node*)
 */
static Node* parse_quantifier(Parser* p, Node* nd, u32 cap_lo, bool quantifiable) {
    u32 min, max;
    bool ordered = true;
    switch (cur(p)) {
    case '*':
        min = 0;
        max = RE_INF;
        p->i++;
        break;
    case '+':
        min = 1;
        max = RE_INF;
        p->i++;
        break;
    case '?':
        min = 0;
        max = 1;
        p->i++;
        break;
    case '{':
        if (parse_interval(p, &min, &max, &ordered)) {
            if (!ordered)
                FAIL("numbers out of order in {} quantifier");
            break;
        }
        if (p->uni)
            FAIL("Incomplete quantifier");
    default:
        return nd;
    }
    bool lazy = eat(p, '?');
    if (!quantifiable)
        FAIL("Invalid quantifier");
    if (min == 1 && max == 1)
        return nd;
    Node* loop   = node_new(p, N_LOOP);
    loop->min    = min;
    loop->max    = max;
    loop->lazy   = lazy;
    loop->cap_lo = cap_lo;
    loop->cap_hi = p->ngroups;
    loop->kid    = nd;
    set_height(p, loop);
    return loop;
}

/**
 * Parses up to ')' or the end of the pattern.
 * @param p (Parser*)
 * @param depth (int)
 * @return (Node*)
 */
static Node* parse_disjunction(Parser* p, int depth) {
    NodeList alts = {0}, seq = {0};
    size_t scope_disj = p->scope.n, scope_alt = p->scope.n;
    for (;;) {
        if (p->err)
            return NULL;
        int c = cur(p);
        if (c == END || c == ')')
            break;
        bool quantifiable = true;
        u32 cap_lo        = p->ngroups;
        Node* nd;
        switch (c) {
        case '|':
            p->i++;
            list_add(&alts, node_wrap(p, N_CAT, seq));
            seq = (NodeList){0};
            for (; scope_alt < p->scope.n; scope_alt++)
                p->scope.p[scope_alt]->visible = false;
            continue;
        case '*':
        case '+':
        case '?':
            FAIL("Nothing to repeat");
        case '^':
        case '$':
            p->i++;
            nd        = node_new(p, c == '^' ? N_BOL : N_EOL);
            nd->multi = p->multi;
            list_add(&seq, nd);
            continue;
        case '(':
            p->i++;
            nd = parse_group(p, depth, &quantifiable);
            break;
        case '[':
            p->i++;
            nd = parse_class(p);
            break;
        case '\\':
            nd = parse_escape(p);
            if (nd && nd->type == N_WORDB) {
                list_add(&seq, nd);
                continue;
            }
            break;
        case '.':
            p->i++;
            nd = node_set(p, p->dotall ? (CharSet){(const u32[]){0, 0x10FFFF}, 1} : re_set_dot);
            break;
        case '{': {
            u32 a, b;
            bool o;
            if (parse_interval(p, &a, &b, &o))
                FAIL("Nothing to repeat");
        }
        case '}':
        case ']':
            if (p->uni)
                FAIL("Lone quantifier brackets");
        default:
            nd = node_char(p, next_char(p, p->uni), p->icase);
        }
        if (p->err || !nd)
            return NULL;

        list_add(&seq, parse_quantifier(p, nd, cap_lo, quantifiable));
        if (p->err)
            return NULL;
    }
    for (size_t k = scope_disj; k < p->scope.n; k++)
        p->scope.p[k]->visible = true;
    list_add(&alts, node_wrap(p, N_CAT, seq));
    return merge_alternatives(p, alts);
}

/**
 * Parse a pattern into *out; false with out->err set. The caller frees arena and names.
 * @param out (Parsed*)
 * @param pat (const u16*)
 * @param n (size_t)
 * @param flags (int)
 * @return (bool)
 */
bool re_parse(Parsed* out, const u16* pat, size_t n, int flags) {
    memset(out, 0, sizeof *out);
    Parser ps = {.s       = pat,
                 .n       = n,
                 .arena   = &out->arena,
                 .uni     = flags & (RE_UNICODE | RE_SETS),
                 .sets    = flags & RE_SETS,
                 .icase   = flags & RE_ICASE,
                 .multi   = flags & RE_MULTILINE,
                 .dotall  = flags & RE_DOTALL,
                 .ngroups = 1},
           *p = &ps;
    prescan(p);
    out->root = parse_disjunction(p, 0);
    if (!p->err && p->i < p->n)
        p->err = "Unmatched ')'";
    for (size_t i = 0; i < p->refs.n && !p->err; i++) {
        NameRef r  = p->refs.p[i];
        NameEnt* e = r.name;
        if (!e->groups.n)
            p->err = "Invalid named capture referenced";
        else if (!e->refs)
            e->refs = copy32(p, e->groups.p, e->groups.n);
        r.node->ch   = (u32)e->groups.n;
        r.node->refs = e->refs;
    }
    if (!p->err && p->named) {
        out->names = xcalloc(p->ngroups, sizeof *out->names);
        for (size_t i = 0; i < p->ents.n; i++) {
            GroupName src = p->group_names.p[i];
            for (size_t k = 0; k < p->ents.p[i]->groups.n; k++) {
                GroupName* dst = &out->names[p->ents.p[i]->groups.p[k]];
                *dst           = (GroupName){xreallocarray(NULL, src.n, 2), src.n};
                memcpy(dst->p, src.p, 2 * src.n);
            }
        }
    }
    out->ncaps = p->ngroups;
    out->err   = p->err;
    for (size_t i = 0; i < p->ents.n; i++) {
        vec_free(&p->ents.p[i]->groups);
        free(p->ents.p[i]);
        free(p->group_names.p[i].p);
    }
    for (size_t i = 0; i < p->prop_cache.cap; i++) {
        if (!p->prop_cache.ents[i].used)
            continue;
        SetBuf* b = p->prop_cache.ents[i].val;
        vec_free(b);
        free(b);
    }
    map_free(&p->prop_cache);
    map_free(&p->names);
    vec_free(&p->ents);
    vec_free(&p->scope);
    vec_free(&p->group_names);
    vec_free(&p->refs);
    return !p->err;
}
