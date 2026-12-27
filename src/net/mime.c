#include "internal.h"

#define MAX_PARAMS 256
#define SNIFF_BYTES 1445

/**
 * Tell whether s is a non-empty HTTP token.
 * @param s (Str)
 * @return (bool)
 */
static bool token(Str s) { return header_name_ok(s); }

/**
 * Tell whether s holds only HTTP quoted-string token code points.
 * @param s (Str)
 * @return (bool)
 */
static bool quotable(Str s) {
    for (size_t i = 0; i < s.n; i++) {
        u8 c = (u8)s.p[i];
        if (c != '\t' && (c < 0x20 || c == 0x7F))
            return false;
    }
    return true;
}

/**
 * Return the index of the first a or b at or after i, or s.n.
 * @param s (Str)
 * @param i (size_t)
 * @param a (char)
 * @param b (char)
 * @return (size_t)
 */
static size_t find_either(Str s, size_t i, char a, char b) {
    while (i < s.n && s.p[i] != a && s.p[i] != b)
        i++;
    return i;
}

/**
 * Strip HTTP whitespace from the end only.
 * @param s (Str)
 * @return (Str)
 */
static Str rtrim(Str s) {
    Str t = http_trim(s);
    return t.n ? str_n(s.p, (size_t)(t.p + t.n - s.p)) : str_n(s.p, 0);
}

/**
 * Return a malloc'd copy in ASCII lower case.
 * @param s (Str)
 * @return (Str)
 */
static Str lowered(Str s) {
    char* p = str_dupz(s);
    for (size_t i = 0; i < s.n; i++)
        p[i] = (char)ch_lower((u8)p[i]);
    return str_n(p, s.n);
}

/**
 * Parse a MIME type (MIME Sniffing 4.4); false with *m zeroed on failure, else mime_free it.
 * @param in (Str)
 * @param m (MimeType*)
 * @return (bool)
 */
bool mime_parse(Str in, MimeType* m) {
    *m           = (MimeType){0};
    in           = http_trim(in);
    size_t slash = find_either(in, 0, '/', '/'), i = find_either(in, slash, ';', ';');
    Str type = str_sub(in, 0, slash), sub = rtrim(str_sub(in, slash + 1, i));
    if (slash >= in.n || !token(type) || !token(sub))
        return false;
    m->essence = lowered(str_sub(in, 0, slash + 1 + sub.n));
    m->type    = str_sub(m->essence, 0, slash);
    m->subtype = str_sub(m->essence, slash + 1, m->essence.n);
    Buf val    = {0};
    while (i < in.n) {
        i++;
        while (i < in.n && http_trim(str_n(in.p + i, 1)).n == 0)
            i++;
        size_t e = find_either(in, i, ';', '=');
        Str name = str_sub(in, i, e), v;
        i        = e;
        if (i >= in.n)
            break;
        if (in.p[i] == ';')
            continue;
        if (++i >= in.n)
            break;
        if (in.p[i] == '"') {
            val.n = 0;
            for (i++; i < in.n && in.p[i] != '"'; i++) {
                if (in.p[i] == '\\' && i + 1 < in.n)
                    i++;
                buf_putc(&val, in.p[i]);
            }
            v = val.n ? buf_str(&val) : S("");
            i = find_either(in, i, ';', ';');
        } else {
            e = find_either(in, i, ';', ';');
            v = rtrim(str_sub(in, i, e));
            i = e;
            if (!v.n)
                continue;
        }
        if (!token(name) || !quotable(v) || m->params.n >= MAX_PARAMS ||
            headers_get(&m->params, name).p)
            continue;
        Str key = lowered(name);
        headers_add(&m->params, key, v);
        free((char*)key.p);
    }
    buf_free(&val);
    return true;
}

/**
 * Free a parsed MIME type and zero it.
 * @param m (MimeType*)
 * @return (void)
 */
void mime_free(MimeType* m) {
    free((char*)m->essence.p);
    headers_free(&m->params);
    *m = (MimeType){0};
}

/**
 * Return a parameter value, borrowed; a NULL Str when it is absent.
 * @param m (const MimeType*)
 * @param name (Str)
 * @return (Str)
 */
Str mime_param(const MimeType* m, Str name) { return headers_get(&m->params, name); }

/**
 * Append a MIME type, quoting the parameter values that are not tokens.
 * @param m (const MimeType*)
 * @param out (Buf*)
 * @return (void)
 */
void mime_serialize(const MimeType* m, Buf* out) {
    buf_puts(out, m->essence);
    for (size_t i = 0; i < m->params.n; i++) {
        Str v = m->params.p[i].value;
        buf_putc(out, ';');
        buf_puts(out, m->params.p[i].name);
        buf_putc(out, '=');
        if (token(v)) {
            buf_puts(out, v);
            continue;
        }
        buf_putc(out, '"');
        for (size_t k = 0; k < v.n; k++) {
            if (v.p[k] == '"' || v.p[k] == '\\')
                buf_putc(out, '\\');
            buf_putc(out, v.p[k]);
        }
        buf_putc(out, '"');
    }
}

/**
 * Tell whether an essence is text/html.
 * @param e (Str)
 * @return (bool)
 */
bool mime_is_html(Str e) { return str_eq(e, S("text/html")); }

/**
 * Tell whether an essence is an XML MIME type.
 * @param e (Str)
 * @return (bool)
 */
bool mime_is_xml(Str e) {
    return str_ends(e, S("+xml")) || str_eq(e, S("text/xml")) || str_eq(e, S("application/xml"));
}

/**
 * Tell whether an essence is a JSON MIME type.
 * @param e (Str)
 * @return (bool)
 */
bool mime_is_json(Str e) {
    return str_ends(e, S("+json")) || str_eq(e, S("application/json")) || str_eq(e, S("text/json"));
}

/**
 * Tell whether an essence is a JavaScript MIME type, ignoring case.
 * @param e (Str)
 * @return (bool)
 */
bool mime_is_javascript(Str e) {
    static const char* t[] = {"application/ecmascript",
                              "application/javascript",
                              "application/x-ecmascript",
                              "application/x-javascript",
                              "text/ecmascript",
                              "text/javascript",
                              "text/javascript1.0",
                              "text/javascript1.1",
                              "text/javascript1.2",
                              "text/javascript1.3",
                              "text/javascript1.4",
                              "text/javascript1.5",
                              "text/jscript",
                              "text/livescript",
                              "text/x-ecmascript",
                              "text/x-javascript"};
    for (size_t i = 0; i < ARRAY_LEN(t); i++)
        if (str_ieq(e, str_c(t[i])))
            return true;
    return false;
}

typedef struct Extract {
    MimeType m;
    char* charset;
    bool ok;
} Extract;

/**
 * Let one Content-Type value override the last, which keeps its charset for an equal essence.
 * @param ud (void*)
 * @param v (Str)
 * @return (void)
 */
static void extract_one(void* ud, Str v) {
    Extract* x = ud;
    MimeType t;
    if (!mime_parse(v, &t))
        return;
    if (str_eq(t.essence, S("*/*"))) {
        mime_free(&t);
        return;
    }
    Str cs = mime_param(&t, S("charset"));
    if (!x->ok || !str_eq(t.essence, x->m.essence)) {
        free(x->charset);
        x->charset = cs.p ? str_dupz(cs) : NULL;
    } else if (!cs.p && x->charset)
        headers_add(&t.params, S("charset"), str_c(x->charset));
    mime_free(&x->m);
    x->m  = t;
    x->ok = true;
}

/**
 * Fetch "extract a MIME type" from an already combined value; false with *out zeroed on failure.
 * @param joined (Str)
 * @param out (MimeType*)
 * @return (bool)
 */
bool mime_extract(Str joined, MimeType* out) {
    Extract x = {0};
    header_value_split(joined, extract_one, &x);
    free(x.charset);
    *out = x.m;
    return x.ok;
}

/**
 * Fetch "extract a MIME type" from all Content-Type headers; false on failure.
 * @param h (const Headers*)
 * @param out (MimeType*)
 * @return (bool)
 */
bool headers_extract_mime(const Headers* h, MimeType* out) {
    Buf b = {0};
    headers_get_all(h, S("Content-Type"), &b);
    bool ok = mime_extract(buf_str(&b), out);
    buf_free(&b);
    return ok;
}

typedef struct Pattern {
    Str pat;
    Str mime;
    bool any;
} Pattern;

/**
 * Tell whether the input begins with a pattern.
 * @param in (Str)
 * @param p (const Pattern*)
 * @return (bool)
 */
static bool match(Str in, const Pattern* p) {
    if (in.n < p->pat.n)
        return false;
    for (size_t i = 0; i < p->pat.n; i++)
        if (in.p[i] != p->pat.p[i] && !(p->any && p->pat.p[i] == '?'))
            return false;
    return true;
}

/**
 * Return the MIME type of the first pattern that matches, a NULL Str for none.
 * @param in (Str)
 * @param t (const Pattern*)
 * @param n (size_t)
 * @return (Str)
 */
static Str first_match(Str in, const Pattern* t, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (match(in, &t[i]))
            return t[i].mime;
    return (Str){0};
}

static const Pattern image_types[] = {
    {S("\0\0\1\0"), S("image/x-icon"), 0},
    {S("\0\0\2\0"), S("image/x-icon"), 0},
    {S("BM"), S("image/bmp"), 0},
    {S("GIF87a"), S("image/gif"), 0},
    {S("GIF89a"), S("image/gif"), 0},
    {S("RIFF????WEBPVP"), S("image/webp"), 1},
    {S("\x89PNG\r\n\x1A\n"), S("image/png"), 0},
    {S("\xFF\xD8\xFF"), S("image/jpeg"), 0},
};
static const Pattern av_types[] = {
    {S("FORM????AIFF"), S("audio/aiff"), 1}, {S("ID3"), S("audio/mpeg"), 0},
    {S("OggS\0"), S("application/ogg"), 0},  {S("MThd\0\0\0\6"), S("audio/midi"), 0},
    {S("RIFF????AVI "), S("video/avi"), 1},  {S("RIFF????WAVE"), S("audio/wave"), 1},
};
static const Pattern font_types[] = {
    {S("??????????????????????????????????LP"), S("application/vnd.ms-fontobject"), 1},
    {S("\0\1\0\0"), S("font/ttf"), 0},
    {S("OTTO"), S("font/otf"), 0},
    {S("ttcf"), S("font/collection"), 0},
    {S("wOFF"), S("font/woff"), 0},
    {S("wOF2"), S("font/woff2"), 0},
};
static const Pattern archive_types[] = {
    {S("\x1F\x8B\x08"), S("application/x-gzip"), 0},
    {S("PK\3\4"), S("application/zip"), 0},
    {S("Rar!\x1A\7\0"), S("application/x-rar-compressed"), 0},
};

static const Pattern text_types[] = {
    {S("%!PS-Adobe-"), S("application/postscript"), 0},
    {S("\xFE\xFF??"), S("text/plain"), 1},
    {S("\xFF\xFE??"), S("text/plain"), 1},
    {S("\xEF\xBB\xBF?"), S("text/plain"), 1},
};

/**
 * Tell whether s "matches the signature for MP4": an ftyp box with an mp4 brand.
 * @param s (Str)
 * @return (bool)
 */
static bool is_mp4(Str s) {
    if (s.n < 12)
        return false;
    const u8* p = (const u8*)s.p;
    u32 box     = (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3];
    if (s.n < box || box % 4 || memcmp(p + 4, "ftyp", 4))
        return false;
    if (!memcmp(p + 8, "mp4", 3))
        return true;
    for (u32 i = 16; i < box; i += 4)
        if (!memcmp(p + i, "mp4", 3))
            return true;
    return false;
}

/**
 * Tell whether s "matches the signature for WebM": an EBML header with doctype webm.
 * @param s (Str)
 * @return (bool)
 */
static bool is_webm(Str s) {
    if (!str_starts(s, S("\x1A\x45\xDF\xA3")))
        return false;
    for (size_t i = 4; i + 1 < s.n && i < 38; i++) {
        if (memcmp(s.p + i, "\x42\x82", 2))
            continue;
        i += 2;
        if (i >= s.n)
            return false;
        size_t len = 1;
        for (u8 b = (u8)s.p[i], mask = 0x80; len < 8 && !(b & mask); mask >>= 1)
            len++;
        i += len;
        while (i < s.n && !s.p[i])
            i++;
        return str_starts(str_sub(s, i, s.n), S("webm"));
    }
    return false;
}

/**
 * Return the length of the MPEG layer III frame whose header is at p, or 0. (The standard's rate
 * table selection has MPEG 1 and 2 swapped.)
 * @param p (const u8*)
 * @return (size_t)
 */
static size_t mp3_frame(const u8* p) {
    static const u16 v1[] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320},
                     v2[] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160};
    static const u16 hz[] = {44100, 48000, 32000};
    int version = p[1] >> 3 & 3, layer = p[1] >> 1 & 3, rate = p[2] >> 4, freq = p[2] >> 2 & 3;
    if (p[0] != 0xFF || (p[1] & 0xE0) != 0xE0 || layer != 1 || version == 1 || rate == 15 ||
        freq == 3)
        return 0;
    bool mpeg1 = version == 3;
    u32 f      = hz[freq] / (mpeg1 ? 1u : version == 2 ? 2u : 4u);
    return (mpeg1 ? 144000u * v1[rate] : 72000u * v2[rate]) / f + (p[2] >> 1 & 1);
}

/**
 * Tell whether s "matches the signature for MP3 without ID3": two frame headers in sequence.
 * @param s (Str)
 * @return (bool)
 */
static bool is_mp3(Str s) {
    const u8* p = (const u8*)s.p;
    if (s.n < 4)
        return false;
    size_t skip = mp3_frame(p);
    return skip >= 4 && skip + 4 <= s.n && mp3_frame(p + skip);
}

/**
 * Return the image type the bytes begin like, a NULL Str for none.
 * @param s (Str)
 * @return (Str)
 */
static Str sniff_image(Str s) { return first_match(s, image_types, ARRAY_LEN(image_types)); }

/**
 * Return the audio or video type the bytes begin like, a NULL Str for none.
 * @param s (Str)
 * @return (Str)
 */
static Str sniff_av(Str s) {
    Str r = first_match(s, av_types, ARRAY_LEN(av_types));
    return r.p          ? r
           : is_mp4(s)  ? S("video/mp4")
           : is_webm(s) ? S("video/webm")
           : is_mp3(s)  ? S("audio/mpeg")
                        : r;
}

/**
 * Tell whether s holds a binary data byte as MIME Sniffing defines it.
 * @param s (Str)
 * @return (bool)
 */
static bool binary(Str s) {
    for (size_t i = 0; i < s.n; i++) {
        u8 c = (u8)s.p[i];
        if (c <= 8 || c == 0x0B || (c >= 0x0E && c <= 0x1A) || (c >= 0x1C && c <= 0x1F))
            return true;
    }
    return false;
}

/**
 * Recognize HTML, XML and PDF, the types that can run script; a NULL Str for none.
 * @param s (Str)
 * @return (Str)
 */
static Str sniff_markup(Str s) {
    static const char* tags[] = {"<!DOCTYPE HTML",
                                 "<HTML",
                                 "<HEAD",
                                 "<SCRIPT",
                                 "<IFRAME",
                                 "<H1",
                                 "<DIV",
                                 "<FONT",
                                 "<TABLE",
                                 "<A",
                                 "<STYLE",
                                 "<TITLE",
                                 "<B",
                                 "<BODY",
                                 "<BR",
                                 "<P",
                                 "<!--"};
    Str t                     = s;
    while (t.n && ch_ws((u8)t.p[0])) {
        t.p++;
        t.n--;
    }
    for (size_t i = 0; i < ARRAY_LEN(tags); i++) {
        size_t n = strlen(tags[i]);
        if (t.n > n && (t.p[n] == ' ' || t.p[n] == '>') && str_ieq(str_n(t.p, n), str_c(tags[i])))
            return S("text/html");
    }
    if (str_starts(t, S("<?xml")))
        return S("text/xml");
    return str_starts(s, S("%PDF-")) ? S("application/pdf") : (Str){0};
}

/**
 * Identify a resource of unknown type; HTML, XML and PDF only when scriptable is set.
 * @param s (Str)
 * @param scriptable (bool)
 * @return (Str)
 */
static Str sniff_unknown(Str s, bool scriptable) {
    Str r = {0};
    if (scriptable)
        r = sniff_markup(s);
    if (!r.p)
        r = first_match(s, text_types, ARRAY_LEN(text_types));
    if (!r.p)
        r = sniff_image(s);
    if (!r.p)
        r = sniff_av(s);
    if (!r.p)
        r = first_match(s, archive_types, ARRAY_LEN(archive_types));
    return r.p ? r : binary(s) ? S("application/octet-stream") : S("text/plain");
}

/**
 * Decide whether a resource labelled text/plain is text or binary.
 * @param s (Str)
 * @return (Str)
 */
static Str sniff_text_or_binary(Str s) {
    if (str_starts(s, S("\xFE\xFF")) || str_starts(s, S("\xFF\xFE")) ||
        str_starts(s, S("\xEF\xBB\xBF")))
        return S("text/plain");
    return binary(s) ? S("application/octet-stream") : S("text/plain");
}

/**
 * Return a type name that outlives the parsed MimeType: a slice of the caller's header when it is
 * already lowercase there, else one of a few per-thread slots.
 * @param essence (Str)
 * @param header (Str)
 * @return (Str)
 */
static Str keep(Str essence, Str header) {
    ptrdiff_t at = str_find(header, essence);
    if (at >= 0)
        return str_sub(header, (size_t)at, (size_t)at + essence.n);
    static _Thread_local char slot[8][256];
    static _Thread_local unsigned next;
    if (essence.n > sizeof slot[0])
        return S("application/octet-stream");
    char* p = slot[next++ % ARRAY_LEN(slot)];
    memcpy(p, essence.p, essence.n);
    return str_n(p, essence.n);
}

/**
 * Tell whether s equals one of the n strings.
 * @param s (Str)
 * @param list (const Str*)
 * @param n (size_t)
 * @return (bool)
 */
static bool one_of(Str s, const Str* list, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (str_eq(s, list[i]))
            return true;
    return false;
}

/**
 * Sniff the MIME type for a fetch destination; the result borrows from m or is static.
 * @param header (Str)
 * @param m (const MimeType*)
 * @param known (bool)
 * @param s (Str)
 * @param nosniff (bool)
 * @param ctx (Str)
 * @return (Str)
 */
static Str sniff_supplied(Str header, const MimeType* m, bool known, Str s, bool nosniff, Str ctx) {
    static const Str bug[] = {S("text/plain"), S("text/plain; charset=ISO-8859-1"),
                              S("text/plain; charset=iso-8859-1"), S("text/plain; charset=UTF-8")};

    static const Str images[]  = {S("image/png"),
                                  S("image/jpeg"),
                                  S("image/gif"),
                                  S("image/webp"),
                                  S("image/bmp"),
                                  S("image/x-icon"),
                                  S("image/vnd.microsoft.icon")};
    static const Str unknown[] = {S("unknown/unknown"), S("application/unknown"), S("*/*")};
    static const Str av[]      = {S("audio"), S("video")};
    static const Str pages[]   = {S(""),      S("document"), S("iframe"),
                                  S("frame"), S("object"),   S("embed")};
    Str e = m->essence, r = {0}, own = known ? e : S("");
    if (str_eq(ctx, S("track")))
        return S("text/vtt");
    if (known && (mime_is_xml(e) || mime_is_html(e)))
        return e;
    if (!one_of(ctx, pages, ARRAY_LEN(pages))) {
        if (str_eq(ctx, S("image")))
            r = sniff_image(s);
        else if (one_of(ctx, av, ARRAY_LEN(av)))
            r = sniff_av(s);
        else if (str_eq(ctx, S("font")))
            r = first_match(s, font_types, ARRAY_LEN(font_types));
        return r.p ? r : own;
    }
    if (!known || one_of(e, unknown, ARRAY_LEN(unknown)))
        return sniff_unknown(s, !nosniff);
    if (nosniff)
        return e;
    if (one_of(header, bug, ARRAY_LEN(bug)))
        return sniff_text_or_binary(s);
    if (one_of(e, images, ARRAY_LEN(images)))
        r = sniff_image(s);
    else if (one_of(m->type, av, ARRAY_LEN(av)) || str_eq(e, S("application/ogg")))
        r = sniff_av(s);
    return r.p ? r : e;
}

/**
 * Compute the essence of a response from its first bytes; "" when unknown. Do not free it.
 * @param content_type (Str)
 * @param bytes (Str)
 * @param nosniff (bool)
 * @param context (const char*)
 * @return (Str)
 */
Str net_mime_sniff(Str content_type, Str bytes, bool nosniff, const char* context) {
    MimeType m;
    bool known = mime_extract(content_type, &m);
    Str r      = sniff_supplied(content_type, &m, known, str_sub(bytes, 0, SNIFF_BYTES), nosniff,
                                str_c(context));
    if (known && r.p == m.essence.p)
        r = keep(r, content_type);
    mime_free(&m);
    return r;
}
