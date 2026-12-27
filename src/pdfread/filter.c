#include "internal.h"
#include "image.h"

/**
 * Decode pairs of hexadecimal digits up to ">".
 * @param in (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void hex_decode(Str in, Buf* out) {
    int high = -1;
    for (size_t i = 0; i < in.n && in.p[i] != '>'; i++) {
        int h = ch_hex(in.p[i]);
        if (h < 0)
            continue;
        if (high < 0)
            high = h;
        else {
            buf_putc(out, (char)(high << 4 | h));
            high = -1;
        }
    }
    if (high >= 0)
        buf_putc(out, (char)(high << 4));
}

/**
 * Decode base 85 up to "~>".
 * @param in (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void ascii85_decode(Str in, Buf* out) {
    u32 v    = 0;
    int n    = 0;
    size_t i = str_starts(str_trim(in), S("<~")) ? (size_t)str_find_ch(in, '~') + 1 : 0;
    for (; i < in.n && in.p[i] != '~'; i++) {
        int c = (u8)in.p[i];
        if (c == 'z' && !n) {
            buf_put(out, "\0\0\0\0", 4);
            continue;
        }
        if (c < '!' || c > 'u')
            continue;
        v = v * 85 + (u32)(c - '!');
        if (++n == 5) {
            u8 o[4] = {(u8)(v >> 24), (u8)(v >> 16), (u8)(v >> 8), (u8)v};
            buf_put(out, o, 4);
            v = 0;
            n = 0;
        }
    }
    if (n < 2)
        return;
    for (int k = n; k < 5; k++)
        v = v * 85 + 84;
    u8 o[4] = {(u8)(v >> 24), (u8)(v >> 16), (u8)(v >> 8), (u8)v};
    buf_put(out, o, (size_t)n - 1);
}

/**
 * Decode runs of bytes.
 * @param in (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void run_length_decode(Str in, Buf* out) {
    for (size_t i = 0; i < in.n && out->n < MAX_STREAM;) {
        int c = (u8)in.p[i++];
        if (c == 128)
            return;
        if (c < 128) {
            size_t n = MIN((size_t)c + 1, in.n - i);
            buf_put(out, in.p + i, n);
            i += n;
        } else if (i < in.n) {
            char run[128];
            memset(run, in.p[i++], sizeof run);
            buf_put(out, run, (size_t)(257 - c));
        }
    }
}

/**
 * Decode LZW with codes of 9 to 12 bits, the highest bit first. early: EarlyChange.
 * @param in (Str)
 * @param early (bool)
 * @param out (Buf*)
 * @return (void)
 */
static void lzw_decode(Str in, bool early, Buf* out) {
    struct {
        u16 prev;
        u16 len;
        u8 last, first;
    }* t = xcalloc(4097, sizeof *t);

    for (int i = 0; i < 256; i++) {
        t[i].len  = 1;
        t[i].last = t[i].first = (u8)i;
    }
    int next = 258, width = 9, old = -1;
    u32 acc  = 0;
    int nacc = 0;
    for (size_t i = 0; out->n < MAX_STREAM;) {
        while (nacc < width && i < in.n) {
            acc = acc << 8 | (u8)in.p[i++];
            nacc += 8;
        }
        if (nacc < width)
            break;
        int code = (int)(acc >> (nacc - width) & ((1u << width) - 1));
        nacc -= width;
        if (code == 257)
            break;
        if (code == 256) {
            next  = 258;
            width = 9;
            old   = -1;
            continue;
        }
        if (code > next || (code == next && old < 0) || (code >= 256 && code < 258))
            break;
        if (old >= 0 && next < 4096) {
            t[next].prev  = (u16)old;
            t[next].len   = (u16)(t[old].len + 1);
            t[next].first = t[old].first;
            t[next].last  = code == next ? t[old].first : t[code].first;
            next++;
        } else if (code >= next)
            break;
        size_t len = t[code].len;
        buf_reserve(out, len);
        for (int c = code, k = (int)len; k-- > 0; c = t[c].prev)
            out->p[out->n + (size_t)k] = (char)t[c].last;
        out->n += len;
        old   = code;
        width = next + early >= 2048   ? 12
                : next + early >= 1024 ? 11
                : next + early >= 512  ? 10
                                       : 9;
    }
    free(t);
}

/**
 * Return the Paeth predictor of PNG.
 * @param a (int)
 * @param b (int)
 * @param c (int)
 * @return (int)
 */
static int paeth(int a, int b, int c) {
    int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
    return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

/**
 * Undo the PNG filter of one row. up: the row before, or NULL.
 * @param type (int)
 * @param row (u8*)
 * @param up (const u8*)
 * @param n (size_t)
 * @param bpp (size_t)
 * @return (void)
 */
static void png_row(int type, u8* row, const u8* up, size_t n, size_t bpp) {
    for (size_t i = 0; i < n; i++) {
        int a = i >= bpp ? row[i - bpp] : 0, b = up ? up[i] : 0,
            c = up && i >= bpp ? up[i - bpp] : 0;
        row[i] += (u8)(type == 1   ? a
                       : type == 2 ? b
                       : type == 3 ? (a + b) / 2
                       : type == 4 ? paeth(a, b, c)
                                   : 0);
    }
}

/**
 * Undo the TIFF predictor of one row.
 * @param row (u8*)
 * @param n (size_t)
 * @param colors (int)
 * @param bits (int)
 * @param columns (int)
 * @return (void)
 */
static void tiff_row(u8* row, size_t n, int colors, int bits, int columns) {
    if (bits == 8)
        for (size_t i = (size_t)colors; i < n; i++)
            row[i] += row[i - (size_t)colors];
    else if (bits == 16)
        for (size_t i = (size_t)colors * 2; i + 1 < n; i += 2) {
            int v = (row[i] << 8 | row[i + 1]) +
                    (row[i - (size_t)colors * 2] << 8 | row[i - (size_t)colors * 2 + 1]);
            row[i]     = (u8)(v >> 8);
            row[i + 1] = (u8)v;
        }
    else {
        u8 left[MAX_COMPONENTS] = {0};
        size_t bit              = 0;
        for (int i = 0; i < columns * colors && bit / 8 < n; i++, bit += (size_t)bits) {
            int shift = 8 - bits - (int)(bit & 7), mask = (1 << bits) - 1;
            u8* p = &row[bit >> 3];
            u8* l = &left[i % colors];
            *l    = (u8)((*l + (*p >> shift)) & mask);
            *p    = (u8)((*p & ~(mask << shift)) | *l << shift);
        }
    }
}

/**
 * Undo the predictor that DecodeParms names, in place.
 * @param d (PdfFile*)
 * @param parms (Obj)
 * @param b (Buf*)
 * @return (void)
 */
static void unpredict(PdfFile* d, Obj parms, Buf* b) {
    int how = obj_int(pdf_get(d, parms, "Predictor"), 1);
    if (how < 2)
        return;
    int colors = CLAMP(obj_int(pdf_get(d, parms, "Colors"), 1), 1, MAX_COMPONENTS),
        bits   = obj_int(pdf_get(d, parms, "BitsPerComponent"), 8),
        cols   = CLAMP(obj_int(pdf_get(d, parms, "Columns"), 1), 1, 1 << 24);
    if (bits != 1 && bits != 2 && bits != 4 && bits != 8 && bits != 16)
        return;
    size_t bpp = MAX(1, (size_t)colors * (size_t)bits / 8),
           row = ((size_t)cols * (size_t)colors * (size_t)bits + 7) / 8, o = 0;
    u8* p = (u8*)b->p;
    if (how == 2) {
        for (size_t at = 0; at < b->n; at += row)
            tiff_row(p + at, MIN(row, b->n - at), colors, bits, cols);
        return;
    }
    for (size_t at = 0; at + 1 < b->n; at += row + 1) {
        size_t n = MIN(row, b->n - at - 1);
        int type = p[at];
        memmove(p + o, p + at + 1, n);
        png_row(type, p + o, o ? p + o - row : NULL, n, bpp);
        o += n;
    }
    b->n = o;
}

/**
 * Inflate, keeping what could be read of a damaged stream.
 * @param in (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void flate_decode(Str in, Buf* out) {
    size_t used;
    if (!inflate_stream(in, INFLATE_ZLIB, out, MAX_STREAM, &used) && !out->n && in.n > 2)
        inflate_stream(str_sub(in, 2, in.n), INFLATE_RAW, out, MAX_STREAM, &used);
}

/**
 * Tell whether a filter name is one of two spellings.
 * @param f (Obj)
 * @param full (const char*)
 * @param brief (const char*)
 * @return (bool)
 */
static bool named(Obj f, const char* full, const char* brief) {
    return obj_is(f, full) || obj_is(f, brief);
}

/**
 * Run one filter. False: it is a picture codec, or unknown.
 * @param d (PdfFile*)
 * @param f (Obj)
 * @param parms (Obj)
 * @param in (Str)
 * @param out (Buf*)
 * @return (bool)
 */
static bool run_filter(PdfFile* d, Obj f, Obj parms, Str in, Buf* out) {
    if (named(f, "FlateDecode", "Fl")) {
        flate_decode(in, out);
        unpredict(d, parms, out);
    } else if (named(f, "LZWDecode", "LZW")) {
        lzw_decode(in, obj_int(pdf_get(d, parms, "EarlyChange"), 1) != 0, out);
        unpredict(d, parms, out);
    } else if (named(f, "ASCII85Decode", "A85"))
        ascii85_decode(in, out);
    else if (named(f, "ASCIIHexDecode", "AHx"))
        hex_decode(in, out);
    else if (named(f, "RunLengthDecode", "RL"))
        run_length_decode(in, out);
    else if (obj_is(f, "Crypt"))
        buf_puts(out, in);
    else
        return false;
    return true;
}

/**
 * Look up a key by its name or its abbreviation in inline pictures.
 * @param d (PdfFile*)
 * @param o (Obj)
 * @param full (const char*)
 * @param brief (const char*)
 * @return (Obj)
 */
static Obj either(PdfFile* d, Obj o, const char* full, const char* brief) {
    Obj v = pdf_get(d, o, full);
    return v.kind == PO_NULL ? pdf_get(d, o, brief) : v;
}

/**
 * Decode a stream up to a picture codec, which is named in *left.
 * @param d (PdfFile*)
 * @param stream (Obj)
 * @param out (Buf*)
 * @param left (Codec*)
 * @return (bool)
 */
bool pdf_decode_until_image(PdfFile* d, Obj stream, Buf* out, Codec* left) {
    *left = (Codec){0};
    if (stream.kind != PO_STREAM)
        return false;
    Obj filters = either(d, stream, "Filter", "F"), parms = either(d, stream, "DecodeParms", "DP");
    u32 n   = filters.kind == PO_ARRAY ? MIN(filters.n, 16) : filters.kind == PO_NAME;
    Buf cur = {0};
    if (crypt_ready(d))
        crypt_stream(d, stream.st, stream.st->raw, &cur);
    Str in = crypt_ready(d) ? buf_str(&cur) : stream.st->raw;
    for (u32 i = 0; i < n; i++) {
        Obj f    = filters.kind == PO_ARRAY ? pdf_at(d, filters, i) : filters,
            p    = parms.kind == PO_ARRAY ? pdf_at(d, parms, i) : parms;
        Buf next = {0};
        if (!run_filter(d, f, p, in, &next)) {
            *left = (Codec){obj_str(f), p};
            break;
        }
        buf_free(&cur);
        cur = next;
        in  = buf_str(&cur);
    }
    buf_puts(out, in);
    buf_free(&cur);
    return true;
}

/**
 * Decode a stream; false when it ends in a picture codec.
 * @param d (PdfFile*)
 * @param stream (Obj)
 * @param out (Buf*)
 * @return (bool)
 */
bool pdf_decode(PdfFile* d, Obj stream, Buf* out) {
    Codec left;
    return pdf_decode_until_image(d, stream, out, &left) && !left.name.n;
}
