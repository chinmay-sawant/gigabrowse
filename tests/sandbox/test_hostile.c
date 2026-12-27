#include "children.h"
#include "image.h"
#include "../test.h"
#include <fcntl.h>
#include <pthread.h>
#include <sys/resource.h>
#include <unistd.h>

enum { WAIT_MS = 15000, FDS = 256 };

typedef struct Decode {
    u32 video;
    bool hide;
    Str small;
    u64 length;
    IpcShared memory;
    bool straight;
} Decode;

typedef struct Picture {
    bool ok, drawn, lossy, straight, fine;
    u32 w, h, nframes, loops, orientation;
    Str delays, pixels;
} Picture;

typedef struct Room {
    IpcShared memory;
} Room;

typedef struct Drawn {
    bool ok;
} Drawn;

enum { MSG_DECODE, MSG_PICTURE, MSG_ROOM, MSG_DRAWN, MSG_HANDLE };

#define ANY UINT32_MAX
static const IpcMessage messages[] = {
    IPC_MESSAGE(Decode, IPC_BROKER, IPC_NUM(Decode, video, ANY), IPC_NUM(Decode, hide, 1),
                IPC_BLOB(Decode, small, ANY), IPC_NUM(Decode, length, ANY),
                IPC_NUM(Decode, straight, 1), IPC_MEMORY(Decode, memory, UINT64_MAX)),
    IPC_MESSAGE(Picture, IPC_CHILD, IPC_NUM(Picture, ok, 1), IPC_NUM(Picture, drawn, 1),
                IPC_NUM(Picture, lossy, 1), IPC_NUM(Picture, straight, 1),
                IPC_NUM(Picture, fine, 1), IPC_NUM(Picture, w, ANY), IPC_NUM(Picture, h, ANY),
                IPC_NUM(Picture, nframes, ANY), IPC_NUM(Picture, loops, ANY),
                IPC_NUM(Picture, orientation, ANY), IPC_BLOB(Picture, delays, ANY),
                IPC_BLOB(Picture, pixels, ANY)),
    IPC_MESSAGE(Room, IPC_BROKER, IPC_MEMORY(Room, memory, UINT64_MAX)),
    IPC_MESSAGE(Drawn, IPC_CHILD, IPC_NUM(Drawn, ok, 1)),
    IPC_MESSAGE(Room, IPC_CHILD, IPC_MEMORY(Room, memory, UINT64_MAX)),
};
static const IpcProtocol lies = {"lies", messages, ARRAY_LEN(messages)};

typedef enum After { STAY, GO, REFUSE, SCRIBBLE, LEAVE } After;

typedef struct Lie {
    Picture said;
    u32 ndelays, npixels;
    After after;
    bool believed;
} Lie;

#define STILL .ok = true, .w = 4, .h = 4, .nframes = 1
#define LARGE .ok = true, .w = 1000, .h = 1000, .nframes = 1

static const Lie table[] = {
    {{STILL}, 4, 64, STAY, true},
    {{STILL}, 4, 64, GO, true},
    {{STILL, .straight = true}, 4, 64, STAY, true},
    {{STILL, .loops = 1 << 20, .orientation = 8}, 4, 64, STAY, true},
    {{STILL, .loops = 1 << 21}, 4, 64, STAY, false},
    {{STILL, .orientation = 9}, 4, 64, STAY, false},
    {{STILL}, 4, 63, STAY, false},
    {{STILL}, 4, 68, STAY, false},
    {{STILL}, 0, 64, STAY, false},
    {{STILL}, 8, 64, STAY, false},
    {{STILL, .drawn = true}, 4, 0, STAY, false},
    {{.ok = true, .w = 4, .h = 4}, 0, 64, STAY, false},
    {{.ok = true, .h = 4, .nframes = 1}, 4, 0, STAY, false},
    {{.ok = true, .w = 32767, .h = 32767, .nframes = 20000}, 80000, 64, STAY, false},
    {{.ok = true, .w = 1 << 31, .h = 2, .nframes = 1}, 4, 0, STAY, false},
    {{LARGE, .drawn = true}, 4, 0, STAY, false},
    {{LARGE}, 4, 0, STAY, true},
    {{LARGE}, 4, 0, GO, true},
    {{LARGE}, 4, 0, SCRIBBLE, true},
    {{LARGE}, 4, 0, REFUSE, false},
    {{LARGE}, 4, 0, LEAVE, false},
};

enum { LARGE_PICTURE = 16 };

enum { END = ARRAY_LEN(table), WRONG_MESSAGE, HANDLE, COUNT, TIRED };

/**
 * Ask for a room and do with it what the lie says.
 * @param c (IpcChannel*)
 * @param after (After)
 * @return (void)
 */
static void draw(IpcChannel* c, After after) {
    IpcIncoming in;
    IpcShm room;
    if (ipc_recv(c, &in, -1) != IPC_GOT || in.id != MSG_ROOM || after == LEAVE ||
        !ipc_shm_open(&room, &((const Room*)in.body)->memory, true))
        _exit(1);
    ipc_send(c, MSG_DRAWN, 0, &(Drawn){after != REFUSE});
    for (int i = 0; after == SCRIBBLE && i < 30; i++)
        memset(room.p, i, room.n);
    ipc_shm_free(&room);
}

/**
 * Answer as the first byte of the file says.
 * @param c (IpcChannel*)
 * @return (void)
 */
static void run(IpcChannel* c) {
    static char zeros[80000];
    u32 served = 0;
    IpcIncoming in;
    while (ipc_recv(c, &in, -1) == IPC_GOT) {
        const Decode* d = in.body;
        const u32 what  = (u8)d->small.p[0];
        served++;
        if (what == END)
            return;
        if (what == WRONG_MESSAGE)
            ipc_send(c, MSG_DRAWN, 0, &(Drawn){true});
        if (what == HANDLE)
            ipc_send(c, MSG_HANDLE, 0, &(Room){{.h = 1, .size = 1}});
        if (what == TIRED && served > 1)
            ipc_send(c, MSG_DRAWN, 0, &(Drawn){true});
        else if (what == COUNT || what == TIRED)
            ipc_send(
                c, MSG_PICTURE, 0,
                &(Picture){STILL, .loops = served, .delays = {zeros, 4}, .pixels = {zeros, 64}});
        if (what >= ARRAY_LEN(table))
            continue;
        const Lie* lie = &table[what];
        Picture said   = lie->said;
        said.delays    = str_n(zeros, lie->ndelays);
        said.pixels    = str_n(zeros, lie->npixels);
        ipc_send(c, MSG_PICTURE, 0, &said);
        if (said.w == 1000 && !said.drawn)
            draw(c, lie->after);
        if (lie->after == GO)
            return;
    }
}

/**
 * Decode a file of one byte.
 * @param what (u32)
 * @param owner (u64)
 * @return (Image*)
 */
static Image* ask(u32 what, u64 owner) {
    return decoder_decode(str_n(&(char){(char)what}, 1), owner, false);
}

/**
 * Hear every lie, from a fresh child and from one that was honest before.
 * @return (void)
 */
static void test_lies(void) {
    for (u32 owner = 0; owner < 2; owner++)
        for (u32 i = 0; i < COUNT; i++) {
            const bool want = i < ARRAY_LEN(table) && table[i].believed;
            Image* im       = ask(i, owner);
            CHECK((im != NULL) == want);
            if (im && want)
                CHECK(im->w == (int)table[i].said.w && im->nframes == 1 && im->density == 1 &&
                      im->frames[0].s->w == im->w && im->frames[0].s->h == im->h);
            image_free(im);
        }
}

/**
 * Hear every lie about a video, whose packets go to the same child until it falls over one.
 * @return (void)
 */
static void test_video_lies(void) {
    image_decode_elsewhere = decoder_decode;
    SbVideo* v             = decoder_video_open(IMAGE_VP8);
    image_decode_elsewhere = NULL;
    Image* im;
    for (u32 i = 0; i < COUNT; i++) {
        const bool want = i < ARRAY_LEN(table) && table[i].believed;
        decoder_video_next(v, str_n(&(char){(char)i}, 1), true, &im);
        if (want && !im)
            decoder_video_next(v, str_n(&(char){(char)i}, 1), true, &im);
        CHECK((im != NULL) == want);
        if (im)
            image_free(im);
    }
    decoder_video_close(v);
}

/**
 * A picture that fails in one child is tried once more in a new one, which goes on for its owner.
 * @return (void)
 */
static void test_again(void) {
    static const u32 row[][2] = {{COUNT, 1}, {TIRED, 1}, {COUNT, 2}};
    for (size_t i = 0; i < ARRAY_LEN(row); i++) {
        Image* im = ask(row[i][0], 77);
        CHECK(im && im->loops == (int)row[i][1]);
        image_free(im);
    }
}

/**
 * Count the open descriptors: each child holds one of ours, and each piece of shared memory.
 * @return (int)
 */
static int descriptors(void) {
    int n = 0;
    for (int fd = 0; fd < FDS; fd++)
        n += fcntl(fd, F_GETFD) >= 0;
    return n;
}

/**
 * Wait until as many descriptors are open as are wanted, and stay so: while children are being
 * started the number passes through many values.
 * @param want (int)
 * @return (bool)
 */
static bool settles(int want) {
    int held = 0;
    for (int waited = 0; held < 15 && waited < WAIT_MS; waited += 20) {
        held = descriptors() == want ? held + 1 : 0;
        usleep(20000);
    }
    return held == 15;
}

/**
 * A decoder serves the pictures of one owner one after the other, and is ended when none comes: the
 * memory it shares with the browser goes with it.
 * @param none (int) descriptors that are open without any child
 * @return (void)
 */
static void test_idle(int none) {
    static const u32 row[][3] = {
        {COUNT, 5, 1}, {COUNT, 5, 2}, {COUNT, 6, 1}, {LARGE_PICTURE, 5, 0}, {COUNT, 5, 4}};
    decoder_uninstall();
    CHECK(settles(none));
    for (size_t i = 0; i < ARRAY_LEN(row); i++) {
        Image* im = ask(row[i][0], row[i][1]);
        CHECK(im && im->loops == (int)row[i][2]);
        image_free(im);
    }
    CHECK(settles(none + 3));
    for (int i = 0; i < 2; i++) {
        Image* im = ask(COUNT, 5);
        CHECK(im && im->loops == 1);
        image_free(im);
        decoder_forget();
    }
    decoder_uninstall();
    CHECK(settles(none));
}

/**
 * Ask for spare children and send them away, over and over.
 * @param arg (void*)
 * @return (void*)
 */
static void* flicker(void* arg) {
    for (int i = 0; i < 60; i++) {
        sandbox_warm(SB_DECODER);
        usleep((useconds_t)(i % 7) * 700);
        if (i % 3)
            sandbox_cool();
        else
            sandbox_end(sandbox_take(SB_DECODER));
    }
    return NULL;
}

/**
 * Make, take and end spares from several threads; none is left over and none too many are kept.
 * @param none (int)
 * @return (void)
 */
static void test_spares(int none) {
    pthread_t threads[4];
    for (size_t i = 0; i < ARRAY_LEN(threads); i++)
        pthread_create(&threads[i], NULL, flicker, NULL);
    for (size_t i = 0; i < ARRAY_LEN(threads); i++)
        pthread_join(threads[i], NULL);
    sandbox_warm(SB_DECODER);
    CHECK(settles(none + 3));
    sandbox_cool();
    CHECK(settles(none));
}

/**
 * Decode in a program that was started without some of stdin, stdout and stderr, whose places are
 * then free for the channels: what it prints must not end up in one, and the channel must reach the
 * child whatever its number. The places are only taken away and given back while no thread starts a
 * child.
 * @param none (int)
 * @return (void)
 */
static void test_closed(int none) {
    for (int without = 1; without < 8; without++) {
        int kept[3], good = 0;
        fflush(NULL);
        sandbox_cool();
        CHECK(settles(none));
        for (int fd = 0; fd < 3; fd++) {
            kept[fd] = fcntl(fd, F_DUPFD_CLOEXEC, 10);
            if (without >> fd & 1)
                close(fd);
        }
        for (int i = 0; i < 5; i++) {
            Image* im = ask(COUNT, 0);
            good += im != NULL && (!(without & 2) || write(1, "x", 1) < 0);
            image_free(im);
        }
        sandbox_cool();
        const bool quiet = settles(none + 3 - __builtin_popcount((unsigned)without));
        for (int fd = 0; fd < 3; fd++) {
            dup2(kept[fd], fd);
            close(kept[fd]);
        }
        CHECK(quiet);
        CHECK(good == 5);
    }
}

typedef struct Load {
    Str text;
    IpcShared memory;
} Load;

static const IpcMessage loads[] = {IPC_MESSAGE(Load, IPC_BROKER, IPC_BLOB(Load, text, 200 << 10)),
                                   IPC_MESSAGE(Load, IPC_BROKER, IPC_MEMORY(Load, memory, 4096))};
static const IpcProtocol heavy  = {"loads", loads, ARRAY_LEN(loads)};

/**
 * Send much to a reader that stays some messages behind for ever: the queue must not keep what has
 * been read, and memory must arrive with the message it belongs to. What may only be read cannot be
 * mapped for writing.
 * @return (void)
 */
static void test_slow_reader(void) {
    enum { LAG = 20, MESSAGES = 3000 };

    IpcHandle ends[2];
    IpcIncoming in;
    IpcShm s, seen;
    struct rusage before, after;
    bool fine = true;
    CHECK(ipc_shm_new(&s, 4096, false) && ipc_pair(ends));
    IpcChannel* broker = ipc_open(ends[0], IPC_BROKER, &heavy);
    IpcChannel* child  = ipc_open(ends[1], IPC_CHILD, &heavy);
    char* much         = xcalloc(1, 200 << 10);
    getrusage(RUSAGE_SELF, &before);
    for (u32 i = 0; i < MESSAGES + LAG; i++) {
        if (i < MESSAGES)
            fine &= i % 3 ? ipc_send(broker, 0, i, &(Load){.text = str_n(much, 200 << 10)})
                          : ipc_send(broker, 1, i, &(Load){.memory = ipc_shm_share(&s)});
        if (i < LAG)
            continue;
        IpcResult r;
        while ((r = ipc_recv(child, &in, 0)) == IPC_NOTHING)
            fine &= ipc_recv(broker, &(IpcIncoming){0}, 0) == IPC_NOTHING;
        fine &= r == IPC_GOT && in.serial == i - LAG && in.id == !(in.serial % 3);
        if (fine && in.serial == 0) {
            const IpcShared* m = &((const Load*)in.body)->memory;
            CHECK(!ipc_shm_open(&seen, m, true));
            CHECK(ipc_shm_open(&seen, m, false));
            ipc_shm_free(&seen);
        }
    }
    getrusage(RUSAGE_SELF, &after);
    CHECK(fine);
#if defined(__APPLE__)
    CHECK(after.ru_maxrss - before.ru_maxrss < 100 << 20);
#else
    CHECK(after.ru_maxrss - before.ru_maxrss < 100 << 10);
#endif
    free(much);
    ipc_free(child);
    ipc_free(broker);
    ipc_shm_free(&s);
}

/**
 * Be the child, or test.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    static const SbWork works[] = {{SB_DECODER, &lies, run, NULL}, {SB_VIDEO, &lies, run, NULL}};
    if (argc == 2 && !strncmp(argv[1], "--sandbox", 9))
        return sandbox_child_main(argc, argv, works, ARRAY_LEN(works));
    CHECK(use_own_copy(argv[0]));
    CHECK(sandbox_can_start(SB_DECODER));
    const int none = descriptors();
    test_slow_reader();
    test_lies();
    test_video_lies();
    test_again();
    test_idle(none);
    test_spares(none);
    test_closed(none);
    decoder_uninstall();
    TEST_DONE();
}
