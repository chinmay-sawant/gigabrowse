#ifndef WEBAX_FAR_H
#define WEBAX_FAR_H
#include "pack.h"
#include "webax.h"

typedef enum {
    WEBAX_ASK_ITEMS,
    WEBAX_ASK_WATCH,
    WEBAX_ASK_REVEAL,
    WEBAX_ASK_PRESS,
    WEBAX_ASK_BOUNDS,
    WEBAX_ASK_POINT,
    WEBAX_ASK_SELECTION,
    WEBAX_ASK_SELECT,
    WEBAX_ASK_LINE,
    WEBAX_ASK_FIELD_RANGE,
    WEBAX_ASK_FIELD_SELECT,
    WEBAX_ASK_FIELD_RECT,
    WEBAX_ASK_AIM,
    WEBAX_ASK_USE,
    WEBAX_ASKS
} WebAxAskKind;

typedef struct WebAxAsk {
    WebAxAskKind what;
    u64 node;
    u32 stamp[2];
    u32 item, a, b;
    f32 x, y;
    Str text;
} WebAxAsk;

typedef struct WebAxAnswer {
    bool ok;
    u32 a, b;
    Rect r;
} WebAxAnswer;

void webax_pack_ask(Pack* p, WebAxAsk* a);
void webax_pack_answer(Pack* p, WebAxAnswer* a);
void webax_pack_watch(Pack* p, WebAxWatch* w);
void webax_pack_items(Pack* p, WebAx* l);

void webax_far_collect(Page* p, WebAx* out);
void webax_far_watch(Page* p, WebAxWatch* out, bool now);
void webax_far_told(const Page* p, Str bytes);
void webax_far_reveal(Page* p, const Node* node);
bool webax_far_aim(Page* p, const Node* node, WebAxAim* out);
bool webax_far_use(Page* p, const Node* node, WebAxUse what, int step, Str text);
bool webax_use_here(Page* p, const Node* node, WebAxUse what, int step, Str text);
WebAxPress webax_far_press(Page* p, const Node* node, bool focus_only, f32* x, f32* y);
bool webax_far_ask(const WebAx* l, Page* p, WebAxAsk q, WebAxAnswer* out);
bool webax_far_span(const WebAx* l, Page* p, WebAxAsk q, u32* from, u32* to);

void webax_one_collect(Page* p, WebAx* out);
void webax_one_watch(Page* p, WebAxWatch* out, bool now);
bool webax_one_ask(Page* p, WebAxAsk q, bool acted, WebAxAnswer* out);

void webax_answer(Page* p, Str ask, Buf* out);
void webax_news(Page* p);
void webax_gone(const Page* p);
#endif
