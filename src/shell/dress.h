#ifndef SHELL_DRESS_H
#define SHELL_DRESS_H
#include "engine.h"

typedef struct DressRules {
    VEC(Str) calls;
    VEC(Str) procedures;
    bool scripts;
    bool tools;
    Sheet* sheet;
} DressRules;

Str dress_address(Page* p);
void dress_begin(const void* of, Browser* b, Page* p, u32 doc, const DressRules* r);
bool dress_phase(Browser* b, Page* p, DocPhase phase, u32 doc);
f64 dress_pump(const void* of, f64 now);
void dress_forget(Browser* b);
void dress_rules_put(const DressRules* r, Buf* out);
void dress_rules_get(Str text, DressRules* out);
void dress_rules_free(DressRules* r);

extern const RendererHost dress_host;
#endif
