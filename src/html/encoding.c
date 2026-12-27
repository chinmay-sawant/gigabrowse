#include "dom.h"
#include "encoding_int.h"

/**
 * Return the encoding with this label, ignoring case and outer whitespace, or NULL.
 * @param label (Str)
 * @return (const EncInfo*)
 */
const EncInfo* enc_info_for_label(Str label) {
    char low[32];
    label = str_trim(label);
    if (label.n == 0 || label.n >= sizeof low)
        return NULL;
    for (size_t i = 0; i < label.n; i++)
        low[i] = (char)ch_lower(label.p[i]);
    Str key = str_n(low, label.n);
    int lo = 0, hi = enc_label_count;
    while (lo < hi) {
        int mid = (lo + hi) / 2, c = str_cmp(key, str_c(enc_labels[mid].label));
        if (!c)
            return &enc_infos[enc_labels[mid].info];
        if (c < 0)
            hi = mid;
        else
            lo = mid + 1;
    }
    return NULL;
}

/**
 * Return the standard name of the encoding with this label (static), or NULL.
 * @param label (Str)
 * @return (const char*)
 */
const char* enc_for_label(Str label) {
    const EncInfo* e = enc_info_for_label(label);
    return e ? e->name : NULL;
}

enum { JP_ASCII, JP_ROMAN, JP_KATAKANA, JP_LEAD, JP_TRAIL, JP_ESC_START, JP_ESC };

enum { R_CONTINUE = -1, R_ERROR = -2, R_FINISHED = -3 };

enum { B_EOF = -1 };

struct EncDecoder {
    const EncInfo* info;
    bool fatal, ignore_bom;
    bool started;
    u8 lead, second, third;
    bool flag;
    u8 st, out_st;
    u8 needed, seen, lower, upper;
    u32 cp;
    u8 back[4];
    int nback;
};

/**
 * Return the decoder to its initial state, keeping its options.
 * @param d (EncDecoder*)
 * @return (void)
 */
static void decoder_reset(EncDecoder* d) {
    *d = (EncDecoder){.info       = d->info,
                      .fatal      = d->fatal,
                      .ignore_bom = d->ignore_bom,
                      .lower      = 0x80,
                      .upper      = 0xBF};
}

/**
 * Create a decoder; NULL for an unknown name. Free it with enc_decoder_free.
 * @param name (const char*)
 * @param fatal (bool)
 * @param ignore_bom (bool)
 * @return (EncDecoder*)
 */
EncDecoder* enc_decoder_new(const char* name, bool fatal, bool ignore_bom) {
    const EncInfo* info = enc_info_for_label(str_c(name));
    if (!info)
        return NULL;
    EncDecoder* d = xmalloc(sizeof *d);
    d->info       = info;
    d->fatal      = fatal;
    d->ignore_bom = ignore_bom;
    decoder_reset(d);
    return d;
}

/**
 * Free a decoder; NULL is allowed.
 * @param d (EncDecoder*)
 * @return (void)
 */
void enc_decoder_free(EncDecoder* d) { free(d); }

/**
 * Tell whether b is in lo..hi.
 * @param b (int)
 * @param lo (int)
 * @param hi (int)
 * @return (bool)
 */
static inline bool in(int b, int lo, int hi) { return b >= lo && b <= hi; }

/**
 * Put a byte back in front of the input.
 * @param d (EncDecoder*)
 * @param b (int)
 * @return (void)
 */
static inline void restore(EncDecoder* d, int b) { d->back[d->nback++] = (u8)b; }

/**
 * Decode a byte of UTF-8; returns a code point or an R_* result.
 * @param d (EncDecoder*)
 * @param b (int)
 * @return (int)
 */
static int step_utf8(EncDecoder* d, int b) {
    if (b == B_EOF) {
        if (!d->needed)
            return R_FINISHED;
        d->needed = 0;
        return R_ERROR;
    }
    if (!d->needed) {
        if (b < 0x80)
            return b;
        if (in(b, 0xC2, 0xDF)) {
            d->needed = 1;
            d->cp     = b & 0x1F;
        } else if (in(b, 0xE0, 0xEF)) {
            if (b == 0xE0)
                d->lower = 0xA0;
            if (b == 0xED)
                d->upper = 0x9F;
            d->needed = 2;
            d->cp     = b & 0xF;
        } else if (in(b, 0xF0, 0xF4)) {
            if (b == 0xF0)
                d->lower = 0x90;
            if (b == 0xF4)
                d->upper = 0x8F;
            d->needed = 3;
            d->cp     = b & 7;
        } else
            return R_ERROR;
        return R_CONTINUE;
    }
    bool ok  = in(b, d->lower, d->upper);
    d->lower = 0x80;
    d->upper = 0xBF;
    if (!ok) {
        d->needed = d->seen = 0;
        restore(d, b);
        return R_ERROR;
    }
    d->cp = d->cp << 6 | (b & 0x3F);
    if (++d->seen < d->needed)
        return R_CONTINUE;
    d->needed = d->seen = 0;
    return (int)d->cp;
}

/**
 * Return the code point of a four-byte gb18030 pointer, or 0.
 * @param ptr (u32)
 * @return (int)
 */
static int gb_ranges_cp(u32 ptr) {
    if ((ptr > 39419 && ptr < 189000) || ptr > 1237575)
        return 0;
    if (ptr == 7457)
        return 0xE7C7;
    int lo = 0, hi = GB_RANGES_N;
    while (hi - lo > 1) {
        int mid = (lo + hi) / 2;
        if (enc_gb_ranges[mid][0] <= ptr)
            lo = mid;
        else
            hi = mid;
    }
    return (int)(enc_gb_ranges[lo][1] + ptr - enc_gb_ranges[lo][0]);
}

/**
 * Decode a byte of gb18030 or GBK; returns a code point or an R_* result.
 * @param d (EncDecoder*)
 * @param b (int)
 * @return (int)
 */
static int step_gb18030(EncDecoder* d, int b) {
    if (b == B_EOF) {
        if (!d->lead)
            return R_FINISHED;
        d->lead = d->second = d->third = 0;
        return R_ERROR;
    }
    if (d->third) {
        int l = d->lead, s = d->second, t = d->third;
        d->lead = d->second = d->third = 0;
        if (!in(b, 0x30, 0x39)) {
            restore(d, b);
            restore(d, t);
            restore(d, s);
            return R_ERROR;
        }
        int cp = gb_ranges_cp(
            (u32)((l - 0x81) * 12600 + (s - 0x30) * 1260 + (t - 0x81) * 10 + b - 0x30));
        return cp ? cp : R_ERROR;
    }
    if (d->second) {
        if (in(b, 0x81, 0xFE)) {
            d->third = (u8)b;
            return R_CONTINUE;
        }
        restore(d, b);
        restore(d, d->second);
        d->lead = d->second = 0;
        return R_ERROR;
    }
    if (d->lead) {
        if (in(b, 0x30, 0x39)) {
            d->second = (u8)b;
            return R_CONTINUE;
        }
        int l   = d->lead;
        d->lead = 0;
        if (in(b, 0x40, 0x7E) || in(b, 0x80, 0xFE)) {
            int cp = enc_gb18030[(l - 0x81) * 190 + b - (b < 0x7F ? 0x40 : 0x41)];
            if (cp)
                return cp;
        }
        if (b < 0x80)
            restore(d, b);
        return R_ERROR;
    }
    if (b < 0x80)
        return b;
    if (b == 0x80)
        return 0x20AC;
    if (b == 0xFF)
        return R_ERROR;
    d->lead = (u8)b;
    return R_CONTINUE;
}

/**
 * Shared tail of the plain double-byte decoders.
 * @param d (EncDecoder*)
 * @param b (int)
 * @return (int)
 */
static int dbcs_fail(EncDecoder* d, int b) {
    if (b < 0x80)
        restore(d, b);
    return R_ERROR;
}

/**
 * Finish a double-byte decoder; an error when a lead byte is pending.
 * @param d (EncDecoder*)
 * @return (int)
 */
static int dbcs_eof(EncDecoder* d) {
    if (!d->lead)
        return R_FINISHED;
    d->lead = 0;
    return R_ERROR;
}

/**
 * Decode a byte of Big5; the first of two code points goes to out.
 * @param d (EncDecoder*)
 * @param b (int)
 * @param out (Buf*)
 * @return (int)
 */
static int step_big5(EncDecoder* d, int b, Buf* out) {
    if (b == B_EOF)
        return dbcs_eof(d);
    if (d->lead) {
        int l   = d->lead;
        d->lead = 0;
        if (in(b, 0x40, 0x7E) || in(b, 0xA1, 0xFE)) {
            int ptr = (l - 0x81) * 157 + b - (b < 0x7F ? 0x40 : 0x62);
            if (ptr == 1133 || ptr == 1135 || ptr == 1164 || ptr == 1166) {
                buf_put_cp(out, ptr < 1150 ? 0xCA : 0xEA);
                return ptr == 1133 || ptr == 1164 ? 0x304 : 0x30C;
            }
            int cp = enc_big5[ptr];
            if (cp)
                return (enc_big5_plane2[ptr >> 5] >> (ptr & 31) & 1) ? cp | 0x20000 : cp;
        }
        return dbcs_fail(d, b);
    }
    if (b < 0x80)
        return b;
    if (!in(b, 0x81, 0xFE))
        return R_ERROR;
    d->lead = (u8)b;
    return R_CONTINUE;
}

/**
 * Decode a byte of EUC-JP; returns a code point or an R_* result.
 * @param d (EncDecoder*)
 * @param b (int)
 * @return (int)
 */
static int step_euc_jp(EncDecoder* d, int b) {
    if (b == B_EOF) {
        d->flag = false;
        return dbcs_eof(d);
    }
    if (d->lead == 0x8E && in(b, 0xA1, 0xDF)) {
        d->lead = 0;
        return 0xFF61 - 0xA1 + b;
    }
    if (d->lead == 0x8F && in(b, 0xA1, 0xFE)) {
        d->flag = true;
        d->lead = (u8)b;
        return R_CONTINUE;
    }
    if (d->lead) {
        int l = d->lead, cp = 0;
        d->lead = 0;
        if (in(l, 0xA1, 0xFE) && in(b, 0xA1, 0xFE)) {
            int ptr = (l - 0xA1) * 94 + b - 0xA1;
            cp      = d->flag ? enc_jis0212[ptr] : enc_jis0208[ptr];
        }
        d->flag = false;
        return cp ? cp : dbcs_fail(d, b);
    }
    if (b < 0x80)
        return b;
    if (b != 0x8E && b != 0x8F && !in(b, 0xA1, 0xFE))
        return R_ERROR;
    d->lead = (u8)b;
    return R_CONTINUE;
}

/**
 * Decode a byte of Shift_JIS; returns a code point or an R_* result.
 * @param d (EncDecoder*)
 * @param b (int)
 * @return (int)
 */
static int step_shift_jis(EncDecoder* d, int b) {
    if (b == B_EOF)
        return dbcs_eof(d);
    if (d->lead) {
        int l   = d->lead;
        d->lead = 0;
        if (in(b, 0x40, 0x7E) || in(b, 0x80, 0xFC)) {
            int ptr = (l - (l < 0xA0 ? 0x81 : 0xC1)) * 188 + b - (b < 0x7F ? 0x40 : 0x41);
            if (in(ptr, 8836, 10715))
                return 0xE000 - 8836 + ptr;
            if (enc_jis0208[ptr])
                return enc_jis0208[ptr];
        }
        return dbcs_fail(d, b);
    }
    if (b <= 0x80)
        return b;
    if (in(b, 0xA1, 0xDF))
        return 0xFF61 - 0xA1 + b;
    if (!in(b, 0x81, 0x9F) && !in(b, 0xE0, 0xFC))
        return R_ERROR;
    d->lead = (u8)b;
    return R_CONTINUE;
}

/**
 * Decode a byte of EUC-KR; returns a code point or an R_* result.
 * @param d (EncDecoder*)
 * @param b (int)
 * @return (int)
 */
static int step_euc_kr(EncDecoder* d, int b) {
    if (b == B_EOF)
        return dbcs_eof(d);
    if (d->lead) {
        int l   = d->lead;
        d->lead = 0;
        if (in(b, 0x41, 0xFE)) {
            int cp = enc_euc_kr[(l - 0x81) * 190 + b - 0x41];
            if (cp)
                return cp;
        }
        return dbcs_fail(d, b);
    }
    if (b < 0x80)
        return b;
    if (!in(b, 0x81, 0xFE))
        return R_ERROR;
    d->lead = (u8)b;
    return R_CONTINUE;
}

/**
 * Decode a byte of ISO-2022-JP; returns a code point or an R_* result.
 * @param d (EncDecoder*)
 * @param b (int)
 * @return (int)
 */
static int step_iso_2022_jp(EncDecoder* d, int b) {
    switch (d->st) {
    case JP_ASCII:
    case JP_ROMAN:
    case JP_KATAKANA:
    case JP_LEAD:
        if (b == B_EOF)
            return R_FINISHED;
        if (b == 0x1B) {
            d->st = JP_ESC_START;
            return R_CONTINUE;
        }
        d->flag = false;
        if (d->st == JP_KATAKANA)
            return in(b, 0x21, 0x5F) ? 0xFF61 - 0x21 + b : R_ERROR;
        if (d->st == JP_LEAD) {
            if (!in(b, 0x21, 0x7E))
                return R_ERROR;
            d->lead = (u8)b;
            d->st   = JP_TRAIL;
            return R_CONTINUE;
        }
        if (b >= 0x80 || b == 0x0E || b == 0x0F)
            return R_ERROR;
        if (d->st == JP_ROMAN && b == 0x5C)
            return 0xA5;
        if (d->st == JP_ROMAN && b == 0x7E)
            return 0x203E;
        return b;
    case JP_TRAIL:
        if (b == 0x1B) {
            d->st = JP_ESC_START;
            return R_ERROR;
        }
        d->st = JP_LEAD;
        if (in(b, 0x21, 0x7E)) {
            int cp = enc_jis0208[(d->lead - 0x21) * 94 + b - 0x21];
            if (cp)
                return cp;
        }
        return R_ERROR;
    case JP_ESC_START:
        if (b == 0x24 || b == 0x28) {
            d->lead = (u8)b;
            d->st   = JP_ESC;
            return R_CONTINUE;
        }
        if (b != B_EOF)
            restore(d, b);
        d->flag = false;
        d->st   = d->out_st;
        return R_ERROR;
    default: {
        int l = d->lead, st = -1;
        d->lead = 0;
        if (l == 0x28 && b == 0x42)
            st = JP_ASCII;
        else if (l == 0x28 && b == 0x4A)
            st = JP_ROMAN;
        else if (l == 0x28 && b == 0x49)
            st = JP_KATAKANA;
        else if (l == 0x24 && (b == 0x40 || b == 0x42))
            st = JP_LEAD;
        if (st >= 0) {
            bool had = d->flag;
            d->st = d->out_st = (u8)st;
            d->flag           = true;
            return had ? R_ERROR : R_CONTINUE;
        }
        if (b != B_EOF)
            restore(d, b);
        restore(d, l);
        d->flag = false;
        d->st   = d->out_st;
        return R_ERROR;
    }
    }
}

/**
 * Decode a byte of UTF-16; returns a code point or an R_* result.
 * @param d (EncDecoder*)
 * @param b (int)
 * @param be (bool)
 * @return (int)
 */
static int step_utf16(EncDecoder* d, int b, bool be) {
    if (b == B_EOF) {
        if (!d->flag && !d->cp)
            return R_FINISHED;
        d->flag = false;
        d->cp   = 0;
        return R_ERROR;
    }
    if (!d->flag) {
        d->lead = (u8)b;
        d->flag = true;
        return R_CONTINUE;
    }
    int unit = be ? d->lead << 8 | b : b << 8 | d->lead;
    d->flag  = false;
    if (d->cp) {
        u32 hi = d->cp;
        d->cp  = 0;
        if (in(unit, 0xDC00, 0xDFFF))
            return (int)(0x10000 + ((hi - 0xD800) << 10) + (u32)(unit - 0xDC00));
        restore(d, b);
        restore(d, d->lead);
        return R_ERROR;
    }
    if (in(unit, 0xD800, 0xDBFF)) {
        d->cp = (u32)unit;
        return R_CONTINUE;
    }
    return in(unit, 0xDC00, 0xDFFF) ? R_ERROR : unit;
}

/**
 * Run the handler of the decoder's encoding on a byte or B_EOF.
 * @param d (EncDecoder*)
 * @param b (int)
 * @param out (Buf*)
 * @return (int)
 */
static int step(EncDecoder* d, int b, Buf* out) {
    switch (d->info->kind) {
    case ENC_UTF8:
        return step_utf8(d, b);
    case ENC_SINGLE:
        if (b == B_EOF)
            return R_FINISHED;
        if (b < 0x80)
            return b;
        b = enc_single_byte[d->info->single][b - 0x80];
        return b ? b : R_ERROR;
    case ENC_GBK:
    case ENC_GB18030:
        return step_gb18030(d, b);
    case ENC_BIG5:
        return step_big5(d, b, out);
    case ENC_EUC_JP:
        return step_euc_jp(d, b);
    case ENC_ISO_2022_JP:
        return step_iso_2022_jp(d, b);
    case ENC_SHIFT_JIS:
        return step_shift_jis(d, b);
    case ENC_EUC_KR:
        return step_euc_kr(d, b);
    case ENC_REPLACEMENT:
        if (b == B_EOF || d->flag)
            return b == B_EOF ? R_FINISHED : R_CONTINUE;
        d->flag = true;
        return R_ERROR;
    case ENC_UTF16BE:
        return step_utf16(d, b, true);
    case ENC_UTF16LE:
        return step_utf16(d, b, false);
    case ENC_USER_DEFINED:
        if (b == B_EOF)
            return R_FINISHED;
        return b < 0x80 ? b : 0xF780 + b - 0x80;
    }
    return R_FINISHED;
}

/**
 * Length of the prefix that is ASCII.
 * @param p (const u8*)
 * @param n (size_t)
 * @return (size_t)
 */
static size_t ascii_run(const u8* p, size_t n) {
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        u64 w;
        memcpy(&w, p + i, 8);
        if (w & 0x8080808080808080ull)
            break;
    }
    while (i < n && p[i] < 0x80)
        i++;
    return i;
}

/**
 * Length of the prefix that is complete, valid UTF-8.
 * @param p (const u8*)
 * @param n (size_t)
 * @return (size_t)
 */
static size_t utf8_run(const u8* p, size_t n) {
    size_t i = 0;
    for (;;) {
        i += ascii_run(p + i, n - i);
        if (i == n)
            return i;
        u8 c       = p[i];
        size_t len = in(c, 0xC2, 0xDF) ? 2 : in(c, 0xE0, 0xEF) ? 3 : in(c, 0xF0, 0xF4) ? 4 : 0;
        if (!len || n - i < len)
            return i;
        u8 lo = c == 0xE0   ? 0xA0
                : c == 0xF0 ? 0x90
                            : 0x80,
           hi = c == 0xED   ? 0x9F
                : c == 0xF4 ? 0x8F
                            : 0xBF;
        if (!in(p[i + 1], lo, hi))
            return i;
        for (size_t k = 2; k < len; k++)
            if ((p[i + k] & 0xC0) != 0x80)
                return i;
        i += len;
    }
}

/**
 * Append the decoded input as UTF-8; false at an error in fatal mode. flush ends the stream.
 * @param d (EncDecoder*)
 * @param input (Str)
 * @param flush (bool)
 * @param out (Buf*)
 * @return (bool)
 */
bool enc_decode(EncDecoder* d, Str input, bool flush, Buf* out) {
    const u8* p = (const u8*)input.p;
    size_t n = input.n, i = 0;
    EncKind k        = d->info->kind;
    bool strip       = !d->ignore_bom && (k == ENC_UTF8 || k == ENC_UTF16LE || k == ENC_UTF16BE);
    bool ascii_super = k != ENC_UTF8 && k != ENC_UTF16LE && k != ENC_UTF16BE &&
                       k != ENC_ISO_2022_JP && k != ENC_REPLACEMENT;
    buf_reserve(out, n);
    for (;;) {
        int b;
        if (d->nback)
            b = d->back[--d->nback];
        else if (i < n) {
            size_t run = 0;
            if (ascii_super)
                run = d->lead ? 0 : ascii_run(p + i, n - i);
            else if (k == ENC_UTF8 && !d->needed && d->started)
                run = utf8_run(p + i, n - i);
            if (run) {
                buf_put(out, p + i, run);
                i += run;
                continue;
            }
            b = p[i++];
        } else if (flush)
            b = B_EOF;
        else
            return true;
        int r = step(d, b, out);
        if (r == R_CONTINUE)
            continue;
        if (r == R_FINISHED) {
            decoder_reset(d);
            return true;
        }
        if (r == R_ERROR) {
            if (d->fatal) {
                decoder_reset(d);
                return false;
            }
            r = CP_BAD;
        }
        if (r == 0xFEFF && !d->started && strip) {
            d->started = true;
            continue;
        }
        d->started = true;
        if (r < 0x80)
            buf_putc(out, (char)r);
        else
            buf_put_cp(out, (u32)r);
    }
}
