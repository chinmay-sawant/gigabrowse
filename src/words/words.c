#include "tables.h"
#include "js.h"
#include "os.h"
#include <stdio.h>

const Language words_languages[LANGUAGES] = {
    {"en", "English", false, true},   {"hi", "हिन्दी", false, false},
    {"es", "Español", false, false},  {"de", "Deutsch", false, false},
    {"fr", "Français", false, false}, {"pt", "Português", false, false},
    {"ja", "日本語", false, false},   {"ar", "العربية", true, false},
};

#define DOTS S("\xE2\x80\xA6")

typedef struct Said {
    const char *plain, *dots;
} Said;

static struct {
    int language;
    Map said[LANGUAGES];
    Map plural;
    CalendarWords calendar;
    const char *from[4], *to[4];
    int modules;
} g_words;

/**
 * Write a text in small letters of ASCII, which is what the tables are searched for.
 * @param s (Str)
 * @param out (Buf*) emptied first
 * @return (Str)
 */
static Str key_of(Str s, Buf* out) {
    out->n = 0;
    for (size_t i = 0; i < s.n; i++)
        buf_putc(out, (char)ch_lower((u8)s.p[i]));
    return buf_str(out);
}

/**
 * Put the tables of a language into its map.
 * @param language (int)
 * @return (void)
 */
static void language_load(int language) {
    Buf key = {0};
    for (size_t t = 0; t < word_table_count; t++)
        for (size_t i = 0; i < *word_tables[t].n; i++) {
            const char* const* in = word_tables[t].rows[i].in;
            Buf dots              = {0};
            Said* s               = xmalloc(sizeof *s);
            buf_puts(&dots, str_c(in[language]));
            buf_puts(&dots, DOTS);
            *s = (Said){in[language], str_dupz(buf_str(&dots))};
            map_set(&g_words.said[language], key_of(str_c(in[0]), &key), s);
            buf_free(&dots);
        }
    for (size_t i = 0; i < plural_row_count; i++) {
        const Str other = str_c(plural_rows[i].other), small = key_of(other, &key);
        const bool taken = map_has(&g_words.plural, small);
        map_set(&g_words.plural, taken ? other : small, (void*)&plural_rows[i]);
    }
    buf_free(&key);
}

/**
 * Return the index of the first language in a list that there is a table for, 0 without any.
 * @param tags (Str)
 * @return (int)
 */
static int language_of(Str tags) {
    for (size_t at = 0; at < tags.n;) {
        size_t end = at;
        while (end < tags.n && tags.p[end] != ',')
            end++;
        const Str tag = str_trim(str_sub(tags, at, end));
        for (int i = 0; i < LANGUAGES; i++)
            if (tag.n >= 2 && str_ieq(str_sub(tag, 0, 2), str_c(words_languages[i].tag)) &&
                (tag.n == 2 || tag.p[2] == '-' || tag.p[2] == '_'))
                return i;
        at = end + 1;
    }
    return 0;
}

/**
 * Speak a language from now on.
 * @param tags (Str) tags of BCP 47 with commas between them, the best first
 * @return (void)
 */
void words_use(Str tags) {
    const int language = language_of(tags);
    if (language && !g_words.said[language].n)
        language_load(language);
    g_words.language = language;
    js_calendar_words(str_c(words_language()->tag), &g_words.calendar);
}

/**
 * Return the language that is spoken.
 * @return (const Language*)
 */
const Language* words_language(void) { return &words_languages[g_words.language]; }

/**
 * Take the constants of the module that has this literal for words of the interface.
 * @param literal (const char*)
 * @return (void)
 */
void words_here(const char* literal) {
    const int i = g_words.modules;
    for (int k = 0; k < i; k++)
        if (literal >= g_words.from[k] && literal < g_words.to[k])
            return;
    if (i < (int)ARRAY_LEN(g_words.from) && os_constants(literal, &g_words.from[i], &g_words.to[i]))
        g_words.modules++;
}

/**
 * Look an English text up.
 * @param s (Str)
 * @return (const char*) NULL when the language has no other text for it
 */
static const char* find(Str s) {
    Buf key = {0};
    if (!g_words.language || !s.n)
        return NULL;
    const Map* m       = &g_words.said[g_words.language];
    const Str k        = key_of(s, &key);
    const Said* said   = map_get(m, k);
    const char* answer = said ? said->plain : NULL;
    if (!said && str_ends(k, DOTS) && (said = map_get(m, str_sub(k, 0, k.n - DOTS.n))))
        answer = said->dots;
    buf_free(&key);
    return answer;
}

/**
 * Return a text in the language of the interface, or itself.
 * @param english (const char*)
 * @return (const char*)
 */
const char* tr(const char* english) {
    const char* s = find(str_c(english));
    return s ? s : english;
}

/**
 * Return the text for a count, in the plural form of the language.
 * @param n (u64)
 * @param one (const char*) in English, for 1
 * @param other (const char*) in English, for the rest; the tables are searched for it
 * @return (const char*)
 */
const char* trn(u64 n, const char* one, const char* other) {
    Buf key            = {0};
    const PluralRow* r = NULL;
    if (g_words.language && !(r = map_get(&g_words.plural, str_c(other))))
        r = map_get(&g_words.plural, key_of(str_c(other), &key));
    buf_free(&key);
    if (!r)
        return n == 1 ? one : other;
    const char* const* in = r->in[g_words.language - 1];
    const char* form      = in[js_plural(str_c(words_language()->tag), n)];
    return form ? form : in[PLURAL_FORMS - 1];
}

/**
 * Translate a text if it is a constant of the program; what was made while it runs stays.
 * @param s (Str)
 * @return (Str)
 */
Str tr_text(Str s) {
    for (int i = 0; g_words.language && i < g_words.modules; i++)
        if (s.p >= g_words.from[i] && s.p < g_words.to[i]) {
            const char* said = find(s);
            return said ? str_c(said) : s;
        }
    return s;
}

/**
 * Return the mark that a language writes between thousands.
 * @return (Str)
 */
static Str thousands_mark(void) {
    const Str tag = str_c(words_language()->tag);
    if (str_eq(tag, S("es")) || str_eq(tag, S("de")) || str_eq(tag, S("pt")))
        return S(".");
    return str_eq(tag, S("fr")) ? S("\xE2\x80\xAF") : S(",");
}

/**
 * Append a number with marks between thousands.
 * @param b (Buf*)
 * @param n (u64)
 * @return (void)
 */
void words_count(Buf* b, u64 n) {
    char z[24];
    const int len   = snprintf(z, sizeof z, "%llu", (unsigned long long)n);
    const bool lakh = str_eq(str_c(words_language()->tag), S("hi"));
    for (int i = 0; i < len; i++) {
        const int left = len - i;
        if (i && (left == 3 || (left > 3 && (lakh ? left % 2 : left % 3 == 0))))
            buf_puts(b, thousands_mark());
        buf_putc(b, z[i]);
    }
}

/**
 * Append a day, a month and a year in the order of the language; what is not asked for is empty.
 * @param b (Buf*)
 * @param day (Str)
 * @param month (Str) its name
 * @param year (Str)
 * @return (void)
 */
static void put_date(Buf* b, Str day, Str month, Str year) {
    const Str tag = str_c(words_language()->tag);
    if (str_eq(tag, S("ja"))) {
        buf_printf(b, STR_FMT "%s" STR_FMT STR_FMT "%s", STR_ARG(year), year.n ? "年" : "",
                   STR_ARG(month), STR_ARG(day), day.n ? "日" : "");
        return;
    }
    const char* of = str_eq(tag, S("es")) || str_eq(tag, S("pt")) ? " de " : " ";
    if (day.n)
        buf_printf(b, STR_FMT "%s%s", STR_ARG(day), str_eq(tag, S("de")) ? "." : "", of);
    buf_puts(b, month);
    if (year.n)
        buf_printf(b, "%s" STR_FMT, of, STR_ARG(year));
}

/**
 * Write a moment with the names and in the order of the language.
 * @param out (char*)
 * @param cap (size_t)
 * @param form (const char*) as for strftime, with the parts of the date in the English order
 * @param at (const struct tm*)
 * @return (size_t) the length
 */
size_t words_time(char* out, size_t cap, const char* form, const struct tm* at) {
    const CalendarWords* w = &g_words.calendar;
    const size_t date      = strcspn(form, "%");
    const char* end        = form + date;
    char day[8] = "", year[8] = "";
    Str month = S(""), weekday = S("");
    Buf b = {0};
    if (!g_words.language)
        return strftime(out, cap, form, at);
    buf_puts(&b, str_n(form, date));
    for (const char* p = strchr(form, '%'); p && p[1] && strchr("AedBbYy", p[1]);
         p             = strchr(p + 2, '%')) {
        if (p[1] == 'A') {
            weekday = w->full[(at->tm_wday + 6) % 7];
        } else if (p[1] == 'e' || p[1] == 'd')
            snprintf(day, sizeof day, "%d", at->tm_mday);
        else if (p[1] == 'B' || p[1] == 'b')
            month = (p[1] == 'B' ? w->month : w->month_short)[at->tm_mon];
        else
            snprintf(year, sizeof year, "%d", at->tm_year + 1900);
        end = p + 2;
    }
    const bool last = str_eq(str_c(words_language()->tag), S("ja"));
    if (weekday.n && !last) {
        buf_puts(&b, weekday);
        buf_puts(&b, !month.n ? S("") : words_language()->rtl ? S("\xD8\x8C ") : S(", "));
    }
    if (month.n)
        put_date(&b, str_c(day), month, str_c(year));
    buf_puts(&b, last ? weekday : S(""));
    char rest[64] = "";
    if (*end)
        strftime(rest, sizeof rest, end, at);
    buf_puts(&b, str_c(rest));
    const Str all = str_cut(buf_str(&b), cap - 1);
    memcpy(out, all.p, all.n);
    out[all.n] = 0;
    buf_free(&b);
    return all.n;
}
