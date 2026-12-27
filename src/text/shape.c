#include "complex.h"
#include "unicode.h"
#include <math.h>

#define FEAT(s) TAG((s)[0], (s)[1], (s)[2], (s)[3])

struct ShapePlan {
    u32 script, lang, key;
    bool rtl;
    ShaperKind kind;
    bool morx, gsub, gpos, kerx, kern, trak;
    bool zero_marks, shift_zeroed, place_marks;
    int norm;
    int reorder1, reorder2;
    OtLookups sub, pos;
    IndicPlan indic;
    AatSetting aat[48];
    int naat;
};

/**
 * Tell whether c is default ignorable; the Hangul fillers do not count.
 * @param c (u32)
 * @return (bool)
 */
bool cp_ignorable(u32 c) {
    if (c < 0xAD)
        return false;
    return c == 0xAD || c == 0x34F || c == 0x61C || (c >= 0x17B4 && c <= 0x17B5) ||
           (c >= 0x180B && c <= 0x180F) || (c >= 0x200B && c <= 0x200F) ||
           (c >= 0x202A && c <= 0x202E) || (c >= 0x2060 && c <= 0x206F) ||
           (c >= 0xFE00 && c <= 0xFE0F) || c == 0xFEFF || (c >= 0xFFF0 && c <= 0xFFF8) ||
           (c >= 0x1BCA0 && c <= 0x1BCA3) || (c >= 0x1D173 && c <= 0x1D17A) ||
           (c >= 0xE0000 && c <= 0xE0FFF);
}

/**
 * Tell whether c is a control character that is drawn as nothing.
 * @param c (u32)
 * @return (bool)
 */
static bool cp_control(u32 c) { return c == 0 || (c >= 9 && c <= 13 && c != 11); }

/**
 * Tell whether c is a control character that shows as the missing glyph (css-text-3 3). Fonts that
 * have a glyph for it have an empty one.
 * @param c (u32)
 * @return (bool)
 */
static bool cp_shown_control(u32 c) {
    return (c < 0x20 || (c >= 0x7F && c <= 0x9F)) && !cp_control(c);
}

/**
 * Tell whether c is a variation selector.
 * @param c (u32)
 * @return (bool)
 */
static bool cp_is_vs(u32 c) {
    return (c >= 0xFE00 && c <= 0xFE0F) || (c >= 0xE0100 && c <= 0xE01EF);
}

/**
 * Tell whether c is laid out as a word space.
 * @param c (u32)
 * @return (bool)
 */
static bool cp_acts_as_space(u32 c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == 0xA0;
}

/**
 * Width of the Unicode spaces in ems, for fonts without glyphs for them; 0 = not such a space, <0 =
 * special.
 * @param c (u32)
 * @return (f32)
 */
static f32 space_width(u32 c) {
    switch (c) {
    case 0x2000:
    case 0x2002:
        return 0.5f;
    case 0x2001:
    case 0x2003:
    case 0x3000:
        return 1;
    case 0x2004:
        return 1 / 3.f;
    case 0x2005:
        return 0.25f;
    case 0x2006:
        return 1 / 6.f;
    case 0x2009:
        return 0.2f;
    case 0x200A:
        return 1 / 16.f;
    case 0x205F:
        return 4 / 18.f;
    case 0x2007:
        return -1;
    case 0x2008:
        return -2;
    case 0x202F:
        return -3;
    }
    return 0;
}

/**
 * Tell whether c is a Unicode space with a fixed width of its own.
 * @param c (u32)
 * @return (bool)
 */
bool cp_space_like(u32 c) { return space_width(c) != 0; }

/**
 * Return the script tag of c, or 0 for common, inherited and unknown.
 * @param c (u32)
 * @return (u32)
 */
static u32 script_of(u32 c) {
    if (c < 0x80)
        return ch_alpha((int)c) ? TAG('L', 'a', 't', 'n') : 0;
    u32 s = uc_script(c);
    return s == TAG('Z', 'y', 'y', 'y') || s == TAG('Z', 'i', 'n', 'h') ||
                   s == TAG('Z', 'z', 'z', 'z')
               ? 0
               : s;
}

/**
 * Tell whether a script is Han, kana or Bopomofo, which are shaped together.
 * @param s (u32)
 * @return (bool)
 */
static bool script_cjk(u32 s) {
    return s == TAG('H', 'a', 'n', 'i') || s == TAG('H', 'i', 'r', 'a') ||
           s == TAG('K', 'a', 'n', 'a') || s == TAG('B', 'o', 'p', 'o');
}

/**
 * Tell whether a script is written right to left.
 * @param s (u32)
 * @return (bool)
 */
static bool script_rtl(u32 s) {
    static const u32 r[] = {
        TAG('A', 'r', 'a', 'b'), TAG('H', 'e', 'b', 'r'), TAG('S', 'y', 'r', 'c'),
        TAG('T', 'h', 'a', 'a'), TAG('N', 'k', 'o', 'o'), TAG('S', 'a', 'm', 'r'),
        TAG('M', 'a', 'n', 'd'), TAG('A', 'd', 'l', 'm'), TAG('R', 'o', 'h', 'g'),
        TAG('Y', 'e', 'z', 'i'), TAG('C', 'p', 'r', 't'), TAG('K', 'h', 'a', 'r'),
        TAG('P', 'h', 'n', 'x'), TAG('A', 'r', 'm', 'i'), TAG('A', 'v', 's', 't'),
        TAG('H', 'u', 'n', 'g'), TAG('O', 'r', 'k', 'h'), TAG('S', 'a', 'r', 'b'),
        TAG('N', 'a', 'r', 'b'), TAG('L', 'y', 'd', 'i'), TAG('M', 'e', 'n', 'd'),
        TAG('M', 'e', 'r', 'o'), TAG('M', 'e', 'r', 'c'), TAG('N', 'b', 'a', 't'),
        TAG('P', 'a', 'l', 'm'), TAG('P', 'r', 't', 'i'), TAG('P', 'h', 'l', 'i'),
        TAG('H', 'a', 't', 'r'), TAG('M', 'a', 'n', 'i'), TAG('P', 'h', 'l', 'p'),
        TAG('S', 'o', 'g', 'd'), TAG('S', 'o', 'g', 'o'), TAG('E', 'l', 'y', 'm'),
        TAG('C', 'h', 'r', 's'), TAG('O', 'u', 'g', 'r')};
    for (size_t i = 0; i < ARRAY_LEN(r); i++)
        if (r[i] == s)
            return true;
    return false;
}

/**
 * Tell whether the letters of a script join, so that they take no letter spacing.
 * @param s (u32)
 * @return (bool)
 */
static bool script_cursive(u32 s) {
    return s == TAG('A', 'r', 'a', 'b') || s == TAG('S', 'y', 'r', 'c') ||
           s == TAG('M', 'o', 'n', 'g') || s == TAG('N', 'k', 'o', 'o') ||
           s == TAG('P', 'h', 'a', 'g') || s == TAG('M', 'a', 'n', 'd') ||
           s == TAG('M', 'a', 'n', 'i') || s == TAG('A', 'd', 'l', 'm') ||
           s == TAG('R', 'o', 'h', 'g');
}

/**
 * List the OpenType tags of a script, newest first, and return their number (at most 2).
 * @param s (u32)
 * @param out (u32*)
 * @return (int)
 */
static int script_tags(u32 s, u32* out) {
    static const struct {
        u32 script;
        char v2[5];
    } two[] = {{TAG('D', 'e', 'v', 'a'), "dev2"}, {TAG('B', 'e', 'n', 'g'), "bng2"},
               {TAG('G', 'u', 'r', 'u'), "gur2"}, {TAG('G', 'u', 'j', 'r'), "gjr2"},
               {TAG('O', 'r', 'y', 'a'), "ory2"}, {TAG('T', 'a', 'm', 'l'), "tml2"},
               {TAG('T', 'e', 'l', 'u'), "tel2"}, {TAG('K', 'n', 'd', 'a'), "knd2"},
               {TAG('M', 'l', 'y', 'm'), "mlm2"}, {TAG('M', 'y', 'm', 'r'), "mym2"}};

    int n = 0;
    if (!s)
        return 0;
    for (size_t i = 0; i < ARRAY_LEN(two); i++)
        if (two[i].script == s)
            out[n++] = FEAT(two[i].v2);
    if (s == TAG('H', 'i', 'r', 'a'))
        s = TAG('K', 'a', 'n', 'a');
    if (s == TAG('L', 'a', 'o', 'o'))
        out[n++] = TAG('l', 'a', 'o', ' ');
    else if (s == TAG('Y', 'i', 'i', 'i'))
        out[n++] = TAG('y', 'i', ' ', ' ');
    else if (s == TAG('N', 'k', 'o', 'o'))
        out[n++] = TAG('n', 'k', 'o', ' ');
    else if (s == TAG('V', 'a', 'i', 'i'))
        out[n++] = TAG('v', 'a', 'i', ' ');
    else
        out[n++] = s | 0x20000000;
    return n;
}

/**
 * Return the OpenType language tag of a BCP 47 tag, or 0.
 * @param l (Str)
 * @return (u32)
 */
static u32 lang_tag(Str l) {
    static const struct {
        char bcp[8], ot[5];
    } map[] = {{"ar", "ARA "}, {"as", "ASM "}, {"az", "AZE "}, {"ba", "BSH "},  {"be", "BEL "},
               {"bg", "BGR "}, {"bn", "BEN "}, {"ca", "CAT "}, {"crh", "CRT "}, {"cs", "CSY "},
               {"cy", "WEL "}, {"da", "DAN "}, {"de", "DEU "}, {"el", "ELL "},  {"en", "ENG "},
               {"es", "ESP "}, {"et", "ETI "}, {"eu", "EUQ "}, {"fa", "FAR "},  {"fi", "FIN "},
               {"fr", "FRA "}, {"ga", "IRI "}, {"gl", "GAL "}, {"gu", "GUJ "},  {"he", "IWR "},
               {"hi", "HIN "}, {"hr", "HRV "}, {"hu", "HUN "}, {"hy", "HYE "},  {"id", "IND "},
               {"is", "ISL "}, {"it", "ITA "}, {"ja", "JAN "}, {"ka", "KAT "},  {"kk", "KAZ "},
               {"kn", "KAN "}, {"ko", "KOR "}, {"ku", "KUR "}, {"ky", "KIR "},  {"lt", "LTH "},
               {"lv", "LVI "}, {"mk", "MKD "}, {"ml", "MAL "}, {"mn", "MNG "},  {"mo", "MOL "},
               {"mr", "MAR "}, {"ms", "MLY "}, {"mt", "MTS "}, {"my", "BRM "},  {"ne", "NEP "},
               {"nl", "NLD "}, {"no", "NOR "}, {"nb", "NOR "}, {"or", "ORI "},  {"pa", "PAN "},
               {"pl", "PLK "}, {"ps", "PAS "}, {"pt", "PTG "}, {"ro", "ROM "},  {"ru", "RUS "},
               {"sa", "SAN "}, {"sd", "SND "}, {"sk", "SKY "}, {"sl", "SLV "},  {"sq", "SQI "},
               {"sr", "SRB "}, {"sv", "SVE "}, {"ta", "TAM "}, {"te", "TEL "},  {"th", "THA "},
               {"tr", "TRK "}, {"tt", "TAT "}, {"ug", "UYG "}, {"uk", "UKR "},  {"ur", "URD "},
               {"uz", "UZB "}, {"vi", "VIT "}};

    size_t n = 0;
    while (n < l.n && l.p[n] != '-' && l.p[n] != '_')
        n++;
    Str p = str_sub(l, 0, n);
    if (str_ieq(p, S("zh"))) {
        for (size_t i = 0; i + 1 < l.n; i++) {
            Str r = str_sub(l, i + 1, l.n);
            if (l.p[i] != '-')
                continue;
            if (str_starts(r, S("Hant")) || str_starts(r, S("TW")))
                return TAG('Z', 'H', 'T', ' ');
            if (str_starts(r, S("HK")) || str_starts(r, S("MO")))
                return TAG('Z', 'H', 'H', ' ');
        }
        return TAG('Z', 'H', 'S', ' ');
    }
    for (size_t i = 0; i < ARRAY_LEN(map); i++)
        if (str_ieq(p, str_c(map[i].bcp)))
            return FEAT(map[i].ot);
    return 0;
}

typedef struct Req {
    Font* f;
    ShapePlan* p;
    const ShapeOpts* o;
    bool no_liga;
    u32 ls[2];
} Req;

/**
 * The caller's value for a feature; def when it does not mention it. Later entries win.
 * @param r (const Req*)
 * @param tag (u32)
 * @param def (u32)
 * @return (u32)
 */
static u32 wanted(const Req* r, u32 tag, u32 def) {
    for (int i = r->o->nfeatures - 1; i >= 0; i--)
        if (FEAT(r->o->features[i].tag) == tag)
            return r->o->features[i].value;
    if (r->no_liga &&
        (tag == FEAT("liga") || tag == FEAT("clig") || tag == FEAT("dlig") || tag == FEAT("hlig")))
        return 0;
    if (r->o->no_kerning && tag == FEAT("kern"))
        return 0;
    return def;
}

/**
 * Add the lookups of a feature to the plan unless it is off; true when GSUB has it.
 * @param r (Req*)
 * @param t (const char*)
 * @param mask (u32)
 * @param stage (int)
 * @param flags (int)
 * @return (bool)
 */
static bool add(Req* r, const char* t, u32 mask, int stage, int flags) {
    u32 tag = FEAT(t), v = wanted(r, tag, 1), off;
    if (!v)
        return false;
    bool found = false;
    if (r->p->gsub && ot_find_feature(r->f, 0, r->ls[0], tag, &off))
        ot_collect(r->f, 0, off, mask, (u16)MIN(v, 65535), (u8)stage, flags, &r->p->sub),
            found = true;
    if (r->p->gpos && ot_find_feature(r->f, 1, r->ls[1], tag, &off))
        ot_collect(r->f, 1, off, mask, (u16)MIN(v, 65535), 0, flags, &r->p->pos);
    return found;
}

/**
 * Translate the requested OpenType features into AAT feature settings.
 * @param r (Req*)
 * @return (void)
 */
static void aat_settings(Req* r) {
    static const struct {
        char tag[5];
        u16 type, on, off;
    } m[] = {{"liga", 1, 2, 3},    {"dlig", 1, 4, 5},   {"clig", 1, 18, 19}, {"hlig", 1, 20, 21},
             {"calt", 36, 0, 1},   {"swsh", 36, 2, 3},  {"cswh", 36, 4, 5},  {"smcp", 37, 1, 0},
             {"c2sc", 38, 1, 0},   {"pcap", 37, 2, 0},  {"c2pc", 38, 2, 0},  {"tnum", 6, 0, 4},
             {"pnum", 6, 1, 4},    {"lnum", 21, 1, 2},  {"onum", 21, 0, 2},  {"frac", 11, 2, 0},
             {"afrc", 11, 1, 0},   {"sups", 10, 1, 0},  {"subs", 10, 2, 0},  {"ordn", 10, 3, 0},
             {"sinf", 10, 4, 0},   {"zero", 14, 4, 5},  {"titl", 19, 4, 0},  {"case", 33, 0, 1},
             {"cpsp", 33, 2, 3},   {"hwid", 22, 2, 7},  {"fwid", 22, 1, 7},  {"twid", 22, 3, 7},
             {"qwid", 22, 4, 7},   {"pwid", 22, 0, 7},  {"palt", 22, 5, 7},  {"trad", 20, 0, 16},
             {"smpl", 20, 1, 16},  {"jp78", 20, 2, 16}, {"jp83", 20, 3, 16}, {"jp90", 20, 4, 16},
             {"jp04", 20, 11, 16}, {"ruby", 28, 2, 3},  {"ital", 32, 2, 3},  {"hist", 40, 0, 1}};

    ShapePlan* p = r->p;
    if (r->no_liga && wanted(r, FEAT("liga"), 2) == 0)
        p->aat[p->naat++] = (AatSetting){1, 3};
    if (r->no_liga && wanted(r, FEAT("clig"), 2) == 0)
        p->aat[p->naat++] = (AatSetting){1, 19};
    for (int i = 0; i < r->o->nfeatures && p->naat < 47; i++) {
        u32 tag = FEAT(r->o->features[i].tag);
        bool on = r->o->features[i].value != 0;
        for (size_t k = 0; k < ARRAY_LEN(m); k++)
            if (FEAT(m[k].tag) == tag)
                p->aat[p->naat++] = (AatSetting){m[k].type, on ? m[k].on : m[k].off};
        if (tag >> 16 == ('s' << 8 | 's')) {
            int n = (int)((tag >> 8 & 0xFF) - '0') * 10 + (int)((tag & 0xFF) - '0');
            if (n >= 1 && n <= 20)
                p->aat[p->naat++] = (AatSetting){35, (u16)(2 * n + (on ? 0 : 1))};
        }
    }
}

/**
 * Tell whether a script is in a list of n tags.
 * @param s (u32)
 * @param list (const char (*)[5])
 * @param n (size_t)
 * @return (bool)
 */
static bool script_in(u32 s, const char (*list)[5], size_t n) {
    for (size_t i = 0; i < n; i++)
        if (s == FEAT(list[i]))
            return true;
    return false;
}

/**
 * Tell whether a script has no shaping rules of its own.
 * @param s (u32)
 * @return (bool)
 */
static bool script_is_plain(u32 s) {
    static const char own[][5] = {"Arab", "Hebr", "Thai", "Laoo", "Hang", "Syrc", "Mong", "Nkoo",
                                  "Phag", "Mand", "Mani", "Adlm", "Rohg", "Deva", "Beng", "Guru",
                                  "Gujr", "Orya", "Taml", "Telu", "Knda", "Mlym", "Khmr", "Mymr",
                                  "Sinh", "Java", "Bali", "Tibt", "Sund", "Cham", "Lana", "Bugi",
                                  "Batk", "Cakm", "Lepc", "Limb"};
    return !script_in(s, own, ARRAY_LEN(own));
}

/**
 * Choose the shaper of a script; generic says that the font has no table for this script.
 * @param script (u32)
 * @param generic (bool)
 * @return (ShaperKind)
 */
static ShaperKind shaper_kind(u32 script, bool generic) {
    static const char joining[][5] = {"Syrc", "Mong", "Nkoo", "Phag", "Mand", "Mani",
                                      "Adlm", "Rohg", "Sogd", "Chrs", "Phlp"};
    static const char indic[][5]   = {"Deva", "Beng", "Guru", "Gujr", "Orya",
                                      "Taml", "Telu", "Knda", "Mlym"};
    static const char use[][5] = {"Khmr", "Mymr", "Sinh", "Java", "Bali", "Tibt", "Sund", "Cham",
                                  "Lana", "Bugi", "Batk", "Cakm", "Kthi", "Brah", "Gran", "Newa",
                                  "Tirh", "Shrd", "Lepc", "Limb", "Rjng", "Talu", "Tglg", "Hano",
                                  "Buhd", "Tagb", "Mtei", "Saur", "Ahom", "Modi", "Sidd", "Takr",
                                  "Khoj", "Sind", "Gong", "Gonm"};
    switch (script) {
    case TAG('A', 'r', 'a', 'b'):
        return SH_ARABIC;
    case TAG('H', 'e', 'b', 'r'):
        return SH_HEBREW;
    case TAG('T', 'h', 'a', 'i'):
    case TAG('L', 'a', 'o', 'o'):
        return SH_THAI;
    case TAG('H', 'a', 'n', 'g'):
        return SH_HANGUL;
    }
    if (generic)
        return SH_DEFAULT;
    if (script_in(script, joining, ARRAY_LEN(joining)))
        return SH_ARABIC;
    if (script_in(script, indic, ARRAY_LEN(indic)))
        return SH_INDIC;
    if (script_in(script, use, ARRAY_LEN(use)))
        return SH_USE;
    return SH_DEFAULT;
}

/**
 * Add the features of the joining scripts, one stage for each form.
 * @param r (Req*)
 * @param s (int)
 * @return (int)
 */
static int add_arabic_features(Req* r, int s) {
    add(r, "ccmp", FM_GLOBAL, s, FEAT_MANUAL_ZWJ);
    add(r, "locl", FM_GLOBAL, s, FEAT_MANUAL_ZWJ);
    add(r, "isol", FM_ISOL, ++s, FEAT_MANUAL_ZWJ);
    add(r, "fina", FM_FINA, ++s, FEAT_MANUAL_ZWJ);
    add(r, "medi", FM_MEDI, ++s, FEAT_MANUAL_ZWJ);
    add(r, "init", FM_INIT, ++s, FEAT_MANUAL_ZWJ);
    add(r, "rlig", FM_GLOBAL, ++s, FEAT_MANUAL_ZWJ);
    add(r, "calt", FM_GLOBAL, ++s, FEAT_MANUAL_ZWJ);
    add(r, "liga", FM_GLOBAL, s, FEAT_MANUAL_ZWJ);
    add(r, "clig", FM_GLOBAL, s, FEAT_MANUAL_ZWJ);
    add(r, "mset", FM_GLOBAL, s, FEAT_MANUAL_ZWJ);
    return s;
}

/**
 * Add the features of the syllable based scripts and set the reordering stages.
 * @param r (Req*)
 * @param s (int)
 * @param chosen (u32)
 * @return (int)
 */
static int add_syllabic_features(Req* r, int s, u32 chosen) {
    ShapePlan* p = r->p;
    int syl      = FEAT_MANUAL_ZWJ | FEAT_MANUAL_ZWNJ | FEAT_PER_SYL;
    bool ind     = p->kind == SH_INDIC;
    add(r, "locl", FM_GLOBAL, s, FEAT_PER_SYL);
    add(r, "ccmp", FM_GLOBAL, s, FEAT_PER_SYL);
    if (ind)
        p->reorder1 = s++;
    else
        s++;
    IndicPlan* q = &p->indic;
    q->script    = p->script;
    q->old_spec  = (chosen & 0xFF) != '2';
    q->gsub      = &p->sub;

    static const struct {
        char tag[5];
        u32 mask;
    } basic[] = {{"nukt", FM_GLOBAL}, {"akhn", FM_GLOBAL},
                 {"rphf", FM_RPHF},   {"rkrf", FM_GLOBAL},
                 {"pref", FM_PREF},   {"blwf", FM_BLWF},
                 {"abvf", FM_ABVF},   {"half", FM_HALF},
                 {"pstf", FM_PSTF},   {"vatu", FM_GLOBAL | FM_VATU},
                 {"cjct", FM_GLOBAL}};

    for (size_t i = 0; i < ARRAY_LEN(basic); i++)
        if (add(r, basic[i].tag, basic[i].mask, s++, syl))
            q->have |= basic[i].mask & ~(u32)FM_GLOBAL;
    p->reorder2 = s - 1;
    if (ind)
        add(r, "init", FM_INIT_INDIC, s, syl);
    add(r, "pres", FM_GLOBAL, s, syl);
    add(r, "abvs", FM_GLOBAL, s, syl);
    add(r, "blws", FM_GLOBAL, s, syl);
    add(r, "psts", FM_GLOBAL, s, syl);
    add(r, "haln", FM_GLOBAL, s, syl);
    return s;
}

/**
 * Add the features that are on for every script and those the style asks for, in stage s.
 * @param r (Req*)
 * @param s (int)
 * @return (void)
 */
static void add_common_features(Req* r, int s) {
    ShaperKind kind               = r->p->kind;
    static const char common[][5] = {"abvm", "blwm", "ccmp", "locl", "mark", "mkmk", "rlig",
                                     "calt", "clig", "curs", "dist", "kern", "liga", "rclt"};
    for (size_t i = 0; i < ARRAY_LEN(common); i++) {
        u32 t    = FEAT(common[i]);
        bool lig = t == FEAT("liga") || t == FEAT("clig") || t == FEAT("calt") || t == FEAT("rlig");
        if (kind == SH_ARABIC && (lig || t == FEAT("ccmp") || t == FEAT("locl")))
            continue;
        if ((kind == SH_INDIC || kind == SH_USE) &&
            (t == FEAT("ccmp") || t == FEAT("locl") || (t == FEAT("liga") && kind == SH_INDIC)))
            continue;
        if (kind == SH_HANGUL && t == FEAT("calt"))
            continue;
        add(r, common[i], FM_GLOBAL, s, 0);
    }
    for (int i = 0; i < r->o->nfeatures; i++) {
        char t[5] = {0};
        memcpy(t, r->o->features[i].tag, 4);
        bool dup = false;
        for (size_t k = 0; k < ARRAY_LEN(common); k++)
            dup |= !memcmp(common[k], t, 4);
        for (int k = 0; k < i; k++)
            dup |= !memcmp(r->o->features[k].tag, t, 4);
        if (!dup)
            add(r, t, FM_GLOBAL, s, 0);
    }
}

/**
 * Decide which table kerns: GPOS, kerx or kern, or none when kerning is off.
 * @param r (Req*)
 * @return (void)
 */
static void plan_kerning(Req* r) {
    ShapePlan* p = r->p;
    Font* f      = r->f;
    u32 off;
    bool gpos_kern = p->gpos && ot_find_feature(f, 1, r->ls[1], FEAT("kern"), &off);
    bool kern_on   = wanted(r, FEAT("kern"), 1) != 0;
    if (!p->kerx && !gpos_kern) {
        if (f->kerx.n)
            p->kerx = true;
        else
            p->kern = f->kern.n && kern_on;
    }
    if (!kern_on)
        p->kerx = false;
}

/**
 * Decide how text is normalized and how marks are placed; needs the kerning decision.
 * @param r (Req*)
 * @return (void)
 */
static void plan_marks(Req* r) {
    ShapePlan* p = r->p;
    Font* f      = r->f;
    u32 script   = p->script, off;
    if (p->kind == SH_INDIC || p->kind == SH_USE)
        p->norm = NORM_SPLIT;
    if (script == TAG('A', 'r', 'a', 'b') || script == TAG('S', 'y', 'r', 'c'))
        p->norm = NORM_ARABIC;
    if (script == TAG('H', 'e', 'b', 'r') &&
        !(p->gpos && ot_find_feature(f, 1, r->ls[1], FEAT("mark"), &off)))
        p->norm = NORM_HEBREW;
    p->trak = f->trak.n && f->has_stat;

    bool cross = p->kern && aat_kern_has(f, true), machine = p->kern && aat_kern_has(f, false);
    bool plain    = script_is_plain(script);
    p->zero_marks = !p->kerx && !machine &&
                    (p->morx ? plain
                             : p->kind != SH_INDIC &&
                                   !(p->kind == SH_USE && script == TAG('K', 'h', 'm', 'r')));
    p->place_marks =
        !p->gpos && !p->kerx && !cross &&
        (plain || script == TAG('A', 'r', 'a', 'b') || script == TAG('H', 'e', 'b', 'r'));
    p->shift_zeroed = !p->gpos && !p->kerx && !cross && !p->morx;
}

/**
 * Create the plan to shape a script and language with a font: tables, features, fallbacks.
 * @param f (Font*)
 * @param script (u32)
 * @param lang (u32)
 * @param rtl (bool)
 * @param o (const ShapeOpts*)
 * @param no_liga (bool)
 * @param key (u32)
 * @return (ShapePlan*)
 */
static ShapePlan* plan_new(Font* f, u32 script, u32 lang, bool rtl, const ShapeOpts* o,
                           bool no_liga, u32 key) {
    ShapePlan* p = xcalloc(1, sizeof *p);
    p->script = script, p->lang = lang, p->rtl = rtl, p->key = key;
    p->reorder1 = p->reorder2 = -1;
    p->morx                   = f->morx.n > 0;
    p->gsub                   = !p->morx && f->gsub.n;
    p->gpos                   = f->gpos.n > 0;
    if (f->kerx.n && !(p->gsub && p->gpos))
        p->kerx = true, p->gpos = false;
    Req r = {.f = f, .p = p, .o = o, .no_liga = no_liga};
    u32 tags[4], chosen = 0, chosen_pos = 0;
    int nt = script_tags(script, tags);
    if (p->gsub)
        r.ls[0] = ot_select_langsys(f, 0, tags, nt, lang, &chosen);
    if (p->gpos)
        r.ls[1] = ot_select_langsys(f, 1, tags, nt, lang, &chosen_pos);
    if (!p->gsub)
        chosen = chosen_pos;
    bool generic =
        !chosen || chosen == FEAT("DFLT") || chosen == FEAT("dflt") || chosen == FEAT("latn");
    if (!p->morx)
        p->kind = shaper_kind(script, generic);
    int g = FM_GLOBAL, s = 1;
    add(&r, "rvrn", g, 0, 0);
    add(&r, rtl ? "rtla" : "ltra", g, s, 0);
    add(&r, rtl ? "rtlm" : "ltrm", g, s, 0);
    if (p->kind == SH_ARABIC) {
        s = add_arabic_features(&r, s);
    } else if (p->kind == SH_INDIC || p->kind == SH_USE) {
        s = add_syllabic_features(&r, s, chosen);
    } else if (p->kind == SH_HANGUL) {
        add(&r, "ljmo", FM_ISOL, s, 0);
        add(&r, "vjmo", FM_MEDI, s, 0);
        add(&r, "tjmo", FM_FINA, s, 0);
    }
    add_common_features(&r, s);
    for (int w = 0; w < 2; w++) {
        u32 tag, off = (w ? p->gpos : p->gsub) ? ot_required_feature(f, w, r.ls[w], &tag) : 0;
        if (off)
            ot_collect(f, w, off, g, 1, w ? 0 : (u8)s, 0, w ? &p->pos : &p->sub);
    }
    ot_finish(&p->sub);
    ot_finish(&p->pos);
    aat_settings(&r);
    plan_kerning(&r);
    plan_marks(&r);
    return p;
}

/**
 * Free a plan; NULL is allowed.
 * @param p (ShapePlan*)
 * @return (void)
 */
void plan_free(ShapePlan* p) {
    if (!p)
        return;
    vec_free(&p->sub.l);
    vec_free(&p->pos.l);
    free(p);
}

/**
 * Free the plans, lookup filters and glyph classes that a font caches.
 * @param f (Font*)
 * @return (void)
 */
void font_free_shaping(Font* f) {
    for (size_t i = 0; i < f->plans.n; i++)
        plan_free(f->plans.p[i]);
    vec_free(&f->plans);
    for (int w = 0; w < 2; w++) {
        for (int i = 0; i < f->naccel[w] && f->accel[w]; i++)
            free(f->accel[w][i].cover);
        free(f->accel[w]);
    }
    free(f->gprops);
}

/**
 * Return the plan for these options, cached on the font, which owns it.
 * @param f (Font*)
 * @param script (u32)
 * @param lang (u32)
 * @param rtl (bool)
 * @param o (const ShapeOpts*)
 * @param no_liga (bool)
 * @param key (u32)
 * @return (ShapePlan*)
 */
static ShapePlan* plan_get(Font* f, u32 script, u32 lang, bool rtl, const ShapeOpts* o,
                           bool no_liga, u32 key) {
    for (size_t i = 0; i < f->plans.n; i++) {
        ShapePlan* p = f->plans.p[i];
        if (p->script == script && p->lang == lang && p->rtl == rtl && p->key == key)
            return p;
    }
    if (f->plans.n >= 48) {
        plan_free(f->plans.p[0]);
        vec_remove(&f->plans, 0);
    }
    ShapePlan* p = plan_new(f, script, lang, rtl, o, no_liga, key);
    vec_push(&f->plans, p);
    return p;
}

/**
 * Whether the space glyph takes part in shaping, which decides how text may be cut into cacheable
 * words.
 * @param f (Font*)
 * @return (SpaceKind)
 */
static SpaceKind font_space_kind(Font* f) {
    if (f->space_kind)
        return f->space_kind;
    static const ShapeOpts none;
    u32 sp       = font_glyph(f, ' ');
    bool complex = false, kerns = false;
    if (sp) {
        ShapePlan* p = plan_get(f, TAG('L', 'a', 't', 'n'), 0, false, &none, false, 0);
        for (size_t i = 0; i < p->sub.l.n && !complex; i++)
            ot_lookup_touches(f, 0, p->sub.l.p[i].index, sp, &complex);
        for (size_t i = 0; i < p->pos.l.n && !complex; i++)
            kerns |= ot_lookup_touches(f, 1, p->pos.l.p[i].index, sp, &complex);
        if (p->morx && aat_morx_touches(f, sp))
            complex = true;
        if (p->kern && aat_kern_touches(f, sp, &complex))
            kerns = true;
        if (p->kerx)
            complex = true;
    }
    LOGD("text", "%s: space %s", f->family, complex ? "complex" : kerns ? "kerns" : "inert");
    return f->space_kind = complex ? SPACE_COMPLEX : kerns ? SPACE_KERNS : SPACE_INERT;
}

/**
 * Return the GF_* bits that follow from the character alone.
 * @param cp (u32)
 * @return (u8)
 */
u8 cp_flags(u32 cp) {
    if (!cp_ignorable(cp) && !cp_control(cp))
        return 0;
    if (cp == 0x200C)
        return GF_IGNORABLE | GF_ZWNJ;
    if (cp == 0x200D)
        return GF_IGNORABLE | GF_ZWJ;
    if (cp == 0x34F || (cp >= 0x180B && cp <= 0x180F) || (cp >= 0xE0020 && cp <= 0xE007F))
        return GF_IGNORABLE | GF_HIDDEN;
    return GF_IGNORABLE;
}

/**
 * Append a character to the buffer.
 * @param b (GBuf*)
 * @param cp (u32)
 * @param cluster (u32)
 * @return (void)
 */
static void push_cp(GBuf* b, u32 cp, u32 cluster) {
    gbuf_insert(b, b->n, 1);
    GInfo* g = &b->g[b->n - 1];
    g->cp = cp, g->cluster = cluster, g->mask = FM_GLOBAL, g->flags = cp_flags(cp);
}

/**
 * Tell whether the font can draw cp, also decomposed or as a substitute.
 * @param f (Font*)
 * @param cp (u32)
 * @return (bool)
 */
bool font_covers(Font* f, u32 cp) {
    if (font_glyph(f, cp) || cp_ignorable(cp) || cp_control(cp) || cp_space_like(cp) ||
        cp_shown_control(cp))
        return true;
    if (cp == 0xA0)
        return font_glyph(f, ' ') != 0;
    if (cp == 0x2010 || cp == 0x2011)
        return font_glyph(f, 0x2010) || font_glyph(f, '-');
    return font_draws_decomposed(f, cp);
}

/**
 * Map characters to glyphs, with mirroring, variation selectors and stand-ins.
 * @param b (GBuf*)
 * @return (void)
 */
static void map_glyphs(GBuf* b) {
    Font* f = b->f;
    for (int i = 0; i < b->n; i++) {
        GInfo* g = &b->g[i];
        u32 cp   = g->cp;
        if (cp_acts_as_space(cp))
            cp = font_glyph(f, cp) && cp == 0xA0 ? cp : ' ';
        if (b->rtl) {
            u32 m = uc_mirror(cp);
            if (m != cp && font_glyph(f, m))
                cp = m;
        }
        if (i + 1 < b->n && cp_is_vs(b->g[i + 1].cp) && f->cm_uvs.n) {
            u32 v = font_glyph_vs(f, cp, b->g[i + 1].cp);
            if (v) {
                g->gid = v;
                gbuf_delete(b, i + 1, 1);
                continue;
            }
        }
        g->gid = cp_shown_control(cp) ? 0 : font_glyph(f, cp);
        if (!g->gid && cp_space_like(cp))
            g->gid = font_glyph(f, ' ');
        if (!g->gid && (cp == 0x2011 || cp == 0x2010) && !(g->gid = font_glyph(f, 0x2010)))
            g->gid = font_glyph(f, '-');
    }
    ot_set_props(b, 0, b->n);
}

/**
 * Broad side of a mark whose combining class is one of the script-specific "fixed position" ones.
 * @param ccc (u8)
 * @return (u8)
 */
static u8 mark_side(u8 ccc) {
    if (ccc >= 200)
        return ccc == 202 || ccc == 218 || ccc == 220 || ccc == 222 || ccc == 233 || ccc == 240
                   ? 220
                   : 230;
    if ((ccc >= 10 && ccc <= 18) || ccc == 20 || ccc == 22)
        return 220;
    if (ccc == 19 || ccc == 23 || ccc == 24 || ccc == 25 || ccc == 26)
        return 230;
    if (ccc == 29 || ccc == 32)
        return 220;
    if (ccc >= 27 && ccc <= 36)
        return 230;
    if (ccc == 103 || ccc == 118)
        return 220;
    if (ccc == 107 || ccc == 122)
        return 230;
    return 0;
}

/**
 * No mark positioning data at all: centre marks on their base and stack them clear of it.
 * @param b (GBuf*)
 * @return (void)
 */
static void place_fallback_marks(GBuf* b) {
    Rect r;
    int bi = -1;
    f32 u = b->f->upem, gap = u / 16, top = 0, bottom = 0, btop = 0, bbottom = 0;
    u8 last = 0;
    for (int i = 0; i < b->n; i++) {
        GInfo* g = &b->g[i];
        if (g->flags & GF_IGNORABLE)
            continue;
        u8 ccc = (u8)uc_combining_class(g->cp), side = mark_side(ccc);
        if (!ccc || !uc_is_combining(g->cp)) {
            bi   = font_extents(b->f, g->gid, &r) ? i : -1;
            btop = -r.y * u, bbottom = -(r.y + r.h) * u, last = 0;
            continue;
        }
        if (bi < 0 || !font_extents(b->f, g->gid, &r))
            continue;
        if (ccc != last)
            top = btop, bottom = bbottom, last = ccc;
        f32 adv = 0, mt = -r.y * u, mb = -(r.y + r.h) * u, y;
        if (!b->rtl)
            for (int k = bi; k < i; k++)
                adv += b->pos[k].xa;
        else
            for (int k = bi + 1; k <= i; k++)
                adv -= b->pos[k].xa;
        GPosn* p = &b->pos[i];
        f32 room = font_adv_units(b->f, b->g[bi].gid) - r.w * u;
        p->xo    = (ccc == 19 || ccc == 25 ? 0 : ccc == 24 ? room : room / 2) - r.x * u - adv;
        if (!side)
            y = 0;
        else if (side == 220) {
            bottom -= ccc == 202 ? 0 : gap;
            y = bottom - mt;
            if (y > 0)
                bottom -= y, y = 0;
            bottom -= mt - mb;
        } else {
            top += ccc == 214 ? 0 : gap;
            y = top - mb;
            if (y < 0)
                top -= y / 2, y /= 2;
            top += mt - mb;
        }
        p->yo = y;
    }
}

/**
 * Make the offset of an attached glyph relative to its own pen position.
 * @param p (GPosn*)
 * @param n (int)
 * @param i (int)
 * @param rtl (bool)
 * @param depth (int)
 * @return (void)
 */
static void finish_attachment(GPosn* p, int n, int i, bool rtl, int depth) {
    int chain = p[i].attach;
    u8 kind   = p[i].attach_kind;
    if (!chain || depth > 64)
        return;
    p[i].attach = 0;
    int j       = i + chain;
    if (j < 0 || j >= n)
        return;
    finish_attachment(p, n, j, rtl, depth + 1);
    if (kind == 2) {
        p[i].yo += p[j].yo;
        return;
    }
    p[i].xo += p[j].xo, p[i].yo += p[j].yo;
    if (j < i) {
        if (!rtl)
            for (int k = j; k < i; k++)
                p[i].xo -= p[k].xa;
        else
            for (int k = j + 1; k <= i; k++)
                p[i].xo += p[k].xa;
    } else {
        if (!rtl)
            for (int k = i; k < j; k++)
                p[i].xo += p[k].xa;
        else
            for (int k = i + 1; k <= j; k++)
                p[i].xo -= p[k].xa;
    }
}

/**
 * Return the width in font units of a Unicode space that the font lacks.
 * @param f (Font*)
 * @param cp (u32)
 * @return (f32)
 */
static f32 fallback_space(Font* f, u32 cp) {
    f32 w = space_width(cp);
    if (w > 0)
        return w * f->upem;
    u32 g = font_glyph(f, w == -1 ? '0' : w == -2 ? '.' : ' ');
    return font_adv_units(f, g) * (w == -3 ? 0.5f : 1);
}

/**
 * Mark the leading, vowel and trailing jamo for the features that shape them.
 * @param b (GBuf*)
 * @return (void)
 */
static void hangul_masks(GBuf* b) {
    for (int i = 0; i < b->n; i++) {
        u32 c = b->g[i].cp;
        b->g[i].mask |= (c >= 0x1100 && c < 0x1160) || (c >= 0xA960 && c < 0xA980)   ? FM_ISOL
                        : (c >= 0x1160 && c < 0x11A8) || (c >= 0xD7B0 && c < 0xD7C7) ? FM_MEDI
                        : (c >= 0x11A8 && c < 0x1200) || (c >= 0xD7CB && c < 0xD7FC) ? FM_FINA
                                                                                     : 0;
    }
}

/**
 * Apply the GSUB lookups stage by stage, with the reordering of syllables in between.
 * @param b (GBuf*)
 * @param p (const ShapePlan*)
 * @return (void)
 */
static void apply_gsub(GBuf* b, const ShapePlan* p) {
    int stage = 0;
    size_t k  = 0;
    for (; stage < 64 && (k < p->sub.l.n || stage <= p->reorder2); stage++) {
        for (; k < p->sub.l.n && p->sub.l.p[k].stage == stage; k++)
            ot_apply(b, 0, &p->sub.l.p[k]);
        if (stage == p->reorder1 && p->kind == SH_INDIC)
            indic_setup(b, &p->indic);
        if (stage == 1 && p->kind == SH_USE)
            use_setup(b, &p->indic);
        if (stage == p->reorder2) {
            if (p->kind == SH_INDIC)
                indic_final(b, &p->indic);
            else
                use_reorder(b, &p->indic);
        }
    }
}

/**
 * Allocate the positions and set the advances of the font, in font units.
 * @param b (GBuf*)
 * @return (void)
 */
static void initial_advances(GBuf* b) {
    Font* f = b->f;
    b->pos  = xcalloc((size_t)b->n, sizeof(GPosn));
    for (int i = 0; i < b->n; i++) {
        GInfo* g     = &b->g[i];
        bool sub     = g->flags & GF_SUBST;
        b->pos[i].xa = g->flags & GF_IGNORABLE && !sub                 ? 0
                       : cp_space_like(g->cp) && !font_glyph(f, g->cp) ? fallback_space(f, g->cp)
                                                                       : font_adv_units(f, g->gid);
    }
}

/**
 * Turn the offsets of attached glyphs into offsets from their own place.
 * @param b (GBuf*)
 * @return (void)
 */
static void finish_attachments(GBuf* b) {
    for (int i = b->n - 1; i >= 0; i--)
        if (b->pos[i].attach > 0)
            finish_attachment(b->pos, b->n, i, b->rtl, 0);
    for (int i = 0; i < b->n; i++)
        finish_attachment(b->pos, b->n, i, b->rtl, 0);
}

/**
 * Remove invisible characters, which leave no glyph.
 * @param b (GBuf*)
 * @return (void)
 */
static void drop_invisible(GBuf* b) {
    int k = 0;
    for (int i = 0; i < b->n; i++) {
        if (b->g[i].flags & GF_IGNORABLE && !(b->g[i].flags & GF_SUBST))
            continue;
        b->g[k] = b->g[i], b->pos[k++] = b->pos[i];
    }
    b->n = k;
}

/**
 * Shape b from characters in logical order to glyphs and positions in visual order.
 * @param b (GBuf*)
 * @param p (const ShapePlan*)
 * @param size (f32)
 * @return (void)
 */
static void shape_buffer(GBuf* b, const ShapePlan* p, f32 size) {
    if (p->kind == SH_THAI)
        thai_preprocess(b);
    if (p->kind == SH_USE)
        use_preprocess(b);
    text_normalize(b, p->norm);
    map_glyphs(b);
    b->max_len = MAX(b->n * 32, 1024);
    b->ops     = 20000 + (i64)b->n * 4096;
    if (p->kind == SH_ARABIC)
        arabic_join(b);
    else if (p->kind == SH_HANGUL)
        hangul_masks(b);
    if (p->morx)
        aat_morx(b, p->aat, p->naat);
    else if (p->gsub)
        apply_gsub(b, p);
    if (!b->n)
        return;
    initial_advances(b);
    if (p->gpos)
        for (size_t i = 0; i < p->pos.l.n; i++)
            ot_apply(b, 1, &p->pos.l.p[i]);
    if (p->kerx)
        aat_kerx(b);
    if (p->kern)
        aat_kern(b);
    if (p->zero_marks)
        for (int i = 0; i < b->n; i++)
            if (b->g[i].props & GP_MARK) {
                if (p->shift_zeroed)
                    b->pos[i].xo -= b->pos[i].xa;
                b->pos[i].xa = 0;
            }
    finish_attachments(b);
    if (p->place_marks)
        for (int i = 0; i < b->n; i++)
            if (b->g[i].cp >= 0x300 && uc_is_combining(b->g[i].cp)) {
                place_fallback_marks(b);
                break;
            }
    if (p->trak) {
        f32 t = aat_trak(b->f, size);
        if (t != 0)
            for (int i = 0; i < b->n; i++)
                if (b->pos[i].xa != 0)
                    b->pos[i].xa += t, b->pos[i].xo += t / 2;
    }
    drop_invisible(b);
    if (b->rtl)
        gbuf_reverse(b, 0, b->n);
}

enum { CG_SPACED = 1, CG_WORD = 2 };

typedef struct CGlyph {
    u32 gid, cluster;
    f32 dx, dy, adv;
    u8 fl;
} CGlyph;

typedef struct URun {
    int ent, g0, n;
    u32 start, end;
    f32 width;
} URun;

typedef struct Unit {
    u32 key, len;
    int nruns, ng, nspaced, nword;
    f32 width;
    URun* runs;
    CGlyph* g;
    size_t bytes;
    char text[];
} Unit;

struct WordCache {
    Unit** slots;
    size_t cap, n, bytes;
    u32 gen;
    struct WordCache *prev, *next;
};

static _Thread_local WordCache* g_caches;

static _Thread_local struct {
    bool on;
    VEC(Unit*) gone;
} g_held;

static _Thread_local size_t g_cache_bytes;
#define STACK_CACHE_MAX (4u << 20)
#define ALL_CACHES_MAX (64u << 20)
#define UNIT_CACHE_MAX_LEN 128

/**
 * Free all units of a word cache and start a new generation.
 * @param w (WordCache*)
 * @return (void)
 */
static void wordcache_clear(WordCache* w) {
    for (size_t i = 0; i < w->cap; i++) {
        if (g_held.on && w->slots[i])
            vec_push(&g_held.gone, w->slots[i]);
        else
            free(w->slots[i]);
        w->slots[i] = NULL;
    }
    g_cache_bytes -= w->bytes;
    w->n = w->bytes = 0;
    w->gen++;
}

/**
 * Free a word cache and take it off the list; NULL is allowed.
 * @param w (WordCache*)
 * @return (void)
 */
void wordcache_free(WordCache* w) {
    if (!w)
        return;
    wordcache_clear(w);
    if (w->prev)
        w->prev->next = w->next;
    else
        g_caches = w->next;
    if (w->next)
        w->next->prev = w->prev;
    free(w->slots);
    free(w);
}

/**
 * Return the word cache of a cascade, created on first use.
 * @param st (FontStack*)
 * @return (WordCache*)
 */
static WordCache* words_of(FontStack* st) {
    WordCache** w = stack_words(st);
    if (!*w) {
        *w          = xcalloc(1, sizeof **w);
        (*w)->cap   = 256;
        (*w)->slots = xcalloc(256, sizeof(Unit*));
        (*w)->next  = g_caches;
        if (g_caches)
            g_caches->prev = *w;
        g_caches = *w;
    }
    return *w;
}

/**
 * Hash n bytes of text together with an options key.
 * @param p (const char*)
 * @param n (size_t)
 * @param key (u32)
 * @return (u32)
 */
static u32 unit_hash(const char* p, size_t n, u32 key) {
    u64 h = key * 0x9E3779B97F4A7C15ull ^ n;
    while (n >= 8) {
        u64 v;
        memcpy(&v, p, 8);
        h = (h ^ v) * 0xD6E8FEB86659FD93ull;
        h ^= h >> 32;
        p += 8, n -= 8;
    }
    u64 v = 0;
    memcpy(&v, p, n);
    h = (h ^ v) * 0xD6E8FEB86659FD93ull;
    h ^= h >> 32;
    h *= 0xD6E8FEB86659FD93ull;
    return (u32)(h >> 32);
}

/**
 * Return the slot that holds the unit of this text and key, or the free one for it.
 * @param w (WordCache*)
 * @param s (Str)
 * @param key (u32)
 * @return (Unit**)
 */
static Unit** cache_slot(WordCache* w, Str s, u32 key) {
    size_t i = unit_hash(s.p, s.n, key) & (w->cap - 1);
    for (Unit* u; (u = w->slots[i]); i = (i + 1) & (w->cap - 1))
        if (u->key == key && u->len == s.n && !memcmp(u->text, s.p, s.n))
            break;
    return &w->slots[i];
}

/**
 * Add a unit, which the cache then owns; clears caches that grew too large first.
 * @param w (WordCache*)
 * @param u (Unit*)
 * @return (void)
 */
static void cache_put(WordCache* w, Unit* u) {
    if (w->bytes > STACK_CACHE_MAX)
        wordcache_clear(w);
    if (g_cache_bytes > ALL_CACHES_MAX)
        for (WordCache* c = g_caches; c; c = c->next)
            wordcache_clear(c);
    if (w->n * 2 >= w->cap) {
        Unit** old = w->slots;
        size_t oc  = w->cap;
        w->cap *= 2;
        w->slots = xcalloc(w->cap, sizeof(Unit*));
        for (size_t i = 0; i < oc; i++)
            if (old[i])
                *cache_slot(w, str_n(old[i]->text, old[i]->len), old[i]->key) = old[i];
        free(old);
    }
    *cache_slot(w, str_n(u->text, u->len), u->key) = u;
    w->n++, w->bytes += u->bytes, g_cache_bytes += u->bytes;
}

typedef struct Env {
    FontStack* st;
    const ShapeOpts* o;
    u32 lang, key;
    bool no_liga;
} Env;

typedef struct UnitBuild {
    VEC(URun) runs;
    VEC(CGlyph) g;
} UnitBuild;

/**
 * Shape b with one font and script and append it to ub as a run; empties b.
 * @param e (const Env*)
 * @param ub (UnitBuild*)
 * @param b (GBuf*)
 * @param ent (int)
 * @param script (u32)
 * @param start (u32)
 * @param end (u32)
 * @return (void)
 */
static void shape_segment(const Env* e, UnitBuild* ub, GBuf* b, int ent, u32 script, u32 start,
                          u32 end) {
    const StackEnt* se = stack_ent(e->st, ent);
    f32 size = font_draw_size(se->font, fontstack_size(e->st)), k = size / se->font->upem;
    b->rtl = e->o->rtl;

    bool rtl = b->rtl, native = script ? script_rtl(script) : rtl;
    if (script && native != rtl) {
        bool letters = !native;
        for (int i = 0; i < b->n && !letters; i++)
            letters = script_of(b->g[i].cp) != 0;
        if (letters) {
            gbuf_reverse(b, 0, b->n);
            for (int i = 0; i < b->n;) {
                int j = i + 1;
                while (j < b->n && b->g[j].cluster == b->g[i].cluster)
                    j++;
                gbuf_reverse(b, i, j);
                i = j;
            }
            b->rtl = native;

            for (int i = 0; i < b->n; i++) {
                u32 m = uc_mirror(b->g[i].cp);
                if (m != b->g[i].cp && font_glyph(se->font, m))
                    b->g[i].cp = m;
            }
        }
    }
    const ShapePlan* p = plan_get(se->font, script, e->lang, b->rtl, e->o, e->no_liga, e->key);
    shape_buffer(b, p, size);
    URun r = {.ent = ent, .g0 = (int)ub->g.n, .n = b->n, .start = start, .end = end};
    for (int i = 0; i < b->n; i++) {
        const GInfo* g = &b->g[i];
        const GPosn* q = &b->pos[i];
        CGlyph c       = {g->gid, g->cluster, q->xo * k, -q->yo * k, q->xa * k, 0};
        if (se->font->emoji_scale)
            c.adv = roundf(c.adv);
        bool space = cp_acts_as_space(g->cp);
        if ((space || !script_cursive(script)) &&
            (i + 1 == b->n || b->g[i + 1].cluster != g->cluster))
            c.fl |= CG_SPACED;
        if (space)
            c.fl |= CG_WORD;
        r.width += c.adv;
        vec_push(&ub->g, c);
    }
    vec_push(&ub->runs, r);
    free(b->pos);
    b->pos = NULL;
    b->n   = 0;
}

#define SEGMENT_SOFT 512
#define SEGMENT_HARD 2048

/**
 * Pack the runs and glyphs of a unit into one allocation, in visual order.
 * @param ub (const UnitBuild*)
 * @param s (Str)
 * @param key (u32)
 * @param rtl (bool)
 * @return (Unit*)
 */
static Unit* unit_new(const UnitBuild* ub, Str s, u32 key, bool rtl) {
    size_t rb = ub->runs.n * sizeof(URun), gb = ub->g.n * sizeof(CGlyph),
           tb    = (s.n + 15) & ~(size_t)15;
    size_t total = sizeof(Unit) + tb + rb + gb;
    Unit* u      = xmalloc(total);
    *u           = (Unit){

        .key = key, .len = (u32)s.n, .nruns = (int)ub->runs.n, .ng = (int)ub->g.n, .bytes = total};
    if (s.n)
        memcpy(u->text, s.p, s.n);
    u->runs = (URun*)(void*)((char*)u + sizeof(Unit) + tb);
    u->g    = (CGlyph*)(void*)((char*)u->runs + rb);

    if (rb)
        memcpy(u->runs, ub->runs.p, rb);
    if (rtl)
        for (int i = 0, j = u->nruns - 1; i < j; i++, j--) {
            URun t     = u->runs[i];
            u->runs[i] = u->runs[j];
            u->runs[j] = t;
        }
    if (gb)
        memcpy(u->g, ub->g.p, gb);
    for (int i = 0; i < u->nruns; i++)
        u->width += u->runs[i].width;
    for (int i = 0; i < u->ng; i++)
        u->nspaced += u->g[i].fl & CG_SPACED ? 1 : 0, u->nword += u->g[i].fl & CG_WORD ? 1 : 0;
    return u;
}

/**
 * Itemizes and shapes text. script is the inherited one for leading common characters.
 * @param e (const Env*)
 * @param s (Str)
 * @param key (u32)
 * @param script (u32)
 * @return (Unit*)
 */
static Unit* unit_build(const Env* e, Str s, u32 key, u32 script) {
    UnitBuild ub = {0};
    GBuf b       = {0};
    int ent      = -1;
    u32 seg = script, seg_start = 0;
    bool strong = false;
    for (size_t i = 0; i < s.n;) {
        size_t next = s.p[i] >= 0 && (i + 1 == s.n || s.p[i + 1] >= 0) && s.p[i] != '\r'
                          ? i + 1
                          : uc_next_grapheme(s, i);
        if (next <= i)
            next = i + 1;
        u32 cps[32], sc = 0;
        int n         = 0;
        const char *q = s.p + i, *qe = s.p + MIN(next, s.n);
        while (q < qe && n < 32) {
            cps[n] = utf8_next(&q, qe);
            if (!sc)
                sc = script_of(cps[n]);
            n++;
        }
        next       = (size_t)(q - s.p);
        int en     = stack_find(e->st, cps, n);
        bool split = sc && strong && sc != seg && !(script_cjk(sc) && script_cjk(seg));
        if (b.n &&
            (en != ent || split || b.n >= SEGMENT_HARD || (b.n >= SEGMENT_SOFT && cps[0] == ' '))) {
            shape_segment(e, &ub, &b, ent, seg, seg_start, (u32)i);
            seg_start = (u32)i;
        }
        if (sc && (!strong || split))
            seg = sc, strong = true;
        ent = en;
        b.f = stack_ent(e->st, ent)->font;
        for (int k = 0; k < n; k++)
            push_cp(&b, cps[k], (u32)i);
        i = next;
    }
    if (b.n)
        shape_segment(e, &ub, &b, ent, seg, seg_start, (u32)s.n);
    free(b.g);
    Unit* u = unit_new(&ub, s, key, e->o->rtl);
    vec_free(&ub.runs);
    vec_free(&ub.g);
    return u;
}

/**
 * The unit for s; *owned tells the caller to free it.
 * @param e (const Env*)
 * @param w (WordCache*)
 * @param s (Str)
 * @param script (u32)
 * @param owned (bool*)
 * @return (Unit*)
 */
static Unit* unit_get(const Env* e, WordCache* w, Str s, u32 script, bool* owned) {
    u32 key = e->key ^ script * 31u ^ (e->o->rtl ? 0x55555555u : 0);
    *owned  = false;
    if (s.n > UNIT_CACHE_MAX_LEN) {
        *owned = true;
        return unit_build(e, s, key, script);
    }
    Unit* u = *cache_slot(w, s, key);
    if (LIKELY(u != NULL))
        return u;
    u = unit_build(e, s, key, script);
    cache_put(w, u);
    return u;
}

/**
 * Kerning between a pair of glyphs of one font, for the joints between separately shaped words.
 * @param e (const Env*)
 * @param f (Font*)
 * @param script (u32)
 * @param l (u32)
 * @param r (u32)
 * @return (f32)
 */
static f32 gap_kern(const Env* e, Font* f, u32 script, u32 l, u32 r) {
    const ShapePlan* p = plan_get(f, script, e->lang, false, e->o, e->no_liga, e->key);
    GInfo g[2]         = {{.gid = l, .mask = FM_GLOBAL}, {.gid = r, .mask = FM_GLOBAL}};
    GPosn pos[2]       = {0};
    GBuf b             = {.f = f, .g = g, .n = 2, .cap = 2, .pos = pos, .max_len = 2, .ops = 10000};
    ot_set_props(&b, 0, 2);
    if (p->gpos)
        for (size_t i = 0; i < p->pos.l.n; i++)
            ot_apply(&b, 1, &p->pos.l.p[i]);
    if (p->kern)
        aat_kern(&b);
    return pos[0].xa + pos[1].xa;
}

typedef struct Piece {
    Unit* u;
    u32 off;
    f32 kern;
    bool owned;
} Piece;

typedef VEC(Piece) Pieces;

/**
 * Return the script of the first character that has one, or 0.
 * @param s (Str)
 * @return (u32)
 */
static u32 leading_script(Str s) {
    for (const char *p = s.p, *end = s.p + s.n; p < end;) {
        u32 sc = script_of(utf8_next(&p, end));
        if (sc)
            return sc;
    }
    return 0;
}

/**
 * Return the px per font unit at the size of the cascade.
 * @param st (FontStack*)
 * @param f (Font*)
 * @return (f32)
 */
static f32 scale_of(FontStack* st, Font* f) { return fontstack_size(st) / f->upem; }

/**
 * Kerning across a joint of a and b when both sides are in the same font.
 * @param e (const Env*)
 * @param a (const Unit*)
 * @param b (const Unit*)
 * @param script (u32)
 * @return (f32)
 */
static f32 joint(const Env* e, const Unit* a, const Unit* b, u32 script) {
    if (!a->nruns || !b->nruns)
        return 0;
    const URun *x = &a->runs[a->nruns - 1], *y = &b->runs[0];
    if (x->ent != y->ent || !x->n || !y->n)
        return 0;
    Font* f = stack_ent(e->st, x->ent)->font;
    u32 l = a->g[x->g0 + x->n - 1].gid, r = b->g[y->g0].gid;

    static _Thread_local struct {
        u32 font, l, r, key;
        f32 v;
    } memo[1024];

    u32 h = (l * 2654435761u ^ r * 40503u ^ f->uid * 7919u ^ e->key) >> 7 & 1023;
    if (memo[h].font != f->uid || memo[h].l != l || memo[h].r != r ||
        memo[h].key != (e->key ^ script)) {
        memo[h].v    = gap_kern(e, f, script, l, r);
        memo[h].font = f->uid, memo[h].l = l, memo[h].r = r, memo[h].key = e->key ^ script;
    }
    return memo[h].v * scale_of(e->st, f);
}

/**
 * Hash all options that affect glyphs, for the caches.
 * @param o (const ShapeOpts*)
 * @param no_liga (bool)
 * @param lang (u32)
 * @return (u32)
 */
static u32 opts_key(const ShapeOpts* o, bool no_liga, u32 lang) {
    u32 h = lang * 2654435761u + (o->no_kerning ? 1 : 0) + (no_liga ? 2 : 0);
    for (int i = 0; i < o->nfeatures; i++)
        h = (h ^ FEAT(o->features[i].tag)) * 16777619u, h = (h ^ o->features[i].value) * 16777619u;
    return h;
}

/**
 * Return the end of the piece at i: a word, a space with its marks, or all when cut is off.
 * @param s (Str)
 * @param i (size_t)
 * @param cut (bool)
 * @return (size_t)
 */
static size_t piece_end(Str s, size_t i, bool cut) {
    if (!cut)
        return s.n;
    size_t j = i + 1;
    if (s.p[i] != ' ') {
        const char* q = memchr(s.p + i, ' ', s.n - i);
        j             = q ? (size_t)(q - s.p) : s.n;
    }

    if (j < s.n && s.p[j] == ' ' && j + 1 < s.n &&
        ((u8)s.p[j + 1] == 0xCC || (u8)s.p[j + 1] == 0xCD || (u8)s.p[j + 1] == 0xE2))
        if (uc_next_grapheme(s, j) > j + 1)
            j = uc_next_grapheme(s, j);
    return j;
}

/**
 * Go over the units of a text in logical order and return its width.
 * @param e (const Env*)
 * @param s (Str)
 * @param out (Pieces*) gets the units, which g_held keeps until the caller is done; NULL is fine
 * @return (f32)
 */
static f32 walk(const Env* e, Str s, Pieces* out) {
    WordCache* w = words_of(e->st);
    u32 sp       = ' ';
    SpaceKind sk = font_space_kind(stack_ent(e->st, stack_find(e->st, &sp, 1))->font);
    bool cut     = sk == SPACE_INERT || (sk == SPACE_KERNS && !e->o->rtl),
         kerns   = sk == SPACE_KERNS && !e->o->no_kerning;
    u32 script   = leading_script(s);
    f32 total = 0, ls = e->o->letter_spacing, ws = e->o->word_spacing;
    Unit* prev      = NULL;
    bool prev_owned = false;
    for (size_t i = 0; i < s.n;) {
        size_t j = piece_end(s, i, cut);
        bool owned;
        u32 gen = w->gen;
        Unit* u = unit_get(e, w, str_sub(s, i, j), script, &owned);
        if (w->gen != gen && !out)
            prev = NULL;
        f32 k = 0;
        if (kerns && prev && cut)
            k = joint(e, prev, u, script);
        total += u->width + k;
        if (ls != 0)
            total += ls * (f32)u->nspaced;
        if (ws != 0)
            total += ws * (f32)u->nword;
        if (out) {
            if (out->n)
                vec_last(out).kern = k;
            vec_push(out, (Piece){.u = u, .off = (u32)i, .owned = owned});
        }
        if (prev_owned && !out)
            free(prev);
        prev = u, prev_owned = owned;
        u32 own = leading_script(str_sub(s, i, j));
        if (own)
            script = own;
        i = j;
    }
    if (prev_owned && !out)
        free(prev);
    return total;
}

/**
 * Gather what shaping needs from the options.
 * @param st (FontStack*)
 * @param o (const ShapeOpts*)
 * @return (Env)
 */
static Env make_env(FontStack* st, const ShapeOpts* o) {
    Env e     = {.st = st, .o = o};
    e.lang    = o->lang ? lang_tag(atom_str(o->lang)) : 0;
    e.no_liga = o->no_ligatures || o->letter_spacing != 0;
    e.key     = opts_key(o, e.no_liga, e.lang);
    return e;
}

static const ShapeOpts default_opts;

/**
 * Return the width of text in px, spacing included; o may be NULL.
 * @param st (FontStack*)
 * @param text (Str)
 * @param o (const ShapeOpts*)
 * @return (f32)
 */
f32 text_width(FontStack* st, Str text, const ShapeOpts* o) {
    if (!text.n)
        return 0;
    Env e = make_env(st, o ? o : &default_opts);
    return walk(&e, text, NULL);
}

/**
 * Shape text into *nruns runs in visual order, allocated in a; o may be NULL.
 * @param st (FontStack*)
 * @param text (Str)
 * @param o (const ShapeOpts*)
 * @param a (Arena*)
 * @param nruns (int*)
 * @return (ShapedRun*)
 */
ShapedRun* text_shape(FontStack* st, Str text, const ShapeOpts* o, Arena* a, int* nruns) {
    if (!o)
        o = &default_opts;
    *nruns = 0;
    if (!text.n)
        return arena_array(a, ShapedRun, 1);
    Env e     = make_env(st, o);
    Pieces ps = {0};
    g_held.on = true;
    walk(&e, text, &ps);
    size_t total = 0, runs = 0;
    for (size_t i = 0; i < ps.n; i++)
        total += (size_t)ps.p[i].u->ng, runs += (size_t)ps.p[i].u->nruns;
    ShapedRun* out = arena_array(a, ShapedRun, runs + 1);
    ShapedGlyph* g = arena_array(a, ShapedGlyph, total + 1);
    int n = 0, last_ent = -1;
    f32 size = fontstack_size(st);
    for (size_t q = 0; q < ps.n; q++) {
        const Piece* p = &ps.p[o->rtl ? ps.n - 1 - q : q];
        const Unit* u  = p->u;
        for (int r = 0; r < u->nruns; r++) {
            const URun* ur     = &u->runs[r];
            const StackEnt* se = stack_ent(st, ur->ent);
            ShapedRun* sr      = n ? &out[n - 1] : NULL;
            if (!sr || last_ent != ur->ent) {
                sr       = &out[n++];
                *sr      = (ShapedRun){.font       = se->font,
                                       .size       = font_draw_size(se->font, size),
                                       .synth_bold = se->synth_bold,
                                       .synth_skew = se->synth_skew,
                                       .level      = o->rtl ? 1 : 0,
                                       .start      = p->off + ur->start,
                                       .end        = p->off + ur->end,
                                       .g          = g};
                last_ent = ur->ent;
            }
            sr->start = MIN(sr->start, p->off + ur->start),
            sr->end   = MAX(sr->end, p->off + ur->end);
            for (int k = 0; k < ur->n; k++) {
                const CGlyph* c = &u->g[ur->g0 + k];
                f32 adv         = c->adv;
                if (c->fl & CG_SPACED)
                    adv += o->letter_spacing;
                if (c->fl & CG_WORD)
                    adv += o->word_spacing;
                if (r + 1 == u->nruns && k + 1 == ur->n)
                    adv += p->kern;
                *g++ = (ShapedGlyph){c->gid, c->cluster + p->off, c->dx, c->dy, adv};
                sr->n++, sr->width += adv;
            }
        }
    }
    for (size_t i = 0; i < ps.n; i++)
        if (ps.p[i].owned)
            free(ps.p[i].u);
    vec_free(&ps);
    g_held.on = false;
    for (size_t i = 0; i < g_held.gone.n; i++)
        free(g_held.gone.p[i]);
    vec_free(&g_held.gone);
    *nruns = n;
    return out;
}
