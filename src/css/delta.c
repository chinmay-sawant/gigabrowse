#include "engine.h"

enum { SHORT_LIST = 64 };

/**
 * List one reference for each place in the order of appearance; places without rules stay NULL.
 * @param ix (const RuleIndex*)
 * @return (const RuleRef**) to be freed
 */
static const RuleRef** by_order(const RuleIndex* ix) {
    const RuleRef** v = xcalloc(MAX(ix->sels.n, 1u), sizeof *v);
    for (size_t i = 0; i < ix->r.n; i++)
        v[ix->r.p[i].order] = &ix->r.p[i];
    return v;
}

/**
 * Report whether two references with the same declarations stand for one rule under the same
 * conditions.
 * @param a (const RuleRef*)
 * @param b (const RuleRef*)
 * @return (bool)
 */
static bool same_rule(const RuleRef* a, const RuleRef* b) {
    if (a->starting != b->starting || !a->in != !b->in)
        return false;
    if (!a->in)
        return true;
    const ScopeNode *s = a->in->scope, *t = b->in->scope;
    while (s && t && s->rule == t->rule) {
        s = s->up;
        t = t->up;
    }
    const ContNode *c = a->in->cont, *d = b->in->cont;
    while (c && d && c->rule == d->rule) {
        c = c->up;
        d = d->up;
    }
    return !s && !t && !c && !d;
}

typedef struct LayerMap {
    u32 to[0x10000];
} LayerMap;

/**
 * Record how the layer of a kept rule is numbered now; false when two rules disagree.
 * @param m (LayerMap*)
 * @param was (u16)
 * @param now (u16)
 * @return (bool)
 */
static bool map_layer(LayerMap* m, u16 was, u16 now) {
    if (!m->to[was])
        m->to[was] = now + 1u;
    return m->to[was] == now + 1u;
}

/**
 * Report whether the layers of the kept rules are in the order they were in.
 * @param m (const LayerMap*)
 * @return (bool)
 */
static bool layers_in_order(const LayerMap* m) {
    u32 last = 0;
    for (size_t i = 0; i < ARRAY_LEN(m->to); i++)
        if (m->to[i]) {
            if (m->to[i] <= last)
                return false;
            last = m->to[i];
        }
    return true;
}

/**
 * Clear the entries of rules that both indexes have in the same order, so that those of one stay.
 * @param was (const RuleRef**) by order, those of a
 * @param a (const RuleIndex*)
 * @param now (const RuleRef**) those of b
 * @param b (const RuleIndex*)
 * @return (bool) false when the kept rules changed layers
 */
static bool strike_common(const RuleRef** was, const RuleIndex* a, const RuleRef** now,
                          const RuleIndex* b) {
    const u32 nwas = (u32)a->sels.n, nnow = (u32)b->sels.n;
    LayerMap* layers = xcalloc(1, sizeof *layers);
    for (u32 i = 0; i < nwas; i++)
        if (was[i])
            ((Decls*)(uintptr_t)was[i]->decls)->at = i + 1;
    bool ok  = true;
    u32 last = 0;
    for (u32 i = 0; i < nnow && ok; i++) {
        const u32 at = now[i] ? now[i]->decls->at : 0;
        if (at <= last || at > nwas || !was[at - 1] || was[at - 1]->decls != now[i]->decls ||
            a->decl_versions.p[at - 1] != b->decl_versions.p[i] || !same_rule(was[at - 1], now[i]))
            continue;
        ok          = map_layer(layers, was[at - 1]->layer, now[i]->layer);
        was[at - 1] = now[i] = NULL;
        last                 = at;
    }
    ok = ok && layers_in_order(layers);
    free(layers);
    return ok;
}

typedef VEC(Pending) PendingList;

/**
 * Append the references of an index to rules that are left in `left`, by their keys.
 * @param out (PendingList*)
 * @param ix (const RuleIndex*)
 * @param left (const RuleRef**)
 * @return (bool) whether one is about ::part()
 */
static bool take(PendingList* out, const RuleIndex* ix, const RuleRef** left) {
    bool parts = false;
    for (u32 s = 0; s < ix->cap; s++)
        for (u32 i = 0; i < ix->slots[s].n; i++) {
            const RuleRef* r = &ix->r.p[ix->slots[s].at + i];
            if (!left[r->order])
                continue;
            Pending p = {.r = *r, .key = ix->slots[s].key};
            vec_push(out, p);
            parts |= p.key >> 28 == SEL_KEY_PART;
        }
    return parts;
}

/**
 * Count the rules that are left in a list by order.
 * @param v (const RuleRef**)
 * @param n (size_t)
 * @return (u32)
 */
static u32 count_left(const RuleRef** v, size_t n) {
    u32 k = 0;
    for (size_t i = 0; i < n; i++)
        k += v[i] != NULL;
    return k;
}

/**
 * Report whether two lists of named rules are the same rules, unchanged.
 * @param a (const NamedRule*)
 * @param n (size_t)
 * @param b (const NamedRule*)
 * @param m (size_t)
 * @return (bool)
 */
static bool same_names(const NamedRule* a, size_t n, const NamedRule* b, size_t m) {
    if (n != m)
        return false;
    for (size_t i = 0; i < n; i++)
        if (a[i].rule != b[i].rule || a[i].version != b[i].version)
            return false;
    return true;
}

/**
 * Find the rules that tell two indexes of one tree apart.
 * @param d (RuleDelta*) filled in; free it with delta_free() in any case
 * @param was (RuleIndex*) its features go to `now` if nothing else needs them
 * @param now (RuleIndex*)
 * @return (bool) false when a list of rules cannot say it, or would be long
 */
bool delta_make(RuleDelta* d, RuleIndex* was, RuleIndex* now) {
    *d = (RuleDelta){0};
    if (!was || !now)
        return false;
    for (size_t i = 0; i < was->sheets.n; i++)
        if (was->sheets.p[i]->remade != was->remade.p[i])
            return false;
#define SAME(list) same_names(was->list.p, was->list.n, now->list.p, now->list.n)
    if (!SAME(props) || was->features_of.n || now->features_of.n || !SAME(tries))
        return false;
    d->counters  = !SAME(counters);
    d->keyframes = was->keyframes.n || now->keyframes.n;
#undef SAME
    const RuleRef **a = by_order(was), **b = by_order(now);
    PendingList v = {0};
    bool ok       = strike_common(a, was, b, now);
    if (ok) {
        index_features(now, was, b, count_left(a, was->sels.n));
        d->parts = take(&v, was, a);
        d->parts |= take(&v, now, b);
        ok = v.n <= SHORT_LIST || v.n * 2 <= now->r.n;
    }
    d->rules.prefixed = was->prefixed | now->prefixed;
    if (ok)
        index_file(&d->rules, v.p, v.n);
    vec_free(&v);
    free(a);
    free(b);
    return ok;
}

/**
 * Free what delta_make() allocated.
 * @param d (RuleDelta*)
 * @return (void)
 */
void delta_free(RuleDelta* d) {
    vec_free(&d->rules.r);
    free(d->rules.slots);
}
