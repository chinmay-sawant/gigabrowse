#include "unicode.h"
#include "tables.h"
#include "simd.h"

enum { F_EA = 1, F_PI = 2, F_PF = 4, F_PICT_CN = 8, F_DOTTED = 16, F_ZWJ_LAST = 32, F_DONE = 64 };

typedef struct Unit {
    u32 at;
    u8 cls, flags;
} Unit;

typedef VEC(Unit) Units;

#define BIT(c) (1ull << LB_##c)
#define IN(u, set) ((set) >> (u).cls & 1)
static const u64 HARD = BIT(BK) | BIT(CR) | BIT(LF) | BIT(NL), LETTER = BIT(AL) | BIT(HL),
                 HYPHEN = BIT(HY) | BIT(HH), AFFIX = BIT(PR) | BIT(PO), CLOSE = BIT(CL) | BIT(CP),
                 IDEO   = BIT(ID) | BIT(EB) | BIT(EM),
                 HANGUL = BIT(JL) | BIT(JV) | BIT(JT) | BIT(H2) | BIT(H3);
_Static_assert(LB_RI < 64, "line break classes must fit a u64 set");

/**
 * Replace a line break class as the CSS line-break and word-break flags ask.
 * @param cls (u8)
 * @param flags (int)
 * @return (u8)
 */
static u8 tailor(u8 cls, int flags) {
    if (cls == LB_CJ)
        cls = flags & UC_LB_LOOSE_KANA ? LB_ID : LB_NS;
    if (flags & UC_LB_BREAK_ALL && (cls == LB_AL || cls == LB_HL || cls == LB_NU))
        return LB_ID;
    if (flags & UC_LB_KEEP_ALL && (cls == LB_ID || cls == LB_H2 || cls == LB_H3 || cls == LB_JL ||
                                   cls == LB_JV || cls == LB_JT))
        return LB_AL;
    return cls;
}

/**
 * Find the breaks in a run of ASCII letters and spaces that starts with a letter, 16 bytes at a
 * time: before a letter that follows a space, by LB7, LB18 and LB28, and nowhere else.
 * @param p (const char*) a letter
 * @param end (const char*)
 * @param out (u8*) the break before each byte, preset to none
 * @return (size_t) the length of the run, which ends with a letter
 */
static size_t plain_words(const char* p, const char* end, u8* out) {
    const size_t n = (size_t)(end - p);
    size_t i       = 1;
    for (; i + 16 <= n; i += 16) {
        const U8x16 v = simd_load(p + i), letters = simd_within(v | simd_all(32), 'a', 'z');
        if (simd_first(~(letters | simd_is(v, ' '))) < 16)
            break;
        simd_store(out + i,
                   letters & simd_is(simd_load(p + i - 1), ' ') & simd_all(UC_BREAK_ALLOWED));
    }
    for (; i < n && (ch_alpha((u8)p[i]) || p[i] == ' '); i++)
        if (p[i] != ' ' && p[i - 1] == ' ')
            out[i] = UC_BREAK_ALLOWED;
    while (p[i - 1] == ' ')
        i--;
    return i;
}

/**
 * Split s into units of a base with its marks, and preset every break in out to none.
 * @param s (Str)
 * @param flags (int)
 * @param out (u8*)
 * @param us (Units*)
 * @return (void)
 */
static void collect(Str s, int flags, u8* out, Units* us) {
    const char *p = s.p, *end = s.p + s.n;
    memset(out, UC_BREAK_NO, s.n + 1);
    while (p < end) {
        u32 at = (u32)(p - s.p);
        if (ch_alpha((u8)*p) && !(flags & UC_LB_BREAK_ALL)) {
            const size_t n = plain_words(p, end, out + at);
            vec_push(us, (Unit){at, LB_AL, 0});
            for (size_t i = n > 2 ? n - 2 : 1; i < n; i++)
                vec_push(us, (Unit){at + (u32)i, p[i] == ' ' ? LB_SP : LB_AL, F_DONE});
            p += n;
            continue;
        }
        const u32 cp    = utf8_next(&p, end);
        const UcChar* c = uc_char(cp);
        u8 cls          = tailor(c->lb, flags);
        bool mark       = cls == LB_CM || cls == LB_ZWJ;
        if (mark && us->n && !IN(vec_last(us), HARD | BIT(SP) | BIT(ZW))) {
            Unit* u  = &vec_last(us);
            u->flags = (u8)((u->flags & ~F_ZWJ_LAST) | (cls == LB_ZWJ ? F_ZWJ_LAST : 0));
            continue;
        }
        Unit u = {at, cls, 0};
        if (mark) {
            u.cls   = LB_AL;
            u.flags = cls == LB_ZWJ ? F_ZWJ_LAST : 0;
        } else
            u.flags = (u8)((c->flags & UCF_EAST_ASIAN ? F_EA : 0) | (c->gc == GC_Pi ? F_PI : 0) |
                           (c->gc == GC_Pf ? F_PF : 0) |
                           (c->flags & UCF_PICT_UNASSIGNED ? F_PICT_CN : 0) |
                           (cp == 0x25CC ? F_DOTTED : 0));
        vec_push(us, u);
    }
}

typedef struct State {
    size_t base;
    u8 number;
    bool ri_odd;
} State;

/**
 * Tell whether a unit is an aksara, its start or a dotted circle (LB28a).
 * @param u (Unit)
 * @return (bool)
 */
static bool aksara(Unit u) { return IN(u, BIT(AK) | BIT(AS)) || u.flags & F_DOTTED; }

/**
 * Return the break before unit i, by rules LB4 to LB31 in order.
 * @param u (const Unit*)
 * @param n (size_t)
 * @param i (size_t)
 * @param st (const State*)
 * @return (UcBreak)
 */
static UcBreak decide(const Unit* u, size_t n, size_t i, const State* st) {
    static const Unit EDGE = {0, LB_BK, 0};
    Unit a = u[i - 1], b = u[i], before = i > 1 ? u[i - 2] : EDGE,
         after = i + 1 < n ? u[i + 1] : EDGE, base = u[st->base];
    if (a.cls == LB_CR && b.cls == LB_LF)
        return UC_BREAK_NO;
    if (IN(a, HARD))
        return UC_BREAK_MANDATORY;
    if (IN(b, HARD | BIT(SP) | BIT(ZW)))
        return UC_BREAK_NO;
    if (base.cls == LB_ZW)
        return UC_BREAK_ALLOWED;
    if (a.flags & F_ZWJ_LAST || b.cls == LB_WJ || a.cls == LB_WJ || a.cls == LB_GL)
        return UC_BREAK_NO;
    if (b.cls == LB_GL && !IN(a, BIT(SP) | HYPHEN))
        return UC_BREAK_NO;
    if (IN(b, CLOSE | BIT(EX) | BIT(SY)) || base.cls == LB_OP)
        return UC_BREAK_NO;
    if (base.cls == LB_QU && base.flags & F_PI &&
        (!st->base || IN(u[st->base - 1], HARD | BIT(OP) | BIT(QU) | BIT(GL) | BIT(SP) | BIT(ZW))))
        return UC_BREAK_NO;
    if (b.cls == LB_QU && b.flags & F_PF &&
        IN(after, HARD | CLOSE | BIT(SP) | BIT(GL) | BIT(WJ) | BIT(QU) | BIT(EX) | BIT(IS) |
                      BIT(SY) | BIT(ZW)))
        return UC_BREAK_NO;
    if (b.cls == LB_IS)
        return a.cls == LB_SP && after.cls == LB_NU ? UC_BREAK_ALLOWED : UC_BREAK_NO;
    if (IN(base, CLOSE) && b.cls == LB_NS)
        return UC_BREAK_NO;
    if (base.cls == LB_B2 && b.cls == LB_B2)
        return UC_BREAK_NO;
    if (a.cls == LB_SP)
        return UC_BREAK_ALLOWED;
    if (b.cls == LB_QU && (!(b.flags & F_PI) || !(a.flags & F_EA) || !(after.flags & F_EA)))
        return UC_BREAK_NO;
    if (a.cls == LB_QU && (!(a.flags & F_PF) || !(b.flags & F_EA) || !(before.flags & F_EA)))
        return UC_BREAK_NO;
    if (a.cls == LB_CB || b.cls == LB_CB)
        return UC_BREAK_ALLOWED;
    if (IN(a, HYPHEN) && IN(b, LETTER) && IN(before, HARD | BIT(SP) | BIT(ZW) | BIT(CB) | BIT(GL)))
        return UC_BREAK_NO;
    if (IN(b, HYPHEN | BIT(BA) | BIT(NS) | BIT(IN)) || a.cls == LB_BB)
        return UC_BREAK_NO;
    if (before.cls == LB_HL && IN(a, HYPHEN) && b.cls != LB_HL)
        return UC_BREAK_NO;
    if (a.cls == LB_SY && b.cls == LB_HL)
        return UC_BREAK_NO;
    if ((IN(a, LETTER) && b.cls == LB_NU) || (a.cls == LB_NU && IN(b, LETTER)))
        return UC_BREAK_NO;
    if ((a.cls == LB_PR && IN(b, IDEO | HANGUL)) || (IN(a, IDEO | HANGUL) && b.cls == LB_PO))
        return UC_BREAK_NO;
    if ((IN(a, AFFIX) && IN(b, LETTER)) || (IN(a, LETTER) && IN(b, AFFIX)))
        return UC_BREAK_NO;
    if (st->number && IN(b, AFFIX))
        return UC_BREAK_NO;
    if (b.cls == LB_NU && (st->number == 1 || IN(a, AFFIX | BIT(HY) | BIT(IS))))
        return UC_BREAK_NO;
    if (IN(a, AFFIX) && b.cls == LB_OP &&
        (after.cls == LB_NU || (after.cls == LB_IS && i + 2 < n && u[i + 2].cls == LB_NU)))
        return UC_BREAK_NO;
    if ((a.cls == LB_JL && IN(b, BIT(JL) | BIT(JV) | BIT(H2) | BIT(H3))) ||
        (IN(a, BIT(JV) | BIT(H2)) && IN(b, BIT(JV) | BIT(JT))) ||
        (IN(a, BIT(JT) | BIT(H3)) && b.cls == LB_JT))
        return UC_BREAK_NO;
    if (IN(a, LETTER) && IN(b, LETTER))
        return UC_BREAK_NO;
    if ((a.cls == LB_AP && aksara(b)) || (aksara(a) && IN(b, BIT(VF) | BIT(VI))) ||
        (aksara(before) && a.cls == LB_VI && aksara(b) && b.cls != LB_AS) ||
        (aksara(a) && aksara(b) && after.cls == LB_VF))
        return UC_BREAK_NO;
    if (a.cls == LB_IS && IN(b, LETTER))
        return UC_BREAK_NO;
    if (IN(a, LETTER | BIT(NU)) && b.cls == LB_OP && !(b.flags & F_EA))
        return UC_BREAK_NO;
    if (a.cls == LB_CP && !(a.flags & F_EA) && IN(b, LETTER | BIT(NU)))
        return UC_BREAK_NO;
    if (st->ri_odd && b.cls == LB_RI)
        return UC_BREAK_NO;
    if (b.cls == LB_EM && (a.cls == LB_EB || a.flags & F_PICT_CN))
        return UC_BREAK_NO;
    return UC_BREAK_ALLOWED;
}

/**
 * Tell whether c is an ASCII letter or digit.
 * @param c (u8)
 * @return (bool)
 */
static bool word(u8 c) { return ch_digit(c) || ch_alpha(c); }

/**
 * Tell whether c occurs in the string set.
 * @param set (const char*)
 * @param c (u8)
 * @return (bool)
 */
static bool in_set(const char* set, u8 c) { return strchr(set, c) != NULL; }

/**
 * Tell whether a line may break before s.p[at], both sides being visible ASCII characters.
 * What pages are written for: found by asking a browser about every pair. After - and ? nearly
 * anything may start a line, else only brackets do.
 * @param s (Str)
 * @param at (u32)
 * @return (bool)
 */
static bool web_ascii(Str s, u32 at) {
    u8 a = (u8)s.p[at - 1], b = (u8)s.p[at];
    if (a == '-')
        return ch_digit(b) ? at > 1 && word((u8)s.p[at - 2]) : !in_set("!$),./:;?]}", b);
    if (a == '?')
        return !in_set("!\"'),./:;?]}", b);
    return in_set("(<[{", b) && !word(a) && !in_set("$'(/<@[^_`{", a);
}

/**
 * Fill out[0..s.n] with the break before each byte (UAX #14, tailored by UC_LB_* flags).
 * @param s (Str)
 * @param flags (int)
 * @param out (u8*)
 * @return (void)
 */
void uc_line_breaks_css(Str s, int flags, u8* out) {
    Units us = {0};
    collect(s, flags, out, &us);
    State st = {0};
    for (size_t i = 0; i < us.n; i++) {
        u32 at = us.p[i].at;
        if (i && !(us.p[i].flags & F_DONE))
            out[at] = flags & UC_LB_WEB && (u8)(s.p[at] - 33) < 94 && (u8)(s.p[at - 1] - 33) < 94
                          ? web_ascii(s, at) ? UC_BREAK_ALLOWED : UC_BREAK_NO
                          : (u8)decide(us.p, us.n, i, &st);
        u8 c = us.p[i].cls;
        if (c != LB_SP)
            st.base = i;
        st.number = c == LB_NU || (st.number == 1 && (c == LB_SY || c == LB_IS)) ? 1
                    : st.number == 1 && (c == LB_CL || c == LB_CP)               ? 2
                                                                                 : 0;
        st.ri_odd = c == LB_RI && !st.ri_odd;
    }
    if (us.n)
        out[s.n] = IN(vec_last(&us), HARD) ? UC_BREAK_MANDATORY : UC_BREAK_ALLOWED;
    vec_free(&us);
}

/**
 * Fill out[0..s.n] with the untailored break before each byte (UAX #14).
 * @param s (Str)
 * @param out (u8*)
 * @return (void)
 */
void uc_line_breaks(Str s, u8* out) { uc_line_breaks_css(s, 0, out); }
