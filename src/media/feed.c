#include "play.h"

#define MAX_QUEUED (64u << 20)

typedef struct FileFeed {
    MediaFile* f;
    MediaDemuxer* d;
    int track[MEDIA_KINDS];
    bool skip[MEDIA_KINDS];

    struct {
        VEC(MediaPacket) p;
        size_t at, bytes;
    } q[MEDIA_KINDS];

    int end;
} FileFeed;

/**
 * Drop the packets of a kind that are waiting.
 * @param f (FileFeed*)
 * @param k (int)
 * @return (void)
 */
static void drop_queue(FileFeed* f, int k) {
    for (; f->q[k].at < f->q[k].p.n; f->q[k].at++)
        media_packet_free(&f->q[k].p.p[f->q[k].at]);
    f->q[k].p.n = f->q[k].at = f->q[k].bytes = 0;
}

/**
 * MediaFeed.next.
 * @param ud (void*)
 * @param k (MediaKind)
 * @param out (MediaPacket*)
 * @return (int)
 */
static int file_next(void* ud, MediaKind k, MediaPacket* out) {
    FileFeed* f = ud;
    if (f->track[k] < 0)
        return MEDIA_END;
    while (f->q[k].at == f->q[k].p.n) {
        MediaPacket p;
        f->q[k].p.n = f->q[k].at = 0;
        if (f->end)
            return f->end;
        const int st = media_demux_next(f->d, &p);
        if (st == MEDIA_WAIT)
            return st;
        if (st != MEDIA_OK) {
            f->end = st;
            continue;
        }
        int to = -1;
        for (int i = 0; i < MEDIA_KINDS; i++)
            if (p.track == f->track[i] && !f->skip[i])
                to = i;
        if (to < 0 || !p.fmt || (to != (int)k && f->q[to].bytes > MAX_QUEUED)) {
            media_packet_free(&p);
            continue;
        }
        f->q[to].bytes += p.n;
        vec_push(&f->q[to].p, p);
    }
    *out = f->q[k].p.p[f->q[k].at++];
    f->q[k].bytes -= out->n;
    return MEDIA_OK;
}

/**
 * MediaFeed.seek.
 * @param ud (void*)
 * @param t (f64)
 * @return (int)
 */
static int file_seek(void* ud, f64 t) {
    FileFeed* f = ud;
    for (int i = 0; i < MEDIA_KINDS; i++)
        drop_queue(f, i);
    f->end = 0;
    return media_demux_seek(f->d, t);
}

/**
 * MediaFeed.has.
 * @param ud (void*)
 * @param k (MediaKind)
 * @return (bool)
 */
static bool file_has(void* ud, MediaKind k) { return ((FileFeed*)ud)->track[k] >= 0; }

/**
 * MediaFeed.skip.
 * @param ud (void*)
 * @param k (MediaKind)
 * @param on (bool)
 * @return (void)
 */
static void file_skip(void* ud, MediaKind k, bool on) {
    FileFeed* f = ud;
    f->skip[k]  = on;
    if (on)
        drop_queue(f, k);
}

/**
 * MediaFeed.free.
 * @param ud (void*)
 * @return (void)
 */
static void file_free(void* ud) {
    FileFeed* f = ud;
    for (int i = 0; i < MEDIA_KINDS; i++) {
        drop_queue(f, i);
        vec_free(&f->q[i].p);
    }
    media_demux_free(f->d);
    media_file_unref(f->f);
    free(f);
}

/**
 * Make a feed of a file whose header was read. Tracks that this computer cannot decode do not
 * count.
 * @param file (MediaFile*) gets another reference
 * @param d (MediaDemuxer*) taken
 * @return (MediaFeed)
 */
MediaFeed media_file_feed(MediaFile* file, MediaDemuxer* d) {
    FileFeed* f = xcalloc(1, sizeof *f);
    f->f        = media_file_ref(file);
    f->d        = d;
    for (int i = 0; i < MEDIA_KINDS; i++)
        f->track[i] = -1;
    for (int i = 0; i < media_demux_tracks(d); i++) {
        const MediaFormat* fmt = media_demux_track(d, i);
        if (f->track[fmt->kind] < 0 && !fmt->encrypted && media_can(fmt->codec))
            f->track[fmt->kind] = i;
    }
    return (MediaFeed){f, file_next, file_seek, file_has, file_skip, file_free};
}
