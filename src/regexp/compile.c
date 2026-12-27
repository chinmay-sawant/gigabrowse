#include "internal.h"

typedef struct Follow {
    First f;
    bool known;
} Follow;

typedef struct Compiler {
    Regexp* re;
    Arena* arena;
    VEC(u32) code;
    VEC(CharSet) sets;
    Map set_ids;
    VEC(First) firsts;
    size_t set_words;
    u32 nregs;
    bool uni, back;
    u16 run[256];
    const char* err;
} Compiler;

#define NOINLINE __attribute__((noinline))

/**
 * Add the first code units of the characters lo..hi to the summary.
 * @param f (First*)
 * @param lo (u32)
 * @param hi (u32)
 * @return (void)
 */
static void first_add(First* f, u32 lo, u32 hi) {
    for (u32 c = lo; c <= hi && c < 256; c++)
        f->lat[c >> 6] |= 1ull << (c & 63);
    if (hi >= 0x10000)
        f->hi |= 1ull << (0xD800 >> 10);
    if (hi < 256 || lo > 0xFFFF)
        return;
    u32 a = MAX(lo, 256) >> 10, b = MIN(hi, 0xFFFF) >> 10;
    f->hi |= (~0ull << a) & (~0ull >> (63 - b));
}

/**
 * Add all units of b to a.
 * @param a (First*)
 * @param b (const First*)
 * @return (void)
 */
static void first_or(First* a, const First* b) {
    for (int i = 0; i < 4; i++)
        a->lat[i] |= b->lat[i];
    a->hi |= b->hi;
}

/**
 * Tell whether no code unit is in both summaries.
 * @param a (const First*)
 * @param b (const First*)
 * @return (bool)
 */
static bool first_disjoint(const First* a, const First* b) {
    u64 x = a->hi & b->hi;
    for (int i = 0; i < 4; i++)
        x |= a->lat[i] & b->lat[i];
    return !x;
}

/**
 * Return in *f what a match of nd can begin with, in all case variants.
 * @param c (const Compiler*)
 * @param nd (const Node*)
 * @param f (First*)
 * @return (void)
 */
static void node_first(const Compiler* c, const Node* nd, First* f) {
    if (nd->type != N_CHAR) {
        *f = *nd->first;
        return;
    }
    memset(f, 0, sizeof *f);
    u32 o[RE_MAX_ORBIT] = {nd->ch};
    int n               = nd->icase ? re_orbit(nd->ch, c->uni, o) : 1;
    for (int i = 0; i < n; i++)
        first_add(f, o[i], o[i]);
}

/**
 * Fills nullable and first, bottom up.
 * @param c (Compiler*)
 * @param nd (Node*)
 * @return (void)
 */
static void analyze(Compiler* c, Node* nd) {
    if (nd->type == N_CHAR)
        return;
    First *f = nd->first = arena_new(c->arena, First), t;
    for (Node* k = nd->kid; k; k = k->next)
        analyze(c, k);
    switch ((NodeType)nd->type) {
    case N_CHAR:
        break;
    case N_SET:
        for (u32 i = 0; i < nd->set->n; i++)
            first_add(f, nd->set->r[2 * i], nd->set->r[2 * i + 1]);
        break;
    case N_EMPTY:
    case N_BOL:
    case N_EOL:
    case N_WORDB:
    case N_LOOK:
        nd->nullable = true;
        break;
    case N_BACKREF:
        nd->nullable = true;
        memset(f, 0xFF, sizeof *f);
        break;
    case N_CAT:
        nd->nullable = true;
        for (Node* k = nd->kid; k && nd->nullable; k = k->next) {
            node_first(c, k, &t);
            first_or(f, &t);
            nd->nullable = k->nullable;
        }
        break;
    case N_ALT:
        for (Node* k = nd->kid; k; k = k->next) {
            node_first(c, k, &t);
            first_or(f, &t);
            nd->nullable |= k->nullable;
        }
        break;
    case N_GROUP:
        node_first(c, nd->kid, f);
        nd->nullable = nd->kid->nullable;
        break;
    case N_LOOP:
        if (nd->max)
            node_first(c, nd->kid, f);
        nd->nullable = nd->min == 0 || nd->kid->nullable;
        break;
    }
}

/**
 * The follow set at the start of nd, given the one at its end.
 * @param c (const Compiler*)
 * @param nd (const Node*)
 * @param after (const Follow*)
 * @return (Follow)
 */
static Follow follow_before(const Compiler* c, const Node* nd, const Follow* after) {
    Follow r;
    node_first(c, nd, &r.f);
    r.known = true;
    if (nd->nullable) {
        first_or(&r.f, &after->f);
        r.known = after->known;
    }
    return r;
}

/**
 * Return the pc of the next word.
 * @param c (const Compiler*)
 * @return (u32)
 */
static u32 here(const Compiler* c) { return (u32)c->code.n; }

/**
 * Append one word; sets the error when the program is too large.
 * @param c (Compiler*)
 * @param w (u32)
 * @return (void)
 */
static void word(Compiler* c, u32 w) {
    if (c->code.n >= RE_MAX_CODE) {
        c->err = RE_ERR_TOO_LARGE;
        return;
    }
    vec_push(&c->code, w);
}

/**
 * Append an instruction and return its pc.
 * @param c (Compiler*)
 * @param op (enum Op)
 * @param arg (u32)
 * @return (u32)
 */
static u32 emit(Compiler* c, enum Op op, u32 arg) {
    u32 pc = here(c);
    word(c, op | arg << 8);
    return pc;
}

/**
 * Point the jump at pc to the current end of the code.
 * @param c (Compiler*)
 * @param pc (u32)
 * @return (void)
 */
static void patch(Compiler* c, u32 pc) {
    if (pc < c->code.n)
        c->code.p[pc] = (c->code.p[pc] & 0xFF) | here(c) << 8;
}

/**
 * Return the index of f in the table of summaries, reusing the last entry when equal.
 * @param c (Compiler*)
 * @param f (const First*)
 * @return (u32)
 */
static u32 first_id(Compiler* c, const First* f) {
    if (c->firsts.n > 1 && !memcmp(&vec_last(&c->firsts), f, sizeof *f))
        return (u32)c->firsts.n - 1;
    vec_push(&c->firsts, *f);
    return (u32)c->firsts.n - 1;
}

/**
 * Return the index of s in the table of sets; an equal set is stored once.
 * @param c (Compiler*)
 * @param s (CharSet)
 * @return (u32)
 */
static u32 set_id(Compiler* c, CharSet s) {
    Str key      = {(const char*)s.r, 8 * (size_t)s.n};
    uintptr_t id = (uintptr_t)map_get(&c->set_ids, key);
    if (id)
        return (u32)id - 1;
    u32* copy = arena_array(c->arena, u32, 2 * (size_t)s.n + 1);
    if (s.n)
        memcpy(copy, s.r, 8 * (size_t)s.n);
    c->set_words += 2 * (size_t)s.n;
    vec_push(&c->sets, (CharSet){copy, s.n});
    map_set(&c->set_ids, key, (void*)(uintptr_t)c->sets.n);
    return (u32)c->sets.n - 1;
}

/**
 * Must this set be read by code points? Only with u or v, and only if surrogates or astral
 * characters are in it: any other set gives the same answer for the single unit.
 * @param c (const Compiler*)
 * @param s (CharSet)
 * @return (bool)
 */
static bool set_by_cp(const Compiler* c, CharSet s) {
    if (!c->uni || !s.n)
        return false;
    if (s.r[2 * s.n - 1] >= 0x10000)
        return true;
    for (u32 i = s.n; i-- && s.r[2 * i + 1] >= 0xD800;)
        if (s.r[2 * i] <= 0xDFFF)
            return true;
    return false;
}

/**
 * Emit a match of one character of s, by unit or code point; an empty set always fails.
 * @param c (Compiler*)
 * @param s (CharSet)
 * @return (void)
 */
static NOINLINE void gen_set(Compiler* c, CharSet s) {
    if (!s.n) {
        emit(c, OP_FAIL, 0);
        return;
    }
    bool cp = set_by_cp(c, s);
    emit(c, cp ? c->back ? OP_SETU_B : OP_SETU : c->back ? OP_SET_B : OP_SET, set_id(c, s));
}

/**
 * The code units of a character that matches only itself; 0 if it needs anything more.
 * @param c (const Compiler*)
 * @param nd (const Node*)
 * @param out (u16[2])
 * @return (int)
 */
static int fixed_units(const Compiler* c, const Node* nd, u16 out[2]) {
    u32 o[RE_MAX_ORBIT], ch = nd->ch;
    if (nd->icase && re_orbit(ch, c->uni, o) > 1)
        return 0;
    if (c->uni && ch >= 0xD800 && ch <= 0xDFFF)
        return 0;
    if (ch < 0x10000) {
        out[0] = (u16)ch;
        return 1;
    }
    out[0] = (u16)(0xD800 + ((ch - 0x10000) >> 10));
    out[1] = (u16)(0xDC00 + ((ch - 0x10000) & 0x3FF));
    return 2;
}

/**
 * Return the characters nd (N_CHAR or N_SET) matches; buf backs a single character's set.
 * @param c (const Compiler*)
 * @param nd (const Node*)
 * @param buf (u32[2* RE_MAX_ORBIT])
 * @return (CharSet)
 */
static CharSet char_set(const Compiler* c, const Node* nd, u32 buf[2 * RE_MAX_ORBIT]) {
    if (nd->type == N_SET)
        return *nd->set;
    u32 o[RE_MAX_ORBIT] = {nd->ch}, w = 0;
    int n = nd->icase ? re_orbit(nd->ch, c->uni, o) : 1;
    for (int i = 0; i < n; i++) {
        buf[2 * i] = buf[2 * i + 1] = o[i];
        w++;
    }
    return (CharSet){buf, w};
}

/**
 * Emit a match of one character, by units, by one ignored bit or as a set of its variants.
 * @param c (Compiler*)
 * @param nd (const Node*)
 * @return (void)
 */
static NOINLINE void gen_char(Compiler* c, const Node* nd) {
    u16 u[2];
    u32 buf[2 * RE_MAX_ORBIT];
    int n = fixed_units(c, nd, u);
    if (n) {
        enum Op op = c->back ? OP_CHAR_B : OP_CHAR;
        for (int i = 0; i < n; i++)
            emit(c, op, u[c->back ? n - 1 - i : i]);
        return;
    }
    CharSet s = char_set(c, nd, buf);
    if (s.n == 2 && s.r[2] < 0x10000) {
        u32 diff = s.r[0] ^ s.r[2];
        if (!(diff & (diff - 1))) {
            emit(c, c->back ? OP_BIT_B : OP_BIT,
                 (s.r[0] & s.r[2]) | (u32)__builtin_ctz(diff) << 16);
            return;
        }
    }
    gen_set(c, s);
}

static void gen(Compiler* c, const Node* nd, const Follow* after);

/**
 * Emit n collected literal units as one instruction; nothing for 0.
 * @param c (Compiler*)
 * @param u (const u16*)
 * @param n (u32)
 * @return (void)
 */
static void flush_units(Compiler* c, const u16* u, u32 n) {
    if (n == 1)
        emit(c, OP_CHAR, u[0]);
    if (n < 2)
        return;
    emit(c, OP_STR, n);
    for (u32 i = 0; i < n; i += 2)
        word(c, u[i] | (i + 1 < n ? (u32)u[i + 1] << 16 : 0));
}

/**
 * Emit a sequence, reversed in a lookbehind, with runs of literal characters joined.
 * @param c (Compiler*)
 * @param nd (const Node*)
 * @param after (const Follow*)
 * @return (void)
 */
static NOINLINE void gen_cat(Compiler* c, const Node* nd, const Follow* after) {
    size_t n = 0;
    for (const Node* k = nd->kid; k; k = k->next)
        n++;
    const Node** kids = xreallocarray(NULL, n, sizeof *kids);
    size_t i          = 0;
    for (const Node* k = nd->kid; k; k = k->next)
        kids[i++] = k;
    if (c->back) {
        while (i-- && !c->err)
            gen(c, kids[i], after);
        free(kids);
        return;
    }
    Follow* fw = xreallocarray(NULL, n + 1, sizeof *fw);
    fw[n]      = *after;
    for (i = n; i--;)
        fw[i] = follow_before(c, kids[i], &fw[i + 1]);
    u16* run = c->run;
    u32 nrun = 0;
    for (i = 0; i < n && !c->err; i++) {
        int k = kids[i]->type == N_CHAR ? fixed_units(c, kids[i], run + nrun) : 0;
        nrun += (u32)k;
        if (k && nrun + 2 <= ARRAY_LEN(c->run))
            continue;
        flush_units(c, run, nrun);
        nrun = 0;
        if (!k)
            gen(c, kids[i], &fw[i + 1]);
    }
    flush_units(c, run, nrun);
    free(fw);
    free(kids);
}

/**
 * Emits the choice between entering `nd` (next instruction) and going elsewhere, preferring nd.
 * `other` is what the other branch can begin with. Returns the pc whose target is the other branch.
 * @param c (Compiler*)
 * @param nd (const Node*)
 * @param other (const Follow*)
 * @return (u32)
 */
static NOINLINE u32 gen_enter(Compiler* c, const Node* nd, const Follow* other) {
    First f;
    if (c->back || nd->nullable)
        return emit(c, OP_SPLIT, 0);
    node_first(c, nd, &f);
    u32 pc = emit(c, other->known && first_disjoint(&f, &other->f) ? OP_ONLY_IF : OP_SPLIT_IF, 0);
    word(c, first_id(c, &f));
    return pc;
}

/**
 * The same, preferring the other branch.
 * @param c (Compiler*)
 * @param nd (const Node*)
 * @param other (const Follow*)
 * @return (u32)
 */
static NOINLINE u32 gen_enter_lazy(Compiler* c, const Node* nd, const Follow* other) {
    if (c->back || !other->known)
        return emit(c, OP_SPLIT_LAZY, 0);
    u32 pc = emit(c, OP_LAZY_IF, 0);
    word(c, first_id(c, &other->f));
    return pc;
}

/**
 * Emit alternatives in order, each guarded by what the following ones can begin with.
 * @param c (Compiler*)
 * @param nd (const Node*)
 * @param after (const Follow*)
 * @return (void)
 */
static NOINLINE void gen_alt(Compiler* c, const Node* nd, const Follow* after) {
    size_t n = 0, i = 0;
    for (const Node* k = nd->kid; k; k = k->next)
        n++;
    const Node** kids = xreallocarray(NULL, n, sizeof *kids);
    Follow* rest      = xreallocarray(NULL, n, sizeof *rest);
    u32* ends         = xreallocarray(NULL, n, sizeof *ends);
    for (const Node* k = nd->kid; k; k = k->next)
        kids[i++] = k;
    memset(&rest[n - 1], 0, sizeof *rest);
    rest[n - 1].known = true;
    for (i = n - 1; i--;) {
        rest[i] = follow_before(c, kids[i + 1], after);
        first_or(&rest[i].f, &rest[i + 1].f);
        rest[i].known &= rest[i + 1].known;
    }
    for (i = 0; i < n && !c->err; i++) {
        if (i + 1 == n) {
            gen(c, kids[i], after);
            break;
        }
        u32 split = gen_enter(c, kids[i], &rest[i]);
        gen(c, kids[i], after);
        ends[i] = emit(c, OP_JMP, 0);
        patch(c, split);
    }
    for (i = 0; i + 1 < n && !c->err; i++)
        patch(c, ends[i]);
    free(ends);
    free(rest);
    free(kids);
}

/**
 * Emit a loop over a single character or set as one instruction, possessive if possible.
 * @param c (Compiler*)
 * @param nd (const Node*)
 * @param after (const Follow*)
 * @return (void)
 */
static NOINLINE void gen_char_loop(Compiler* c, const Node* nd, const Follow* after) {
    u32 buf[2 * RE_MAX_ORBIT];
    First f;
    CharSet s = char_set(c, nd->kid, buf);
    if (!s.n) {
        if (nd->min)
            emit(c, OP_FAIL, 0);
        return;
    }
    node_first(c, nd->kid, &f);
    bool possessive = nd->min == nd->max || (after->known && first_disjoint(&f, &after->f));
    emit(c, nd->lazy && !possessive ? OP_LAZY : OP_GREEDY, set_id(c, s));
    word(c, nd->min);
    word(c, nd->max);
    word(c, after->known ? first_id(c, &after->f) : 0);
    word(c, (u32)set_by_cp(c, s) | (u32)possessive << 1);
}

/**
 * A loop body is followed by itself as well.
 * @param c (const Compiler*)
 * @param kid (const Node*)
 * @param fw (Follow*)
 * @return (void)
 */
static NOINLINE void follow_loop(const Compiler* c, const Node* kid, Follow* fw) {
    First f;
    node_first(c, kid, &f);
    first_or(&fw->f, &f);
}

/**
 * Emit a quantified node, with a counter and an empty-iteration check only where needed.
 * @param c (Compiler*)
 * @param nd (const Node*)
 * @param after (const Follow*)
 * @return (void)
 */
static NOINLINE void gen_loop(Compiler* c, const Node* nd, const Follow* after) {
    const Node* kid = nd->kid;
    if (!nd->max)
        return;
    if ((kid->type == N_CHAR || kid->type == N_SET) && !c->back) {
        gen_char_loop(c, nd, after);
        return;
    }

    Follow* inner = xmalloc(sizeof *inner);
    *inner        = *after;
    if (nd->max > 1)
        follow_loop(c, kid, inner);
    u32 pos = kid->nullable ? c->nregs++ : RE_INF, start, skip = RE_INF;
    bool counted = !(nd->min == 0 && (nd->max == 1 || nd->max == RE_INF)) &&
                   !(nd->min == 1 && nd->max == RE_INF && !kid->nullable);
    u32 count = counted ? c->nregs++ : 0;
    if (counted)
        emit(c, OP_ZERO, count);
    start = here(c);
    if (!nd->min)
        skip = nd->lazy ? gen_enter_lazy(c, kid, after) : gen_enter(c, kid, after);
    u32 body = here(c);
    if (pos != RE_INF)
        emit(c, OP_SAVE, pos);
    if (nd->max > 1 && nd->cap_lo < nd->cap_hi) {
        emit(c, OP_CLEAR, 2 * nd->cap_lo);
        word(c, 2 * nd->cap_hi);
    }
    gen(c, kid, inner);
    if (counted) {
        emit(c, OP_LOOP, count);
        word(c, pos);
        word(c, nd->min);
        word(c, nd->max);
        word(c, body);
        word(c, nd->lazy);
    } else {
        if (pos != RE_INF)
            emit(c, OP_MOVED, pos);
        if (nd->min)
            skip = nd->lazy ? gen_enter_lazy(c, kid, after) : gen_enter(c, kid, after);
        if (nd->max > 1)
            emit(c, OP_JMP, start);
    }
    if (skip != RE_INF)
        patch(c, skip);
    free(inner);
}

/**
 * Emit a lookahead or lookbehind with its body matched in the right direction.
 * @param c (Compiler*)
 * @param nd (const Node*)
 * @return (void)
 */
static NOINLINE void gen_look(Compiler* c, const Node* nd) {
    static const Follow unknown;
    bool back = c->back;
    u32 reg   = c->nregs;
    c->nregs += 2;
    c->back = nd->behind;
    if (nd->neg) {
        emit(c, OP_NLOOK, reg);
        u32 target = here(c);
        word(c, 0);
        gen(c, nd->kid, &unknown);
        emit(c, OP_NLOOK_END, reg);
        if (!c->err)
            c->code.p[target] = here(c);
    } else {
        emit(c, OP_LOOK, reg);
        gen(c, nd->kid, &unknown);
        emit(c, OP_LOOK_END, reg);
        word(c, nd->cap_lo < nd->cap_hi);
    }
    c->back = back;
}

/**
 * Emit nd; after is what can follow it, used to avoid useless choices.
 * @param c (Compiler*)
 * @param nd (const Node*)
 * @param after (const Follow*)
 * @return (void)
 */
static void gen(Compiler* c, const Node* nd, const Follow* after) {
    if (c->err)
        return;
    switch ((NodeType)nd->type) {
    case N_EMPTY:
        break;
    case N_CHAR:
        gen_char(c, nd);
        break;
    case N_SET:
        gen_set(c, *nd->set);
        break;
    case N_CAT:
        gen_cat(c, nd, after);
        break;
    case N_ALT:
        gen_alt(c, nd, after);
        break;
    case N_GROUP:
        emit(c, OP_SAVE, 2 * nd->ch + c->back);
        gen(c, nd->kid, after);
        emit(c, OP_SAVE, 2 * nd->ch + !c->back);
        break;
    case N_LOOK:
        gen_look(c, nd);
        break;
    case N_LOOP:
        gen_loop(c, nd, after);
        break;
    case N_BOL:
        emit(c, nd->multi ? OP_MBOL : OP_BOL, 0);
        break;
    case N_EOL:
        emit(c, nd->multi ? OP_MEOL : OP_EOL, 0);
        break;
    case N_WORDB:
        emit(c, OP_WORDB, (u32)nd->neg | (u32)(nd->icase && c->uni) << 1);
        break;
    case N_BACKREF:
        emit(c, OP_BACKREF,
             (nd->icase ? REF_ICASE : 0) | (c->uni ? REF_UNICODE : 0) | (c->back ? REF_BACK : 0));
        word(c, nd->ch);
        for (u32 i = 0; i < nd->ch; i++)
            word(c, nd->refs[i]);
        break;
    }
}

/**
 * Tell whether every match of nd must start at the beginning of the input.
 * @param nd (const Node*)
 * @return (bool)
 */
static bool is_anchored(const Node* nd) {
    switch ((NodeType)nd->type) {
    case N_BOL:
        return !nd->multi;
    case N_CAT:
    case N_GROUP:
        return is_anchored(nd->kid);
    case N_ALT:
        for (const Node* k = nd->kid; k; k = k->next)
            if (!is_anchored(k))
                return false;
        return true;
    case N_LOOP:
        return nd->min > 0 && is_anchored(nd->kid);
    case N_LOOK:
        return !nd->neg && !nd->behind && is_anchored(nd->kid);
    default:
        return false;
    }
}

/**
 * Collects the literal text every match starts with. Returns false when it ends inside nd.
 * @param c (Compiler*)
 * @param nd (const Node*)
 * @return (bool)
 */
static bool collect_prefix(Compiler* c, const Node* nd) {
    Regexp* re = c->re;
    u16 u[2];
    switch ((NodeType)nd->type) {
    case N_EMPTY:
    case N_BOL:
    case N_EOL:
    case N_WORDB:
    case N_LOOK:
        return true;
    case N_CHAR: {
        int n = fixed_units(c, nd, u);
        if (!n || re->nprefix + 2 > ARRAY_LEN(re->prefix))
            return false;
        for (int i = 0; i < n; i++)
            re->prefix[re->nprefix++] = u[i];
        return true;
    }
    case N_CAT:
        for (const Node* k = nd->kid; k; k = k->next)
            if (!collect_prefix(c, k))
                return false;
        return true;
    case N_GROUP:
        return collect_prefix(c, nd->kid);
    case N_LOOP:
        if (nd->min)
            collect_prefix(c, nd->kid);
        return false;
    default:
        return false;
    }
}

/**
 * Turn the collected sets into Latin-1 bitmaps, ranges and, for large ones, BMP pages.
 * @param c (Compiler*)
 * @return (void)
 */
static void build_sets(Compiler* c) {
    Regexp* re = c->re;

    enum { PAGED_FROM = 6 };

    VEC(u8) paged = {0};

    struct {
        u32 (*p)[8];
        size_t n, cap;
    } bits = {0};

    size_t npaged = 0, w = 0;
    VEC(size_t) base = {0};
    re->nsets        = (u32)c->sets.n;
    re->sets         = xcalloc(c->sets.n + 1, sizeof *re->sets);
    re->set_words    = xreallocarray(NULL, c->set_words + 1, 4);
    for (u32 i = 0; i < re->nsets; i++) {
        CharSet s = c->sets.p[i];
        RSet* o   = &re->sets[i];
        for (u32 k = 0; k < s.n; k++)
            for (u32 ch = s.r[2 * k]; ch <= s.r[2 * k + 1] && ch < 256; ch++)
                o->lat[ch >> 5] |= 1u << (ch & 31);
        u32 from = 0;
        while (from < s.n && s.r[2 * from + 1] < 256)
            from++;
        o->r = re->set_words + w;
        o->n = s.n - from;
        if (o->n)
            memcpy(re->set_words + w, s.r + 2 * from, 8 * (size_t)o->n);
        w += 2 * (size_t)o->n;
        o->all  = s.n == 1 && s.r[0] == 0 && s.r[1] >= (c->uni ? 0x10FFFFu : 0xFFFFu);
        u32 bmp = 0;
        while (bmp < o->n && o->r[2 * bmp] < 0x10000)
            bmp++;
        vec_push(&paged, bmp >= PAGED_FROM);
        npaged += bmp >= PAGED_FROM;
    }
    re->set_pages = xcalloc(npaged + 1, 256);
    size_t pg     = 0;
    for (u32 i = 0; i < re->nsets; i++) {
        vec_push(&base, bits.n);
        if (!paged.p[i])
            continue;
        RSet* o   = &re->sets[i];
        u8* index = re->set_pages + 256 * pg++;
        o->page   = index;
        for (u32 page = 0, k = 0; page < 256; page++) {
            u32 b[8] = {0}, lo = page << 8, hi = lo + 255;
            while (k < o->n && o->r[2 * k + 1] < lo)
                k++;
            for (u32 j = k; j < o->n && o->r[2 * j] <= hi; j++)
                for (u32 ch = MAX(o->r[2 * j], lo); ch <= MIN(o->r[2 * j + 1], hi); ch++)
                    b[(ch & 255) >> 5] |= 1u << (ch & 31);
            size_t j = base.p[i];
            while (j < bits.n && memcmp(bits.p[j], b, sizeof b))
                j++;
            if (j == bits.n) {
                vec_reserve(&bits, bits.n + 1);
                memcpy(bits.p[bits.n++], b, sizeof b);
            }
            index[page] = (u8)(j - base.p[i]);
        }
    }
    re->set_bits = bits.p;
    for (u32 i = 0; i < re->nsets; i++)
        if (paged.p[i])
            re->sets[i].bits = (const u32(*)[8])(bits.p + base.p[i]);
    vec_free(&paged);
    vec_free(&base);
}

/**
 * Compile a UTF-16 pattern; NULL with a static message in *err on failure. See regexp.h.
 * @param pat (const u16*)
 * @param n (size_t)
 * @param flags (int)
 * @param err (const char**)
 * @return (Regexp*)
 */
Regexp* re_compile(const u16* pat, size_t n, int flags, const char** err) {
    Parsed ps;
    const char* dummy;
    if (!err)
        err = &dummy;
    *err = NULL;
    if ((flags & RE_UNICODE) && (flags & RE_SETS)) {
        *err = "Invalid regular expression flags";
        return NULL;
    }
    bool ok    = re_parse(&ps, pat, n, flags);
    Regexp* re = xcalloc(1, sizeof *re);
    re->flags  = flags;
    re->ncaps  = ps.ncaps;
    re->names  = ps.names;
    if (!ok) {
        *err = ps.err;
        goto fail;
    }

    Compiler cs = {.re    = re,
                   .arena = &ps.arena,
                   .uni   = flags & (RE_UNICODE | RE_SETS),
                   .nregs = 2 * ps.ncaps},
             *c = &cs;
    static const Follow unknown;
    vec_push(&c->firsts, (First){0});
    analyze(c, ps.root);
    gen(c, ps.root, &unknown);
    emit(c, OP_MATCH, 0);
    if (!c->err) {
        re->anchored = is_anchored(ps.root);
        collect_prefix(c, ps.root);
        re->has_first = !ps.root->nullable;
        node_first(c, ps.root, &re->first);
        re->first_map = xmalloc(256);
        for (u32 i = 0; i < 256; i++)
            re->first_map[i] = first_has(&re->first, i);
        build_sets(c);
    }
    re->nregs   = c->nregs;
    re->code    = c->code.p;
    re->ncode   = (u32)c->code.n;
    re->firsts  = c->firsts.p;
    re->nfirsts = (u32)c->firsts.n;
    map_free(&c->set_ids);
    vec_free(&c->sets);
    if (!c->err) {
        arena_free(&ps.arena);
        return re;
    }
    *err = c->err;
fail:
    arena_free(&ps.arena);
    re_free(re);
    return NULL;
}

/**
 * Free a regexp; NULL is allowed.
 * @param re (Regexp*)
 * @return (void)
 */
void re_free(Regexp* re) {
    if (!re)
        return;
    if (re->names)
        for (u32 i = 0; i < re->ncaps; i++)
            free(re->names[i].p);
    free(re->names);
    free(re->code);
    free(re->sets);
    free(re->set_words);
    free(re->set_bits);
    free(re->set_pages);
    free(re->firsts);
    free(re->first_map);
    free(re->stack);
    free(re->regs);
    free(re);
}

/**
 * Return the number of capture groups including group 0.
 * @param re (const Regexp*)
 * @return (int)
 */
int re_ngroups(const Regexp* re) { return (int)re->ncaps; }

/**
 * Return the UTF-16 name of group i, owned by re, or NULL with *n = 0.
 * @param re (const Regexp*)
 * @param i (int)
 * @param n (size_t*)
 * @return (const u16*)
 */
const u16* re_group_name(const Regexp* re, int i, size_t* n) {
    if (!re->names || i < 0 || (u32)i >= re->ncaps || !re->names[i].p) {
        if (n)
            *n = 0;
        return NULL;
    }
    if (n)
        *n = re->names[i].n;
    return re->names[i].p;
}
