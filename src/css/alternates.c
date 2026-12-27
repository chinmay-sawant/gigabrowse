#include "engine.h"

static const struct {
    const char *function, *tag;
} blocks[] = {{"swash", "swsh"},           {"stylistic", "salt"},         {"ornaments", "ornm"},
              {"annotation", "nalt"},      {"character-variant", "cv00"}, {"styleset", "ss00"},
              {"historical-forms", "hist"}};

enum { SWASH, CHARACTER_VARIANT = 4, STYLESET, HISTORICAL };

/**
 * Tell whether a list of families as CSS writes it has a name in it.
 * @param list (Str)
 * @param family (Str)
 * @return (bool)
 */
static bool names_family(Str list, Str family) {
    Arena a      = {0};
    const Val* v = css_parse_families(list, &a);
    bool found   = false;
    for (u32 i = 0; v && i < v->n && !found; i++)
        found = str_ieq(val_str(v->v[i]), family);
    arena_free(&a);
    return found;
}

/**
 * Find the numbers that a name stands for in a font family; the last rule wins.
 * @param se (StyleEngine*)
 * @param e (Element*)
 * @param family (Str)
 * @param block (int)
 * @param name (Str)
 * @param n (int*) how many
 * @return (const u32*) NULL when it is not defined
 */
static const u32* defined(StyleEngine* se, Element* e, Str family, int block, Str name, int* n) {
    const TreeStyles* trees[2] = {tree_at(se, host_of(node_root(&e->n))), se->tree};
    for (int t = 0; t < 2; t++)
        for (size_t i = trees[t] && trees[t]->ix ? trees[t]->ix->features_of.n : 0; i-- > 0;) {
            Rule* r = trees[t]->ix->features_of.p[i].rule;
            if (!names_family(r->prelude, family))
                continue;
            for (int k = 0; k < rule_nfeatures(r); k++) {
                int in;
                const u32* v;
                if (str_eq(rule_feature(r, k, &in, &v, n), name) && in == block)
                    return v;
            }
        }
    return NULL;
}

typedef struct Collected {
    FontFeature* f;
    int n, cap;
} Collected;

/**
 * Add a feature.
 * @param out (Collected*)
 * @param tag (const char*)
 * @param number (u32) replaces the zeros at the end of the tag, unless 0
 * @param value (u32)
 * @return (void)
 */
static void put(Collected* out, const char* tag, u32 number, u32 value) {
    if (out->n == out->cap)
        return;
    FontFeature* f = &out->f[out->n++];
    memcpy(f->tag, tag, 4);
    if (number) {
        f->tag[2] = (char)('0' + number / 10);
        f->tag[3] = (char)('0' + number % 10);
    }
    f->value = value;
}

/**
 * Add the features that the numbers of a name stand for.
 * @param out (Collected*)
 * @param block (int)
 * @param v (const u32*)
 * @param n (int)
 * @return (void)
 */
static void put_numbers(Collected* out, int block, const u32* v, int n) {
    if (block == STYLESET) {
        for (int i = 0; i < n; i++)
            if (v[i] >= 1 && v[i] <= 20)
                put(out, blocks[block].tag, v[i], 1);
    } else if (block == CHARACTER_VARIANT) {
        if (v[0] >= 1 && v[0] <= 99)
            put(out, blocks[block].tag, v[0], n > 1 ? v[1] : 1);
    } else {
        put(out, blocks[block].tag, 0, v[0]);
        if (block == SWASH)
            put(out, "cswh", 0, v[0]);
    }
}

/**
 * Add the features of one function of the value, or of the keyword historical-forms.
 * @param se (StyleEngine*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*)
 * @param v (const Val*)
 * @param out (Collected*)
 * @return (void)
 */
static void put_part(StyleEngine* se, Element* e, const ComputedStyle* cs, const Val* v,
                     Collected* out) {
    if (v->t == VT_KW && str_eq(kw_str(v->kw), str_c(blocks[HISTORICAL].function)))
        put(out, blocks[HISTORICAL].tag, 0, 1);
    if (v->t != VT_FN)
        return;
    int block = 0;
    while (block < HISTORICAL && !str_ieq(fn_name(v->kw), str_c(blocks[block].function)))
        block++;
    for (u32 i = 0; i < v->n; i++) {
        const Val* x = v->v[i];
        if (x && x->t == VT_COMMA) {
            const Val list = {.t = VT_FN, .kw = v->kw, .n = x->n, .v = x->v};
            put_part(se, e, cs, &list, out);
        } else if (x && (x->t == VT_IDENT || x->t == VT_KW)) {
            const Str name  = x->t == VT_KW ? kw_str(x->kw) : val_str(x);
            const u32* have = NULL;
            int n           = 0;
            for (int k = 0; k < cs->nfamilies && !have; k++)
                have = defined(se, e, atom_str(cs->families[k]), block, name, &n);
            if (have && n)
                put_numbers(out, block, have, n);
        }
    }
}

/**
 * Turn a value of font-variant-alternates into features.
 * @param se (StyleEngine*)
 * @param e (Element*)
 * @param cs (const ComputedStyle*) has the families
 * @param v (const Val*)
 * @param f (FontFeature*) out
 * @param cap (int) room in f
 * @return (int) how many
 */
int css_alternates(StyleEngine* se, Element* e, const ComputedStyle* cs, const Val* v,
                   FontFeature* f, int cap) {
    Collected out = {f, 0, cap};
    if (v->t == VT_SEQ) {
        for (u32 i = 0; i < v->n; i++)
            if (v->v[i])
                put_part(se, e, cs, v->v[i], &out);
    } else
        put_part(se, e, cs, v, &out);
    return out.n;
}

/**
 * Tell whether a feature is one that font-variant-alternates can ask for.
 * @param f (const FontFeature*)
 * @return (bool)
 */
bool css_is_alternate(const FontFeature* f) {
    if (ch_digit(f->tag[2]) && ch_digit(f->tag[3]) &&
        (!memcmp(f->tag, "ss", 2) || !memcmp(f->tag, "cv", 2)))
        return true;
    for (size_t i = 0; i < ARRAY_LEN(blocks); i++)
        if (!memcmp(f->tag, blocks[i].tag, 4))
            return true;
    return !memcmp(f->tag, "cswh", 4);
}
