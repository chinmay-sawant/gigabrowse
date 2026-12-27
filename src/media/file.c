#include "demux.h"
#include <pthread.h>

#define CHUNK 65536u
#define MAX_CHUNKS (1u << 22)
#define BUDGET (96u << 20)

typedef struct Chunk {
    u32 from, to;
    char b[CHUNK];
} Chunk;

struct MediaFile {
    int refs;
    pthread_mutex_t lock;
    void (*wants)(void* ud);
    void* ud;
    Chunk** c;
    size_t n, held;
    u64 size, place, missing, high;
    bool waiting, failed, far;
};

/**
 * Make an empty file with one reference.
 * @param wants (void (*)(void* ud)) called, from any thread, when a read has to wait
 * @param ud (void*)
 * @return (MediaFile*)
 */
MediaFile* media_file_new(void (*wants)(void* ud), void* ud) {
    MediaFile* f = xcalloc(1, sizeof *f);
    f->refs      = 1;
    f->size      = UINT64_MAX;
    f->wants     = wants;
    f->ud        = ud;
    pthread_mutex_init(&f->lock, NULL);
    return f;
}

/**
 * Add a reference and return the file.
 * @param f (MediaFile*)
 * @return (MediaFile*)
 */
MediaFile* media_file_ref(MediaFile* f) {
    __atomic_add_fetch(&f->refs, 1, __ATOMIC_RELAXED);
    return f;
}

/**
 * Drop a reference; NULL is allowed.
 * @param f (MediaFile*)
 * @return (void)
 */
void media_file_unref(MediaFile* f) {
    if (!f || __atomic_sub_fetch(&f->refs, 1, __ATOMIC_ACQ_REL))
        return;
    for (size_t i = 0; i < f->n; i++)
        free(f->c[i]);
    free(f->c);
    pthread_mutex_destroy(&f->lock);
    free(f);
}

/**
 * Stop calling `wants`; when this returns it does not run any more.
 * @param f (MediaFile*)
 * @return (void)
 */
void media_file_quiet(MediaFile* f) {
    pthread_mutex_lock(&f->lock);
    f->wants = NULL;
    pthread_mutex_unlock(&f->lock);
}

/**
 * Say how long the file is, and whether any part of it can be asked for.
 * @param f (MediaFile*)
 * @param size (u64)
 * @param far (bool)
 * @return (void)
 */
void media_file_size(MediaFile* f, u64 size, bool far) {
    pthread_mutex_lock(&f->lock);
    f->size = size;
    f->far  = far;
    pthread_mutex_unlock(&f->lock);
}

/**
 * Free chunks until the file is within its budget: those far behind the reader first, then those
 * furthest ahead of it.
 * @param f (MediaFile*)
 * @param keep (size_t) this one stays
 * @return (void)
 */
static void make_room(MediaFile* f, size_t keep) {
    const size_t at = (size_t)(f->place / CHUNK);
    size_t low = 0, high = f->n;
    while (f->held * CHUNK > BUDGET) {
        while (low + 64 < at && low < f->n && (!f->c[low] || low == keep))
            low++;
        size_t drop = low;
        if (low + 64 >= at) {
            while (high > at + 1 && (!f->c[high - 1] || high - 1 == keep))
                high--;
            if (high <= at + 1)
                return;
            drop = high - 1;
        }
        free(f->c[drop]);
        f->c[drop] = NULL;
        f->held--;
    }
}

/**
 * Write bytes that arrived.
 * @param f (MediaFile*)
 * @param at (u64)
 * @param s (Str)
 * @return (void)
 */
void media_file_put(MediaFile* f, u64 at, Str s) {
    pthread_mutex_lock(&f->lock);
    while (s.n && at / CHUNK < MAX_CHUNKS) {
        const size_t i = (size_t)(at / CHUNK);
        const u32 from = (u32)(at % CHUNK), n = (u32)MIN(s.n, CHUNK - from);
        if (i >= f->n) {
            const size_t grown = MAX(i + 1, f->n * 2);
            f->c               = xreallocarray(f->c, grown, sizeof *f->c);
            memset(f->c + f->n, 0, (grown - f->n) * sizeof *f->c);
            f->n = grown;
        }
        if (!f->c[i]) {
            f->c[i]       = xmalloc(sizeof(Chunk));
            f->c[i]->from = f->c[i]->to = from;
            f->held++;
            make_room(f, i);
        }
        Chunk* c = f->c[i];
        if (from > c->to || from + n < c->from)
            c->from = c->to = from;
        memcpy(c->b + from, s.p, n);
        c->from = MIN(c->from, from);
        c->to   = MAX(c->to, from + n);
        at += n;
        s = str_n(s.p + n, s.n - n);
    }
    f->high = MAX(f->high, at);
    pthread_mutex_unlock(&f->lock);
}

/**
 * Say that no more bytes will come.
 * @param f (MediaFile*)
 * @return (void)
 */
void media_file_failed(MediaFile* f) {
    pthread_mutex_lock(&f->lock);
    f->failed = true;
    pthread_mutex_unlock(&f->lock);
}

/**
 * Return the first byte from `at` on that is not there; the lock is held.
 * @param f (const MediaFile*)
 * @param at (u64)
 * @return (u64)
 */
static u64 after(const MediaFile* f, u64 at) {
    for (;;) {
        const u64 i    = at / CHUNK;
        const u32 k    = (u32)(at % CHUNK);
        const Chunk* c = i < f->n ? f->c[i] : NULL;
        if (!c || k < c->from || k >= c->to)
            return at;
        at += c->to - k;
        if (c->to < CHUNK)
            return at;
    }
}

/**
 * Tell which byte a reader waits for; false when none does.
 * @param f (MediaFile*)
 * @param at (u64*)
 * @return (bool)
 */
bool media_file_missing(MediaFile* f, u64* at) {
    pthread_mutex_lock(&f->lock);
    if (f->waiting) {
        f->missing = after(f, f->missing);
        *at        = f->missing;
    }
    const bool yes = f->waiting;
    pthread_mutex_unlock(&f->lock);
    return yes;
}

/**
 * Return the first byte from `at` on that is not there.
 * @param f (MediaFile*)
 * @param at (u64)
 * @return (u64)
 */
u64 media_file_after(MediaFile* f, u64 at) {
    pthread_mutex_lock(&f->lock);
    at = after(f, at);
    pthread_mutex_unlock(&f->lock);
    return at;
}

/**
 * Return where the file was read last.
 * @param f (MediaFile*)
 * @return (u64)
 */
u64 media_file_place(MediaFile* f) {
    pthread_mutex_lock(&f->lock);
    const u64 at = f->place;
    pthread_mutex_unlock(&f->lock);
    return at;
}

/**
 * MediaReader.read of a file.
 * @param ud (void*)
 * @param at (u64)
 * @param out (void*)
 * @param n (size_t)
 * @return (int)
 */
static int file_get(void* ud, u64 at, void* out, size_t n) {
    MediaFile* f = ud;
    pthread_mutex_lock(&f->lock);
    if (f->size != UINT64_MAX && (at > f->size || n > f->size - at)) {
        pthread_mutex_unlock(&f->lock);
        return MEDIA_END;
    }
    const u64 there = after(f, at);
    if (there < at + n) {
        const bool never = f->failed;
        f->waiting       = !never;
        f->missing       = there;
        f->place         = at;
        if (f->wants && !never)
            f->wants(f->ud);
        pthread_mutex_unlock(&f->lock);
        return never ? MEDIA_END : MEDIA_WAIT;
    }
    f->waiting = false;
    f->place   = at + n;
    char* to   = out;
    while (n) {
        const u32 k = (u32)(at % CHUNK), part = (u32)MIN(n, CHUNK - k);
        memcpy(to, f->c[at / CHUNK]->b + k, part);
        to += part;
        at += part;
        n -= part;
    }
    pthread_mutex_unlock(&f->lock);
    return MEDIA_OK;
}

/**
 * MediaReader.size of a file.
 * @param ud (void*)
 * @return (u64)
 */
static u64 file_length(void* ud) {
    MediaFile* f = ud;
    pthread_mutex_lock(&f->lock);
    const u64 n = f->size;
    pthread_mutex_unlock(&f->lock);
    return n;
}

/**
 * MediaReader.far of a file: true too when all of it is there.
 * @param ud (void*)
 * @return (bool)
 */
static bool file_far(void* ud) {
    MediaFile* f = ud;
    pthread_mutex_lock(&f->lock);
    const bool far = f->far || after(f, f->place) >= f->size;
    pthread_mutex_unlock(&f->lock);
    return far;
}

/**
 * Return a reader of the file, which must outlive it.
 * @param f (MediaFile*)
 * @return (MediaReader)
 */
MediaReader media_file_reader(MediaFile* f) {
    return (MediaReader){f, file_get, file_length, file_far};
}
