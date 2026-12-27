#include "input_page.h"
#include "../pdfread/make_pdf.h"
#include "../../src/engine/pdf_view.h"
#include <unistd.h>

#define PAGES 40
#define FILE_PATH "build/pdf_view_test.pdf"

/**
 * Finds the first element with a value in an attribute, a class for A_class; NULL without.
 * @param n (Node*)
 * @param name (Atom)
 * @param value (Str)
 * @return (Element*)
 */
static Element* first_with(Node* n, Atom name, Str value) {
    if (n->type == NODE_ELEMENT) {
        Str got = el_get(as_el(n), name);
        if (str_eq(got, value))
            return as_el(n);
    }
    for (Node* c = n->first; c; c = c->next) {
        Element* e = first_with(c, name, value);
        if (e)
            return e;
    }
    return NULL;
}

/**
 * Counts the elements of a class.
 * @param n (Node*)
 * @param cls (const char*)
 * @return (int)
 */
static int count_of(Node* n, const char* cls) {
    int k = n->type == NODE_ELEMENT && str_eq(el_get(as_el(n), A_class), str_c(cls));
    for (Node* c = n->first; c; c = c->next)
        k += count_of(c, cls);
    return k;
}

/**
 * Returns the element with a class.
 * @param cls (const char*)
 * @return (Element*)
 */
static Element* of_class(const char* cls) {
    return first_with(&page_document(P)->n, A_class, str_c(cls));
}

/**
 * Returns the element with a label.
 * @param label (const char*)
 * @return (Element*)
 */
static Element* labelled(const char* label) {
    return first_with(&page_document(P)->n, ATOM("aria-label"), str_c(label));
}

/**
 * Clicks in the middle of an element.
 * @param e (Element*)
 * @return (void)
 */
static void click_el(Element* e) {
    page_update_rendering(P);
    CHECK(e && box_of(&e->n));
    if (!e || !box_of(&e->n))
        return;
    f32 sx, sy;
    page_scroll_pos(P, &sx, &sy);
    Rect r = box_page_rect(box_of(&e->n), true);
    at(r.x - sx + r.w / 2, r.y - sy + r.h / 2);
    click_n(1);
    settle();
    page_update_rendering(P);
}

/**
 * Writes a file of many pages: a link on the first, a field on the second.
 * @param out (Buf*)
 * @return (void)
 */
static void make_book(Buf* out) {
    Maker m  = {0};
    Buf kids = {0};
    char s[128];
    put_obj(&m, 1, "<</Type/Catalog/Pages 2 0 R/AcroForm<</Fields[7 0 R]>>/Outlines 8 0 R>>");
    put_obj(&m, 5, "<</Type/Font/Subtype/Type1/BaseFont/Helvetica>>");
    put_obj(&m, 6, "<</Type/Annot/Subtype/Link/Rect[50 700 250 750]/Dest[%d 0 R/XYZ 0 800 0]>>",
            10 + 29);
    put_obj(&m, 7,
            "<</Type/Annot/Subtype/Widget/FT/Tx/T(name)/V(old)/Rect[50 600 300 630]/DA(/F1 12 Tf 0 "
            "g)>>");
    put_obj(&m, 8, "<</First 9 0 R/Last 9 0 R/Count 1>>");
    put_obj(&m, 9, "<</Title(The end)/Parent 8 0 R/Dest[%d 0 R/Fit]>>", 10 + PAGES - 1);
    for (int i = 0; i < PAGES; i++) {
        buf_printf(&kids, "%d 0 R ", 10 + i);
        put_obj(&m, 10 + i,
                "<</Type/Page/Parent 2 0 R/MediaBox[0 0 600 800]/Contents 4 0 R/Resources<</Font<<"
                "/F1 5 0 R>>>>%s>>",
                i == 0   ? "/Annots[6 0 R]"
                : i == 1 ? "/Annots[7 0 R]"
                         : "");
    }
    snprintf(s, sizeof s, "BT /F1 40 Tf 50 400 Td (Needle in a haystack) Tj ET");
    put_stream(&m, 4, "", str_c(s));
    buf_putc(&kids, 0);
    put_obj(&m, 2, "<</Type/Pages/Count %d/Kids[%s]>>", PAGES, kids.p);
    put_end(&m, "");
    buf_free(&kids);
    *out = m.b;
}

/**
 * Opens a file, given as its bytes, in a page of its own.
 * @param data (Buf*)
 * @param fragment (const char*)
 * @return (void)
 */
static void open_file(Buf* data, const char* fragment) {
    load("");
    CHECK(file_write(FILE_PATH, buf_str(data)));
    buf_free(data);
    char dir[1024];
    Buf url = {0};
    CHECK(getcwd(dir, sizeof dir));
    buf_printf(&url, "file://%s/" FILE_PATH "%s", dir, fragment);
    page_navigate(P, buf_str(&url));
    buf_free(&url);
    page_run(P, 3000);
    page_update_rendering(P);
}

/**
 * Returns the page number that the toolbar shows.
 * @return (Str)
 */
static Str shown(void) { return control_value(labelled("Page number")); }

/**
 * Buttons, scrolling, links, the sidebar.
 * @return (void)
 */
static void test_reading(void) {
    Buf b = {0};
    make_book(&b);
    open_file(&b, "");
    Node* root = &page_document(P)->n;
    CHECK_STR(page_title(P), S("pdf_view_test.pdf"));
    CHECK_STR(shown(), S("1"));
    int pages = count_of(root, "page");
    CHECK(pages > 0 && pages < 8);
    page_scroll_to(P, 0, 12000, false);
    settle();
    CHECK(!str_eq(shown(), S("1")));
    CHECK(count_of(root, "page") < 8);
    page_scroll_to(P, 0, 0, false);
    settle();
    click_el(of_class("link"));
    CHECK_STR(shown(), S("30"));
    click_el(labelled("Sidebar"));
    int small = count_of(root, "thumb");
    CHECK(small > 0 && small < 20);
    Element* now = first_with(root, ATOM("aria-current"), S("page"));
    CHECK(now && box_of(&now->n));
    if (now && box_of(&now->n)) {
        Rect r = box_page_rect(box_of(&now->n), true);
        f32 x, y;
        page_scroll_pos(P, &x, &y);
        CHECK(r.y - y > 0 && r.y - y < 600);
    }
    f32 x0, y0, x1, y1;
    page_scroll_pos(P, &x0, &y0);
    click_el(labelled("Zoom in"));
    page_scroll_pos(P, &x1, &y1);
    CHECK(y1 > y0 * 1.1f);
    CHECK_STR(shown(), S("30"));
    click_el(labelled("Rotate"));
    CHECK_STR(shown(), S("30"));
    click_el(labelled("Save the file"));
    CHECK(str_find(buf_str(&H.saved), S("pdf_view_test.pdf")) >= 0);
}

/**
 * Search over all pages, also those without nodes; a value typed into a field is saved.
 * @return (void)
 */
static void test_find_and_fields(void) {
    Buf b = {0};
    make_book(&b);
    open_file(&b, "#page=2");
    CHECK_STR(shown(), S("2"));
    int i = -1, n = page_find(P, S("needle"), true, false, &i);
    settle();
    n = page_find(P, S("needle"), true, false, &i);
    CHECK(n == PAGES && i >= 0);
    settle();
    page_update_rendering(P);
    CHECK(of_class("mark now"));
    CHECK(page_find(P, S("needle"), true, true, &i) == 0);
    page_find_clear(P);
    page_update_rendering(P);
    CHECK(!of_class("mark now"));

    Buf out = {0};
    CHECK(page_pdf(P, &out));
    CHECK(str_find(buf_str(&out), S("fresh")) < 0);
    buf_free(&out);
    make_book(&b);
    open_file(&b, "#page=2");
    Element* f = of_class("field");
    click_el(f);
    page_edit_command(P, "selectAll");
    type("fresh");
    settle();
    CHECK_STR(control_value(f), S("fresh"));
    page_update_rendering(P);
    CHECK(page_pdf(P, &out));
    CHECK(str_find(buf_str(&out), S("fresh")) >= 0);
    buf_free(&out);
}

/**
 * Back shows the file as it was left, before its pictures were done, and goes on with them.
 * @return (void)
 */
static void test_back(void) {
    Buf b = {0};
    make_book(&b);
    open_file(&b, "#page=2");
    Element* f = of_class("field");
    click_el(f);
    page_edit_command(P, "selectAll");
    type("kept");
    const View* was = P->v;
    page_scroll_to(P, 0, 12000, false);
    page_update_rendering(P);
    page_navigate(P, S("data:text/html,elsewhere"));
    page_run(P, 3000);
    CHECK(P->v != was && page_can_go(P, -1));
    page_go(P, -1);
    page_run(P, 3000);
    page_update_rendering(P);
    settle();
    CHECK(P->v == was);
    CHECK(P->v->pdf && !P->v->pdf->job.r && !P->v->tasks.n);
    CHECK(!str_eq(shown(), S("2")));
    page_scroll_to(P, 0, 0, false);
    settle();
    CHECK_STR(shown(), S("1"));
    Buf out = {0};
    CHECK(page_pdf(P, &out));
    CHECK(str_find(buf_str(&out), S("kept")) >= 0);
    buf_free(&out);
}

/**
 * The text of a page can be selected and copied.
 * @return (void)
 */
static void test_copy(void) {
    Buf b = {0};
    make_book(&b);
    open_file(&b, "");
    settle();
    Element* line = of_class("line");
    CHECK(line && box_of(&line->n));
    if (!line || !box_of(&line->n))
        return;
    CHECK_STR(str_trim(buf_str(&as_text(line->n.first)->data)), S("Needle in a haystack"));
    Element* page = of_class("page");
    Rect r        = box_page_rect(box_of(&page->n), true);
    f32 k         = r.w / 600;
    at(r.x + 90 * k, r.y + 390 * k);
    click_n(2);
    page_edit_command(P, "copy");
    CHECK_STR(str_trim(buf_str(&H.clip)), S("Needle"));
}

/**
 * With everything selected the text of pages without nodes is copied too.
 * @return (void)
 */
static void test_copy_all(void) {
    Buf b = {0};
    make_book(&b);
    open_file(&b, "");
    settle();
    CHECK(count_of(&page_document(P)->n, "page") < PAGES);
    page_edit_command(P, "selectAll");
    page_edit_command(P, "copy");
    int n = 0;
    for (Str s = buf_str(&H.clip);;) {
        ptrdiff_t at = str_find(s, S("Needle"));
        if (at < 0)
            break;
        n++;
        s = str_sub(s, (size_t)at + 6, s.n);
    }
    CHECK(n == PAGES);
    CHECK(str_find(buf_str(&H.clip), S("Zoom")) < 0 && str_find(buf_str(&H.clip), S("of 40")) < 0);
}

/**
 * A search that is not through when its time is up says so and goes on by itself.
 * @return (void)
 */
static void test_long_search(void) {
    Buf b = {0};
    make_book(&b);
    open_file(&b, "");
    settle();
    int i = -1;
    bool busy;
    CHECK(page_find_count(P, &i, &busy) == 0 && i == 0 && !busy);
    CHECK(page_find(P, S("needle"), true, false, &i) > 0 && i == 1);
    settle();
    CHECK(page_find_count(P, &i, &busy) == PAGES && i == 1 && !busy);
    PdfFind* f = &P->v->pdf->find;
    for (int k = 0; k < PAGES; k++) {
        f->pages[k].seen = false;
        f->pages[k].v.n  = 0;
    }
    f->left = PAGES;
    f->i    = -1;
    f->from = 20;
    f->seek = 1;
    CHECK(pdf_find_step(P->v, now_ms() - 1));
    CHECK(page_find_count(P, &i, &busy) == 0 && i == 0 && busy);
    pdf_wake(P->v);
    settle();
    CHECK(page_find_count(P, &i, &busy) == PAGES && i == 21 && !busy);
    page_update_rendering(P);
    CHECK(of_class("mark now"));
    CHECK_STR(shown(), S("21"));
    CHECK(page_find(P, S("needle"), false, false, &i) == PAGES && i == 20);
}

/**
 * What was typed for a page number and left there gives way to the number of the page.
 * @return (void)
 */
static void test_number(void) {
    Buf b = {0};
    make_book(&b);
    open_file(&b, "");
    settle();
    page_update_rendering(P);
    page_set_focus(P, labelled("Page number"), true);
    settle();
    page_edit_command(P, "selectAll");
    type("nonsense");
    settle();
    CHECK_STR(shown(), S("nonsense"));
    page_edit_command(P, "insertTab");
    CHECK_STR(shown(), S("1"));
    page_set_focus(P, labelled("Page number"), true);
    control_set_value(labelled("Page number"), S("9"));
    page_set_focus(P, labelled("Zoom in"), true);
    CHECK_STR(shown(), S("1"));
}

/**
 * A page fits on a sheet of any size, in its middle.
 * @return (void)
 */
static void test_print(void) {
    Buf b = {0};
    make_book(&b);
    open_file(&b, "");
    CHECK(pdf_view_sheets(P->v) == PAGES);
    Surface* s = surface_new(400, 400);
    Canvas* c  = canvas_new(s);
    pdf_view_print(P->v, 3, c, (Rect){0, 0, 400, 400}, 1);
    canvas_free(c);
    CHECK(pixel(s, 10, 200) == 0 && pixel(s, 390, 200) == 0);
    CHECK(near(pixel(s, 60, 60), 0xffffffff, 2));
    int dark = 0;
    for (int y = 180; y < 205; y++)
        for (int x = 70; x < 280; x++)
            dark += (pixel(s, x, y) & 0xff) < 128;
    CHECK(dark > 100);
    surface_free(s);
}

/**
 * A script, of an extension or of the page around, may take the viewer to pieces.
 * @return (void)
 */
static void test_taken_apart(void) {
    static const char* const what[] = {"document.querySelector('.number').remove()",
                                       "document.querySelector('.page').remove()",
                                       "document.querySelector('canvas').remove()",
                                       "document.body.remove()",
                                       "document.querySelector('.layer').innerHTML = ''",
                                       "document.documentElement.textContent = ''"};
    for (size_t i = 0; i < ARRAY_LEN(what); i++) {
        Buf file = {0}, out = {0};
        make_book(&file);
        open_file(&file, "");
        int at;
        page_find(P, S("needle"), true, false, &at);
        page_eval(P, str_c(what[i]), &out);
        for (int k = 0; k < 3; k++) {
            js_gc(browser_runtime(B));
            page_run(P, 50);
            page_update_rendering(P);
            page_scroll_to(P, 0, (f32)k * 3000, false);
        }
        page_find(P, S("hay"), true, false, &at);
        page_find_clear(P);
        out.n = 0;
        CHECK(page_pdf(P, &out) && str_starts(buf_str(&out), S("%PDF-")));
        buf_free(&out);
    }
}

/**
 * A file that is none, and one that ends too soon.
 * @return (void)
 */
static void test_damaged(void) {
    Buf b = {0};
    buf_puts(&b, S("%PDF-1.4 and nothing else"));
    open_file(&b, "");
    CHECK(!labelled("Page number"));
    make_book(&b);
    pdf_view_load(P->v, &b, true);
    page_update_rendering(P);
    CHECK(labelled("Page number") && of_class("note") && box_of(&of_class("note")->n));
    make_book(&b);
    b.n -= b.n / 6;
    open_file(&b, "");
    CHECK(labelled("Page number") && !of_class("note"));
    page_find(P, S("x"), true, false, &(int){0});
}

/**
 * Runs the tests.
 * @return (int)
 */
int main(void) {
    text_init();
    setup();
    test_reading();
    test_find_and_fields();
    test_back();
    test_copy();
    test_copy_all();
    test_long_search();
    test_number();
    test_print();
    test_damaged();
    test_taken_apart();
    teardown();
    unlink(FILE_PATH);
    TEST_DONE();
}
