#define Rect QuickDrawRect
#define Point QuickDrawPoint
#include <CoreGraphics/CoreGraphics.h>
#undef Rect
#undef Point
#include "engine.h"
#include "../test.h"
#include <math.h>

static int asked;
static bool begin_there;

/**
 * Return the wishes the tests print with: A5 paper.
 * @return (PrintSetup)
 */
static PrintSetup paper(void) {
    return (PrintSetup){.w = 559, .h = 794, .scale = 1, .fit = true, .headers = true};
}

/**
 * Check the result of a script.
 * @param p (Page*)
 * @param js (const char*)
 * @param want (const char*)
 * @return (void)
 */
static void eval(Page* p, const char* js, const char* want) {
    Buf b = {0};
    page_eval(p, str_c(js), &b);
    CHECK_STR(buf_str(&b), str_c(want));
    buf_free(&b);
}

/**
 * PageHost.print: count the call, and print to a file that nobody reads.
 * @param ud (void*)
 * @param p (Page*)
 * @return (void)
 */
static void print(void* ud, Page* p) {
    UNUSED(ud);
    asked++;
    if (!begin_there)
        return;
    const PrintSetup set = paper();
    Buf pdf              = {0};
    CHECK(page_print_begin(p, &set) && !page_print_begin(p, &set));
    CHECK(page_print_layout(p, &set) == 1);
    CHECK(page_print_pdf(p, NULL, &pdf) && str_starts(buf_str(&pdf), S("%PDF-")));
    page_print_end(p);
    buf_free(&pdf);
}

/**
 * Open a page.
 * @param b (Browser*)
 * @param html (Str)
 * @return (Page*)
 */
static Page* show(Browser* b, Str html) {
    const PageHost host = {.print = print};
    Page* p             = page_new(b, &host, 800, 600, 1);
    page_show(p, true);
    page_load_html(p, html, S("https://print.test/doc"));
    page_run(p, 5000);
    page_update_rendering(p);
    return p;
}

#define LINES "<script>for(let i=0;i<120;i++)document.write('<p id=p'+i+'>Line '+i+'</p>')</script>"

/**
 * Test the events, the media, and that the page is as it was.
 * @param b (Browser*)
 * @return (void)
 */
static void around(Browser* b) {
    Page* p =
        show(b, S("<!DOCTYPE html><title>Doc</title><style>p{margin:0;height:40px;"
                  "break-inside:avoid}@media print{.screen{display:none}}</style><h1 "
                  "class=screen>Screen</h1>"
                  "<script>var log=[],q=matchMedia('print');q.onchange=e=>log.push(e.matches);"
                  "for(const t of ['beforeprint','afterprint'])addEventListener(t,"
                  "()=>log.push(t,q.matches,document.querySelector('h1').offsetHeight>0))"
                  "</script>" LINES));
    PrintSetup set = paper();
    page_scroll_to(p, 0, 1234, false);
    CHECK(page_print_begin(p, &set));
    const int n = page_print_layout(p, &set);
    CHECK(n == 8);
    f32 w = 0, h = 0, x = 0, y = 0;
    CHECK(page_print_sheet(p, 0, &w, &h) && w == 559 && h == 794);
    CHECK(!page_print_sheet(p, n, &w, &h) && !page_print_sheet(p, -1, &w, &h));
    CHECK(page_step(p, 5));
    set.landscape = true;
    CHECK(page_print_layout(p, &set) > n && page_print_sheet(p, 0, &w, &h) && w == 794);
    page_print_end(p);
    page_print_end(p);
    page_run(p, 500);
    page_scroll_pos(p, &x, &y);
    CHECK(y == 1234);
    eval(p, "log.filter(x=>typeof x=='string').join()", "beforeprint,afterprint");
    eval(p, "log.slice(0,3).join()+'|'+log.slice(-3).join()",
         "beforeprint,false,true|afterprint,false,true");
    eval(p, "innerWidth+' '+innerHeight", "800 600");
    page_free(p);
}

/**
 * Test that a surface gets the sheet, and that backgrounds are left out unless wanted.
 * @param b (Browser*)
 * @return (void)
 */
static void grounds(Browser* b) {
    Page* p        = show(b, S("<!DOCTYPE html><style>html{background:#123}body{color:#fff}"
                               "div{background:#c00;height:300px}</style><div></div>"));
    PrintSetup set = paper();
    Surface* s     = surface_new(559, 794);
    CHECK(page_print_begin(p, &set));
    for (int on = 0; on < 2; on++) {
        set.backgrounds = on;
        CHECK(page_print_layout(p, &set) == 1);
        page_print_paint(p, 0, s);
        const u32 in = s->px[200 * s->stride + 280], out = s->px[700 * s->stride + 280];
        CHECK((in == 0xffffffff) == !on && (out == 0xffffffff) == !on);
    }
    page_print_end(p);
    surface_free(s);
    page_free(p);
}

/**
 * Test window.print(): it waits for the host, is kept back until the page has loaded, and a page
 * cannot ask again and again.
 * @param b (Browser*)
 * @return (void)
 */
static void script(Browser* b) {
    asked       = 0;
    begin_there = true;
    Page* p     = show(b, S("<!DOCTYPE html><title>a</title><script>var log=[];"
                            "addEventListener('load',()=>log.push('load'));"
                            "addEventListener('beforeprint',()=>log.push('before'));"
                            "addEventListener('afterprint',()=>log.push('after'));"
                            "print();log.push('ran')</script><p>x"));
    page_run(p, 500);
    CHECK(asked == 1);
    eval(p, "log.join()", "ran,load,before,after");
    eval(p, "log=[];print();print();log.push('back');log.join()", "back");
    CHECK(asked == 1);
    page_free(p);

    begin_there = false;
    p           = show(b, S("<!DOCTYPE html><iframe sandbox='allow-scripts' "
                            "srcdoc='<script>print()</script>'></iframe>"));
    page_run(p, 500);
    CHECK(asked == 1);
    page_free(p);
}

/**
 * Test that a frame can be printed alone, and a page that goes away in between.
 * @param b (Browser*)
 * @return (void)
 */
static void frames(Browser* b) {
    Page* p              = show(b, S("<!DOCTYPE html><p>out<iframe srcdoc='<style>p{height:900px}"
                                     "</style><p>1<p>2'></iframe>"));
    const PrintSetup set = paper();
    Page* f              = page_frame(p, 0);
    CHECK(f && page_print_begin(f, &set) && page_print_layout(f, &set) >= 2);
    CHECK(!page_print_layout(p, &set));
    page_print_end(f);
    eval(p, "innerWidth+''", "800");
    CHECK(page_print_begin(p, &set) && page_print_layout(p, &set) == 1);
    page_free(p);
    p = show(b, S("<!DOCTYPE html><p>next"));
    CHECK(page_print_begin(p, &set) && page_print_layout(p, &set) == 1);
    page_print_end(p);
    page_free(p);
}

/**
 * Open a file as the system reads it.
 * @param s (Str)
 * @return (CGPDFDocumentRef)
 */
static CGPDFDocumentRef read_pdf(Str s) {
    CFDataRef data         = CFDataCreate(NULL, (const UInt8*)s.p, (CFIndex)s.n);
    CGDataProviderRef from = CGDataProviderCreateWithCFData(data);
    CGPDFDocumentRef d     = CGPDFDocumentCreateWithProvider(from);
    CGDataProviderRelease(from);
    CFRelease(data);
    return d;
}

/**
 * CGPDFScanner callback: count an operator.
 * @param s (CGPDFScannerRef)
 * @param ud (void*) int
 * @return (void)
 */
static void count_op(CGPDFScannerRef s, void* ud) {
    UNUSED(s);
    ++*(int*)ud;
}

/**
 * Count the links on a page.
 * @param d (CGPDFDocumentRef)
 * @param page (size_t) from 1
 * @return (size_t)
 */
static size_t links(CGPDFDocumentRef d, size_t page) {
    CGPDFArrayRef all = NULL;
    CGPDFDictionaryGetArray(CGPDFPageGetDictionary(CGPDFDocumentGetPage(d, page)), "Annots", &all);
    return all ? CGPDFArrayGetCount(all) : 0;
}

/**
 * Test the PDF: its pages, links, and only the sheets that are wanted.
 * @param b (Browser*)
 * @return (void)
 */
static void file(Browser* b) {
    Page* p = show(b, S("<!DOCTYPE html><title>Doc</title><style>p{margin:0;height:40px}</style>"
                        "<h1>One</h1><a href='#p100'>down</a> <a href='https://x.test/a?b'>out</a>"
                        " <a href='javascript:alert(1)'>no</a>" LINES "<h2>Two</h2>"));
    const PrintSetup set = paper();
    Buf all = {0}, some = {0};
    CHECK(page_print_begin(p, &set));
    const int n = page_print_layout(p, &set);
    CHECK(n >= 7 && n < 20);
    CHECK(page_print_pdf(p, NULL, &all));
    bool wanted[20] = {[0] = true, [2] = true};
    CHECK(page_print_pdf(p, wanted, &some));
    page_print_end(p);
    CGPDFDocumentRef d = read_pdf(buf_str(&all)), few = read_pdf(buf_str(&some));
    CHECK(d && (int)CGPDFDocumentGetNumberOfPages(d) == n && links(d, 1) == 2 && !links(d, 2));
    CHECK(few && CGPDFDocumentGetNumberOfPages(few) == 2);
    CHECK(links(few, 1) == 1);
    const CGRect r = CGPDFPageGetBoxRect(CGPDFDocumentGetPage(d, 1), kCGPDFMediaBox);
    CHECK(fabs(r.size.width - 559 * .75) < 1 && fabs(r.size.height - 794 * .75) < 1);
    CHECK(CGPDFDocumentGetOutline(d) != NULL);
    CHECK(some.n < all.n && all.n < 60000);
    CGPDFDocumentRelease(d);
    CGPDFDocumentRelease(few);
    buf_free(&all);
    buf_free(&some);
    page_free(p);
}

/**
 * Tell whether a sheet has something dark on it.
 * @param p (Page*)
 * @param i (int)
 * @param s (Surface*) as large as the sheet
 * @return (bool)
 */
static bool inked(Page* p, int i, Surface* s) {
    page_print_paint(p, i, s);
    for (int y = 0; y < s->h; y++)
        for (int x = 0; x < s->w; x++)
            if ((s->px[y * s->stride + x] >> 8 & 0xff) < 0x80)
                return true;
    return false;
}

/**
 * Count the characters of the text on a page of a file.
 * @param d (CGPDFDocumentRef)
 * @param page (size_t) from 1
 * @return (int) operators that show text
 */
static int shows_text(CGPDFDocumentRef d, size_t page) {
    CGPDFOperatorTableRef t = CGPDFOperatorTableCreate();
    int n                   = 0;
    CGPDFOperatorTableSetCallback(t, "Tj", count_op);
    CGPDFOperatorTableSetCallback(t, "TJ", count_op);
    CGPDFContentStreamRef c = CGPDFContentStreamCreateWithPage(CGPDFDocumentGetPage(d, page));
    CGPDFScannerRef s       = CGPDFScannerCreate(c, t, &n);
    CGPDFScannerScan(s);
    CGPDFScannerRelease(s);
    CGPDFContentStreamRelease(c);
    CGPDFOperatorTableRelease(t);
    return n;
}

/**
 * Test that vertical text goes on from page to page, on the screen and in the file.
 * @param b (Browser*)
 * @return (void)
 */
static void vertical_text(Browser* b) {
    static const char* const modes[] = {"vertical-rl", "vertical-lr"};
    for (size_t m = 0; m < ARRAY_LEN(modes); m++) {
        Buf html = {0};
        buf_puts(&html, S("<!DOCTYPE html><style>html{writing-mode:"));
        buf_puts(&html, str_c(modes[m]));
        buf_puts(&html, S("}p{margin:0;font-size:20px;line-height:40px}</style>"));
        for (int i = 0; i < 40; i++)
            buf_printf(&html, "<p><a href='https://x.test/%d'>Line %d</a></p>", i, i);
        Page* p        = show(b, buf_str(&html));
        PrintSetup set = paper();
        set.headers    = false;
        Surface* s     = surface_new(559, 794);
        Buf pdf        = {0};
        CHECK(page_print_begin(p, &set));
        const int n = page_print_layout(p, &set);
        CHECK(n >= 3 && n < 6);
        for (int i = 0; i < n; i++)
            CHECK(inked(p, i, s));
        CHECK(page_print_pdf(p, NULL, &pdf));
        CGPDFDocumentRef d = read_pdf(buf_str(&pdf));
        CHECK(d && (int)CGPDFDocumentGetNumberOfPages(d) == n);
        size_t all = 0;
        for (size_t i = 1; d && i <= (size_t)n; i++) {
            CHECK(shows_text(d, i) > 0);
            all += links(d, i);
        }
        CHECK(all == 40);
        CGPDFDocumentRelease(d);
        page_print_end(p);
        surface_free(s);
        buf_free(&pdf);
        buf_free(&html);
        page_free(p);
    }
}

/**
 * Test a file written a little at a time: it can be stopped and begun again, and a new layout
 * drops what was written.
 * @param b (Browser*)
 * @return (void)
 */
static void in_steps(Browser* b) {
    Page* p = show(b, S("<!DOCTYPE html><style>p{margin:0;height:40px}</style>" LINES));
    const PrintSetup set = paper();
    Buf pdf              = {0};
    CHECK(page_print_pdf_step(p, NULL, 0, &pdf) == -1);
    CHECK(page_print_begin(p, &set));
    const int n = page_print_layout(p, &set);
    CHECK(n > 3);
    CHECK(page_print_pdf_step(p, NULL, 0, &pdf) == n - 1 && !pdf.n);
    CHECK(page_print_pdf_step(p, NULL, 0, &pdf) == n - 2);
    page_print_pdf_stop(p);
    CHECK(page_print_pdf_step(p, NULL, 0, &pdf) == n - 1);
    CHECK(page_print_layout(p, &set) == n);
    int left = n, steps = 0;
    while ((left = page_print_pdf_step(p, NULL, 0, &pdf)) > 0)
        steps++;
    CHECK(!left && steps == n - 1);
    CGPDFDocumentRef d = read_pdf(buf_str(&pdf));
    CHECK(d && (int)CGPDFDocumentGetNumberOfPages(d) == n);
    CGPDFDocumentRelease(d);
    const bool none[64] = {false};
    pdf.n               = 0;
    CHECK(page_print_pdf_step(p, none, 0, &pdf) == -1 && !pdf.n);
    page_print_pdf_step(p, NULL, 0, &pdf);
    page_print_end(p);
    CHECK(page_print_pdf_step(p, NULL, 0, &pdf) == -1);
    buf_free(&pdf);
    page_free(p);
}

/**
 * Run the tests.
 * @return (int)
 */
int main(void) {
    Browser* b = browser_new(NULL);
    around(b);
    grounds(b);
    script(b);
    frames(b);
    file(b);
    vertical_text(b);
    in_steps(b);
    browser_free(b);
    TEST_DONE();
}
