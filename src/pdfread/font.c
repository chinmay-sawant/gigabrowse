#include "internal.h"

/**
 * Tell whether a name contains a word, in any case of letters.
 * @param s (Str)
 * @param word (const char*)
 * @return (bool)
 */
static bool has_word(Str s, const char* word) {
    Str w = str_c(word);
    for (size_t i = 0; i + w.n <= s.n; i++)
        if (str_ieq(str_sub(s, i, i + w.n), w))
            return true;
    return false;
}

/**
 * Make a family name out of a PostScript name: "ABCDEF+TimesNewRomanPS-BoldMT".
 * @param name (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void family_of(Str name, Buf* out) {
    if (name.n > 7 && name.p[6] == '+')
        name = str_sub(name, 7, name.n);
    size_t end = 0;
    while (end < name.n && name.p[end] != '-' && name.p[end] != ',')
        end++;
    name = str_sub(name, 0, end);
    if (str_ends(name, S("MT")))
        name.n -= 2;
    if (str_ends(name, S("PS")))
        name.n -= 2;
    for (size_t i = 0; i < name.n; i++) {
        bool up = name.p[i] >= 'A' && name.p[i] <= 'Z';
        if (i && up && name.p[i - 1] >= 'a' && name.p[i - 1] <= 'z')
            buf_putc(out, ' ');
        buf_putc(out, name.p[i]);
    }
}

typedef struct Looks {
    bool mono, serif, bold, italic;
} Looks;

/**
 * Tell whether a name has one of some words, whose list ends with NULL.
 * @param name (Str)
 * @param words (const char* const*)
 * @return (bool)
 */
static bool has_any(Str name, const char* const* words) {
    for (; *words; words++)
        if (has_word(name, *words))
            return true;
    return false;
}

/**
 * Find out what a font looks like.
 * @param d (PdfFile*)
 * @param name (Str)
 * @param desc (Obj)
 * @return (Looks)
 */
static Looks looks_of(PdfFile* d, Str name, Obj desc) {
    static const char *const mono[] = {"Courier", "Mono", NULL}, *const serif[] = {"Times",
                                                                                   "Serif",
                                                                                   "Roman",
                                                                                   "Georgia",
                                                                                   "Garamond",
                                                                                   NULL},
                             *const bold[]   = {"Bold", "Black", "Heavy", NULL},
                             *const italic[] = {"Italic", "Oblique", NULL};
    int flags                                = obj_int(pdf_get(d, desc, "Flags"), 0);
    return (Looks){
        flags & 1 || has_any(name, mono), flags & 2 || has_any(name, serif),
        flags & 1 << 18 || has_any(name, bold) || obj_num(pdf_get(d, desc, "FontWeight"), 0) >= 600,
        flags & 64 || has_any(name, italic) || obj_num(pdf_get(d, desc, "ItalicAngle"), 0) != 0};
}

/**
 * Choose installed fonts for one that is not embedded.
 * @param d (PdfFile*)
 * @param f (PdfFont*)
 * @param dict (Obj)
 * @param desc (Obj)
 * @return (void)
 */
static void substitute(PdfFile* d, PdfFont* f, Obj dict, Obj desc) {
    static FontSet* fonts;
    if (!fonts) {
        text_init();
        fonts = fontset_new();
    }
    Str name   = obj_str(pdf_get(d, dict, "BaseFont"));
    Looks is   = looks_of(d, name, desc);
    Buf family = {0};
    family_of(name, &family);
    if (has_word(buf_str(&family), "ZapfDingbats") || has_word(name, "Dingbats")) {
        family.n = 0;
        buf_puts(&family, S("Zapf Dingbats"));
    }
    Atom names[3] = {atom(buf_str(&family)), is.mono    ? ATOM("Courier")
                                             : is.serif ? ATOM("Times")
                                                        : ATOM("Helvetica")};
    names[2]      = is.mono ? ATOM("monospace") : is.serif ? ATOM("serif") : ATOM("sans-serif");
    FontDesc want = {.families  = names,
                     .nfamilies = 3,
                     .size      = 16,
                     .weight    = is.bold ? 700 : 400,
                     .stretch = has_word(name, "Condensed") || has_word(name, "Narrow") ? 75 : 100,
                     .style   = is.italic};
    f->stack      = fontstack_get(fonts, &want);
    Font* primary = fontstack_primary(f->stack);
    f->bold       = is.bold && font_weight(primary) < 600 ? 0.03f : 0;
    f->skew       = is.italic && !font_italic(primary) ? 0.2f : 0;
    FontMetrics m = font_metrics(primary, 1000);
    f->ascent     = f->ascent ? f->ascent : m.ascent / 1000;
    f->descent    = f->descent ? f->descent : -m.descent / 1000;
    buf_free(&family);
}

/**
 * Load the font program that a descriptor embeds; the bytes are kept in *file.
 * @param d (PdfFile*)
 * @param f (PdfFont*)
 * @param desc (Obj)
 * @param file (Buf*)
 * @return (bool)
 */
static bool load_program(PdfFile* d, PdfFont* f, Obj desc, Buf* file) {
    static const char* const keys[] = {"FontFile", "FontFile2", "FontFile3"};
    for (size_t i = 0; i < ARRAY_LEN(keys); i++) {
        Obj o = pdf_get(d, desc, keys[i]);
        if (o.kind != PO_STREAM)
            continue;
        file->n = 0;
        pdf_decode(d, o, file);
        if (fontfile_load(&f->prog, buf_str(file)))
            return true;
        fontfile_free(&f->prog);
    }
    return false;
}

/**
 * Tell whether bytes are an sfnt file with TrueType outlines.
 * @param b (const Buf*)
 * @return (bool)
 */
static bool is_truetype(const Buf* b) {
    return b->n > 4 &&
           (!memcmp(b->p, "\0\1\0\0", 4) || !memcmp(b->p, "true", 4) || !memcmp(b->p, "ttcf", 4));
}

typedef struct Encoding {
    const u16* base;
    Str names[256];
    bool any;
} Encoding;

/**
 * Read the Encoding entry of a simple font.
 * @param d (PdfFile*)
 * @param dict (Obj)
 * @param e (Encoding*)
 * @return (void)
 */
static void read_encoding(PdfFile* d, Obj dict, Encoding* e) {
    Obj o = pdf_get(d, dict, "Encoding");
    memset(e, 0, sizeof *e);
    e->any = o.kind == PO_NAME || o.kind == PO_DICT;
    if (o.kind == PO_NAME)
        e->base = encoding_named(obj_str(o));
    if (o.kind != PO_DICT)
        return;
    e->base  = encoding_named(obj_str(pdf_get(d, o, "BaseEncoding")));
    Obj diff = pdf_get(d, o, "Differences");
    int code = 0;
    for (u32 i = 0; diff.kind == PO_ARRAY && i < diff.n; i++) {
        Obj v = pdf_at(d, diff, i);
        if (v.kind == PO_INT)
            code = obj_int(v, 0);
        else if (v.kind == PO_NAME && code >= 0 && code < 256)
            e->names[code++] = obj_str(v);
    }
}

/**
 * Read the number in glyph names such as g12, glyph12 or cid12, which only count; -1: other.
 * @param name (Str)
 * @return (int)
 */
static int numbered_glyph(Str name) {
    size_t i = 0;
    while (i < name.n && !ch_digit(name.p[i]))
        i++;
    Str head = str_sub(name, 0, i);
    if (i == name.n || name.n - i > 5 ||
        !(str_eq(head, S("g")) || str_eq(head, S("glyph")) || str_eq(head, S("cid")) ||
          str_eq(head, S("index")) || str_eq(head, S("G"))))
        return -1;
    int v = 0;
    if (name.n == 5 && name.p[0] == 'g' && ch_hex(name.p[4]) >= 0) {
        for (i = 1; i < 5; i++)
            v = ch_hex(name.p[i]) < 0 || v < 0 ? -1 : v << 4 | ch_hex(name.p[i]);
        return v;
    }
    for (; i < name.n && ch_digit(name.p[i]); i++)
        v = v * 10 + name.p[i] - '0';
    return v;
}

/**
 * Find the glyph of a code in a Type 1 or CFF font.
 * @param f (const PdfFont*)
 * @param e (const Encoding*)
 * @param c (int)
 * @param cp (u32)
 * @return (u32)
 */
static u32 named_glyph(const PdfFont* f, const Encoding* e, int c, u32 cp) {
    const FontProgram* fp = &f->prog;
    int g                 = -1;
    if (fp->cids)
        return (u32)c < (u32)fp->nglyphs ? (u32)c : 0;
    if (e->names[c].n)
        g = fontfile_glyph(fp, e->names[c]);
    else if (e->base) {
        const char* name = cp ? cp_glyph_name(cp) : NULL;
        g                = name ? fontfile_glyph(fp, str_c(name)) : -1;
    } else
        return fp->encoding[c];
    if (g < 0 && cp) {
        for (int i = 0; i < fp->nglyphs && g < 0; i++)
            if (glyph_name_cp(str_c(fp->names[i])) == cp)
                g = i;
    }
    if (g >= 0 || !e->names[c].n)
        return g >= 0 ? (u32)g : fp->encoding[c];
    for (g = 0; g < fp->nglyphs && strcmp(fp->names[g], ".notdef") != 0;)
        g++;
    return (u32)g;
}

/**
 * Return the encoding that a font has by itself. latin: it is a TrueType font of letters.
 * @param name (Str)
 * @param latin (bool)
 * @return (const u16*)
 */
static const u16* own_encoding(Str name, bool latin) {
    if (has_word(name, "ZapfDingbats") || has_word(name, "Dingbats"))
        return encoding_symbol(true);
    if (str_ends(name, S("Symbol")) || str_starts(name, S("Symbol")))
        return encoding_symbol(false);
    return latin ? encoding_named(S("WinAnsiEncoding")) : encoding_standard();
}

/**
 * Return the glyph of a code in an embedded TrueType font. ask: go by the character too.
 * @param file (const Buf*)
 * @param e (const Encoding*)
 * @param c (int)
 * @param cp (u32)
 * @param ask (bool)
 * @return (u32)
 */
static u32 truetype_code(const Buf* file, const Encoding* e, int c, u32 cp, bool ask) {
    u32 g      = truetype_glyph(buf_str(file), (u32)c, ask ? cp : 0);
    int number = numbered_glyph(e->names[c]);
    return number >= 0 && (!g || !cp) ? (u32)number : g;
}

/**
 * Fill in glyph and character for the codes of a simple font.
 * @param d (PdfFile*)
 * @param f (PdfFont*)
 * @param dict (Obj)
 * @param desc (Obj)
 * @param file (const Buf*)
 * @return (void)
 */
static void map_codes(PdfFile* d, PdfFont* f, Obj dict, Obj desc, const Buf* file) {
    Encoding* e = xmalloc(sizeof *e);
    read_encoding(d, dict, e);
    Str name      = obj_str(pdf_get(d, dict, "BaseFont"));
    bool symbolic = obj_int(pdf_get(d, desc, "Flags"), 0) & 4, embedded = f->prog.font != NULL,
         tt         = embedded && is_truetype(file) && !f->prog.names && !f->prog.cids,
         codes_only = tt && symbolic && truetype_has_symbols(buf_str(file));
    const u16* own  = own_encoding(name, tt && !e->any && !symbolic);
    for (int c = 0; c < 256; c++) {
        u32 cp = e->names[c].n ? glyph_name_cp(e->names[c]) : e->base ? e->base[c] : own[c];
        if (tt)
            f->gid[c] = truetype_code(file, e, c, cp, !(codes_only || (symbolic && !e->any)));
        else if (embedded)
            f->gid[c] = named_glyph(f, e, c, cp);
        else if (cp) {
            f->sub[c] = fontstack_for_cp(f->stack, cp, 0);
            f->gid[c] = font_glyph(f->sub[c], cp);
        }
        if (embedded && !e->names[c].n && !e->base && f->prog.names && f->gid[c] &&
            f->gid[c] < (u32)f->prog.nglyphs) {
            u32 named = glyph_name_cp(str_c(f->prog.names[f->gid[c]]));
            cp        = named ? named : cp;
        }
        f->cp[c] = cp;
    }
    free(e);
}

/**
 * Read the widths of a simple font, in em.
 * @param d (PdfFile*)
 * @param f (PdfFont*)
 * @param dict (Obj)
 * @param desc (Obj)
 * @return (void)
 */
static void read_widths(PdfFile* d, PdfFont* f, Obj dict, Obj desc) {
    Obj w     = pdf_get(d, dict, "Widths");
    int first = obj_int(pdf_get(d, dict, "FirstChar"), 0);
    f32 unit = f->type3 ? 1 : 0.001f, missing = (f32)obj_num(pdf_get(d, desc, "MissingWidth"), 0);
    for (int c = 0; c < 256; c++) {
        i64 i       = (i64)c - first;
        f->width[c] = missing * unit;
        if (w.kind == PO_ARRAY && i >= 0 && i < w.n)
            f->width[c] = (f32)obj_num(pdf_at(d, w, (u32)i), 0) * unit;
        else if (w.kind != PO_ARRAY && !f->type3) {
            Font* font  = f->prog.font ? f->prog.font : f->sub[c];
            f32 adv     = font ? font_advance(font, f->gid[c], 1) : 0;
            f->width[c] = adv > 0 ? adv : missing ? missing * unit : 0.5f;
        }
    }
}

/**
 * Note the width of a CID.
 * @param f (PdfFont*)
 * @param cid (i64)
 * @param w (f32)
 * @return (void)
 */
static void set_cid_width(PdfFont* f, i64 cid, f32 w) {
    if (cid < 0 || cid > 65535)
        return;
    if (cid >= f->ncid_width) {
        u32 n        = (u32)MIN(MAX(cid + 1, (i64)f->ncid_width * 2), 65536);
        f->cid_width = xreallocarray(f->cid_width, n, sizeof *f->cid_width);
        for (u32 i = f->ncid_width; i < n; i++)
            f->cid_width[i] = NAN;
        f->ncid_width = n;
    }
    f->cid_width[cid] = w / 1000;
}

/**
 * Read the W array: "c [w w w]" and "first last w".
 * @param d (PdfFile*)
 * @param f (PdfFont*)
 * @param w (Obj)
 * @return (void)
 */
static void read_cid_widths(PdfFile* d, PdfFont* f, Obj w) {
    for (u32 i = 0; w.kind == PO_ARRAY && i + 1 < w.n;) {
        i64 first = obj_int(pdf_at(d, w, i), 0);
        Obj next  = pdf_at(d, w, i + 1);
        if (next.kind == PO_ARRAY) {
            for (u32 k = 0; k < next.n && k < 65536; k++)
                set_cid_width(f, first + k, (f32)obj_num(pdf_at(d, next, k), 0));
            i += 2;
            continue;
        }
        i64 last = MIN(obj_int(next, 0), 65535);
        f32 v    = (f32)obj_num(pdf_at(d, w, i + 2), 0);
        for (i64 c = MAX(first, 0); c <= last; c++)
            set_cid_width(f, c, v);
        i += 3;
    }
}

/**
 * Build the map from CIDs to glyphs.
 * @param d (PdfFile*)
 * @param f (PdfFont*)
 * @param cid_font (Obj)
 * @return (void)
 */
static void map_cids(PdfFile* d, PdfFont* f, Obj cid_font) {
    if (f->prog.cids) {
        f->ncid_gid = 65536;
        f->cid_gid  = xcalloc(f->ncid_gid, sizeof *f->cid_gid);
        for (int g = f->prog.nglyphs - 1; g >= 0; g--)
            f->cid_gid[f->prog.cids[g]] = (u16)g;
        return;
    }
    Obj map = pdf_get(d, cid_font, "CIDToGIDMap");
    if (map.kind != PO_STREAM)
        return;
    Buf b = {0};
    pdf_decode(d, map, &b);
    f->ncid_gid = (u32)MIN(b.n / 2, 65536);
    f->cid_gid  = xcalloc((size_t)f->ncid_gid + 1, sizeof *f->cid_gid);
    for (u32 i = 0; i < f->ncid_gid; i++)
        f->cid_gid[i] = (u16)((u8)b.p[2 * i] << 8 | (u8)b.p[2 * i + 1]);
    buf_free(&b);
}

/**
 * Read a composite font.
 * @param d (PdfFile*)
 * @param f (PdfFont*)
 * @param dict (Obj)
 * @return (void)
 */
static void read_composite(PdfFile* d, PdfFont* f, Obj dict) {
    Obj child    = pdf_at(d, pdf_get(d, dict, "DescendantFonts"), 0),
        desc     = pdf_get(d, child, "FontDescriptor");
    f->composite = true;
    f->encoding  = cmap_new(d, obj_raw(dict, "Encoding"), 0);
    cmap_to_cids(f->encoding);
    if (!f->encoding)
        f->encoding = cmap_new(d, obj_name("Identity-H"), 0);
    f->vertical      = cmap_vertical(f->encoding);
    f->default_width = (f32)obj_num(pdf_get(d, child, "DW"), 1000) / 1000;
    f32 dw2[2]       = {880, -1000};
    pdf_numbers(d, pdf_get(d, child, "DW2"), dw2, 2);
    f->default_vy = dw2[0] / 1000;
    f->default_w1 = dw2[1] / 1000;
    read_cid_widths(d, f, pdf_get(d, child, "W"));
    f->ascent  = (f32)obj_num(pdf_get(d, desc, "Ascent"), 0) / 1000;
    f->descent = (f32)obj_num(pdf_get(d, desc, "Descent"), 0) / 1000;
    Buf file   = {0};
    if (load_program(d, f, desc, &file))
        map_cids(d, f, child);
    else {
        Obj order = pdf_get(d, pdf_get(d, child, "CIDSystemInfo"), "Ordering");
        substitute(d, f, child, desc);
        f->codes_are_glyphs = str_eq(obj_str(order), S("Identity"));
    }
    buf_free(&file);
}

/**
 * Read a Type 3 font, whose glyphs are content streams.
 * @param d (PdfFile*)
 * @param f (PdfFont*)
 * @param dict (Obj)
 * @return (void)
 */
static void read_type3(PdfFile* d, PdfFont* f, Obj dict) {
    Encoding* e = xmalloc(sizeof *e);
    Obj procs   = pdf_get(d, dict, "CharProcs");
    f32 m[6] = {0.001f, 0, 0, 0.001f, 0, 0}, box[4] = {0};
    f->type3     = true;
    f->resources = pdf_get(d, dict, "Resources");
    pdf_numbers(d, pdf_get(d, dict, "FontMatrix"), m, 6);
    f->matrix = (Mat){m[0], m[1], m[2], m[3], m[4], m[5]};
    pdf_numbers(d, pdf_get(d, dict, "FontBBox"), box, 4);
    f->ascent  = box[3] * m[3];
    f->descent = box[1] * m[3];
    read_encoding(d, dict, e);
    for (int c = 0; c < 256; c++) {
        char z[128];
        if (!e->names[c].n || e->names[c].n >= sizeof z)
            continue;
        snprintf(z, sizeof z, STR_FMT, STR_ARG(e->names[c]));
        f->procs[c] = pdf_get(d, procs, z);
        f->cp[c]    = glyph_name_cp(e->names[c]);
    }
    free(e);
    read_widths(d, f, dict, (Obj){0});
}

/**
 * Read a simple font.
 * @param d (PdfFile*)
 * @param f (PdfFont*)
 * @param dict (Obj)
 * @return (void)
 */
static void read_simple(PdfFile* d, PdfFont* f, Obj dict) {
    Obj desc   = pdf_get(d, dict, "FontDescriptor");
    Buf file   = {0};
    f->ascent  = (f32)obj_num(pdf_get(d, desc, "Ascent"), 0) / 1000;
    f->descent = (f32)obj_num(pdf_get(d, desc, "Descent"), 0) / 1000;
    if (!load_program(d, f, desc, &file))
        substitute(d, f, dict, desc);
    map_codes(d, f, dict, desc, &file);
    read_widths(d, f, dict, desc);
    buf_free(&file);
}

/**
 * Get a font of the document, from the cache when it was read before; NULL when it is none.
 * @param d (PdfFile*)
 * @param ref (Obj)
 * @return (PdfFont*)
 */
PdfFont* pdf_font(PdfFile* d, Obj ref) {
    Obj dict = pdf_resolve(d, ref);
    if (dict.kind != PO_DICT)
        return NULL;
    uintptr_t key = ref.kind == PO_REF ? ref.n : (uintptr_t)dict.v;
    for (size_t i = 0; i < d->fonts.n; i++)
        if (d->fonts.p[i]->key == key)
            return d->fonts.p[i];
    if (d->fonts.n > 4096)
        return NULL;
    PdfFont* f = xcalloc(1, sizeof *f);
    f->key     = key;
    vec_push(&d->fonts, f);
    Obj type = pdf_get(d, dict, "Subtype");
    if (obj_is(type, "Type0"))
        read_composite(d, f, dict);
    else if (obj_is(type, "Type3"))
        read_type3(d, f, dict);
    else
        read_simple(d, f, dict);
    Obj unicode = pdf_get(d, dict, "ToUnicode");
    if (unicode.kind == PO_STREAM)
        f->to_unicode = cmap_new(d, unicode, 0);
    f->codes_are_unicode = f->composite && str_starts(obj_str(unicode), S("Identity"));
    if (f->ascent <= 0 || f->ascent > 3)
        f->ascent = 0.8f;
    if (f->descent >= 0 || f->descent < -3)
        f->descent = -0.2f;
    return f;
}

/**
 * Free a font.
 * @param f (PdfFont*)
 * @return (void)
 */
void pdf_font_free(PdfFont* f) {
    fontfile_free(&f->prog);
    cmap_free(f->encoding);
    cmap_free(f->to_unicode);
    free(f->cid_width);
    free(f->cid_gid);
    free(f);
}

/**
 * Squeeze or stretch a substitute glyph to the width that the document counts on.
 * @param font (Font*)
 * @param gid (u32)
 * @param want (f32)
 * @return (f32)
 */
static f32 fit_width(Font* font, u32 gid, f32 want) {
    f32 is = font_advance(font, gid, 1);
    if (is <= 0 || want <= 0)
        return 1;
    f32 by = want / is;
    return by > 0.98f && by < 1.02f ? 1 : CLAMP(by, 0.4f, 2.f);
}

/**
 * Look up a character of a composite font.
 * @param f (const PdfFont*)
 * @param c (FontChar*)
 * @return (void)
 */
static void composite_char(const PdfFont* f, FontChar* c) {
    u32 cid = cmap_cid(f->encoding, c->code, c->len);
    c->width =
        cid < f->ncid_width && !isnan(f->cid_width[cid]) ? f->cid_width[cid] : f->default_width;
    c->vx = c->width / 2;
    c->vy = f->default_vy;
    if (!c->ncp && f->codes_are_unicode)
        c->cp[c->ncp++] = c->code;
    if (!c->ncp)
        c->ncp = cmap_unicode(f->encoding, c->code, c->cp, 4);
    if (f->prog.font && cmap_legacy(f->encoding) && !f->prog.cids) {
        c->font = f->prog.font;
        c->gid  = c->ncp ? font_glyph(c->font, c->cp[0]) : 0;
    } else if (f->prog.font) {
        c->font = f->prog.font;
        c->gid  = f->cid_gid ? cid < f->ncid_gid ? f->cid_gid[cid] : 0 : cid;
    } else if (!c->ncp && f->codes_are_glyphs) {
        c->font = fontstack_primary(f->stack);
        c->gid  = cid;
    } else if (c->ncp) {
        c->font    = fontstack_for_cp(f->stack, c->cp[0], 0);
        c->gid     = font_glyph(c->font, c->cp[0]);
        c->stretch = f->vertical ? 1 : fit_width(c->font, c->gid, c->width);
    }
    c->space = c->len == 1 && c->code == 32;
}

/**
 * Take the next character from a string; returns the bytes used, 0 at the end.
 * @param f (const PdfFont*)
 * @param s (Str)
 * @param c (FontChar*)
 * @return (int)
 */
int font_next(const PdfFont* f, Str s, FontChar* c) {
    *c = (FontChar){.stretch = 1};
    if (!s.n)
        return 0;
    if (f->composite)
        c->len = cmap_next(f->encoding, s, &c->code);
    else {
        c->code = (u8)s.p[0];
        c->len  = 1;
    }
    if (f->to_unicode)
        c->ncp = cmap_unicode(f->to_unicode, c->code, c->cp, 4);
    if (f->composite) {
        composite_char(f, c);
        return c->len;
    }
    u32 i    = c->code & 255;
    c->gid   = f->gid[i];
    c->font  = f->prog.font ? f->prog.font : f->sub[i];
    c->width = f->width[i];
    c->space = i == 32;
    if (!c->ncp && f->cp[i]) {
        c->cp[0] = f->cp[i];
        c->ncp   = 1;
    }
    if (!f->prog.font && c->font)
        c->stretch = fit_width(c->font, c->gid, c->width);
    return 1;
}
