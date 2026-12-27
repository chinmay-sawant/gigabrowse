#include "rtc_web.h"
#include "av.h"

/**
 * Tracer of RTCRtpTransceiver.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void transceiver_trace(JSTracer* t, void* p) {
    const Transceiver* x = p;
    js_trace(t, x->pc_js);
    js_trace(t, x->sender);
    js_trace(t, x->receiver);
    js_trace(t, x->track);
    js_trace(t, x->sent);
    js_trace(t, x->streams);
    js_trace(t, x->streams_said);
    js_trace(t, x->shown);
}

/**
 * Tracer of RTCRtpSender and RTCRtpReceiver.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void half_trace(JSTracer* t, void* p) {
    js_trace(t, ((Half*)p)->of);
    js_trace(t, ((Half*)p)->transport);
    js_trace(t, ((Half*)p)->tones);
}

WEB_CLASS(RTCRtpTransceiver, .trace = transceiver_trace);
WEB_CLASS(RTCRtpSender, .trace = half_trace);
WEB_CLASS(RTCRtpReceiver, .trace = half_trace);
#define TR ((Transceiver*)w->self)
#define HALF_OF ((Transceiver*)OP(((Half*)w->self)->of))

/**
 * Make a sender or a receiver.
 * @param t (Transceiver*)
 * @param id (WebIfaceId)
 * @return (JSValue)
 */
static JSValue half_new(Transceiver* t, WebIfaceId id) {
    Half* h      = web_obj_new(t->o.w, id, sizeof *h);
    h->of        = SELF(t);
    h->transport = JS_NULL;
    h->tones     = 0;
    return SELF(h);
}

/**
 * Make a transceiver and add it to its connection.
 * @param pc (Peer*)
 * @param video (bool)
 * @param way (u8)
 * @return (Transceiver*)
 */
Transceiver* transceiver_new(Peer* pc, bool video, u8 way) {
    Web* w         = pc->t.o.w;
    Transceiver* t = web_obj_new(w, WI_RTCRtpTransceiver, sizeof *t);
    JSValue self   = SELF(t);
    t->pc          = pc;
    t->pc_js       = SELF(pc);
    t->sender = t->receiver = t->track = t->sent = JS_NULL;
    t->streams = t->streams_said = t->shown = 0;
    t->video                                = video;
    t->way                                  = way;
    t->slot                                 = -1;
    RAND_bytes((u8*)&t->ssrc, sizeof t->ssrc);
    js_array_push(w->cx, pc->transceivers, self);
    t->streams       = js_array(w->cx, NULL, 0);
    t->shown         = js_array(w->cx, NULL, 0);
    t->sender        = half_new(t, WI_RTCRtpSender);
    t->receiver      = half_new(t, WI_RTCRtpReceiver);
    LiveSource* none = live_new(video ? MEDIA_VIDEO : MEDIA_AUDIO, NULL, NULL);
    Track* track     = web_track_new(w, video, none);
    live_unref(none);
    track->muted = true;
    t->track     = SELF(track);
    return t;
}

/**
 * Give a transceiver its section.
 * @param t (Transceiver*)
 * @param slot (int)
 * @param mid (const char*)
 * @return (void)
 */
void transceiver_place(Transceiver* t, int slot, const char* mid) {
    Track* track = web_unwrap(t->track, WI_MediaStreamTrack);
    t->slot      = slot;
    snprintf(t->mid, sizeof t->mid, "%s", mid);
    if (track && !track->ended)
        live_refit(
            track->src,
            rtc_media_sink(t->pc->k, transceiver_slot(t), t->video ? MEDIA_VIDEO : MEDIA_AUDIO),
            &(LiveFit){0});
}

/**
 * Let the connection send what the sender has now.
 * @param t (Transceiver*)
 * @return (void)
 */
static void feed(Transceiver* t) {
    const Track* track = js_is_object(t->sent) ? web_unwrap(t->sent, WI_MediaStreamTrack) : NULL;
    const bool on =
        t->agreed && t->now & WAY_SEND && track && !track->ended && !t->idle && !t->stopping;
    if (t->slot >= 0 && !t->pc->closed)
        rtc_media_source(t->pc->k, transceiver_slot(t), on ? track->src : NULL);
}

/**
 * Put what was agreed on into effect.
 * @param t (Transceiver*)
 * @param l (const RtcLine*)
 * @param agreed (bool) the exchange is over
 * @return (void)
 */
void transceiver_apply(Transceiver* t, const RtcLine* l, bool agreed) {
    const u8 theirs =
        (u8)((l->remote & WAY_SEND ? WAY_RECEIVE : 0) | (l->remote & WAY_RECEIVE ? WAY_SEND : 0));
    t->now     = t->way & theirs;
    t->agreed  = agreed;
    RtcMedia m = {.kind     = t->video ? MEDIA_VIDEO : MEDIA_AUDIO,
                  .send     = t->now & WAY_SEND,
                  .receive  = t->now & WAY_RECEIVE,
                  .payload  = l->payload[line_sends(l)],
                  .codec    = l->codec[line_sends(l)],
                  .tones    = line_tones(l) < 0 || t->video ? 0 : l->payload[line_tones(l)],
                  .naccept  = l->noffered ? l->noffered : l->n,
                  .ssrc     = t->ssrc,
                  .ntheirs  = l->ntheirs,
                  .ext_wide = l->ext_wide,
                  .ext_mid  = l->ext_mid,
                  .max_bits = t->max_bits,
                  .scale    = t->scale};
    for (int i = 0; i < m.naccept; i++) {
        m.accept[i] = (u8)(l->noffered ? l->offered[i] : l->payload[i]);
        m.codecs[i] = l->noffered ? l->offered_as[i] : l->codec[i];
    }
    memcpy(m.theirs, l->theirs, sizeof m.theirs);
    snprintf(m.mid, sizeof m.mid, "%s", t->mid);
    rtc_media(t->pc->k, transceiver_slot(t), &m);
    feed(t);
}

/**
 * Task: end the track that a transceiver receives.
 * @param w (Web*)
 * @param data (JSValue) the track
 * @param ud (void*)
 * @return (void)
 */
static void end_track(Web* w, JSValue data, void* ud) {
    Track* track = web_unwrap(data, WI_MediaStreamTrack);
    UNUSED(ud);
    if (!track || track->ended)
        return;
    web_track_end(w, track);
    av_tell(w, data, (void*)(uintptr_t)"ended");
}

/**
 * End what a transceiver sends and receives; the other end learns of it by the next exchange.
 * @param t (Transceiver*)
 * @return (void)
 */
static void transceiver_halt(Transceiver* t) {
    if (t->stopping)
        return;
    t->stopping = true;
    if (t->slot >= 0 && !t->pc->closed)
        rtc_media_source(t->pc->k, transceiver_slot(t), NULL);
    web_post_task(t->o.w, end_track, t->track, NULL, 0);
}

/**
 * End a transceiver for good.
 * @param t (Transceiver*)
 * @return (void)
 */
void transceiver_stop(Transceiver* t) {
    transceiver_halt(t);
    if (!t->stopped && t->slot >= 0 && !t->pc->closed)
        rtc_media_off(t->pc->k, transceiver_slot(t));
    t->stopped = true;
    t->now     = 0;
}

/**
 * Name a direction.
 * @param w (Web*)
 * @param way (u8)
 * @return (JSValue)
 */
JSValue rtc_way_name(Web* w, u8 way) {
    static const char* const names[] = {"inactive", "sendonly", "recvonly", "sendrecv"};
    return web_str(w, str_c(names[way & 3]));
}

WEB_GET(RTCRtpTransceiver, mid) {
    return TR->mid[0] && TR->slot >= 0 ? web_str(w->w, str_c(TR->mid)) : JS_NULL;
}

WEB_GET(RTCRtpTransceiver, sender) { return TR->sender; }

WEB_GET(RTCRtpTransceiver, receiver) { return TR->receiver; }

WEB_GET(RTCRtpTransceiver, direction) {
    return TR->stopping ? web_str(w->w, S("stopped")) : rtc_way_name(w->w, TR->way);
}

WEB_SET(RTCRtpTransceiver, direction) {
    static const u8 ways[] = {[WE_RTCRtpTransceiverDirection_sendrecv] = WAY_SEND | WAY_RECEIVE,
                              [WE_RTCRtpTransceiverDirection_sendonly] = WAY_SEND,
                              [WE_RTCRtpTransceiverDirection_recvonly] = WAY_RECEIVE,
                              [WE_RTCRtpTransceiverDirection_inactive] = 0};
    const int e            = w->a[0].e;
    if (TR->stopping || TR->pc->closed)
        return web_fail(w, "InvalidStateError", "The transceiver is stopped.");
    if (e == WE_RTCRtpTransceiverDirection_stopped)
        return web_type_error(w, "A transceiver is stopped with stop().");
    if (TR->way != ways[e]) {
        TR->way = ways[e];
        peer_renegotiate(TR->pc);
    }
    return JS_UNDEFINED;
}

WEB_GET(RTCRtpTransceiver, currentDirection) {
    return TR->stopped  ? web_str(w->w, S("stopped"))
           : TR->agreed ? rtc_way_name(w->w, TR->now)
                        : JS_NULL;
}

WEB_OP(RTCRtpTransceiver, stop) {
    if (TR->pc->closed)
        return web_fail(w, "InvalidStateError", "The connection is closed.");
    if (TR->stopping)
        return JS_UNDEFINED;
    if (TR->slot < 0)
        transceiver_stop(TR);
    transceiver_halt(TR);
    TR->way = 0;
    peer_renegotiate(TR->pc);
    return JS_UNDEFINED;
}

/**
 * Find the codec that script describes.
 * @param video (bool)
 * @param d (const WVal*) RTCRtpCodec
 * @return (int) RtcCodec, -1: none of ours
 */
static int codec_of(bool video, const WVal* d) {
    const WVal* channels = &d[WD_RTCRtpCodec_channels];
    char name[96];
    snprintf(name, sizeof name, STR_FMT "/%u%s",
             STR_ARG(str_sub(d[WD_RTCRtpCodec_mimeType].s, 0, 64)), d[WD_RTCRtpCodec_clockRate].u,
             channels->has && channels->u == 2 ? "/2" : "");
    for (int c = RTC_USUAL; c <= (video ? RTC_USUAL : RTC_TONES_SLOW); c++) {
        char ours[64];
        snprintf(ours, sizeof ours, "%s/%s", video ? "video" : "audio", rtc_codec_name(video, c));
        if (str_ieq(str_c(name), str_c(ours)))
            return c;
    }
    return -1;
}

WEB_OP(RTCRtpTransceiver, setCodecPreferences) {
    const WSeq* s = &w->a[0].seq;
    u8 wants[RTC_CODECS];
    int n    = 0;
    bool any = !s->n;
    for (u32 i = 0; i < s->n; i++) {
        const int c = codec_of(TR->video, s->v[i].dict);
        bool again  = false;
        if (c < 0)
            return web_fail(w, "InvalidModificationError", "A codec is not supported.");
        for (int k = 0; k < n; k++)
            again |= wants[k] == c;
        if (!again)
            wants[n++] = (u8)c;
        any |= c < RTC_TONES;
    }
    if (!any)
        return web_fail(w, "InvalidModificationError", "Keys alone are no sound.");
    TR->nwants = n;
    memcpy(TR->wants, wants, sizeof wants);
    return JS_UNDEFINED;
}

/**
 * Describe a codec.
 * @param w (Web*)
 * @param video (bool)
 * @param codec (RtcCodec)
 * @param payload (int) -1: leave it out
 * @param fmtp (Str)
 * @return (JSValue)
 */
static JSValue describe(Web* w, bool video, RtcCodec codec, int payload, Str fmtp) {
    JSValue c      = js_object(w->cx);
    const Str full = str_c(rtc_codec_name(video, codec));
    char type[64];
    snprintf(type, sizeof type, "%s/" STR_FMT, video ? "video" : "audio",
             STR_ARG(str_sub(full, 0, (size_t)str_find_ch(full, '/'))));
    js_set(w->cx, c, S("mimeType"), web_str(w, str_c(type)));
    js_set(w->cx, c, S("clockRate"),
           js_int(video                                      ? 90000
                  : codec == RTC_USUAL || codec == RTC_TONES ? 48000
                                                             : 8000));
    if (!video)
        js_set(w->cx, c, S("channels"), js_int(codec == RTC_USUAL ? 2 : 1));
    if (fmtp.n)
        js_set(w->cx, c, S("sdpFmtpLine"), web_str(w, fmtp));
    if (payload >= 0)
        js_set(w->cx, c, S("payloadType"), js_int(payload));
    return c;
}

/**
 * Describe the codecs that were agreed on.
 * @param w (Web*)
 * @param video (bool)
 * @param l (const RtcLine*)
 * @return (JSValue) array
 */
static JSValue codecs(Web* w, bool video, const RtcLine* l) {
    JSValue all = js_array(w->cx, NULL, 0);
    for (int i = 0; i < l->n; i++)
        js_array_push(w->cx, all, describe(w, video, l->codec[i], l->payload[i], l->fmtp[i]));
    return all;
}

/**
 * List the header extensions.
 * @param w (Web*)
 * @param numbers (bool) with their numbers
 * @return (JSValue) array
 */
static JSValue extensions(Web* w, bool numbers) {
    static const char* const uris[] = {RTC_WIDE_URI, RTC_MID_URI};
    JSValue all                     = js_array(w->cx, NULL, 0);
    for (int i = 0; i < 2; i++) {
        JSValue e = js_object(w->cx);
        js_set(w->cx, e, S("uri"), web_str(w, str_c(uris[i])));
        if (numbers) {
            js_set(w->cx, e, S("id"), js_int(3 + i));
            js_set(w->cx, e, S("encrypted"), JS_FALSE);
        }
        js_array_push(w->cx, all, e);
    }
    return all;
}

/**
 * RTCRtpSender.getCapabilities and that of RTCRtpReceiver.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue capabilities(WCall* w) {
    const bool video = str_eq(w->a[0].s, S("video"));
    if (!video && !str_eq(w->a[0].s, S("audio")))
        return JS_NULL;
    JSValue o   = js_object(w->cx);
    JSValue all = js_array(w->cx, NULL, 0);
    for (int c = RTC_USUAL; c <= (video ? RTC_USUAL : RTC_TONES_SLOW); c++)
        js_array_push(w->cx, all,
                      describe(w->w, video, c, -1,
                               video ? S("level-asymmetry-allowed=1;packetization-mode=1;"
                                         "profile-level-id=42e01f")
                               : c == RTC_USUAL ? S("minptime=10;useinbandfec=1")
                                                : S("")));
    js_set(w->cx, o, S("codecs"), all);
    js_set(w->cx, o, S("headerExtensions"), extensions(w->w, false));
    return o;
}

WEB_OP(RTCRtpSender, getCapabilities) { return capabilities(w); }

WEB_OP(RTCRtpReceiver, getCapabilities) { return capabilities(w); }

/**
 * Describe what a half does now.
 * @param w (WCall*)
 * @param t (const Transceiver*)
 * @return (JSValue)
 */
static JSValue parameters(WCall* w, const Transceiver* t) {
    JSValue o = js_object(w->cx), rtcp = js_object(w->cx);
    const RtcLine* l =
        t->slot >= 0 && t->slot < (int)t->pc->lines.n ? &t->pc->lines.p[t->slot] : NULL;
    js_set(w->cx, rtcp, S("reducedSize"), JS_TRUE);
    if (((WebObj*)w->self)->self == t->sender && !t->pc->closed)
        js_set(w->cx, rtcp, S("cname"), web_str(w->w, str_c(rtc_cname(t->pc->k))));
    js_set(w->cx, o, S("codecs"),
           t->agreed && l && l->n ? codecs(w->w, t->video, l) : js_array(w->cx, NULL, 0));
    js_set(w->cx, o, S("headerExtensions"),
           t->agreed ? extensions(w->w, true) : js_array(w->cx, NULL, 0));
    js_set(w->cx, o, S("rtcp"), rtcp);
    return o;
}

WEB_GET(RTCRtpSender, track) { return HALF_OF->sent; }

/**
 * Return the transport of a half once it has one.
 * @param w (WCall*)
 * @return (JSValue)
 */
static JSValue transport_of(WCall* w) {
    return HALF_OF->slot >= 0 && HALF_OF->agreed ? rtc_dtls_object(HALF_OF->pc) : JS_NULL;
}

WEB_GET(RTCRtpSender, transport) { return transport_of(w); }

WEB_GET(RTCRtpReceiver, transport) { return transport_of(w); }

WEB_OP(RTCRtpSender, getParameters) {
    Transceiver* t = HALF_OF;
    JSValue o = parameters(w, t), all = js_array(w->cx, NULL, 0), e = js_object(w->cx);
    if (!t->transaction[0])
        web_media_id(t->transaction);
    js_set(w->cx, e, S("active"), js_bool(!t->idle));
    if (t->max_bits)
        js_set(w->cx, e, S("maxBitrate"), js_int(t->max_bits));
    if (t->video)
        js_set(w->cx, e, S("scaleResolutionDownBy"), js_number(t->scale > 0 ? t->scale : 1));
    js_array_push(w->cx, all, e);
    js_set(w->cx, o, S("encodings"), all);
    js_set(w->cx, o, S("transactionId"), web_str(w->w, str_c(t->transaction)));
    return o;
}

/**
 * Take over what script says about the one encoding that there is.
 * @param t (Transceiver*)
 * @param e (const WVal*) RTCRtpEncodingParameters
 * @return (bool) false when a number makes no sense
 */
static bool take_encoding(Transceiver* t, const WVal* e) {
    const WVal *active = &e->dict[WD_RTCRtpEncodingParameters_active],
               *bits   = &e->dict[WD_RTCRtpEncodingParameters_maxBitrate],
               *scale  = &e->dict[WD_RTCRtpEncodingParameters_scaleResolutionDownBy];
    if (scale->has && scale->d < 1)
        return false;
    t->idle     = active->has && !active->b;
    t->max_bits = bits->has ? (int)MIN(bits->u, 100000000u) : 0;
    t->scale    = scale->has ? scale->d : 0;
    return true;
}

WEB_OP(RTCRtpSender, setParameters) {
    Transceiver* t = HALF_OF;
    const WSeq* s  = &w->a[0].dict[WD_RTCRtpSendParameters_encodings].seq;
    if (t->stopped || t->pc->closed)
        return web_rejected(w->w, web_dom_exception(w->w, S("InvalidStateError"),
                                                    S("The transceiver is stopped.")));
    if (!t->transaction[0])
        return web_rejected(w->w, web_dom_exception(w->w, S("InvalidStateError"),
                                                    S("getParameters() has to come first.")));
    if (!str_eq(w->a[0].dict[WD_RTCRtpSendParameters_transactionId].s, str_c(t->transaction)))
        return web_rejected(w->w, web_dom_exception(w->w, S("InvalidModificationError"),
                                                    S("The transactionId is another one.")));
    if (s->n != 1)
        return web_rejected(w->w, web_dom_exception(w->w, S("InvalidModificationError"),
                                                    S("There is one encoding.")));
    if (!take_encoding(t, &s->v[0]))
        return web_range_error(w, "scaleResolutionDownBy must be 1 or more.");
    t->transaction[0] = 0;
    if (t->agreed && t->slot >= 0)
        transceiver_apply(t, &t->pc->lines.p[t->slot], true);
    return web_resolved(w->w, JS_UNDEFINED);
}

WEB_OP(RTCRtpSender, replaceTrack) {
    Transceiver* t     = HALF_OF;
    const Track* track = w->a[0].kind == WT_IFACE ? w->a[0].p : NULL;
    if (track && track->video != t->video)
        return web_type_error(w, "The track is of another kind.");
    if (t->stopped || t->pc->closed)
        return web_rejected(w->w, web_dom_exception(w->w, S("InvalidStateError"),
                                                    S("The transceiver is stopped.")));
    t->sent = track ? w->a[0].v : JS_NULL;
    feed(t);
    return web_resolved(w->w, JS_UNDEFINED);
}

WEB_OP(RTCRtpSender, setStreams) {
    Transceiver* t = HALF_OF;
    if (t->pc->closed)
        return web_fail(w, "InvalidStateError", "The connection is closed.");
    t->streams = js_array(w->cx, NULL, 0);
    for (int i = 0; i < w->argc; i++)
        js_array_push(w->cx, t->streams, web_str(w->w, str_c(((Stream*)w->a[i].p)->id)));
    peer_renegotiate(t->pc);
    return JS_UNDEFINED;
}

WEB_OP(RTCRtpSender, getStats) {
    return web_resolved(w->w, rtc_stats_report(HALF_OF->pc, HALF_OF, WAY_SEND));
}

WEB_GET(RTCRtpReceiver, track) { return HALF_OF->track; }

WEB_OP(RTCRtpReceiver, getParameters) { return parameters(w, HALF_OF); }

WEB_OP(RTCRtpReceiver, getStats) {
    return web_resolved(w->w, rtc_stats_report(HALF_OF->pc, HALF_OF, WAY_RECEIVE));
}

WEB_OP(RTCRtpReceiver, getContributingSources) { return js_array(w->cx, NULL, 0); }

WEB_OP(RTCRtpReceiver, getSynchronizationSources) {
    const Transceiver* t = HALF_OF;
    const Track* track   = web_unwrap(t->track, WI_MediaStreamTrack);
    JSValue all          = js_array(w->cx, NULL, 0);
    RtcMediaStats s;
    if (t->pc->closed || t->slot < 0 || !rtc_media_stats(t->pc->k, transceiver_slot(t), &s) ||
        !s.theirs)
        return all;
    JSValue o = js_object(w->cx);
    js_set(w->cx, o, S("timestamp"), js_number(now_ms() - w->w->time_origin));
    js_set(w->cx, o, S("source"), js_number(s.theirs));
    js_set(w->cx, o, S("rtpTimestamp"), js_number(0));
    if (!t->video && track && !track->ended)
        js_set(w->cx, o, S("audioLevel"), js_number(live_level(track->src)));
    js_array_push(w->cx, all, o);
    return all;
}

#define PC ((Peer*)w->self)

/**
 * List one half of each transceiver that is not stopped, or all of those that are in use.
 * @param w (WCall*)
 * @param half (int) 0: all, 1: senders, 2: receivers
 * @return (JSValue)
 */
static JSValue halves(WCall* w, int half) {
    JSValue all = js_array(w->cx, NULL, 0);
    const Transceiver* t;
    for (u32 i = 0; (t = peer_transceiver(PC, i)); i++)
        if (!t->stopped || (!half && t->slot >= 0))
            js_array_push(w->cx, all, half == 1 ? t->sender : half == 2 ? t->receiver : SELF(t));
    return all;
}

WEB_OP(RTCPeerConnection, getSenders) { return halves(w, 1); }

WEB_OP(RTCPeerConnection, getReceivers) { return halves(w, 2); }

WEB_OP(RTCPeerConnection, getTransceivers) { return halves(w, 0); }

WEB_OP(RTCPeerConnection, addTrack) {
    const Track* track = w->a[0].p;
    Transceiver *t, *free_one = NULL;
    if (PC->closed)
        return web_fail(w, "InvalidStateError", "The connection is closed.");
    for (u32 i = 0; (t = peer_transceiver(PC, i)); i++) {
        if (t->sent == w->a[0].v)
            return web_fail(w, "InvalidAccessError", "There is a sender for this track already.");
        if (!free_one && js_is_null(t->sent) && t->video == track->video && !t->stopping &&
            !(t->now & WAY_SEND) && !(t->way & WAY_SEND))
            free_one = t;
    }
    t = free_one ? free_one : transceiver_new(PC, track->video, WAY_SEND | WAY_RECEIVE);
    t->way |= WAY_SEND;
    t->made_by_track |= !free_one;
    t->sent    = w->a[0].v;
    t->streams = js_array(w->cx, NULL, 0);
    for (int i = 1; i < w->argc; i++)
        js_array_push(w->cx, t->streams, web_str(w->w, str_c(((Stream*)w->a[i].p)->id)));
    peer_renegotiate(PC);
    return t->sender;
}

WEB_OP(RTCPeerConnection, removeTrack) {
    Transceiver* t = OP(((Half*)w->a[0].p)->of);
    if (PC->closed)
        return web_fail(w, "InvalidStateError", "The connection is closed.");
    if (t->pc != PC)
        return web_fail(w, "InvalidAccessError", "The sender is of another connection.");
    if (js_is_null(t->sent) || t->stopping)
        return JS_UNDEFINED;
    t->sent = JS_NULL;
    t->way &= (u8)~WAY_SEND;
    feed(t);
    peer_renegotiate(PC);
    return JS_UNDEFINED;
}

WEB_OP(RTCPeerConnection, addTransceiver) {
    const Track* track     = w->a[0].kind == WT_IFACE ? w->a[0].p : NULL;
    const WVal* d          = w->a[1].dict;
    const Str kind         = track ? (track->video ? S("video") : S("audio")) : w->a[0].s;
    static const u8 ways[] = {[WE_RTCRtpTransceiverDirection_sendrecv] = WAY_SEND | WAY_RECEIVE,
                              [WE_RTCRtpTransceiverDirection_sendonly] = WAY_SEND,
                              [WE_RTCRtpTransceiverDirection_recvonly] = WAY_RECEIVE,
                              [WE_RTCRtpTransceiverDirection_inactive] = 0,
                              [WE_RTCRtpTransceiverDirection_stopped]  = 4};
    if (!str_eq(kind, S("audio")) && !str_eq(kind, S("video")))
        return web_type_error(w, "The kind has to be audio or video.");
    if (PC->closed)
        return web_fail(w, "InvalidStateError", "The connection is closed.");
    const u8 way = ways[d[WD_RTCRtpTransceiverInit_direction].e];
    if (way == 4)
        return web_type_error(w, "A transceiver cannot be made stopped.");
    Transceiver* t      = transceiver_new(PC, str_eq(kind, S("video")), way);
    const WSeq *streams = &d[WD_RTCRtpTransceiverInit_streams].seq,
               *codings = &d[WD_RTCRtpTransceiverInit_sendEncodings].seq;
    if (track)
        t->sent = w->a[0].v;
    for (u32 i = 0; i < streams->n; i++)
        js_array_push(w->cx, t->streams, web_str(w->w, str_c(((Stream*)streams->v[i].p)->id)));
    if (codings->n)
        take_encoding(t, &codings->v[codings->n - 1]);
    if (codings->n > 1)
        t->scale = 0;
    peer_renegotiate(PC);
    return SELF(t);
}
