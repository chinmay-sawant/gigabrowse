#ifndef SHELL_DEV_FAR_H
#define SHELL_DEV_FAR_H
#include "dev.h"
#include "pack.h"

typedef enum {
    DEV_BEGINS,
    DEV_LOADER,
    DEV_SAYS,
    DEV_SAID,
    DEV_LIT,
    DEV_ASKS,
    DEV_ECHO,
    DEV_STATE,
    DEV_STOPS,
    DEV_PICK,
    DEV_CALL,
    DEV_TOLDS
} DevTold;

typedef struct DevPart {
    int serial;
    u32 on;
    bool ours;
    DevSession* of;
} DevPart;

typedef struct DevState {
    int tab, first;
    u32 place;
    u64 loader;
    u32 n;
    DevPart* p;
} DevState;

typedef struct DevLit {
    int node;
    DevBox at;
    Str label;
    DevMark* marks;
    u32 nmarks;
} DevLit;

void dev_pack_lit(Pack* p, DevLit* l);
void dev_pack_state(Pack* p, DevState* s);
void dev_pack_call(Pack* p, int* session, Str* json);

bool dev_far_call(DevCall* c, Str method);
void dev_far_after(DevCall* c, Str method);
void dev_far_said(Page* from, Str bytes, Buf* out);
void dev_far_over(Tab* t);
void dev_far_touch(int tab);
void dev_far_pump(void);
void dev_far_forget(const DevSession* s);
int dev_far_paused(void);
bool dev_far_give_up(void);
void dev_far_pick(Tab* t, const Point* at);
void dev_far_stops(Tab* t, bool on);
void dev_far_end(void);
void dev_far_early(DevSession* s, const Tab* t);

void dev_there_phase(Page* p, DocPhase phase, u32 doc, Str url, bool wanted);
void dev_there_called(Page* p, Str bytes);
bool dev_there_in_use(Page* p);
void dev_there_gone(const Page* p);
void dev_there_turned(const Page* p);
f64 dev_there_pump(f64 now);
#endif
