#include "autofill.h"
#include <openssl/crypto.h>
#include <stdio.h>
#include <stdlib.h>

/**
 * Tell whether digits can be the number of a card: by their number, and by the last one, which is
 * made of the others.
 * @param d (Str)
 * @return (bool)
 */
bool card_valid(Str d) {
    int sum = 0;
    if (d.n < 12 || d.n > 19)
        return false;
    for (size_t i = 0; i < d.n; i++) {
        int v = d.p[d.n - 1 - i] - '0';
        if (v < 0 || v > 9)
            return false;
        v *= i % 2 ? 2 : 1;
        sum += v > 9 ? v - 9 : v;
    }
    return sum % 10 == 0 && *d.p != '0';
}

/**
 * Return whose card it is by its first digits.
 * @param d (Str)
 * @return (Str)
 */
Str card_brand(Str d) {
    static const struct {
        int from, to, digits;
        const char* name;
    } all[] = {{4, 4, 1, "Visa"},
               {51, 55, 2, "Mastercard"},
               {2221, 2720, 4, "Mastercard"},
               {34, 34, 2, "American Express"},
               {37, 37, 2, "American Express"},
               {6011, 6011, 4, "Discover"},
               {644, 659, 3, "Discover"},
               {3528, 3589, 4, "JCB"},
               {36, 36, 2, "Diners Club"},
               {38, 39, 2, "Diners Club"},
               {300, 305, 3, "Diners Club"},
               {62, 62, 2, "UnionPay"},
               {5018, 5018, 4, "Maestro"},
               {6304, 6304, 4, "Maestro"},
               {6759, 6763, 4, "Maestro"},
               {60, 60, 2, "RuPay"}};

    for (size_t i = 0; i < ARRAY_LEN(all); i++) {
        int v = 0;
        for (int k = 0; k < all[i].digits && (size_t)k < d.n; k++)
            v = v * 10 + (d.p[k] - '0');
        if (d.n >= (size_t)all[i].digits && v >= all[i].from && v <= all[i].to)
            return str_c(all[i].name);
    }
    return S("Card");
}

/**
 * Tell whether a name is written without a space, the family first.
 * @param s (Str)
 * @return (bool)
 */
static bool family_first(Str s) {
    const char* p = s.p;
    const u32 c   = s.n ? utf8_next(&p, s.p + s.n) : 0;
    return (c >= 0x3040 && c <= 0x9FFF) || (c >= 0xAC00 && c <= 0xD7A3);
}

/**
 * Write the whole name of a person.
 * @param s (const FillSet*)
 * @param a (Arena*)
 * @return (Str)
 */
static Str whole_name(const FillSet* s, Arena* a) {
    const char *given = s->f[SET_GIVEN], *family = s->f[SET_FAMILY];
    if (family_first(str_c(family)))
        return arena_printf(a, "%s%s", family, given);
    return arena_printf(a, "%s%s%s", given, *given && *family ? " " : "", family);
}

/**
 * Take the number of the house from a line: its first or last word, when that begins with a digit.
 * @param line (Str)
 * @param road (Str*) the others
 * @param house (Str*)
 * @return (void)
 */
static void split_line(Str line, Str* road, Str* house) {
    size_t a = 0, b = line.n;
    *road  = line;
    *house = S("");
    while (a < line.n && line.p[a] != ' ')
        a++;
    while (b && line.p[b - 1] != ' ')
        b--;
    if (a >= line.n || !b)
        return;
    if (ch_digit((u8)line.p[b])) {
        *house = str_sub(line, b, line.n);
        *road  = str_trim(str_sub(line, 0, b));
    } else if (ch_digit((u8)line.p[0])) {
        *house = str_sub(line, 0, a);
        *road  = str_trim(str_sub(line, a, line.n));
    }
}

/**
 * Write a set as the values that page_fill takes.
 * @param s (const FillSet*)
 * @param number (Str) the whole number of a card
 * @param a (Arena*) has what is made here
 * @param out (Str[FILL__N])
 * @return (void)
 */
void fill_values(const FillSet* s, Str number, Arena* a, Str out[FILL__N]) {
    static const u8 same[][2] = {
        {FILL_GIVEN, SET_GIVEN},   {FILL_FAMILY, SET_FAMILY},    {FILL_COMPANY, SET_COMPANY},
        {FILL_LINE1, SET_LINE1},   {FILL_LINE2, SET_LINE2},      {FILL_ZIP, SET_ZIP},
        {FILL_CITY, SET_CITY},     {FILL_REGION, SET_REGION},    {FILL_TEL, SET_TEL},
        {FILL_EMAIL, SET_EMAIL},   {FILL_CARD_NAME, SET_HOLDER}, {FILL_CARD_MONTH, SET_MONTH},
        {FILL_CARD_YEAR, SET_YEAR}};
    for (int i = 0; i < FILL__N; i++)
        out[i] = S("");
    for (size_t i = 0; i < ARRAY_LEN(same); i++)
        out[same[i][0]] = str_c(s->f[same[i][1]]);
    if (s->card) {
        out[FILL_CARD_NUMBER] = number;
        return;
    }
    Buf name       = {0};
    out[FILL_NAME] = whole_name(s, a);
    split_line(out[FILL_LINE1], &out[FILL_ROAD], &out[FILL_HOUSE]);
    if (habits_country_name(str_c(s->f[SET_COUNTRY]), &name)) {
        out[FILL_COUNTRY]      = str_c(s->f[SET_COUNTRY]);
        out[FILL_COUNTRY_NAME] = arena_str(a, buf_str(&name));
    } else
        out[FILL_COUNTRY_NAME] = str_c(s->f[SET_COUNTRY]);
    buf_free(&name);
}

/**
 * Read the numbers in a text: "03 / 27", "2027-03", "0327", "032027".
 * @param s (Str)
 * @param out (int[2])
 * @return (int) how many
 */
static int numbers(Str s, int out[2]) {
    int n = 0;
    for (size_t i = 0; i < s.n && n < 2;) {
        if (!ch_digit((u8)s.p[i])) {
            i++;
            continue;
        }
        const size_t a = i;
        for (out[n] = 0; i < s.n && i < a + 6 && ch_digit((u8)s.p[i]); i++)
            out[n] = out[n] * 10 + (s.p[i] - '0');
        if (!n && i - a == 4 && i == s.n) {
            out[1] = out[0] % 100;
            out[0] /= 100;
            return 2;
        }
        if (!n && i - a == 6 && i == s.n) {
            out[1] = out[0] % 10000;
            out[0] /= 10000;
            return 2;
        }
        n++;
    }
    return n;
}

/**
 * Take over a card that was sent.
 * @param s (const FillSent*)
 * @param out (FillDraft*)
 * @return (bool)
 */
static bool draft_card(const FillSent* s, FillDraft* out) {
    char digits[24];
    size_t n      = 0;
    const Str raw = s->values[FILL_CARD_NUMBER];
    int m = 0, y = 0, v[2];
    for (size_t i = 0; i < raw.n; i++) {
        if (ch_digit((u8)raw.p[i]) && n < sizeof digits)
            digits[n++] = raw.p[i];
        else if (raw.p[i] != ' ' && raw.p[i] != '-')
            return false;
    }
    if (n >= sizeof digits || !card_valid(str_n(digits, n)))
        return false;
    if (numbers(s->values[FILL_CARD_EXPIRY], v) == 2) {
        m = v[0] > 12 ? v[1] : v[0];
        y = v[0] > 12 ? v[0] : v[1];
    } else if (numbers(s->values[FILL_CARD_MONTH], v) && (m = v[0]) &&
               numbers(s->values[FILL_CARD_YEAR], v))
        y = v[0] == 20 ? 2000 + v[1] : v[0];
    y += y < 100 ? 2000 : 0;
    if (m < 1 || m > 12 || y < 2000 || y > 2099)
        return false;
    out->f[SET_NUMBER] = arena_str(&out->a, str_n(digits, n));
    out->f[SET_HOLDER] = arena_str(&out->a, s->values[FILL_CARD_NAME]);
    out->f[SET_MONTH]  = arena_printf(&out->a, "%02d", m);
    out->f[SET_YEAR]   = arena_printf(&out->a, "%d", y);
    return true;
}

/**
 * Take over the name and the street of an address that was sent.
 * @param s (const FillSent*)
 * @param out (FillDraft*)
 * @return (void)
 */
static void draft_who_where(const FillSent* s, FillDraft* out) {
    const Str *v = s->values, name = str_trim(v[FILL_NAME]);
    Arena* a = &out->a;
    if (v[FILL_GIVEN].n || v[FILL_FAMILY].n || !name.n) {
        out->f[SET_GIVEN]  = arena_str(a, v[FILL_GIVEN]);
        out->f[SET_FAMILY] = arena_str(a, v[FILL_FAMILY]);
    } else {
        size_t k = name.n;
        while (k && name.p[k - 1] != ' ')
            k--;
        out->f[SET_GIVEN]  = arena_str(a, str_trim(str_sub(name, 0, k)));
        out->f[SET_FAMILY] = arena_str(a, str_sub(name, k, name.n));
    }
    const Str line = v[FILL_LINE1].n ? v[FILL_LINE1] : v[FILL_STREET];
    size_t k       = 0;
    while (k < line.n && line.p[k] != '\n')
        k++;
    const Str first   = str_trim(str_sub(line, 0, k));
    out->f[SET_LINE1] = v[FILL_HOUSE].n ? arena_printf(a, STR_FMT " " STR_FMT, STR_ARG(first),
                                                       STR_ARG(v[FILL_HOUSE]))
                                        : arena_str(a, first);
    Str more = v[FILL_LINE2].n || k >= line.n ? v[FILL_LINE2] : str_sub(line, k + 1, line.n);
    more     = arena_str(a, str_trim(more));
    for (size_t i = 0; i < more.n; i++)
        if (more.p[i] == '\n' || more.p[i] == '\r')
            ((char*)more.p)[i] = ' ';
    out->f[SET_LINE2] = more;
}

/**
 * Turn what was sent into a set.
 * @param s (const FillSent*)
 * @param out (FillDraft*) free it with fill_draft_free
 * @return (bool) false: there is nothing to keep in it
 */
bool fill_draft(const FillSent* s, FillDraft* out) {
    static const u8 same[][2] = {{FILL_COMPANY, SET_COMPANY}, {FILL_ZIP, SET_ZIP},
                                 {FILL_CITY, SET_CITY},       {FILL_REGION, SET_REGION},
                                 {FILL_TEL, SET_TEL},         {FILL_EMAIL, SET_EMAIL}};
    *out                      = (FillDraft){0};
    for (int i = 0; i < SET__N; i++)
        out->f[i] = S("");
    if (s->card)
        return draft_card(s, out);
    for (size_t i = 0; i < ARRAY_LEN(same); i++)
        out->f[same[i][1]] = arena_str(&out->a, s->values[same[i][0]]);
    draft_who_where(s, out);
    const Str land =
        s->values[FILL_COUNTRY].n ? s->values[FILL_COUNTRY] : s->values[FILL_COUNTRY_NAME];
    char code[3];
    out->f[SET_COUNTRY] = arena_str(&out->a, habits_country_code(land, code) ? str_c(code) : land);
    return out->f[SET_LINE1].n && (out->f[SET_CITY].n || out->f[SET_ZIP].n) &&
           (out->f[SET_GIVEN].n || out->f[SET_FAMILY].n || out->f[SET_COMPANY].n);
}

/**
 * Free a draft, overwritten.
 * @param d (FillDraft*)
 * @return (void)
 */
void fill_draft_free(FillDraft* d) {
    for (int i = 0; i < SET__N; i++)
        if (d->f[i].n)
            OPENSSL_cleanse((char*)d->f[i].p, d->f[i].n);
    arena_free(&d->a);
    *d = (FillDraft){0};
}

/**
 * Compare a draft with what is kept. It goes with a set that has the same number, or in which
 * nothing is different but what one of them lacks.
 * @param d (const FillDraft*)
 * @param card (bool)
 * @param old (u32*) the number of that set, or 0
 * @return (bool) false: all of it is there already
 */
bool fill_is_news(const FillDraft* d, bool card, u32* old) {
    *old = 0;
    for (size_t i = 0; i < fills_count(card); i++) {
        const FillSet* s = fills_at(card, i);
        bool same = true, more = false;
        const Str number = d->f[SET_NUMBER];
        if (card) {
            Buf whole = {0};
            same      = str_ends(number, str_c(s->f[SET_NUMBER])) && fills_number(s->id, &whole) &&
                   str_eq(buf_str(&whole), number);
            secret_free(&whole);
        }
        for (int k = card ? SET_HOLDER : 0; k < (card ? SET__N : SET_CARD); k++) {
            const Str have = str_c(s->f[k]);
            if (!d->f[k].n || str_ieq(have, d->f[k]))
                continue;
            more = true;
            same &= card || !have.n;
        }
        if (same && !more)
            return false;
        if (same && !*old)
            *old = s->id;
    }
    return true;
}

/**
 * Append what a set is called in lists.
 * @param s (const FillSet*)
 * @param out (Buf*)
 * @return (void)
 */
void fill_title(const FillSet* s, Buf* out) {
    Arena a        = {0};
    const Str name = whole_name(s, &a);
    if (s->card)
        buf_printf(out, tr("%s ending in %s"), s->brand, s->f[SET_NUMBER]);
    else
        buf_puts(out, name.n ? name : str_c(*s->f[SET_COMPANY] ? s->f[SET_COMPANY] : "Address"));
    arena_free(&a);
}

/**
 * Append the parts of a set in one line, separated by commas.
 * @param s (const FillSet*)
 * @param kinds (u32) a bit for each FillKind that a form has; ~0: all
 * @param but (FillKind) one that is on show already
 * @param out (Buf*)
 * @return (void)
 */
void fill_detail(const FillSet* s, u32 kinds, FillKind but, Buf* out) {
    static const struct {
        u8 part;
        u32 with;
    } all[] = {{SET_COMPANY, 1u << FILL_COMPANY},
               {SET_LINE1, 1u << FILL_LINE1 | 1u << FILL_STREET},
               {SET_LINE2, 1u << FILL_LINE2 | 1u << FILL_STREET},
               {SET_ZIP, 1u << FILL_ZIP},
               {SET_CITY, 1u << FILL_CITY},
               {SET_REGION, 1u << FILL_REGION},
               {SET_COUNTRY, 1u << FILL_COUNTRY | 1u << FILL_COUNTRY_NAME},
               {SET_EMAIL, 1u << FILL_EMAIL},
               {SET_TEL, 1u << FILL_TEL}};

    const size_t n = out->n;
    if (s->card) {
        buf_printf(out, "%s%sexpires %s/%s", s->f[SET_HOLDER], *s->f[SET_HOLDER] ? ", " : "",
                   s->f[SET_MONTH], s->f[SET_YEAR]);
        return;
    }
    for (size_t i = 0; i < ARRAY_LEN(all); i++) {
        const char* v = s->f[all[i].part];
        if (!*v || !(kinds & all[i].with) || (all[i].with >> but & 1))
            continue;
        if (out->n > n)
            buf_puts(out, all[i].part == SET_CITY && *s->f[SET_ZIP] ? S(" ") : S(", "));
        if (all[i].part != SET_COUNTRY || !habits_country_name(str_c(v), out))
            buf_puts(out, str_c(v));
    }
}
