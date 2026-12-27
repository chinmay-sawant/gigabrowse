#include "rtc_web.h"

enum { PAUSE_MS = 2000, MAX_TONES = 4096 };

static const char keys[] = "0123456789*#ABCD";

typedef struct Tones {
    WebTarget t;
    JSValue of;
    Buf left;
    int ms, gap;
    bool due;
} Tones;

#define TONES ((Tones*)w->self)

/**
 * Tracer of RTCDTMFSender.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void tones_trace(JSTracer* t, void* p) {
    web_listeners_trace(t, &((WebTarget*)p)->ls);
    js_trace(t, ((Tones*)p)->of);
}

/**
 * Finalizer of RTCDTMFSender.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void tones_done(JSRuntime* rt, void* p) {
    web_listeners_free(&((WebTarget*)p)->ls);
    buf_free(&((Tones*)p)->left);
}

WEB_CLASS(RTCDTMFSender, .trace = tones_trace, .finalize = tones_done);

WEB_CTOR(RTCDTMFToneChangeEvent) { return web_event_constructor(w); }

/**
 * Tell whether a transceiver was given up, or sends nothing by what was agreed on.
 * @param t (const Transceiver*)
 * @return (bool)
 */
static bool mute(const Transceiver* t) {
    return t->pc->closed || t->stopping || (t->agreed && !(t->now & WAY_SEND));
}

/**
 * Return a key as it is written on telephones.
 * @param c (char)
 * @return (char)
 */
static char key_of(char c) { return c >= 'a' && c <= 'd' ? (char)(c - 32) : c; }

/**
 * Task: press the next key, or say that there is none.
 * @param w (Web*)
 * @param data (JSValue)
 * @param ud (void*)
 * @return (void)
 */
static void play(Web* w, JSValue data, void* ud) {
    Tones* s             = OP(data);
    const Transceiver* t = OP(s->of);
    char tone[2]         = "";
    UNUSED(ud);
    s->due = false;
    if (mute(t))
        return;
    if (s->left.n) {
        tone[0] = s->left.p[0];
        memmove(s->left.p, s->left.p + 1, --s->left.n);
        s->due = true;
        if (tone[0] != ',' && t->slot >= 0)
            rtc_tone(t->pc->k, transceiver_slot(t), (int)(strchr(keys, tone[0]) - keys), s->ms);
        web_post_task(w, play, data, NULL, tone[0] == ',' ? PAUSE_MS : s->ms + s->gap);
    }
    WebEvent* e = web_event_new(w, WI_RTCDTMFToneChangeEvent, S("tonechange"), (EventInit){0});
    web_event_set(e, "tone", web_str(w, str_c(tone)));
    web_dispatch(w, data, e);
}

WEB_GET(RTCRtpSender, dtmf) {
    Half* h              = w->self;
    const Transceiver* t = OP(h->of);
    if (t->video)
        return JS_NULL;
    if (!h->tones) {
        Tones* s = web_obj_new(w->w, WI_RTCDTMFSender, sizeof *s);
        s->of    = h->of;
        h->tones = SELF(s);
    }
    return h->tones;
}

WEB_GET(RTCDTMFSender, canInsertDTMF) {
    const Transceiver* t = OP(TONES->of);
    return js_bool(!mute(t) && t->agreed && js_is_object(t->sent) && !t->idle && t->slot >= 0 &&
                   t->slot < (int)t->pc->lines.n && line_tones(&t->pc->lines.p[t->slot]) >= 0 &&
                   rtc_dtls_state(t->pc->k) == RTC_DTLS_CONNECTED);
}

WEB_GET(RTCDTMFSender, toneBuffer) { return web_str(w->w, buf_str(&TONES->left)); }

WEB_OP(RTCDTMFSender, insertDTMF) {
    const Str s = w->a[0].s;
    if (mute(OP(TONES->of)))
        return web_fail(w, "InvalidStateError", "The transceiver does not send.");
    for (size_t i = 0; i < s.n; i++)
        if (!s.p[i] || (s.p[i] != ',' && !strchr(keys, key_of(s.p[i]))))
            return web_fail(w, "InvalidCharacterError", "A telephone has no such key.");
    if (s.n > MAX_TONES)
        return web_fail(w, "InvalidCharacterError", "These are too many keys.");
    TONES->ms     = (int)CLAMP(w->a[1].u, 40u, 6000u);
    TONES->gap    = (int)CLAMP(w->a[2].u, 30u, 6000u);
    TONES->left.n = 0;
    for (size_t i = 0; i < s.n; i++)
        buf_putc(&TONES->left, key_of(s.p[i]));
    if (s.n && !TONES->due) {
        TONES->due = true;
        web_post_task(w->w, play, SELF(TONES), NULL, 0);
    }
    return JS_UNDEFINED;
}
