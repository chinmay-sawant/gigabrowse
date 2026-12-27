#ifndef MEDIA_PLAY_H
#define MEDIA_PLAY_H
#include "demux.h"

typedef struct SoundDecoder {
    MediaFormat* fmt;
    void* native;
    Vorbis* vorbis;
    const MediaElsewhere* away;
    void* there;
    f32* out;
    int cap;
} SoundDecoder;

SoundDecoder* sound_decoder_new(MediaFormat* f);
void sound_decoder_free(SoundDecoder* d);
int sound_decode(SoundDecoder* d, Str packet);
int sound_mix(const f32* in, int channels, int n, f32* out);

typedef struct Stretch {
    int rate, channels;
    int seq, over, seek;
    f32* tail;
    bool any;
    f64 rest;
} Stretch;

void stretch_init(Stretch* s, int rate, int channels);
void stretch_reset(Stretch* s);
void stretch_free(Stretch* s);
size_t stretch_needs(const Stretch* s);
size_t stretch_gives(const Stretch* s);
size_t stretch_run(Stretch* s, const f32* in, f64 speed, f32* out);

void* null_sink_open(int rate, int channels, void (*pull)(void* ud, f32* out, int n), void* ud);
void null_sink_close(void* sink);

void tap_join(MediaTap* t, int rate, int channels, void (*pull)(void* ud, f32* out, int n),
              void* ud);
#endif
