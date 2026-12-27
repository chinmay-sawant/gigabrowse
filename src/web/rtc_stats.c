#include "rtc_web.h"

typedef struct Report {
    WebObj o;
    JSValue map;
} Report;

/**
 * Tracer of RTCStatsReport.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void report_trace(JSTracer* t, void* p) { js_trace(t, ((Report*)p)->map); }

/**
 * Return the slot of the Map behind a report.
 * @param self (void*)
 * @return (JSValue*)
 */
static JSValue* report_backing(void* self) { return &((Report*)self)->map; }

WEB_CLASS(RTCStatsReport, .trace = report_trace, .backing = report_backing);

typedef struct Entry {
    Web* w;
    JSValue map, o;
} Entry;

/**
 * Set a member to a number.
 * @param e (const Entry*)
 * @param name (const char*)
 * @param v (f64)
 * @return (void)
 */
static void num(const Entry* e, const char* name, f64 v) {
    js_set(e->w->cx, e->o, str_c(name), js_number(v));
}

/**
 * Set a member to a string.
 * @param e (const Entry*)
 * @param name (const char*)
 * @param v (const char*)
 * @return (void)
 */
static void text(const Entry* e, const char* name, const char* v) {
    js_set(e->w->cx, e->o, str_c(name), web_str(e->w, str_c(v)));
}

/**
 * Begin an entry.
 * @param e (Entry*)
 * @param type (const char*)
 * @param id (const char*)
 * @return (void)
 */
static void begin(Entry* e, const char* type, const char* id) {
    JSContext* cx = e->w->cx;
    e->o          = js_object(cx);
    text(e, "id", id);
    num(e, "timestamp", now_ms() - e->w->time_origin + e->w->wall_origin);
    text(e, "type", type);
    js_map_put(cx, e->map, web_str(e->w, str_c(id)), e->o);
}

/**
 * Return the id of a track.
 * @param track (JSValue)
 * @return (const char*)
 */
static const char* track_id(JSValue track) {
    return ((const Track*)web_unwrap(track, WI_MediaStreamTrack))->id;
}

/**
 * Write what a track that is sent has to say.
 * @param e (const Entry*)
 * @param track (const Track*)
 * @return (void)
 */
static void source(const Entry* e, const Track* track) {
    int w = 0, h = 0;
    f64 rate = 0;
    if (track->ended)
        return;
    if (!track->video) {
        num(e, "audioLevel", live_level(track->src));
        return;
    }
    live_size(track->src, &w, &h, &rate);
    num(e, "width", w);
    num(e, "height", h);
    num(e, "framesPerSecond", rate);
}

/**
 * Write what one transceiver sends and gets.
 * @param e (Entry*)
 * @param pc (Peer*)
 * @param t (const Transceiver*)
 * @param half (int) WAY_ of what is wanted
 * @return (void)
 */
static void media(Entry* e, Peer* pc, const Transceiver* t, int half) {
    RtcMediaStats s;
    char id[64];
    const char* kind = t->video ? "video" : "audio";
    if (t->slot < 0 || !rtc_media_stats(pc->k, transceiver_slot(t), &s))
        return;
    const RtcLine* l = &pc->lines.p[t->slot];
    const int with   = line_sends(l);
    char type[48];
    Str rest = str_c(rtc_codec_name(t->video, l->codec[with]));
    snprintf(type, sizeof type, "%s/" STR_FMT, kind,
             STR_ARG(str_sub(rest, 0, (size_t)str_find_ch(rest, '/'))));
    snprintf(id, sizeof id, "C%s%d", kind, l->payload[with]);
    begin(e, "codec", id);
    text(e, "mimeType", type);
    num(e, "clockRate", t->video ? 90000 : l->codec[with] == RTC_USUAL ? 48000 : 8000);
    num(e, "payloadType", l->payload[with]);
    text(e, "transportId", "T0");
    char other[64], codec[64];
    snprintf(codec, sizeof codec, "%s", id);
    if (half & WAY_SEND && s.packets_sent) {
        const Track* sent = js_is_object(t->sent) ? web_unwrap(t->sent, WI_MediaStreamTrack) : NULL;
        if (sent) {
            snprintf(other, sizeof other, "S%u", s.ssrc);
            begin(e, "media-source", other);
            text(e, "kind", kind);
            text(e, "trackIdentifier", sent->id);
            source(e, sent);
        }
        snprintf(id, sizeof id, "O%u", s.ssrc);
        begin(e, "outbound-rtp", id);
        if (sent)
            text(e, "mediaSourceId", other);
        snprintf(other, sizeof other, "RI%u", s.ssrc);
        text(e, "remoteId", other);
        text(e, "codecId", codec);
        js_set(e->w->cx, e->o, S("active"), js_bool(!t->idle));
        num(e, "ssrc", s.ssrc);
        text(e, "kind", kind);
        text(e, "mid", t->mid);
        text(e, "transportId", "T0");
        num(e, "packetsSent", s.packets_sent);
        num(e, "bytesSent", (f64)s.sent);
        num(e, "retransmittedPacketsSent", s.sent_again);
        if (t->video) {
            num(e, "framesEncoded", s.frames_sent);
            num(e, "framesSent", s.frames_sent);
            num(e, "keyFramesEncoded", s.keys);
            num(e, "frameWidth", s.w);
            num(e, "frameHeight", s.h);
            num(e, "targetBitrate", s.bits);
        }
        begin(e, "remote-inbound-rtp", other);
        text(e, "localId", id);
        text(e, "codecId", codec);
        text(e, "transportId", "T0");
        RtcStats way;
        rtc_stats(pc->k, &way);
        num(e, "roundTripTime", way.rtt / 1000);
        num(e, "ssrc", s.ssrc);
        text(e, "kind", kind);
        num(e, "fractionLost", s.loss_there);
    }
    if (half & WAY_RECEIVE && s.packets_got) {
        snprintf(id, sizeof id, "I%u", s.theirs);
        begin(e, "inbound-rtp", id);
        num(e, "ssrc", s.theirs);
        text(e, "kind", kind);
        text(e, "codecId", codec);
        text(e, "trackIdentifier", track_id(t->track));
        text(e, "mid", t->mid);
        text(e, "transportId", "T0");
        num(e, "packetsReceived", s.packets_got);
        num(e, "bytesReceived", (f64)s.got);
        num(e, "packetsLost", s.lost);
        num(e, "jitter", s.jitter);
        num(e, "nackCount", s.asked_again);
        if (t->video) {
            const Track* track = web_unwrap(t->track, WI_MediaStreamTrack);
            int w = 0, h = 0;
            f64 rate = 0;
            live_size(track->src, &w, &h, &rate);
            num(e, "framesDecoded", s.frames_got);
            num(e, "framesReceived", s.frames_got);
            num(e, "frameWidth", w);
            num(e, "frameHeight", h);
            num(e, "framesPerSecond", rate);
        }
    }
}

/**
 * Write how the way stands.
 * @param e (Entry*)
 * @param pc (Peer*)
 * @return (void)
 */
static void way(Entry* e, Peer* pc) {
    static const char* const dtls[] = {"new", "connecting", "connected", "closed", "failed"};
    RtcStats s;
    rtc_stats(pc->k, &s);
    begin(e, "transport", "T0");
    num(e, "bytesSent", (f64)s.sent);
    num(e, "bytesReceived", (f64)s.got);
    num(e, "packetsSent", s.packets_sent);
    num(e, "packetsReceived", s.packets_got);
    text(e, "dtlsState", dtls[rtc_dtls_state(pc->k)]);
    text(e, "iceState", rtc_ice_names[pc->ice_state]);
    text(e, "iceRole", pc->lead ? "controlling" : "controlled");
    if (!s.own.family)
        return;
    text(e, "selectedCandidatePairId", "P0");
    begin(e, "candidate-pair", "P0");
    text(e, "transportId", "T0");
    text(e, "localCandidateId", "L0");
    text(e, "remoteCandidateId", "R0");
    text(e, "state", "succeeded");
    js_set(e->w->cx, e->o, S("nominated"), JS_TRUE);
    num(e, "bytesSent", (f64)s.sent);
    num(e, "bytesReceived", (f64)s.got);
    num(e, "currentRoundTripTime", s.rtt / 1000);
    num(e, "availableOutgoingBitrate", s.rate);
    begin(e, "local-candidate", "L0");
    text(e, "transportId", "T0");
    text(e, "candidateType", s.via >= 2 ? "relay" : "host");
    text(e, "protocol", "udp");
    num(e, "port", s.own.port);
    begin(e, "remote-candidate", "R0");
    text(e, "transportId", "T0");
    text(e, "candidateType", "host");
    text(e, "protocol", "udp");
    num(e, "port", s.peer.port);
}

/**
 * Write a data channel.
 * @param ud (void*) Entry
 * @param c (const Channel*)
 * @param state (const char*)
 * @return (void)
 */
static void channel_entry(void* ud, const Channel* c, const char* state) {
    Entry* e = ud;
    char id[32];
    snprintf(id, sizeof id, "D%d", c->id);
    begin(e, "data-channel", id);
    text(e, "label", c->label);
    text(e, "protocol", c->protocol);
    num(e, "dataChannelIdentifier", c->id);
    text(e, "state", state);
    num(e, "messagesSent", c->sent);
    num(e, "bytesSent", c->bytes_sent);
    num(e, "messagesReceived", c->got);
    num(e, "bytesReceived", c->bytes_got);
}

/**
 * Write a report.
 * @param pc (Peer*)
 * @param only (const Transceiver*) NULL: all
 * @param half (int) WAY_, 0: both
 * @return (JSValue)
 */
JSValue rtc_stats_report(Peer* pc, const Transceiver* only, int half) {
    Web* w       = pc->t.o.w;
    Report* r    = web_obj_new(w, WI_RTCStatsReport, sizeof *r);
    JSValue self = SELF(r);
    r->map       = 0;
    r->map       = js_map_new(w->cx, false);
    Entry e      = {w, r->map, JS_UNDEFINED};
    begin(&e, "peer-connection", "P");
    if (pc->closed)
        return self;
    const Transceiver* t;
    for (u32 i = 0; (t = peer_transceiver(pc, i)); i++)
        if (!only || t == only)
            media(&e, pc, t, half ? half : WAY_SEND | WAY_RECEIVE);
    way(&e, pc);
    if (!only)
        channels_stats(pc, &e, channel_entry);
    HOLD(self);
    return self;
}
