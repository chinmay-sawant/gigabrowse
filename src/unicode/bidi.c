#include "unicode.h"
#include "tables.h"

enum { MAX_DEPTH = 125, MAX_BRACKETS = 63 };

#define SET(c) (1u << BC_##c)
#define IS(t, set) ((set) >> (t) & 1)
static const u32 INITIATOR = SET(LRI) | SET(RLI) | SET(FSI),
                 ISOLATE   = SET(LRI) | SET(RLI) | SET(FSI) | SET(PDI),
                 REMOVED   = SET(LRE) | SET(RLE) | SET(LRO) | SET(RLO) | SET(PDF) | SET(BN),
                 STRONG    = SET(L) | SET(R) | SET(AL),
                 NEUTRAL   = SET(B) | SET(S) | SET(WS) | SET(ON) | SET(LRI) | SET(RLI) | SET(FSI) |
                           SET(PDI);

typedef struct Para {
    u32 n;
    const u32* cp;
    const u8* orig;
    u8* type;
    u8* level;
    u32* match;
    u32* seq;
    u32* pair;
    u8 base;
} Para;

/**
 * Pair each isolate initiator with its PDI in match[] (BD9); n marks an unmatched one.
 * @param p (Para*)
 * @return (void)
 */
static void match_isolates(Para* p) {
    u32 open = p->n;
    for (u32 i = 0; i < p->n; i++) {
        if (IS(p->orig[i], INITIATOR)) {
            p->match[i] = open;
            open        = i;
        } else if (p->orig[i] == BC_PDI) {
            p->match[i] = open;
            if (open < p->n) {
                u32 outer      = p->match[open];
                p->match[open] = i;
                open           = outer;
            }
        }
    }
    while (open < p->n) {
        u32 outer      = p->match[open];
        p->match[open] = p->n;
        open           = outer;
    }
}

/**
 * P2, P3: level given by the first strong character in [i, end), skipping isolates.
 * @param p (const Para*)
 * @param i (u32)
 * @param end (u32)
 * @return (u8)
 */
static u8 first_strong(const Para* p, u32 i, u32 end) {
    for (; i < end; i++) {
        u8 t = p->orig[i];
        if (IS(t, STRONG))
            return t != BC_L;
        if (IS(t, INITIATOR))
            i = p->match[i];
    }
    return 0;
}

/**
 * Assign embedding levels and apply overrides (X1 to X8) into level[] and type[].
 * @param p (Para*)
 * @return (void)
 */
static void explicit_levels(Para* p) {
    struct {
        u8 level, override;
        bool isolate;
    } stack[MAX_DEPTH + 2] = {{p->base, BC_ON, false}};

    int top           = 0;
    u32 over_isolates = 0, over_embeddings = 0, valid_isolates = 0;
    for (u32 i = 0; i < p->n; i++) {
        u8 t       = p->orig[i];
        p->type[i] = t;
        if (IS(t, SET(LRE) | SET(RLE) | SET(LRO) | SET(RLO)) || IS(t, INITIATOR)) {
            bool isolate = IS(t, INITIATOR);
            p->level[i]  = stack[top].level;
            if (isolate && stack[top].override != BC_ON)
                p->type[i] = stack[top].override;
            bool rtl = t == BC_FSI ? first_strong(p, i + 1, p->match[i])
                                   : t == BC_RLE || t == BC_RLO || t == BC_RLI;
            int next = rtl ? (stack[top].level + 1) | 1 : (stack[top].level + 2) & ~1;
            if (next <= MAX_DEPTH && !over_isolates && !over_embeddings) {
                valid_isolates += isolate;
                top++;
                stack[top].level    = (u8)next;
                stack[top].override = t == BC_LRO ? BC_L : t == BC_RLO ? BC_R : BC_ON;
                stack[top].isolate  = isolate;
            } else if (isolate)
                over_isolates++;
            else if (!over_isolates)
                over_embeddings++;
            continue;
        }
        if (t == BC_PDI) {
            if (over_isolates)
                over_isolates--;
            else if (valid_isolates) {
                over_embeddings = 0;
                while (!stack[top].isolate)
                    top--;
                top--;
                valid_isolates--;
            }
        } else if (t == BC_PDF) {
            if (over_isolates) {
            } else if (over_embeddings)
                over_embeddings--;
            else if (!stack[top].isolate && top)
                top--;
        }
        p->level[i] = t == BC_B ? p->base : stack[top].level;
        if (!IS(t, REMOVED) && t != BC_B && stack[top].override != BC_ON)
            p->type[i] = stack[top].override;
    }
}

/**
 * Make a run of European terminators next to a European number part of it (W5).
 * @param p (Para*)
 * @param n (u32)
 * @return (void)
 */
static void resolve_terminators(Para* p, u32 n) {
    const u32* seq = p->seq;
    u8* type       = p->type;
    for (u32 k = 0; k < n;) {
        if (type[seq[k]] != BC_ET) {
            k++;
            continue;
        }
        u32 end = k;
        while (end < n && type[seq[end]] == BC_ET)
            end++;
        bool number = (k && type[seq[k - 1]] == BC_EN) || (end < n && type[seq[end]] == BC_EN);
        for (; k < end; k++)
            if (number)
                type[seq[k]] = BC_EN;
    }
}

/**
 * Resolve weak types of the n characters in seq[] (W1 to W7).
 * @param p (Para*)
 * @param n (u32)
 * @param sos (u8)
 * @return (void)
 */
static void resolve_weak(Para* p, u32 n, u8 sos) {
    const u32* seq = p->seq;
    u8* type       = p->type;
    u8 prev        = sos;
    for (u32 k = 0; k < n; k++) {
        u8* t = &type[seq[k]];
        if (*t == BC_NSM)
            *t = IS(prev, ISOLATE) ? BC_ON : prev;
        prev = *t;
    }
    u8 strong = sos;
    for (u32 k = 0; k < n; k++) {
        u8* t = &type[seq[k]];
        if (IS(*t, STRONG))
            strong = *t;
        if (*t == BC_EN && strong == BC_AL)
            *t = BC_AN;
        if (*t == BC_AL)
            *t = BC_R;
    }
    for (u32 k = 1; k + 1 < n; k++) {
        u8 *t = &type[seq[k]], a = type[seq[k - 1]], b = type[seq[k + 1]];
        if (a == b && ((*t == BC_ES && a == BC_EN) || (*t == BC_CS && (a == BC_EN || a == BC_AN))))
            *t = a;
    }
    resolve_terminators(p, n);
    strong = sos;
    for (u32 k = 0; k < n; k++) {
        u8* t = &type[seq[k]];
        if (IS(*t, SET(ES) | SET(ET) | SET(CS)))
            *t = BC_ON;
        if (IS(*t, STRONG))
            strong = *t;
        if (*t == BC_EN && strong == BC_L)
            *t = BC_L;
    }
}

/**
 * Look up a paired bracket: a the character, b its partner, c nonzero when it opens; or NULL.
 * @param cp (u32)
 * @return (const UcTriple*)
 */
static const UcTriple* find_bracket(u32 cp) {
    size_t lo = 0, hi = ARRAY_LEN(uc_brackets);
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (uc_brackets[mid].a == cp)
            return &uc_brackets[mid];
        if (uc_brackets[mid].a < cp)
            lo = mid + 1;
        else
            hi = mid;
    }
    return NULL;
}

/**
 * BD16. Fills pair[]; false when there are none.
 * @param p (Para*)
 * @param n (u32)
 * @return (bool)
 */
static bool find_pairs(Para* p, u32 n) {
    struct {
        u32 close, at;
    } stack[MAX_BRACKETS];

    int top  = 0;
    bool any = false;
    memset(p->pair, 0, n * sizeof *p->pair);
    for (u32 k = 0; k < n; k++) {
        if (p->type[p->seq[k]] != BC_ON || p->orig[p->seq[k]] != BC_ON)
            continue;
        u32 cp            = p->cp[p->seq[k]];
        const UcTriple* b = find_bracket(cp);
        if (!b)
            continue;
        if (b->c) {
            if (top == MAX_BRACKETS)
                return false;
            stack[top].close = b->b == 0x232A ? 0x3009 : b->b;
            stack[top++].at  = k;
            continue;
        }
        if (cp == 0x232A)
            cp = 0x3009;
        for (int j = top; j--;)
            if (stack[j].close == cp) {
                p->pair[stack[j].at] = k;
                top                  = j;
                any                  = true;
                break;
            }
    }
    return any;
}

/**
 * Direction a type counts as in N0 to N2: numbers are R. BC_ON when none.
 * @param t (u8)
 * @return (u8)
 */
static u8 direction(u8 t) {
    return t == BC_L ? BC_L : IS(t, SET(R) | SET(EN) | SET(AN)) ? BC_R : BC_ON;
}

/**
 * Give a bracket a direction, and the nonspacing marks that follow it too.
 * @param p (Para*)
 * @param n (u32)
 * @param k (u32)
 * @param dir (u8)
 * @return (void)
 */
static void set_bracket(Para* p, u32 n, u32 k, u8 dir) {
    p->type[p->seq[k]] = dir;
    while (++k < n && p->orig[p->seq[k]] == BC_NSM)
        p->type[p->seq[k]] = dir;
}

/**
 * Resolve bracket pairs of an isolating run sequence (N0).
 * @param p (Para*)
 * @param n (u32)
 * @param sos (u8)
 * @param embed (u8)
 * @return (void)
 */
static void resolve_brackets(Para* p, u32 n, u8 sos, u8 embed) {
    if (!find_pairs(p, n))
        return;
    u8 context = sos;
    for (u32 k = 0; k < n; k++) {
        u32 close = p->pair[k];
        if (close) {
            bool opposite = false;
            u8 dir        = BC_ON;
            for (u32 j = k + 1; j < close; j++) {
                u8 d = direction(p->type[p->seq[j]]);
                if (d == embed) {
                    dir = embed;
                    break;
                }
                opposite |= d != BC_ON;
            }
            if (dir == BC_ON && opposite)
                dir = context != embed ? context : embed;
            if (dir != BC_ON) {
                set_bracket(p, n, k, dir);
                set_bracket(p, n, close, dir);
            }
        }
        u8 d = direction(p->type[p->seq[k]]);
        if (d != BC_ON)
            context = d;
    }
}

/**
 * Resolve weak and neutral types of seq[0..n) and set its final levels (W1 to I2).
 * @param p (Para*)
 * @param n (u32)
 * @param sos (u8)
 * @param eos (u8)
 * @return (void)
 */
static void resolve_sequence(Para* p, u32 n, u8 sos, u8 eos) {
    u8 level = p->level[p->seq[0]], embed = level & 1 ? BC_R : BC_L;
    resolve_weak(p, n, sos);
    resolve_brackets(p, n, sos, embed);
    u8 before = sos;
    for (u32 k = 0; k < n;) {
        u8 t = p->type[p->seq[k]];
        if (!IS(t, NEUTRAL)) {
            before = direction(t);
            k++;
            continue;
        }
        u32 end = k;
        while (end < n && IS(p->type[p->seq[end]], NEUTRAL))
            end++;
        u8 after = end < n ? direction(p->type[p->seq[end]]) : eos;
        for (; k < end; k++)
            p->type[p->seq[k]] = before == after ? before : embed;
    }
    for (u32 k = 0; k < n; k++) {
        u8 t                = p->type[p->seq[k]];
        p->level[p->seq[k]] = (u8)(level + (level & 1   ? t != BC_R
                                            : t == BC_R ? 1
                                            : t == BC_L ? 0
                                                        : 2));
    }
}

/**
 * Return the first index from i on that rule X9 keeps, or n.
 * @param p (const Para*)
 * @param i (u32)
 * @return (u32)
 */
static u32 skip_removed(const Para* p, u32 i) {
    while (i < p->n && IS(p->orig[i], REMOVED))
        i++;
    return i;
}

/**
 * X10: gather each isolating run sequence and resolve it. Works on the levels X1-X8 assigned, kept
 * in `given`.
 * @param p (Para*)
 * @param given (const u8*)
 * @return (void)
 */
static void resolve_runs(Para* p, const u8* given) {
    u32 prev = p->n;
    for (u32 i = skip_removed(p, 0); i < p->n;) {
        u32 start = i;
        u8 level  = given[i];

        bool head = !(p->orig[i] == BC_PDI && p->match[i] < p->n);
        u32 last  = i;
        while (i < p->n && given[i] == level) {
            last = i;
            i    = skip_removed(p, i + 1);
        }
        if (head) {
            u32 n = 0, at = start;
            for (;;) {
                u32 end = at;
                while (at < p->n && given[at] == level) {
                    p->seq[n++] = end = at;
                    at                = skip_removed(p, at + 1);
                }
                if (!IS(p->orig[end], INITIATOR) || p->match[end] >= p->n) {
                    u8 follow = at < p->n && !IS(p->orig[end], INITIATOR) ? given[at] : p->base;
                    u8 lead   = prev < p->n ? given[prev] : p->base;
                    resolve_sequence(p, n, MAX(level, lead) & 1 ? BC_R : BC_L,
                                     MAX(level, follow) & 1 ? BC_R : BC_L);
                    break;
                }
                at = p->match[end];
            }
        }
        prev = last;
    }
}

/**
 * Reset trailing whitespace to the base level (L1) and give removed characters a level.
 * @param p (Para*)
 * @return (void)
 */
static void reset_whitespace(Para* p) {
    bool trailing = true;
    for (u32 i = p->n; i--;) {
        u8 t = p->orig[i];
        if (t == BC_B || t == BC_S)
            trailing = true;
        else if (!IS(t, SET(WS) | ISOLATE | REMOVED))
            trailing = false;
        if (trailing)
            p->level[i] = p->base;
    }
    for (u32 i = 0; i < p->n; i++)
        if (IS(p->orig[i], REMOVED))
            p->level[i] = i ? p->level[i - 1] : p->base;
}

/**
 * Fill levels with one level per byte and return the level of the first paragraph (UAX #9).
 * @param s (Str)
 * @param base (int)
 * @param levels (u8*)
 * @return (int)
 */
int uc_bidi_levels(Str s, int base, u8* levels) {
    if (!s.n)
        return base == 1;
    const char *q = s.p, *end = s.p + s.n;

    u32 seen = 0, count = 0;
    while (q < end) {
        count++;
        if ((u8)*q < 0x80) {
            q++;
            continue;
        }
        seen |= 1u << uc_char(utf8_next(&q, end))->bidi;
    }
    if (base != 1 && !(seen & (SET(R) | SET(AL) | SET(AN) | (REMOVED & ~SET(BN)) | ISOLATE))) {
        memset(levels, 0, s.n);
        return 0;
    }
    u32* words = xreallocarray(NULL, count, 5 * sizeof *words);
    u8* bytes  = xreallocarray(NULL, count, 4);
    u32 *cp = words, *at = words + count;
    u8 *orig = bytes, *level = bytes + count;
    q = s.p;
    for (u32 i = 0; i < count; i++) {
        at[i]   = (u32)(q - s.p);
        cp[i]   = utf8_next(&q, end);
        orig[i] = uc_char(cp[i])->bidi;
    }
    int result = -1;
    for (u32 from = 0; from < count;) {
        u32 to = from;
        while (to < count && orig[to] != BC_B)
            to++;
        if (to < count)
            to += cp[to] == '\r' && to + 1 < count && cp[to + 1] == '\n' ? 2 : 1;
        Para p    = {.n     = to - from,
                     .cp    = cp + from,
                     .orig  = orig + from,
                     .level = level + from,
                     .type  = bytes + 2 * (size_t)count,
                     .match = words + 2 * (size_t)count,
                     .seq   = words + 3 * (size_t)count,
                     .pair  = words + 4 * (size_t)count};
        u8* given = bytes + 3 * (size_t)count;
        match_isolates(&p);
        p.base = base < 0 ? first_strong(&p, 0, p.n) : base & 1;
        if (result < 0)
            result = p.base;
        explicit_levels(&p);
        memcpy(given, p.level, p.n);
        resolve_runs(&p, given);
        reset_whitespace(&p);
        from = to;
    }
    for (u32 i = 0; i < count; i++)
        memset(levels + at[i], level[i], (i + 1 < count ? at[i + 1] : s.n) - at[i]);
    free(words);
    free(bytes);
    return result;
}
