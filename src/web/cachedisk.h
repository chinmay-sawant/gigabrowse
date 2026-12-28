#ifndef WEB_CACHEDISK_H
#define WEB_CACHEDISK_H
#include "fetch.h"

typedef struct CacheRec {
    int refs;
    Str method, url;
    Headers req, resp;
    int status;
    u8 type;
    bool redirected, has_body;
    Str text, resp_url;
    Buf body;
    size_t size;
    char* path;
    u64 place;
} CacheRec;

typedef struct CacheFile {
    u64 id;
    Str shelf;
    CacheRec* rec;
} CacheFile;

typedef VEC(CacheFile) CacheFiles;

typedef struct CacheIn {
    Str s;
    bool bad;
} CacheIn;

void cache_put_str(Buf* b, Str s);
void cache_take(CacheIn* r, void* out, size_t n);
Str cache_take_str(CacheIn* r);
bool cache_write_file(const char* path, Str head, Str body);

void cache_folder(Str dir, const char* place, Str key, Buf* out);
char* cache_write(const char* folder, Str key, u64 id, Str shelf, const CacheRec* r);
void cache_scan(const char* folder, Str key, CacheFiles* out);
void cache_remove(const char* path);
bool cache_is_away(void);
bool cache_may_keep(Str dir, Str key);
bool cache_body(const CacheRec* r, Buf* out);
u64 cache_files_site(Str dir, Str site, bool drop);
void cache_rec_free(CacheRec* r);
#endif
