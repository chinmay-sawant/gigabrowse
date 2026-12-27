#include "input_page.h"
bool control_text(void* ud, Element* e, Str* text, bool* placeholder);
#define SEL(id, want) CHECK_STR(sel(id), S(want))
#define HTML(id, want) JS("$('" id "').innerHTML", want)
#define EV                                                                                         \
    "<script>on(document, 'beforeinput input change select compositionstart compositionupdate "    \
    "compositionend copy cut paste', e => log(e.type + (e.inputType ? ':' + e.inputType + "        \
    "(e.data === null ? '' : ':' + e.data) : e.data ? ':' + e.data : '')))</script>"

/**
 * Insert committed text at the focus.
 * @param s (const char*)
 * @return (void)
 */
static void ins(const char* s) { page_insert_text(P, str_c(s), false); }

/**
 * Replace the text under composition, as an input method does.
 * @param s (const char*)
 * @return (void)
 */
static void compose(const char* s) { page_insert_text(P, str_c(s), true); }

/**
 * Check movement, selection, word and line deletion, and undo in a text field.
 * @return (void)
 */
static void t_field(void) {
    load("<input id=i value='one two  three'><input id=j>" EV);
    click("i");
    cmd("moveToEndOfDocument");
    SEL("i", "14-14");
    cmd("moveLeft");
    cmd("moveWordLeft");
    SEL("i", "9-9");
    cmd("moveWordLeft");
    SEL("i", "4-4");
    cmd("moveWordRight");
    SEL("i", "7-7");
    cmd("moveWordRightAndModifySelection");
    SEL("i", "7-14");
    cmd("moveLeftAndModifySelection");
    SEL("i", "7-13");
    cmd("moveLeft");
    SEL("i", "7-7");
    cmd("moveToBeginningOfLineAndModifySelection");
    SEL("i", "0-7<");
    js("L.length = 0");
    ins("X");
    VAL("i", "X  three");
    SEL("i", "1-1");
    LOGGED("beforeinput:insertText:X input:insertText:X");
    cmd("undo");
    VAL("i", "one two  three");
    SEL("i", "0-7");
    LOGGED("beforeinput:historyUndo input:historyUndo");
    cmd("redo");
    VAL("i", "X  three");
    cmd("undo");
    cmd("moveToEndOfLine");
    js("L.length = 0");
    cmd("deleteWordBackward");
    VAL("i", "one two  ");
    LOGGED("beforeinput:deleteWordBackward input:deleteWordBackward");
    cmd("deleteToBeginningOfLine");
    VAL("i", "");
    LOGGED("beforeinput:deleteSoftLineBackward input:deleteSoftLineBackward");
    cmd("deleteBackward");
    LOGGED("beforeinput:deleteContentBackward");
    cmd("selectAll");
    type("hello");
    cmd("moveLeft");
    type("XY");
    VAL("i", "hellXYo");
    cmd("undo");
    VAL("i", "hello");
    cmd("undo");
    VAL("i", "");
    cmd("redo");
    cmd("redo");
    VAL("i", "hellXYo");
    cmd("redo");
    VAL("i", "hellXYo");
    control_set_value(el("i"), S("fresh"));
    page_control_text_changed(P, el("i"));
    cmd("undo");
    VAL("i", "fresh");
    js("L.length = 0");
    type("!");
    js("L.length = 0");
    click("j");
    LOGGED("change");
    click("i");
    click("j");
    LOGGED("");
    click("i");
    type("?");
    js("L.length = 0");
    enter();
    LOGGED("beforeinput:insertLineBreak change");
}

/**
 * Check that the caret steps by grapheme cluster, and visually in mixed directions.
 * @return (void)
 */
static void t_grapheme_bidi(void) {
    load("<input id=i style='width:300px'>" EV);
    click("i");
    ins("a\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7"
        "e\xCC\x81z");
    SEL("i", "12-12");
    cmd("moveLeft");
    SEL("i", "11-11");
    cmd("moveLeft");
    SEL("i", "9-9");
    cmd("moveLeft");
    SEL("i", "1-1");
    cmd("moveRight");
    SEL("i", "9-9");
    cmd("deleteBackward");
    VAL("i", "ae\xCC\x81z");
    cmd("deleteForward");
    VAL("i", "az");
    cmd("selectAll");
    ins("ab \xD7\x90\xD7\x91\xD7\x92 cd");
    cmd("moveToBeginningOfLine");
    SEL("i", "0-0");
    int seen[10] = {0}, k = 0;
    f32 x   = -1;
    bool ok = true;
    for (int i = 0; i < 9; i++) {
        u32 s, e;
        int d;
        control_range(el("i"), &s, &e, &d);
        Rect r;
        ok = ok && page_caret_rect(P, &r) && r.x >= x;
        x  = r.x;
        seen[MIN(s, 9)]++;
        k++;
        cmd("moveRight");
    }
    CHECK(ok && k == 9);
    SEL("i", "9-9");
    for (int i = 0; i < 9; i++)
        cmd("moveLeft");
    SEL("i", "0-0");
    cmd("moveToEndOfLine");
    cmd("transpose");
    VAL("i", "ab \xD7\x90\xD7\x91\xD7\x92 dc");
}

/**
 * Check maxlength, password, number, readonly and email fields.
 * @return (void)
 */
static void t_limits(void) {
    load("<input id=m maxlength=5 value=abc><input id=p type=password value=x><input id=n "
         "type=number value=5 min=0 max=7 step=2><input id=r readonly value=ro><input id=e "
         "type=email><textarea id=t maxlength=4></textarea>" EV);
    click("m");
    cmd("moveToEndOfLine");
    ins("defg");
    VAL("m", "abcde");
    js("L.length = 0");
    ins("h");
    LOGGED("beforeinput:insertText:h");
    buf_puts(&H.clip, S("1\n2\r\n3"));
    cmd("selectAll");
    cmd("paste");
    VAL("m", "1 2 3");
    click("p");
    cmd("selectAll");
    H.clip.n = 0;
    cmd("copy");
    CHECK(H.clip.n == 0);
    cmd("cut");
    CHECK(H.clip.n == 0);
    VAL("p", "x");
    bool ph;
    Str t;
    Buf shown = {0};
    if (control_text(NULL, el("p"), &t, &ph))
        buf_puts(&shown, t);
    CHECK_STR(buf_str(&shown), S("\xE2\x80\xA2"));
    buf_free(&shown);
    click("n");
    cmd("moveUp");
    VAL("n", "6");
    cmd("moveUp");
    VAL("n", "6");
    cmd("moveDown");
    VAL("n", "4");
    cmd("selectAll");
    type("1a2");
    VAL("n", "12");
    type("e");
    VAL("n", "");
    type("2");
    VAL("n", "12e2");
    click("r");
    js("L.length = 0");
    type("x");
    VAL("r", "ro");
    JS("L.filter(x => /input/.test(x)).join()", "");
    cmd("selectAll");
    cmd("copy");
    CHECK_STR(buf_str(&H.clip), S("ro"));
    click("t");
    type("ab");
    enter();
    type("cd");
    VAL("t", "ab\nc");
}

/**
 * Check composition: its events, commit, cancel, undo, and commit on blur.
 * @return (void)
 */
static void t_ime(void) {
    load("<input id=i value=ab><div id=c contenteditable>xy</div>" EV);
    click("i");
    cmd("moveToEndOfLine");
    js("L.length = 0");
    compose("k");
    compose("ka");
    VAL("i", "abka");
    LOGGED("compositionstart beforeinput:insertCompositionText:k compositionupdate:k "
           "input:insertCompositionText:k beforeinput:insertCompositionText:ka "
           "compositionupdate:ka input:insertCompositionText:ka");
    ins("\xE3\x81\x8B");
    VAL("i", "ab\xE3\x81\x8B");
    SEL("i", "3-3");
    JS("L.at(-1)", "compositionend:\xE3\x81\x8B");
    cmd("undo");
    VAL("i", "ab");
    compose("zz");
    compose("");
    VAL("i", "ab");
    compose("q");
    page_set_focus(P, el("c"), true);
    VAL("i", "abq");
    cmd("moveToEndOfDocument");
    js("L.length = 0");
    compose("n");
    compose("ni");
    HTML("c", "xyni");
    ins("\xE4\xBD\xA0");
    HTML("c", "xy\xE4\xBD\xA0");
    cmd("undo");
    HTML("c", "xy");
}

/**
 * Check movement by visual line, line breaks and wrapped lines in a textarea.
 * @return (void)
 */
static void t_textarea(void) {
    load("<textarea id=t style='width:200px;height:100px;font:16px/20px "
         "monospace;padding:0;border:0'>first line\nab\nthird line here</textarea>" EV);
    Rect r = rect("t");
    at(r.x + 50, r.y + 10);
    click_n(1);
    SEL("t", "5-5");
    cmd("moveDown");
    SEL("t", "13-13");
    cmd("moveDown");
    SEL("t", "19-19");
    cmd("moveUp");
    cmd("moveUp");
    SEL("t", "5-5");
    cmd("moveUp");
    SEL("t", "0-0");
    cmd("moveDownAndModifySelection");
    SEL("t", "0-13");
    cmd("moveToEndOfDocument");
    SEL("t", "29-29");
    cmd("moveToBeginningOfLine");
    SEL("t", "14-14");
    cmd("moveUp");
    cmd("moveToEndOfLine");
    enter();
    type("new");
    VAL("t", "first line\nab\nnew\nthird line here");
    cmd("moveToBeginningOfDocument");
    cmd("deleteToEndOfLine");
    VAL("t", "\nab\nnew\nthird line here");
    cmd("deleteForward");
    VAL("t", "ab\nnew\nthird line here");
    control_set_value(el("t"), S("aaaaaaaaaaaaaaa bbbbbbbbbbbbbbb ccc"));
    settle();
    cmd("moveToBeginningOfDocument");
    cmd("moveToEndOfLine");
    u32 s, e;
    control_range(el("t"), &s, &e, NULL);
    CHECK(s == 15 || s == 16);
    cmd("moveToBeginningOfLine");
    SEL("t", "0-0");
    cmd("moveDown");
    SEL("t", "16-16");
    control_set_value(el("t"), S("first line\nsecond row"));
    settle();
    at(r.x + 15, r.y + 10);
    click_n(2);
    SEL("t", "0-5");
    click_n(3);
    SEL("t", "0-11");
    press(0, 1);
    at(r.x + 30, r.y + 30);
    lift(0, 1);
    control_range(el("t"), &s, &e, NULL);
    CHECK(s <= 2 && e >= 13 && e <= 15);
    at(r.x + 15, r.y + 10);
    press(0, 1);
    lift(0, 1);
    press(0, 2);
    at(r.x + 80, r.y + 10);
    lift(0, 2);
    SEL("t", "0-10");
    cmd("moveToEndOfDocument");
    for (int i = 0; i < 10; i++)
        enter();
    settle();
    CHECK(top_of_scroll("t") > 50);
}

/**
 * Check that a field scrolls to its caret and while dragging past its edge.
 * @return (void)
 */
static void t_long_line(void) {
    load("<input id=i style='width:100px'><input id=d style='width:100px;direction:rtl'>");
    click("i");
    for (int i = 0; i < 60; i++)
        type("m");
    settle();
    Box* b = box_of(&el("i")->n);
    CHECK(b && b->scroll_x > 300);
    Rect c, r = rect("i");
    CHECK(page_caret_rect(P, &c) && c.x > r.x && c.x < r.x + r.w);
    cmd("moveToBeginningOfLine");
    settle();
    b = box_of(&el("i")->n);
    CHECK(b && b->scroll_x == 0);
    at(r.x + 50, r.y + r.h / 2);
    press(0, 1);
    at(r.x + 400, r.y + r.h / 2);
    page_run(P, 900);
    lift(0, 1);
    u32 s, e;
    control_range(el("i"), &s, &e, NULL);
    CHECK(s < 10 && e > 12);
}

/**
 * Check cut and paste with their events, and a cancelled paste.
 * @return (void)
 */
static void t_clipboard(void) {
    load("<input id=i value='some text'><input id=j>" EV);
    page_set_focus(P, el("i"), true);
    cmd("selectAll");
    js("L.length = 0");
    cmd("cut");
    VAL("i", "");
    CHECK_STR(buf_str(&H.clip), S("some text"));
    LOGGED("cut beforeinput:deleteByCut input:deleteByCut");
    page_set_focus(P, el("j"), true);
    cmd("paste");
    VAL("j", "some text");
    JS("L.join(' ')",
       "change paste beforeinput:insertFromPaste:some text input:insertFromPaste:some text");
    js("on($('j'), 'paste', e => e.preventDefault())");
    cmd("paste");
    VAL("j", "some text");
}

/**
 * Check editing, formatting commands and undo in a contenteditable element.
 * @return (void)
 */
static void t_rich(void) {
    load("<div id=c contenteditable><p>one two</p><p>three</p></div>" EV);
    click("c");
    cmd("moveToBeginningOfDocument");
    cmd("moveToEndOfLine");
    js("L.length = 0");
    type("!");
    HTML("c", "<p>one two!</p><p>three</p>");
    LOGGED("beforeinput:insertText:! input:insertText:!");
    enter();
    type("x");
    HTML("c", "<p>one two!</p><p>x</p><p>three</p>");
    cmd("deleteBackward");
    cmd("deleteBackward");
    HTML("c", "<p>one two!</p><p>three</p>");
    cmd("moveRight");
    cmd("deleteBackward");
    HTML("c", "<p>one two!three</p>");
    cmd("undo");
    HTML("c", "<p>one two!</p><p>three</p>");
    cmd("moveToBeginningOfDocument");
    cmd("moveWordRightAndModifySelection");
    page_exec_command(P, S("bold"), S(""));
    HTML("c", "<p><b>one</b> two!</p><p>three</p>");
    Buf v = {0};
    CHECK(page_query_command(P, S("bold"), 2, &v));
    buf_free(&v);
    page_exec_command(P, S("bold"), S(""));
    HTML("c", "<p>one two!</p><p>three</p>");
    cmd("undo");
    HTML("c", "<p><b>one</b> two!</p><p>three</p>");
    cmd("undo");
    HTML("c", "<p>one two!</p><p>three</p>");
    cmd("selectAll");
    cmd("copy");
    CHECK_STR(buf_str(&H.clip), S("one two!\n\nthree"));
    cmd("deleteBackward");
    type("z");
    JS("$('c').textContent", "z");
    for (int i = 0; i < 20; i++)
        cmd("undo");
    HTML("c", "<p>one two</p><p>three</p>");
    for (int i = 0; i < 20; i++)
        cmd("redo");
    JS("$('c').textContent", "z");
    H.clip.n = 0;
    buf_puts(&H.clip, S("a <b>&\nsecond"));
    cmd("paste");
    JS("$('c').textContent", "za <b>&second");
    load("<div id=c contenteditable><p>ab</p></div>" EV);
    click("c");
    cmd("moveToEndOfDocument");
    K.shift = true;
    enter();
    K.shift = false;
    ins("c");
    HTML("c", "<p>ab<br>c<br></p>");
    LOGGED("beforeinput:insertLineBreak input:insertLineBreak beforeinput:insertText:c "
           "input:insertText:c");
    cmd("selectAll");
    K.meta = true;
    key("b", "KeyB", 66, NULL, NULL);
    CHECK(page_key_taken(P));
    HTML("c", "<p><b>ab</b><br><b>c</b><br></p>");
    js("addEventListener('keydown', e => e.code == 'KeyS' && e.preventDefault())");
    key("s", "KeyS", 83, NULL, NULL);
    CHECK(page_key_taken(P));
    key("p", "KeyP", 80, NULL, NULL);
    CHECK(!page_key_taken(P));
    K.meta = false;
    load("<div id=c contenteditable>x</div><script>window.hit = 0</script>");
    click("c");
    cmd("selectAll");
    page_exec_command(P, S("insertHTML"), S("<b>q</b><script>hit=1</script>"));
    settle();
    JS("$('c').querySelector('b').textContent + hit", "q0");
    page_exec_command(P, S("selectAll"), S(""));
    page_exec_command(P, S("insertText"), S("plain"));
    JS("$('c').textContent", "plain");
    load("<div id=c contenteditable>ab<span contenteditable=false id=no>XX</span>cd</div><div id=o "
         "contenteditable=plaintext-only>q</div>");
    click("c");
    cmd("moveToEndOfDocument");
    cmd("deleteBackward");
    cmd("deleteBackward");
    cmd("deleteBackward");
    JS("$('c').textContent", "ab");
    click("o");
    cmd("selectAll");
    page_exec_command(P, S("bold"), S(""));
    HTML("o", "q");
}

/**
 * Undo a step whose selection began in a text that is gone since, and was not part of the change.
 * @return (void)
 */
static void t_undo_point_gone(void) {
    for (int redo = 0; redo < 2; redo++) {
        load("<div id=c contenteditable><b id=b>ab</b><i>cd</i></div>");
        click("c");
        cmd("moveToBeginningOfDocument");
        cmd("moveRight");
        cmd("moveRight");
        cmd("moveRightAndModifySelection");
        page_exec_command(P, S("underline"), S(""));
        JS("$('c').querySelector('u').textContent", "c");
        if (redo)
            cmd("undo");
        js("$('b').textContent = 'new'");
        click("c");
        js_gc(browser_runtime(B));
        js("setTimeout(() => 0)");
        settle();
        cmd(redo ? "redo" : "undo");
        CHECK_STR(js("$('c').textContent + $('c').querySelectorAll('u').length"),
                  redo ? S("newcd1") : S("newcd0"));
    }
}

/**
 * Undo a step whose selection began in a text that a frame has taken since; then the frame goes.
 * @return (void)
 */
static void t_undo_point_moved(void) {
    load("<div id=c contenteditable><b id=b>ab</b><i>cd</i></div><iframe id=f></iframe>");
    click("c");
    cmd("moveToBeginningOfDocument");
    cmd("moveRight");
    cmd("moveRight");
    cmd("moveRightAndModifySelection");
    page_exec_command(P, S("underline"), S(""));
    js("$('f').contentDocument.body.append($('b').firstChild)");
    click("c");
    cmd("undo");
    JS("$('c').textContent + $('c').querySelectorAll('u').length", "cd0");
    js("$('f').remove()");
    js_gc(browser_runtime(B));
    js("setTimeout(() => 0)");
    settle();
    type("x");
    JS("$('c').textContent.length", "3");
}

/**
 * Test text editing in fields and in contenteditable.
 * @return (int)
 */
int main(void) {
    setup();
    t_field();
    t_grapheme_bidi();
    t_limits();
    t_ime();
    t_textarea();
    t_long_line();
    t_clipboard();
    t_rich();
    t_undo_point_gone();
    t_undo_point_moved();
    teardown();
    TEST_DONE();
}
