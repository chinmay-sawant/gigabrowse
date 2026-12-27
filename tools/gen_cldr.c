#include "genlib.h"
#include <dlfcn.h>

#define VERSION "49.0.0"
#define SEP '\x1f'
#define NONE ((Str){0})
static const char* const langs[] = {
    "en", "de", "fr", "es", "it", "pt", "ja", "zh", "ko", "ru", "ar", "hi", "tr", "pl",
    "nl", "sv", "uk", "cs", "da", "fi", "nb", "no", "he", "id", "vi", "th", "el", "hu",
    "ro", "fa", "bg", "ca", "et", "gv", "hr", "lt", "lv", "sk", "sl", "sr", NULL};
static const char* const named_langs[] = {"und", "en", "de", "fr", "es", "it", "pt", "ja", "zh",
                                          "ko",  "ru", "ar", "hi", "tr", "pl", "nl", "sv", NULL};
static const char* const plurals[]     = {"zero", "one", "two", "few", "many", "other", NULL};
static const char* const cals[]        = {
    "generic", "buddhist", "chinese", "coptic",   "dangi",   "ethiopic", "ethiopic-amete-alem",
    "hebrew",  "indian",   "islamic", "japanese", "persian", "roc",      NULL};
static const char* const unit_names[] = {
    "acre",        "bit",         "byte",        "celsius",
    "centimeter",  "day",         "degree",      "fahrenheit",
    "fluid-ounce", "foot",        "gallon",      "gigabit",
    "gigabyte",    "gram",        "hectare",     "hour",
    "inch",        "kilobit",     "kilobyte",    "kilogram",
    "kilometer",   "liter",       "megabit",     "megabyte",
    "meter",       "microsecond", "mile",        "mile-scandinavian",
    "milliliter",  "millimeter",  "millisecond", "minute",
    "month",       "nanosecond",  "ounce",       "percent",
    "petabyte",    "pound",       "second",      "stone",
    "terabit",     "terabyte",    "week",        "yard",
    "year",        NULL};
static const char* const packages[] = {"core",
                                       "bcp47",
                                       "numbers-full",
                                       "dates-full",
                                       "units-full",
                                       "misc-full",
                                       "localenames-full",
                                       "cal-buddhist-full",
                                       "cal-japanese-full",
                                       "cal-roc-full",
                                       "cal-chinese-full",
                                       "cal-dangi-full",
                                       "cal-hebrew-full",
                                       "cal-indian-full",
                                       "cal-persian-full",
                                       "cal-islamic-full",
                                       "cal-coptic-full",
                                       "cal-ethiopic-full",
                                       NULL};

static const char* cache;
static Arena perm;
#define fmt(...) arena_printf(&perm, __VA_ARGS__)

/**
 * Return the index of s in a NULL-terminated list, or -1.
 * @param s (Str)
 * @param list (const char* const*)
 * @return (int)
 */
static int index_of(Str s, const char* const* list) {
    for (int i = 0; list[i]; i++)
        if (str_eq(s, str_c(list[i])))
            return i;
    return -1;
}

/**
 * Tell whether s contains part.
 * @param s (Str)
 * @param part (Str)
 * @return (bool)
 */
static bool has(Str s, Str part) { return str_find(s, part) >= 0; }

/**
 * Return the two strings joined, in the permanent arena.
 * @param a (Str)
 * @param b (Str)
 * @return (Str)
 */
static Str cat(Str a, Str b) { return fmt(STR_FMT STR_FMT, STR_ARG(a), STR_ARG(b)); }

/**
 * Return a table key made of a C prefix and the rest, in the permanent arena.
 * @param prefix (const char*)
 * @param rest (Str)
 * @return (Str)
 */
static Str key2(const char* prefix, Str rest) { return fmt("%s" STR_FMT, prefix, STR_ARG(rest)); }

/**
 * Return an ASCII lower-case copy in the permanent arena.
 * @param s (Str)
 * @return (Str)
 */
static Str lower(Str s) {
    char* p = arena_alloc(&perm, s.n + 1);
    for (size_t i = 0; i < s.n; i++)
        p[i] = (char)ch_lower(s.p[i]);
    return str_n(p, s.n);
}

/**
 * Return a copy with one character replaced throughout, in the permanent arena.
 * @param s (Str)
 * @param from (char)
 * @param to (char)
 * @return (Str)
 */
static Str replace_ch(Str s, char from, char to) {
    char* p = arena_alloc(&perm, s.n + 1);
    for (size_t i = 0; i < s.n; i++)
        p[i] = s.p[i] == from ? to : s.p[i];
    return str_n(p, s.n);
}

/**
 * Drop the field separators at both ends.
 * @param s (Str)
 * @return (Str)
 */
static Str strip_sep(Str s) {
    while (s.n && s.p[0] == SEP) {
        s.p++;
        s.n--;
    }
    while (s.n && s.p[s.n - 1] == SEP)
        s.n--;
    return s;
}

/**
 * Return the text before the first sep, or all of s when there is none.
 * @param s (Str)
 * @param sep (char)
 * @return (Str)
 */
static Str first_part(Str s, char sep) {
    ptrdiff_t i = str_find_ch(s, sep);
    return i < 0 ? s : str_n(s.p, (size_t)i);
}

/**
 * Return s without its last "-part"; s itself when it has only one.
 * @param s (Str)
 * @return (Str)
 */
static Str parent_tag(Str s) {
    ptrdiff_t i = gen_rfind(s, S("-"));
    return i < 0 ? s : str_n(s.p, (size_t)i);
}

typedef struct Fields {
    Buf b;
    int n;
    bool any;
} Fields;

/**
 * Append a field.
 * @param f (Fields*)
 * @param s (Str)
 * @return (void)
 */
static void add(Fields* f, Str s) {
    if (f->n++)
        buf_putc(&f->b, SEP);
    buf_puts(&f->b, s);
    f->any |= s.n > 0;
}

/**
 * Return the fields joined by SEP, in the permanent arena, and reset the builder.
 * @param f (Fields*)
 * @return (Str)
 */
static Str done(Fields* f) {
    Str r = arena_str(&perm, buf_str(&f->b));
    buf_free(&f->b);
    *f = (Fields){0};
    return r;
}

typedef struct Pair {
    Str key, val;
} Pair;

typedef struct Dict {
    VEC(Pair) v;
    Map at;
} Dict;

/**
 * Return a pointer to the value of a key, NULL when absent; valid until the next set.
 * @param d (const Dict*)
 * @param key (Str)
 * @return (Str*)
 */
static Str* ref(const Dict* d, Str key) {
    size_t i = (size_t)(uintptr_t)map_get(&d->at, key);
    return i ? &d->v.p[i - 1].val : NULL;
}

/**
 * Return the value of a key, or otherwise when it is absent.
 * @param d (const Dict*)
 * @param key (Str)
 * @param otherwise (Str)
 * @return (Str)
 */
static Str get(const Dict* d, Str key, Str otherwise) {
    Str* r = ref(d, key);
    return r ? *r : otherwise;
}

/**
 * Store copies of key and value; a key that is there keeps its place.
 * @param d (Dict*)
 * @param key (Str)
 * @param val (Str)
 * @return (void)
 */
static void set(Dict* d, Str key, Str val) {
    Str* r = ref(d, key);
    val    = arena_str(&perm, val);
    if (r) {
        *r = val;
        return;
    }
    vec_push(&d->v, (Pair){arena_str(&perm, key), val});
    map_set(&d->at, key, (void*)(uintptr_t)d->v.n);
}

/**
 * Store a value under a C string key, as set does.
 * @param d (Dict*)
 * @param key (const char*)
 * @param val (Str)
 * @return (void)
 */
static void setz(Dict* d, const char* key, Str val) { set(d, str_c(key), val); }

/**
 * Free a dictionary, but not its strings, which live in the permanent arena.
 * @param d (Dict*)
 * @return (void)
 */
static void dict_free(Dict* d) {
    vec_free(&d->v);
    map_free(&d->at);
}

#define each(it, j)                                                                                \
    (const GJson* it = (j) ? (j)->kids.p : NULL, *it##_end = it ? it + (j)->kids.n : NULL;         \
     it < it##_end; it++)
#define AT(j, lit) gj_opt((j), S(lit))

/**
 * Tell whether a JSON value is an object.
 * @param j (const GJson*)
 * @return (bool)
 */
static bool is_obj(const GJson* j) { return j->type == GJ_OBJ; }

/**
 * Tell whether a JSON value is missing or has no members.
 * @param j (const GJson*)
 * @return (bool)
 */
static bool empty(const GJson* j) { return !j || !j->kids.n; }

/**
 * Return the string of a member, or otherwise when j or the member is missing.
 * @param j (const GJson*)
 * @param key (Str)
 * @param otherwise (Str)
 * @return (Str)
 */
static Str strv(const GJson* j, Str key, Str otherwise) {
    const GJson* k = gj_opt(j, key);
    return k ? k->str : otherwise;
}

#define STRV(j, lit) strv((j), S(lit), NONE)

/**
 * Return a member of a JSON object; panics when it is missing.
 * @param j (const GJson*)
 * @param key (const char*)
 * @return (const GJson*)
 */
static const GJson* must(const GJson* j, const char* key) { return gj_get(j, key); }

/**
 * Return the string of a member; panics when it is missing.
 * @param j (const GJson*)
 * @param key (const char*)
 * @return (Str)
 */
static Str need(const GJson* j, const char* key) { return gj_get(j, key)->str; }

typedef struct Doc {
    GJson j;
    struct Doc* next;
} Doc;

static Doc* docs;

/**
 * Load a file of a package; NULL when there is none.
 * @param pkg (const char*)
 * @param path (const char*)
 * @param keep (bool)
 * @return (const GJson*)
 */
static const GJson* load(const char* pkg, const char* path, bool keep) {
    Buf b   = {0};
    char* p = NULL;
    if (asprintf(&p, "%s/cldr-%s/%s", cache, pkg, path) < 0)
        panic("out of memory");
    if (access(p, F_OK)) {
        free(p);
        return NULL;
    }
    if (!file_read(p, &b))
        panic("cannot read %s", p);
    free(p);
    Split s = gen_split(buf_str(&b));
    Doc* d  = xcalloc(1, sizeof *d);
    d->j    = gj_value(&s);
    buf_free(&b);
    if (!keep) {
        d->next = docs;
        docs    = d;
    }
    return &d->j;
}

/**
 * Free the JSON documents loaded for the current locale.
 * @return (void)
 */
static void drop_docs(void) {
    for (Doc *d = docs, *next; d; d = next) {
        next = d->next;
        gj_free(&d->j);
        free(d);
    }
    docs = NULL;
}

/**
 * Return what a file of the locale holds under main/LOCALE; NULL when there is no file.
 * @param pkg (const char*)
 * @param loc (Str)
 * @param file (const char*)
 * @return (const GJson*)
 */
static const GJson* locale_file(const char* pkg, Str loc, const char* file) {
    char path[256];
    snprintf(path, sizeof path, "main/" STR_FMT "/%s.json", STR_ARG(loc), file);
    const GJson* j = load(pkg, path, false);
    return j ? must(must(j, "main"), fmt(STR_FMT, STR_ARG(loc)).p) : NULL;
}

/**
 * Return the "supplemental" object of a core file, loaded once and kept; panics when missing.
 * @param name (const char*)
 * @return (const GJson*)
 */
static const GJson* sup(const char* name) {
    static Map seen;
    const GJson* j = map_get(&seen, str_c(name));
    if (j)
        return j;
    const GJson* f = load("core", fmt("supplemental/%s.json", name).p, true);
    if (!f)
        panic("no supplemental/%s.json", name);
    map_set(&seen, str_c(name), (void*)(uintptr_t)(j = must(f, "supplemental")));
    return j;
}

/**
 * Download and unpack the CLDR packages and the UCD file that the cache lacks.
 * @return (void)
 */
static void fetch(void) {
    for (int i = 0; packages[i]; i++) {
        const char *p = packages[i], *dir = fmt("%s/cldr-%s", cache, p).p,
                   *tgz = fmt("%s/cldr-%s.tgz", cache, p).p, *tmp = fmt("%s.part", dir).p;
        if (!access(dir, F_OK))
            continue;
        gen_fetch(fmt("https://registry.npmjs.org/cldr-%s/-/cldr-%s-" VERSION ".tgz", p, p).p, tgz);
        gen_run((char*[]){"mkdir", "-p", (char*)tmp, NULL});
        gen_run((char*[]){"tar", "-xzf", (char*)tgz, "-C", (char*)tmp, "--strip-components", "1",
                          NULL});
        if (rename(tmp, dir))
            panic("cannot write %s", dir);
        unlink(tgz);
    }
    gen_fetch("https://www.unicode.org/Public/16.0.0/ucd/auxiliary/SentenceBreakProperty.txt",
              fmt("%s/SentenceBreakProperty.txt", cache).p);
}

/**
 * Return the text of a file in the cache directory; panics when it cannot be read.
 * @param name (const char*)
 * @return (Str)
 */
static Str cache_text(const char* name) { return gen_read(fmt("%s/%s", cache, name).p); }

static Map modern, all_iso;

/**
 * Append one field per plural category, empty where the locale has no such form.
 * @param f (Fields*)
 * @param d (const GJson*)
 * @param prefix (const char*)
 * @param suffix (const char*)
 * @return (void)
 */
static void add_forms(Fields* f, const GJson* d, const char* prefix, const char* suffix) {
    char k[128];
    for (int i = 0; plurals[i]; i++) {
        snprintf(k, sizeof k, "%s%s%s", prefix, plurals[i], suffix);
        add(f, strv(d, str_c(k), NONE));
    }
}

/**
 * Set key to the plural forms, unless the locale has no such form.
 * @param out (Dict*)
 * @param key (Str)
 * @param d (const GJson*)
 * @param prefix (const char*)
 * @param suffix (const char*)
 * @return (void)
 */
static void set_forms(Dict* out, Str key, const GJson* d, const char* prefix, const char* suffix) {
    Fields f = {0};
    add_forms(&f, d, prefix, suffix);
    bool any = f.any;
    Str v    = done(&f);
    if (any)
        set(out, key, v);
}

/**
 * Collect the number symbols, patterns, compact forms and currencies of a locale.
 * @param out (Dict*)
 * @param loc (Str)
 * @return (void)
 */
static void numbers(Dict* out, Str loc) {
    const GJson* n = AT(locale_file("numbers-full", loc, "numbers"), "numbers");
    if (empty(n))
        return;
    setz(out, "ns", need(n, "defaultNumberingSystem"));
    setz(out, "nn", strv(AT(n, "otherNumberingSystems"), S("native"), S("latn")));
    setz(out, "mg", need(n, "minimumGroupingDigits"));
    for each (sym, n) {
        if (!str_starts(sym->key, S("symbols-numberSystem-")))
            continue;
        Str ns            = str_sub(sym->key, 21, sym->key.n);
        const GJson *misc = gj_opt(n, key2("miscPatterns-numberSystem-", ns)),
                    *dec  = gj_opt(n, key2("decimalFormats-numberSystem-", ns)),
                    *pct  = gj_opt(n, key2("percentFormats-numberSystem-", ns)),
                    *cur  = gj_opt(n, key2("currencyFormats-numberSystem-", ns)),
                    *sci  = gj_opt(n, key2("scientificFormats-numberSystem-", ns));

        Fields f                        = {0};
        static const char* const syms[] = {"decimal",       "group",     "percentSign",
                                           "plusSign",      "minusSign", "approximatelySign",
                                           "exponential",   "infinity",  "nan",
                                           "timeSeparator", NULL};
        for (int i = 0; syms[i]; i++)
            add(&f, strv(sym, str_c(syms[i]), NONE));
        add(&f, strv(misc, S("range"), S("{0}–{1}")));
        add(&f, strv(misc, S("approximately"), S("~{0}")));
        add(&f, STRV(sym, "currencyDecimal"));
        add(&f, STRV(sym, "currencyGroup"));
        set(out, key2("sy/", ns), done(&f));
        Str std = strv(cur, S("standard"), S("¤#,##0.00"));
        add(&f, strv(dec, S("standard"), S("#,##0.###")));
        add(&f, strv(pct, S("standard"), S("#,##0%")));
        add(&f, strv(sci, S("standard"), S("#E0")));
        add(&f, std);
        add(&f, STRV(cur, "standard-alphaNextToNumber"));
        add(&f, STRV(cur, "standard-noCurrency"));
        add(&f, strv(cur, S("accounting"), std));
        add(&f, STRV(cur, "accounting-alphaNextToNumber"));
        add(&f, STRV(cur, "accounting-noCurrency"));
        set(out, key2("np/", ns), done(&f));
        const GJson* curs = AT(AT(cur, "short"), "standard");

        const struct {
            const char* key;
            const GJson* d;
            const char* suffix;
        } compact[] = {{"kl", AT(AT(dec, "long"), "decimalFormat"), ""},
                       {"ks", AT(AT(dec, "short"), "decimalFormat"), ""},
                       {"kc", curs, ""},
                       {"ka", curs, "-alt-alphaNextToNumber"}};

        for (size_t i = 0; i < ARRAY_LEN(compact); i++)
            for (int e = 3; e < 21; e++) {
                char prefix[64];
                snprintf(prefix, sizeof prefix, "1%.*s-count-", e, "00000000000000000000");
                set_forms(out, fmt("%s/" STR_FMT "/%d", compact[i].key, STR_ARG(ns), e),
                          compact[i].d, prefix, compact[i].suffix);
            }
        set_forms(out, key2("nu/", ns), cur, "unitPattern-count-", "");
    }
    for each (c, AT(AT(locale_file("numbers-full", loc, "currencies"), "numbers"), "currencies")) {
        if (AT(c, "pattern") && map_has(&modern, c->key)) {
            const GJson* own = gj_opt(n, S("symbols-numberSystem-latn"));
            Fields q         = {0};
            add(&q, STRV(c, "pattern"));
            add(&q, strv(own, S("decimal"), NONE));
            add(&q, strv(own, S("group"), NONE));
            set(out, key2("cq/", c->key), done(&q));
        }
        Str sym = strv(c, S("symbol"), c->key);
        if (str_eq(sym, c->key) && !AT(c, "displayName") && !AT(c, "symbol-alt-narrow"))
            continue;
        if (!map_has(&modern, c->key) && !str_starts(loc, S("en")) && !str_eq(loc, S("und")))
            continue;
        Fields f = {0};
        add(&f, sym);
        add(&f, STRV(c, "symbol-alt-narrow"));
        add(&f, STRV(c, "displayName"));
        add_forms(&f, c, "displayName-count-", "");
        set(out, key2("cu/", c->key), done(&f));
    }
}

/**
 * Tell whether a unit is one of ours, or two of ours as A-per-B.
 * @param name (Str)
 * @return (bool)
 */
static bool wanted_unit(Str name) {
    if (index_of(name, unit_names) >= 0)
        return true;
    ptrdiff_t i = str_find(name, S("-per-"));
    return i >= 0 && index_of(str_sub(name, 0, (size_t)i), unit_names) >= 0 &&
           index_of(str_sub(name, (size_t)i + 5, name.n), unit_names) >= 0;
}

/**
 * Collect the patterns and names of the supported units in three widths.
 * @param out (Dict*)
 * @param loc (Str)
 * @return (void)
 */
static void units(Dict* out, Str loc) {
    const GJson* u = AT(locale_file("units-full", loc, "units"), "units");
    if (empty(u))
        return;
    static const char* const widths[] = {"long", "short", "narrow"};
    for (size_t i = 0; i < ARRAY_LEN(widths); i++) {
        const GJson* d = must(u, widths[i]);
        char w         = widths[i][0];
        set(out, fmt("up/%c", w), strv(AT(d, "per"), S("compoundUnitPattern"), S("{0}/{1}")));
        for each (v, d) {
            ptrdiff_t dash = str_find_ch(v->key, '-');
            Str name       = str_sub(v->key, (size_t)dash + 1, v->key.n);
            if (dash < 0 || !is_obj(v) || !wanted_unit(name))
                continue;
            Fields f = {0};
            add_forms(&f, v, "unitPattern-count-", "");
            bool any = f.any;
            add(&f, STRV(v, "perUnitPattern"));
            add(&f, STRV(v, "displayName"));
            Str val = done(&f);
            if (any)
                set(out, fmt("un/%c/" STR_FMT, w, STR_ARG(name)), val);
        }
    }
}

static const char* const days[]    = {"sun", "mon", "tue", "wed", "thu", "fri", "sat", NULL};
static const char* const periods[] = {
    "am",         "pm",       "midnight", "noon",   "morning1", "morning2", "afternoon1",
    "afternoon2", "evening1", "evening2", "night1", "night2",   NULL};
static const char* const widths4[] = {"wide", "abbreviated", "narrow", "short"};
static const char* const styles[]  = {"full", "long", "medium", "short", NULL};

/**
 * Set PREkey unless the value has nothing but separators.
 * @param out (Dict*)
 * @param pre (Str)
 * @param key (Str)
 * @param v (Str)
 * @return (void)
 */
static void put(Dict* out, Str pre, Str key, Str v) {
    if (strip_sep(v).n)
        set(out, cat(pre, key), v);
}

/**
 * Store the named members of d as one list, unless all are empty.
 * @param out (Dict*)
 * @param pre (Str)
 * @param key (Str)
 * @param d (const GJson*)
 * @param names (const char* const*)
 * @return (void)
 */
static void put_list(Dict* out, Str pre, Str key, const GJson* d, const char* const* names) {
    Fields f = {0};
    for (int i = 0; names[i]; i++)
        add(&f, strv(d, str_c(names[i]), NONE));
    put(out, pre, key, done(&f));
}

/**
 * Return a pattern: a string, or an object that also names special numerals.
 * @param v (const GJson*)
 * @param numerals (bool)
 * @return (Str)
 */
static Str pattern(const GJson* v, bool numerals) {
    if (!v)
        return NONE;
    if (v->type == GJ_STR)
        return v->str;
    Str n = STRV(v, "_numbers"), t = STRV(v, "_value");
    const char* mark = !numerals                    ? ""
                       : str_eq(n, S("d=hanidays")) ? "\x02"
                                                      "d"
                       : str_eq(n, S("y=jpanyear")) ? "\x02y"
                       : str_eq(n, S("hanidec"))    ? "\x02H"
                       : str_eq(n, S("hebr"))       ? "\x02h"
                                                    : "";
    return key2(mark, t);
}

/**
 * Tell whether a skeleton has only letters and no quarters, weeks or weekdays in month.
 * @param s (Str)
 * @return (bool)
 */
static bool ok_skeleton(Str s) {
    for (size_t i = 0; i < s.n; i++)
        if (!ch_alpha(s.p[i]) || s.p[i] == 'Q' || s.p[i] == 'W' || s.p[i] == 'w')
            return false;
    return s.n && !has(s, S("ddd"));
}

/**
 * Sort the strings, join them as fields and free the list.
 * @param v (StrVec*)
 * @return (Str)
 */
static Str sorted_join(StrVec* v) {
    Fields f = {0};
    gen_sort(v);
    for (size_t i = 0; i < v->n; i++)
        add(&f, v->p[i]);
    vec_free(v);
    return done(&f);
}

/**
 * Tell whether s is a non-empty string of ASCII digits.
 * @param s (Str)
 * @return (bool)
 */
static bool all_digits(Str s) {
    for (size_t i = 0; i < s.n; i++)
        if (!ch_digit(s.p[i]))
            return false;
    return s.n > 0;
}

/**
 * Order ints by value, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int cmp_int(const void* a, const void* b) {
    int x = *(const int*)a, y = *(const int*)b;
    return (x > y) - (x < y);
}

/**
 * Add the names of months, weekdays and day periods and the leap month patterns, by width.
 * @param out (Dict*)
 * @param c (const GJson*)
 * @param pre (Str)
 * @return (void)
 */
static void calendar_names(Dict* out, const GJson* c, Str pre) {
    for (int i = 0; i < 8; i++) {
        const char *cn = i >= 4 ? "stand-alone" : "format", *width = widths4[i % 4];
        Str wn = str_c(width), cw = fmt("%c%c", cn[0], width[0]);
        const GJson* m = gj_opt(gj_opt(AT(c, "months"), str_c(cn)), wn);
        if (!empty(m)) {
            Fields f = {0};
            for (int k = 1; k <= (AT(m, "13") ? 13 : 12); k++)
                add(&f, strv(m, fmt("%d", k), NONE));
            if (AT(m, "7-yeartype-leap"))
                add(&f, STRV(m, "7-yeartype-leap"));
            put(out, pre, key2("mo/", cw), done(&f));
        }
        const GJson* d = gj_opt(gj_opt(AT(c, "days"), str_c(cn)), wn);
        if (!empty(d) && !pre.n)
            put_list(out, pre, key2("da/", cw), d, days);
        const GJson* p = gj_opt(gj_opt(AT(c, "dayPeriods"), str_c(cn)), wn);
        if (!empty(p) && !pre.n)
            put_list(out, pre, key2("pe/", cw), p, periods);
        const GJson* q = gj_opt(gj_opt(AT(c, "monthPatterns"), str_c(cn)), wn);
        if (!empty(q))
            put(out, pre, key2("ml/", cw), need(q, "leap"));
    }
    const GJson* q = AT(AT(AT(c, "monthPatterns"), "numeric"), "all");
    if (!empty(q))
        put(out, pre, S("ml/num"), need(q, "leap"));
}

/**
 * Add the names of the eras by width as er/w; of the Japanese ones only the modern five.
 * @param out (Dict*)
 * @param c (const GJson*)
 * @param pre (Str)
 * @return (void)
 */
static void calendar_eras(Dict* out, const GJson* c, Str pre) {
    static const char* const eras[] = {"eraNames", "eraAbbr", "eraNarrow"};
    for (int w = 0; w < 3; w++) {
        const GJson* e = gj_opt(AT(c, "eras"), str_c(eras[w]));
        if (empty(e))
            continue;
        VEC(int) keys = {0};
        bool japanese = false;
        for each (k, e)
            if (all_digits(k->key)) {
                vec_push(&keys, (int)gen_int(k->key));
                japanese |= gen_int(k->key) == 236;
            }
        qsort(keys.p, keys.n, sizeof(int), cmp_int);
        Fields f = {0};
        for (size_t i = 0; i < keys.n; i++)
            if (!japanese || (keys.p[i] >= 232 && keys.p[i] <= 236))
                add(&f, strv(e, fmt("%d", keys.p[i]), NONE));
        vec_free(&keys);
        put(out, pre, fmt("er/%c", "wan"[w]), done(&f));
    }
}

/**
 * Add the names of the 60 years of the cycle by width as cy/w, where the calendar has them.
 * @param out (Dict*)
 * @param c (const GJson*)
 * @param pre (Str)
 * @return (void)
 */
static void calendar_cycle(Dict* out, const GJson* c, Str pre) {
    const GJson* sets = AT(AT(AT(c, "cyclicNameSets"), "years"), "format");
    for (int w = 0; w < 4; w++) {
        const GJson* y = gj_opt(sets, str_c(widths4[w]));
        if (empty(y))
            continue;
        Fields f = {0};
        for (int i = 1; i <= 60; i++)
            add(&f, need(y, fmt("%d", i).p));
        put(out, pre, fmt("cy/%c", widths4[w][0]), done(&f));
    }
}

/**
 * Add the patterns by skeleton and by missing field, and those of intervals.
 * Keys: af skeletons, af/SKELETON pattern, ap appended fields, iv fallback, ivk its skeletons,
 * iv/SKELETON the greatest different field and its pattern.
 * @param out (Dict*)
 * @param d (const GJson*)
 * @param pre (Str)
 * @return (void)
 */
static void calendar_skeletons(Dict* out, const GJson* d, Str pre) {
    StrVec names = {0};
    for each (k, AT(d, "availableFormats"))
        if (ok_skeleton(k->key))
            vec_push(&names, k->key);
    if (names.n) {
        put(out, pre, S("af"), sorted_join(&names));
        for each (k, AT(d, "availableFormats"))
            if (ok_skeleton(k->key))
                put(out, pre, key2("af/", k->key), pattern(k, false));
    }
    const GJson* ap = AT(d, "appendItems");
    if (!empty(ap)) {
        static const char* const items[] = {"Era",  "Year",   "Month",  "Day",      "Day-Of-Week",
                                            "Hour", "Minute", "Second", "Timezone", NULL};
        Fields f                         = {0};
        for (int i = 0; items[i]; i++)
            add(&f, strv(ap, str_c(items[i]), S("{0} {1}")));
        put(out, pre, S("ap"), done(&f));
    }
    const GJson* iv = AT(d, "intervalFormats");
    if (empty(iv))
        return;
    put(out, pre, S("iv"), need(iv, "intervalFormatFallback"));
    for each (k, iv) {
        if (!ok_skeleton(k->key) || !is_obj(k) || str_eq(k->key, S("intervalFormatRanges")))
            continue;
        StrVec parts = {0};
        for each (p, k)
            if (p->key.n == 1)
                vec_push(&parts, cat(p->key, p->str));
        put(out, pre, key2("iv/", k->key), sorted_join(&parts));
        vec_push(&names, k->key);
    }
    put(out, pre, S("ivk"), sorted_join(&names));
}

/**
 * Add what a calendar holds; pre goes before each key ("" for gregorian, "generic:" etc.).
 * @param out (Dict*)
 * @param c (const GJson*)
 * @param pre (Str)
 * @return (void)
 */
static void calendar(Dict* out, const GJson* c, Str pre) {
    calendar_names(out, c, pre);
    calendar_eras(out, c, pre);
    calendar_cycle(out, c, pre);
    static const char* const kinds[][2] = {
        {"df", "dateFormats"}, {"tf", "timeFormats"}, {"dt", "dateTimeFormats"}};
    for (int i = 0; i < 3; i++) {
        const GJson* f = gj_opt(c, str_c(kinds[i][1]));
        if (empty(f))
            continue;
        Fields v = {0};
        for (int s = 0; styles[s]; s++)
            add(&v, pattern(gj_opt(f, str_c(styles[s])), true));
        put(out, pre, str_c(kinds[i][0]), done(&v));
    }
    const GJson* at = AT(AT(c, "dateTimeFormats-atTime"), "standard");
    if (!empty(at))
        put_list(out, pre, S("dt/at"), at, styles);
    calendar_skeletons(out, AT(c, "dateTimeFormats"), pre);
}

/**
 * Return the value of mz/METAZONE: long generic, standard, daylight, then the short ones.
 * @param d (const GJson*)
 * @return (Str)
 */
static Str zone_names(const GJson* d) {
    static const char* const kinds[] = {"generic", "standard", "daylight"};
    Fields f                         = {0};
    for (int w = 0; w < 2; w++)
        for (int i = 0; i < 3; i++)
            add(&f, strv(gj_opt(d, w ? S("short") : S("long")), str_c(kinds[i]), NONE));
    return done(&f);
}

/**
 * Collect exemplar cities and zone names from the tree of zones below path.
 * @param out (Dict*)
 * @param d (const GJson*)
 * @param path (Str)
 * @return (void)
 */
static void cities(Dict* out, const GJson* d, Str path) {
    for each (v, d) {
        if (!is_obj(v))
            continue;
        Str name   = path.n ? fmt(STR_FMT "/" STR_FMT, STR_ARG(path), STR_ARG(v->key)) : v->key,
            city   = STRV(v, "exemplarCity");
        bool names = AT(v, "long") || AT(v, "short");
        if (!names && !AT(v, "exemplarCity")) {
            cities(out, v, name);
            continue;
        }
        if (city.n && !str_eq(city, replace_ch(v->key, '_', ' ')))
            set(out, key2("zx/", name), city);
        if (names)
            set(out, key2("zn/", name), zone_names(v));
    }
}

/**
 * Collect calendars, relative time, field names and time zone names of a locale.
 * @param out (Dict*)
 * @param loc (Str)
 * @return (void)
 */
static void dates(Dict* out, Str loc) {
    const GJson* g = AT(locale_file("dates-full", loc, "ca-gregorian"), "dates");
    if (empty(g))
        return;
    calendar(out, must(must(g, "calendars"), "gregorian"), S(""));
    Dict generic = {0};
    for (int i = 0; cals[i]; i++) {
        Str cal = str_c(cals[i]);
        const GJson* c =
            i ? locale_file(fmt("cal-" STR_FMT "-full", STR_ARG(first_part(cal, '-'))).p, loc,
                            fmt("ca-%s", cals[i]).p)
              : locale_file("dates-full", loc, "ca-generic");
        c = AT(AT(c, "dates"), "calendars");
        if (empty(c))
            continue;
        c       = empty(gj_opt(c, cal)) ? &c->kids.p[0] : gj_opt(c, cal);
        Dict d  = {0};
        Str pre = str_eq(cal, S("ethiopic-amete-alem")) ? S("ethioaa:") : cat(cal, S(":"));
        calendar(&d, c, pre);
        for (size_t k = 0; k < d.v.n; k++) {
            Pair p    = d.v.p[k];
            Str* same = i ? ref(&generic, key2("generic:", str_sub(p.key, pre.n, p.key.n))) : NULL;
            if (!same || !str_eq(*same, p.val))
                set(out, p.key, p.val);
        }
        if (i)
            dict_free(&d);
        else
            generic = d;
    }
    dict_free(&generic);

    static const char *const rel[]           = {"year", "quarter", "month",  "week",
                                                "day",  "hour",    "minute", "second"},
                             *const widths[] = {"", "-short", "-narrow"},
                             *const nums[]   = {"relative-type--2", "relative-type--1",
                                                "relative-type-0", "relative-type-1",
                                                "relative-type-2"},
                             *const names[]  = {"era",     "year", "quarter",   "month", "week",
                                                "weekday", "day",  "dayperiod", "hour",  "minute",
                                                "second",  "zone", "weekOfYear"};
    const GJson* f = must(must(locale_file("dates-full", loc, "dateFields"), "dates"), "fields");
    for (size_t u = 0; u < ARRAY_LEN(rel); u++)
        for (int w = 0; w < 3; w++) {
            const GJson* x = must(f, fmt("%s%s", rel[u], widths[w]).p);
            Fields v       = {0};
            add_forms(&v, must(x, "relativeTime-type-past"), "relativeTimePattern-count-", "");
            add_forms(&v, must(x, "relativeTime-type-future"), "relativeTimePattern-count-", "");
            for (size_t k = 0; k < ARRAY_LEN(nums); k++)
                add(&v, strv(x, str_c(nums[k]), NONE));
            set(out, fmt("rt/%s%s", rel[u], widths[w]), done(&v));
        }
    for (size_t u = 0; u < ARRAY_LEN(names); u++) {
        const char* field = strcmp(names[u], "weekOfYear") ? names[u] : "week";
        if (empty(gj_opt(f, str_c(field))))
            continue;
        Fields v = {0};
        for (int w = 0; w < 3; w++)
            add(&v, STRV(gj_opt(f, fmt("%s%s", field, widths[w])), "displayName"));
        set(out, fmt("fd/%s", names[u]), done(&v));
    }
    const GJson* z =
        must(must(locale_file("dates-full", loc, "timeZoneNames"), "dates"), "timeZoneNames");
    Fields v = {0};
    add(&v, need(z, "hourFormat"));
    add(&v, need(z, "gmtFormat"));
    add(&v, strv(z, S("gmtZeroFormat"), S("GMT")));
    add(&v, need(z, "regionFormat"));
    add(&v, need(z, "regionFormat-type-daylight"));
    add(&v, need(z, "regionFormat-type-standard"));
    add(&v, need(z, "fallbackFormat"));
    setz(out, "zf", done(&v));
    for each (m, AT(z, "metazone"))
        set(out, key2("mz/", m->key), zone_names(m));
    cities(out, AT(z, "zone"), S(""));
}

/**
 * Collect list patterns and the display names of languages, scripts, regions and so on.
 * @param out (Dict*)
 * @param loc (Str)
 * @return (void)
 */
static void misc(Dict* out, Str loc) {
    for each (l, AT(locale_file("misc-full", loc, "listPatterns"), "listPatterns")) {
        Fields f = {0};
        add(&f, need(l, "start"));
        add(&f, need(l, "middle"));
        add(&f, need(l, "end"));
        add(&f, need(l, "2"));
        set(out, key2("li/", str_sub(l->key, 17, l->key.n)), done(&f));
    }
    bool full                           = index_of(first_part(loc, '-'), named_langs) >= 0;
    static const char* const sects[][2] = {
        {"dl", "languages"}, {"ds", "scripts"}, {"dr", "territories"}};
    static const char* const alts[] = {"-alt-long", "-alt-menu", "-alt-variant",
                                       "-alt-stand-alone"};
    for (int i = 0; i < 3; i++) {
        if (i != 2 && !full)
            continue;
        for each (v,
                 gj_opt(AT(locale_file("localenames-full", loc, sects[i][1]), "localeDisplayNames"),
                        str_c(sects[i][1]))) {
            bool skip = false, is_short = str_ends(v->key, S("-alt-short"));
            for (size_t a = 0; a < ARRAY_LEN(alts); a++)
                skip |= str_ends(v->key, str_c(alts[a]));
            Str code = str_sub(v->key, 0, v->key.n - (is_short ? 10 : 0));
            if (!skip && (is_short || !str_eq(v->str, code)))
                set(out, fmt("%s%s/" STR_FMT, sects[i][0], is_short ? "s" : "", STR_ARG(code)),
                    v->str);
        }
    }
    if (!full)
        return;
    const GJson *d = AT(locale_file("localenames-full", loc, "localeDisplayNames"),
                        "localeDisplayNames"),
                *p = AT(d, "localeDisplayPattern");
    if (!empty(p)) {
        Fields f = {0};
        add(&f, need(p, "localePattern"));
        add(&f, need(p, "localeSeparator"));
        add(&f, need(p, "localeKeyTypePattern"));
        setz(out, "dp", done(&f));
    }
    for each (v, AT(AT(d, "types"), "calendar"))
        if (v->type == GJ_STR && !has(v->key, S("-alt-")))
            set(out,
                key2("dc/", str_eq(v->key, S("gregorian"))             ? S("gregory")
                            : str_eq(v->key, S("ethiopic-amete-alem")) ? S("ethioaa")
                                                                       : v->key),
                v->str);
    for each (v, AT(AT(locale_file("localenames-full", loc, "variants"), "localeDisplayNames"),
                   "variants"))
        if (!has(v->key, S("-alt-")))
            set(out, key2("dv/", lower(v->key)), v->str);
}

/**
 * Return the plural rules without their samples: one field per category.
 * @param d (const GJson*)
 * @return (Str)
 */
static Str rules(const GJson* d) {
    Fields f = {0};
    for (int i = 0; plurals[i]; i++)
        add(&f, str_trim(first_part(strv(d, fmt("pluralRule-count-%s", plurals[i]), NONE), '@')));
    return done(&f);
}

/**
 * Return the minutes after midnight of "HH:MM".
 * @param s (Str)
 * @return (int)
 */
static int minutes(Str s) {
    return (int)(gen_int(str_sub(s, 0, 2)) * 60 + gen_int(str_sub(s, 3, s.n)));
}

/**
 * Collect the plural rules, plural ranges and day period rules of a language.
 * @param out (Dict*)
 * @param lang (Str)
 * @return (void)
 */
static void plural_data(Dict* out, Str lang) {
    const GJson* s = gj_opt(AT(sup("plurals"), "plurals-type-cardinal"), lang);
    if (!empty(s))
        setz(out, "pc", rules(s));
    s = gj_opt(AT(sup("ordinals"), "plurals-type-ordinal"), lang);
    if (!empty(s))
        setz(out, "po", rules(s));
    const GJson* r = gj_opt(AT(sup("pluralRanges"), "plurals"), lang);
    Buf b          = {0};
    if (!empty(r)) {
        for each (k, r) {
            size_t from = strlen("pluralRange-start-"), end = (size_t)str_find(k->key, S("-end-"));
            Str part[] = {str_sub(k->key, from, end), str_sub(k->key, end + 5, k->key.n), k->str};
            for (int i = 0; i < 3; i++) {
                int c = index_of(part[i], plurals);
                if (c < 0)
                    panic("plural range " STR_FMT, STR_ARG(k->key));
                buf_putc(&b, "zotfmx"[c]);
            }
        }
        setz(out, "pr", buf_str(&b));
        buf_free(&b);
    }
    const GJson* p = gj_opt(AT(sup("dayPeriods"), "dayPeriodRuleSet"), lang);
    if (!empty(p)) {
        for each (v, p) {
            Str at = strv(v, S("_at"), S("00:00"));
            buf_printf(&b, "%d,%d,%d;", index_of(v->key, periods), minutes(strv(v, S("_from"), at)),
                       minutes(strv(v, S("_before"), at)));
        }
        setz(out, "dq", buf_str(&b));
        buf_free(&b);
    }
}

/**
 * Fill the sets of all ISO 4217 codes ever used and of those in use today.
 * @return (void)
 */
static void currencies(void) {
    static const char* const more[] = {"XAU", "XAG", "XPT", "XPD", "XDR", "XTS",
                                       "XXX", "XSU", "XUA", "CHE", "CHW", "CLF",
                                       "COU", "MXV", "UYI", "USN", "BOV", "UYW"};
    for each (r, must(must(sup("currencyData"), "currencyData"), "region"))
        for each (e, r)
            for each (c, e) {
                map_set(&all_iso, c->key, &all_iso);
                if (!AT(c, "_to") && !str_eq(STRV(c, "_tender"), S("false")))
                    map_set(&modern, c->key, &modern);
            }
    for (size_t i = 0; i < ARRAY_LEN(more); i++)
        map_set(&all_iso, str_c(more[i]), &all_iso);
}

/**
 * Return the days since 1970-01-01 of a Gregorian date.
 * @param y (i64)
 * @param m (int)
 * @param d (int)
 * @return (i64)
 */
static i64 day_of(i64 y, int m, int d) {
    y -= m <= 2;
    i64 era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400,
        doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

/**
 * Return the Gregorian year that a day, counted from 1970-01-01, falls in.
 * @param day (i64)
 * @return (i64)
 */
static i64 year_of(i64 day) {
    i64 y = 1970 + day / 366;
    if (day < 0)
        y--;
    while (day_of(y, 1, 1) > day)
        y--;
    while (day_of(y + 1, 1, 1) <= day)
        y++;
    return y;
}

/**
 * Return "YYYY-MM-DD HH:MM" as minutes since 1970; "" stays empty.
 * @param s (Str)
 * @return (Str)
 */
static Str epoch_minutes(Str s) {
    if (!s.n)
        return s;
    i64 v[5];
    for (int i = 0; i < 5; i++)
        v[i] = gen_int(str_sub(s, i ? 2 + 3 * (size_t)i : 0, 4 + 3 * (size_t)i));
    return fmt("%lld", (long long)(day_of(v[0], (int)v[1], (int)v[2]) * 1440 + v[3] * 60 + v[4]));
}

/**
 * Collect the metazones each zone has used, from the tree of zones below path.
 * @param out (Dict*)
 * @param d (const GJson*)
 * @param path (Str)
 * @return (void)
 */
static void region_metazones(Dict* out, const GJson* d, Str path) {
    for each (v, d) {
        Str name = path.n ? fmt(STR_FMT "/" STR_FMT, STR_ARG(path), STR_ARG(v->key)) : v->key;
        if (is_obj(v)) {
            region_metazones(out, v, name);
            continue;
        }
        Buf b = {0};
        for each (e, v) {
            const GJson* u = must(e, "usesMetazone");
            buf_printf(&b, STR_FMT "," STR_FMT "," STR_FMT ";", STR_ARG(need(u, "_mzone")),
                       STR_ARG(epoch_minutes(STRV(u, "_from"))),
                       STR_ARG(epoch_minutes(STRV(u, "_to"))));
        }
        set(out, key2("zm/", name), buf_str(&b));
        buf_free(&b);
    }
}

static void zones(Dict* out);

/**
 * Tell whether s matches [a-z0-9]{3,8}(-[a-z0-9]{3,8})*, the type of a -u- key.
 * @param s (Str)
 * @return (bool)
 */
static bool is_type(Str s) {
    Split p = gen_split(s);
    for (Str w; gen_next(&p, '-', &w);) {
        if (w.n < 3 || w.n > 8)
            return false;
        for (size_t i = 0; i < w.n; i++)
            if (!ch_digit(w.p[i]) && !(w.p[i] >= 'a' && w.p[i] <= 'z'))
                return false;
    }
    return true;
}

/**
 * Tell whether a JSON value is there and is not false, zero or empty.
 * @param j (const GJson*)
 * @return (bool)
 */
static bool truthy(const GJson* j) {
    return j && (j->type == GJ_TRUE || j->str.n || j->kids.n || (j->type == GJ_NUM && j->num != 0));
}

/**
 * Add the aliases of languages (al, whole tags included), scripts (as), regions (at), variants (av)
 * and subdivisions (ad), and the likely subtags (lk).
 * @param out (Dict*)
 * @return (void)
 */
static void tag_aliases(Dict* out) {
    const GJson* a = must(must(sup("aliases"), "metadata"), "alias");
    for each (v, must(a, "languageAlias"))
        set(out, key2("al/", lower(replace_ch(v->key, '_', '-'))),
            replace_ch(need(v, "_replacement"), '_', '-'));
    for each (v, must(a, "scriptAlias"))
        set(out, key2("as/", lower(v->key)), need(v, "_replacement"));
    for each (v, must(a, "territoryAlias"))
        set(out, key2("at/", lower(v->key)), need(v, "_replacement"));
    for each (v, must(a, "variantAlias"))
        set(out, key2("av/", lower(v->key)), lower(need(v, "_replacement")));
    for each (v, must(a, "subdivisionAlias")) {
        Str r = lower(first_part(need(v, "_replacement"), ' '));
        set(out, key2("ad/", lower(v->key)), r.n == 2 ? cat(r, S("zzzz")) : r);
    }
    for each (v, must(sup("likelySubtags"), "likelySubtags"))
        set(out, key2("lk/", lower(replace_ch(v->key, '_', '-'))), v->str);
}

/**
 * Add the preferred calendars of each region as cp/REGION, under the names BCP 47 gives them.
 * @param out (Dict*)
 * @return (void)
 */
static void region_calendars(Dict* out) {
    for each (v, must(sup("calendarPreferenceData"), "calendarPreferenceData")) {
        StrVec list = {0};
        if (v->type == GJ_ARR) {
            for each (x, v)
                vec_push(&list, x->str);
        } else {
            Split s = gen_split(v->str);
            for (Str x; gen_next(&s, ' ', &x);)
                vec_push(&list, x);
        }
        Fields f = {0};
        for (size_t i = 0; i < list.n; i++) {
            Str x = list.p[i];
            if (str_eq(x, S("islamic")) || str_eq(x, S("islamic-rgsa")))
                continue;
            add(&f, str_eq(x, S("gregorian"))             ? S("gregory")
                    : str_eq(x, S("ethiopic-amete-alem")) ? S("ethioaa")
                                                          : x);
        }
        vec_free(&list);
        set(out, key2("cp/", v->key), done(&f));
    }
}

/**
 * Add the hour cycles (hc) and the week data of each region: wf first day, ws and we the weekend,
 * wm the least days of the first week; days count from 1 for Monday.
 * @param out (Dict*)
 * @return (void)
 */
static void region_times(Dict* out) {
    for each (v, must(sup("timeData"), "timeData")) {
        Fields f = {0};
        add(&f, need(v, "_preferred"));
        add(&f, need(v, "_allowed"));
        set(out, key2("hc/", replace_ch(v->key, '_', '-')), done(&f));
    }
    static const char *const week[] = {"", "mon", "tue", "wed", "thu", "fri", "sat", "sun", NULL},
                             *const wk[][2] = {{"wf/", "firstDay"},
                                               {"ws/", "weekendStart"},
                                               {"we/", "weekendEnd"},
                                               {"wm/", "minDays"}};
    for (int i = 0; i < 4; i++)
        for each (v, must(must(sup("weekData"), "weekData"), wk[i][1]))
            if (!has(v->key, S("-alt-")))
                set(out, key2(wk[i][0], v->key),
                    i == 3 ? v->str : fmt("%d", index_of(v->str, week)));
}

/**
 * Add the metazones of each time zone and, as mg/METAZONE/REGION, the golden zone of a metazone.
 * @param out (Dict*)
 * @return (void)
 */
static void metazones(Dict* out) {
    const GJson* mz = must(sup("metaZones"), "metaZones");
    region_metazones(out, must(must(mz, "metazoneInfo"), "timezone"), S(""));
    for each (e, must(mz, "metazones")) {
        const GJson* m = must(e, "mapZone");
        set(out,
            fmt("mg/" STR_FMT "/" STR_FMT, STR_ARG(need(m, "_other")),
                STR_ARG(need(m, "_territory"))),
            need(m, "_type"));
    }
}

/**
 * Add the numeric numbering systems as nd/NAME, the code point of zero, and their list as nd.
 * @param out (Dict*)
 * @return (void)
 */
static void numbering_systems(Dict* out) {
    StrVec names = {0};
    for each (v, must(sup("numberingSystems"), "numberingSystems")) {
        if (!str_eq(need(v, "_type"), S("numeric")))
            continue;
        Str digits    = need(v, "_digits");
        const char* p = digits.p;
        vec_push(&names, v->key);
        set(out, key2("nd/", v->key),
            str_eq(v->key, S("hanidec")) ? digits : fmt("%x", utf8_next(&p, digits.p + digits.n)));
    }
    setz(out, "nd", sorted_join(&names));
}

/**
 * Add the canonical form of the type d of a -u- or -t- key, and of its aliases, below pre.
 * @param out (Dict*)
 * @param pre (Str)
 * @param d (const GJson*)
 * @return (void)
 */
static void bcp47_type(Dict* out, Str pre, const GJson* d) {
    Str better = STRV(d, "_preferred");
    if (AT(d, "_preferred"))
        set(out, cat(pre, d->key), lower(better));
    if (!AT(d, "_alias"))
        return;
    Split s = gen_split(STRV(d, "_alias"));
    for (Str x; gen_next(&s, ' ', &x);) {
        x = lower(x);
        if (!str_eq(x, d->key) && is_type(x) && !ref(out, cat(pre, x)))
            set(out, cat(pre, x), AT(d, "_preferred") ? better : d->key);
    }
}

/**
 * Add the canonical forms of deprecated types as bk/KEY/TYPE, for -t- as bk/t/KEY/TYPE.
 * @param out (Dict*)
 * @return (void)
 */
static void bcp47_types(Dict* out) {
    StrVec files = gen_list(fmt("%s/cldr-bcp47/bcp47", cache).p, "");
    for (size_t i = 0; i < files.n; i++)
        for each (ext, must(load("bcp47", key2("bcp47/", files.p[i]).p, true), "keyword"))
            for each (key, ext) {
                Str pre = fmt("bk/%s" STR_FMT "/", str_eq(ext->key, S("t")) ? "t/" : "",
                              STR_ARG(key->key));
                for each (d, key)
                    if (is_obj(d))
                        bcp47_type(out, pre, d);
            }
}

/**
 * Collect the data that belongs to no locale: aliases, likely subtags, weeks, zones, ...
 * @param out (Dict*)
 * @return (void)
 */
static void supplemental(Dict* out) {
    tag_aliases(out);
    region_calendars(out);
    region_times(out);
    for each (v, must(must(sup("currencyData"), "currencyData"), "fractions"))
        set(out, key2("cf/", v->key), need(v, "_digits"));
    for each (v, must(load("core", "scriptMetadata.json", true), "scriptMetadata")) {
        Str rtl = need(v, "rtl");
        if (str_eq(rtl, S("YES")) || str_eq(rtl, S("NO")))
            set(out, key2("sr/", v->key), str_sub(rtl, 0, 1));
    }
    metazones(out);
    numbering_systems(out);
    bcp47_types(out);
    StrVec names    = {0};
    const GJson* co = must(must(load("bcp47", "bcp47/collation.json", true), "keyword"), "u");
    for each (v, must(co, "co"))
        if (is_obj(v) && !truthy(AT(v, "_deprecated")) && !str_eq(v->key, S("standard")) &&
            !str_eq(v->key, S("search")) && !str_eq(v->key, S("ducet")))
            vec_push(&names, v->key);
    setz(out, "co", sorted_join(&names));
    for each (v, must(must(locale_file("numbers-full", S("en"), "currencies"), "numbers"),
                     "currencies"))
        if (map_has(&all_iso, v->key))
            vec_push(&names, v->key);
    setz(out, "cu", sorted_join(&names));
    zones(out);
}

/**
 * Map every name of a zone in CLDR to its primary IANA name, and add zo and bk/tz for the keys.
 * @param out (Dict*)
 * @param primary (Dict*)
 * @return (void)
 */
static void cldr_zone_names(Dict* out, Dict* primary) {
    const GJson* u = must(must(load("bcp47", "bcp47/timezone.json", true), "keyword"), "u");
    for each (d, must(u, "tz")) {
        if (!is_obj(d) || !AT(d, "_alias") || truthy(AT(d, "_deprecated")))
            continue;
        Str al = need(d, "_alias"), first = first_part(al, ' '), name = strv(d, S("_iana"), first);
        Split s = gen_split(al);
        for (Str x; gen_next(&s, ' ', &x);)
            set(primary, x, name);
        if (!str_eq(name, first))
            set(out, key2("zo/", name), first);
        if (!AT(d, "_preferred"))
            set(out, key2("bk/tz/", name), d->key);
    }
}

/**
 * Read the names of all zones and links of the tz database, sorted, and the target of each link.
 * @param names (StrVec*)
 * @param link (Dict*)
 * @return (void)
 */
static void tz_names(StrVec* names, Dict* link) {
    Split s = gen_split(gen_read("/usr/share/zoneinfo/tzdata.zi"));
    for (Str line; gen_line(&s, &line);) {
        Str f[3] = {{0}};
        Split w  = gen_split(line);
        for (int i = 0; i < 3 && gen_next(&w, ' ', &f[i]); i++) {
        }
        if (str_eq(f[0], S("Z")))
            vec_push(names, f[1]);
        else if (str_eq(f[0], S("L"))) {
            vec_push(names, f[2]);
            set(link, f[2], f[1]);
        }
    }
    gen_sort_uniq(names);
}

/**
 * Add the zones of each region as zr/REGION and, as zc/ZONE, the region with 1 for its main zone.
 * @param out (Dict*)
 * @return (void)
 */
static void region_zones(Dict* out) {
    Dict country = {0};
    Split s      = gen_split(gen_read("/usr/share/zoneinfo/zone.tab"));
    for (Str line; gen_line(&s, &line);) {
        Str f[3] = {{0}}, *old;
        if (str_starts(line, S("#")))
            continue;
        Split w = gen_split(line);
        for (int i = 0; i < 3 && gen_next(&w, '\t', &f[i]); i++) {
        }
        old = ref(&country, f[0]);
        set(&country, f[0],
            old ? fmt(STR_FMT "%c" STR_FMT, STR_ARG(*old), SEP, STR_ARG(f[2])) : f[2]);
    }
    const GJson* prim = must(sup("primaryZones"), "primaryZones");
    for (size_t i = 0; i < country.v.n; i++) {
        Pair c            = country.v.p[i];
        const GJson* best = gj_opt(prim, c.key);
        set(out, key2("zr/", c.key), c.val);
        s = gen_split(c.val);
        for (Str z; gen_next(&s, SEP, &z);) {
            bool main_zone =
                str_find_ch(c.val, SEP) < 0 ||
                (best && (str_eq(best->str, z) || str_eq(best->str, get(out, key2("zo/", z), z))));
            set(out, key2("zc/", z), cat(c.key, main_zone ? S("1") : S("0")));
        }
    }
}

/**
 * Add the time zones. zl: all primary zones; zp/lowercase: "Name" or "Name<sep>Primary"; zc/Zone:
 * country and whether it is the only (or main) zone there.
 * @param out (Dict*)
 * @return (void)
 */
static void zones(Dict* out) {
    Dict primary = {0}, link = {0}, ident = {0};
    StrVec names = {0};
    cldr_zone_names(out, &primary);
    tz_names(&names, &link);
    static const char *const utc[]          = {"Etc/UTC", "Etc/GMT", "GMT", "Etc/UCT", NULL},
                             *const skip[]  = {"Factory", "posixrules", "localtime", NULL},
                             *const areas[] = {"Africa", "America",  "Antarctica", "Arctic",
                                               "Asia",   "Atlantic", "Australia",  "Europe",
                                               "Indian", "Pacific",  NULL};
    for (size_t i = 0; i < names.n; i++) {
        Str n = names.p[i], q = get(&primary, n, get(&link, n, n));
        if (index_of(n, skip) >= 0)
            continue;
        if (index_of(q, utc) >= 0 || str_eq(n, S("UTC")) || str_eq(n, S("GMT")))
            q = S("UTC");
        set(&ident, n, q);
    }
    set(&ident, S("UTC"), S("UTC"));
    names.n = 0;
    for (size_t i = 0; i < ident.v.n; i++) {
        Str n = ident.v.p[i].key, q = ident.v.p[i].val;
        set(out, key2("zp/", lower(n)),
            str_eq(q, n) ? n : fmt(STR_FMT "%c" STR_FMT, STR_ARG(n), SEP, STR_ARG(q)));
        if (ref(&ident, q) && ((has(q, S("/")) && index_of(first_part(q, '/'), areas) >= 0) ||
                               str_starts(q, S("Etc/GMT")) || str_eq(q, S("UTC"))))
            vec_push(&names, q);
    }
    gen_sort_uniq(&names);
    setz(out, "zl", sorted_join(&names));
    region_zones(out);
}

typedef struct Loc {
    Str name;
    int parent;
    Dict d;
} Loc;

static VEC(Loc) locs;
static Dict alias;

/**
 * Order language tags by number of subtags, then bytewise, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int cmp_tag(const void* a, const void* b) {
    Str x = *(const Str*)a, y = *(const Str*)b;
    int d = 0;
    for (size_t i = 0; i < x.n; i++)
        d += x.p[i] == '-';
    for (size_t i = 0; i < y.n; i++)
        d -= y.p[i] == '-';
    return d ? d : str_cmp(x, y);
}

/**
 * Return the index of a locale in locs, or -1.
 * @param name (Str)
 * @return (int)
 */
static int loc_index(Str name) {
    for (size_t i = 0; i < locs.n; i++)
        if (str_eq(locs.p[i].name, name))
            return (int)i;
    return -1;
}

/**
 * Tell whether the language of a tag is one of those we ship.
 * @param l (Str)
 * @return (bool)
 */
static bool in_langs(Str l) { return index_of(first_part(l, '-'), langs) >= 0; }

/**
 * Map each locale to its parent among them: the explicit one of CLDR, else the tag cut short.
 * @param names (const StrVec*)
 * @param data (Dict*)
 * @return (void)
 */
static void find_parents(const StrVec* names, Dict* data) {
    const GJson* parents = must(must(sup("parentLocales"), "parentLocales"), "parentLocale");
    set(data, S("und"), S(""));
    for (size_t i = 0; i < names->n; i++)
        set(data, names->p[i], S("und"));
    for (size_t i = 0; i < names->n; i++) {
        Str l = names->p[i], p = strv(parents, l, NONE);
        if (str_eq(p, S("root")) || (!p.n && !has(l, S("-"))))
            p = S("und");
        else if (!p.n)
            p = parent_tag(l);
        while (!ref(data, p))
            p = has(p, S("-")) ? parent_tag(p) : S("und");
        set(data, l, p);
    }
}

/**
 * Add the aliases without a script: zh-TW for zh-Hant-TW, where that is the likely script.
 * @param data (Dict*)
 * @return (void)
 */
static void script_aliases(Dict* data) {
    const GJson* likely = must(sup("likelySubtags"), "likelySubtags");
    size_t nalias       = alias.v.n;
    for (size_t i = 0; i < data->v.n + nalias; i++) {
        bool own = i < data->v.n;
        Str l    = own ? data->v.p[i].key : alias.v.p[i - data->v.n].key, part[4], lp[4];
        int n    = 0;
        Split s  = gen_split(l);
        while (n < 4 && gen_next(&s, '-', &part[n]))
            n++;
        if (n != 3 || part[1].n != 4)
            continue;
        Str name = fmt(STR_FMT "-" STR_FMT, STR_ARG(part[0]), STR_ARG(part[2]));
        if (ref(data, name))
            continue;
        s = gen_split(strv(likely, name, strv(likely, part[0], S(""))));
        for (n = 0; n < 4 && gen_next(&s, '-', &lp[n]); n++) {
        }
        if (n > 1 && str_eq(lp[1], part[1]))
            set(&alias, name, own ? l : *ref(&alias, l));
    }
}

/**
 * Fill locs with the shipped locales, parents first, and alias with further names.
 * @return (void)
 */
static void locales(void) {
    static const char* const no[] = {"-Dsrt", "-Shaw", "polyton", "posix", "valencia", "tarask"};
    StrVec names                  = {0};
    for each (l,
             must(must(load("core", "availableLocales.json", true), "availableLocales"), "full")) {
        bool skip = !in_langs(l->str);
        for (size_t i = 0; i < ARRAY_LEN(no); i++)
            skip |= has(l->str, str_c(no[i]));
        if (!skip)
            vec_push(&names, l->str);
    }
    qsort(names.p, names.n, sizeof(Str), cmp_tag);
    Dict data = {0};
    find_parents(&names, &data);
    vec_push(&locs, (Loc){.name = S("und"), .parent = -1});
    while (locs.n < data.v.n) {
        size_t known = locs.n;
        for (size_t i = 0; i < data.v.n; i++) {
            int p = loc_index(data.v.p[i].val);
            if (p >= 0 && p < (int)known && loc_index(data.v.p[i].key) < 0)
                vec_push(&locs, (Loc){.name = data.v.p[i].key, .parent = p});
        }
        if (known == locs.n)
            panic("a locale has no parent");
    }
    for each (l, must(load("core", "defaultContent.json", true), "defaultContent")) {
        if (!in_langs(l->str) || ref(&data, l->str))
            continue;
        Str p = parent_tag(l->str);
        set(&alias, l->str, ref(&data, p) ? p : first_part(l->str, '-'));
    }
    script_aliases(&data);
}

static StrVec pool;
static u32 pool_size;

/**
 * Return the offset of a string in the value pool, added on first use.
 * @param s (Str)
 * @return (u32)
 */
static u32 intern(Str s) {
    static Map at;
    u32 i = (u32)(uintptr_t)map_get(&at, s);
    if (i)
        return i - 1;
    vec_push(&pool, s);
    map_set(&at, s, (void*)(uintptr_t)(pool_size + 1));
    pool_size += (u32)s.n + 1;
    return pool_size - (u32)s.n - 1;
}

/**
 * Append the pool as string literals of about 120 columns.
 * @param o (Buf*)
 * @return (void)
 */
static void put_pool(Buf* o) {
    static const u32 octal[] = {0x200e, 0x200f, 0x61c, 0x2028, 0x2029,
                                0xa0,   0x202f, 0xad,  0x2060, 0x200b};
    int n                    = 0;
    buf_putc(o, '"');
    for (size_t i = 0; i < pool.n; i++) {
        const char *p = pool.p[i].p, *end = p + pool.p[i].n;
        for (bool last = false; !last;) {
            const char* from = p;
            u32 c            = 0;
            if (p < end)
                c = utf8_next(&p, end);
            else
                last = true;
            bool esc = c < 32 || c == 127;
            for (size_t k = 0; k < ARRAY_LEN(octal); k++)
                esc |= c == octal[k];
            if (last) {
                buf_puts(o, S("\\000"));
                n += 4;
            } else if (esc)
                for (; from < p; from++, n += 4)
                    buf_printf(o, "\\%03o", (u8)*from);
            else if (c == '"' || c == '\\') {
                buf_putc(o, '\\');
                buf_putc(o, (char)c);
                n += 2;
            } else {
                buf_put(o, from, (size_t)(p - from));
                n++;
            }
            if (n >= 120) {
                buf_puts(o, S("\"\n\""));
                n = 0;
            }
        }
    }
    buf_putc(o, '"');
}

typedef struct Ent {
    u32 hash, at;
} Ent;

typedef struct Table {
    Str name;
    int parent;
    VEC(Ent) v;
} Table;

static VEC(Table) tables;

/**
 * Order table entries by hash, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int cmp_ent(const void* a, const void* b) {
    u32 x = ((const Ent*)a)->hash, y = ((const Ent*)b)->hash;
    return (x > y) - (x < y);
}

/**
 * Append an entry: the FNV-1a hash of the key and the pool offset of the value.
 * @param t (Table*)
 * @param key (Str)
 * @param val (Str)
 * @return (void)
 */
static void add_ent(Table* t, Str key, Str val) {
    u32 h = 2166136261u;
    for (size_t i = 0; i < key.n; i++)
        h = (h ^ (u8)key.p[i]) * 16777619u;
    vec_push(&t->v, (Ent){h, intern(val)});
}

/**
 * Sort a table by hash and add it to the output; panics when two keys collide.
 * @param t (Table)
 * @return (void)
 */
static void add_table(Table t) {
    qsort(t.v.p, t.v.n, sizeof(Ent), cmp_ent);
    for (size_t i = 1; i < t.v.n; i++)
        if (t.v.p[i].hash == t.v.p[i - 1].hash)
            panic("hash collision in table '" STR_FMT "'", STR_ARG(t.name));
    vec_push(&tables, t);
}

/**
 * Collect the data of locale i and keep what differs from its parent as a table.
 * @param i (size_t)
 * @return (void)
 */
static void locale_table(size_t i) {
    Loc* l   = &locs.p[i];
    Str lang = first_part(l->name, '-');
    numbers(&l->d, l->name);
    units(&l->d, l->name);
    dates(&l->d, l->name);
    misc(&l->d, l->name);
    drop_docs();
    if (!i) {
        setz(&l->d, "sy/arab",
             S("\u066b\x1f\u066c\x1f\u066a\u061c\x1f\u061c+\x1f\u061c-\x1f~"
               "\x1f\u0627\u0633\x1f\u221e\x1fNaN\x1f:\x1f{0}\u2013{1}\x1f~{0}\x1f\x1f"));
        setz(&l->d, "sy/arabext",
             S("\u066b\x1f\u066c\x1f\u066a\x1f\u200e+\u200e\x1f\u200e-\u200e\x1f~\x1f\u00d710^"
               "\x1f\u221e\x1fNaN\x1f:\x1f{0}\u2013{1}\x1f~{0}\x1f\x1f"));
    }
    plural_data(&l->d, i ? str_eq(l->name, S("pt-PT")) ? l->name : lang : S("root"));
    if (str_starts(l->name, S("pt-")) && !str_eq(locs.p[l->parent].name, S("pt")))
        plural_data(&l->d, S("pt-PT"));
    Table t       = {.name = l->name, .parent = l->parent};
    const Dict* p = i ? &locs.p[l->parent].d : &(Dict){0};
    for (size_t k = 0; k < l->d.v.n; k++) {
        Pair* own      = &l->d.v.p[k];
        const Str* old = ref(p, own->key);
        if (old && str_starts(own->key, S("cq/")) &&
            str_eq(str_sub(*old, 0, (size_t)str_find_ch(*old, SEP)),
                   str_sub(own->val, 0, (size_t)str_find_ch(own->val, SEP))))
            own->val = *old;
        const Pair e = *own;
        if (!old || !str_eq(*old, e.val))
            add_ent(&t, e.key, e.val);
    }
    for (size_t k = 0; k < p->v.n; k++)
        if (!ref(&l->d, p->v.p[k].key) && !str_starts(p->v.p[k].key, S("sy/")))
            add_ent(&t, p->v.p[k].key, S(""));
    add_table(t);
}

/**
 * Write the ranges of the Sentence_Break classes other than Other.
 * @param o (Buf*)
 * @return (void)
 */
static void sentence_ranges(Buf* o) {
    static const char* const names[] = {
        "Other", "Sep",     "CR",      "LF",    "Format",    "Extend", "Sp",    "Lower",
        "Upper", "OLetter", "Numeric", "ATerm", "SContinue", "STerm",  "Close", NULL};
    static u8 of[0x110000];
    Split s = gen_split(cache_text("SentenceBreakProperty.txt"));
    for (UcdRow r; ucd_next(&s, &r);) {
        u32 lo, hi;
        int v = index_of(r.f[1], names);
        if (v <= 0)
            panic("unknown sentence break class " STR_FMT, STR_ARG(r.f[1]));
        ucd_range(r.f[0], &lo, &hi);
        memset(of + lo, v, hi - lo + 1);
    }
    int n = 0;
    buf_puts(o, S("const IntlRange intl_sentence[] = {\n"));
    for (u32 c = 0, lo; c < sizeof of;) {
        for (lo = c++; c < sizeof of && of[c] == of[lo]; c++) {
        }
        if (of[lo])
            buf_printf(o, "{0x%x,0x%x,%d},%s", lo, c - 1, of[lo], n++ % 8 == 7 ? "\n" : "");
    }
    buf_printf(o, "\n};\nconst int intl_nsentence = %d;\n", n);
}

typedef struct CalDay {
    i64 day;
    int year, month;
    bool leap;
} CalDay;

typedef VEC(CalDay) CalDays;

/**
 * Ask the system's ICU for the first day of every month between two days.
 * @param cal (const char*)
 * @param a (i64)
 * @param b (i64)
 * @return (CalDays)
 */
static CalDays icu_months(const char* cal, i64 a, i64 b) {
    void* lib = dlopen("/usr/lib/libicucore.dylib", RTLD_LAZY);
    void* (*ucal_open)(const u16*, i32, const char*, int, int*);
    void (*ucal_set_millis)(void*, f64, int*);
    i32 (*ucal_get)(void*, int, int*);
    if (!lib || !(*(void**)& ucal_open = dlsym(lib, "ucal_open")) ||
        !(*(void**)& ucal_set_millis = dlsym(lib, "ucal_setMillis")) ||
        !(*(void**)& ucal_get = dlsym(lib, "ucal_get")))
        panic("no system ICU");

    enum { MONTH = 2, DATE = 5, EXTENDED_YEAR = 19, IS_LEAP_MONTH = 22 };

    int err   = 0;
    void* c   = ucal_open(u"UTC", 3, fmt("en@calendar=%s", cal).p, 0, &err);
    CalDays v = {0};
    for (i64 d = a; d < b; d++) {
        ucal_set_millis(c, (f64)d * 86400000.0, &err);
        if (ucal_get(c, DATE, &err) == 1)
            vec_push(&v, (CalDay){d, ucal_get(c, EXTENDED_YEAR, &err), ucal_get(c, MONTH, &err),
                                  ucal_get(c, IS_LEAP_MONTH, &err) != 0});
    }
    if (err > 0)
        panic("ICU error %d for calendar %s", err, cal);
    return v;
}

/**
 * Write month lengths, leap month and new year of 1900 to 2100, one word a year.
 * @param o (Buf*)
 * @param cal (const char*)
 * @return (void)
 */
static void lunisolar_table(Buf* o, const char* cal) {
    CalDays m  = icu_months(cal, day_of(1899, 12, 1), day_of(2102, 3, 15));
    VEC(u32) v = {0};
    for (size_t a = 0, b; a < m.n; a = b) {
        while (a < m.n && (m.p[a].month || m.p[a].leap))
            a++;
        for (b = a + 1; b < m.n && (m.p[b].month || m.p[b].leap); b++) {
        }
        if (b >= m.n)
            break;
        i64 y = year_of(m.p[a].day);
        if (y < 1900 || y > 2100)
            continue;
        u32 bits = 0, leap = 0;
        for (size_t i = a; i < b; i++) {
            if (m.p[i + 1].day - m.p[i].day == 30)
                bits |= 1u << (i - a);
            if (m.p[i].leap && !leap)
                leap = (u32)(i - a);
        }
        vec_push(&v, bits | leap << 13 | (u32)(m.p[a].day - day_of(y, 1, 1)) << 17);
    }
    if (v.n != 201)
        panic("%s: %zu years", cal, v.n);
    buf_printf(o, "const u32 intl_%s[201] = {\n", cal);
    gen_put_ints(o, v.p, v.n, 16, true);
    buf_puts(o, S("};\n"));
}

/**
 * Write the tables of the Chinese, Dangi, Umm al-Qura and Persian calendars.
 * @param o (Buf*)
 * @return (void)
 */
static void calendar_tables(Buf* o) {
    lunisolar_table(o, "chinese");
    lunisolar_table(o, "dangi");

    enum { Y0 = 1300, NY = 301 };

    CalDays m = icu_months("islamic-umalqura", -32000, 75500);
    static i64 start[NY * 12 + 1];
    u32 long_months[NY] = {0};
    for (size_t i = 0; i < m.n; i++) {
        int k = (m.p[i].year - Y0) * 12 + m.p[i].month;
        if (k >= 0 && k <= NY * 12)
            start[k] = m.p[i].day;
    }
    for (int i = 0; i < NY * 12; i++)
        if (start[i + 1] - start[i] == 30)
            long_months[i / 12] |= 1u << i % 12;
    buf_printf(o, "const int intl_umalqura_start = %lld;\nconst u16 intl_umalqura[301] = {\n",
               (long long)start[0]);
    gen_put_ints(o, long_months, NY, 20, true);
    buf_puts(o, S("};\n"));

    m = icu_months("persian", -492400, 700000);
    static i64 new_year[3001];
    VEC(int) bad = {0};
    for (size_t i = 0; i < m.n; i++)
        if (!m.p[i].month && m.p[i].year > 0 && m.p[i].year <= 3000)
            new_year[m.p[i].year] = m.p[i].day;
    for (int y = 1; y < 3000; y++)
        if ((new_year[y + 1] - new_year[y] == 366) != ((25 * y + 11) % 33 < 8))
            vec_push(&bad, y);
    buf_printf(o, "const u16 intl_persian_shift[%zu] = {", bad.n / 2);
    for (size_t i = 0; i + 1 < bad.n; i += 2) {
        if (bad.p[i + 1] != bad.p[i] + 1)
            panic("persian: year %d", bad.p[i]);
        buf_printf(o, "%s%d", i ? "," : "", bad.p[i]);
    }
    buf_printf(o, "};\nconst int intl_npersian_shift = %zu;\n", bad.n / 2);
}

/**
 * Generate src/js/builtin_intl_data.c from CLDR, the UCD, tzdata and the system's ICU.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    if (argc < 2)
        panic("usage: gen_cldr CACHE_DIR [OUT]");
    cache = argv[1];
    fetch();
    currencies();
    locales();
    for (size_t i = 0; i < locs.n; i++)
        locale_table(i);
    Dict extra = {0};
    supplemental(&extra);
    Table t = {.name = S(""), .parent = -1};
    for (size_t i = 0; i < extra.v.n; i++)
        add_ent(&t, extra.v.p[i].key, extra.v.p[i].val);
    add_table(t);

    Buf o     = {0};
    size_t at = 0;
    buf_puts(
        &o,
        S("/* Generated by tools/gen_cldr.c from CLDR " VERSION
          " and UCD 16. Do not edit. */\n#include \"builtin_intl.h\"\nconst char intl_pool[] =\n"));
    put_pool(&o);
    buf_puts(&o, S(";\nconst u32 intl_ent[][2] = {\n"));
    for (size_t i = 0; i < tables.n; i++)
        for (size_t k = 0, n = tables.p[i].v.n; k < n; k++)
            buf_printf(&o, "{%u,%u},%s", tables.p[i].v.p[k].hash, tables.p[i].v.p[k].at,
                       k % 8 == 7 || k + 1 == n ? "\n" : "");
    buf_puts(&o, S("};\nconst IntlTab intl_tabs[] = {\n"));
    for (size_t i = 0; i < tables.n; i++) {
        buf_printf(&o, "{\"" STR_FMT "\",%zu,%zu,%d},\n", STR_ARG(tables.p[i].name), at,
                   tables.p[i].v.n, tables.p[i].parent);
        at += tables.p[i].v.n;
    }
    buf_printf(&o, "};\nconst int intl_ntabs = %zu;\nconst IntlName intl_names[] = {\n", tables.n);
    StrVec names = {0};
    for (size_t i = 1; i < locs.n; i++)
        vec_push(&names, locs.p[i].name);
    for (size_t i = 0; i < alias.v.n; i++)
        vec_push(&names, alias.v.p[i].key);
    gen_sort(&names);
    for (size_t i = 0; i < names.n; i++)
        buf_printf(&o, "{\"" STR_FMT "\",%d},%s", STR_ARG(names.p[i]),
                   loc_index(get(&alias, names.p[i], names.p[i])), i % 8 == 7 ? "\n" : "");
    buf_printf(&o, "\n};\nconst int intl_nnames = %zu;\n", names.n);
    sentence_ranges(&o);
    calendar_tables(&o);
    gen_write(argc > 2 ? argv[2] : "src/js/builtin_intl_data.c", buf_str(&o));
    printf("%zu tables, %zu entries, %zu names, pool %u bytes\n", tables.n, at, names.n, pool_size);
    return 0;
}
