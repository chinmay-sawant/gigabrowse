#ifndef SHELL_KEEP_FAR_H
#define SHELL_KEEP_FAR_H
#include "export.h"
#include "keeps.h"

typedef enum { KEEP_ASK_COPY, KEEP_ASK_TEXT, KEEP_ASK_HIGHS, KEEP_ASKS } KeepAskWhat;

typedef struct KeepAsk {
    u32 ticket;
    KeepAskWhat what;
    u32 show;
    VEC(PageMark) highs;
} KeepAsk;

typedef struct KeepSaid {
    u32 ticket;
    KeepAskWhat what;
    bool ok;
    Export text;
    KeepKind kind;
    bool typed;
    Str high, before, after;
    u32 found;
    u32 status;
    Buf hold[3];
} KeepSaid;

void keep_ask_pack(Pack* p, KeepAsk* a);
void keep_said_pack(Pack* p, KeepSaid* s);
void keep_far_make(Page* p, const KeepAsk* a, KeepSaid* out);
void keep_said_free(KeepSaid* s);
void keep_far_asked(Page* p, Str ask);
#endif
