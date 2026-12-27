#ifndef REMOVE_H
#define REMOVE_H
#include "shell.h"

typedef enum { REMOVE_NOT_HERE, REMOVE_BY_HAND, REMOVE_YES } RemoveCan;

typedef VEC(char*) RemoveList;

RemoveCan remove_can(void);
void remove_list(const char* bundle, const char* home, bool data, RemoveList* out);
void remove_list_free(RemoveList* l);
bool remove_to_trash(const char* path);
void remove_ask(bool data);
f64 remove_pump(void);
void remove_finish(void);

struct Doc;
struct Query;
void remove_setting(struct Doc* o);
bool remove_build(Str name, const struct Query* q, bool act, struct Doc* o);
#endif
