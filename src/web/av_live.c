#include "av.h"
#include "tracks.h"

enum { TOLD_MS = 250 };

/**
 * Tell whether all tracks of the stream of an element have ended, and whether it has any.
 * @param m (const Media*)
 * @param any (bool*)
 * @return (bool)
 */
static bool all_over(const Media* m, bool* any) {
    const Stream* s = web_unwrap(m->src_object, WI_MediaStream);
    const Track* t;
    bool over = true;
    *any      = false;
    for (u32 i = 0; s && (t = web_stream_track(m->w, s, i)); i++) {
        *any = true;
        over &= t->ended;
    }
    return over;
}

/**
 * Tell whether the srcObject of an element is a stream that nobody has to be asked about: it has
 * no sound but that of our own microphone, or the page is in a call.
 * @param m (const Media*)
 * @return (bool)
 */
bool av_live_quiet(const Media* m) {
    const Stream* s = web_unwrap(m->src_object, WI_MediaStream);
    const Track* t;
    bool sounds = false;
    for (u32 i = 0; s && (t = web_stream_track(m->w, s, i)); i++)
        sounds |= !t->video && !t->ended && t->what != PERM_MICROPHONE;
    return s && (!sounds || web_records(m->w));
}

/**
 * Make a player for the tracks that the stream has now.
 * @param m (Media*)
 * @param s (const Stream*)
 * @return (void)
 */
static void fill(Media* m, const Stream* s) {
    Track* t;
    bool pictures = false;
    m->live       = live_player_new(av_link_news, m->link);
    __atomic_add_fetch(&m->link->refs, 1, __ATOMIC_ACQ_REL);
    m->sounds = false;
    for (u32 i = 0; (t = web_stream_track(m->w, s, i)); i++) {
        if (t->ended || (t->video && pictures))
            continue;
        const bool own = t->what == PERM_MICROPHONE;
        live_player_add(m->live, t->src);
        pictures |= t->video;
        m->sounds |= !t->video && !own;
    }
    m->pictures = pictures;
    av_live_steer(m);
}

/**
 * Begin to show the srcObject of an element.
 * @param m (Media*)
 * @return (bool) false when it is no MediaStream
 */
bool av_live_open(Media* m) {
    const Stream* s = web_unwrap(m->src_object, WI_MediaStream);
    if (!s)
        return false;
    m->live_from = 0;
    fill(m, s);
    av_poke(m, 0);
    return true;
}

/**
 * Show it no longer.
 * @param m (Media*)
 * @return (void)
 */
void av_live_close(Media* m) {
    if (!m->live)
        return;
    live_player_free(m->live);
    m->live = NULL;
    av_link_unref(m->link);
}

/**
 * Tell the player whether it is paused, and how loud.
 * @param m (Media*)
 * @return (void)
 */
void av_live_steer(Media* m) {
    if (!m->live)
        return;
    live_player_volume(m->live, m->muted ? 0 : m->volume);
    live_player_play(m->live, !m->paused);
}

/**
 * Tracks were added to a stream or taken out of it: whoever shows it goes on with the new ones.
 * @param w (Web*)
 * @param stream (JSValue)
 * @return (void)
 */
void av_live_changed(Web* w, JSValue stream) {
    for (Media* m = w->avs; m; m = m->next) {
        if (!m->live || m->src_object != stream)
            continue;
        av_live_close(m);
        m->ended = false;
        fill(m, web_unwrap(stream, WI_MediaStream));
        av_poke(m, 0);
    }
}

/**
 * Look for a new picture and for the end, and tell script.
 * @param m (Media*) that shows a stream
 * @return (void)
 */
void av_live_update(Media* m) {
    MediaFrame* f = live_player_frame(m->live);
    const f64 now = now_ms();
    bool any;
    if (f && f != m->frame && m->w->page) {
        if (m->ready < HAVE_METADATA) {
            m->ready    = HAVE_METADATA;
            m->duration = INFINITY;
            av_soon(m, "durationchange");
            av_soon(m, "loadedmetadata");
        }
        av_frame(m, f);
    } else
        media_frame_unref(f);
    if (m->ready < HAVE_METADATA && !m->pictures && !all_over(m, &any) && any) {
        m->ready    = HAVE_METADATA;
        m->duration = INFINITY;
        av_soon(m, "durationchange");
        av_soon(m, "loadedmetadata");
    }
    if (m->ready == HAVE_METADATA && (m->frame || !m->pictures)) {
        m->live_from = now;
        av_ready(m, HAVE_ENOUGH);
    }
    if (!m->ended && all_over(m, &any) && any && m->ready) {
        m->ended = true;
        av_soon(m, "ended");
        av_changed(m);
    }
    if (m->paused || m->ended)
        return;
    if (now - m->told >= TOLD_MS - 5 && m->ready >= HAVE_CURRENT) {
        m->told = now;
        av_soon(m, "timeupdate");
    }
    av_poke(m, TOLD_MS);
}
