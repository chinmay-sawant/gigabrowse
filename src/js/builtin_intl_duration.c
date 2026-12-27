#include "builtin_temporal.h"

enum { LONG, SHORT, NARROW, NUMERIC, TWO_DIGIT, FRACTIONAL };

enum { STYLE_LONG, STYLE_SHORT, STYLE_NARROW, STYLE_DIGITAL };

enum { U_DAY = 3, U_HOUR, U_MINUTE, U_SECOND, U_MS, U_US, U_NS, NUNITS };

typedef struct DurFmt {
    IntlBase b;
    Str nu;
    int style, digits;
    u8 unit[NUNITS];
    bool always[NUNITS];
} DurFmt;

static const char where[]                 = "Intl.DurationFormat",
                  unit_styles[]           = "long short narrow numeric 2-digit";
static const char* const units[NUNITS]    = {"years",        "months",     "weeks",   "days",
                                             "hours",        "minutes",    "seconds", "milliseconds",
                                             "microseconds", "nanoseconds"};
static const char* const singular[NUNITS] = {"year",        "month",     "week",   "day",
                                             "hour",        "minute",    "second", "millisecond",
                                             "microsecond", "nanosecond"};

/**
 * Implement GetDurationUnitOptions for unit u; false with an error pending.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param f (DurFmt*)
 * @param u (int)
 * @return (bool)
 */
static bool unit_options(JSContext* cx, JSValue o, DurFmt* f, int u) {
    int prev = u ? f->unit[u - 1] : LONG, clock = u == U_MINUTE || u == U_SECOND;
    bool always = true;
    int s       = iopt_enum(cx, o, units[u],
                      u < U_HOUR ? "long short narrow"
                            : u < U_MS ? unit_styles
                                       : "long short narrow numeric",
                            where);
    if (s == -2)
        return false;
    if (s < 0) {
        if (f->style == STYLE_DIGITAL) {
            always = clock || u == U_HOUR;
            s      = u < U_HOUR ? SHORT : NUMERIC;
        } else if (prev >= NUMERIC) {
            always = clock;
            s      = NUMERIC;
        } else {
            always = false;
            s      = f->style;
        }
    }
    if (s == NUMERIC && u >= U_MS) {
        s      = FRACTIONAL;
        always = false;
    }
    char name[24];
    snprintf(name, sizeof name, "%sDisplay", units[u]);
    int d = iopt_enum(cx, o, name, "auto always", where);
    if (d == -2)
        return false;
    if (d >= 0)
        always = d;
    if (always && s == FRACTIONAL) {
        jerr_range(cx, "%s: %s cannot be always when the unit is part of a fraction", where, name);
        return false;
    }
    if ((prev == FRACTIONAL && s != FRACTIONAL) ||
        ((prev == NUMERIC || prev == TWO_DIGIT) && s < NUMERIC)) {
        jerr_range(cx, "%s: the style of %s does not fit the numeric unit before it", where,
                   units[u]);
        return false;
    }
    if (clock && prev >= NUMERIC)
        s = TWO_DIGIT;
    f->unit[u]   = (u8)s;
    f->always[u] = always;
    return true;
}

/**
 * Read the options of a duration formatter; NULL with an error pending.
 * @param cx (JSContext*)
 * @param locales (JSValue)
 * @param o (JSValue)
 * @return (DurFmt*)
 */
static DurFmt* df_make(JSContext* cx, JSValue locales, JSValue o) {
    if ((locales = intl_canon(cx, locales)) == JS_EXCEPTION ||
        (o = iopt_object(cx, o)) == JS_EXCEPTION)
        return NULL;
    DurFmt* f = intl_alloc(sizeof *f);
    RKey nu   = {.k = "nu", .ok = nu_ok};
    if (!iopt_matcher(cx, o, where) ||
        !iopt_type(cx, o, "numberingSystem", "nu", where, &f->b.a, &nu.opt) ||
        !intl_resolve(cx, locales, &f->b, &nu, 1))
        goto fail;
    f->nu = nu.val.p ? nu.val : idata(f->b.tab, "ns");
    if ((f->style = iopt_enum(cx, o, "style", "long short narrow digital", where)) == -2)
        goto fail;
    if (f->style < 0)
        f->style = STYLE_SHORT;
    for (int u = 0; u < NUNITS; u++)
        if (!unit_options(cx, o, f, u))
            goto fail;
    if (!iopt_int(cx, o, "fractionalDigits", 0, 9, -1, &f->digits))
        goto fail;
    return f;
fail:
    intl_free(f);
    return NULL;
}

/**
 * Implement the Intl.DurationFormat constructor.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue df_ctor(JSCall* c) {
    JSValue proto = TRY(jo_create_from_ctor(c->cx, c->new_target, I_IntlDurationFormatPrototype));
    DurFmt* f     = df_make(c->cx, ARG(0), ARG(1));
    return f ? intl_wrap(c->cx, IK_DURATION, proto, f) : JS_EXCEPTION;
}

/**
 * Unit u and everything smaller as one exact number of units u.
 * @param d (const Duration*)
 * @param u (int)
 * @param a (Arena*)
 * @param zero (bool*)
 * @return (Dec)
 */
static Dec exact(const Duration* d, int u, Arena* a, bool* zero) {
    static const i64 scale[] = {1000000000, 1000000, 1000, 1};
    i128 n                   = 0;
    for (int k = u; k < NUNITS; k++)
        n += (i128)d->v[k] * scale[k - U_SECOND];
    *zero = !n;
    Dec r = {.neg = n < 0};
    if (n < 0)
        n = -n;
    char t[48];
    int i = sizeof t, len;
    while (n) {
        t[--i] = (char)(n % 10);
        n /= 10;
    }
    len   = (int)sizeof t - i;
    r.exp = len - 3 * (U_NS - u);
    while (len && !t[i + len - 1])
        len--;
    r.n = len;
    r.d = memcpy(arena_alloc(a, 48), t + i, (size_t)len);
    return r;
}

typedef struct Out {
    Parts* to;
    Parts* items;
} Out;

/**
 * Callback of list_format(): append an element's parts or a literal between them.
 * @param ud (void*)
 * @param element (bool)
 * @param index (int)
 * @param lit (Str)
 * @return (void)
 */
static void emit(void* ud, bool element, int index, Str lit) {
    Out* o = ud;
    if (element)
        parts_append(o->to, &o->items[index]);
    else
        parts_add(o->to, "literal", lit);
}

/**
 * Set how the number of one unit is written: as a unit of its own or as digits of a clock.
 * @param f (const DurFmt*)
 * @param u (int)
 * @param nf (NumFmt*)
 * @return (void)
 */
static void unit_style(const DurFmt* f, int u, NumFmt* nf) {
    if (f->unit[u] == TWO_DIGIT)
        nf->dg.min_int = 2;
    if (f->unit[u] < NUMERIC) {
        nf->style      = NS_UNIT;
        nf->unit       = str_c(singular[u]);
        nf->unit_width = f->unit[u] == SHORT ? 0 : f->unit[u] == NARROW ? 1 : 2;
    } else
        nf->grouping = UG_NONE;
}

/**
 * Tell whether seconds follow, so that zero minutes must be written between them and the hours.
 * @param f (const DurFmt*)
 * @param d (const Duration*)
 * @return (bool)
 */
static bool seconds_follow(const DurFmt* f, const Duration* d) {
    bool need = f->always[U_SECOND];
    for (int k = U_SECOND; k < NUNITS; k++)
        need |= d->v[k] != 0;
    return need;
}

/**
 * Implement PartitionDurationFormatPattern, appending the parts to out.
 * @param f (const DurFmt*)
 * @param d (const Duration*)
 * @param out (Parts*)
 * @return (void)
 */
static void format(const DurFmt* f, const Duration* d, Parts* out) {
    Arena a             = {0};
    Parts items[NUNITS] = {0};
    Str texts[NUNITS] = {{0}}, sy = idata(f->b.tab, "sy/" STR_FMT, STR_ARG(f->nu)),
        sep     = ifield(sy.n ? sy : idata(f->b.tab, "sy/latn"), 9);
    int n       = 0;
    bool joined = false, sign = true, negative = false;
    for (int u = 0; u < NUNITS; u++)
        negative |= d->v[u] < 0;
    for (int u = 0; u < NUNITS; u++) {
        NumFmt nf = {0};
        nf_simple(&nf, f->b.tab, f->nu);
        nf.dg.max_frac = 0;
        nf.dg.mode     = RM_TRUNC;
        Dec v;
        bool zero = d->v[u] == 0, last = false;
        dec_from_f64(&v, d->v[u], &a);
        if (u >= U_SECOND && u < U_NS && f->unit[u + 1] == FRACTIONAL) {
            v              = exact(d, u, &a, &zero);
            nf.dg.max_frac = f->digits < 0 ? 9 : f->digits;
            nf.dg.min_frac = f->digits < 0 ? 0 : f->digits;
            last           = true;
        }
        if (!zero || f->always[u] || (u == U_MINUTE && joined && seconds_follow(f, d))) {
            v.neg   = sign && (zero ? negative : v.neg);
            nf.sign = sign ? SD_AUTO : SD_NEVER;
            sign    = false;
            unit_style(f, u, &nf);
            Parts *p = &items[joined ? n - 1 : n++], one = {.unit = singular[u]};
            if (joined)
                parts_add(p, "literal", sep);
            nf_format(&nf, &v, &one);
            parts_append(p, &one);
            parts_free(&one);
            if (f->unit[u] >= NUMERIC)
                joined = true;
        }
        if (last)
            break;
    }
    for (int i = 0; i < n; i++)
        texts[i] = (Str){(char*)items[i].b.p, items[i].b.n};
    static const char* const types[] = {"unit", "unit-short", "unit-narrow", "unit-short"};
    Out o                            = {out, items};
    if (n)
        list_format(f->b.tab, types[f->style], texts, n, emit, &o);
    for (int i = 0; i < NUNITS; i++)
        parts_free(&items[i]);
    arena_free(&a);
}

/**
 * Implement Intl.DurationFormat.prototype.format and formatToParts.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue df_format(JSCall* c) {
    DurFmt* f = intl_this(c, IK_DURATION,
                          c->magic ? "Intl.DurationFormat.prototype.formatToParts"
                                   : "Intl.DurationFormat.prototype.format");
    Duration d;
    if (!f || !temporal_to_duration(c->cx, ARG(0), &d))
        return JS_EXCEPTION;
    Parts p = {0};
    format(f, &d, &p);
    return c->magic ? parts_array(c->cx, &p, false) : parts_string(c->cx, &p);
}

/**
 * Implement Temporal.Duration.prototype.toLocaleString; v is the duration object.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param locales (JSValue)
 * @param options (JSValue)
 * @return (JSValue)
 */
JSValue durf_format_value(JSContext* cx, JSValue v, JSValue locales, JSValue options) {
    DurFmt* f = df_make(cx, locales, options);
    if (!f)
        return JS_EXCEPTION;
    Parts p = {0};
    format(f, &((TemporalDur*)as_obj(v))->d, &p);
    intl_free(f);
    return parts_string(cx, &p);
}

/**
 * Implement Intl.DurationFormat.prototype.resolvedOptions.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue df_resolved(JSCall* c) {
    JSContext* cx = c->cx;
    DurFmt* f     = intl_this(c, IK_DURATION, "Intl.DurationFormat.prototype.resolvedOptions");
    if (!f)
        return JS_EXCEPTION;
    JSValue o = js_object(cx);
    iset_str(cx, o, "locale", f->b.locale);
    iset_str(cx, o, "numberingSystem", f->nu);
    iset_str(cx, o, "style", ienum("long short narrow digital", f->style));
    for (int u = 0; u < NUNITS; u++) {
        char name[24];
        snprintf(name, sizeof name, "%sDisplay", units[u]);
        iset_str(cx, o, units[u],
                 ienum(unit_styles, f->unit[u] == FRACTIONAL ? NUMERIC : f->unit[u]));
        iset(cx, o, name, CSTR(f->always[u] ? "always" : "auto"));
    }
    if (f->digits >= 0)
        iset(cx, o, "fractionalDigits", js_int(f->digits));
    return o;
}

/**
 * Create Intl.DurationFormat.
 * @param cx (JSContext*)
 * @param intl (JSValue)
 * @return (void)
 */
void intl_duration_init(JSContext* cx, JSValue intl) {
    static const JSPropDef p[] = {JS_STRC("@@toStringTag", "Intl.DurationFormat"),
                                  JS_METHOD("format", df_format, 1, 0),
                                  JS_METHOD("formatToParts", df_format, 1, 1),
                                  JS_METHOD("resolvedOptions", df_resolved, 0, 0)};
    intl_service(cx, intl, "DurationFormat", df_ctor, JB_CTOR_ONLY, I_NONE,
                 I_IntlDurationFormatPrototype);
    JB_PROPS(cx, cx->in[I_IntlDurationFormatPrototype], p);
}
