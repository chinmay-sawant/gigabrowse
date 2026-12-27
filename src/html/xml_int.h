#ifndef XML_INT_H
#define XML_INT_H
#include "dom.h"

bool xml_name_start(u32 cp);
bool xml_name_char(u32 cp);
bool xml_is_char(u32 cp);
bool xml_is_ncname(Str s);
bool xml_all_chars(Str s);

bool xml_is_pubid(Str s);

typedef struct U64Map {
    u64* k;
    u32* v;
    size_t n, cap;
} U64Map;

u32 u64map_get(const U64Map* m, u64 key);
u32* u64map_at(U64Map* m, u64 key);
void u64map_free(U64Map* m);

typedef struct XmlEntity {
    Str text;
    bool external, unparsed, open;
} XmlEntity;

typedef struct XmlAttDecl {
    Str name, value;
    bool cdata, has_default;
} XmlAttDecl;

typedef struct XmlAttList {
    VEC(XmlAttDecl) d;
} XmlAttList;

typedef struct XmlFrame {
    const char *start, *p, *end;
    XmlEntity* ent;
    size_t depth;
} XmlFrame;

typedef struct XmlOpen {
    Element* el;
    Node* into;
    Atom qname;
    size_t binds;
} XmlOpen;

typedef struct XmlBind {
    Atom prefix, uri;
    u32 outer;
} XmlBind;

typedef struct XmlAttr {
    Str name, value;
    size_t off;
    bool in_buf;
} XmlAttr;

enum { XML_PROLOG, XML_AFTER_DOCTYPE, XML_CONTENT, XML_EPILOG, XML_DONE };

struct XmlParser {
    Document* d;
    Node* root;
    HtmlParserHooks hooks;
    bool fragment;
    Arena mem;
    Buf src;
    ptrdiff_t bad_char;
    const char *p, *end;
    VEC(XmlFrame) in;
    Buf text;
    VEC(XmlOpen) open;
    VEC(XmlBind) binds;
    U64Map binding;
    VEC(XmlAttr) attrs;
    Buf vals;
    Map entities, pentities, attlists;
    u64 spent, budget;
    int phase;
    bool standalone, html_entities, unread_dtd, ignore_decls, declared_xml;
    char* err;
};

#define XML_FAIL(p, ...) return xml_fail(p, __VA_ARGS__)
bool xml_fail(XmlParser* p, const char* fmt, ...) PRINTF_LIKE(2, 3);

/**
 * Tell whether c is XML white space.
 * @param c (int)
 * @return (bool)
 */
static inline bool xml_ws(int c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

/**
 * Tell whether the input continues with a literal.
 * @param p (const XmlParser*)
 * @param lit (Str)
 * @return (bool)
 */
static inline bool xml_at(const XmlParser* p, Str lit) {
    return (size_t)(p->end - p->p) >= lit.n && !memcmp(p->p, lit.p, lit.n);
}

bool xml_skip_ws(XmlParser* p);
bool xml_name(XmlParser* p, Str* out, const char* what);
bool xml_quoted(XmlParser* p, Str* out, const char* what);
bool xml_char_ref(XmlParser* p, const char** s, const char* end, u32* cp);
bool xml_expand_value(XmlParser* p, Str raw, Buf* out);
bool xml_push_entity(XmlParser* p, XmlEntity* e, Str name);
bool xml_pop_entity(XmlParser* p);
bool xml_spend(XmlParser* p, size_t n);
bool xml_comment(XmlParser* p, bool keep);
bool xml_pi(XmlParser* p, bool keep);
bool xml_doctype(XmlParser* p);
#endif
