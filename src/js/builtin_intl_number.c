#include "builtin_intl.h"

/**
 * Remove leading and trailing zero digits; the value stays the same.
 * @param d (Dec*)
 * @return (void)
 */
static void dec_trim(Dec* d) {
    int z = 0;
    while (z < d->n && !d->d[z])
        z++;
    d->d += z;
    d->n -= z;
    d->exp -= z;
    while (d->n && !d->d[d->n - 1])
        d->n--;
    if (!d->n)
        d->exp = 0;
}

/**
 * Parse a decimal literal or "Infinity" exactly, digits in the arena; false if malformed.
 * @param d (Dec*)
 * @param s (Str)
 * @param a (Arena*)
 * @return (bool)
 */
bool dec_from_str(Dec* d, Str s, Arena* a) {
    *d       = (Dec){0};
    size_t i = 0;
    if (i < s.n && (s.p[i] == '-' || s.p[i] == '+'))
        d->neg = s.p[i++] == '-';
    if (str_eq(str_sub(s, i, s.n), S("Infinity"))) {
        d->kind = DEC_INF;
        return true;
    }
    d->d     = arena_alloc(a, s.n + 1);
    bool dot = false, any = false;
    for (; i < s.n; i++) {
        if (s.p[i] == '.' && !dot) {
            dot = true;
            continue;
        }
        if (!ch_digit(s.p[i]))
            break;
        any          = true;
        d->d[d->n++] = (u8)(s.p[i] - '0');
        if (!dot)
            d->exp++;
    }
    if (!any)
        return false;
    if (i < s.n && (s.p[i] == 'e' || s.p[i] == 'E')) {
        i++;
        bool neg = i < s.n && s.p[i] == '-';
        if (i < s.n && (s.p[i] == '-' || s.p[i] == '+'))
            i++;
        i64 e       = 0;
        size_t from = i;
        for (; i < s.n && ch_digit(s.p[i]); i++)
            if (e < 100000000)
                e = e * 10 + s.p[i] - '0';
        if (i == from)
            return false;
        d->exp += (int)(neg ? -e : e);
    }
    if (i != s.n)
        return false;
    dec_trim(d);
    return true;
}

/**
 * Convert a double to its shortest decimal form that reads back as the same number.
 * @param d (Dec*)
 * @param v (f64)
 * @param a (Arena*)
 * @return (void)
 */
void dec_from_f64(Dec* d, f64 v, Arena* a) {
    *d = (Dec){.neg = signbit(v) && !isnan(v)};
    if (isnan(v)) {
        d->kind = DEC_NAN;
        return;
    }
    if (isinf(v)) {
        d->kind = DEC_INF;
        return;
    }
    if (v == 0)
        return;
    char b[NUM_BUF];
    int n = num_to_str(v, 10, b);
    dec_from_str(d, str_n(b, (size_t)n), a);
}

/**
 * Compare two decimals by value, zeroes being equal; returns -1, 0 or 1. NaN is not handled.
 * @param a (const Dec*)
 * @param b (const Dec*)
 * @return (int)
 */
int dec_cmp(const Dec* a, const Dec* b) {
    bool az = !a->n && a->kind == DEC_FIN, bz = !b->n && b->kind == DEC_FIN;
    if (az || bz)
        return az && bz ? 0 : az ? (b->neg ? 1 : -1) : a->neg ? -1 : 1;
    if (a->neg != b->neg)
        return a->neg ? -1 : 1;
    int s = a->neg ? -1 : 1;
    if (a->kind || b->kind)
        return a->kind == b->kind ? 0 : a->kind ? s : -s;
    if (a->exp != b->exp)
        return a->exp < b->exp ? -s : s;
    int c = memcmp(a->d, b->d, (size_t)MIN(a->n, b->n));
    return c ? (c < 0 ? -s : s) : a->n == b->n ? 0 : a->n < b->n ? -s : s;
}

/**
 * Implement ToIntlMathematicalValue: exact for BigInts and strings; false on an exception.
 * @param cx (JSContext*)
 * @param v (JSValue)
 * @param d (Dec*)
 * @param a (Arena*)
 * @return (bool)
 */
bool dec_from_value(JSContext* cx, JSValue v, Dec* d, Arena* a) {
    v = jv_to_primitive(cx, v, 1);
    if (js_is_exception(v))
        return false;
    if (js_is_bigint(v)) {
        JSValue s = jbig_to_string(cx, as_big(v), 10);
        return !js_is_exception(s) && dec_from_str(d, js_to_str(cx, s, a), a);
    }
    f64 f;
    if (!v_str(v)) {
        if (!jv_to_num(cx, v, &f))
            return false;
        dec_from_f64(d, f, a);
        return true;
    }
    f = jstr_to_number(cx->rt, as_str(v));
    if (isnan(f) || isinf(f)) {
        dec_from_f64(d, f, a);
        return true;
    }
    Str s         = js_to_str(cx, v, a);
    const char *p = s.p, *e = s.p + s.n;
    for (const char* q = p; q < e && lib_ws(utf8_next(&q, e));)
        p = q;
    s = str_n(p, (size_t)(e - p));
    for (size_t n = 0; n < s.n; n++)
        if (!ch_digit(s.p[n]) && !strchr("+-.eExXoObBaAcCdDfF", s.p[n])) {
            s.n = n;
            break;
        }
    if (!s.n) {
        dec_from_f64(d, 0, a);
        return true;
    }
    if (s.n > 2 && s.p[0] == '0' && !ch_digit(s.p[1]) && s.p[1] != '.' && ch_lower(s.p[1]) != 'e') {
        JSValue b = jbig_from_string(cx, as_str(js_string(cx, s)));
        if (js_is_exception(b))
            return false;
        if (js_is_bigint(b)) {
            b = jbig_to_string(cx, as_big(b), 10);
            return !js_is_exception(b) && dec_from_str(d, js_to_str(cx, b, a), a);
        }
    }
    if (!dec_from_str(d, s, a))
        dec_from_f64(d, f, a);
    if (f == 0 && d->n)
        dec_from_f64(d, f, a);
    return true;
}

/**
 * Decide whether an inexact value is rounded away from zero.
 * @param mode (int) RM_*
 * @param neg (bool) the value is negative
 * @param cmp (int) sign of the cut-off part minus half an increment
 * @param odd (bool) the kept part is an odd multiple of the increment
 * @return (bool)
 */
static bool rounds_up(int mode, bool neg, int cmp, bool odd) {
    switch (mode) {
    case RM_CEIL:
        return !neg;
    case RM_FLOOR:
        return neg;
    case RM_EXPAND:
        return true;
    case RM_TRUNC:
        return false;
    case RM_HALF_CEIL:
        return cmp > 0 || (!cmp && !neg);
    case RM_HALF_FLOOR:
        return cmp > 0 || (!cmp && neg);
    case RM_HALF_TRUNC:
        return cmp > 0;
    case RM_HALF_EVEN:
        return cmp > 0 || (!cmp && odd);
    default:
        return cmp >= 0;
    }
}

/**
 * Subtract a small number from a decimal integer that is not smaller.
 * @param n (u8*) len digits, the highest first
 * @param len (int)
 * @param sub (int)
 * @return (void)
 */
static void digits_sub(u8* n, int len, int sub) {
    for (int i = len - 1, br = 0; i >= 0 && (sub || br); i--) {
        int v = n[i] - sub % 10 - br;
        sub /= 10;
        br   = v < 0;
        n[i] = (u8)(v + 10 * br);
    }
}

/**
 * Add a small number to a decimal integer; the carry may run into the room in front of it.
 * @param n (u8*) len digits, the highest first
 * @param len (int)
 * @param add (int)
 * @return (int) index of the first digit of the sum, zero or negative
 */
static int digits_add(u8* n, int len, int add) {
    int i = len - 1, c = 0;
    for (; add || c || i >= 0; i--) {
        int v = n[i] + add % 10 + c;
        add /= 10;
        c    = v >= 10;
        n[i] = (u8)(v - 10 * c);
        if (!add && !c && i <= 0) {
            i--;
            break;
        }
    }
    return MIN(i + 1, 0);
}

/**
 * Keep k digits (k may be <= 0 or > n), rounding to a multiple of inc in the last place.
 * @param d (Dec*)
 * @param k (int)
 * @param inc (int)
 * @param mode (int)
 * @param a (Arena*)
 * @return (void)
 */
static void dec_round_at(Dec* d, int k, int inc, int mode, Arena* a) {
    if (d->kind || !d->n)
        return;
    if (k >= d->n && inc == 1)
        return;
    int len = MAX(k, 0);
    if (len > 2000)
        return;
    u8* n = arena_alloc(a, (size_t)len + 6);
    n += 5;
    memcpy(n, d->d, (size_t)MIN(len, d->n));
    int m2 = 0;
    for (int i = 0; i < len; i++)
        m2 = (m2 * 10 + n[i]) % (2 * inc);
    int r = m2 % inc, first = k < 0 || k >= d->n ? 0 : d->d[k];
    bool odd = m2 >= inc, rest = d->n > len, more = rest && (k < 0 || d->n > k + 1);
    int half = first < 5 ? -1 : first > 5 || more ? 1 : 0;
    int diff = inc - 2 * r, cmp = diff >= 2   ? -1
                                  : diff == 1 ? half
                                  : diff == 0 ? (rest ? 1 : 0)
                                              : 1;
    bool up = (r || rest) && rounds_up(mode, d->neg, cmp, odd);
    int add = (up ? inc : 0) - r, at = 0, exp = d->exp - k;
    if (add < 0)
        digits_sub(n, len, -add);
    else
        at = digits_add(n, len, add);
    d->d   = n + at;
    d->n   = len - at;
    d->exp = exp + d->n;
    dec_trim(d);
}

/**
 * Append n zeroes.
 * @param b (Buf*)
 * @param n (int)
 * @return (void)
 */
static void put_zeros(Buf* b, int n) {
    while (n-- > 0)
        buf_putc(b, '0');
}

/**
 * Round d by the digit options; *min_frac gets the number of fraction digits to show.
 * @param g (const Digits*)
 * @param d (Dec*)
 * @param a (Arena*)
 * @param min_frac (int*)
 * @return (void)
 */
void nf_round(const Digits* g, Dec* d, Arena* a, int* min_frac) {
    *min_frac = 0;
    if (d->kind)
        return;
    bool sig = g->type == 1;
    if (g->type >= 2) {
        Dec s = *d, f = *d;
        dec_round_at(&s, g->max_sig, 1, g->mode, a);
        dec_round_at(&f, f.exp + g->max_frac, g->increment, g->mode, a);
        int sm = (s.n ? s.exp - 1 : 0) - g->max_sig + 1, fm = -g->max_frac;
        sig = (sm <= fm) == (g->type == 2);
    }
    if (sig) {
        dec_round_at(d, g->max_sig, 1, g->mode, a);
        *min_frac = MAX(0, g->min_sig - (d->n ? d->exp : 1));
    } else {
        dec_round_at(d, d->exp + g->max_frac, g->increment, g->mode, a);
        *min_frac = g->min_frac;
    }
    if (g->strip_zero && d->n <= d->exp)
        *min_frac = 0;
}

/**
 * Whether v is a known numbering system, for RKey.ok.
 * @param tab (int)
 * @param v (Str)
 * @return (bool)
 */
bool nu_ok(int tab, Str v) { return isup("nd/" STR_FMT, STR_ARG(v)).n > 0; }

/**
 * Zero digit of a numbering system; 0 stands for hanidec, which has no digit range.
 * @param nu (Str)
 * @return (u32)
 */
u32 nu_zero(Str nu) {
    Str v = isup("nd/" STR_FMT, STR_ARG(nu));
    if (!v.n)
        return '0';
    u32 z = 0;
    for (size_t i = 0; i < v.n; i++) {
        int h = ch_hex((u8)v.p[i]);
        if (h < 0)
            return 0;
        z = z * 16 + (u32)h;
    }
    return z;
}

/**
 * Append s with its ASCII digits replaced by those of the numbering system.
 * @param b (Buf*)
 * @param zero (u32)
 * @param s (Str)
 * @return (void)
 */
void nf_put_digits(Buf* b, u32 zero, Str s) {
    static const u32 han[] = {0x3007, 0x4e00, 0x4e8c, 0x4e09, 0x56db,
                              0x4e94, 0x516d, 0x4e03, 0x516b, 0x4e5d};
    for (size_t i = 0; i < s.n; i++)
        if (!ch_digit(s.p[i]) || zero == '0')
            buf_putc(b, s.p[i]);
        else
            buf_put_cp(b, zero ? zero + (u32)(s.p[i] - '0') : han[s.p[i] - '0']);
}

const char* const plural_names[6] = {"zero", "one", "two", "few", "many", "other"};

typedef struct Opd {
    u64 v;
    bool big, frac;
} Opd;

/**
 * Read n digits as a plural operand, keeping only the low ones when there are too many.
 * @param d (const u8*)
 * @param n (int)
 * @return (Opd)
 */
static Opd opd(const u8* d, int n) {
    Opd o = {0};
    for (int i = 0; i < n; i++) {
        o.v = o.v * 10 + d[i];
        if (o.v >= 1000000000000000000ull) {
            o.big = true;
            o.v %= 1000000000ull;
        }
    }
    return o;
}

/**
 * Evaluate one plural rule on the operands n, i, v, w, f, t, c, e in the order nivwftce.
 * @param r (Str)
 * @param ops (const Opd*)
 * @return (bool)
 */
static bool rule_match(Str r, const Opd* ops) {
    static const char names[] = "nivwftce";
    const char *p = r.p, *e = r.p + r.n;
    bool all = true, any = false;
#define SKIP()                                                                                     \
    while (p < e && *p == ' ')                                                                     \
    p++
#define NUM(x)                                                                                     \
    do {                                                                                           \
        x = 0;                                                                                     \
        while (p < e && ch_digit(*p))                                                              \
            x = x * 10 + (u64)(*p++ - '0');                                                        \
    } while (0)
    while (p < e) {
        SKIP();
        const char* at = p < e ? strchr(names, *p) : NULL;
        if (!at)
            return false;
        Opd o = ops[at - names];
        p++;
        SKIP();
        if (p < e && *p == '%') {
            u64 m;
            p++;
            SKIP();
            NUM(m);
            if (m)
                o.v %= m;
            o.big = false;
            SKIP();
        }
        bool neg = p < e && *p == '!', hit = false;
        p += neg ? 2 : 1;
        for (;;) {
            u64 lo, hi;
            SKIP();
            NUM(lo);
            hi = lo;
            if (p + 1 < e && p[0] == '.' && p[1] == '.') {
                p += 2;
                NUM(hi);
            }
            hit |= !o.big && !o.frac && o.v >= lo && o.v <= hi;
            if (p < e && *p == ',') {
                p++;
                continue;
            }
            break;
        }
        all &= hit != neg;
        SKIP();
        if (e - p >= 3 && !memcmp(p, "and", 3)) {
            p += 3;
            continue;
        }
        any |= all;
        all = true;
        if (e - p >= 2 && !memcmp(p, "or", 2))
            p += 2;
        else
            break;
    }
    return any;
}

/**
 * Plural category, an index into plural_names, of a number shown with vis fraction digits.
 * @param tab (int)
 * @param ordinal (bool)
 * @param d (const Dec*)
 * @param vis (int)
 * @param cexp (int)
 * @return (int)
 */
int plural_select(int tab, bool ordinal, const Dec* d, int vis, int cexp) {
    Str rules = idata(tab, ordinal ? "po" : "pc");
    if (d->kind || !rules.n)
        return 5;
    u8 frac[24] = {0};
    int ni = MAX(d->exp, 0), nf = MIN(vis, 24);
    Opd ops[8] = {0};
    if (d->exp > 0) {
        ops[1] = opd(d->d, MIN(d->n, ni));
        for (int i = d->n; i < ni; i++) {
            ops[1].v *= 10;
            if (ops[1].v >= 1000000000000000000ull) {
                ops[1].big = true;
                ops[1].v %= 1000000000ull;
            }
        }
    }
    for (int i = 0; i < nf; i++) {
        int k   = d->exp + i;
        frac[i] = k >= 0 && k < d->n ? d->d[k] : 0;
    }
    int nt = nf;
    while (nt && !frac[nt - 1])
        nt--;
    ops[0]      = ops[1];
    ops[0].frac = nt > 0;
    ops[2].v    = (u64)vis;
    ops[3].v    = (u64)nt;
    ops[4]      = opd(frac, nf);
    ops[5]      = opd(frac, nt);
    ops[6].v = ops[7].v = (u64)cexp;
    for (int i = 0; i < 5; i++) {
        Str r = ifield(rules, i);
        if (r.n && rule_match(r, ops))
            return i;
    }
    return 5;
}

/**
 * Plural category of a range from the categories of its ends.
 * @param tab (int)
 * @param a (int)
 * @param b (int)
 * @return (int)
 */
static int plural_range(int tab, int a, int b) {
    static const char L[] = "zotfmx";
    Str r                 = idata(tab, "pr");
    for (size_t i = 0; i + 2 < r.n; i += 3)
        if (r.p[i] == L[a] && r.p[i + 1] == L[b])
            return (int)(strchr(L, r.p[i + 2]) - L);
    return b;
}

static const char RMODES[] =
    "ceil floor expand trunc halfCeil halfFloor halfExpand halfTrunc halfEven";

/**
 * Read roundingIncrement; false with an error pending.
 * @param cx (JSContext*)
 * @param opts (JSValue)
 * @param out (int*)
 * @return (bool)
 */
static bool read_increment(JSContext* cx, JSValue opts, int* out) {
    static const int incs[] = {1, 2, 5, 10, 20, 25, 50, 100, 200, 250, 500, 1000, 2000, 2500, 5000};
    if (!iopt_int(cx, opts, "roundingIncrement", 1, 5000, 1, out))
        return false;
    for (size_t i = 0; i < ARRAY_LEN(incs); i++)
        if (incs[i] == *out)
            return true;
    jerr_range(cx, "roundingIncrement value is out of range.");
    return false;
}

/**
 * Set the fraction digits from the two raw options and their defaults; false on an error.
 * @param cx (JSContext*)
 * @param raw (const JSValue*)
 * @param mn_d (int)
 * @param mx_d (int)
 * @param g (Digits*)
 * @return (bool)
 */
static bool fraction_digits(JSContext* cx, const JSValue* raw, int mn_d, int mx_d, Digits* g) {
    int mn, mx;
    g->min_frac = mn_d;
    g->max_frac = mx_d;
    if (js_is_undefined(raw[0]) && js_is_undefined(raw[1]))
        return true;
    if (!iopt_int_value(cx, raw[0], "minimumFractionDigits", 0, 100, -1, &mn) ||
        !iopt_int_value(cx, raw[1], "maximumFractionDigits", 0, 100, -1, &mx))
        return false;
    if (mn < 0)
        mn = MIN(mn_d, mx);
    else if (mx < 0)
        mx = MAX(mx_d, mn);
    else if (mn > mx) {
        jerr_range(cx, "maximumFractionDigits value is out of range.");
        return false;
    }
    g->min_frac = mn;
    g->max_frac = mx;
    return true;
}

/**
 * Check that a roundingIncrement other than 1 goes with one fixed number of fraction digits.
 * @param cx (JSContext*)
 * @param g (const Digits*)
 * @return (bool)
 */
static bool check_increment(JSContext* cx, const Digits* g) {
    if (g->increment == 1)
        return true;
    if (g->type) {
        jerr_type(cx, "roundingIncrement value is invalid.");
        return false;
    }
    if (g->min_frac != g->max_frac) {
        jerr_range(cx, "roundingIncrement value is out of range.");
        return false;
    }
    return true;
}

/**
 * Read the four options for fraction and significant digits, unchecked and in the spec's order.
 * @param cx (JSContext*)
 * @param opts (JSValue)
 * @param names (const char* const*)
 * @param raw (JSValue*)
 * @return (bool)
 */
static bool read_digit_options(JSContext* cx, JSValue opts, const char* const* names,
                               JSValue* raw) {
    for (int i = 0; i < 4; i++) {
        raw[i] = js_is_undefined(opts) ? JS_UNDEFINED : js_get(cx, opts, str_c(names[i]));
        if (raw[i] == JS_EXCEPTION)
            return false;
    }
    return true;
}

/**
 * Implement SetNumberFormatDigitOptions; false with an error pending.
 * @param cx (JSContext*)
 * @param opts (JSValue)
 * @param g (Digits*)
 * @param mnfd_d (int)
 * @param mxfd_d (int)
 * @param compact (bool)
 * @param where (const char*)
 * @return (bool)
 */
bool nf_digit_options(JSContext* cx, JSValue opts, Digits* g, int mnfd_d, int mxfd_d, bool compact,
                      const char* where) {
    static const char* const names[] = {"minimumFractionDigits", "maximumFractionDigits",
                                        "minimumSignificantDigits", "maximumSignificantDigits"};
    JSValue raw[4];
    if (!iopt_int(cx, opts, "minimumIntegerDigits", 1, 21, 1, &g->min_int) ||
        !read_digit_options(cx, opts, names, raw) || !read_increment(cx, opts, &g->increment))
        return false;
    int mode = iopt_enum(cx, opts, "roundingMode", RMODES, where);
    if (mode == -2)
        return false;
    g->mode  = mode < 0 ? RM_HALF_EXPAND : mode;
    int prio = iopt_enum(cx, opts, "roundingPriority", "auto morePrecision lessPrecision", where);
    if (prio == -2)
        return false;
    int tz = iopt_enum(cx, opts, "trailingZeroDisplay", "auto stripIfInteger", where);
    if (tz == -2)
        return false;
    g->strip_zero = tz == 1;
    if (g->increment != 1)
        mxfd_d = mnfd_d;
    bool has_sd  = !js_is_undefined(raw[2]) || !js_is_undefined(raw[3]),
         has_fd  = !js_is_undefined(raw[0]) || !js_is_undefined(raw[1]),
         need_sd = prio > 0 || has_sd, need_fd = prio > 0 || (!need_sd && (has_fd || !compact));
    g->min_sig = g->max_sig = g->min_frac = g->max_frac = 0;
    if (need_sd) {
        g->min_sig = 1;
        g->max_sig = 21;
        if (has_sd && (!iopt_int_value(cx, raw[2], names[2], 1, 21, 1, &g->min_sig) ||
                       !iopt_int_value(cx, raw[3], names[3], g->min_sig, 21, 21, &g->max_sig)))
            return false;
    }
    if (need_fd && !fraction_digits(cx, raw, mnfd_d, mxfd_d, g))
        return false;
    if (!need_sd && !need_fd) {
        g->type     = 2;
        g->min_frac = g->max_frac = 0;
        g->min_sig                = 1;
        g->max_sig                = 2;
    } else
        g->type = prio > 0 ? (u8)(prio + 1) : has_sd ? 1 : 0;
    return check_increment(cx, g);
}

/**
 * Add the minimum and maximum digits for resolvedOptions.
 * The rounding fields follow separately because other properties come between.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param g (const Digits*)
 * @return (void)
 */
static void digit_props1(JSContext* cx, JSValue o, const Digits* g) {
    iset(cx, o, "minimumIntegerDigits", js_int(g->min_int));
    if (g->type != 1) {
        iset(cx, o, "minimumFractionDigits", js_int(g->min_frac));
        iset(cx, o, "maximumFractionDigits", js_int(g->max_frac));
    }
    if (g->type) {
        iset(cx, o, "minimumSignificantDigits", js_int(g->min_sig));
        iset(cx, o, "maximumSignificantDigits", js_int(g->max_sig));
    }
}

/**
 * Add the rounding options to the object of resolvedOptions.
 * @param cx (JSContext*)
 * @param o (JSValue)
 * @param g (const Digits*)
 * @return (void)
 */
void nf_digit_props(JSContext* cx, JSValue o, const Digits* g) {
    iset(cx, o, "roundingIncrement", js_int(g->increment));
    iset_str(cx, o, "roundingMode", ienum(RMODES, g->mode));
    iset(cx, o, "roundingPriority",
         CSTR(g->type < 2    ? "auto"
              : g->type == 2 ? "morePrecision"
                             : "lessPrecision"));
    iset(cx, o, "trailingZeroDisplay", CSTR(g->strip_zero ? "stripIfInteger" : "auto"));
}

enum {
    SY_DECIMAL,
    SY_GROUP,
    SY_PERCENT,
    SY_PLUS,
    SY_MINUS,
    SY_APPROX,
    SY_EXP,
    SY_INF,
    SY_NAN,
    SY_TIME,
    SY_RANGE,
    SY_APPROX_PAT,
    SY_CUR_DECIMAL,
    SY_CUR_GROUP
};

enum { NP_DECIMAL, NP_PERCENT, NP_SCI, NP_CURRENCY, NP_CUR_ALPHA, NP_CUR_NONE, NP_ACCOUNTING };

/**
 * Return symbol SY_* of the numbering system in use, or of latn when it has none.
 * @param f (const NumFmt*)
 * @param i (int)
 * @return (Str)
 */
static Str sym(const NumFmt* f, int i) {
    Str v = idata(f->b.tab, "sy/" STR_FMT, STR_ARG(f->nu));
    return ifield(v.n ? v : idata(f->b.tab, "sy/latn"), i);
}

/**
 * Return number pattern NP_* of the numbering system in use, or of latn when it has none.
 * @param f (const NumFmt*)
 * @param i (int)
 * @return (Str)
 */
static Str pat(const NumFmt* f, int i) {
    Str v = idata(f->b.tab, "np/" STR_FMT, STR_ARG(f->nu));
    return ifield(v.n ? v : idata(f->b.tab, "np/latn"), i);
}

/**
 * Return what the locale has for this currency alone: euros look the same in all of Europe's
 * English.
 * @param f (const NumFmt*)
 * @param i (int) 0: the pattern, 1: the decimal separator, 2: that of groups
 * @return (Str) empty: as other currencies
 */
static Str own_way(const NumFmt* f, int i) {
    return f->style == NS_CURRENCY ? ifield(idata(f->b.tab, "cq/%s", f->currency), i) : S("");
}

/**
 * Whether c is a bidirectional mark.
 * @param c (u32)
 * @return (bool)
 */
static bool is_mark(u32 c) { return c == 0x200e || c == 0x200f || c == 0x61c; }

/**
 * Append a sign or percent symbol; the bidirectional marks around it are literals.
 * @param o (Parts*)
 * @param type (const char*)
 * @param s (Str)
 * @return (void)
 */
static void put_symbol(Parts* o, const char* type, Str s) {
    for (const char *p = s.p, *e = s.p + s.n; p < e;) {
        const char* q = p;
        bool m        = is_mark(utf8_next(&q, e));
        while (q < e) {
            const char* r = q;
            if (is_mark(utf8_next(&r, e)) != m)
                break;
            q = r;
        }
        parts_add(o, m ? "literal" : type, str_n(p, (size_t)(q - p)));
        p = q;
    }
}

/**
 * Whether c is a space of a number pattern or a bidirectional mark.
 * @param c (u32)
 * @return (bool)
 */
static bool is_space(u32 c) { return c == ' ' || c == 0xa0 || c == 0x202f || is_mark(c); }

/**
 * Append a unit, compact or currency name; the spaces next to the number are literals.
 * @param o (Parts*)
 * @param type (const char*)
 * @param s (Str)
 * @return (void)
 */
static void put_words(Parts* o, const char* type, Str s) {
    size_t a = 0, b = s.n;
    const char* e = s.p + s.n;
    for (const char* p = s.p; p < e && is_space(utf8_next(&p, e));)
        a = (size_t)(p - s.p);
    for (;;) {
        size_t i = b;
        while (i > a && ((u8)s.p[i - 1] & 0xc0) == 0x80)
            i--;
        if (i <= a)
            break;
        const char* p = s.p + i - 1;
        if (!is_space(utf8_next(&p, e)))
            break;
        b = i - 1;
    }
    parts_add(o, "literal", str_sub(s, 0, a));
    parts_add(o, type, str_sub(s, a, b));
    parts_add(o, "literal", str_sub(s, MAX(a, b), s.n));
}

typedef struct Layers {
    Parts op, mp, num, ms, os;
    int plural;
} Layers;

/**
 * Free the parts of all layers.
 * @param l (Layers*)
 * @return (void)
 */
static void layers_free(Layers* l) {
    parts_free(&l->op);
    parts_free(&l->mp);
    parts_free(&l->num);
    parts_free(&l->ms);
    parts_free(&l->os);
}

/**
 * Whether c lies in one of n sorted ranges, given as pairs of first and last.
 * @param r (const u32*)
 * @param n (size_t)
 * @param c (u32)
 * @return (bool)
 */
static bool cp_in(const u32* r, size_t n, u32 c) {
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        if (r[2 * m + 1] < c)
            lo = m + 1;
        else
            hi = m;
    }
    return lo < n && r[2 * lo] <= c;
}

/**
 * Whether c touching the digits calls for a space, by the currencySpacing rule of CLDR.
 * @param c (u32)
 * @return (bool)
 */
static bool wants_space(u32 c) {
    static _Thread_local const u32 *s, *z;
    static _Thread_local size_t ns, nz;
    if (!s) {
        s = uc_property_ranges(S("S"), &ns);
        z = uc_property_ranges(S("Z"), &nz);
    }
    return !cp_in(s, ns, c) && !cp_in(z, nz, c) && !is_mark(c);
}

/**
 * First or last code point of s, a space when it is empty.
 * @param s (Str)
 * @param last (bool)
 * @return (u32)
 */
static u32 edge_cp(Str s, bool last) {
    if (!s.n)
        return ' ';
    size_t i = 0;
    if (last) {
        i = s.n - 1;
        while (i && ((u8)s.p[i] & 0xc0) == 0x80)
            i--;
    }
    const char* p = s.p + i;
    return utf8_next(&p, s.p + s.n);
}

typedef struct Affix {
    const NumFmt* f;
    int sign;
    bool approx;
    Str cur;
    const char* words;
} Affix;

/**
 * Append the approximately sign and the plus or minus sign, as far as they are wanted.
 * @param o (Parts*)
 * @param x (const Affix*)
 * @return (void)
 */
static void put_sign(Parts* o, const Affix* x) {
    if (x->approx)
        put_symbol(o, "approximatelySign", sym(x->f, SY_APPROX));
    if (x->sign)
        put_symbol(o, x->sign < 0 ? "minusSign" : "plusSign",
                   sym(x->f, x->sign < 0 ? SY_MINUS : SY_PLUS));
}

/**
 * Append the prefix or suffix of a number pattern with its symbols filled in.
 * @param o (Parts*)
 * @param p (Str)
 * @param x (const Affix*)
 * @param prefix (bool)
 * @return (void)
 */
static void put_affix(Parts* o, Str p, const Affix* x, bool prefix) {
    bool quoted = false;
    Buf lit     = {0};
#define FLUSH()                                                                                    \
    do {                                                                                           \
        if (x->words)                                                                              \
            put_words(o, x->words, buf_str(&lit));                                                 \
        else                                                                                       \
            parts_add(o, "literal", buf_str(&lit));                                                \
        lit.n = 0;                                                                                 \
    } while (0)
    for (size_t i = 0; i < p.n; i++) {
        char c = p.p[i];
        if (c == '\'') {
            quoted = !quoted;
            continue;
        }
        if (!quoted && (c == '-' || c == '%' || !memcmp(p.p + i, "\xc2\xa4", MIN(2, p.n - i)))) {
            FLUSH();
            if (c == '-')
                put_sign(o, x);
            else if (c == '%')
                put_symbol(o, "percentSign", sym(x->f, SY_PERCENT));
            else {
                i++;
                if (!prefix && !o->b.n && wants_space(edge_cp(x->cur, false)))
                    parts_add(o, "literal", S("\u00a0"));
                parts_add(o, "currency", x->cur);
                if (prefix && i + 1 == p.n && wants_space(edge_cp(x->cur, true)))
                    parts_add(o, "literal", S("\u00a0"));
            }
            continue;
        }
        buf_putc(&lit, c);
    }
    FLUSH();
    buf_free(&lit);
}

/**
 * Split "prefix#,##0.00suffix" around the digits.
 * @param p (Str)
 * @param pre (Str*)
 * @param body (Str*)
 * @param suf (Str*)
 * @return (void)
 */
static void split_pattern(Str p, Str* pre, Str* body, Str* suf) {
    size_t a = 0, b;
    bool q   = false;
    for (; a < p.n; a++) {
        if (p.p[a] == '\'')
            q = !q;
        else if (!q && strchr("#0,.", p.p[a]))
            break;
    }
    for (b = a; b < p.n && strchr("#0,.", p.p[b]); b++) {
    }
    *pre  = str_sub(p, 0, a);
    *body = str_sub(p, a, b);
    *suf  = str_sub(p, b, p.n);
}

/**
 * Get the sizes of the first and the further digit groups for len integer digits; *g1 is 0 for
 * none.
 * @param f (const NumFmt*)
 * @param len (int)
 * @param g1 (int*)
 * @param g2 (int*)
 * @return (void)
 */
static void group_sizes(const NumFmt* f, int len, int* g1, int* g2) {
    *g1 = *g2 = 0;
    if (f->grouping == UG_NONE)
        return;
    Str pre, body, suf, p = pat(f, NP_DECIMAL);
    split_pattern(p, &pre, &body, &suf);
    size_t dot = body.n, last = body.n, prev = body.n;
    for (size_t i = 0; i < body.n; i++) {
        if (body.p[i] == '.') {
            dot = i;
            break;
        }
        if (body.p[i] == ',') {
            prev = last;
            last = i;
        }
    }
    if (last < dot) {
        *g1 = (int)(dot - last - 1);
        *g2 = prev < last ? (int)(last - prev - 1) : *g1;
    }
    int min = 1;
    if (f->grouping != UG_ALWAYS) {
        Str s = idata(f->b.tab, "mg");
        min   = s.n ? s.p[0] - '0' : 1;
    }
    if (f->grouping == UG_MIN2)
        min = MAX(min, 2);
    if (*g1 && len < *g1 + min)
        *g1 = 0;
}

/**
 * Append the decimal separator and the fraction digits, at least min_frac of them.
 * @param f (const NumFmt*)
 * @param d (const Dec*)
 * @param min_frac (int)
 * @param sep (Str)
 * @param o (Parts*)
 * @return (void)
 */
static void put_fraction(const NumFmt* f, const Dec* d, int min_frac, Str sep, Parts* o) {
    int n = MAX(d->n ? MAX(d->n - d->exp, 0) : 0, min_frac);
    if (!n)
        return;
    Buf t = {0}, m = {0};
    for (int i = 0; i < n; i++) {
        int k = d->exp + i;
        buf_putc(&t, (char)('0' + (d->n && k >= 0 && k < d->n ? d->d[k] : 0)));
    }
    nf_put_digits(&m, f->zero, buf_str(&t));
    parts_add(o, "decimal", sep);
    parts_add(o, "fraction", buf_str(&m));
    buf_free(&t);
    buf_free(&m);
}

/**
 * Append the digits of a rounded number with grouping and decimal separators.
 * @param f (const NumFmt*)
 * @param d (const Dec*)
 * @param min_frac (int)
 * @param o (Parts*)
 * @return (void)
 */
static void put_number(const NumFmt* f, const Dec* d, int min_frac, Parts* o) {
    if (d->kind) {
        parts_add(o, d->kind == DEC_INF ? "infinity" : "nan",
                  sym(f, d->kind == DEC_INF ? SY_INF : SY_NAN));
        return;
    }
    Buf t = {0}, m = {0};
    int ni = MAX(d->exp, 0), pad = MAX(f->dg.min_int - ni, 0);
    if (!ni && !pad)
        pad = 1;
    put_zeros(&t, pad);
    for (int i = 0; i < ni; i++)
        buf_putc(&t, (char)('0' + (i < d->n ? d->d[i] : 0)));
    int g1, g2, len = (int)t.n;
    group_sizes(f, len, &g1, &g2);
    bool cur = f->style == NS_CURRENCY && f->currency_display != 3;
    Str gs = own_way(f, 2), ds = own_way(f, 1);
    if (cur && !gs.n)
        gs = sym(f, SY_CUR_GROUP);
    if (cur && !ds.n)
        ds = sym(f, SY_CUR_DECIMAL);
    if (!gs.n)
        gs = sym(f, SY_GROUP);
    if (!ds.n)
        ds = sym(f, SY_DECIMAL);
    for (int i = 0; i < len;) {
        int left = len - i, take = !g1 || left <= g1  ? left
                                   : (left - g1) % g2 ? (left - g1) % g2
                                                      : g2;
        m.n = 0;
        nf_put_digits(&m, f->zero, str_n(t.p + i, (size_t)take));
        parts_add(o, "integer", buf_str(&m));
        i += take;
        if (i < len)
            parts_add(o, "group", gs);
    }
    put_fraction(f, d, min_frac, ds, o);
    buf_free(&t);
    buf_free(&m);
}

/**
 * Pattern for numbers of 10^e in compact notation, "" when they stay as they are.
 * @param f (const NumFmt*)
 * @param currency (bool)
 * @param alpha (bool)
 * @param e (int)
 * @param plural (int)
 * @return (Str)
 */
static Str compact_pattern(const NumFmt* f, bool currency, bool alpha, int e, int plural) {
    const char* key = currency ? (alpha ? "ka" : "kc") : f->compact_long ? "kl" : "ks";
    e               = MIN(e, 20);
    for (; e >= 3; e--) {
        Str v = idata(f->b.tab, "%s/" STR_FMT "/%d", key, STR_ARG(f->nu), e);
        if (!v.n)
            v = idata(f->b.tab, "%s/latn/%d", key, e);
        if (v.n) {
            Str p = ifield(v, plural);
            return p.n ? p : ifield(v, 5);
        }
    }
    return S("");
}

/**
 * Number of decimal places that the compact word for 10^e stands for.
 * @param f (const NumFmt*)
 * @param currency (bool)
 * @param e (int)
 * @return (int)
 */
static int compact_shift(const NumFmt* f, bool currency, int e) {
    Str p         = compact_pattern(f, currency, false, e, 5);
    int z         = 0;
    bool q        = false;
    size_t digits = 0;
    for (size_t i = 0; i < p.n; i++) {
        if (p.p[i] == '\'')
            q = !q;
        else if (!q && p.p[i] == '0') {
            z++;
            digits++;
        }
    }
    if (!z || digits == p.n)
        return 0;
    if (e > 20)
        e = 20;
    while (e > 14 && !idata(f->b.tab, "%s/latn/%d",
                            currency          ? "kc"
                            : f->compact_long ? "kl"
                                              : "ks",
                            e)
                          .n)
        e--;
    return e - z + 1;
}

/**
 * Add the text around a number with a unit; true when the word contains the number itself.
 * @param f (const NumFmt*)
 * @param plural (int)
 * @param pre (Parts*)
 * @param suf (Parts*)
 * @return (bool)
 */
static bool unit_affixes(const NumFmt* f, int plural, Parts* pre, Parts* suf) {
    static const char W[] = "snl";
    char w                = W[f->unit_width];
    ptrdiff_t per         = str_find(f->unit, S("-per-"));
    Str v                 = idata(f->b.tab, "un/%c/" STR_FMT, w, STR_ARG(f->unit)), p;
    Arena a               = {0};
    if (v.n || per < 0) {
        p = ifield(v, plural);
        if (!p.n)
            p = ifield(v, 5);
    } else {
        Str n = str_sub(f->unit, 0, (size_t)per), d = str_sub(f->unit, (size_t)per + 5, f->unit.n);
        Str nv = idata(f->b.tab, "un/%c/" STR_FMT, w, STR_ARG(n)),
            dv = idata(f->b.tab, "un/%c/" STR_FMT, w, STR_ARG(d)), np = ifield(nv, plural),
            pp = ifield(dv, 6);
        if (!np.n)
            np = ifield(nv, 5);
        Str tail = S("");
        if (!pp.n) {
            pp      = idata(f->b.tab, "up/%c", w);
            Str one = ifield(dv, 1);
            if (!one.n)
                one = ifield(dv, 5);
            ptrdiff_t z = str_find(one, S("{0}"));
            if (z >= 0)
                one = arena_printf(&a, STR_FMT STR_FMT, STR_ARG(str_sub(one, 0, (size_t)z)),
                                   STR_ARG(str_sub(one, (size_t)z + 3, one.n)));
            while (one.n && one.p[0] == ' ')
                one = str_sub(one, 1, one.n);
            while (one.n >= 2 && !memcmp(one.p, "\xc2\xa0", 2))
                one = str_sub(one, 2, one.n);
            tail = one;
        }
        ptrdiff_t i0 = str_find(pp, S("{0}")), i1 = str_find(pp, S("{1}"));
        if (i0 < 0)
            i0 = 0;
        Str rest = str_sub(pp, (size_t)i0 + 3, pp.n);
        if (i1 > i0)
            rest = arena_printf(&a, STR_FMT STR_FMT STR_FMT,
                                STR_ARG(str_sub(pp, (size_t)i0 + 3, (size_t)i1)), STR_ARG(tail),
                                STR_ARG(str_sub(pp, (size_t)i1 + 3, pp.n)));
        p = arena_printf(&a, STR_FMT STR_FMT STR_FMT, STR_ARG(str_sub(pp, 0, (size_t)i0)),
                         STR_ARG(np), STR_ARG(rest));
    }
    ptrdiff_t z = str_find(p, S("{0}"));
    if (z < 0)
        parts_add(suf, "unit", p);
    else {
        put_words(pre, "unit", str_sub(p, 0, (size_t)z));
        put_words(suf, "unit", str_sub(p, (size_t)z + 3, p.n));
    }
    bool alone = z < 0 && p.n;
    arena_free(&a);
    return alone;
}

/**
 * Add the unit or currency name around a number; true when the number is left out.
 * @param f (const NumFmt*)
 * @param plural (int)
 * @param pre (Parts*)
 * @param suf (Parts*)
 * @return (bool)
 */
static bool name_affixes(const NumFmt* f, int plural, Parts* pre, Parts* suf) {
    if (f->style == NS_UNIT)
        return unit_affixes(f, plural, pre, suf);
    Str c = idata(f->b.tab, "cu/%s", f->currency), n = ifield(c, 3 + plural),
        p = idata(f->b.tab, "nu/" STR_FMT, STR_ARG(f->nu));
    if (!n.n)
        n = ifield(c, 8);
    if (!n.n)
        n = ifield(c, 2);
    if (!n.n)
        n = str_c(f->currency);
    if (!p.n)
        p = idata(f->b.tab, "nu/latn");
    Str q = ifield(p, plural);
    if (!q.n)
        q = ifield(p, 5);
    if (!q.n)
        q = S("{0} {1}");
    ptrdiff_t i0 = str_find(q, S("{0}")), i1 = str_find(q, S("{1}"));
    if (i0 < 0 || i1 < 0)
        return false;
    Parts* o    = i1 < i0 ? pre : suf;
    size_t from = i1 < i0 ? 0 : (size_t)i0 + 3, to = i1 < i0 ? (size_t)i0 : q.n;
    parts_add(o, "literal", str_sub(q, from, (size_t)i1));
    parts_add(o, "currency", n);
    parts_add(o, "literal", str_sub(q, (size_t)i1 + 3, to));
    return false;
}

/**
 * Divide a number by the power of ten that its notation asks for and round it.
 * The rounded value picks the power, so that 999999 becomes 1M.
 * @param f (const NumFmt*)
 * @param d (Dec*)
 * @param cur_sym (bool)
 * @param min_frac (int*)
 * @param a (Arena*)
 * @return (int)
 */
static int scale_and_round(const NumFmt* f, Dec* d, bool cur_sym, int* min_frac, Arena* a) {
    if (f->notation == NN_STANDARD || d->kind) {
        nf_round(&f->dg, d, a, min_frac);
        return 0;
    }
    int step = f->notation == NN_ENGINEERING ? 3 : 1, e = d->n ? d->exp - 1 : 0, power = 0;
    Dec r;
    for (int k = 0; k < 2; k++) {
        if (f->notation == NN_COMPACT)
            power = compact_shift(f, cur_sym, e);
        else
            power = e >= 0 ? e / step * step : -((-e + step - 1) / step) * step;
        r = *d;
        if (r.n)
            r.exp -= power;
        nf_round(&f->dg, &r, a, min_frac);
        int e2 = r.n ? r.exp - 1 + power : 0;
        if (e2 <= e)
            break;
        e = e2;
    }
    *d = r;
    return power;
}

/**
 * Sign to show for a rounded number: -1 minus, 1 plus, 0 none.
 * @param f (const NumFmt*)
 * @param d (const Dec*)
 * @return (int)
 */
static int shown_sign(const NumFmt* f, const Dec* d) {
    bool zero = !d->kind && !d->n;
    switch (f->sign) {
    case SD_AUTO:
        return d->neg ? -1 : 0;
    case SD_ALWAYS:
        return d->neg ? -1 : 1;
    case SD_EXCEPT_ZERO:
        return zero || d->kind == DEC_NAN ? 0 : d->neg ? -1 : 1;
    case SD_NEGATIVE:
        return d->neg && !zero ? -1 : 0;
    default:
        return 0;
    }
}

/**
 * Symbol or code of the currency as currencyDisplay asks for it.
 * @param f (const NumFmt*)
 * @return (Str)
 */
static Str currency_text(const NumFmt* f) {
    Str c = idata(f->b.tab, "cu/%s", f->currency), s = S("");
    if (f->currency_display == 1)
        s = ifield(c, 1);
    if (!s.n && f->currency_display != 2)
        s = ifield(c, 0);
    return s.n ? s : str_c(f->currency);
}

/**
 * Add what a pattern puts around the digits, with sign, currency and compact word.
 * @param f (const NumFmt*)
 * @param p (Str)
 * @param x (const Affix*)
 * @param l (Layers*)
 * @return (void)
 */
static void put_affixes(const NumFmt* f, Str p, const Affix* x, Layers* l) {
    Str pre, body, suf, neg = S("");
    if (x->words && f->style == NS_PERCENT) {
        split_pattern(p, &pre, &body, &suf);
        put_affix(&l->mp, pre, x, true);
        put_affix(&l->ms, suf, x, false);
        put_symbol(&l->ms, "percentSign", sym(f, SY_PERCENT));
        return;
    }
    ptrdiff_t semi = str_find_ch(p, ';');
    if (semi >= 0) {
        neg = str_sub(p, (size_t)semi + 1, p.n);
        p   = str_sub(p, 0, (size_t)semi);
    }
    bool use_neg = neg.n && (x->sign < 0 || (x->sign > 0 && str_find_ch(neg, '-') >= 0));
    split_pattern(use_neg ? neg : p, &pre, &body, &suf);
    if (!use_neg)
        put_sign(&l->mp, x);
    put_affix(&l->mp, pre, x, true);
    put_affix(&l->ms, suf, x, false);
}

/**
 * Append the exponent of scientific and engineering notation.
 * @param f (const NumFmt*)
 * @param e (int)
 * @param o (Parts*)
 * @return (void)
 */
static void put_exponent(const NumFmt* f, int e, Parts* o) {
    parts_add(o, "exponentSeparator", sym(f, SY_EXP));
    if (e < 0)
        put_symbol(o, "exponentMinusSign", sym(f, SY_MINUS));
    char t[16];
    snprintf(t, sizeof t, "%d", abs(e));
    Buf b = {0};
    nf_put_digits(&b, f->zero, str_c(t));
    parts_add(o, "exponentInteger", buf_str(&b));
    buf_free(&b);
}

/**
 * Round and format a number into layers, from the unit name around it down to the digits.
 * @param f (const NumFmt*)
 * @param in (const Dec*)
 * @param approx (bool)
 * @param a (Arena*)
 * @param l (Layers*)
 * @return (void)
 */
static void nf_layers(const NumFmt* f, const Dec* in, bool approx, Arena* a, Layers* l) {
    Dec d        = *in;
    int min_frac = 0;
    bool cur_sym = f->style == NS_CURRENCY && f->currency_display != 3;
    if (f->style == NS_PERCENT && d.n)
        d.exp += 2;
    int power = scale_and_round(f, &d, cur_sym, &min_frac, a);
    int shift = f->notation == NN_COMPACT ? power : 0;
    int vis   = d.kind ? 0 : MAX(MAX(d.n - d.exp, 0) * (d.n > 0), min_frac);
    Dec full  = d;
    if (full.n)
        full.exp += power;
    l->plural = plural_select(f->b.tab, false, &full, MAX(vis - shift, 0), shift);
    Affix x   = {.f      = f,
                 .sign   = shown_sign(f, &d),
                 .approx = approx,
                 .cur    = cur_sym ? currency_text(f) : S(""),
                 .words  = shift ? "compact" : NULL};
    Str p;
    if (shift)
        p = compact_pattern(f, cur_sym, false, (d.n ? d.exp - 1 : 0) + shift, l->plural);
    else if (cur_sym && own_way(f, 0).n)
        p = own_way(f, 0);
    else if (cur_sym)
        p = pat(f, f->accounting && f->notation != NN_COMPACT ? NP_ACCOUNTING : NP_CURRENCY);
    else
        p = pat(f, f->style == NS_PERCENT ? NP_PERCENT : NP_DECIMAL);
    put_affixes(f, p, &x, l);
    put_number(f, &d, min_frac, &l->num);
    if ((f->notation == NN_SCIENTIFIC || f->notation == NN_ENGINEERING) && !d.kind)
        put_exponent(f, power, &l->num);
}

/**
 * Append all layers in order.
 * @param o (Parts*)
 * @param l (const Layers*)
 * @return (void)
 */
static void join(Parts* o, const Layers* l) {
    parts_append(o, &l->op);
    parts_append(o, &l->mp);
    parts_append(o, &l->num);
    parts_append(o, &l->ms);
    parts_append(o, &l->os);
}

/**
 * Whether the format puts a unit or currency name around the number.
 * @param f (const NumFmt*)
 * @return (bool)
 */
static bool has_names(const NumFmt* f) {
    return f->style == NS_UNIT || (f->style == NS_CURRENCY && f->currency_display == 3);
}

/**
 * Format a number, with the approximately sign on request.
 * @param f (const NumFmt*)
 * @param d (const Dec*)
 * @param approx (bool)
 * @param out (Parts*)
 * @return (void)
 */
static void nf_format_x(const NumFmt* f, const Dec* d, bool approx, Parts* out) {
    Arena a  = {0};
    Layers l = {0};
    nf_layers(f, d, approx, &a, &l);
    if (has_names(f) && name_affixes(f, l.plural, &l.op, &l.os))
        parts_append(out, &l.os);
    else
        join(out, &l);
    layers_free(&l);
    arena_free(&a);
}

/**
 * Append a formatted number, split into parts.
 * @param f (const NumFmt*)
 * @param d (const Dec*)
 * @param out (Parts*)
 * @return (void)
 */
void nf_format(const NumFmt* f, const Dec* d, Parts* out) { nf_format_x(f, d, false, out); }

/**
 * Count the code points of the text.
 * @param p (const Parts*)
 * @return (size_t)
 */
static size_t cp_count(const Parts* p) {
    size_t n = 0;
    for (size_t i = 0; i < p->b.n; i++)
        n += ((u8)p->b.p[i] & 0xc0) != 0x80;
    return n;
}

/**
 * Implement PartitionNumberRangePattern; equal ends give one approximate number.
 * @param f (const NumFmt*)
 * @param x (const Dec*)
 * @param y (const Dec*)
 * @param out (Parts*)
 * @return (void)
 */
static void nf_format_range(const NumFmt* f, const Dec* x, const Dec* y, Parts* out) {
    Arena a  = {0};
    Layers l = {0}, r = {0};
    nf_layers(f, x, false, &a, &l);
    nf_layers(f, y, false, &a, &r);
    Parts px = {0}, py = {0};
    join(&px, &l);
    join(&py, &r);
    if (str_eq(buf_str(&px.b), buf_str(&py.b)))
        nf_format_x(f, x, true, out);
    else {
        size_t n = cp_count(&l.mp) + cp_count(&l.ms), n2 = cp_count(&r.mp) + cp_count(&r.ms);
        bool same = n > 1 && str_eq(buf_str(&l.mp.b), buf_str(&r.mp.b)) &&
                    str_eq(buf_str(&l.ms.b), buf_str(&r.ms.b));
        if (has_names(f))
            name_affixes(f, plural_range(f->b.tab, l.plural, r.plural), &l.op, &l.os);
        parts_append(out, &l.op);
        if (same)
            parts_append(out, &l.mp);
        out->src = 1;
        if (!same)
            parts_append(out, &l.mp);
        parts_append(out, &l.num);
        if (!same)
            parts_append(out, &l.ms);
        out->src    = 0;
        Str p       = sym(f, SY_RANGE);
        ptrdiff_t i = str_find(p, S("{1}"));
        Str mid     = i > 3 ? str_sub(p, 3, (size_t)i) : S("–");
        bool pad =
            !same && (n || n2 || f->notation == NN_SCIENTIFIC || f->notation == NN_ENGINEERING);
        if (pad && !lib_ws(edge_cp(mid, false)))
            parts_add(out, "literal", S(" "));
        parts_add(out, "literal", mid);
        if (pad && !lib_ws(edge_cp(mid, true)))
            parts_add(out, "literal", S(" "));
        out->src = 2;
        if (!same)
            parts_append(out, &r.mp);
        parts_append(out, &r.num);
        if (!same)
            parts_append(out, &r.ms);
        out->src = 0;
        if (same)
            parts_append(out, &l.ms);
        parts_append(out, &l.os);
    }
    parts_free(&px);
    parts_free(&py);
    layers_free(&l);
    layers_free(&r);
    arena_free(&a);
}

static const char NFN[] = "Intl.NumberFormat";

/**
 * Whether u is a simple unit that ECMA-402 allows.
 * @param u (Str)
 * @return (bool)
 */
static bool sanctioned(Str u) {
    static const char list[] =
        " acre bit byte celsius centimeter day degree fahrenheit fluid-ounce foot gallon gigabit "
        "gigabyte gram hectare hour inch kilobit kilobyte kilogram kilometer liter megabit "
        "megabyte meter "
        "microsecond mile mile-scandinavian milliliter millimeter millisecond minute month "
        "nanosecond ounce percent petabyte pound second stone terabit terabyte week yard year ";
    char k[32];
    if (!u.n || u.n > 28 || memchr(u.p, ' ', u.n))
        return false;
    snprintf(k, sizeof k, " " STR_FMT " ", STR_ARG(u));
    return strstr(list, k) != NULL;
}

/**
 * Implement IsWellFormedUnitIdentifier: a sanctioned unit or two joined by "-per-".
 * @param u (Str)
 * @return (bool)
 */
static bool unit_ok(Str u) {
    ptrdiff_t i = str_find(u, S("-per-"));
    return sanctioned(u) || (i > 0 && sanctioned(str_sub(u, 0, (size_t)i)) &&
                             sanctioned(str_sub(u, (size_t)i + 5, u.n)));
}

/**
 * Whether s is a well-formed currency code, that is three letters.
 * @param s (Str)
 * @return (bool)
 */
static bool currency_ok(Str s) {
    return s.n == 3 && ch_alpha(s.p[0]) && ch_alpha(s.p[1]) && ch_alpha(s.p[2]);
}

#define ENUM(field, name, list, dflt)                                                              \
    if ((e = iopt_enum(cx, options, name, list, NFN)) == -2)                                       \
        return false;                                                                              \
    f->field = e < 0 ? (dflt) : e

/**
 * Implement SetNumberFormatUnitOptions; false with an error pending.
 * @param cx (JSContext*)
 * @param f (NumFmt*)
 * @param options (JSValue)
 * @return (bool)
 */
static bool unit_options(JSContext* cx, NumFmt* f, JSValue options) {
    Str cur, unit;
    int e;
    ENUM(style, "style", "decimal percent currency unit", 0);
    if (!iopt_str(cx, options, "currency", &f->b.a, &cur))
        return false;
    if (cur.p && !currency_ok(cur)) {
        jerr_range(cx, "Invalid currency code : " STR_FMT, STR_ARG(cur));
        return false;
    }
    if (f->style == NS_CURRENCY && !cur.p) {
        jerr_type(cx, "Currency code is required with currency style.");
        return false;
    }
    ENUM(currency_display, "currencyDisplay", "symbol narrowSymbol code name", 0);
    ENUM(accounting, "currencySign", "standard accounting", 0);
    if (!iopt_str(cx, options, "unit", &f->b.a, &unit))
        return false;
    if (unit.p && !unit_ok(unit)) {
        jerr_range(cx, "Invalid unit argument for Intl.NumberFormat() '" STR_FMT "'",
                   STR_ARG(unit));
        return false;
    }
    if (f->style == NS_UNIT && !unit.p) {
        jerr_type(cx, "Unit is required with unit style.");
        return false;
    }
    ENUM(unit_width, "unitDisplay", "short narrow long", 0);
    if (f->style == NS_UNIT)
        f->unit = unit;
    if (f->style == NS_CURRENCY)
        for (int i = 0; i < 3; i++)
            f->currency[i] = (char)(cur.p[i] & ~32);
    return true;
}

/**
 * Read useGrouping, which takes booleans and words; false with an error pending.
 * @param cx (JSContext*)
 * @param f (NumFmt*)
 * @param options (JSValue)
 * @return (bool)
 */
static bool grouping_option(JSContext* cx, NumFmt* f, JSValue options) {
    f->grouping = f->notation == NN_COMPACT ? UG_MIN2 : UG_AUTO;
    JSValue g   = js_is_undefined(options) ? JS_UNDEFINED : js_get(cx, options, S("useGrouping"));
    if (js_is_exception(g))
        return false;
    if (js_is_undefined(g))
        return true;
    if (g == JS_TRUE || !jv_truthy(g)) {
        f->grouping = g == JS_TRUE ? UG_ALWAYS : UG_NONE;
        return true;
    }
    Str s = js_to_str(cx, g, &f->b.a);
    if (!s.p)
        return false;
    if (str_eq(s, S("min2")))
        f->grouping = UG_MIN2;
    else if (str_eq(s, S("auto")))
        f->grouping = UG_AUTO;
    else if (str_eq(s, S("always")))
        f->grouping = UG_ALWAYS;
    else if (!str_eq(s, S("true")) && !str_eq(s, S("false"))) {
        jerr_range(cx, "Value " STR_FMT " out of range for %s options property useGrouping",
                   STR_ARG(s), NFN);
        return false;
    }
    return true;
}

/**
 * Read locale and options into a zeroed NumFmt; false with an error pending.
 * @param cx (JSContext*)
 * @param f (NumFmt*)
 * @param locales (JSValue)
 * @param options (JSValue)
 * @return (bool)
 */
bool nf_init(JSContext* cx, NumFmt* f, JSValue locales, JSValue options) {
    int e, min = 0, max = 3;
    if ((locales = intl_canon(cx, locales)) == JS_EXCEPTION)
        return false;
    if (!js_is_undefined(options) && (options = js_to_object(cx, options)) == JS_EXCEPTION)
        return false;
    RKey nu = {.k = "nu", .ok = nu_ok};
    if (!iopt_matcher(cx, options, NFN) ||
        !iopt_type(cx, options, "numberingSystem", "nu", NFN, &f->b.a, &nu.opt))
        return false;
    if (!intl_resolve(cx, locales, &f->b, &nu, 1))
        return false;
    f->nu   = nu.val.p ? nu.val : idata(f->b.tab, "ns");
    f->zero = nu_zero(f->nu);
    if (!unit_options(cx, f, options))
        return false;
    ENUM(notation, "notation", "standard scientific engineering compact", 0);
    if (f->style == NS_CURRENCY && f->notation == NN_STANDARD) {
        Str c = isup("cf/%s", f->currency);
        min = max = c.n ? c.p[0] - '0' : 2;
    } else if (f->style == NS_PERCENT || (f->style == NS_CURRENCY && f->notation == NN_COMPACT))
        max = 0;
    if (!nf_digit_options(cx, options, &f->dg, min, max, f->notation == NN_COMPACT, NFN))
        return false;
    ENUM(compact_long, "compactDisplay", "short long", 0);
    if (!grouping_option(cx, f, options))
        return false;
    ENUM(sign, "signDisplay", "auto never always exceptZero negative", 0);
    return true;
}

#undef ENUM

/**
 * Set up a zeroed NumFmt for plain decimal numbers in a locale's data table.
 * @param f (NumFmt*)
 * @param tab (int)
 * @param nu (Str)
 * @return (void)
 */
void nf_simple(NumFmt* f, int tab, Str nu) {
    f->b.tab    = tab;
    f->nu       = nu;
    f->zero     = nu_zero(nu);
    f->grouping = UG_AUTO;
    f->dg       = (Digits){.min_int = 1, .max_frac = 3, .increment = 1, .mode = RM_HALF_EXPAND};
}

/**
 * Create an Intl.NumberFormat; JS_EXCEPTION on failure.
 * @param cx (JSContext*)
 * @param proto (JSValue)
 * @param locales (JSValue)
 * @param options (JSValue)
 * @return (JSValue)
 */
static JSValue nf_new(JSContext* cx, JSValue proto, JSValue locales, JSValue options) {
    NumFmt* f = intl_alloc(sizeof *f);
    if (nf_init(cx, f, locales, options))
        return intl_wrap(cx, IK_NUMBER, proto, f);
    intl_free(f);
    return JS_EXCEPTION;
}

/**
 * Implement the Intl.NumberFormat constructor.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue nf_ctor(JSCall* c) {
    JSContext* cx = c->cx;
    JSValue p     = js_is_undefined(c->new_target)
                        ? cx->in[I_IntlNumberFormatPrototype]
                        : TRY(jo_create_from_ctor(cx, c->new_target, I_IntlNumberFormatPrototype));
    return intl_chain(c, I_IntlNumberFormat, nf_new(cx, p, ARG(0), ARG(1)));
}

/**
 * Format a value to a string or to an array of parts.
 * @param cx (JSContext*)
 * @param f (const NumFmt*)
 * @param v (JSValue)
 * @param parts (bool)
 * @return (JSValue)
 */
static JSValue nf_value(JSContext* cx, const NumFmt* f, JSValue v, bool parts) {
    Arena a = {0};
    Dec d;
    Parts p   = {0};
    JSValue r = JS_EXCEPTION;
    if (dec_from_value(cx, v, &d, &a)) {
        nf_format(f, &d, &p);
        r = parts ? parts_array(cx, &p, false) : parts_string(cx, &p);
    }
    arena_free(&a);
    return r;
}

/**
 * The function that the format getter returns, bound to its formatter.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue nf_bound(JSCall* c) {
    return nf_value(c->cx, intl_data(js_closure_get(c->callee, 0), IK_NUMBER), ARG(0), false);
}

/**
 * Implement the format getter of Intl.NumberFormat.prototype.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue nf_get_format(JSCall* c) {
    JSValue o;
    if (!intl_unwrap(c, IK_NUMBER, I_IntlNumberFormat, "get Intl.NumberFormat.prototype.format",
                     &o))
        return JS_EXCEPTION;
    return intl_bound(c->cx, o, nf_bound, 1);
}

/**
 * Implement Intl.NumberFormat.prototype.formatToParts.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue nf_to_parts(JSCall* c) {
    NumFmt* f = intl_this(c, IK_NUMBER, "Intl.NumberFormat.prototype.formatToParts");
    return f ? nf_value(c->cx, f, ARG(0), true) : JS_EXCEPTION;
}

/**
 * Implement Intl.NumberFormat.prototype.formatRange and formatRangeToParts.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue nf_range(JSCall* c) {
    JSContext* cx = c->cx;
    NumFmt* f     = intl_this(c, IK_NUMBER,
                          c->magic ? "Intl.NumberFormat.prototype.formatRangeToParts"
                                       : "Intl.NumberFormat.prototype.formatRange");
    if (!f)
        return JS_EXCEPTION;
    if (js_is_undefined(ARG(0)) || js_is_undefined(ARG(1)))
        return jerr_type(cx, "%s",
                         js_is_undefined(ARG(0)) ? "startRange is undefined"
                                                 : "endRange is undefined");
    Arena a = {0};
    Dec x, y;
    Parts p   = {0};
    JSValue r = JS_EXCEPTION;
    if (dec_from_value(cx, ARG(0), &x, &a) && dec_from_value(cx, ARG(1), &y, &a)) {
        if (x.kind == DEC_NAN || y.kind == DEC_NAN)
            jerr_range(cx, "Invalid argument: NaN");
        else {
            nf_format_range(f, &x, &y, &p);
            r = c->magic ? parts_array(cx, &p, true) : parts_string(cx, &p);
        }
    }
    arena_free(&a);
    return r;
}

/**
 * Implement Intl.NumberFormat.prototype.resolvedOptions.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue nf_resolved(JSCall* c) {
    JSContext* cx = c->cx;
    JSValue self;
    NumFmt* f = intl_unwrap(c, IK_NUMBER, I_IntlNumberFormat,
                            "Intl.NumberFormat.prototype.resolvedOptions", &self);
    if (!f)
        return JS_EXCEPTION;
    JSValue o = js_object(cx);
    iset_str(cx, o, "locale", f->b.locale);
    iset_str(cx, o, "numberingSystem", f->nu);
    iset_str(cx, o, "style", ienum("decimal percent currency unit", f->style));
    if (f->style == NS_CURRENCY) {
        iset(cx, o, "currency", CSTR(f->currency));
        iset_str(cx, o, "currencyDisplay",
                 ienum("symbol narrowSymbol code name", f->currency_display));
        iset_str(cx, o, "currencySign", ienum("standard accounting", f->accounting));
    }
    if (f->style == NS_UNIT) {
        iset_str(cx, o, "unit", f->unit);
        iset_str(cx, o, "unitDisplay", ienum("short narrow long", f->unit_width));
    }
    digit_props1(cx, o, &f->dg);
    if (f->grouping == UG_NONE)
        iset(cx, o, "useGrouping", JS_FALSE);
    else
        iset_str(cx, o, "useGrouping", ienum("always auto min2", f->grouping));
    iset_str(cx, o, "notation", ienum("standard scientific engineering compact", f->notation));
    if (f->notation == NN_COMPACT)
        iset_str(cx, o, "compactDisplay", ienum("short long", f->compact_long));
    iset_str(cx, o, "signDisplay", ienum("auto never always exceptZero negative", f->sign));
    nf_digit_props(cx, o, &f->dg);
    return o;
}

/**
 * Implement toLocaleString of Number and BigInt.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue nf_locale_string(JSCall* c) {
    JSContext* cx = c->cx;
    JSValue v =
        v_class(c->this_val, c->magic ? C_BIGINT : C_NUMBER) ? as_box(c->this_val)->v : c->this_val;
    if (c->magic ? !js_is_bigint(v) : !js_is_number(v))
        return jerr_type(
            cx, c->magic ? "BigInt.prototype.toLocaleString requires that 'this' be a BigInt"
                         : "Number.prototype.toLocaleString requires that 'this' be a Number");
    JSValue nf = intl_cached(cx, IK_NUMBER, ARG(0), ARG(1));
    if (js_is_undefined(nf)) {
        nf = TRY(nf_new(cx, cx->in[I_IntlNumberFormatPrototype], ARG(0), ARG(1)));
        intl_cache(cx, IK_NUMBER, ARG(0), ARG(1), nf);
    }
    return nf_value(cx, intl_data(nf, IK_NUMBER), v, false);
}

typedef struct Plural {
    IntlBase b;
    bool ordinal;
    NumFmt nf;
} Plural;

static const char PRN[] = "Intl.PluralRules";

/**
 * Implement the Intl.PluralRules constructor.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue pr_ctor(JSCall* c) {
    JSContext* cx   = c->cx;
    JSValue proto   = TRY(jo_create_from_ctor(cx, c->new_target, I_IntlPluralRulesPrototype)),
            locales = TRY(intl_canon(cx, ARG(0))), o = ARG(1);
    if (!js_is_undefined(o))
        o = TRY(js_to_object(cx, o));
    Plural* p = intl_alloc(sizeof *p);
    int t, n = -1, w = -1;
    if (!iopt_matcher(cx, o, PRN) ||
        (t = iopt_enum(cx, o, "type", "cardinal ordinal", PRN)) == -2 ||
        (n = iopt_enum(cx, o, "notation", "standard scientific engineering compact", PRN)) == -2 ||
        (n = MAX(n, 0), w = iopt_enum(cx, o, "compactDisplay", "short long", PRN)) == -2 ||
        !nf_digit_options(cx, o, &p->nf.dg, 0, 3, n == NN_COMPACT, PRN) ||
        !intl_resolve(cx, locales, &p->b, NULL, 0)) {
        intl_free(p);
        return JS_EXCEPTION;
    }
    p->ordinal = t == 1;
    Digits g   = p->nf.dg;
    nf_simple(&p->nf, p->b.tab, S("latn"));
    p->nf.dg           = g;
    p->nf.notation     = n;
    p->nf.compact_long = MAX(w, 0);
    return intl_wrap(cx, IK_PLURAL, proto, p);
}

/**
 * Plural category of a number after rounding it by the options.
 * @param p (const Plural*)
 * @param d (const Dec*)
 * @param a (Arena*)
 * @return (int)
 */
static int pr_value(const Plural* p, const Dec* d, Arena* a) {
    if (d->kind)
        return 5;
    if (!p->ordinal) {
        Layers l = {0};
        nf_layers(&p->nf, d, false, a, &l);
        layers_free(&l);
        return l.plural;
    }
    Dec r = *d;
    int mf;
    nf_round(&p->nf.dg, &r, a, &mf);
    return plural_select(p->b.tab, true, &r, MAX(r.n ? MAX(r.n - r.exp, 0) : 0, mf), 0);
}

/**
 * Implement Intl.PluralRules.prototype.select and selectRange.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue pr_select(JSCall* c) {
    JSContext* cx = c->cx;
    Plural* p     = intl_this(c, IK_PLURAL,
                          c->magic ? "Intl.PluralRules.prototype.selectRange"
                                       : "Intl.PluralRules.prototype.select");
    if (!p)
        return JS_EXCEPTION;
    if (c->magic && (js_is_undefined(ARG(0)) || js_is_undefined(ARG(1))))
        return jerr_type(cx, "%s",
                         js_is_undefined(ARG(0)) ? "startRange is undefined"
                                                 : "endRange is undefined");
    Arena a = {0};
    Dec x, y;
    int r = -1;
    if (dec_from_value(cx, ARG(0), &x, &a) && (!c->magic || dec_from_value(cx, ARG(1), &y, &a))) {
        if (c->magic && (x.kind == DEC_NAN || y.kind == DEC_NAN))
            jerr_range(cx, "Invalid argument: NaN");
        else {
            r = pr_value(p, &x, &a);
            if (c->magic)
                r = plural_range(p->b.tab, r, pr_value(p, &y, &a));
        }
    }
    arena_free(&a);
    if (r < 0)
        return JS_EXCEPTION;
    return CSTR(plural_names[r]);
}

/**
 * Implement Intl.PluralRules.prototype.resolvedOptions.
 * @param c (JSCall*)
 * @return (JSValue)
 */
static JSValue pr_resolved(JSCall* c) {
    JSContext* cx = c->cx;
    Plural* p     = intl_this(c, IK_PLURAL, "Intl.PluralRules.prototype.resolvedOptions");
    if (!p)
        return JS_EXCEPTION;
    JSValue o = js_object(cx), cats = js_array(cx, NULL, 0);
    iset_str(cx, o, "locale", p->b.locale);
    iset(cx, o, "type", CSTR(p->ordinal ? "ordinal" : "cardinal"));
    iset_str(cx, o, "notation", ienum("standard scientific engineering compact", p->nf.notation));
    if (p->nf.notation == NN_COMPACT)
        iset_str(cx, o, "compactDisplay", ienum("short long", p->nf.compact_long));
    digit_props1(cx, o, &p->nf.dg);
    Str r = idata(p->b.tab, p->ordinal ? "po" : "pc");
    for (int i = 0; i < 5; i++)
        if (ifield(r, i).n)
            js_array_push(cx, cats, CSTR(plural_names[i]));
    js_array_push(cx, cats, CSTR("other"));
    iset(cx, o, "pluralCategories", cats);
    nf_digit_props(cx, o, &p->nf.dg);
    return o;
}

/**
 * Create Intl.NumberFormat, Intl.PluralRules and the numbers' toLocaleString.
 * @param cx (JSContext*)
 * @param intl (JSValue)
 * @return (void)
 */
void intl_number_init(JSContext* cx, JSValue intl) {
    static const JSPropDef np[] = {
        JS_STRC("@@toStringTag", "Intl.NumberFormat"),
        JS_METHOD("resolvedOptions", nf_resolved, 0, 0),
        JS_METHOD("formatToParts", nf_to_parts, 1, 0),
        JS_GETTER("format", nf_get_format, 0),
        JS_METHOD("formatRange", nf_range, 2, 0),
        JS_METHOD("formatRangeToParts", nf_range, 2, 1),
    };
    static const JSPropDef pp[] = {
        JS_STRC("@@toStringTag", "Intl.PluralRules"),
        JS_METHOD("resolvedOptions", pr_resolved, 0, 0),
        JS_METHOD("select", pr_select, 1, 0),
        JS_METHOD("selectRange", pr_select, 2, 1),
    };
    intl_service(cx, intl, "NumberFormat", nf_ctor, JB_CTOR, I_IntlNumberFormat,
                 I_IntlNumberFormatPrototype);
    JB_PROPS(cx, cx->in[I_IntlNumberFormatPrototype], np);
    intl_service(cx, intl, "PluralRules", pr_ctor, JB_CTOR_ONLY, I_NONE,
                 I_IntlPluralRulesPrototype);
    JB_PROPS(cx, cx->in[I_IntlPluralRulesPrototype], pp);
    jb_method(cx, cx->in[I_NumberPrototype], "toLocaleString", nf_locale_string, 0, 0);
    jb_method(cx, cx->in[I_BigIntPrototype], "toLocaleString", nf_locale_string, 0, 1);
}
