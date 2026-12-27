#ifndef SHELL_KEEP_INDEX_INT_H
#define SHELL_KEEP_INDEX_INT_H
#include "keep_index.h"
#include <pthread.h>
#include <stdatomic.h>

#define INDEX_MAGIC "GBKIX1\n"

enum { INDEX_BLOCK = 64 };

typedef struct IndexHead {
    char magic[8];
    u32 pages, blocks;
    u64 sum;
    u64 words_at, posts_at, size;
} IndexHead;

typedef struct IndexPage {
    u64 file, stamp;
} IndexPage;

typedef struct IndexBlock {
    u64 words, posts;
    u8 n;
    char first[INDEX_WORD];
} IndexBlock;

typedef struct PageWord {
    u8 n, weight;
    char text[INDEX_WORD];
} PageWord;

typedef struct PageWords {
    IndexPage page;
    VEC(PageWord) words;
} PageWords;

typedef VEC(PageWords) PageList;

void page_words(const KeepCopy* c, PageWords* out);

typedef struct IndexLost {
    IndexPage page;
    char* path;
} IndexLost;

typedef struct IndexJob {
    char* path;
    VEC(IndexPage) valid;
    PageList add;
    VEC(IndexLost) lost;
    pthread_t thread;
    atomic_bool stop, done;
    bool ok;
} IndexJob;

typedef struct IndexFile {
    IndexHead head;
    IndexPage* pages;
    IndexBlock* blocks;
} IndexFile;

bool index_file_read(int fd, IndexFile* out);
void index_file_free(IndexFile* f);
void* index_join(void* job);

/**
 * Append a number, seven bits in a byte.
 * @param b (Buf*)
 * @param v (u32)
 * @return (void)
 */
static inline void put_varint(Buf* b, u32 v) {
    for (; v > 127; v >>= 7)
        buf_putc(b, (char)(v | 128));
    buf_putc(b, (char)v);
}

/**
 * Read a number; 0 behind the end.
 * @param p (const u8**)
 * @param end (const u8*)
 * @return (u32)
 */
static inline u32 get_varint(const u8** p, const u8* end) {
    u32 v = 0;
    for (int shift = 0; *p < end && shift < 35; shift += 7) {
        const u8 b = *(*p)++;
        v |= (u32)(b & 127) << shift;
        if (!(b & 128))
            break;
    }
    return v;
}

/**
 * Read the next word of the file.
 * @param p (const u8**)
 * @param end (const u8*)
 * @param word (Str*)
 * @param posts (u32*) bytes
 * @return (bool) false at the end, or when it is damaged
 */
static inline bool next_word(const u8** p, const u8* end, Str* word, u32* posts) {
    if (*p >= end)
        return false;
    const size_t n = *(*p)++;
    if (!n || n > INDEX_WORD || (size_t)(end - *p) < n)
        return false;
    *word = str_n((const char*)*p, n);
    *p += n;
    *posts = get_varint(p, end);
    return true;
}
#endif
