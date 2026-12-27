#include "keep_index_int.h"
#include "match.h"
#include "os.h"
#include "unicode.h"
#include <math.h>
#include <string.h>

enum { TAIL_MAGIC = 0x314c5447, TAIL_HEAD = 3 * sizeof(u32), LOST_MOST = 400, TOKENS = 12 };

typedef struct ByFile {
    u64 file;
    Keep* keep;
} ByFile;

struct KeepIndex {
    int fd;
    IndexFile f;
    PageList tail;
    PageList secret;
    IndexJob* job;
    bool lost;
    bool gone;
    VEC(ByFile) by;
    u32 gen;
};

/**
 * Tell whether a character is of writing that puts no spaces between words.
 * @param c (u32)
 * @return (bool)
 */
static bool no_spaces(u32 c) {
    return (c >= 0x0e00 && c < 0x0f00) || (c >= 0x1000 && c < 0x10a0) ||
           (c >= 0x1780 && c < 0x1800) || (c >= 0x3041 && c < 0x3100) ||
           (c >= 0x31f0 && c < 0x3200) || (c >= 0x3400 && c < 0x4dc0) ||
           (c >= 0x4e00 && c < 0xa000) || (c >= 0xf900 && c < 0xfb00) ||
           (c >= 0xff66 && c < 0xffa0) || (c >= 0x20000 && c < 0x32000);
}

/**
 * Tell whether a character is a part of a word between spaces.
 * @param c (u32)
 * @return (bool)
 */
static bool in_word(u32 c) {
    if (c < 0x80)
        return ch_alpha((int)c) || ch_digit((int)c);
    return !no_spaces(c) && uc_id_continue(c);
}

/**
 * Go through the words of a folded text.
 * @param s (Str)
 * @param add (IndexWord*)
 * @param ud (void*)
 * @return (void)
 */
void index_words(Str s, IndexWord* add, void* ud) {
    const char *p = s.p, *end = s.p + s.n;
    while (p < end) {
        const char *from = p, *next;
        const u32 c      = utf8_next(&p, end);
        next             = p;
        if (no_spaces(c)) {
            const bool two = p < end && no_spaces(utf8_next(&next, end));
            add(ud, str_n(from, (size_t)((two ? next : p) - from)), true);
        } else if (in_word(c)) {
            while (next < end && in_word(utf8_next(&next, end)))
                p = next;
            add(ud, str_cut(str_n(from, (size_t)(p - from)), INDEX_WORD), false);
        }
    }
}

typedef struct Count {
    PageWord w;
    u32 times;
    bool title;
} Count;

typedef struct Gather {
    VEC(Count) all;
    Map at;
    bool title;
} Gather;

/**
 * IndexWord: count a word of a page.
 * @param ud (void*) Gather
 * @param w (Str)
 * @param pair (bool)
 * @return (void)
 */
static void count_word(void* ud, Str w, bool pair) {
    UNUSED(pair);
    Gather* g = ud;
    size_t i  = (size_t)(uintptr_t)map_get(&g->at, w);
    if (!i) {
        Count made = {.w.n = (u8)w.n};
        memcpy(made.w.text, w.p, w.n);
        vec_push(&g->all, made);
        i = g->all.n;
        map_set(&g->at, w, (void*)(uintptr_t)i);
    }
    g->all.p[i - 1].times++;
    g->all.p[i - 1].title |= g->title;
}

/**
 * Order words by their bytes.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_text(const void* a, const void* b) {
    const PageWord *x = a, *y = b;
    return str_cmp(str_n(x->text, x->n), str_n(y->text, y->n));
}

/**
 * Find the words of a page.
 * @param c (const KeepCopy*)
 * @param out (PageWords*) without words
 * @return (void)
 */
void page_words(const KeepCopy* c, PageWords* out) {
    Gather g   = {.title = true};
    Buf folded = {0};
    words_fold(c->title, &folded);
    index_words(buf_str(&folded), count_word, &g);
    folded.n = 0;
    g.title  = false;
    words_fold(c->byline, &folded);
    buf_putc(&folded, '\n');
    words_fold(c->text, &folded);
    index_words(buf_str(&folded), count_word, &g);
    for (size_t i = 0; i < g.all.n; i++) {
        const Count* x = &g.all.p[i];
        PageWord w     = x->w;
        w.weight       = (u8)((x->times >= 20  ? 4
                               : x->times >= 8 ? 3
                               : x->times >= 3 ? 2
                                               : 1) +
                        (x->title ? 3 : 0));
        vec_push(&out->words, w);
    }
    if (out->words.n)
        qsort(out->words.p, out->words.n, sizeof *out->words.p, by_text);
    vec_free(&g.all);
    buf_free(&folded);
    map_free(&g.at);
}

/**
 * Free pages.
 * @param l (PageList*)
 * @return (void)
 */
static void pages_free(PageList* l) {
    for (size_t i = 0; i < l->n; i++)
        vec_free(&l->p[i].words);
    vec_free(l);
}

/**
 * Append a page to the bytes of the file "tail".
 * @param w (const PageWords*)
 * @param out (Buf*)
 * @return (void)
 */
static void put_tail(const PageWords* w, Buf* out) {
    Buf b = {0};
    buf_put(&b, &w->page, sizeof w->page);
    for (size_t i = 0; i < w->words.n; i++) {
        const PageWord* x = &w->words.p[i];
        buf_putc(&b, (char)x->n);
        buf_putc(&b, (char)x->weight);
        buf_put(&b, x->text, x->n);
    }
    const u32 head[] = {TAIL_MAGIC, (u32)b.n, (u32)stable_hash(buf_str(&b))};
    buf_put(out, head, sizeof head);
    buf_puts(out, buf_str(&b));
    buf_free(&b);
}

/**
 * Read a page of the tail.
 * @param s (Str) what put_tail wrote behind its head
 * @param out (PageWords*) empty
 * @return (bool)
 */
static bool get_tail(Str s, PageWords* out) {
    size_t at = sizeof out->page;
    if (s.n < at)
        return false;
    memcpy(&out->page, s.p, at);
    while (at < s.n) {
        PageWord w = {.n = (u8)s.p[at]};
        if (!w.n || w.n > INDEX_WORD || s.n - at < 2u + w.n)
            return false;
        w.weight = (u8)s.p[at + 1] & 7;
        memcpy(w.text, s.p + at + 2, w.n);
        vec_push(&out->words, w);
        at += 2u + w.n;
    }
    return true;
}

/**
 * Tell whether the index has a page, as it is now.
 * @param x (const KeepIndex*)
 * @param page (const IndexPage*)
 * @return (bool)
 */
static bool in_file(const KeepIndex* x, const IndexPage* page) {
    for (u32 i = 0; i < x->f.head.pages; i++)
        if (x->f.pages[i].file == page->file && x->f.pages[i].stamp == page->stamp)
            return true;
    return false;
}

/**
 * Read the file "tail" up to where it is damaged.
 * @param k (const Keeps*)
 * @param x (KeepIndex*)
 * @return (void)
 */
static void read_tail(const Keeps* k, KeepIndex* x) {
    char* path = keeps_path(k, "tail");
    Buf b      = {0};
    u32 head[3];
    file_read(path, &b);
    for (size_t at = 0; b.n - at >= TAIL_HEAD; at += TAIL_HEAD + head[1]) {
        memcpy(head, b.p + at, TAIL_HEAD);
        if (head[0] != TAIL_MAGIC || head[1] > b.n - at - TAIL_HEAD)
            break;
        const Str s = str_n(b.p + at + TAIL_HEAD, head[1]);
        PageWords w = {0};
        if ((u32)stable_hash(s) != head[2] || !get_tail(s, &w) || in_file(x, &w.page)) {
            vec_free(&w.words);
            continue;
        }
        vec_push(&x->tail, w);
    }
    buf_free(&b);
    free(path);
}

/**
 * Write the file "tail" anew, or add the last page to it.
 * @param k (const Keeps*)
 * @param x (const KeepIndex*)
 * @param all (bool)
 * @return (void)
 */
static void write_tail(const Keeps* k, const KeepIndex* x, bool all) {
    char* path = keeps_path(k, "tail");
    Buf b      = {0};
    for (size_t i = all || !x->tail.n ? 0 : x->tail.n - 1; i < x->tail.n; i++)
        put_tail(&x->tail.p[i], &b);
    if (all)
        file_replace(path, buf_str(&b), false);
    else {
        const int fd = os_open(path, OS_WRITE | OS_CREATE | OS_APPEND | OS_NOFOLLOW);
        if (fd >= 0 && !os_write(fd, b.p, b.n))
            LOGW("keeps", "the index could not be written");
        if (fd >= 0)
            os_close(fd);
    }
    buf_free(&b);
    free(path);
}

/**
 * Read the index again, as there is a new one.
 * @param k (const Keeps*)
 * @param x (KeepIndex*)
 * @return (void)
 */
static void open_file(const Keeps* k, KeepIndex* x) {
    char* path = keeps_path(k, "index");
    if (x->fd >= 0)
        os_close(x->fd);
    index_file_free(&x->f);
    x->fd = os_open(path, OS_READ | OS_NOFOLLOW);
    if (x->fd >= 0 && !index_file_read(x->fd, &x->f)) {
        os_close(x->fd);
        x->fd = -1;
    }
    free(path);
}

/**
 * Return the index of a list, read when it is first wanted.
 * @param k (Keeps*) with a folder
 * @return (KeepIndex*)
 */
static KeepIndex* index_of(Keeps* k) {
    if (k->index)
        return k->index;
    KeepIndex* x = k->index = xcalloc(1, sizeof *x);
    x->fd                   = -1;
    x->lost                 = true;
    x->gen                  = k->gen - 1;
    open_file(k, x);
    read_tail(k, x);
    return x;
}

/**
 * Order copies by the names of their files.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_file(const void* a, const void* b) {
    const ByFile *x = a, *y = b;
    return x->file < y->file ? -1 : x->file > y->file;
}

/**
 * List the copies by the names of their files, unless that is done.
 * @param k (const Keeps*)
 * @param x (KeepIndex*)
 * @return (void)
 */
static void list_files(const Keeps* k, KeepIndex* x) {
    if (x->gen == k->gen)
        return;
    x->gen  = k->gen;
    x->by.n = 0;
    for (size_t i = 0; i < k->all.n; i++)
        if (k->all.p[i]->copied > 0)
            vec_push(&x->by, (ByFile){k->all.p[i]->file, k->all.p[i]});
    if (x->by.n)
        qsort(x->by.p, x->by.n, sizeof *x->by.p, by_file);
}

/**
 * Find the page that a copy in the index is of.
 * @param x (const KeepIndex*)
 * @param page (const IndexPage*)
 * @return (Keep*) NULL when there is another copy now, or none
 */
static Keep* keep_of(const KeepIndex* x, const IndexPage* page) {
    const ByFile want = {page->file, NULL};
    const ByFile* b   = x->by.n ? bsearch(&want, x->by.p, x->by.n, sizeof *x->by.p, by_file) : NULL;
    return b && (u64)b->keep->copied == page->stamp ? b->keep : NULL;
}

/**
 * Take a copy out of a list of pages.
 * @param l (PageList*)
 * @param file (u64)
 * @return (void)
 */
static void cut_page(PageList* l, u64 file) {
    for (size_t i = l->n; i-- > 0;)
        if (l->p[i].page.file == file) {
            vec_free(&l->p[i].words);
            vec_remove(l, i);
        }
}

/**
 * Take up the words of a copy that was just made.
 * @param k (Keeps*)
 * @param of (const Keep*) with the time of the copy
 * @param c (const KeepCopy*)
 * @return (void)
 */
void index_put(Keeps* k, const Keep* of, const KeepCopy* c) {
    if (!k->dir)
        return;
    KeepIndex* x = index_of(k);
    PageWords w  = {.page = {of->file, (u64)of->copied}};
    cut_page(&x->tail, of->file);
    cut_page(&x->secret, of->file);
    page_words(c, &w);
    vec_push(of->space ? &x->secret : &x->tail, w);
    if (!of->space)
        write_tail(k, x, false);
}

/**
 * Forget a copy. The next joining takes its words out of the file; the end of the run waits for it.
 * @param k (Keeps*)
 * @param file (u64)
 * @return (void)
 */
void index_gone(Keeps* k, u64 file) {
    if (!k->dir || !file)
        return;
    KeepIndex* x     = index_of(k);
    const size_t had = x->tail.n;
    cut_page(&x->tail, file);
    cut_page(&x->secret, file);
    if (x->tail.n != had)
        write_tail(k, x, true);
    for (u32 i = 0; i < x->f.head.pages; i++)
        x->gone |= x->f.pages[i].file == file;
}

/**
 * Read the copies of spaces with a lock that are open now.
 * @param k (Keeps*)
 * @param x (KeepIndex*)
 * @return (void)
 */
static void read_secret(Keeps* k, KeepIndex* x) {
    for (size_t i = 0; i < k->all.n; i++) {
        const Keep* of = k->all.p[i];
        bool have      = !of->space || !of->copied || keep_shut(of);
        for (size_t n = 0; !have && n < x->secret.n; n++)
            have = x->secret.p[n].page.file == of->file;
        KeepCopy c;
        if (have)
            continue;
        PageWords w = {.page = {of->file, (u64)of->copied}};
        if (keep_copy_read(k, of, &c))
            page_words(&c, &w);
        keep_copy_free(&c);
        vec_push(&x->secret, w);
    }
}

/**
 * Free a job whose thread is done.
 * @param job (IndexJob*)
 * @return (void)
 */
static void job_free(IndexJob* job) {
    for (size_t i = 0; i < job->lost.n; i++)
        free(job->lost.p[i].path);
    vec_free(&job->lost);
    vec_free(&job->valid);
    pages_free(&job->add);
    free(job->path);
    free(job);
}

/**
 * List copies whose words are in no file.
 * @param k (const Keeps*)
 * @param x (KeepIndex*) lost: false when these are all
 * @param job (IndexJob*)
 * @return (void)
 */
static void list_lost(const Keeps* k, KeepIndex* x, IndexJob* job) {
    Map have = {0};
    for (u32 i = 0; i < x->f.head.pages; i++)
        map_set(&have, str_n((char*)&x->f.pages[i], sizeof(IndexPage)), x);
    for (size_t i = 0; i < x->tail.n; i++)
        map_set(&have, str_n((char*)&x->tail.p[i].page, sizeof(IndexPage)), x);
    x->lost = false;
    for (size_t i = 0; i < k->all.n; i++) {
        const Keep* of       = k->all.p[i];
        const IndexPage page = {of->file, (u64)of->copied};
        if (!of->copied || of->space || map_has(&have, str_n((const char*)&page, sizeof page)))
            continue;
        if (job->lost.n == LOST_MOST) {
            x->lost = true;
            break;
        }
        vec_push(&job->lost, (IndexLost){page, keep_copy_path(k, of->file)});
    }
    map_free(&have);
}

/**
 * Have the files joined, if that is worth it.
 * @param k (Keeps*)
 * @param x (KeepIndex*)
 * @return (void)
 */
static void begin_job(Keeps* k, KeepIndex* x) {
    IndexJob* job = xcalloc(1, sizeof *job);
    if (x->lost)
        list_lost(k, x, job);
    if (x->tail.n < INDEX_TAIL && !job->lost.n && !x->gone) {
        job_free(job);
        return;
    }
    job->path = keeps_path(k, "index");
    for (size_t i = 0; i < k->all.n; i++)
        if (k->all.p[i]->copied > 0 && !k->all.p[i]->space)
            vec_push(&job->valid, (IndexPage){k->all.p[i]->file, (u64)k->all.p[i]->copied});
    for (size_t i = 0; i < x->tail.n; i++) {
        PageWords w = {.page = x->tail.p[i].page};
        for (size_t n = 0; n < x->tail.p[i].words.n; n++)
            vec_push(&w.words, x->tail.p[i].words.p[n]);
        vec_push(&job->add, w);
    }
    if (pthread_create(&job->thread, NULL, index_join, job)) {
        job_free(job);
        return;
    }
    x->job  = job;
    x->gone = false;
}

/**
 * Take over what the thread has made.
 * @param k (Keeps*)
 * @param x (KeepIndex*)
 * @return (void)
 */
static void end_job(Keeps* k, KeepIndex* x) {
    IndexJob* job = x->job;
    pthread_join(job->thread, NULL);
    x->job = NULL;
    if (job->ok) {
        open_file(k, x);
        for (size_t i = x->tail.n; i-- > 0;)
            if (in_file(x, &x->tail.p[i].page)) {
                vec_free(&x->tail.p[i].words);
                vec_remove(&x->tail, i);
            }
        write_tail(k, x, true);
    } else
        x->lost = false;
    job_free(job);
}

/**
 * Tell whether a thread is at work.
 * @param k (const Keeps*)
 * @return (bool)
 */
bool index_busy(const Keeps* k) { return k->index && k->index->job; }

/**
 * Go on with what is to be joined or read again.
 * @param k (Keeps*)
 * @param wait (bool) for the thread
 * @return (bool) there is more to do
 */
bool index_pump(Keeps* k, bool wait) {
    KeepIndex* x = k->index;
    if (!x)
        return false;
    if (x->job && (wait || atomic_load(&x->job->done)))
        end_job(k, x);
    if (!x->job && (x->lost || x->gone || x->tail.n >= INDEX_TAIL))
        begin_job(k, x);
    return x->job != NULL;
}

/**
 * Delete the index, as there are no copies any more.
 * @param k (Keeps*)
 * @return (void)
 */
void index_drop(Keeps* k) {
    if (!k->dir)
        return;
    index_close(k);
    char *index = keeps_path(k, "index"), *tail = keeps_path(k, "tail");
    os_remove(index);
    os_remove(tail);
    free(index);
    free(tail);
}

/**
 * Forget what is in memory, and end the thread.
 * @param k (Keeps*)
 * @return (void)
 */
void index_close(Keeps* k) {
    KeepIndex* x = k->index;
    if (!x)
        return;
    if (x->job) {
        atomic_store(&x->job->stop, !x->gone);
        end_job(k, x);
    }
    if (x->gone) {
        x->lost = false;
        begin_job(k, x);
        if (x->job)
            end_job(k, x);
    }
    if (x->fd >= 0)
        os_close(x->fd);
    index_file_free(&x->f);
    pages_free(&x->tail);
    pages_free(&x->secret);
    vec_free(&x->by);
    free(x);
    k->index = NULL;
}

typedef struct Token {
    Str w;
    bool begins;
} Token;

typedef struct Search {
    Token t[TOKENS];
    int n;
    u8* fits;
    f32* score;
    u8* words;
    size_t pages;
} Search;

/**
 * IndexWord: note a word that is looked for.
 * @param ud (void*) Search
 * @param w (Str)
 * @param pair (bool)
 * @return (void)
 */
static void want_word(void* ud, Str w, bool pair) {
    Search* s  = ud;
    size_t len = 0;
    for (const char* p = w.p; p < w.p + w.n; len++)
        utf8_next(&p, w.p + w.n);
    if (pair && len == 1 && s->n && s->t[s->n - 1].w.p + s->t[s->n - 1].w.n == w.p + w.n)
        return;
    if (s->n < TOKENS)
        s->t[s->n++] = (Token){w, pair ? len == 1 : true};
}

/**
 * Note how well a word fits in a page: the better of what it had and what it gets.
 * @param s (Search*)
 * @param page (size_t)
 * @param weight (u32)
 * @param whole (bool) it is the word itself, not one that begins so
 * @return (void)
 */
static void fits(Search* s, size_t page, u32 weight, bool whole) {
    const u8 v = (u8)(whole ? 2 * weight : weight);
    if (page < s->pages && s->fits[page] < v)
        s->fits[page] = v;
}

/**
 * Find a word in the file.
 * @param x (const KeepIndex*)
 * @param s (Search*)
 * @param t (const Token*)
 * @return (void)
 */
static void find_in_file(const KeepIndex* x, Search* s, const Token* t) {
    const IndexFile* f = &x->f;
    u32 a = 0, b = f->head.blocks;
    while (a < b) {
        const u32 mid = (a + b) / 2;
        if (str_cmp(str_n(f->blocks[mid].first, f->blocks[mid].n), t->w) <= 0)
            a = mid + 1;
        else
            b = mid;
    }
    const u32 from = a ? a - 1 : 0;
    while (t->begins && b < f->head.blocks &&
           str_starts(str_n(f->blocks[b].first, f->blocks[b].n), t->w))
        b++;
    if (from >= f->head.blocks || b <= from)
        return;
    const IndexBlock *lo = &f->blocks[from], *hi = &f->blocks[b];
    const size_t nw = hi->words - lo->words, np = hi->posts - lo->posts;
    u8* mem = xmalloc(nw + np + 1);
    if (os_read_at(x->fd, mem, nw, f->head.words_at + lo->words) != (ptrdiff_t)nw ||
        os_read_at(x->fd, mem + nw, np, f->head.posts_at + lo->posts) != (ptrdiff_t)np) {
        free(mem);
        return;
    }
    const u8 *p = mem, *q = mem + nw, *end = q + np;
    Str word;
    u32 len;
    while (next_word(&p, mem + nw, &word, &len)) {
        const u8* stop   = q + MIN(len, (size_t)(end - q));
        const bool whole = str_eq(word, t->w);
        for (u32 page = 0; q < stop && (whole || (t->begins && str_starts(word, t->w)));) {
            const u32 v = get_varint(&q, stop);
            page += v >> 3;
            fits(s, page, v & 7, whole);
        }
        q = stop;
    }
    free(mem);
}

/**
 * Find a word in pages that are in memory.
 * @param s (Search*)
 * @param l (const PageList*)
 * @param first (size_t) the number of the first
 * @param t (const Token*)
 * @return (void)
 */
static void find_in_list(Search* s, const PageList* l, size_t first, const Token* t) {
    for (size_t i = 0; i < l->n; i++) {
        const PageWords* w = &l->p[i];
        size_t a = 0, b = w->words.n;
        while (a < b) {
            const size_t mid = (a + b) / 2;
            if (str_cmp(str_n(w->words.p[mid].text, w->words.p[mid].n), t->w) < 0)
                a = mid + 1;
            else
                b = mid;
        }
        for (; a < w->words.n; a++) {
            const Str word = str_n(w->words.p[a].text, w->words.p[a].n);
            if (!str_starts(word, t->w) || (!t->begins && word.n != t->w.n))
                break;
            fits(s, first + i, w->words.p[a].weight, word.n == t->w.n);
        }
    }
}

/**
 * Add what the word at hand is worth to each page: more when few have it.
 * @param s (Search*)
 * @return (void)
 */
static void add_up(Search* s) {
    size_t have = 0;
    for (size_t i = 0; i < s->pages; i++)
        have += s->fits[i] != 0;
    const f32 rare = logf(1.f + (f32)s->pages / (f32)(have + 1));
    for (size_t i = 0; i < s->pages; i++) {
        s->score[i] += (f32)s->fits[i] * rare;
        s->words[i] += s->fits[i] != 0;
        s->fits[i] = 0;
    }
}

/**
 * Find the pages with all the words that were typed.
 * @param k (Keeps*)
 * @param typed (Str)
 * @param out (IndexHits*) gets them
 * @return (void)
 */
void index_find(Keeps* k, Str typed, IndexHits* out) {
    Buf folded = {0};
    Search s   = {0};
    words_fold(typed, &folded);
    index_words(buf_str(&folded), want_word, &s);
    if (s.n && k->dir) {
        KeepIndex* x = index_of(k);
        read_secret(k, x);
        list_files(k, x);
        const size_t nfile = x->f.head.pages, ntail = x->tail.n;
        s.pages = nfile + ntail + x->secret.n;
        s.fits  = xcalloc(s.pages + 1, 1);
        s.words = xcalloc(s.pages + 1, 1);
        s.score = xcalloc(s.pages + 1, sizeof *s.score);
        for (int i = 0; i < s.n; i++) {
            if (nfile)
                find_in_file(x, &s, &s.t[i]);
            find_in_list(&s, &x->tail, nfile, &s.t[i]);
            find_in_list(&s, &x->secret, nfile + ntail, &s.t[i]);
            add_up(&s);
        }
        for (size_t i = 0; i < s.pages; i++) {
            if (s.words[i] < s.n)
                continue;
            const IndexPage* p = i < nfile           ? &x->f.pages[i]
                                 : i < nfile + ntail ? &x->tail.p[i - nfile].page
                                                     : &x->secret.p[i - nfile - ntail].page;
            Keep* of           = keep_of(x, p);
            if (of && !keep_shut(of))
                vec_push(out, (IndexHit){of, s.score[i]});
        }
        free(s.fits);
        free(s.words);
        free(s.score);
    }
    buf_free(&folded);
}
