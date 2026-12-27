#include "complex.h"
#include "ucd_tables.h"
#include "unicode.h"

/**
 * Return the value of cp in a sorted range table, or def.
 * @param t (const UcdRange*)
 * @param n (int)
 * @param cp (u32)
 * @param def (u16)
 * @return (u16)
 */
static u16 range_get(const UcdRange* t, int n, u32 cp, u16 def) {
    int lo = 0, hi = n;
    while (lo < hi) {
        int m = (lo + hi) / 2;
        if (cp < t[m].lo)
            hi = m;
        else if (cp > t[m].hi)
            lo = m + 1;
        else
            return t[m].v;
    }
    return def;
}

/**
 * Return the Indic syllabic category << 8 | positional category of cp; 0 for most others.
 * @param cp (u32)
 * @return (u16)
 */
u16 ucd_indic(u32 cp) {
    return cp < 0x900 && cp != 0xA0 && cp != 0xD7 && cp != 0x2D
               ? 0
               : range_get(ucd_indic_tab, ucd_indic_tab_n, cp, 0);
}

/**
 * Set the mask of each glyph to its joining form: isolated, final, medial or initial.
 * @param b (GBuf*)
 * @return (void)
 */
void arabic_join(GBuf* b) {
    int prev        = -1;
    bool prev_joins = false, prev_joined = false;
    u8 pt = 'U';
    for (int i = 0; i <= b->n; i++) {
        u8 t = i < b->n ? uc_joining_type(b->g[i].cp) : 'U';
        if (t == 'T')
            continue;
        bool conn = prev_joins && (t == 'D' || t == 'R' || t == 'C');
        if (prev >= 0 && pt != 'U' && pt != 'C')
            b->g[prev].mask |= prev_joined ? (conn ? FM_MEDI : FM_FINA) : conn ? FM_INIT : FM_ISOL;
        prev = i, pt = t, prev_joined = conn;
        prev_joins = t == 'D' || t == 'L' || t == 'C';
    }
}

/**
 * Split Thai and Lao SARA AM and move its NIKHAHIT below the tone marks.
 * @param b (GBuf*)
 * @return (void)
 */
void thai_preprocess(GBuf* b) {
    for (int i = 0; i < b->n; i++) {
        u32 cp = b->g[i].cp;
        if (cp != 0x0E33 && cp != 0x0EB3)
            continue;
        u32 lao = cp & 0x80;
        gbuf_insert(b, i, 1);
        b->g[i]    = b->g[i + 1];
        b->g[i].cp = 0x0E4D + lao, b->g[i + 1].cp = 0x0E32 + lao;

        int j = i;
        while (j > 0) {
            u32 p = b->g[j - 1].cp & ~0x80u;
            if (!((p >= 0x0E34 && p <= 0x0E37) || (p >= 0x0E47 && p <= 0x0E4E) || p == 0x0E31))
                break;
            GInfo t     = b->g[j];
            b->g[j]     = b->g[j - 1];
            b->g[j - 1] = t;
            j--;
        }
        if (j != i)
            gbuf_merge(b, MAX(j - 1, 0), i + 2);
        i++;
    }
}

enum { X, C, V, N, H, ZWNJ, ZWJ, M, SM, A, PLACE, DOTTED, REPHA, RA, CM, SYMBOL, CS };

enum {
    P_START,
    P_REPH,
    P_PRE_M,
    P_PRE_C,
    P_BASE,
    P_AFTER_MAIN,
    P_ABOVE,
    P_BEFORE_SUB,
    P_BELOW,
    P_AFTER_SUB,
    P_BEFORE_POST,
    P_POST,
    P_AFTER_POST,
    P_FINAL,
    P_SMVD,
    P_END
};

#define DEVA TAG('D', 'e', 'v', 'a')
#define BENG TAG('B', 'e', 'n', 'g')
#define GURU TAG('G', 'u', 'r', 'u')
#define GUJR TAG('G', 'u', 'j', 'r')
#define ORYA TAG('O', 'r', 'y', 'a')
#define TAML TAG('T', 'a', 'm', 'l')
#define TELU TAG('T', 'e', 'l', 'u')
#define KNDA TAG('K', 'n', 'd', 'a')
#define MLYM TAG('M', 'l', 'y', 'm')

typedef struct IndicConf {
    u32 script, block;
    u8 reph_pos;

    enum { REPH_IMPLICIT, REPH_EXPLICIT, REPH_LOG } reph;

    bool blwf_pre;
} IndicConf;

static const IndicConf indic_conf[] = {
    {DEVA, 0x0900, P_BEFORE_POST, REPH_IMPLICIT, true},
    {BENG, 0x0980, P_AFTER_SUB, REPH_IMPLICIT, true},
    {GURU, 0x0A00, P_BEFORE_SUB, REPH_IMPLICIT, true},
    {GUJR, 0x0A80, P_BEFORE_POST, REPH_IMPLICIT, true},
    {ORYA, 0x0B00, P_AFTER_MAIN, REPH_IMPLICIT, true},
    {TAML, 0x0B80, P_AFTER_POST, REPH_IMPLICIT, true},
    {TELU, 0x0C00, P_AFTER_POST, REPH_EXPLICIT, false},
    {KNDA, 0x0C80, P_AFTER_POST, REPH_IMPLICIT, false},
    {MLYM, 0x0D00, P_AFTER_MAIN, REPH_LOG, true},
};

/**
 * Return the shaping parameters of an Indic script; those of Devanagari when unknown.
 * @param script (u32)
 * @return (const IndicConf*)
 */
static const IndicConf* conf_for(u32 script) {
    for (size_t i = 0; i < ARRAY_LEN(indic_conf); i++)
        if (indic_conf[i].script == script)
            return &indic_conf[i];
    return &indic_conf[0];
}

/**
 * Return the category of cp for the Indic syllable parser.
 * @param cp (u32)
 * @return (u8)
 */
static u8 indic_cat(u32 cp) {
    if (cp == 0x200C)
        return ZWNJ;
    if (cp == 0x200D)
        return ZWJ;
    if (cp == 0x25CC)
        return DOTTED;
    if (cp == 0xA0 || cp == 0xD7 || cp == 0x2D || (cp >= 0x2010 && cp <= 0x2015))
        return PLACE;
    if (cp == 0x09F0 || (cp >= 0x0900 && cp < 0x0D80 && (cp & 0x7F) == 0x30))
        return RA;
    switch (ucd_indic(cp) >> 8) {
    case ISC_CONSONANT:
    case ISC_CONSONANT_DEAD:
        return C;
    case ISC_CONSONANT_WITH_STACKER:
        return CS;
    case ISC_CONSONANT_MEDIAL:
    case ISC_CONSONANT_SUBJOINED:
        return CM;
    case ISC_CONSONANT_PRECEDING_REPHA:
        return REPHA;
    case ISC_CONSONANT_PLACEHOLDER:
    case ISC_NUMBER:
        return PLACE;
    case ISC_NUKTA:
        return N;
    case ISC_VIRAMA:
        return H;
    case ISC_VOWEL_INDEPENDENT:
        return V;
    case ISC_VOWEL_DEPENDENT:
        return M;
    case ISC_BINDU:
    case ISC_VISARGA:
    case ISC_SYLLABLE_MODIFIER:
    case ISC_GEMINATION_MARK:
    case ISC_TONE_MARK:
        return SM;
    case ISC_CANTILLATION_MARK:
        return A;
    case ISC_AVAGRAHA:
        return SYMBOL;
    }
    return X;
}

/**
 * Return the position class of a dependent vowel in a script.
 * @param cp (u32)
 * @param script (u32)
 * @return (u8)
 */
static u8 matra_pos(u32 cp, u32 script) {
    switch (ucd_indic(cp) & 0xFF) {
    case IPC_LEFT:
        return P_PRE_M;
    case IPC_RIGHT:
    case IPC_TOP_AND_RIGHT:
    case IPC_BOTTOM_AND_RIGHT:
    case IPC_LEFT_AND_RIGHT:
        if (script == DEVA)
            return P_AFTER_SUB;
        if (script == TELU)
            return cp <= 0x0C42 ? P_BEFORE_SUB : P_AFTER_SUB;
        if (script == KNDA)
            return cp < 0x0CC3 || cp > 0x0CD6 ? P_BEFORE_SUB : P_AFTER_SUB;
        return P_AFTER_POST;
    case IPC_TOP:
        if (script == GURU)
            return P_AFTER_POST;
        if (script == ORYA)
            return P_AFTER_MAIN;
        return script == TELU || script == KNDA ? P_BEFORE_SUB : P_AFTER_SUB;
    case IPC_BOTTOM:
    case IPC_TOP_AND_BOTTOM:
        if (script == TELU || script == KNDA)
            return P_BEFORE_SUB;
        return script == DEVA || script == BENG || script == ORYA ? P_AFTER_SUB : P_AFTER_POST;
    }
    return P_AFTER_SUB;
}

/**
 * Tell whether a glyph is a ZWJ or ZWNJ that is not part of a ligature.
 * @param g (const GInfo*)
 * @return (bool)
 */
static bool is_joiner(const GInfo* g) {
    return !(g->flags & GF_LIGATED) && (g->cat == ZWJ || g->cat == ZWNJ);
}

/**
 * Tell whether a glyph is a halant that is not part of a ligature.
 * @param g (const GInfo*)
 * @return (bool)
 */
static bool is_halant(const GInfo* g) { return !(g->flags & GF_LIGATED) && g->cat == H; }

/**
 * Tell whether a glyph can serve as a base, unless it is part of a ligature.
 * @param g (const GInfo*)
 * @return (bool)
 */
static bool is_cons(const GInfo* g) {
    return !(g->flags & GF_LIGATED) && (1u << g->cat & (1u << C | 1u << CS | 1u << RA | 1u << CM |
                                                        1u << V | 1u << PLACE | 1u << DOTTED));
}

/**
 * Tell whether a ligature substitution made the glyph and nothing split it since.
 * @param g (const GInfo*)
 * @return (bool)
 */
static bool formed_ligature(const GInfo* g) {
    return (g->flags & (GF_LIGATED | GF_MULT)) == GF_LIGATED;
}

/**
 * Greedy syllable parser over categories; returns the end, sets *broken when there is no base.
 * @param g (const GInfo*)
 * @param i (int)
 * @param n (int)
 * @param broken (bool*)
 * @return (int)
 */
static int indic_syllable(const GInfo* g, int i, int n, bool* broken) {
#define AT(k, c) ((k) < n && g[k].cat == (c))
#define CONS(k) (AT(k, C) || AT(k, RA))
    int k   = i;
    *broken = false;
    if (AT(k, SYMBOL)) {
        k++;
        if (AT(k, N))
            k++;
        while (AT(k, SM) || AT(k, A))
            k++;
        return k;
    }
    bool vowel = false;
    if (AT(k, REPHA) || AT(k, CS))
        k++;
    if (AT(k, RA) && AT(k + 1, H) && (AT(k + 2, V) || AT(k + 2, DOTTED)))
        k += 2;
    if (AT(k, V))
        k++, vowel = true;
    else if (CONS(k) || AT(k, PLACE) || AT(k, DOTTED))
        k++;
    else if (g[i].cat == X)
        return i + 1;
    else if (AT(k, ZWJ) || AT(k, ZWNJ))
        return i + 1;
    else
        *broken = true;
    int from = k;
    if (vowel && AT(k, ZWJ))
        return k + 1;
    if (!vowel && AT(k, ZWJ) && !AT(k + 1, H))
        k++;
    for (int q = 0; q < 2 && AT(k, N); q++)
        k++;
    for (int rep = 0; rep < 5; rep++) {
        int j = k;
        if (AT(j, ZWJ) || AT(j, ZWNJ))
            j++;
        if (!AT(j, H))
            break;
        j++;
        if (AT(j, ZWJ)) {
            j++;
            if (AT(j, N))
                j++;
        }
        if (!CONS(j))
            break;
        j++;
        if (AT(j, ZWJ) && !AT(j + 1, H))
            j++;
        for (int q = 0; q < 2 && AT(j, N); q++)
            j++;
        k = j;
    }
    if (AT(k, CM))
        k++;
    int j = k;
    if (AT(j, ZWJ) || AT(j, ZWNJ))
        j++;
    if (AT(j, H)) {
        k = j + 1;
        if (AT(k, ZWJ)) {
            k++;
            if (AT(k, N))
                k++;
        } else if (AT(k, ZWNJ))
            k++;
    } else
        for (int rep = 0; rep < 4; rep++) {
            j = k;
            while (AT(j, ZWJ) || AT(j, ZWNJ))
                j++;
            if (!AT(j, M))
                break;
            k = j + 1;
            if (AT(k, N))
                k++;
            if (AT(k, H))
                k++;
        }
    j = k;
    if (AT(j, ZWJ) || AT(j, ZWNJ))
        j++;
    if (AT(j, SM)) {
        k = j + 1;
        while (AT(k, SM))
            k++;
        if (AT(k, ZWNJ))
            k++;
    }
    while (AT(k, A))
        k++;
    if (*broken && k == from) {
        *broken = false;
        return MAX(k, i + 1);
    }
    return MAX(k, i + 1);
#undef AT
#undef CONS
}

/**
 * Tell whether the features of mask would substitute the n glyphs.
 * @param b (const GBuf*)
 * @param p (const IndicPlan*)
 * @param mask (u32)
 * @param gids (const u32*)
 * @param n (int)
 * @return (bool)
 */
static bool would(const GBuf* b, const IndicPlan* p, u32 mask, const u32* gids, int n) {
    return p->have & mask && ot_would_substitute(b->f, p->gsub, mask, gids, n, !p->old_spec);
}

/**
 * Return whether the font has a below-base or post-base form of a consonant.
 * @param b (GBuf*)
 * @param p (const IndicPlan*)
 * @param gid (u32)
 * @param virama (u32)
 * @return (u8)
 */
static u8 consonant_pos(GBuf* b, const IndicPlan* p, u32 gid, u32 virama) {
    u32 v[3] = {virama, gid, virama};
    if (!virama)
        return P_BASE;
    if (would(b, p, FM_BLWF, v, 2) || would(b, p, FM_BLWF, v + 1, 2) ||
        would(b, p, FM_VATU, v, 2) || would(b, p, FM_VATU, v + 1, 2))
        return P_BELOW;
    if (would(b, p, FM_PSTF, v, 2) || would(b, p, FM_PSTF, v + 1, 2))
        return P_POST;
    if (would(b, p, FM_PREF, v, 2) || would(b, p, FM_PREF, v + 1, 2))
        return P_POST;
    return P_BASE;
}

/**
 * Move one glyph from index from to index to, shifting those between.
 * @param b (GBuf*)
 * @param from (int)
 * @param to (int)
 * @return (void)
 */
static void move_glyph(GBuf* b, int from, int to) {
    GInfo t = b->g[from];
    if (from < to)
        memmove(b->g + from, b->g + from + 1, sizeof(GInfo) * (size_t)(to - from));
    else
        memmove(b->g + to + 1, b->g + to, sizeof(GInfo) * (size_t)(from - to));
    b->g[to] = t;
}

/**
 * Return the index behind a reph and its joiners at the start of a syllable, else start.
 * @param b (GBuf*)
 * @param p (const IndicPlan*)
 * @param cf (const IndicConf*)
 * @param start (int)
 * @param end (int)
 * @return (int)
 */
static int skip_reph(GBuf* b, const IndicPlan* p, const IndicConf* cf, int start, int end) {
    const GInfo* g = b->g;
    int limit      = start;
    if (p->have & FM_RPHF && start + 3 <= end &&
        ((cf->reph == REPH_IMPLICIT && !is_joiner(&g[start + 2])) ||
         (cf->reph == REPH_EXPLICIT && g[start + 2].cat == ZWJ))) {
        u32 v[3] = {g[start].gid, g[start + 1].gid, g[start + 2].gid};
        if (g[start].cat == RA && (would(b, p, FM_RPHF, v, 2) ||
                                   (cf->reph == REPH_EXPLICIT && would(b, p, FM_RPHF, v, 3))))
            limit += 2;
    } else if (cf->reph == REPH_LOG && g[start].cat == REPHA)
        limit++;
    while (limit > start && limit < end && is_joiner(&g[limit]))
        limit++;
    return limit;
}

/**
 * Find the base consonant of a syllable and whether it starts with a reph.
 * @param b (GBuf*)
 * @param p (const IndicPlan*)
 * @param cf (const IndicConf*)
 * @param start (int)
 * @param end (int)
 * @param reph (bool*)
 * @return (int)
 */
static int initial_base(GBuf* b, const IndicPlan* p, const IndicConf* cf, int start, int end,
                        bool* reph) {
    GInfo* g  = b->g;
    int limit = skip_reph(b, p, cf, start, end), base = limit > start ? start : end;
    *reph      = limit > start;
    bool below = false;
    for (int i = end - 1; i >= limit; i--) {
        if (is_cons(&g[i])) {
            base = i;
            if (g[i].pos != P_BELOW && (g[i].pos != P_POST || below))
                break;
            if (g[i].pos == P_BELOW)
                below = true;
        } else if (i > start && g[i].cat == ZWJ && g[i - 1].cat == H)
            break;
    }
    if (*reph && base == start && limit - base <= 2)
        *reph = false;
    return base;
}

/**
 * Move the first halant after the base behind the last consonant, as old fonts expect.
 * @param b (GBuf*)
 * @param p (const IndicPlan*)
 * @param base (int)
 * @param end (int)
 * @return (void)
 */
static void move_post_base_halant(GBuf* b, const IndicPlan* p, int base, int end) {
    GInfo* g = b->g;
    for (int i = base + 1; i < end; i++) {
        if (g[i].cat != H)
            continue;
        int j = end - 1;
        for (; j > i; j--)
            if (is_cons(&g[j]) || (p->script == KNDA && g[j].cat == H))
                break;
        if (j > i && g[j].cat != H)
            move_glyph(b, i, j);
        break;
    }
}

/**
 * Give marks and halants the position of the character they belong to.
 * @param g (GInfo*)
 * @param start (int)
 * @param base (int)
 * @param end (int)
 * @return (void)
 */
static void spread_positions(GInfo* g, int start, int base, int end) {
    u8 last = P_START;
    for (int i = start; i < end; i++) {
        u8 c = g[i].cat;
        if (c == ZWJ || c == ZWNJ || c == N || c == CM || c == H) {
            g[i].pos = last;
            if (c == H && last == P_PRE_M)
                for (int j = i; j > start; j--)
                    if (g[j - 1].pos != P_PRE_M) {
                        g[i].pos = g[j - 1].pos;
                        break;
                    }
        } else if (g[i].pos != P_SMVD)
            last = g[i].pos;
    }
    for (int i = base + 1, lc = base; i < end; i++) {
        if (is_cons(&g[i])) {
            for (int j = lc + 1; j < i; j++)
                if (g[j].pos < P_SMVD)
                    g[j].pos = g[i].pos;
            lc = i;
        } else if (g[i].cat == M)
            lc = i;
    }
}

/**
 * Sort a syllable by position, keeping the order of equal ones.
 * @param b (GBuf*)
 * @param start (int)
 * @param end (int)
 * @return (void)
 */
static void sort_by_position(GBuf* b, int start, int end) {
    GInfo* g = b->g;
    int lo = end, hi = start;
    for (int i = start + 1; i < end; i++) {
        int j = i;
        while (j > start && g[j - 1].pos > g[i].pos)
            j--;
        if (j == i)
            continue;
        lo = MIN(lo, j), hi = MAX(hi, i + 1);
        move_glyph(b, i, j);
    }
    if (hi > lo)
        gbuf_merge(b, lo, hi);
}

/**
 * Set the masks that say which basic features apply to which part of a sorted syllable.
 * @param b (GBuf*)
 * @param p (const IndicPlan*)
 * @param cf (const IndicConf*)
 * @param start (int)
 * @param end (int)
 * @return (void)
 */
static void set_feature_masks(GBuf* b, const IndicPlan* p, const IndicConf* cf, int start,
                              int end) {
    GInfo* g = b->g;
    int base = end;
    for (int i = start; i < end; i++)
        if (g[i].pos == P_BASE) {
            base = i;
            break;
        }
    for (int i = start; i < end && g[i].pos == P_REPH; i++)
        g[i].mask |= FM_RPHF;
    u32 pre = FM_HALF | (!p->old_spec && cf->blwf_pre ? FM_BLWF : 0);
    for (int i = start; i < base; i++)
        g[i].mask |= pre;
    for (int i = base + 1; i < end; i++)
        g[i].mask |= FM_BLWF | FM_ABVF | FM_PSTF;
    if (p->old_spec && p->script == DEVA)
        for (int i = start; i + 1 < base; i++)
            if (g[i].cat == RA && g[i + 1].cat == H && (i + 2 == base || g[i + 2].cat != ZWJ))
                g[i].mask |= FM_BLWF, g[i + 1].mask |= FM_BLWF;
    if (p->have & FM_PREF)
        for (int i = base + 1; i + 1 < end; i++) {
            u32 v[2] = {g[i].gid, g[i + 1].gid};
            if (would(b, p, FM_PREF, v, 2)) {
                g[i].mask |= FM_PREF, g[i + 1].mask |= FM_PREF;
                break;
            }
        }
    for (int i = start + 1; i < end; i++) {
        if (!is_joiner(&g[i]))
            continue;
        int j = i;
        do {
            j--;
            if (g[i].cat == ZWNJ)
                g[j].mask &= ~(u32)FM_HALF;
        } while (j > start && !is_cons(&g[j]));
    }
}

/**
 * Find the base of a syllable, reorder it and set its feature masks.
 * @param b (GBuf*)
 * @param p (const IndicPlan*)
 * @param cf (const IndicConf*)
 * @param start (int)
 * @param end (int)
 * @return (void)
 */
static void indic_initial(GBuf* b, const IndicPlan* p, const IndicConf* cf, int start, int end) {
    GInfo* g = b->g;
    if (p->script == KNDA && start + 3 <= end && g[start].cat == RA && g[start + 1].cat == H &&
        g[start + 2].cat == ZWJ) {
        gbuf_merge(b, start + 1, start + 3);
        move_glyph(b, start + 1, start + 2);
    }
    bool reph;
    int base = initial_base(b, p, cf, start, end, &reph);
    for (int i = start; i < base; i++)
        g[i].pos = MIN(P_PRE_C, g[i].pos);
    if (base < end)
        g[base].pos = P_BASE;
    if (reph)
        g[start].pos = P_REPH;
    if (p->old_spec)
        move_post_base_halant(b, p, base, end);
    spread_positions(g, start, base, end);
    sort_by_position(b, start, end);
    set_feature_masks(b, p, cf, start, end);
}

/**
 * Insert a dotted circle at a syllable without base; no-op when the font lacks it.
 * @param b (GBuf*)
 * @param at (int)
 * @return (void)
 */
static void insert_dotted(GBuf* b, int at) {
    u32 gid = font_glyph(b->f, 0x25CC);
    if (!gid || b->n + 1 > b->max_len)
        return;
    gbuf_insert(b, at, 1);
    b->g[at] = (GInfo){.cp      = 0x25CC,
                       .gid     = gid,
                       .cluster = b->g[at + 1].cluster,
                       .mask    = b->g[at + 1].mask & FM_GLOBAL,
                       .cat     = DOTTED,
                       .pos     = P_BASE};
    ot_set_props(b, at, at + 1);
}

/**
 * Categorize the glyphs, split them into syllables and do the initial reordering.
 * @param b (GBuf*)
 * @param p (const IndicPlan*)
 * @return (void)
 */
void indic_setup(GBuf* b, const IndicPlan* p) {
    const IndicConf* cf = conf_for(p->script);
    u32 virama          = font_glyph(b->f, cf->block + 0x4D);
    for (int i = 0; i < b->n; i++) {
        GInfo* g = &b->g[i];
        g->cat   = indic_cat(g->cp);
        g->pos   = P_END;
        if (g->cat == C || g->cat == RA || g->cat == CS)
            g->pos = consonant_pos(b, p, g->gid, virama);
        else if (g->cat == V || g->cat == PLACE || g->cat == DOTTED || g->cat == CM)
            g->pos = P_BASE;
        else if (g->cat == M)
            g->pos = matra_pos(g->cp, p->script);
        else if (g->cat == SM || g->cat == A || g->cat == SYMBOL)
            g->pos = g->cp == 0x0B01 ? P_BEFORE_SUB : P_SMVD;
    }
    u8 syl = 0;
    for (int i = 0; i < b->n;) {
        bool broken;
        int e = indic_syllable(b->g, i, b->n, &broken);
        if (broken) {
            int n = b->n;
            insert_dotted(b, i);
            e += b->n - n;
        }
        if (++syl == 0)
            syl = 1;
        for (int k = i; k < e; k++)
            b->g[k].syl = syl;
        if (e - i > 1)
            indic_initial(b, p, cf, i, e);
        i = e;
    }
}

/**
 * Tell whether the category of a glyph is in a bit set, unless it is part of a ligature.
 * @param g (const GInfo*)
 * @param set (u32)
 * @return (bool)
 */
static bool in_cats(const GInfo* g, u32 set) {
    return !(g->flags & GF_LIGATED) && set >> g->cat & 1;
}

/**
 * Return the last base after skipping below-base forms that were not made.
 * @param g (GInfo*)
 * @param base (int)
 * @param end (int)
 * @return (int)
 */
static int skip_below_base(GInfo* g, int base, int end) {
    for (int i = base + 1; i < end; i++) {
        while (i < end && is_joiner(&g[i]))
            i++;
        if (i == end || !is_halant(&g[i]))
            break;
        i++;
        while (i < end && is_joiner(&g[i]))
            i++;
        if (i < end && is_cons(&g[i]) && g[i].pos == P_BELOW)
            base = i, g[base].pos = P_BASE;
    }
    return base;
}

/**
 * Find the base after the basic forms; clears *try_pref when a pre-base form was not made.
 * @param b (GBuf*)
 * @param p (const IndicPlan*)
 * @param start (int)
 * @param end (int)
 * @param try_pref (bool*)
 * @return (int)
 */
static int final_base(GBuf* b, const IndicPlan* p, int start, int end, bool* try_pref) {
    GInfo* g = b->g;
    int base = start;
    for (; base < end; base++) {
        if (g[base].pos < P_BASE)
            continue;
        if (*try_pref && base + 1 < end)
            for (int i = base + 1; i < end; i++) {
                if (!(g[i].mask & FM_PREF))
                    continue;
                if (!(g[i].flags & GF_SUBST && formed_ligature(&g[i]))) {
                    base = i;
                    while (base < end && is_halant(&g[base]))
                        base++;
                    if (base < end)
                        g[base].pos = P_BASE;
                    *try_pref = false;
                }
                break;
            }
        if (base == end)
            break;
        if (p->script == MLYM)
            base = skip_below_base(g, base, end);
        if (start < base && g[base].pos > P_BASE)
            base--;
        break;
    }
    if (base == end && start < base && in_cats(&g[base - 1], 1u << ZWJ))
        base--;
    if (base < end)
        while (start < base && in_cats(&g[base], 1u << N | 1u << H))
            base--;
    return base;
}

/**
 * Move left matras right before the base, after any explicit halant; returns the new base.
 * @param b (GBuf*)
 * @param p (const IndicPlan*)
 * @param start (int)
 * @param base (int)
 * @param end (int)
 * @return (int)
 */
static int move_left_matras(GBuf* b, const IndicPlan* p, int start, int base, int end) {
    GInfo* g = b->g;
    int np   = base == end ? base - 2 : base - 1;
    if (p->script != MLYM && p->script != TAML) {
        for (;;) {
            while (np > start && !in_cats(&g[np], 1u << M | 1u << H))
                np--;
            if (is_halant(&g[np]) && g[np].pos != P_PRE_M) {
                if (np + 1 < end && g[np + 1].cat == ZWJ && np > start) {
                    np--;
                    continue;
                }
                if (np + 1 < end && g[np + 1].cat == ZWNJ)
                    np++;
            } else
                np = start;
            break;
        }
    }
    if (start < np && g[np].pos != P_PRE_M) {
        for (int i = np; i > start; i--) {
            if (g[i - 1].pos != P_PRE_M)
                continue;
            int old = i - 1;
            if (old < base && base <= np)
                base--;
            gbuf_merge(b, old, np + 1);
            move_glyph(b, old, np);
            np--;
        }
    }
    return base;
}

/**
 * Return the index that a reph at start moves to.
 * @param g (const GInfo*)
 * @param cf (const IndicConf*)
 * @param start (int)
 * @param base (int)
 * @param end (int)
 * @return (int)
 */
static int reph_target(const GInfo* g, const IndicConf* cf, int start, int base, int end) {
    int np = start + 1;
    while (np < base && !is_halant(&g[np]))
        np++;
    if (np < base)
        return np + 1 < base && is_joiner(&g[np + 1]) ? np + 1 : np;
    np = cf->reph_pos == P_AFTER_MAIN || cf->reph_pos == P_AFTER_SUB ? base : end;
    if (cf->reph_pos == P_AFTER_MAIN)
        while (np + 1 < end && g[np + 1].pos <= P_AFTER_MAIN)
            np++;
    if (cf->reph_pos == P_AFTER_SUB)
        while (np + 1 < end &&
               !(1u << g[np + 1].pos & (1u << P_POST | 1u << P_AFTER_POST | 1u << P_SMVD)))
            np++;
    if (np < end)
        return np;
    np = end - 1;
    while (np > start && g[np].pos == P_SMVD)
        np--;
    if (is_halant(&g[np]))
        for (int i = base + 1; i < np; i++)
            if (in_cats(&g[i], 1u << M))
                return np - 1;
    return np;
}

/**
 * Move a pre-base reordering consonant that has formed in front of the base.
 * @param b (GBuf*)
 * @param p (const IndicPlan*)
 * @param start (int)
 * @param base (int)
 * @param end (int)
 * @return (void)
 */
static void move_pre_base_consonant(GBuf* b, const IndicPlan* p, int start, int base, int end) {
    GInfo* g = b->g;
    for (int i = base + 1; i < end; i++) {
        if (!(g[i].mask & FM_PREF))
            continue;
        if (formed_ligature(&g[i])) {
            int np = base;
            if (p->script != MLYM && p->script != TAML)
                while (np > start && !in_cats(&g[np - 1], 1u << M | 1u << H))
                    np--;
            if (np > start && is_halant(&g[np - 1]) && np < end && is_joiner(&g[np]))
                np++;
            gbuf_merge(b, np, i + 1);
            move_glyph(b, i, np);
        }
        break;
    }
}

/**
 * Move left matras, reph and pre-base consonants of a syllable to their final places.
 * @param b (GBuf*)
 * @param p (const IndicPlan*)
 * @param cf (const IndicConf*)
 * @param start (int)
 * @param end (int)
 * @return (void)
 */
static void indic_final_syl(GBuf* b, const IndicPlan* p, const IndicConf* cf, int start, int end) {
    GInfo* g      = b->g;
    bool try_pref = p->have & FM_PREF;
    int base      = final_base(b, p, start, end, &try_pref);
    if (start + 1 < end && start < base)
        base = move_left_matras(b, p, start, base, end);
    if (start + 1 < end && g[start].pos == P_REPH &&
        (g[start].cat == REPHA) != formed_ligature(&g[start])) {
        int np = reph_target(g, cf, start, base, end);
        gbuf_merge(b, start, np + 1);
        move_glyph(b, start, np);
        if (start < base && base <= np)
            base--;
    }
    if (try_pref)
        move_pre_base_consonant(b, p, start, base, end);
    if (g[start].pos == P_PRE_M && start == 0)
        g[start].mask |= FM_INIT_INDIC;
}

/**
 * Do the final reordering of every syllable, after the basic features ran.
 * @param b (GBuf*)
 * @param p (const IndicPlan*)
 * @return (void)
 */
void indic_final(GBuf* b, const IndicPlan* p) {
    const IndicConf* cf = conf_for(p->script);
    for (int i = 0; i < b->n;) {
        int e = i + 1;
        while (e < b->n && b->g[e].syl == b->g[i].syl)
            e++;
        indic_final_syl(b, p, cf, i, e);
        i = e;
    }
}

enum { U_OTHER, U_BASE, U_STACK, U_KILL, U_PRE, U_MARK, U_JOINER };

/**
 * Return the category of cp in the reduced universal model.
 * @param cp (u32)
 * @return (u8)
 */
static u8 use_cat(u32 cp) {
    u16 v     = ucd_indic(cp);
    int pos   = v & 0xFF;
    bool left = pos == IPC_LEFT || pos == IPC_TOP_AND_LEFT ||
                (pos == IPC_BOTTOM_AND_LEFT && v >> 8 != ISC_CONSONANT_MEDIAL) ||
                pos == IPC_TOP_AND_BOTTOM_AND_LEFT;
    if (cp == 0x200C || cp == 0x200D)
        return U_JOINER;
    if (cp == 0x25CC)
        return U_BASE;
    switch (v >> 8) {
    case ISC_CONSONANT:
    case ISC_CONSONANT_DEAD:
    case ISC_VOWEL_INDEPENDENT:
    case ISC_VOWEL:
    case ISC_NUMBER:
    case ISC_CONSONANT_PLACEHOLDER:
    case ISC_CONSONANT_HEAD_LETTER:
    case ISC_CONSONANT_WITH_STACKER:
    case ISC_CONSONANT_PREFIXED:
        return U_BASE;
    case ISC_INVISIBLE_STACKER:
    case ISC_VIRAMA:
        return U_STACK;
    case ISC_PURE_KILLER:
    case ISC_REORDERING_KILLER:
        return U_KILL;
    case ISC_VOWEL_DEPENDENT:
    case ISC_CONSONANT_MEDIAL:
    case ISC_CONSONANT_SUBJOINED:
    case ISC_CONSONANT_FINAL:
        return left ? U_PRE : U_MARK;
    case ISC_OTHER:
        return U_OTHER;
    }
    return U_MARK;
}

/**
 * Split the Khmer vowels that have a part to the left of the base.
 * @param b (GBuf*)
 * @return (void)
 */
void use_preprocess(GBuf* b) {
    for (int i = 0; i < b->n; i++) {
        u32 cp = b->g[i].cp;
        if (cp == 0x17BE || cp == 0x17BF || cp == 0x17C0 || cp == 0x17C4 || cp == 0x17C5) {
            gbuf_insert(b, i, 1);
            b->g[i]    = b->g[i + 1];
            b->g[i].cp = 0x17C1;
            i++;
        }
    }
}

/**
 * Signs written before the base go to the front, later ones further left; with stacks they stop at
 * the last visible virama.
 * @param b (GBuf*)
 * @param from (int)
 * @param to (int)
 * @param stacks (bool)
 * @return (void)
 */
static void move_pre_base(GBuf* b, int from, int to, bool stacks) {
    GInfo* g = b->g;
    for (int k = from + 1; k < to; k++) {
        if (g[k].cat != U_PRE || g[k].flags & GF_LIGATED)
            continue;
        int at = from;
        if (stacks)
            for (int j = from; j < k; j++)
                if (g[j].cat == U_STACK && !(g[j].flags & GF_LIGATED) && g[j].gid)
                    at = j + 1;
        gbuf_merge(b, at, k + 1);
        move_glyph(b, k, at);
    }
}

/**
 * Return the end of the syllable that starts at i.
 * @param b (const GBuf*)
 * @param i (int)
 * @return (int)
 */
static int use_syllable_end(const GBuf* b, int i) {
    int e = i + 1;
    while (e < b->n) {
        u8 c = b->g[e].cat;
        if (c == U_STACK || c == U_KILL || c == U_PRE || c == U_MARK || c == U_JOINER)
            e++;
        else if (c == U_BASE && b->g[e - 1].cat == U_STACK)
            e++;
        else
            break;
    }
    return e;
}

/**
 * Move the glyphs that are written before what they follow and mark the forms to make.
 * @param b (GBuf*)
 * @param p (const IndicPlan*)
 * @param i (int)
 * @param e (int)
 * @return (void)
 */
static void use_reorder_syllable(GBuf* b, const IndicPlan* p, int i, int e) {
    GInfo* g = b->g;
    if (p->script == TAG('M', 'y', 'm', 'r'))
        for (int k = i + 2; k < e; k++)
            if (g[k].cp == 0x1036 && (g[k - 1].cp == 0x102F || g[k - 1].cp == 0x1030)) {
                gbuf_merge(b, k - 1, k + 1);
                move_glyph(b, k, k - 1);
            }
    for (int k = i + 1; k + 1 < e; k++)
        if (g[k].cp == 0x17D2 && g[k + 1].cp == 0x179A) {
            g[k].mask |= FM_PREF, g[k + 1].mask |= FM_PREF;
            gbuf_merge(b, i, k + 2);
            move_glyph(b, k, i);
            move_glyph(b, k + 1, i + 1);
            break;
        }
    if (i + 3 < e && (g[i].cp == 0x1004 || g[i].cp == 0x101B || g[i].cp == 0x105A) &&
        g[i + 1].cp == 0x103A && g[i + 2].cp == 0x1039) {
        gbuf_merge(b, i, i + 4);
        move_glyph(b, i + 3, i);
        g[i + 1].mask |= FM_RPHF, g[i + 2].mask |= FM_RPHF, g[i + 3].mask |= FM_RPHF;
    } else if (e - i > 2 && g[i + 1].cat == U_STACK && p->have & FM_RPHF) {
        u32 v[2] = {g[i].gid, g[i + 1].gid};
        if (would(b, p, FM_RPHF, v, 2))
            g[i].mask |= FM_RPHF, g[i + 1].mask |= FM_RPHF;
    }
    if (p->script == TAG('M', 'y', 'm', 'r'))
        move_pre_base(b, i, e, false);
}

/**
 * Split the text into syllables, set the masks and reorder what precedes substitution.
 * @param b (GBuf*)
 * @param p (const IndicPlan*)
 * @return (void)
 */
void use_setup(GBuf* b, const IndicPlan* p) {
    u8 syl = 0;
    for (int i = 0; i < b->n; i++)
        b->g[i].cat = use_cat(b->g[i].cp);
    for (int i = 0; i < b->n;) {
        int e = use_syllable_end(b, i);
        if (++syl == 0)
            syl = 1;
        for (int k = i; k < e; k++) {
            b->g[k].syl = syl;
            b->g[k].mask |= FM_BLWF | FM_ABVF | FM_PSTF | FM_HALF;
        }
        use_reorder_syllable(b, p, i, e);
        i = e;
    }
}

/**
 * Move repha and pre-base signs into visual order after the basic features ran.
 * @param b (GBuf*)
 * @param p (const IndicPlan*)
 * @return (void)
 */
void use_reorder(GBuf* b, const IndicPlan* p) {
    for (int i = 0; i < b->n;) {
        int e    = i + 1;
        GInfo* g = b->g;
        while (e < b->n && g[e].syl == g[i].syl)
            e++;
        if (g[i].mask & FM_RPHF && p->script != TAG('M', 'y', 'm', 'r') && formed_ligature(&g[i]) &&
            i + 1 < e) {
            int to = i + 1;
            while (to + 1 < e && (g[to + 1].cat == U_STACK || g[to + 1].cat == U_BASE))
                to++;
            gbuf_merge(b, i, to + 1);
            move_glyph(b, i, to);
        }
        if (p->script != TAG('M', 'y', 'm', 'r'))
            move_pre_base(b, i, e, p->script != TAG('K', 'h', 'm', 'r'));
        i = e;
    }
}
