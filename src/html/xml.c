#include "xml_int.h"
#include "../dom/dom_int.h"
#include <stdarg.h>
#include <stdio.h>

enum { MAX_DEPTH = 2048, MAX_ENTITY_DEPTH = 40 };

#define XML_URI "http://www.w3.org/XML/1998/namespace"
#define XMLNS_URI "http://www.w3.org/2000/xmlns/"

/**
 * Tell whether c matches the XML production Char.
 * @param c (u32)
 * @return (bool)
 */
bool xml_is_char(u32 c) {
    return c >= 0x20
               ? c <= 0xD7FF || (c >= 0xE000 && c <= 0xFFFD) || (c >= 0x10000 && c <= 0x10FFFF)
               : c == 9 || c == 10 || c == 13;
}

/**
 * Tell whether c can start a name; the colon does not count.
 * @param c (u32)
 * @return (bool)
 */
bool xml_name_start(u32 c) {
    if (c < 0x80)
        return ch_alpha((int)c) || c == '_';
    static const u32 r[][2] = {{0xC0, 0xD6},     {0xD8, 0xF6},     {0xF8, 0x2FF},
                               {0x370, 0x37D},   {0x37F, 0x1FFF},  {0x200C, 0x200D},
                               {0x2070, 0x218F}, {0x2C00, 0x2FEF}, {0x3001, 0xD7FF},
                               {0xF900, 0xFDCF}, {0xFDF0, 0xFFFD}, {0x10000, 0xEFFFF}};
    for (size_t i = 0; i < ARRAY_LEN(r); i++)
        if (c <= r[i][1])
            return c >= r[i][0];
    return false;
}

/**
 * Tell whether c can occur in a name; the colon does not count.
 * @param c (u32)
 * @return (bool)
 */
bool xml_name_char(u32 c) {
    if (c < 0x80)
        return ch_alpha((int)c) || ch_digit((int)c) || c == '_' || c == '-' || c == '.';
    return c == 0xB7 || (c >= 0x300 && c <= 0x36F) || (c >= 0x203F && c <= 0x2040) ||
           xml_name_start(c);
}

/**
 * Tell whether s is a name without colons.
 * @param s (Str)
 * @return (bool)
 */
bool xml_is_ncname(Str s) {
    const char *p = s.p, *end = s.p + s.n;
    if (!s.n || !xml_name_start(utf8_next(&p, end)))
        return false;
    while (p < end)
        if (!xml_name_char(utf8_next(&p, end)))
            return false;
    return true;
}

/**
 * Tell whether every code point of s matches Char.
 * @param s (Str)
 * @return (bool)
 */
bool xml_all_chars(Str s) {
    for (const char *p = s.p, *end = s.p + s.n; p < end;)
        if (!xml_is_char(utf8_next(&p, end)))
            return false;
    return true;
}

/**
 * Return the slot of a stored key, or the free one where it belongs.
 * @param m (const U64Map*)
 * @param stored (u64)
 * @return (size_t)
 */
static size_t u64map_find(const U64Map* m, u64 stored) {
    size_t i = (size_t)((stored * 0x9E3779B97F4A7C15ull) >> 20) & (m->cap - 1);
    while (m->k[i] && m->k[i] != stored)
        i = (i + 1) & (m->cap - 1);
    return i;
}

/**
 * Return the value of a key, 0 when it is missing.
 * @param m (const U64Map*)
 * @param key (u64)
 * @return (u32)
 */
u32 u64map_get(const U64Map* m, u64 key) { return m->cap ? m->v[u64map_find(m, key + 1)] : 0; }

/**
 * Return the value slot of a key, inserted as 0; valid until the next insert.
 * @param m (U64Map*)
 * @param key (u64)
 * @return (u32*)
 */
u32* u64map_at(U64Map* m, u64 key) {
    if ((m->n + 1) * 2 > m->cap) {
        U64Map old = *m;
        m->cap     = old.cap ? old.cap * 2 : 16;
        m->k       = xcalloc(m->cap, sizeof *m->k);
        m->v       = xcalloc(m->cap, sizeof *m->v);
        for (size_t i = 0; i < old.cap; i++)
            if (old.k[i]) {
                size_t j = u64map_find(m, old.k[i]);
                m->k[j]  = old.k[i];
                m->v[j]  = old.v[i];
            }
        free(old.k);
        free(old.v);
    }
    size_t i = u64map_find(m, key + 1);
    if (!m->k[i]) {
        m->k[i] = key + 1;
        m->n++;
    }
    return &m->v[i];
}

/**
 * Free the map and leave it empty.
 * @param m (U64Map*)
 * @return (void)
 */
void u64map_free(U64Map* m) {
    free(m->k);
    free(m->v);
    *m = (U64Map){0};
}

/**
 * Return the cursor's offset in the document, the reference while inside an entity.
 * @param p (const XmlParser*)
 * @return (size_t)
 */
static size_t document_offset(const XmlParser* p) {
    return p->in.n ? (size_t)((p->in.n > 1 ? p->in.p[0].p : p->p) - p->src.p) : 0;
}

/**
 * Record an error unless there is one already; always returns false.
 * @param p (XmlParser*)
 * @param fmt (const char*)
 * @return (bool)
 */
bool xml_fail(XmlParser* p, const char* fmt, ...) {
    if (p->err)
        return false;
    Buf b = {0};
    if (p->bad_char >= 0 && p->in.n == 1 && p->end - p->p < 4) {
        buf_puts(&b, S("character not allowed in XML"));
        p->p = p->end;
    } else {
        char msg[256];
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(msg, sizeof msg, fmt, ap);
        va_end(ap);
        for (const char *s = msg, *end = msg + strlen(msg); s < end;)
            buf_put_cp(&b, utf8_next(&s, end));
    }
    p->err = str_dupz(buf_str(&b));
    buf_free(&b);
    return false;
}

#define Q(s) (int)MIN((s).n, 60), (s).p

/**
 * Skip white space; true when there was some.
 * @param p (XmlParser*)
 * @return (bool)
 */
bool xml_skip_ws(XmlParser* p) {
    const char* s = p->p;
    while (p->p < p->end && xml_ws(*p->p))
        p->p++;
    return p->p != s;
}

/**
 * Read a name, colons included; fails with "expected what" when there is none.
 * @param p (XmlParser*)
 * @param out (Str*)
 * @param what (const char*)
 * @return (bool)
 */
bool xml_name(XmlParser* p, Str* out, const char* what) {
    const char* s = p->p;
    for (bool first = true; s < p->end; first = false) {
        const char* was = s;
        u8 c            = (u8)*s;
        if (c < 0x80) {
            if (!(ch_alpha(c) || c == '_' || c == ':' ||
                  (!first && (ch_digit(c) || c == '-' || c == '.'))))
                break;
            s++;
            continue;
        }
        u32 cp = utf8_next(&s, p->end);
        if (!(first ? xml_name_start(cp) : xml_name_char(cp))) {
            s = was;
            break;
        }
    }
    if (s == p->p)
        XML_FAIL(p, "expected %s", what);
    *out = str_n(p->p, (size_t)(s - p->p));
    p->p = s;
    return true;
}

/**
 * Read a quoted literal without its quotes; false when malformed.
 * @param p (XmlParser*)
 * @param out (Str*)
 * @param what (const char*)
 * @return (bool)
 */
bool xml_quoted(XmlParser* p, Str* out, const char* what) {
    if (p->p >= p->end || (*p->p != '"' && *p->p != '\''))
        XML_FAIL(p, "expected a quoted %s", what);
    const char* e = memchr(p->p + 1, *p->p, (size_t)(p->end - p->p - 1));
    if (!e)
        XML_FAIL(p, "%s is not terminated", what);
    *out = str_n(p->p + 1, (size_t)(e - p->p - 1));
    p->p = e + 1;
    return true;
}

/**
 * Read a character reference with *s behind "&#"; false when malformed.
 * @param p (XmlParser*)
 * @param s (const char**)
 * @param end (const char*)
 * @param cp (u32*)
 * @return (bool)
 */
bool xml_char_ref(XmlParser* p, const char** s, const char* end, u32* cp) {
    const char* q = *s;
    u32 v         = 0;
    bool hex = q < end && *q == 'x', any = false;
    for (q += hex; q < end; q++) {
        int h = ch_hex((u8)*q);
        if (h < 0 || (!hex && h > 9))
            break;
        v   = MIN(v * (hex ? 16 : 10) + (u32)h, 0x110000);
        any = true;
    }
    if (!any || q >= end || *q != ';')
        XML_FAIL(p, "malformed character reference");
    if (!xml_is_char(v))
        XML_FAIL(p, "character reference to a character not allowed in XML");
    *s  = q + 1;
    *cp = v;
    return true;
}

/**
 * Reads "name;" after '&'.
 * @param p (XmlParser*)
 * @param s (const char**)
 * @param end (const char*)
 * @param name (Str*)
 * @return (bool)
 */
static bool entity_name(XmlParser* p, const char** s, const char* end, Str* name) {
    const char* q   = memchr(*s, ';', MIN((size_t)(end - *s), 4096));
    ptrdiff_t colon = q ? str_find_ch(str_n(*s, (size_t)(q - *s)), ':') : -1;
    if (!q || colon >= 0 || !xml_is_ncname(str_n(*s, (size_t)(q - *s))))
        XML_FAIL(p, "'&' does not start a well-formed reference");
    *name = str_n(*s, (size_t)(q - *s));
    *s    = q + 1;
    return true;
}

/**
 * Return the character of a predefined entity, or 0.
 * @param n (Str)
 * @return (char)
 */
static char predefined(Str n) {
    return str_eq(n, S("lt"))     ? '<'
           : str_eq(n, S("gt"))   ? '>'
           : str_eq(n, S("amp"))  ? '&'
           : str_eq(n, S("quot")) ? '"'
           : str_eq(n, S("apos")) ? '\''
                                  : 0;
}

/**
 * Charge n bytes of expansion; false when the budget is used up.
 * @param p (XmlParser*)
 * @param n (size_t)
 * @return (bool)
 */
bool xml_spend(XmlParser* p, size_t n) {
    p->spent += n;
    if (p->spent > p->budget)
        XML_FAIL(p, "entity expansion is too large");
    return true;
}

/**
 * Continue the input with the text of an entity; false on recursion or a limit.
 * @param p (XmlParser*)
 * @param e (XmlEntity*)
 * @param name (Str)
 * @return (bool)
 */
bool xml_push_entity(XmlParser* p, XmlEntity* e, Str name) {
    if (e->open)
        XML_FAIL(p, "entity '%.*s' refers to itself", Q(name));
    if (p->in.n > MAX_ENTITY_DEPTH)
        XML_FAIL(p, "entities are nested too deeply");
    if (!xml_spend(p, e->text.n + 16))
        return false;
    vec_last(&p->in).p = p->p;
    e->open            = true;
    vec_push(&p->in, (XmlFrame){e->text.p, e->text.p, e->text.p + e->text.n, e, p->open.n});
    p->p   = e->text.p;
    p->end = p->p + e->text.n;
    return true;
}

/**
 * Return to the input around an entity; false when it left an element open.
 * @param p (XmlParser*)
 * @return (bool)
 */
bool xml_pop_entity(XmlParser* p) {
    XmlFrame f = vec_pop(&p->in);
    if (f.ent)
        f.ent->open = false;
    p->p   = vec_last(&p->in).p;
    p->end = vec_last(&p->in).end;
    if (f.depth != p->open.n)
        XML_FAIL(p, "an element starts and ends in different entities");
    return true;
}

typedef enum { ENT_ERROR, ENT_TEXT, ENT_PUSH, ENT_SKIP } EntKind;

/**
 * What a general entity reference stands for.
 * @param p (XmlParser*)
 * @param name (Str)
 * @param in_attr (bool)
 * @param text (Str*)
 * @param ent (XmlEntity**)
 * @return (EntKind)
 */
static EntKind lookup_entity(XmlParser* p, Str name, bool in_attr, Str* text, XmlEntity** ent) {
    static const char pre[][2] = {"<", ">", "&", "\"", "'"};
    char c                     = predefined(name);
    if (c)
        for (size_t i = 0; i < ARRAY_LEN(pre); i++)
            if (pre[i][0] == c) {
                *text = str_n(pre[i], 1);
                return ENT_TEXT;
            }
    XmlEntity* e = map_get(&p->entities, name);
    if (e) {
        if (e->unparsed) {
            xml_fail(p, "reference to unparsed entity '%.*s'", Q(name));
            return ENT_ERROR;
        }
        if (!e->external) {
            *ent = e;
            return ENT_PUSH;
        }
        if (in_attr) {
            xml_fail(p, "reference to external entity '%.*s' in an attribute", Q(name));
            return ENT_ERROR;
        }
        return ENT_SKIP;
    }
    if (p->html_entities && (*text = xml_html_entity(name)).p)
        return ENT_TEXT;
    if (p->unread_dtd && !p->standalone && !p->html_entities)
        return ENT_SKIP;
    xml_fail(p, "entity '%.*s' is not defined", Q(name));
    return ENT_ERROR;
}

/**
 * Attribute-value normalization of raw, appended to out.
 * @param p (XmlParser*)
 * @param raw (Str)
 * @param out (Buf*)
 * @return (bool)
 */
bool xml_expand_value(XmlParser* p, Str raw, Buf* out) {
    struct {
        const char *p, *end;
        XmlEntity* e;
    } st[MAX_ENTITY_DEPTH + 1];

    int n     = 0;
    st[0].p   = raw.p;
    st[0].end = raw.p + raw.n;
    st[0].e   = NULL;
    bool ok   = true;
    while (ok) {
        const char *s = st[n].p, *end = st[n].end;
        const char* run = s;
        while (s < end && *s != '&' && *s != '<' && (u8)*s >= 0x20)
            s++;
        buf_put(out, run, (size_t)(s - run));
        st[n].p = s;
        if (s == end) {
            if (!n)
                return true;
            st[n--].e->open = false;
            continue;
        }
        if (*s == '<') {
            ok = xml_fail(p, "'<' in an attribute value");
            break;
        }
        if (*s != '&') {
            buf_putc(out, ' ');
            st[n].p++;
            continue;
        }
        s++;
        if (s < end && *s == '#') {
            u32 cp;
            s++;
            if (!(ok = xml_char_ref(p, &s, end, &cp)))
                break;
            buf_put_cp(out, cp);
            st[n].p = s;
            continue;
        }
        Str name, text;
        XmlEntity* e = NULL;
        if (!(ok = entity_name(p, &s, end, &name)))
            break;
        st[n].p = s;
        switch (lookup_entity(p, name, true, &text, &e)) {
        case ENT_ERROR:
            ok = false;
            break;
        case ENT_TEXT:
            buf_puts(out, text);
            break;
        case ENT_SKIP:
            break;
        case ENT_PUSH:
            if (e->open)
                ok = xml_fail(p, "entity '%.*s' refers to itself", Q(name));
            else if (n == MAX_ENTITY_DEPTH)
                ok = xml_fail(p, "entities are nested too deeply");
            else if ((ok = xml_spend(p, e->text.n + 16))) {
                e->open = true;
                n++;
                st[n].p   = e->text.p;
                st[n].end = e->text.p + e->text.n;
                st[n].e   = e;
            }
            break;
        }
    }
    while (n)
        st[n--].e->open = false;
    return false;
}

/**
 * Collapse and trim the spaces of b from an offset on.
 * @param b (Buf*)
 * @param from (size_t)
 * @return (void)
 */
static void collapse_spaces(Buf* b, size_t from) {
    size_t w = from;
    for (size_t r = from; r < b->n; r++)
        if (b->p[r] != ' ' || (w > from && b->p[w - 1] != ' '))
            b->p[w++] = b->p[r];
    if (w > from && b->p[w - 1] == ' ')
        w--;
    b->n = w;
}

/**
 * Return the node that takes new children.
 * @param p (XmlParser*)
 * @return (Node*)
 */
static Node* insertion_parent(XmlParser* p) {
    return p->open.n ? vec_last(&p->open).into : p->root;
}

/**
 * Append the pending character data as a text node.
 * @param p (XmlParser*)
 * @return (void)
 */
static void flush_text(XmlParser* p) {
    if (!p->text.n)
        return;
    node_append(insertion_parent(p), text_new(p->d, buf_str(&p->text)));
    p->text.n = 0;
}

/**
 * Bind a prefix (0 for the default) to a namespace, hiding an outer binding.
 * @param p (XmlParser*)
 * @param prefix (Atom)
 * @param uri (Atom)
 * @return (void)
 */
static void bind_prefix(XmlParser* p, Atom prefix, Atom uri) {
    u32* top = u64map_at(&p->binding, prefix);
    vec_push(&p->binds, (XmlBind){prefix, uri, *top});
    *top = (u32)p->binds.n;
}

/**
 * Undo the bindings made since mark.
 * @param p (XmlParser*)
 * @param mark (size_t)
 * @return (void)
 */
static void unbind_to(XmlParser* p, size_t mark) {
    while (p->binds.n > mark) {
        XmlBind b                         = vec_pop(&p->binds);
        *u64map_at(&p->binding, b.prefix) = b.outer;
    }
}

/**
 * False when the prefix is not bound.
 * @param p (XmlParser*)
 * @param prefix (Atom)
 * @param uri (Atom*)
 * @return (bool)
 */
static bool resolve(XmlParser* p, Atom prefix, Atom* uri) {
    u32 i = u64map_get(&p->binding, prefix);
    *uri  = i ? p->binds.p[i - 1].uri : 0;
    return i || !prefix;
}

/**
 * Split a qualified name; false when it is not valid.
 * @param p (XmlParser*)
 * @param q (Str)
 * @param prefix (Str*)
 * @param local (Str*)
 * @return (bool)
 */
static bool split_qname(XmlParser* p, Str q, Str* prefix, Str* local) {
    ptrdiff_t c = str_find_ch(q, ':');
    *prefix     = c < 0 ? S("") : str_sub(q, 0, (size_t)c);
    *local      = c < 0 ? q : str_sub(q, (size_t)c + 1, q.n);
    if (c >= 0) {
        const char* s = local->p;
        if (!c || !local->n || str_find_ch(*local, ':') >= 0 ||
            !xml_name_start(utf8_next(&s, local->p + local->n)))
            XML_FAIL(p, "'%.*s' is not a valid qualified name", Q(q));
    }
    return true;
}

/**
 * Bind a declared prefix; false for a declaration that is forbidden.
 * @param p (XmlParser*)
 * @param prefix (Str)
 * @param uri (Str)
 * @return (bool)
 */
static bool declare_namespace(XmlParser* p, Str prefix, Str uri) {
    bool is_xml = str_eq(uri, S(XML_URI));
    if (str_eq(prefix, S("xmlns")))
        XML_FAIL(p, "the prefix 'xmlns' cannot be declared");
    if (str_eq(prefix, S("xml")) != is_xml)
        XML_FAIL(p, "the prefix 'xml' and its namespace belong together");
    if (str_eq(uri, S(XMLNS_URI)))
        XML_FAIL(p, "the xmlns namespace cannot be declared");
    if (prefix.n && !uri.n)
        XML_FAIL(p, "the prefix '%.*s' cannot be undeclared", Q(prefix));
    if (!is_xml)
        bind_prefix(p, prefix.n ? atom(prefix) : 0, uri.n ? atom(uri) : 0);
    return true;
}

/**
 * Tell whether an attribute name is a namespace declaration.
 * @param name (Str)
 * @return (bool)
 */
static bool is_xmlns(Str name) {
    return str_starts(name, S("xmlns")) && (name.n == 5 || name.p[5] == ':');
}

/**
 * Normalize the read attributes by their declared types and add the defaults.
 * @param p (XmlParser*)
 * @param l (const XmlAttList*)
 * @return (bool)
 */
static bool apply_attlist(XmlParser* p, const XmlAttList* l) {
    size_t given = p->attrs.n;
    U64Map index = {0};
    for (size_t i = 0; i < given; i++)
        *u64map_at(&index, atom(p->attrs.p[i].name)) = (u32)i + 1;
    bool ok = xml_spend(p, l->d.n * 16);
    for (size_t i = 0; ok && i < l->d.n; i++) {
        const XmlAttDecl* d = &l->d.p[i];
        u32 at              = u64map_get(&index, atom(d->name));
        if (at) {
            XmlAttr* a = &p->attrs.p[at - 1];
            if (d->cdata)
                continue;
            Str raw    = a->in_buf ? str_n(p->vals.p + a->off, a->value.n) : a->value;
            char* copy = str_dupz(raw);
            size_t off = p->vals.n;
            buf_put(&p->vals, copy, raw.n);
            free(copy);
            collapse_spaces(&p->vals, off);
            a->in_buf  = true;
            a->off     = off;
            a->value.n = p->vals.n - off;
        } else if (d->has_default) {
            size_t off = p->vals.n;
            ok         = xml_spend(p, d->name.n + d->value.n + 64) &&
                 xml_expand_value(p, d->value, &p->vals);
            if (ok && !d->cdata)
                collapse_spaces(&p->vals, off);
            vec_push(&p->attrs, (XmlAttr){d->name, str_n(NULL, p->vals.n - off), off, true});
        }
    }
    u64map_free(&index);
    return ok;
}

/**
 * Reads attributes up to '>' or '/>' into p->attrs.
 * @param p (XmlParser*)
 * @param tag (Str)
 * @return (bool)
 */
static bool read_attributes(XmlParser* p, Str tag) {
    p->attrs.n = p->vals.n = 0;
    for (;;) {
        bool ws = xml_skip_ws(p);
        if (p->p >= p->end)
            XML_FAIL(p, "the start tag '%.*s' is not terminated", Q(tag));
        if (*p->p == '>' || *p->p == '/')
            break;
        if (!ws)
            XML_FAIL(p, "attributes must be separated by white space");
        XmlAttr a = {0};
        if (!xml_name(p, &a.name, "an attribute name"))
            return false;
        xml_skip_ws(p);
        if (p->p >= p->end || *p->p != '=')
            XML_FAIL(p, "attribute '%.*s' has no value", Q(a.name));
        p->p++;
        xml_skip_ws(p);
        if (!xml_quoted(p, &a.value, "attribute value"))
            return false;
        for (size_t i = 0; i < a.value.n && !a.in_buf; i++) {
            u8 c     = (u8)a.value.p[i];
            a.in_buf = c < 0x20 || c == '&' || c == '<';
        }
        if (a.in_buf) {
            a.off = p->vals.n;
            if (!xml_expand_value(p, a.value, &p->vals))
                return false;
            a.value.n = p->vals.n - a.off;
        }
        vec_push(&p->attrs, a);
    }
    XmlAttList* l = p->attlists.n ? map_get(&p->attlists, tag) : NULL;
    return !l || apply_attlist(p, l);
}

/**
 * Tell whether an element is an HTML or SVG script.
 * @param e (const Element*)
 * @return (bool)
 */
static bool is_script(const Element* e) {
    return e->tag == T_script && (e->ns == NS_HTML || e->ns == NS_SVG);
}

/**
 * Bind the namespaces that the read attributes declare; false when one is not allowed.
 * @param p (XmlParser*)
 * @return (bool)
 */
static bool bind_namespaces(XmlParser* p) {
    for (size_t i = 0; i < p->attrs.n; i++) {
        XmlAttr* a = &p->attrs.p[i];
        if (a->in_buf)
            a->value.p = p->vals.p + a->off;
        if (!is_xmlns(a->name))
            continue;
        Str apfx, aloc;
        if (!split_qname(p, a->name, &apfx, &aloc) ||
            !declare_namespace(p, apfx.n ? aloc : S(""), a->value))
            return false;
    }
    return true;
}

/**
 * Give an element the read attributes; false for an undeclared prefix or a duplicate.
 * @param p (XmlParser*)
 * @param e (Element*)
 * @return (bool)
 */
static bool append_attributes(XmlParser* p, Element* e) {
    U64Map seen = {0};
    bool ok     = true;
    for (size_t i = 0; ok && i < p->attrs.n; i++) {
        XmlAttr* a = &p->attrs.p[i];
        Str apfx, aloc;
        Atom auri = 0;
        if (!(ok = split_qname(p, a->name, &apfx, &aloc)))
            break;
        if (is_xmlns(a->name))
            auri = ns_atom(NS_XMLNS);
        else if (apfx.n && !(ok = resolve(p, atom(apfx), &auri))) {
            xml_fail(p, "the namespace prefix '%.*s' is not declared", Q(apfx));
            break;
        }
        u32* dup = u64map_at(&seen, (u64)auri << 32 | atom(aloc));
        if (*dup) {
            ok = xml_fail(p, "attribute '%.*s' appears twice", Q(a->name));
            break;
        }
        *dup = 1;
        el_attr_append(e, atom(a->name), atom(aloc), apfx.n ? atom(apfx) : 0, auri, a->value);
    }
    u64map_free(&seen);
    return ok;
}

/**
 * Parse a start tag and open its element; *empty is set for an empty-element tag.
 * @param p (XmlParser*)
 * @param empty (bool*)
 * @return (bool)
 */
static bool start_tag(XmlParser* p, bool* empty) {
    Str tag, prefix, local;
    p->p++;
    if (!xml_name(p, &tag, "an element name") || !split_qname(p, tag, &prefix, &local) ||
        !read_attributes(p, tag))
        return false;
    *empty = *p->p == '/';
    p->p += *empty;
    if (p->p >= p->end || *p->p != '>')
        XML_FAIL(p, "the start tag '%.*s' is not terminated", Q(tag));
    p->p++;
    if (p->open.n >= MAX_DEPTH)
        XML_FAIL(p, "elements are nested too deeply");
    if (p->phase != XML_CONTENT) {
        if (p->phase == XML_EPILOG)
            XML_FAIL(p, "extra content after the document element");
        p->phase = XML_CONTENT;
    }

    size_t mark = p->binds.n;
    if (!bind_namespaces(p))
        return false;
    Atom uri, pfx = prefix.n ? atom(prefix) : 0;
    if (str_eq(prefix, S("xmlns")))
        XML_FAIL(p, "an element cannot have the prefix 'xmlns'");
    if (!resolve(p, pfx, &uri))
        XML_FAIL(p, "the namespace prefix '%.*s' is not declared", Q(prefix));

    Element* e = el_new(p->d, ns_from_atom(uri), atom(local));
    e->prefix  = pfx;
    if (e->ns == NS_OTHER)
        e->ns_other = uri;
    e->n.from_source = !p->fragment;
    e->n.pins++;
    if (!append_attributes(p, e)) {
        e->n.pins--;
        return false;
    }

    if (is_script(e)) {
        if (p->hooks.script && !p->fragment)
            e->n.parser_inserted = 1;
        else
            e->n.already_started = 1;
    }
    flush_text(p);
    node_append(insertion_parent(p), &e->n);
    Node* into = e->ns == NS_HTML && e->tag == T_template && e->content ? e->content : &e->n;
    vec_push(&p->open, (XmlOpen){e, into, atom(tag), mark});
    return true;
}

/**
 * Pops the current element. May pause.
 * @param p (XmlParser*)
 * @param pause (bool*)
 * @return (void)
 */
static void end_element(XmlParser* p, bool* pause) {
    flush_text(p);
    XmlOpen o = vec_pop(&p->open);
    unbind_to(p, o.binds);
    if (!p->open.n && !p->fragment)
        p->phase = XML_EPILOG;
    if (p->hooks.element_done)
        p->hooks.element_done(p->hooks.ud, o.el);
    if (is_script(o.el) && p->hooks.script && !p->fragment)
        *pause = p->hooks.script(p->hooks.ud, o.el);
    o.el->n.pins--;
}

/**
 * Parse an end tag and close its element; false when it does not match.
 * @param p (XmlParser*)
 * @param pause (bool*)
 * @return (bool)
 */
static bool end_tag(XmlParser* p, bool* pause) {
    Str tag;
    const char* start = p->p;
    p->p += 2;
    if (!xml_name(p, &tag, "an element name"))
        return false;
    xml_skip_ws(p);
    if (p->p >= p->end || *p->p != '>')
        XML_FAIL(p, "the end tag '%.*s' is not terminated", Q(tag));
    if (!p->open.n)
        XML_FAIL(p, "the end tag '%.*s' has no start tag", Q(tag));
    XmlOpen* o = &vec_last(&p->open);
    if (!str_eq(atom_str(o->qname), tag)) {
        Str want = atom_str(o->qname);
        p->p     = start;
        XML_FAIL(p, "expected the end tag '%.*s' but found '%.*s'", Q(want), Q(tag));
    }
    if (p->open.n <= vec_last(&p->in).depth)
        XML_FAIL(p, "an element starts and ends in different entities");
    p->p++;
    end_element(p, pause);
    return true;
}

/**
 * Parse a comment at "<!--"; keep adds it to the tree.
 * @param p (XmlParser*)
 * @param keep (bool)
 * @return (bool)
 */
bool xml_comment(XmlParser* p, bool keep) {
    const char* s = p->p + 4;
    ptrdiff_t e   = str_find(str_n(s, (size_t)(p->end - s)), S("--"));
    if (e < 0)
        XML_FAIL(p, "the comment is not terminated");
    if (s + e + 2 >= p->end || s[e + 2] != '>') {
        p->p = s + e;
        XML_FAIL(p, "'--' inside a comment");
    }
    if (keep) {
        flush_text(p);
        node_append(insertion_parent(p), comment_new(p->d, str_n(s, (size_t)e)));
    }
    p->p = s + e + 3;
    return true;
}

/**
 * Parse a processing instruction at "<?"; keep adds it to the tree.
 * @param p (XmlParser*)
 * @param keep (bool)
 * @return (bool)
 */
bool xml_pi(XmlParser* p, bool keep) {
    Str target;
    p->p += 2;
    if (!xml_name(p, &target, "a processing instruction target"))
        return false;
    if (str_ieq(target, S("xml")))
        XML_FAIL(p, "the XML declaration is only allowed at the start of the document");
    if (str_find_ch(target, ':') >= 0)
        XML_FAIL(p, "':' in a processing instruction target");
    bool ws     = xml_skip_ws(p);
    ptrdiff_t e = str_find(str_n(p->p, (size_t)(p->end - p->p)), S("?>"));
    if (e < 0)
        XML_FAIL(p, "the processing instruction is not terminated");
    if (e && !ws)
        XML_FAIL(p, "expected white space after the processing instruction target");
    if (keep) {
        flush_text(p);
        node_append(insertion_parent(p), pi_new(p->d, target, str_n(p->p, (size_t)e)));
    }
    p->p += e + 2;
    return true;
}

/**
 * Parse a CDATA section into its own node.
 * @param p (XmlParser*)
 * @return (bool)
 */
static bool cdata(XmlParser* p) {
    const char* s = p->p + 9;
    ptrdiff_t e   = str_find(str_n(s, (size_t)(p->end - s)), S("]]>"));
    if (e < 0)
        XML_FAIL(p, "the CDATA section is not terminated");
    flush_text(p);
    node_append(insertion_parent(p), cdata_new(p->d, str_n(s, (size_t)e)));
    p->p = s + e + 3;
    return true;
}

/**
 * Parse a character or entity reference in content.
 * @param p (XmlParser*)
 * @return (bool)
 */
static bool reference(XmlParser* p) {
    const char* s = p->p + 1;
    if (s < p->end && *s == '#') {
        u32 cp;
        s++;
        if (!xml_char_ref(p, &s, p->end, &cp))
            return false;
        p->p = s;
        buf_put_cp(&p->text, cp);
        return true;
    }
    Str name, text;
    XmlEntity* e = NULL;
    if (!entity_name(p, &s, p->end, &name))
        return false;
    EntKind k = lookup_entity(p, name, false, &text, &e);
    if (k == ENT_ERROR)
        return false;
    p->p = s;
    if (k == ENT_TEXT)
        buf_puts(&p->text, text);
    return k != ENT_PUSH || xml_push_entity(p, e, name);
}

/**
 * Collect character data up to the next markup or reference.
 * @param p (XmlParser*)
 * @return (bool)
 */
static bool char_data(XmlParser* p) {
    const char* s = p->p;
    for (; s < p->end && *s != '<' && *s != '&'; s++)
        if (*s == ']' && p->end - s >= 3 && s[1] == ']' && s[2] == '>') {
            p->p = s;
            XML_FAIL(p, "']]>' in character data");
        }
    buf_put(&p->text, p->p, (size_t)(s - p->p));
    p->p = s;
    return true;
}

/**
 * version, encoding and standalone of <?xml ...?>, in that order
 * @param p (XmlParser*)
 * @return (bool)
 */
static bool xml_declaration(XmlParser* p) {
    p->p += 5;
    static const char* const names[] = {"version", "encoding", "standalone"};
    bool ws                          = false;
    for (int i = 0; i < 3; i++) {
        ws |= xml_skip_ws(p);
        if (xml_at(p, S("?>"))) {
            if (!i)
                break;
            p->p += 2;
            return true;
        }
        Str n = str_c(names[i]), v;
        if (!xml_at(p, n)) {
            if (i)
                continue;
            break;
        }
        if (!ws)
            XML_FAIL(p, "expected white space in the XML declaration");
        ws = false;
        p->p += n.n;
        xml_skip_ws(p);
        if (p->p >= p->end || *p->p != '=')
            break;
        p->p++;
        xml_skip_ws(p);
        if (!xml_quoted(p, &v, "value"))
            return false;
        bool ok;
        if (i == 0) {
            ok = v.n > 2 && str_starts(v, S("1."));
            for (size_t k = 2; ok && k < v.n; k++)
                ok = ch_digit(v.p[k]);
        } else if (i == 1) {
            ok = v.n && ch_alpha(v.p[0]);
            for (size_t k = 1; ok && k < v.n; k++)
                ok = ch_alpha(v.p[k]) || ch_digit(v.p[k]) || strchr("._-", v.p[k]);
        } else {
            p->standalone = str_eq(v, S("yes"));
            ok            = p->standalone || str_eq(v, S("no"));
        }
        if (!ok)
            XML_FAIL(p, "'%.*s' is not a valid %s", Q(v), names[i]);
    }
    xml_skip_ws(p);
    if (!xml_at(p, S("?>")))
        XML_FAIL(p, "malformed XML declaration");
    p->p += 2;
    return true;
}

/**
 * One token. Sets phase to XML_DONE at the end of the input.
 * @param p (XmlParser*)
 * @param pause (bool*)
 * @return (bool)
 */
static bool step(XmlParser* p, bool* pause) {
    if (p->p >= p->end) {
        if (p->in.n > 1)
            return xml_pop_entity(p);
        if (p->open.n) {
            Str t = atom_str(vec_last(&p->open).qname);
            XML_FAIL(p, "the element '%.*s' is not closed", Q(t));
        }
        if (p->bad_char >= 0)
            XML_FAIL(p, "character not allowed in XML");
        if (p->phase < XML_CONTENT)
            XML_FAIL(p, "there is no document element");
        flush_text(p);
        p->phase = XML_DONE;
        return true;
    }
    bool content = p->phase == XML_CONTENT;
    if (*p->p == '<') {
        char c = p->p + 1 < p->end ? p->p[1] : 0;
        if (c == '/')
            return end_tag(p, pause);
        if (c == '?')
            return xml_pi(p, true);
        if (xml_at(p, S("<!--")))
            return xml_comment(p, true);
        if (content && xml_at(p, S("<![CDATA[")))
            return cdata(p);
        if (p->phase == XML_PROLOG && xml_at(p, S("<!DOCTYPE"))) {
            p->phase = XML_AFTER_DOCTYPE;
            return xml_doctype(p);
        }
        if (c == '!')
            XML_FAIL(p, "unexpected markup declaration");
        bool empty;
        if (!start_tag(p, &empty))
            return false;
        if (empty)
            end_element(p, pause);
        return true;
    }
    if (!content) {
        if (!xml_skip_ws(p))
            XML_FAIL(p, "text outside the document element");
        return true;
    }
    return *p->p == '&' ? reference(p) : char_data(p);
}

/**
 * Line ends become \n, lone surrogates U+FFFD, and the text is cut at the first forbidden
 * character.
 * @param p (XmlParser*)
 * @param s (Str)
 * @return (void)
 */
static void normalize_input(XmlParser* p, Str s) {
    if (str_starts(s, S("\xEF\xBB\xBF")))
        s = str_sub(s, 3, s.n);
    buf_reserve(&p->src, s.n + 1);
    const char *c = s.p, *end = s.p + s.n;
    p->bad_char = -1;
    while (c < end) {
        const char* run = c;
        while (c < end && (((u8)*c >= 0x20 && (u8)*c < 0x80) || *c == '\n' || *c == '\t'))
            c++;
        buf_put(&p->src, run, (size_t)(c - run));
        if (c == end)
            break;
        if (*c == '\r') {
            c++;
            if (c < end && *c == '\n')
                c++;
            buf_putc(&p->src, '\n');
            continue;
        }
        u32 cp = utf8_next(&c, end);
        if (cp >= 0xD800 && cp <= 0xDFFF)
            cp = 0xFFFD;
        if (!xml_is_char(cp)) {
            p->bad_char = (ptrdiff_t)p->src.n;
            break;
        }
        buf_put_cp(&p->src, cp);
    }
    vec_push(&p->in, (XmlFrame){p->src.p, p->src.p, p->src.p + p->src.n, NULL, 0});
    p->p   = p->src.p;
    p->end = p->p + p->src.n;
}

/**
 * Create a parser that fills d from a copy of the text; free it with xml_parser_free.
 * @param d (Document*)
 * @param utf8 (Str)
 * @param h (const HtmlParserHooks*)
 * @return (XmlParser*)
 */
XmlParser* xml_parser_new(Document* d, Str utf8, const HtmlParserHooks* h) {
    XmlParser* p = xcalloc(1, sizeof *p);
    p->d         = d;
    p->root      = &d->n;
    if (h)
        p->hooks = *h;
    p->budget = 10u << 20;
    if (utf8.n > p->budget / 5)
        p->budget = (u64)utf8.n * 5;
    normalize_input(p, utf8);
    bind_prefix(p, ATOM("xml"), ns_atom(NS_XML));
    return p;
}

/**
 * Free the parser; NULL is allowed. The document stays.
 * @param p (XmlParser*)
 * @return (void)
 */
void xml_parser_free(XmlParser* p) {
    if (!p)
        return;
    for (size_t i = 0; i < p->open.n; i++)
        p->open.p[i].el->n.pins--;
    for (size_t i = 0; i < p->attlists.cap; i++)
        if (p->attlists.ents[i].used) {
            XmlAttList* l = p->attlists.ents[i].val;
            if (l)
                vec_free(&l->d);
        }
    map_free(&p->entities);
    map_free(&p->pentities);
    map_free(&p->attlists);
    vec_free(&p->in);
    vec_free(&p->open);
    vec_free(&p->binds);
    vec_free(&p->attrs);
    u64map_free(&p->binding);
    buf_free(&p->src);
    buf_free(&p->text);
    buf_free(&p->vals);
    arena_free(&p->mem);
    free(p->err);
    free(p);
}

/**
 * Return the error message, owned by the parser, or NULL.
 * @param p (const XmlParser*)
 * @return (const char*)
 */
const char* xml_parser_error(const XmlParser* p) { return p->err; }

/**
 * Replaces the document's content with <parsererror>, in the form the HTML Standard gives
 * DOMParser.
 * @param p (XmlParser*)
 * @return (void)
 */
static void show_error(XmlParser* p) {
    size_t at = MIN(document_offset(p), p->src.n), line = 1, start = 0;
    for (size_t i = 0; i < at; i++)
        if (p->src.p[i] == '\n') {
            line++;
            start = i + 1;
        }
    size_t stop = at;
    while (stop < p->src.n && p->src.p[stop] != '\n' && stop - at < 40)
        stop++;
    size_t col = 1;
    for (size_t i = start; i < at; i++)
        col += ((u8)p->src.p[i] & 0xC0) != 0x80;
    if (at - start > 80)
        start = at - 80;
    while (start < at && ((u8)p->src.p[start] & 0xC0) == 0x80)
        start++;
    while (stop > at && stop < p->src.n && ((u8)p->src.p[stop] & 0xC0) == 0x80)
        stop--;

    while (p->d->n.first)
        node_remove(p->d->n.first);
    Atom uri     = ATOM("http://www.mozilla.org/newlayout/xml/parsererror.xml");
    Element *e   = el_new(p->d, NS_OTHER, ATOM("parsererror")),
            *src = el_new(p->d, NS_OTHER, ATOM("sourcetext"));
    e->ns_other = src->ns_other = uri;
    Buf b                       = {0};
    buf_printf(&b, "XML Parsing Error: %s\nLine Number %zu, Column %zu:", p->err, line, col);
    node_append(&e->n, text_new(p->d, buf_str(&b)));
    b.n = 0;
    buf_put(&b, p->src.p + start, stop - start);
    buf_putc(&b, '\n');
    for (size_t i = start; i < at; i++)
        if (((u8)p->src.p[i] & 0xC0) != 0x80)
            buf_putc(&b, '-');
    buf_putc(&b, '^');
    node_append(&src->n, text_new(p->d, buf_str(&b)));
    buf_free(&b);
    node_append(&e->n, &src->n);
    node_append(&p->d->n, &e->n);
}

/**
 * Parse until the end or an error (true), or until a script pauses it (false).
 * @param p (XmlParser*)
 * @return (bool)
 */
bool xml_parser_run(XmlParser* p) {
    if (!p->declared_xml) {
        p->declared_xml = true;
        if (!p->fragment && xml_at(p, S("<?xml")) && p->end - p->p > 5 && xml_ws(p->p[5]) &&
            !xml_declaration(p))
            goto failed;
    }
    while (p->phase != XML_DONE) {
        bool pause = false;
        if (p->err || !step(p, &pause))
            goto failed;
        if (pause)
            return false;
    }
    return true;
failed:
    if (p->phase != XML_DONE && !p->fragment)
        show_error(p);
    p->phase = XML_DONE;
    return true;
}

/**
 * Parse a complete document; false on error, with a malloc'd message in *err.
 * @param d (Document*)
 * @param utf8 (Str)
 * @param err (Str*)
 * @return (bool)
 */
bool xml_parse(Document* d, Str utf8, Str* err) {
    XmlParser* p = xml_parser_new(d, utf8, NULL);
    xml_parser_run(p);
    bool ok = !p->err;
    if (err)
        *err = ok ? (Str){NULL, 0} : str_c(str_dupz(str_c(p->err)));
    xml_parser_free(p);
    return ok;
}

/**
 * Binds what is in scope on context; seen makes the nearest declaration win.
 * @param p (XmlParser*)
 * @param context (const Element*)
 * @return (void)
 */
static void bind_context(XmlParser* p, const Element* context) {
    U64Map seen                    = {0};
    *u64map_at(&seen, ATOM("xml")) = 1;
    Atom xmlns                     = ns_atom(NS_XMLNS);
    for (const Node* n = &context->n; n; n = n->parent) {
        if (!is_el(n))
            continue;
        const Element* e = (const Element*)n;
        Atom prefix = e->prefix, uri = e->ns == NS_OTHER ? e->ns_other : ns_atom((Namespace)e->ns);
        for (size_t i = 0;; i++) {
            u32* s = u64map_at(&seen, prefix);
            if ((uri || i) && !*s) {
                *s = 1;
                if (uri || !prefix)
                    bind_prefix(p, prefix, uri);
            }
            while (i < e->attrs.n && e->attrs.p[i].ns_uri != xmlns)
                i++;
            if (i >= e->attrs.n)
                break;
            const Attr* a = &e->attrs.p[i];
            prefix        = a->prefix ? a->local : 0;
            uri           = a->value.n ? atom(a->value) : 0;
        }
    }
    u64map_free(&seen);
}

/**
 * Parse s with the namespaces of context into a new fragment; NULL on error.
 * @param d (Document*)
 * @param context (Element*)
 * @param utf8 (Str)
 * @param err (Str*)
 * @return (Node*)
 */
Node* xml_parse_fragment(Document* d, Element* context, Str utf8, Str* err) {
    XmlParser* p = xml_parser_new(d, utf8, NULL);
    Node* f      = fragment_new(d);
    p->root      = f;
    p->fragment  = true;
    p->phase     = XML_CONTENT;
    if (context)
        bind_context(p, context);
    xml_parser_run(p);
    if (err)
        *err = p->err ? str_c(str_dupz(str_c(p->err))) : (Str){NULL, 0};
    if (p->err) {
        while (f->first)
            node_remove(f->first);
        f = NULL;
    }
    xml_parser_free(p);
    return f;
}
