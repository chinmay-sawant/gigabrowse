#ifndef BUILTIN_INTL_H
#define BUILTIN_INTL_H
#include "builtin.h"

typedef struct IntlTab {
    const char* name;
    int at, n, parent;
} IntlTab;

typedef struct IntlName {
    const char* name;
    int tab;
} IntlName;

typedef struct IntlRange {
    u32 lo, hi;
    int prop;
} IntlRange;

extern const char intl_pool[];
extern const u32 intl_ent[][2];
extern const IntlTab intl_tabs[];
extern const int intl_ntabs;
extern const IntlName intl_names[];
extern const int intl_nnames;
extern const IntlRange intl_sentence[];
extern const int intl_nsentence;
extern const u32 intl_chinese[201], intl_dangi[201];
extern const int intl_umalqura_start;
extern const u16 intl_umalqura[301];
extern const u16 intl_persian_shift[];
extern const int intl_npersian_shift;
Str idata(int tab, const char* key_fmt, ...) PRINTF_LIKE(2, 3);
Str isup(const char* key_fmt, ...) PRINTF_LIKE(1, 2);
Str ifield(Str v, int i);
int ifields(Str v);

typedef struct LKey {
    Str k, v;
} LKey;

typedef struct LTag {
    Arena* a;
    Str lang, script, region;
    Str *var, *attr, *ext;
    LKey *kw, *tf;
    int nvar, nattr, next, nkw, ntf;
    bool has_u, has_t;
    Str tlang, priv;
} LTag;

bool ltag_parse(Arena* a, Str s, LTag* t);
void ltag_canon(LTag* t);
Str ltag_str(const LTag* t);
Str ltag_base(const LTag* t);
Str ltag_kw(const LTag* t, const char* key, bool* present);
void ltag_set_kw(LTag* t, const char* key, Str v);
bool ltag_maximize(LTag* t);
void ltag_minimize(LTag* t);
bool ltag_is_type(Str s);
Str ltag_canon_type(Arena* a, const char* key, Str v);
int intl_find_locale(Str base);
int intl_find_name(Str base, Str* name);

typedef enum {
    IK_LOCALE,
    IK_COLLATOR,
    IK_NUMBER,
    IK_DATE,
    IK_PLURAL,
    IK_RELATIVE,
    IK_LIST,
    IK_NAMES,
    IK_DURATION,
    IK_SEGMENTER,
    IK_SEGMENTS,
    IK_SEGITER
} IntlKind;

typedef struct IntlBase {
    Arena a;
    int tab;
    Str locale;
} IntlBase;

void* intl_alloc(size_t size);
void intl_free(void* data);
JSValue intl_wrap(JSContext* cx, IntlKind k, JSValue proto, void* data);
void* intl_this(JSCall* c, IntlKind k, const char* method);
void* intl_data(JSValue v, IntlKind k);

typedef struct RKey {
    const char* k;
    Str opt;
    bool (*ok)(int tab, Str v);
    Str val;
} RKey;

JSValue intl_canon(JSContext* cx, JSValue locales);
bool intl_locale_list(JSContext* cx, JSValue v, Arena* a, Str** out, int* n);
bool intl_resolve(JSContext* cx, JSValue locales, IntlBase* b, RKey* keys, int nkeys);
JSValue intl_supported_locales(JSCall* c);
JSValue intl_class(JSContext* cx, JSValue ns, const char* name, JSNative fn, int length, int kind,
                   Intrinsic ctor_slot, Intrinsic proto_slot);
JSValue intl_service(JSContext* cx, JSValue ns, const char* name, JSNative fn, int kind,
                     Intrinsic ctor_slot, Intrinsic proto_slot);
JSValue intl_chain(JSCall* c, Intrinsic ctor, JSValue made);
void* intl_unwrap(JSCall* c, IntlKind k, Intrinsic ctor, const char* method, JSValue* obj);
JSValue intl_cached(JSContext* cx, IntlKind k, JSValue locales, JSValue options);
void intl_cache(JSContext* cx, IntlKind k, JSValue locales, JSValue options, JSValue made);
JSValue intl_bound(JSContext* cx, JSValue obj, JSNative fn, int length);

JSValue iopt_object(JSContext* cx, JSValue v);
int iopt_enum(JSContext* cx, JSValue opts, const char* name, const char* allowed,
              const char* where);
int iopt_bool(JSContext* cx, JSValue opts, const char* name);
bool iopt_str(JSContext* cx, JSValue opts, const char* name, Arena* a, Str* out);
bool iopt_int(JSContext* cx, JSValue opts, const char* name, int lo, int hi, int dflt, int* out);
bool iopt_int_value(JSContext* cx, JSValue v, const char* name, int lo, int hi, int dflt, int* out);
bool iopt_matcher(JSContext* cx, JSValue opts, const char* where);
bool iopt_type(JSContext* cx, JSValue opts, const char* name, const char* key, const char* where,
               Arena* a, Str* out);
Str ienum(const char* allowed, int i);
void iset(JSContext* cx, JSValue o, const char* name, JSValue v);
void iset_str(JSContext* cx, JSValue o, const char* name, Str v);

typedef struct Part {
    const char* type;
    u32 end;
    u8 src;
    const char* unit;
} Part;

typedef struct Parts {
    Buf b;
    VEC(Part) v;
    u8 src;
    const char* unit;
} Parts;

void parts_add(Parts* p, const char* type, Str s);
JSValue parts_string(JSContext* cx, Parts* p);
JSValue parts_array(JSContext* cx, Parts* p, bool with_source);
void parts_free(Parts* p);
void parts_append(Parts* p, const Parts* q);

typedef struct Dec {
    bool neg;
    u8 kind;
    int n, exp;
    u8* d;
} Dec;

enum { DEC_FIN, DEC_INF, DEC_NAN };

void dec_from_f64(Dec* d, f64 v, Arena* a);
bool dec_from_str(Dec* d, Str digits, Arena* a);
bool dec_from_value(JSContext* cx, JSValue v, Dec* d, Arena* a);
int dec_cmp(const Dec* a, const Dec* b);

enum {
    RM_CEIL,
    RM_FLOOR,
    RM_EXPAND,
    RM_TRUNC,
    RM_HALF_CEIL,
    RM_HALF_FLOOR,
    RM_HALF_EXPAND,
    RM_HALF_TRUNC,
    RM_HALF_EVEN
};

typedef struct Digits {
    int min_int, min_frac, max_frac, min_sig, max_sig, increment, mode;
    u8 type;
    bool strip_zero;
} Digits;

typedef struct NumFmt {
    IntlBase b;
    Str nu;
    int style, notation, compact_long, sign, currency_display, unit_width, grouping;
    bool accounting;
    char currency[4];
    Str unit;
    Digits dg;
    u32 zero;
} NumFmt;

enum { NS_DECIMAL, NS_PERCENT, NS_CURRENCY, NS_UNIT };

enum { NN_STANDARD, NN_SCIENTIFIC, NN_ENGINEERING, NN_COMPACT };

enum { SD_AUTO, SD_NEVER, SD_ALWAYS, SD_EXCEPT_ZERO, SD_NEGATIVE };

enum { UG_ALWAYS, UG_AUTO, UG_MIN2, UG_NONE };

bool nf_init(JSContext* cx, NumFmt* f, JSValue locales, JSValue options);
void nf_simple(NumFmt* f, int tab, Str nu);
void nf_format(const NumFmt* f, const Dec* d, Parts* out);
bool nf_digit_options(JSContext* cx, JSValue opts, Digits* d, int mnfd, int mxfd, bool compact,
                      const char* where);
void nf_digit_props(JSContext* cx, JSValue o, const Digits* d);
void nf_round(const Digits* g, Dec* d, Arena* a, int* min_frac_out);
void nf_put_digits(Buf* b, u32 zero, Str ascii);
bool nu_ok(int tab, Str v);
u32 nu_zero(Str nu);
int plural_select(int tab, bool ordinal, const Dec* d, int visible_frac, int compact_exp);
extern const char* const plural_names[6];

typedef struct TimeZone TimeZone;
const TimeZone* tz_find(Str id);
const TimeZone* tz_utc(void);
const TimeZone* tz_system(void);
void tz_act(const TimeZone* z);
bool tz_file(const char* name, Buf* out);
Str tz_id(const TimeZone* z);
Str tz_primary(const TimeZone* z);
bool tz_is_offset(const TimeZone* z, int* minutes);
int tz_offset(const TimeZone* z, i64 epoch_s, bool* dst);
bool tz_transition(const TimeZone* z, i64 epoch_s, bool next, i64* out);

void list_format(int tab, const char* type, const Str* items, int n,
                 void (*emit)(void* ud, bool element, int index, Str literal), void* ud);

JSValue dtf_format_temporal(JSContext* cx, JSValue v, JSValue locales, JSValue options);
JSValue durf_format_value(JSContext* cx, JSValue v, JSValue locales, JSValue options);
void intl_number_init(JSContext* cx, JSValue intl);
void intl_date_init(JSContext* cx, JSValue intl);
void intl_text_init(JSContext* cx, JSValue intl);
void intl_collator_init(JSContext* cx, JSValue intl);
void intl_duration_init(JSContext* cx, JSValue intl);
Str intl_collations(int tab);
bool intl_calendar_ok(int tab, Str v);
#endif
