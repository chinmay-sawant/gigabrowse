#include "demux.h"

#define MAX_ENTRIES 100000

typedef struct Parser {
    HlsList* l;
    Str base;
    Str (*resolve)(Arena* mem, Str base, Str url);
    HlsSegment next;
    u64 end;
    f64 t;
    i64 seq;
    int group;
    bool stream;
    HlsVariant variant;
} Parser;

/**
 * Find an attribute in the list of a tag; false when it is not there. Quotes are taken off.
 * @param s (Str)
 * @param name (Str)
 * @param out (Str*)
 * @return (bool)
 */
static bool attribute(Str s, Str name, Str* out) {
    while (s.n) {
        ptrdiff_t eq = str_find_ch(s, '=');
        if (eq < 0)
            return false;
        const Str key = str_trim(str_sub(s, 0, (size_t)eq));
        s             = str_sub(s, (size_t)eq + 1, s.n);
        Str v;
        if (s.n && s.p[0] == '"') {
            const ptrdiff_t q = str_find_ch(str_sub(s, 1, s.n), '"');
            v                 = q < 0 ? str_sub(s, 1, s.n) : str_sub(s, 1, (size_t)q + 1);
            s                 = q < 0 ? S("") : str_sub(s, (size_t)q + 2, s.n);
            const ptrdiff_t c = str_find_ch(s, ',');
            s                 = c < 0 ? S("") : str_sub(s, (size_t)c + 1, s.n);
        } else {
            const ptrdiff_t c = str_find_ch(s, ',');
            v                 = c < 0 ? s : str_sub(s, 0, (size_t)c);
            s                 = c < 0 ? S("") : str_sub(s, (size_t)c + 1, s.n);
        }
        if (str_eq(key, name)) {
            *out = v;
            return true;
        }
    }
    return false;
}

/**
 * Read a decimal number at the start of a string.
 * @param s (Str*) moves behind it
 * @return (f64)
 */
static f64 number(Str* s) {
    f64 v = 0, unit = 1;
    size_t i  = 0;
    bool frac = false;
    for (; i < s->n && i < 32 && (ch_digit(s->p[i]) || (s->p[i] == '.' && !frac)); i++) {
        if (s->p[i] == '.') {
            frac = true;
            continue;
        }
        v = v * 10 + (s->p[i] - '0');
        unit *= frac ? 10 : 1;
    }
    *s = str_sub(*s, i, s->n);
    return fmin(v / unit, 9007199254740992.0);
}

/**
 * Read a whole number at the start of a string, at most a limit.
 * @param s (Str*) moves behind it
 * @param max (int)
 * @return (int)
 */
static int whole(Str* s, int max) {
    const f64 v = number(s);
    return v < max ? (int)v : max;
}

/**
 * Read a byte range, length and perhaps @offset; without one it follows the last.
 * @param s (Str)
 * @param end (u64*)
 * @param at (u64*)
 * @param n (u64*)
 * @return (void)
 */
static void byte_range(Str s, u64* end, u64* at, u64* n) {
    *n  = (u64)number(&s);
    *at = *end;
    if (s.n && s.p[0] == '@') {
        s   = str_sub(s, 1, s.n);
        *at = (u64)number(&s);
    }
    *end = *at + *n;
}

/**
 * Read a tag about segments.
 * @param p (Parser*)
 * @param tag (Str)
 * @param v (Str)
 * @return (void)
 */
static void segment_tag(Parser* p, Str tag, Str v) {
    Str a;
    if (str_eq(tag, S("#EXTINF")))
        p->next.dur = number(&v);
    else if (str_eq(tag, S("#EXT-X-BYTERANGE")))
        byte_range(v, &p->end, &p->next.at, &p->next.n);
    else if (str_eq(tag, S("#EXT-X-DISCONTINUITY")))
        p->group++;
    else if (str_eq(tag, S("#EXT-X-MEDIA-SEQUENCE")))
        p->seq = (i64)number(&v);
    else if (str_eq(tag, S("#EXT-X-TARGETDURATION")))
        p->l->target = number(&v);
    else if (str_eq(tag, S("#EXT-X-ENDLIST")))
        p->l->ended = true;
    else if (str_eq(tag, S("#EXT-X-KEY")))
        p->l->encrypted |= attribute(v, S("METHOD"), &a) && !str_eq(a, S("NONE"));
    else if (str_eq(tag, S("#EXT-X-MAP")) && attribute(v, S("URI"), &a)) {
        p->next.map = p->resolve(&p->l->mem, p->base, a);
        u64 end = p->next.map_at = p->next.map_n = 0;
        if (attribute(v, S("BYTERANGE"), &a))
            byte_range(a, &end, &p->next.map_at, &p->next.map_n);
    }
}

/**
 * Read a tag of a list of variants.
 * @param p (Parser*)
 * @param tag (Str)
 * @param v (Str)
 * @return (void)
 */
static void variant_tag(Parser* p, Str tag, Str v) {
    Str a;
    if (str_eq(tag, S("#EXT-X-STREAM-INF"))) {
        p->stream  = true;
        p->variant = (HlsVariant){0};
        if (attribute(v, S("BANDWIDTH"), &a))
            p->variant.bandwidth = whole(&a, INT32_MAX);
        if (attribute(v, S("CODECS"), &a))
            p->variant.codecs = arena_str(&p->l->mem, a);
        if (attribute(v, S("AUDIO"), &a))
            p->variant.audio = arena_str(&p->l->mem, a);
        if (attribute(v, S("RESOLUTION"), &a)) {
            p->variant.w = whole(&a, 65535);
            a            = str_sub(a, 1, a.n);
            p->variant.h = whole(&a, 65535);
        }
    }
    if (str_eq(tag, S("#EXT-X-MEDIA")) && attribute(v, S("TYPE"), &a) && str_eq(a, S("AUDIO")) &&
        attribute(v, S("URI"), &a) && p->l->audios.n < 256) {
        HlsAudio x = {.url = p->resolve(&p->l->mem, p->base, a)};
        if (attribute(v, S("GROUP-ID"), &a))
            x.group = arena_str(&p->l->mem, a);
        if (attribute(v, S("NAME"), &a))
            x.name = arena_str(&p->l->mem, a);
        if (attribute(v, S("LANGUAGE"), &a))
            x.lang = arena_str(&p->l->mem, a);
        x.dflt = attribute(v, S("DEFAULT"), &a) && str_eq(a, S("YES"));
        vec_push(&p->l->audios, x);
    }
}

/**
 * Use a line that is an address: of a variant, or of a segment.
 * @param p (Parser*)
 * @param line (Str)
 * @return (void)
 */
static void address(Parser* p, Str line) {
    const Str url = p->resolve(&p->l->mem, p->base, line);
    if (p->stream) {
        p->stream      = false;
        p->variant.url = url;
        if (url.p && p->l->variants.n < 256)
            vec_push(&p->l->variants, p->variant);
        return;
    }
    if (url.p && p->l->segments.n < MAX_ENTRIES && p->next.dur < 86400) {
        p->next.url   = url;
        p->next.start = p->t;
        p->next.seq   = p->seq;
        p->next.group = p->group;
        vec_push(&p->l->segments, p->next);
        p->t += p->next.dur;
    }
    p->seq++;
    p->next.at = p->next.n = 0;
    p->next.dur            = 0;
}

/**
 * Read a playlist of either kind; false when it is none.
 * @param text (Str)
 * @param base (Str) its address
 * @param resolve (Str (*)(Arena* mem, Str base, Str url)) a NULL Str when it fails
 * @param out (HlsList*) freed with hls_free, also after a failure
 * @return (bool)
 */
bool hls_parse(Str text, Str base, Str (*resolve)(Arena* mem, Str base, Str url), HlsList* out) {
    *out     = (HlsList){0};
    Parser p = {.l = out, .base = base, .resolve = resolve};
    if (str_starts(text, S("\xEF\xBB\xBF")))
        text = str_sub(text, 3, text.n);
    if (!str_starts(text, S("#EXTM3U")))
        return false;
    while (text.n) {
        const ptrdiff_t nl = str_find_ch(text, '\n');
        const Str line     = str_trim(nl < 0 ? text : str_sub(text, 0, (size_t)nl));
        text               = nl < 0 ? S("") : str_sub(text, (size_t)nl + 1, text.n);
        if (!line.n)
            continue;
        if (line.p[0] != '#') {
            address(&p, line);
            continue;
        }
        const ptrdiff_t colon = str_find_ch(line, ':');
        const Str tag         = colon < 0 ? line : str_sub(line, 0, (size_t)colon),
                  v           = colon < 0 ? S("") : str_sub(line, (size_t)colon + 1, line.n);
        segment_tag(&p, tag, v);
        variant_tag(&p, tag, v);
    }
    out->duration = out->ended ? p.t : INFINITY;
    return out->variants.n || out->segments.n;
}

/**
 * Free what a playlist holds.
 * @param l (HlsList*)
 * @return (void)
 */
void hls_free(HlsList* l) {
    vec_free(&l->variants);
    vec_free(&l->audios);
    vec_free(&l->segments);
    arena_free(&l->mem);
    *l = (HlsList){0};
}
