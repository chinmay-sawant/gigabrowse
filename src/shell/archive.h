#ifndef ARCHIVE_H
#define ARCHIVE_H
#include "base.h"

typedef struct Source {
    int fd;
    Str mem;
    u64 size;
    size_t* spare;
} Source;

typedef enum { ARCHIVE_ALL, ARCHIVE_PART, ARCHIVE_HIDDEN } ArchiveEnd;

typedef void ArchiveName(void* ud, Str name, bool runs);

Str source_read(const Source* s, u64 at, size_t n, Buf* out);
bool is_rar(Str head);
ArchiveEnd rar_list(const Source* s, ArchiveName* add, void* ud);
bool is_7z(Str head);
ArchiveEnd sevenz_list(const Source* s, ArchiveName* add, void* ud);
bool lzma_unpack(Str in, Str props, size_t size, Buf* out);

/**
 * Read a little-endian number.
 * @param p (const char*)
 * @param n (int) bytes
 * @return (u64)
 */
static inline u64 le(const char* p, int n) {
    u64 v = 0;
    while (n-- > 0)
        v = v << 8 | (u8)p[n];
    return v;
}
#endif
