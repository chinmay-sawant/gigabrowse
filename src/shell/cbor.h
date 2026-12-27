#ifndef SHELL_CBOR_H
#define SHELL_CBOR_H
#include "base.h"

void cbor_head(Buf* b, u8 major, u64 n);
void cbor_int(Buf* b, i64 v);
void cbor_bytes(Buf* b, Str s);
void cbor_text(Buf* b, const char* z);
void cbor_texts(Buf* b, Str s);
void cbor_bool(Buf* b, bool v);
#define cbor_array(b, n) cbor_head((b), 4, (n))
#define cbor_map(b, n) cbor_head((b), 5, (n))

typedef enum {
    CB_NONE,
    CB_UINT,
    CB_NEG,
    CB_BYTES,
    CB_TEXT,
    CB_ARRAY,
    CB_MAP,
    CB_BOOL,
    CB_OTHER
} CborKind;

typedef struct Cbor {
    CborKind kind;
    i64 n;
    Str s;
    Str all;
} Cbor;

bool cbor_next(Str* in, Cbor* out);
Cbor cbor_read(Str in);
Cbor cbor_get(const Cbor* map, i64 key);
Cbor cbor_named(const Cbor* map, const char* key);
bool cbor_true(const Cbor* map, const char* key);
#endif
