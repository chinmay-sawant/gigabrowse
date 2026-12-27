#include "internal.h"
#include "idna_data.h"

/**
 * Return the child of a rule tree node with this label, or NULL.
 * @param n (const PslNode*)
 * @param label (Str)
 * @return (const PslNode*)
 */
static const PslNode* child(const PslNode* n, Str label) {
    size_t lo = n->child, hi = lo + n->nchild;
    while (lo < hi) {
        size_t mid       = (lo + hi) / 2;
        const PslNode* c = &psl_nodes[mid];
        int d            = str_cmp(label, str_n(psl_pool + c->label, c->len));
        if (!d)
            return c;
        if (d < 0)
            hi = mid;
        else
            lo = mid + 1;
    }
    return NULL;
}

/**
 * Return the start of the label that ends at end.
 * @param h (Str)
 * @param end (size_t)
 * @return (size_t)
 */
static size_t label_start(Str h, size_t end) {
    while (end > 0 && h.p[end - 1] != '.')
        end--;
    return end;
}

/**
 * Return the public suffix of a host, a part of it; a NULL Str for IP addresses.
 * @param h (Str)
 * @return (Str)
 */
Str psl_public_suffix(Str h) {
    size_t n = h.n && h.p[h.n - 1] == '.' ? h.n - 1 : h.n;
    if (!n || h.p[n - 1] == '.' || host_is_ip(h))
        return (Str){0};
    size_t end = n, best = label_start(h, n);
    const PslNode* node = psl_nodes;
    for (;;) {
        size_t s         = label_start(h, end);
        const PslNode* c = child(node, str_sub(h, s, end));
        if (c && (c->flags & PSL_EXCEPTION)) {
            best = end + 1;
            break;
        }
        if ((node->flags & PSL_WILDCARD) || (c && (c->flags & PSL_RULE)))
            best = s;
        if (!c || !s)
            break;
        node = c;
        end  = s - 1;
    }
    return str_sub(h, best, h.n);
}

/**
 * Return the suffix plus one label, a part of h; a NULL Str for suffixes and IP addresses.
 * @param h (Str)
 * @return (Str)
 */
Str psl_registrable_domain(Str h) {
    Str s = psl_public_suffix(h);
    if (!s.n || s.n == h.n || h.p[0] == '.')
        return (Str){0};
    size_t dot = h.n - s.n - 1, from = label_start(h, dot);
    return from == dot ? (Str){0} : str_sub(h, from, h.n);
}

/**
 * Tell whether the last label of a host is a top-level domain of the list.
 * @param h (Str) in any case
 * @return (bool)
 */
bool psl_listed(Str h) {
    char last[64];
    const Str l = str_sub(h, label_start(h, h.n), h.n);
    for (size_t i = 0; i < l.n && i < sizeof last; i++)
        last[i] = (char)ch_lower(l.p[i]);
    return l.n && l.n <= sizeof last && child(psl_nodes, str_n(last, l.n));
}

/**
 * Tell whether two hosts are equal or share a registrable domain.
 * @param a (Str)
 * @param b (Str)
 * @return (bool)
 */
bool host_same_site(Str a, Str b) {
    if (str_eq(a, b))
        return true;
    Str ra = psl_registrable_domain(a);
    return ra.n && str_eq(ra, psl_registrable_domain(b));
}
