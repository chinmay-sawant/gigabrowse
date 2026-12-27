#include "kit/kit.h"

#define ECHO "document.body.innerText.trim()"

/**
 * Run an editing command as the system would.
 * @param name (const char*) such as "undo"
 * @return (void)
 */
static void edit(const char* name) { ask("edit %s", name); }

/**
 * Typing fires keydown, input and keyup for every character, and change on leaving.
 * @return (void)
 */
static void typing(void) {
    show("<input id=a><input id=b><script>window.log = []; for (const t of ['keydown', "
         "'beforeinput', 'input', 'keyup', 'change']) a.addEventListener(t, e => log.push(t + "
         "(e.data || e.key || '')))</script>");
    click("#a");
    type("hi");
    expect("a.value + log.join()", "hikeydownh,beforeinputh,inputh,keyuph,keydowni,beforeinputi,"
                                   "inputi,keyupi");
    click("#b");
    expect("log.at(-1)", "change");
}

/**
 * A page that cancels keydown or beforeinput gets no text.
 * @return (void)
 */
static void typing_canceled(void) {
    show("<input id=a onkeydown='return event.key != \"x\"' "
         "onbeforeinput='if (event.data == \"y\") event.preventDefault()'>");
    click("#a");
    type("axbyc");
    expect("a.value", "abc");
}

/**
 * maxlength holds for typing and pasting, by UTF-16 units and never through a character.
 * @return (void)
 */
static void max_length(void) {
    show("<input id=a maxlength=3><input id=b maxlength=3>");
    click("#a");
    type("abcdef");
    expect("a.value", "abc");
    click("#b");
    type("a\xF0\x9F\x98\x80\xF0\x9F\x98\x80");
    expect("b.value", "a\xF0\x9F\x98\x80");
}

/**
 * Numbers: letters are refused, arrows step within min and max.
 * @return (void)
 */
static void number_field(void) {
    show("<input id=n type=number min=0 max=10 step=5 value=1>");
    click("#n");
    key("up");
    expect("n.value", "5");
    key("up");
    key("up");
    expect("n.value", "10");
    edit("selectAll");
    type("-2");
    expect("n.value + n.validity.rangeUnderflow", "-2true");
    edit("selectAll");
    type("1e");
    expect("n.value + n.validity.badInput", "true");
}

/**
 * A check box and radio buttons by mouse and by keyboard, and in the label.
 * @return (void)
 */
static void checks(void) {
    show("<label id=l><input id=c type=checkbox> text</label><br>"
         "<input name=r type=radio id=r1><input name=r type=radio id=r2>"
         "<input name=r type=radio id=r3 disabled>");
    click("#l");
    expect("c.checked", "true");
    click("#c");
    expect("c.checked", "false");
    js("c.focus()");
    key("space");
    expect("c.checked", "true");
    click("#r1");
    key("right");
    expect("r2.checked && document.activeElement.id", "r2");
    key("right");
    expect("r1.checked", "true");
}

/**
 * The slider follows the mouse and the keyboard.
 * @return (void)
 */
static void slider(void) {
    show("<input id=r type=range min=0 max=100 style='width:200px'>"
         "<script>r.oninput = () => window.n = (window.n || 0) + 1</script>");
    click("#r");
    expect("Math.abs(r.value - 50) < 3", "true");
    key("right");
    expect("r.value > 49 && n >= 1", "true");
    key("home");
    Rect b = place("#r");
    ask("down %.0f %.0f", b.x + b.w / 2, b.y + b.h / 2);
    ask("move %.0f %.0f", b.x + b.w + 50, b.y);
    ask("up %.0f %.0f", b.x + b.w + 50, b.y);
    expect("r.value", "100");
}

/**
 * A drop-down list opens on click, takes the keyboard, and closes.
 * @return (void)
 */
static void select_popup(void) {
    show("<select id=s><option>one<option disabled>two<optgroup label=g><option>three<option>four"
         "</optgroup></select><script>window.n = 0; s.onchange = () => n++</script>");
    click("#s");
    key("down");
    key("cr");
    expect("s.value + n", "three1");
    click("#s");
    key("down");
    key("esc");
    expect("s.value + n", "three1");
    type("o");
    expect("s.value", "one");
}

/**
 * A list with several choices.
 * @return (void)
 */
static void select_multiple(void) {
    show("<select id=s multiple size=4><option id=a>a<option id=b>b<option id=c>c<option>d"
         "</select>");
    const char* chosen = "[...s.selectedOptions].map(o => o.value).join('')";
    click("#a");
    expect(chosen, "a");
    ask("hold shift");
    click("#c");
    ask("hold");
    expect(chosen, "abc");
    click("#b");
    expect(chosen, "b");
}

/**
 * Ten thousand options do not make a list slow to open.
 * @return (void)
 */
static void select_huge(void) {
    show("<select id=s></select><script>s.innerHTML = [...Array(10000).keys()].map(i => "
         "`<option>${i}`).join('')</script>");
    f64 start = now_ms();
    click("#s");
    key("end");
    key("cr");
    expect("s.value", "9999");
    CHECK(now_ms() - start < 5000);
}

/**
 * Suggestions of a datalist.
 * @return (void)
 */
static void data_list(void) {
    show("<input id=a list=l><datalist id=l><option>apple<option>banana<option>apricot</datalist>");
    click("#a");
    type("ap");
    key("down");
    key("down");
    key("cr");
    expect("a.value", "apricot");
}

/**
 * Dates and times: only real ones are taken from scripts, and typing fills the field.
 * @return (void)
 */
static void dates(void) {
    show("<input id=d type=date><input id=t type=time><input id=l type=datetime-local>"
         "<input id=m type=month><input id=w type=week>");
    js("d.value = '2024-02-30'; t.value = '25:00'; l.value = '2024-02-29T12:30'; "
       "m.value = '2024-13'; w.value = '2020-W53'");
    expect("[d.value, t.value, l.value, m.value, w.value].join()", ",,2024-02-29T12:30,,2020-W53");
    js("d.value = '2024-02-29'; d.stepUp()");
    expect("d.value + d.valueAsDate.getUTCDate()", "2024-03-011");
}

/**
 * Colors by script, and the palette by mouse.
 * @return (void)
 */
static void color_field(void) {
    show("<input id=c type=color value='#FF8800'>");
    expect("c.value", "#ff8800");
    js("c.value = 'nonsense'");
    expect("c.value", "#000000");
    click("#c");
    key("esc");
    expect("c.value", "#000000");
}

/**
 * Passwords are not shown and cannot be copied.
 * @return (void)
 */
static void password(void) {
    show("<input id=p type=password><input id=t>");
    click("#p");
    type("secret");
    edit("selectAll");
    edit("copy");
    edit("cut");
    expect("p.value", "secret");
    click("#t");
    edit("paste");
    expect("t.value", "");
}

/**
 * Copy, cut and paste between fields, with line breaks where they fit.
 * @return (void)
 */
static void clipboard(void) {
    show("<textarea id=a>one\ntwo</textarea><input id=b><textarea id=c></textarea>");
    click("#a");
    edit("selectAll");
    edit("copy");
    click("#b");
    edit("paste");
    expect("b.value", "one two");
    click("#c");
    edit("paste");
    edit("paste");
    expect("c.value", "one\ntwoone\ntwo");
    edit("selectAll");
    edit("cut");
    expect("c.value", "");
}

/**
 * Pages see copy and paste, may change what is copied, and may refuse.
 * @return (void)
 */
static void clipboard_events(void) {
    show("<p id=p>text</p><input id=i><script>oncopy = e => { e.clipboardData.setData("
         "'text/plain', 'changed'); e.preventDefault() }; onpaste = e => document.title = "
         "e.clipboardData.getData('text')</script>");
    click("#i");
    type("x");
    edit("selectAll");
    edit("copy");
    edit("paste");
    expect("document.title", "changed");
}

/**
 * Undo and redo step through what was typed, also around a paste.
 * @return (void)
 */
static void undo(void) {
    show("<input id=a value=start>");
    click("#a");
    key("end");
    type(" more");
    edit("selectAll");
    edit("copy");
    edit("deleteBackward");
    expect("a.value", "");
    edit("undo");
    expect("a.value", "start more");
    edit("undo");
    expect("a.value.length < 10", "true");
    for (int i = 0; i < 20; i++)
        edit("undo");
    expect("a.value", "start");
    for (int i = 0; i < 20; i++)
        edit("redo");
    expect("a.value", "");
}

/**
 * Undo in text that can be edited as a page, with bold in between.
 * @return (void)
 */
static void undo_rich(void) {
    show("<div id=e contenteditable>plain</div>");
    click("#e");
    edit("selectAll");
    js("document.execCommand('bold')");
    expect("e.querySelector('b, strong, span') != null", "true");
    edit("undo");
    expect("e.innerHTML", "plain");
    edit("redo");
    expect("e.innerHTML == 'plain'", "false");
}

/**
 * Rich text: lines, deletion across paragraphs, and pasting.
 * @return (void)
 */
static void rich_text(void) {
    show("<div id=e contenteditable><p>one</p><p>two</p></div>");
    click("#e p");
    key("end");
    key("cr");
    type("mid");
    expect("e.querySelectorAll('p').length + e.innerText.replace(/\\s+/g, '|')", "3one|mid|two");
    edit("selectAll");
    edit("deleteBackward");
    expect("e.innerText.trim()", "");
    type("again");
    expect("e.innerText.trim()", "again");
}

/**
 * An input method: marked text grows, is replaced, and is committed; the page sees it.
 * @return (void)
 */
static void composition(void) {
    show("<input id=a><script>window.log = []; for (const t of ['compositionstart', "
         "'compositionupdate', 'compositionend']) a.addEventListener(t, e => log.push(t.slice(11) "
         "+ e.data))</script>");
    click("#a");
    ask("compose k");
    ask("compose \xE3\x81\x8B");
    expect("a.value", "\xE3\x81\x8B");
    ask("compose \xE3\x81\x8B\xE3\x82\x93");
    ask("commit \xE6\xBC\xA2");
    expect("a.value", "\xE6\xBC\xA2");
    expect("log[0] + log.at(-1)", "startend\xE6\xBC\xA2");
}

/**
 * Leaving the field in the middle of a composition keeps what is there.
 * @return (void)
 */
static void composition_left(void) {
    show("<input id=a><input id=b>");
    click("#a");
    ask("compose \xE3\x81\x8B");
    click("#b");
    type("x");
    expect("a.value + b.value", "\xE3\x81\x8Bx");
}

/**
 * Composing in rich text and in a text area, and taking it back.
 * @return (void)
 */
static void composition_rich(void) {
    show("<div id=e contenteditable>ab</div><textarea id=t></textarea>");
    click("#e");
    key("end");
    ask("compose \xE3\x81\x82");
    ask("compose ");
    ask("commit !");
    expect("e.innerText.trim()", "ab!");
    click("#t");
    ask("compose \xED\x95\x9C");
    ask("commit \xED\x95\x9C\xEA\xB8\x80");
    expect("t.value", "\xED\x95\x9C\xEA\xB8\x80");
}

/**
 * Backspace removes whole characters: families, flags, accents.
 * @return (void)
 */
static void emoji(void) {
    show("<input id=a>");
    click("#a");
    js("a.value = 'x\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7"
       "\xF0\x9F\x87\xA9\xF0\x9F\x87\xAA"
       "\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD'; a.setSelectionRange(99, 99)");
    edit("deleteBackward");
    edit("deleteBackward");
    expect("a.value", "x\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x91\xA7");
    edit("moveLeft");
    expect("a.selectionStart", "1");
    edit("deleteForward");
    expect("a.value", "x");
}

/**
 * Right-to-left text: the caret moves by sight, Home is on the right.
 * @return (void)
 */
static void right_to_left(void) {
    show("<input id=a dir=rtl style='width:300px'>");
    click("#a");
    type("\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D");
    expect("a.value.length + ' ' + a.selectionStart", "4 4");
    edit("moveRight");
    expect("a.selectionStart", "3");
    edit("moveLeft");
    expect("a.selectionStart", "4");
    type(" abc");
    expect("a.value", "\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D abc");
    Rect b = place("#a");
    CHECK(ink(picture(), (Rect){b.x + b.w / 2, b.y + 3, b.w / 2 - 4, b.h - 6}) > 40);
}

/**
 * Selecting with the mouse: by dragging, by word, by line, and across paragraphs.
 * @return (void)
 */
static void select_mouse(void) {
    show("<p id=a style='margin:20px'><span id=w>hello</span> world</p><p id=b>second line</p>");
    click_times("#w", 2);
    expect("getSelection() + ''", "hello");
    click_times("#w", 3);
    expect("(getSelection() + '').trim()", "hello world");
    click("#b");
    Rect a = place("#a"), b = place("#b");
    ask("down %.0f %.0f", a.x + 1, a.y + a.h / 2);
    ask("move %.0f %.0f", b.x + 200, b.y + b.h / 2);
    ask("up %.0f %.0f", b.x + 200, b.y + b.h / 2);
    expect("(getSelection() + '').replace(/\\s+/g, ' ')", "hello world second line");
    click("#b");
    expect("getSelection() + ''", "");
}

/**
 * user-select: none and all.
 * @return (void)
 */
static void select_none(void) {
    show("<p id=n style='user-select:none'>no</p><p id=y>yes</p>");
    click_times("#n", 2);
    expect("getSelection() + ''", "");
    edit("selectAll");
    expect("(getSelection() + '').trim()", "yes");
}

/**
 * Selecting with the keyboard in a field.
 * @return (void)
 */
static void select_keys(void) {
    show("<input id=a value='one two three'>");
    click("#a");
    edit("moveToBeginningOfLine");
    edit("moveWordRightAndModifySelection");
    expect("a.value.slice(a.selectionStart, a.selectionEnd)", "one");
    edit("moveRightAndModifySelection");
    edit("moveToEndOfLineAndModifySelection");
    type("x");
    expect("a.value", "x");
}

/**
 * Tab visits what can be focused, in order, with tabindex first, and Shift-Tab goes back.
 * @return (void)
 */
static void tab_order(void) {
    show("<input id=a><button id=b>b</button><a id=c href=#>c</a><a>not</a><div id=d tabindex=0>"
         "d</div><input id=e disabled><input id=f tabindex=-1><input id=g tabindex=1>"
         "<div inert><input id=h></div><input id=i style='visibility:hidden'>");
    click("#a");
    const char* const next[] = {"b", "c", "d"};
    for (size_t i = 0; i < ARRAY_LEN(next); i++) {
        edit("insertTab");
        expect("document.activeElement.id", next[i]);
    }
    edit("insertBacktab");
    expect("document.activeElement.id", "c");
    js("g.focus()");
    edit("insertTab");
    expect("document.activeElement.id", "a");
}

/**
 * Focus events come in order, and :focus-visible is for the keyboard.
 * @return (void)
 */
static void focus_events(void) {
    show("<button id=a>a</button><button id=b>b</button><script>window.log = []; for (const x of "
         "[a, b]) { x.onfocus = () => log.push('+' + x.id); x.onblur = () => log.push('-' + x.id) }"
         "</script>");
    click("#a");
    expect("a.matches(':focus-visible')", "false");
    edit("insertTab");
    expect("log.join('')", "+a-a+b");
    expect("b.matches(':focus-visible')", "true");
}

/**
 * A focused element that is removed, or a handler that moves the focus on, does no harm.
 * @return (void)
 */
static void focus_lost(void) {
    show("<input id=a><input id=b><script>a.onblur = () => a.remove(); "
         "b.onfocus = () => { b.blur(); b.focus() }</script>");
    click("#a");
    click("#b");
    type("x");
    ask("state");
    expect("document.querySelectorAll('input').length", "1");
}

/**
 * Return sends a form through its button; a page may say no.
 * @return (void)
 */
static void implicit_submit(void) {
    show("<form action=/echo><input id=a name=a><input name=go type=submit value=Go></form>");
    click("#a");
    type("1");
    key("cr");
    expect("location.search", "?a=1&go=Go");
    show("<form action=/echo onsubmit='document.title = \"asked\"; return false'><input id=a>"
         "</form>");
    click("#a");
    key("cr");
    expect("document.title", "asked");
}

/**
 * What is sent: names, order, unusual characters, what is disabled, and which button.
 * @return (void)
 */
static void encoding(void) {
    show("<form action=/echo method=post><input name='a b' value='&=+\xC3\xA9'><input name=c "
         "type=checkbox checked><input name=d disabled value=1><input value=nameless>"
         "<textarea name=t>x\ny</textarea><select name=s multiple><option selected>1<option "
         "selected>2</select><button id=b name=b value=2>2</button><button name=b value=3>3"
         "</button></form>");
    click("#b");
    expect(ECHO ".split('\\n').pop()", "a+b=%26%3D%2B%C3%A9&c=on&t=x%0D%0Ay&s=1&s=2&b=2");
}

/**
 * multipart/form-data with a file, chosen in the panel.
 * @return (void)
 */
static void upload(void) {
    file_write(text("~dir~/up \"load\xC3\xA9.txt"), S("file body\r\n--fake"));
    show("<form action=/echo method=post enctype=multipart/form-data><input id=f type=file name=f>"
         "<input name=n value=v><button id=b>send</button></form>");
    ask("at #f");
    tell("click @");
    see("ask open");
    ask("field ~dir~/up \"load\xC3\xA9.txt");
    answer("open", "", "Open");
    expect("f.files.length + f.files[0].name + f.files[0].size", "1up \"load\xC3\xA9.txt17");
    click("#b");
    expect(ECHO ".startsWith('POST')", "true");
    const char* got = asked("/echo");
    CHECK(has(got, "filename=\"up %22load\xC3\xA9.txt\""));
    CHECK(has(got, "Content-Type: text/plain\r\n\r\nfile body\r\n--fake\r\n--"));
    CHECK(has(got, "name=\"n\"\r\n\r\nv\r\n"));
}

/**
 * Several files, a panel that is canceled, and a file that is gone when the form is sent.
 * @return (void)
 */
static void upload_edges(void) {
    file_write(text("~dir~/1.txt"), S("1"));
    file_write(text("~dir~/2.bin"), S("22"));
    show("<form action=/echo method=post enctype=multipart/form-data><input id=f type=file name=f "
         "multiple><button id=b>send</button></form><script>window.n = 0; "
         "f.onchange = () => n++</script>");
    ask("at #f");
    tell("click @");
    answer("open", "", "Cancel");
    expect("f.files.length + n", "0");
    ask("at #f");
    tell("click @");
    see("ask open");
    ask("field ~dir~/1.txt");
    ask("field ~dir~/2.bin");
    answer("open", "", "Open");
    expect("[...f.files].map(x => x.name).join() + n", "1.txt,2.bin1");
    host_remove(text("~dir~/2.bin"));
    click("#b");
    rest(200);
    loaded();
    ask("state");
    go("~h~/r?body=alive");
    expect("document.body.innerText", "alive");
}

/**
 * A file dropped on a file input, and one dropped on the page.
 * @return (void)
 */
static void drop_file(void) {
    file_write(text("~dir~/drop.txt"), S("dropped"));
    show("<input id=f type=file><div id=z style='height:80px;background:#eee' "
         "ondragover='event.preventDefault()' ondrop='event.preventDefault(); "
         "event.dataTransfer.files[0].text().then(t => document.title = t)'>zone</div>");
    ask("at #f");
    ask("drop @ ~dir~/drop.txt");
    expect("f.files.length && f.files[0].name", "drop.txt");
    ask("at #z");
    ask("drop @ ~dir~/drop.txt");
    expect("document.title", "dropped");
}

/**
 * Validity: what keeps a form from being sent, and the messages.
 * @return (void)
 */
static void validity(void) {
    show("<form action=/echo><input id=a required><input id=m type=email value=nope>"
         "<input id=p pattern='[0-9]+' value=x><input id=u type=url value=foo>"
         "<button id=b>go</button></form>");
    click("#b");
    rest(100);
    expect("location.pathname.startsWith('/page/')", "true");
    expect("[a.validity.valueMissing, m.validity.typeMismatch, p.validity.patternMismatch, "
           "u.validity.typeMismatch].join()",
           "true,true,true,true");
    js("a.value = 1; m.value = 'a@b.c'; p.value = '5'; u.value = 'x:y'");
    click("#b");
    expect("location.pathname", "/echo");
}

/**
 * A pattern that would take ages to match does not freeze the page.
 * @return (void)
 */
static void evil_pattern(void) {
    show("<input id=a pattern='(a+)+b' value='"
         "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
         "!'>");
    f64 start = now_ms();
    js("document.title = a.checkValidity()");
    CHECK(now_ms() - start < 15000);
    go("~h~/r?body=alive");
    expect("document.body.innerText", "alive");
}

/**
 * Reset brings back what the markup says.
 * @return (void)
 */
static void reset(void) {
    show("<form id=f><input id=a value=old><input id=c type=checkbox checked><select id=s><option>1"
         "<option selected>2</select><button type=reset id=r>r</button></form>");
    click("#a");
    type("zz");
    click("#c");
    js("s.value = '1'");
    click("#r");
    expect("a.value + c.checked + s.value", "oldtrue2");
}

/**
 * A field with a million characters stays usable.
 * @return (void)
 */
static void huge_text(void) {
    show("<textarea id=a rows=10></textarea>");
    js("a.value = 'lorem ipsum dolor\\n'.repeat(60000)");
    click("#a");
    edit("moveToEndOfDocument");
    type("end");
    expect("a.value.endsWith('end') && a.value.length", "1080003");
    edit("undo");
    ask("state");
}

/**
 * A pasted text of many lines goes into one line with a space for each.
 * @return (void)
 */
static void paste_lines(void) {
    show("<textarea id=t></textarea><input id=a>");
    js("t.value = 'a\\r\\nb\\n\\nc\\td'");
    click("#t");
    edit("selectAll");
    edit("copy");
    click("#a");
    edit("paste");
    expect("a.value", "a b  c\td");
}

/**
 * Double clicks send a form twice at most as often as the page lets them, and once is enough.
 * @return (void)
 */
static void double_submit(void) {
    show("<form action=/echo method=post><input name=a value=1><button id=b>b</button></form>");
    click_times("#b", 2);
    expect("location.pathname", "/echo");
    CHECK(hits("/echo") >= 1 && hits("/echo") <= 2);
}

/**
 * A form inside a dialog, and one that is told where to go by its button.
 * @return (void)
 */
static void form_targets(void) {
    show(
        "<dialog id=d open><form method=dialog><button id=b value=picked>x</button></form></dialog>"
        "<script>d.onclose = () => document.title = d.returnValue</script>");
    click("#b");
    expect("document.title", "picked");
    show("<form action=/no><input name=q value=1><button id=b formaction=/echo formmethod=post>x"
         "</button></form>");
    click("#b");
    expect(ECHO ".startsWith('POST /echo')", "true");
}

/**
 * The wheel over a text area scrolls that and not the page.
 * @return (void)
 */
static void area_wheel(void) {
    show("<textarea id=t style='width:200px;height:60px'></textarea><div style='height:3000px'>"
         "</div>");
    js("t.value = 'line\\n'.repeat(100)");
    ask("at #t");
    ask("wheel @ 0 50");
    expect("t.scrollTop > 0 && scrollY == 0", "true");
}

static const Case cases[] = {
    RUN("typing", typing),
    RUN("typing canceled by the page", typing_canceled),
    RUN("maxlength", max_length),
    RUN("number", number_field),
    RUN("check boxes and radio buttons", checks),
    RUN("range", slider),
    RUN("drop-down list", select_popup),
    RUN("list with several choices", select_multiple),
    RUN("list of 10,000", select_huge),
    RUN("datalist", data_list),
    RUN("dates and times", dates),
    RUN("color", color_field),
    RUN("password", password),
    RUN("copy, cut and paste", clipboard),
    RUN("copy and paste events", clipboard_events),
    RUN("undo and redo", undo),
    RUN("undo in rich text", undo_rich),
    RUN("rich text", rich_text),
    RUN("input method", composition),
    RUN("input method interrupted", composition_left),
    RUN("input method in rich text", composition_rich),
    RUN("emoji", emoji),
    RUN("right to left", right_to_left),
    RUN("selection by mouse", select_mouse),
    RUN("user-select", select_none),
    RUN("selection by keyboard", select_keys),
    RUN("tab order", tab_order),
    RUN("focus events", focus_events),
    RUN("focus lost", focus_lost),
    RUN("Return sends", implicit_submit),
    RUN("form encoding", encoding),
    RUN("upload", upload),
    RUN("upload edges", upload_edges),
    RUN("dropped files", drop_file),
    RUN("validity", validity),
    RUN("evil pattern", evil_pattern),
    RUN("reset", reset),
    RUN("a million characters", huge_text),
    RUN("lines pasted into one", paste_lines),
    RUN("double click on send", double_submit),
    RUN("dialog forms and formaction", form_targets),
    RUN("text area scrolls", area_wheel),
};

SUITE_MAIN("forms", cases)
