#include "tracks.h"
#include "webaudio.h"

/**
 * LiveListener.sound: hand it to the contexts.
 * @param ud (void*) AudioPipe
 * @param pcm (const f32*)
 * @param n (int)
 * @param channels (int)
 * @return (void)
 */
static void on_sound(void* ud, const f32* pcm, int n, int channels) {
    f32 side[2][AUDIO_BLOCK];
    for (int at = 0; at < n; at += AUDIO_BLOCK) {
        const int now = MIN(n - at, AUDIO_BLOCK);
        for (int i = 0; i < now; i++)
            for (int c = 0; c < 2; c++)
                side[c][i] = pcm[(at + i) * channels + MIN(c, channels - 1)];
        audio_pipe_write(ud, (const f32* const[]){side[0], side[1]}, 2, now);
    }
}

/**
 * LiveListener.over.
 * @param ud (void*) AudioPipe
 * @return (void)
 */
static void on_over(void* ud) { audio_pipe_end(ud); }

/**
 * Return the sound of a track, or of the first track of sound in a stream.
 * @param w (Web*)
 * @param v (JSValue)
 * @param any (bool*) there is such a track
 * @return (AudioPipe*) borrowed; NULL when the track is over
 */
AudioPipe* web_track_pipe(Web* w, JSValue v, bool* any) {
    Track* t        = web_unwrap(v, WI_MediaStreamTrack);
    const Stream* s = web_unwrap(v, WI_MediaStream);
    Track *best     = NULL, *k;
    for (u32 i = 0; s && (k = web_stream_track(w, s, i)); i++)
        if (!k->video && !k->ended && (!best || strcmp(k->id, best->id) < 0))
            best = k;
    t    = t ? t : best;
    *any = t && !t->video;
    if (!*any || t->ended || !t->src)
        return NULL;
    if (!t->pipe) {
        t->pipe     = audio_pipe_new(2, LIVE_RATE);
        t->pipe_ear = live_listen(t->src, &(LiveListener){t->pipe, NULL, on_sound, on_over});
    }
    return t->pipe;
}

/**
 * Hand no more sound to contexts; the track goes.
 * @param t (Track*) that has its source yet
 * @return (void)
 */
void web_track_unpipe(Track* t) {
    if (!t->pipe)
        return;
    live_unlisten(t->src, t->pipe_ear);
    audio_pipe_end(t->pipe);
    audio_pipe_unref(t->pipe);
    t->pipe = NULL;
}

/**
 * Return a stream of what Web Audio makes.
 * @param w (Web*)
 * @param from (LiveSource*) gets a reference
 * @return (JSValue)
 */
JSValue web_audio_stream(Web* w, LiveSource* from) {
    Stream* s    = web_stream_new(w);
    JSValue self = SELF(s);
    Track* t     = web_track_new(w, false, from);
    snprintf(t->label, sizeof t->label, "MediaStreamAudioDestinationNode");
    web_stream_add(w, s, t);
    HOLD(self);
    return self;
}
