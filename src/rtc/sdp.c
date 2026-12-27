#include "internal.h"

enum { MAX_LINES = 20000, MAX_SECTIONS = 256, MAX_LIST = 256, MAX_STREAMS = 16 };

/**
 * Cut the next word off a text.
 * @param s (Str*)
 * @param at (char) what ends it
 * @return (Str)
 */
static Str cut(Str* s, char at) {
    const ptrdiff_t i = str_find_ch(*s, at);
    const Str word    = i < 0 ? *s : str_sub(*s, 0, (size_t)i);
    *s                = i < 0 ? S("") : str_sub(*s, (size_t)i + 1, s->n);
    return word;
}

/**
 * Read a whole number.
 * @param s (Str)
 * @param max (i64)
 * @return (i64) -1 when it is none or too large
 */
static i64 number(Str s, i64 max) {
    i64 v = 0;
    if (!s.n || s.n > 18)
        return -1;
    for (size_t i = 0; i < s.n; i++) {
        if (!ch_digit(s.p[i]))
            return -1;
        v = v * 10 + (s.p[i] - '0');
    }
    return v <= max ? v : -1;
}

/**
 * Note why a description cannot be read.
 * @param o (Sdp*)
 * @param why (const char*)
 * @param line (Str)
 * @return (bool) false
 */
static bool bad(Sdp* o, const char* why, Str line) {
    snprintf(o->error, sizeof o->error, "%s: " STR_FMT, why, STR_ARG(str_cut(line, 60)));
    return false;
}

/**
 * Return a codec of a section by its number, added when it is new.
 * @param s (SdpSection*)
 * @param payload (int)
 * @return (SdpCodec*)
 */
static SdpCodec* codec(SdpSection* s, int payload) {
    for (size_t i = 0; i < s->codecs.n; i++)
        if (s->codecs.p[i].payload == payload)
            return &s->codecs.p[i];
    vec_push(&s->codecs, (SdpCodec){.payload = payload, .channels = 1});
    return &vec_last(&s->codecs);
}

/**
 * Read an m= line.
 * @param o (Sdp*)
 * @param v (Str)
 * @param all (const SdpSection*) what holds for every section
 * @return (bool)
 */
static bool section(Sdp* o, Str v, const SdpSection* all) {
    SdpSection s  = *all;
    const Str was = v;
    s.kind        = cut(&v, ' ');
    s.port        = (int)number(cut(&v, ' '), 65535);
    s.protocol    = cut(&v, ' ');
    s.sends = s.receives = true;
    s.sctp_port          = 5000;
    s.max_message        = 65536;
    if (s.port < 0 || !s.protocol.n || o->sections.n >= MAX_SECTIONS)
        return bad(o, "Invalid m= line", was);
    if (!str_eq(s.kind, S("application")))
        while (v.n && s.payloads.n < MAX_LIST) {
            const i64 payload = number(cut(&v, ' '), 127);
            if (payload < 0) {
                vec_free(&s.payloads);
                return bad(o, "Invalid m= line", was);
            }
            vec_push(&s.payloads, (int)payload);
        }
    vec_push(&o->sections, s);
    return true;
}

/**
 * Read an attribute about a codec.
 * @param s (SdpSection*)
 * @param name (Str)
 * @param v (Str)
 * @return (bool) false when it is about something else
 */
static bool codec_line(SdpSection* s, Str name, Str v) {
    const bool map = str_eq(name, S("rtpmap")), fmtp = str_eq(name, S("fmtp")),
               fb = str_eq(name, S("rtcp-fb"));
    if (!map && !fmtp && !fb)
        return false;
    const Str which   = cut(&v, ' ');
    const i64 payload = number(which, 127);
    if (s->codecs.n >= MAX_LIST || (payload < 0 && !str_eq(which, S("*"))))
        return true;
    for (size_t i = 0; payload < 0 && fb && i < s->codecs.n; i++) {
        s->codecs.p[i].nack |= str_eq(v, S("nack"));
        s->codecs.p[i].pli |= str_eq(v, S("nack pli"));
    }
    if (payload < 0)
        return true;
    SdpCodec* c = codec(s, (int)payload);
    if (map) {
        c->name         = cut(&v, '/');
        c->clock        = (int)number(cut(&v, '/'), 1000000);
        const i64 count = number(v, 255);
        c->channels     = count > 0 ? (int)count : 1;
    } else if (fmtp)
        c->fmtp = v;
    else {
        c->nack |= str_eq(v, S("nack"));
        c->pli |= str_eq(v, S("nack pli"));
        c->ccm |= str_eq(v, S("ccm fir"));
        c->wide |= str_eq(v, S("transport-cc"));
        c->remb |= str_eq(v, S("goog-remb"));
    }
    return true;
}

/**
 * Read an attribute about the way: names, certificates, candidates.
 * @param s (SdpSection*)
 * @param name (Str)
 * @param v (Str)
 * @param line (Str) all of it
 * @return (bool) false when it is about something else
 */
static bool way_line(SdpSection* s, Str name, Str v, Str line) {
    if (str_eq(name, S("ice-ufrag")))
        s->name = v;
    else if (str_eq(name, S("ice-pwd")))
        s->password = v;
    else if (str_eq(name, S("ice-options")))
        s->options = v;
    else if (str_eq(name, S("setup")))
        s->setup = v;
    else if (str_eq(name, S("fingerprint"))) {
        s->algorithm   = cut(&v, ' ');
        s->fingerprint = str_trim(v);
    } else if (str_eq(name, S("candidate")) && s->candidates.n < MAX_LIST)
        vec_push(&s->candidates, line);
    else if (str_eq(name, S("end-of-candidates")))
        s->end_of_candidates = true;
    else
        return false;
    return true;
}

/**
 * Read an attribute of a section.
 * @param s (SdpSection*)
 * @param line (Str) without "a="
 * @return (void)
 */
static void attribute(SdpSection* s, Str line) {
    Str v          = line;
    const Str name = cut(&v, ':');
    if (codec_line(s, name, v) || way_line(s, name, v, line))
        return;
    if (str_eq(name, S("mid")))
        s->mid = v;
    else if (str_eq(name, S("rtcp-mux")))
        s->mux = true;
    else if (str_eq(name, S("rtcp-rsize")))
        s->reduced = true;
    else if (str_eq(name, S("bundle-only")))
        s->bundle_only = true;
    else if (str_eq(name, S("sendrecv")) || str_eq(name, S("sendonly")) ||
             str_eq(name, S("recvonly")) || str_eq(name, S("inactive"))) {
        s->sends    = str_starts(name, S("send"));
        s->receives = str_eq(name, S("sendrecv")) || str_eq(name, S("recvonly"));
    } else if (str_eq(name, S("extmap"))) {
        Str number_text = cut(&v, ' ');
        const i64 id    = number(cut(&number_text, '/'), 14);
        if (id > 0 && s->next < (int)ARRAY_LEN(s->ext)) {
            s->ext[s->next].id    = (int)id;
            s->ext[s->next++].uri = cut(&v, ' ');
        }
    } else if (str_eq(name, S("msid"))) {
        if (s->streams.n < MAX_STREAMS)
            vec_push(&s->streams, cut(&v, ' '));
        s->track = v;
    } else if (str_eq(name, S("ssrc"))) {
        const i64 id = number(cut(&v, ' '), UINT32_MAX);
        bool known   = id < 0;
        for (int i = 0; i < s->nssrc; i++)
            known |= s->ssrc[i] == (u32)id;
        if (!known && s->nssrc < (int)ARRAY_LEN(s->ssrc))
            s->ssrc[s->nssrc++] = (u32)id;
        if (str_starts(v, S("msid:")) && !s->streams.n) {
            v = str_sub(v, 5, v.n);
            vec_push(&s->streams, cut(&v, ' '));
            s->track = v;
        }
    } else if (str_eq(name, S("sctp-port")))
        s->sctp_port = (int)MAX(number(v, 65535), 0);
    else if (str_eq(name, S("max-message-size")))
        s->max_message = MAX(number(v, INT64_MAX), 0);
}

/**
 * Read a description.
 * @param text (Str) copied
 * @param o (Sdp*) to be freed also when it could not be read
 * @return (bool)
 */
bool sdp_parse(Str text, Sdp* o) {
    SdpSection all = {0};
    *o             = (Sdp){0};
    Str rest = arena_str(&o->mem, text), before = rest;
    for (int n = 0; rest.n; n++) {
        before   = rest;
        Str line = cut(&rest, '\n');
        if (line.n && line.p[line.n - 1] == '\r')
            line.n--;
        if (!line.n)
            continue;
        if (line.n < 2 || line.p[1] != '=' || n > MAX_LINES)
            return bad(o, "Invalid SDP line", line);
        const Str v = str_sub(line, 2, line.n);
        if (n == 0 && !str_eq(line, S("v=0")))
            return bad(o, "Expect line: v=", line);
        if (line.p[0] == 'm') {
            if (o->sections.n)
                vec_last(&o->sections).raw.n = (size_t)(before.p - vec_last(&o->sections).raw.p);
            if (!section(o, v, &all))
                return false;
            vec_last(&o->sections).raw = before;
        } else if (line.p[0] == 'a' && o->sections.n)
            attribute(&vec_last(&o->sections), v);
        else if (str_starts(line, S("a=group:BUNDLE"))) {
            Str list = str_trim(str_sub(line, 14, line.n));
            while (list.n && o->bundle.n < MAX_SECTIONS)
                vec_push(&o->bundle, cut(&list, ' '));
        } else if (str_eq(line, S("a=ice-lite")))
            o->lite = true;
        else if (line.p[0] == 'a') {
            Str w          = v;
            const Str name = cut(&w, ':');
            if (!str_eq(name, S("candidate")))
                way_line(&all, name, w, v);
        }
    }
    return o->sections.n || str_starts(text, S("v=0")) ? true : bad(o, "Expect line: v=", text);
}

/**
 * Free a description.
 * @param o (Sdp*)
 * @return (void)
 */
void sdp_free(Sdp* o) {
    for (size_t i = 0; i < o->sections.n; i++) {
        SdpSection* s = &o->sections.p[i];
        vec_free(&s->payloads);
        vec_free(&s->codecs);
        vec_free(&s->candidates);
        vec_free(&s->streams);
    }
    vec_free(&o->sections);
    vec_free(&o->bundle);
    arena_free(&o->mem);
}

/**
 * Return the number of a header extension.
 * @param s (const SdpSection*)
 * @param uri (Str)
 * @return (int) 0 when it is not there
 */
int sdp_ext(const SdpSection* s, Str uri) {
    for (int i = 0; i < s->next; i++)
        if (str_eq(s->ext[i].uri, uri))
            return s->ext[i].id;
    return 0;
}

/**
 * Return a codec by its number.
 * @param s (const SdpSection*)
 * @param payload (int)
 * @return (const SdpCodec*) NULL when nothing says what it is
 */
const SdpCodec* sdp_codec(const SdpSection* s, int payload) {
    for (size_t i = 0; i < s->codecs.n; i++)
        if (s->codecs.p[i].payload == payload)
            return &s->codecs.p[i];
    return NULL;
}

/**
 * Return a parameter of a codec.
 * @param c (const SdpCodec*)
 * @param key (Str)
 * @return (Str) empty when it is not there
 */
Str sdp_fmtp(const SdpCodec* c, Str key) {
    Str rest = c->fmtp;
    while (rest.n) {
        Str one = str_trim(cut(&rest, ';'));
        if (str_ieq(cut(&one, '='), key))
            return one;
    }
    return S("");
}
