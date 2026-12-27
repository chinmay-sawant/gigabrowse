#ifndef DANGER_H
#define DANGER_H
#include "net.h"
#include <stdatomic.h>

const char* lookalike(Str host);
bool known_site(Str registrable);

typedef enum { DANGER_PHISHING, DANGER_MALWARE, DANGER_MIXED } DangerKind;

typedef struct DangerTable DangerTable;
DangerTable* danger_compile(Str text, DangerKind kind, f64 when, size_t* bad,
                            const atomic_bool* stop);
size_t danger_count(const DangerTable* t);
DangerTable* danger_load(const char* path);
bool danger_store(const DangerTable* t, const char* path);
void danger_free(DangerTable* t);
bool danger_has(const DangerTable* t, const Url* u, Buf* key);

#define DANGER_LISTS 2
void danger_use(int list, DangerTable* t);
void danger_open(int list, const char* path);
size_t danger_size(int list, f64* when);
void danger_switch(bool on);
void danger_only_encrypted(bool on);
void danger_pass(Str key, bool on);
void danger_pass_private(Str key, bool on);
void danger_forget_private(void);
bool danger_guard_private(Str url, bool top, Buf* why);
void danger_forget(void);
bool danger_guard(Str url, bool top, Buf* why);

void danger_go_on(Str key, bool on);

typedef struct DangerSource {
    const char *what, *by, *host;
} DangerSource;

const DangerSource* danger_source(int list);
bool danger_accept(int list, DangerTable* t, size_t bad);
Str danger_state(bool* busy);
#endif
