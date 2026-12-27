#include "xml_int.h"
#include "../dom/dom_int.h"
#include <stdio.h>

typedef struct Added {
    Atom ns, prefix;
    u32 before;
} Added;

typedef struct Level {
    const Node* next;
    Atom inherited;
    Str qname;
    size_t added;
} Level;

typedef struct Ser {
    Buf* out;
    bool wf, failed;
    Arena mem;
    U64Map last;
    U64Map pairs;
    U64Map locals;
    VEC(Added) added;
    VEC(Level) levels;
    u32 serial, prefix_index;
} Ser;

/**
 * Pack two 32-bit values into a map key.
 * @param hi (u32)
 * @param lo (u32)
 * @return (u64)
 */
static u64 pair(u32 hi, u32 lo) { return (u64)hi << 32 | lo; }

/**
 * Tell whether the prefix map has the prefix for this namespace.
 * @param s (const Ser*)
 * @param prefix (Atom)
 * @param ns (Atom)
 * @return (bool)
 */
static bool found(const Ser* s, Atom prefix, Atom ns) {
    return u64map_get(&s->pairs, pair(ns, prefix)) > 0;
}

/**
 * Add a prefix for a namespace to the prefix map.
 * @param s (Ser*)
 * @param prefix (Atom)
 * @param ns (Atom)
 * @return (void)
 */
static void add_prefix(Ser* s, Atom prefix, Atom ns) {
    u32* last = u64map_at(&s->last, ns);
    vec_push(&s->added, (Added){ns, prefix, *last});
    *last = (u32)s->added.n;
    ++*u64map_at(&s->pairs, pair(ns, prefix));
}

/**
 * Undo the additions to the prefix map since mark.
 * @param s (Ser*)
 * @param mark (size_t)
 * @return (void)
 */
static void undo_to(Ser* s, size_t mark) {
    while (s->added.n > mark) {
        Added a                    = vec_pop(&s->added);
        *u64map_at(&s->last, a.ns) = a.before;
        --*u64map_at(&s->pairs, pair(a.ns, a.prefix));
    }
}

/**
 * "retrieve a preferred prefix string"; 0 when there is none.
 * @param s (const Ser*)
 * @param prefix (Atom)
 * @param ns (Atom)
 * @return (Atom)
 */
static Atom preferred_prefix(const Ser* s, Atom prefix, Atom ns) {
    if (prefix && found(s, prefix, ns))
        return prefix;
    u32 i = u64map_get(&s->last, ns);
    return i ? s->added.p[i - 1].prefix : 0;
}

/**
 * Make up a prefix ns1, ns2 and so on for a namespace and add it.
 * @param s (Ser*)
 * @param ns (Atom)
 * @return (Atom)
 */
static Atom generate_prefix(Ser* s, Atom ns) {
    char b[16];
    Atom a = atom(str_n(b, (size_t)snprintf(b, sizeof b, "ns%u", s->prefix_index++)));
    add_prefix(s, a, ns);
    return a;
}

/**
 * Return namespace + 1 of a prefix the current element declares, or 0.
 * @param s (const Ser*)
 * @param prefix (Atom)
 * @return (u32)
 */
static u32 local_prefix(const Ser* s, Atom prefix) {
    return u64map_get(&s->locals, pair(s->serial, prefix));
}

/**
 * Append text unescaped.
 * @param s (Ser*)
 * @param t (Str)
 * @return (void)
 */
static void put(Ser* s, Str t) { buf_puts(s->out, t); }

/**
 * Append escaped text; attr also escapes quotes, tabs and line ends.
 * @param s (Ser*)
 * @param t (Str)
 * @param attr (bool)
 * @return (void)
 */
static void escaped(Ser* s, Str t, bool attr) {
    if (s->wf && !xml_all_chars(t))
        s->failed = true;
    const char *p = t.p, *end = t.p + t.n;
    while (p < end) {
        const char* run = p;
        Str r           = {NULL, 0};
        for (; p < end; p++) {
            switch (*p) {
            case '&':
                r = S("&amp;");
                break;
            case '<':
                r = S("&lt;");
                break;
            case '>':
                r = S("&gt;");
                break;
            case '"':
                if (attr)
                    r = S("&quot;");
                break;
            case '\t':
                if (attr)
                    r = S("&#9;");
                break;
            case '\n':
                if (attr)
                    r = S("&#xA;");
                break;
            case '\r':
                if (attr)
                    r = S("&#xD;");
                break;
            }
            if (r.p)
                break;
        }
        buf_put(s->out, run, (size_t)(p - run));
        if (r.p) {
            put(s, r);
            p++;
        }
    }
}

/**
 * Append a space and an attribute with its value escaped.
 * @param s (Ser*)
 * @param prefix (Atom)
 * @param local (Str)
 * @param value (Str)
 * @return (void)
 */
static void put_attr(Ser* s, Atom prefix, Str local, Str value) {
    buf_putc(s->out, ' ');
    if (prefix) {
        put(s, atom_str(prefix));
        buf_putc(s->out, ':');
    }
    put(s, local);
    put(s, S("=\""));
    escaped(s, value, true);
    buf_putc(s->out, '"');
}

/**
 * local name acceptable under "require well-formed"
 * @param s (Ser*)
 * @param local (Str)
 * @return (void)
 */
static void check_name(Ser* s, Str local) {
    if (s->wf && !xml_is_ncname(local))
        s->failed = true;
}

/**
 * "record the namespace information". Returns whether there is a default namespace declaration.
 * @param s (Ser*)
 * @param e (const Element*)
 * @param def (Atom*)
 * @return (bool)
 */
static bool record_namespaces(Ser* s, const Element* e, Atom* def) {
    bool have = false;
    *def      = 0;
    for (size_t i = 0; i < e->attrs.n; i++) {
        const Attr* a = &e->attrs.p[i];
        if (a->ns != NS_XMLNS)
            continue;
        Atom ns = a->value.n ? atom(a->value) : 0;
        if (!a->prefix) {
            have = true;
            *def = ns;
            continue;
        }
        if (ns == ns_atom(NS_XML) || found(s, a->local, ns))
            continue;
        add_prefix(s, a->local, ns);
        *u64map_at(&s->locals, pair(s->serial, a->local)) = ns + 1;
    }
    return have;
}

/**
 * Order u64 values for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_u64(const void* a, const void* b) {
    u64 x = *(const u64*)a, y = *(const u64*)b;
    return x < y ? -1 : x > y;
}

/**
 * Tell whether two attributes have the same namespace and local name.
 * @param e (const Element*)
 * @return (bool)
 */
static bool duplicate_attrs(const Element* e) {
    size_t n = e->attrs.n;
    if (n < 2)
        return false;
    u64* k = xreallocarray(NULL, n, sizeof *k);
    for (size_t i = 0; i < n; i++)
        k[i] = pair(e->attrs.p[i].ns_uri, e->attrs.p[i].local);
    qsort(k, n, sizeof *k, by_u64);
    bool dup = false;
    for (size_t i = 1; i < n; i++)
        dup |= k[i] == k[i - 1];
    free(k);
    return dup;
}

/**
 * Append the attributes, declaring prefixes they need; ignore_def skips xmlns.
 * @param s (Ser*)
 * @param e (const Element*)
 * @param ignore_def (bool)
 * @return (void)
 */
static void attributes(Ser* s, const Element* e, bool ignore_def) {
    if (s->wf && duplicate_attrs(e))
        s->failed = true;
    for (size_t i = 0; i < e->attrs.n; i++) {
        const Attr* a  = &e->attrs.p[i];
        Str local      = atom_str(a->local);
        Atom candidate = 0;
        if (a->ns == NS_XMLNS) {
            Atom value = a->value.n ? atom(a->value) : 0;
            if (value == ns_atom(NS_XML) || (!a->prefix && ignore_def))
                continue;
            if (a->prefix) {
                u32 l = local_prefix(s, a->local);
                if ((!l || l != value + 1) && found(s, a->local, value))
                    continue;
            }
            if (s->wf && value == ns_atom(NS_XMLNS))
                s->failed = true;
            if (s->wf && a->prefix && !value)
                s->failed = true;
            if (a->prefix == A_xmlns)
                candidate = A_xmlns;
        } else if (a->ns_uri) {
            candidate = preferred_prefix(s, a->prefix, a->ns_uri);
            if (!candidate) {
                if (a->prefix && !local_prefix(s, a->prefix))
                    add_prefix(s, candidate = a->prefix, a->ns_uri);
                else
                    candidate = generate_prefix(s, a->ns_uri);
                *u64map_at(&s->locals, pair(s->serial, candidate)) = a->ns_uri + 1;
                put_attr(s, A_xmlns, atom_str(candidate), atom_str(a->ns_uri));
            }
        } else if (a->local == A_xmlns) {
            if (s->wf)
                s->failed = true;
            continue;
        }
        check_name(s, local);
        put_attr(s, candidate, local, a->value);
    }
}

/**
 * Tell whether an HTML element is written with " />" when it is empty.
 * @param e (const Element*)
 * @return (bool)
 */
static bool is_void(const Element* e) {
    switch (e->tag) {
    case T_area:
    case T_base:
    case T_basefont:
    case T_bgsound:
    case T_br:
    case T_col:
    case T_embed:
    case T_frame:
    case T_hr:
    case T_img:
    case T_input:
    case T_keygen:
    case T_link:
    case T_meta:
    case T_param:
    case T_source:
    case T_track:
    case T_wbr:
        return true;
    default:
        return str_eq(atom_str(e->tag), S("menuitem"));
    }
}

/**
 * Return the qualified name, allocated in the serializer's arena when prefixed.
 * @param s (Ser*)
 * @param prefix (Atom)
 * @param local (Str)
 * @return (Str)
 */
static Str qualified(Ser* s, Atom prefix, Str local) {
    return prefix ? arena_printf(&s->mem, STR_FMT ":" STR_FMT, STR_ARG(atom_str(prefix)),
                                 STR_ARG(local))
                  : local;
}

/**
 * Append a start tag with its declarations and schedule the children.
 * @param s (Ser*)
 * @param e (const Element*)
 * @param inherited (Atom)
 * @return (void)
 */
static void element(Ser* s, const Element* e, Atom inherited) {
    size_t mark = s->added.n;
    Atom ns     = e->ns == NS_OTHER ? e->ns_other : ns_atom((Namespace)e->ns), def;
    Str local   = atom_str(e->tag), qname;
    s->serial++;
    check_name(s, local);
    bool have_def = record_namespaces(s, e, &def), ignore_def = false;
    buf_putc(s->out, '<');
    if (inherited == ns) {
        ignore_def = have_def;
        put(s, qname = qualified(s, e->ns == NS_XML ? ATOM("xml") : 0, local));
    } else {
        Atom prefix = e->prefix, candidate = preferred_prefix(s, prefix, ns);
        if (prefix == A_xmlns) {
            if (s->wf)
                s->failed = true;
            candidate = prefix;
        }
        if (candidate) {
            put(s, qname = qualified(s, candidate, local));
            if (have_def && def != ns_atom(NS_XML))
                inherited = def;
        } else if (prefix) {
            if (local_prefix(s, prefix))
                prefix = generate_prefix(s, ns);
            else
                add_prefix(s, prefix, ns);
            put(s, qname = qualified(s, prefix, local));
            put_attr(s, A_xmlns, atom_str(prefix), atom_str(ns));
            if (have_def)
                inherited = def;
        } else {
            inherited = ns;
            put(s, qname = local);
            if (!have_def || def != ns || !ns) {
                ignore_def = true;
                put_attr(s, 0, S("xmlns"), atom_str(ns));
            }
        }
    }
    attributes(s, e, ignore_def);
    const Node* child = e->n.first;
    if (e->ns == NS_HTML && e->tag == T_template && e->content)
        child = e->content->first;
    if (!e->n.first && (e->ns != NS_HTML || is_void(e))) {
        put(s, e->ns == NS_HTML ? S(" />") : S("/>"));
        undo_to(s, mark);
        return;
    }
    buf_putc(s->out, '>');
    vec_push(&s->levels, (Level){child, inherited, qname, mark});
}

/**
 * Append a node that is no element.
 * @param s (Ser*)
 * @param n (const Node*)
 * @return (void)
 */
static void leaf(Ser* s, const Node* n) {
    Str data = n->type == NODE_DOCTYPE ? (Str){NULL, 0} : buf_str(&((const Text*)n)->data);
    if (s->wf && n->type != NODE_CDATA && !xml_all_chars(data))
        s->failed = true;
    switch (n->type) {
    case NODE_TEXT:
        escaped(s, data, false);
        break;
    case NODE_CDATA:
        put(s, S("<![CDATA["));
        put(s, data);
        put(s, S("]]>"));
        break;
    case NODE_COMMENT:
        if (s->wf && (str_find(data, S("--")) >= 0 || str_ends(data, S("-"))))
            s->failed = true;
        put(s, S("<!--"));
        put(s, data);
        put(s, S("-->"));
        break;
    case NODE_PI: {
        Str target = ((const ProcInst*)n)->target;
        if (s->wf && (str_find_ch(target, ':') >= 0 || str_ieq(target, S("xml")) ||
                      str_find(data, S("?>")) >= 0))
            s->failed = true;
        put(s, S("<?"));
        put(s, target);
        buf_putc(s->out, ' ');
        put(s, data);
        put(s, S("?>"));
        break;
    }
    case NODE_DOCTYPE: {
        const Doctype* d = (const Doctype*)n;
        if (s->wf &&
            (!xml_is_pubid(d->public_id) || !xml_all_chars(d->system_id) ||
             (str_find_ch(d->system_id, '"') >= 0 && str_find_ch(d->system_id, '\'') >= 0)))
            s->failed = true;
        put(s, S("<!DOCTYPE "));
        put(s, d->name);
        if (d->public_id.n) {
            put(s, S(" PUBLIC \""));
            put(s, d->public_id);
            buf_putc(s->out, '"');
        } else if (d->system_id.n)
            put(s, S(" SYSTEM"));
        if (d->system_id.n) {
            put(s, S(" \""));
            put(s, d->system_id);
            buf_putc(s->out, '"');
        }
        buf_putc(s->out, '>');
        break;
    }
    default:
        break;
    }
}

/**
 * Append the XML of n or its children; false when not well-formed, out is then unchanged.
 * @param n (const Node*)
 * @param outer (bool)
 * @param well_formed (bool)
 * @param out (Buf*)
 * @return (bool)
 */
bool xml_serialize(const Node* n, bool outer, bool well_formed, Buf* out) {
    Ser s          = {.out = out, .wf = well_formed, .prefix_index = 1};
    size_t start   = out->n;
    bool container = n->type == NODE_DOCUMENT || n->type == NODE_FRAGMENT;
    add_prefix(&s, ATOM("xml"), ns_atom(NS_XML));
    if (n->type == NODE_DOCUMENT && well_formed && !el_first_child(n))
        s.failed = true;
    if (container || !outer) {
        const Node* kids = n->first;
        if (el_is(n, T_template) && ((const Element*)n)->content)
            kids = ((const Element*)n)->content->first;
        vec_push(&s.levels, (Level){kids, 0, {NULL, 0}, s.added.n});
    } else if (is_el(n))
        element(&s, (const Element*)n, 0);
    else
        leaf(&s, n);
    while (s.levels.n && !s.failed) {
        Level* l      = &vec_last(&s.levels);
        const Node* c = l->next;
        if (c) {
            l->next = c->next;
            if (is_el(c))
                element(&s, (const Element*)c, l->inherited);
            else
                leaf(&s, c);
            continue;
        }
        if (l->qname.p) {
            put(&s, S("</"));
            put(&s, l->qname);
            buf_putc(out, '>');
        }
        undo_to(&s, l->added);
        s.levels.n--;
    }
    if (s.failed)
        out->n = start;
    u64map_free(&s.last);
    u64map_free(&s.pairs);
    u64map_free(&s.locals);
    vec_free(&s.added);
    vec_free(&s.levels);
    arena_free(&s.mem);
    return !s.failed;
}
