#include "link.h"

enum {
    KIND_CONTROL      = 50,
    KIND_TEXT         = 51,
    KIND_BINARY       = 53,
    KIND_TEXT_EMPTY   = 56,
    KIND_BINARY_EMPTY = 57,
    MSG_ACK           = 2,
    MSG_OPEN          = 3,
    MAX_CHANNELS      = 1024,
    MAX_NAME          = 65535
};

/**
 * Find a channel.
 * @param k (RtcLink*) locked
 * @param id (int)
 * @return (Channel*) or NULL
 */
static Channel* channel_of(RtcLink* k, int id) {
    for (size_t i = 0; i < k->channels.n; i++)
        if (k->channels.p[i].c.id == id)
            return &k->channels.p[i];
    return NULL;
}

/**
 * Forget a channel and tell the page that it is over.
 * @param k (RtcLink*) locked
 * @param id (int)
 * @return (void)
 */
static void channel_over(RtcLink* k, int id) {
    for (size_t i = 0; i < k->channels.n; i++) {
        if (k->channels.p[i].c.id != id)
            continue;
        free(k->channels.p[i].label);
        free(k->channels.p[i].protocol);
        vec_remove(&k->channels, i);
        link_news(k, (RtcNews){.what = RTC_CHANNEL_OVER, .id = id});
        return;
    }
}

/**
 * Send a message about a channel in it.
 * @param k (RtcLink*) locked
 * @param c (Channel*)
 * @param bytes (Str)
 * @param now (f64)
 * @return (void)
 */
static void control(RtcLink* k, Channel* c, Str bytes, f64 now) {
    c->control += bytes.n;
    sctp_message(k->sctp, &(SctpSend){c->c.id, KIND_CONTROL, true, -1, 0}, bytes, now);
}

/**
 * Open a channel of ours over there.
 * @param k (RtcLink*) locked, with SCTP open
 * @param c (Channel*)
 * @param now (f64)
 * @return (void)
 */
static void open_there(RtcLink* k, Channel* c, f64 now) {
    c->open = true;
    if (!c->c.negotiated && !c->theirs) {
        const Str label = str_c(c->label), protocol = str_c(c->protocol);
        Buf b          = {0};
        const int kind = c->c.retransmits >= 0 ? 1 : c->c.lifetime >= 0 ? 2 : 0;
        wr(&b, MSG_OPEN, 1);
        wr(&b, (u64)(kind | (c->c.ordered ? 0 : 0x80)), 1);
        wr(&b, 256, 2);
        wr(&b, (u64)(kind == 1 ? c->c.retransmits : kind == 2 ? c->c.lifetime : 0), 4);
        wr(&b, label.n, 2);
        wr(&b, protocol.n, 2);
        buf_puts(&b, label);
        buf_puts(&b, protocol);
        control(k, c, buf_str(&b), now);
        buf_free(&b);
    }
    link_news(k, (RtcNews){.what = RTC_CHANNEL_OPEN, .id = c->c.id});
}

/**
 * SctpHost.send.
 * @param ud (void*)
 * @param packet (Str)
 * @return (void)
 */
static void on_send(void* ud, Str packet) { dtls_send(((RtcLink*)ud)->dtls, packet); }

/**
 * SctpHost.open.
 * @param ud (void*)
 * @return (void)
 */
static void on_open(void* ud) {
    RtcLink* k = ud;
    link_news(k, (RtcNews){.what = RTC_CHANNELS, .flag = 1});
    for (size_t i = 0; i < k->channels.n; i++)
        open_there(k, &k->channels.p[i], now_ms());
}

/**
 * The other end opens a channel.
 * @param k (RtcLink*) locked
 * @param id (int)
 * @param r (RtcReader) behind the type
 * @return (void)
 */
static void on_new(RtcLink* k, int id, RtcReader r) {
    const int kind = (int)rd(&r, 1);
    const f64 now  = now_ms();
    RtcNews n      = {.what = RTC_CHANNEL_NEW, .id = id};
    rd(&r, 2);
    const u32 amount    = (u32)rd(&r, 4);
    const size_t nlabel = rd(&r, 2), nprotocol = rd(&r, 2);
    const Str label = rd_bytes(&r, nlabel), protocol = rd_bytes(&r, nprotocol);

    const bool theirs = (id & 1) == (dtls_client(k->dtls) ? 1 : 0);
    if (r.bad || channel_of(k, id) || k->channels.n >= MAX_CHANNELS || !theirs)
        return;
    Channel c = {.c        = {.id          = id,
                              .ordered     = !(kind & 0x80),
                              .retransmits = (kind & 127) == 1 ? (int)MIN(amount, 65535) : -1,
                              .lifetime    = (kind & 127) == 2 ? (int)MIN(amount, 65535) : -1},
                 .label    = str_dupz(label),
                 .protocol = str_dupz(protocol),
                 .open     = true,
                 .theirs   = true};
    vec_push(&k->channels, c);
    control(k, &vec_last(&k->channels), str_n((char[]){MSG_ACK}, 1), now);
    buf_puts(&n.text, label);
    buf_puts(&n.text, protocol);
    n.flag    = (int)label.n;
    n.channel = c.c;
    link_news(k, n);
}

/**
 * SctpHost.message.
 * @param ud (void*)
 * @param stream (int)
 * @param kind (u32)
 * @param bytes (Str)
 * @return (void)
 */
static void on_message(void* ud, int stream, u32 kind, Str bytes) {
    RtcLink* k  = ud;
    RtcReader r = rd_from(bytes);
    if (kind == KIND_CONTROL) {
        if (rd(&r, 1) == MSG_OPEN)
            on_new(k, stream, r);
        return;
    }
    const Channel* c = channel_of(k, stream);
    const bool empty = kind == KIND_TEXT_EMPTY || kind == KIND_BINARY_EMPTY;
    if (!c || c->closing || (!empty && kind != KIND_TEXT && kind != KIND_BINARY))
        return;
    RtcNews n = {.what = RTC_MESSAGE,
                 .id   = stream,
                 .flag = kind == KIND_BINARY || kind == KIND_BINARY_EMPTY};
    if (!empty)
        buf_puts(&n.text, bytes);
    link_news(k, n);
}

/**
 * SctpHost.reset: the other end has closed a channel; we close our half.
 * @param ud (void*)
 * @param stream (int)
 * @return (void)
 */
static void on_reset(void* ud, int stream) {
    RtcLink* k       = ud;
    const Channel* c = channel_of(k, stream);
    if (!c)
        return;
    if (!c->closing)
        sctp_reset(k->sctp, stream);
    channel_over(k, stream);
}

/**
 * SctpHost.sent: bytes left the queue.
 * @param ud (void*)
 * @param stream (int)
 * @param bytes (size_t)
 * @return (void)
 */
static void on_sent(void* ud, int stream, size_t bytes) {
    RtcLink* k = ud;
    Channel* c = channel_of(k, stream);
    if (!c)
        return;
    const size_t ours = MIN(c->control, bytes);
    c->control -= ours;
    if (bytes <= ours)
        return;
    RtcNews* last = k->list_at < k->list.n ? &vec_last(&k->list) : NULL;
    if (last && last->what == RTC_SENT && last->id == stream)
        last->number += bytes - ours;
    else
        link_news(k, (RtcNews){.what = RTC_SENT, .id = stream, .number = bytes - ours});
}

/**
 * SctpHost.failed: all channels are over.
 * @param ud (void*)
 * @return (void)
 */
static void on_failed(void* ud) {
    RtcLink* k = ud;
    while (k->channels.n)
        channel_over(k, k->channels.p[0].c.id);
    link_news(k, (RtcNews){.what = RTC_CHANNELS, .flag = 0});
}

/**
 * Begin with SCTP: DTLS is ready.
 * @param k (RtcLink*) locked
 * @param now (f64)
 * @return (void)
 */
void channels_start(RtcLink* k, f64 now) {
    k->sctp = sctp_new(&(SctpHost){k, on_send, on_open, on_message, on_reset, on_sent, on_failed},
                       5000, k->sctp_port);
    sctp_start(k->sctp, now);
}

/**
 * Data channels were agreed on.
 * @param k (RtcLink*)
 * @param port (int) of SCTP over there
 * @return (void)
 */
void rtc_messages(RtcLink* k, int port) {
    pthread_mutex_lock(&k->lock);
    k->sctp_port = port;
    pthread_mutex_unlock(&k->lock);
    link_wake(k);
}

/**
 * Open a channel, now or as soon as that is possible.
 * @param k (RtcLink*)
 * @param c (const RtcChannel*) with its number
 * @return (void)
 */
void rtc_channel_open(RtcLink* k, const RtcChannel* c) {
    pthread_mutex_lock(&k->lock);
    if (!channel_of(k, c->id) && c->id >= 0 && c->id < SCTP_STREAMS) {
        Channel x = {.c        = *c,
                     .label    = str_dupz(str_sub(c->label, 0, MAX_NAME)),
                     .protocol = str_dupz(str_sub(c->protocol, 0, MAX_NAME))};
        x.c.label = x.c.protocol = S("");
        vec_push(&k->channels, x);
        if (k->sctp && sctp_ready(k->sctp))
            open_there(k, &vec_last(&k->channels), now_ms());
    }
    pthread_mutex_unlock(&k->lock);
    link_wake(k);
}

/**
 * Send a message.
 * @param k (RtcLink*)
 * @param id (int) of an open channel
 * @param bytes (Str)
 * @param binary (bool)
 * @return (void)
 */
void rtc_channel_send(RtcLink* k, int id, Str bytes, bool binary) {
    pthread_mutex_lock(&k->lock);
    Channel* c = channel_of(k, id);
    if (c && c->open && !c->closing && k->sctp) {
        const SctpSend how = {.stream      = id,
                              .kind        = bytes.n  ? (binary ? KIND_BINARY : KIND_TEXT)
                                             : binary ? KIND_BINARY_EMPTY
                                                      : KIND_TEXT_EMPTY,
                              .ordered     = c->c.ordered,
                              .retransmits = c->c.retransmits,
                              .lifetime    = c->c.lifetime >= 0 ? MAX(c->c.lifetime, 1) : 0};
        c->control += !bytes.n;
        sctp_message(k->sctp, &how, bytes.n ? bytes : str_n("", 1), now_ms());
    }
    pthread_mutex_unlock(&k->lock);
    link_wake(k);
}

/**
 * Close a channel once what was sent is out.
 * @param k (RtcLink*)
 * @param id (int)
 * @return (void)
 */
void rtc_channel_close(RtcLink* k, int id) {
    pthread_mutex_lock(&k->lock);
    Channel* c = channel_of(k, id);
    if (c && !c->open)
        channel_over(k, id);
    else if (c && !c->closing) {
        c->closing = true;
        sctp_reset(k->sctp, id);
    }
    pthread_mutex_unlock(&k->lock);
    link_wake(k);
}

/**
 * Free all channels.
 * @param k (RtcLink*) without its thread
 * @return (void)
 */
void channels_free(RtcLink* k) {
    sctp_free(k->sctp);
    k->sctp = NULL;
    for (size_t i = 0; i < k->channels.n; i++) {
        free(k->channels.p[i].label);
        free(k->channels.p[i].protocol);
    }
    vec_free(&k->channels);
}
