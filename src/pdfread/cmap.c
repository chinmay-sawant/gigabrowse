#include "dom.h"
#include "internal.h"

#define MAX_ENTRIES (1u << 20)

typedef struct Range {
    u32 lo, hi, to;
} Range;

typedef struct BfRange {
    u32 lo, hi;
    u32 at, n;
} BfRange;

typedef struct Space {
    u32 lo, hi;
    int len;
} Space;

struct CMap {
    bool vertical, identity;
    bool unicode;
    const char* legacy;
    bool shift_jis, seven_bit;
    u32 ascii;
    VEC(Space) spaces;
    VEC(Range) cids;
    VEC(BfRange) bf;
    VEC(u16) units;
};

/**
 * Read a string as a big-endian number.
 * @param o (Obj)
 * @return (u32)
 */
static u32 string_code(Obj o) {
    u32 v = 0;
    for (u32 i = 0; o.kind == PO_STRING && i < o.n; i++)
        v = v << 8 | (u8)o.s[i];
    return v;
}

/**
 * Add a stretch of codes that stand for UTF-16 text, the last unit counting up.
 * @param m (CMap*)
 * @param lo (u32)
 * @param hi (u32)
 * @param to (Obj)
 * @return (void)
 */
static void add_bf(CMap* m, u32 lo, u32 hi, Obj to) {
    if (to.kind != PO_STRING || hi < lo || m->bf.n >= MAX_ENTRIES || m->units.n >= MAX_ENTRIES)
        return;
    BfRange r = {.lo = lo, .hi = hi, .at = (u32)m->units.n, .n = MIN(to.n / 2, 32u)};
    for (u32 i = 0; i < r.n; i++)
        vec_push(&m->units, (u16)((u8)to.s[2 * i] << 8 | (u8)to.s[2 * i + 1]));
    if (to.n == 1) {
        vec_push(&m->units, (u16)(u8)to.s[0]);
        r.n = 1;
    }
    vec_push(&m->bf, r);
}

/**
 * Read the lines of a section up to its end word. what: 's' codespace, 'r' or 'c' ranges or
 * single codes to CIDs, 'R' or 'C' the same to Unicode.
 * @param m (CMap*)
 * @param l (Lexer*)
 * @param what (int)
 * @return (void)
 */
static void read_section(CMap* m, Lexer* l, int what) {
    for (;;) {
        Obj a = parse(l, false);
        if (a.kind != PO_STRING)
            return;
        u32 lo = string_code(a), hi = lo;
        if (what == 's' || what == 'r' || what == 'R') {
            Obj b = parse(l, false);
            if (b.kind != PO_STRING)
                return;
            hi = string_code(b);
        }
        if (what == 's') {
            if (a.n >= 1 && a.n <= 4 && m->spaces.n < 1024)
                vec_push(&m->spaces, (Space){lo, hi, (int)a.n});
            continue;
        }
        Obj to = parse(l, false);
        if (what == 'r' || what == 'c') {
            if (to.kind == PO_INT && m->cids.n < MAX_ENTRIES)
                vec_push(&m->cids, (Range){lo, hi, (u32)to.i});
        } else if (to.kind == PO_ARRAY) {
            for (u32 i = 0; i < to.n && i <= hi - lo; i++)
                add_bf(m, lo + i, lo + i, to.v[i]);
        } else
            add_bf(m, lo, hi, to);
    }
}

/**
 * Order ranges by their first code.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_code(const void* a, const void* b) {
    u32 x = *(const u32*)a, y = *(const u32*)b;
    return x < y ? -1 : x > y;
}

/**
 * Read the text of a CMap.
 * @param text (Str)
 * @return (CMap*)
 */
CMap* cmap_parse(Str text) {
    static const struct {
        const char* word;
        int what;
    } sections[] = {{"begincodespacerange", 's'},
                    {"begincidrange", 'r'},
                    {"begincidchar", 'c'},
                    {"beginbfrange", 'R'},
                    {"beginbfchar", 'C'}};

    CMap* m   = xcalloc(1, sizeof *m);
    Arena mem = {0};
    Lexer l   = {.p = (const u8*)text.p, .end = (const u8*)text.p + text.n, .mem = &mem};
    for (Obj o, last = {0}; (o = lex(&l)).kind != PO_END; last = o) {
        for (size_t i = 0; i < ARRAY_LEN(sections); i++)
            if (o.kind == PO_WORD && obj_is(o, sections[i].word))
                read_section(m, &l, sections[i].what);
        if (o.kind == PO_INT && last.kind == PO_NAME && obj_is(last, "WMode"))
            m->vertical = o.i == 1;
    }
    arena_free(&mem);
    if (m->cids.n)
        qsort(m->cids.p, m->cids.n, sizeof *m->cids.p, by_code);
    if (m->bf.n)
        qsort(m->bf.p, m->bf.n, sizeof *m->bf.p, by_code);
    return m;
}

static const struct {
    const char *part, *encoding;
    u32 ascii;
} legacy_maps[] = {{"90msp-RKSJ", "shift_jis", 1},
                   {"RKSJ", "shift_jis", 231},
                   {"EUC-TW", "big5", 1},
                   {"GBKp", "gbk", 1},
                   {"GBK", "gbk", 814},
                   {"GBpc", "gbk", 1},
                   {"GB-EUC", "gbk", 814},
                   {"HKscs", "big5", 1},
                   {"ETenms", "big5", 1},
                   {"B5", "big5", 13648},
                   {"KSCms", "euc-kr", 1},
                   {"KSCpc", "euc-kr", 1},
                   {"KSC-EUC", "euc-kr", 8094},
                   {"EUC", "euc-jp", 231}};

/**
 * Make a CMap for one of the older encodings; NULL when the name is none.
 * @param name (Str)
 * @return (CMap*)
 */
static CMap* legacy_map(Str name) {
    bool jis = str_eq(name, S("H")) || str_eq(name, S("V"));
    for (size_t i = 0; i < ARRAY_LEN(legacy_maps); i++)
        if (jis || str_find(name, str_c(legacy_maps[i].part)) >= 0) {
            CMap* m      = xcalloc(1, sizeof *m);
            m->legacy    = jis ? "euc-jp" : legacy_maps[i].encoding;
            m->ascii     = legacy_maps[i].ascii;
            m->shift_jis = !strcmp(m->legacy, "shift_jis");
            m->seven_bit = jis;
            m->vertical  = str_ends(name, S("V"));
            return m;
        }
    return NULL;
}

/**
 * Tell whether only the characters of the codes are known, not their CIDs.
 * @param m (const CMap*)
 * @return (bool)
 */
bool cmap_legacy(const CMap* m) { return m->legacy != NULL; }

/**
 * Take a code of one or two bytes.
 * @param m (const CMap*)
 * @param s (Str)
 * @param code (u32*)
 * @return (int)
 */
static int legacy_next(const CMap* m, Str s, u32* code) {
    u8 a     = (u8)s.p[0];
    bool two = m->seven_bit || (a >= 0x81 && !(m->shift_jis && a >= 0xA0 && a <= 0xDF));
    if (!two || s.n < 2) {
        *code = a;
        return 1;
    }
    *code = (u32)a << 8 | (u8)s.p[1];
    return 2;
}

/**
 * Decode a code of an older encoding.
 * @param m (const CMap*)
 * @param code (u32)
 * @param out (u32*)
 * @return (int)
 */
static int legacy_unicode(const CMap* m, u32 code, u32* out) {
    char in[2];
    size_t n = 0;
    u32 high = m->seven_bit ? 0x80 : 0;
    if (code > 255)
        in[n++] = (char)(code >> 8 | high);
    in[n++]       = (char)(code | high);
    EncDecoder* e = enc_decoder_new(m->legacy, false, true);
    Buf b         = {0};
    enc_decode(e, str_n(in, n), true, &b);
    enc_decoder_free(e);
    const char* p = b.p;
    u32 cp        = b.n ? utf8_next(&p, b.p + b.n) : 0;
    buf_free(&b);
    out[0] = cp;
    return cp && cp != CP_BAD;
}

/**
 * Make one of the CMaps that need no data: Identity, and those whose codes are Unicode.
 * @param name (Str)
 * @return (CMap*)
 */
static CMap* predefined(Str name) {
    bool identity = str_starts(name, S("Identity"));
    bool ucs      = str_find(name, S("UCS2")) >= 0 || str_find(name, S("UTF16")) >= 0;
    CMap* m       = identity || ucs ? NULL : legacy_map(name);
    if (m)
        return m;
    m           = xcalloc(1, sizeof *m);
    m->identity = true;
    m->unicode  = ucs && !identity;
    m->vertical = str_ends(name, S("-V")) || str_eq(name, S("V"));
    vec_push(&m->spaces, (Space){0, 0xFFFF, 2});
    return m;
}

/**
 * Read a CMap given by name or as a stream; NULL when it is neither.
 * @param d (PdfFile*)
 * @param o (Obj)
 * @param depth (int)
 * @return (CMap*)
 */
CMap* cmap_new(PdfFile* d, Obj o, int depth) {
    o = pdf_resolve(d, o);
    if (o.kind == PO_NAME)
        return predefined(obj_str(o));
    if (o.kind != PO_STREAM || depth > 4)
        return NULL;
    Buf b = {0};
    pdf_decode(d, o, &b);
    CMap* m = cmap_parse(buf_str(&b));
    buf_free(&b);
    if (obj_int(pdf_get(d, o, "WMode"), 0) == 1)
        m->vertical = true;
    CMap* base = cmap_new(d, obj_raw(o, "UseCMap"), depth + 1);
    if (base) {
        for (size_t i = 0; i < base->spaces.n; i++)
            vec_push(&m->spaces, base->spaces.p[i]);
        if (!m->cids.n)
            m->identity = base->identity;
        cmap_free(base);
    }
    return m;
}

/**
 * Use a CMap whose codes were given as if for Unicode, as some programs write the encoding.
 * @param m (CMap*)
 * @return (void)
 */
void cmap_to_cids(CMap* m) {
    if (!m || m->cids.n || m->identity)
        return;
    for (size_t i = 0; i < m->bf.n; i++)
        if (m->bf.p[i].n == 1)
            vec_push(&m->cids, (Range){m->bf.p[i].lo, m->bf.p[i].hi, m->units.p[m->bf.p[i].at]});
}

/**
 * Free a CMap; NULL is allowed.
 * @param m (CMap*)
 * @return (void)
 */
void cmap_free(CMap* m) {
    if (!m)
        return;
    vec_free(&m->spaces);
    vec_free(&m->cids);
    vec_free(&m->bf);
    vec_free(&m->units);
    free(m);
}

/**
 * Tell whether text in this CMap runs from top to bottom.
 * @param m (const CMap*)
 * @return (bool)
 */
bool cmap_vertical(const CMap* m) { return m && m->vertical; }

/**
 * Take the next code from a string; returns its length in bytes, 0 at the end.
 * @param m (const CMap*)
 * @param s (Str)
 * @param code (u32*)
 * @return (int)
 */
int cmap_next(const CMap* m, Str s, u32* code) {
    u32 v = 0;
    if (!s.n)
        return 0;
    if (m->legacy)
        return legacy_next(m, s, code);
    for (int len = 1; len <= 4 && (size_t)len <= s.n; len++) {
        v = v << 8 | (u8)s.p[len - 1];
        for (size_t i = 0; i < m->spaces.n; i++) {
            const Space* p = &m->spaces.p[i];
            bool in        = p->len == len;
            for (int k = 0; k < len && in; k++) {
                u32 b = v >> 8 * k & 255;
                in    = b >= (p->lo >> 8 * k & 255) && b <= (p->hi >> 8 * k & 255);
            }
            if (in) {
                *code = v;
                return len;
            }
        }
    }
    int len = (int)MIN(s.n, m->spaces.n ? (size_t)m->spaces.p[0].len : 2);
    v       = 0;
    for (int i = 0; i < len; i++)
        v = v << 8 | (u8)s.p[i];
    *code = v;
    return len;
}

/**
 * Return the CID of a code.
 * @param m (const CMap*)
 * @param code (u32)
 * @param len (int)
 * @return (u32)
 */
u32 cmap_cid(const CMap* m, u32 code, int len) {
    UNUSED(len);
    if (m->legacy)
        return code >= 32 && code < 127 ? m->ascii + code - 32 : 0;
    size_t lo = 0, hi = m->cids.n;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (m->cids.p[mid].lo <= code)
            lo = mid + 1;
        else
            hi = mid;
    }
    for (size_t i = lo; i > 0 && lo - i < 8; i--)
        if (code <= m->cids.p[i - 1].hi)
            return m->cids.p[i - 1].to + code - m->cids.p[i - 1].lo;
    return m->identity ? code : 0;
}

/**
 * Store the characters of a code and return how many; 0 when it is not in the CMap.
 * @param m (const CMap*)
 * @param code (u32)
 * @param out (u32*)
 * @param max (int)
 * @return (int)
 */
int cmap_unicode(const CMap* m, u32 code, u32* out, int max) {
    if (m->legacy)
        return legacy_unicode(m, code, out);
    if (m->unicode) {
        out[0] = code;
        return 1;
    }
    size_t lo = 0, hi = m->bf.n;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (m->bf.p[mid].lo <= code)
            lo = mid + 1;
        else
            hi = mid;
    }
    const BfRange* r = NULL;
    for (size_t i = lo; i > 0 && lo - i < 8 && !r; i--)
        if (code <= m->bf.p[i - 1].hi)
            r = &m->bf.p[i - 1];
    int n = 0;
    for (u32 i = 0; r && i < r->n && n < max; i++) {
        u32 u = m->units.p[r->at + i];
        if (i + 1 == r->n)
            u += code - r->lo;
        if (u >= 0xD800 && u < 0xDC00 && i + 1 < r->n) {
            u32 low = m->units.p[r->at + i + 1];
            u       = 0x10000 + ((u - 0xD800) << 10) + (low - 0xDC00) +
                (i + 2 == r->n ? code - r->lo : 0);
            i++;
        }
        out[n++] = u;
    }
    return n;
}
