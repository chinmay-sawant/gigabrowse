#include "fuzz.h"
#if __has_include("../src/pdfread/internal.h")
#include "../src/pdfread/internal.h"
#include "../src/text/internal.h"
#include "../tests/pdfread/make_pdf.h"

enum { PAGE_MS = 1500 };

/**
 * Look at one page in every way: draw it, take its text, its links and its fields.
 * @param d (PdfFile*)
 * @param page (int)
 * @return (void)
 */
static void look_at(PdfFile* d, int page) {
    f32 w, h;
    pdf_page_size(d, page, &w, &h);
    if (!(w >= 1 && w <= 14400 && h >= 1 && h <= 14400))
        panic("a page of %g by %g", (f64)w, (f64)h);
    f32 scale    = MIN(1.f, 200 / MAX(w, h));
    Surface* s   = surface_new((int)(w * scale) + 1, (int)(h * scale) + 1);
    f64 until    = now_ms() + PAGE_MS;
    PdfRender* r = pdf_render_new(d, page, (Mat){scale, 0, 0, scale, 0, 0}, s);
    while (now_ms() < until && !pdf_render_step(r, 20)) {
    }
    pdf_render_free(r);
    surface_free(s);
    PdfText* t = pdf_text(d, page);
    for (int i = 0; i < t->n; i++)
        if (t->c[i].off > t->text.n)
            panic("a character beyond the end of the text");
    pdf_text_free(t);
    PdfLink links[4];
    PdfField f[4];
    for (int i = pdf_links(d, page, links, 4); i-- > 0;)
        if (links[i].to.page >= pdf_page_count(d))
            panic("a link to a page that is not there");
    if (pdf_fields(d, page, f, 4) > 0) {
        Buf out = {0};
        pdf_set_field(d, f[0].id, S("x"));
        pdf_save(d, &out);
        PdfStatus st;
        pdf_close(pdf_open(&out, &st));
    }
}

/**
 * Open a file and look at its first pages and its outline.
 * @param in (Str)
 * @return (void)
 */
static void run_pdf(Str in) {
    Buf b = {0};
    PdfStatus st;
    buf_puts(&b, in);
    PdfFile* d = pdf_open(&b, &st);
    if (st == PDF_LOCKED && d)
        pdf_unlock(d, S("pw"));
    for (int i = 0; d && i < MIN(pdf_page_count(d), 2); i++)
        look_at(d, i);
    if (d) {
        const PdfOutline* o;
        pdf_contents(d, &o);
        pdf_title(d);
    }
    pdf_close(d);
}

/**
 * Decode a JBIG2 picture.
 * @param in (Str) two bytes for its size, one for the length of the shared part, then both parts
 * @return (void)
 */
static void run_jbig2(Str in) {
    int w = 1 + fuzz_byte(&in) * 2, h = 1 + fuzz_byte(&in);
    size_t cut = fuzz_byte(&in);
    Buf out    = {0};
    jbig2_decode(str_sub(in, 0, MIN(cut, in.n)), str_sub(in, MIN(cut, in.n), in.n), w, h, &out);
    buf_free(&out);
}

/**
 * Decode a JPEG 2000 picture.
 * @param in (Str)
 * @return (void)
 */
static void run_jpx(Str in) {
    JpxImage im = {0};
    if (jpx_decode(in, &im)) {
        u32 sum  = 0;
        size_t n = (size_t)im.w * (size_t)im.h * (size_t)im.n;
        for (size_t i = 0; i < n; i += 1 + n / 100000)
            sum += im.px[i];
        sum += n ? im.px[n - 1] : 0u;
        if (sum == 1 && im.w < 0)
            panic("a picture without a size");
        free(im.px);
    }
}

/**
 * Decode a fax picture.
 * @param in (Str) four bytes for the settings, then the picture
 * @return (void)
 */
static void run_fax(Str in) {
    u8 how   = fuzz_byte(&in);
    int cols = fuzz_byte(&in) * 9 + (how >> 5), rows = fuzz_byte(&in);
    Buf out = {0};
    ccitt_decode(in, how % 3 - 1, cols, rows, how & 4, how & 8, &out);
    buf_free(&out);
}

/**
 * Read a character map and look characters up in it.
 * @param in (Str) a line of characters, then the map
 * @return (void)
 */
static void run_cmap(Str in) {
    Str s   = fuzz_line(&in);
    CMap* m = cmap_parse(in);
    for (int k = 0; m && k < 2; k++) {
        u32 code, out[8];
        for (Str rest = s; rest.n;) {
            int n = cmap_next(m, rest, &code);
            if (n < 1 || (size_t)n > rest.n)
                panic("a code of %d bytes where %zu are left", n, rest.n);
            cmap_cid(m, code, n);
            cmap_unicode(m, code, out, ARRAY_LEN(out));
            rest = str_sub(rest, (size_t)n, rest.n);
        }
        cmap_to_cids(m);
    }
    cmap_free(m);
}

/**
 * Load an embedded font and take the outlines of its first glyphs.
 * @param in (Str)
 * @return (void)
 */
static void run_type1(Str in) {
    FontProgram fp = {0};
    truetype_has_symbols(in);
    truetype_glyph(in, 65, 65);
    if (fontfile_load(&fp, in)) {
        fontfile_glyph(&fp, S("A"));
        Path p = {0};
        for (u32 g = 0; g < 8; g++) {
            p.verbs.n = p.pts.n = 0;
            font_outline(fp.font, g, &p);
        }
        path_free(&p);
    }
    fontfile_free(&fp);
}

/**
 * Make a file with something of everything, once for each kind of picture.
 * @param give (void (*)(Str seed))
 * @return (void)
 */
static void pdf_seeds(void (*give)(Str seed)) {
    static const char* const pictures[] = {
        "/ColorSpace/DeviceRGB/BitsPerComponent 8/Filter/JPXDecode",
        "/ColorSpace/DeviceGray/BitsPerComponent 1/Filter/CCITTFaxDecode/DecodeParms<</K -1"
        "/Columns 16/Rows 16>>",
        "/ColorSpace/DeviceGray/BitsPerComponent 1/Filter/JBIG2Decode",
        "/ColorSpace[/Indexed/DeviceRGB 3<000000ff000000ff000000ff>]/BitsPerComponent 2/Filter"
        "[/ASCIIHexDecode/RunLengthDecode]/SMask 7 0 R",
        "/ImageMask true/BitsPerComponent 1/Decode[1 0]/Filter/ASCII85Decode",
        "/ColorSpace[/ICCBased 13 0 R]/BitsPerComponent 16/Filter/LZWDecode/DecodeParms"
        "<</Predictor 12/Colors 3/Columns 16>>/Mask[0 5 0 5 0 5]",
    };
    static const u8 fax[] = {0x33, 0x17, 0xFF, 0xFF, 0xFF, 0xF0, 0x01, 0x00, 0x10};
    for (size_t i = 0; i < ARRAY_LEN(pictures); i++) {
        Maker m = {0};
        char dict[512];
        put_page(&m, "",
                 "q 50 0 0 50 10 10 cm /X1 Do Q BT /F1 12 Tf 10 80 Td [(Hello) -200 (there)] TJ "
                 "/F2 9 Tf 0 -20 Td (more) Tj ET q /Pattern cs /P1 scn 100 0 50 100 re f Q /S1 sh "
                 "/G1 gs 0 1 1 0 k 0 0 30 30 re B* 10 10 m 20 90 80 90 90 10 c [4 2] 1 d S /X2 Do");
        put_obj(&m, 3,
                "<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 100]/Contents 4 0 R/Resources<</Font<<"
                "/F1 5 0 R/F2 14 0 R>>/XObject<</X1 7 0 R/X2 13 0 R>>/Pattern<</P1 11 0 R>>/Shading"
                "<</S1 12 0 R>>/ExtGState<</G1<</ca .5/BM/Darken/SMask<</S/Alpha/G 13 0 R>>>>>>>>"
                "/Annots[8 0 R<</Subtype/Link/Rect[10 10 60 30]/Dest[3 0 R/XYZ 5 40 0]>>"
                "<</Subtype/Link/Rect[70 10 90 30]/A<</S/URI/URI(https://a.test/)>>>>]>>");
        snprintf(dict, sizeof dict, "/Subtype/Image/Width 16/Height 16%s", pictures[i]);
        put_stream(&m, 7, dict,
                   i ? str_n((const char*)fax, sizeof fax)
                     : str_n((const char*)jpx_sample, sizeof jpx_sample));
        put_obj(&m, 8,
                "<</Subtype/Widget/FT/Tx/T(name)/V(old)/Rect[10 10 100 30]/DA(/F1 12 Tf 0 g)>>");
        put_obj(&m, 9, "<</First 10 0 R/Last 10 0 R/Count 1>>");
        put_obj(&m, 10, "<</Title(One)/Parent 9 0 R/Dest[3 0 R/Fit]>>");
        put_stream(&m, 11,
                   "/PatternType 1/PaintType 1/TilingType 1/BBox[0 0 9 9]/XStep 9/YStep 9/Resources"
                   "<<>>",
                   S("1 0 0 rg 0 0 5 5 re f"));
        put_obj(&m, 12,
                i % 2
                    ? "<</ShadingType 3/ColorSpace/DeviceRGB/Coords[50 50 0 50 50 40]/Function<<"
                      "/FunctionType 2/Domain[0 1]/C0[1 0 0]/C1[0 0 1]/N 1.5>>/Extend[true true]>>"
                    : "<</ShadingType 2/ColorSpace[/Separation/Red/DeviceRGB 15 0 R]/Coords"
                      "[0 0 200 0]/Function<</FunctionType 3/Domain[0 1]/Bounds[.5]/Encode"
                      "[0 1 1 0]/Functions[<</FunctionType 2/Domain[0 1]/N 1>><</FunctionType 2"
                      "/Domain[0 1]/N 2>>]>>>>");
        put_stream(&m, 13, "/N 3/Subtype/Form/BBox[0 0 200 100]/Group<</S/Transparency/I true>>",
                   S("0.5 g 0 0 100 100 re f"));
        put_obj(&m, 14,
                "<</Type/Font/Subtype/Type0/BaseFont/X/Encoding/Identity-H/ToUnicode 16 0 R"
                "/DescendantFonts[<</Subtype/CIDFontType2/BaseFont/X/CIDSystemInfo<</Registry"
                "(Adobe)/Ordering(Japan1)>>/DW 500/W[1[500 600]5 9 700]/CIDToGIDMap/Identity>>]>>");
        put_stream(&m, 15, "/FunctionType 4/Domain[0 1]/Range[0 1 0 1 0 1]",
                   S("{dup 0.5 gt{1 exch sub}{2 mul}ifelse dup dup 3 1 roll}"));
        put_stream(&m, 16, "",
                   S("1 begincodespacerange <0000> <ffff> endcodespacerange 1 beginbfrange <0001> "
                     "<0009> <0041> endbfrange"));
        m.at[1] = m.b.n;
        put_obj(&m, 1,
                "<</Type/Catalog/Pages 2 0 R/Outlines 9 0 R/AcroForm<</Fields[8 0 R]/DR<</Font<</F1"
                " 5 0 R>>>>>>>>");
        put_end(&m, "/Info<</Title(T)>>");
        give(buf_str(&m.b));
        buf_free(&m.b);
    }
}

/**
 * Give the picture of the tests.
 * @param give (void (*)(Str seed))
 * @return (void)
 */
static void jpx_seeds(void (*give)(Str seed)) {
    give(str_n((const char*)jpx_sample, sizeof jpx_sample));
}

static const Str pdf_plain[] = {S("%PDF-1.7\n1 0 obj<</Type/Catalog/Pages 2 0 R>>endobj 2 0 obj<<"
                                  "/Kids[3 0 R]/Count 1>>endobj 3 0 obj<</Type/Page>>endobj")};
static const Str jpx_plain[] = {S("\xFF\x4F\xFF\x51")};

static const Str jbig2_seeds[] = {
    S("\x20\x38\0\0\0\0\0\x30\0\1\0\0\0\x13\0\0\0\x40\0\0\0\x38\0\0\0\0\0\0\0\0\1\0\0\0\0\0\1\0\1\1"
      "\0\0\0\x1C\0\1\0\0\0\2\0\0\0\2\xE5\xCD\xF8\0\x79\xE0\x84\x10\x81\xF0\x82\x10\x86\x10\x79\xF0"
      "\0\x80\0\0\0\2\7\x42\0\2\1\0\0\0\x31\0\0\0\x25\0\0\0\x08\0\0\0\4\0\0\0\1\0\x0C\x09\0\x10\0\0"
      "\0\5\1\x10\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\x0C\x40\7\x08\x70\x41\xD0"),
    S("\x20\x38\0\0\0\0\3\x10\0\1\0\0\0\x1F\1\x04\4\0\0\0\x0F\x90\x71\x6B\x6D\x99\xA7\xAA\x49\x7D"
      "\xF2\xE5\x48"
      "\x1F\xDC\x68\xBC\x6E\x40\xBB\xFF\xAC\0\0\0\x05\x26\0\1\0\0\0\x20\0\0\0\x36\0\0\0\x2C\0\0\0\4"
      "\0\0\0\x0B\0\x08\3\xFF\xFD\xFF\2\xFE\xFE\xFE\4\xEE\xED\x87\xFB\xCB\x2B\xFF\xAC"),
};
static const Str fax_seeds[]  = {S("\0\2\x10\x33\x17\xFF\xFF\xFF\xF0\1\0\x10"),
                                 S("\1\2\x10\0\1\x35\x26\xA1\x98\0\1\x35"),
                                 S("\x0A\2\x10\0\1\x9A\xA8\x4D\x43\x50\0\1")};
static const Str cmap_seeds[] = {
    S("\0A\0B\x81\x40\n/CMapName /X def /WMode 1 def 2 begincodespacerange <00> <7f> <8140> <9ffc> "
      "endcodespacerange 1 begincidrange <0000> <00ff> 1 endcidrange 1 begincidchar <41> 7 "
      "endcidchar 2 beginbfchar <0041> <00660069> <42> /Alpha endbfchar 1 beginbfrange <01> <03> "
      "[<0041> <d83dde00> <43>] endbfrange 1 beginnotdefrange <00> <1f> 1 endnotdefrange"),
};
static const Str type1_seeds[] = {
    S("%!PS-AdobeFont-1.0: X\n/FontMatrix [0.001 0 0 0.001 0 0] readonly def /Encoding 256 array "
      "dup 65 /A put readonly def currentfile eexec\n"
      "/lenIV -1 def /Subrs 1 array dup 0 3 RD abc NP /CharStrings 2 dict dup begin /.notdef 3 RD "
      "\x8B\x8B\x0D ND /A 5 RD \x8B\xF7\x01\x0D\x0E ND end"),
    S("\1\0\4\1\0\1\1\1\2X\0\1\1\1\5\x1C\0\x20\x11\0\0\0\0\0\1\1\1\2\x0E"),
};

#define TARGET(name) {#name, run_##name, name##_seeds, ARRAY_LEN(name##_seeds), NULL}

const FuzzTarget fuzz_targets[] = {{"pdf", run_pdf, pdf_plain, 1, pdf_seeds},
                                   {"jpx", run_jpx, jpx_plain, 1, jpx_seeds},
                                   TARGET(jbig2),
                                   TARGET(fax),
                                   TARGET(cmap),
                                   TARGET(type1),
                                   {0}};
#else
const FuzzTarget fuzz_targets[] = {{0}};
#endif
