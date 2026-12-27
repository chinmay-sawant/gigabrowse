#ifndef SHELL_SEARCHES_H
#define SHELL_SEARCHES_H
#include "shell.h"

typedef struct SiteSearch {
    char *key, *name, *url;
} SiteSearch;

int searches_count(void);
const SiteSearch* searches_at(int i);
int searches_find(Str key);
int searches_typed(Str in, Str* words);
int searches_begun(Str in);
bool searches_put(int i, Str key, Str name, Str url, const char** why);
SiteSearch searches_take(int i);
int searches_restore(int i, SiteSearch* s);
void searches_drop(SiteSearch* s);
void searches_save(void);
void searches_free_key(Str host, Buf* out);
bool searches_template(Str url);

int engine_count(void);
const char* engine_name(int engine);
void engine_url(int engine, Str words, Buf* out);

void searches_reset(void);
bool searches_load(const Str* f, int n);
void searches_loaded(Settings* s);
void searches_store(const Settings* s, Buf* out);
void searches_show(Win* w);

bool searches_offered(const Tab* t);
void searches_add_page(Win* w);
void searches_give_up(void);
bool searches_read(Str xml, const Url* from, Buf* name, Buf* url);
#endif
