#include "link.h"
#include "../media/play.h"
#include <math.h>

enum {
    BODY       = 1120,
    MAX_HEARD  = 25,
    MAX_READY  = 60,
    SOUND_BITS = 40000,
    OPUS_FRAME = 960,
    MAX_DEBT   = 200000
};

#define PACE_MS 5.
#define WIDE_MS 60.
#define REPORT_MS 1000.
#define GROW_MS 2000.
#define REFRESH_MS 200.

/**
 * Return how many ticks a second has in the packets of a section.
 * @param kind (MediaKind)
 * @param c (RtcCodec)
 * @return (int)
 */
static int clock_of(MediaKind kind, RtcCodec c) {
    return kind == MEDIA_VIDEO                                     ? 90000
           : c == RTC_PCMU || c == RTC_PCMA || c == RTC_TONES_SLOW ? 8000
                                                                   : LIVE_RATE;
}

/**
 * Encrypt a packet of reports and send it.
 * @param k (RtcLink*) locked
 * @param b (Buf*) freed
 * @return (void)
 */
static void send_reports(RtcLink* k, Buf* b) {
    if (b->n && k->srtp_out && srtp_protect(k->srtp_out, b, true))
        link_send_peer(k, buf_str(b));
    buf_free(b);
}

/**
 * Send a packet of a section.
 * @param k (RtcLink*) locked
 * @param s (Section*)
 * @param h (RtpHead) without name and SSRC. wide: -1, or for a packet that is sent again the number
 * that it had: with another one the same nonce would seal two different heads, which gives the key
 * of the signatures away.
 * @param now (f64)
 * @return (size_t) its bytes, 0 when it could not be sent
 */
static size_t send_packet(RtcLink* k, Section* s, RtpHead h, f64 now) {
    const RtpExt x = {s->m.ext_wide, s->m.ext_mid};
    Buf b          = {0};
    size_t n       = 0;
    h.ssrc         = s->m.ssrc;
    h.mid          = str_c(s->m.mid);
    const bool new = h.wide < 0;
    h.wide         = !x.wide ? -1 : new ? k->wide & 0xffff : h.wide;
    rtp_write(&b, &h, &x);
    if (k->srtp_out && srtp_protect(k->srtp_out, &b, false)) {
        n = b.n;
        if (x.wide) {
            rate_sent(&k->rate, (u16)h.wide, (int)n, now);
            k->wide += new;
        }
        link_send_peer(k, buf_str(&b));
    }
    buf_free(&b);
    return n;
}

typedef struct Cutting {
    RtcLink* k;
    Section* s;
    Sender* o;
} Cutting;

/**
 * RtpPiece: a packet waits for its time.
 * @param ud (void*) Cutting
 * @param body (Str)
 * @param last (bool)
 * @return (void)
 */
static void on_piece(void* ud, Str body, bool last) {
    const Cutting* c = ud;
    Sender* o        = c->o;
    Sent* p          = &o->history[o->seq % HISTORY];
    p->body.n        = 0;
    buf_puts(&p->body, body);
    p->seq     = o->seq;
    p->marker  = last;
    p->time    = o->time;
    p->payload = c->s->m.payload;
    p->used    = true;
    p->again   = 0;
    p->wide    = -1;
    vec_push(&c->k->queue, (Queued){o->slot, o->seq++});
}

/**
 * The encoder has made a picture (MediaPlatform.picture_encoder).
 * @param ud (void*) Sender
 * @param p (const MediaPacket*)
 * @return (void)
 */
static void on_coded(void* ud, const MediaPacket* p) {
    Sender* o  = ud;
    RtcLink* k = o->k;
    pthread_mutex_lock(&k->lock);
    Section* s = &k->slot[o->slot];
    if (s->out == o && s->on && s->m.send && k->srtp_out) {
        Cutting c  = {k, s, o};
        o->time    = o->time_base + (u32)(i64)(p->pts * 90000);
        o->time_at = now_ms();
        o->frames++;
        o->keys += p->key;
        o->sent_any = true;
        if (p->key) {
            o->coded_bytes = 0;
            o->coded_at    = o->time_at;
        } else
            o->coded_bytes += (f64)p->n;
        if (o->time_at - o->coded_at > 500) {
            o->coded       = o->coded_bytes * 8000 / (o->time_at - o->coded_at);
            o->coded_at    = o->time_at;
            o->coded_bytes = 0;
        }
        h264_split(str_n(p->data, p->n), p->key ? buf_str(&p->fmt->config) : S(""), BODY, on_piece,
                   &c);
    }
    pthread_mutex_unlock(&k->lock);
    link_wake(k);
}

/**
 * Choose the size to code pictures at for a number of bits: small and clear is better than large
 * and full of blocks.
 * @param w (int*)
 * @param h (int*)
 * @param bits (int)
 * @param now_w (int) width at the moment, 0: none; it is kept unless another fits much better
 * @param coded (f64) bits a second that pictures of that width have taken, 0: not known. Those that
 * are easy to code, a screen for one, can be larger than the bits suggest.
 * @return (void)
 */
static void choose_size(int* w, int* h, int bits, int now_w, f64 coded) {
    static const f64 steps[] = {1, 1.5, 2, 3, 4, 6};
    const f64 full           = (f64)*w * *h;
    int best                 = (int)ARRAY_LEN(steps) - 1;
    for (int i = (int)ARRAY_LEN(steps) - 1; i >= 0; i--) {
        const int width  = (int)(*w / steps[i]) & ~1;
        const f64 pixels = full / (steps[i] * steps[i]);
        const f64 more   = now_w ? (f64)width / now_w : 1;
        f64 needs        = pixels * (width == now_w ? .9 : more > 1 ? 1.6 : 1.3);
        if (coded > 0)
            needs = MIN(needs, coded * more * more * (more > 1 ? 1.6 : 1));
        if (bits >= needs || pixels <= 320 * 180)
            best = i;
    }
    *w = MAX((int)(*w / steps[best]) & ~1, 16);
    *h = MAX((int)(*h / steps[best]) & ~1, 16);
}

/**
 * Code a picture, if somebody is there to see it.
 * @param o (Sender*)
 * @param f (MediaFrame*)
 * @return (void)
 */
static void code_picture(Sender* o, MediaFrame* f) {
    const MediaPlatform* m = media_platform();
    RtcLink* k             = o->k;
    const f64 now          = now_ms();
    pthread_mutex_lock(&k->lock);
    const Section* s = &k->slot[o->slot];
    const bool on    = s->on && s->m.send && k->srtp_out && m->picture_encoder;
    const bool full  = (f64)(k->queue.n - k->queue_at) * BODY * 8 > MAX(k->rate.target, 1e5) * .6;
    const bool key   = o->key_wanted || !o->sent_any;
    const int bits   = MAX(o->bits, 60000);
    const f64 scale  = MAX(s->m.scale, 1);
    const f64 coded  = o->coded;
    if (on && !full)
        o->key_wanted = false;
    pthread_mutex_unlock(&k->lock);
    if (!on || full)
        return;
    int w = MAX((int)(f->w / scale), 16), h = MAX((int)(f->h / scale), 16);
    const int full_w = w, full_h = h;
    choose_size(&w, &h, bits, o->enc_w, coded);
    if (o->enc && w > o->enc_w && o->enc_w * full_h == o->enc_h * full_w &&
        now - o->enc_at < GROW_MS)
        w = o->enc_w, h = o->enc_h;
    bool fresh = !o->enc;
    if (o->enc && (o->enc_w != w || o->enc_h != h)) {
        m->picture_encoder_close(o->enc);
        o->enc = NULL;
        fresh  = true;
        pthread_mutex_lock(&k->lock);
        o->coded *= (f64)w * h / ((f64)o->enc_w * o->enc_h);
        pthread_mutex_unlock(&k->lock);
    }
    if (!o->enc) {
        o->enc = m->picture_encoder(
            &(MediaEncode){.codec = CODEC_H264, .w = w, .h = h, .bits = bits, .live = true},
            on_coded, o);
        o->enc_at   = now;
        o->enc_w    = w;
        o->enc_h    = h;
        o->enc_bits = bits;
    } else if (abs(bits - o->enc_bits) > o->enc_bits / 12) {
        m->picture_encoder_bits(o->enc, bits);
        o->enc_bits = bits;
    }
    if (o->enc)
        m->picture_encode(o->enc, f, now / 1000, key || fresh);
}

/**
 * LiveListener.picture.
 * @param ud (void*) Sender
 * @param f (MediaFrame*)
 * @return (void)
 */
static void on_picture(void* ud, MediaFrame* f) {
    Sender* o = ud;
    pthread_mutex_lock(&o->coding);
    MediaFrame* old = o->last;
    o->last         = media_frame_ref(f);
    o->last_at      = now_ms();
    code_picture(o, f);
    pthread_mutex_unlock(&o->coding);
    media_frame_unref(old);
}

/**
 * Code the 20 ms of sound that a sender has gathered.
 * @param o (Sender*)
 * @param c (RtcCodec)
 * @param out (u8*)
 * @param cap (int)
 * @return (int) bytes, 0 or less: none
 */
static int code_sound(Sender* o, RtcCodec c, u8* out, int cap) {
    const MediaPlatform* m = media_platform();
    if (c != RTC_USUAL)
        return phone_code(o->past, o->pcm, OPUS_FRAME, c == RTC_PCMA, out);
    if (!o->enc && m->sound_encoder)
        o->enc = m->sound_encoder(&(MediaEncode){
            .codec = CODEC_OPUS, .rate = LIVE_RATE, .channels = 1, .bits = SOUND_BITS});
    return o->enc ? m->sound_encode(o->enc, o->pcm, out, cap) : 0;
}

/**
 * Send a packet of sound, or of a key.
 * @param o (Sender*) with a section that sends
 * @param h (RtpHead) without number
 * @param now (f64)
 * @return (void)
 */
static void send_sound(Sender* o, RtpHead h, f64 now) {
    h.seq       = o->seq++;
    o->time_at  = now;
    o->sent_any = true;
    o->bytes += send_packet(o->k, &o->k->slot[o->slot], h, now);
    o->packets++;
}

/**
 * Send what is due of a key that is pressed; the sound is silent meanwhile.
 * @param o (Sender*) with a section that sends
 * @param now (f64)
 * @return (bool) false: there is none
 */
static bool send_tone(Sender* o, f64 now) {
    const RtcMedia* m = &o->k->slot[o->slot].m;
    if (!o->tone.ms) {
        o->tone      = o->next_tone;
        o->next_tone = (KeyTone){0};
    }
    if (!o->tone.ms || !m->tones)
        return false;
    u8 b[4];
    const bool first = !o->tone.begun,
               last  = tone_step(&o->tone, o->time, clock_of(m->kind, m->codec), b);
    for (int i = 0; i < (last ? 3 : 1); i++)
        send_sound(o,
                   (RtpHead){.payload = m->tones,
                             .time    = o->tone.time,
                             .wide    = -1,
                             .marker  = first && !i,
                             .body    = str_n((char*)b, sizeof b)},
                   now);
    return true;
}

/**
 * LiveListener.sound: a packet for each 20 ms.
 * @param ud (void*) Sender
 * @param pcm (const f32*)
 * @param n (int)
 * @param channels (int)
 * @return (void)
 */
static void on_sound(void* ud, const f32* pcm, int n, int channels) {
    Sender* o  = ud;
    RtcLink* k = o->k;
    u8 out[1500];
    pthread_mutex_lock(&o->coding);
    for (int i = 0; i < n; i++) {
        const f32* at     = &pcm[i * channels];
        o->pcm[o->npcm++] = channels == 2 ? (at[0] + at[1]) / 2 : at[0];
        if (o->npcm < OPUS_FRAME)
            continue;
        o->npcm = 0;
        pthread_mutex_lock(&k->lock);
        const Section* s = &k->slot[o->slot];
        const RtcCodec c = s->m.codec;
        pthread_mutex_unlock(&k->lock);
        const int bytes = code_sound(o, c, out, sizeof out);
        const f64 now   = now_ms();
        pthread_mutex_lock(&k->lock);
        if (bytes > 0 && s->out == o && s->on && s->m.send && s->m.codec == c && k->srtp_out &&
            !send_tone(o, now))
            send_sound(o,
                       (RtpHead){.payload = s->m.payload,
                                 .time    = o->time,
                                 .wide    = -1,
                                 .marker  = !o->sent_any,
                                 .body    = str_n((char*)out, (size_t)bytes)},
                       now);
        o->time += (u32)clock_of(MEDIA_AUDIO, c) / 50;
        pthread_mutex_unlock(&k->lock);
    }
    pthread_mutex_unlock(&o->coding);
}

/**
 * Share the bits out among the sections that send pictures.
 * @param k (RtcLink*) locked
 * @return (void)
 */
static void share_bits(RtcLink* k) {
    int films = 0;
    f64 left  = k->rate.target;
    for (int i = 0; i < RTC_TRACKS; i++) {
        const Section* s = &k->slot[i];
        if (!s->on || !s->m.send || !s->out)
            continue;
        films += s->m.kind == MEDIA_VIDEO;
        left -= s->m.kind == MEDIA_AUDIO ? SOUND_BITS * 1.5 : 0;
    }
    for (int i = 0; i < RTC_TRACKS; i++) {
        const Section* s = &k->slot[i];
        if (s->on && s->out && s->m.kind == MEDIA_VIDEO) {
            const int bits = (int)MAX(left / MAX(films, 1) * .93, 60000);
            s->out->bits   = s->m.max_bits ? MIN(bits, s->m.max_bits) : bits;
        }
    }
}

/**
 * Send what is due of the packets that wait.
 * @param k (RtcLink*) locked
 * @param now (f64)
 * @return (f64) when to call again
 */
static f64 pace(RtcLink* k, f64 now) {
    if (k->queue_at == k->queue.n) {
        k->queue_at = k->queue.n = 0;
        k->pace_at               = now;
        return INFINITY;
    }
    const f64 speed = MAX(k->rate.target * 2.5, 3e5) / 8000;
    k->budget       = MIN(k->budget + (now - k->pace_at) * speed, speed * 20);
    k->pace_at      = now;
    while (k->queue_at < k->queue.n && k->budget > 0) {
        const Queued q = k->queue.p[k->queue_at++];
        Section* s     = &k->slot[q.slot];
        if (!s->on || !s->out)
            continue;
        Sent* p = &s->out->history[q.seq % HISTORY];
        if (!p->used || p->seq != q.seq)
            continue;
        p->wide         = k->wide & 0xffff;
        const RtpHead h = {.marker  = p->marker,
                           .payload = p->payload,
                           .seq     = p->seq,
                           .time    = p->time,
                           .wide    = -1,
                           .body    = buf_str(&p->body)};
        const size_t n  = send_packet(k, s, h, now);
        k->budget -= (f64)n;
        s->out->bytes += n;
        s->out->packets++;
    }
    if (k->queue_at > 4096) {
        memmove(k->queue.p, k->queue.p + k->queue_at,
                (k->queue.n - k->queue_at) * sizeof *k->queue.p);
        k->queue.n -= k->queue_at;
        k->queue_at = 0;
    }
    return now + PACE_MS;
}

/**
 * Find the section that sends with an SSRC.
 * @param k (RtcLink*) locked
 * @param ssrc (u32)
 * @return (Section*) or NULL
 */
static Section* sending(RtcLink* k, u32 ssrc) {
    for (int i = 0; i < RTC_TRACKS; i++)
        if (k->slot[i].on && k->slot[i].out && k->slot[i].m.ssrc == ssrc)
            return &k->slot[i];
    return NULL;
}

/**
 * RtcpHost.report.
 * @param ud (void*)
 * @param ssrc (u32)
 * @param lost (f64)
 * @param last_sr (u32)
 * @param delay (u32)
 * @param jitter (u32)
 * @return (void)
 */
static void on_report(void* ud, u32 ssrc, f64 lost, u32 last_sr, u32 delay, u32 jitter) {
    RtcLink* k = ud;
    Section* s = sending(k, ssrc);
    UNUSED(last_sr);
    UNUSED(delay);
    UNUSED(jitter);
    if (!s)
        return;
    s->out->loss = lost;
    if (!s->m.ext_wide && s->m.kind == MEDIA_VIDEO)
        rate_loss(&k->rate, lost, now_ms());
}

/**
 * RtcpHost.sender: for the delay that our next report tells.
 * @param ud (void*)
 * @param ssrc (u32)
 * @param middle (u32)
 * @return (void)
 */
static void on_sender(void* ud, u32 ssrc, u32 middle) {
    RtcLink* k = ud;
    for (int i = 0; i < RTC_TRACKS; i++) {
        Receiver* r = k->slot[i].in;
        if (!r || !r->known || r->ssrc != ssrc)
            continue;
        r->count.sr_time = middle;
        r->count.sr_at   = now_ms();
    }
}

/**
 * RtcpHost.nack: send a packet again, not more often than an answer takes.
 * @param ud (void*)
 * @param ssrc (u32)
 * @param seq (u16)
 * @return (void)
 */
static void on_nack(void* ud, u32 ssrc, u16 seq) {
    RtcLink* k    = ud;
    Section* s    = sending(k, ssrc);
    const f64 now = now_ms();
    if (!s || s->m.kind != MEDIA_VIDEO)
        return;
    Sent* p = &s->out->history[seq % HISTORY];
    if (!p->used || p->seq != seq || p->wide < 0 || k->budget < -MAX_DEBT ||
        now - p->again < MAX(ice_rtt(k->ice), 10))
        return;
    p->again        = now;
    const RtpHead h = {.marker  = p->marker,
                       .payload = p->payload,
                       .seq     = p->seq,
                       .time    = p->time,
                       .wide    = p->wide,
                       .body    = buf_str(&p->body)};
    const size_t n  = send_packet(k, s, h, now);
    k->budget -= (f64)n;
    s->out->bytes += n;
    s->out->again++;
}

/**
 * RtcpHost.key.
 * @param ud (void*)
 * @param ssrc (u32)
 * @return (void)
 */
static void on_key(void* ud, u32 ssrc) {
    Section* s = sending(ud, ssrc);
    if (s)
        s->out->key_wanted = true;
}

/**
 * RtcpHost.limit.
 * @param ud (void*)
 * @param bits (f64)
 * @return (void)
 */
static void on_limit(void* ud, f64 bits) { ((RtcLink*)ud)->rate.limit = bits; }

/**
 * RtcpHost.arrived.
 * @param ud (void*)
 * @param wide (u16)
 * @param at (f64)
 * @return (void)
 */
static void on_arrived(void* ud, u16 wide, f64 at) {
    rate_arrived(&((RtcLink*)ud)->rate, wide, at, now_ms());
}

/**
 * RtcpHost.arrived_end.
 * @param ud (void*)
 * @return (void)
 */
static void on_arrived_end(void* ud) { rate_step(&((RtcLink*)ud)->rate, now_ms()); }

/**
 * RtcpHost.bye: nothing to do, the description says when a track ends.
 * @param ud (void*)
 * @param ssrc (u32)
 * @return (void)
 */
static void on_bye(void* ud, u32 ssrc) {
    UNUSED(ud);
    UNUSED(ssrc);
}

/**
 * Tell whether a section may get a kind of packet.
 * @param m (const RtcMedia*)
 * @param payload (int)
 * @param codec (RtcCodec*) gets what it is; NULL is allowed
 * @return (bool)
 */
static bool accepts(const RtcMedia* m, int payload, RtcCodec* codec) {
    for (int i = 0; i < m->naccept; i++)
        if (m->accept[i] == payload) {
            if (codec)
                *codec = m->codecs[i];
            return true;
        }
    return false;
}

/**
 * Find the section that a packet is for: by its name, by its SSRC, or as the only one that takes
 * this kind of payload.
 * @param k (RtcLink*) locked
 * @param h (const RtpHead*)
 * @return (Section*) or NULL
 */
static Section* section_for(RtcLink* k, const RtpHead* h) {
    Section *only = NULL, *named = NULL, *told = NULL;
    int many = 0;
    for (int i = 0; i < RTC_TRACKS; i++) {
        Section* s = &k->slot[i];
        if (!s->on || !s->m.receive || !accepts(&s->m, h->payload, NULL))
            continue;
        if (s->in && s->in->known && s->in->ssrc == h->ssrc && !h->mid.n)
            return s;
        if (h->mid.n && str_eq(h->mid, str_c(s->m.mid)))
            named = s;
        for (int n = 0; n < s->m.ntheirs; n++)
            if (s->m.theirs[n] == h->ssrc)
                told = s;
        only = s;
        many++;
    }
    return h->mid.n ? named : told ? told : many == 1 ? only : NULL;
}

/**
 * Make what a section needs to receive.
 * @param s (Section*)
 * @param kind (MediaKind)
 * @return (Receiver*)
 */
static Receiver* receiver(Section* s, MediaKind kind) {
    if (s->in)
        return s->in;
    Receiver* r = xcalloc(1, sizeof *r);
    r->kind     = kind;
    r->sink     = live_new(kind, NULL, NULL);
    if (kind == MEDIA_VIDEO)
        r->pictures = rtp_pictures_new();
    else
        r->sound = rtp_sound_new();
    s->in = r;
    return r;
}

/**
 * Another stream comes in a section from now on: its numbers begin somewhere else.
 * @param r (Receiver*)
 * @return (void)
 */
static void stream_changed(Receiver* r) {
    r->count = (RtpCount){0};
    if (r->pictures) {
        rtp_pictures_free(r->pictures);
        r->pictures = rtp_pictures_new();
    } else {
        rtp_sound_free(r->sound);
        r->sound = rtp_sound_new();
    }
}

/**
 * Take a packet of sound, pictures or reports.
 * @param k (RtcLink*) locked
 * @param packet (Str) encrypted
 * @param now (f64)
 * @return (void)
 */
void media_packet(RtcLink* k, Str packet, f64 now) {
    Buf b           = {0};
    const u8 second = packet.n > 1 ? (u8)packet.p[1] : 0;
    const bool rtcp = second >= 192 && second <= 223;
    if (!k->srtp_in)
        return;
    buf_puts(&b, packet);
    if (!srtp_open(k->srtp_in, &b, rtcp)) {
        buf_free(&b);
        return;
    }
    if (rtcp) {
        rtcp_read(buf_str(&b), &(RtcpHost){k, on_report, on_sender, on_nack, on_key, on_limit,
                                           on_arrived, on_arrived_end, on_bye});
        buf_free(&b);
        return;
    }
    RtpExt x = {0};
    for (int i = 0; i < RTC_TRACKS; i++)
        if (k->slot[i].on) {
            x.wide = x.wide ? x.wide : k->slot[i].m.ext_wide;
            x.mid  = x.mid ? x.mid : k->slot[i].m.ext_mid;
        }
    RtpHead h;
    Section* s = rtp_parse(buf_str(&b), &x, &h) ? section_for(k, &h) : NULL;
    if (h.wide >= 0 && k->seen.list.n < 1000) {
        vec_push(&k->seen.list, (struct WideOne){(u16)h.wide, now});
        k->seen_ssrc = h.ssrc;
    }
    if (s) {
        Receiver* r = receiver(s, s->m.kind);
        if (r->known && r->ssrc != h.ssrc)
            stream_changed(r);
        r->known   = true;
        r->ssrc    = h.ssrc;
        RtcCodec c = RTC_USUAL;
        accepts(&s->m, h.payload, &c);
        r->clock = clock_of(s->m.kind, c);
        rtp_count(&r->count, &h, r->clock, now);
        if (r->pictures)
            rtp_pictures_put(r->pictures, &h, now);
        else {
            Buf body = {0};
            buf_putc(&body, (char)c);
            buf_puts(&body, h.body);
            h.body = buf_str(&body);
            rtp_sound_put(r->sound, &h, r->clock, now);
            buf_free(&body);
        }
        if (!r->told)
            link_news(k, (RtcNews){.what = RTC_ARRIVING, .id = (int)(s - k->slot)});
        r->told = true;
    }
    buf_free(&b);
}

/**
 * Send the regular reports.
 * @param k (RtcLink*) locked
 * @param now (f64)
 * @return (void)
 */
static void report(RtcLink* k, f64 now) {
    Buf b = {0};
    u32 of[31];
    RtpCount* c[31];
    int n = 0, senders = 0;
    for (int i = 0; i < RTC_TRACKS && n < 31; i++) {
        Receiver* r = k->slot[i].in;
        if (k->slot[i].on && r && r->known) {
            of[n]  = r->ssrc;
            c[n++] = &r->count;
        }
    }
    const f64 wall = wall_ms() / 1000 + 2208988800.;
    const u64 ntp  = (u64)wall << 32 | (u64)((wall - floor(wall)) * 4294967296.);
    for (int i = 0; i < RTC_TRACKS; i++) {
        const Section* s = &k->slot[i];
        if (!s->on || !s->m.send || !s->out || !s->out->sent_any)
            continue;
        const int clock    = clock_of(s->m.kind, s->m.codec);
        const RtcpSender x = {.ntp = ntp,
                              .time =
                                  s->out->time + (u32)(i64)((now - s->out->time_at) * clock / 1000),
                              .packets = s->out->packets,
                              .bytes   = (u32)s->out->bytes};
        rtcp_put_report(&b, s->m.ssrc, &x, of, c, senders++ ? 0 : n, now);
        rtcp_put_name(&b, s->m.ssrc, str_c(k->cname));
        send_reports(k, &b);
    }
    if (!senders && n) {
        rtcp_put_report(&b, k->ssrc, NULL, of, c, n, now);
        rtcp_put_name(&b, k->ssrc, str_c(k->cname));
        send_reports(k, &b);
    }
}

/**
 * Take whole pictures out of the store of a section, and ask for what is missing.
 * @param k (RtcLink*) locked
 * @param r (Receiver*)
 * @param now (f64)
 * @return (void)
 */
static void collect(RtcLink* k, Receiver* r, f64 now) {
    RtpPicture p;
    u16 missing[64];
    Buf b = {0};
    while (r->ready.n < MAX_READY && rtp_pictures_next(r->pictures, now, &p))
        vec_push(&r->ready, p);
    const int n = rtp_pictures_missing(r->pictures, now, ice_rtt(k->ice), missing, 64);
    if (n) {
        rtcp_put_nack(&b, k->ssrc, r->ssrc, missing, n);
        r->asked += (u32)n;
    }
    if (rtp_pictures_lost(r->pictures, now) || r->broken) {
        rtcp_put_key(&b, k->ssrc, r->ssrc);
        r->broken = false;
    }
    send_reports(k, &b);
}

/**
 * Do what is due.
 * @param k (RtcLink*) locked
 * @param now (f64)
 * @return (f64) when to call again
 */
f64 media_tick(RtcLink* k, f64 now) {
    f64 next = INFINITY;
    if (!k->srtp_out)
        return next;
    share_bits(k);
    next = pace(k, now);
    for (int i = 0; i < RTC_TRACKS; i++) {
        Receiver* r = k->slot[i].in;
        if (!r || !r->known)
            continue;
        if (r->pictures) {
            collect(k, r, now);
            next = MIN(next, now + 15);
        }
        Buf b             = {0};
        RtpSoundStep step = SOUND_NONE;
        while (r->sound && r->heard.n < MAX_HEARD &&
               (step = rtp_sound_next(r->sound, now, &b, &r->due)) != SOUND_NONE) {
            vec_push(&r->heard, b);
            b = (Buf){0};
        }
        if (r->sound)
            next = MIN(next, r->due);
    }
    if (now >= k->wide_at && k->seen.list.n) {
        Buf b      = {0};
        k->wide_at = now + WIDE_MS;
        rtcp_put_wide(&b, k->ssrc, k->seen_ssrc, &k->seen);
        send_reports(k, &b);
    }
    if (now >= k->report_at) {
        k->report_at = now + REPORT_MS * (.8 + .4 * (rtc_random() % 1000) / 1000.);
        report(k, now);
    }
    return MIN(next, k->report_at);
}

/**
 * MediaPlatform.video_open's out: a picture for whoever watches.
 * @param ud (void*) Receiver
 * @param f (MediaFrame*) or NULL
 * @return (void)
 */
static void on_decoded(void* ud, MediaFrame* f) {
    Receiver* r = ud;
    if (f) {
        live_picture(r->sink, f);
        __atomic_add_fetch(&r->frames, 1, __ATOMIC_RELAXED);
    } else
        r->broken = true;
    media_frame_unref(f);
}

/**
 * Decode a picture, with another decoder when its parameters have changed.
 * @param r (Receiver*)
 * @param p (const RtpPicture*)
 * @return (void)
 */
static void decode_picture(Receiver* r, const RtpPicture* p) {
    const MediaPlatform* m = media_platform();
    if (p->sps.n && p->pps.n) {
        Buf sets = {0};
        int w = 0, h = 0;
        MediaFormat* f = media_format_new(MEDIA_VIDEO, CODEC_H264);
        wr(&sets, 1, 4);
        buf_puts(&sets, buf_str(&p->sps));
        wr(&sets, 1, 4);
        buf_puts(&sets, buf_str(&p->pps));
        const bool ok = h264_config(buf_str(&sets), &f->config, &w, &h);
        f->w          = w;
        f->h          = h;
        buf_free(&sets);
        if (ok && (!r->fmt || !media_format_same(r->fmt, f))) {
            if (r->dec) {
                m->video_wait(r->dec);
                m->video_close(r->dec);
            }
            r->dec = m->video_open ? m->video_open(f, on_decoded, r) : NULL;
            media_format_unref(r->fmt);
            r->fmt = media_format_ref(f);
        }
        media_format_unref(f);
    }
    if (!r->dec)
        return;
    const MediaPacket packet = {.fmt  = r->fmt,
                                .pts  = p->time / 90000.,
                                .dts  = p->time / 90000.,
                                .key  = p->key,
                                .data = p->avc.p,
                                .n    = p->avc.n};
    if (!m->video_decode(r->dec, &packet, true))
        r->broken = true;
}

/**
 * Decode a packet of sound into r->pcm.
 * @param r (Receiver*)
 * @param c (RtcCodec)
 * @param packet (Str)
 * @return (int) frames, 0 or less: none
 */
static int decode_sound(Receiver* r, RtcCodec c, Str packet) {
    const MediaPlatform* m = media_platform();
    if (c == RTC_PCMU || c == RTC_PCMA)
        return phone_decode(r->past, packet, c == RTC_PCMA, r->pcm, 5760);
    if (c != RTC_USUAL || !packet.n)
        return 0;
    if (!r->dec && m->audio_open) {
        MediaFormat* f = media_format_new(MEDIA_AUDIO, CODEC_OPUS);
        f->rate        = LIVE_RATE;
        f->channels    = 2;
        r->dec         = m->audio_open(f);
        media_format_unref(f);
    }
    return r->dec ? m->audio_decode(r->dec, packet, r->pcm, 5760) : 0;
}

/**
 * Play 20 ms of sound; what is lost is covered by the end of what was there, which fades. So are
 * the keys of a telephone: a page is not told of them.
 * @param r (Receiver*)
 * @param packet (Str) RtcCodec, then what came; empty: lost
 * @return (void)
 */
static void play_sound(Receiver* r, Str packet) {
    const int n =
        packet.n ? decode_sound(r, (RtcCodec)packet.p[0], str_sub(packet, 1, packet.n)) : 0;
    if (n > 0) {
        r->npcm = n;
        r->fade = 1;
    } else {
        const f32 to = r->fade > .05f ? r->fade * .5f : 0;
        const f32 k  = r->fade > 0 ? to / r->fade : 0;
        for (int i = 0; i < r->npcm * 2; i++)
            r->pcm[i] *= k;
        r->fade = to;
        if (!r->npcm)
            return;
    }
    live_sound(r->sink, r->pcm, r->npcm, 2);
}

/**
 * Decode what is there, and code again what somebody waits for.
 * @param k (RtcLink*) not locked
 * @param now (f64)
 * @return (f64) when to call again
 */
f64 media_play(RtcLink* k, f64 now) {
    for (int i = 0; i < RTC_TRACKS; i++) {
        pthread_mutex_lock(&k->lock);
        Receiver* r            = k->slot[i].in;
        Sender* o              = k->slot[i].out;
        typeof(r->ready) ready = {0};
        typeof(r->heard) heard = {0};
        if (r) {
            ready    = r->ready;
            heard    = r->heard;
            r->ready = (typeof(r->ready)){0};
            r->heard = (typeof(r->heard)){0};
        }
        const bool again = o && o->kind == MEDIA_VIDEO && k->srtp_out && k->slot[i].m.send &&
                           (o->key_wanted || !o->sent_any);
        if (again && !pthread_mutex_trylock(&o->coding)) {
            pthread_mutex_unlock(&k->lock);
            if (o->last && now - o->last_at > REFRESH_MS) {
                o->last_at = now;
                code_picture(o, o->last);
            }
            pthread_mutex_unlock(&o->coding);
        } else
            pthread_mutex_unlock(&k->lock);
        for (size_t n = 0; n < ready.n; n++) {
            decode_picture(r, &ready.p[n]);
            rtp_picture_free(&ready.p[n]);
        }
        for (size_t n = 0; n < heard.n; n++) {
            play_sound(r, buf_str(&heard.p[n]));
            buf_free(&heard.p[n]);
        }
        vec_free(&ready);
        vec_free(&heard);
    }
    return now + 1000;
}

/**
 * Set what was agreed on for a section.
 * @param k (RtcLink*)
 * @param slot (int)
 * @param m (const RtcMedia*)
 * @return (void)
 */
void rtc_media(RtcLink* k, int slot, const RtcMedia* m) {
    pthread_mutex_lock(&k->lock);
    k->slot[slot].m  = *m;
    k->slot[slot].on = true;
    pthread_mutex_unlock(&k->lock);
    link_wake(k);
}

/**
 * Nothing goes out or comes in any more.
 * @param k (RtcLink*)
 * @param slot (int)
 * @return (void)
 */
void rtc_media_off(RtcLink* k, int slot) {
    rtc_media_source(k, slot, NULL);
    pthread_mutex_lock(&k->lock);
    k->slot[slot].on = false;
    pthread_mutex_unlock(&k->lock);
}

/**
 * Free what sends a section; nothing of it runs any more.
 * @param o (Sender*)
 * @return (void)
 */
static void sender_free(Sender* o) {
    const MediaPlatform* m = media_platform();
    if (o->enc && o->kind == MEDIA_VIDEO)
        m->picture_encoder_close(o->enc);
    else if (o->enc)
        m->sound_encoder_close(o->enc);
    media_frame_unref(o->last);
    for (int i = 0; i < HISTORY; i++)
        buf_free(&o->history[i].body);
    pthread_mutex_destroy(&o->coding);
    free(o);
}

/**
 * Set what a section sends, from now on.
 * @param k (RtcLink*)
 * @param slot (int)
 * @param src (LiveSource*) gets a reference; NULL: nothing
 * @return (void)
 */
void rtc_media_source(RtcLink* k, int slot, LiveSource* src) {
    pthread_mutex_lock(&k->lock);
    Section* s = &k->slot[slot];
    Sender* o  = s->out;
    pthread_mutex_unlock(&k->lock);
    if (o && o->src) {
        live_unlisten(o->src, o->ear);
        live_unref(o->src);
        o->src = NULL;
    }
    if (o && (!src || k->dead)) {
        pthread_mutex_lock(&o->coding);
        media_frame_unref(o->last);
        o->last = NULL;
        pthread_mutex_unlock(&o->coding);
    }
    if (!src)
        return;
    if (!o) {
        o            = xcalloc(1, sizeof *o);
        o->k         = k;
        o->slot      = slot;
        o->kind      = live_kind(src);
        o->seq       = (u16)(rtc_random() & 0x7fff);
        o->time_base = rtc_random();
        o->time      = o->time_base;
        pthread_mutex_init(&o->coding, NULL);
        pthread_mutex_lock(&k->lock);
        s->out = o;
        pthread_mutex_unlock(&k->lock);
    }
    pthread_mutex_lock(&k->lock);
    o->key_wanted = true;
    pthread_mutex_unlock(&k->lock);
    o->src = live_ref(src);
    o->ear = live_listen(src, &(LiveListener){o, on_picture, on_sound, NULL});
}

/**
 * Press a key of a telephone. One that comes while another is pressed waits for its end.
 * @param k (RtcLink*)
 * @param slot (int) of a section with sound; it is sent with the sound of its source
 * @param key (int) 0 to 9, 10: *, 11: #, 12 to 15: A to D
 * @param ms (int)
 * @return (bool) false: the other end does not know keys, or nothing is sent
 */
bool rtc_tone(RtcLink* k, int slot, int key, int ms) {
    pthread_mutex_lock(&k->lock);
    const Section* s = &k->slot[slot];
    const bool on    = s->on && s->m.send && s->m.tones && s->out;
    if (on)
        s->out->next_tone = (KeyTone){.key = key, .ms = ms};
    pthread_mutex_unlock(&k->lock);
    return on;
}

/**
 * Return the source that has what comes in for a section.
 * @param k (RtcLink*)
 * @param slot (int)
 * @param kind (MediaKind)
 * @return (LiveSource*) borrowed
 */
LiveSource* rtc_media_sink(RtcLink* k, int slot, MediaKind kind) {
    pthread_mutex_lock(&k->lock);
    LiveSource* s = receiver(&k->slot[slot], kind)->sink;
    pthread_mutex_unlock(&k->lock);
    return s;
}

/**
 * Return what is known about a section.
 * @param k (RtcLink*)
 * @param slot (int)
 * @param out (RtcMediaStats*)
 * @return (bool) false when it is not in use
 */
bool rtc_media_stats(RtcLink* k, int slot, RtcMediaStats* out) {
    pthread_mutex_lock(&k->lock);
    const Section* s  = &k->slot[slot];
    const Sender* o   = s->out;
    const Receiver* r = s->in;
    *out              = (RtcMediaStats){.ssrc = s->m.ssrc};
    if (o) {
        out->sent         = o->bytes;
        out->packets_sent = o->packets;
        out->frames_sent  = o->frames;
        out->keys         = o->keys;
        out->sent_again   = o->again;
        out->loss_there   = o->loss;
        out->w            = o->enc_w;
        out->h            = o->enc_h;
        out->bits         = o->bits;
    }
    if (r) {
        out->got         = r->count.bytes;
        out->packets_got = r->count.got;
        out->lost        = r->count.lost;
        out->jitter      = r->count.jitter / (r->clock ? r->clock : LIVE_RATE);
        out->frames_got  = __atomic_load_n(&r->frames, __ATOMIC_RELAXED);
        out->asked_again = r->asked;
        out->theirs      = r->ssrc;
    }
    const bool on = s->on;
    pthread_mutex_unlock(&k->lock);
    return on;
}

/**
 * Free all that sends and receives.
 * @param k (RtcLink*) without its thread
 * @return (void)
 */
void media_free(RtcLink* k) {
    const MediaPlatform* m = media_platform();
    for (int i = 0; i < RTC_TRACKS; i++) {
        Receiver* r = k->slot[i].in;
        if (k->slot[i].out)
            sender_free(k->slot[i].out);
        if (!r)
            continue;
        if (r->dec && r->kind == MEDIA_VIDEO) {
            m->video_wait(r->dec);
            m->video_close(r->dec);
        } else if (r->dec)
            m->audio_close(r->dec);
        media_format_unref(r->fmt);
        live_over(r->sink);
        live_unref(r->sink);
        rtp_pictures_free(r->pictures);
        rtp_sound_free(r->sound);
        for (size_t n = 0; n < r->ready.n; n++)
            rtp_picture_free(&r->ready.p[n]);
        for (size_t n = 0; n < r->heard.n; n++)
            buf_free(&r->heard.p[n]);
        vec_free(&r->ready);
        vec_free(&r->heard);
        free(r);
    }
    vec_free(&k->queue);
    vec_free(&k->seen.list);
}
