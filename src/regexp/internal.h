#ifndef REGEXP_INTERNAL_H
#define REGEXP_INTERNAL_H
#include "regexp.h"

#define RE_INF 0xFFFFFFFFu

enum {
    RE_MAX_CAPS      = 32767,
    RE_MAX_NEST      = 1000,
    RE_MAX_NODES     = 3 << 20,
    RE_MAX_CODE      = 1 << 23,
    RE_MAX_SET_WORDS = 24 << 20,
};

#define RE_ERR_TOO_LARGE "Regular expression too large"

/**
 * Tell whether c is a high (leading) surrogate.
 * @param c (u32)
 * @return (bool)
 */
static inline bool is_lead(u32 c) { return (c & 0xFFFFFC00u) == 0xD800; }

/**
 * Tell whether c is a low (trailing) surrogate.
 * @param c (u32)
 * @return (bool)
 */
static inline bool is_trail(u32 c) { return (c & 0xFFFFFC00u) == 0xDC00; }

/**
 * Combine a surrogate pair into its code point.
 * @param hi (u32)
 * @param lo (u32)
 * @return (u32)
 */
static inline u32 join_pair(u32 hi, u32 lo) {
    return 0x10000 + ((hi - 0xD800) << 10) + (lo - 0xDC00);
}

typedef struct CharSet {
    const u32* r;
    u32 n;
} CharSet;

typedef VEC(u32) SetBuf;
void set_add(SetBuf* b, u32 lo, u32 hi);
void set_add_set(SetBuf* b, CharSet s);
void set_norm(SetBuf* b);
void set_invert(SetBuf* b, u32 max);
void set_close(SetBuf* b, bool unicode);
void set_intersect(SetBuf* b, CharSet s);
void set_subtract(SetBuf* b, CharSet s);
bool set_has(CharSet s, u32 c);

/**
 * Return the ranges of a set under construction; valid until b changes.
 * @param b (const SetBuf*)
 * @return (CharSet)
 */
static inline CharSet set_view(const SetBuf* b) { return (CharSet){b->p, (u32)(b->n / 2)}; }

u32 re_canon(u32 c, bool unicode);

enum { RE_MAX_ORBIT = 8 };

int re_orbit(u32 c, bool unicode, u32 out[RE_MAX_ORBIT]);
extern const CharSet re_set_digit, re_set_space, re_set_word, re_set_word_fold, re_set_dot;

typedef struct First {
    u64 lat[4];
    u64 hi;
} First;

/**
 * Tell whether a match may begin with code unit u; false is certain, true is not.
 * @param f (const First*)
 * @param u (u32)
 * @return (bool)
 */
static inline bool first_has(const First* f, u32 u) {
    return u < 256 ? f->lat[u >> 6] >> (u & 63) & 1 : f->hi >> (u >> 10) & 1;
}

typedef enum {
    N_EMPTY,
    N_CHAR,
    N_SET,
    N_CAT,
    N_ALT,
    N_GROUP,
    N_LOOK,
    N_LOOP,
    N_BOL,
    N_EOL,
    N_WORDB,
    N_BACKREF
} NodeType;
typedef struct Node Node;

struct Node {
    u8 type;
    bool icase;
    bool neg;
    bool behind;
    bool multi;
    bool lazy;
    bool nullable;
    u16 height;
    u32 ch;
    u32 min, max;
    u32 cap_lo, cap_hi;
    const CharSet* set;
    const u32* refs;
    First* first;
    Node *kid, *next;
};

typedef struct GroupName {
    u16* p;
    size_t n;
} GroupName;

typedef struct Parsed {
    Arena arena;
    Node* root;
    u32 ncaps;
    GroupName* names;
    const char* err;
} Parsed;

bool re_parse(Parsed* out, const u16* pat, size_t n, int flags);

typedef struct RSet {
    u32 lat[8];
    const u32* r;
    u32 n;
    const u8* page;
    const u32 (*bits)[8];
    bool all;
} RSet;

void re_plan_search(Regexp* re, bool refers);

enum Op {
    OP_FAIL,
    OP_MATCH,
    OP_CHAR,
    OP_CHAR_B,
    OP_BIT,
    OP_BIT_B,
    OP_STR,
    OP_SET,
    OP_SET_B,
    OP_SETU,
    OP_SETU_B,
    OP_GREEDY,
    OP_LAZY,
    OP_JMP,
    OP_SPLIT,
    OP_SPLIT_LAZY,
    OP_SPLIT_IF,
    OP_ONLY_IF,
    OP_LAZY_IF,
    OP_SAVE,
    OP_ZERO,
    OP_CLEAR,
    OP_MOVED,
    OP_LOOP,
    OP_LOOK,
    OP_LOOK_END,
    OP_NLOOK,
    OP_NLOOK_END,
    OP_BOL,
    OP_EOL,
    OP_MBOL,
    OP_MEOL,
    OP_WORDB,
    OP_BACKREF,
};

enum { REF_ICASE = 1, REF_UNICODE = 2, REF_BACK = 4 };

enum { MAX_HEADS = 3 };

struct Regexp {
    int flags;
    u32 ncaps, nregs;
    GroupName* names;
    u32* code;
    u32 ncode;
    RSet* sets;
    u32 nsets;
    u32* set_words;
    u32 (*set_bits)[8];
    u8* set_pages;
    First* firsts;
    u32 nfirsts;
    bool anchored;
    bool has_first;
    First first;
    u8* first_map;
    u16 prefix[16];
    u32 nprefix;
    u8 nheads, head_at[MAX_HEADS], head_all, head_high;
    u8 head_map[256], head_low[16], head_top[16];
    u32 least;
    const RSet* run;
    u32* stack;
    size_t stack_cap;
    i32* regs;
};
#endif
