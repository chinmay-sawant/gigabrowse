#include "builtin_intl_date.h"

/**
 * The PF_* field a pattern letter stands for, or -1.
 * @param c (int)
 * @return (int)
 */
int pat_field(int c) {
    switch (c) {
    case 'G':
        return PF_ERA;
    case 'y':
    case 'Y':
    case 'u':
    case 'U':
    case 'r':
        return PF_YEAR;
    case 'M':
    case 'L':
        return PF_MONTH;
    case 'E':
    case 'c':
    case 'e':
        return PF_WEEKDAY;
    case 'd':
        return PF_DAY;
    case 'a':
    case 'b':
    case 'B':
        return PF_PERIOD;
    case 'h':
    case 'H':
    case 'k':
    case 'K':
        return PF_HOUR;
    case 'm':
        return PF_MINUTE;
    case 's':
        return PF_SECOND;
    case 'S':
        return PF_FRAC;
    case 'z':
    case 'Z':
    case 'O':
    case 'v':
    case 'V':
    case 'X':
    case 'x':
        return PF_ZONE;
    default:
        return -1;
    }
}

/**
 * Read the next run of a pattern: a field (letter and count) or literal text (*c = 0).
 * Literal pieces come without their quotes.
 * @param p (Str)
 * @param i (size_t*)
 * @param c (char*)
 * @param len (int*)
 * @param lit (Str*)
 * @param quoted (bool*)
 * @return (bool)
 */
bool pat_next(Str p, size_t* i, char* c, int* len, Str* lit, bool* quoted) {
    if (*i < p.n && p.p[*i] == '\'') {
        if (*i + 1 < p.n && p.p[*i + 1] == '\'') {
            *lit = str_sub(p, *i, *i + 1);
            *i += 2;
            *c = 0;
            return true;
        }
        *quoted = !*quoted;
        (*i)++;
        return pat_next(p, i, c, len, lit, quoted);
    }
    if (*i >= p.n)
        return false;
    size_t s = *i;
    if (!*quoted && ch_alpha(p.p[s])) {
        while (*i < p.n && p.p[*i] == p.p[s])
            (*i)++;
        *c   = p.p[s];
        *len = (int)(*i - s);
        return true;
    }
    while (*i < p.n && p.p[*i] != '\'' && (*quoted || !ch_alpha(p.p[*i])))
        (*i)++;
    *lit = str_sub(p, s, *i);
    *c   = 0;
    return true;
}

/**
 * Classify how a field is written, positive for digits and negative for text.
 * The difference of two values measures how far apart two ways are.
 * @param c (char)
 * @param n (int)
 * @return (int)
 */
static int field_type(char c, int n) {
    int text = n >= 5 ? -0x101 : n == 4 ? -0x104 : -0x103;
    switch (c) {
    case 'M':
        return n <= 2 ? 0x100 + n : text;
    case 'L':
        return n <= 2 ? 0x110 + n : text - 0x10;
    case 'c':
        return text - 0x20;
    case 'e':
        return n <= 2 ? 0x110 + n : text - 0x30;
    case 'b':
        return text - 0x10;
    case 'B':
        return text - 0x30;
    case 'G':
    case 'E':
    case 'a':
    case 'z':
    case 'U':
        return text;
    case 'O':
    case 'Z':
        return text - 0x10;
    case 'v':
        return text - 0x20;
    case 'V':
    case 'X':
    case 'x':
        return text - 0x40;
    case 'H':
        return 0x1a0 + n;
    case 'k':
        return 0x1b0 + n;
    case 'K':
    case 'r':
        return 0x110 + n;
    default:
        return 0x100 + n;
    }
}

/**
 * Collect the fields of a pattern or skeleton; a 12-hour clock implies a day period.
 * @param s (Skel*)
 * @param p (Str)
 * @return (void)
 */
void skel_parse(Skel* s, Str p) {
    memset(s, 0, sizeof *s);
    size_t i = 0;
    char c;
    int n = 0, f;
    Str lit;
    bool q = false;
    while (pat_next(p, &i, &c, &n, &lit, &q))
        if (c && (f = pat_field(c)) >= 0)
            skel_set(s, f, c, MIN(n, 9));
    if (s->ch[PF_HOUR] == 'h' || s->ch[PF_HOUR] == 'K') {
        if (!s->t[PF_PERIOD])
            skel_set(s, PF_PERIOD, 'a', 1);
    } else if (s->t[PF_HOUR])
        s->t[PF_PERIOD] = s->ch[PF_PERIOD] = 0;
}

/**
 * Set field f to the letter c repeated len times; c = 0 removes it.
 * @param s (Skel*)
 * @param f (int)
 * @param c (char)
 * @param len (int)
 * @return (void)
 */
void skel_set(Skel* s, int f, char c, int len) {
    s->ch[f]  = c;
    s->len[f] = (u8)len;
    s->t[f]   = (i16)(c ? field_type(c, len) : 0);
}

/**
 * Bit mask of the fields that are present, by PF_*.
 * @param s (const Skel*)
 * @return (u32)
 */
u32 skel_mask(const Skel* s) {
    u32 m = 0;
    for (int f = 0; f < PF_COUNT; f++)
        if (s->t[f])
            m |= 1u << f;
    return m;
}

static const char* const iso_af[][2] = {{"d", "d"},
                                        {"Ed", "d, E"},
                                        {"Md", "MM-dd"},
                                        {"MEd", "MM-dd, E"},
                                        {"MMMd", "MMM d"},
                                        {"MMMEd", "MMM d, E"},
                                        {"yM", "y-MM"},
                                        {"yMd", "y-MM-dd"},
                                        {"yMEd", "y-MM-dd, E"},
                                        {"yMMM", "y MMM"},
                                        {"yMMMd", "y MMM d"},
                                        {"yMMMEd", "y MMM d, E"},
                                        {"yMMMM", "y MMMM"},
                                        {"Gy", "G y"},
                                        {"GyMMM", "G y MMM"},
                                        {"GyMMMd", "G y MMM d"},
                                        {"GyMMMEd", "G y MMM d, E"},
                                        {"h", "h a"},
                                        {"hm", "hh:mm a"},
                                        {"hms", "hh:mm:ss a"},
                                        {"H", "HH"},
                                        {"Hm", "HH:mm"},
                                        {"Hms", "HH:mm:ss"},
                                        {"ms", "mm:ss"},
                                        {"Bh", "h B"},
                                        {"Bhm", "hh:mm B"},
                                        {"Bhms", "hh:mm:ss B"}};

/**
 * Locale data for a calendar, falling back to the generic and the Gregorian entries.
 * @param tab (int)
 * @param cal (Cal)
 * @param key (const char*)
 * @return (Str)
 */
Str cal_data(int tab, Cal cal, const char* key) {
    static const char* const id[CAL_COUNT] = {
        "",          "",         "japanese:", "buddhist:", "roc:",    "coptic:",
        "ethiopic:", "ethioaa:", "indian:",   "persian:",  "hebrew:", "islamic:",
        "islamic:",  "islamic:", "chinese:",  "dangi:"};
    if (cal > CAL_GREGORY) {
        Str v = idata(tab, "%s%s", id[cal], key);
        if (!v.n && cal == CAL_DANGI)
            v = idata(tab, "chinese:%s", key);
        if (!v.n)
            v = idata(tab, "generic:%s", key);
        if (v.n)
            return v;
    }
    return idata(tab, "%s", key);
}

/**
 * Pattern of a dateStyle or timeStyle (0 full to 3 short).
 * @param tab (int)
 * @param cal (Cal)
 * @param time (bool)
 * @param style (int)
 * @param hour (int)
 * @return (Str)
 */
Str cal_style(int tab, Cal cal, bool time, int style, int hour) {
    if (cal == CAL_ISO) {
        static const char *const d[]        = {"y MMMM d, EEEE", "y MMMM d", "y MMM d", "y-MM-dd"},
                                 *const t[] = {"hh:mm:ss a zzzz", "hh:mm:ss a z", "hh:mm:ss a",
                                               "hh:mm a"},
                                 *const t24[] = {"HH:mm:ss zzzz", "HH:mm:ss z", "HH:mm:ss",
                                                 "HH:mm"};
        return str_c(!time ? d[style] : hour == 'h' || hour == 'K' ? t[style] : t24[style]);
    }
    return ifield(cal_data(tab, cal, time ? "tf" : "df"), style);
}

#define SINGLES 13
static const char* const singles[SINGLES] = {"G", "y", "M", "E", "d", "a", "h",
                                             "H", "m", "s", "S", "v", "B"};

typedef struct Found {
    u32 missing;
    bool extra, has_spec;
    Skel spec;
    Str pat;
} Found;

/**
 * Distance of the fields in mask between two skeletons; reports missing and extra ones.
 * @param want (const Skel*)
 * @param mask (u32)
 * @param have (const Skel*)
 * @param missing (u32*)
 * @param extra (bool*)
 * @return (int)
 */
static int distance(const Skel* want, u32 mask, const Skel* have, u32* missing, bool* extra) {
    int d    = 0;
    *missing = 0;
    *extra   = false;
    for (int f = 0; f < PF_COUNT; f++) {
        int a = mask >> f & 1 ? want->t[f] : 0, b = have->t[f];
        if (a == b)
            continue;
        if (!a) {
            d += 0x10000;
            *extra = true;
        } else if (!b) {
            d += 0x1000;
            *missing |= 1u << f;
        } else
            d += abs(a - b);
    }
    return d;
}

/**
 * Find the pattern closest to the fields in mask among styles, available formats and singles.
 * @param x (const PatCtx*)
 * @param want (const Skel*)
 * @param mask (u32)
 * @return (Found)
 */
static Found best(const PatCtx* x, const Skel* want, u32 mask) {
    Found r = {0};
    int low = INT32_MAX;
    Skel style[8];
    Str list = cal_data(x->tab, x->cal, "af");
    int n    = x->cal == CAL_ISO ? (int)ARRAY_LEN(iso_af) : ifields(list);
    for (int i = 0; i < n + 8 + SINGLES; i++) {
        int k   = i - 8;
        Str key = i < 8   ? cal_style(x->tab, x->cal, i >= 4, i & 3, 'h')
                  : k < n ? (x->cal == CAL_ISO ? str_c(iso_af[k][0]) : ifield(list, k))
                          : str_c(singles[k - n]);
        if (key.n && key.p[0] == 2)
            key = str_sub(key, 2, key.n);
        Skel have;
        skel_parse(&have, key);
        if (i < 8) {
            style[i] = have;
            bool dup = false;
            for (int j = i & 4; j < i && !dup; j++) {
                dup = style[j].ch[PF_HOUR] == have.ch[PF_HOUR];
                for (int f = 0; f < PF_COUNT; f++) {
                    int a = style[j].t[f], b = have.t[f];
                    dup &= a > 0 ? b > 0 : a == b;
                }
            }
            if (dup)
                continue;
        }
        u32 missing;
        bool extra;
        int d = distance(want, mask, &have, &missing, &extra);
        bool same =
            d == low && k >= 0 && k < n && !r.has_spec && !memcmp(have.t, r.spec.t, sizeof have.t);
        if (d > low || (d == low && !same &&
                        __builtin_ctz(skel_mask(&have) | 1u << 31) >=
                            __builtin_ctz(skel_mask(&r.spec) | 1u << 31)))
            continue;
        low        = d;
        r.missing  = missing;
        r.extra    = extra;
        r.has_spec = k >= 0 && k < n;
        r.spec     = have;
        if (!r.has_spec)
            r.pat = key;
        else if (x->cal == CAL_ISO)
            r.pat = str_c(iso_af[k][1]);
        else {
            char af[40];
            snprintf(af, sizeof af, "af/%.*s", (int)MIN(key.n, 30), key.p);
            r.pat = cal_data(x->tab, x->cal, af);
        }
    }
    return r;
}

/**
 * Append literal text as it stands in a pattern, in quotes where it has letters.
 * @param b (Buf*)
 * @param s (Str)
 * @return (void)
 */
static void put_quoted(Buf* b, Str s) {
    bool q = false;
    for (size_t i = 0; i < s.n; i++)
        q |= ch_alpha(s.p[i]);
    if (q)
        buf_putc(b, '\'');
    for (size_t i = 0; i < s.n; i++) {
        if (s.p[i] == '\'')
            buf_putc(b, '\'');
        buf_putc(b, s.p[i]);
    }
    if (q)
        buf_putc(b, '\'');
}

/**
 * Widen the fields of a found pattern to the requested widths.
 * @param x (const PatCtx*)
 * @param f (const Found*)
 * @param want (const Skel*)
 * @param frac (bool)
 * @return (Str)
 */
static Str adjust(const PatCtx* x, const Found* f, const Skel* want, bool frac) {
    Buf b    = {0};
    size_t i = 0;
    char c;
    int n = 0;
    Str lit;
    bool q = false;
    while (pat_next(f->pat, &i, &c, &n, &lit, &q)) {
        if (!c) {
            put_quoted(&b, lit);
            continue;
        }
        int k = pat_field(c), len = n;
        if (frac && k == PF_SECOND) {
            for (int j = 0; j < n; j++)
                buf_putc(&b, c);
            put_quoted(&b, x->decimal);
            c   = 'S';
            len = want->len[PF_FRAC];
        } else if (k >= 0 && want->t[k]) {
            int req  = want->len[k];
            bool num = field_type(c, n) > 0;
            if (k != PF_MINUTE && k != PF_SECOND && (k != PF_HOUR || !x->keep_hour))
                len = f->has_spec && (f->spec.len[k] == req || num != (f->spec.t[k] > 0)) ? n : req;
            if (k != PF_HOUR && k != PF_MONTH && k != PF_WEEKDAY && k != PF_YEAR)
                c = want->ch[k];
        }
        for (int j = 0; j < len; j++)
            buf_putc(&b, c);
    }
    Str r = arena_str(x->a, buf_str(&b));
    buf_free(&b);
    return r;
}

/**
 * Fill {0}, {1} and {2} of a pattern template; {2} is inserted as literal text.
 * @param a (Arena*)
 * @param tpl (Str)
 * @param s0 (Str)
 * @param s1 (Str)
 * @param s2 (Str)
 * @return (Str)
 */
static Str fill(Arena* a, Str tpl, Str s0, Str s1, Str s2) {
    Buf b = {0};
    for (size_t i = 0; i < tpl.n; i++) {
        if (i + 2 < tpl.n && tpl.p[i] == '{' && tpl.p[i + 2] == '}' && tpl.p[i + 1] >= '0' &&
            tpl.p[i + 1] <= '2') {
            Str s = tpl.p[i + 1] == '0' ? s0 : tpl.p[i + 1] == '1' ? s1 : s2;
            if (tpl.p[i + 1] == '2')
                put_quoted(&b, s);
            else
                buf_puts(&b, s);
            i += 2;
        } else
            buf_putc(&b, tpl.p[i]);
    }
    Str r = arena_str(a, buf_str(&b));
    buf_free(&b);
    return r;
}

/**
 * Best pattern for the fields in mask, with whatever it lacks appended.
 * @param x (const PatCtx*)
 * @param want (const Skel*)
 * @param mask (u32)
 * @return (Str)
 */
static Str appending(const PatCtx* x, const Skel* want, u32 mask) {
    static const char* const names[PF_COUNT] = {"era",    "year",      "month", "weekday",
                                                "day",    "dayperiod", "hour",  "minute",
                                                "second", "second",    "zone"};
    static const i8 item[PF_COUNT]           = {0, 1, 2, 4, 3, -1, 5, 6, 7, -1, 8};
    if (!(skel_mask(want) & mask))
        return S("");
    Found f     = best(x, want, mask);
    Str r       = adjust(x, &f, want, false);
    u32 missing = f.missing, sf = 1u << PF_SECOND | 1u << PF_FRAC;
    while (missing) {
        if ((missing & sf) == 1u << PF_FRAC && (skel_mask(want) & mask & sf) == sf) {
            Found g = {.pat = r};
            r       = adjust(x, &g, &(Skel){.len[PF_FRAC] = want->len[PF_FRAC]}, true);
            missing &= ~(1u << PF_FRAC);
            continue;
        }
        Found g   = best(x, want, missing);
        u32 found = missing & ~g.missing;
        if (!found)
            break;
        int top = 31 - __builtin_clz(found);
        Str tpl = item[top] >= 0 ? ifield(cal_data(x->tab, x->cal, "ap"), item[top])
                                 : S("{0} \xE2\x94\x9C{2}: {1}\xE2\x94\xA4"),
            nm  = ifield(idata(x->tab, "fd/%s", names[top]), 0);
        r       = fill(x->a, tpl.n ? tpl : S("{0} {1}"), r, adjust(x, &g, want, false), nm);
        missing = g.missing;
    }
    return r;
}

/**
 * Join a date and a time pattern by the locale's template; `at` prefers "at" forms.
 * @param x (const PatCtx*)
 * @param date (Str)
 * @param time (Str)
 * @param style (int)
 * @param at (bool)
 * @return (Str)
 */
Str pat_join(const PatCtx* x, Str date, Str time, int style, bool at) {
    Str g = at ? cal_data(x->tab, x->cal, "dt/at") : S("");
    if (!g.n || !ifield(g, style).n)
        g = cal_data(x->tab, x->cal, "dt");
    return fill(x->a, ifield(g, style), time, date, S(""));
}

/**
 * Style of the joining template that suits the month of a skeleton.
 * @param s (const Skel*)
 * @return (int)
 */
static int join_style(const Skel* s) {
    return s->t[PF_MONTH] >= 0 || s->len[PF_MONTH] == 5 ? 3
           : s->len[PF_MONTH] == 4                      ? (s->t[PF_WEEKDAY] ? 0 : 1)
                                                        : 2;
}

/**
 * Find or build the locale's best pattern for a skeleton (UTS 35, Matching Skeletons).
 * @param x (const PatCtx*)
 * @param want (const Skel*)
 * @return (Str)
 */
Str pat_best(const PatCtx* x, const Skel* want) {
    Found f = best(x, want, ~0u);
    if (!f.missing && !f.extra)
        return adjust(x, &f, want, false);
    Str d = appending(x, want, PF_DATE_MASK), t = appending(x, want, ~PF_DATE_MASK);
    return !d.n ? t : !t.n ? d : pat_join(x, d, t, join_style(want), true);
}

/**
 * Copy a pattern with all its hour letters replaced by `hour`.
 * @param a (Arena*)
 * @param p (Str)
 * @param hour (int)
 * @return (Str)
 */
Str pat_set_hour(Arena* a, Str p, int hour) {
    Str r    = arena_str(a, p);
    char *w  = (char*)(uintptr_t)r.p, c;
    size_t i = 0;
    int n    = 0;
    Str lit;
    bool q = false;
    while (pat_next(r, &i, &c, &n, &lit, &q))
        if (c && pat_field(c) == PF_HOUR)
            memset(w + i - n, hour, (size_t)n);
    return r;
}

/**
 * Distance between two interval skeletons, -1 when they have different fields.
 * @param want (const Skel*)
 * @param have (const Skel*)
 * @return (int)
 */
static int iv_distance(const Skel* want, const Skel* have) {
    int d = 0;
    for (int f = 0; f < PF_COUNT; f++) {
        if (!want->t[f] != !have->t[f])
            return -1;
        if (f == PF_YEAR && (want->ch[f] == 'r' || want->ch[f] == 'U'))
            return -1;
        if (want->t[f] && f != PF_ZONE)
            d += (want->t[f] > 0) != (have->t[f] > 0)
                     ? 0x100
                     : abs(want->len[f] - have->len[f]) +
                           (want->ch[f] != have->ch[f] && f == PF_PERIOD ? 0x40 : 0);
    }
    return d;
}

/**
 * Reduce the hour letters K and k to h and H, which the data uses.
 * @param s (Skel)
 * @return (Skel)
 */
static Skel hour_plain(Skel s) {
    if (s.ch[PF_HOUR] == 'K')
        s.ch[PF_HOUR] = 'h';
    if (s.ch[PF_HOUR] == 'k')
        s.ch[PF_HOUR] = 'H';
    return s;
}

/**
 * Find the interval pattern for a skeleton whose ends differ in the field `diff`.
 * @param x (const PatCtx*)
 * @param want0 (const Skel*)
 * @param diff (char)
 * @return (Str)
 */
Str pat_interval(const PatCtx* x, const Skel* want0, char diff) {
    if (x->cal == CAL_ISO)
        return S("");
    Skel w = hour_plain(*want0), sk, bs = {0};
    Str list = cal_data(x->tab, x->cal, "ivk"), key = {0};
    int low = INT32_MAX;
    for (int i = 0, n = ifields(list); i < n && low; i++) {
        Str k = ifield(list, i);
        skel_parse(&sk, k);
        if (sk.t[PF_HOUR] && sk.ch[PF_HOUR] != w.ch[PF_HOUR])
            continue;
        int d = iv_distance(&w, &sk);
        if (d >= 0 && d < low) {
            low = d;
            key = k;
            bs  = sk;
        }
    }
    if (!key.n)
        return S("");
    char k[40];
    snprintf(k, sizeof k, "iv/%.*s", (int)MIN(key.n, 30), key.p);
    Str v = cal_data(x->tab, x->cal, k), p = {0};
    for (int i = 0, n = ifields(v); i < n; i++) {
        Str e = ifield(v, i);
        if (e.n && e.p[0] == diff)
            p = str_sub(e, 1, e.n);
    }
    if (!p.n)
        return p;
    Buf b    = {0};
    size_t i = 0;
    char c;
    int n = 0;
    Str lit;
    bool q = false;
    while (pat_next(p, &i, &c, &n, &lit, &q)) {
        if (!c) {
            put_quoted(&b, lit);
            continue;
        }
        int f = pat_field(c), len = n;
        if (f >= 0 && w.t[f]) {
            if (f == PF_ZONE) {
                c   = w.ch[f];
                len = w.len[f];
            } else if (n == bs.len[f] && w.len[f] > n)
                len = w.len[f];
            else if ((w.ch[f] == 'B') && c == 'a') {
                c   = 'B';
                len = w.len[f];
            }
        }
        for (int j = 0; j < len; j++)
            buf_putc(&b, c);
    }
    Str r = arena_str(x->a, buf_str(&b));
    buf_free(&b);
    return want0->t[PF_HOUR] ? pat_set_hour(x->a, r, want0->ch[PF_HOUR]) : r;
}
