#include "internal.h"
#include "simd.h"

enum { MAX_AHEAD = 12 };

typedef struct Head {
    u32 lat[8];
    bool high;
} Head;

typedef struct Heads {
    Head at[MAX_AHEAD];
    u32 n;
} Heads;

/**
 * Add a place where one of a set stands.
 * @param h (Heads*)
 * @param s (const RSet*)
 * @return (void)
 */
static void add_set(Heads* h, const RSet* s) {
    if (h->n == MAX_AHEAD)
        return;
    Head* to = &h->at[h->n++];
    memcpy(to->lat, s->lat, sizeof to->lat);
    to->high = s->n != 0;
}

/**
 * Add a place where a certain unit stands, or one that differs from it by a bit.
 * @param h (Heads*)
 * @param u (u32)
 * @param bit (u32) 0 for none
 * @return (void)
 */
static void add_unit(Heads* h, u32 u, u32 bit) {
    RSet s     = {0};
    u32 both[] = {u, u | bit};
    for (int i = 0; i < 2; i++)
        if (both[i] < 256)
            s.lat[both[i] >> 5] |= 1u << (both[i] & 31);
        else
            s.n = 1;
    add_set(h, &s);
}

/**
 * Follow the program for as long as there is one way to go, and note what it takes.
 * @param re (const Regexp*)
 * @param h (Heads*)
 * @return (void)
 */
static void find_heads(const Regexp* re, Heads* h) {
    const u32* code = re->code;
    for (u32 pc = 0; h->n < MAX_AHEAD;) {
        u32 arg         = code[pc] >> 8;
        const RSet* set = &re->sets[arg];
        switch ((enum Op)(code[pc] & 0xFF)) {
        case OP_SAVE:
        case OP_ZERO:
        case OP_BOL:
        case OP_MBOL:
        case OP_WORDB:
            pc++;
            break;
        case OP_CHAR:
            add_unit(h, arg, 0);
            pc++;
            break;
        case OP_BIT:
            add_unit(h, arg & 0xFFFF, 1u << (arg >> 16));
            pc++;
            break;
        case OP_STR:
            for (u32 i = 0; i < arg; i++)
                add_unit(h, ((const u16*)(code + pc + 1))[i], 0);
            pc += 1 + (arg + 1) / 2;
            break;
        case OP_SET:
            add_set(h, set);
            pc++;
            break;
        case OP_SETU:
            add_set(h, set);
            if (set->n)
                return;
            pc++;
            break;
        case OP_GREEDY:
        case OP_LAZY: {
            u32 min = code[pc + 1], max = code[pc + 2];
            bool pairs = code[pc + 4] & 1 && set->n;
            for (u32 i = 0; i < min && h->n < MAX_AHEAD; i++) {
                add_set(h, set);
                if (pairs)
                    return;
            }
            if (min != max)
                return;
            pc += 5;
            break;
        }
        default:
            return;
        }
    }
}

/**
 * Count the units up to 255 that can be at a place; those above count as one half of all.
 * @param h (const Head*)
 * @return (u32)
 */
static u32 choices(const Head* h) {
    u32 n = h->high ? 128 : 0;
    for (int i = 0; i < 8; i++)
        n += (u32)__builtin_popcount(h->lat[i]);
    return n;
}

/**
 * Choose the places that say most and note for each unit at which of them it can be.
 * @param re (Regexp*)
 * @param h (const Heads*)
 * @return (void)
 */
static void choose_heads(Regexp* re, const Heads* h) {
    u32 taken = 0;
    for (; re->nheads < MAX_HEADS && re->nheads < h->n; re->nheads++) {
        u32 best = 0, least = UINT32_MAX;
        for (u32 i = 0; i < h->n; i++)
            if (!(taken >> i & 1) && choices(&h->at[i]) < least) {
                best  = i;
                least = choices(&h->at[i]);
            }
        if (least > 200)
            break;
        u8 bit = (u8)(1 << re->nheads);
        taken |= 1u << best;
        re->head_at[re->nheads] = (u8)best;
        if (h->at[best].high)
            re->head_high |= bit;
        for (u32 c = 0; c < 256; c++)
            if (h->at[best].lat[c >> 5] >> (c & 31) & 1)
                re->head_map[c] |= bit;
    }
    re->head_all = (u8)((1 << re->nheads) - 1);
    for (u32 c = 0; c < 256; c++) {
        u8 bits = c == 255 ? re->head_map[c] | re->head_high : re->head_map[c];
        re->head_low[c & 15] |= bits;
        re->head_top[c >> 4] |= bits;
    }
}

/**
 * Return the set of which a match begins with all there are, so that it can only begin at the
 * first.
 * @param re (const Regexp*)
 * @return (const RSet*) the set, or NULL
 */
static const RSet* leading_run(const Regexp* re) {
    const u32* code = re->code;
    u32 pc          = 0;
    while ((code[pc] & 0xFF) == OP_SAVE)
        pc++;
    bool runs = (code[pc] & 0xFF) == OP_GREEDY && code[pc + 1] && code[pc + 2] == RE_INF;
    return runs && (code[pc + 4] & 3) == 2 ? &re->sets[code[pc] >> 8] : NULL;
}

/**
 * Work out what the search can tell from the input alone.
 * @param re (Regexp*) complete but for this
 * @param refers (bool) the pattern refers back to its groups
 * @return (void)
 */
void re_plan_search(Regexp* re, bool refers) {
    Heads h = {0};
    find_heads(re, &h);
    re->least = h.n;
    if (h.n > 1)
        choose_heads(re, &h);
    if (!refers)
        re->run = leading_run(re);
}
