#include "internal.h"

#define MAX_CIDS 65000
#define MAX_STACK 48

/**
 * Append a number as a charstring or a dictionary has it; -32000 to 32000.
 * @param b (Buf*)
 * @param v (int)
 * @return (void)
 */
static void cff_int(Buf* b, int v) {
    if (v >= -107 && v <= 107) {
        buf_putc(b, (char)(v + 139));
    } else if (v >= 108 && v <= 1131) {
        buf_putc(b, (char)(247 + ((v - 108) >> 8)));
        buf_putc(b, (char)(v - 108));
    } else if (v <= -108 && v >= -1131) {
        buf_putc(b, (char)(251 + ((-v - 108) >> 8)));
        buf_putc(b, (char)(-v - 108));
    } else {
        buf_putc(b, 28);
        buf_putc(b, (char)(v >> 8));
        buf_putc(b, (char)v);
    }
}

typedef struct Pencil {
    Buf* b;
    int x, y;
    int n;
    u8 op;
    bool opened;
} Pencil;

/**
 * End the operator that is still collecting numbers.
 * @param p (Pencil*)
 * @return (void)
 */
static void pencil_end(Pencil* p) {
    if (p->n)
        buf_putc(p->b, (char)p->op);
    p->n = 0;
}

/**
 * Append the way from the last point to one in em units.
 * @param p (Pencil*)
 * @param q (Point)
 * @return (void)
 */
static void pencil_to(Pencil* p, Point q) {
    const int x = (int)lroundf(CLAMP(q.x, -15.f, 15.f) * 1000),
              y = (int)lroundf(CLAMP(-q.y, -15.f, 15.f) * 1000);
    cff_int(p->b, x - p->x);
    cff_int(p->b, y - p->y);
    p->x = x;
    p->y = y;
    p->n += 2;
}

/**
 * Get ready for the points of a line or curve.
 * @param p (Pencil*)
 * @param op (u8)
 * @param numbers (int) that it needs
 * @return (void)
 */
static void pencil_op(Pencil* p, u8 op, int numbers) {
    if (p->op != op || p->n + numbers > MAX_STACK)
        pencil_end(p);
    p->op = op;
}

/**
 * Write an outline in em units as a charstring.
 * @param o (const Path*)
 * @param adv (int)
 * @param b (Buf*)
 * @return (void)
 */
static void charstring(const Path* o, int adv, Buf* b) {
    Pencil p = {.b = b};
    Point at = {0}, q[3];
    cff_int(b, adv);
    size_t k = 0;
    for (size_t i = 0; i < o->verbs.n; i++) {
        const Point* s = o->pts.p + k;
        switch (o->verbs.p[i]) {
        case PATH_MOVE:
            pencil_end(&p);
            pencil_to(&p, s[0]);
            p.op = 21;
            pencil_end(&p);
            at = s[0];
            k++;
            break;
        case PATH_LINE:
            pencil_op(&p, 5, 2);
            pencil_to(&p, s[0]);
            at = s[0];
            k++;
            break;
        case PATH_QUAD:
        case PATH_CUBIC:
            pencil_op(&p, 8, 6);
            if (o->verbs.p[i] == PATH_QUAD) {
                q[0] = (Point){at.x + (s[0].x - at.x) * 2 / 3, at.y + (s[0].y - at.y) * 2 / 3};
                q[1] =
                    (Point){s[1].x + (s[0].x - s[1].x) * 2 / 3, s[1].y + (s[0].y - s[1].y) * 2 / 3};
                q[2] = s[1];
                k += 2;
            } else {
                memcpy(q, s, sizeof q);
                k += 3;
            }
            for (int j = 0; j < 3; j++)
                pencil_to(&p, q[j]);
            at = q[2];
            break;
        default:
            break;
        }
    }
    pencil_end(&p);
    buf_putc(b, 14);
}

/**
 * Find the font of the file for a font, or start one.
 * @param d (PdfDoc*)
 * @param f (const Font*)
 * @return (PdfFont*)
 */
PdfFont* font_of(PdfDoc* d, const Font* f) {
    for (size_t i = d->fonts.n; i-- > 0;)
        if (d->fonts.p[i]->f == f && d->fonts.p[i]->glyphs.n < MAX_CIDS)
            return d->fonts.p[i];
    PdfFont* pf = xcalloc(1, sizeof *pf);
    Buf name    = {0};
    Str fam     = font_family((Font*)f);
    pf->f       = f;
    pf->obj     = obj_new(d);
    font_ref((Font*)f);
    for (int i = 0, k = (int)d->fonts.n; i < 6; i++, k /= 26)
        buf_putc(&name, (char)('A' + k % 26));
    buf_putc(&name, '+');
    for (size_t i = 0; i < fam.n && i < 60; i++)
        if (ch_alpha(fam.p[i]) || ch_digit(fam.p[i]))
            buf_putc(&name, fam.p[i]);
    if (name.n == 7)
        buf_puts(&name, S("Font"));
    if (font_weight((Font*)f) >= 600)
        buf_puts(&name, S("-Bold"));
    pf->name = arena_str(&d->a, buf_str(&name));
    buf_free(&name);
    vec_push(&d->fonts, pf);
    font_cid(d, pf, 0, S(""));
    return pf;
}

/**
 * Return the CID of a glyph that stands for a text, adding it when it is new.
 * @param d (PdfDoc*)
 * @param pf (PdfFont*)
 * @param gid (u32)
 * @param text (Str)
 * @return (u32)
 */
u32 font_cid(PdfDoc* d, PdfFont* pf, u32 gid, Str text) {
    char small[64];
    Buf big = {0}, code = {0};
    Str key = {small, 4 + text.n};
    if (key.n > sizeof small) {
        buf_put(&big, &gid, 4);
        buf_puts(&big, text);
        key = buf_str(&big);
    } else {
        memcpy(small, &gid, 4);
        if (text.n)
            memcpy(small + 4, text.p, text.n);
    }
    uintptr_t cid = (uintptr_t)map_get(&pf->cids, key);
    if (!cid) {
        Path o        = {0};
        const f32 adv = CLAMP(font_advance((Font*)pf->f, gid, 1000), -30000.f, 30000.f);
        gfx_glyph_source()->outline((Font*)pf->f, gid, &o);
        const Rect r = path_bounds(&o);
        pf->box[0]   = MIN(pf->box[0], r.x);
        pf->box[1]   = MIN(pf->box[1], -r.y - r.h);
        pf->box[2]   = MAX(pf->box[2], r.x + r.w);
        pf->box[3]   = MAX(pf->box[3], -r.y);
        charstring(&o, (int)lroundf(adv), &code);
        path_free(&o);
        cid = pf->glyphs.n + 1;
        vec_push(&pf->glyphs, (PdfGlyph){gid, adv, arena_str(&d->a, text)});
        vec_push(&pf->code, arena_str(&d->a, buf_str(&code)));
        map_set(&pf->cids, key, (void*)cid);
        buf_free(&code);
    }
    buf_free(&big);
    return (u32)cid - 1;
}

/**
 * Append an INDEX of a CFF font.
 * @param b (Buf*)
 * @param v (const Str*)
 * @param n (size_t)
 * @return (void)
 */
static void cff_index(Buf* b, const Str* v, size_t n) {
    size_t at = 1;
    buf_putc(b, (char)(n >> 8));
    buf_putc(b, (char)n);
    if (!n)
        return;
    buf_putc(b, 4);
    for (size_t i = 0; i <= n; i++) {
        for (int k = 3; k >= 0; k--)
            buf_putc(b, (char)(at >> (8 * k)));
        if (i < n)
            at += v[i].n;
    }
    for (size_t i = 0; i < n; i++)
        buf_puts(b, v[i]);
}

/**
 * Append an operand of a dictionary with a length that does not depend on its value.
 * @param b (Buf*)
 * @param v (size_t)
 * @return (void)
 */
static void cff_offset(Buf* b, size_t v) {
    buf_putc(b, 29);
    for (int k = 3; k >= 0; k--)
        buf_putc(b, (char)(v >> (8 * k)));
}

/**
 * Write the font program: a CFF font with CIDs.
 * @param pf (const PdfFont*)
 * @param b (Buf*)
 * @return (void)
 */
static void cff_font(const PdfFont* pf, Buf* b) {
    const size_t n = pf->glyphs.n;

    Buf tail = {0}, top = {0}, fd = {0};
    size_t part[5];
    static const Str strings[] = {{"Adobe", 5}, {"Identity", 8}};

    enum { SIZE_TOP = 5 + 2 + 5 + 4 * 5 + 6, SIZE_FD = 7, SIZE_PRIVATE = 2 };

    const size_t head =
        4 + (2 + 1 + 8 + pf->name.n) + (2 + 1 + 8 + SIZE_TOP) + (2 + 1 + 12 + 13) + 2;
    part[0]          = head;
    const char set[] = {2, 0, 1, (char)((n - 2) >> 8), (char)(n - 2)};
    if (n > 1)
        buf_put(&tail, set, sizeof set);
    else
        buf_putc(&tail, 0);
    part[1]          = head + tail.n;
    const char sel[] = {3, 0, 1, 0, 0, 0, (char)(n >> 8), (char)n};
    buf_put(&tail, sel, sizeof sel);
    part[2] = head + tail.n;
    cff_index(&tail, pf->code.p, n);
    part[3] = head + tail.n;
    part[4] = part[3] + 2 + 1 + 8 + SIZE_FD;
    cff_int(&fd, SIZE_PRIVATE);
    cff_offset(&fd, part[4]);
    buf_putc(&fd, 18);
    cff_index(&tail, &(Str){fd.p, fd.n}, 1);
    cff_int(&tail, 0);
    buf_putc(&tail, 20);

    buf_put(b, "\1\0\4\4", 4);
    cff_index(b, &pf->name, 1);
    cff_int(&top, 391);
    cff_int(&top, 392);
    cff_int(&top, 0);
    buf_put(&top, "\14\36", 2);
    buf_putc(&top, 28);
    buf_putc(&top, (char)(n >> 8));
    buf_putc(&top, (char)n);
    buf_put(&top, "\14\42", 2);
    cff_offset(&top, part[0]);
    buf_putc(&top, 15);
    cff_offset(&top, part[2]);
    buf_putc(&top, 17);
    cff_offset(&top, part[3]);
    buf_put(&top, "\14\44", 2);
    cff_offset(&top, part[1]);
    buf_put(&top, "\14\45", 2);
    cff_index(b, &(Str){top.p, top.n}, 1);
    cff_index(b, strings, 2);
    cff_index(b, NULL, 0);
    if (b->n != head)
        panic("pdf: a font header of %zu bytes, not %zu", b->n, head);
    buf_puts(b, buf_str(&tail));
    buf_free(&tail);
    buf_free(&top);
    buf_free(&fd);
}

/**
 * Write the map from CIDs to text.
 * @param pf (const PdfFont*)
 * @param b (Buf*)
 * @return (void)
 */
static void unicode_map(const PdfFont* pf, Buf* b) {
    buf_puts(b, S("/CIDInit/ProcSet findresource begin\n12 dict begin\nbegincmap\n"
                  "/CIDSystemInfo<</Registry(Adobe)/Ordering(UCS)/Supplement 0>>def\n"
                  "/CMapName/Adobe-Identity-UCS def\n/CMapType 2 def\n"
                  "1 begincodespacerange\n<0000><FFFF>\nendcodespacerange\n"));
    for (size_t i = 1; i < pf->glyphs.n;) {
        const size_t n = MIN(pf->glyphs.n - i, 100);
        buf_printf(b, "%zu beginbfchar\n", n);
        for (size_t end = i + n; i < end; i++) {
            const Str t = str_cut(pf->glyphs.p[i].text, 200);
            u16 w[201];
            const size_t k = utf8_to_utf16(t, w);
            buf_printf(b, "<%04zX><", i);
            for (size_t j = 0; j < k; j++)
                buf_printf(b, "%04X", w[j]);
            buf_puts(b, S(">\n"));
        }
        buf_puts(b, S("endbfchar\n"));
    }
    buf_puts(b, S("endcmap\nCMapName currentdict/CMap defineresource pop\nend\nend\n"));
}

/**
 * Write a font with everything that belongs to it.
 * @param d (PdfDoc*)
 * @param pf (PdfFont*)
 * @return (void)
 */
void font_put(PdfDoc* d, PdfFont* pf) {
    const int cid = obj_new(d), desc = obj_new(d), file = obj_new(d), uni = obj_new(d);
    const FontMetrics m = font_metrics((Font*)pf->f, 1000);
    Buf b = {0}, data = {0};
    buf_printf(&b,
               "<</Type/Font/Subtype/Type0/BaseFont/%.*s/Encoding/Identity-H"
               "/DescendantFonts[%d 0 R]/ToUnicode %d 0 R>>",
               STR_ARG(pf->name), cid, uni);
    obj_put(d, pf->obj, buf_str(&b));
    b.n = 0;
    buf_printf(&b,
               "<</Type/Font/Subtype/CIDFontType0/BaseFont/%.*s/FontDescriptor %d 0 R"
               "/CIDSystemInfo<</Registry(Adobe)/Ordering(Identity)/Supplement 0>>/DW 1000/W[0[",
               STR_ARG(pf->name), desc);
    for (size_t i = 0; i < pf->glyphs.n; i++)
        put_num(&b, pf->glyphs.p[i].adv);
    buf_puts(&b, S("]]>>"));
    obj_put(d, cid, buf_str(&b));
    b.n = 0;
    buf_printf(&b, "<</Type/FontDescriptor/FontName/%.*s/Flags %d/FontBBox[", STR_ARG(pf->name),
               font_italic((Font*)pf->f) ? 68 : 4);
    for (int i = 0; i < 4; i++)
        put_num(&b, roundf(pf->box[i] * 1000));
    buf_printf(&b, "]/ItalicAngle %d/Ascent %d/Descent %d/CapHeight %d/StemV 80/FontFile3 %d 0 R>>",
               font_italic((Font*)pf->f) ? -12 : 0, (int)m.ascent, -(int)m.descent, (int)m.ascent,
               file);
    obj_put(d, desc, buf_str(&b));
    cff_font(pf, &data);
    obj_stream(d, file, S("/Subtype/CIDFontType0C"), buf_str(&data));
    data.n = 0;
    unicode_map(pf, &data);
    obj_stream(d, uni, S(""), buf_str(&data));
    buf_free(&b);
    buf_free(&data);
}

/**
 * Free a font of the file.
 * @param pf (PdfFont*)
 * @return (void)
 */
void font_free(PdfFont* pf) {
    font_unref((Font*)pf->f);
    vec_free(&pf->glyphs);
    vec_free(&pf->code);
    map_free(&pf->cids);
    free(pf);
}
