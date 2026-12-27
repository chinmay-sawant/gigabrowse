#include "../shrink.h"
#include "make_pdf.h"
#include <stdlib.h>

static u64 seed = 0x9E3779B97F4A7C15;

/**
 * Returns a number below n.
 * @param n (u32)
 * @return (u32)
 */
static u32 rnd(u32 n) {
    seed ^= seed << 13;
    seed ^= seed >> 7;
    seed ^= seed << 17;
    return n ? (u32)(seed >> 32) % n : 0;
}

/**
 * Makes a file with something of everything.
 * @param out (Buf*)
 * @return (void)
 */
static void sample(Buf* out) {
    Maker m = {0};
    put_page(
        &m,
        "/Annots[8 0 R<</Subtype/Link/Rect[10 10 60 30]/Dest[3 0 R/XYZ 5 40 0]>>"
        "<</Subtype/Link/Rect[70 10 90 30]/A<</S/URI/URI(https://example.com/a)>>>>]",
        "q 50 0 0 50 10 10 cm /X1 Do Q BT /F1 12 Tf 10 80 Td [(Hello) -200 (there)] TJ /F2 9 Tf "
        "0 -20 Td (more) Tj ET q /Pattern cs /P1 scn 100 0 50 100 re f Q /S1 sh /G1 gs 0 1 1 0 k "
        "0 0 30 30 re B* 10 10 m 20 90 80 90 90 10 c [4 2] 1 d S /X2 Do");
    m.at[3] = m.b.n;
    put_obj(&m, 3,
            "<</Type/Page/Parent 2 0 R/MediaBox[0 0 200 100]/Contents 4 0 R/Resources<</Font<<"
            "/F1 5 0 R/F2 6 0 R>>/XObject<</X1 7 0 R/X2 13 0 R>>/Pattern<</P1 11 0 R>>/Shading<<"
            "/S1 12 0 R>>/ExtGState<</G1<</ca .5/BM/Darken/SMask<</S/Alpha/G 13 0 R>>>>>>>>/Annots"
            "[8 0 R<</Subtype/Link/Rect[10 10 60 30]/Dest[3 0 R/XYZ 5 40 0]>>]>>");
    static const u8 g4[] = {0x33, 0x17, 0xFF, 0xFF, 0xFF, 0xF0, 0x01, 0x00, 0x10};
    int kind             = (int)rnd(3);
    if (kind == 0)
        put_stream(&m, 7,
                   "/Subtype/Image/Width 16/Height 16/ColorSpace/DeviceRGB/BitsPerComponent "
                   "8/Filter/JPXDecode",
                   str_n((const char*)jpx_sample, sizeof jpx_sample));
    else
        put_stream(&m, 7,
                   kind == 1
                       ? "/Subtype/Image/Width 16/Height 16/ColorSpace/DeviceGray"
                         "/BitsPerComponent 1/Filter/CCITTFaxDecode/DecodeParms<</K -1/Columns "
                         "16/Rows 16>>"
                       : "/Subtype/Image/Width 16/Height 16/ColorSpace/DeviceGray"
                         "/BitsPerComponent 1/Filter/JBIG2Decode",
                   str_n((const char*)g4, sizeof g4));
    put_obj(&m, 8, "<</Subtype/Widget/FT/Tx/T(name)/V(old)/Rect[10 10 100 30]/DA(/F1 12 Tf 0 g)>>");
    put_obj(&m, 9, "<</First 10 0 R/Last 10 0 R/Count 1>>");
    put_obj(&m, 10, "<</Title(One)/Parent 9 0 R/Dest[3 0 R/Fit]>>");
    put_stream(
        &m, 11,
        "/PatternType 1/PaintType 1/TilingType 1/BBox[0 0 10 10]/XStep 10/YStep 10/Resources<<>>",
        S("1 0 0 rg 0 0 5 5 re f"));
    put_obj(
        &m, 12,
        "<</ShadingType 3/ColorSpace/DeviceRGB/Coords[50 50 0 50 50 40]/Function<</FunctionType "
        "2/Domain[0 1]/C0[1 0 0]/C1[0 0 1]/N 1.5>>/Extend[true true]>>");
    put_stream(&m, 13, "/Subtype/Form/BBox[0 0 200 100]/Group<</S/Transparency/I true>>",
               S("0.5 g 0 0 100 100 re f"));
    m.at[1] = m.b.n;
    put_obj(&m, 1,
            "<</Type/Catalog/Pages 2 0 R/Outlines 9 0 R/AcroForm<</Fields[8 0 R]/DR<</Font<</F1 5 "
            "0 R>>>>>>>>");
    put_end(&m, "");
    *out = m.b;
}

/**
 * Damages some bytes: other values, other digits, parts cut, copied or repeated.
 * @param b (Buf*)
 * @return (void)
 */
static void damage(Buf* b) {
    for (u32 i = 1 + rnd(8); i-- && b->n > 16;) {
        u32 at = rnd((u32)b->n), n = rnd(MIN((u32)b->n - at, 64)), to = rnd((u32)b->n - n);
        switch (rnd(7)) {
        case 0:
            b->p[at] = (char)rnd(256);
            break;
        case 1:
            b->p[at] ^= (char)(1 << rnd(8));
            break;
        case 2:
            for (u32 k = at; k < b->n && k < at + 200; k++)
                if (b->p[k] >= '0' && b->p[k] <= '9') {
                    b->p[k] = (char)('0' + rnd(10));
                    break;
                }
            break;
        case 3:
            memmove(b->p + to, b->p + at, n);
            break;
        case 4:
            memmove(b->p + at, b->p + at + n, b->n - at - n);
            b->n -= n;
            break;
        case 5:
            memset(b->p + at, (int)rnd(2) * 255, n);
            break;
        default:
            if (!rnd(6))
                b->n = MAX(at, 16u);
        }
    }
}

/**
 * Opens a file and uses all there is.
 * @param b (Buf*)
 * @return (void)
 */
static void use(Buf* b) {
    PdfStatus st;
    f64 t0     = cpu_ms();
    PdfFile* d = pdf_open(b, &st);
    if (st == PDF_LOCKED)
        pdf_unlock(d, S("pw"));
    int pages = d ? MIN(pdf_page_count(d), 2) : 0;
    for (int i = 0; i < pages; i++) {
        PdfField f[4];
        PdfLink l[4];
        surface_free(draw_page(d, i, .5f));
        PdfText* t = pdf_text(d, i);
        for (int k = 0; k < t->n; k++)
            CHECK(t->c[k].off <= t->text.n);
        pdf_text_free(t);
        pdf_links(d, i, l, 4);
        if (pdf_fields(d, i, f, 4) > 0) {
            Buf out = {0};
            pdf_set_field(d, f[0].id, S("x"));
            pdf_save(d, &out);
            buf_free(&out);
        }
    }
    const PdfOutline* o;
    if (d)
        pdf_contents(d, &o);
    pdf_close(d);
    CHECK(cpu_ms() - t0 < 60000);
}

/**
 * Uses one file.
 * @param in (Str)
 * @return (bool) false when a check failed
 */
static bool alone(Str in) {
    Buf b = {0};
    buf_puts(&b, in);
    use(&b);
    return !t_fail_;
}

/**
 * Damages the files of a list, or files made here.
 * @return (int)
 */
static int rounds(void) {
    const char *time = getenv("PDF_FUZZ"), *list = getenv("PDF_FUZZ_FILES");
    f64 until = cpu_ms() + (time ? atof(time) : 3) * 1000;
    Buf names = {0};
    int runs  = 0;
    if (list)
        CHECK(file_read(list, &names));
    if (time)
        seed ^= (u64)(now_ms() * 1000);
    while (cpu_ms() < until && !t_fail_) {
        Buf b = {0};
        if (names.n) {
            Str rest    = str_sub(buf_str(&names), rnd((u32)names.n), names.n);
            ptrdiff_t a = str_find_ch(rest, '\n');
            rest        = a < 0 ? buf_str(&names) : str_sub(rest, (size_t)a + 1, rest.n);
            a           = str_find_ch(rest, '\n');
            char* path  = str_dupz(a < 0 ? rest : str_sub(rest, 0, (size_t)a));
            if (!file_read(path, &b) || b.n > 2u << 20) {
                buf_free(&b);
                free(path);
                continue;
            }
            free(path);
        } else
            sample(&b);
        damage(&b);
        shrink_note(buf_str(&b));
        use(&b);
        runs++;
    }
    printf("%d damaged files\n", runs);
    buf_free(&names);
    TEST_DONE();
}

/**
 * Run the rounds, or look into a failure.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) { return shrink_guard(rounds, alone, argv[0]); }
