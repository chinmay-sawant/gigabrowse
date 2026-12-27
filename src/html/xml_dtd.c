#include "xml_int.h"
#include "entities.h"
#define Q(s) (int)MIN((s).n, 60), (s).p

/**
 * Return the UTF-8 text of an HTML entity name without semicolon, or a NULL string.
 * @param name (Str)
 * @return (Str)
 */
Str xml_html_entity(Str name) {
    int lo = 0, hi = html_entity_count;
    char key[sizeof html_entities[0].name];
    if (name.n + 1 > sizeof key)
        return (Str){NULL, 0};
    memcpy(key, name.p, name.n);
    key[name.n] = ';';
    while (lo < hi) {
        int mid             = (lo + hi) / 2;
        const HtmlEntity* e = &html_entities[mid];
        int c               = str_cmp(str_n(key, name.n + 1), str_n(e->name, e->len));
        if (!c)
            return str_n(e->utf8, e->ulen);
        if (c < 0)
            hi = mid;
        else
            lo = mid + 1;
    }
    return (Str){NULL, 0};
}

/**
 * Skip white space; fails when there is none.
 * @param p (XmlParser*)
 * @return (bool)
 */
static bool need_ws(XmlParser* p) {
    if (!xml_skip_ws(p))
        XML_FAIL(p, "expected white space");
    return true;
}

/**
 * Skip white space and the ">" that ends a declaration; fails when it is missing.
 * @param p (XmlParser*)
 * @param what (const char*)
 * @return (bool)
 */
static bool need_gt(XmlParser* p, const char* what) {
    xml_skip_ws(p);
    if (p->p >= p->end || *p->p != '>')
        XML_FAIL(p, "malformed %s declaration", what);
    p->p++;
    return true;
}

/**
 * Tell whether s has only characters allowed in a public identifier.
 * @param s (Str)
 * @return (bool)
 */
bool xml_is_pubid(Str s) {
    for (size_t i = 0; i < s.n; i++)
        if (!ch_alpha(s.p[i]) && !ch_digit(s.p[i]) &&
            !(s.p[i] && strchr(" \n-'()+,./:=?;!*#@$_%", s.p[i])))
            return false;
    return true;
}

/**
 * SYSTEM "sys" | PUBLIC "pub" "sys". *found is false when neither keyword is there.
 * @param p (XmlParser*)
 * @param pub (Str*)
 * @param sys (Str*)
 * @param found (bool*)
 * @param sys_optional (bool)
 * @return (bool)
 */
static bool external_id(XmlParser* p, Str* pub, Str* sys, bool* found, bool sys_optional) {
    *pub = *sys    = (Str){NULL, 0};
    bool is_public = xml_at(p, S("PUBLIC"));
    *found         = is_public || xml_at(p, S("SYSTEM"));
    if (!*found)
        return true;
    p->p += 6;
    if (!need_ws(p))
        return false;
    if (is_public) {
        if (!xml_quoted(p, pub, "public identifier"))
            return false;
        if (!xml_is_pubid(*pub))
            XML_FAIL(p, "character not allowed in a public identifier");
        bool ws = xml_skip_ws(p);
        if (sys_optional && p->p < p->end && *p->p == '>')
            return true;
        if (!ws)
            XML_FAIL(p, "expected white space before the system identifier");
    }
    return xml_quoted(p, sys, "system identifier");
}

/**
 * EntityValue: character references are expanded now, general entity references later.
 * @param p (XmlParser*)
 * @param raw (Str)
 * @param out (Str*)
 * @return (bool)
 */
static bool entity_value(XmlParser* p, Str raw, Str* out) {
    Buf b         = {0};
    const char *s = raw.p, *end = raw.p + raw.n;
    bool ok = true;
    while (ok && s < end) {
        const char* run = s;
        while (s < end && *s != '&' && *s != '%')
            s++;
        buf_put(&b, run, (size_t)(s - run));
        if (s == end)
            break;
        if (*s == '%') {
            ok = xml_fail(p, "parameter entity reference inside a declaration");
            break;
        }
        if (s + 1 < end && s[1] == '#') {
            u32 cp;
            s += 2;
            if ((ok = xml_char_ref(p, &s, end, &cp)))
                buf_put_cp(&b, cp);
            continue;
        }
        const char* semi = memchr(s, ';', (size_t)(end - s));
        if (!semi || !xml_is_ncname(str_n(s + 1, (size_t)(semi - s - 1)))) {
            ok = xml_fail(p, "'&' does not start a well-formed reference");
            break;
        }
        buf_put(&b, s, (size_t)(semi + 1 - s));
        s = semi + 1;
    }
    if (ok)
        *out = arena_str(&p->mem, buf_str(&b));
    buf_free(&b);
    return ok;
}

/**
 * Parse an entity declaration; the first one for a name counts.
 * @param p (XmlParser*)
 * @return (bool)
 */
static bool entity_decl(XmlParser* p) {
    p->p += 8;
    if (!need_ws(p))
        return false;
    bool param = p->p < p->end && *p->p == '%';
    if (param) {
        p->p++;
        if (!need_ws(p))
            return false;
    }
    Str name, pub, sys, raw, text = {0};
    if (!xml_name(p, &name, "an entity name") || !need_ws(p))
        return false;
    if (str_find_ch(name, ':') >= 0)
        XML_FAIL(p, "':' in an entity name");
    bool external, unparsed = false;
    if (!external_id(p, &pub, &sys, &external, false))
        return false;
    if (!external) {
        if (!xml_quoted(p, &raw, "entity value") || !entity_value(p, raw, &text))
            return false;
    } else if (!param) {
        bool ws = xml_skip_ws(p);
        if (xml_at(p, S("NDATA"))) {
            Str notation;
            p->p += 5;
            if (!ws || !need_ws(p) || !xml_name(p, &notation, "a notation name"))
                return xml_fail(p, "malformed ENTITY declaration");
            unparsed = true;
        }
    }
    if (!need_gt(p, "ENTITY"))
        return false;
    Map* m = param ? &p->pentities : &p->entities;
    if (p->ignore_decls || map_has(m, name))
        return true;
    XmlEntity* e = arena_new(&p->mem, XmlEntity);
    e->text      = text;
    e->external  = external;
    e->unparsed  = unparsed;
    map_set(m, name, e);
    return true;
}

/**
 * '(' name ('|' name)* ')'
 * @param p (XmlParser*)
 * @param nmtoken (bool)
 * @return (bool)
 */
static bool name_group(XmlParser* p, bool nmtoken) {
    p->p++;
    for (;;) {
        xml_skip_ws(p);
        const char* s = p->p;
        Str n;
        if (nmtoken) {
            while (s < p->end && *s != '|' && *s != ')' && !xml_ws(*s)) {
                u32 cp = utf8_next(&s, p->end);
                if (cp != ':' && !xml_name_char(cp))
                    XML_FAIL(p, "malformed enumeration");
            }
            if (s == p->p)
                XML_FAIL(p, "malformed enumeration");
            p->p = s;
        } else if (!xml_name(p, &n, "a notation name"))
            return false;
        xml_skip_ws(p);
        if (p->p >= p->end || (*p->p != '|' && *p->p != ')'))
            XML_FAIL(p, "malformed enumeration");
        if (*p->p++ == ')')
            return true;
    }
}

/**
 * Read the type of a declared attribute.
 * @param p (XmlParser*)
 * @param d (XmlAttDecl*)
 * @return (bool)
 */
static bool attribute_type(XmlParser* p, XmlAttDecl* d) {
    static const char* const types[] = {"CDATA",  "IDREFS",   "IDREF",    "ID",
                                        "ENTITY", "ENTITIES", "NMTOKENS", "NMTOKEN"};
    for (size_t i = 0; i < ARRAY_LEN(types); i++)
        if (xml_at(p, str_c(types[i]))) {
            d->cdata = i == 0;
            p->p += strlen(types[i]);
            return true;
        }
    bool notation = xml_at(p, S("NOTATION"));
    if (notation) {
        p->p += 8;
        if (!need_ws(p))
            return false;
    }
    if (p->p >= p->end || *p->p != '(')
        XML_FAIL(p, "malformed ATTLIST declaration");
    return name_group(p, !notation);
}

/**
 * Read #REQUIRED, #IMPLIED or the default value of a declared attribute.
 * @param p (XmlParser*)
 * @param d (XmlAttDecl*)
 * @return (bool)
 */
static bool attribute_default(XmlParser* p, XmlAttDecl* d) {
    if (xml_at(p, S("#REQUIRED"))) {
        p->p += 9;
        return true;
    }
    if (xml_at(p, S("#IMPLIED"))) {
        p->p += 8;
        return true;
    }
    if (xml_at(p, S("#FIXED"))) {
        p->p += 6;
        if (!need_ws(p))
            return false;
    }
    if (!xml_quoted(p, &d->value, "default value"))
        return false;
    if (!p->ignore_decls) {
        p->vals.n = 0;
        if (!xml_expand_value(p, d->value, &p->vals))
            return false;
    }
    d->has_default = true;
    return true;
}

/**
 * Parse an attribute list declaration and keep its types and defaults.
 * @param p (XmlParser*)
 * @return (bool)
 */
static bool attlist_decl(XmlParser* p) {
    Str el;
    p->p += 9;
    if (!need_ws(p) || !xml_name(p, &el, "an element name"))
        return false;
    XmlAttList* l = map_get(&p->attlists, el);
    if (!l && !p->ignore_decls)
        map_set(&p->attlists, el, l = arena_new(&p->mem, XmlAttList));
    for (;;) {
        bool ws = xml_skip_ws(p);
        if (p->p < p->end && *p->p == '>') {
            p->p++;
            return true;
        }
        XmlAttDecl d = {0};
        if (!ws)
            XML_FAIL(p, "expected white space");
        if (!xml_name(p, &d.name, "an attribute name") || !need_ws(p))
            return false;
        if (!attribute_type(p, &d) || !need_ws(p) || !attribute_default(p, &d))
            return false;
        if (l && !p->ignore_decls) {
            bool dup = false;
            for (size_t i = 0; !dup && i < l->d.n; i++)
                dup = str_eq(l->d.p[i].name, d.name);
            if (!xml_spend(p, l->d.n))
                return false;
            if (!dup)
                vec_push(&l->d, d);
        }
    }
}

/**
 * Skip an occurrence indicator (?, * or +); true when there was one.
 * @param p (XmlParser*)
 * @return (bool)
 */
static bool occurrence(XmlParser* p) {
    bool any = p->p < p->end && (*p->p == '?' || *p->p == '*' || *p->p == '+');
    p->p += any;
    return any;
}

/**
 * After "(#PCDATA": ')' , ")*", or (| Name)* ")*"
 * @param p (XmlParser*)
 * @return (bool)
 */
static bool mixed_model(XmlParser* p) {
    Str n;
    bool names = false;
    for (;;) {
        xml_skip_ws(p);
        if (p->p < p->end && *p->p == ')')
            break;
        if (p->p >= p->end || *p->p != '|')
            XML_FAIL(p, "malformed content model");
        p->p++;
        xml_skip_ws(p);
        if (!xml_name(p, &n, "an element name"))
            return false;
        names = true;
    }
    p->p++;
    if (p->p < p->end && *p->p == '*')
        p->p++;
    else if (names)
        XML_FAIL(p, "malformed content model");
    return true;
}

/**
 * Only validators use content models, but malformed ones are errors. sep holds the separator of
 * each open group, or 0.
 * @param p (XmlParser*)
 * @return (bool)
 */
static bool content_model(XmlParser* p) {
    Buf sep = {0};
    Str n;
    bool ok = true;
    buf_putc(&sep, 0);
    p->p++;
    while (ok) {
        xml_skip_ws(p);
        if (p->p < p->end && *p->p == '(') {
            p->p++;
            buf_putc(&sep, 0);
            continue;
        }
        if (!(ok = xml_name(p, &n, "an element name")))
            break;
        occurrence(p);
        for (;;) {
            xml_skip_ws(p);
            char c = p->p < p->end ? *p->p : 0, *s = &sep.p[sep.n - 1];
            if (c == ')') {
                p->p++;
                occurrence(p);
                if (!--sep.n) {
                    buf_free(&sep);
                    return true;
                }
                continue;
            }
            if ((c != ',' && c != '|') || (*s && *s != c))
                ok = xml_fail(p, "malformed content model");
            else {
                *s = c;
                p->p++;
            }
            break;
        }
    }
    buf_free(&sep);
    return false;
}

/**
 * Check an element declaration, which has no effect.
 * @param p (XmlParser*)
 * @return (bool)
 */
static bool element_decl(XmlParser* p) {
    Str name;
    p->p += 9;
    if (!need_ws(p) || !xml_name(p, &name, "an element name") || !need_ws(p))
        return false;
    if (xml_at(p, S("EMPTY")))
        p->p += 5;
    else if (xml_at(p, S("ANY")))
        p->p += 3;
    else {
        if (p->p >= p->end || *p->p != '(')
            XML_FAIL(p, "malformed ELEMENT declaration");
        const char* open = p->p++;
        xml_skip_ws(p);
        if (xml_at(p, S("#PCDATA"))) {
            p->p += 7;
            if (!mixed_model(p))
                return false;
        } else {
            p->p = open;
            if (!content_model(p))
                return false;
        }
    }
    return need_gt(p, "ELEMENT");
}

/**
 * Check a notation declaration, which has no effect.
 * @param p (XmlParser*)
 * @return (bool)
 */
static bool notation_decl(XmlParser* p) {
    Str name, pub, sys;
    bool found;
    p->p += 10;
    if (!need_ws(p) || !xml_name(p, &name, "a notation name") || !need_ws(p) ||
        !external_id(p, &pub, &sys, &found, true))
        return false;
    if (str_find_ch(name, ':') >= 0)
        XML_FAIL(p, "':' in a notation name");
    if (!found)
        XML_FAIL(p, "malformed NOTATION declaration");
    return need_gt(p, "NOTATION");
}

/**
 * Parse a parameter entity reference and continue with its text when it is internal.
 * @param p (XmlParser*)
 * @return (bool)
 */
static bool parameter_reference(XmlParser* p) {
    Str name;
    p->p++;
    if (!xml_name(p, &name, "a parameter entity name"))
        return false;
    if (p->p >= p->end || *p->p != ';')
        XML_FAIL(p, "malformed parameter entity reference");
    p->p++;
    XmlEntity* e       = map_get(&p->pentities, name);
    bool may_be_unread = p->unread_dtd && !p->standalone;
    p->unread_dtd      = true;
    if (e && !e->external)
        return xml_push_entity(p, e, name);
    if (!e && !may_be_unread)
        XML_FAIL(p, "parameter entity '%.*s' is not defined", Q(name));
    if (!p->standalone)
        p->ignore_decls = true;
    return true;
}

/**
 * Parse the declarations up to the closing bracket.
 * @param p (XmlParser*)
 * @return (bool)
 */
static bool internal_subset(XmlParser* p) {
    size_t base = p->in.n;
    for (;;) {
        xml_skip_ws(p);
        if (p->p >= p->end) {
            if (p->in.n == base)
                XML_FAIL(p, "the document type declaration is not terminated");
            if (!xml_pop_entity(p))
                return false;
            continue;
        }
        bool ok;
        if (*p->p == ']' && p->in.n == base) {
            p->p++;
            return true;
        } else if (*p->p == '%')
            ok = parameter_reference(p);
        else if (xml_at(p, S("<!--")))
            ok = xml_comment(p, false);
        else if (xml_at(p, S("<?")))
            ok = xml_pi(p, false);
        else if (xml_at(p, S("<!ENTITY")))
            ok = entity_decl(p);
        else if (xml_at(p, S("<!ATTLIST")))
            ok = attlist_decl(p);
        else if (xml_at(p, S("<!ELEMENT")))
            ok = element_decl(p);
        else if (xml_at(p, S("<!NOTATION")))
            ok = notation_decl(p);
        else
            ok = xml_fail(p, "unexpected content in the document type declaration");
        if (!ok)
            return false;
    }
}

/**
 * Parse the document type declaration and append the doctype node.
 * @param p (XmlParser*)
 * @return (bool)
 */
bool xml_doctype(XmlParser* p) {
    static const char* const xhtml[] = {"-//W3C//DTD XHTML 1.0 Transitional//EN",
                                        "-//W3C//DTD XHTML 1.1//EN",
                                        "-//W3C//DTD XHTML 1.0 Strict//EN",
                                        "-//W3C//DTD XHTML 1.0 Frameset//EN",
                                        "-//W3C//DTD XHTML Basic 1.0//EN",
                                        "-//W3C//DTD XHTML 1.1 plus MathML 2.0//EN",
                                        "-//W3C//DTD XHTML 1.1 plus MathML 2.0 plus SVG 1.1//EN",
                                        "-//W3C//DTD MathML 2.0//EN",
                                        "-//WAPFORUM//DTD XHTML Mobile 1.0//EN",
                                        "-//WAPFORUM//DTD XHTML Mobile 1.1//EN",
                                        "-//WAPFORUM//DTD XHTML Mobile 1.2//EN"};
    Str name, pub, sys;
    bool external;
    p->p += 9;
    if (!need_ws(p) || !xml_name(p, &name, "a document type name"))
        return false;
    bool ws = xml_skip_ws(p);
    if (!external_id(p, &pub, &sys, &external, false))
        return false;
    if (external && !ws)
        XML_FAIL(p, "expected white space");
    if (external) {
        p->unread_dtd = true;
        for (size_t i = 0; i < ARRAY_LEN(xhtml); i++)
            if (str_eq(pub, str_c(xhtml[i])))
                p->html_entities = true;
    }
    node_append(p->root,
                doctype_new(p->d, name, external && pub.p ? pub : S(""), external ? sys : S("")));
    xml_skip_ws(p);
    if (p->p < p->end && *p->p == '[') {
        p->p++;
        if (!internal_subset(p))
            return false;
    }
    return need_gt(p, "DOCTYPE");
}
