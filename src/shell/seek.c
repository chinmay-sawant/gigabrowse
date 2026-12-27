#include "seek.h"

enum { SOURCES_MAX = 4, TYPO_LETTERS = 24, INITIALS_MAX = 6 };

static const f32 RISK = 5;

static const f32 WHOLE = 90, BEGINS = 80, WITHIN = 50, TYPO = 40, GAPS = 30, INITIALS = 74,
                 OTHER = 104;

/**
 * Append a text without its spaces and signs.
 * @param s (Str) folded
 * @param out (Buf*)
 * @return (void)
 */
static void join(Str s, Buf* out) {
    for (size_t i = 0; i < s.n; i++)
        if (ch_alpha(s.p[i]) || ch_digit(s.p[i]) || s.p[i] & 0x80)
            buf_putc(out, s.p[i]);
}

/**
 * Get what was typed ready for comparing.
 * @param q (Seek*) written over; end it with seek_end
 * @param typed (Str)
 * @return (void)
 */
void seek_begin(Seek* q, Str typed) {
    *q    = (Seek){0};
    typed = str_cut(str_trim(typed), 200);
    words_parse(&q->words, typed);
    words_fold(typed, &q->whole);
    q->all = buf_str(&q->whole);
    join(q->all, &q->joined);
}

/**
 * Free what seek_begin made.
 * @param q (Seek*)
 * @return (void)
 */
void seek_end(Seek* q) {
    words_free(&q->words);
    buf_free(&q->whole);
    buf_free(&q->joined);
    buf_free(&q->a);
    buf_free(&q->b);
    buf_free(&q->c);
}

/**
 * Tell whether a byte belongs to a word.
 * @param c (char)
 * @return (bool)
 */
static bool in_word(char c) { return ch_alpha(c) || ch_digit(c) || c & 0x80; }

/**
 * Return the next word of a text.
 * @param s (Str)
 * @param at (size_t*) where to look; moves behind the word
 * @return (Str) empty at the end
 */
static Str next_word(Str s, size_t* at) {
    while (*at < s.n && !in_word(s.p[*at]))
        (*at)++;
    const size_t a = *at;
    while (*at < s.n && in_word(s.p[*at]))
        (*at)++;
    return str_sub(s, a, *at);
}

/**
 * Count the letters to add, leave out, change or swap with their neighbour until one text is the
 * beginning of another.
 * @param q (Str) what was typed
 * @param t (Str)
 * @param most (int) more than that is as good as nothing
 * @return (int) up to most + 1
 */
static int typos(Str q, Str t, int most) {
    int row[3][TYPO_LETTERS + 1];
    const int n = (int)q.n, m = (int)MIN(t.n, q.n + (size_t)most);
    if (n > TYPO_LETTERS || m > TYPO_LETTERS)
        return most + 1;
    for (int j = 0; j <= m; j++)
        row[0][j] = j;
    int best = n;
    for (int i = 1; i <= n; i++) {
        int *now = row[i % 3], *last = row[(i + 2) % 3], *before = row[(i + 1) % 3];
        now[0]    = i;
        int least = i;
        for (int j = 1; j <= m; j++) {
            const bool same = q.p[i - 1] == t.p[j - 1];
            now[j]          = MIN(MIN(last[j], now[j - 1]) + 1, last[j - 1] + !same);
            if (i > 1 && j > 1 && q.p[i - 1] == t.p[j - 2] && q.p[i - 2] == t.p[j - 1])
                now[j] = MIN(now[j], before[j - 2] + 1);
            least = MIN(least, now[j]);
        }
        if (least > most)
            return most + 1;
        best = least;
    }
    return best;
}

/**
 * Rate a word with a typing error or two. The first letter has to be right, or swapped with the
 * second: people get that one right, and without it "dark" is as good as "mark".
 * @param q (Str)
 * @param t (Str) a word, or a title without its spaces
 * @return (f32) 0 when it is something else
 */
static f32 typo_fit(Str q, Str t) {
    const int most = q.n < 4 ? 0 : q.n < 8 ? 1 : 2;
    if (!most || t.n < 3)
        return 0;
    if (q.p[0] != t.p[0] && !(q.p[0] == t.p[1] && q.p[1] == t.p[0]))
        return 0;
    const int d = typos(q, t, most);
    return d > most ? 0 : TYPO - 5 * (f32)(d - 1);
}

/**
 * Rate a typed word by the best of the words of a text.
 * @param q (Str) not empty
 * @param s (Str) folded
 * @param step (f32) taken off for each word before that one, up to five
 * @return (f32) 0 to WHOLE
 */
static f32 word_fit(Str q, Str s, f32 step) {
    f32 best = 0, before = 0;
    size_t at = 0;
    for (Str t; (t = next_word(s, &at)).n;) {
        f32 r = 0;
        if (str_eq(t, q))
            r = WHOLE;
        else if (str_starts(t, q))
            r = BEGINS + 6 * (f32)q.n / (f32)t.n;
        else if (q.p[0] & 0x80 && str_find(t, q) >= 0)
            r = BEGINS;
        else if (q.n > 2 && str_find(t, q) >= 0)
            r = WITHIN;
        else
            r = typo_fit(q, t);
        best   = MAX(best, r > 0 ? r - before : 0);
        before = MIN(before + step, 5 * step);
    }
    return best;
}

/**
 * Tell whether a word is one that people leave out or add without meaning anything by it.
 * @param w (Str) folded
 * @return (bool)
 */
static bool is_filler(Str w) {
    static const char fillers[] = " a an the this my to of on in for all and please ";
    char t[12];
    if (w.n > sizeof t - 3)
        return false;
    t[0] = ' ';
    memcpy(t + 1, w.p, w.n);
    t[w.n + 1] = ' ';
    t[w.n + 2] = 0;
    return strstr(fillers, t) != NULL;
}

/**
 * Rate initials: "ct" for "Close Tab", also without the small words of a title.
 * @param q (Str) typed, without spaces
 * @param s (Str) folded
 * @return (f32)
 */
static f32 initials_fit(Str q, Str s) {
    char all[24], few[24];
    size_t n = 0, k = 0, at = 0;
    if (q.n < 2 || q.n > INITIALS_MAX)
        return 0;
    for (Str t; (t = next_word(s, &at)).n && n < sizeof all;) {
        all[n++] = t.p[0];
        if (!is_filler(t))
            few[k++] = t.p[0];
    }
    if (n < 2)
        return 0;
    if (str_eq(str_n(all, n), q) || str_eq(str_n(few, k), q))
        return INITIALS;
    return str_starts(str_n(all, n), q) || str_starts(str_n(few, k), q) ? INITIALS - 4 : 0;
}

/**
 * Rate a title whose letters are there in order, with others between them: "nwtb".
 * @param q (Str) typed, without spaces
 * @param t (Str) the title, without spaces
 * @return (f32)
 */
static f32 gaps_fit(Str q, Str t) {
    if (q.n < 3 || !t.n || t.p[0] != q.p[0])
        return 0;
    size_t i = 0, k = 0;
    for (; i < t.n && k < q.n; i++)
        k += t.p[i] == q.p[k];
    return k == q.n && i <= q.n * 5 / 2 ? GAPS : 0;
}

/**
 * Rate a folded text by the words that were typed, in any order.
 * @param q (const Seek*)
 * @param s (Str)
 * @param also (Str) folded other words, which count a little less
 * @return (f32) 0 when one of them is missing
 */
static f32 words_fit(const Seek* q, Str s, Str also) {
    f32 sum = 0;
    int n   = 0;
    for (int i = 0; i < q->words.n; i++) {
        const Str w = q->words.w[i];
        const f32 r = MAX(word_fit(w, s, .8f), w.n > 2 ? word_fit(w, also, 0) - 6 : 0);
        if (r <= 0 && is_filler(w))
            continue;
        if (r <= 0)
            return 0;
        sum += r;
        n++;
    }
    return n ? sum / (f32)n : 0;
}

/**
 * Tell whether what was typed is one of several other words for something.
 * @param all (Str) folded
 * @param also (Str) folded, with commas between them
 * @return (bool)
 */
static bool is_one_of(Str all, Str also) {
    for (size_t a = 0, b; a < also.n; a = b + 1) {
        for (b = a; b < also.n && also.p[b] != ',';)
            b++;
        if (str_eq(str_trim(str_sub(also, a, b)), all))
            return true;
    }
    return false;
}

/**
 * Rate how well a title, or other words for it, fit what was typed.
 * @param q (Seek*)
 * @param title (Str)
 * @param also (Str) with commas between them; may be empty
 * @return (f32) 0 when they do not, SEEK_BEST at most
 */
f32 seek_fit(Seek* q, Str title, Str also) {
    if (!q->all.n)
        return 1;
    q->a.n = q->b.n = q->c.n = 0;
    words_fold(title, &q->a);
    words_fold(also, &q->b);
    const Str s = buf_str(&q->a), other = buf_str(&q->b), typed = buf_str(&q->joined);
    join(s, &q->c);
    const Str joined = buf_str(&q->c);
    if (str_eq(s, q->all) || (typed.n && str_eq(joined, typed)))
        return SEEK_BEST;
    if (is_one_of(q->all, other))
        return OTHER;
    f32 r = words_fit(q, s, other);
    if (r > 0 && str_starts(s, q->all))
        r += 12;
    if (r < SEEK_SURE && typed.n) {
        r = MAX(r, initials_fit(typed, s));
        r = MAX(r, typed.n > 3 && str_starts(joined, typed) ? BEGINS : 0);
        r = MAX(r, typo_fit(typed, joined));
        r = MAX(r, gaps_fit(typed, joined));
    }
    return r;
}

/**
 * Rate a page or a tab. Typing errors do not count here: among thousands of pages everything is
 * nearly something else.
 * @param q (Seek*)
 * @param title (Str)
 * @param url (Str)
 * @return (f32)
 */
f32 seek_page_fit(Seek* q, Str title, Str url) {
    const f32 r = words_score(&q->words, title, url);
    if (r <= 0 || !q->all.n)
        return r > 0 ? 1 : 0;
    return 28 + 6 * r + (str_ieq(title, q->all) ? 25 : 0);
}

/**
 * Copy a row with its texts.
 * @param r (const SeekRow*)
 * @return (SeekRow) for seek_row_free
 */
SeekRow seek_copy(const SeekRow* r) {
    SeekRow to = *r;
    to.title   = str_dupz(str_cut(str_c(r->title ? r->title : ""), 400));
    to.note    = str_dupz(str_cut(str_c(r->note ? r->note : ""), 400));
    to.says    = str_dupz(str_cut(str_c(r->says ? r->says : ""), 100));
    to.url     = str_dupz(str_c(r->url ? r->url : ""));
    return to;
}

/**
 * Free the texts of a row.
 * @param r (SeekRow*)
 * @return (void)
 */
void seek_row_free(SeekRow* r) {
    free((char*)r->title);
    free((char*)r->note);
    free((char*)r->says);
    free((char*)r->url);
}

/**
 * Append a find, with texts of its own.
 * @param l (SeekList*)
 * @param r (SeekRow) nothing happens when its score is 0
 * @return (void)
 */
void seek_add(SeekList* l, SeekRow r) {
    if (r.score <= 0)
        return;
    r       = seek_copy(&r);
    r.order = (int)l->rows.n;
    vec_push(&l->rows, r);
}

/**
 * Empty a list and keep its room for the next letter.
 * @param l (SeekList*)
 * @return (void)
 */
void seek_clear(SeekList* l) {
    for (size_t i = 0; i < l->rows.n; i++)
        seek_row_free(&l->rows.p[i]);
    l->rows.n = 0;
}

/**
 * Free a list.
 * @param l (SeekList*)
 * @return (void)
 */
void seek_free(SeekList* l) {
    seek_clear(l);
    vec_free(&l->rows);
}

/**
 * Order rows by group, then by score, then as they
 * came.
 * @param x (const void*)
 * @param y (const void*)
 * @return (int)
 */
static int by_rank(const void* x, const void* y) {
    const SeekRow *a = x, *b = y;
    if (a->group != b->group)
        return a->group < b->group ? -1 : 1;
    const f32 x_fit = a->score - (a->risky ? RISK : 0), y_fit = b->score - (b->risky ? RISK : 0);
    if (x_fit != y_fit)
        return x_fit > y_fit ? -1 : 1;
    return a->order < b->order ? -1 : a->order > b->order;
}

/**
 * Tell whether a group stays at the end whatever its rows are worth.
 * @param g (int)
 * @return (bool)
 */
static bool stays_last(int g) { return g == SEEK_WEB || g == SEEK_RISKY; }

/**
 * Put the rows in order: group by group, those near the best find first, in each the best first.
 * Loose finds are left out where their group has a better one.
 * @param l (SeekList*)
 * @param most (int) rows of a group
 * @return (void)
 */
void seek_sort(SeekList* l, int most) {
    f32 best[SEEK__N] = {0}, top = 0;
    int have[SEEK__N] = {0};
    for (size_t i = 0; i < l->rows.n; i++) {
        SeekRow* r = &l->rows.p[i];
        if (r->risky && r->score < SEEK_SURE)
            r->group = SEEK_RISKY;
        best[r->group] = MAX(best[r->group], r->score);
        if (!stays_last(r->group))
            top = MAX(top, r->score);
    }
    qsort(l->rows.p, l->rows.n, sizeof *l->rows.p, by_rank);
    SeekList out = {0};
    for (int near = 1; near >= 0; near--)
        for (size_t i = 0; i < l->rows.n; i++) {
            SeekRow* r  = &l->rows.p[i];
            const int g = r->group;
            if ((!stays_last(g) && best[g] >= top - SEEK_GAP) != near)
                continue;
            if ((r->score < SEEK_FAIR && best[g] >= SEEK_SURE) || have[g]++ >= most ||
                (g == SEEK_RISKY && top >= SEEK_FAIR)) {
                seek_row_free(r);
                continue;
            }
            vec_push(&out.rows, *r);
        }
    vec_free(&l->rows);
    *l = out;
}

static SeekSource g_sources[SOURCES_MAX];

/**
 * Have a part of the browser asked for finds of its own from now on.
 * @param find (SeekSource)
 * @return (void)
 */
void seek_source(SeekSource find) {
    for (int i = 0; i < SOURCES_MAX; i++)
        if (!g_sources[i] || g_sources[i] == find) {
            g_sources[i] = find;
            return;
        }
}

/**
 * Ask all of them.
 * @param q (Seek*)
 * @param out (SeekList*)
 * @return (void)
 */
void seek_sources(Seek* q, SeekList* out) {
    for (int i = 0; i < SOURCES_MAX && g_sources[i]; i++)
        g_sources[i](q, out);
}
