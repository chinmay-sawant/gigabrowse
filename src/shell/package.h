#ifndef SHELL_PACKAGE_H
#define SHELL_PACKAGE_H
#include "base.h"

#define NOTICE_MAX 16384
#define PACKAGE_MAX (512ll * 1048576)

#define PACKAGE_HEAD "update-package 1\n"

typedef struct Notice {
    char id[96], platform[32];
    char version[32];
    char from[32];
    char file[128];
    u64 serial;
    i64 size;
    i64 unpacked;
    i64 until;
    u8 sha512[64];
} Notice;

bool update_keys(u8 secret[32], u8 open[32]);
bool update_open_key(const u8 secret[32], u8 open[32]);
bool hex_read(Str s, u8* out, size_t n);
void hex_put(Buf* b, const u8* p, size_t n);

bool notice_write(const Notice* n, const u8 secret[32], Buf* out, const char** why);
bool notice_read(Str file, const u8 open[32], Notice* out, const char** why);

int version_order(Str a, Str b);
bool version_ok(Str v);

typedef struct ListHead {
    char name[16];
    u64 serial;
    i64 until;
} ListHead;

bool list_write(const ListHead* h, Str list, const u8 secret[32], Buf* out);
bool list_read(Str file, const u8 open[32], ListHead* out, Str* list, const char** why);
const char* list_judge(const ListHead* h, const char* name, u64 serial, i64 now);

bool signed_write(Str text, const u8 secret[32], Buf* out);
bool signed_open(Str file, const u8 open[32], Str* text);
i64 whole_number(Str s);

typedef struct NoticeMemory {
    u64 serial;
    char bad[32];
} NoticeMemory;

typedef enum { NOTICE_NOTHING, NOTICE_TAKE, NOTICE_REFUSE } NoticeVerdict;

NoticeVerdict notice_judge(const Notice* n, const NoticeMemory* m, Str version, i64 now,
                           const char** why);
const char* notice_platform(void);

bool package_matches(Str package, const Notice* n);
bool package_plain(Str package, size_t max, Buf* out);
bool package_make(const char* dir, Buf* out, i64* unpacked, const char** why);
bool package_open(Str package, const char* dir, i64 unpacked, const char** why);
#endif
