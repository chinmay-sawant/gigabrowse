#include "keep_find.h"
#include "keep_index.h"
#include "marks.h"
#include "os.h"
#include "sync.h"
#include "window_priv.h"
#include <stdio.h>
#include <time.h>

enum { AROUND = 60, PASSAGE = 220, PLACES = 400, TRIES_MORE = 40 };

/**
 * Read a day such as 2026, 2026-05 or 2026-05-17.
 * @param s (Str)
 * @param after (bool) the moment the year, month or day is over, not when it begins
 * @return (f64) wall_ms, or 0
 */
static f64 day_of(Str s, bool after) {
    int at[3] = {0}, n = 0;
    for (size_t i = 0; i < s.n; i++) {
        if (ch_digit(s.p[i]))
            at[n] = MIN(at[n] * 10 + s.p[i] - '0', 9999);
        else if (s.p[i] != '-' || ++n > 2)
            return 0;
    }
    if (at[0] < 1970 || (n > 0 && (at[1] < 1 || at[1] > 12)) ||
        (n > 1 && (at[2] < 1 || at[2] > 31)))
        return 0;
    struct tm tm = {.tm_year = at[0] - 1900, .tm_mon = MAX(at[1] - 1, 0), .tm_mday = MAX(at[2], 1)};
    if (after)
        *(n == 0 ? &tm.tm_year : n == 1 ? &tm.tm_mon : &tm.tm_mday) += 1;
    tm.tm_isdst = -1;
    return (f64)mktime(&tm) * 1000;
}

/**
 * Take a word as a condition.
 * @param q (KeepQuery*)
 * @param w (Str)
 * @return (bool) false: it is something to look for
 */
static bool condition(KeepQuery* q, Str w) {
    static const char* const kinds[KEEP_KINDS] = {"page", "article", "video", "file", "code"};
    const ptrdiff_t colon                      = str_find_ch(w, ':');
    if (str_ieq(w, S("unread")) || str_ieq(w, S("is:unread")))
        return q->unread = true;
    if (colon <= 0 || (size_t)colon + 1 == w.n)
        return false;
    const Str key = str_sub(w, 0, (size_t)colon), v = str_sub(w, (size_t)colon + 1, w.n);
    if (str_ieq(key, S("site"))) {
        q->site = str_starts(v, S("www.")) ? str_sub(v, 4, v.n) : v;
        return true;
    }
    if (str_ieq(key, S("in"))) {
        q->in = v;
        return true;
    }
    if (str_ieq(key, S("kind")))
        for (int i = 0; i < KEEP_KINDS; i++)
            if (str_ieq(v, str_c(kinds[i]))) {
                q->kind = i;
                return true;
            }
    if (str_ieq(key, S("before")))
        return (q->before = day_of(v, false)) > 0;
    if (str_ieq(key, S("after")))
        return (q->after = day_of(v, true)) > 0;
    if (!str_ieq(key, S("has")))
        return false;
    q->noted |= str_ieq(v, S("note"));
    q->marked |= str_ieq(v, S("highlight"));
    q->copied |= str_ieq(v, S("copy"));
    return str_ieq(v, S("note")) || str_ieq(v, S("highlight")) || str_ieq(v, S("copy"));
}

/**
 * Append the condition that finds a collection; a quote in its name is doubled.
 * @param out (Buf*)
 * @param name (Str)
 * @return (void)
 */
void keep_query_in(Buf* out, Str name) {
    buf_puts(out, S("in:\""));
    for (size_t i = 0; i < name.n; i++) {
        if (name.p[i] == '"')
            buf_putc(out, '"');
        buf_putc(out, name.p[i]);
    }
    buf_putc(out, '"');
}

/**
 * Read a name in quotes, in place: a doubled quote stands for one.
 * @param q (KeepQuery*) its hold has the text, its in becomes the name
 * @param i (size_t) behind the opening quote
 * @return (size_t) behind the closing one
 */
static size_t quoted_name(KeepQuery* q, size_t i) {
    char* p        = q->hold.p;
    const size_t a = i, n = q->hold.n;
    size_t to = i;
    while (i < n) {
        if (p[i] == '"' && (++i == n || p[i] != '"'))
            break;
        p[to++] = p[i++];
    }
    q->in = (Str){p + a, to - a};
    return i;
}

/**
 * Take apart what was typed.
 * @param q (KeepQuery*) written over; keep_query_free
 * @param typed (Str)
 * @return (void)
 */
void keep_query_parse(KeepQuery* q, Str typed) {
    *q = (KeepQuery){.kind = -1};
    buf_puts(&q->hold, str_cut(typed, 1000));
    const Str s = buf_str(&q->hold);
    for (size_t i = 0; i < s.n;) {
        size_t a = i;
        while (a < s.n && ch_ws(s.p[a]))
            a++;
        if (str_starts(str_sub(s, a, s.n), S("in:\""))) {
            i       = quoted_name(q, a + 4);
            q->some = true;
            continue;
        }
        for (i = a; i < s.n && !ch_ws(s.p[i]);)
            i++;
        const Str w = str_sub(s, a, i);
        if (!w.n)
            break;
        if (condition(q, w)) {
            q->some = true;
            continue;
        }
        if (q->typed.n)
            buf_putc(&q->typed, ' ');
        buf_puts(&q->typed, w);
    }
    words_parse(&q->words, buf_str(&q->typed));
}

/**
 * Free what keep_query_parse made.
 * @param q (KeepQuery*)
 * @return (void)
 */
void keep_query_free(KeepQuery* q) {
    words_free(&q->words);
    buf_free(&q->typed);
    buf_free(&q->hold);
    *q = (KeepQuery){.kind = -1};
}

/**
 * Tell whether a page was kept and not opened since.
 * @param x (const Keep*) or NULL
 * @return (bool)
 */
bool keep_unread(const Keep* x) { return x && x->when > 0 && x->read <= 0; }

/**
 * Tell whether an address is of a site or of one below it.
 * @param url (Str)
 * @param site (Str) without www.
 * @return (bool)
 */
static bool is_of_site(Str url, Str site) {
    const Str host = url_host_of(url);
    if (host.n < site.n || !str_ieq(str_sub(host, host.n - site.n, host.n), site))
        return false;
    return host.n == site.n || host.p[host.n - site.n - 1] == '.';
}

/**
 * Tell whether there is a note about a page or about one of its highlights.
 * @param x (const Keep*)
 * @return (bool)
 */
static bool has_note(const Keep* x) {
    bool noted = x->note && *x->note;
    for (size_t i = 0; !noted && i < x->highs.n; i++)
        noted = *x->highs.p[i].note != 0;
    return noted;
}

/**
 * Tell whether a bookmark is in a collection, or in one that is in it.
 * @param i (int)
 * @param name (Str)
 * @return (bool)
 */
static bool is_in(int i, Str name) {
    for (int up = marks_up(&app.prof, i); up >= 0; up = marks_up(&app.prof, up))
        if (str_ieq(str_c(app.prof.marks.p[up].title), name))
            return true;
    return false;
}

/**
 * Tell whether a page meets the conditions.
 * @param q (const KeepQuery*)
 * @param i (int) its bookmark
 * @param x (const Keep*) or NULL
 * @return (bool)
 */
bool keep_meets(const KeepQuery* q, int i, const Keep* x) {
    static const Keep none = {0};
    const Keep* k          = x ? x : &none;
    const Str url          = str_c(app.prof.marks.p[i].url);
    if ((q->site.n && !is_of_site(url, q->site)) || (q->in.n && !is_in(i, q->in)) ||
        (q->marked && !k->highs.n) || (q->noted && !has_note(k)) ||
        (q->unread && !keep_unread(x)) || (q->copied && !k->copied))
        return false;
    return (q->kind < 0 || (x && x->kind == (KeepKind)q->kind)) &&
           (!q->before || (k->when > 0 && k->when < q->before)) &&
           (!q->after || k->when >= q->after);
}

/**
 * Find the end of the address behind the text of a link.
 * @param s (Str)
 * @param i (size_t) of its opening bracket
 * @return (size_t) of the closing one, or the end of the line
 */
static size_t link_end(Str s, size_t i) {
    int deep = 0;
    for (; i < s.n && s.p[i] != '\n'; i++) {
        if (s.p[i] == '\\')
            i++;
        else
            deep += (s.p[i] == '(') - (s.p[i] == ')');
        if (!deep)
            break;
    }
    return i;
}

/**
 * Append the letters of Markdown on one line: without its signs, and of links and pictures only
 * what is read.
 * @param s (Str)
 * @param out (Buf*)
 * @return (void)
 */
void keep_plain(Str s, Buf* out) {
    bool gap = true;
    for (size_t i = 0; i < s.n; i++) {
        const char c = s.p[i];
        if (c == ']' && i + 1 < s.n && s.p[i + 1] == '(') {
            i = link_end(s, i + 1);
            continue;
        }
        if (c == '\\' && i + 1 < s.n && s.p[i + 1] != '\n') {
            buf_putc(out, s.p[++i]);
            gap = false;
            continue;
        }
        const bool sign = c == '*' || c == '`' || c == '[' || c == ']' || c == '|' || c == '\\' ||
                          (gap && (c == '#' || c == '>')) ||
                          (c == '!' && i + 1 < s.n && s.p[i + 1] == '[');
        if (ch_ws(c)) {
            if (!gap)
                buf_putc(out, ' ');
            gap = true;
        } else if (!sign) {
            buf_putc(out, c);
            gap = false;
        }
    }
}

/**
 * Cut the part out of a text where most of the words stand close together.
 * @param q (KeepQuery*)
 * @param s (Str)
 * @param found (bool*) a word is in it
 * @return (char*) malloc'd
 */
static char* cut_passage(KeepQuery* q, Str s, bool* found) {
    size_t at[PLACES], n = 0, a, b, best = 0, many = 0;
    for (size_t from = 0; n < PLACES && words_next(&q->words, s, from, &a, &b);
         from        = MAX(b, a + 1))
        at[n++] = a;
    for (size_t i = 0, end = 0; i < n; i++) {
        while (end < n && at[end] < at[i] + PASSAGE - AROUND)
            end++;
        if (end - i > many) {
            many = end - i;
            best = at[i];
        }
    }
    *found      = n > 0;
    size_t from = best > AROUND ? best - AROUND : 0;
    while (from && from < best && s.p[from - 1] != ' ')
        from++;
    if (from == best)
        for (from = best > AROUND ? best - AROUND : 0; from && (s.p[from] & 0xc0) == 0x80;)
            from--;
    const Str rest = str_sub(s, from, s.n), part = str_cut(rest, PASSAGE);
    Buf out = {0};
    buf_puts(&out, from ? S("\xE2\x80\xA6 ") : S(""));
    buf_puts(&out, str_trim(part));
    buf_puts(&out, part.n < rest.n ? S("\xE2\x80\xA6") : S(""));
    buf_putc(&out, 0);
    return out.p;
}

/**
 * Tell whether a word is of writing without spaces, whose pairs the index has: the word itself
 * need not be there when all its pairs are.
 * @param q (const KeepQuery*)
 * @return (bool)
 */
static bool by_pairs(const KeepQuery* q) {
    const Str s = buf_str(&q->typed);
    for (size_t i = 0; i < s.n; i++)
        if ((u8)s.p[i] >= 0xe0)
            return true;
    return false;
}

/**
 * Find the passage that shows why a page was found.
 * @param q (KeepQuery*)
 * @param h (KeepHit*)
 * @return (bool) false: the words are not there after all
 */
bool keep_passage(KeepQuery* q, KeepHit* h) {
    bool found = true;
    Buf text   = {0};
    KeepCopy c = {0};
    if (h->in == FOUND_NOTE)
        buf_puts(&text, str_c(h->keep->note));
    for (size_t i = 0; h->in == FOUND_HIGH && i < h->keep->highs.n && !text.n; i++) {
        const KeepHigh* x = &h->keep->highs.p[i];
        if (words_score(&q->words, str_c(x->text), str_c(x->note)) > 0)
            buf_puts(&text, str_c(x->text));
    }
    if (!text.n && h->keep && h->keep->copied && keep_copy_read(keeps_all(), h->keep, &c))
        keep_plain(c.text, &text);
    if (text.n)
        h->passage = cut_passage(q, buf_str(&text), &found);
    if (!found && c.title.n)
        found = words_score(&q->words, c.title, S("")) > 0;
    buf_free(&text);
    keep_copy_free(&c);
    return found || h->in != FOUND_TEXT || !by_pairs(q);
}

/**
 * Order what was found: the best first, and of equals the latest.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_score(const void* a, const void* b) {
    const KeepHit *x = a, *y = b;
    const f64 s = x->keep ? x->keep->when : 0, t = y->keep ? y->keep->when : 0;
    if (x->score != y->score)
        return x->score > y->score ? -1 : 1;
    return s != t ? (s > t ? -1 : 1) : x->mark < y->mark ? -1 : x->mark > y->mark;
}

/**
 * Find out how well a bookmark fits, and where.
 * @param q (KeepQuery*)
 * @param m (const Bookmark*)
 * @param x (const Keep*) or NULL
 * @param text (f32) what the index says of its copy; 0: nothing
 * @param h (KeepHit*)
 * @return (void)
 */
static void weigh(KeepQuery* q, const Bookmark* m, const Keep* x, f32 text, KeepHit* h) {
    f32 best = 6 * words_score(&q->words, str_c(m->title), str_c(m->url));
    h->in    = FOUND_NAME;
    if (text > 0 && best <= 0)
        h->in = FOUND_TEXT;
    best += text > 0 ? MIN(text, 50) : 0;
    f32 noted = x && *x->note ? 5 * words_score(&q->words, str_c(x->note), S("")) : 0;
    f32 high  = 0;
    for (size_t i = 0; x && i < x->highs.n; i++)
        high = MAX(
            high, 5 * words_score(&q->words, str_c(x->highs.p[i].text), str_c(x->highs.p[i].note)));
    if (noted > 0)
        h->in = FOUND_NOTE;
    if (high > noted)
        h->in = FOUND_HIGH;
    h->score = best + noted + high;
}

/**
 * Take out what is there twice: a page can be in two folders.
 * @param out (KeepHits*) in order
 * @return (void)
 */
static void drop_twins(KeepHits* out) {
    Map seen = {0};
    size_t n = 0;
    for (size_t i = 0; i < out->n; i++) {
        const Str url = str_c(app.prof.marks.p[out->p[i].mark].url);
        if (map_has(&seen, url))
            continue;
        map_set(&seen, url, out);
        out->p[n++] = out->p[i];
    }
    out->n = n;
    map_free(&seen);
}

/**
 * Give the first ones their passages, and drop those that only seemed to fit.
 * @param q (KeepQuery*)
 * @param most (size_t)
 * @param out (KeepHits*)
 * @return (void)
 */
static void put_passages(KeepQuery* q, size_t most, KeepHits* out) {
    size_t n = 0, i = 0;
    for (size_t more = TRIES_MORE; i < out->n && n < most; i++) {
        KeepHit h = out->p[i];
        if (!keep_passage(q, &h) && more) {
            free(h.passage);
            more--;
            continue;
        }
        out->p[n++] = h;
    }
    for (; i < out->n; i++)
        out->p[n++] = out->p[i];
    out->n = n;
}

/**
 * Search all that is kept.
 * @param typed (Str)
 * @param most (size_t)
 * @param passages (size_t)
 * @param out (KeepHits*) empty; keep_hits_free
 * @return (void)
 */
void keeps_search(Str typed, size_t most, size_t passages, KeepHits* out) {
    Keeps* k = keeps_all();
    KeepQuery q;
    IndexHits text = {0};
    Map scores     = {0};
    keep_query_parse(&q, typed);
    const bool any = q.words.n > 0;
    if (any)
        index_find(k, buf_str(&q.typed), &text);
    for (size_t i = 0; i < text.n; i++)
        map_set(&scores, str_c(text.p[i].keep->url), (void*)(uintptr_t)(i + 1));
    for (size_t i = 0; (any || q.some) && i < app.prof.marks.n; i++) {
        const Bookmark* m = &app.prof.marks.p[i];
        if (mark_is_folder(m))
            continue;
        const Str url = str_c(m->url);
        Keep* x       = keeps_find(k, url);
        if (keep_shut(x) || (q.some && !keep_meets(&q, (int)i, x)))
            continue;
        const size_t at = any ? (size_t)(uintptr_t)map_get(&scores, url) : 0;
        KeepHit h       = {.mark = (int)i, .keep = x, .score = 1};
        if (any)
            weigh(&q, m, x, at ? text.p[at - 1].score : 0, &h);
        if (h.score > 0)
            vec_push(out, h);
    }
    if (out->n)
        qsort(out->p, out->n, sizeof *out->p, by_score);
    drop_twins(out);
    if (any)
        put_passages(&q, passages, out);
    while (out->n > most)
        free(vec_pop(out).passage);
    map_free(&scores);
    vec_free(&text);
    keep_query_free(&q);
}

/**
 * Free what was found.
 * @param h (KeepHits*)
 * @return (void)
 */
void keep_hits_free(KeepHits* h) {
    for (size_t i = 0; i < h->n; i++)
        free(h->p[i].passage);
    vec_free(h);
}
