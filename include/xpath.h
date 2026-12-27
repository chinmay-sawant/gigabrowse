#ifndef XPATH_H
#define XPATH_H
#include "dom.h"

typedef struct XPathNode {
    Node* node;
    const Attr* attr;
} XPathNode;

typedef enum { XPATH_NUMBER = 1, XPATH_STRING = 2, XPATH_BOOLEAN = 3, XPATH_NODESET = 4 } XPathType;

typedef struct XPathValue {
    XPathType type;
    bool boolean;
    f64 number;
    Buf string;
    VEC(XPathNode) nodes;
} XPathValue;

typedef bool (*XPathNsResolver)(void* ud, Str prefix, Atom* uri);
typedef struct XPathExpr XPathExpr;
XPathExpr* xpath_compile(Str expr, XPathNsResolver ns, void* ud, const char** exc);
void xpath_free(XPathExpr* e);
bool xpath_eval(const XPathExpr* e, XPathNode context, XPathValue* out);
bool xpath_eval_in(const XPathExpr* e, XPathNode context, Document* doc, XPathValue* out);
void xpath_value_free(XPathValue* v);
void xpath_to_string(const XPathValue* v, Buf* out);
f64 xpath_to_number(const XPathValue* v);
bool xpath_to_boolean(const XPathValue* v);
#endif
