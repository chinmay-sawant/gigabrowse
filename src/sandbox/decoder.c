#include "internal.h"
#include "image.h"
#include <pthread.h>
#include <time.h>

enum {
    MSG_DECODE,
    MSG_PICTURE,
    MSG_ROOM,
    MSG_DRAWN,
    INLINE_MAX    = 256 << 10,
    FRAMES_MAX    = 20000,
    SIDE_MAX      = 32767,
    ANSWER_MS     = 30000,
    TRIES         = 2,
    LOOK_MS       = 100,
    IDLE_MS       = 5000,
    IDLE_CHILDREN = 8,
    PICTURES_EACH = 256
};

#define FILE_MAX (512ull << 20)
#define PIXELS_MAX (2ull << 30)
#define ROOM_MAX (FILE_MAX + PIXELS_MAX + 4096)
#define ROOM_KEPT (64u << 20)
#define DELAY_MAX 1e7f

typedef struct Decode {
    u32 video;
    bool hide;
    Str small;
    u64 length;
    IpcShared memory;
    bool straight;
} Decode;

typedef struct Picture {
    bool ok, drawn;
    bool lossy, straight;
    bool fine;
    u32 w, h, nframes, loops, orientation;
    Str delays, pixels;
} Picture;

typedef struct Room {
    IpcShared memory;
} Room;

typedef struct Drawn {
    bool ok;
} Drawn;

static const IpcMessage messages[] = {
    [MSG_DECODE] =
        IPC_MESSAGE(Decode, IPC_BROKER, IPC_NUM(Decode, video, IMAGE_AV1), IPC_NUM(Decode, hide, 1),
                    IPC_BLOB(Decode, small, INLINE_MAX), IPC_NUM(Decode, length, FILE_MAX),
                    IPC_NUM(Decode, straight, 1), IPC_MEMORY(Decode, memory, ROOM_MAX)),
    [MSG_PICTURE] = IPC_MESSAGE(
        Picture, IPC_CHILD, IPC_NUM(Picture, ok, 1), IPC_NUM(Picture, drawn, 1),
        IPC_NUM(Picture, lossy, 1), IPC_NUM(Picture, straight, 1), IPC_NUM(Picture, fine, 1),
        IPC_NUM(Picture, w, SIDE_MAX), IPC_NUM(Picture, h, SIDE_MAX),
        IPC_NUM(Picture, nframes, FRAMES_MAX), IPC_NUM(Picture, loops, 1 << 20),
        IPC_NUM(Picture, orientation, 8), IPC_BLOB(Picture, delays, FRAMES_MAX * sizeof(f32)),
        IPC_BLOB(Picture, pixels, INLINE_MAX)),
    [MSG_ROOM]  = IPC_MESSAGE(Room, IPC_BROKER, IPC_MEMORY(Room, memory, ROOM_MAX)),
    [MSG_DRAWN] = IPC_MESSAGE(Drawn, IPC_CHILD, IPC_NUM(Drawn, ok, 1)),
};

const IpcProtocol decoder_protocol = {"decoder", messages, ARRAY_LEN(messages)};

/**
 * Return where in a room the pixels begin when a file of n bytes is before them.
 * @param n (u64)
 * @return (u64)
 */
static u64 behind(u64 n) { return (n + 63) & ~63ull; }

/**
 * Copy all frames one after the other, without the gaps between rows.
 * @param im (const Image*)
 * @param to (u8*)
 * @return (void)
 */
static void pack(const Image* im, u8* to) {
    const size_t row = (size_t)im->w * 4;
    for (int i = 0; i < im->nframes; i++)
        for (int y = 0; y < im->h; y++, to += row)
            memcpy(to, im->frames[i].s->px + (size_t)y * (size_t)im->frames[i].s->stride, row);
}

/**
 * Tell whether every frame is there and of the picture's size, as the other side will assume.
 * @param im (const Image*)
 * @return (bool)
 */
static bool regular(const Image* im) {
    if (!im || im->nframes < 1 || im->nframes > FRAMES_MAX)
        return false;
    for (int i = 0; i < im->nframes; i++)
        if (!im->frames[i].s || im->frames[i].s->w != im->w || im->frames[i].s->h != im->h)
            return false;
    return (u64)im->w * (u64)im->h * 4 * (u64)im->nframes <= PIXELS_MAX;
}

/**
 * Describe a picture to the broker and put its pixels behind the file if they fit, or into the
 * larger room that comes when they do not. Many small ones travel with the message.
 * @param c (IpcChannel*)
 * @param im (const Image*)
 * @param room (IpcShm*)
 * @param at (u64)
 * @return (bool)
 */
static bool deliver(IpcChannel* c, const Image* im, IpcShm* room, u64 at) {
    const size_t bytes = (size_t)im->w * (size_t)im->h * 4 * (size_t)im->nframes;
    const bool drawn   = bytes > INLINE_MAX && room->n >= at && room->n - at >= bytes;
    Buf delays = {0}, pixels = {0};
    for (int i = 0; i < im->nframes; i++)
        buf_put(&delays, &im->frames[i].delay_ms, sizeof(f32));
    if (bytes <= INLINE_MAX) {
        buf_reserve(&pixels, bytes);
        pack(im, (u8*)pixels.p);
        pixels.n = bytes;
    } else if (drawn) {
        pack(im, room->p + at);
    }
    IpcIncoming in;
    bool ok = ipc_send(c, MSG_PICTURE, 0,
                       &(Picture){.ok          = true,
                                  .drawn       = drawn,
                                  .lossy       = im->lossy,
                                  .straight    = im->straight,
                                  .fine        = true,
                                  .w           = (u32)im->w,
                                  .h           = (u32)im->h,
                                  .nframes     = (u32)im->nframes,
                                  .loops       = (u32)CLAMP(im->loops, 0, 1 << 20),
                                  .orientation = (u32)CLAMP(im->orientation, 0, 8),
                                  .delays      = buf_str(&delays),
                                  .pixels      = buf_str(&pixels)});
    if (ok && !pixels.n && !drawn) {
        ok = ipc_recv(c, &in, -1) == IPC_GOT && in.id == MSG_ROOM;
        if (ok) {
            ipc_shm_free(room);
            ok = ipc_shm_open(room, &((const Room*)in.body)->memory, true) && room->n >= bytes;
        }
        if (ok)
            pack(im, room->p);
        ok = ipc_send(c, MSG_DRAWN, 0, &(Drawn){ok}) && ok;
    }
    buf_free(&delays);
    buf_free(&pixels);
    return ok;
}

/**
 * Decode what the broker sent.
 * @param d (const Decode*)
 * @param data (Str)
 * @param v (ImageVideo**) made when the first packet of a video comes
 * @param fine (bool*)
 * @return (Image*) NULL when there is no picture
 */
static Image* work(const Decode* d, Str data, ImageVideo** v, bool* fine) {
    if (!d->video) {
        Image* im = d->straight ? image_decode_straight(data) : image_decode(data);
        *fine     = im != NULL;
        return im;
    }
    Image* im = NULL;
    if (!*v)
        *v = image_video_new((int)d->video);
    *fine = image_video_next(*v, data, d->hide ? NULL : &im);
    return im;
}

/**
 * Decode pictures for the broker until it goes away.
 * @param c (IpcChannel*)
 * @return (void)
 */
void decoder_run(IpcChannel* c) {
    IpcShm room       = {.peer = IPC_NO_HANDLE};
    ImageVideo* video = NULL;
    bool fine         = false;
    IpcIncoming in;
    while (ipc_recv(c, &in, -1) == IPC_GOT && in.id == MSG_DECODE) {
        const Decode* d = in.body;
        const u64 at    = behind(d->length);
        if (d->memory.size) {
            ipc_shm_free(&room);
            if (!ipc_shm_open(&room, &d->memory, true))
                break;
        }
        const Str data = d->length ? str_n((const char*)room.p, d->length) : d->small;
        Image* im      = work(d, data, &video, &fine);
        const bool ok  = regular(im) ? deliver(c, im, &room, at)
                                     : ipc_send(c, MSG_PICTURE, 0, &(Picture){.fine = fine});
        if (im)
            image_free(im);
        if (!ok)
            break;
    }
}

typedef struct Decoder {
    SbProcess* process;
    u64 owner;
    IpcShm room;
    u32 pictures;
    f64 idle_since;
    u32 video;
    bool hide, fine;
    int w, h;
} Decoder;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static Decoder g_idle[IDLE_CHILDREN];
static bool g_sweeping;

/**
 * End a decoder for good.
 * @param d (Decoder*)
 * @return (void)
 */
static void retire(Decoder* d) {
    sandbox_end(d->process);
    ipc_shm_free(&d->room);
    *d = (Decoder){.room.peer = IPC_NO_HANDLE};
}

/**
 * Get a decoder that has only seen pictures of this owner, or none yet.
 * @param owner (u64)
 * @param out (Decoder*)
 * @return (bool)
 */
static bool borrow(u64 owner, Decoder* out) {
    *out = (Decoder){.owner = owner, .room.peer = IPC_NO_HANDLE};
    pthread_mutex_lock(&g_lock);
    for (int i = 0; owner && i < IDLE_CHILDREN && !out->process; i++)
        if (g_idle[i].process && g_idle[i].owner == owner) {
            *out      = g_idle[i];
            g_idle[i] = (Decoder){0};
        }
    pthread_mutex_unlock(&g_lock);
    if (!out->process && (out->process = sandbox_take(SB_DECODER)))
        ipc_set_protocol(sandbox_channel(out->process), &decoder_protocol);
    return out->process != NULL;
}

/**
 * Take a decoder that waits out of the list: the one that has done so for longest, if that is long
 * enough. *next: when to look again, 0 when none is left.
 * @param out (Decoder*)
 * @param next (f64*)
 * @return (bool)
 */
static bool take_stale(Decoder* out, f64* next) {
    Decoder* oldest = NULL;
    for (int i = 0; i < IDLE_CHILDREN; i++)
        if (g_idle[i].process && (!oldest || g_idle[i].idle_since < oldest->idle_since))
            oldest = &g_idle[i];
    *next = oldest ? oldest->idle_since + IDLE_MS : 0;
    if (!oldest || now_ms() < *next)
        return false;
    *out    = *oldest;
    *oldest = (Decoder){0};
    return true;
}

/**
 * Thread that ends decoders nobody has needed for a while, with the memory they share with us, and
 * itself after the last of them.
 * @param arg (void*)
 * @return (void*)
 */
static void* sweep(void* arg) {
    for (;;) {
        Decoder d;
        f64 next;
        pthread_mutex_lock(&g_lock);
        const bool stale = take_stale(&d, &next);
        g_sweeping       = stale || next;
        pthread_mutex_unlock(&g_lock);
        if (stale) {
            retire(&d);
            continue;
        }
        if (!next)
            return NULL;
        const int left = (int)MAX(next - now_ms(), 0) + 1;
        nanosleep(&(struct timespec){left / 1000, left % 1000 * 1000000l}, NULL);
    }
}

/**
 * Keep a decoder for the next picture of its owner; the one that waited longest makes room.
 * @param d (Decoder*)
 * @return (void)
 */
static void give_back(Decoder* d) {
    if (d->owner && ++d->pictures < PICTURES_EACH && d->room.n <= ROOM_KEPT) {
        pthread_t t;
        int at = 0;
        pthread_mutex_lock(&g_lock);
        while (at < IDLE_CHILDREN - 1 && g_idle[at].process)
            at++;
        Decoder old = g_idle[at];
        memmove(g_idle + 1, g_idle, sizeof *g_idle * (size_t)at);
        d->idle_since = now_ms();
        g_idle[0]     = *d;
        if (!g_sweeping && !pthread_create(&t, NULL, sweep, NULL)) {
            pthread_detach(t);
            g_sweeping = true;
        }
        pthread_mutex_unlock(&g_lock);
        *d = old;
    }
    if (d->process)
        retire(d);
}

/**
 * Wait for a certain answer of a decoder that may take neither too long nor too much memory.
 * @param d (Decoder*)
 * @param id (u32)
 * @param in (IpcIncoming*)
 * @return (IpcResult)
 */
static IpcResult answer(Decoder* d, u32 id, IpcIncoming* in) {
    const f64 end = now_ms() + ANSWER_MS;
    IpcResult r;
    while ((r = ipc_recv(sandbox_channel(d->process), in, LOOK_MS)) == IPC_NOTHING)
        if (now_ms() > end || sandbox_footprint(d->process) > sandbox_limits[SB_DECODER].memory)
            return IPC_BROKEN;
    return r == IPC_GOT && in->id != id ? IPC_BROKEN : r;
}

/**
 * Make an image of the numbers and pixels of a child. Everything it depends on is checked here: the
 * sizes against each other and against the pixels that are really there.
 * @param p (const Picture*)
 * @param delays (const f32*)
 * @param room (const IpcShm*)
 * @param start (u64)
 * @return (Image*)
 */
static Image* rebuild(const Picture* p, const f32* delays, const IpcShm* room, u64 start) {
    const size_t row = (size_t)p->w * 4, frame = row * p->h;
    Image* im       = xcalloc(1, sizeof *im);
    im->w           = (int)p->w;
    im->h           = (int)p->h;
    im->loops       = (int)p->loops;
    im->density     = 1;
    im->lossy       = p->lossy;
    im->straight    = p->straight;
    im->orientation = (int)p->orientation;
    im->frames      = xcalloc(p->nframes, sizeof *im->frames);
    for (u32 i = 0; i < p->nframes; i++) {
        Surface* s = surface_new(im->w, im->h);
        if (!s) {
            image_free(im);
            return NULL;
        }
        im->frames[im->nframes++] = (ImageFrame){
            .s = s, .delay_ms = delays[i] >= 0 && delays[i] <= DELAY_MAX ? delays[i] : 0};
        for (size_t y = 0; y < p->h; y++) {
            const size_t at = i * frame + y * row;
            void* to        = s->px + y * (size_t)s->stride;
            if (p->pixels.n)
                memcpy(to, p->pixels.p + at, row);
            else
                ipc_shm_read(room, start + at, to, row);
        }
    }
    return im;
}

/**
 * Make sure that the room of a decoder has so many bytes; *out is what the child has to be told.
 * @param d (Decoder*)
 * @param bytes (u64)
 * @param out (IpcShared*)
 * @return (bool)
 */
static bool make_room(Decoder* d, u64 bytes, IpcShared* out) {
    *out = (IpcShared){.h = IPC_NO_HANDLE};
    if (d->room.n >= bytes)
        return true;
    ipc_shm_free(&d->room);
    if (!ipc_shm_new(&d->room, bytes, true))
        return false;
    *out = ipc_shm_share(&d->room);
    return true;
}

/**
 * Give out a file that is too large for a message, with room for the pixels that its head tells of.
 * @param d (Decoder*)
 * @param data (Str)
 * @param ask (Decode*)
 * @return (bool)
 */
static bool prepare(Decoder* d, Str data, Decode* ask) {
    int w, h;
    const bool known =
        d->video ? (w = d->w, h = d->h, w > 0) : image_size(data, &w, &h) && w > 0 && h > 0;
    const u64 pixels = known ? (u64)w * (u64)h * 4 : 0, at = behind(data.n);
    *ask = (Decode){.video = d->video, .hide = d->hide, .small = data, .memory.h = IPC_NO_HANDLE};
    if (data.n <= INLINE_MAX && (pixels <= INLINE_MAX || pixels > PIXELS_MAX))
        return true;
    if (!make_room(d, at + (pixels <= PIXELS_MAX ? pixels : 0), &ask->memory))
        return false;
    if (data.n > INLINE_MAX) {
        ask->small  = S("");
        ask->length = data.n;
        return ipc_shm_write(&d->room, 0, data.p, data.n);
    }
    return true;
}

/**
 * Have one file decoded. IPC_GOT with *out NULL: the file is no picture. IPC_CLOSED: the child is
 * gone. IPC_BROKEN: it fell over this file, or worse.
 * @param d (Decoder*)
 * @param data (Str)
 * @param straight (bool)
 * @param out (Image**)
 * @return (IpcResult)
 */
static IpcResult ask(Decoder* d, Str data, bool straight, Image** out) {
    Decode ask;
    if (!prepare(d, data, &ask))
        return IPC_BROKEN;
    ask.straight  = straight;
    IpcChannel* c = sandbox_channel(d->process);
    IpcIncoming in;
    IpcResult r = ipc_send(c, MSG_DECODE, 0, &ask) ? answer(d, MSG_PICTURE, &in) : IPC_CLOSED;
    if (r != IPC_GOT)
        return r;
    Picture p       = *(const Picture*)in.body;
    const u64 bytes = (u64)p.w * p.h * 4 * p.nframes;
    u64 at          = behind(ask.length);
    d->fine         = p.fine;
    if (!p.ok)
        return IPC_GOT;
    if (!bytes || bytes > PIXELS_MAX || p.delays.n != p.nframes * sizeof(f32) ||
        (p.pixels.n && p.pixels.n != bytes) ||
        (p.drawn && (d->room.n < at || d->room.n - at < bytes)))
        return IPC_BROKEN;
    f32* delays = xmalloc(p.delays.n);
    memcpy(delays, p.delays.p, p.delays.n);
    if (!p.pixels.n && !p.drawn) {
        Room more;
        at = 0;
        ipc_shm_free(&d->room);
        r = make_room(d, bytes, &more.memory) && ipc_send(c, MSG_ROOM, 0, &more) &&
                    answer(d, MSG_DRAWN, &in) == IPC_GOT && ((const Drawn*)in.body)->ok
                ? IPC_GOT
                : IPC_BROKEN;
    }
    if (r == IPC_GOT)
        *out = rebuild(&p, delays, &d->room, at);
    free(delays);
    return r;
}

/**
 * Decode a picture in a child; NULL when it is none, or when two children fell over it: one may
 * have been stopped by something else, as on a machine that is short of memory.
 * @param data (Str)
 * @param owner (u64)
 * @param straight (bool)
 * @return (Image*)
 */
Image* decoder_decode(Str data, u64 owner, bool straight) {
    Image* im       = NULL;
    const f64 begun = now_ms();
    int tries       = 0;
    if (!data.n || data.n > FILE_MAX)
        return NULL;
    do {
        Decoder d;
        if (!borrow(tries ? 0 : owner, &d)) {
            tries++;
            continue;
        }
        d.owner           = owner;
        const bool used   = d.pictures > 0;
        const IpcResult r = ask(&d, data, straight, &im);
        if (r == IPC_GOT) {
            give_back(&d);
            return im;
        }
        const bool worn_out = r == IPC_CLOSED && used;
        if (!worn_out)
            LOGW("sandbox", "a decoder fell over a picture: %s",
                 ipc_why(sandbox_channel(d.process)));
        retire(&d);
        tries += !worn_out;
    } while (tries < TRIES && now_ms() - begun < ANSWER_MS / 2.0);
    return NULL;
}

/**
 * Decode the pictures of pages in children from now on; false when there is no program for them.
 * @return (bool)
 */
bool decoder_install(void) {
    if (!sandbox_can_start(SB_DECODER))
        return false;
    image_decode_elsewhere = decoder_decode;
    sandbox_warm(SB_DECODER);
    return true;
}

/**
 * End the decoders that wait for more pictures of their owner, with the pixels they still hold.
 * @return (void)
 */
void decoder_forget(void) {
    for (int i = 0; i < IDLE_CHILDREN; i++) {
        pthread_mutex_lock(&g_lock);
        Decoder d = g_idle[i];
        g_idle[i] = (Decoder){0};
        pthread_mutex_unlock(&g_lock);
        if (d.process)
            retire(&d);
    }
}

/**
 * End all decoders and decode in this process again.
 * @return (void)
 */
void decoder_uninstall(void) {
    image_decode_elsewhere = NULL;
    decoder_forget();
    sandbox_cool();
}

enum { VIDEOS_MOST = 64 };

static int g_videos;

struct SbVideo {
    int codec;
    ImageVideo* here;
    Decoder there;
};

/**
 * Start decoding a video; its child starts with the first packet.
 * @param codec (int)
 * @return (SbVideo*)
 */
SbVideo* decoder_video_open(int codec) {
    SbVideo* v = xcalloc(1, sizeof *v);
    v->codec   = codec;
    if (!image_decode_elsewhere)
        v->here = image_video_new(codec);
    v->there.room.peer = IPC_NO_HANDLE;
    return v;
}

/**
 * End the child of a video.
 * @param d (Decoder*)
 * @return (void)
 */
static void end_video(Decoder* d) {
    retire(d);
    __atomic_sub_fetch(&g_videos, 1, __ATOMIC_RELAXED);
}

/**
 * Get a child for a video; false when there are too many or none can start.
 * @param d (Decoder*)
 * @return (bool)
 */
static bool begin_video(Decoder* d) {
    if (__atomic_add_fetch(&g_videos, 1, __ATOMIC_RELAXED) <= VIDEOS_MOST)
        *d = (Decoder){.process = sandbox_take(SB_VIDEO), .room.peer = IPC_NO_HANDLE};
    if (!d->process) {
        __atomic_sub_fetch(&g_videos, 1, __ATOMIC_RELAXED);
        return false;
    }
    ipc_set_protocol(sandbox_channel(d->process), &decoder_protocol);
    return true;
}

/**
 * End a video; NULL is allowed.
 * @param v (SbVideo*)
 * @return (void)
 */
void decoder_video_close(SbVideo* v) {
    if (!v)
        return;
    image_video_free(v->here);
    if (v->there.process)
        end_video(&v->there);
    free(v);
}

/**
 * Decode the next packet of a video. When its child falls over one, the next packet gets a new
 * child, and the video goes on at the next key frame.
 * @param v (SbVideo*)
 * @param packet (Str)
 * @param show (bool)
 * @param out (Image**)
 * @return (bool)
 */
bool decoder_video_next(SbVideo* v, Str packet, bool show, Image** out) {
    Decoder* d = &v->there;
    *out       = NULL;
    if (v->here)
        return image_video_next(v->here, packet, show ? out : NULL);
    if (!packet.n || packet.n > FILE_MAX)
        return false;
    if (!d->process && !begin_video(d))
        return false;
    d->video = (u32)v->codec;
    d->hide  = !show;
    if (ask(d, packet, false, out) != IPC_GOT) {
        LOGW("sandbox", "a decoder fell over a video: %s", ipc_why(sandbox_channel(d->process)));
        end_video(d);
        return false;
    }
    if (*out) {
        d->w = (*out)->w;
        d->h = (*out)->h;
    }
    return d->fine;
}
