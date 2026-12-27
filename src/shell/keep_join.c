#include "keep_index_int.h"
#include "os.h"
#include <string.h>

enum { NONE = 0xffffffff, PAGES_MOST = 1 << 22 };

typedef struct Fresh {
    const PageWord* w;
    u32 page;
} Fresh;

typedef struct Join {
    VEC(IndexPage) pages;
    VEC(IndexBlock) blocks;
    VEC(Fresh) fresh;
    Buf words, posts;
    size_t nwords;
} Join;

/**
 * Tell whether the head of an index fits its file.
 * @param h (const IndexHead*)
 * @param size (u64)
 * @return (bool)
 */
static bool head_fits(const IndexHead* h, u64 size) {
    const u64 words_at =
        sizeof *h + (u64)h->pages * sizeof(IndexPage) + (u64)h->blocks * sizeof(IndexBlock);
    return !memcmp(h->magic, INDEX_MAGIC, sizeof h->magic) && h->size == size &&
           h->pages <= PAGES_MOST && h->blocks <= PAGES_MOST && h->words_at == words_at &&
           h->posts_at >= words_at && h->posts_at <= size;
}

/**
 * Read the parts of an index that are needed to search in it.
 * @param fd (int)
 * @param out (IndexFile*) written over; index_file_free
 * @return (bool) false: it is damaged
 */
bool index_file_read(int fd, IndexFile* out) {
    OsStat st;
    IndexHead* h = &out->head;
    *out         = (IndexFile){0};
    if (!os_stat_fd(fd, &st) || os_read_at(fd, h, sizeof *h, 0) != sizeof *h ||
        !head_fits(h, st.size)) {
        *h = (IndexHead){0};
        return false;
    }
    const size_t np = h->pages * sizeof *out->pages, nb = h->blocks * sizeof *out->blocks;
    char* all = xmalloc(np + nb + 1);
    bool ok   = os_read_at(fd, all, np + nb, sizeof *h) == (ptrdiff_t)(np + nb) &&
              stable_hash(str_n(all, np + nb)) == h->sum;
    out->pages  = xcalloc(h->pages + 1, sizeof *out->pages);
    out->blocks = xcalloc(h->blocks + 1, sizeof *out->blocks);
    memcpy(out->pages, all, np);
    memcpy(out->blocks, all + np, nb);
    out->blocks[h->blocks] =
        (IndexBlock){.words = h->posts_at - h->words_at, .posts = h->size - h->posts_at};
    for (u32 i = 0; i < h->blocks; i++)
        ok = ok && out->blocks[i].words <= out->blocks[i + 1].words &&
             out->blocks[i].posts <= out->blocks[i + 1].posts && out->blocks[i].n &&
             out->blocks[i].n <= INDEX_WORD;
    free(all);
    if (!ok)
        index_file_free(out);
    return ok;
}

/**
 * Free what index_file_read made.
 * @param f (IndexFile*)
 * @return (void)
 */
void index_file_free(IndexFile* f) {
    free(f->pages);
    free(f->blocks);
    *f = (IndexFile){0};
}

/**
 * Order words, and pages with the same one.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_word(const void* a, const void* b) {
    const Fresh *x = a, *y = b;
    const int c = str_cmp(str_n(x->w->text, x->w->n), str_n(y->w->text, y->w->n));
    return c ? c : x->page < y->page ? -1 : x->page > y->page;
}

/**
 * Append a word with its places.
 * @param j (Join*)
 * @param w (Str)
 * @param posts (Str)
 * @return (void)
 */
static void put_word(Join* j, Str w, Str posts) {
    if (!posts.n)
        return;
    if (j->nwords++ % INDEX_BLOCK == 0) {
        IndexBlock b = {.words = j->words.n, .posts = j->posts.n, .n = (u8)w.n};
        memcpy(b.first, w.p, w.n);
        vec_push(&j->blocks, b);
    }
    buf_putc(&j->words, (char)w.n);
    buf_puts(&j->words, w);
    put_varint(&j->words, (u32)posts.n);
    buf_puts(&j->posts, posts);
}

/**
 * Append a page to the places of a word.
 * @param out (Buf*)
 * @param last (u32*) the one before
 * @param page (u32)
 * @param weight (u32)
 * @return (void)
 */
static void put_post(Buf* out, u32* last, u32 page, u32 weight) {
    put_varint(out, (page - *last) << 3 | weight);
    *last = page;
}

/**
 * Take over the words of the old file and put those of new pages between them.
 * @param j (Join*) with its pages and new words
 * @param old (Str) the words of the old file
 * @param posts (Str) their places
 * @param to (const u32*) the new number of each old page, or NONE
 * @param npages (u32) the number of old ones
 * @return (void)
 */
static void join_words(Join* j, Str old, Str posts, const u32* to, u32 npages) {
    const u8 *p = (const u8*)old.p, *end = p + old.n, *q = (const u8*)posts.p, *qend = q + posts.n;
    Buf out   = {0};
    size_t f  = 0;
    Str word  = {0};
    u32 len   = 0;
    bool more = next_word(&p, end, &word, &len);
    while (more || f < j->fresh.n) {
        const Fresh* x = f < j->fresh.n ? &j->fresh.p[f] : NULL;
        const Str mine = x ? str_n(x->w->text, x->w->n) : (Str){0};
        const int c    = !more ? 1 : !x ? -1 : str_cmp(word, mine);
        const Str now  = c <= 0 ? word : mine;
        u32 last       = 0;
        out.n          = 0;
        if (c <= 0) {
            const u8* stop = q + MIN(len, (size_t)(qend - q));
            for (u32 page = 0; q < stop;) {
                const u32 v = get_varint(&q, stop);
                page += v >> 3;
                if (page < npages && to[page] != NONE)
                    put_post(&out, &last, to[page], v & 7);
            }
        }
        for (; c >= 0 && f < j->fresh.n; f++) {
            x = &j->fresh.p[f];
            if (!str_eq(str_n(x->w->text, x->w->n), mine))
                break;
            put_post(&out, &last, x->page, x->w->weight);
        }
        put_word(j, now, buf_str(&out));
        if (c <= 0)
            more = next_word(&p, end, &word, &len);
    }
    buf_free(&out);
}

/**
 * Order pages by their file.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_file(const void* a, const void* b) {
    const IndexPage *x = a, *y = b;
    return x->file < y->file ? -1 : x->file > y->file;
}

/**
 * Tell whether a page still counts.
 * @param job (const IndexJob*)
 * @param page (const IndexPage*)
 * @return (bool)
 */
static bool counts(const IndexJob* job, const IndexPage* page) {
    const IndexPage* v =
        job->valid.n ? bsearch(page, job->valid.p, job->valid.n, sizeof *job->valid.p, by_file)
                     : NULL;
    return v && v->stamp == page->stamp;
}

/**
 * Read the copies whose words nobody knows.
 * @param job (IndexJob*)
 * @return (void)
 */
static void read_lost(IndexJob* job) {
    for (size_t i = 0; i < job->lost.n && !atomic_load(&job->stop); i++) {
        KeepCopy c;
        PageWords w = {.page = job->lost.p[i].page};
        if (keep_copy_load(job->lost.p[i].path, &c))
            page_words(&c, &w);
        vec_push(&job->add, w);
        keep_copy_free(&c);
    }
}

/**
 * Write the file.
 * @param job (const IndexJob*)
 * @param j (Join*)
 * @return (bool)
 */
static bool write_index(const IndexJob* job, Join* j) {
    Buf out     = {0};
    IndexHead h = {.magic = INDEX_MAGIC, .pages = (u32)j->pages.n, .blocks = (u32)j->blocks.n};
    buf_put(&out, &h, sizeof h);
    buf_put(&out, j->pages.p, j->pages.n * sizeof *j->pages.p);
    buf_put(&out, j->blocks.p, j->blocks.n * sizeof *j->blocks.p);
    h.sum      = stable_hash(str_sub(buf_str(&out), sizeof h, out.n));
    h.words_at = out.n;
    h.posts_at = out.n + j->words.n;
    h.size     = h.posts_at + j->posts.n;
    memcpy(out.p, &h, sizeof h);
    buf_puts(&out, buf_str(&j->words));
    buf_puts(&out, buf_str(&j->posts));
    const bool ok = file_replace(job->path, buf_str(&out), false);
    buf_free(&out);
    return ok;
}

/**
 * Make one file of the old index and the pages that are new.
 * @param arg (void*) IndexJob
 * @return (void*) NULL
 */
void* index_join(void* arg) {
    IndexJob* job  = arg;
    Join j         = {0};
    IndexFile was  = {0};
    Buf old        = {0};
    const int fd   = os_open(job->path, OS_READ | OS_NOFOLLOW);
    const bool has = fd >= 0 && index_file_read(fd, &was) && file_read(job->path, &old) &&
                     old.n == was.head.size;
    u32* to = xcalloc(was.head.pages + 1, sizeof *to);
    if (fd >= 0)
        os_close(fd);
    if (job->valid.n)
        qsort(job->valid.p, job->valid.n, sizeof *job->valid.p, by_file);
    read_lost(job);
    for (u32 i = 0; has && i < was.head.pages; i++) {
        to[i] = counts(job, &was.pages[i]) ? (u32)j.pages.n : NONE;
        if (to[i] != NONE)
            vec_push(&j.pages, was.pages[i]);
    }
    for (size_t i = 0; i < job->add.n; i++) {
        const PageWords* w = &job->add.p[i];
        if (!counts(job, &w->page))
            continue;
        for (size_t n = 0; n < w->words.n; n++)
            vec_push(&j.fresh, (Fresh){&w->words.p[n], (u32)j.pages.n});
        vec_push(&j.pages, w->page);
    }
    if (j.fresh.n)
        qsort(j.fresh.p, j.fresh.n, sizeof *j.fresh.p, by_word);
    const Str all = has ? buf_str(&old) : S("");
    join_words(&j, has ? str_sub(all, was.head.words_at, was.head.posts_at) : all,
               has ? str_sub(all, was.head.posts_at, all.n) : all, to, was.head.pages);
    job->ok = !atomic_load(&job->stop) && write_index(job, &j);
    free(to);
    index_file_free(&was);
    buf_free(&old);
    buf_free(&j.words);
    buf_free(&j.posts);
    vec_free(&j.pages);
    vec_free(&j.blocks);
    vec_free(&j.fresh);
    atomic_store(&job->done, true);
    return NULL;
}
