#define Point MacPoint
#define Rect MacRect
#include <CoreGraphics/CoreGraphics.h>
#undef Point
#undef Rect
#include "image.h"
#include "pdfread.h"
#include "text.h"
#include <math.h>
#include <stdio.h>
#include <unistd.h>

#define SECONDS 25

typedef struct Options {
    const char *dir, *password;
    f32 scale;
    int first, count;
    bool text;
} Options;

/**
 * Draw a page with our renderer; NULL when it has no size.
 * @param d (PdfFile*)
 * @param page (int)
 * @param scale (f32)
 * @param ms (f64*)
 * @return (Surface*)
 */
static Surface* draw_ours(PdfFile* d, int page, f32 scale, f64* ms) {
    f32 w, h;
    pdf_page_size(d, page, &w, &h);
    Surface* s = surface_new((int)ceilf(w * scale), (int)ceilf(h * scale));
    if (!s)
        return NULL;
    memset(s->px, 0xff, (size_t)s->stride * (size_t)s->h * 4);
    f64 t0       = now_ms();
    PdfRender* r = pdf_render_new(d, page, (Mat){scale, 0, 0, scale, 0, 0}, s);
    while (!pdf_render_step(r, 1000))
        ;
    pdf_render_free(r);
    *ms = now_ms() - t0;
    return s;
}

/**
 * Draw a page with CoreGraphics into a surface of w times h.
 * @param doc (CGPDFDocumentRef)
 * @param page (int)
 * @param w (int)
 * @param h (int)
 * @param scale (f32)
 * @param ms (f64*)
 * @return (Surface*)
 */
static Surface* draw_theirs(CGPDFDocumentRef doc, int page, int w, int h, f32 scale, f64* ms) {
    CGPDFPageRef p = doc ? CGPDFDocumentGetPage(doc, (size_t)page + 1) : NULL;
    if (!p)
        return NULL;
    Surface* s = surface_new(w, h);
    memset(s->px, 0xff, (size_t)s->stride * (size_t)s->h * 4);
    CGColorSpaceRef rgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef c      = CGBitmapContextCreate(
        s->px, (size_t)w, (size_t)h, 8, (size_t)s->stride * 4, rgb,
        (CGBitmapInfo)kCGImageAlphaPremultipliedFirst | kCGBitmapByteOrder32Little);
    CGRect box = CGPDFPageGetBoxRect(p, kCGPDFCropBox);
    int turn   = ((CGPDFPageGetRotationAngle(p) % 360) + 360) % 360;
    CGContextScaleCTM(c, scale, scale);
    if (turn == 90) {
        CGContextTranslateCTM(c, 0, box.size.width);
        CGContextRotateCTM(c, -M_PI_2);
    } else if (turn == 180) {
        CGContextTranslateCTM(c, box.size.width, box.size.height);
        CGContextRotateCTM(c, M_PI);
    } else if (turn == 270) {
        CGContextTranslateCTM(c, box.size.height, 0);
        CGContextRotateCTM(c, M_PI_2);
    }
    CGContextTranslateCTM(c, -box.origin.x, -box.origin.y);
    CGContextClipToRect(c, box);
    f64 t0 = now_ms();
    CGContextDrawPDFPage(c, p);
    CGContextFlush(c);
    *ms = now_ms() - t0;
    CGContextRelease(c);
    CGColorSpaceRelease(rgb);
    return s;
}

/**
 * Return the mean of a channel over 5 times 5 pixels, so that the edges of glyphs do not count.
 * @param s (const Surface*)
 * @param x (int)
 * @param y (int)
 * @param shift (int)
 * @return (int)
 */
static int mean(const Surface* s, int x, int y, int shift) {
    int sum = 0;
    for (int j = y - 2; j <= y + 2; j++)
        for (int i = x - 2; i <= x + 2; i++)
            sum += (int)(s->px[(size_t)j * (size_t)s->stride + (size_t)i] >> shift & 255);
    return sum / 25;
}

/**
 * Return the percentage of the area that differs clearly.
 * @param a (const Surface*)
 * @param b (const Surface*)
 * @return (f64)
 */
static f64 difference(const Surface* a, const Surface* b) {
    size_t bad = 0, all = 0;
    for (int y = 2; y + 2 < a->h && y + 2 < b->h; y += 2)
        for (int x = 2; x + 2 < a->w && x + 2 < b->w; x += 2, all++)
            bad += abs(mean(a, x, y, 0) - mean(b, x, y, 0)) > 40 ||
                   abs(mean(a, x, y, 8) - mean(b, x, y, 8)) > 40 ||
                   abs(mean(a, x, y, 16) - mean(b, x, y, 16)) > 40;
    return all ? 100.0 * (f64)bad / (f64)all : 0;
}

/**
 * Save two pictures beside one another.
 * @param path (const char*)
 * @param a (const Surface*)
 * @param b (const Surface*)
 * @return (void)
 */
static void save_pair(const char* path, const Surface* a, const Surface* b) {
    int bw     = b ? b->w : 0;
    Surface* s = surface_new(a->w + bw + 4, a->h);
    if (!s)
        return;
    memset(s->px, 0x80, (size_t)s->stride * (size_t)s->h * 4);
    for (int y = 0; y < a->h; y++) {
        u32* row = s->px + (size_t)y * (size_t)s->stride;
        memcpy(row, a->px + (size_t)y * (size_t)a->stride, (size_t)a->w * 4);
        if (b && y < b->h)
            memcpy(row + a->w + 4, b->px + (size_t)y * (size_t)b->stride, (size_t)bw * 4);
    }
    Buf png = {0};
    if (png_encode(s, &png))
        file_write(path, buf_str(&png));
    buf_free(&png);
    surface_free(s);
}

/**
 * Compare one page.
 * @param d (PdfFile*)
 * @param cg (CGPDFDocumentRef)
 * @param name (const char*)
 * @param page (int)
 * @param o (const Options*)
 * @return (void)
 */
static void compare(PdfFile* d, CGPDFDocumentRef cg, const char* name, int page, const Options* o) {
    f64 ours = 0, theirs = 0;
    Surface* a = draw_ours(d, page, o->scale, &ours);
    if (!a)
        return;
    Surface* b = draw_theirs(cg, page, a->w, a->h, o->scale, &theirs);
    f64 diff   = b ? difference(a, b) : -1;
    printf("%7.2f %8.1f %8.1f %s %d\n", diff, ours, theirs, name, page + 1);
    fflush(stdout);
    if (o->dir) {
        char path[1024];
        snprintf(path, sizeof path, "%s/%s-%d.png", o->dir, name, page + 1);
        save_pair(path, a, b);
    }
    surface_free(a);
    surface_free(b);
}

/**
 * Compare the pages of a file.
 * @param path (const char*)
 * @param o (const Options*)
 * @return (void)
 */
static void run_file(const char* path, const Options* o) {
    const char* slash = strrchr(path, '/');
    const char* name  = slash ? slash + 1 : path;
    Buf data          = {0};
    PdfStatus status;
    alarm(SECONDS);
    if (!file_read(path, &data))
        return;
    CFDataRef cf           = CFDataCreate(NULL, (const u8*)data.p, (CFIndex)data.n);
    CGDataProviderRef from = CGDataProviderCreateWithCFData(cf);
    CGPDFDocumentRef cg    = CGPDFDocumentCreateWithProvider(from);
    if (cg && o->password)
        CGPDFDocumentUnlockWithPassword(cg, o->password);
    PdfFile* d = pdf_open(&data, &status);
    if (status == PDF_LOCKED && o->password && pdf_unlock(d, str_c(o->password)))
        status = PDF_OK;
    if (status != PDF_OK)
        printf("%s %s, CoreGraphics finds %d pages\n", status == PDF_LOCKED ? "LOCKED " : "DAMAGED",
               name, cg ? (int)CGPDFDocumentGetNumberOfPages(cg) : 0);
    for (int i = 0; status == PDF_OK && i < o->count && o->first + i < pdf_page_count(d); i++) {
        if (!o->text) {
            compare(d, cg, name, o->first + i, o);
            continue;
        }
        PdfText* t = pdf_text(d, o->first + i);
        printf(STR_FMT "\f\n", STR_ARG(buf_str(&t->text)));
        pdf_text_free(t);
    }
    pdf_close(d);
    CGPDFDocumentRelease(cg);
    CGDataProviderRelease(from);
    CFRelease(cf);
}

/**
 * Read the options and go through the files.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    Options o = {.scale = 1, .count = 1};
    for (int c; (c = getopt(argc, argv, "o:s:p:n:w:t")) != -1;)
        if (c == 'o')
            o.dir = optarg;
        else if (c == 's')
            o.scale = (f32)atof(optarg);
        else if (c == 'p')
            o.first = MAX(atoi(optarg) - 1, 0);
        else if (c == 'n')
            o.count = atoi(optarg);
        else if (c == 'w')
            o.password = optarg;
        else if (c == 't')
            o.text = true;
        else
            return 2;
    text_init();
    for (int i = optind; i < argc; i++)
        run_file(argv[i], &o);
    return 0;
}
