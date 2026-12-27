#include "internal.h"
#include "../media/demux.h"
#include <stdatomic.h>
#include <stdio.h>

enum {
    MSG_STEP,
    MSG_READ,
    MSG_BYTES,
    MSG_WANT_ROOM,
    MSG_ROOM,
    MSG_TOLD,
    MSG_SETUP,
    MSG_CODED,
    MSG_SOUND,
    BATCH        = 32,
    BATCH_BYTES  = 256 << 10,
    INLINE_MAX   = 512 << 10,
    AHEAD        = 64 << 10,
    FORMATS_MAX  = 256 << 10,
    CHANNELS_MAX = 32,
    SIDE_MAX     = 32768,
    FILES_MAX    = 128,
    ANSWER_MS    = 30000,
    LOOK_MS      = 100
};

typedef struct Step {
    u32 step;
    u64 t, at;
    u64 size;
    bool far;
} Step;

typedef struct Read {
    u64 at, n;
} Read;

typedef struct Bytes {
    u32 status;
    u64 size;
    bool far;
    Str small;
    IpcShared memory;
} Bytes;

typedef struct WantRoom {
    u64 n;
} WantRoom;

typedef struct Memory {
    IpcShared memory;
} Memory;

typedef struct Told {
    u32 status;
    u32 headers;
    u64 duration, done;
    bool protected, anew;
    bool in_room;
    Str type;
    Str formats, configs;
    Str heads, data;
} Told;

typedef struct Setup {
    Str setup;
} Setup;

typedef struct Coded {
    Str packet;
    u32 cap;
} Coded;

typedef struct Sound {
    bool ok;
    Str samples;
} Sound;

typedef struct FormatHead {
    u32 kind, codec, encrypted, w, h, turn, primaries, transfer, matrix, full, rate, channels, bits,
        floats, big, law, frames, config;
} FormatHead;

typedef struct PacketHead {
    f64 pts, dts, dur;
    i32 track;
    u32 key;
    u64 n;
} PacketHead;

static const IpcMessage messages[] = {
    [MSG_STEP] = IPC_MESSAGE(Step, IPC_BROKER, IPC_NUM(Step, step, DEMUX_STEPS - 1),
                             IPC_NUM(Step, t, UINT64_MAX), IPC_NUM(Step, at, UINT64_MAX),
                             IPC_NUM(Step, size, UINT64_MAX), IPC_NUM(Step, far, 1)),
    [MSG_READ] =
        IPC_MESSAGE(Read, IPC_CHILD, IPC_NUM(Read, at, UINT64_MAX), IPC_NUM(Read, n, MAX_HEADER)),
    [MSG_BYTES] =
        IPC_MESSAGE(Bytes, IPC_BROKER, IPC_NUM(Bytes, status, MEDIA_BAD),
                    IPC_NUM(Bytes, size, UINT64_MAX), IPC_NUM(Bytes, far, 1),
                    IPC_BLOB(Bytes, small, INLINE_MAX), IPC_MEMORY(Bytes, memory, MAX_HEADER)),
    [MSG_WANT_ROOM] = IPC_MESSAGE(WantRoom, IPC_CHILD, IPC_NUM(WantRoom, n, MAX_PACKET)),
    [MSG_ROOM]      = IPC_MESSAGE(Memory, IPC_BROKER, IPC_MEMORY(Memory, memory, MAX_PACKET)),
    [MSG_TOLD]      = IPC_MESSAGE(
        Told, IPC_CHILD, IPC_NUM(Told, status, MEDIA_BAD), IPC_NUM(Told, headers, UINT32_MAX),
        IPC_NUM(Told, duration, UINT64_MAX), IPC_NUM(Told, done, UINT64_MAX),
        IPC_NUM(Told, protected, 1), IPC_NUM(Told, anew, 1), IPC_NUM(Told, in_room, 1),
        IPC_STR(Told, type, 32), IPC_BLOB(Told, formats, MAX_TRACKS * sizeof(FormatHead)),
        IPC_BLOB(Told, configs, FORMATS_MAX), IPC_BLOB(Told, heads, BATCH * sizeof(PacketHead)),
        IPC_BLOB(Told, data, INLINE_MAX)),
    [MSG_SETUP] = IPC_MESSAGE(Setup, IPC_BROKER, IPC_BLOB(Setup, setup, INLINE_MAX)),
    [MSG_CODED] = IPC_MESSAGE(Coded, IPC_BROKER, IPC_BLOB(Coded, packet, INLINE_MAX),
                              IPC_NUM(Coded, cap, 1 << 20)),
    [MSG_SOUND] =
        IPC_MESSAGE(Sound, IPC_CHILD, IPC_NUM(Sound, ok, 1), IPC_BLOB(Sound, samples, INLINE_MAX)),
};

const IpcProtocol demuxer_protocol = {"demuxer", messages, ARRAY_LEN(messages)};

/**
 * Return the bits of a number, for a message.
 * @param v (f64)
 * @return (u64)
 */
static u64 to_bits(f64 v) {
    u64 b;
    memcpy(&b, &v, sizeof b);
    return b;
}

/**
 * Return the number that has these bits.
 * @param b (u64)
 * @return (f64)
 */
static f64 from_bits(u64 b) {
    f64 v;
    memcpy(&v, &b, sizeof v);
    return v;
}

typedef struct Reading {
    IpcChannel* c;
    MediaDemuxer* d;
    Buf ahead;
    u64 ahead_at;
    u64 size;
    bool far, gone;
    MediaFormat* told[MAX_TRACKS];
    int ntold;
    u32 headers;
    MediaPacket next;
    bool has_next;
    Vorbis* vorbis;
} Reading;

/**
 * MediaReader.read in the child.
 * @param ud (void*)
 * @param at (u64)
 * @param out (void*)
 * @param n (size_t)
 * @return (int)
 */
static int read_far(void* ud, u64 at, void* out, size_t n) {
    Reading* r = ud;
    IpcIncoming in;
    if (at >= r->ahead_at && n <= r->ahead.n && at - r->ahead_at <= r->ahead.n - n) {
        memcpy(out, r->ahead.p + (at - r->ahead_at), n);
        return MEDIA_OK;
    }
    if (n > MAX_HEADER)
        return MEDIA_BAD;
    if (r->gone || !ipc_send(r->c, MSG_READ, 0, &(Read){at, n}) ||
        ipc_recv(r->c, &in, -1) != IPC_GOT || in.id != MSG_BYTES) {
        r->gone = true;
        return MEDIA_BAD;
    }
    const Bytes* b = in.body;
    r->size        = b->size;
    r->far         = b->far;
    if (b->status != MEDIA_OK)
        return (int)b->status;
    if (b->memory.size) {
        IpcShm m;
        if (!ipc_shm_open(&m, &b->memory, false))
            return MEDIA_BAD;
        const bool ok = ipc_shm_read(&m, 0, out, n);
        ipc_shm_free(&m);
        return ok ? MEDIA_OK : MEDIA_BAD;
    }
    if (b->small.n < n)
        return MEDIA_BAD;
    memcpy(out, b->small.p, n);
    r->ahead.n  = 0;
    r->ahead_at = at;
    buf_puts(&r->ahead, b->small);
    return MEDIA_OK;
}

/**
 * MediaReader.size in the child.
 * @param ud (void*)
 * @return (u64)
 */
static u64 size_far(void* ud) { return ((Reading*)ud)->size; }

/**
 * MediaReader.far in the child.
 * @param ud (void*)
 * @return (bool)
 */
static bool far_far(void* ud) { return ((Reading*)ud)->far; }

/**
 * Tell whether the tracks have other formats than the broker knows of.
 * @param r (const Reading*)
 * @return (bool)
 */
static bool formats_new(const Reading* r) {
    return r->ntold != r->d->ntracks ||
           memcmp(r->told, r->d->tracks, sizeof *r->told * (size_t)r->ntold) != 0;
}

/**
 * Write down all formats, and remember that the broker has them.
 * @param r (Reading*)
 * @param heads (Buf*)
 * @param configs (Buf*)
 * @return (bool) false when they are absurdly large
 */
static bool put_formats(Reading* r, Buf* heads, Buf* configs) {
    for (int i = 0; i < r->ntold; i++)
        media_format_unref(r->told[i]);
    r->ntold = r->d->ntracks;
    for (int i = 0; i < r->ntold; i++) {
        const MediaFormat* f = r->told[i] = media_format_ref(r->d->tracks[i]);
        const FormatHead h                = {.kind      = f->kind,
                                             .codec     = f->codec,
                                             .encrypted = f->encrypted,
                                             .w         = (u32)f->w,
                                             .h         = (u32)f->h,
                                             .turn      = (u32)f->turn,
                                             .primaries = f->primaries,
                                             .transfer  = f->transfer,
                                             .matrix    = f->matrix,
                                             .full      = f->full,
                                             .rate      = (u32)f->rate,
                                             .channels  = (u32)f->channels,
                                             .bits      = (u32)f->bits,
                                             .floats    = f->floats,
                                             .big       = f->big,
                                             .law       = f->law,
                                             .frames    = (u32)f->frames,
                                             .config    = (u32)f->config.n};
        buf_put(heads, &h, sizeof h);
        buf_puts(configs, buf_str(&f->config));
    }
    return configs->n <= FORMATS_MAX;
}

/**
 * Put a packet that does not fit into a message into memory of the broker.
 * @param r (Reading*)
 * @param p (const MediaPacket*)
 * @return (bool)
 */
static bool put_large(Reading* r, const MediaPacket* p) {
    IpcIncoming in;
    IpcShm room;
    if (!ipc_send(r->c, MSG_WANT_ROOM, 0, &(WantRoom){p->n}) ||
        ipc_recv(r->c, &in, -1) != IPC_GOT || in.id != MSG_ROOM ||
        !ipc_shm_open(&room, &((const Memory*)in.body)->memory, true))
        return false;
    const bool ok = ipc_shm_write(&room, 0, p->data, p->n);
    ipc_shm_free(&room);
    return ok;
}

/**
 * Forget the packet that waits for the next answer.
 * @param r (Reading*)
 * @return (void)
 */
static void drop_next(Reading* r) {
    if (r->has_next)
        media_packet_free(&r->next);
    r->has_next = false;
}

/**
 * Read packets for one answer: some small ones, or one that is large. Those of a new format wait
 * for the next answer, which brings that.
 * @param r (Reading*)
 * @param t (Told*)
 * @param heads (Buf*)
 * @param data (Buf*)
 * @return (bool)
 */
static bool put_packets(Reading* r, Told* t, Buf* heads, Buf* data) {
    t->status = MEDIA_OK;
    while (heads->n < BATCH * sizeof(PacketHead) && data->n < BATCH_BYTES && !t->in_room) {
        if (!r->has_next)
            t->status = (u32)media_demux_next(r->d, &r->next);
        r->has_next = t->status == MEDIA_OK;
        if (!r->has_next)
            return true;
        if (!r->next.fmt) {
            drop_next(r);
            continue;
        }
        if (heads->n && (formats_new(r) || r->next.n > INLINE_MAX - data->n))
            return true;
        const MediaPacket* p = &r->next;
        buf_put(heads, &(PacketHead){p->pts, p->dts, p->dur, p->track, p->key, p->n},
                sizeof(PacketHead));
        t->in_room = p->n > INLINE_MAX;
        if (t->in_room && !put_large(r, p))
            return false;
        if (!t->in_room)
            buf_put(data, p->data, p->n);
        t->anew = formats_new(r);
        drop_next(r);
        if (t->anew)
            return true;
    }
    return true;
}

/**
 * Do a step and tell the broker how it went.
 * @param r (Reading*)
 * @param s (const Step*)
 * @return (bool)
 */
static bool do_step(Reading* r, const Step* s) {
    Buf heads = {0}, data = {0}, formats = {0}, configs = {0};
    Told t        = {.status = MEDIA_OK};
    const u64 at  = s->at;
    const f64 to  = from_bits(s->t);
    const u32 how = s->step;
    r->size       = s->size;
    r->far        = s->far;
    if (!r->d)
        r->d = media_demux_new((MediaReader){r, read_far, size_far, far_far});
    if (how != DEMUX_NEXT && how != DEMUX_HEADER)
        drop_next(r);
    bool ok = true;
    if (how == DEMUX_HEADER) {
        r->d->whole = at;
        t.status    = (u32)media_demux_header(r->d);
    } else if (how == DEMUX_NEXT)
        ok = put_packets(r, &t, &heads, &data);
    else if (how == DEMUX_SEEK)
        t.status = (u32)media_demux_seek(r->d, to);
    else {
        r->ahead.n = 0;
        media_demux_jump(r->d, at);
    }
    const bool held = heads.n && !t.anew && formats_new(r);
    t.anew          = !held && formats_new(r);
    if (held && t.status == MEDIA_END)
        t.status = MEDIA_WAIT;
    if (t.anew)
        ok = put_formats(r, &formats, &configs) && ok;
    if (!held)
        r->headers = r->d->headers;
    const char* type = media_demux_type(r->d);
    t.headers        = r->headers;
    t.duration       = to_bits(r->d->duration);
    t.done           = r->d->done;
    t.protected      = r->d->protected;
    t.type           = type ? str_c(type) : S("");
    t.formats        = buf_str(&formats);
    t.configs        = buf_str(&configs);
    t.heads          = buf_str(&heads);
    t.data           = buf_str(&data);
    ok               = ok && !r->gone && ipc_send(r->c, MSG_TOLD, 0, &t);
    buf_free(&heads);
    buf_free(&data);
    buf_free(&formats);
    buf_free(&configs);
    return ok;
}

/**
 * Decode a packet of Vorbis for the broker.
 * @param r (Reading*)
 * @param c (const Coded*)
 * @return (bool)
 */
static bool do_sound(Reading* r, const Coded* c) {
    const int channels = r->vorbis ? vorbis_channels(r->vorbis) : 1;
    const size_t each  = (size_t)channels * sizeof(f32);
    const int cap      = (int)MIN((size_t)c->cap, INLINE_MAX / each);
    f32* out           = xmalloc((size_t)MAX(cap, 1) * each);
    const int n        = r->vorbis ? vorbis_decode(r->vorbis, c->packet, out, cap) : -1;
    const Str sound    = str_n((const char*)out, (size_t)MAX(n, 0) * each);
    const bool ok      = ipc_send(r->c, MSG_SOUND, 0, &(Sound){n >= 0, sound});
    free(out);
    return ok;
}

/**
 * Take files apart for the broker until it goes away.
 * @param c (IpcChannel*)
 * @return (void)
 */
void demuxer_run(IpcChannel* c) {
    Reading r = {.c = c};
    IpcIncoming in;
    bool ok = true;
    while (ok && ipc_recv(c, &in, -1) == IPC_GOT) {
        if (in.id == MSG_STEP) {
            ok = do_step(&r, in.body);
        } else if (in.id == MSG_SETUP) {
            vorbis_free(r.vorbis);
            r.vorbis = vorbis_new(((const Setup*)in.body)->setup);

            const f32 channels = r.vorbis ? (f32)vorbis_channels(r.vorbis) : 0;
            ok                 = ipc_send(
                c, MSG_SOUND, 0,
                &(Sound){r.vorbis != NULL, str_n((const char*)&channels, sizeof channels)});
        } else {
            ok = in.id == MSG_CODED && do_sound(&r, in.body);
        }
    }
}

typedef struct Away {
    SbProcess* process;
    MediaReader r;
    MediaFormat* tracks[MAX_TRACKS];
    MediaFacts facts;
    char type[33];
    MediaPacket waiting[BATCH];
    int nwaiting, at;
    int after;
    IpcShm room;
    int channels;
    bool dead;
} Away;

static atomic_int g_files;

/**
 * End the child for good: whatever is asked now fails.
 * @param a (Away*)
 * @return (void)
 */
static void give_up(Away* a) {
    if (a->process) {
        sandbox_end(a->process);
        atomic_fetch_sub(&g_files, 1);
    }
    a->process = NULL;
    a->dead    = true;
}

/**
 * Drop the packets that nobody has asked for yet.
 * @param a (Away*)
 * @return (void)
 */
static void drop_waiting(Away* a) {
    for (; a->at < a->nwaiting; a->at++)
        media_packet_free(&a->waiting[a->at]);
    a->at = a->nwaiting = 0;
    a->after            = MEDIA_OK;
}

/**
 * Make sure that there is a child.
 * @param a (Away*)
 * @return (bool)
 */
static bool have_child(Away* a) {
    if (a->process || a->dead)
        return !a->dead;
    if (atomic_fetch_add(&g_files, 1) >= FILES_MAX || !(a->process = sandbox_take(SB_MEDIA))) {
        atomic_fetch_sub(&g_files, 1);
        a->dead = true;
        return false;
    }
    ipc_set_protocol(sandbox_channel(a->process), &demuxer_protocol);
    return true;
}

/**
 * MediaElsewhere.demux_open. The child starts with the first step.
 * @param r (MediaReader)
 * @return (void*)
 */
static void* away_open(MediaReader r) {
    Away* a           = xcalloc(1, sizeof *a);
    a->r              = r;
    a->facts.duration = NAN;
    a->facts.tracks   = a->tracks;
    a->room.peer      = IPC_NO_HANDLE;
    return a;
}

/**
 * MediaElsewhere.demux_close and vorbis_close.
 * @param my (void*)
 * @return (void)
 */
static void away_close(void* my) {
    Away* a = my;
    drop_waiting(a);
    for (int i = 0; i < a->facts.ntracks; i++)
        media_format_unref(a->tracks[i]);
    ipc_shm_free(&a->room);
    give_up(a);
    free(a);
}

/**
 * Read what is asked for, and with a few bytes also those behind them, if they are there: they will
 * be asked for next. More is tried first, as a file takes note of the last read that failed.
 * @param a (Away*)
 * @param q (const Read*)
 * @param size (u64)
 * @param out (Buf*)
 * @return (int)
 */
static int read_with_more(Away* a, const Read* q, u64 size, Buf* out) {
    u64 n = MAX(q->n, AHEAD);
    if (q->at > UINT64_MAX - n)
        return MEDIA_END;
    if (size != UINT64_MAX)
        n = MAX(q->n, MIN(n, size - MIN(q->at, size)));
    buf_reserve(out, n);
    int st = a->r.read(a->r.ud, q->at, out->p, n);
    while (st != MEDIA_OK && n > q->n) {
        n  = a->r.size ? q->n : MAX(q->n, n / 4);
        st = a->r.read(a->r.ud, q->at, out->p, n);
    }
    out->n = st == MEDIA_OK ? n : 0;
    return st;
}

/**
 * Give the child bytes of the file.
 * @param a (Away*)
 * @param q (const Read*)
 * @return (bool)
 */
static bool give_bytes(Away* a, const Read* q) {
    const u64 size = a->r.size ? a->r.size(a->r.ud) : UINT64_MAX;
    Bytes b        = {.status = MEDIA_BAD, .memory.h = IPC_NO_HANDLE};
    IpcShm m       = {.peer = IPC_NO_HANDLE};
    Buf small      = {0};
    if (q->n > INLINE_MAX) {
        if (q->at <= UINT64_MAX - q->n && q->at + q->n <= size) {
            char* all = xmalloc(q->n);
            b.status  = (u32)a->r.read(a->r.ud, q->at, all, q->n);
            if (b.status == MEDIA_OK && ipc_shm_new(&m, q->n, false)) {
                ipc_shm_write(&m, 0, all, q->n);
                b.memory = ipc_shm_share(&m);
            } else if (b.status == MEDIA_OK) {
                b.status = MEDIA_BAD;
            }
            free(all);
        } else {
            b.status = MEDIA_END;
        }
    } else {
        b.status = (u32)read_with_more(a, q, size, &small);
        b.small  = buf_str(&small);
    }
    b.size        = a->r.size ? a->r.size(a->r.ud) : UINT64_MAX;
    b.far         = a->r.far && a->r.far(a->r.ud);
    const bool ok = ipc_send(sandbox_channel(a->process), MSG_BYTES, 0, &b);
    buf_free(&small);
    ipc_shm_free(&m);
    return ok;
}

/**
 * Wait for the answer to a question, and meanwhile give the child what it asks for.
 * @param a (Away*)
 * @param id (u32)
 * @param in (IpcIncoming*)
 * @return (bool)
 */
static bool answer(Away* a, u32 id, IpcIncoming* in) {
    const f64 end = now_ms() + ANSWER_MS;
    for (;;) {
        const IpcResult r = ipc_recv(sandbox_channel(a->process), in, LOOK_MS);
        if (now_ms() > end || (r != IPC_GOT && r != IPC_NOTHING))
            return false;
        if (r == IPC_NOTHING) {
            if (sandbox_footprint(a->process) > sandbox_limits[SB_MEDIA].memory)
                return false;
            continue;
        }
        if (in->id == id)
            return true;
        if (id != MSG_TOLD)
            return false;
        if (in->id == MSG_READ) {
            const Read q = *(const Read*)in->body;
            if (!give_bytes(a, &q))
                return false;
            continue;
        }
        const u64 n = in->id == MSG_WANT_ROOM ? ((const WantRoom*)in->body)->n : 0;
        ipc_shm_free(&a->room);
        if (!n || !ipc_shm_new(&a->room, n, true) ||
            !ipc_send(sandbox_channel(a->process), MSG_ROOM, 0, &(Memory){ipc_shm_share(&a->room)}))
            return false;
    }
}

/**
 * Tell whether what a child says of sound is something that a container can have.
 * @param h (const FormatHead*)
 * @return (bool)
 */
static bool sane_sound(const FormatHead* h) {
    const bool bits = h->bits == 8 || h->bits == 16 || h->bits == 24 || h->bits == 32 ||
                      h->bits == 64 || (!h->bits && h->codec != CODEC_PCM);
    return h->rate <= 1 << 20 && h->channels <= CHANNELS_MAX && h->floats < 2 && h->big < 2 &&
           h->law < 3 && h->frames <= 1 << 20 && (h->kind == MEDIA_VIDEO || bits) &&
           (h->codec != CODEC_PCM || (h->channels && (!h->floats || h->bits >= 32)));
}

/**
 * Tell whether a format of a child is one that a container can have.
 * @param h (const FormatHead*)
 * @return (bool)
 */
static bool sane(const FormatHead* h) {
    return h->kind < MEDIA_KINDS && h->codec < CODEC_COUNT && h->encrypted < 2 &&
           h->w <= SIDE_MAX && h->h <= SIDE_MAX && h->turn < 4 && h->primaries < 256 &&
           h->transfer < 256 && h->matrix < 256 && h->full < 2 && sane_sound(h);
}

/**
 * Take over the formats that a child names.
 * @param a (Away*)
 * @param t (const Told*)
 * @return (bool)
 */
static bool take_formats(Away* a, const Told* t) {
    const size_t n = t->formats.n / sizeof(FormatHead);
    size_t at      = 0;
    if (t->formats.n % sizeof(FormatHead) || n > MAX_TRACKS)
        return false;
    for (int i = 0; i < a->facts.ntracks; i++)
        media_format_unref(a->tracks[i]);
    a->facts.ntracks = 0;
    for (size_t i = 0; i < n; i++) {
        FormatHead h;
        memcpy(&h, t->formats.p + i * sizeof h, sizeof h);
        if (!sane(&h) || h.config > t->configs.n - at)
            return false;
        MediaFormat* f = media_format_new((MediaKind)h.kind, (MediaCodec)h.codec);
        f->encrypted   = h.encrypted;
        f->w           = (int)h.w;
        f->h           = (int)h.h;
        f->turn        = (int)h.turn;
        f->primaries   = (u8)h.primaries;
        f->transfer    = (u8)h.transfer;
        f->matrix      = (u8)h.matrix;
        f->full        = h.full;
        f->rate        = (int)h.rate;
        f->channels    = (int)h.channels;
        f->bits        = (int)h.bits;
        f->floats      = h.floats;
        f->big         = h.big;
        f->law         = (u8)h.law;
        f->frames      = (int)h.frames;
        buf_puts(&f->config, str_n(t->configs.p + at, h.config));
        at += h.config;
        a->tracks[a->facts.ntracks++] = f;
    }
    return at == t->configs.n;
}

/**
 * Take over the packets of an answer.
 * @param a (Away*)
 * @param t (const Told*)
 * @return (bool)
 */
static bool take_packets(Away* a, const Told* t) {
    const size_t n = t->heads.n / sizeof(PacketHead);
    size_t at      = 0;
    if (t->heads.n % sizeof(PacketHead) || (t->in_room && (n != 1 || t->data.n)))
        return false;
    for (size_t i = 0; i < n; i++) {
        PacketHead h;
        memcpy(&h, t->heads.p + i * sizeof h, sizeof h);
        if (!isfinite(h.pts) || !isfinite(h.dts) || !isfinite(h.dur) || h.key > 1 || h.track < 0 ||
            h.track >= a->facts.ntracks || h.n > (t->in_room ? a->room.n : t->data.n - at))
            return false;
        MediaPacket p = {.pts   = h.pts,
                         .dts   = h.dts,
                         .dur   = h.dur,
                         .key   = h.key,
                         .track = h.track,
                         .n     = h.n,
                         .data  = xmalloc(h.n ? h.n : 1)};
        if (t->in_room)
            ipc_shm_read(&a->room, 0, p.data, p.n);
        else
            memcpy(p.data, t->data.p + at, p.n);
        at += t->in_room ? 0 : h.n;
        a->waiting[a->nwaiting++] = p;
    }
    ipc_shm_free(&a->room);
    return at == t->data.n;
}

/**
 * Take over what a child tells at the end of a step.
 * @param a (Away*)
 * @param t (const Told*)
 * @return (bool)
 */
static bool take_all(Away* a, const Told* t) {
    if (t->anew && !take_formats(a, t))
        return false;
    snprintf(a->type, sizeof a->type, STR_FMT, STR_ARG(t->type));
    const f64 duration = from_bits(t->duration);
    a->facts.duration  = duration >= 0 ? duration : NAN;
    a->facts.protected = t->protected;
    a->facts.done      = t->done;
    a->facts.headers   = t->headers;
    a->facts.type      = str_c(a->type);
    return take_packets(a, t);
}

/**
 * Have a step done by the child.
 * @param a (Away*)
 * @param s (const Step*)
 * @return (int)
 */
static int ask(Away* a, const Step* s) {
    IpcIncoming in;
    if (!have_child(a))
        return MEDIA_BAD;
    if (!ipc_send(sandbox_channel(a->process), MSG_STEP, 0, s) || !answer(a, MSG_TOLD, &in) ||
        !take_all(a, in.body)) {
        LOGW("sandbox", "a media reader fell over a file: %s",
             ipc_why(sandbox_channel(a->process)));
        give_up(a);
        drop_waiting(a);
        return MEDIA_BAD;
    }
    return (int)((const Told*)in.body)->status;
}

/**
 * MediaElsewhere.demux.
 * @param my (void*)
 * @param step (DemuxStep)
 * @param t (f64)
 * @param at (u64)
 * @param out (MediaPacket*)
 * @param facts (MediaFacts*)
 * @return (int)
 */
static int away_step(void* my, DemuxStep step, f64 t, u64 at, MediaPacket* out, MediaFacts* facts) {
    Away* a = my;
    int st  = a->after;
    if (step != DEMUX_NEXT || a->at == a->nwaiting) {
        const bool known = step == DEMUX_NEXT && st != MEDIA_OK;
        drop_waiting(a);
        if (!known)
            st = ask(a, &(Step){.step = step,
                                .t    = to_bits(t),
                                .at   = at,
                                .size = a->r.size ? a->r.size(a->r.ud) : UINT64_MAX,
                                .far  = a->r.far && a->r.far(a->r.ud)});
        if (a->nwaiting)
            a->after = st == MEDIA_WAIT ? MEDIA_OK : st;
    }
    if (step == DEMUX_NEXT && a->at < a->nwaiting) {
        *out = a->waiting[a->at++];
        st   = MEDIA_OK;
    } else if (step == DEMUX_NEXT && st == MEDIA_OK) {
        st = MEDIA_BAD;
    }
    *facts = a->facts;
    return st;
}

/**
 * MediaElsewhere.vorbis_open.
 * @param setup (Str)
 * @return (void*)
 */
static void* sound_open(Str setup) {
    Away* a = away_open((MediaReader){0});
    IpcIncoming in;
    f32 channels = 0;
    if (setup.n <= INLINE_MAX && have_child(a) &&
        ipc_send(sandbox_channel(a->process), MSG_SETUP, 0, &(Setup){setup}) &&
        answer(a, MSG_SOUND, &in)) {
        const Sound* s = in.body;
        if (s->ok && s->samples.n == sizeof channels)
            memcpy(&channels, s->samples.p, sizeof channels);
    }
    a->channels = channels >= 1 && channels <= CHANNELS_MAX ? (int)channels : 0;
    if (a->channels)
        return a;
    away_close(a);
    return NULL;
}

/**
 * MediaElsewhere.vorbis_decode.
 * @param my (void*)
 * @param packet (Str)
 * @param out (f32*)
 * @param cap (int)
 * @param channels (int)
 * @return (int)
 */
static int sound_decode_away(void* my, Str packet, f32* out, int cap, int channels) {
    Away* a = my;
    IpcIncoming in;
    if (a->dead || channels != a->channels || packet.n > INLINE_MAX)
        return -1;
    if (!ipc_send(sandbox_channel(a->process), MSG_CODED, 0,
                  &(Coded){packet, (u32)MIN(cap, 1 << 20)}) ||
        !answer(a, MSG_SOUND, &in)) {
        give_up(a);
        return -1;
    }
    const Sound* s    = in.body;
    const size_t each = (size_t)channels * sizeof(f32);
    if (!s->ok || s->samples.n % each || s->samples.n / each > (size_t)cap)
        return -1;
    memcpy(out, s->samples.p, s->samples.n);
    for (size_t i = 0; i < s->samples.n / sizeof(f32); i++)
        out[i] = isfinite(out[i]) ? out[i] : 0;
    return (int)(s->samples.n / each);
}

/**
 * Read files of video and sound in children from now on; false when there is no program for them.
 * @return (bool)
 */
bool demuxer_install(void) {
    static const MediaElsewhere children = {away_open,  away_step,         away_close,
                                            sound_open, sound_decode_away, away_close};
    if (!sandbox_can_start(SB_MEDIA))
        return false;
    media_set_elsewhere(&children);
    return true;
}

/**
 * Read files that are opened from now on in this process again.
 * @return (void)
 */
void demuxer_uninstall(void) { media_set_elsewhere(NULL); }
