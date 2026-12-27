#include "dom.h"
#include "encoding_int.h"
#include <stdatomic.h>

enum { REV_GB18030, REV_BIG5, REV_BIG5_PLANE2, REV_JIS0208, REV_SHIFT_JIS, REV_EUC_KR, REV_COUNT };

static _Atomic(u16*) reverse[REV_COUNT];

/**
 * Build the table from code point to pointer + 1 for an index; malloc'd.
 * @param which (int)
 * @return (u16*)
 */
static u16* build_reverse(int which) {
    u16* t        = xcalloc(65536, sizeof *t);
    const u16* ix = which == REV_GB18030                            ? enc_gb18030
                    : which == REV_EUC_KR                           ? enc_euc_kr
                    : which == REV_BIG5 || which == REV_BIG5_PLANE2 ? enc_big5
                                                                    : enc_jis0208;
    int n         = which == REV_GB18030                            ? GB18030_N
                    : which == REV_EUC_KR                           ? EUC_KR_N
                    : which == REV_BIG5 || which == REV_BIG5_PLANE2 ? BIG5_N
                                                                    : JIS0208_N;
    for (int p = 0; p < n; p++) {
        u16 cp = ix[p];
        if (!cp)
            continue;
        bool last_wins = false;
        if (which == REV_SHIFT_JIS && p >= 8272 && p <= 8835)
            continue;
        if (which == REV_BIG5 || which == REV_BIG5_PLANE2) {
            if (p < (0xA1 - 0x81) * 157)
                continue;
            if ((enc_big5_plane2[p >> 5] >> (p & 31) & 1) != (which == REV_BIG5_PLANE2))
                continue;
            last_wins = which == REV_BIG5 && (cp == 0x2550 || cp == 0x255E || cp == 0x2561 ||
                                              cp == 0x256A || cp == 0x5341 || cp == 0x5345);
        }
        if (!t[cp] || last_wins)
            t[cp] = (u16)(p + 1);
    }
    return t;
}

/**
 * Pointer for cp, or -1.
 * @param which (int)
 * @param cp (u32)
 * @return (int)
 */
static int index_pointer(int which, u32 cp) {
    if (which == REV_BIG5 && cp >> 16 == 2) {
        which = REV_BIG5_PLANE2;
        cp &= 0xFFFF;
    }
    if (cp > 0xFFFF)
        return -1;
    u16* t = atomic_load_explicit(&reverse[which], memory_order_acquire);
    if (!t) {
        u16* mine = build_reverse(which);
        if (atomic_compare_exchange_strong(&reverse[which], &t, mine))
            t = mine;
        else
            free(mine);
    }
    return (int)t[cp] - 1;
}

static const u16 gb_side[][2] = {
    {0xE78D, 0xA6D9}, {0xE78E, 0xA6DA}, {0xE78F, 0xA6DB}, {0xE790, 0xA6DC}, {0xE791, 0xA6DD},
    {0xE792, 0xA6DE}, {0xE793, 0xA6DF}, {0xE794, 0xA6EC}, {0xE795, 0xA6ED}, {0xE796, 0xA6F3},
    {0xE81E, 0xFE59}, {0xE826, 0xFE61}, {0xE82B, 0xFE66}, {0xE82C, 0xFE67}, {0xE832, 0xFE6D},
    {0xE843, 0xFE7E}, {0xE854, 0xFE90}, {0xE864, 0xFEA0}};

enum { JP_ASCII, JP_ROMAN, JP_0208 };

typedef struct Encoder {
    const EncInfo* info;
    int jp;
} Encoder;

/**
 * Encode a code point as ISO-2022-JP, with the escape sequence when the state changes.
 * @param e (Encoder*)
 * @param cp (u32)
 * @param out (u8*)
 * @param shift (int*)
 * @param bad (u32*)
 * @return (int)
 */
static int encode_iso_2022_jp(Encoder* e, u32 cp, u8* out, int* shift, u32* bad) {
    static const char esc[3][4] = {"\x1b(B", "\x1b(J", "\x1b$B"};
    int want, ptr = -1;
    if (e->jp != JP_0208 && (cp == 0xE || cp == 0xF || cp == 0x1B)) {
        *bad = 0xFFFD;
        return 0;
    }
    if (cp < 0x80)
        want = e->jp == JP_ROMAN && cp != 0x5C && cp != 0x7E ? JP_ROMAN : JP_ASCII;
    else if (cp == 0xA5 || cp == 0x203E)
        want = JP_ROMAN;
    else {
        if (cp == 0x2212)
            cp = 0xFF0D;
        if (cp >= 0xFF61 && cp <= 0xFF9F)
            cp = enc_katakana[cp - 0xFF61];
        ptr  = index_pointer(REV_JIS0208, cp);
        want = ptr >= 0 ? JP_0208 : e->jp == JP_0208 ? JP_ASCII : e->jp;
        *bad = cp;
    }
    if (want != e->jp) {
        memcpy(out, esc[want], 3);
        *shift = 3;
        e->jp  = want;
        out += 3;
    }
    if (cp < 0x80) {
        if (cp == 0xE || cp == 0xF || cp == 0x1B) {
            *bad = 0xFFFD;
            return 0;
        }
        out[0] = (u8)cp;
        return *shift + 1;
    }
    if (cp == 0xA5 || cp == 0x203E) {
        out[0] = cp == 0xA5 ? 0x5C : 0x7E;
        return *shift + 1;
    }
    if (ptr < 0)
        return 0;
    out[0] = (u8)(ptr / 94 + 0x21);
    out[1] = (u8)(ptr % 94 + 0x21);
    return *shift + 2;
}

/**
 * Encode a non-ASCII code point as GBK or GB18030.
 * @param k (EncKind)
 * @param cp (u32)
 * @param out (u8*)
 * @return (int)
 */
static int encode_gb(EncKind k, u32 cp, u8* out) {
    int ptr;
    if (cp == 0xE5E5)
        return 0;
    if (k == ENC_GBK && cp == 0x20AC) {
        out[0] = 0x80;
        return 1;
    }
    if (cp >= 0xE78D && cp <= 0xE864)
        for (size_t i = 0; i < ARRAY_LEN(gb_side); i++)
            if (gb_side[i][0] == cp) {
                out[0] = (u8)(gb_side[i][1] >> 8);
                out[1] = (u8)gb_side[i][1];
                return 2;
            }
    ptr = index_pointer(REV_GB18030, cp);
    if (ptr >= 0) {
        int trail = ptr % 190;
        out[0]    = (u8)(ptr / 190 + 0x81);
        out[1]    = (u8)(trail + (trail < 0x3F ? 0x40 : 0x41));
        return 2;
    }
    if (k == ENC_GBK)
        return 0;
    if (cp == 0xE7C7)
        ptr = 7457;
    else {
        int lo = 0, hi = GB_RANGES_N;
        while (hi - lo > 1) {
            int mid = (lo + hi) / 2;
            if (enc_gb_ranges[mid][1] <= cp)
                lo = mid;
            else
                hi = mid;
        }
        ptr = (int)(enc_gb_ranges[lo][0] + cp - enc_gb_ranges[lo][1]);
    }
    out[0] = (u8)(ptr / 12600 + 0x81);
    ptr %= 12600;
    out[1] = (u8)(ptr / 1260 + 0x30);
    ptr %= 1260;
    out[2] = (u8)(ptr / 10 + 0x81);
    out[3] = (u8)(ptr % 10 + 0x30);
    return 4;
}

/**
 * Encode a non-ASCII code point as EUC-JP or Shift_JIS.
 * @param k (EncKind)
 * @param cp (u32)
 * @param out (u8*)
 * @param bad (u32*)
 * @return (int)
 */
static int encode_japanese(EncKind k, u32 cp, u8* out, u32* bad) {
    if (k == ENC_SHIFT_JIS && cp == 0x80) {
        out[0] = 0x80;
        return 1;
    }
    if (cp == 0xA5) {
        out[0] = 0x5C;
        return 1;
    }
    if (cp == 0x203E) {
        out[0] = 0x7E;
        return 1;
    }
    if (cp >= 0xFF61 && cp <= 0xFF9F) {
        if (k == ENC_SHIFT_JIS) {
            out[0] = (u8)(cp - 0xFF61 + 0xA1);
            return 1;
        }
        out[0] = 0x8E;
        out[1] = (u8)(cp - 0xFF61 + 0xA1);
        return 2;
    }
    if (cp == 0x2212)
        cp = 0xFF0D;
    int ptr = index_pointer(k == ENC_SHIFT_JIS ? REV_SHIFT_JIS : REV_JIS0208, cp);
    if (ptr < 0) {
        *bad = cp;
        return 0;
    }
    if (k == ENC_EUC_JP) {
        out[0] = (u8)(ptr / 94 + 0xA1);
        out[1] = (u8)(ptr % 94 + 0xA1);
        return 2;
    }
    int lead = ptr / 188, trail = ptr % 188;
    out[0] = (u8)(lead + (lead < 0x1F ? 0x81 : 0xC1));
    out[1] = (u8)(trail + (trail < 0x3F ? 0x40 : 0x41));
    return 2;
}

/**
 * Encodes one scalar value into out. Returns the byte count, or 0 on error with *bad set to the
 * code point to report; an ISO-2022-JP error may still have produced *shift bytes that belong
 * before the error.
 * @param e (Encoder*)
 * @param cp (u32)
 * @param out (u8[8])
 * @param shift (int*)
 * @param bad (u32*)
 * @return (int)
 */
static int encode_cp(Encoder* e, u32 cp, u8 out[8], int* shift, u32* bad) {
    *shift    = 0;
    *bad      = cp;
    EncKind k = e->info->kind;
    if (k == ENC_ISO_2022_JP)
        return encode_iso_2022_jp(e, cp, out, shift, bad);
    if (cp < 0x80) {
        out[0] = (u8)cp;
        return 1;
    }
    int ptr;
    switch (k) {
    case ENC_SINGLE:
        if (cp > 0xFFFF)
            return 0;
        for (int i = 0; i < 128; i++)
            if (enc_single_byte[e->info->single][i] == cp) {
                out[0] = (u8)(i + 0x80);
                return 1;
            }
        return 0;
    case ENC_USER_DEFINED:
        if (cp < 0xF780 || cp > 0xF7FF)
            return 0;
        out[0] = (u8)(cp - 0xF780 + 0x80);
        return 1;
    case ENC_GBK:
    case ENC_GB18030:
        return encode_gb(k, cp, out);
    case ENC_BIG5: {
        ptr = index_pointer(REV_BIG5, cp);
        if (ptr < 0)
            return 0;
        int trail = ptr % 157;
        out[0]    = (u8)(ptr / 157 + 0x81);
        out[1]    = (u8)(trail + (trail < 0x3F ? 0x40 : 0x62));
        return 2;
    }
    case ENC_EUC_KR:
        ptr = index_pointer(REV_EUC_KR, cp);
        if (ptr < 0)
            return 0;
        out[0] = (u8)(ptr / 190 + 0x81);
        out[1] = (u8)(ptr % 190 + 0x41);
        return 2;
    case ENC_EUC_JP:
    case ENC_SHIFT_JIS:
        return encode_japanese(k, cp, out, bad);
    default:
        return 0;
    }
}

/**
 * The output encoding for name: UTF-8 stands in for replacement, UTF-16 and unknown names. NULL
 * means UTF-8.
 * @param name (const char*)
 * @return (const EncInfo*)
 */
static const EncInfo* output_encoding(const char* name) {
    const EncInfo* i = enc_info_for_label(str_c(name));
    if (!i || i->kind == ENC_UTF8 || i->kind == ENC_REPLACEMENT || i->kind == ENC_UTF16BE ||
        i->kind == ENC_UTF16LE)
        return NULL;
    return i;
}

/**
 * Read the next code point, U+FFFD for a surrogate.
 * @param p (const char**)
 * @param end (const char*)
 * @return (u32)
 */
static u32 next_scalar(const char** p, const char* end) {
    u32 cp = utf8_next(p, end);
    return cp >= 0xD800 && cp <= 0xDFFF ? 0xFFFD : cp;
}

/**
 * Append text in an encoding; what it lacks becomes a decimal reference or "?".
 * @param name (const char*)
 * @param utf8 (Str)
 * @param html_escape (bool)
 * @param out (Buf*)
 * @return (void)
 */
void enc_encode(const char* name, Str utf8, bool html_escape, Buf* out) {
    const EncInfo* info = output_encoding(name);
    const char *p = utf8.p, *end = utf8.p + utf8.n;
    Encoder e = {info, JP_ASCII};
    buf_reserve(out, utf8.n);
    while (p < end) {
        u32 cp = next_scalar(&p, end);
        if (!info) {
            buf_put_cp(out, cp);
            continue;
        }
        u8 b[8];
        int shift;
        u32 bad;
        int n = encode_cp(&e, cp, b, &shift, &bad);
        if (n) {
            buf_put(out, b, (size_t)n);
            continue;
        }
        buf_put(out, b, (size_t)shift);
        if (html_escape)
            buf_printf(out, "&#%u;", bad);
        else
            buf_putc(out, '?');
    }
    if (e.jp != JP_ASCII)
        buf_puts(out, S("\x1b(B"));
}

/**
 * Append a byte, percent-encoded when it is not printable ASCII or is in the set.
 * @param out (Buf*)
 * @param b (u8)
 * @param in_set (bool (*)(u8))
 * @param space_as_plus (bool)
 * @return (void)
 */
static void percent(Buf* out, u8 b, bool (*in_set)(u8), bool space_as_plus) {
    static const char hex[] = "0123456789ABCDEF";
    if (space_as_plus && b == ' ')
        buf_putc(out, '+');
    else if (b >= 0x7F || b < 0x20 || in_set(b)) {
        char t[3] = {'%', hex[b >> 4], hex[b & 15]};
        buf_put(out, t, 3);
    } else
        buf_putc(out, (char)b);
}

/**
 * Append text encoded, then percent-encoded; what is missing becomes %26%23N%3B.
 * @param name (const char*)
 * @param utf8 (Str)
 * @param in_set (bool (*)(u8 byte))
 * @param space_as_plus (bool)
 * @param out (Buf*)
 * @return (void)
 */
void enc_percent_encode(const char* name, Str utf8, bool (*in_set)(u8 byte), bool space_as_plus,
                        Buf* out) {
    const EncInfo* info = output_encoding(name);
    const char *p = utf8.p, *end = utf8.p + utf8.n;
    Encoder e = {info, JP_ASCII};
    while (p < end) {
        u32 cp = next_scalar(&p, end);
        u8 b[8];
        int shift = 0, n;
        u32 bad   = 0;
        if (info)
            n = encode_cp(&e, cp, b, &shift, &bad);
        else
            n = utf8_put((char*)b, cp);
        for (int i = 0; i < (n ? n : shift); i++)
            percent(out, b[i], in_set, space_as_plus);
        if (!n)
            buf_printf(out, "%%26%%23%u%%3B", bad);
    }
    if (e.jp != JP_ASCII)
        for (int i = 0; i < 3; i++)
            percent(out, (u8) "\x1b(B"[i], in_set, space_as_plus);
}
