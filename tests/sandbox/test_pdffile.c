#define main pdf_main
#include "../pdfread/pdf_test.c"
#undef main
#include "liar.h"
#include "text.h"

static const char words[] =
    "BT /F1 7 Tf 10 80 Td (The quick brown fox jumps over the lazy dog.) Tj "
    "0 -12 Td (Zw\\366lf Boxk\\344mpfer jagen Viktor quer) Tj ET 1 0 0 rg 20 10 60 40 re f";

/**
 * Compare a page drawn here with one drawn in a child, and the text of both.
 * @return (void)
 */
static void test_same(void) {
    PdfStatus st;
    Surface* s[2];
    Buf text[2];
    for (int i = 0; i < 2; i++) {
        Maker m = {0};
        put_page(&m, "", words);
        put_end(&m, "");
        if (i)
            pdffile_install();
        else
            pdffile_uninstall();
        PdfFile* d = open_made(&m, &st);
        CHECK(d && st == PDF_OK && pdf_page_count(d) == 1);
        s[i]    = draw_page(d, 0, 2);
        text[i] = text_of(d, 0);
        pdf_close(d);
    }
    CHECK(s[0]->w == s[1]->w && s[0]->h == s[1]->h);
    int other = 0, ink = 0;
    for (int i = 0; i < s[0]->w * s[0]->h; i++) {
        other += s[0]->px[i] != s[1]->px[i];
        ink += (s[1]->px[i] & 0xffffff) == 0;
    }
    CHECK(!other && ink > 100);
    CHECK_STR(buf_str(&text[0]), buf_str(&text[1]));
    CHECK(text[0].n > 60);
    for (int i = 0; i < 2; i++) {
        surface_free(s[i]);
        buf_free(&text[i]);
    }
}

/**
 * Draw two pages by turns, give one of them up, and ask for the text meanwhile.
 * @return (void)
 */
static void test_turns(void) {
    PdfStatus st;
    Maker m = {0};
    put_page(&m, "", words);
    put_end(&m, "");
    PdfFile* d = open_made(&m, &st);
    CHECK(d);
    for (int round = 0; round < 20; round++) {
        Surface *a = surface_new(900, 900), *b = surface_new(300, 300);
        memset(a->px, 0xff, 900 * 900 * 4);
        memset(b->px, 0xff, 300 * 300 * 4);
        PdfRender* first  = pdf_render_new(d, 0, (Mat){4, 0, 0, 4, 0, 0}, a);
        PdfRender* second = pdf_render_new(d, 0, (Mat){1, 0, 0, 1, 0, 0}, b);
        Buf text          = text_of(d, 0);
        CHECK(text.n > 60);
        buf_free(&text);
        if (round & 1)
            pdf_render_free(first);
        while (!pdf_render_step(second, 5))
            ;
        if (!(round & 1)) {
            while (!pdf_render_step(first, 5))
                ;
            CHECK(pixel(a, 30 * 4, 70 * 4) == 0xff0000);
            pdf_render_free(first);
        }
        CHECK(pixel(b, 30, 70) == 0xff0000);
        pdf_render_free(second);
        surface_free(a);
        surface_free(b);
    }
    char line[200];
    f32 w, h;
    sandbox_cool();
    snprintf(line, sizeof line, "/usr/bin/pgrep -P %d | /usr/bin/xargs kill -9", (int)getpid());
    CHECK(system(line) == 0);
    Surface* s = draw_page(d, 0, 1);
    CHECK(pixel(s, 30, 70) == 0xffffff);
    surface_free(s);
    Buf text = text_of(d, 0), out = {0};
    CHECK(!text.n && pdf_page_count(d) == 1);
    pdf_page_size(d, 0, &w, &h);
    CHECK(w == 200 && h == 100);
    CHECK(!pdf_save(d, &out) && str_eq(buf_str(&out), pdf_bytes(d)));
    buf_free(&out);
    buf_free(&text);
    pdf_close(d);
}

/**
 * Return numbers that make a list of something, more often than chance would.
 * @param name (const char*)
 * @param n (u32)
 * @return (Str)
 */
static Str likely(const char* name, u32 n) {
    static u32 block[4096];
    for (size_t i = 0; i < ARRAY_LEN(block); i++)
        block[i] = liar_rnd(20) ? 0 : liar_rnd(2) ? liar_rnd(3) : liar_rnd(0xffffffffu);
    if (liar_rnd(2)) {
        block[0] = 0;
        block[1] = 1;
        return str_n((const char*)block, 4 * sizeof(u32));
    }
    block[0] = liar_rnd(9);
    return str_n((const char*)block, sizeof block);
}

/**
 * Use files that liars read, for all there is to ask.
 * @return (void)
 */
static void test_liars(void) {
    int opened = 0, fields = 0, links = 0;
    log_level = LOG_ERROR;
    for (int i = 0; i < 600; i++) {
        PdfStatus st;
        Maker m = {0};
        put_page(&m, "", words);
        put_end(&m, "");
        PdfFile* d = open_made(&m, &st);
        if (!d)
            continue;
        opened++;
        const PdfOutline* o;
        PdfLink l[20];
        PdfField f[20];
        Buf out = {0};
        if (st == PDF_LOCKED)
            pdf_unlock(d, S("x"));
        for (int k = i % 6, n = 0; n < 6; n++, k = (k + 1) % 6) {
            if (k == 0) {
                Buf t = text_of(d, 0);
                buf_free(&t);
            } else if (k == 1) {
                links += pdf_links(d, 0, l, 20);
            } else if (k == 2) {
                fields += pdf_fields(d, 0, f, 20);
            } else if (k == 3) {
                pdf_contents(d, &o);
            } else if (k == 4) {
                pdf_set_field(d, 1, S("y"));
                pdf_save(d, &out);
            } else {
                pdf_title(d);
            }
        }
        if (pdf_page_count(d)) {
            f32 w, h;
            pdf_page_size(d, 0, &w, &h);
            Surface* s = surface_new(50, 50);

            PdfRender* r    = pdf_render_new(d, 0, (Mat){50 / w, 0, 0, 50 / h, 0, 0}, s);
            const f64 begun = now_ms();
            while (!pdf_render_step(r, 5) && now_ms() - begun < 50)
                ;
            pdf_render_free(r);
            surface_free(s);
        }
        buf_free(&out);
        pdf_close(d);
    }
    printf("  %d files, %d links, %d fields out of lies\n", opened, links, fields);
    CHECK(opened > 20);
}

/**
 * Measure how long files take here and there, to the first page drawn and its text.
 * @param n (int)
 * @param v (char**)
 * @return (int)
 */
static int measure(int n, char** v) {
    for (int i = 0; i < n; i++) {
        f64 best[2] = {INFINITY, INFINITY};
        for (int k = 0; k < 10; k++) {
            Buf b = {0};
            PdfStatus st;
            if (!file_read(v[i], &b))
                return 1;
            if (k & 1)
                pdffile_install();
            else
                pdffile_uninstall();
            const f64 t = now_ms();
            PdfFile* d  = pdf_open(&b, &st);
            if (d)
                surface_free(draw_page(d, 0, 2));
            best[k & 1] = MIN(best[k & 1], now_ms() - t);
            pdf_close(d);
        }
        printf("%s: here %.1f ms, in a child %.1f ms\n", v[i], best[0], best[1]);
    }
    return 0;
}

/**
 * Be the child, or test.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    const SbWork works[] = {
        {SB_PDF, &pdffile_protocol, is_liar(argv[0]) ? lying_child : pdffile_run, pdffile_before}};
    liar_protocol = &pdffile_protocol;
    liar_block    = likely;
    if (argc == 2 && !strncmp(argv[1], "--sandbox", 9))
        return sandbox_child_main(argc, argv, works, ARRAY_LEN(works));
    text_init();
    CHECK(use_own_copy(argv[0]));
    if (argc > 2 && !strcmp(argv[1], "--measure"))
        return measure(argc - 2, argv + 2);
    CHECK(pdffile_install());
    pdf_main();
    test_same();
    test_turns();
    CHECK(use_liars(argv[0]));
    test_liars();
    sandbox_cool();
    TEST_DONE();
}
