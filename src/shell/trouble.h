#ifndef TROUBLE_H
#define TROUBLE_H
#include "shell.h"

struct Doc;

typedef enum { NAME_UNASKED, NAME_FOUND, NAME_NONE, NAME_SILENT, NAME_NOWHERE } NameFound;

typedef struct Findings {
    bool up;
    bool inside;
    bool secure;
    NameFound name;
    bool answered;
    char error[200];
    bool plain;
    char away[256];
    f64 now, theirs;
    f64 built;
} Findings;

typedef enum {
    CAUSE_OFFLINE,
    CAUSE_PROXY,
    CAUSE_PROXY_LOST,
    CAUSE_NAME_SERVER,
    CAUSE_FILTER,
    CAUSE_NO_NAME,
    CAUSE_FINE,
    CAUSE_CLOCK,
    CAUSE_AWAY,
    CAUSE_PLAIN_ONLY,
    CAUSE_CERT_TIME,
    CAUSE_CERT_NAME,
    CAUSE_CERT_UNKNOWN,
    CAUSE_NO_CIPHER,
    CAUSE_REFUSED,
    CAUSE_SILENT,
    CAUSE_OTHER
} Cause;

Cause trouble_cause(const Findings* f);
bool trouble_beyond(Str url, bool ad, Buf* out);

void trouble_style(struct Doc* o);
void trouble_offers(Tab* t, struct Element* main, struct Element* buttons, Str url, Str err);
bool trouble_follow(Tab* t, Str url);
void trouble_hop(Tab* t, Str url);
void trouble_blocked(Tab* t, Str url);
void trouble_drop(Tab* t);
f64 trouble_pump(f64 now);
#endif
