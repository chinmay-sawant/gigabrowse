#ifndef WEB_PERMISSIONS_H
#define WEB_PERMISSIONS_H
#include "fetch.h"

typedef void (*WebAskFn)(Web* w, JSValue data, u32 granted);

typedef struct WebAsk {
    u32 ticket;
    u32 what, have;
    WebAskFn fn;
    JSValue data;
} WebAsk;

typedef struct GeoWait {
    i32 id;
    bool watch, allowed;
    JSValue ok, fail;
    f64 timeout, max_age;
    u32 turn;
} GeoWait;

struct Note;
struct Track;

typedef struct WebGrants {
    VEC(WebAsk) asks;
    VEC(struct Status*) statuses;
    VEC(struct Note*) notes;
    VEC(GeoWait) waits;
    i32 geo_id;
    GeoFix fix;
    bool have_fix;
    VEC(struct Peer*) peers;
    VEC(struct Track*) tracks;
} WebGrants;

WebGrants* web_grants(Web* w);
PermState web_permission(Web* w, Permission what);
void web_ask(Web* w, u32 what, WebAskFn fn, JSValue data);
void web_unask(Web* w, JSValue data);
JSValue web_denied(WCall* w, const char* msg);
Str web_push_state(Web* w);
void web_geo_changed(Web* w);
void web_rtc_permitted(Web* w);
void web_notes_free(Web* w);
#endif
