#include "builtin_intl.h"
#include "unicode.h"

static const char styles[]        = "long short narrow";
static const char* const suffix[] = {"", "-short", "-narrow"};
#define ENUM(var, name, list, dflt)                                                                \
    if (((var) = iopt_enum(cx, o, name, list, where)) == -2)                                       \
        goto fail;                                                                                 \
    if ((var) < 0)                                                                                 \
    (var) = dflt

typedef struct Relative {
    IntlBase b;
    int style;
    bool auto_;
    NumFmt nf;
} Relative;

static const char units[] = "second minute hour day week month quarter year";

/**
 * Implement the Intl.RelativeTimeFormat constructor.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue rt_ctor(JSCall* c) {
    static const char where[] = "Intl.RelativeTimeFormat";
    JSContext* cx             = c->cx;
    JSValue proto = TRY(jo_create_from_ctor(cx, c->new_target, I_IntlRelativeTimeFormatPrototype)),
            locales = TRY(intl_canon(cx, ARG(0))), o = ARG(1);
    if (!js_is_undefined(o))
        o = TRY(js_to_object(cx, o));
    Relative* r = intl_alloc(sizeof *r);
    RKey nu     = {.k = "nu", .ok = nu_ok};
    int e;
    if (!iopt_matcher(cx, o, where) ||
        !iopt_type(cx, o, "numberingSystem", "nu", where, &r->b.a, &nu.opt) ||
        !intl_resolve(cx, locales, &r->b, &nu, 1))
        goto fail;
    ENUM(r->style, "style", styles, 0);
    ENUM(e, "numeric", "always auto", 0);
    r->auto_ = e;
    nf_simple(&r->nf, r->b.tab, nu.val.p ? nu.val : idata(r->b.tab, "ns"));
    return intl_wrap(cx, IK_RELATIVE, proto, r);
fail:
    intl_free(r);
    return JS_EXCEPTION;
}

/**
 * Implement Intl.RelativeTimeFormat.prototype.format and formatToParts.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue rt_format(JSCall* c) {
    JSContext* cx = c->cx;
    Relative* r   = intl_this(c, IK_RELATIVE,
                            c->magic ? "Intl.RelativeTimeFormat.prototype.formatToParts"
                                       : "Intl.RelativeTimeFormat.prototype.format");
    f64 v;
    if (!r || !jv_to_num(cx, ARG(0), &v))
        return JS_EXCEPTION;
    Arena a     = {0};
    Parts p     = {0};
    JSValue res = JS_EXCEPTION;
    Str u       = js_to_str(cx, ARG(1), &a);
    if (!u.p)
        goto out;
    int k = -1;
    for (int i = 0; i < 8; i++) {
        Str n = ienum(units, i);
        if (str_eq(u, n) || (u.n == n.n + 1 && u.p[n.n] == 's' && str_starts(u, n)))
            k = i;
    }
    if (k < 0) {
        jerr_range(cx, "Invalid unit argument for %s() '" STR_FMT "'",
                   c->magic ? "formatToParts" : "format", STR_ARG(u));
        goto out;
    }
    if (!isfinite(v)) {
        jerr_range(cx, "Invalid time value");
        goto out;
    }
    Str name = ienum(units, k),
        pat  = idata(r->b.tab, "rt/" STR_FMT "%s", STR_ARG(name), suffix[r->style]);
    if (!ifields(pat))
        pat = idata(r->b.tab, "rt/" STR_FMT, STR_ARG(name));
    if (r->auto_ && v == trunc(v) && fabs(v) <= 2) {
        Str s = ifield(pat, 14 + (int)v);
        if (s.n) {
            parts_add(&p, "literal", s);
            goto done;
        }
    }
    Dec d;
    dec_from_f64(&d, fabs(v), &a);
    Dec q = d;
    int mf, pl;
    nf_round(&r->nf.dg, &q, &a, &mf);
    pl       = plural_select(r->b.tab, false, &q, MAX(q.n ? MAX(q.n - q.exp, 0) : 0, mf), 0);
    int past = signbit(v) ? 0 : 6;
    Str f    = ifield(pat, past + pl);
    if (!f.n)
        f = ifield(pat, past + 5);
    size_t from = 0;
    for (size_t i = 0; i + 2 < f.n; i++)
        if (!memcmp(f.p + i, "{0}", 3)) {
            parts_add(&p, "literal", str_sub(f, from, i));
            static const char* const lit[] = {"second", "minute", "hour",    "day",
                                              "week",   "month",  "quarter", "year"};
            p.unit                         = lit[k];
            nf_format(&r->nf, &d, &p);
            p.unit = NULL;
            from   = i + 3;
        }
    parts_add(&p, "literal", str_sub(f, from, f.n));
done:
    res = c->magic ? parts_array(cx, &p, false) : parts_string(cx, &p);
out:
    arena_free(&a);
    return res;
}

/**
 * Implement Intl.RelativeTimeFormat.prototype.resolvedOptions.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue rt_resolved(JSCall* c) {
    JSContext* cx = c->cx;
    Relative* r   = intl_this(c, IK_RELATIVE, "Intl.RelativeTimeFormat.prototype.resolvedOptions");
    if (!r)
        return JS_EXCEPTION;
    JSValue o = js_object(cx);
    iset_str(cx, o, "locale", r->b.locale);
    iset_str(cx, o, "style", ienum(styles, r->style));
    iset(cx, o, "numeric", CSTR(r->auto_ ? "auto" : "always"));
    iset_str(cx, o, "numberingSystem", r->nf.nu);
    return o;
}

typedef struct List {
    IntlBase b;
    int type, style;
} List;

/**
 * Implement the Intl.ListFormat constructor.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue li_ctor(JSCall* c) {
    static const char where[] = "Intl.ListFormat";
    JSContext* cx             = c->cx;
    JSValue proto   = TRY(jo_create_from_ctor(cx, c->new_target, I_IntlListFormatPrototype)),
            locales = TRY(intl_canon(cx, ARG(0))), o = TRY(iopt_object(cx, ARG(1)));
    List* l = intl_alloc(sizeof *l);
    if (!iopt_matcher(cx, o, where) || !intl_resolve(cx, locales, &l->b, NULL, 0))
        goto fail;
    ENUM(l->type, "type", "conjunction disjunction unit", 0);
    ENUM(l->style, "style", styles, 0);
    return intl_wrap(cx, IK_LIST, proto, l);
fail:
    intl_free(l);
    return JS_EXCEPTION;
}

/**
 * Whether a Spanish word starts with the sound i, before which "y" becomes "e".
 * @param s (Str)
 * @return (bool)
 */
static bool sounds_like_i(Str s) {
    size_t h = s.n && ch_lower(s.p[0]) == 'h';
    int c0 = s.n > h ? ch_lower(s.p[h]) : 0, c1 = s.n > h + 1 ? ch_lower(s.p[h + 1]) : 0;
    return c0 == 'i' && c1 != 'a' && c1 != 'e';
}

/**
 * Whether a Spanish word or number starts with the sound o, before which "o" becomes "u".
 * @param s (Str)
 * @return (bool)
 */
static bool sounds_like_o(Str s) {
    size_t h = s.n && ch_lower(s.p[0]) == 'h';
    if (s.n > h && ch_lower(s.p[h]) == 'o')
        return true;
    if (s.n > 1 && s.p[0] == '1' && s.p[1] == '1')
        return s.n == 2 || !ch_digit(s.p[2]);
    return s.n && s.p[0] == '8';
}

/**
 * Get the text between {0} and {1}.
 * The conjunction in front of `next` may depend on how that sounds or is written.
 * @param tab (int)
 * @param pat (Str)
 * @param next (Str)
 * @param buf (char*)
 * @param cap (size_t)
 * @return (Str)
 */
static Str list_mid(int tab, Str pat, Str next, char* buf, size_t cap) {
    size_t a = 0, b = pat.n;
    for (size_t i = 0; i + 2 < pat.n; i++)
        if (pat.p[i] == '{' && pat.p[i + 2] == '}') {
            if (pat.p[i + 1] == '0')
                a = i + 3;
            else
                b = i;
        }
    Str m = str_sub(pat, MIN(a, b), b);
    if (str_eq(m, S(" y ")) && str_eq(ifield(idata(tab, "li/or"), 3), S("{0} o {1}")))
        return sounds_like_i(next) ? S(" e ") : m;
    if (str_eq(m, S(" o ")) && str_eq(ifield(idata(tab, "li/standard"), 3), S("{0} y {1}")))
        return sounds_like_o(next) ? S(" u ") : m;
    bool hebrew = next.n && ((u8)next.p[0] == 0xD7 || (u8)next.p[0] == 0xD6);
    if (m.n >= 2 && !memcmp(m.p + m.n - 2, "\xD7\x95", 2) && !hebrew) {
        snprintf(buf, cap, STR_FMT "-", STR_ARG(m));
        return str_c(buf);
    }
    return m;
}

/**
 * Text of a list pattern before {0} when `front`, else after {1}.
 * @param pat (Str)
 * @param front (bool)
 * @return (Str)
 */
static Str list_edge(Str pat, bool front) {
    for (size_t i = 0; i + 2 < pat.n; i++)
        if (pat.p[i] == '{' && pat.p[i + 1] == (front ? '0' : '1') && pat.p[i + 2] == '}')
            return front ? str_sub(pat, 0, i) : str_sub(pat, i + 3, pat.n);
    return S("");
}

/**
 * Pass the items and the literals between them to `emit`, in the locale's list pattern.
 * @param tab (int)
 * @param type (const char*)
 * @param items (const Str*)
 * @param n (int)
 * @param emit (void (*)(void* ud, bool element, int index, Str literal))
 * @param ud (void*)
 * @return (void)
 */
void list_format(int tab, const char* type, const Str* items, int n,
                 void (*emit)(void* ud, bool element, int index, Str literal), void* ud) {
    Str p = idata(tab, "li/%s", type), start = ifield(p, 0), middle = ifield(p, 1),
        end = ifield(p, n == 2 ? 3 : 2);
    if (n > 1) {
        emit(ud, false, 0, list_edge(end, true));
        for (int i = 0; i < n - 3; i++)
            emit(ud, false, 0, list_edge(middle, true));
        if (n > 2)
            emit(ud, false, 0, list_edge(start, true));
    }
    for (int i = 0; i < n; i++) {
        emit(ud, true, i, items[i]);
        if (i + 1 == n)
            break;
        if (i)
            emit(ud, false, 0, list_edge(i == 1 ? start : middle, false));
        char buf[64];
        emit(ud, false, 0,
             list_mid(tab,
                      i + 2 == n ? end
                      : i == 0   ? start
                                 : middle,
                      items[i + 1], buf, sizeof buf));
    }
    if (n > 1)
        emit(ud, false, 0, list_edge(end, false));
}

/**
 * Callback of list_format() that adds each piece as a part.
 * @param ud (void*)
 * @param element (bool)
 * @param index (int)
 * @param s (Str)
 * @return (void)
 */
static void li_emit(void* ud, bool element, int index, Str s) {
    Parts* p = ud;
    if (element && !s.n) {
        Part e = {.type = "element", .end = (u32)p->b.n};
        vec_push(&p->v, e);
    } else
        parts_add(p, element ? "element" : "literal", s);
}

/**
 * Implement Intl.ListFormat.prototype.format and formatToParts.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue li_format(JSCall* c) {
    static const char* const types[] = {"standard", "or", "unit"};
    JSContext* cx                    = c->cx;
    List* l                          = intl_this(c, IK_LIST,
                        c->magic ? "Intl.ListFormat.prototype.formatToParts"
                                                          : "Intl.ListFormat.prototype.format");
    if (!l)
        return JS_EXCEPTION;
    Arena a    = {0};
    VEC(Str) v = {0};
    JSValue r  = JS_EXCEPTION, x;
    if (!js_is_undefined(ARG(0))) {
        Iter it;
        int st;
        if (!iter_open(cx, ARG(0), false, &it))
            goto out;
        while ((st = iter_step(cx, &it, &x)) == 1) {
            if (!v_str(x)) {
                jerr_value(cx, JS_TYPE_ERROR, "Iterable yielded %s which is not a string", x);
                iter_close(cx, &it, JS_EXCEPTION);
                goto out;
            }
            vec_push(&v, js_to_str(cx, x, &a));
        }
        if (st < 0)
            goto out;
    }
    char type[24];
    snprintf(type, sizeof type, "%s%s", types[l->type], suffix[l->style]);
    Parts p = {0};
    list_format(l->b.tab, type, v.p, (int)v.n, li_emit, &p);
    r = c->magic ? parts_array(cx, &p, false) : parts_string(cx, &p);
out:
    vec_free(&v);
    arena_free(&a);
    return r;
}

/**
 * Implement Intl.ListFormat.prototype.resolvedOptions.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue li_resolved(JSCall* c) {
    JSContext* cx = c->cx;
    List* l       = intl_this(c, IK_LIST, "Intl.ListFormat.prototype.resolvedOptions");
    if (!l)
        return JS_EXCEPTION;
    JSValue o = js_object(cx);
    iset_str(cx, o, "locale", l->b.locale);
    iset_str(cx, o, "type", ienum("conjunction disjunction unit", l->type));
    iset_str(cx, o, "style", ienum(styles, l->style));
    return o;
}

enum { DN_LANGUAGE, DN_REGION, DN_SCRIPT, DN_CURRENCY, DN_CALENDAR, DN_FIELD };

typedef struct Names {
    IntlBase b;
    int style, type, fallback;
    bool standard;
} Names;

static const char dn_types[] = "language region script currency calendar dateTimeField";

/**
 * Implement the Intl.DisplayNames constructor.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue dn_ctor(JSCall* c) {
    static const char where[] = "Intl.DisplayNames";
    JSContext* cx             = c->cx;
    JSValue proto   = TRY(jo_create_from_ctor(cx, c->new_target, I_IntlDisplayNamesPrototype)),
            locales = TRY(intl_canon(cx, ARG(0))), o = ARG(1);
    if (js_is_undefined(o))
        return jerr_type(cx, "Required option \"type\" must not be undefined");
    if (!v_obj(o))
        return jerr_type(cx, "Incorrect options information provided");
    Names* n = intl_alloc(sizeof *n);
    int e;
    if (!iopt_matcher(cx, o, where) || !intl_resolve(cx, locales, &n->b, NULL, 0))
        goto fail;
    ENUM(n->style, "style", "narrow short long", 2);
    ENUM(n->type, "type", dn_types, -1);
    if (n->type < 0) {
        jerr_type(cx, "Required option \"type\" must not be undefined");
        goto fail;
    }
    ENUM(n->fallback, "fallback", "code none", 0);
    ENUM(e, "languageDisplay", "dialect standard", 0);
    n->standard = e;
    return intl_wrap(cx, IK_NAMES, proto, n);
fail:
    intl_free(n);
    return JS_EXCEPTION;
}

/**
 * Look up a name in the wanted width; the short ones are listed under key + "s".
 * @param n (const Names*)
 * @param key (const char*)
 * @param code (Str)
 * @return (Str)
 */
static Str dn_width(const Names* n, const char* key, Str code) {
    Str s = n->style != 2 ? idata(n->b.tab, "%ss/" STR_FMT, key, STR_ARG(code)) : S("");
    return s.n ? s : idata(n->b.tab, "%s/" STR_FMT, key, STR_ARG(code));
}

/**
 * Replace {0} and {1} of a template; the result lives in the arena.
 * @param a (Arena*)
 * @param tpl (Str)
 * @param x (Str)
 * @param y (Str)
 * @return (Str)
 */
static Str fill(Arena* a, Str tpl, Str x, Str y) {
    Buf b = {0};
    for (size_t i = 0; i < tpl.n; i++) {
        if (i + 2 < tpl.n && tpl.p[i] == '{' && tpl.p[i + 2] == '}') {
            buf_puts(&b, tpl.p[i + 1] == '0' ? x : y);
            i += 2;
        } else
            buf_putc(&b, tpl.p[i]);
    }
    Str r = arena_str(a, buf_str(&b));
    buf_free(&b);
    return r;
}

/**
 * Name of a language tag in dialect or standard form; "" when nothing of it is known.
 * @param n (const Names*)
 * @param t (const LTag*)
 * @param a (Arena*)
 * @return (Str)
 */
static Str dn_language(const Names* n, const LTag* t, Arena* a) {
    bool script = t->script.n, region = t->region.n;
    Str name = {0}, dp = idata(n->b.tab, "dp"), q = {0};
    if (!n->standard) {
        if (script && region &&
            (name = dn_width(n, "dl",
                             arena_printf(a, STR_FMT "-" STR_FMT "-" STR_FMT, STR_ARG(t->lang),
                                          STR_ARG(t->script), STR_ARG(t->region))))
                .n)
            script = region = false;
        else if (script && !region &&
                 (name = dn_width(
                      n, "dl",
                      arena_printf(a, STR_FMT "-" STR_FMT, STR_ARG(t->lang), STR_ARG(t->script))))
                     .n)
            script = false;
        else if (region && !script &&
                 (name = dn_width(
                      n, "dl",
                      arena_printf(a, STR_FMT "-" STR_FMT, STR_ARG(t->lang), STR_ARG(t->region))))
                     .n)
            region = false;
    }
    if (!name.n)
        name = dn_width(n, "dl", t->lang);
    if (!name.n && !script && !region && !t->nvar)
        return name;
    if (!name.n)
        name = t->lang;
#define ADD(s, code)                                                                               \
    do {                                                                                           \
        Str v = (s);                                                                               \
        if (!v.n)                                                                                  \
            v = (code);                                                                            \
        q = q.n ? fill(a, ifield(dp, 1), q, v) : v;                                                \
    } while (0)
    if (script)
        ADD(dn_width(n, "ds", t->script), t->script);
    if (region)
        ADD(dn_width(n, "dr", t->region), t->region);
    for (int i = 0; i < t->nvar; i++)
        ADD(idata(n->b.tab, "dv/" STR_FMT, STR_ARG(t->var[i])), t->var[i]);
    return q.n ? fill(a, ifield(dp, 0), name, q) : name;
}

/**
 * Bring a region, script or currency code into its usual case; false when it is malformed.
 * @param type (int)
 * @param code (char*)
 * @param n (size_t)
 * @return (bool)
 */
static bool dn_fixed_code(int type, char* code, size_t n) {
    bool alpha = true, digit = true;
    for (size_t i = 0; i < n; i++) {
        alpha &= ch_alpha(code[i]);
        digit &= ch_digit(code[i]);
        code[i] = (char)(type == DN_SCRIPT && i             ? ch_lower(code[i])
                         : code[i] >= 'a' && code[i] <= 'z' ? code[i] - 32
                                                            : code[i]);
    }
    if (type == DN_REGION)
        return (alpha && n == 2) || (digit && n == 3);
    return alpha && n == (type == DN_SCRIPT ? 4 : 3);
}

/**
 * Return the name of a country, static; empty when there is none.
 * @param lang (Str) a tag of BCP 47
 * @param code (Str) two letters
 * @return (Str)
 */
Str js_region_name(Str lang, Str code) {
    char name[2];
    Arena a = {0};
    LTag t;
    const bool ok = code.n == 2 && ltag_parse(&a, lang, &t);
    const int tab = ok ? intl_find_locale(ltag_base(&t)) : -1;
    arena_free(&a);
    if (tab < 0)
        return S("");
    memcpy(name, code.p, 2);
    return dn_fixed_code(DN_REGION, name, 2) ? idata(tab, "dr/" STR_FMT, STR_ARG(str_n(name, 2)))
                                             : S("");
}

/**
 * Look up the name of a date field; false when there is no such field.
 * @param n (const Names*)
 * @param s (Str)
 * @param name (Str*)
 * @return (bool)
 */
static bool dn_field(const Names* n, Str s, Str* name) {
    static const char fields[] =
        "era year quarter month weekOfYear weekday day dayPeriod hour minute second timeZoneName";
    bool ok = false;
    for (int i = 0; i < 12; i++)
        ok |= str_eq(s, ienum(fields, i));
    if (!ok)
        return false;
    if (str_eq(s, S("dayPeriod")))
        s = S("dayperiod");
    else if (str_eq(s, S("timeZoneName")))
        s = S("zone");
    *name = ifield(idata(n->b.tab, "fd/" STR_FMT, STR_ARG(s)), 2 - n->style);
    return true;
}

/**
 * Implement Intl.DisplayNames.prototype.of.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue dn_of(JSCall* c) {
    JSContext* cx = c->cx;
    Names* n      = intl_this(c, IK_NAMES, "Intl.DisplayNames.prototype.of");
    if (!n)
        return JS_EXCEPTION;
    Arena a   = {0};
    JSValue r = JS_EXCEPTION;
    Str s = js_to_str(cx, ARG(0), &a), name = {0};
    if (!s.p)
        goto out;
    Str code = arena_str(&a, s);
    bool ok;
    switch (n->type) {
    case DN_LANGUAGE: {
        LTag t;
        ok = ltag_parse(&a, s, &t) && !t.has_u && !t.has_t && !t.next && !t.priv.n;
        if (ok) {
            ltag_canon(&t);
            code = ltag_str(&t);
            name = dn_language(n, &t, &a);
        }
        break;
    }
    case DN_REGION:
    case DN_SCRIPT:
    case DN_CURRENCY:
        ok = dn_fixed_code(n->type, (char*)(uintptr_t)code.p, code.n);
        if (ok)
            name = n->type == DN_CURRENCY ? ifield(idata(n->b.tab, "cu/" STR_FMT, STR_ARG(code)), 2)
                                          : dn_width(n, n->type == DN_REGION ? "dr" : "ds", code);
        break;
    case DN_CALENDAR:
        ok = ltag_is_type(s);
        if (ok) {
            code = ltag_canon_type(&a, "ca", s);
            name = idata(n->b.tab, "dc/" STR_FMT, STR_ARG(code));
        }
        break;
    default:
        ok = dn_field(n, s, &name);
    }
    if (!ok) {
        jerr_range(cx, "Invalid argument to Intl.DisplayNames.prototype.of");
        goto out;
    }
    r = name.n ? js_string(cx, name) : n->fallback ? JS_UNDEFINED : js_string(cx, code);
out:
    arena_free(&a);
    return r;
}

/**
 * Implement Intl.DisplayNames.prototype.resolvedOptions.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue dn_resolved(JSCall* c) {
    JSContext* cx = c->cx;
    Names* n      = intl_this(c, IK_NAMES, "Intl.DisplayNames.prototype.resolvedOptions");
    if (!n)
        return JS_EXCEPTION;
    JSValue o = js_object(cx);
    iset_str(cx, o, "locale", n->b.locale);
    iset_str(cx, o, "style", ienum("narrow short long", n->style));
    iset_str(cx, o, "type", ienum(dn_types, n->type));
    iset_str(cx, o, "fallback", ienum("code none", n->fallback));
    if (n->type == DN_LANGUAGE)
        iset_str(cx, o, "languageDisplay", ienum("dialect standard", n->standard));
    return o;
}

typedef struct Segmenter {
    IntlBase b;
    int gran;
} Segmenter;

typedef struct Segments {
    IntlBase b;
    int gran;
    u32 n, *end;
    u8* word;
} Segments;

static const char grans[] = "grapheme word sentence";

/**
 * Implement the Intl.Segmenter constructor.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue sg_ctor(JSCall* c) {
    static const char where[] = "Intl.Segmenter";
    JSContext* cx             = c->cx;
    JSValue proto   = TRY(jo_create_from_ctor(cx, c->new_target, I_IntlSegmenterPrototype)),
            locales = TRY(intl_canon(cx, ARG(0))), o = TRY(iopt_object(cx, ARG(1)));
    Segmenter* s = intl_alloc(sizeof *s);
    if (!iopt_matcher(cx, o, where) || !intl_resolve(cx, locales, &s->b, NULL, 0))
        goto fail;
    ENUM(s->gran, "granularity", grans, 0);
    return intl_wrap(cx, IK_SEGMENTER, proto, s);
fail:
    intl_free(s);
    return JS_EXCEPTION;
}

enum {
    SB_OTHER,
    SB_SEP,
    SB_CR,
    SB_LF,
    SB_FORMAT,
    SB_EXTEND,
    SB_SP,
    SB_LOWER,
    SB_UPPER,
    SB_OLETTER,
    SB_NUMERIC,
    SB_ATERM,
    SB_SCONTINUE,
    SB_STERM,
    SB_CLOSE
};

/**
 * Sentence_Break class of a code point.
 * @param cp (u32)
 * @return (int)
 */
static int sentence_class(u32 cp) {
    int lo = 0, hi = intl_nsentence;
    while (lo < hi) {
        int m = (lo + hi) / 2;
        if (intl_sentence[m].hi < cp)
            lo = m + 1;
        else
            hi = m;
    }
    return lo < intl_nsentence && intl_sentence[lo].lo <= cp ? intl_sentence[lo].prop : SB_OTHER;
}

#define PARA(c) ((c) == SB_SEP || (c) == SB_CR || (c) == SB_LF)

/**
 * Skip a run of one class from j on.
 * @param k (const u8*)
 * @param n (size_t)
 * @param j (size_t)
 * @param cls (u8)
 * @return (size_t)
 */
static size_t skip_class(const u8* k, size_t n, size_t j, u8 cls) {
    while (j < n && k[j] == cls)
        j++;
    return j;
}

/**
 * Index after the paragraph separator at j; CR LF counts as one.
 * @param k (const u8*)
 * @param n (size_t)
 * @param j (size_t)
 * @return (size_t)
 */
static size_t after_para(const u8* k, size_t n, size_t j) {
    return j + 1 + (k[j] == SB_CR && j + 1 < n && k[j + 1] == SB_LF);
}

/**
 * Index of the lower case letter by which rule SB8 continues a sentence after j, or n.
 * @param k (const u8*)
 * @param n (size_t)
 * @param j (size_t)
 * @return (size_t)
 */
static size_t lower_ahead(const u8* k, size_t n, size_t j) {
    while (j < n && k[j] != SB_OLETTER && k[j] != SB_UPPER && k[j] != SB_LOWER && !PARA(k[j]) &&
           k[j] != SB_ATERM && k[j] != SB_STERM)
        j++;
    return j < n && k[j] == SB_LOWER ? j : n;
}

/**
 * Find the end of the sentence starting at i by rules SB3 to SB998 of UAX 29.
 * k holds one class per unit; Extend and Format were merged into what they follow.
 * @param k (const u8*)
 * @param n (size_t)
 * @param i (size_t)
 * @return (size_t)
 */
static size_t next_sentence(const u8* k, size_t n, size_t i) {
    size_t from = i;
    for (; i < n; i++) {
        if (PARA(k[i]))
            return after_para(k, n, i);
        if (k[i] != SB_ATERM && k[i] != SB_STERM)
            continue;
        bool aterm = k[i] == SB_ATERM;
        size_t j   = i + 1;
        if (aterm && j < n &&
            (k[j] == SB_NUMERIC ||
             (k[j] == SB_UPPER && i > from && (k[i - 1] == SB_UPPER || k[i - 1] == SB_LOWER))))
            continue;
        j = skip_class(k, n, skip_class(k, n, j, SB_CLOSE), SB_SP);
        if (j < n && (k[j] == SB_SCONTINUE || k[j] == SB_ATERM || k[j] == SB_STERM)) {
            i = j - 1;
            continue;
        }
        size_t l = aterm ? lower_ahead(k, n, j) : n;
        if (l < n) {
            i = l;
            continue;
        }
        return j < n && PARA(k[j]) ? after_para(k, n, j) : j;
    }
    return n;
}

/**
 * Whether a word containing cp is word-like: letters and decimal digits.
 * @param cp (u32)
 * @return (bool)
 */
static bool word_char(u32 cp) {
    static _Thread_local const u32 *alpha, *digit;
    static _Thread_local size_t na, nd;
    if (cp < 128)
        return ch_alpha((int)cp) || ch_digit((int)cp);
    if (!digit) {
        alpha = uc_property_ranges(S("Alphabetic"), &na);
        digit = uc_property_ranges(S("Nd"), &nd);
    }
    for (int t = 0; t < 2; t++) {
        const u32* r = t ? digit : alpha;
        size_t lo = 0, hi = t ? nd : na;
        while (lo < hi) {
            size_t m = (lo + hi) / 2;
            if (r[2 * m + 1] < cp)
                lo = m + 1;
            else
                hi = m;
        }
        if (lo < (t ? nd : na) && r[2 * lo] <= cp)
            return true;
    }
    return false;
}

/**
 * Split a text into sentences.
 * @param t (Str)
 * @param end (u32*) gets where each one ends, in UTF-16 units; room for one in each byte of t
 * @return (size_t) how many there are
 */
size_t js_sentences(Str t, u32* end) {
    u8* k   = xmalloc(t.n + 1);
    u32 *at = xmalloc((t.n + 1) * sizeof *at), units16 = 0;
    size_t n = 0, count = 0;
    for (const char *q = t.p, *e = t.p + t.n; q < e;) {
        u32 cp = utf8_next(&q, e);
        int cl = sentence_class(cp);
        if ((cl == SB_FORMAT || cl == SB_EXTEND) && n && !PARA(k[n - 1])) {
            units16 += cp > 0xffff ? 2 : 1;
            continue;
        }
        k[n]    = (u8)cl;
        at[n++] = units16;
        units16 += cp > 0xffff ? 2 : 1;
    }
    at[n] = units16;
    for (size_t i = 0; i < n;) {
        i            = next_sentence(k, n, i);
        end[count++] = at[i];
    }
    free(k);
    free(at);
    return count;
}

/**
 * Implement Intl.Segmenter.prototype.segment; all boundaries are found at once.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue sg_segment(JSCall* c) {
    JSContext* cx = c->cx;
    Segmenter* g  = intl_this(c, IK_SEGMENTER, "Intl.Segmenter.prototype.segment");
    if (!g)
        return JS_EXCEPTION;
    JSValue str = TRY(js_to_string(cx, ARG(0)));
    Segments* s = intl_alloc(sizeof *s);
    s->gran     = g->gran;
    Buf b       = {0};
    jstr_to_buf(cx->rt, as_str(str), &b);
    Str t   = buf_str(&b);
    s->end  = arena_alloc(&s->b.a, (t.n + 1) * sizeof *s->end);
    s->word = arena_alloc(&s->b.a, t.n + 1);
    if (s->gran == 2)
        s->n = js_sentences(t, s->end);
    else {
        u32 at = 0;
        for (size_t i = 0; i < t.n;) {
            size_t next = s->gran ? uc_next_word(t, i) : uc_next_grapheme(t, i);
            if (next <= i)
                next = t.n;
            bool w = false;
            for (const char *q = t.p + i, *e = t.p + next; q < e;) {
                u32 cp = utf8_next(&q, e);
                at += cp > 0xffff ? 2 : 1;
                w = w || (s->gran && word_char(cp));
            }
            i              = next;
            s->word[s->n]  = w;
            s->end[s->n++] = at;
        }
    }
    buf_free(&b);
    JSValue o    = intl_wrap(cx, IK_SEGMENTS, cx->in[I_IntlSegmentsPrototype], s);
    as_box(o)->v = str;
    return o;
}

/**
 * Implement CreateSegmentDataObject for segment i.
 * @param cx (JSContext*)
 * @param segs (JSValue)
 * @param i (u32)
 * @return (JSValue)
 */
static JSValue seg_data(JSContext* cx, JSValue segs, u32 i) {
    const Segments* s = as_box(segs)->data;
    JSValue str = as_box(segs)->v, o = js_object(cx);
    u32 from = i ? s->end[i - 1] : 0;
    iset(cx, o, "segment", TRY(jstr_sub(cx, as_str(str), from, s->end[i])));
    iset(cx, o, "index", js_number(from));
    iset(cx, o, "input", str);
    if (s->gran == 1)
        iset(cx, o, "isWordLike", js_bool(s->word[i]));
    return o;
}

/**
 * Implement %SegmentsPrototype%.containing.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue segs_containing(JSCall* c) {
    Segments* s = intl_this(c, IK_SEGMENTS, "%SegmentsPrototype%.containing");
    f64 x;
    if (!s || !jv_to_integer(c->cx, ARG(0), &x))
        return JS_EXCEPTION;
    if (!(x >= 0) || !s->n || x >= s->end[s->n - 1])
        return JS_UNDEFINED;
    u32 lo = 0, hi = s->n - 1;
    while (lo < hi) {
        u32 m = (lo + hi) / 2;
        if (s->end[m] <= x)
            lo = m + 1;
        else
            hi = m;
    }
    return seg_data(c->cx, c->this_val, lo);
}

/**
 * Implement %SegmentsPrototype%[@@iterator].
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue segs_iterator(JSCall* c) {
    if (!intl_this(c, IK_SEGMENTS, "%SegmentsPrototype%[Symbol.iterator]"))
        return JS_EXCEPTION;
    JSValue o    = intl_wrap(c->cx, IK_SEGITER, c->cx->in[I_IntlSegmentIteratorPrototype],
                             intl_alloc(sizeof(IntlBase)));
    as_box(o)->v = c->this_val;
    return o;
}

/**
 * Implement next() of the segment iterator.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue segit_next(JSCall* c) {
    if (!intl_this(c, IK_SEGITER, "%SegmentIterator.prototype%.next"))
        return JS_EXCEPTION;
    JSBoxObj* b       = as_box(c->this_val);
    const Segments* s = as_box(b->v)->data;
    if (b->pos >= s->n)
        return vm_iter_result(c->cx, JS_UNDEFINED, true);
    return vm_iter_result(c->cx, TRY(seg_data(c->cx, b->v, b->pos++)), false);
}

/**
 * Implement Intl.Segmenter.prototype.resolvedOptions.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue sg_resolved(JSCall* c) {
    JSContext* cx = c->cx;
    Segmenter* s  = intl_this(c, IK_SEGMENTER, "Intl.Segmenter.prototype.resolvedOptions");
    if (!s)
        return JS_EXCEPTION;
    JSValue o = js_object(cx);
    iset_str(cx, o, "locale", s->b.locale);
    iset_str(cx, o, "granularity", ienum(grans, s->gran));
    return o;
}

/**
 * Create Intl.RelativeTimeFormat, ListFormat, DisplayNames and Segmenter.
 * @param cx (JSContext*)
 * @param intl (JSValue)
 * @return (void)
 */
void intl_text_init(JSContext* cx, JSValue intl) {
    static const JSPropDef rt[] = {JS_STRC("@@toStringTag", "Intl.RelativeTimeFormat"),
                                   JS_METHOD("resolvedOptions", rt_resolved, 0, 0),
                                   JS_METHOD("format", rt_format, 2, 0),
                                   JS_METHOD("formatToParts", rt_format, 2, 1)};
    static const JSPropDef li[] = {JS_STRC("@@toStringTag", "Intl.ListFormat"),
                                   JS_METHOD("resolvedOptions", li_resolved, 0, 0),
                                   JS_METHOD("format", li_format, 1, 0),
                                   JS_METHOD("formatToParts", li_format, 1, 1)};
    static const JSPropDef dn[] = {JS_STRC("@@toStringTag", "Intl.DisplayNames"),
                                   JS_METHOD("resolvedOptions", dn_resolved, 0, 0),
                                   JS_METHOD("of", dn_of, 1, 0)};
    static const JSPropDef sg[] = {JS_STRC("@@toStringTag", "Intl.Segmenter"),
                                   JS_METHOD("resolvedOptions", sg_resolved, 0, 0),
                                   JS_METHOD("segment", sg_segment, 1, 0)};
    static const JSPropDef ss[] = {JS_METHOD("containing", segs_containing, 1, 0),
                                   JS_METHOD("@@iterator", segs_iterator, 0, 0)};
    static const JSPropDef si[] = {JS_STRC("@@toStringTag", "Segmenter String Iterator"),
                                   JS_METHOD("next", segit_next, 0, 0)};
    intl_service(cx, intl, "RelativeTimeFormat", rt_ctor, JB_CTOR_ONLY, I_NONE,
                 I_IntlRelativeTimeFormatPrototype);
    JB_PROPS(cx, cx->in[I_IntlRelativeTimeFormatPrototype], rt);
    intl_service(cx, intl, "ListFormat", li_ctor, JB_CTOR_ONLY, I_NONE, I_IntlListFormatPrototype);
    JB_PROPS(cx, cx->in[I_IntlListFormatPrototype], li);
    jb_method(cx,
              intl_class(cx, intl, "DisplayNames", dn_ctor, 2, JB_CTOR_ONLY, I_NONE,
                         I_IntlDisplayNamesPrototype),
              "supportedLocalesOf", intl_supported_locales, 1, 0);
    JB_PROPS(cx, cx->in[I_IntlDisplayNamesPrototype], dn);
    intl_service(cx, intl, "Segmenter", sg_ctor, JB_CTOR_ONLY, I_NONE, I_IntlSegmenterPrototype);
    JB_PROPS(cx, cx->in[I_IntlSegmenterPrototype], sg);
    JB_PROPS(cx, jb_proto(cx, I_IntlSegmentsPrototype, cx->in[I_ObjectPrototype]), ss);
    JB_PROPS(cx, jb_proto(cx, I_IntlSegmentIteratorPrototype, cx->in[I_IteratorPrototype]), si);
}
