#include "rtc_web.h"

enum { OPUS = 111, FIRST_H264 = 102 };

static const char* const sounds[] = {[RTC_USUAL]      = "opus/48000/2",
                                     [RTC_PCMU]       = "PCMU/8000",
                                     [RTC_PCMA]       = "PCMA/8000",
                                     [RTC_TONES]      = "telephone-event/48000",
                                     [RTC_TONES_SLOW] = "telephone-event/8000"};

static const char* const profiles[] = {"42e01f", "42001f", "4d001f", "64001f"};

/**
 * Free the strings of a section.
 * @param l (RtcLine*)
 * @return (void)
 */
static void line_drop(RtcLine* l) {
    for (int i = 0; i < l->n; i++)
        free((char*)l->fmtp[i].p);
}

/**
 * Empty a list of sections.
 * @param l (RtcLines*)
 * @return (void)
 */
void lines_free(RtcLines* l) {
    for (size_t i = 0; i < l->n; i++)
        line_drop(&l->p[i]);
    vec_free(l);
}

/**
 * Replace a list of sections with a copy.
 * @param to (RtcLines*)
 * @param from (const RtcLines*) another one
 * @return (void)
 */
void lines_copy(RtcLines* to, const RtcLines* from) {
    RtcLines made = {0};
    for (size_t i = 0; i < from->n; i++) {
        RtcLine l = from->p[i];
        for (int k = 0; k < l.n; k++)
            l.fmtp[k] = (Str){str_dupz(l.fmtp[k]), l.fmtp[k].n};
        vec_push(&made, l);
    }
    lines_free(to);
    *to = made;
}

/**
 * Name a codec as a=rtpmap has it.
 * @param video (bool)
 * @param c (RtcCodec)
 * @return (const char*)
 */
const char* rtc_codec_name(bool video, RtcCodec c) { return video ? "H264/90000" : sounds[c]; }

/**
 * Return which codec of a section we send with: the first one that is more than keys.
 * @param l (const RtcLine*)
 * @return (int) index; 0 when there is none
 */
int line_sends(const RtcLine* l) {
    for (int i = 0; i < l->n; i++)
        if (l->codec[i] < RTC_TONES)
            return i;
    return 0;
}

/**
 * Return how keys of a telephone are sent in a section: by the clock of its sound.
 * @param l (const RtcLine*)
 * @return (int) index, -1: the other end does not know them
 */
int line_tones(const RtcLine* l) {
    const RtcCodec with = l->n && l->codec[line_sends(l)] == RTC_USUAL ? RTC_TONES : RTC_TONES_SLOW;
    for (int i = 0; i < l->n; i++)
        if (l->codec[i] == with)
            return i;
    return -1;
}

/**
 * Put the codecs of a section into the order that script wants, without those it does not.
 * @param l (RtcLine*)
 * @param t (const Transceiver*)
 * @return (void)
 */
void line_prefer(RtcLine* l, const Transceiver* t) {
    RtcLine to = *l;
    to.n       = 0;
    for (int k = 0; k < t->nwants; k++)
        for (int i = 0; i < l->n; i++)
            if (l->codec[i] == t->wants[k] && to.n < RTC_CODECS) {
                to.payload[to.n] = l->payload[i];
                to.codec[to.n]   = l->codec[i];
                to.fmtp[to.n++]  = l->fmtp[i];
            }
    if (!to.n || to.codec[line_sends(&to)] >= RTC_TONES)
        return;
    for (int i = 0; i < l->n; i++) {
        bool kept = false;
        for (int k = 0; k < to.n; k++)
            kept |= to.fmtp[k].p == l->fmtp[i].p;
        if (!kept)
            free((char*)l->fmtp[i].p);
    }
    *l = to;
}

/**
 * Add a codec to a section.
 * @param l (RtcLine*)
 * @param c (RtcCodec)
 * @param payload (int)
 * @param fmtp (Str) copied
 * @return (void)
 */
static void add_codec(RtcLine* l, RtcCodec c, int payload, Str fmtp) {
    if (l->n >= (int)ARRAY_LEN(l->payload))
        return;
    l->payload[l->n] = payload;
    l->codec[l->n]   = (u8)c;
    l->fmtp[l->n++]  = (Str){str_dupz(fmtp), fmtp.n};
}

/**
 * Fill in the codecs that we know for a section that is new; the numbers are those that other
 * sections of the kind have already.
 * @param all (const RtcLines*)
 * @param l (RtcLine*)
 * @param video (bool)
 * @return (void)
 */
static void own_codecs(const RtcLines* all, RtcLine* l, bool video) {
    l->ext_wide = 3;
    l->ext_mid  = 4;
    for (size_t i = 0; i < all->n; i++) {
        const RtcLine* o = &all->p[i];
        if (o->messages || o->refused || !o->n)
            continue;
        l->ext_wide = o->ext_wide ? o->ext_wide : l->ext_wide;
        l->ext_mid  = o->ext_mid ? o->ext_mid : l->ext_mid;
        if (str_eq(str_c(o->kind), video ? S("video") : S("audio"))) {
            for (int k = 0; k < o->n; k++)
                add_codec(l, o->codec[k], o->payload[k], o->fmtp[k]);
            return;
        }
    }
    if (!video) {
        add_codec(l, RTC_USUAL, OPUS, S("minptime=10;useinbandfec=1"));
        add_codec(l, RTC_PCMU, 0, S(""));
        add_codec(l, RTC_PCMA, 8, S(""));
        add_codec(l, RTC_TONES, 110, S("0-15"));
        add_codec(l, RTC_TONES_SLOW, 126, S("0-15"));
        return;
    }
    for (int i = 0; i < (int)ARRAY_LEN(profiles); i++) {
        char fmtp[100];
        snprintf(fmtp, sizeof fmtp,
                 "level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=%s", profiles[i]);
        add_codec(l, RTC_USUAL, FIRST_H264 + 2 * i, str_c(fmtp));
    }
}

/**
 * Work out the sections of the next offer: those there are, in their places, then new ones.
 * @param pc (Peer*)
 * @param out (RtcLines*) empty
 * @return (void)
 */
void peer_plan(Peer* pc, RtcLines* out) {
    bool messages = false;
    lines_copy(out, &pc->lines);
    Transceiver* t;
    for (size_t i = 0; i < out->n; i++) {
        RtcLine* l = &out->p[i];
        messages |= l->messages;
        l->noffered = 0;
        t           = l->transceiver >= 0 ? peer_transceiver(pc, (u32)l->transceiver) : NULL;
        l->refused |= t && t->stopping;
        if (t && !t->video && !l->refused)
            line_prefer(l, t);
    }
    for (u32 i = 0; (t = peer_transceiver(pc, i)); i++) {
        if (t->slot >= 0 || t->stopped || t->stopping || out->n >= RTC_SLOTS)
            continue;
        RtcLine l = {.transceiver = (int)i};
        int at    = -1;
        for (size_t k = 0; k < out->n && at < 0; k++)
            at =
                out->p[k].refused && out->p[k].transceiver < 0 && !out->p[k].messages ? (int)k : -1;
        if (!t->mid[0])
            snprintf(t->mid, sizeof t->mid, "%d", pc->mids++);
        snprintf(l.mid, sizeof l.mid, "%s", t->mid);
        snprintf(l.kind, sizeof l.kind, "%s", t->video ? "video" : "audio");
        own_codecs(out, &l, t->video);
        if (!t->video)
            line_prefer(&l, t);
        if (at >= 0) {
            line_drop(&out->p[at]);
            out->p[at] = l;
        } else
            vec_push(out, l);
    }
    if (pc->messages && !messages && out->n < RTC_SLOTS) {
        RtcLine l = {.messages = true, .transceiver = -1};
        if (!pc->data_mid[0])
            snprintf(pc->data_mid, sizeof pc->data_mid, "%d", pc->mids++);
        snprintf(l.mid, sizeof l.mid, "%s", pc->data_mid);
        vec_push(out, l);
    }
}

/**
 * Write what a section says about codecs.
 * @param l (const RtcLine*)
 * @param video (bool)
 * @param b (Buf*)
 * @return (void)
 */
static void write_codecs(const RtcLine* l, bool video, Buf* b) {
    for (int i = 0; i < l->n; i++) {
        const int p = l->payload[i];
        buf_printf(b, "a=rtpmap:%d %s\r\n", p, rtc_codec_name(video, l->codec[i]));
        if (l->ext_wide && l->codec[i] == RTC_USUAL)
            buf_printf(b, "a=rtcp-fb:%d transport-cc\r\n", p);
        if (video)
            buf_printf(b,
                       "a=rtcp-fb:%d ccm fir\r\na=rtcp-fb:%d nack\r\n"
                       "a=rtcp-fb:%d nack pli\r\na=rtcp-fb:%d goog-remb\r\n",
                       p, p, p, p);
        if (l->fmtp[i].n)
            buf_printf(b, "a=fmtp:%d " STR_FMT "\r\n", p, STR_ARG(l->fmtp[i]));
    }
}

/**
 * Write what a section says about its tracks.
 * @param pc (Peer*)
 * @param l (const RtcLine*)
 * @param t (const Transceiver*)
 * @param way (u8)
 * @param b (Buf*)
 * @return (void)
 */
static void write_track(Peer* pc, const RtcLine* l, const Transceiver* t, u8 way, Buf* b) {
    static const char* const ways[] = {"inactive", "sendonly", "recvonly", "sendrecv"};
    JSContext* cx                   = pc->t.o.w->cx;
    Arena ar                        = {0};
    if (l->ext_wide)
        buf_printf(b, "a=extmap:%d " RTC_WIDE_URI "\r\n", l->ext_wide);
    if (l->ext_mid)
        buf_printf(b, "a=extmap:%d " RTC_MID_URI "\r\n", l->ext_mid);
    buf_printf(b, "a=%s\r\n", ways[way]);
    if (way & WAY_SEND) {
        const Track* track =
            js_is_object(t->sent) ? web_unwrap(t->sent, WI_MediaStreamTrack) : NULL;
        const u32 n    = (u32)js_length(cx, t->streams);
        const char* id = track ? track->id : t->mid[0] ? t->mid : "track";
        for (u32 i = 0; i < n; i++)
            buf_printf(b, "a=msid:" STR_FMT " %s\r\n",
                       STR_ARG(js_to_str(cx, js_get_index(cx, t->streams, i), &ar)), id);
        if (!n)
            buf_printf(b, "a=msid:- %s\r\n", id);
    }
    buf_puts(b, S("a=rtcp-mux\r\na=rtcp-rsize\r\n"));
    write_codecs(l, t->video, b);
    if (way & WAY_SEND)
        buf_printf(b, "a=ssrc:%u cname:-\r\n", t->ssrc);
    arena_free(&ar);
}

/**
 * Write a description.
 * @param pc (Peer*)
 * @param l (const RtcLines*)
 * @param offer (bool)
 * @param b (Buf*)
 * @return (void)
 */
void peer_write(Peer* pc, const RtcLines* l, bool offer, Buf* b) {
    Buf name = {0}, password = {0}, print = {0};
    rtc_credentials(pc->k, &name, &password);
    rtc_identity_print(pc->identity, &print);
    buf_printf(b, "v=0\r\no=- %llu %d IN IP4 127.0.0.1\r\ns=-\r\nt=0 0\r\n",
               (unsigned long long)pc->session, ++pc->version);
    bool any = false;
    for (size_t i = 0; i < l->n; i++) {
        if (l->p[i].refused || (!offer && !pc->bundled))
            continue;
        buf_printf(b, "%s %s", any ? "" : "a=group:BUNDLE", l->p[i].mid);
        any = true;
    }
    buf_puts(b, any ? S("\r\n") : S(""));
    buf_puts(b, S("a=extmap-allow-mixed\r\na=msid-semantic: WMS\r\n"));
    for (size_t i = 0; i < l->n; i++) {
        const RtcLine* s = &l->p[i];
        const Transceiver* t =
            s->transceiver >= 0 ? peer_transceiver(pc, (u32)s->transceiver) : NULL;
        if (s->refused || (!s->messages && !t)) {
            buf_printf(b, "m=%s 0 %s %s\r\nc=IN IP4 0.0.0.0\r\na=mid:%s\r\na=inactive\r\n",
                       s->kind[0] ? s->kind : "audio",
                       s->protocol[0] ? s->protocol : "UDP/TLS/RTP/SAVPF",
                       s->messages ? "webrtc-datachannel" : "0", s->mid);
            continue;
        }
        if (s->messages)
            buf_puts(b, S("m=application 9 UDP/DTLS/SCTP webrtc-datachannel"));
        else {
            buf_printf(b, "m=%s 9 UDP/TLS/RTP/SAVPF", t->video ? "video" : "audio");
            for (int k = 0; k < s->n; k++)
                buf_printf(b, " %d", s->payload[k]);
        }
        buf_puts(b, S("\r\nc=IN IP4 0.0.0.0\r\n"));
        if (!s->messages)
            buf_puts(b, S("a=rtcp:9 IN IP4 0.0.0.0\r\n"));
        buf_printf(b,
                   "a=ice-ufrag:" STR_FMT "\r\na=ice-pwd:" STR_FMT
                   "\r\na=ice-options:trickle\r\na=fingerprint:sha-256 " STR_FMT
                   "\r\na=setup:%s\r\na=mid:%s\r\n",
                   STR_ARG(buf_str(&name)), STR_ARG(buf_str(&password)), STR_ARG(buf_str(&print)),
                   offer        ? "actpass"
                   : pc->client ? "active"
                                : "passive",
                   s->mid);
        if (s->messages)
            buf_puts(b, S("a=sctp-port:5000\r\na=max-message-size:262144\r\n"));
        else {
            const u8 theirs = (u8)((s->remote & WAY_SEND ? WAY_RECEIVE : 0) |
                                   (s->remote & WAY_RECEIVE ? WAY_SEND : 0));
            write_track(pc, s, t, offer ? t->way : t->way & theirs, b);
        }
    }
    buf_free(&name);
    buf_free(&password);
    buf_free(&print);
}

/**
 * Append a description with the candidates that were found: they go into its first section that
 * is not refused, whose way all others share.
 * @param pc (Peer*)
 * @param sdp (const char*)
 * @param out (Buf*)
 * @return (void)
 */
void peer_text(Peer* pc, const char* sdp, Buf* out) {
    Str rest  = str_c(sdp);
    bool done = !pc->candidates.n, inside = false;
    while (rest.n) {
        const ptrdiff_t end = str_find_ch(rest, '\n');
        const Str line      = end < 0 ? rest : str_sub(rest, 0, (size_t)end + 1);
        rest                = str_sub(rest, line.n, rest.n);
        const bool starts   = str_starts(line, S("m="));
        if (starts && inside && !done) {
            buf_puts(out, buf_str(&pc->candidates));
            done = true;
        }
        if (starts) {
            const ptrdiff_t space = str_find_ch(line, ' ');
            inside = space > 0 && !str_starts(str_sub(line, (size_t)space + 1, line.n), S("0 "));
        }
        buf_puts(out, line);
    }
    if (inside && !done)
        buf_puts(out, buf_str(&pc->candidates));
}

/**
 * Find out which kind of sound is described.
 * @param c (const SdpCodec*) NULL: only by its number
 * @param payload (int)
 * @return (int) RtcCodec, -1: one that we do not know
 */
static int known_sound(const SdpCodec* c, int payload) {
    char name[64];
    if (!c || !c->name.n)
        return payload == 0 ? RTC_PCMU : payload == 8 ? RTC_PCMA : -1;
    snprintf(name, sizeof name, STR_FMT "/%d%s", STR_ARG(str_sub(c->name, 0, 32)), c->clock,
             c->channels == 2 ? "/2" : "");
    for (int i = 0; i < (int)ARRAY_LEN(sounds); i++)
        if (str_ieq(str_c(name), str_c(sounds[i])))
            return i;
    return -1;
}

/**
 * Tell whether we can send and get pictures as they are described.
 * @param c (const SdpCodec*)
 * @return (bool)
 */
static bool known_pictures(const SdpCodec* c) {
    if (!str_ieq(c->name, S("H264")) || c->clock != 90000 ||
        !str_eq(sdp_fmtp(c, S("packetization-mode")), S("1")))
        return false;
    const Str p = str_sub(sdp_fmtp(c, S("profile-level-id")), 0, 2);
    return !p.n || str_ieq(p, S("42")) || str_ieq(p, S("4d")) || str_ieq(p, S("64")) ||
           str_ieq(p, S("58"));
}

/**
 * Find out what we have in common with a section of the other end.
 * @param pc (Peer*)
 * @param s (const SdpSection*)
 * @param offer (bool) it is one; or else the answer to ours
 * @param out (RtcLine*) zeroed; its strings are the caller's
 * @return (bool) false when there is nothing: the section is refused
 */
bool peer_match(Peer* pc, const SdpSection* s, bool offer, RtcLine* out) {
    const bool video = str_eq(s->kind, S("video"));
    UNUSED(pc);
    snprintf(out->mid, sizeof out->mid, STR_FMT, STR_ARG(str_sub(s->mid, 0, 16)));
    snprintf(out->kind, sizeof out->kind, STR_FMT, STR_ARG(str_sub(s->kind, 0, 23)));
    snprintf(out->protocol, sizeof out->protocol, STR_FMT, STR_ARG(str_sub(s->protocol, 0, 39)));
    out->transceiver = -1;
    out->remote      = (u8)((s->sends ? WAY_SEND : 0) | (s->receives ? WAY_RECEIVE : 0));
    out->ext_wide    = sdp_ext(s, S(RTC_WIDE_URI));
    out->ext_mid     = sdp_ext(s, S(RTC_MID_URI));
    out->ntheirs     = s->nssrc;
    memcpy(out->theirs, s->ssrc, sizeof s->ssrc);
    if (!s->port && !(offer && s->bundle_only))
        return false;
    if (str_eq(s->kind, S("application"))) {
        out->messages = true;
        return str_find(s->protocol, S("DTLS/SCTP")) >= 0;
    }
    if (!video && !str_eq(s->kind, S("audio")))
        return false;
    bool wide = false;
    for (size_t i = 0; i < s->payloads.n; i++) {
        const SdpCodec* c = sdp_codec(s, s->payloads.p[i]);
        const int is      = !video                   ? known_sound(c, s->payloads.p[i])
                            : c && known_pictures(c) ? RTC_USUAL
                                                     : -1;
        if (is < 0)
            continue;
        wide |= c && c->wide;
        add_codec(out, (RtcCodec)is, s->payloads.p[i], c ? c->fmtp : S(""));
    }
    out->ext_wide = wide ? out->ext_wide : 0;
    return out->n > 0 && out->codec[line_sends(out)] < RTC_TONES;
}
