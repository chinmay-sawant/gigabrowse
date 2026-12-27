#include "genlib.h"

enum { N = 0x110000 };

typedef struct Names {
    const char* const* p;
    int n;
} Names;

#define NAMES(id, ...)                                                                             \
    static const char* const id##_LIST[] = {__VA_ARGS__};                                          \
    static const Names id                = {id##_LIST, ARRAY_LEN(id##_LIST)}

NAMES(GCB, "Other", "CR", "LF", "Control", "Extend", "ZWJ", "Regional_Indicator", "Prepend",
      "SpacingMark", "L", "V", "T", "LV", "LVT");
NAMES(WB, "Other", "CR", "LF", "Newline", "Extend", "ZWJ", "Format", "Regional_Indicator",
      "Katakana", "Hebrew_Letter", "ALetter", "Single_Quote", "Double_Quote", "MidNumLet",
      "MidLetter", "MidNum", "Numeric", "ExtendNumLet", "WSegSpace");
NAMES(LB, "AL", "BK", "CR", "LF", "NL", "SP", "ZW", "WJ", "GL", "CM", "ZWJ", "CL", "CP", "EX", "SY",
      "OP", "QU", "IS", "NS", "B2", "CB", "BA", "HH", "HY", "BB", "HL", "IN", "NU", "PR", "PO",
      "ID", "EB", "EM", "JL", "JV", "JT", "H2", "H3", "CJ", "AP", "AK", "AS", "VF", "VI", "RI");
NAMES(BIDI, "L", "R", "AL", "EN", "ES", "ET", "AN", "CS", "NSM", "BN", "B", "S", "WS", "ON", "LRE",
      "LRO", "RLE", "RLO", "PDF", "LRI", "RLI", "FSI", "PDI");
NAMES(GC, "Cn", "Lu", "Ll", "Lt", "Lm", "Lo", "Mn", "Mc", "Me", "Nd", "Nl", "No", "Pc", "Pd", "Ps",
      "Pe", "Pi", "Pf", "Po", "Sm", "Sc", "Sk", "So", "Zs", "Zl", "Zp", "Cc", "Cf", "Cs", "Co");
NAMES(JT, "U", "C", "D", "R", "L", "T");
NAMES(EAW, "N", "A", "H", "W", "F", "Na");
NAMES(INCB, "None", "Consonant", "Linker", "Extend");
NAMES(HST, "NA", "L", "V", "T", "LV", "LVT");
NAMES(CORE, "Alphabetic", "Case_Ignorable", "Cased", "Changes_When_Casefolded",
      "Changes_When_Casemapped", "Changes_When_Lowercased", "Changes_When_Titlecased",
      "Changes_When_Uppercased", "Default_Ignorable_Code_Point", "Grapheme_Base", "Grapheme_Extend",
      "ID_Continue", "ID_Start", "Lowercase", "Math", "Uppercase", "XID_Continue", "XID_Start");
NAMES(PROPLIST, "ASCII_Hex_Digit", "Bidi_Control", "Dash", "Deprecated", "Diacritic", "Extender",
      "Hex_Digit", "IDS_Binary_Operator", "IDS_Trinary_Operator", "Ideographic", "Join_Control",
      "Logical_Order_Exception", "Noncharacter_Code_Point", "Pattern_Syntax", "Pattern_White_Space",
      "Quotation_Mark", "Radical", "Regional_Indicator", "Sentence_Terminal", "Soft_Dotted",
      "Terminal_Punctuation", "Unified_Ideograph", "Variation_Selector", "White_Space");
NAMES(EMOJI, "Emoji", "Emoji_Component", "Emoji_Modifier", "Emoji_Modifier_Base",
      "Emoji_Presentation", "Extended_Pictographic");
NAMES(NFKC_CF, "Changes_When_NFKC_Casefolded");
NAMES(EXCLUSION, "Full_Composition_Exclusion");
NAMES(QC, "NFC_QC", "NFKC_QC");
NAMES(STRING_PROPS, "Basic_Emoji", "Emoji_Keycap_Sequence", "RGI_Emoji_Modifier_Sequence",
      "RGI_Emoji_Flag_Sequence", "RGI_Emoji_Tag_Sequence", "RGI_Emoji_ZWJ_Sequence");
static const char* const GC_GROUPS[][9] = {
    {"LC", "Lu", "Ll", "Lt"},
    {"L", "Lu", "Ll", "Lt", "Lm", "Lo"},
    {"M", "Mn", "Mc", "Me"},
    {"N", "Nd", "Nl", "No"},
    {"P", "Pc", "Pd", "Ps", "Pe", "Pi", "Pf", "Po"},
    {"S", "Sm", "Sc", "Sk", "So"},
    {"Z", "Zs", "Zl", "Zp"},
    {"C", "Cc", "Cf", "Cs", "Co", "Cn"},
};

static const char* ucd_dir;
static Arena arena;

/**
 * Return the index of s among the names, or -1.
 * @param names (Names)
 * @param s (Str)
 * @return (int)
 */
static int name_index(Names names, Str s) {
    for (int i = 0; i < names.n; i++)
        if (str_eq(s, str_c(names.p[i])))
            return i;
    return -1;
}

/**
 * Return the index of s among the names; panics when it is unknown.
 * @param names (Names)
 * @param s (Str)
 * @return (int)
 */
static int need_index(Names names, Str s) {
    int i = name_index(names, s);
    if (i < 0)
        panic("unknown value %.*s", STR_ARG(s));
    return i;
}

/**
 * Read a file of the UCD directory for ucd_next; panics when it is missing.
 * @param file (const char*)
 * @return (Split)
 */
static Split ucd_open(const char* file) {
    return gen_split(gen_read(arena_printf(&arena, "%s/%s", ucd_dir, file).p));
}

typedef u8* Set;

/**
 * Return an empty set of code points, for free().
 * @return (Set)
 */
static Set set_new(void) { return xcalloc(N / 8, 1); }

/**
 * Add the code points lo to hi.
 * @param s (Set)
 * @param lo (u32)
 * @param hi (u32)
 * @return (void)
 */
static void set_add(Set s, u32 lo, u32 hi) {
    for (u32 c = lo; c <= hi; c++)
        s[c >> 3] |= (u8)(1 << (c & 7));
}

/**
 * Tell whether a set holds a code point.
 * @param s (const u8*)
 * @param c (u32)
 * @return (bool)
 */
static bool set_has(const u8* s, u32 c) { return s[c >> 3] >> (c & 7) & 1; }

/**
 * Read a value per code point; those the file does not list keep 0.
 * @param file (const char*)
 * @param names (Names)
 * @param field (int)
 * @param only (const char*)
 * @return (u8*)
 */
static u8* load(const char* file, Names names, int field, const char* only) {
    u8* out = xcalloc(N, 1);
    Split s = ucd_open(file);
    for (UcdRow r; ucd_next(&s, &r);) {
        if (only && !str_eq(r.f[1], str_c(only)))
            continue;
        u32 lo, hi;
        ucd_range(r.f[0], &lo, &hi);
        memset(out + lo, need_index(names, r.f[field]), hi - lo + 1);
    }
    return out;
}

/**
 * Read a set per name, of the code points for which the file lists that binary property.
 * @param file (const char*)
 * @param names (Names)
 * @param nfields (int)
 * @return (Set*)
 */
static Set* load_sets(const char* file, Names names, int nfields) {
    Set* out = xcalloc((size_t)names.n, sizeof *out);
    Split s  = ucd_open(file);
    for (UcdRow r; ucd_next(&s, &r);) {
        int i = r.n == nfields ? name_index(names, r.f[1]) : -1;
        if (i < 0)
            continue;
        u32 lo, hi;
        ucd_range(r.f[0], &lo, &hi);
        if (!out[i])
            out[i] = set_new();
        set_add(out[i], lo, hi);
    }
    for (int i = 0; i < names.n; i++)
        if (!out[i])
            panic("%s lacks %s", file, names.p[i]);
    return out;
}

/**
 * Read values as written in the file. "# @missing: lo..hi; value" comments give defaults for
 * blocks, later ones overriding earlier ones.
 * @param file (const char*)
 * @return (Str*)
 */
static Str* load_raw(const char* file) {
    Str* out = xcalloc(N, sizeof *out);
    Split s  = ucd_open(file);
    for (Str l; gen_line(&s, &l);) {
        const Str TAG = S("# @missing: ");
        if (!str_starts(l, TAG))
            continue;
        l              = str_sub(l, TAG.n, l.n);
        ptrdiff_t semi = str_find_ch(l, ';');
        if (semi < 0)
            panic("bad @missing line in %s", file);
        u32 lo, hi;
        ucd_range(str_sub(l, 0, (size_t)semi), &lo, &hi);
        l        = str_trim(str_sub(l, (size_t)semi + 1, l.n));
        size_t n = 0;
        while (n < l.n && gen_word_ch(l.p[n]))
            n++;
        for (u32 c = lo; c <= hi; c++)
            out[c] = str_n(l.p, n);
    }
    s = ucd_open(file);
    for (UcdRow r; ucd_next(&s, &r);) {
        u32 lo, hi;
        ucd_range(r.f[0], &lo, &hi);
        for (u32 c = lo; c <= hi; c++)
            out[c] = r.f[1];
    }
    return out;
}

static Buf c_out, header;
static size_t total;
typedef VEC(u32) U32s;

/**
 * Return the bytes the largest value needs: 1, 2 or 4.
 * @param v (const u32*)
 * @param n (size_t)
 * @return (int)
 */
static int width(const u32* v, size_t n) {
    u32 m = 0;
    for (size_t i = 0; i < n; i++)
        m = MAX(m, v[i]);
    return m < 256 ? 1 : m < 65536 ? 2 : 4;
}

/**
 * Return the C type for elements of 1, 2 or 4 bytes.
 * @param bytes (int)
 * @return (const char*)
 */
static const char* type_name(int bytes) { return bytes == 1 ? "u8" : bytes == 2 ? "u16" : "u32"; }

/**
 * Write an array and return its element type; bytes 0: as narrow as the values allow.
 * @param name (const char*)
 * @param v (const u32*)
 * @param n (size_t)
 * @param bytes (int)
 * @return (const char*)
 */
static const char* put_array(const char* name, const u32* v, size_t n, int bytes) {
    if (!bytes)
        bytes = width(v, n);
    if (!n)
        panic("%s is empty", name);
    total += n * (size_t)bytes;
    buf_printf(&c_out, "const %s %s[%zu] = {\n", type_name(bytes), name, n);
    GenWrap w = {.out = &c_out, .width = 180};
    for (size_t i = 0; i < n; i++)
        gen_wrapf(&w, "%u,", v[i]);
    gen_wrap_end(&w);
    buf_puts(&c_out, S("};\n"));
    return type_name(bytes);
}

/**
 * Split v into blocks of 1 << shift, append the distinct ones to data and the number of each to
 * index.
 * @param v (const u32*)
 * @param n (size_t)
 * @param shift (int)
 * @param index (U32s*)
 * @param data (U32s*)
 * @return (void)
 */
static void dedupe(const u32* v, size_t n, int shift, U32s* index, U32s* data) {
    Map seen   = {0};
    size_t len = (size_t)1 << shift, count = 0;
    for (size_t i = 0; i < n; i += len) {
        size_t m  = MIN(len, n - i);
        Str key   = str_n((const char*)(v + i), m * sizeof *v);
        size_t id = (size_t)map_get(&seen, key);
        if (!id) {
            map_set(&seen, key, (void*)(id = ++count));
            for (size_t k = 0; k < m; k++)
                vec_push(data, v[i + k]);
        }
        vec_push(index, (u32)id - 1);
    }
    map_free(&seen);
}

/**
 * Two-level lookup, with the shifts that give the smallest tables:
 * name##_data[name##_mid[name##_top[cp >> ..] << .. | middle bits] << shift | low bits].
 * @param name (const char*)
 * @param vals (const u32*)
 * @return (void)
 */
static void put_trie(const char* name, const u32* vals) {
    struct {
        U32s part[3];
        int shift, s2;
        size_t size;
    } best = {.size = SIZE_MAX};

    for (int shift = 4; shift < 9; shift++) {
        U32s index = {0}, data = {0};
        dedupe(vals, N, shift, &index, &data);
        size_t data_size = data.n * (size_t)width(data.p, data.n);
        bool data_used   = false;

        for (int s2 = 3; s2 < 8; s2++) {
            U32s top = {0}, mid = {0};
            dedupe(index.p, index.n, s2, &top, &mid);
            size_t size = top.n * (size_t)width(top.p, top.n) +
                          mid.n * (size_t)width(mid.p, mid.n) + data_size;
            if (size < best.size) {
                best.size    = size;
                best.shift   = shift;
                best.s2      = s2;
                best.part[0] = top;
                best.part[1] = mid;
                best.part[2] = data;
                data_used    = true;
            } else {
                vec_free(&top);
                vec_free(&mid);
            }
        }
        vec_free(&index);
        if (!data_used)
            vec_free(&data);
    }
    static const char* const PART[] = {"top", "mid", "data"};
    const char* type[3];
    for (int i = 0; i < 3; i++)
        type[i] = put_array(arena_printf(&arena, "uc_%s_%s", name, PART[i]).p, best.part[i].p,
                            best.part[i].n, 0);
    for (int i = 0; i < 3; i++)
        buf_printf(&header, "extern const %s uc_%s_%s[];\n", type[i], name, PART[i]);
    buf_printf(&header,
               "static inline u32 uc_%s_get(u32 c) {\n"
               "    return uc_%s_data[(u32)uc_%s_mid[(u32)uc_%s_top[c >> %d] << %d | (c >> %d & "
               "%d)] << %d | (c & %d)];\n}\n",
               name, name, name, name, best.shift + best.s2, best.s2, best.shift,
               (1 << best.s2) - 1, best.shift, (1 << best.shift) - 1);
}

typedef void PutRec(const void* rec);

/**
 * Write a record per code point as an array of distinct records behind a trie.
 * @param name (const char*)
 * @param type (const char*)
 * @param recs (const void*)
 * @param size (size_t)
 * @param put (PutRec*)
 * @return (void)
 */
static void put_records(const char* name, const char* type, const void* recs, size_t size,
                        PutRec* put) {
    Map seen              = {0};
    VEC(const char*) uniq = {0};
    u32* ids              = xmalloc(N * sizeof *ids);
    const char* r         = recs;
    for (u32 c = 0; c < N; c++, r += size) {
        if (c && !memcmp(r, r - size, size)) {
            ids[c] = ids[c - 1];
            continue;
        }
        size_t id = (size_t)map_get(&seen, str_n(r, size));
        if (!id) {
            vec_push(&uniq, r);
            map_set(&seen, str_n(r, size), (void*)(id = uniq.n));
        }
        ids[c] = (u32)id - 1;
    }
    put_trie(name, ids);
    buf_printf(&c_out, "const %s uc_%s_rec[%zu] = {\n", type, name, uniq.n);
    for (size_t i = 0; i < uniq.n; i++)
        put(uniq.p[i]);
    buf_puts(&c_out, S("};\n"));
    buf_printf(&header, "extern const %s uc_%s_rec[%zu];\n", type, name, uniq.n);
    total += uniq.n * 8;
    map_free(&seen);
    free(ids);
}

/**
 * Write the names as an enum with this prefix to the header.
 * @param prefix (const char*)
 * @param names (Names)
 * @return (void)
 */
static void put_enum(const char* prefix, Names names) {
    buf_puts(&header, S("enum { "));
    for (int i = 0; i < names.n; i++)
        buf_printf(&header, "%s%s_%s", i ? ", " : "", prefix, names.p[i]);
    buf_puts(&header, S(" };\n"));
}

typedef struct Pool {
    U32s data;
    Map seen;
} Pool;

/**
 * Return the offset of a sequence in the pool, added unless an equal one was before.
 * @param p (Pool*)
 * @param seq (const u32*)
 * @param n (size_t)
 * @return (u32)
 */
static u32 pool_add(Pool* p, const u32* seq, size_t n) {
    Str key   = str_n(n ? (const char*)seq : "", n * sizeof *seq);
    size_t at = (size_t)map_get(&p->seen, key);
    if (!at) {
        map_set(&p->seen, key, (void*)(at = p->data.n + 1));
        for (size_t i = 0; i < n; i++)
            vec_push(&p->data, seq[i]);
    }
    return (u32)at - 1;
}

/**
 * Add a sequence of code points as UTF-16 and return its offset; units: its length.
 * @param p (Pool*)
 * @param seq (const u32*)
 * @param n (int)
 * @param units (u32*)
 * @return (u32)
 */
static u32 pool_add16(Pool* p, const u32* seq, int n, u32* units) {
    u32 u[128];
    int k = 0;
    for (int i = 0; i < n; i++) {
        if (k > 126)
            panic("sequence too long");
        if (seq[i] < 0x10000)
            u[k++] = seq[i];
        else {
            u[k++] = 0xD800 + ((seq[i] - 0x10000) >> 10);
            u[k++] = 0xDC00 + (seq[i] & 0x3FF);
        }
    }
    *units = (u32)k;
    return pool_add(p, u, (size_t)k);
}

enum { MAX_DECOMP = 20 };

typedef struct Decomp {
    u8 n;
    bool compat;
    u32 cp[MAX_DECOMP];
} Decomp;

static u8 *gc, *ccc;
static u32 *upper, *lower, *title;
static Decomp** decomp;
static Set mirrored;

/**
 * Read UnicodeData.txt: categories, classes, simple case maps, decompositions.
 * @return (void)
 */
static void load_unicode_data(void) {
    gc           = xcalloc(N, 1);
    ccc          = xcalloc(N, 1);
    u32** maps[] = {&upper, &lower, &title};
    for (int i = 0; i < 3; i++) {
        *maps[i] = xmalloc(N * sizeof(u32));
        for (u32 c = 0; c < N; c++)
            (*maps[i])[c] = c;
    }
    decomp    = xcalloc(N, sizeof *decomp);
    mirrored  = set_new();
    Split s   = ucd_open("UnicodeData.txt");
    u32 first = N;
    for (UcdRow r; ucd_next(&s, &r);) {
        if (r.n != 15)
            panic("UnicodeData.txt: %d fields", r.n);
        u32 last = gen_hex(r.f[0]);
        if (str_ends(r.f[1], S("First>"))) {
            first = last;
            continue;
        }
        for (u32 c = MIN(first, last); c <= last; c++) {
            gc[c]  = (u8)need_index(GC, r.f[2]);
            ccc[c] = (u8)gen_int(r.f[3]);
            if (r.f[12].n)
                upper[c] = gen_hex(r.f[12]);
            if (r.f[13].n)
                lower[c] = gen_hex(r.f[13]);
            title[c] = r.f[14].n ? gen_hex(r.f[14]) : upper[c];
            if (str_eq(r.f[9], S("Y")))
                set_add(mirrored, c, c);
            Str d = r.f[5];
            if (!d.n)
                continue;
            Decomp* dc = decomp[c] = arena_new(&arena, Decomp);
            if (d.p[0] == '<') {
                dc->compat = true;
                d          = str_sub(d, (size_t)str_find_ch(d, ' '), d.n);
            }
            dc->n = (u8)ucd_seq(d, dc->cp, MAX_DECOMP);
        }
        first = N;
    }
}

/**
 * Append the full decomposition of c, canonical or compatibility, to out[64].
 * @param c (u32)
 * @param compat (bool)
 * @param out (u32*)
 * @param n (int*)
 * @return (void)
 */
static void decompose(u32 c, bool compat, u32* out, int* n) {
    const Decomp* d = decomp[c];
    if (!d || (d->compat && !compat)) {
        if (*n == 64)
            panic("decomposition too long");
        out[(*n)++] = c;
        return;
    }
    for (int i = 0; i < d->n; i++)
        decompose(d->cp[i], compat, out, n);
}

static Set *core, *proplist, *emoji;

typedef struct CharRec {
    u16 flags;
    u8 gcb, wb, lb, bidi, gc, jt;
} CharRec;

/**
 * Write one UcChar record.
 * @param p (const void*)
 * @return (void)
 */
static void put_char(const void* p) {
    const CharRec* r = p;
    buf_printf(&c_out, "{%d,GCB_%s,WB_%s,LB_%s,BC_%s,GC_%s,JT_%s},\n", r->flags, GCB.p[r->gcb],
               WB.p[r->wb], LB.p[r->lb], BIDI.p[r->bidi], GC.p[r->gc], JT.p[r->jt]);
}

/**
 * Return the LB class index of a property value, with rule LB1 applied except for CJ.
 * @param v (Str)
 * @param c (u32)
 * @return (u8)
 */
static u8 line_break(Str v, u32 c) {
    if (str_eq(v, S("AI")) || str_eq(v, S("SG")) || str_eq(v, S("XX")) || str_eq(v, S("Unknown")))
        v = S("AL");
    if (str_eq(v, S("SA")))
        v = !strcmp(GC.p[gc[c]], "Mn") || !strcmp(GC.p[gc[c]], "Mc") ? S("CM") : S("AL");
    return (u8)need_index(LB, v);
}

/**
 * Return the index of a Bidi_Class value, given by its short or its long name.
 * @param v (Str)
 * @return (u8)
 */
static u8 bidi_class(Str v) {
    static const char* const LONG[][2] = {{"Left_To_Right", "L"},
                                          {"Right_To_Left", "R"},
                                          {"Arabic_Letter", "AL"},
                                          {"European_Terminator", "ET"},
                                          {"Boundary_Neutral", "BN"}};
    for (size_t i = 0; i < ARRAY_LEN(LONG); i++)
        if (str_eq(v, str_c(LONG[i][0])))
            v = str_c(LONG[i][1]);
    return (u8)need_index(BIDI, v);
}

/**
 * Write the enums, the flags and the UcChar records.
 * @return (void)
 */
static void char_records(void) {
    static const char* const FLAGS[] = {
        "ID_START",        "ID_CONTINUE", "WHITE_SPACE",    "EMOJI_PRES",  "PICTOGRAPHIC",
        "INCB_CONSONANT",  "INCB_LINKER", "INCB_EXTEND",    "WIDE",        "EAST_ASIAN",
        "PICT_UNASSIGNED", "CASED",       "CASE_IGNORABLE", "SOFT_DOTTED", "DEFAULT_IGNORABLE"};
    put_enum("GCB", GCB);
    put_enum("WB", WB);
    put_enum("LB", LB);
    put_enum("BC", BIDI);
    put_enum("GC", GC);
    put_enum("JT", JT);
    for (size_t i = 0; i < ARRAY_LEN(FLAGS); i++)
        buf_printf(&header, "#define UCF_%s %uu\n", FLAGS[i], 1u << i);

    u8 *gcb  = load("auxiliary/GraphemeBreakProperty.txt", GCB, 1, NULL),
       *wb   = load("auxiliary/WordBreakProperty.txt", WB, 1, NULL);
    u8 *eaw  = load("EastAsianWidth.txt", EAW, 1, NULL),
       *jt   = load("extracted/DerivedJoiningType.txt", JT, 1, NULL);
    u8* incb = load("DerivedCoreProperties.txt", INCB, 2, "InCB");
    Str *lb = load_raw("LineBreak.txt"), *bidi = load_raw("extracted/DerivedBidiClass.txt");
    const u8* pict                   = emoji[need_index(EMOJI, S("Extended_Pictographic"))];
    const u8* sets[ARRAY_LEN(FLAGS)] = {
        [0]  = core[need_index(CORE, S("ID_Start"))],
        [1]  = core[need_index(CORE, S("ID_Continue"))],
        [2]  = proplist[need_index(PROPLIST, S("White_Space"))],
        [3]  = emoji[need_index(EMOJI, S("Emoji_Presentation"))],
        [4]  = pict,
        [11] = core[need_index(CORE, S("Cased"))],
        [12] = core[need_index(CORE, S("Case_Ignorable"))],
        [13] = proplist[need_index(PROPLIST, S("Soft_Dotted"))],
        [14] = core[need_index(CORE, S("Default_Ignorable_Code_Point"))]};
    CharRec* recs = xcalloc(N, sizeof *recs);
    for (u32 c = 0; c < N; c++) {
        const char* w = EAW.p[eaw[c]];
        bool wide     = !strcmp(w, "W") || !strcmp(w, "F");
        u32 f         = (u32)wide << 8 | (u32)(wide || !strcmp(w, "H")) << 9 |
                (u32)(set_has(pict, c) && !gc[c]) << 10;
        if (incb[c])
            f |= 1u << (4 + incb[c]);
        for (size_t i = 0; i < ARRAY_LEN(sets); i++)
            if (sets[i])
                f |= (u32)set_has(sets[i], c) << i;
        recs[c] = (CharRec){(u16)f, gcb[c], wb[c], line_break(lb[c], c), bidi_class(bidi[c]),
                            gc[c],  jt[c]};
    }
    put_records("char", "UcChar", recs, sizeof *recs, put_char);
}

typedef struct CaseRec {
    i32 upper, lower, title, fold, special;
} CaseRec;

/**
 * Write one UcCaseRec record.
 * @param p (const void*)
 * @return (void)
 */
static void put_case(const void* p) {
    const CaseRec* r = p;
    buf_printf(&c_out, "{%d,%d,%d,%d,%d},\n", r->upper, r->lower, r->title, r->fold, r->special);
}

typedef struct Special {
    u32 c;
    u32 seq[3][8];
    int n[3];
} Special;

/**
 * Order records that start with a code point, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_code(const void* a, const void* b) {
    u32 x = *(const u32*)a, y = *(const u32*)b;
    return (x > y) - (x < y);
}

/**
 * Write the case mapping records and the special casing table.
 * @return (void)
 */
static void case_records(void) {
    CaseRec* recs = xcalloc(N, sizeof *recs);
    for (u32 c = 0; c < N; c++)
        recs[c] = (CaseRec){(i32)(upper[c] - c), (i32)(lower[c] - c), (i32)(title[c] - c), 0, 0};
    Split s = ucd_open("CaseFolding.txt");
    for (UcdRow r; ucd_next(&s, &r);) {
        u32 c = gen_hex(r.f[0]);
        if (str_eq(r.f[1], S("C")) || str_eq(r.f[1], S("S")))
            recs[c].fold = (i32)(gen_hex(r.f[2]) - c);
    }
    VEC(Special) special = {0};
    s                    = ucd_open("SpecialCasing.txt");
    for (UcdRow r; ucd_next(&s, &r);) {
        if (r.n != 5)
            continue;
        Special sp = {.c = gen_hex(r.f[0])};
        for (int i = 0; i < 3; i++)
            sp.n[i] = ucd_seq(r.f[3 - i], sp.seq[i], ARRAY_LEN(sp.seq[i]));
        vec_push(&special, sp);
    }
    qsort(special.p, special.n, sizeof *special.p, by_code);
    for (size_t i = 0; i < special.n; i++)
        recs[special.p[i].c].special = (i32)i + 1;
    put_records("case", "UcCaseRec", recs, sizeof *recs, put_case);

    Pool pool = {0};
    Buf rows  = {0};
    for (size_t i = 0; i < special.n; i++) {
        u32 at[3], n[3];
        for (int k = 0; k < 3; k++)
            at[k] = pool_add16(&pool, special.p[i].seq[k], special.p[i].n[k], &n[k]);
        buf_printf(&rows, "{{%u,%u},{%u,%u},{%u,%u}},\n", at[0], n[0], at[1], n[1], at[2], n[2]);
    }
    put_array("uc_special_units", pool.data.p, pool.data.n, 2);
    buf_printf(&c_out, "const UcSpecialCase uc_special_case[%zu] = {\n{{0,0},{0,0},{0,0}},\n",
               special.n + 1);
    buf_puts(&c_out, buf_str(&rows));
    buf_puts(&c_out, S("};\n"));
}

typedef struct NormRec {
    u32 canon, compat, ccc, ncanon, ncompat, not_nfc;
} NormRec;

/**
 * Write one UcNormRec record.
 * @param p (const void*)
 * @return (void)
 */
static void put_norm(const void* p) {
    const NormRec* r = p;
    buf_printf(&c_out, "{%u,%u,%u,%u,%u,%u},\n", r->canon, r->compat, r->ccc, r->ncanon, r->ncompat,
               r->not_nfc);
}

typedef struct Triple {
    u32 a, b, c;
} Triple;

/**
 * Order triples by their three numbers, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_triple(const void* a, const void* b) {
    const Triple *x = a, *y = b;
    return x->a != y->a   ? (x->a > y->a) - (x->a < y->a)
           : x->b != y->b ? (x->b > y->b) - (x->b < y->b)
                          : (x->c > y->c) - (x->c < y->c);
}

/**
 * Write the decompositions, the normalization records and the pairs that compose.
 * @return (void)
 */
static void norm_records(void) {
    u8* hst            = load("HangulSyllableType.txt", HST, 1, NULL);
    Set excluded       = load_sets("DerivedNormalizationProps.txt", EXCLUSION, 2)[0],
        *qc            = load_sets("DerivedNormalizationProps.txt", QC, 3);
    int first_syllable = need_index(HST, S("LV"));
    NormRec* recs      = xcalloc(N, sizeof *recs);
    Pool pool          = {0};
    VEC(Triple) pairs  = {0};
    for (u32 c = 0; c < N; c++) {
        NormRec* r      = &recs[c];
        const Decomp* d = decomp[c];
        r->ccc          = ccc[c];
        if (d && !d->compat && d->n == 2 && !set_has(excluded, c))
            vec_push(&pairs, (Triple){d->cp[0], d->cp[1], c});
        if (hst[c] >= first_syllable)
            continue;
        for (int compat = 0; compat < 2; compat++) {
            u32 seq[64], units;
            int n = 0;
            decompose(c, compat, seq, &n);
            if (n == 1 && seq[0] == c)
                continue;
            u32 at = pool_add16(&pool, seq, n, &units);
            if (compat) {
                r->compat  = at;
                r->ncompat = units;
            } else {
                r->canon  = at;
                r->ncanon = units;
            }
        }
        r->not_nfc = (u32)set_has(qc[0], c) | (u32)set_has(qc[1], c) << 1;
    }
    put_records("norm", "UcNormRec", recs, sizeof *recs, put_norm);
    put_array("uc_decomp_units", pool.data.p, pool.data.n, 2);
    qsort(pairs.p, pairs.n, sizeof *pairs.p, by_triple);
    buf_printf(&c_out, "const UcTriple uc_compositions[%zu] = {\n", pairs.n);
    for (size_t i = 0; i < pairs.n; i++)
        buf_printf(&c_out, "{%u,%u,%u},\n", pairs.p[i].a, pairs.p[i].b, pairs.p[i].c);
    buf_puts(&c_out, S("};\n"));
    buf_printf(&header, "extern const UcTriple uc_compositions[%zu];\n", pairs.n);
    total += pairs.n * 12;
}

/**
 * Write the tables of mirrored characters and of paired brackets.
 * @return (void)
 */
static void bidi_pairs(void) {
    VEC(Triple) mirror = {0}, brackets = {0};
    Split s = ucd_open("BidiMirroring.txt");
    for (UcdRow r; ucd_next(&s, &r);)
        vec_push(&mirror, (Triple){gen_hex(r.f[0]), gen_hex(r.f[1]), 0});
    qsort(mirror.p, mirror.n, sizeof *mirror.p, by_triple);
    U32s flat = {0};
    for (size_t i = 0; i < mirror.n; i++) {
        vec_push(&flat, mirror.p[i].a);
        vec_push(&flat, mirror.p[i].b);
    }
    put_array("uc_mirror_pairs", flat.p, flat.n, 4);
    buf_printf(&header, "extern const u32 uc_mirror_pairs[%zu];\n", flat.n);

    s = ucd_open("BidiBrackets.txt");
    for (UcdRow r; ucd_next(&s, &r);) {
        bool opens = str_eq(r.f[2], S("o"));
        if (opens || str_eq(r.f[2], S("c")))
            vec_push(&brackets, (Triple){gen_hex(r.f[0]), gen_hex(r.f[1]), opens});
    }
    qsort(brackets.p, brackets.n, sizeof *brackets.p, by_triple);
    buf_printf(&c_out, "const UcTriple uc_brackets[%zu] = {", brackets.n);
    for (size_t i = 0; i < brackets.n; i++)
        buf_printf(&c_out, "{%u,%u,%u},", brackets.p[i].a, brackets.p[i].b, brackets.p[i].c);
    buf_puts(&c_out, S("};\n"));
    buf_printf(&header, "extern const UcTriple uc_brackets[%zu];\n", brackets.n);
}

typedef VEC(UcdRow) Rows;

typedef struct Prop {
    Str name;
    u32 off, n;
} Prop;

typedef VEC(Prop) Props;

/**
 * Order properties by name, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_name(const void* a, const void* b) {
    return str_cmp(((const Prop*)a)->name, ((const Prop*)b)->name);
}

/**
 * Return the last row of the alias list that names s in a field from `from` on, or NULL.
 * @param rows (const Rows*)
 * @param from (int)
 * @param s (Str)
 * @return (const UcdRow*)
 */
static const UcdRow* alias_row(const Rows* rows, int from, Str s) {
    for (size_t i = rows->n; i--;)
        for (int k = from; k < rows->p[i].n; k++)
            if (str_eq(rows->p[i].f[k], s))
                return &rows->p[i];
    return NULL;
}

static Pool ranges;

/**
 * Add an entry for each distinct name in names, all with the ranges of set (NULL: empty).
 * @param out (Props*)
 * @param set (const u8*)
 * @param names (const Str*)
 * @param n (int)
 * @return (void)
 */
static void add_prop(Props* out, const u8* set, const Str* names, int n) {
    U32s r = {0};
    for (u32 c = 0; set && c < N; c++) {
        if (!set_has(set, c))
            continue;
        vec_push(&r, c);
        while (c + 1 < N && set_has(set, c + 1))
            c++;
        vec_push(&r, c);
    }
    u32 off = pool_add(&ranges, r.p, r.n);
    for (int i = 0; i < n; i++) {
        bool dup = false;
        for (int k = 0; k < i; k++)
            dup |= str_eq(names[k], names[i]);
        if (!dup)
            vec_push(out, (Prop){names[i], off, (u32)r.n / 2});
    }
    vec_free(&r);
}

/**
 * Write a table of property names, sorted for a binary search.
 * @param table (const char*)
 * @param v (Props*)
 * @return (void)
 */
static void put_props(const char* table, Props* v) {
    qsort(v->p, v->n, sizeof *v->p, by_name);
    buf_printf(&c_out, "const UcPropName uc_prop_%s[%zu] = {\n", table, v->n);
    for (size_t i = 0; i < v->n; i++)
        buf_printf(&c_out, "{\"%.*s\",%u,%u},\n", STR_ARG(v->p[i].name), v->p[i].off, v->p[i].n);
    buf_puts(&c_out, S("};\n"));
    buf_printf(&header, "extern const UcPropName uc_prop_%s[%zu];\n", table, v->n);
    total += v->n * 16;
}

/**
 * Add a binary property under all its aliases.
 * @param out (Props*)
 * @param names (const Rows*)
 * @param name (const char*)
 * @param set (const u8*)
 * @return (void)
 */
static void add_binary(Props* out, const Rows* names, const char* name, const u8* set) {
    Str self          = str_c(name);
    const UcdRow* row = alias_row(names, 0, self);
    add_prop(out, set, row ? row->f : &self, row ? row->n : 1);
}

/**
 * Return the position of a script in the alias list by its long name; panics when unknown.
 * @param scripts (const Rows*)
 * @param name (Str)
 * @return (size_t)
 */
static size_t script_index(const Rows* scripts, Str name) {
    const UcdRow* row = alias_row(scripts, 1, name);
    if (!row)
        panic("unknown script %.*s", STR_ARG(name));
    return (size_t)(row - scripts->p);
}

/**
 * Return the Script of every code point, numbered as in the alias list; unknown where none is set.
 * @param scripts (const Rows*)
 * @param unknown (size_t)
 * @return (u8*)
 */
static u8* load_scripts(const Rows* scripts, size_t unknown) {
    u8* sc = xmalloc(N);
    memset(sc, (int)unknown, N);
    Split s = ucd_open("Scripts.txt");
    for (UcdRow r; ucd_next(&s, &r);) {
        u32 lo, hi;
        ucd_range(r.f[0], &lo, &hi);
        memset(sc + lo, (int)script_index(scripts, r.f[1]), hi - lo + 1);
    }
    return sc;
}

/**
 * Build the sets of code points of every script for Script and for Script_Extensions.
 * @param scripts (const Rows*)
 * @param sc (const u8*)
 * @param sc_sets (Set*)
 * @param scx_sets (Set*)
 * @return (void)
 */
static void script_sets(const Rows* scripts, const u8* sc, Set* sc_sets, Set* scx_sets) {
    for (size_t i = 0; i < scripts->n; i++) {
        sc_sets[i]  = set_new();
        scx_sets[i] = set_new();
    }
    Set extended = set_new();
    Split s      = ucd_open("ScriptExtensions.txt");
    for (UcdRow r; ucd_next(&s, &r);) {
        u32 lo, hi;
        ucd_range(r.f[0], &lo, &hi);
        set_add(extended, lo, hi);
        Split list = gen_split(r.f[1]);
        for (Str w; gen_next(&list, ' ', &w);)
            set_add(scx_sets[script_index(scripts, w)], lo, hi);
    }
    for (u32 c = 0; c < N; c++) {
        set_add(sc_sets[sc[c]], c, c);
        if (!set_has(extended, c))
            set_add(scx_sets[sc[c]], c, c);
    }
}

/**
 * Write the table of scripts by code point and the four-letter tag of each of its values.
 * Only the scripts in use count, sorted, with slot 0 for Unknown, the most common value.
 * @param scripts (const Rows*)
 * @param unknown (size_t)
 * @param sc (const u8*)
 * @return (void)
 */
static void put_scripts(const Rows* scripts, size_t unknown, const u8* sc) {
    bool used[256] = {0};
    for (u32 c = 0; c < N; c++)
        used[sc[c]] = true;
    StrVec tags = {0};
    for (size_t i = 0; i < scripts->n; i++)
        if (used[i] && i != unknown)
            vec_push(&tags, scripts->p[i].f[1]);
    gen_sort(&tags);
    vec_insert(&tags, 0, scripts->p[unknown].f[1]);
    u32 slot[256] = {0}, *vals = xmalloc(N * sizeof *vals), *codes = xcalloc(tags.n, sizeof *codes);
    for (size_t t = 0; t < tags.n; t++) {
        slot[script_index(scripts, tags.p[t])] = (u32)t;
        for (int k = 0; k < 4; k++)
            codes[t] = codes[t] << 8 | (u8)tags.p[t].p[k];
    }
    for (u32 c = 0; c < N; c++)
        vals[c] = slot[sc[c]];
    put_trie("script", vals);
    put_array("uc_script_tags", codes, tags.n, 4);
}

/**
 * Add the general categories, in order of first use, and then the groups made of them.
 * @param out (Props*)
 * @param cats (const Rows*)
 * @return (void)
 */
static void category_props(Props* out, const Rows* cats) {
    Set* gc_sets   = xcalloc((size_t)GC.n, sizeof *gc_sets);
    VEC(int) order = {0};
    for (u32 c = 0; c < N; c++) {
        if (!gc_sets[gc[c]]) {
            gc_sets[gc[c]] = set_new();
            vec_push(&order, gc[c]);
        }
        set_add(gc_sets[gc[c]], c, c);
    }
    for (size_t i = 0; i < order.n + ARRAY_LEN(GC_GROUPS); i++) {
        const char* name = i < order.n ? GC.p[order.p[i]] : GC_GROUPS[i - order.n][0];
        Set set          = i < order.n ? gc_sets[order.p[i]] : set_new();
        if (i >= order.n)
            for (const char* const* m = GC_GROUPS[i - order.n] + 1; *m; m++) {
                const u8* member = gc_sets[need_index(GC, str_c(*m))];
                for (u32 k = 0; k < N / 8; k++)
                    set[k] |= member[k];
            }
        const UcdRow* row = NULL;
        for (size_t k = 0; k < cats->n; k++)
            if (str_eq(cats->p[k].f[1], str_c(name)))
                row = &cats->p[k];
        if (!row)
            panic("no aliases for %s", name);
        add_prop(out, set, row->f + 1, row->n - 1);
    }
}

/**
 * Add the binary properties: those of the data files, then the ones ECMA-262 adds.
 * @param out (Props*)
 * @return (void)
 */
static void binary_props(Props* out) {
    Rows names = {0};
    Split s    = ucd_open("PropertyAliases.txt");
    for (UcdRow r; ucd_next(&s, &r);)
        vec_push(&names, r);
    for (int i = 0; i < CORE.n; i++)
        add_binary(out, &names, CORE.p[i], core[i]);
    for (int i = 0; i < PROPLIST.n; i++)
        add_binary(out, &names, PROPLIST.p[i], proplist[i]);
    for (int i = 0; i < EMOJI.n; i++)
        add_binary(out, &names, EMOJI.p[i], emoji[i]);
    Set ascii = set_new(), any = set_new(), assigned = set_new();
    set_add(ascii, 0, 0x7F);
    set_add(any, 0, N - 1);
    for (u32 c = 0; c < N; c++)
        if (gc[c])
            set_add(assigned, c, c);
    add_binary(out, &names, "Bidi_Mirrored", mirrored);
    add_binary(out, &names, NFKC_CF.p[0],
               load_sets("DerivedNormalizationProps.txt", NFKC_CF, 2)[0]);
    add_binary(out, &names, "ASCII", ascii);
    add_binary(out, &names, "Any", any);
    add_binary(out, &names, "Assigned", assigned);
}

/**
 * Write the script trie and the tables behind \p{}.
 * @return (void)
 */
static void properties(void) {
    Rows scripts = {0}, cats = {0};
    Split s = ucd_open("PropertyValueAliases.txt");
    for (UcdRow r; ucd_next(&s, &r);) {
        if (str_eq(r.f[0], S("sc")))
            vec_push(&scripts, r);
        if (str_eq(r.f[0], S("gc")))
            vec_push(&cats, r);
    }
    if (scripts.n > 255)
        panic("unexpected list of scripts");
    size_t unknown = script_index(&scripts, S("Zzzz"));
    u8* sc         = load_scripts(&scripts, unknown);
    Set *sc_sets   = xcalloc(scripts.n, sizeof *sc_sets),
        *scx_sets  = xcalloc(scripts.n, sizeof *scx_sets);
    script_sets(&scripts, sc, sc_sets, scx_sets);
    put_scripts(&scripts, unknown, sc);

    Props pgc = {0}, psc = {0}, pscx = {0}, pbin = {0};
    category_props(&pgc, &cats);
    for (size_t i = 0; i < scripts.n; i++)
        add_prop(&psc, sc_sets[i], scripts.p[i].f + 1, scripts.p[i].n - 1);
    for (size_t i = 0; i < scripts.n; i++)
        add_prop(&pscx, scx_sets[i], scripts.p[i].f + 1, scripts.p[i].n - 1);
    binary_props(&pbin);

    put_props("gc", &pgc);
    put_props("sc", &psc);
    put_props("scx", &pscx);
    put_props("binary", &pbin);
    put_array("uc_range_pool", ranges.data.p, ranges.data.n, 4);
}

typedef struct EmojiSeq {
    int prop, n;
    u32 cp[16];
} EmojiSeq;

/**
 * Order by property, then the longest first, since that one has to match first; then by code
 * points.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_seq(const void* a, const void* b) {
    const EmojiSeq *x = a, *y = b;
    if (x->prop != y->prop)
        return x->prop - y->prop;
    if (x->n != y->n)
        return y->n - x->n;
    for (int i = 0; i < x->n; i++)
        if (x->cp[i] != y->cp[i])
            return x->cp[i] < y->cp[i] ? -1 : 1;
    return 0;
}

/**
 * Write the emoji sequences behind the properties of strings.
 * @return (void)
 */
static void string_properties(void) {
    static const char* const FILES[] = {"emoji-sequences.txt", "emoji-zwj-sequences.txt"};
    VEC(EmojiSeq) seqs               = {0};
    Set single                       = set_new();
    for (size_t i = 0; i < ARRAY_LEN(FILES); i++) {
        Split s = ucd_open(FILES[i]);
        for (UcdRow r; ucd_next(&s, &r);) {
            Str p = r.f[1];
            if (str_eq(p, S("RGI_Modifier_Sequence")))
                p = S("RGI_Emoji_Modifier_Sequence");
            if (str_eq(p, S("RGI_Flag_Sequence")))
                p = S("RGI_Emoji_Flag_Sequence");
            EmojiSeq e = {.prop = need_index(STRING_PROPS, p)};
            if (str_find_ch(r.f[0], ' ') >= 0) {
                e.n = ucd_seq(r.f[0], e.cp, ARRAY_LEN(e.cp));
                vec_push(&seqs, e);
            } else {
                u32 lo, hi;
                ucd_range(r.f[0], &lo, &hi);
                if (e.prop)
                    panic("only Basic_Emoji has single code points");
                set_add(single, lo, hi);
            }
        }
    }
    qsort(seqs.p, seqs.n, sizeof *seqs.p, by_seq);
    U32s singles = {0}, words = {0};
    for (u32 c = 0; c < N; c++) {
        if (!set_has(single, c))
            continue;
        vec_push(&singles, c);
        while (c + 1 < N && set_has(single, c + 1))
            c++;
        vec_push(&singles, c);
    }
    Buf spans = {0};
    size_t k  = 0;
    for (int p = 0; p < STRING_PROPS.n; p++) {
        size_t start = words.n;
        for (; k < seqs.n && seqs.p[k].prop == p; k++) {
            vec_push(&words, (u32)seqs.p[k].n);
            for (int i = 0; i < seqs.p[k].n; i++)
                vec_push(&words, seqs.p[k].cp[i]);
        }
        buf_printf(&spans, "{\"%s\",%zu,%zu,%zu},", STRING_PROPS.p[p], p ? 0 : singles.n / 2, start,
                   words.n - start);
    }
    put_array("uc_string_singles", singles.p, singles.n, 4);
    put_array("uc_string_words", words.p, words.n, 4);
    buf_printf(&c_out,
               "const UcStringProp uc_string_props[%d] = {%.*s{\"RGI_Emoji\",%zu,0,%zu},};\n",
               STRING_PROPS.n + 1, STR_ARG(buf_str(&spans)), singles.n / 2, words.n);
    buf_printf(&header, "extern const UcStringProp uc_string_props[%d];\n", STRING_PROPS.n + 1);
}

/**
 * Generate the tables in src/unicode from the Unicode Character Database.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    if (argc != 3)
        panic("usage: gen_unicode UCD_DIR src/unicode");
    ucd_dir = argv[1];

    Split s = ucd_open("PropList.txt");
    Str version;
    ptrdiff_t dash, dot;
    if (!gen_line(&s, &version) || (dash = str_find_ch(version, '-')) < 0 ||
        (dot = str_find(version, S(".txt"))) < dash)
        panic("PropList.txt has no version");
    version   = str_sub(version, (size_t)dash + 1, (size_t)dot);
    Str intro = arena_printf(&arena,
                             "/* Generated by tools/gen_unicode.c from UCD %.*s. Do not edit. "
                             "*/\n#include \"tables.h\"\n",
                             STR_ARG(version));
    buf_puts(&header,
             S("/* Generated by tools/gen_unicode.c. Do not edit. Included by tables.h. */\n"));

    load_unicode_data();
    core     = load_sets("DerivedCoreProperties.txt", CORE, 2);
    proplist = load_sets("PropList.txt", PROPLIST, 2);
    emoji    = load_sets("emoji/emoji-data.txt", EMOJI, 2);
    buf_puts(&c_out, intro);
    char_records();
    case_records();
    norm_records();
    bidi_pairs();
    properties();
    gen_write(arena_printf(&arena, "%s/tables.c", argv[2]).p, buf_str(&c_out));
    c_out.n = 0;
    buf_puts(&c_out, intro);
    string_properties();
    gen_write(arena_printf(&arena, "%s/tables_strings.c", argv[2]).p, buf_str(&c_out));
    gen_write(arena_printf(&arena, "%s/tables_enum.h", argv[2]).p, buf_str(&header));
    printf("%zu bytes of tables\n", total);
}
