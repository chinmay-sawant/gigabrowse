#include "rtc_web.h"
#include "fetch.h"

#define SCTP_CHANNELS 1024
#define QUEUE_MAX (16 << 20)

static const char* const state_names[] = {"connecting", "open", "closing", "closed"};

/**
 * Tracer of RTCDataChannel.
 * @param t (JSTracer*)
 * @param p (void*)
 * @return (void)
 */
static void channel_trace(JSTracer* t, void* p) {
    web_listeners_trace(t, &((WebTarget*)p)->ls);
    js_trace(t, ((Channel*)p)->pc_js);
}

/**
 * Finalizer of RTCDataChannel.
 * @param rt (JSRuntime*)
 * @param p (void*)
 * @return (void)
 */
static void channel_done(JSRuntime* rt, void* p) {
    Channel* c = p;
    web_listeners_free(&c->t.ls);
    free(c->label);
    free(c->protocol);
}

WEB_CLASS(RTCDataChannel, .trace = channel_trace, .finalize = channel_done);
#define CHANNEL ((Channel*)w->self)

/**
 * Return a channel of a connection.
 * @param pc (Peer*)
 * @param i (u32)
 * @return (Channel*) NULL past the end
 */
static Channel* channel_at(Peer* pc, u32 i) {
    JSContext* cx = pc->t.o.w->cx;
    return i < (u32)js_length(cx, pc->channels)
               ? web_unwrap(js_get_index(cx, pc->channels, i), WI_RTCDataChannel)
               : NULL;
}

/**
 * Find a channel by its number.
 * @param pc (Peer*)
 * @param id (int)
 * @return (Channel*) or NULL
 */
static Channel* channel_of(Peer* pc, int id) {
    Channel* c;
    for (u32 i = 0; (c = channel_at(pc, i)); i++)
        if (c->id == id && c->state != CHANNEL_CLOSED)
            return c;
    return NULL;
}

/**
 * Give numbers to the channels that have none, and tell the connection of all new ones: the end
 * that is the client of DTLS has the even numbers.
 * @param pc (Peer*) that has agreed on data channels
 * @return (void)
 */
void channels_begin(Peer* pc) {
    Channel* c;
    int next = pc->client ? 0 : 1;
    for (u32 i = 0; (c = channel_at(pc, i)); i++) {
        if (c->told || c->state != CHANNEL_CONNECTING)
            continue;
        while (c->id < 0 && channel_of(pc, next))
            next += 2;
        if (c->id < 0)
            c->id = next;
        c->told = true;
        rtc_channel_open(pc->k, &(RtcChannel){.id          = c->id,
                                              .ordered     = c->ordered,
                                              .negotiated  = c->negotiated,
                                              .retransmits = c->retransmits,
                                              .lifetime    = c->lifetime,
                                              .label       = str_c(c->label),
                                              .protocol    = str_c(c->protocol)});
    }
}

/**
 * Make a channel.
 * @param pc (Peer*)
 * @param label (Str)
 * @param protocol (Str)
 * @return (Channel*)
 */
static Channel* channel_new(Peer* pc, Str label, Str protocol) {
    Web* w      = pc->t.o.w;
    Channel* c  = web_obj_new(w, WI_RTCDataChannel, sizeof *c);
    c->pc       = pc;
    c->pc_js    = SELF(pc);
    c->label    = str_dupz(label);
    c->protocol = str_dupz(protocol);
    c->buffers  = true;
    js_array_push(w->cx, pc->channels, SELF(c));
    return c;
}

/**
 * Move a channel to a state, and tell script.
 * @param w (Web*)
 * @param c (Channel*)
 * @param state (u8)
 * @return (void)
 */
static void channel_state(Web* w, Channel* c, u8 state) {
    static const char* const events[] = {NULL, "open", "closing", "close"};
    if (c->state >= state)
        return;
    c->state     = state;
    JSValue self = SELF(c);
    if (state == CHANNEL_CLOSED && c->pc) {
        Peer* pc     = c->pc;
        JSValue left = js_array(w->cx, NULL, 0);
        Channel* at;
        for (u32 i = 0; (at = channel_at(pc, i)); i++)
            if (at != c)
                js_array_push(w->cx, left, SELF(at));
        pc->channels = left;
        c->pc        = NULL;
    }
    web_fire(w, self, str_c(events[state]), (EventInit){0});
    HOLD(self);
}

/**
 * All channels are over.
 * @param pc (Peer*)
 * @param failed (bool) nobody asked for it here
 * @return (void)
 */
void channels_over(Peer* pc, bool failed) {
    Web* w = pc->t.o.w;
    Channel* c;
    for (i64 n = js_length(w->cx, pc->channels); n > 0 && (c = channel_at(pc, 0)); n--) {
        JSValue self = SELF(c);
        if (c->state == CHANNEL_CLOSED)
            break;
        if (failed && c->state == CHANNEL_OPEN) {
            WebEvent* e = web_event_new(w, WI_RTCErrorEvent, S("error"), (EventInit){0});
            web_event_set(e, "error",
                          web_rtc_error(w, "sctp-failure", 12, S("The other end has gone.")));
            c->state = CHANNEL_CLOSING;
            web_dispatch(w, self, e);
        }
        channel_state(w, c, CHANNEL_CLOSED);
        HOLD(self);
    }
}

/**
 * Go through the channels that have a number, for statistics.
 * @param pc (Peer*)
 * @param ud (void*)
 * @param one (void (*)(void* ud, const Channel* c, const char* state))
 * @return (void)
 */
void channels_stats(Peer* pc, void* ud,
                    void (*one)(void* ud, const Channel* c, const char* state)) {
    const Channel* c;
    for (u32 i = 0; (c = channel_at(pc, i)); i++)
        if (c->id >= 0)
            one(ud, c, state_names[c->state]);
}

/**
 * The connection was closed here: its channels are, and script knows.
 * @param pc (Peer*)
 * @return (void)
 */
void channels_silence(Peer* pc) {
    Channel* c;
    for (u32 i = 0; (c = channel_at(pc, i)); i++) {
        c->state = CHANNEL_CLOSED;
        c->pc    = NULL;
    }
}

/**
 * A message has come.
 * @param w (Web*)
 * @param c (Channel*)
 * @param n (const RtcNews*)
 * @return (void)
 */
static void on_message(Web* w, Channel* c, const RtcNews* n) {
    const Str data = n->text.n ? buf_str(&n->text) : S("");
    JSValue v;
    c->got++;
    c->bytes_got += (f64)data.n;
    if (!n->flag)
        v = web_str(w, data);
    else if (c->buffers)
        v = js_arraybuffer(w->cx, data.p, data.n);
    else {
        Buf b = {0};
        buf_puts(&b, data);
        v = web_blob(w, &b, S(""));
    }
    if (js_is_exception(v))
        web_take(w);
    else
        web_dispatch(w, SELF(c), web_message_event(w, v, S(""), 0, JS_NULL));
}

/**
 * Something has happened to a channel; script runs from here.
 * @param pc (Peer*)
 * @param n (const RtcNews*)
 * @return (void)
 */
void channel_news(Peer* pc, const RtcNews* n) {
    Web* w = pc->t.o.w;
    if (n->what == RTC_CHANNEL_NEW) {
        const Str text = n->text.n ? buf_str(&n->text) : S("");
        Channel* c     = channel_new(pc, str_sub(text, 0, (size_t)n->flag),
                                     str_sub(text, (size_t)n->flag, text.n));
        JSValue self   = SELF(c);
        c->id          = n->id;
        c->told        = true;
        c->ordered     = n->channel.ordered;
        c->retransmits = n->channel.retransmits;
        c->lifetime    = n->channel.lifetime;
        WebEvent* e    = web_event_new(w, WI_RTCDataChannelEvent, S("datachannel"), (EventInit){0});
        c->state       = CHANNEL_OPEN;
        web_event_set(e, "channel", self);
        web_dispatch(w, SELF(pc), e);
        if (!pc->closed && c->state == CHANNEL_OPEN)
            web_fire(w, self, S("open"), (EventInit){0});
        HOLD(self);
        return;
    }
    Channel* c = channel_of(pc, n->id);
    if (!c)
        return;
    JSValue self = SELF(c);
    if (n->what == RTC_CHANNEL_OPEN)
        channel_state(w, c, CHANNEL_OPEN);
    else if (n->what == RTC_CHANNEL_OVER) {
        channel_state(w, c, CHANNEL_CLOSING);
        channel_state(w, c, CHANNEL_CLOSED);
    } else if (n->what == RTC_MESSAGE && c->state == CHANNEL_OPEN)
        on_message(w, c, n);
    else if (n->what == RTC_SENT) {
        const f64 was = c->queued;
        c->queued     = MAX(was - (f64)n->number, 0);
        if (was > c->low && c->queued <= c->low)
            web_fire(w, self, S("bufferedamountlow"), (EventInit){0});
    }
    HOLD(self);
}

WEB_OP(RTCPeerConnection, createDataChannel) {
    Peer* pc           = w->self;
    const WVal* d      = w->a[1].dict;
    const WVal *life   = &d[WD_RTCDataChannelInit_maxPacketLifeTime],
               *again  = &d[WD_RTCDataChannelInit_maxRetransmits],
               *id     = &d[WD_RTCDataChannelInit_id];
    const Str protocol = d[WD_RTCDataChannelInit_protocol].s;
    const bool given   = d[WD_RTCDataChannelInit_negotiated].b;
    if (pc->closed)
        return web_fail(w, "InvalidStateError", "The connection is closed.");
    if (js_length(w->cx, pc->channels) >= SCTP_CHANNELS)
        return web_fail(w, "OperationError", "There are too many channels.");
    if (w->a[0].s.n > 65535 || protocol.n > 65535)
        return web_type_error(w, "The label or the protocol is too long.");
    if (life->has && again->has)
        return web_type_error(w, "maxPacketLifeTime and maxRetransmits exclude each other.");
    if (given && !id->has)
        return web_type_error(w, "A channel that is negotiated needs an id.");
    if (given && (id->u >= SCTP_CHANNELS || channel_of(pc, (int)id->u)))
        return web_fail(w, "OperationError", "The id is taken or too large.");
    Channel* c     = channel_new(pc, w->a[0].s, protocol);
    c->ordered     = d[WD_RTCDataChannelInit_ordered].b;
    c->negotiated  = given;
    c->id          = given ? (int)id->u : -1;
    c->retransmits = again->has ? (int)again->u : -1;
    c->lifetime    = life->has ? (int)life->u : -1;
    if (!pc->messages) {
        pc->messages = true;
        peer_renegotiate(pc);
    } else if (pc->begun && pc->remote_port)
        channels_begin(pc);
    return SELF(c);
}

WEB_GET(RTCDataChannel, label) { return web_str(w->w, str_c(CHANNEL->label)); }

WEB_GET(RTCDataChannel, protocol) { return web_str(w->w, str_c(CHANNEL->protocol)); }

WEB_GET(RTCDataChannel, ordered) { return js_bool(CHANNEL->ordered); }

WEB_GET(RTCDataChannel, negotiated) { return js_bool(CHANNEL->negotiated); }

WEB_GET(RTCDataChannel, maxRetransmits) {
    return CHANNEL->retransmits < 0 ? JS_NULL : js_int(CHANNEL->retransmits);
}

WEB_GET(RTCDataChannel, maxPacketLifeTime) {
    return CHANNEL->lifetime < 0 ? JS_NULL : js_int(CHANNEL->lifetime);
}

WEB_GET(RTCDataChannel, id) { return CHANNEL->id < 0 ? JS_NULL : js_int(CHANNEL->id); }

WEB_GET(RTCDataChannel, readyState) { return web_str(w->w, str_c(state_names[CHANNEL->state])); }

WEB_GET(RTCDataChannel, bufferedAmount) { return js_number(CHANNEL->queued); }

WEB_GET(RTCDataChannel, bufferedAmountLowThreshold) { return js_number(CHANNEL->low); }

WEB_SET(RTCDataChannel, bufferedAmountLowThreshold) {
    CHANNEL->low = w->a[0].u;
    return JS_UNDEFINED;
}

WEB_GET(RTCDataChannel, binaryType) {
    return web_str(w->w, CHANNEL->buffers ? S("arraybuffer") : S("blob"));
}

WEB_SET(RTCDataChannel, binaryType) {
    CHANNEL->buffers = w->a[0].e == WE_BinaryType_arraybuffer;
    return JS_UNDEFINED;
}

WEB_OP(RTCDataChannel, send) {
    Channel* c       = CHANNEL;
    const WVal* v    = &w->a[0];
    const bool text  = v->kind == WT_USV || v->kind == WT_STR;
    const WebBlob* b = v->kind == WT_IFACE ? web_unwrap(v->v, WI_Blob) : NULL;
    const Str s      = text ? v->s : b ? blob_bytes(b) : web_buffer_arg(v);
    if (c->state != CHANNEL_OPEN || !c->pc)
        return web_fail(w, "InvalidStateError", "The channel is not open.");
    if (c->pc->remote_max && (f64)s.n > (f64)c->pc->remote_max)
        return web_type_error(w, "The message is larger than the other end takes (%lld bytes).",
                              (long long)c->pc->remote_max);
    if (c->queued + (f64)s.n > QUEUE_MAX)
        return web_fail(w, "OperationError", "Too much waits to be sent.");
    c->queued += (f64)s.n;
    c->sent++;
    c->bytes_sent += (f64)s.n;
    rtc_channel_send(c->pc->k, c->id, s, !text);
    return JS_UNDEFINED;
}

WEB_OP(RTCDataChannel, close) {
    Channel* c = CHANNEL;
    if (c->state >= CHANNEL_CLOSING)
        return JS_UNDEFINED;
    const bool told = c->told;
    c->state        = CHANNEL_CLOSING;
    if (c->pc && told)
        rtc_channel_close(c->pc->k, c->id);
    else
        channel_state(w->w, c, CHANNEL_CLOSED);
    return JS_UNDEFINED;
}
