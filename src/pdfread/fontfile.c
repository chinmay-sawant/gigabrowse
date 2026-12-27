#include "internal.h"

static const char standard_strings[] =
    ".notdef space exclam quotedbl numbersign dollar percent ampersand quoteright parenleft "
    "parenright asterisk plus comma hyphen period slash zero one two three four five six seven "
    "eight nine colon semicolon less equal greater question at A B C D E F G H I J K L M N O P Q "
    "R S T U V W X Y Z bracketleft backslash bracketright asciicircum underscore quoteleft a b c "
    "d e f g h i j k l m n o p q r s t u v w x y z braceleft bar braceright asciitilde "
    "exclamdown cent sterling fraction yen florin section currency quotesingle quotedblleft "
    "guillemotleft guilsinglleft guilsinglright fi fl endash dagger daggerdbl periodcentered "
    "paragraph bullet quotesinglbase quotedblbase quotedblright guillemotright ellipsis "
    "perthousand questiondown grave acute circumflex tilde macron breve dotaccent dieresis ring "
    "cedilla hungarumlaut ogonek caron emdash AE ordfeminine Lslash Oslash OE ordmasculine ae "
    "dotlessi lslash oslash oe germandbls onesuperior logicalnot mu trademark Eth onehalf "
    "plusminus Thorn onequarter divide brokenbar degree thorn threequarters twosuperior "
    "registered minus eth multiply threesuperior copyright Aacute Acircumflex Adieresis Agrave "
    "Aring Atilde Ccedilla Eacute Ecircumflex Edieresis Egrave Iacute Icircumflex Idieresis "
    "Igrave Ntilde Oacute Ocircumflex Odieresis Ograve Otilde Scaron Uacute Ucircumflex "
    "Udieresis Ugrave Yacute Ydieresis Zcaron aacute acircumflex adieresis agrave aring atilde "
    "ccedilla eacute ecircumflex edieresis egrave iacute icircumflex idieresis igrave ntilde "
    "oacute ocircumflex odieresis ograve otilde scaron uacute ucircumflex udieresis ugrave "
    "yacute ydieresis zcaron exclamsmall Hungarumlautsmall dollaroldstyle dollarsuperior "
    "ampersandsmall Acutesmall parenleftsuperior parenrightsuperior twodotenleader "
    "onedotenleader zerooldstyle oneoldstyle twooldstyle threeoldstyle fouroldstyle "
    "fiveoldstyle sixoldstyle sevenoldstyle eightoldstyle nineoldstyle commasuperior "
    "threequartersemdash periodsuperior questionsmall asuperior bsuperior centsuperior "
    "dsuperior esuperior isuperior lsuperior msuperior nsuperior osuperior rsuperior ssuperior "
    "tsuperior ff ffi ffl parenleftinferior parenrightinferior Circumflexsmall hyphensuperior "
    "Gravesmall Asmall Bsmall Csmall Dsmall Esmall Fsmall Gsmall Hsmall Ismall Jsmall Ksmall "
    "Lsmall Msmall Nsmall Osmall Psmall Qsmall Rsmall Ssmall Tsmall Usmall Vsmall Wsmall Xsmall "
    "Ysmall Zsmall colonmonetary onefitted rupiah Tildesmall exclamdownsmall centoldstyle "
    "Lslashsmall Scaronsmall Zcaronsmall Dieresissmall Brevesmall Caronsmall Dotaccentsmall "
    "Macronsmall figuredash hypheninferior Ogoneksmall Ringsmall Cedillasmall questiondownsmall "
    "oneeighth threeeighths fiveeighths seveneighths onethird twothirds zerosuperior "
    "foursuperior fivesuperior sixsuperior sevensuperior eightsuperior ninesuperior "
    "zeroinferior oneinferior twoinferior threeinferior fourinferior fiveinferior sixinferior "
    "seveninferior eightinferior nineinferior centinferior dollarinferior periodinferior "
    "commainferior Agravesmall Aacutesmall Acircumflexsmall Atildesmall Adieresissmall "
    "Aringsmall AEsmall Ccedillasmall Egravesmall Eacutesmall Ecircumflexsmall Edieresissmall "
    "Igravesmall Iacutesmall Icircumflexsmall Idieresissmall Ethsmall Ntildesmall Ogravesmall "
    "Oacutesmall Ocircumflexsmall Otildesmall Odieresissmall OEsmall Oslashsmall Ugravesmall "
    "Uacutesmall Ucircumflexsmall Udieresissmall Yacutesmall Thornsmall Ydieresissmall 001.000 "
    "001.001 001.002 001.003 Black Bold Book Light Medium Regular Roman Semibold";

#define NSTANDARD 391

/**
 * Return a standard string of CFF by its number.
 * @param sid (u32)
 * @return (Str)
 */
static Str standard_string(u32 sid) {
    static Str all[NSTANDARD];
    if (!all[0].p) {
        const char* p = standard_strings;
        for (int i = 0; i < NSTANDARD; i++) {
            const char* e = strchr(p, ' ');
            all[i]        = e ? str_n(p, (size_t)(e - p)) : str_c(p);
            p             = e ? e + 1 : p;
        }
    }
    return sid < NSTANDARD ? all[sid] : (Str){0};
}

/**
 * Read a big-endian number of n bytes at an offset; 0 outside.
 * @param s (Str)
 * @param at (u64)
 * @param n (int)
 * @return (u32)
 */
static u32 rd(Str s, u64 at, int n) {
    u32 v = 0;
    for (int i = 0; i < n; i++)
        v = v << 8 | (at + (u64)i < s.n ? (u8)s.p[at + (u64)i] : 0u);
    return v;
}

/**
 * Append a big-endian number of n bytes.
 * @param b (Buf*)
 * @param v (u32)
 * @param n (int)
 * @return (void)
 */
static void wr(Buf* b, u32 v, int n) {
    while (n-- > 0)
        buf_putc(b, (char)(v >> 8 * n));
}

typedef struct Table {
    char tag[5];
    Str data;
} Table;

/**
 * Join tables to an sfnt file.
 * @param version (const char*)
 * @param t (const Table*)
 * @param n (int)
 * @param out (Buf*)
 * @return (void)
 */
static void join_tables(const char* version, const Table* t, int n, Buf* out) {
    buf_put(out, version, 4);
    wr(out, (u32)n, 2);
    wr(out, 0, 2);
    wr(out, 0, 4);
    u32 at = 12 + 16 * (u32)n;
    for (int i = 0; i < n; i++) {
        buf_put(out, t[i].tag, 4);
        wr(out, 0, 4);
        wr(out, at, 4);
        wr(out, (u32)t[i].data.n, 4);
        at += ((u32)t[i].data.n + 3) & ~3u;
    }
    for (int i = 0; i < n; i++) {
        buf_puts(out, t[i].data);
        while (out->n & 3)
            buf_putc(out, 0);
    }
}

typedef struct Spare {
    u8 head[54], hhea[36], maxp[6], hmtx[4], cmap[12 + 262];
} Spare;

/**
 * Fill in the stand-ins for a font of n glyphs.
 * @param s (Spare*)
 * @param n (int)
 * @return (void)
 */
static void spare_init(Spare* s, int n) {
    memset(s, 0, sizeof *s);
    s->head[18] = 1000 >> 8;
    s->head[19] = 1000 & 255;
    s->hhea[35] = 1;
    s->maxp[2]  = 0x50;
    s->maxp[4]  = (u8)(n >> 8);
    s->maxp[5]  = (u8)n;
    s->cmap[3]  = 1;
    s->cmap[5]  = 1;
    s->cmap[11] = 12;
    s->cmap[14] = 262 >> 8;
    s->cmap[15] = 262 & 255;
}

/**
 * Find a table of an sfnt file; empty when it is missing or out of bounds.
 * @param f (Str)
 * @param tag (const char*)
 * @return (Str)
 */
static Str sfnt_table(Str f, const char* tag) {
    u32 n = rd(f, 4, 2);
    for (u32 i = 0; i < n; i++) {
        u64 e = 12 + 16 * (u64)i;
        if (e + 16 <= f.n && !memcmp(f.p + e, tag, 4)) {
            u32 at = rd(f, e + 8, 4), len = rd(f, e + 12, 4);
            return at < f.n ? str_sub(f, at, (size_t)at + len) : (Str){0};
        }
    }
    return (Str){0};
}

/**
 * Load a TrueType font, with stand-ins for what it lacks.
 * @param f (Str)
 * @return (Font*)
 */
static Font* load_truetype(Str f) {
    static const char* const tags[] = {"cmap", "cvt ", "fpgm", "glyf", "head",
                                       "hhea", "hmtx", "loca", "maxp", "prep"};
    Font* font                      = font_load(f, 0);
    if (font)
        return font;
    Str loca = sfnt_table(f, "loca"), head = sfnt_table(f, "head");
    int n = (int)MIN(loca.n / (rd(head, 50, 2) ? 4 : 2), 65536) - 1;
    if (n < 1)
        return NULL;
    Spare s;
    spare_init(&s, n);
    Table t[ARRAY_LEN(tags)];
    for (size_t i = 0; i < ARRAY_LEN(tags); i++) {
        t[i] = (Table){.data = sfnt_table(f, tags[i])};
        memcpy(t[i].tag, tags[i], 5);
        if (!strcmp(tags[i], "cmap") && t[i].data.n < 4)
            t[i].data = str_n((char*)s.cmap, sizeof s.cmap);
        if (!strcmp(tags[i], "head") && t[i].data.n < 54)
            t[i].data = str_n((char*)s.head, sizeof s.head);
        if (!strcmp(tags[i], "hhea") && t[i].data.n < 36)
            t[i].data = str_n((char*)s.hhea, sizeof s.hhea);
        if (!strcmp(tags[i], "hmtx") && !t[i].data.n)
            t[i].data = str_n((char*)s.hmtx, sizeof s.hmtx);
        if (!strcmp(tags[i], "maxp") && t[i].data.n < 6)
            t[i].data = str_n((char*)s.maxp, sizeof s.maxp);
    }
    Buf b = {0};
    join_tables("\0\1\0\0", t, ARRAY_LEN(t), &b);
    font = font_load(buf_str(&b), 0);
    buf_free(&b);
    return font;
}

typedef struct Index {
    Str f;
    u32 n, size;
    u64 offsets, data, end;
} Index;

/**
 * Look at the INDEX at an offset.
 * @param f (Str)
 * @param at (u64)
 * @return (Index)
 */
static Index index_at(Str f, u64 at) {
    Index x = {.f = f, .n = rd(f, at, 2), .end = at + 2};
    if (!x.n || at + 3 > f.n)
        return (Index){.f = f, .end = at + 2};
    x.size    = rd(f, at + 2, 1);
    x.offsets = at + 3;
    x.data    = at + 3 + (u64)(x.n + 1) * x.size - 1;
    if (x.size < 1 || x.size > 4)
        return (Index){.f = f, .end = f.n};
    x.end = x.data + rd(f, x.offsets + (u64)x.n * x.size, (int)x.size);
    return x;
}

/**
 * Return an item of an INDEX; empty outside.
 * @param x (const Index*)
 * @param i (u32)
 * @return (Str)
 */
static Str index_item(const Index* x, u32 i) {
    if (i >= x->n)
        return (Str){0};
    u64 a = x->data + rd(x->f, x->offsets + (u64)i * x->size, (int)x->size),
        b = x->data + rd(x->f, x->offsets + (u64)(i + 1) * x->size, (int)x->size);
    return a < b && b <= x->f.n ? str_n(x->f.p + a, (size_t)(b - a)) : (Str){0};
}

typedef struct TopDict {
    u32 charset, encoding, charstrings;
    bool cid;
} TopDict;

/**
 * Read the entries of the Top DICT that matter here.
 * @param d (Str)
 * @return (TopDict)
 */
static TopDict read_top_dict(Str d) {
    TopDict t = {0};
    f64 last  = 0;
    for (size_t i = 0; i < d.n;) {
        int b = (u8)d.p[i++];
        if (b >= 32 && b <= 246)
            last = b - 139;
        else if (b >= 247 && b <= 250)
            last = (b - 247) * 256 + (int)rd(d, i++, 1) + 108;
        else if (b >= 251 && b <= 254)
            last = -(b - 251) * 256 - (int)rd(d, i++, 1) - 108;
        else if (b == 28) {
            last = (i16)rd(d, i, 2);
            i += 2;
        } else if (b == 29) {
            last = (i32)rd(d, i, 4);
            i += 4;
        } else if (b == 30) {
            while (i < d.n && ((u8)d.p[i] & 15) != 15 && (u8)d.p[i] >> 4 != 15)
                i++;
            i++;
        } else {
            u32 v = last > 0 ? (u32)last : 0;
            if (b == 12) {
                if (rd(d, i++, 1) == 30)
                    t.cid = true;
            } else if (b == 15)
                t.charset = v;
            else if (b == 16)
                t.encoding = v;
            else if (b == 17)
                t.charstrings = v;
        }
    }
    return t;
}

/**
 * Read the charset: the string number, or the CID, of each glyph.
 * @param f (Str)
 * @param t (const TopDict*)
 * @param n (int)
 * @return (u16*)
 */
static u16* read_charset(Str f, const TopDict* t, int n) {
    u16* sid = xcalloc((size_t)n + 1, sizeof *sid);
    if (t->charset <= 2) {
        for (int i = 0; i < n; i++)
            sid[i] = (u16)i;
        return sid;
    }
    u64 at     = t->charset;
    int format = (int)rd(f, at++, 1);
    for (int i = 1; i < n && at < f.n;) {
        u32 first = rd(f, at, 2), left = 0;
        at += 2;
        if (format) {
            left = rd(f, at, format);
            at += (u64)format;
        }
        for (u32 k = 0; k <= left && i < n; k++)
            sid[i++] = (u16)(first + k);
        if (format > 2)
            break;
    }
    return sid;
}

/**
 * Read the encoding built into a CFF font.
 * @param fp (FontProgram*)
 * @param f (Str)
 * @param t (const TopDict*)
 * @param sid (const u16*)
 * @return (void)
 */
static void read_encoding(FontProgram* fp, Str f, const TopDict* t, const u16* sid) {
    fp->has_encoding = true;
    if (t->encoding <= 1) {
        const u16* std = encoding_standard();
        for (int c = 0; c < 256 && !t->encoding; c++) {
            const char* name = std[c] ? cp_glyph_name(std[c]) : NULL;
            int g            = name ? fontfile_glyph(fp, str_c(name)) : -1;
            fp->encoding[c]  = g > 0 ? (u32)g : 0;
        }
        return;
    }
    u64 at     = t->encoding;
    int format = (int)rd(f, at++, 1), n = (int)rd(f, at++, 1), g = 1;
    for (int i = 0; i < n; i++) {
        u32 code = rd(f, at++, 1), left = format & 127 ? rd(f, at++, 1) : 0;
        for (u32 k = 0; k <= left && code + k < 256; k++, g++)
            fp->encoding[code + k] = g < fp->nglyphs ? (u32)g : 0;
    }
    if (format & 128)
        for (int more = (int)rd(f, at++, 1); more > 0; more--, at += 3)
            for (int i = 0; i < fp->nglyphs; i++)
                if (sid[i] == rd(f, at + 1, 2)) {
                    fp->encoding[rd(f, at, 1)] = (u32)i;
                    break;
                }
}

/**
 * Read the names or CIDs of a CFF table.
 * @param fp (FontProgram*)
 * @param f (Str)
 * @return (bool)
 */
static bool read_cff(FontProgram* fp, Str f) {
    Index names = index_at(f, rd(f, 2, 1)), tops = index_at(f, names.end),
          strings = index_at(f, tops.end);
    TopDict t     = read_top_dict(index_item(&tops, 0));
    Index chars   = index_at(f, t.charstrings);
    if (!t.charstrings || !chars.n)
        return false;
    fp->nglyphs = (int)chars.n;
    u16* sid    = read_charset(f, &t, fp->nglyphs);
    if (t.cid) {
        fp->cids = sid;
        return true;
    }
    fp->names = xcalloc((size_t)fp->nglyphs, sizeof *fp->names);
    for (int i = 0; i < fp->nglyphs; i++)
        fp->names[i] = str_dupz(sid[i] < NSTANDARD ? standard_string(sid[i])
                                                   : index_item(&strings, sid[i] - NSTANDARD));
    read_encoding(fp, f, &t, sid);
    free(sid);
    return true;
}

/**
 * Load a bare CFF table by putting an OpenType file around it.
 * @param fp (FontProgram*)
 * @param f (Str)
 * @return (bool)
 */
static bool load_cff(FontProgram* fp, Str f) {
    if (!read_cff(fp, f) || fp->nglyphs > 65535)
        return false;
    Spare s;
    spare_init(&s, fp->nglyphs);
    Table t[] = {{"CFF ", f},
                 {"cmap", str_n((char*)s.cmap, sizeof s.cmap)},
                 {"head", str_n((char*)s.head, sizeof s.head)},
                 {"hhea", str_n((char*)s.hhea, sizeof s.hhea)},
                 {"hmtx", str_n((char*)s.hmtx, sizeof s.hmtx)},
                 {"maxp", str_n((char*)s.maxp, sizeof s.maxp)}};
    Buf b     = {0};
    join_tables("OTTO", t, ARRAY_LEN(t), &b);
    fp->font = font_load(buf_str(&b), 0);
    buf_free(&b);
    return fp->font != NULL;
}

/**
 * Look up a code in a subtable of format 0, 4, 6 or 12.
 * @param t (Str)
 * @param code (u32)
 * @return (u32)
 */
static u32 subtable_glyph(Str t, u32 code) {
    switch (rd(t, 0, 2)) {
    case 0:
        return code < 256 ? rd(t, 6 + code, 1) : 0;
    case 4: {
        u32 n = rd(t, 6, 2) / 2;
        for (u32 i = 0; i < n; i++) {
            u32 end = rd(t, 14 + 2 * (u64)i, 2);
            if (code > end)
                continue;
            u64 at    = 16 + 2 * (u64)n + 2 * (u64)i;
            u32 start = rd(t, at, 2), delta = rd(t, at + 2 * (u64)n, 2),
                range = rd(t, at + 4 * (u64)n, 2);
            if (code < start)
                return 0;
            if (!range)
                return (code + delta) & 0xFFFF;
            u32 g = rd(t, at + 4 * (u64)n + range + 2 * (u64)(code - start), 2);
            return g ? (g + delta) & 0xFFFF : 0;
        }
        return 0;
    }
    case 6: {
        u32 first = rd(t, 6, 2), n = rd(t, 8, 2);
        return code >= first && code - first < n ? rd(t, 10 + 2 * (u64)(code - first), 2) : 0;
    }
    case 12: {
        u32 n = MIN(rd(t, 12, 4), 1u << 16);
        for (u32 i = 0; i < n; i++) {
            u64 g = 16 + 12 * (u64)i;
            if (code >= rd(t, g, 4) && code <= rd(t, g + 4, 4))
                return rd(t, g + 8, 4) + code - rd(t, g, 4);
        }
        return 0;
    }
    default:
        return 0;
    }
}

/**
 * Find the subtable of a platform and encoding; empty when there is none.
 * @param cmap (Str)
 * @param platform (u32)
 * @param encoding (u32)
 * @return (Str)
 */
static Str subtable(Str cmap, u32 platform, u32 encoding) {
    u32 n = rd(cmap, 2, 2);
    for (u32 i = 0; i < n && i < 64; i++) {
        u64 e = 4 + 8 * (u64)i;
        if (rd(cmap, e, 2) == platform && rd(cmap, e + 2, 2) == encoding)
            return str_sub(cmap, rd(cmap, e + 4, 4), cmap.n);
    }
    return (Str){0};
}

/**
 * Find the glyph of a character by the names in the post table; 0 when it has none.
 * @param file (Str)
 * @param cp (u32)
 * @return (u32)
 */
static u32 post_glyph(Str file, u32 cp) {
    static const u16 extra[] = {0x141, 0x142, 0x160, 0x161, 0x17D, 0x17E,  0xA6,  0xD0,
                                0xF0,  0xDD,  0xFD,  0xDE,  0xFE,  0x2212, 0xD7,  0xB9,
                                0xB2,  0xB3,  0xBD,  0xBC,  0xBE,  0x20A3, 0x11E, 0x11F,
                                0x130, 0x15E, 0x15F, 0x106, 0x107, 0x10C,  0x10D, 0x111};
    Str post                 = sfnt_table(file, "post");
    if (post.n < 34 || rd(post, 0, 4) != 0x00020000)
        return 0;
    u32 n = rd(post, 32, 2), want = 0;
    for (u32 i = 0; i < ARRAY_LEN(extra) && !want; i++)
        want = extra[i] == cp ? 226 + i : 0;
    u64 at = 34 + 2 * (u64)n;
    for (u32 k = 258; !want && at < post.n; k++) {
        u32 len = rd(post, at, 1);
        if (glyph_name_cp(str_sub(post, at + 1, MIN(at + 1 + len, post.n))) == cp)
            want = k;
        at += 1 + len;
    }
    for (u32 g = 0; want && g < n; g++)
        if (rd(post, 34 + 2 * (u64)g, 2) == want)
            return g;
    return 0;
}

/**
 * Return the glyph for a code of a TrueType font by the rules of ISO 32000-2, 9.6.5.4. cp: the
 * character that the encoding of the document gives the code, 0 when it has no say.
 * @param file (Str)
 * @param code (u32)
 * @param cp (u32)
 * @return (u32)
 */
u32 truetype_glyph(Str file, u32 code, u32 cp) {
    Str cmap = sfnt_table(file, "cmap");
    Str uni = subtable(cmap, 3, 1), sym = subtable(cmap, 3, 0), mac = subtable(cmap, 1, 0);
    u32 g = 0;
    if (cp && uni.n)
        g = subtable_glyph(uni, cp);
    if (!g && cp && mac.n) {
        const u16* e = encoding_named(S("MacRomanEncoding"));
        for (u32 c = 0; c < 256 && !g; c++)
            if (e[c] == cp)
                g = subtable_glyph(mac, c);
    }
    if (!g && cp && !uni.n)
        g = post_glyph(file, cp);
    for (u32 high = 0; !g && sym.n && high < 4; high++) {
        static const u16 pages[] = {0xF000, 0, 0xF100, 0xF200};
        g                        = subtable_glyph(sym, pages[high] + code);
    }
    if (!g && mac.n)
        g = subtable_glyph(mac, code);
    if (!g && uni.n)
        g = subtable_glyph(uni, code);
    if (!g && !uni.n && !sym.n && !mac.n && (uni = subtable(cmap, 0, 3)).n)
        g = subtable_glyph(uni, cp ? cp : code);
    return g;
}

/**
 * Tell whether a TrueType font has a character map for symbols.
 * @param file (Str)
 * @return (bool)
 */
bool truetype_has_symbols(Str file) { return subtable(sfnt_table(file, "cmap"), 3, 0).n > 0; }

/**
 * Load a font program of any kind; false when it is unusable. Free it in either case.
 * @param fp (FontProgram*)
 * @param data (Str)
 * @return (bool)
 */
bool fontfile_load(FontProgram* fp, Str data) {
    *fp = (FontProgram){0};
    if (data.n < 4)
        return false;
    u32 sig = rd(data, 0, 4);
    if (sig == 0x4F54544F) {
        Str cff = sfnt_table(data, "CFF ");
        if (cff.n)
            return load_cff(fp, cff);
    }
    if (sig == 0x00010000 || sig == 0x74727565 || sig == 0x4F54544F || sig == 0x74746366) {
        fp->font = load_truetype(data);
        return fp->font != NULL;
    }
    if (data.p[0] == 1 && (u8)data.p[1] <= 5 && load_cff(fp, data))
        return true;
    fontfile_free(fp);
    return type1_load(fp, data);
}

/**
 * Free what a font program holds.
 * @param fp (FontProgram*)
 * @return (void)
 */
void fontfile_free(FontProgram* fp) {
    for (int i = 0; fp->names && i < fp->nglyphs; i++)
        free(fp->names[i]);
    free(fp->names);
    free(fp->cids);
    if (fp->font)
        font_unref(fp->font);
    *fp = (FontProgram){0};
}

/**
 * Find a glyph by its name; -1 when there is none.
 * @param fp (const FontProgram*)
 * @param name (Str)
 * @return (int)
 */
int fontfile_glyph(const FontProgram* fp, Str name) {
    for (int i = 0; fp->names && i < fp->nglyphs; i++)
        if (str_eq(str_c(fp->names[i]), name))
            return i;
    return -1;
}
