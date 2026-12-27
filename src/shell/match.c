#include "match.h"
#include "shell.h"
#include "unicode.h"

enum { SKIP = 16 };

/**
 * Return a character beyond ASCII in lower case and without accents; 0 for a mark on its own.
 * @param cp (u32)
 * @return (u32)
 */
static u32 fold_cp(u32 cp) {
    u32 parts[4];
    if (uc_is_combining(cp))
        return 0;
    bool has_marks = cp < 0x2000 || (cp >= 0x3040 && cp < 0x3100);
    if (has_marks && uc_decompose(cp, parts) > 1)
        cp = parts[0];
    return uc_simple_fold(cp);
}

/**
 * Append a text in lower case and without accents, so that equal letters are equal bytes.
 * @param s (Str)
 * @param out (Buf*)
 * @return (void)
 */
void words_fold(Str s, Buf* out) {
    for (const char *p = s.p, *e = s.p + s.n; p < e;) {
        if (!(*p & 0x80)) {
            buf_reserve(out, (size_t)(e - p));
            char *to = out->p + out->n, *at = to;
            while (p < e && !(*p & 0x80))
                *at++ = (char)ch_lower(*p++);
            out->n += (size_t)(at - to);
            continue;
        }
        u32 cp = fold_cp(utf8_next(&p, e));
        if (cp)
            buf_put_cp(out, cp);
    }
}

/**
 * Tell whether every byte of a text is ASCII.
 * @param s (Str)
 * @return (bool)
 */
static bool is_ascii(Str s) {
    u8 any = 0;
    for (size_t i = 0; i < s.n; i++)
        any |= (u8)s.p[i];
    return any < 0x80;
}

/**
 * Add the pairs of a text.
 * @param p (Pairs*)
 * @param s (Str)
 * @return (void)
 */
static void add_pairs(Pairs* p, Str s) {
    u32 last = s.n ? (u8)ch_lower(s.p[0]) : 0;
    for (size_t i = 1; i < s.n; i++) {
        u32 c = (u8)ch_lower(s.p[i]), bit = (last * 257 + c) * 0x9e3779b1u >> 24;
        p->bits[bit >> 6] |= 1ull << (bit & 63);
        last = c;
    }
}

/**
 * Split what was typed into folded words.
 * @param q (Words*) written over
 * @param typed (Str)
 * @return (void)
 */
void words_parse(Words* q, Str typed) {
    *q = (Words){0};
    words_fold(str_sub(typed, 0, 1000), &q->text);
    Str s = buf_str(&q->text);
    for (size_t i = 0; i < s.n && q->n < WORDS_MAX;) {
        while (i < s.n && ch_ws(s.p[i]))
            i++;
        size_t a = i;
        while (i < s.n && !ch_ws(s.p[i]))
            i++;
        Str w = str_sub(s, a, i);
        if (w.n > 5 && str_starts(w, S("site:")))
            q->site = str_sub(w, str_starts(w, S("site:www.")) ? 9 : 5, w.n);
        else if (w.n) {
            q->w[q->n++] = w;
            add_pairs(&q->pairs, w);
        }
    }
}

/**
 * Free what words_parse made.
 * @param q (Words*)
 * @return (void)
 */
void words_free(Words* q) {
    buf_free(&q->text);
    buf_free(&q->scratch);
    buf_free(&q->decoded);
    *q = (Words){0};
}

/**
 * Tell whether a byte belongs to a word: a letter, a digit, or part of a character beyond ASCII.
 * @param c (char)
 * @return (bool)
 */
static bool in_word(char c) { return ch_alpha(c) || ch_digit(c) || (c & 0x80); }

/**
 * Skip the stretches of a text where a word cannot begin, by its first two bytes. The inner loop is
 * one that compilers turn into vector instructions.
 * @param s (Str)
 * @param w (Str) of two bytes or more
 * @param i (size_t)
 * @return (size_t) i or later
 */
static size_t skip(Str s, Str w, size_t i) {
    const u8 a = (u8)w.p[0] | 0x20, b = (u8)w.p[1] | 0x20;
    for (; i + SKIP < s.n; i += SKIP) {
        const u8* p = (const u8*)s.p + i;
        u8 any      = 0;
        for (int k = 0; k < SKIP; k++)
            any |= (u8)(((p[k] | 0x20) == a) & ((p[k + 1] | 0x20) == b));
        if (any)
            break;
    }
    return i;
}

/**
 * Find a folded word in a text from an offset on, in any case.
 * @param s (Str)
 * @param w (Str) not empty
 * @param from (size_t)
 * @return (ptrdiff_t) -1 when it is not there
 */
static ptrdiff_t find(Str s, Str w, size_t from) {
    for (size_t i = from; i + w.n <= s.n; i++) {
        if (w.n > 1 && (i - from) % SKIP == 0)
            i = skip(s, w, i);
        size_t k = 0;
        while (i + k < s.n && k < w.n && ch_lower(s.p[i + k]) == w.p[k])
            k++;
        if (k == w.n)
            return (ptrdiff_t)i;
    }
    return -1;
}

/**
 * Tell how well a word is found in a text.
 * @param s (Str)
 * @param w (Str)
 * @return (int) 0 not at all, 1 inside a word, 2 where one begins, 3 as a whole word
 */
static int quality(Str s, Str w) {
    int best = 0, enough = w.n > 1 ? 3 : 2;
    for (ptrdiff_t i = find(s, w, 0); i >= 0 && best < enough; i = find(s, w, (size_t)i + 1)) {
        size_t a = (size_t)i, b = a + w.n;
        bool begins = !a || !in_word(s.p[a - 1]) || !in_word(w.p[0]);
        bool ends   = b == s.n || !in_word(s.p[b]);
        best        = MAX(best, begins ? 2 + ends : 1);
    }
    return best;
}

/**
 * Tell whether a host is a site or one of its subdomains.
 * @param host (Str)
 * @param site (Str) folded
 * @return (bool)
 */
static bool of_site(Str host, Str site) {
    if (host.n < site.n || !str_ieq(str_sub(host, host.n - site.n, host.n), site))
        return false;
    return host.n == site.n || host.p[host.n - site.n - 1] == '.';
}

/**
 * Rate the words in a title and the parts of an address.
 * @param q (const Words*)
 * @param title (Str)
 * @param host (Str)
 * @param rest (Str)
 * @return (f32) as words_score
 */
static f32 rate(const Words* q, Str title, Str host, Str rest) {
    static const f32 in_title[] = {0, 3, 8, 10}, in_host[] = {0, 4, 9, 10},
                     in_rest[] = {0, 1, 4, 5};
    f32 sum                    = 0;
    for (int i = 0; i < q->n; i++) {
        f32 r = in_title[quality(title, q->w[i])];
        if (r < 8)
            r = MAX(r, in_host[quality(host, q->w[i])]);
        if (r < 5)
            r = MAX(r, in_rest[quality(rest, q->w[i])]);
        if (r <= 0)
            return 0;
        sum += r;
    }
    return q->n ? sum / (f32)q->n : 1;
}

/**
 * Rate how well a page fits what was typed.
 * @param q (Words*)
 * @param title (Str)
 * @param url (Str)
 * @return (f32) 0 when it does not
 */
f32 words_score(Words* q, Str title, Str url) {
    bool plain = is_ascii(title), spelled = !plain || str_find_ch(url, '%') >= 0;
    for (int i = 0; i < q->n && !spelled; i++)
        if (q->w[i].n > 1 && find(title, q->w[i], 0) < 0 && find(url, q->w[i], 0) < 0)
            return 0;
    UrlDisplay u = omni_display(url);
    if (q->site.n && !of_site(u.host, q->site))
        return 0;
    f32 r = plain ? rate(q, title, u.host, u.rest) : 0;
    if (r > 0 || !spelled)
        return r;
    q->scratch.n = 0;
    words_fold(title, &q->scratch);
    size_t cut   = q->scratch.n;
    q->decoded.n = 0;
    url_percent_decode(u.rest, &q->decoded);
    words_fold(buf_str(&q->decoded), &q->scratch);
    Str all = buf_str(&q->scratch);
    return rate(q, str_sub(all, 0, cut), u.host, str_sub(all, cut, all.n));
}

/**
 * Tell from the pairs of letters of a page whether it can fit what was typed.
 * @param q (Words*)
 * @param have (Pairs*) of the page; found here the first time
 * @param title (const char*)
 * @param url (const char*)
 * @return (bool)
 */
bool words_may(Words* q, Pairs* have, const char* title, const char* url) {
    if (!have->bits[0]) {
        Str u        = str_c(url);
        q->scratch.n = 0;
        words_fold(str_c(title), &q->scratch);
        add_pairs(have, buf_str(&q->scratch));
        add_pairs(have, u);
        if (str_find_ch(u, '%') >= 0) {
            q->scratch.n = q->decoded.n = 0;
            url_percent_decode(u, &q->decoded);
            words_fold(buf_str(&q->decoded), &q->scratch);
            add_pairs(have, buf_str(&q->scratch));
        }
        have->bits[0] |= 1;
    }
    for (int i = 0; i < 4; i++)
        if (q->pairs.bits[i] & ~have->bits[i])
            return false;
    return true;
}

/**
 * Tell whether a text goes on with a folded word, and where the word ends, its last marks included.
 * @param s (Str)
 * @param i (size_t)
 * @param w (Str)
 * @param end (size_t*)
 * @return (bool)
 */
static bool folds_to(Str s, size_t i, Str w, size_t* end) {
    const char *p = s.p + i, *e = s.p + s.n, *q = w.p, *qe = w.p + w.n;
    for (bool first = true; q < qe; first = false) {
        if (p >= e)
            return false;
        u32 cp = utf8_next(&p, e);
        cp     = cp < 0x80 ? (u32)ch_lower((int)cp) : fold_cp(cp);
        if (cp ? cp != utf8_next(&q, qe) : first)
            return false;
    }
    for (const char* next = p; next < e && uc_is_combining(utf8_next(&next, e));)
        p = next;
    *end = (size_t)(p - s.p);
    return true;
}

/**
 * Find a word in a text as it is written, with its accents.
 * @param s (Str)
 * @param w (Str) folded
 * @param from (size_t)
 * @param end (size_t*)
 * @return (ptrdiff_t) -1 when it is not there
 */
static ptrdiff_t find_written(Str s, Str w, size_t from, size_t* end) {
    if (is_ascii(s)) {
        ptrdiff_t at = find(s, w, from);
        *end         = (size_t)at + w.n;
        return at;
    }
    for (const char* p = s.p + from; p < s.p + s.n; utf8_next(&p, s.p + s.n))
        if (folds_to(s, (size_t)(p - s.p), w, end))
            return p - s.p;
    return -1;
}

/**
 * Find the next stretch of a text that is one of the words, for marking it.
 * @param q (const Words*)
 * @param s (Str)
 * @param from (size_t)
 * @param a (size_t*)
 * @param b (size_t*)
 * @return (bool)
 */
bool words_next(const Words* q, Str s, size_t from, size_t* a, size_t* b) {
    ptrdiff_t first = -1;
    for (int i = 0; i < q->n; i++) {
        size_t end   = 0;
        ptrdiff_t at = find_written(s, q->w[i], from, &end);
        if (at < 0 || (first >= 0 && at > first) || (at == first && *b >= end))
            continue;
        first = at;
        *a    = (size_t)at;
        *b    = end;
    }
    return first >= 0;
}
