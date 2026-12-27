#ifndef NET_INTERNAL_H
#define NET_INTERNAL_H
#include "net.h"

bool host_parse(Str in, bool opaque, Buf* out);
bool host_is_ip(Str host);
bool idna_to_ascii(Str domain, Buf* out);
Str psl_public_suffix(Str host);
Str psl_registrable_domain(Str host);
bool psl_listed(Str host);
bool host_same_site(Str a, Str b);

enum {
    PE_C0            = 1,
    PE_FRAGMENT      = 2,
    PE_QUERY         = 4,
    PE_SPECIAL_QUERY = 8,
    PE_PATH          = 16,
    PE_USERINFO      = 32,
    PE_COMPONENT     = 64,
    PE_FORM          = 128
};

extern const u8 pe_sets[128];
void pe_encode(Str bytes, u8 set, Buf* out);

bool data_url_process(const Url* u, Buf* mime, Buf* body);

typedef struct CookieJar CookieJar;

typedef struct CookieCtx {
    const Url* url;
    bool http_api;
    bool cross_site;
    bool top_level_nav;
    bool safe_method;
    Str partition;
    bool third_party;
    bool long_lived;
    bool answer;
} CookieCtx;

CookieJar* cookie_jar_new(const char* profile_dir);
void cookie_jar_free(CookieJar* j);
void cookie_jar_get(CookieJar* j, const CookieCtx* c, Buf* out);
bool cookie_jar_set(CookieJar* j, const CookieCtx* c, Str line);
void cookie_jar_clear(CookieJar* j);
void cookie_jar_flush(CookieJar* j, bool force);
void cookie_jar_turn(CookieJar* j, f64 now, f64* wake);
size_t cookie_jar_count(CookieJar* j);
void cookie_jar_each(CookieJar* j, void (*fn)(void* ud, const CookieInfo* c), void* ud);
size_t cookie_jar_site(CookieJar* j, Str site, bool drop, u64* bytes);
void cookie_jar_late(CookieJar* j, Str site);
bool cookie_jar_keep(CookieJar* j, Str site);
bool cookie_jar_kept(CookieJar* j, Str site);
void cookie_jar_bring(CookieJar* j, CookieBring* v, size_t n);
bool cookie_jar_unbring(CookieJar* j);
void cookie_jar_set_resume(CookieJar* j, bool on);
void cookie_jar_resume(CookieJar* j, Str site);
#endif
