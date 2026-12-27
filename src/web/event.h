#ifndef WEB_EVENT_H
#define WEB_EVENT_H
#include "internal.h"

struct WebListener {
    u32 id;
    Atom type;
    JSValue fn;
    JSValue signal_js;
    Web* world;
    bool capture, once, passive, handler;
    Str code, url;
    int line;
    Element* from;
};

typedef struct PathItem {
    JSValue item, target, related;
    bool root_of_closed, slot_in_closed, in_shadow;
} PathItem;

struct WebPath {
    PathItem* p;
    size_t n, cap;
};

f64 web_perf_now(Web* w);
void web_event_constructed(Web* w, WebEvent* e, const WVal* init);
bool web_event_reinit(WebEvent* e, Str type, bool bubbles, bool cancelable);
void web_beforeunload_value(Web* w, WebEvent* e, JSValue s);
void web_after_callback(Web* w);
void web_handler_put(Web* w, void* self, WebIfaceId id, Atom type, JSValue fn);
void web_signal_observed(WebSignal* s);
void web_listen(Web* w, JSValue target, Atom type, JSValue fn, bool capture, int passive, bool once,
                WebSignal* sig);
void web_handler_attr(Web* w, Element* e, const Attr* a);
JSValue web_form_owner_js(Web* w, Element* e);
bool web_dispatch_window_load(Web* w, WebEvent* e);
void* web_pre_activation(Web* w, Element* e, WebEvent* ev);
void web_activation(Web* w, Element* e, WebEvent* ev, void* pre, bool canceled);
#endif
