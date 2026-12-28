#ifndef BUILTIN_TEMPORAL_OPS_H
#define BUILTIN_TEMPORAL_OPS_H
#include "builtin_temporal.h"

typedef enum {
    U_YEAR,
    U_MONTH,
    U_WEEK,
    U_DAY,
    U_HOUR,
    U_MINUTE,
    U_SECOND,
    U_MS,
    U_US,
    U_NS,
    U_AUTO,
    U_UNSET
} Unit;

#define NS_DAY ((i128)86400000000000)
#define NS_MAX_INSTANT (NS_DAY * 100000000)
extern const i64 unit_ns[10];

typedef struct DateDur {
    i64 y, m, w, d;
} DateDur;

typedef struct InDur {
    DateDur date;
    i128 time;
} InDur;

enum { OV_CONSTRAIN, OV_REJECT };

enum { DIS_COMPATIBLE, DIS_EARLIER, DIS_LATER, DIS_REJECT };

enum { OFS_PREFER, OFS_USE, OFS_IGNORE, OFS_REJECT };

enum { OB_OPTION, OB_EXACT, OB_WALL };

enum {
    GOAL_ZONED     = 1,
    GOAL_DATETIME  = 2,
    GOAL_INSTANT   = 4,
    GOAL_TIME      = 8,
    GOAL_YEARMONTH = 16,
    GOAL_MONTHDAY  = 32
};

typedef struct IsoParse {
    int goal;
    IsoDate d;
    IsoTime t;
    bool has_year, has_time, z, has_offset, offset_sub_minute;
    i64 offset;
    Str zone, calendar;
} IsoParse;

bool iso_parse(Str s, int goals, IsoParse* r);
bool iso_parse_offset(Str s, i64* ns, bool* sub_minute);
bool iso_parse_duration(Str s, Duration* d);
bool iso_parse_month_code(Str s, int* code, bool* leap);
bool iso_is_zone_name(Str s);
bool iso_is_annotation_value(Str s);

i128 round_to(i128 x, i128 inc, int mode, bool as_if_positive);
f64 ratio(i128 n, i128 d);
i128 dt_ns(IsoDT dt);
IsoDT dt_from_ns(i128 ns);
i128 time_ns(IsoTime t);
IsoTime time_from_ns(i64 ns);
int date_cmp(IsoDate a, IsoDate b);
IsoDate date_add_days(IsoDate d, i64 n);
bool dt_ok(IsoDT dt);
bool date_ok(IsoDate d);
bool instant_ok(i128 ns);

/**
 * Nanoseconds since the epoch of an Instant or ZonedDateTime.
 * @param t (const Temporal*)
 * @return (i128)
 */
static inline i128 t_epoch(const Temporal* t) { return (i128)t->s * 1000000000 + t->ns; }

/**
 * Sign of x: -1, 0 or 1.
 * @param x (i128)
 * @return (int)
 */
static inline int sgn(i128 x) { return x < 0 ? -1 : x > 0; }

JSValue tm_new(JSContext* cx, TemporalKind k, Cal cal, IsoDT dt, JSValue proto);
JSValue tm_instant(JSContext* cx, i128 ns, JSValue proto);
JSValue tm_zoned(JSContext* cx, i128 ns, const TimeZone* tz, Cal cal, JSValue proto);
JSValue tm_duration(JSContext* cx, const Duration* d, JSValue proto);

i64 zone_offset_ns(const TimeZone* tz, i128 ns);
IsoDT zone_dt(const TimeZone* tz, i128 ns);
bool zone_epoch(JSContext* cx, const TimeZone* tz, IsoDT dt, int disambiguation, i128* ns);
bool zone_start_of_day(JSContext* cx, const TimeZone* tz, IsoDate d, i128* ns);
bool zone_interpret(JSContext* cx, IsoDate d, const IsoTime* t, int behaviour, i64 offset,
                    const TimeZone* tz, int disambiguation, int offset_option, bool match_minutes,
                    i128* ns);
bool zone_equal(const TimeZone* a, const TimeZone* b);
const TimeZone* zone_from_value(JSContext* cx, JSValue v);
const TimeZone* zone_from_str(JSContext* cx, Str s);
bool zone_from_annotation(JSContext* cx, Str s, const TimeZone** tz);
Str fmt_offset(char buf[24], i64 ns);

int opt_overflow(JSContext* cx, JSValue options);
int opt_disambiguation(JSContext* cx, JSValue o);
int opt_offset(JSContext* cx, JSValue o, int dflt);
int opt_rounding_mode(JSContext* cx, JSValue o, int dflt);
int opt_calendar_name(JSContext* cx, JSValue o);
i64 opt_increment(JSContext* cx, JSValue o);
int opt_unit(JSContext* cx, JSValue o, const char* name);
int opt_digits(JSContext* cx, JSValue o);
bool unit_check(JSContext* cx, const char* name, int unit, bool date, bool time, bool allow_auto);
bool increment_check(JSContext* cx, i64 inc, i64 max, bool inclusive);
i64 unit_max_increment(int unit);

typedef struct DiffSettings {
    int largest, smallest, mode;
    i64 inc;
} DiffSettings;

bool diff_settings(JSContext* cx, bool since, JSValue options, bool date, bool time,
                   unsigned disallowed, int fallback_smallest, int smallest_largest,
                   DiffSettings* s);

enum {
    F_YEAR     = 1,
    F_MONTH    = 2,
    F_CODE     = 4,
    F_DAY      = 8,
    F_ERA      = 16,
    F_ERA_YEAR = 32,
    F_HOUR     = 64,
    F_MINUTE   = 128,
    F_SECOND   = 256,
    F_MS       = 512,
    F_US       = 1024,
    F_NS       = 2048,
    F_OFFSET   = 4096,
    F_ZONE     = 8192,
    F_DATE     = F_YEAR | F_MONTH | F_CODE | F_DAY,
    F_TIME     = F_HOUR | F_MINUTE | F_SECOND | F_MS | F_US | F_NS
};

typedef struct Fields {
    unsigned has;
    f64 year, month, day, era_year, time[6];
    int code;
    bool leap;
    char era[24];
    i64 offset;
    const TimeZone* tz;
} Fields;

bool fields_read(JSContext* cx, Cal cal, JSValue o, unsigned want, unsigned required, bool partial,
                 Fields* f);
void fields_merge(Fields* f, const Fields* add);
void fields_of_date(Cal cal, IsoDate d, unsigned want, Fields* f);
bool fields_date(JSContext* cx, Cal cal, Fields* f, int overflow, IsoDate* d);
bool fields_year_month(JSContext* cx, Cal cal, Fields* f, int overflow, IsoDate* d);
bool fields_month_day(JSContext* cx, Cal cal, Fields* f, int overflow, IsoDate* d);
bool fields_time(JSContext* cx, const Fields* f, int overflow, IsoTime* t);
bool time_regulate(JSContext* cx, const f64 v[6], int overflow, IsoTime* t);
bool reject_temporal_like(JSContext* cx, JSValue v);
bool cal_from_value(JSContext* cx, JSValue v, Cal* c);
bool cal_from_str(JSContext* cx, Str id, Cal* c);
bool cal_of_object(JSContext* cx, JSValue o, Cal* c);

bool cal_add(JSContext* cx, Cal c, IsoDate d, DateDur dur, int overflow, IsoDate* out);
DateDur cal_until(Cal c, IsoDate a, IsoDate b, Unit largest);

bool to_date(JSContext* cx, JSValue v, JSValue options, IsoDate* d, Cal* c);
bool to_datetime(JSContext* cx, JSValue v, JSValue options, IsoDT* dt, Cal* c);
bool to_time(JSContext* cx, JSValue v, JSValue options, IsoTime* t);
bool to_time_or_midnight(JSContext* cx, JSValue v, IsoTime* t);
bool to_year_month(JSContext* cx, JSValue v, JSValue options, IsoDate* d, Cal* c);
bool to_month_day(JSContext* cx, JSValue v, JSValue options, IsoDate* d, Cal* c);
bool to_instant(JSContext* cx, JSValue v, i128* ns);
bool to_zoned(JSContext* cx, JSValue v, JSValue options, i128* ns, const TimeZone** tz, Cal* c);

bool dur_valid(const Duration* d);
int dur_sign(const Duration* d);
int dur_largest(const Duration* d);
Duration dur_negate(Duration d);
InDur dur_internal(const Duration* d);
InDur dur_internal_24h(const Duration* d);
bool dur_from_internal(JSContext* cx, InDur in, int largest, Duration* d);
int datedur_sign(DateDur d);
bool add_zoned(JSContext* cx, i128 ns, const TimeZone* tz, Cal c, InDur d, int overflow, i128* out);
bool add_instant(JSContext* cx, i128 ns, i128 time, i128* out);
bool diff_plain(JSContext* cx, IsoDT a, IsoDT b, Cal c, const DiffSettings* s, InDur* out);
bool diff_zoned(JSContext* cx, i128 a, i128 b, const TimeZone* tz, Cal c, const DiffSettings* s,
                InDur* out);
bool total_plain(JSContext* cx, IsoDT a, IsoDT b, Cal c, int unit, f64* out);
bool total_zoned(JSContext* cx, i128 a, i128 b, const TimeZone* tz, Cal c, int unit, f64* out);
bool round_relative(JSContext* cx, InDur* d, i128 origin, i128 dest, IsoDT dt, const TimeZone* tz,
                    Cal c, const DiffSettings* s);

typedef struct Relative {
    bool plain, zoned;
    IsoDate d;
    Cal cal;
    i128 ns;
    const TimeZone* tz;
} Relative;

bool relative_to(JSContext* cx, JSValue options, Relative* r);

void out_date(Buf* b, IsoDate d);
void out_time(Buf* b, IsoTime t, int digits);
void out_calendar(Buf* b, Cal c, int show);
JSValue out_string(JSContext* cx, Buf* b);

enum {
    G_CALENDAR,
    G_ERA,
    G_ERA_YEAR,
    G_YEAR,
    G_MONTH,
    G_MONTH_CODE,
    G_DAY,
    G_DAY_OF_WEEK,
    G_DAY_OF_YEAR,
    G_WEEK,
    G_WEEK_YEAR,
    G_DAYS_IN_WEEK,
    G_DAYS_IN_MONTH,
    G_DAYS_IN_YEAR,
    G_MONTHS_IN_YEAR,
    G_LEAP_YEAR,
    G_TIME
};

#define G(kind, field) ((kind) << 8 | (field))
#define DATE_GETTERS(k)                                                                            \
    JS_GETTER("calendarId", tm_get, G(k, G_CALENDAR)),                                             \
        JS_GETTER("monthCode", tm_get, G(k, G_MONTH_CODE))
#define YEAR_GETTERS(k)                                                                            \
    JS_GETTER("era", tm_get, G(k, G_ERA)), JS_GETTER("eraYear", tm_get, G(k, G_ERA_YEAR)),         \
        JS_GETTER("year", tm_get, G(k, G_YEAR)), JS_GETTER("month", tm_get, G(k, G_MONTH)),        \
        JS_GETTER("daysInMonth", tm_get, G(k, G_DAYS_IN_MONTH)),                                   \
        JS_GETTER("daysInYear", tm_get, G(k, G_DAYS_IN_YEAR)),                                     \
        JS_GETTER("monthsInYear", tm_get, G(k, G_MONTHS_IN_YEAR)),                                 \
        JS_GETTER("inLeapYear", tm_get, G(k, G_LEAP_YEAR))
#define DAY_GETTERS(k)                                                                             \
    JS_GETTER("day", tm_get, G(k, G_DAY)), JS_GETTER("dayOfWeek", tm_get, G(k, G_DAY_OF_WEEK)),    \
        JS_GETTER("dayOfYear", tm_get, G(k, G_DAY_OF_YEAR)),                                       \
        JS_GETTER("weekOfYear", tm_get, G(k, G_WEEK)),                                             \
        JS_GETTER("yearOfWeek", tm_get, G(k, G_WEEK_YEAR)),                                        \
        JS_GETTER("daysInWeek", tm_get, G(k, G_DAYS_IN_WEEK))
#define TIME_GETTERS(k)                                                                            \
    JS_GETTER("hour", tm_get, G(k, G_TIME)), JS_GETTER("minute", tm_get, G(k, G_TIME + 1)),        \
        JS_GETTER("second", tm_get, G(k, G_TIME + 2)),                                             \
        JS_GETTER("millisecond", tm_get, G(k, G_TIME + 3)),                                        \
        JS_GETTER("microsecond", tm_get, G(k, G_TIME + 4)),                                        \
        JS_GETTER("nanosecond", tm_get, G(k, G_TIME + 5))
JSValue tm_get(JSCall* c);
Temporal* tm_this(JSCall* c, TemporalKind k, const char* method);
JSValue tm_to_locale(JSCall* c);
JSValue tm_unit_or_options(JSContext* cx, JSValue v, const char* key);
bool tm_int(JSContext* cx, JSValue v, f64 dflt, f64* out);
bool tm_calendar_arg(JSContext* cx, JSValue v, Cal* c);
bool tm_result(JSContext* cx, bool since, InDur d, int largest, JSValue* out);

typedef struct Precision {
    int digits, mode, unit, calendar, offset, zone;
    i64 inc;
    JSValue tz;
} Precision;

bool tm_precision(JSContext* cx, JSValue o, TemporalKind k, Precision* p);
bool tm_round_options(JSContext* cx, JSValue v, bool day, i64* inc, int* unit, int* mode);
IsoDT dt_round(IsoDT dt, i128 step, int mode);

void tm_duration_init(JSContext* cx, JSValue ns);
void tm_plain_init(JSContext* cx, JSValue ns);
void tm_zoned_init(JSContext* cx, JSValue ns);
#endif
