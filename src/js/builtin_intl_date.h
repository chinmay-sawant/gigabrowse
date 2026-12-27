#ifndef BUILTIN_INTL_DATE_H
#define BUILTIN_INTL_DATE_H
#include "builtin_temporal.h"

typedef enum {
    PF_ERA,
    PF_YEAR,
    PF_MONTH,
    PF_WEEKDAY,
    PF_DAY,
    PF_PERIOD,
    PF_HOUR,
    PF_MINUTE,
    PF_SECOND,
    PF_FRAC,
    PF_ZONE,
    PF_COUNT
} PatField;

#define PF_DATE_MASK 0x1fu

typedef struct Skel {
    i16 t[PF_COUNT];
    char ch[PF_COUNT];
    u8 len[PF_COUNT];
} Skel;

typedef struct PatCtx {
    Arena* a;
    int tab;
    Cal cal;
    Str decimal;
    bool keep_hour;
} PatCtx;

int pat_field(int letter);
bool pat_next(Str p, size_t* i, char* c, int* len, Str* lit, bool* quoted);
void skel_parse(Skel* s, Str pattern);
void skel_set(Skel* s, int field, char c, int len);
u32 skel_mask(const Skel* s);
Str cal_data(int tab, Cal cal, const char* key);
Str cal_style(int tab, Cal cal, bool time, int style, int hour);
Str pat_best(const PatCtx* x, const Skel* want);
Str pat_join(const PatCtx* x, Str date, Str time, int style, bool at);
Str pat_set_hour(Arena* a, Str p, int hour);
Str pat_interval(const PatCtx* x, const Skel* want, char diff);
#endif
