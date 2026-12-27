#include "internal.h"
#include "unicode.h"

typedef struct NamedCp {
    const char* name;
    u16 cp;
} NamedCp;

static const NamedCp names[] = {
    // clang-format off
    {"space",0x20},{"exclam",0x21},{"quotedbl",0x22},{"numbersign",0x23},{"dollar",0x24},{"percent",0x25},{"ampersand",0x26},{"quotesingle",0x27},
    {"parenleft",0x28},{"parenright",0x29},{"asterisk",0x2A},{"plus",0x2B},{"comma",0x2C},{"hyphen",0x2D},{"period",0x2E},{"slash",0x2F},
    {"zero",0x30},{"one",0x31},{"two",0x32},{"three",0x33},{"four",0x34},{"five",0x35},{"six",0x36},{"seven",0x37},{"eight",0x38},{"nine",0x39},
    {"colon",0x3A},{"semicolon",0x3B},{"less",0x3C},{"equal",0x3D},{"greater",0x3E},{"question",0x3F},{"at",0x40},{"bracketleft",0x5B},
    {"backslash",0x5C},{"bracketright",0x5D},{"asciicircum",0x5E},{"underscore",0x5F},{"grave",0x60},{"braceleft",0x7B},{"bar",0x7C},
    {"braceright",0x7D},{"asciitilde",0x7E},{"exclamdown",0xA1},{"cent",0xA2},{"sterling",0xA3},{"currency",0xA4},{"yen",0xA5},{"brokenbar",0xA6},
    {"section",0xA7},{"dieresis",0xA8},{"copyright",0xA9},{"ordfeminine",0xAA},{"guillemotleft",0xAB},{"logicalnot",0xAC},{"registered",0xAE},
    {"macron",0xAF},{"degree",0xB0},{"plusminus",0xB1},{"twosuperior",0xB2},{"threesuperior",0xB3},{"acute",0xB4},{"mu",0xB5},{"paragraph",0xB6},
    {"periodcentered",0xB7},{"cedilla",0xB8},{"onesuperior",0xB9},{"ordmasculine",0xBA},{"guillemotright",0xBB},{"onequarter",0xBC},{"onehalf",0xBD},
    {"threequarters",0xBE},{"questiondown",0xBF},{"AE",0xC6},{"Eth",0xD0},{"multiply",0xD7},{"Oslash",0xD8},{"Thorn",0xDE},{"germandbls",0xDF},
    {"ae",0xE6},{"eth",0xF0},{"divide",0xF7},{"oslash",0xF8},{"thorn",0xFE},{"Dcroat",0x110},{"dcroat",0x111},{"dmacron",0x111},{"Hbar",0x126},
    {"hbar",0x127},{"dotlessi",0x131},{"IJ",0x132},{"ij",0x133},{"kgreenlandic",0x138},{"Lslash",0x141},{"lslash",0x142},{"Ldot",0x13F},{"ldot",0x140},
    {"napostrophe",0x149},{"Eng",0x14A},{"eng",0x14B},{"OE",0x152},{"oe",0x153},{"Tbar",0x166},{"tbar",0x167},{"longs",0x17F},{"florin",0x192},
    {"dotlessj",0x237},{"circumflex",0x2C6},{"caron",0x2C7},{"breve",0x2D8},{"dotaccent",0x2D9},{"ring",0x2DA},{"ogonek",0x2DB},{"tilde",0x2DC},
    {"hungarumlaut",0x2DD},{"Alpha",0x391},{"Beta",0x392},{"Gamma",0x393},{"Epsilon",0x395},{"Zeta",0x396},{"Eta",0x397},{"Theta",0x398},
    {"Iota",0x399},{"Kappa",0x39A},{"Lambda",0x39B},{"Mu",0x39C},{"Nu",0x39D},{"Xi",0x39E},{"Omicron",0x39F},{"Pi",0x3A0},{"Rho",0x3A1},{"Sigma",0x3A3},
    {"Tau",0x3A4},{"Upsilon",0x3A5},{"Phi",0x3A6},{"Chi",0x3A7},{"Psi",0x3A8},{"Omega",0x3A9},{"alpha",0x3B1},{"beta",0x3B2},{"gamma",0x3B3},{"delta",0x3B4},
    {"epsilon",0x3B5},{"zeta",0x3B6},{"eta",0x3B7},{"theta",0x3B8},{"iota",0x3B9},{"kappa",0x3BA},{"lambda",0x3BB},{"nu",0x3BD},{"xi",0x3BE},
    {"omicron",0x3BF},{"pi",0x3C0},{"rho",0x3C1},{"sigma1",0x3C2},{"sigmafinal",0x3C2},{"sigma",0x3C3},{"tau",0x3C4},{"upsilon",0x3C5},{"phi",0x3C6},{"chi",0x3C7},
    {"psi",0x3C8},{"omega",0x3C9},{"theta1",0x3D1},{"Upsilon1",0x3D2},{"phi1",0x3D5},{"omega1",0x3D6},{"endash",0x2013},{"emdash",0x2014},
    {"quoteleft",0x2018},{"quoteright",0x2019},{"quotesinglbase",0x201A},{"quotedblleft",0x201C},{"quotedblright",0x201D},{"quotedblbase",0x201E},
    {"dagger",0x2020},{"daggerdbl",0x2021},{"bullet",0x2022},{"ellipsis",0x2026},{"perthousand",0x2030},{"minute",0x2032},{"second",0x2033},
    {"guilsinglleft",0x2039},{"guilsinglright",0x203A},{"fraction",0x2044},{"Euro",0x20AC},{"Ifraktur",0x2111},{"weierstrass",0x2118},{"Rfraktur",0x211C},
    {"trademark",0x2122},{"aleph",0x2135},{"arrowleft",0x2190},{"arrowup",0x2191},{"arrowright",0x2192},{"arrowdown",0x2193},{"arrowboth",0x2194},
    {"carriagereturn",0x21B5},{"arrowdblleft",0x21D0},{"arrowdblup",0x21D1},{"arrowdblright",0x21D2},{"arrowdbldown",0x21D3},{"arrowdblboth",0x21D4},
    {"universal",0x2200},{"partialdiff",0x2202},{"existential",0x2203},{"emptyset",0x2205},{"Delta",0x2206},{"increment",0x2206},{"gradient",0x2207},
    {"element",0x2208},{"notelement",0x2209},{"suchthat",0x220B},{"product",0x220F},{"summation",0x2211},{"minus",0x2212},{"asteriskmath",0x2217},
    {"radical",0x221A},{"proportional",0x221D},{"infinity",0x221E},{"angle",0x2220},{"logicaland",0x2227},{"logicalor",0x2228},{"intersection",0x2229},
    {"union",0x222A},{"integral",0x222B},{"therefore",0x2234},{"similar",0x223C},{"congruent",0x2245},{"approxequal",0x2248},{"notequal",0x2260},
    {"equivalence",0x2261},{"lessequal",0x2264},{"greaterequal",0x2265},{"propersubset",0x2282},{"propersuperset",0x2283},{"notsubset",0x2284},
    {"reflexsubset",0x2286},{"reflexsuperset",0x2287},{"circleplus",0x2295},{"circlemultiply",0x2297},{"perpendicular",0x22A5},{"dotmath",0x22C5},
    {"integraltp",0x2320},{"integralbt",0x2321},{"angleleft",0x2329},{"angleright",0x232A},{"lozenge",0x25CA},{"spade",0x2660},{"club",0x2663},{"heart",0x2665},
    {"diamond",0x2666},{"ff",0xFB00},{"fi",0xFB01},{"fl",0xFB02},{"ffi",0xFB03},{"ffl",0xFB04},{"nbspace",0xA0},{"sfthyphen",0xAD},{"middot",0xB7},
    {"overscore",0xAF},{"onedotenleader",0x2024},{"twodotenleader",0x2025},{"figuredash",0x2012},{"quotereversed",0x201B},{"copyrightserif",0xA9},{"copyrightsans",0xA9},
    {"registerserif",0xAE},{"registersans",0xAE},{"trademarkserif",0x2122},{"trademarksans",0x2122},{"parenlefttp",0x239B},{"parenleftex",0x239C},
    {"parenleftbt",0x239D},{"parenrighttp",0x239E},{"parenrightex",0x239F},{"parenrightbt",0x23A0},{"bracketlefttp",0x23A1},{"bracketleftex",0x23A2},
    {"bracketleftbt",0x23A3},{"bracketrighttp",0x23A4},{"bracketrightex",0x23A5},{"bracketrightbt",0x23A6},{"bracelefttp",0x23A7},{"braceleftmid",0x23A8},
    {"braceleftbt",0x23A9},{"braceex",0x23AA},{"bracerighttp",0x23AB},{"bracerightmid",0x23AC},{"bracerightbt",0x23AD},{"integralex",0x23AE},{"radicalex",0x203E},
    {"arrowvertex",0x23D0},{"arrowhorizex",0x23AF},{"filledbox",0x25A0},{"H18533",0x25A0},{"H22073",0x25A1},{"triagup",0x25B2},{"triagdn",0x25BC},{"circle",0x25CB},{"H18543",0x25AA},
    {"star",0x2605},{"male",0x2642},{"female",0x2640},{"musicalnote",0x266A},{"check",0x2713},{"onethird",0x2153},{"twothirds",0x2154},{"oneeighth",0x215B},
    {"threeeighths",0x215C},{"fiveeighths",0x215D},{"seveneighths",0x215E},{"estimated",0x212E},{"numero",0x2116},{"afii61352",0x2116},{"afii61289",0x2113},{"Omegagreek",0x3A9},{"Deltagreek",0x394},{"mugreek",0x3BC},
    // clang-format on
};

typedef struct Accent {
    const char* name;
    u16 mark;
} Accent;

static const Accent accents[] = {
    {"grave", 0x300},   {"acute", 0x301},        {"circumflex", 0x302}, {"tilde", 0x303},
    {"macron", 0x304},  {"breve", 0x306},        {"dotaccent", 0x307},  {"dieresis", 0x308},
    {"ring", 0x30A},    {"hungarumlaut", 0x30B}, {"caron", 0x30C},      {"commaaccent", 0x327},
    {"cedilla", 0x327}, {"ogonek", 0x328},       {"dotbelow", 0x323},   {"dot", 0x307},
    {"tonos", 0x301}};

static const u16 standard_high[] = {
    // clang-format off
    0,0xA1,0xA2,0xA3,0x2044,0xA5,0x192,0xA7,0xA4,0x27,0x201C,0xAB,0x2039,0x203A,0xFB01,0xFB02,
    0,0x2013,0x2020,0x2021,0xB7,0,0xB6,0x2022,0x201A,0x201E,0x201D,0xBB,0x2026,0x2030,0,0xBF,
    0,0x60,0xB4,0x2C6,0x2DC,0xAF,0x2D8,0x2D9,0xA8,0,0x2DA,0xB8,0,0x2DD,0x2DB,0x2C7,
    0x2014,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
    0,0xC6,0,0xAA,0,0,0,0,0x141,0xD8,0x152,0xBA,0,0,0,0,
    0,0xE6,0,0,0,0x131,0,0,0x142,0xF8,0x153,0xDF,0,0,0,0
    // clang-format on
};
static const u16 win_c1[]   = {0x20AC, 0x2022, 0x201A, 0x192,  0x201E, 0x2026, 0x2020, 0x2021,
                               0x2C6,  0x2030, 0x160,  0x2039, 0x152,  0x2022, 0x17D,  0x2022,
                               0x2022, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
                               0x2DC,  0x2122, 0x161,  0x203A, 0x153,  0x2022, 0x17E,  0x178};
static const u16 mac_high[] = {
    // clang-format off
    0xC4,0xC5,0xC7,0xC9,0xD1,0xD6,0xDC,0xE1,0xE0,0xE2,0xE4,0xE3,0xE5,0xE7,0xE9,0xE8,
    0xEA,0xEB,0xED,0xEC,0xEE,0xEF,0xF1,0xF3,0xF2,0xF4,0xF6,0xF5,0xFA,0xF9,0xFB,0xFC,
    0x2020,0xB0,0xA2,0xA3,0xA7,0x2022,0xB6,0xDF,0xAE,0xA9,0x2122,0xB4,0xA8,0x2260,0xC6,0xD8,
    0x221E,0xB1,0x2264,0x2265,0xA5,0xB5,0x2202,0x2211,0x220F,0x3C0,0x222B,0xAA,0xBA,0x2126,0xE6,0xF8,
    0xBF,0xA1,0xAC,0x221A,0x192,0x2248,0x2206,0xAB,0xBB,0x2026,0x20,0xC0,0xC3,0xD5,0x152,0x153,
    0x2013,0x2014,0x201C,0x201D,0x2018,0x2019,0xF7,0x25CA,0xFF,0x178,0x2044,0x20AC,0x2039,0x203A,0xFB01,0xFB02,
    0x2021,0xB7,0x201A,0x201E,0x2030,0xC2,0xCA,0xC1,0xCB,0xC8,0xCD,0xCE,0xCF,0xCC,0xD3,0xD4,
    0,0xD2,0xDA,0xDB,0xD9,0x131,0x2C6,0x2DC,0xAF,0x2D8,0x2D9,0x2DA,0xB8,0x2DD,0x2DB,0x2C7
    // clang-format on
};
static const u16 symbol_low[] =
    {
        // clang-format off
    0x20,0x21,0x2200,0x23,0x2203,0x25,0x26,0x220B,0x28,0x29,0x2217,0x2B,0x2C,0x2212,0x2E,0x2F,
    0x30,0x31,0x32,0x33,0x34,0x35,0x36,0x37,0x38,0x39,0x3A,0x3B,0x3C,0x3D,0x3E,0x3F,
    0x2245,0x391,0x392,0x3A7,0x2206,0x395,0x3A6,0x393,0x397,0x399,0x3D1,0x39A,0x39B,0x39C,0x39D,0x39F,
    0x3A0,0x398,0x3A1,0x3A3,0x3A4,0x3A5,0x3C2,0x3A9,0x39E,0x3A8,0x396,0x5B,0x2234,0x5D,0x22A5,0x5F,
    0x203E,0x3B1,0x3B2,0x3C7,0x3B4,0x3B5,0x3C6,0x3B3,0x3B7,0x3B9,0x3D5,0x3BA,0x3BB,0x3BC,0x3BD,0x3BF,
    0x3C0,0x3B8,0x3C1,0x3C3,0x3C4,0x3C5,0x3D6,0x3C9,0x3BE,0x3C8,0x3B6,0x7B,0x7C,0x7D,0x223C,0
        // clang-format on
},
                 symbol_high[] = {
                     // clang-format off
    0x20AC,0x3D2,0x2032,0x2264,0x2044,0x221E,0x192,0x2663,0x2666,0x2665,0x2660,0x2194,0x2190,0x2191,0x2192,0x2193,
    0xB0,0xB1,0x2033,0x2265,0xD7,0x221D,0x2202,0x2022,0xF7,0x2260,0x2261,0x2248,0x2026,0x23D0,0x23AF,0x21B5,
    0x2135,0x2111,0x211C,0x2118,0x2297,0x2295,0x2205,0x2229,0x222A,0x2283,0x2287,0x2284,0x2282,0x2286,0x2208,0x2209,
    0x2220,0x2207,0xAE,0xA9,0x2122,0x220F,0x221A,0x22C5,0xAC,0x2227,0x2228,0x21D4,0x21D0,0x21D1,0x21D2,0x21D3,
    0x25CA,0x2329,0xAE,0xA9,0x2122,0x2211,0x239B,0x239C,0x239D,0x23A1,0x23A2,0x23A3,0x23A7,0x23A8,0x23A9,0x23AA,
    0,0x232A,0x222B,0x2320,0x23AE,0x2321,0x239E,0x239F,0x23A0,0x23A4,0x23A5,0x23A6,0x23AB,0x23AC,0x23AD,0
                     // clang-format on
};

enum { ENC_STANDARD, ENC_WIN, ENC_MAC, ENC_SYMBOL, ENC_DINGBATS, ENC_PDFDOC, ENC_COUNT };

static u16 g_encodings[ENC_COUNT][256];
static Map g_names;

/**
 * Fill in the encoding of ZapfDingbats, which is nearly in the order of Unicode.
 * @param e (u16*)
 * @return (void)
 */
static void fill_dingbats(u16* e) {
    static const u16 odd[][2] = {{0x25, 0x260E}, {0x2A, 0x261B}, {0x2B, 0x261E}, {0x48, 0x2605},
                                 {0x6C, 0x25CF}, {0x6E, 0x25A0}, {0x73, 0x25B2}, {0x74, 0x25BC},
                                 {0x75, 0x25C6}, {0x77, 0x25D7}, {0xA8, 0x2663}, {0xA9, 0x2666},
                                 {0xAA, 0x2665}, {0xAB, 0x2660}, {0xD5, 0x2192}, {0xD6, 0x2194},
                                 {0xD7, 0x2195}};
    e[0x20]                   = 0x20;
    for (int c = 0x21; c < 0x7F; c++)
        e[c] = (u16)(0x2700 + c - 0x20);
    for (int c = 0xA1; c < 0xFF; c++)
        e[c] = c == 0xF0                ? 0
               : c >= 0xAC && c <= 0xB5 ? (u16)(0x2460 + c - 0xAC)
                                        : (u16)(0x2761 + c - 0xA1);
    for (size_t i = 0; i < ARRAY_LEN(odd); i++)
        e[odd[i][0]] = odd[i][1];
}

/**
 * Fill in PDFDocEncoding, that of text strings.
 * @param e (u16*)
 * @return (void)
 */
static void fill_pdfdoc(u16* e) {
    static const u16 low[] = {0x2D8, 0x2C7, 0x2C6, 0x2D9, 0x2DD, 0x2DB, 0x2DA, 0x2DC},
                     mid[] = {0x2022, 0x2020, 0x2021, 0x2026, 0x2014, 0x2013, 0x192,
                              0x2044, 0x2039, 0x203A, 0x2212, 0x2030, 0x201E, 0x201C,
                              0x201D, 0x2018, 0x2019, 0x201A, 0x2122, 0xFB01, 0xFB02,
                              0x141,  0x152,  0x160,  0x178,  0x17D,  0x131,  0x142,
                              0x153,  0x161,  0x17E,  0,      0x20AC};
    for (int i = 0; i < 256; i++)
        e[i] = (u16)i;
    memcpy(e + 0x18, low, sizeof low);
    memcpy(e + 0x80, mid, sizeof mid);
}

/**
 * Build the tables on first use.
 * @return (void)
 */
static void build(void) {
    if (g_names.n)
        return;
    for (size_t i = 0; i < ARRAY_LEN(names); i++)
        map_set(&g_names, str_c(names[i].name), (void*)(uintptr_t)names[i].cp);
    u16(*e)[256] = g_encodings;
    for (int c = 0x20; c < 0x7F; c++)
        e[ENC_STANDARD][c] = e[ENC_WIN][c] = e[ENC_MAC][c] = (u16)c;
    e[ENC_STANDARD][0x27] = 0x2019;
    e[ENC_STANDARD][0x60] = 0x2018;
    memcpy(e[ENC_STANDARD] + 0xA0, standard_high, sizeof standard_high);
    e[ENC_WIN][0x7F] = 0x2022;
    memcpy(e[ENC_WIN] + 0x80, win_c1, sizeof win_c1);
    for (int c = 0xA0; c < 0x100; c++)
        e[ENC_WIN][c] = (u16)c;
    e[ENC_WIN][0xA0] = 0x20;
    e[ENC_WIN][0xAD] = 0x2D;
    memcpy(e[ENC_MAC] + 0x80, mac_high, sizeof mac_high);
    memcpy(e[ENC_SYMBOL] + 0x20, symbol_low, sizeof symbol_low);
    memcpy(e[ENC_SYMBOL] + 0xA0, symbol_high, sizeof symbol_high);
    fill_dingbats(e[ENC_DINGBATS]);
    fill_pdfdoc(e[ENC_PDFDOC]);
}

/**
 * Return the code points of an encoding by its name; NULL when it is unknown.
 * @param name (Str)
 * @return (const u16*)
 */
const u16* encoding_named(Str name) {
    build();
    if (str_eq(name, S("WinAnsiEncoding")))
        return g_encodings[ENC_WIN];
    if (str_eq(name, S("MacRomanEncoding")))
        return g_encodings[ENC_MAC];
    if (str_eq(name, S("StandardEncoding")))
        return g_encodings[ENC_STANDARD];
    if (str_eq(name, S("PDFDocEncoding")))
        return g_encodings[ENC_PDFDOC];
    return NULL;
}

/**
 * Return the code points of StandardEncoding.
 * @return (const u16*)
 */
const u16* encoding_standard(void) { return encoding_named(S("StandardEncoding")); }

/**
 * Return the code points of the font Symbol, or of ZapfDingbats.
 * @param dingbats (bool)
 * @return (const u16*)
 */
const u16* encoding_symbol(bool dingbats) {
    build();
    return g_encodings[dingbats ? ENC_DINGBATS : ENC_SYMBOL];
}

/**
 * Read the hexadecimal digits of names such as uni20AC. 0: something else is there.
 * @param s (Str)
 * @param most (size_t)
 * @return (u32)
 */
static u32 hex_name(Str s, size_t most) {
    u32 v = 0;
    if (s.n < 4 || s.n > most)
        return 0;
    for (size_t i = 0; i < s.n; i++) {
        if (ch_hex(s.p[i]) < 0)
            return 0;
        v = v << 4 | (u32)ch_hex(s.p[i]);
    }
    return v <= 0x10FFFF ? v : 0;
}

static const u8 dingbat_names[] = {
    1,   2,   202, 3,   4,   5,   119, 118, 117, 11,  12,  13,  14,  15,  16,  105, 17,  18,  19,
    20,  21,  22,  23,  24,  25,  26,  27,  28,  6,   7,   8,   9,   10,  29,  30,  31,  32,  33,
    34,  35,  36,  37,  38,  39,  40,  41,  42,  43,  44,  45,  46,  47,  48,  49,  50,  51,  52,
    53,  54,  55,  56,  57,  58,  59,  60,  61,  62,  63,  64,  65,  66,  67,  68,  69,  70,  71,
    72,  73,  74,  203, 75,  204, 76,  77,  78,  79,  81,  82,  83,  84,  97,  98,  99,  100, 0,
    0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
    0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   101, 102, 103, 104, 106,
    107, 108, 112, 111, 110, 109, 120, 121, 122, 123, 124, 125, 126, 127, 128, 129, 130, 131, 132,
    133, 134, 135, 136, 137, 138, 139, 140, 141, 142, 143, 144, 145, 146, 147, 148, 149, 150, 151,
    152, 153, 154, 155, 156, 157, 158, 159, 160, 161, 163, 164, 196, 165, 192, 166, 167, 168, 169,
    170, 171, 172, 173, 162, 174, 175, 176, 177, 178, 179, 193, 180, 199, 181, 200, 182, 0,   201,
    183, 184, 197, 185, 194, 198, 186, 195, 187, 188, 189, 190, 191};

/**
 * Return the character of a glyph name of ZapfDingbats, "a1" to "a204"; 0 for others.
 * @param name (Str)
 * @return (u32)
 */
static u32 dingbat_cp(Str name) {
    u32 v = 0;
    if (name.n < 2 || name.n > 4 || name.p[0] != 'a')
        return 0;
    for (size_t i = 1; i < name.n; i++) {
        if (!ch_digit(name.p[i]))
            return 0;
        v = v * 10 + (u32)(name.p[i] - '0');
    }
    for (size_t i = 0; v && i < ARRAY_LEN(dingbat_names); i++)
        if (dingbat_names[i] == v)
            return encoding_symbol(true)[33 + i];
    return 0;
}

/**
 * Return the character of a name such as afii10017: Cyrillic, in the order of Unicode.
 * @param name (Str)
 * @return (u32)
 */
static u32 cyrillic_cp(Str name) {
    if (name.n != 9 || !str_starts(name, S("afii100")))
        return 0;
    int k = (name.p[7] - '0') * 10 + name.p[8] - '0';
    if (k < 17 || k > 97)
        return 0;
    static const u8 yo[] = {23, 71};
    u32 base             = k >= 65 ? 0x430 : 0x410;
    int i                = k - (k >= 65 ? 65 : 17);
    if (k == yo[0] || k == yo[1])
        return k == yo[0] ? 0x401 : 0x451;
    return i < 33 ? base + (u32)i - (i > 6) : 0;
}

/**
 * Return the code point that a glyph name stands for; 0 when unknown.
 * @param name (Str)
 * @return (u32)
 */
u32 glyph_name_cp(Str name) {
    build();
    ptrdiff_t dot = str_find_ch(name, '.');
    if (dot > 0)
        name = str_sub(name, 0, (size_t)dot);
    if (name.n == 1 && ch_alpha(name.p[0]))
        return (u8)name.p[0];
    u32 cp = (u32)(uintptr_t)map_get(&g_names, name);
    if (cp || !name.n || (cp = dingbat_cp(name)))
        return cp;
    if (str_starts(name, S("uni")) && (cp = hex_name(str_sub(name, 3, 7), 4)))
        return cp;
    if (name.p[0] == 'u' && (cp = hex_name(str_sub(name, 1, name.n), 6)))
        return cp;
    if ((cp = cyrillic_cp(name)))
        return cp;
    for (size_t i = 0; i < ARRAY_LEN(accents); i++) {
        Str a = str_c(accents[i].name);
        if (name.n <= a.n || !str_ends(name, a))
            continue;
        u32 letter = glyph_name_cp(str_sub(name, 0, name.n - a.n)),
            whole  = letter ? uc_compose(letter, accents[i].mark) : 0;
        if (whole)
            return whole;
    }
    return 0;
}

/**
 * Return the usual name of the glyph for a code point; NULL when it has none. Valid until the
 * next call.
 * @param cp (u32)
 * @return (const char*)
 */
const char* cp_glyph_name(u32 cp) {
    static char z[64];
    for (size_t i = 0; i < ARRAY_LEN(names); i++)
        if (names[i].cp == cp)
            return names[i].name;
    if (cp < 128 && ch_alpha((int)cp)) {
        z[0] = (char)cp;
        z[1] = 0;
        return z;
    }
    u32 parts[4];
    int n = uc_decompose(cp, parts);
    if (n != 2 || parts[0] >= 128)
        return NULL;
    for (size_t i = 0; i < ARRAY_LEN(accents); i++)
        if (accents[i].mark == parts[1]) {
            snprintf(z, sizeof z, "%c%s", (char)parts[0], accents[i].name);
            return z;
        }
    return NULL;
}
