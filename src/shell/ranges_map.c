#include "ranges.h"
#include "os.h"
#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>

static const char magic[8] = "GBPARTS";

struct MapSync {
    int fd;
    bool ok;
    atomic_int left;
    atomic_bool done;
};

/**
 * Return the check sum of a map, which is the same in every run.
 * @param m (const PartsMap*)
 * @return (u64) FNV-1a
 */
static u64 map_sum(const PartsMap* m) {
    const u8* p = (const u8*)m;
    u64 h       = 0xcbf29ce484222325ull;
    for (size_t i = offsetof(PartsMap, total); i < sizeof *m; i++)
        h = (h ^ p[i]) * 0x100000001b3ull;
    return h;
}

/**
 * Make a map without spans.
 * @param m (PartsMap*)
 * @param total (i64)
 * @param tag (const char*) shorter than MAP_TAG
 * @return (void)
 */
void map_begin(PartsMap* m, i64 total, const char* tag) {
    memset(m, 0, sizeof *m);
    memcpy(m->magic, magic, sizeof magic);
    m->total = total;
    snprintf(m->tag, sizeof m->tag, "%s", tag);
}

/**
 * Write a map into the slot that does not hold the last one, so that one of them is always whole.
 * @param fd (int)
 * @param m (PartsMap*) gets the next turn
 * @return (bool)
 */
bool map_write(int fd, PartsMap* m) {
    char slot[MAP_SLOT] = {0};
    m->turn++;
    m->sum = map_sum(m);
    memcpy(slot, m, sizeof *m);
    return os_write_at(fd, slot, sizeof slot, (u64)m->total + (m->turn & 1) * MAP_SLOT);
}

/**
 * Tell whether a map is one that was written for this file, with spans that can be.
 * @param m (const PartsMap*)
 * @param total (i64)
 * @param tag (const char*)
 * @return (bool)
 */
static bool map_fits(const PartsMap* m, i64 total, const char* tag) {
    if (memcmp(m->magic, magic, sizeof magic) != 0 || m->sum != map_sum(m) || m->total != total ||
        !m->n || m->n > MAP_SPANS || m->tag[MAP_TAG - 1] || strcmp(m->tag, tag) != 0)
        return false;
    i64 end = 0;
    for (u32 i = 0; i < m->n; end = m->spans[i++].at)
        if (m->spans[i].from < end || m->spans[i].at < m->spans[i].from || m->spans[i].at > total)
            return false;
    return m->spans[0].from == 0;
}

/**
 * Read the latest map of a file.
 * @param fd (int)
 * @param total (i64)
 * @param tag (const char*)
 * @param out (PartsMap*)
 * @return (bool) false when there is none for a file of this size and tag
 */
bool map_read(int fd, i64 total, const char* tag, PartsMap* out) {
    bool any = false;
    for (int i = 0; i < 2; i++) {
        PartsMap m;
        u64 at = (u64)total + (u64)i * MAP_SLOT;
        if (os_read_at(fd, &m, sizeof m, at) != (ptrdiff_t)sizeof m || !map_fits(&m, total, tag) ||
            (any && (i32)(m.turn - out->turn) < 0))
            continue;
        *out = m;
        any  = true;
    }
    return any;
}

/**
 * Count the bytes that a map tells of.
 * @param m (const PartsMap*)
 * @return (i64)
 */
i64 map_got(const PartsMap* m) {
    i64 got = 0;
    for (u32 i = 0; i < m->n; i++)
        got += m->spans[i].at - m->spans[i].from;
    return got;
}

/**
 * Let go of a MapSync; the second of its two users frees it.
 * @param s (MapSync*)
 * @return (void)
 */
static void let_go(MapSync* s) {
    if (atomic_fetch_sub(&s->left, 1) == 1)
        free(s);
}

/**
 * Thread: bring a file to the disk.
 * @param ud (void*) MapSync
 * @return (void*) NULL
 */
static void* sync_run(void* ud) {
    MapSync* s = ud;
    s->ok      = os_sync(s->fd);
    os_close(s->fd);
    atomic_store(&s->done, true);
    let_go(s);
    return NULL;
}

/**
 * Begin to bring what was written to a file so far to the disk.
 * @param part (const char*)
 * @return (MapSync*) or NULL
 */
MapSync* map_sync(const char* part) {
    MapSync* s = xcalloc(1, sizeof *s);
    atomic_init(&s->left, 2);
    atomic_init(&s->done, false);
    s->fd = os_open(part, OS_WRITE | OS_NOFOLLOW);
    if (s->fd >= 0 && os_thread(sync_run, s, 0))
        return s;
    if (s->fd >= 0)
        os_close(s->fd);
    free(s);
    return NULL;
}

/**
 * Tell whether a file has been brought to the disk.
 * @param s (MapSync*) gone when it has
 * @param ok (bool*) set then
 * @return (bool)
 */
bool map_synced(MapSync* s, bool* ok) {
    if (!atomic_load(&s->done))
        return false;
    *ok = s->ok;
    let_go(s);
    return true;
}

/**
 * Do not wait for a file any more.
 * @param s (MapSync*) or NULL
 * @return (void)
 */
void map_sync_leave(MapSync* s) {
    if (s)
        let_go(s);
}
