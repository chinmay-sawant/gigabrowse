#ifndef MEDIA_DEMUX_H
#define MEDIA_DEMUX_H
#include "media.h"
#include <math.h>

#define MAX_TRACKS 64
#define MAX_PACKET (64u << 20)
#define MAX_HEADER (128u << 20)

typedef struct DemuxOps {
    const char* type;
    size_t size;
    int (*header)(MediaDemuxer* d);
    int (*next)(MediaDemuxer* d, MediaPacket* out);
    int (*seek)(MediaDemuxer* d, f64 t);
    void (*jump)(MediaDemuxer* d, u64 at);
    void (*free)(MediaDemuxer* d);
} DemuxOps;

struct MediaDemuxer {
    MediaReader r;
    const DemuxOps* ops;
    void* my;
    MediaFormat* tracks[MAX_TRACKS];
    int ntracks;
    f64 duration;
    bool ready, protected;
    bool whole;
    u64 base;
    u64 done;
    u32 headers;
    const char* type;
    const MediaElsewhere* away;
    void* there;
};

const MediaElsewhere* media_elsewhere(void);

extern const DemuxOps mp4_ops, mkv_ops, ts_ops, ogg_ops, mp3_ops, adts_ops, flac_ops, wav_ops;

int demux_track_add(MediaDemuxer* d, MediaFormat* f);
int demux_take(MediaDemuxer* d, u64 at, size_t n, MediaPacket* out);
u64 demux_size(const MediaDemuxer* d);
bool demux_far(const MediaDemuxer* d);

bool aac_config(Str asc, int* rate, int* channels, int* frames);
int opus_packet_samples(Str p);
bool h264_size(Str sps, int* w, int* h);
void annexb_to_lengths(Str in, Buf* out);

typedef struct Vorbis Vorbis;
Vorbis* vorbis_new(Str setup);
void vorbis_free(Vorbis* v);
int vorbis_channels(const Vorbis* v);
int vorbis_decode(Vorbis* v, Str packet, f32* out, int cap);
int vorbis_samples(Vorbis* v, Str packet);

typedef struct AdtsHead {
    int size, header, rate, channels, samples;
    u8 asc[2];
} AdtsHead;

bool adts_parse(const u8* p, AdtsHead* out);

typedef struct Mp3Head {
    int size, rate, channels, samples, version, bitrate;
} Mp3Head;

bool mp3_parse(const u8* p, Mp3Head* out);

/**
 * Read a big-endian number of n bytes, at most 8.
 * @param p (const void*)
 * @param n (int)
 * @return (u64)
 */
static inline u64 be(const void* p, int n) {
    u64 v = 0;
    for (int i = 0; i < n; i++)
        v = v << 8 | ((const u8*)p)[i];
    return v;
}

/**
 * Read a little-endian number of n bytes, at most 8.
 * @param p (const void*)
 * @param n (int)
 * @return (u64)
 */
static inline u64 le(const void* p, int n) {
    u64 v = 0;
    for (int i = n; i-- > 0;)
        v = v << 8 | ((const u8*)p)[i];
    return v;
}

/**
 * Read n bytes at `at` of the container.
 * @param d (const MediaDemuxer*)
 * @param at (u64)
 * @param out (void*)
 * @param n (size_t)
 * @return (int)
 */
static inline int demux_read(const MediaDemuxer* d, u64 at, void* out, size_t n) {
    return at > UINT64_MAX - n ? MEDIA_END : d->r.read(d->r.ud, at, out, n);
}

typedef struct Bits {
    const u8* p;
    size_t n, at;
} Bits;

u32 bits_get(Bits* b, int n);
u32 bits_ue(Bits* b);
i32 bits_se(Bits* b);
#endif
