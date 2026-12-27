#include "unicode.h"
#include "tables.h"
#include "u16buf.h"

/**
 * Return the case record of c; values above U+10FFFF get that of the last code point.
 * @param c (u32)
 * @return (const UcCaseRec*)
 */
static const UcCaseRec* rec(u32 c) { return &uc_case_rec[uc_case_get(c > UC_MAX ? UC_MAX : c)]; }

/**
 * Return the simple case folding of cp, or cp itself.
 * @param cp (u32)
 * @return (u32)
 */
u32 uc_simple_fold(u32 cp) { return cp + (u32)rec(cp)->fold; }

/**
 * Return the one-character uppercase of cp, or cp itself.
 * @param cp (u32)
 * @return (u32)
 */
u32 uc_simple_upper(u32 cp) { return cp + (u32)rec(cp)->upper; }

/**
 * Return the one-character lowercase of cp, or cp itself.
 * @param cp (u32)
 * @return (u32)
 */
u32 uc_simple_lower(u32 cp) { return cp + (u32)rec(cp)->lower; }

typedef enum { LANG_NONE, LANG_TURKIC, LANG_LT, LANG_EL, LANG_NL } Lang;

/**
 * Map a BCP 47 tag to the language whose casing rules differ; LANG_NONE for all others.
 * @param s (Str)
 * @return (Lang)
 */
static Lang parse_lang(Str s) {
    if (s.n < 2 || (s.n > 2 && s.p[2] != '-' && s.p[2] != '_'))
        return LANG_NONE;

    static const struct {
        char tag[3];
        u8 lang;
    } T[] = {{"tr", LANG_TURKIC},
             {"az", LANG_TURKIC},
             {"lt", LANG_LT},
             {"el", LANG_EL},
             {"nl", LANG_NL}};

    for (size_t i = 0; i < ARRAY_LEN(T); i++)
        if (str_ieq(str_n(s.p, 2), str_n(T[i].tag, 2)))
            return T[i].lang;
    return LANG_NONE;
}

/**
 * Tell whether c has a UCF_* property flag.
 * @param c (u32)
 * @param flag (u32)
 * @return (bool)
 */
static bool has(u32 c, u32 flag) { return uc_char(c)->flags & flag; }

/**
 * Is the nearest non-ignorable character before `at` / from `at` on cased?
 * @param p (const u16*)
 * @param at (size_t)
 * @return (bool)
 */
static bool cased_before(const u16* p, size_t at) {
    while (at) {
        u32 c = u16_prev(p, &at);
        if (!has(c, UCF_CASE_IGNORABLE))
            return has(c, UCF_CASED);
    }
    return false;
}

/**
 * Tell whether the next character that is not case-ignorable, from at on, is cased.
 * @param p (const u16*)
 * @param n (size_t)
 * @param at (size_t)
 * @return (bool)
 */
static bool cased_after(const u16* p, size_t n, size_t at) {
    while (at < n) {
        u32 c = u16_next(p, n, &at);
        if (!has(c, UCF_CASE_IGNORABLE))
            return has(c, UCF_CASED);
    }
    return false;
}

/**
 * The base character reached from `at` going back over marks of classes other than 0 and 230, or 0.
 * @param p (const u16*)
 * @param at (size_t)
 * @return (u32)
 */
static u32 base_before(const u16* p, size_t at) {
    while (at) {
        u32 c  = u16_prev(p, &at);
        u8 ccc = uc_norm(c)->ccc;
        if (!ccc)
            return c;
        if (ccc == 230)
            return 0;
    }
    return 0;
}

/**
 * Going forward: the first class-230 mark before any starter, or 0.
 * @param p (const u16*)
 * @param n (size_t)
 * @param at (size_t)
 * @return (u32)
 */
static u32 above_after(const u16* p, size_t n, size_t at) {
    while (at < n) {
        u32 c  = u16_next(p, n, &at);
        u8 ccc = uc_norm(c)->ccc;
        if (!ccc)
            return 0;
        if (ccc == 230)
            return c;
    }
    return 0;
}

/**
 * Append the full mapping of c without any context or language rule.
 * @param out (U16Buf*)
 * @param c (u32)
 * @param mode (UcCase)
 * @return (void)
 */
static void put_mapped(U16Buf* out, u32 c, UcCase mode) {
    const UcCaseRec* r = rec(c);
    if (r->special) {
        const UcSpecialCase* s = &uc_special_case[r->special];
        UcSeq q = mode == UC_UPPER ? s->upper : mode == UC_LOWER ? s->lower : s->title;
        u16_append(out, uc_special_units + q.off, q.len);
        return;
    }
    u16_push(out, c + (u32)(mode == UC_UPPER ? r->upper : mode == UC_LOWER ? r->lower : r->title));
}

/**
 * Append the lowercase of c at p[at], with final sigma, Turkic and Lithuanian rules.
 * @param out (U16Buf*)
 * @param p (const u16*)
 * @param n (size_t)
 * @param at (size_t)
 * @param next (size_t)
 * @param c (u32)
 * @param lang (Lang)
 * @return (void)
 */
static void put_lower(U16Buf* out, const u16* p, size_t n, size_t at, size_t next, u32 c,
                      Lang lang) {
    if (c == 0x3A3) {
        bool final = cased_before(p, at) && !cased_after(p, n, next);
        u16_push(out, final ? 0x3C2 : 0x3C3);
        return;
    }
    if (lang == LANG_TURKIC) {
        if (c == 0x130) {
            u16_push(out, 'i');
            return;
        }
        if (c == 0x307 && base_before(p, at) == 'I')
            return;
        if (c == 'I') {
            u16_push(out, above_after(p, n, next) == 0x307 ? 'i' : 0x131);
            return;
        }
    }
    if (lang == LANG_LT) {
        if ((c == 'I' || c == 'J' || c == 0x12E) && above_after(p, n, next)) {
            u16_push(out, uc_simple_lower(c));
            u16_push(out, 0x307);
            return;
        }
        u32 mark = c == 0xCC ? 0x300 : c == 0xCD ? 0x301 : c == 0x128 ? 0x303 : 0;
        if (mark) {
            u16_push(out, 'i');
            u16_push(out, 0x307);
            u16_push(out, mark);
            return;
        }
    }
    put_mapped(out, c, UC_LOWER);
}

/**
 * Append the upper or title case of c at p[at], with Turkic and Lithuanian rules.
 * @param out (U16Buf*)
 * @param p (const u16*)
 * @param at (size_t)
 * @param c (u32)
 * @param mode (UcCase)
 * @param lang (Lang)
 * @return (void)
 */
static void put_upper(U16Buf* out, const u16* p, size_t at, u32 c, UcCase mode, Lang lang) {
    if (lang == LANG_TURKIC && c == 'i') {
        u16_push(out, 0x130);
        return;
    }
    if (lang == LANG_LT && c == 0x307 && has(base_before(p, at), UCF_SOFT_DOTTED))
        return;
    put_mapped(out, c, mode);
}

enum { NOT = 0, COMBINING = 1, PRECOMPOSED = 2 };

typedef struct Greek {
    u8 accent, dialytika;
    int iotas;
} Greek;

/**
 * Record a Greek diacritic in g; false when c is none.
 * @param g (Greek*)
 * @param c (u32)
 * @param how (u8)
 * @return (bool)
 */
static bool greek_mark(Greek* g, u32 c, u8 how) {
    switch (c) {
    case 0x300:
    case 0x301:
    case 0x302:
    case 0x303:
    case 0x311:
    case 0x342:
        g->accent |= how;
        return true;
    case 0x308:
        g->dialytika |= how;
        return true;
    case 0x344:
        g->dialytika |= how;
        g->accent |= how;
        return true;
    case 0x345:
        g->iotas++;
        return true;
    case 0x304:
    case 0x306:
    case 0x313:
    case 0x314:
    case 0x343:
        return true;
    }
    return false;
}

/**
 * Append a Greek letter in uppercase without accents; return the index behind its marks.
 * @param out (U16Buf*)
 * @param p (const u16*)
 * @param n (size_t)
 * @param at (size_t)
 * @param next (size_t)
 * @param c (u32)
 * @param lost_accent (u8*)
 * @return (size_t)
 */
static size_t put_greek_upper(U16Buf* out, const u16* p, size_t n, size_t at, size_t next, u32 c,
                              u8* lost_accent) {
    Greek g = {0};
    u32 d[4];
    int nd     = uc_decompose(c, d);
    u32 letter = uc_simple_upper(d[0]);
    for (int i = 1; i < nd; i++)
        greek_mark(&g, d[i], PRECOMPOSED);
    size_t end = next;
    while (next < n && greek_mark(&g, u16_next(p, n, &next), COMBINING))
        end = next;
    bool closes = letter == 0x399 || letter == 0x3A5;
    bool vowel  = closes || letter == 0x391 || letter == 0x395 || letter == 0x397 ||
                 letter == 0x39F || letter == 0x3A9;
    if (closes)
        g.dialytika |= *lost_accent;
    *lost_accent = !vowel || g.dialytika & PRECOMPOSED ? NOT
                   : g.accent & PRECOMPOSED            ? PRECOMPOSED
                                                       : g.accent;
    if (letter == 0x397 && g.accent && !g.iotas && !cased_before(p, at) &&
        !cased_after(p, n, end)) {
        u16_push(out, g.accent & PRECOMPOSED ? 0x389 : 0x397);
        if (g.dialytika)
            u16_push(out, 0x308);
        if (!(g.accent & PRECOMPOSED))
            u16_push(out, 0x301);
        return end;
    }
    if (closes && g.dialytika & PRECOMPOSED)
        u16_push(out, letter == 0x399 ? 0x3AA : 0x3AB);
    else {
        u16_push(out, letter);
        if (g.dialytika)
            u16_push(out, 0x308);
    }
    while (g.iotas-- > 0)
        u16_push(out, 0x399);
    return end;
}

/**
 * Tell whether c is a cased letter of the Greek script.
 * @param c (u32)
 * @return (bool)
 */
static bool greek_letter(u32 c) {
    if ((c < 0x370 || c > 0x3FF) && (c < 0x1F00 || c > 0x1FFF) && c != 0x2126)
        return false;
    return uc_script(c) == ('G' << 24 | 'r' << 16 | 'e' << 8 | 'k') && has(c, UCF_CASED);
}

/**
 * CSS "typographic letter unit": letters, numbers and other symbols.
 * @param c (u32)
 * @return (bool)
 */
static bool letter_unit(u32 c) {
    u8 g = uc_char(c)->gc;
    return (g >= GC_Lu && g <= GC_Lo) || (g >= GC_Nd && g <= GC_No) || g == GC_So;
}

/**
 * Append p with the first letter unit of each word in title case (CSS capitalize).
 * @param out (U16Buf*)
 * @param p (const u16*)
 * @param n (size_t)
 * @param lang (Lang)
 * @return (void)
 */
static void capitalize(U16Buf* out, const u16* p, size_t n, Lang lang) {
    Buf text = {0};
    utf16_to_utf8(p, n, &text);
    Str s    = buf_str(&text);
    size_t i = 0;
    for (size_t byte = 0; byte < s.n;) {
        size_t end = uc_next_word(s, byte);
        bool done  = false;
        while (byte < end) {
            size_t at = i;
            u32 c     = u16_next(p, n, &i);
            char tmp[4];
            byte += (size_t)utf8_put(tmp, c);
            if (done || !letter_unit(c)) {
                u16_push(out, c);
                continue;
            }
            done = true;
            if (lang == LANG_NL && (c == 'i' || c == 'I') && i < n &&
                (p[i] == 'j' || p[i] == 'J')) {
                u16_push(out, 'I');
                u16_push(out, 'J');
                i++;
                byte++;
            } else
                put_upper(out, p, at, c, UC_TITLE, lang);
        }
    }
    buf_free(&text);
}

/**
 * Convert the case of n units with full mappings; returns a malloc'd array of *out_n units.
 * @param p (const u16*)
 * @param n (size_t)
 * @param mode (UcCase)
 * @param lang_tag (Str)
 * @param out_n (size_t*)
 * @return (u16*)
 */
u16* uc_convert_case(const u16* p, size_t n, UcCase mode, Str lang_tag, size_t* out_n) {
    Lang lang  = parse_lang(lang_tag);
    U16Buf out = {0};
    vec_reserve(&out, n + 1);
    if (mode == UC_TITLE) {
        capitalize(&out, p, n, lang);
        *out_n = out.n;
        return out.p;
    }
    u8 lost_accent = NOT;
    for (size_t i = 0; i < n;) {
        if (p[i] < 0x80 && (lang == LANG_NONE || lang == LANG_NL)) {
            vec_push(&out, (u16)(mode == UC_LOWER             ? ch_lower(p[i])
                                 : p[i] >= 'a' && p[i] <= 'z' ? p[i] - 32
                                                              : p[i]));
            i++;
            continue;
        }
        size_t at = i;
        u32 c     = u16_next(p, n, &i);
        if (mode == UC_LOWER)
            put_lower(&out, p, n, at, i, c, lang);
        else if (lang == LANG_EL && greek_letter(c))
            i = put_greek_upper(&out, p, n, at, i, c, &lost_accent);
        else {
            lost_accent = NOT;
            put_upper(&out, p, at, c, mode, lang);
        }
    }
    *out_n = out.n;
    return out.p;
}
