#ifndef SHELL_EXT_FAR_H
#define SHELL_EXT_FAR_H
#include "ext.h"
#include "pack.h"

typedef enum {
    EXT_STARTED,
    EXT_SHARED,
    EXT_FILE,
    EXT_PHASE,
    EXT_WIRE,
    EXT_RUN,
    EXT_SHEET,
    EXT_CLOSE,
    EXT_GONE,
    EXT_PERMS,
    EXT_SAYS
} ExtSays;

typedef struct ExtTold {
    u32 phase;
    u32 page, doc;
    u32 parent;
    bool blank, failed;
    Str url, counts;
} ExtTold;

typedef struct ExtFileAsk {
    Str id, path;
    bool css;
} ExtFileAsk;

typedef struct ExtPlan {
    Str id, host;
    u64 key;
    u32 ctx;
    u32 n;
    ExtScript* s;
} ExtPlan;

typedef struct ExtRun {
    Str id, host;
    u64 key, n;
    u32 ctx, page, doc;
    bool function;
    Str code, url, args;
} ExtRun;

typedef struct ExtPut {
    Str id, css;
    u64 what;
    u32 page, doc;
    bool user, on;
} ExtPut;

void ext_pack_told(Pack* p, ExtTold* t);
void ext_pack_file(Pack* p, ExtFileAsk* f);
void ext_pack_plan(Pack* p, ExtPlan* x);
void ext_plan_free(ExtPlan* x);
void ext_pack_run(Pack* p, ExtRun* r);
void ext_pack_put(Pack* p, ExtPut* s);
void ext_pack_wire(Pack* p, ExtWire* m);
void ext_pack_shared(Pack* p, ExtShared* sh);

void ext_far_said(Page* top, Str bytes, Buf* out);
void far_docs(Page* top, ExtDocs* out);
bool far_doc(u32 id, ExtDoc* out);
void far_docs_pump(void);
void far_docs_end(void);
void far_wire(ExtPeer* p, ExtWire* m);
void far_run(Ext* e, const ExtDoc* d, bool main_world, u64 n, Str code, Str url, bool function,
             Str args);
void far_sheet(const Ext* e, const ExtDoc* d, u64 what, Str css, bool user, bool on);
void far_peer_end(const ExtPeer* p);
void far_ext_gone(const Ext* e);
void far_ext_perms(const Ext* e);

void ext_there_phase(Page* p, DocPhase phase, u32 doc, bool wanted);
void ext_there_called(Page* p, Str bytes);
f64 ext_there_pump(Browser* b, f64 now);
bool ext_there_in_use(const Page* p);
#endif
