#define main demux_main
#include "../media/test_demux.c"
#undef main
#include "../../src/media/play.h"
#include "children.h"
#include "liar.h"
#include <signal.h>
#include <unistd.h>

/**
 * Compare what a file gives here and in a child.
 * @param s (Str)
 * @param step (u32)
 * @return (void)
 */
static void same_as_here(Str s, u32 step) {
    Blob f = {s.p, s.n, s.n, step != 0};
    demuxer_uninstall();
    const Sum here = read_all(&f, 0, INT_MAX, false);
    demuxer_install();
    const Sum there = read_all(&f, step, INT_MAX, false);
    CHECK(here.hash == there.hash && here.end == there.end && here.keys == there.keys);
}

/**
 * Read files of every kind here and there, and some with packets too large for a message.
 * @return (void)
 */
static void test_same(void) {
    for (int i = 0; i < MAKE_COUNT; i++) {
        Buf b = {0};
        make_file(&b, i, 200);
        same_as_here(buf_str(&b), 0);
        same_as_here(buf_str(&b), 5000);
        buf_free(&b);
    }
    Buf b = {0};
    buf_puts(&b, S("RIFF"));
    mk_le(&b, 40 << 20, 4);
    buf_puts(&b, S("WAVEfmt \x10\0\0\0\1\0\40\0"));
    mk_le(&b, 192000, 4);
    mk_le(&b, 192000 * 64, 4);
    buf_puts(&b, S("\200\0\40\0data"));
    mk_le(&b, 32 << 20, 4);
    mk_fill(&b, 3, 32 << 20);
    same_as_here(buf_str(&b), 0);
    buf_free(&b);
}

/**
 * End the child in the middle of a file: it is damaged from there on, and nothing else happens.
 * @return (void)
 */
static void test_killed(void) {
    char line[200];
    Buf b = {0};
    make_file(&b, MAKE_MKV, 5000);
    Blob f          = {b.p, b.n, b.n, false};
    MediaDemuxer* d = media_demux_new((MediaReader){&f, blob_read, blob_size, blob_far});
    MediaPacket p;
    CHECK(media_demux_next(d, &p) == MEDIA_OK);
    media_packet_free(&p);
    sandbox_cool();
    snprintf(line, sizeof line, "/usr/bin/pgrep -P %d | /usr/bin/xargs kill -9", (int)getpid());
    CHECK(system(line) == 0);
    int n = 0, r;
    while ((r = media_demux_next(d, &p)) == MEDIA_OK) {
        media_packet_free(&p);
        n++;
    }
    CHECK(r == MEDIA_BAD && n < 100);
    CHECK(media_demux_seek(d, 1) == MEDIA_BAD);
    CHECK(media_demux_next(d, &p) == MEDIA_BAD);
    media_demux_free(d);
    buf_free(&b);
}

/**
 * A stream whose pictures change their size all the time: each packet has the format it came with.
 * A new format may well be where the one before it was in the memory of the child.
 * @return (void)
 */
static void test_new_formats(void) {
    enum { HEADERS = 40, PICTURES = 5, SIDE = 24 };

    Buf b = {0};
    for (int i = 0; i < HEADERS; i++) {
        Buf one = {0};
        make_file(&one, MAKE_FRAG, PICTURES);
        const ptrdiff_t at = str_find(buf_str(&one), S("avc1"));
        CHECK(at > 0);
        one.p[at + 4 + SIDE + 1] = (char)(0x40 + i);
        buf_puts(&b, buf_str(&one));
        buf_free(&one);
    }
    for (int there = 0; there < 2; there++) {
        if (there)
            demuxer_install();
        else
            demuxer_uninstall();
        Blob f          = {b.p, b.n, b.n, false};
        MediaDemuxer* d = media_demux_new((MediaReader){.ud = &f, .read = blob_read});
        MediaPacket p;
        int n = 0, wrong = 0;
        while (media_demux_next(d, &p) == MEDIA_OK) {
            wrong += p.fmt->w != 0x140 + n++ / PICTURES;
            media_packet_free(&p);
        }
        if (wrong || n != HEADERS * PICTURES)
            printf("  %d packets, %d with the format of others, %d\n", n, wrong, there);
        CHECK(n == HEADERS * PICTURES && !wrong);
        media_demux_free(d);
    }
    buf_free(&b);
}

/**
 * Open more files than may be open at once: the first ones go on.
 * @return (void)
 */
static void test_many(void) {
    static MediaDemuxer* d[140];
    int good = 0;
    Buf b    = {0};
    make_file(&b, MAKE_MP4, 50);
    Blob f = {b.p, b.n, b.n, false};
    for (size_t i = 0; i < ARRAY_LEN(d); i++) {
        d[i] = media_demux_new((MediaReader){&f, blob_read, blob_size, blob_far});
        good += media_demux_header(d[i]) == MEDIA_OK;
    }
    CHECK(good == 128);
    for (size_t i = 0; i < ARRAY_LEN(d); i++)
        media_demux_free(d[i]);
    d[0] = media_demux_new((MediaReader){&f, blob_read, blob_size, blob_far});
    CHECK(media_demux_header(d[0]) == MEDIA_OK);
    media_demux_free(d[0]);
    buf_free(&b);
}

/**
 * Return a block that is as the broker expects it: n packets, most of the first track, or n empty
 * formats.
 * @param name (const char*)
 * @param n (u32)
 * @return (Str)
 */
static Str likely(const char* name, u32 n) {
    enum { FORMAT = 18 * sizeof(u32) };

    static struct {
        f64 pts, dts, dur;
        i32 track;
        u32 key;
        u64 n;
    } heads[8];

    static const char zeros[8 * FORMAT];
    for (size_t i = 0; i < ARRAY_LEN(heads); i++) {
        heads[i].pts   = (f64)i - 3;
        heads[i].track = liar_rnd(20) ? 0 : (i32)liar_rnd(5) - 1;
        heads[i].n     = sizeof heads[0];
    }
    if (!strcmp(name, "formats"))
        return str_n(zeros, (n + 1) * FORMAT);
    return strcmp(name, "configs") ? str_n((const char*)heads, n * sizeof heads[0]) : S("");
}

/**
 * Read files with children that lie; whatever comes of it, it comes to an end.
 * @return (void)
 */
static void test_liars(void) {
    Buf b = {0};
    make_file(&b, MAKE_MP4, 50);
    int packets = 0;
    log_level   = LOG_ERROR;
    for (int i = 0; i < 300; i++) {
        Blob f = {b.p, b.n, b.n, false};
        packets += read_all(&f, 0, 200, false).n[0];
        MediaFormat* v  = media_format_new(MEDIA_AUDIO, CODEC_VORBIS);
        v->channels     = 2;
        SoundDecoder* s = sound_decoder_new(v);
        for (int k = 0; s && k < 5; k++)
            sound_decode(s, S("abc"));
        sound_decoder_free(s);
        media_format_unref(v);
    }
    printf("  %d packets out of lies\n", packets);
    buf_free(&b);
}

/**
 * Measure how long reading files takes here and there.
 * @param n (int)
 * @param v (char**)
 * @return (int)
 */
static int measure(int n, char** v) {
    for (int i = 0; i < n; i++) {
        Buf b = {0};
        if (!file_read(v[i], &b))
            continue;
        Blob f     = {b.p, b.n, b.n, false};
        f64 ms[2]  = {INFINITY, INFINITY};
        int counts = 0;
        for (int k = 0; k < 20; k++) {
            if (k & 1)
                demuxer_install();
            else
                demuxer_uninstall();
            const f64 t = now_ms();
            const Sum s = read_all(&f, 0, INT_MAX, false);
            ms[k & 1]   = MIN(ms[k & 1], now_ms() - t);
            counts      = s.n[0] + s.n[1];
        }
        printf("%s: %zu bytes, %d packets, here %.2f ms, in a child %.2f ms\n", v[i], b.n, counts,
               ms[0], ms[1]);
        buf_free(&b);
    }
    return 0;
}

/**
 * Be the child, or test.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    const SbWork works[] = {
        {SB_MEDIA, &demuxer_protocol, is_liar(argv[0]) ? lying_child : demuxer_run, NULL}};
    liar_protocol = &demuxer_protocol;
    liar_block    = likely;
    if (argc == 2 && !strncmp(argv[1], "--sandbox", 9))
        return sandbox_child_main(argc, argv, works, ARRAY_LEN(works));
    CHECK(use_own_copy(argv[0]));
    CHECK(demuxer_install());
    if (argc > 2 && !strcmp(argv[1], "--measure"))
        return measure(argc - 2, argv + 2);
    const int failed = demux_main(argc, argv);
    if (argc > 2 || failed)
        return failed;
    test_same();
    test_new_formats();
    test_many();
    test_killed();
    CHECK(use_liars(argv[0]));
    test_liars();
    sandbox_cool();
    TEST_DONE();
}
