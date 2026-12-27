#include "vault.h"
#include "os.h"
#include <openssl/crypto.h>

#define REQUIRED_MAX 8
#define GROUP 6
#define TRIES 200

typedef struct CharSet {
    u64 low, high;
} CharSet;

typedef struct PassRules {
    CharSet required[REQUIRED_MAX], allowed;
    int nrequired, least, most, repeat;
} PassRules;

static const char lower[] = "abcdefghijklmnopqrstuvwxyz", upper[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ",
                  digits[] = "0123456789", symbols[] = "-_!@#$%&*+=?", alike[] = "Il1|O0o",
                  special[] = "-~!@#$%^&*_+=`|(){}[:;\"'<>,.?] ";

/**
 * Add a character to a set; others than ASCII are left out.
 * @param s (CharSet*)
 * @param c (char)
 * @return (void)
 */
static void set_add(CharSet* s, char c) {
    if (c < 32 || c > 126)
        return;
    if (c < 64)
        s->low |= 1ull << c;
    else
        s->high |= 1ull << (c - 64);
}

/**
 * Tell whether a character is in a set.
 * @param s (CharSet)
 * @param c (char)
 * @return (bool)
 */
static bool set_has(CharSet s, char c) {
    return c<0 ? false : c<64 ? s.low >> c & 1 : s.high>>(c - 64) & 1;
}

/**
 * Make a set of the characters of a string.
 * @param z (const char*)
 * @return (CharSet)
 */
static CharSet set_of(const char* z) {
    CharSet s = {0};
    for (; *z; z++)
        set_add(&s, *z);
    return s;
}

/**
 * Join two sets.
 * @param a (CharSet)
 * @param b (CharSet)
 * @return (CharSet)
 */
static CharSet set_or(CharSet a, CharSet b) { return (CharSet){a.low | b.low, a.high | b.high}; }

/**
 * Take the characters of b out of a.
 * @param a (CharSet)
 * @param b (CharSet)
 * @return (CharSet)
 */
static CharSet set_but(CharSet a, CharSet b) { return (CharSet){a.low & ~b.low, a.high & ~b.high}; }

/**
 * Return what is in both sets.
 * @param a (CharSet)
 * @param b (CharSet)
 * @return (CharSet)
 */
static CharSet set_and(CharSet a, CharSet b) { return (CharSet){a.low & b.low, a.high & b.high}; }

/**
 * Tell whether nothing is in a set.
 * @param s (CharSet)
 * @return (bool)
 */
static bool set_empty(CharSet s) { return !s.low && !s.high; }

/**
 * Return a random number below n, each as likely as the others.
 * @param n (u32) not 0
 * @return (u32)
 */
u32 random_below(u32 n) {
    u32 r;
    do
        os_random(&r, sizeof r);
    while (r < -n % n);
    return r % n;
}

/**
 * Pick a character of a set, each as likely as the others.
 * @param s (CharSet) not empty
 * @return (char)
 */
static char set_pick(CharSet s) {
    u32 n = random_below((u32)(__builtin_popcountll(s.low) + __builtin_popcountll(s.high)));
    for (int c = 32; c < 127; c++)
        if (set_has(s, (char)c) && n-- == 0)
            return (char)c;
    return 0;
}

/**
 * Read the classes of characters after "required:" or "allowed:": names, or [a list].
 * @param s (Str)
 * @return (CharSet)
 */
static CharSet read_classes(Str s) {
    CharSet out = {0};
    for (size_t i = 0; i < s.n;) {
        if (s.p[i] == '[') {
            for (i++; i < s.n && (s.p[i] != ']' || (i + 1 < s.n && s.p[i + 1] == ']')); i++)
                set_add(&out, s.p[i]);
            i++;
            continue;
        }
        size_t a = i;
        while (i < s.n && s.p[i] != ',' && s.p[i] != '[')
            i++;
        const Str name = str_trim(str_sub(s, a, i));
        if (str_ieq(name, S("lower")))
            out = set_or(out, set_of(lower));
        else if (str_ieq(name, S("upper")))
            out = set_or(out, set_of(upper));
        else if (str_ieq(name, S("digit")))
            out = set_or(out, set_of(digits));
        else if (str_ieq(name, S("special")))
            out = set_or(out, set_of(special));
        else if (str_ieq(name, S("ascii-printable")) || str_ieq(name, S("unicode")))
            out = set_or(out, (CharSet){~0ull, ~0ull >> 1});
        i += i < s.n && s.p[i] == ',';
    }
    return out;
}

/**
 * Read one rule.
 * @param r (PassRules*)
 * @param name (Str)
 * @param value (Str)
 * @return (void)
 */
static void read_rule(PassRules* r, Str name, Str value) {
    char z[16] = "";
    if (value.n < sizeof z)
        memcpy(z, value.p, value.n);
    const int number = CLAMP(atoi(z), 0, 10000);
    if (str_ieq(name, S("minlength")))
        r->least = MAX(r->least, number);
    else if (str_ieq(name, S("maxlength")))
        r->most = r->most ? MIN(r->most, number) : number;
    else if (str_ieq(name, S("max-consecutive")))
        r->repeat = r->repeat ? MIN(r->repeat, number) : number;
    else if (str_ieq(name, S("allowed")))
        r->allowed = set_or(r->allowed, read_classes(value));
    else if (str_ieq(name, S("required")) && r->nrequired < REQUIRED_MAX) {
        const CharSet s = read_classes(value);
        if (!set_empty(s))
            r->required[r->nrequired++] = s;
    }
}

/**
 * Read the text of a passwordrules attribute; what makes no sense is left out.
 * @param s (Str)
 * @param r (PassRules*)
 * @return (void)
 */
static void read_rules(Str s, PassRules* r) {
    for (size_t i = 0; i < s.n;) {
        size_t a = i, colon = 0;
        bool list = false;
        for (; i < s.n && (list || s.p[i] != ';'); i++) {
            if (s.p[i] == ':' && !colon)
                colon = i;
            if (s.p[i] == '[')
                list = true;
            else if (s.p[i] == ']')
                list = false;
        }
        if (colon)
            read_rule(r, str_trim(str_sub(s, a, colon)), str_trim(str_sub(s, colon + 1, i)));
        i++;
    }
}

/**
 * Take out of a set what is easily mistaken for something else, unless nothing would be left.
 * @param s (CharSet)
 * @return (CharSet)
 */
static CharSet clear(CharSet s) {
    const CharSet left = set_but(s, set_of(alike));
    return set_empty(left) ? s : left;
}

/**
 * Tell what the password is to be made of: the wishes, as far as the site takes them.
 * @param p (const GenPrefs*)
 * @param r (PassRules*) its required sets are filled in from the wishes when the site has none
 * @return (CharSet)
 */
static CharSet alphabet(const GenPrefs* p, PassRules* r) {
    const CharSet kinds[] = {set_of(lower), set_of(upper), set_of(digits), set_of(symbols)};
    CharSet wish = {0}, site = r->allowed;
    for (int i = 0; i < r->nrequired; i++)
        site = set_or(site, r->required[i]);
    const bool says = !set_empty(site);
    for (int i = 0; i < 4; i++) {
        const CharSet k = says ? set_and(kinds[i], site) : kinds[i];
        if (!((p->kinds ? p->kinds : GEN_ALL) >> i & 1) || set_empty(k))
            continue;
        wish = set_or(wish, k);
        if (r->nrequired < REQUIRED_MAX)
            r->required[r->nrequired++] = k;
    }
    for (int i = 0; i < r->nrequired; i++) {
        const CharSet mine = set_and(r->required[i], wish);
        if (set_empty(mine))
            wish = set_or(wish, r->required[i]);
        else
            r->required[i] = mine;
        if (p->readable)
            r->required[i] = clear(r->required[i]);
    }
    wish = set_empty(wish) ? site : wish;
    return p->readable ? clear(wish) : wish;
}

/**
 * Tell whether no character comes more often in a row than allowed.
 * @param s (Str)
 * @param most (int) 0: no limit
 * @return (bool)
 */
static bool calm(Str s, int most) {
    int n = 1;
    for (size_t i = 1; i < s.n; i++) {
        n = s.p[i] == s.p[i - 1] ? n + 1 : 1;
        if (most && n > most)
            return false;
    }
    return true;
}

/**
 * Make one password: one character of each set that is required, the rest of all, shuffled.
 * @param set (CharSet)
 * @param r (const PassRules*)
 * @param n (int)
 * @param groups (bool) hyphens and no other symbols, at regular places
 * @param out (char*) n characters
 * @return (void)
 */
static void draw(CharSet set, const PassRules* r, int n, bool groups, char* out) {
    int k = 0, letters = groups ? n - (n - 1) / (GROUP + 1) : n;
    char v[GEN_MOST];
    const CharSet hyphen = set_of("-"), signs = set_of(special);
    if (groups && !set_empty(set_but(set, signs)))
        set = set_but(set, signs);
    for (int i = 0; i < r->nrequired && k < letters; i++) {
        const CharSet need = r->required[i];
        if (!groups || set_empty(set_and(need, hyphen)))
            v[k++] = set_pick(need);
    }
    while (k < letters)
        v[k++] = set_pick(set);
    for (int i = letters - 1; i > 0; i--) {
        const int j  = (int)random_below((u32)i + 1);
        const char c = v[i];
        v[i]         = v[j];
        v[j]         = c;
    }
    for (int i = 0, from = 0; i < n; i++)
        out[i] = groups && i % (GROUP + 1) == GROUP && i + 1 < n ? '-' : v[from++];
}

/**
 * Append a new password.
 * @param p (const GenPrefs*) the wishes of the user
 * @param rules (Str) the passwordrules of the field, or empty
 * @param least (int) its minlength, 0 for none
 * @param most (int) its maxlength, 0 for none
 * @param out (Buf*)
 * @return (void)
 */
void pass_generate(const GenPrefs* p, Str rules, int least, int most, Buf* out) {
    PassRules r = {.least = least, .most = most};
    read_rules(rules, &r);
    const CharSet set = alphabet(p, &r);
    int n             = CLAMP(p->length, GEN_LEAST, GEN_MOST);
    n                 = MIN(MAX(n, r.least), GEN_MOST);
    if (r.most)
        n = MIN(n, r.most);
    n                 = MAX(n, 1);
    const bool groups = p->readable && n > 2 * GROUP && set_has(set, '-');
    char v[GEN_MOST];
    for (int i = 0; i < TRIES; i++) {
        draw(set, &r, n, groups, v);
        if (calm(str_n(v, (size_t)n), r.repeat))
            break;
    }
    buf_put(out, v, (size_t)n);
    OPENSSL_cleanse(v, sizeof v);
}
