#ifndef FILTER_H
#define FILTER_H
#include "base.h"

typedef struct Filters Filters;

typedef enum { FILTER_NONE, FILTER_BLOCK, FILTER_ALLOW } FilterAnswer;

typedef struct FilterPage {
    u32 hosts[34];
    int nhosts;
    u64 site;
    bool allow_all, hide_nothing, hide_no_generic;
} FilterPage;

typedef enum { HIDE_PLAIN, HIDE_STYLE, HIDE_PROCEDURE, HIDE_SCRIPT } HideKind;

Filters* filters_new(void);
void filters_trust(Filters* f, bool on);
void filters_refuse(Filters* f, bool on);
size_t filters_add(Filters* f, Str text);
void filters_build(Filters* f);
void filters_free(Filters* f);
size_t filters_bytes(const Filters* f);

void filters_page(const Filters* f, Str url, FilterPage* out);
FilterAnswer filters_ask(const Filters* f, const FilterPage* p, Str url, Str dest);
Str filters_redirect(const Filters* f, const FilterPage* p, Str url, Str dest);
bool filters_params(const Filters* f, const FilterPage* p, Str url, Str dest, Buf* out);
void filters_policies(const Filters* f, const FilterPage* p, Str url, Str dest,
                      void (*each)(void* ud, bool csp, Str value), void* ud);
void filters_edits(const Filters* f, const FilterPage* p, Str url, Str dest,
                   void (*each)(void* ud, bool cut, Str value), void* ud);
void filters_hide(const Filters* f, const FilterPage* p, HideKind kind,
                  void (*each)(void* ud, Str text), void* ud);
bool filter_style_ok(Str decls);

typedef enum {
    FAULT_NONE,
    FAULT_OPTION,
    FAULT_SHORT,
    FAULT_REGEX,
    FAULT_SPACE,
    FAULT_SELECTOR,
    FAULT_SITE,
    FAULT_KIND
} FilterFault;

FilterFault filter_fault(Str line, Str* part);
#endif
