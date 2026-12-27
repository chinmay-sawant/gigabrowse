#ifndef LINK_H
#define LINK_H
#include "internal.h"
#include <pthread.h>
#include <stdatomic.h>

struct WebMsg {
    JSCloned* c;
    VEC(void*) ports;
    VEC(u32) at;
    VEC(void*) moved;
    VEC(u32) moved_at;
    u32 nmove;
    u64 cluster;
};

#define NO_CLUSTER 2

typedef struct LinkSide {
    VEC(WebMsg*) q;
    WebInbox* in;
    struct Port* port;
    bool closed;
    bool wire;
} LinkSide;

typedef struct Link {
    pthread_mutex_t mu;
    atomic_int refs;
    LinkSide side[2];
} Link;

typedef struct Note {
    Link* l;
    int end;
} Note;

Note* web_note(Link* l, int end);
void web_note_drop(void* p);
void web_link_unref(Link* l);
void web_link_ring(Link* l, int end);
void web_link_close(Link* l, int end);
bool web_msg_leaves(u32 id);
WebMsg* web_msg_write_away(WCall* w, JSValue v, const WSeq* move);
void web_window_message(Web* to, const JSValue items[6]);
void web_wire_run(Web* w, void* p);
#endif
