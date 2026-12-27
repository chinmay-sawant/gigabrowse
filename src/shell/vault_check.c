#include "vault.h"
#include <math.h>

static const char* const known[] = {
    "password", "qwerty",    "admin",    "welcome",   "iloveyou", "monkey",    "dragon",
    "letmein",  "football",  "baseball", "sunshine",  "princess", "master",    "shadow",
    "superman", "michael",   "ashley",   "bailey",    "passw0rd", "charlie",   "donald",
    "trustno1", "hello",     "freedom",  "whatever",  "jordan",   "harley",    "hunter",
    "ranger",   "buster",    "thomas",   "robert",    "soccer",   "batman",    "andrew",
    "tigger",   "killer",    "pepper",   "jennifer",  "joshua",   "maggie",    "george",
    "summer",   "winter",    "spring",   "autumn",    "computer", "internet",  "secret",
    "test",     "guest",     "login",    "root",      "changeme", "default",   "access",
    "flower",   "cookie",    "cheese",   "chocolate", "orange",   "banana",    "purple",
    "silver",   "golden",    "matrix",   "pokemon",   "starwars", "liverpool", "chelsea",
    "arsenal",  "barcelona", "jessica",  "daniel",    "matthew",  "nicole",    "amanda",
    "samsung",  "google",    "apple",    "london",    "berlin",   "paris",     "india",
    "krishna",  "ganesh",    "mustang",  "ferrari",   "mercedes", "porsche",   "yankees",
    "lakers",   "eagles",    "steelers", "cowboys",   "family",   "forever",   "friends",
    "loveme",   "lovely",    "love",     "angel",     "baby",     "god",       "jesus",
    "blink182", "naruto",    "zxcvbn",   "asdfgh",    "asdf",     "pass",      "user",
    "home",     "work",      "money",    "music",     "guitar",   "rock",      "star",
    "monday",   "friday",    "january",  "august",    "october",  "december",  "november",
    "march",    "april",     "july",     "june",      "may",      "abc",
};

static const char* const rows[] = {"qwertyuiop", "asdfghjkl",  "zxcvbnm",         "1234567890",
                                   "qwertzuiop", "azertyuiop", "1qaz2wsx3edc4rfv"};

/**
 * Return the letter that a character stands for in a password: a small one.
 * @param c (char)
 * @return (char)
 */
static char plain(char c) {
    static const char from[] = "@4310$5!7", to[] = "aaeiossit";
    const char* p = c ? strchr(from, c) : NULL;
    return p ? to[p - from] : (char)ch_lower(c);
}

/**
 * Count how much of the start of s is the start of a word, with the usual replacements.
 * @param s (Str)
 * @param word (Str)
 * @return (size_t)
 */
static size_t shared(Str s, Str word) {
    size_t n = 0;
    while (n < s.n && n < word.n &&
           (ch_lower(s.p[n]) == ch_lower(word.p[n]) || plain(s.p[n]) == ch_lower(word.p[n])))
        n++;
    return n;
}

/**
 * Find the longest known word at the start of s.
 * @param s (Str)
 * @param bits (f64*) what it counts
 * @return (size_t) its length, 0 for none
 */
static size_t word_at(Str s, f64* bits) {
    size_t best = 0;
    for (size_t i = 0; i < ARRAY_LEN(known); i++) {
        const Str w = str_c(known[i]);
        if (w.n > best && shared(s, w) == w.n) {
            best  = w.n;
            *bits = log2((f64)i + 2) + 1;
        }
    }
    return best;
}

/**
 * Measure a run at the start of s: abcd, 4321, aaaa, or keys side by side.
 * @param s (Str)
 * @param bits (f64*) what it counts
 * @return (size_t) its length, 0 for less than three characters
 */
static size_t run_at(Str s, f64* bits) {
    size_t best = 0;
    for (int step = -1; step <= 1; step++) {
        size_t n = 1;
        while (n < s.n && s.p[n] == s.p[n - 1] + step)
            n++;
        best = MAX(best, n);
    }
    for (size_t i = 0; i < ARRAY_LEN(rows); i++) {
        const Str row = str_c(rows[i]);
        for (size_t at = 0; at + 3 <= row.n; at++) {
            size_t n = 0;
            while (n < s.n && at + n < row.n && ch_lower(s.p[n]) == row.p[at + n])
                n++;
            best = MAX(best, n);
        }
    }
    *bits = 5 + log2((f64)MAX(best, (size_t)1));
    return best >= 3 ? best : 0;
}

/**
 * Find a name at the start of s that the guesser knows: a part of the account or of the site.
 * @param s (Str)
 * @param of (Str)
 * @return (size_t) its length, 0 for less than four characters
 */
static size_t name_at(Str s, Str of) {
    size_t best = 0;
    for (size_t i = 0; i + 4 <= MIN(of.n, (size_t)200); i++)
        if (i == 0 || !(ch_alpha(of.p[i - 1]) || ch_digit(of.p[i - 1])))
            best = MAX(best, shared(s, str_sub(of, i, of.n)));
    return best >= 4 ? best : 0;
}

/**
 * Tell whether s begins with a year of our time.
 * @param s (Str)
 * @return (bool)
 */
static bool year_at(Str s) {
    return s.n >= 4 && ch_digit(s.p[2]) && ch_digit(s.p[3]) &&
           (str_starts(s, S("19")) || str_starts(s, S("20")));
}

/**
 * Return the guesses that one more character is worth, given the kinds that the password has.
 * @param s (Str) the password
 * @return (f64) bits
 */
static f64 per_character(Str s) {
    bool low = false, up = false, digit = false, other = false;
    for (size_t i = 0; i < s.n; i++) {
        low |= s.p[i] >= 'a' && s.p[i] <= 'z';
        up |= s.p[i] >= 'A' && s.p[i] <= 'Z';
        digit |= ch_digit(s.p[i]);
        other |= !ch_alpha(s.p[i]) && !ch_digit(s.p[i]);
    }
    return log2(MAX(2, low * 26 + up * 26 + digit * 10 + other * 20));
}

/**
 * Estimate how many guesses a password takes.
 * @param pass (Str)
 * @param user (Str) of the account
 * @param host (Str) of the site
 * @return (f64) as a power of two
 */
f64 pass_bits(Str pass, Str user, Str host) {
    enum { LOOK = 128 };

    const Str s    = str_sub(pass, 0, LOOK);
    const f64 each = per_character(s);
    f64 sum        = 0;
    for (size_t i = 0; i < s.n;) {
        const Str left = str_sub(s, i, s.n);
        f64 word = 0, run = 0, cost = each;
        size_t n = 1, k = word_at(left, &word);
        if (k > n) {
            n    = k;
            cost = word;
        }
        if ((k = run_at(left, &run)) > n) {
            n    = k;
            cost = run;
        }
        if ((k = MAX(name_at(left, user), name_at(left, host))) > n) {
            n    = k;
            cost = 3;
        }
        if (n < 4 && year_at(left)) {
            n    = 4;
            cost = 7;
        }
        sum += MIN(cost, each * (f64)n);
        i += n;
    }
    return sum;
}
