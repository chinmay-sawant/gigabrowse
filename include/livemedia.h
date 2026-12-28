#ifndef LIVEMEDIA_H
#define LIVEMEDIA_H
#include "media.h"

#define LIVE_RATE 48000

typedef struct LiveSource LiveSource;

typedef struct LiveListener {
    void* ud;
    void (*picture)(void* ud, MediaFrame* f);
    void (*sound)(void* ud, const f32* pcm, int n, int channels);
    void (*over)(void* ud);
} LiveListener;

LiveSource* live_new(MediaKind kind, void (*unused)(void* ud), void* ud);
LiveSource* live_ref(LiveSource* s);
void live_unref(LiveSource* s);
MediaKind live_kind(const LiveSource* s);
u32 live_listen(LiveSource* s, const LiveListener* l);
void live_unlisten(LiveSource* s, u32 id);
void live_picture(LiveSource* s, MediaFrame* f);
void live_sound(LiveSource* s, const f32* pcm, int n, int channels);
void live_over(LiveSource* s);
bool live_is_over(LiveSource* s);
void live_size(LiveSource* s, int* w, int* h, f64* rate);
f64 live_level(LiveSource* s);
MediaFrame* live_frame_new(Surface* s, f64 at);

typedef struct LiveFit {
    int w, h;
    f64 fps;
} LiveFit;

int live_mode_pick(const LiveFit* modes, int n, const LiveFit* need);

LiveSource* live_fitted(LiveSource* from, const LiveFit* fit, void (*gone)(void* ud), void* ud);

void live_refit(LiveSource* s, LiveSource* from, const LiveFit* fit);
void live_shut(LiveSource* s, bool shut);
LiveSource* live_behind(const LiveSource* s);

typedef struct LivePlayer LivePlayer;
LivePlayer* live_player_new(void (*news)(void* ud), void* ud);
void live_player_free(LivePlayer* p);
void live_player_add(LivePlayer* p, LiveSource* s);
void live_player_volume(LivePlayer* p, f64 v);
void live_player_play(LivePlayer* p, bool on);
MediaFrame* live_player_frame(LivePlayer* p);

typedef enum { RECORD_WEBM, RECORD_MP4 } RecordType;

typedef struct LiveRecorder LiveRecorder;

typedef struct RecordOptions {
    RecordType type;
    int video_bits, audio_bits;
    f64 slice;
    void (*piece)(void* ud, Str bytes, f64 at, bool last);
    void (*failed)(void* ud);
    void* ud;
} RecordOptions;

LiveRecorder* live_record(LiveSource* video, LiveSource* audio, const RecordOptions* o);
void live_record_pause(LiveRecorder* r, bool on);
void live_record_flush(LiveRecorder* r);
void live_record_stop(LiveRecorder* r);
void live_record_free(LiveRecorder* r);
#endif
