#ifndef SHELL_COSMETIC_H
#define SHELL_COSMETIC_H
#include "engine.h"
#include "filter.h"
#include "net.h"

void block_watch(Browser* b);
void block_ext_tap(void (*tap)(void* ud, NetTap* q));
void block_ext_hooks(const DocumentHooks* h);

void lists_each(Str page, HideKind kind, void (*each)(void* ud, Str text), void* ud);

void cosmetic_phase(Browser* b, Page* p, DocPhase phase, u32 doc);
f64 cosmetic_pump(f64 now);
void cosmetic_forget(Browser* b);
void cosmetic_rules(Page* p, Str url, bool frame, Buf* out);
#endif
