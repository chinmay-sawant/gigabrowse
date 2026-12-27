#ifndef BUILTIN_TEMPORAL_H
#define BUILTIN_TEMPORAL_H
#include "builtin_intl.h"
typedef __int128 i128;

typedef struct IsoDate {
    i32 y, m, d;
} IsoDate;

typedef struct IsoTime {
    i32 h, mi, s, ms, us, ns;
} IsoTime;

typedef struct IsoDT {
    IsoDate d;
    IsoTime t;
} IsoDT;

i64 iso_days(i64 y, int m, i64 d);
IsoDate iso_from_days(i64 days);
int iso_month_len(i64 y, int m);
int iso_weekday(i64 days);

typedef enum {
    CAL_ISO,
    CAL_GREGORY,
    CAL_JAPANESE,
    CAL_BUDDHIST,
    CAL_ROC,
    CAL_COPTIC,
    CAL_ETHIOPIC,
    CAL_ETHIOAA,
    CAL_INDIAN,
    CAL_PERSIAN,
    CAL_HEBREW,
    CAL_ISLAMIC_CIVIL,
    CAL_ISLAMIC_TBLA,
    CAL_UMALQURA,
    CAL_CHINESE,
    CAL_DANGI,
    CAL_COUNT
} Cal;

extern const char* const cal_ids[CAL_COUNT];
int cal_find(Str id);

typedef struct CalDate {
    i32 year, month, day;
    int code;
    bool leap;
    const char* era;
    i32 era_year;
    int era_index;
    int month_len, year_len, months, day_of_year;
    bool leap_year;
} CalDate;

CalDate cal_date(Cal c, i64 days);
i64 cal_to_days(Cal c, i64 year, int month, int day);
int cal_months(Cal c, i64 year);
int cal_month_len(Cal c, i64 year, int month);
void cal_month_code(Cal c, i64 year, int month, int* code, bool* leap);
int cal_month_of_code(Cal c, i64 year, int code, bool leap);
bool cal_code_possible(Cal c, int code, bool leap);
int cal_max_day(Cal c, int code, bool leap);
bool cal_has_eras(Cal c);
bool cal_era_year(Cal c, Str era, i64 era_year, i64* year);

typedef enum {
    TK_NONE,
    TK_INSTANT,
    TK_ZONED,
    TK_DATETIME,
    TK_DATE,
    TK_TIME,
    TK_YEARMONTH,
    TK_MONTHDAY,
    TK_DURATION
} TemporalKind;

typedef struct Temporal {
    JSObject o;
    u8 kind, cal;
    i32 ns;
    i64 s;
    const TimeZone* tz;
    IsoDT dt;
} Temporal;

typedef struct Duration {
    f64 v[10];
} Duration;

typedef struct TemporalDur {
    JSObject o;
    u8 kind;
    Duration d;
} TemporalDur;

/**
 * Kind of a Temporal object, TK_NONE for any other value.
 * @param v (JSValue)
 * @return (TemporalKind)
 */
static inline TemporalKind temporal_kind(JSValue v) {
    return v_class(v, C_TEMPORAL) ? (TemporalKind)((Temporal*)as_obj(v))->kind : TK_NONE;
}

/**
 * View a value as a Temporal object; the caller has checked temporal_kind().
 * @param v (JSValue)
 * @return (Temporal*)
 */
static inline Temporal* as_temporal(JSValue v) { return (Temporal*)as_obj(v); }

bool temporal_to_duration(JSContext* cx, JSValue v, Duration* d);
#endif
