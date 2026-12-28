#ifndef SHELL_KEEPS_H
#define SHELL_KEEPS_H
#include "shell.h"

enum {
    KEEP_NOTE_MOST   = 4000,
    KEEP_HIGHS_MOST  = 200,
    KEEP_HIGH_MOST   = 4000,
    KEEP_ROUND_MOST  = 120,
    KEEP_HIGH_FIELDS = 5
};

#define KEEP_SOME_LOCK UINT64_MAX

typedef struct KeepHigh {
    char *text, *before, *after, *note;
    f64 when;
} KeepHigh;

typedef enum { KEEP_PAGE, KEEP_ARTICLE, KEEP_VIDEO, KEEP_FILE, KEEP_CODE, KEEP_KINDS } KeepKind;

typedef struct Keep {
    char *url, *note;
    f64 when;
    f64 read;
    f64 gone;
    f64 copied;
    u32 bytes;
    u64 file;
    u64 space;
    KeepKind kind;
    bool doubt;
    VEC(KeepHigh) highs;
} Keep;

typedef struct KeepView {
    u64 id;
    char *name, *query;
} KeepView;

typedef struct Keeps {
    char* dir;
    Map ix;
    VEC(Keep*) all;
    VEC(KeepView) views;
    VEC(char*) strange;
    size_t lines;
    bool stale;
    bool lost;
    u32 gen;
    struct KeepIndex* index;
} Keeps;

Keeps* keeps_all(void);
bool keeps_there(void);
void keeps_close(void);
void keeps_read(Keeps* k, const char* dir);
void keeps_free(Keeps* k);
Keep* keeps_find(const Keeps* k, Str url);
Keep* keeps_by_file(const Keeps* k, u64 file);
Keep* keeps_get(Keeps* k, Str url);
bool keeps_put(Keeps* k, const Keep* x);
void keeps_drop(Keeps* k, Str url);
bool keeps_move(Keeps* k, Str from, Str to);
bool keeps_write(Keeps* k);
void keeps_save(Profile* p);
u64 keeps_view_put(Keeps* k, u64 id, Str name, Str query);
void keeps_view_drop(Keeps* k, u64 id);
bool keep_high_add(Keep* x, const KeepHigh* h);
void keep_high_cut(Keep* x, size_t i);
void keep_high_free(KeepHigh* h);
int keep_highs_put(const Keep* x, Str* f, char (*when)[32]);
void keep_highs_take(Keep* x, const Str* f, int n);
bool keep_shut(const Keep* x);
bool keep_hides(Str url);
char* keeps_path(const Keeps* k, const char* name);
void keeps_before(const Profile* p);
void keeps_tidy(Keeps* k, const Profile* p);
void keeps_flush(void);
#endif
