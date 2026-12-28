#ifndef JSON_H
#define JSON_H
#include "base.h"

typedef enum { JSON_NULL, JSON_BOOL, JSON_NUMBER, JSON_STRING, JSON_ARRAY, JSON_OBJECT } JsonType;

typedef struct Json {
    u8 type;
    Str key;
    Str text;
    Str raw;
    f64 number;
    struct Json* child;
    struct Json* next;
} Json;

const Json* json_parse(Arena* a, Str text);
const Json* json_parse_most(Arena* a, Str text, int values);
const Json* json_get(const Json* o, const char* key);
Str json_text(const Json* o, const char* key);
bool json_true(const Json* o, const char* key);
f64 json_num(const Json* o, const char* key, f64 other);
void json_quote(Buf* out, Str s);
#endif
