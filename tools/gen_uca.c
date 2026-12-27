#include "genlib.h"
#include "unicode.h"

#define BASE "https://raw.githubusercontent.com/unicode-org/cldr/release-48/common/"
static const char* const locales[] = {
    "ar",    "bg", "ca", "cs", "da", "de", "de_AT", "el", "es", "et", "fa",      "fi",
    "fr_CA", "he", "hi", "hr", "hu", "ja", "ko",    "lt", "lv", "no", "pl",      "ro",
    "ru",    "sk", "sl", "sr", "sv", "th", "tr",    "uk", "vi", "zh", "zh_Hant", "root"};
static const char* const types[][2] = {{"phonebook", "phonebk"}, {"traditional", "trad"},
                                       {"pinyin", "pinyin"},     {"stroke", "stroke"},
                                       {"eor", "eor"},           {"standard", "standard"}};
static const char* dir;
static Arena mem;
#define fmt(...) arena_printf(&mem, __VA_ARGS__)

/**
 * Return the text of a CLDR file in DIR, fetched when missing and read once.
 * @param sub (const char*)
 * @param name (const char*)
 * @return (Str)
 */
static Str input(const char* sub, const char* name) {
    static Map seen;
    Buf* b = map_get(&seen, str_c(name));
    if (!b) {
        const char* path = fmt("%s/%s", dir, name).p;
        gen_fetch(fmt("%s%s%s", BASE, sub, name).p, path);
        b = xcalloc(1, sizeof *b);
        if (!file_read(path, b))
            panic("cannot read %s", path);
        map_set(&seen, str_c(name), b);
    }
    return buf_str(b);
}

/**
 * Return s in normalization form D, in the arena.
 * @param s (Str)
 * @return (Str)
 */
static Str nfd(Str s) {
    u16* u   = xmalloc((utf8_to_utf16_len(s) + 1) * sizeof(u16));
    size_t n = utf8_to_utf16(s, u);
    u16* d   = uc_normalize(u, n, UC_NFD, &n);
    Buf b    = {0};
    utf16_to_utf8(d, n, &b);
    free(u);
    free(d);
    Str r = arena_str(&mem, buf_str(&b));
    buf_free(&b);
    return r;
}

/**
 * Decode at most max code points into out; returns how many s has.
 * @param s (Str)
 * @param out (u32*)
 * @param max (int)
 * @return (int)
 */
static int code_points(Str s, u32* out, int max) {
    int n = 0;
    for (const char *p = s.p, *end = s.p + s.n; p < end; n++) {
        u32 c = utf8_next(&p, end);
        if (n < max)
            out[n] = c;
    }
    return n;
}

/**
 * Return code points as UTF-8 in the arena.
 * @param c (const u32*)
 * @param n (size_t)
 * @return (Str)
 */
static Str from_cps(const u32* c, size_t n) {
    Buf b = {0};
    for (size_t i = 0; i < n; i++)
        buf_put_cp(&b, c[i]);
    Str r = arena_str(&mem, buf_str(&b));
    buf_free(&b);
    return r;
}

typedef struct Weight {
    int whole;
    u32 n, *frac;
} Weight;

typedef const Weight* W;

typedef struct Weights {
    W* p;
    size_t n, cap;
} Weights;

/**
 * Return the shared weight for a number of the root collation, at most 0xffff.
 * @param v (int)
 * @return (W)
 */
static W whole(int v) {
    static Weight small[0x10000];
    if (v < 0 || v > 0xffff)
        panic("weight %x", (u32)v);
    small[v].whole = v;
    return &small[v];
}

/**
 * Compare two weights exactly.
 * @param a (W)
 * @param b (W)
 * @return (int)
 */
static int cmp_w(W a, W b) {
    if (a == b)
        return 0;
    if (a->whole != b->whole)
        return a->whole < b->whole ? -1 : 1;
    for (u32 i = 0; i < MAX(a->n, b->n); i++) {
        u32 x = i < a->n ? a->frac[i] : 0, y = i < b->n ? b->frac[i] : 0;
        if (x != y)
            return x < y ? -1 : 1;
    }
    return 0;
}

/**
 * Return a new weight exactly in the middle of two others.
 * @param a (W)
 * @param b (W)
 * @return (W)
 */
static W halfway(W a, W b) {
    u32 n     = MAX(a->n, b->n);
    Weight* r = arena_new(&mem, Weight);
    r->frac   = arena_array(&mem, u32, n + 1);
    u64 sum   = 0;
    for (u32 i = n; i-- > 0;) {
        sum        = (sum >> 32) + (i < a->n ? a->frac[i] : 0) + (i < b->n ? b->frac[i] : 0);
        r->frac[i] = (u32)sum;
    }
    int w     = a->whole + b->whole + (int)(sum >> 32);
    u32 carry = (u32)w & 1;
    r->whole  = w >> 1;
    for (u32 i = 0; i <= n; i++) {
        u32 x      = i < n ? r->frac[i] : 0;
        r->frac[i] = carry << 31 | x >> 1;
        carry      = x & 1;
    }
    r->n = n + 1;
    while (r->n && !r->frac[r->n - 1])
        r->n--;
    return r;
}

/**
 * Add a weight right before or after x and return it.
 * @param l (Weights*)
 * @param x (W)
 * @param before (bool)
 * @return (W)
 */
static W step(Weights* l, W x, bool before) {
    size_t k = 0;
    while (k < l->n && cmp_w(l->p[k], x) < (before ? 0 : 1))
        k++;
    W y = before ? halfway(k ? l->p[k - 1] : whole(0), x)
                 : halfway(x, k < l->n ? l->p[k] : &(Weight){x->whole + 1, x->n, x->frac});
    vec_insert(l, k, y);
    return y;
}

typedef struct Ce {
    W w[3];
} Ce;

typedef struct Ces {
    Ce* p;
    size_t n, cap;
} Ces;

/**
 * Tell whether a weight is zero, that is ignorable.
 * @param w (W)
 * @return (bool)
 */
static bool is_zero(W w) { return !w->whole && !w->n; }

typedef struct RootEnt {
    Str s;
    Ces ces;
} RootEnt;

static VEC(RootEnt) root;
static Map root_at;
static Weights root_w[3];
static int variable_top;

typedef struct Script {
    const char *tag, *name, *name2;
    int lo, hi;
} Script;

static Script scripts[] = {{"Arab", "ARABIC", 0, 0, 0},    {"Armn", "ARMENIAN", 0, 0, 0},
                           {"Beng", "BENGALI", 0, 0, 0},   {"Bopo", "BOPOMOFO", 0, 0, 0},
                           {"Cyrl", "CYRILLIC", 0, 0, 0},  {"Deva", "DEVANAGARI", 0, 0, 0},
                           {"Geor", "GEORGIAN", 0, 0, 0},  {"Grek", "GREEK", 0, 0, 0},
                           {"Gujr", "GUJARATI", 0, 0, 0},  {"Guru", "GURMUKHI", 0, 0, 0},
                           {"Hang", "HANGUL", 0, 0, 0},    {"Hani", 0, 0, 0xfaff, 0xfb85},
                           {"Hebr", "HEBREW", 0, 0, 0},    {"Kana", "HIRAGANA", "KATAKANA", 0, 0},
                           {"Knda", "KANNADA", 0, 0, 0},   {"Latn", "LATIN", 0, 0, 0},
                           {"Mlym", "MALAYALAM", 0, 0, 0}, {"Orya", "ORIYA", 0, 0, 0},
                           {"Sinh", "SINHALA", 0, 0, 0},   {"Taml", "TAMIL", 0, 0, 0},
                           {"Telu", "TELUGU", 0, 0, 0},    {"Thai", "THAI", 0, 0, 0}};

/**
 * Drop a literal from the start of s; false when it is not there or lit is NULL.
 * @param s (Str*)
 * @param lit (const char*)
 * @return (bool)
 */
static bool eat(Str* s, const char* lit) {
    Str l = str_c(lit);
    if (!lit || !str_starts(*s, l))
        return false;
    *s = str_n(s->p + l.n, s->n - l.n);
    return true;
}

/**
 * Tell whether this is the name of a letter of the script.
 * @param name (Str)
 * @param sc (const Script*)
 * @return (bool)
 */
static bool names_letter(Str name, const Script* sc) {
    static const char *const kinds[]        = {"SMALL ", "CAPITAL ", "VOWEL "},
                             *const nouns[] = {"LETTER",   "CHARACTER", "SYLLABLE",
                                               "CHOSEONG", "JUNGSEONG", "JONGSEONG"};
    if (!(eat(&name, sc->name) || eat(&name, sc->name2)) || !eat(&name, " "))
        return false;
    for (size_t i = 0; i < ARRAY_LEN(kinds); i++)
        if (eat(&name, kinds[i]))
            break;
    for (size_t i = 0; i < ARRAY_LEN(nouns); i++)
        if (str_starts(name, str_c(nouns[i])))
            return true;
    return false;
}

typedef struct Letter {
    size_t script;
    int primary;
} Letter;

typedef VEC(Letter) Letters;

/**
 * Read the collation elements in list, one [p.s.t] after another, into e; return their number.
 * @param list (Str)
 * @param e (RootEnt*)
 * @param used (bool (*)[0x10000])
 * @param tertiary (int*)
 * @return (int)
 */
static int read_elements(Str list, RootEnt* e, bool (*used)[0x10000], int* tertiary) {
    int n    = 0;
    Split fs = gen_split(list);
    for (Str f; gen_next(&fs, '[', &f);) {
        if (f.n < 2)
            continue;
        Str part[3];
        Split parts = gen_split(str_sub(f, 1, (size_t)str_find_ch(f, ']')));
        Ce ce;
        for (int i = 0; i < 3; i++) {
            if (!gen_next(&parts, '.', &part[i]))
                panic("collation element " STR_FMT, STR_ARG(f));
            ce.w[i] = whole((int)gen_hex(part[i]));
        }
        if (f.p[0] == '*')
            variable_top = MAX(variable_top, ce.w[0]->whole);
        n++;
        *tertiary = ce.w[2]->whole;
        if (is_zero(ce.w[0]) && is_zero(ce.w[1]) && is_zero(ce.w[2]))
            continue;
        vec_push(&e->ces, ce);
        for (int i = 0; i < 3; i++)
            used[i][ce.w[i]->whole] = true;
    }
    return n;
}

/**
 * Set the range of primary weights of each script from its letters; panics when two overlap.
 * @param letters (const Letters*)
 * @return (void)
 */
static void script_ranges(const Letters* letters) {
    int nine = root.p[(uintptr_t)map_get(&root_at, S("9")) - 1].ces.p[0].w[0]->whole;
    for (size_t i = 0; i < letters->n; i++) {
        Script* sc = &scripts[letters->p[i].script];
        int p      = letters->p[i].primary;
        if (p <= nine)
            continue;
        sc->lo = sc->lo ? MIN(sc->lo, p) : p;
        sc->hi = MAX(sc->hi, p);
    }
    for (size_t i = 0; i < ARRAY_LEN(scripts); i++)
        for (size_t k = 0; k < i; k++)
            if (!scripts[i].lo ||
                (scripts[i].hi >= scripts[k].lo && scripts[k].hi >= scripts[i].lo))
                panic("scripts overlap: %s %s", scripts[i].tag, scripts[k].tag);
}

/**
 * Read the root collation from lines "0041 0301 ; [.1FA2.0020.0008][*...] # NAME".
 * @return (void)
 */
static void read_root(void) {
    static bool used[3][0x10000];
    Letters letters = {0};
    Split lines     = gen_split(input("uca/", "allkeys_CLDR.txt"));
    for (Str line; gen_line(&lines, &line);) {
        ptrdiff_t semi = str_find_ch(line, ';'), hash = str_find_ch(line, '#');
        if (!line.n || ch_hex(line.p[0]) < 0 || semi < 0 || hash < semi)
            continue;
        u32 cps[8];
        int n        = ucd_seq(str_trim(str_sub(line, 0, (size_t)semi)), cps, ARRAY_LEN(cps)),
            tertiary = 0;
        RootEnt e    = {.s = from_cps(cps, (size_t)n)};
        int nces = read_elements(str_trim(str_sub(line, (size_t)semi + 1, (size_t)hash)), &e, used,
                                 &tertiary);
        if (map_has(&root_at, e.s))
            panic("listed twice: " STR_FMT, STR_ARG(line));
        vec_push(&root, e);
        map_set(&root_at, e.s, (void*)(uintptr_t)root.n);
        if (n != 1 || nces != 1 || !e.ces.n || (tertiary != 2 && tertiary != 0xe))
            continue;
        Str name = str_trim(str_sub(line, (size_t)hash + 1, line.n));
        for (size_t i = 0; i < ARRAY_LEN(scripts); i++)
            if (scripts[i].name && names_letter(name, &scripts[i]))
                vec_push(&letters, (Letter){i, e.ces.p[0].w[0]->whole});
    }
    for (int i = 0; i < 3; i++)
        for (int v = 1; v < 0x10000; v++)
            if (used[i][v])
                vec_push(&root_w[i], whole(v));
    script_ranges(&letters);
}

typedef struct Cps {
    u32* p;
    size_t n, cap;
} Cps;

typedef struct Rules {
    const u32* p;
    size_t i, n;
} Rules;

/**
 * Tell whether c is white space in collation rules.
 * @param c (u32)
 * @return (bool)
 */
static bool is_space(u32 c) {
    return (c >= 9 && c <= 13) || (c >= 0x1c && c <= 0x20) || c == 0x85 || c == 0xa0 ||
           c == 0x1680 || (c >= 0x2000 && c <= 0x200a) || c == 0x2028 || c == 0x2029 ||
           c == 0x202f || c == 0x205f || c == 0x3000;
}

/**
 * Tell whether c is at the cursor.
 * @param r (const Rules*)
 * @param c (u32)
 * @return (bool)
 */
static bool more(const Rules* r, u32 c) { return r->i < r->n && r->p[r->i] == c; }

/**
 * Skip white space and comments.
 * @param r (Rules*)
 * @return (void)
 */
static void skip(Rules* r) {
    while (r->i < r->n && (is_space(r->p[r->i]) || r->p[r->i] == '#')) {
        if (r->p[r->i] == '#')
            while (r->i < r->n && r->p[r->i] != '\n')
                r->i++;
        else
            r->i++;
    }
}

/**
 * Read \uXXXX at the cursor, before end; false when there is none.
 * @param r (Rules*)
 * @param end (size_t)
 * @param c (u32*)
 * @return (bool)
 */
static bool escape(Rules* r, size_t end, u32* c) {
    if (r->i + 6 > end || r->p[r->i] != '\\' || r->p[r->i + 1] != 'u')
        return false;
    *c = 0;
    for (size_t k = r->i + 2; k < r->i + 6; k++) {
        int d = r->p[k] < 128 ? ch_hex((int)r->p[k]) : -1;
        if (d < 0)
            return false;
        *c = *c << 4 | (u32)d;
    }
    r->i += 6;
    return true;
}

/**
 * Read the characters up to the next operator, with quotes and escapes resolved.
 * @param r (Rules*)
 * @return (Cps)
 */
static Cps text(Rules* r) {
    Cps t = {0};
    for (u32 c;;) {
        skip(r);
        if (r->i >= r->n || (r->p[r->i] < 128 && strchr("&<=[/|", (int)r->p[r->i])))
            return t;
        if (r->p[r->i] == '\'') {
            size_t end = ++r->i;
            if (more(r, '\'')) {
                vec_push(&t, '\'');
                r->i++;
                continue;
            }
            while (end < r->n && r->p[end] != '\'')
                end++;
            if (end == r->n)
                panic("rules: a quote does not end");
            while (r->i < end)
                if (escape(r, end, &c))
                    vec_push(&t, c);
                else
                    vec_push(&t, r->p[r->i++]);
            r->i++;
        } else if (escape(r, r->n, &c))
            vec_push(&t, c);
        else {
            if (r->p[r->i] == '\\' && r->i + 1 < r->n)
                r->i++;
            vec_push(&t, r->p[r->i++]);
        }
    }
}

/**
 * Take what the brackets at the cursor hold.
 * @param r (Rules*)
 * @return (Str)
 */
static Str bracket(Rules* r) {
    size_t from = r->i + 1;
    for (int depth = 0; r->i < r->n; r->i++) {
        depth += more(r, '[') - more(r, ']');
        if (!depth)
            return from_cps(r->p + from, r->i++ - from);
    }
    panic("rules: a bracket does not end");
}

/**
 * Take the next word off s; false when only white space is left.
 * @param s (Str*)
 * @param w (Str*)
 * @return (bool)
 */
static bool word(Str* s, Str* w) {
    *s       = str_trim(*s);
    size_t n = 0;
    while (n < s->n && !ch_ws(s->p[n]))
        n++;
    *w = str_n(s->p, n);
    *s = str_n(s->p + n, s->n - n);
    return n > 0;
}

typedef struct Mapping {
    Str s;
    u32 cp[4];
    int n;
    Ces ces;
} Mapping;

typedef struct Own {
    W primary, secondary;
    Weights w;
} Own;

typedef struct Tailoring {
    VEC(Mapping) map;
    Map at;
    int order[12], norder, flags;
    Cps han;
    Weights p;
    VEC(Own) own;
} Tailoring;

enum { BACKWARDS = 1, SHIFTED = 2, UPPER_FIRST = 4 };

/**
 * Return the weights of a level below c's higher ones; the root's until the tailoring adds to them
 * (add).
 * @param t (Tailoring*)
 * @param c (const Ce*)
 * @param lv (int)
 * @param add (bool)
 * @return (Weights*)
 */
static Weights* level(Tailoring* t, const Ce* c, int lv, bool add) {
    if (!lv)
        return &t->p;
    for (size_t i = 0; i < t->own.n; i++) {
        Own* o = &t->own.p[i];
        if ((lv == 2) == (o->secondary != NULL) && !cmp_w(o->primary, c->w[0]) &&
            (lv == 1 || !cmp_w(o->secondary, c->w[1])))
            return &o->w;
    }
    if (!add)
        return &root_w[lv];
    Own o = {.primary = c->w[0], .secondary = lv == 2 ? c->w[1] : NULL};
    for (size_t i = 0; i < root_w[lv].n; i++)
        vec_push(&o.w, root_w[lv].p[i]);
    vec_push(&t->own, o);
    return &vec_last(&t->own).w;
}

/**
 * Append the collation elements of s, longest match first. False when a character has none.
 * @param t (const Tailoring*)
 * @param s (Str)
 * @param out (Ces*)
 * @return (bool)
 */
static bool lookup(const Tailoring* t, Str s, Ces* out) {
    while (s.n) {
        size_t end[7] = {0}, n = 0;
        for (const char* p = s.p; n < 6 && p < s.p + s.n;) {
            utf8_next(&p, s.p + s.n);
            end[++n] = (size_t)(p - s.p);
        }
        const Ces* v = NULL;
        for (; n; n--) {
            uintptr_t i = (uintptr_t)map_get(&t->at, str_n(s.p, end[n]));
            if (i) {
                v = &t->map.p[i - 1].ces;
                break;
            }
            if (n <= 3 && (i = (uintptr_t)map_get(&root_at, str_n(s.p, end[n])))) {
                v = &root.p[i - 1].ces;
                break;
            }
        }
        if (!v)
            return false;
        for (size_t i = 0; i < v->n; i++)
            vec_push(out, v->p[i]);
        s = str_sub(s, end[n], s.n);
    }
    return true;
}

static Str collation(const char* loc, Str type);
static void apply(Tailoring* t, Str rules);

/**
 * Apply a bracketed setting such as [reorder Grek] or an import; others are ignored.
 * @param t (Tailoring*)
 * @param opt (Str)
 * @return (void)
 */
static void option(Tailoring* t, Str opt) {
    Str w0, w1;
    if (!word(&opt, &w0))
        return;
    bool two = word(&opt, &w1);
    if (str_eq(w0, S("reorder")) && two && !str_eq(w1, S("others"))) {
        t->norder = 0;
        do
            for (size_t i = 0; i < ARRAY_LEN(scripts); i++)
                if (str_eq(w1, str_c(scripts[i].tag))) {
                    if (t->norder == ARRAY_LEN(t->order))
                        panic("too many scripts to reorder");
                    t->order[t->norder++] = (int)i;
                }
        while (word(&opt, &w1));
    } else if (str_eq(w0, S("backwards")))
        t->flags |= BACKWARDS;
    else if (str_eq(w0, S("caseFirst")) && str_eq(w1, S("upper")))
        t->flags |= UPPER_FIRST;
    else if (str_eq(w0, S("alternate")))
        t->flags |= SHIFTED;
    else if (str_eq(w0, S("import")) && str_eq(w1, S("zh-u-co-private-pinyin")))
        apply(t, collation("zh", S("private-pinyin")));
    else if (str_eq(w0, S("import")) && str_eq(w1, S("ja-u-co-private-kana")))
        apply(t, collation("ja", S("private-kana")));
}

typedef struct Place {
    Ces at;
    bool valid, hani;
    int before;
} Place;

/**
 * Apply one relation: s sorts after the place, first different at level k (1 to 3; more: equal),
 * and expands to its elements and those of exp.
 * @param t (Tailoring*)
 * @param pl (Place*)
 * @param k (int)
 * @param s (Str)
 * @param exp (Str)
 * @return (void)
 */
static void relate(Tailoring* t, Place* pl, int k, Str s, Str exp) {
    u32 cp[4];
    if (pl->hani) {
        if (k == 1 && code_points(s, cp, 4) == 1)
            vec_push(&t->han, cp[0]);
        return;
    }
    if (!pl->valid || !s.n)
        return;
    if (!pl->at.n)
        panic("rules: a relation to an ignorable character");
    size_t last = pl->at.n - 1;
    if (k == 1)
        while (last && is_zero(pl->at.p[last].w[0]))
            last--;
    Ce* c = &pl->at.p[last];
    if (k <= 3) {
        c->w[k - 1] = step(level(t, c, k - 1, true), c->w[k - 1], pl->before == k);
        if (k == 1)
            c->w[1] = whole(0x20);
        if (k <= 2) {
            c->w[2]  = whole(2);
            pl->at.n = last + 1;
        }
    }
    pl->before = 0;
    Mapping m  = {.s = nfd(s)};
    if ((m.n = code_points(m.s, m.cp, 4)) > 4)
        return;
    for (size_t i = 0; i < pl->at.n; i++)
        vec_push(&m.ces, pl->at.p[i]);
    if (exp.n && !lookup(t, nfd(exp), &m.ces))
        panic("rules: no elements for " STR_FMT, STR_ARG(exp));
    uintptr_t i = (uintptr_t)map_get(&t->at, m.s);
    if (i) {
        t->map.p[i - 1] = m;
        return;
    }
    vec_push(&t->map, m);
    map_set(&t->at, m.s, (void*)(uintptr_t)t->map.n);
}

/**
 * Apply collation rules (LDML syntax) to a tailoring; panics on rules it cannot parse.
 * @param t (Tailoring*)
 * @param rules (Str)
 * @return (void)
 */
static void apply(Tailoring* t, Str rules) {
    Cps all = {0};
    for (const char *p = rules.p, *end = p + rules.n; p < end;)
        vec_push(&all, utf8_next(&p, end));
    Rules r  = {all.p, 0, all.n};
    Place pl = {0};
    for (skip(&r); r.i < r.n; skip(&r)) {
        if (more(&r, '[')) {
            option(t, bracket(&r));
            continue;
        }
        if (more(&r, '&')) {
            r.i++;
            skip(&r);
            pl = (Place){0};
            if (more(&r, '[')) {
                size_t at = r.i;
                Str b     = bracket(&r), w;
                if (str_starts(b, S("before"))) {
                    word(&b, &w);
                    word(&b, &w);
                    pl.before = (int)gen_int(w);
                    skip(&r);
                } else
                    r.i = at;
            }
            if (more(&r, '[')) {
                pl.hani = str_eq(bracket(&r), S("last regular"));
                continue;
            }
            Cps x = text(&r);

            pl.valid = x.n && x.p[0] != '[' && lookup(t, nfd(from_cps(x.p, x.n)), &pl.at);
            continue;
        }
        int k = 0;
        for (; more(&r, '<'); r.i++)
            k++;
        if (!k) {
            if (!more(&r, '='))
                panic("rules: unexpected U+%04X", r.p[r.i]);
            r.i++;
            k = 5;
        }
        bool star = more(&r, '*'), context = false;
        r.i += star;
        Cps x = text(&r), exp = {0};
        if (more(&r, '|')) {
            r.i++;
            text(&r);
            context = true;
        }
        if (more(&r, '/')) {
            r.i++;
            exp = text(&r);
        }
        if (context)
            continue;
        if (!star) {
            relate(t, &pl, k, from_cps(x.p, x.n), from_cps(exp.p, exp.n));
            continue;
        }
        for (size_t j = 0; j < x.n; j++) {
            u32 c = x.p[j], hi = c;
            if (j + 2 < x.n && x.p[j + 1] == '-') {
                hi = x.p[j + 2];
                j += 2;
            }
            for (; c <= hi; c++)
                relate(t, &pl, k, from_cps(&c, 1), S(""));
        }
    }
    vec_free(&all);
}

/**
 * Return the number a weight is stored as. The root's weights keep their distance (unit), and those
 * that a tailoring puts between two of them spread evenly.
 * @param l (const Weights*)
 * @param x (W)
 * @param unit (u64)
 * @return (u64)
 */
static u64 bucket(const Weights* l, W x, u64 unit) {
    if (!x->n)
        return (u64)x->whole * unit;
    u64 inside = 0, before = 0;
    for (size_t i = 0; i < l->n; i++)
        if (l->p[i]->whole == x->whole && l->p[i]->n) {
            inside++;
            before += cmp_w(l->p[i], x) < 0;
        }
    return (u64)x->whole * unit + (before + 1) * unit / (inside + 1);
}

/**
 * Pack a collation element of a tailoring into 64 bits, with the case bit lowest.
 * @param t (Tailoring*)
 * @param c (const Ce*)
 * @param upper (bool)
 * @return (u64)
 */
static u64 weigh(Tailoring* t, const Ce* c, bool upper) {
    return bucket(level(t, c, 0, false), c->w[0], 65536) << 32 |
           bucket(level(t, c, 1, false), c->w[1], 512) << 14 |
           bucket(level(t, c, 2, false), c->w[2], 256) << 1 | upper;
}

typedef struct Coll {
    Str type, rules;
} Coll;

typedef VEC(Coll) Colls;

/**
 * Return every collation in the XML file of a locale, without the alternate ones.
 * @param loc (const char*)
 * @return (Colls)
 */
static Colls collations(const char* loc) {
    Str x   = input("collation/", fmt("%s.xml", loc).p);
    Colls v = {0};
    for (ptrdiff_t at = 0; (at = gen_find_from(x, S("<collation"), (size_t)at)) >= 0;) {
        at += 10;
        if (!ch_ws(x.p[at]))
            continue;
        ptrdiff_t close = gen_find_from(x, S(">"), (size_t)at),
                  end   = gen_find_from(x, S("</collation"), (size_t)at);
        while (end >= 0 && x.p[end + 11] != '>' && !ch_ws(x.p[end + 11]))
            end = gen_find_from(x, S("</collation"), (size_t)end + 1);
        if (close < 0 || end < close)
            panic("%s.xml: a collation does not end", loc);
        Str attrs    = str_sub(x, (size_t)at, (size_t)close),
            body     = str_sub(x, (size_t)close + 1, (size_t)end);
        at           = end;
        ptrdiff_t ty = str_find(attrs, S("type=")), from = str_find(body, S("<cr><![CDATA[")),
                  to = str_find(body, S("]]></cr>"));
        if (ty < 0)
            panic("%s.xml: a collation without a type", loc);
        if (str_find(attrs, S("alt=")) >= 0 || from < 0 || to < from)
            continue;
        Str rest = str_sub(attrs, (size_t)ty + 6, attrs.n);
        size_t n = 0;
        while (n < rest.n && rest.p[n] != '"' && rest.p[n] != '\'')
            n++;
        vec_push(&v, (Coll){str_n(rest.p, n), str_sub(body, (size_t)from + 13, (size_t)to)});
    }
    return v;
}

/**
 * Return the rules of one collation of a locale; panics when it has none of that type.
 * @param loc (const char*)
 * @param type (Str)
 * @return (Str)
 */
static Str collation(const char* loc, Str type) {
    Colls v = collations(loc);
    for (size_t i = 0; i < v.n; i++)
        if (str_eq(v.p[i].type, type))
            return v.p[i].rules;
    panic("%s has no collation " STR_FMT, loc, STR_ARG(type));
}

typedef struct Row {
    const char *loc, *type;
    Tailoring* t;
    int han;
    size_t first;
    bool written;
} Row;

static VEC(Row) rows;
static VEC(Cps) hans;

/**
 * Add the row of one collation, unless its type is unsupported or it changes nothing.
 * @param loc (const char*)
 * @param type (Str)
 * @param rules (Str)
 * @param dflt (const char*)
 * @return (void)
 */
static void tailor(const char* loc, Str type, Str rules, const char* dflt) {
    const char* bcp = NULL;
    for (size_t i = 0; i < ARRAY_LEN(types); i++)
        if (str_eq(type, str_c(types[i][0])))
            bcp = types[i][1];
    if (!bcp)
        return;
    Tailoring* t = xcalloc(1, sizeof *t);
    for (size_t i = 0; i < root_w[0].n; i++)
        vec_push(&t->p, root_w[0].p[i]);
    apply(t, rules);
    int han = -1;
    if (t->han.n > 1000) {
        for (han = 0; han < (int)hans.n; han++)
            if (hans.p[han].n == t->han.n &&
                !memcmp(hans.p[han].p, t->han.p, t->han.n * sizeof(u32)))
                break;
        if (han == (int)hans.n)
            vec_push(&hans, t->han);
    }
    if (!t->map.n && !t->norder && !t->flags && han < 0)
        return;
    char* name = str_dupz(!strcmp(loc, "root") ? S("und") : str_c(loc));
    for (char* p = name; *p; p++)
        if (*p == '_')
            *p = '-';
    vec_push(&rows,
             (Row){.loc = name, .type = str_eq(type, str_c(dflt)) ? "" : bcp, .t = t, .han = han});
}

/**
 * Order rows by locale, then type, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int cmp_row(const void* a, const void* b) {
    const Row *x = a, *y = b;
    int c = strcmp(x->loc, y->loc);
    return c ? c : strcmp(x->type, y->type);
}

/**
 * Compare two sequences of code points.
 * @param a (const u32*)
 * @param an (int)
 * @param b (const u32*)
 * @param bn (int)
 * @return (int)
 */
static int cmp_cps(const u32* a, int an, const u32* b, int bn) {
    for (int i = 0; i < an && i < bn; i++)
        if (a[i] != b[i])
            return a[i] < b[i] ? -1 : 1;
    return an - bn;
}

/**
 * Order mappings by their code points, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int cmp_mapping(const void* a, const void* b) {
    const Mapping *x = a, *y = b;
    return cmp_cps(x->cp, x->n, y->cp, y->n);
}

static Buf out;
#define w(...) buf_printf(&out, __VA_ARGS__)

/**
 * Write the comma after item i of an array, with a line break after every `per` items.
 * @param i (size_t)
 * @param per (size_t)
 * @return (void)
 */
static void comma(size_t i, size_t per) { buf_puts(&out, i % per == per - 1 ? S(",\n") : S(",")); }

/**
 * End an array definition.
 * @return (void)
 */
static void array_end(void) { buf_puts(&out, S("\n};\n")); }

/**
 * Append code points as hexadecimal numbers separated by commas.
 * @param b (Buf*)
 * @param c (const u32*)
 * @param n (int)
 * @return (void)
 */
static void put_cps(Buf* b, const u32* c, int n) {
    for (int i = 0; i < n; i++)
        buf_printf(b, "%s0x%x", i ? "," : "", c[i]);
}

static VEC(u32) pool;

/**
 * Return the pool index of packed root elements, added once per distinct list.
 * @param c (const Ces*)
 * @return (u32)
 */
static u32 put_ces(const Ces* c) {
    static Map at;
    u32 v[64], n = 0;
    if (c->n > ARRAY_LEN(v))
        panic("too many collation elements");
    for (size_t i = 0; i < c->n; i++)
        v[n++] = ((u32)c->p[i].w[0]->whole << 14 | (u32)c->p[i].w[1]->whole << 5 |
                  (u32)c->p[i].w[2]->whole)
                 << 1;
    if (!n)
        v[n++] = 0;
    v[n - 1] |= 1;
    Str key     = str_n((const char*)v, n * sizeof(u32));
    uintptr_t i = (uintptr_t)map_get(&at, key);
    if (i)
        return (u32)i - 1;
    map_set(&at, key, (void*)(uintptr_t)(pool.n + 1));
    for (u32 k = 0; k < n; k++)
        vec_push(&pool, v[k]);
    return (u32)pool.n - n;
}

typedef struct Contraction {
    u32 cp[3], ce;
    int n;
} Contraction;

/**
 * Order contractions by their code points, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int cmp_contraction(const void* a, const void* b) {
    const Contraction *x = a, *y = b;
    return cmp_cps(x->cp, x->n, y->cp, y->n);
}

static size_t nblocks, ncontr;

/**
 * Write the root collation: elements, two-stage table, contractions and scripts.
 * @return (void)
 */
static void write_root(void) {
    static u32 single[0x110000];
    static bool starts[0x110000];
    static u16 page[0x110000 >> 7];
    VEC(Contraction) contr = {0};
    VEC(const u32*) blocks = {0};
    for (size_t i = 0; i < root.n; i++) {
        u32 cp[3];
        if (code_points(root.p[i].s, cp, 3) > 1)
            starts[cp[0]] = true;
    }
    for (size_t i = 0; i < root.n; i++) {
        Contraction c = {0};
        c.n           = code_points(root.p[i].s, c.cp, 3);
        if (c.n > 3)
            panic("a contraction of %d characters", c.n);
        if (c.n > 1) {
            c.ce = put_ces(&root.p[i].ces);
            vec_push(&contr, c);
        } else if (str_eq(nfd(root.p[i].s), root.p[i].s))
            single[c.cp[0]] = (put_ces(&root.p[i].ces) + 1) | (starts[c.cp[0]] ? 0x80000000u : 0);
    }
    Map seen      = {0};
    size_t npages = ARRAY_LEN(page);
    for (size_t b = 0; b < npages; b++) {
        Str key     = str_n((const char*)&single[b << 7], 128 * sizeof(u32));
        uintptr_t i = (uintptr_t)map_get(&seen, key);
        if (!i) {
            vec_push(&blocks, &single[b << 7]);
            map_set(&seen, key, (void*)(i = blocks.n));
        }
        page[b] = (u16)(i - 1);
    }
    while (page[npages - 1] == page[npages - 2])
        npages--;

    w("const u32 uca_ce[] = {\n");
    for (size_t i = 0; i < pool.n; i++) {
        w("0x%x", pool.p[i]);
        comma(i, 12);
    }
    array_end();
    w("const u16 uca_page[] = {\n");
    for (size_t i = 0; i < npages; i++) {
        w("%d", page[i]);
        comma(i, 32);
    }
    array_end();
    w("const int uca_npages = %zu;\nconst u32 uca_block[][128] = {\n", npages);
    for (size_t i = 0; i < blocks.n; i++) {
        for (int k = 0; k < 128; k++)
            w(blocks.p[i][k] < 0x80000000u ? "%s%u" : "%s0x%x", k ? "," : "{", blocks.p[i][k]);
        w("}");
        comma(i, 1);
    }
    array_end();
    w("const UcaContraction uca_contractions[] = {\n");
    qsort(contr.p, contr.n, sizeof *contr.p, cmp_contraction);
    for (size_t i = 0; i < contr.n; i++) {
        w("{{");
        put_cps(&out, contr.p[i].cp, contr.p[i].n);
        w("},%u}", contr.p[i].ce);
        comma(i, 8);
    }
    array_end();
    int letters = 0x10000;
    for (size_t i = 0; i < ARRAY_LEN(scripts); i++)
        letters = MIN(letters, scripts[i].lo);
    w("const int uca_ncontractions = %zu;\nconst u32 uca_variable_top = 0x%x, uca_letters = "
      "0x%x;\nconst u16 uca_scripts[][2] = {\n",
      contr.n, variable_top, letters);
    for (size_t i = 0; i < ARRAY_LEN(scripts); i++) {
        w("{0x%x,0x%x}", scripts[i].lo, scripts[i].hi);
        comma(i, 8);
    }
    array_end();
    nblocks = blocks.n;
    ncontr  = contr.n;
}

/**
 * Write the mappings and settings of all tailorings; returns how many mappings.
 * @return (size_t)
 */
static size_t write_tailorings(void) {
    static const char* const flags[] = {"UCA_BACKWARDS", "UCA_SHIFTED", "UCA_UPPER_FIRST"};
    Buf maps = {0}, list = {0};
    size_t nces = 0, nmaps = 0;
    w("const u64 uca_tailored_ce[] = {\n");
    for (size_t r = 0; r < rows.n; r++) {
        Row* row     = &rows.p[r];
        Tailoring* t = row->t;
        for (size_t k = 0; k < r; k++)
            if (rows.p[k].t == t) {
                row->first   = rows.p[k].first;
                row->written = true;
            }
        if (!row->written) {
            row->first = nmaps;
            if (t->map.n)
                qsort(t->map.p, t->map.n, sizeof(Mapping), cmp_mapping);
            for (size_t i = 0; i < t->map.n; i++, nmaps++) {
                const Mapping* m = &t->map.p[i];
                buf_puts(&maps, S("{{"));
                put_cps(&maps, m->cp, m->n);
                buf_printf(&maps, "},%zu,%zu},%s", nces, m->ces.n, nmaps % 6 == 5 ? "\n" : "");
                for (size_t k = 0; k < m->ces.n; k++, nces++) {
                    w("0x%llxu", (unsigned long long)weigh(t, &m->ces.p[k],
                                                           uc_simple_lower(m->cp[0]) != m->cp[0]));
                    comma(nces, 8);
                }
            }
        }
        buf_printf(&list, "{\"%s\", \"%s\", %zu, %zu, %d, ", row->loc, row->type, row->first,
                   t->map.n, row->han);
        for (int i = 0, any = 0; i < 3; i++)
            if (t->flags & 1 << i)
                buf_printf(&list, "%s%s", any++ ? " | " : "", flags[i]);
        buf_puts(&list, t->flags ? S(", {") : S("0, {"));
        for (int i = 0; i < t->norder; i++)
            buf_printf(&list, "%s%d", i ? "," : "", t->order[i] + 1);
        buf_puts(&list, t->norder ? S("}},\n") : S("0}},\n"));
    }
    array_end();
    w("const UcaMapping uca_mappings[] = {\n");
    buf_puts(&out, buf_str(&maps));
    array_end();
    w("const UcaTailoring uca_tailorings[] = {\n");
    buf_puts(&out, buf_str(&list));
    array_end();
    w("const int uca_ntailorings = %zu;\n", rows.n);
    return nmaps;
}

/**
 * Rank of each ideograph U+3400..U+9FFF, 0: not listed. One that is listed twice counts where it
 * comes last.
 * @return (void)
 */
static void write_han(void) {
    w("const u16 uca_han[][0x6c00] = {\n");
    for (size_t h = 0; h < hans.n; h++) {
        static size_t last[0x110000];
        static int rank[0x110000];
        memset(rank, 0, sizeof rank);
        const Cps* c = &hans.p[h];
        int n        = 0;
        for (size_t i = 0; i < c->n; i++)
            last[c->p[i]] = i;
        for (size_t i = 0; i < c->n; i++)
            if (last[c->p[i]] == i && c->p[i] >= 0x3400 && c->p[i] < 0xa000)
                rank[c->p[i]] = ++n;
        for (int i = 0x3400; i < 0xa000; i++)
            w("%s%d%s", i == 0x3400 ? "{" : ",", rank[i], i % 32 == 31 ? "\n" : "");
        w("}");
        comma(h, 1);
    }
    array_end();
}

/**
 * Generate src/js/builtin_intl_uca.c: the CLDR root collation and its tailorings.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    if (argc < 2)
        panic("usage: gen_uca DIR [OUT]");
    dir = argv[1];
    read_root();
    for (size_t i = 0; i < ARRAY_LEN(locales); i++) {
        const char* loc = locales[i];
        if (!strcmp(loc, "zh_Hant")) {
            tailor(loc, S("stroke"), collation("zh", S("stroke")), "stroke");
            tailor(loc, S("pinyin"), collation("zh", S("pinyin")), "stroke");
            continue;
        }
        Colls v = collations(loc);
        for (size_t k = 0; k < v.n; k++)
            tailor(loc, v.p[k].type, v.p[k].rules, strcmp(loc, "zh") ? "standard" : "pinyin");
    }
    for (size_t i = 0, n = rows.n; i < n; i++)
        if (!strcmp(rows.p[i].loc, "no")) {
            Row same = rows.p[i];
            same.loc = "nb";
            vec_push(&rows, same);
        }
    qsort(rows.p, rows.n, sizeof(Row), cmp_row);
    w("/* builtin_intl_uca.c - generated by tools/gen_uca.c from the CLDR root collation and its "
      "tailorings. Do not edit. */\n#include \"builtin_intl_uca.h\"\n");
    write_root();
    size_t nmaps = write_tailorings();
    write_han();
    gen_write(argc > 2 ? argv[2] : "src/js/builtin_intl_uca.c", buf_str(&out));
    printf("%zu root CEs, %zu blocks, %zu contractions, %zu tailorings, %zu mappings, %zu han "
           "orders\n",
           pool.n, nblocks, ncontr, rows.n, nmaps, hans.n);
    return 0;
}
