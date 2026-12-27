#include "os.h"
#include "engine.h"
#include "../test.h"
static Document* D;

/**
 * Return the element with id s, or NULL.
 * @param s (const char*)
 * @return (Element*)
 */
static Element* id(const char* s) { return doc_by_id(D, atom(str_c(s))); }

/**
 * Replace the test document by one parsed from html, with the control observer attached.
 * @param html (const char*)
 * @return (void)
 */
static void load(const char* html) {
    if (D)
        doc_free(D);
    D = doc_new(true);
    controls_observe(D);
    html_parse(D, str_c(html), false);
}

/**
 * Tell whether an element matches a selector that parses.
 * @param s (const char*)
 * @param e (const char*)
 * @return (bool)
 */
static bool sel(const char* s, const char* e) {
    Selector* x = selector_parse(str_c(s), false, false);
    bool r      = selector_matches(x, id(e), NULL);
    selector_free(x);
    return r;
}

/**
 * Return the sanitized form of v for an input type; valid until the next call.
 * @param type (const char*)
 * @param v (const char*)
 * @param attrs (const char*)
 * @return (Str)
 */
static Str sane(const char* type, const char* v, const char* attrs) {
    static Buf b;
    Buf h = {0};
    buf_printf(&h, "<input id=x type=%s %s>", type, attrs);
    buf_putc(&h, 0);
    load(h.p);
    b.n = 0;
    control_sanitize(id("x"), str_c(v), &b);
    buf_free(&h);
    return b.n ? buf_str(&b) : S("");
}

/**
 * Check value sanitization of each input type (HTML 4.10.5.1).
 * @return (void)
 */
static void t_sanitize(void) {
    static const struct {
        const char *type, *in, *out, *attrs;
    } k[] = {{"text", "a\nb\r\nc", "abc", ""},
             {"url", " \n http://x ", "http://x", ""},
             {"email", " a@b ", "a@b", ""},
             {"email", " a@b , c ,", "a@b,c,", "multiple"},
             {"date", "2024-02-29", "2024-02-29", ""},
             {"date", "2023-02-29", "", ""},
             {"date", "0000-01-01", "", ""},
             {"date", "2024-2-3", "", ""},
             {"month", "2024-12", "2024-12", ""},
             {"month", "2024-13", "", ""},
             {"week", "2020-W53", "2020-W53", ""},
             {"week", "2021-W53", "", ""},
             {"week", "2015-W53", "2015-W53", ""},
             {"week", "2024-W00", "", ""},
             {"time", "23:59", "23:59", ""},
             {"time", "24:00", "", ""},
             {"time", "01:02:03.45", "01:02:03.45", ""},
             {"time", "1:02", "", ""},
             {"datetime-local", "2024-01-02 03:04:00", "2024-01-02T03:04", ""},
             {"datetime-local", "2024-01-02T03:04:05.500", "2024-01-02T03:04:05.5", ""},
             {"datetime-local", "2024-01-02", "", ""},
             {"number", "1e3", "1e3", ""},
             {"number", "+1", "", ""},
             {"number", "1.", "", ""},
             {"number", "-.5", "-.5", ""},
             {"number", "1e999", "", ""},
             {"range", "", "50", ""},
             {"range", "200", "100", ""},
             {"range", "x", "7.5", "min=5 max=10 step=0.5"},
             {"range", "9", "10", "min=0 max=10 step=5"},
             {"range", "5", "8", "min=8 max=2"},
             {"range", "0.31", "0.3", "min=0 max=1 step=0.1"},
             {"color", "#ABCDEF", "#abcdef", ""},
             {"color", "nope", "#000000", ""},
             {"password", "a\nb", "ab", ""},
             {"hidden", "a\nb", "a\nb", ""}};

    for (size_t i = 0; i < ARRAY_LEN(k); i++) {
        Str got = sane(k[i].type, k[i].in, k[i].attrs), want = str_c(k[i].out);
        if (!str_eq(got, want))
            fprintf(stderr, "%s '%s': ", k[i].type, k[i].in);
        CHECK_STR(got, want);
    }
    CHECK_STR(sane("range", "3", "min=0 max=10 step=2"), S("4"));
}

/**
 * Check values, selection ranges, reset, file lists and changes of type.
 * @return (void)
 */
static void t_value(void) {
    load("<input id=a value=one><input id=c type=checkbox value=v><input id=d type=checkbox><input "
         "id=f type=file><textarea id=t>\nx\r\ny</textarea><input id=p placeholder=hint><button "
         "id=b value=q>");
    CHECK_STR(control_value(id("a")), S("one"));
    el_set(id("a"), A_value, S("two"));
    CHECK_STR(control_value(id("a")), S("two"));
    u32 s, e;
    int dir;
    control_range(id("a"), &s, &e, &dir);
    CHECK(s == 0 && e == 0);
    control_set_value(id("a"), S("h\xC3\xA9llo\n\xF0\x9F\x98\x80"));
    control_range(id("a"), &s, &e, &dir);
    CHECK(s == 7 && e == 7 && dir == 0);
    el_set(id("a"), A_value, S("three"));
    CHECK_STR(control_value(id("a")), S("h\xC3\xA9llo\xF0\x9F\x98\x80"));
    CHECK(control_set_range(id("a"), 2, 99, 2));
    control_range(id("a"), &s, &e, &dir);
    CHECK(s == 2 && e == 7 && dir == 2);
    control_replace(id("a"), 1, 5, S("E"));
    CHECK_STR(control_value(id("a")), S("hE\xF0\x9F\x98\x80"));
    control_reset(id("a"));
    CHECK_STR(control_value(id("a")), S("three"));
    CHECK_STR(control_value(id("c")), S("v"));
    CHECK_STR(control_value(id("d")), S("on"));
    CHECK_STR(control_value(id("b")), S("q"));
    CHECK_STR(control_value(id("t")), S("x\ny"));
    CHECK(sel(":placeholder-shown", "p"));
    control_set_value(id("p"), S("x"));
    CHECK(!sel(":placeholder-shown", "p"));
    file_write("build/input_controls.png", S("abc"));
    Str paths[] = {S("/nope"), S("build/input_controls.png"), S("build")};
    control_set_files(id("f"), paths, 3);
    CHECK(control_of(id("f"))->files.n == 1 && control_of(id("f"))->files.p[0].size == 3);
    CHECK_STR(control_value(id("f")), S("C:\\fakepath\\input_controls.png"));
    CHECK_STR(control_of(id("f"))->files.p[0].type, S("image/png"));
    control_set_value(id("f"), S(""));
    CHECK_STR(control_value(id("f")), S(""));
    os_remove("build/input_controls.png");
    control_set_value(id("a"), S("12"));
    el_set(id("a"), A_type, S("checkbox"));
    control_of(id("a"));
    CHECK_STR(el_get(id("a"), A_value), S("12"));
    el_set(id("a"), A_type, S("number"));
    CHECK_STR(control_value(id("a")), S("12"));
}

/**
 * Check checkedness, radio groups, and the dirty flag through reset and cloning.
 * @return (void)
 */
static void t_checked(void) {
    load("<form><input type=radio name=g id=a checked><input type=radio name=g id=b checked><input "
         "type=radio name=h id=h checked></form><input type=radio name=g id=c checked><input "
         "type=radio id=n1 checked><input type=radio id=n2 checked><input type=checkbox id=k "
         "checked>");
    CHECK(!control_checked(id("a")) && control_checked(id("b")) && control_checked(id("h")) &&
          control_checked(id("c")) && control_checked(id("n1")) && control_checked(id("n2")));
    CHECK(!sel(":checked", "a") && sel(":checked", "b"));
    control_set_checked(id("a"), true, true);
    CHECK(control_checked(id("a")) && !control_checked(id("b")) && control_checked(id("c")));
    CHECK(control_radio_checked(id("b")) == id("a"));
    el_remove_attr(id("b"), A_checked);
    el_set(id("b"), A_checked, S(""));
    CHECK(control_checked(id("b")) && !control_checked(id("a")));
    el_set(id("h"), A_name, S("g"));
    CHECK(control_checked(id("h")) && !control_checked(id("b")));
    control_set_checked(id("k"), false, true);
    CHECK(!sel(":checked", "k") && !control_checked(id("k")));
    el_remove_attr(id("k"), A_checked);
    el_set(id("k"), A_checked, S(""));
    CHECK(!control_checked(id("k")));
    control_reset(id("k"));
    CHECK(control_checked(id("k")));
    Element* copy = (Element*)node_clone(&id("k")->n, D, false);
    control_set_checked(id("k"), false, true);
    control_copy(id("k"), copy);
    CHECK(!control_checked(copy));
    CHECK(!node_contains(&D->n, &copy->n));
}

/**
 * Check selectedness, option labels, reset, and removal of selected options.
 * @return (void)
 */
static void t_select(void) {
    load("<select id=s><option id=a disabled>A<option id=b value=vb> B  b <optgroup "
         "disabled><option id=c>C</optgroup><option id=d label=lab>D</select><select id=m "
         "multiple><option id=x selected>X<option id=y selected>Y<option id=z>Z</select><select "
         "id=l size=3><option>1</select>");
    CHECK(select_index(id("s")) == 1);
    CHECK_STR(control_value(id("s")), S("vb"));
    CHECK(sel(":checked", "b") && !sel(":checked", "a"));
    Buf t = {0};
    option_label(id("b"), &t);
    buf_putc(&t, '|');
    option_label(id("d"), &t);
    CHECK_STR(buf_str(&t), S("B b|lab"));
    buf_free(&t);
    CHECK(option_disabled(id("c")));
    select_set_index(id("s"), -1);
    CHECK(select_index(id("s")) == -1);
    CHECK_STR(control_value(id("s")), S(""));
    node_remove(&id("a")->n);
    CHECK(select_index(id("s")) == 0);
    control_set_value(id("s"), S("D"));
    CHECK(select_index(id("s")) == 2);
    node_remove(&id("d")->n);
    CHECK(select_index(id("s")) == 0);
    option_set_selected(id("b"), false);
    CHECK(select_index(id("s")) == 0);
    CHECK(select_index(id("l")) == -1);
    CHECK(option_selected(id("x")) && option_selected(id("y")) && !option_selected(id("z")));
    option_set_selected(id("z"), true);
    CHECK(option_selected(id("x")) && option_selected(id("z")));
    el_remove_attr(id("m"), A_multiple);
    CHECK(!option_selected(id("x")) && !option_selected(id("y")) && option_selected(id("z")));
    el_set(id("x"), A_selected, S(""));
    control_reset(id("m"));
    CHECK(option_selected(id("y")) && !option_selected(id("z")));
}

/**
 * Check that 20,000 radio buttons and 20,000 options stay fast.
 * @return (void)
 */
static void t_many(void) {
    Buf h = {0};
    for (int i = 0; i < 20000; i++)
        buf_puts(&h, S("<input type=radio name=g checked>"));
    buf_puts(&h, S("<select id=s>"));
    for (int i = 0; i < 20000; i++)
        buf_puts(&h, S("<option>o"));
    buf_putc(&h, 0);
    f64 t = cpu_ms();
    load(h.p);
    CHECK(select_index(id("s")) == 0);
    int n = 0;
    for (Node* x = &D->n; x; x = node_next(x, &D->n))
        if (el_is(x, T_input))
            n += control_checked((Element*)x);
    CHECK(n == 1);
    for (Element* o = select_next(id("s"), NULL); o; o = select_next(id("s"), o))
        n += option_selected(o);
    CHECK(n == 2);
    CHECK(cpu_ms() - t < 3000);
    buf_free(&h);
}

/**
 * Test the form control model without a page.
 * @return (int)
 */
int main(void) {
    t_sanitize();
    t_value();
    t_checked();
    t_select();
    t_many();
    doc_free(D);
    TEST_DONE();
}
