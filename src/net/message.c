#include "message.h"
#include "message_words.h"
#include "internal.h"
#include "unicode.h"
#include <stdio.h>

#define TEXT_MOST 6000
#define FOUND_MOST 64
#define GROUPS_MOST 24
#define FAR_BEFORE 170
#define FAR_AFTER 60
#define NOT_BEFORE 24
#define ENOUGH 8
#define AHEAD 4

enum { IS_UPPER = 1, IS_LINK = 2, ENDS_CODE = 4, STARTS_CODE = 8, ENDS_OTHER = 16, TAKEN = 32 };

typedef struct Flat {
    u32* c;
    u8* is;
    int n;
} Flat;

typedef struct Found {
    char code[MESSAGE_CODE_MOST + 1];
    int a, b;
    bool strict;
    int points;
    bool called;
} Found;

typedef struct Search {
    Flat t;
    Found f[FOUND_MOST];
    int n;
    bool full;
} Search;

/**
 * Return a digit of any script as ASCII, and other characters as they are.
 * @param c (u32)
 * @return (u32)
 */
static u32 plain_digit(u32 c) {
    static const u32 zeros[] = {0x660, 0x6F0, 0x966, 0x9E6, 0xA66, 0xAE6,  0xB66, 0xBE6,
                                0xC66, 0xCE6, 0xD66, 0xE50, 0xED0, 0x1040, 0x17E0};
    for (size_t i = 0; i < ARRAY_LEN(zeros); i++)
        if (c >= zeros[i] && c <= zeros[i] + 9)
            return '0' + c - zeros[i];
    return c;
}

/**
 * Tell whether a character is not to be seen: joiners, marks of direction, soft hyphens.
 * @param c (u32)
 * @return (bool)
 */
static bool unseen(u32 c) {
    return c == 0xAD || c == 0x61C || (c >= 0x200B && c <= 0x200F) ||
           (c >= 0x202A && c <= 0x202E) || (c >= 0x2060 && c <= 0x2069) || c == 0xFEFF ||
           (c >= 0xFE00 && c <= 0xFE0F);
}

/**
 * Return a character in its simple form, with a capital as it is.
 * @param c (u32)
 * @return (u32)
 */
static u32 plain(u32 c) {
    if (c < 0x80)
        return c == '\r' ? '\n' : c == '\t' ? ' ' : c;
    if (c == 0x2028 || c == 0x2029 || c == 0x85)
        return '\n';
    if (uc_white_space(c))
        return ' ';
    if ((c >= 0x2010 && c <= 0x2015) || c == 0x2212)
        return '-';
    if (c == 0x3002)
        return '.';
    if (c == 0xFF0C)
        return 0x3001;
    if (c >= 0xFF01 && c <= 0xFF5E)
        return c - 0xFEE0;
    return plain_digit(c);
}

/**
 * Make a text simple.
 * @param s (Str)
 * @param a (Arena*)
 * @param t (Flat*)
 * @return (bool) false when it is too long
 */
static bool flatten(Str s, Arena* a, Flat* t) {
    if (s.n > TEXT_MOST * 4)
        return false;
    *t = (Flat){arena_array(a, u32, s.n + 1), arena_array(a, u8, s.n + 1), 0};
    for (const char *p = s.p, *end = s.p + s.n; p < end;) {
        const u32 raw = utf8_next(&p, end);
        if (unseen(raw))
            continue;
        const u32 c = plain(raw), low = uc_simple_lower(c);
        t->is[t->n]  = low != c ? IS_UPPER : 0;
        t->c[t->n++] = low;
    }
    return t->n <= TEXT_MOST;
}

/**
 * Return the character at a place, 0 outside of the text.
 * @param t (const Flat*)
 * @param i (int)
 * @return (u32)
 */
static u32 at(const Flat* t, int i) { return i >= 0 && i < t->n ? t->c[i] : 0; }

/**
 * Tell whether a character is a digit.
 * @param c (u32)
 * @return (bool)
 */
static bool digit(u32 c) { return c >= '0' && c <= '9'; }

/**
 * Tell whether a character is a small ASCII letter.
 * @param c (u32)
 * @return (bool)
 */
static bool latin(u32 c) { return c >= 'a' && c <= 'z'; }

/**
 * Tell whether a character is a letter or digit of ASCII.
 * @param c (u32)
 * @return (bool)
 */
static bool in_word(u32 c) { return digit(c) || latin(c); }

/**
 * Tell whether a character goes on a word of a script that puts spaces between words.
 * @param c (u32)
 * @return (bool)
 */
static bool letter(u32 c) {
    return latin(c) || (c >= 0xC0 && c < 0x2000 && c != 0xD7 && c != 0xF7 && c != 0x60C);
}

/**
 * Tell how many characters a word of the lists covers at a place, 0 when it is not there.
 * @param t (const Flat*)
 * @param i (int)
 * @param w (const char*) UTF-8 in small letters
 * @return (int)
 */
static int word_at(const Flat* t, int i, const char* w) {
    int k = 0;
    for (const char* end = w + strlen(w); w < end; k++)
        if (utf8_next(&w, end) != at(t, i + k))
            return 0;
    return k;
}

/**
 * Tell how long the longest word of a list is that stands at a place.
 * @param t (const Flat*)
 * @param i (int)
 * @param list (const char* const*) up to NULL. A word is whole but for "~" before or after it
 * @return (int) 0: none
 */
static int longest(const Flat* t, int i, const char* const* list) {
    int best = 0;
    for (; *list; list++) {
        const char* w     = *list;
        const bool before = *w == '~';
        char word[64];
        size_t n         = strlen(w += before);
        const bool after = n && w[n - 1] == '~';
        n -= after;
        memcpy(word, w, MIN(n, sizeof word - 1));
        word[MIN(n, sizeof word - 1)] = 0;
        const int k                   = word_at(t, i, word);
        if (k > best && (before || !letter(at(t, i - 1)) || !letter(at(t, i))) &&
            (after || !letter(at(t, i + k)) || !letter(at(t, i + k - 1))))
            best = k;
    }
    return best;
}

/**
 * Mark the words for codes and those for other numbers. "promo code" is one for others.
 * @param t (Flat*)
 * @return (void)
 */
static void mark_words(Flat* t) {
    for (int i = 0; i < t->n; i++) {
        int k = t->is[i] & TAKEN ? 0 : longest(t, i, words_other);
        if (k && longest(t, i, words_code) > k)
            k = 0;
        for (int j = i; j < i + k; j++)
            t->is[j] |= TAKEN;
        if (k)
            t->is[i + k - 1] |= ENDS_OTHER;
    }
    for (int i = 0; i < t->n; i++) {
        const int k = longest(t, i, words_code);
        if (k && !(t->is[i] & TAKEN) && !(t->is[i + k - 1] & TAKEN)) {
            t->is[i] |= STARTS_CODE;
            t->is[i + k - 1] |= ENDS_CODE;
        }
    }
}

/**
 * Tell whether an address begins or goes on at a place: "://", a name and a path, or "@" in a word.
 * @param t (const Flat*)
 * @param i (int)
 * @return (bool)
 */
static bool link_sign(const Flat* t, int i) {
    if (at(t, i) == ':' && at(t, i + 1) == '/' && at(t, i + 2) == '/')
        return true;
    if (at(t, i) == '@')
        return in_word(at(t, i - 1)) && in_word(at(t, i + 1));
    if (at(t, i) != '.' || !latin(at(t, i + 1)) || !latin(at(t, i + 2)))
        return false;
    int j = i + 1, k = i - 1;
    while (in_word(at(t, j)) || at(t, j) == '.' || at(t, j) == '-')
        j++;
    while (digit(at(t, k)))
        k--;
    return at(t, j) == '/' && latin(at(t, k));
}

/**
 * Mark addresses of pages and of mail: numbers in them are no codes.
 * @param t (Flat*)
 * @return (void)
 */
static void mark_links(Flat* t) {
    for (int i = 0; i < t->n; i++) {
        if (!link_sign(t, i))
            continue;
        while (i > 0 && (in_word(at(t, i - 1)) || at(t, i - 1) == '.' || at(t, i - 1) == '-'))
            i--;
        for (; i < t->n && t->c[i] > ' ' && t->c[i] < 0x7F; i++)
            t->is[i] |= IS_LINK;
    }
}

/**
 * Take a number, or a word with digits, as one that may be the code.
 * @param s (Search*)
 * @param a (int)
 * @param b (int)
 * @param dashes (bool) they belong to it
 * @param strict (bool)
 * @return (void)
 */
static void found(Search* s, int a, int b, bool dashes, bool strict) {
    Found f = {.a = a, .b = b, .strict = strict};
    int n   = 0;
    for (int i = a; i < b; i++) {
        const u32 c = s->t.c[i];
        if (!in_word(c) && !(dashes && c == '-'))
            continue;
        if (n == MESSAGE_CODE_MOST)
            return;
        f.code[n++] = (char)(s->t.is[i] & IS_UPPER ? c - 32 : c);
    }
    if (s->n < FOUND_MOST)
        s->f[s->n++] = f;
    else
        s->full = true;
}

/**
 * Tell whether a number is part of a larger one: an amount, a time, a date, a masked card.
 * @param t (const Flat*)
 * @param a (int)
 * @param b (int)
 * @return (bool)
 */
static bool in_larger(const Flat* t, int a, int b) {
    const u32 c = at(t, a - 1), d = at(t, b);
    if (c == '+' || (d == '+' && in_word(at(t, b + 1))) || c == '*' || c == 0x2022 || c == 0xB7 ||
        c == 0x25CF || c == '_' || d == '*' || d == '%' || c == '&' || t->is[a] & IS_LINK)
        return true;
    if ((c == '.' || c == ',' || c == ':' || c == '/' || c == '\'') && digit(at(t, a - 2)))
        return true;
    return (d == '.' || d == ',' || d == ':' || d == '/' || d == '\'') && digit(at(t, b + 1));
}

/**
 * Tell whether a word of a list stands next to a number, with one space between at most.
 * @param t (const Flat*)
 * @param a (int) of the number
 * @param b (int)
 * @param before (bool)
 * @param list (const char* const*)
 * @return (bool)
 */
static bool beside(const Flat* t, int a, int b, bool before, const char* const* list) {
    if (!before) {
        b += at(t, b) == ' ' || at(t, b) == '-';
        return longest(t, b, list) > 0;
    }
    int end = a - (at(t, a - 1) == ' ');
    end -= end < a && at(t, end - 1) == '.';
    end -= end == a && at(t, end - 1) == '.' && letter(at(t, end - 2));
    for (int i = MAX(0, end - 12); i < end; i++)
        if (longest(t, i, list) == end - i)
            return true;
    return false;
}

/**
 * Read the number of so many digits at a place.
 * @param t (const Flat*)
 * @param a (int)
 * @param n (int)
 * @return (int)
 */
static int value(const Flat* t, int a, int n) {
    int v = 0;
    for (int i = 0; i < n; i++)
        v = v * 10 + (int)(at(t, a + i) - '0');
    return v;
}

typedef struct Group {
    int a, n;
    bool dash;
} Group;

/**
 * Tell whether three groups with dashes are a date: 27-12-2026, 2026-12-27, 27-12-26.
 * @param t (const Flat*)
 * @param g (const Group*)
 * @param n (int)
 * @return (bool)
 */
static bool is_date(const Flat* t, const Group* g, int n) {
    if (n != 3 || g[0].n > 4 || g[1].n > 2 || g[2].n > 4)
        return false;
    const int a = value(t, g[0].a, g[0].n), b = value(t, g[1].a, g[1].n),
              c          = value(t, g[2].a, g[2].n);
    const bool day_first = a >= 1 && a <= 31 && b >= 1 && b <= 31 && (a <= 12 || b <= 12);
    return (g[0].n == 4 && b <= 12 && c <= 31) || (day_first && (g[2].n == 4 || g[2].n == 2));
}

/**
 * Take groups of digits that belong together as one number when they can be a code.
 * @param s (Search*)
 * @param g (const Group*)
 * @param n (int)
 * @return (bool) false: they are of different lengths, or too many
 */
static bool as_one(Search* s, const Group* g, int n) {
    int sum = 0;
    for (int i = 0; i < n; i++) {
        if (g[i].n != g[0].n)
            return false;
        sum += g[i].n;
    }
    if (sum < 4 || sum > 8)
        return false;
    const int end = g[n - 1].a + g[n - 1].n;
    if (!in_larger(&s->t, g[0].a, end))
        found(s, g[0].a, end, false, false);
    return true;
}

/**
 * Take what may be a code out of groups of digits with single spaces or dashes between them.
 * @param s (Search*)
 * @param g (const Group*)
 * @param n (int)
 * @return (void)
 */
static void take_groups(Search* s, const Group* g, int n) {
    const u32 before = at(&s->t, g[0].a - 1);
    int sum = 0, most = 0;
    bool dashes = false;
    if (before == '+' || (before == '(' && at(&s->t, g[0].a - 2) == '+'))
        return;
    for (int i = 0; i < n; i++) {
        sum += g[i].n;
        most = MAX(most, g[i].n);
        dashes |= g[i].dash;
    }
    if (!dashes && (as_one(s, g, n) || (sum >= 9 && most < 6)))
        return;
    for (int i = 0, j; i < n; i = j) {
        for (j = i + 1; j < n && g[j].dash; j++) {
        }
        if (!is_date(&s->t, g + i, j - i))
            as_one(s, g + i, j - i);
    }
}

/**
 * Read groups of digits, each a word of its own, and take what may be a code out of them.
 * @param s (Search*)
 * @param i (int) the first digit
 * @return (int) the end
 */
static int read_digits(Search* s, int i) {
    const Flat* t = &s->t;
    Group g[GROUPS_MOST];
    int n = 0;
    for (;;) {
        const int a = i;
        while (digit(at(t, i)))
            i++;
        if (latin(at(t, i))) {
            i = a;
            break;
        }
        if (n < GROUPS_MOST)
            g[n++] = (Group){a, i - a, a > 0 && t->c[a - 1] == '-'};
        const u32 c = at(t, i);
        if ((c != ' ' && c != '-') || !digit(at(t, i + 1)))
            break;
        i++;
    }
    if (n)
        g[0].dash = false;
    if (n && n < GROUPS_MOST)
        take_groups(s, g, n);
    return i;
}

typedef struct Made {
    int digits, letters, uppers, first;
} Made;

/**
 * Count what is in a word of ASCII.
 * @param t (const Flat*)
 * @param a (int)
 * @param b (int)
 * @return (Made)
 */
static Made made_of(const Flat* t, int a, int b) {
    Made m = {0};
    for (int i = a; i < b; i++) {
        m.digits += digit(t->c[i]);
        m.letters += latin(t->c[i]);
        m.uppers += (t->is[i] & IS_UPPER) != 0;
        m.first += !m.digits;
    }
    return m;
}

/**
 * Return the end of a word of ASCII.
 * @param t (const Flat*)
 * @param i (int)
 * @return (int)
 */
static int word_end(const Flat* t, int i) {
    while (in_word(at(t, i)))
        i++;
    return i;
}

/**
 * Tell whether a word is a card with its first digits hidden, as in XX1234, or like 24X7.
 * @param t (const Flat*)
 * @param a (int)
 * @param b (int)
 * @param m (Made)
 * @return (bool)
 */
static bool masked(const Flat* t, int a, int b, Made m) {
    int x = 0;
    for (int i = a; i < b; i++)
        x += t->c[i] == 'x';
    return x == m.letters && (x > 1 || t->c[a] == 'x' || b - a <= 5);
}

/**
 * Read two words with a dash between them, and take them when they may be a code: G-482913 is the
 * code of G, ABC-123 is one as it is.
 * @param s (Search*)
 * @param a (int)
 * @param b (int) the dash
 * @return (int) the end
 */
static int read_pair(Search* s, int a, int b) {
    const Flat* t = &s->t;
    const int c = word_end(t, b + 1), n = b - a;
    const Made m = made_of(t, a, b), k = made_of(t, b + 1, c);
    const bool caps = m.uppers == m.letters && k.uppers == k.letters && at(t, c) != '-' &&
                      at(t, a - 1) != '-' && !masked(t, a, b, m);
    if (caps && !m.digits && n <= 3 && !k.letters && k.digits >= 4 && k.digits <= 8 &&
        !in_larger(t, b + 1, c)) {
        found(s, b + 1, c, false, false);
        s->f[s->n - 1].a = a;
        return c;
    }
    if (caps && c - b - 1 == n && n >= 3 && n <= 5) {
        found(s, a, c, true, true);
        return c;
    }
    return m.letters && !m.digits ? b : c;
}

/**
 * Read a word that has letters, and take it when it may be a code: X7K9P2.
 * @param s (Search*)
 * @param a (int)
 * @return (int) the end
 */
static int read_word(Search* s, int a) {
    const Flat* t = &s->t;
    const int b   = word_end(t, a);
    const Made m  = made_of(t, a, b);
    if (t->is[a] & IS_LINK)
        return b;
    if (at(t, b) == '-' && in_word(at(t, b + 1)))
        return read_pair(s, a, b);
    const bool mixed = m.digits && m.letters && b - a >= 4 && b - a <= 10;
    if (mixed && !masked(t, a, b, m) && !in_larger(t, a, b) &&
        !(m.first >= 2 && longest(t, a, words_money) == m.first))
        found(s, a, b, false, true);
    return b;
}

/**
 * Find all that may be a code.
 * @param s (Search*)
 * @return (void)
 */
static void find_all(Search* s) {
    for (int i = 0; i < s->t.n;) {
        const u32 c = s->t.c[i];
        if (!in_word(c)) {
            i++;
            continue;
        }
        const int end = digit(c) ? read_digits(s, i) : i;
        i             = end > i ? end : read_word(s, i);
    }
}

/**
 * Tell whether a sentence ends at a place.
 * @param t (const Flat*)
 * @param i (int)
 * @return (bool)
 */
static bool sentence_ends(const Flat* t, int i) {
    const u32 c = at(t, i), next = at(t, i + 1);
    return c == '\n' || c == '!' || c == '?' || c == 0x964 ||
           (c == '.' && (next == ' ' || next == '\n' || next > 0x7F));
}

/**
 * Go back over what may stand between "code" and the code: spaces, signs, "is".
 * @param t (const Flat*)
 * @param i (int) the first character of the code
 * @param is (bool*) such a word stands there
 * @return (int) the end of what is before
 */
static int before_glue(const Flat* t, int i, bool* is) {
    *is = false;
    for (bool more = true; more;) {
        more = false;
        while (i > 0 && !letter(t->c[i - 1]) && !digit(t->c[i - 1]) && t->c[i - 1] < 0x3040 &&
               t->c[i - 1] != '.' && t->c[i - 1] != '!' && t->c[i - 1] != '?')
            i--;
        for (int k = 1; k <= 12 && k <= i && !*is; k++)
            if (longest(t, i - k, words_is) == k) {
                i -= k;
                *is = more = true;
            }
    }
    return i;
}

/**
 * Give points for a word for codes before a number: the nearer the better.
 * @param t (const Flat*)
 * @param f (const Found*)
 * @param is (bool) "is" stands right before the number
 * @param own (bool) it has a line of its own: what is between does not count
 * @param away (int*) how far that word is, or a large number
 * @return (int)
 */
static int before(const Flat* t, const Found* f, bool is, bool own, int* away) {
    int stops = 0, numbers = 0;
    *away = INT32_MAX;
    for (int i = f->a - 1; i >= 0 && f->a - i < FAR_BEFORE; i--) {
        if (t->is[i] & ENDS_CODE) {
            *away = f->a - i;
            return own  ? 6
                   : is ? MAX(0, 12 - *away / 24 - 3 * stops)
                        : MAX(0, 12 - *away / 8 - 3 * stops - 6 * MIN(numbers, 1));
        }
        stops += sentence_ends(t, i);
        numbers += digit(t->c[i]) && !digit(at(t, i - 1)) && !letter(at(t, i - 1));
    }
    return 0;
}

/**
 * Give points for a word for codes after a number.
 * @param t (const Flat*)
 * @param f (const Found*)
 * @return (int)
 */
static int after(const Flat* t, const Found* f) {
    int stops = 0, numbers = 0;
    for (int i = f->b; i < t->n && i - f->b < FAR_AFTER; i++) {
        if (t->is[i] & STARTS_CODE)
            return MAX(0, 9 - (i - f->b) / 12 - 4 * stops - 6 * MIN(numbers, 1));
        stops += sentence_ends(t, i);
        numbers += digit(t->c[i]) && !digit(at(t, i - 1)) && !letter(at(t, i - 1));
    }
    return 0;
}

/**
 * Tell whether the words before a number say that it is another one, as "card ending" does.
 * @param t (const Flat*)
 * @param f (const Found*)
 * @param code (int) how far a word for codes is
 * @return (bool)
 */
static bool of_other(const Flat* t, const Found* f, int code) {
    for (int i = f->a - 1; i >= 0 && f->a - i <= MIN(NOT_BEFORE, code); i--) {
        if (digit(t->c[i]) || sentence_ends(t, i))
            return false;
        if (t->is[i] & ENDS_OTHER)
            return true;
    }
    return false;
}

/**
 * Tell whether nothing else is on the line of a number, as in mail.
 * @param t (const Flat*)
 * @param f (const Found*)
 * @return (bool)
 */
static bool own_line(const Flat* t, const Found* f) {
    int a = f->a - 1, b = f->b;
    while (at(t, a) == ' ')
        a--;
    while (at(t, b) == ' ')
        b++;
    return (a < 0 || t->c[a] == '\n') && (b >= t->n || t->c[b] == '\n');
}

/**
 * Tell whether a word has no small letters.
 * @param z (const char*)
 * @return (bool)
 */
static bool all_caps(const char* z) {
    while (*z && !latin((u8)*z))
        z++;
    return !*z;
}

/**
 * Give a number its points.
 * @param t (const Flat*)
 * @param f (Found*)
 * @return (void)
 */
static void judge(const Flat* t, Found* f) {
    static const int by_length[] = {[4] = 2, [5] = 2, [6] = 4, [7] = 1, [8] = 2};
    const size_t n               = strlen(f->code);
    const bool own               = own_line(t, f) && all_caps(f->code);
    int away;
    bool is;
    const int glue = before_glue(t, f->a, &is);
    const int b = before(t, f, is, own, &away), a = after(t, f);
    const bool led = (glue > 0 && t->is[glue - 1] & ENDS_CODE) || (b > 0 && own);
    f->called      = b > 0 || a > 0;
    f->points      = MAX(a, b) + (led ? 6 : 0) + (is ? 3 : 0) +
                (!f->strict && n < ARRAY_LEN(by_length) ? by_length[n] : 0);
    if (f->strict && !led && a < 7)
        f->points = 0;
    if (beside(t, f->a, f->b, true, words_money) || beside(t, f->a, f->b, false, words_money) ||
        beside(t, f->a, f->b, false, words_time) || beside(t, f->a, f->b, false, words_ending) ||
        (n == 4 && beside(t, f->a, f->b, true, words_month)))
        f->points = 0;
    if (!led && of_other(t, f, away))
        f->points = 0;
    if (n == 4 && !led && (!memcmp(f->code, "19", 2) || !memcmp(f->code, "20", 2)))
        f->points -= 4;
}

/**
 * Tell whether nothing but a code is in the text.
 * @param t (const Flat*)
 * @param f (const Found*)
 * @return (bool)
 */
static bool alone(const Flat* t, const Found* f) {
    for (int i = 0; i < t->n; i++)
        if ((i < f->a || i >= f->b) && (letter(t->c[i]) || t->c[i] >= 0x2000 || digit(t->c[i])))
            return false;
    return true;
}

/**
 * Tell whether two numbers stand in a list: then neither is the code.
 * @param t (const Flat*)
 * @param f (const Found*)
 * @param g (const Found*)
 * @return (bool)
 */
static bool listed(const Flat* t, const Found* f, const Found* g) {
    if (f->a > g->a)
        return listed(t, g, f);
    for (int i = f->b; i < g->a; i++)
        if (letter(t->c[i]) || digit(t->c[i]) || t->c[i] >= 0x3040)
            return false;
    return strlen(f->code) == strlen(g->code) && strcmp(f->code, g->code);
}

/**
 * Choose the one number that is the code.
 * @param s (Search*)
 * @return (const Found*) NULL: none, or it is not clear which
 */
static const Found* choose(Search* s) {
    const Found *best = NULL, *next = NULL;
    int some = 0;
    for (int i = 0; i < s->n; i++) {
        Found* f = &s->f[i];
        judge(&s->t, f);
        some += f->points > 0;
        if (!best || f->points > best->points) {
            next = best && strcmp(best->code, f->code) ? best : next;
            best = f;
        } else if (strcmp(best->code, f->code) && (!next || f->points > next->points))
            next = f;
    }
    if (!best || s->full)
        return NULL;
    for (int i = 0; i < s->n; i++)
        if (&s->f[i] != best && listed(&s->t, best, &s->f[i]))
            return NULL;
    if (s->n == 1 && !best->strict && alone(&s->t, best))
        return best;
    if (!best->called)
        return some == 1 && best->points >= 4 ? best : NULL;
    return best->points >= ENOUGH && (!next || best->points - next->points >= AHEAD) ? best : NULL;
}

/**
 * Take the word after a sign off the front of a line.
 * @param line (Str*)
 * @param sign (char)
 * @param out (char*)
 * @param cap (size_t)
 * @return (bool)
 */
static bool signed_word(Str* line, char sign, char* out, size_t cap) {
    size_t n = 1;
    if (!line->n || line->p[0] != sign)
        return false;
    while (n < line->n && !ch_ws(line->p[n]))
        n++;
    if (n == 1 || n > cap)
        return false;
    memcpy(out, line->p + 1, n - 1);
    out[n - 1] = 0;
    *line      = str_trim(str_sub(*line, n, line->n));
    return true;
}

/**
 * Read a last line such as "@example.com #482913" or "@shop.example #482913 @bank.example".
 * @param text (Str)
 * @param out (MessageCode*)
 * @return (bool)
 */
static bool bound(Str text, MessageCode* out) {
    MessageCode m = {.called = true};
    text          = str_trim(text);
    size_t a      = text.n;
    while (a > 0 && text.p[a - 1] != '\n' && text.p[a - 1] != '\r')
        a--;
    Str line = str_sub(text, a, text.n);
    if (!signed_word(&line, '@', m.host, sizeof m.host) ||
        !signed_word(&line, '#', m.code, sizeof m.code))
        return false;
    for (const char* c = m.code; *c; c++)
        if (!ch_digit(*c) && !ch_alpha(*c) && *c != '-')
            return false;
    signed_word(&line, '@', m.frame, sizeof m.frame);
    *out = m;
    return true;
}

/**
 * Tell whether an address belongs to the site of a host.
 * @param url (Str)
 * @param host (const char*)
 * @return (bool)
 */
static bool of_site(Str url, const char* host) {
    char full[MESSAGE_HOST + 10];
    Url a, b;
    snprintf(full, sizeof full, "https://%s/", host);
    if (!url_parse(url, NULL, &a))
        return false;
    const bool ok = url_parse(str_c(full), NULL, &b);
    const bool is = ok && url_near(&a, &b);
    if (ok)
        url_free(&b);
    url_free(&a);
    return is;
}

/**
 * Tell whether a code is for a page.
 * @param m (const MessageCode*)
 * @param page (Str) the origin of the document with the field
 * @param top (Str) the address of the tab
 * @return (bool)
 */
bool message_code_for(const MessageCode* m, Str page, Str top) {
    return !*m->host || (of_site(top, m->host) && of_site(page, *m->frame ? m->frame : m->host));
}

/**
 * Find the one-time code in a message.
 * @param text (Str)
 * @param out (MessageCode*)
 * @return (bool) false when there is none, or it is not clear which it is
 */
bool message_code(Str text, MessageCode* out) {
    *out = (MessageCode){0};
    if (bound(text, out))
        return true;
    Arena a         = {0};
    Search* s       = arena_new(&a, Search);
    const Found* is = NULL;
    if (flatten(text, &a, &s->t)) {
        mark_words(&s->t);
        mark_links(&s->t);
        find_all(s);
        is = choose(s);
    }
    if (is) {
        memcpy(out->code, is->code, sizeof out->code);
        out->called = is->called;
    }
    arena_free(&a);
    return is != NULL;
}

/**
 * Tell whether a character is of a script that is written without spaces.
 * @param c (u32)
 * @return (bool)
 */
static bool spaceless(u32 c) { return (c >= 0x3040 && c < 0xE000) || (c >= 0xE00 && c < 0xE80); }

/**
 * Tell where an address ends that begins a text.
 * @param s (Str)
 * @param close (bool) letters of a script without spaces stand before it, so they end it, too
 * @return (size_t)
 */
static size_t link_end(Str s, bool close) {
    const char *p = s.p, *end = s.p + s.n;
    int open = 0;
    while (p < end) {
        const char* q = p;
        const u32 c   = utf8_next(&q, end);
        if (c <= ' ' || strchr("<>\"`{}|\\^", (int)(c < 0x80 ? c : 'a')) || uc_white_space(c) ||
            unseen(c) || (c >= 0x2018 && c <= 0x201F) || c == 0xAB || c == 0xBB ||
            (c >= 0x3000 && c < 0x3040) || c >= 0xFF00 || (close && spaceless(c)))
            break;
        open += c == '(' ? 1 : c == ')' ? -1 : 0;
        if (open < 0)
            break;
        p = q;
    }
    while (p > s.p && strchr(".,;:!?'*_]", p[-1]))
        p--;
    return (size_t)(p - s.p);
}

/**
 * Tell whether a name of a host and a path stand at a place, as in "t.co/abc", or "www.".
 * @param s (Str)
 * @return (bool)
 */
static bool bare_link(Str s) {
    size_t n = 0;
    while (n < s.n && (ch_digit(s.p[n]) || ch_alpha(s.p[n]) || s.p[n] == '.' || s.p[n] == '-'))
        n++;
    const Str host = str_sub(s, 0, n);
    ptrdiff_t dot  = (ptrdiff_t)n - 1;
    while (dot >= 0 && s.p[dot] != '.')
        dot--;
    const size_t tld = n - (size_t)(dot + 1);
    if (dot <= 0 || tld < 2 || !psl_listed(host) || !psl_registrable_domain(host).n)
        return false;
    return (n > 4 && str_ieq(str_sub(s, 0, 4), S("www."))) || (n < s.n && s.p[n] == '/');
}

/**
 * Tell whether an address of the web begins a text.
 * @param s (Str)
 * @return (bool)
 */
static bool link_begins(Str s) {
    const size_t n = str_ieq(str_sub(s, 0, 8), S("https://"))  ? 8
                     : str_ieq(str_sub(s, 0, 7), S("http://")) ? 7
                                                               : 0;
    return n ? n < s.n && (u8)s.p[n] > ' ' && !strchr("/.:?#", s.p[n]) : bare_link(s);
}

/**
 * Find the one link in a text. The same one twice counts once.
 * @param text (Str)
 * @param link (Str*) a part of text
 * @return (bool) false when there is none, or there are several
 */
bool message_link(Str text, Str* link) {
    *link = (Str){0};
    if (text.n > TEXT_MOST * 4)
        return false;
    u32 last = ' ';
    for (const char *p = text.p, *end = text.p + text.n; p < end;) {
        const Str rest    = str_n(p, (size_t)(end - p));
        const bool begins = !(last < 0x80 && (ch_digit((int)last) || ch_alpha((int)last) ||
                                              strchr("@./-_%=&", (int)last)));
        if (begins && link_begins(rest)) {
            const Str one = str_sub(rest, 0, link_end(rest, spaceless(last)));
            if (link->n && !str_eq(*link, one)) {
                *link = (Str){0};
                return false;
            }
            *link = one;
            p += MAX(one.n, 1);
            last = 'a';
        } else
            last = utf8_next(&p, end);
    }
    return link->n > 0;
}
