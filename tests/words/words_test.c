#include "../../src/words/tables.h"
#include "../test.h"
#include "js.h"
#include "words.h"

/**
 * Tell whether a text is whole UTF-8.
 * @param s (Str)
 * @return (bool)
 */
static bool whole(Str s) {
    for (const char *p = s.p, *end = s.p + s.n; p < end;)
        if (utf8_next(&p, end) == 0xFFFD)
            return false;
    return true;
}

/**
 * Append the formats of printf in a text, one after the other: "%.*s|%d|".
 * @param s (const char*)
 * @param out (Buf*) emptied first
 * @return (Str)
 */
static Str formats(const char* s, Buf* out) {
    out->n = 0;
    for (const char* p = strchr(s, '%'); p; p = strchr(p, '%')) {
        const char* from = p++;
        p += strspn(p, "-.*0123456789lz");
        buf_puts(out, str_n(from, (size_t)(p - from) + (*p != 0)));
        buf_putc(out, '|');
        p += *p != 0;
    }
    return buf_str(out);
}

/**
 * Every text is there in each language, once, and has the formats of the English one in order.
 * @return (void)
 */
static void rows_fit(void) {
    Buf want = {0}, has = {0};
    Map seen = {0};
    int bad = 0, rows = 0;
    for (size_t t = 0; t < word_table_count; t++)
        for (size_t i = 0; i < *word_tables[t].n; i++, rows++) {
            const char* const* in = word_tables[t].rows[i].in;
            const bool twice      = map_has(&seen, str_c(in[0]));
            map_set(&seen, str_c(in[0]), (void*)in);
            formats(in[0], &want);
            for (int l = 0; l < LANGUAGES; l++) {
                const bool fits = in[l] && in[l][0] && whole(str_c(in[l])) &&
                                  str_eq(formats(in[l], &has), buf_str(&want));
                if (!fits || twice)
                    printf("%s: \"%s\"\n", words_languages[l].tag, in[0]);
                bad += !fits || twice;
            }
        }
    CHECK(bad == 0 && rows > 1900);
    map_free(&seen);
    buf_free(&want);
    buf_free(&has);
}

/**
 * Every count has a form in each language.
 * @return (void)
 */
static void plurals_fit(void) {
    Buf want = {0}, has = {0};
    int bad = 0;
    for (size_t i = 0; i < plural_row_count; i++) {
        const PluralRow* r = &plural_rows[i];
        formats(r->other, &want);
        bad += !str_eq(formats(r->one, &has), buf_str(&want));
        for (int l = 1; l < LANGUAGES; l++) {
            const char* const* in = r->in[l - 1];
            bool ok               = in[PLURAL_FORMS - 1] != NULL;
            for (int f = 0; f < PLURAL_FORMS; f++)
                ok &= !in[f] ||
                      (str_starts(buf_str(&want), formats(in[f], &has)) && whole(str_c(in[f])));
            for (u64 n = 0; n < 1000; n++) {
                const int form = js_plural(str_c(words_languages[l].tag), n);
                ok &= form >= 0 && form < PLURAL_FORMS && (in[form] || l != 7);
            }
            if (!ok)
                printf("%s: \"%s\"\n", words_languages[l].tag, r->other);
            bad += !ok;
        }
    }
    CHECK(bad == 0 && plural_row_count >= 50);
    buf_free(&want);
    buf_free(&has);
}

/**
 * The language is the first one of the list that there is; English stays as it is.
 * @return (void)
 */
static void chosen(void) {
    static const struct {
        const char *tags, *want;
    } all[] = {
        {"hi-IN,en-IN", "hi"}, {"it-IT,de-CH,en", "de"}, {"pt_BR", "pt"}, {"xx", "en"}, {"", "en"},
        {"den,fr", "fr"},      {"en-GB,hi", "en"},       {",, ar", "ar"}};

    for (size_t i = 0; i < ARRAY_LEN(all); i++) {
        words_use(str_c(all[i].tags));
        CHECK_STR(str_c(words_language()->tag), str_c(all[i].want));
        CHECK(words_language()->rtl == !strcmp(all[i].want, "ar"));
        CHECK(words_language()->checked == !strcmp(all[i].want, "en"));
    }
    words_use(S("en"));
    const char* same = "New Tab";
    CHECK(tr(same) == same && !strcmp(trn(1, "one", "more"), "one"));
    CHECK(!strcmp(trn(0, "one", "more"), "more"));
}

/**
 * Texts are found whatever their case and with an ellipsis; what a page made is left alone.
 * @return (void)
 */
static void found(void) {
    char made[] = "New Tab";
    words_here("New Tab");
    words_use(S("hi"));
    CHECK_STR(str_c(tr("New Tab")), S("नया टैब"));
    CHECK_STR(str_c(tr("new tab")), S("नया टैब"));
    CHECK_STR(str_c(tr("New Tab\xE2\x80\xA6")), S("नया टैब\xE2\x80\xA6"));
    CHECK_STR(tr_text(S("New Tab")), S("नया टैब"));
    CHECK_STR(tr_text(str_c(made)), S("New Tab"));
    CHECK_STR(str_c(tr("no table has this")), S("no table has this"));
    words_use(S("de"));
    CHECK_STR(str_c(tr("New Tab")), S("Neuer Tab"));
    CHECK_STR(str_c(trn(2, "Put %d tab to sleep", "Put %d tabs to sleep")),
              S("%d Tabs schlafen gelegt"));
    CHECK_STR(str_c(trn(2, "Put %d Tab to Sleep", "Put %d Tabs to Sleep")),
              S("%d Tabs schlafen legen"));
    words_use(S("ar"));
    CHECK_STR(str_c(trn(2, "Closed %d tab", "Closed %d tabs")), S("أُغلقت علامتا تبويب"));
    CHECK_STR(str_c(trn(5, "Closed %d tab", "Closed %d tabs")), S("أُغلقت %d علامات تبويب"));
    words_use(S("ja"));
    CHECK_STR(str_c(trn(1, "Closed %d tab", "Closed %d tabs")), S("タブを%d個閉じました"));
}

/**
 * Numbers and dates are written as each language does.
 * @return (void)
 */
static void numbers(void) {
    static const struct {
        const char *tag, *count, *day, *month;
    } all[]            = {{"en", "1,234,567", "26 December 2026", "Saturday, 26 December"},
                          {"hi", "12,34,567", "26 दिसंबर 2026", "शनिवार, 26 दिसंबर"},
                          {"es", "1.234.567", "26 de diciembre de 2026", "sábado, 26 de diciembre"},
                          {"de", "1.234.567", "26. Dezember 2026", "Samstag, 26. Dezember"},
                          {"fr",
                           "1\xE2\x80\xAF"
                           "234\xE2\x80\xAF"
                           "567",
                           "26 décembre 2026", "samedi, 26 décembre"},
                          {"pt", "1.234.567", "26 de dezembro de 2026", "sábado, 26 de dezembro"},
                          {"ja", "1,234,567", "2026年12月26日", "12月26日土曜日"},
                          {"ar", "1,234,567", "26 ديسمبر 2026", "السبت، 26 ديسمبر"}};
    const struct tm at = {.tm_year = 126, .tm_mon = 11, .tm_mday = 26, .tm_wday = 6};
    for (size_t i = 0; i < ARRAY_LEN(all); i++) {
        char day[64];
        Buf b = {0};
        words_use(str_c(all[i].tag));
        words_count(&b, 1234567);
        CHECK_STR(buf_str(&b), str_c(all[i].count));
        words_time(day, sizeof day, "%e %B %Y", &at);
        CHECK_STR(str_c(day), str_c(all[i].day));
        words_time(day, sizeof day, "%A, %e %B", &at);
        CHECK_STR(str_c(day), str_c(all[i].month));
        const size_t n = words_time(day, 9, "%A, %e %B", &at);
        CHECK(n < 9 && whole(str_c(day)));
        buf_free(&b);
    }
}

/**
 * A phone does not call itself a computer, in any language.
 * @return (void)
 */
static void phone_said(void) {
    static const char whole_text[] = "This computer is in no network";

    static const struct {
        const char *tag, *said;
    } all[] = {{"en", "This phone is in no network"},
               {"hi", "यह फ़ोन"},
               {"es", "Este teléfono"},
               {"de", "Dieses Telefon"},
               {"fr", "Ce téléphone"},
               {"pt", "Este celular"},
               {"ja", "このスマートフォン"},
               {"ar", "هذا الهاتف"}};

    words_for_phone(true);
    for (size_t i = 0; i < ARRAY_LEN(all); i++) {
        words_use(str_c(all[i].tag));
        CHECK(strstr(tr(whole_text), all[i].said) != NULL);
    }
    words_use(S("en"));
    const char* many =
        trn(2, "%zu copy on this computer, %.*s", "%zu copies on this computer, %.*s");
    CHECK_STR(str_c(many), S("%zu copies on this phone, %.*s"));
    words_for_phone(false);
    CHECK_STR(str_c(tr(whole_text)), str_c(whole_text));
}

/**
 * Run all tests.
 * @return (int)
 */
int main(void) {
    rows_fit();
    plurals_fit();
    chosen();
    found();
    numbers();
    phone_said();
    TEST_DONE();
}
