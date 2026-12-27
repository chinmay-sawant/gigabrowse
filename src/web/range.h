#ifndef WEB_RANGE_H
#define WEB_RANGE_H
#include "internal.h"

typedef struct Bound {
    Node* n;
    u32 off;
} Bound;

typedef struct WebRange {
    WebObj o;
    Bound s, e;
    JSValue js[2];
    bool live;
    struct Selection* sel;
} WebRange;

WebRange* web_range_new(Web* w, Bound s, Bound e);
void web_range_set(WebRange* r, Bound s, Bound e);
u32 web_node_length(const Node* n);
int web_bound_cmp(Bound a, Bound b);
JSValue web_range_delete(WCall* w, WebRange* r);
void web_range_text(const WebRange* r, Buf* out);
#endif
