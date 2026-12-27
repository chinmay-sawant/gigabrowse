#include "parser.h"

#define MIN_BUCKETS 64
#define NEAR 24

struct Preparsed {
    Preparsed* next;
    u32 at, end, length, nparams, nrefs;
    bool strict, simple_params;
    JSValue refs[];
};

struct PreparsedSet {
    u32 n, cap;
    size_t looked_at;
    Preparsed** buckets;
};

/**
 * Return the bucket for the function whose parameters start at an offset.
 * @param s (const PreparsedSet*)
 * @param at (u32)
 * @return (Preparsed**)
 */
static Preparsed** bucket(const PreparsedSet* s, u32 at) {
    return &s->buckets[(at * 2654435761u >> 7) & (s->cap - 1)];
}

/**
 * Double the number of buckets.
 * @param s (PreparsedSet*)
 * @return (void)
 */
static void grow(PreparsedSet* s) {
    PreparsedSet old = *s;
    s->cap           = MAX(old.cap * 2, (u32)MIN_BUCKETS);
    s->buckets       = xcalloc(s->cap, sizeof *s->buckets);
    for (u32 i = 0; i < old.cap; i++)
        for (Preparsed *p = old.buckets[i], *next; p; p = next) {
            next           = p->next;
            Preparsed** to = bucket(s, p->at);
            p->next        = *to;
            *to            = p;
        }
    free(old.buckets);
}

/**
 * Copy the names of references without most of the repetitions; NULL counts only.
 * @param from (const Ref*)
 * @param to (const Ref*) the first one that does not belong to them
 * @param out (JSValue*)
 * @return (u32)
 */
static u32 copy_refs(const Ref* from, const Ref* to, JSValue* out) {
    u32 n = 0;
    for (const Ref* r = from; r != to; r = r->next) {
        u64 bits  = (r->id->flags & NF_ASSIGN ? PRE_ASSIGN : 0) | (r->dyn ? PRE_DYN : 0);
        JSValue v = r->id->val | bits;
        bool seen = false;
        for (u32 k = n; out && k > 0 && n - k < NEAR && !seen; k--)
            if ((seen = (out[k - 1] | PRE_BITS) == (v | PRE_BITS)))
                out[k - 1] |= bits;
        if (!seen) {
            if (out)
                out[n] = v;
            n++;
        }
    }
    return n;
}

/**
 * Remember a function that has just been parsed, unless functions nested deeply have made the names
 * of a script too much to go through once more.
 * @param s (Script*)
 * @param f (const Func*)
 * @param from (const Ref*) the references it left open, newest first
 * @param to (const Ref*) the first one that is not its own
 * @return (void)
 */
void preparse_keep(Script* s, const Func* f, const Ref* from, const Ref* to) {
    enum { SMALL = 1 << 16 };

    if (!s->pre)
        s->pre = xcalloc(1, sizeof *s->pre);
    if (s->pre->looked_at > s->len + SMALL)
        return;
    for (const Ref* r = from; r != to; r = r->next, s->pre->looked_at++)
        if (r->id->flags & NF_DECL)
            return;
    if (s->pre->n >= s->pre->cap)
        grow(s->pre);
    Preparsed* p     = xmalloc(sizeof *p + copy_refs(from, to, NULL) * sizeof *p->refs);
    p->at            = f->params_start;
    p->end           = f->src_end;
    p->length        = f->length;
    p->nparams       = f->nparams;
    p->strict        = f->strict;
    p->simple_params = f->simple_params;
    p->nrefs         = copy_refs(from, to, p->refs);
    p                = xrealloc(p, sizeof *p + p->nrefs * sizeof *p->refs);
    Preparsed** b    = bucket(s->pre, p->at);
    p->next          = *b;
    *b               = p;
    s->pre->n++;
}

/**
 * Fill in a function as it was found to be, by where its parameters start.
 * @param s (const Script*)
 * @param f (Func*)
 * @param nrefs (u32*) how many names it takes from outside
 * @return (const JSValue*) these names; NULL when nothing is known about the function
 */
const JSValue* preparse_find(const Script* s, Func* f, u32* nrefs) {
    const Preparsed* p = s->pre ? *bucket(s->pre, f->params_start) : NULL;
    while (p && p->at != f->params_start)
        p = p->next;
    if (!p)
        return NULL;
    f->src_end       = p->end;
    f->length        = p->length;
    f->nparams       = p->nparams;
    f->strict        = p->strict;
    f->simple_params = p->simple_params;
    *nrefs           = p->nrefs;
    return p->refs;
}

/**
 * Forget a function: it has its code object, or will be compiled with what is around it.
 * @param s (Script*)
 * @param at (u32) where its parameters start
 * @return (void)
 */
void preparse_drop(Script* s, u32 at) {
    if (!s->pre)
        return;
    for (Preparsed** b = bucket(s->pre, at); *b; b = &(*b)->next)
        if ((*b)->at == at) {
            Preparsed* p = *b;
            *b           = p->next;
            free(p);
            s->pre->n--;
            return;
        }
}

/**
 * Mark the names that the functions of a script refer to.
 * @param t (JSTracer*)
 * @param s (const Script*)
 * @return (void)
 */
void preparse_trace(JSTracer* t, const Script* s) {
    for (u32 i = 0; s->pre && i < s->pre->cap; i++)
        for (const Preparsed* p = s->pre->buckets[i]; p; p = p->next)
            for (u32 k = 0; k < p->nrefs; k++)
                gc_mark_value(t, p->refs[k] & ~(u64)PRE_BITS);
}

/**
 * Free all that is remembered for a script.
 * @param s (Script*)
 * @return (void)
 */
void preparse_free(Script* s) {
    if (!s->pre)
        return;
    for (u32 i = 0; i < s->pre->cap; i++)
        for (Preparsed *p = s->pre->buckets[i], *next; p; p = next) {
            next = p->next;
            free(p);
        }
    free(s->pre->buckets);
    free(s->pre);
    s->pre = NULL;
}
