#ifndef SHELL_FILTER_INT_H
#define SHELL_FILTER_INT_H
#include "filter.h"
#include "regexp.h"

enum { LABELS = 16 };

enum {
    T_SCRIPT       = 1 << 0,
    T_IMAGE        = 1 << 1,
    T_STYLE        = 1 << 2,
    T_FETCH        = 1 << 3,
    T_FRAME        = 1 << 4,
    T_FONT         = 1 << 5,
    T_MEDIA        = 1 << 6,
    T_PING         = 1 << 7,
    T_SOCKET       = 1 << 8,
    T_OBJECT       = 1 << 9,
    T_OTHER        = 1 << 10,
    T_ANY          = (1 << 11) - 1,
    T_POPUP        = 1 << 11,
    T_PAGE         = 1 << 12,
    T_GENERIC_HIDE = 1 << 13,
    T_HIDE         = 1 << 14,
    T_OF_PAGE      = T_PAGE | T_GENERIC_HIDE | T_HIDE
};

enum {
    R_EXCEPT    = 1,
    R_IMPORTANT = 2,
    R_HOST      = 4,
    R_START     = 8,
    R_END       = 16,
    R_PLAIN     = 32,
    R_THIRD     = 64,
    R_FIRST     = 128,
    R_CASE      = 256,
    R_REGEX     = 512
};

typedef enum {
    K_BLOCK,
    K_REDIRECT,
    K_REDIRECT_RULE,
    K_PARAM,
    K_CSP,
    K_PERMISSIONS,
    K_CUT,
    K_REPLACE
} RuleKind;

typedef struct NetRule {
    u32 key;
    u32 pat;
    u32 dom;
    u32 more;
    u16 len, types, flags;
    u8 kind;
} NetRule;

typedef struct NetMore {
    u32 to, deny;
    u32 value;
    u32 re;
    u32 value_re;
} NetMore;

typedef struct FilterRegex {
    Regexp* re;
    bool slow;
} FilterRegex;

typedef struct HideRule {
    u32 host, sel;
} HideRule;

enum { HOST_COMMON, HOST_TOUCHED, HOST_NONE, HOST_FIRST };

#define SEL_EXCEPT 0x80000000u

struct Filters {
    VEC(char) pool;
    VEC(u32) doms;
    VEC(NetRule) rules;
    VEC(NetRule) bad;
    VEC(NetMore) more;
    VEC(FilterRegex) regs;
    VEC(HideRule) hide;
    u32* heads;
    u32 mask;
    bool acts;
    bool trusted;
    bool refuses;
};

u32 filter_host_hash(Str host);
u32 filter_pool_add(Filters* f, Str s, bool lower);
bool filter_next_part(Str* s, char sep, Str* out);
Str filter_regex_word(Str pattern);
u32 filter_regex_add(Filters* f, Str pattern, bool any_case);
bool filter_regex_matches(FilterRegex* r, Str text);
bool filter_network_add(Filters* f, Str line);

char filter_hide_marker(Str s, size_t* at, size_t* len);
bool filter_hide_add(Filters* f, Str hosts, Str sel, char kind);
void filter_hide_build(Filters* f);
bool filter_procedural(Str sel);
#endif
