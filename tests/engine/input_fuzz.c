#include "input_page.h"
#include <time.h>
static const char page[] =
    "<style>.x { display: none } #sc { height: 60px; overflow: auto; resize: both } dialog { "
    "border: 1px solid }</style>"
    "<div id=root><input id=e0 value='some text' maxlength=20><input id=e1 type=number value=3 "
    "min=0 max=9><textarea id=e2 rows=3>one\ntwo three\n\nfour</textarea><select "
    "id=e3><option>a<option selected>b<optgroup label=g><option>c</optgroup></select>"
    "<select id=e4 multiple size=3><option>x<option>y<option>z<option>w</select><input id=e5 "
    "type=range><input id=e6 type=checkbox><input id=e7 type=radio name=r><input id=e8 type=radio "
    "name=r checked><input id=e9 list=dl><datalist id=dl><option>alpha<option>beta</datalist>"
    "<input id=e10 type=color><input id=e11 type=password value=pw><input id=e12 type=file><label "
    "id=e13 for=e6>label <b>bold</b></label><button id=e14>go</button><a id=e15 href='#h'>link "
    "<i>it</i></a><details id=e16><summary>sum</summary>body</details>"
    "<div id=e17 contenteditable><p>para <b>bold</b> "
    "one</p><ul><li>item</li><li>two</li></ul>tail<br><span "
    "contenteditable=false>island</span></div><div id=sc><div id=e18 style='height:300px' "
    "draggable=true>drag \xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D text</div></div>"
    "<div id=host></div><iframe id=e19 srcdoc='<input id=q value=inner><p "
    "contenteditable>rich</p><div style=\"height:900px\">text</div>' "
    "style='width:200px;height:80px'></iframe><p id=e20>plain paragraph with words</p><form "
    "id=e21><input id=e22><input type=submit id=e23></form></div>"
    "<script>const s = $('host').attachShadow({mode: 'open', delegatesFocus: true}); s.innerHTML = "
    "'<input value=shadow><slot></slot><div tabindex=0>div</div>';"
    "let seed = 1; const rnd = n => (seed = (seed * 1103515245 + 12345) & 0x7fffffff, (seed >> 8) "
    "% n);"
    "const pick = () => $('e' + rnd(24)) || document.body;"
    "const types = ['text', 'number', 'checkbox', 'radio', 'range', 'file', 'hidden', 'password', "
    "'search', 'color', 'date'];"
    "let depth = 0;"
    "function chaos(e) { if (rnd(rate) || depth > 2) return; depth++; const t = rnd(2) ? e.target "
    ": pick(); try { switch (rnd(18)) {"
    "case 0: if (t.remove && t != document.body && t != document.documentElement) { const p = "
    "t.parentNode; t.remove(); if (rnd(2) && p) p.appendChild(t); } break;"
    "case 1: t.setAttribute('type', types[rnd(types.length)]); break;"
    "case 2: t.focus && t.focus(); break; case 3: t.blur && t.blur(); break;"
    "case 4: e.preventDefault(); break; case 5: t.setAttribute('class', 'x'); setTimeout(() => "
    "t.removeAttribute('class'), 0); break;"
    "case 6: t.setAttribute('disabled', ''); setTimeout(() => t.removeAttribute('disabled'), 1); "
    "break;"
    "case 7: if (t.nodeType == 1 && t.id && t.id != 'root' && rnd(3) == 0) t.innerHTML = '<b>new "
    "<input> ' + rnd(100) + '</b>'; break;"
    "case 8: t.click && t.click(); break; case 9: getSelection().removeAllRanges(); break;"
    "case 10: t.firstChild && getSelection().setBaseAndExtent(t.firstChild, 0, t, "
    "t.childNodes.length); break;"
    "case 11: t.normalize && t.normalize(); break; case 12: t.toggleAttribute && "
    "t.toggleAttribute('contenteditable'); break;"
    "case 13: t.toggleAttribute && t.toggleAttribute('readonly'); break; case 14: "
    "$('root').appendChild(t); break; case 15: t.firstChild && t.firstChild.remove(); break;"
    "case 16: $('e19').contentDocument.body.append(t.id == 'e19' ? 'x' : t); break; case 17: { "
    "const f = $('e19'); f.replaceWith(f); break }"
    "} } catch (x) {} depth--; }"
    "let rate = 12;"
    "for (const t of 'pointerdown pointerup pointermove pointerover pointerout mousedown mouseup "
    "mousemove mouseover mouseout click dblclick auxclick contextmenu wheel keydown keypress keyup "
    "beforeinput input change select focus blur focusin focusout compositionstart "
    "compositionupdate compositionend copy cut paste dragstart dragenter dragover dragleave drop "
    "dragend scroll selectstart selectionchange submit'.split(' ')) { addEventListener(t, chaos, "
    "true); s.addEventListener(t, chaos, true); }"
    "</script>";
static u32 seed = 1;

/**
 * Return a pseudo-random number below n.
 * @param n (u32)
 * @return (u32)
 */
static u32 rnd(u32 n) {
    seed = seed * 1664525u + 1013904223u;
    return (seed >> 9) % n;
}

static const char* const cmds[]  = {"moveLeft",
                                    "moveRight",
                                    "moveUp",
                                    "moveDown",
                                    "moveWordLeft",
                                    "moveWordRight",
                                    "moveToEndOfLine",
                                    "moveToBeginningOfLine",
                                    "moveToEndOfDocument",
                                    "moveToBeginningOfDocument",
                                    "moveLeftAndModifySelection",
                                    "moveRightAndModifySelection",
                                    "moveDownAndModifySelection",
                                    "moveWordRightAndModifySelection",
                                    "moveToEndOfDocumentAndModifySelection",
                                    "deleteBackward",
                                    "deleteForward",
                                    "deleteWordBackward",
                                    "deleteWordForward",
                                    "deleteToBeginningOfLine",
                                    "deleteToEndOfLine",
                                    "insertNewline",
                                    "insertLineBreak",
                                    "insertTab",
                                    "insertBacktab",
                                    "cancelOperation",
                                    "selectAll",
                                    "copy",
                                    "cut",
                                    "paste",
                                    "pasteAsPlainText",
                                    "undo",
                                    "undo",
                                    "redo",
                                    "transpose",
                                    "scrollPageDown",
                                    "scrollPageUp",
                                    "pageDown",
                                    "scrollToEndOfDocument",
                                    "bold",
                                    "italic",
                                    "underline"};
static const char* const execs[] = {
    "bold",       "italic",    "underline",     "strikeThrough",        "insertText",
    "insertHTML", "delete",    "forwardDelete", "insertParagraph",      "insertLineBreak",
    "createLink", "unlink",    "formatBlock",   "insertHorizontalRule", "undo",
    "redo",       "selectAll", "nonsense"};
static const char* const texts[] = {"a",
                                    "word ",
                                    "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9",
                                    "\xD7\x90\xD7\x91",
                                    "e\xCC\x81",
                                    " ",
                                    "7",
                                    "line\nline2\r\nline3",
                                    "\xE4\xBD\xA0\xE5\xA5\xBD",
                                    "",
                                    "<b>x</b>"};
static const char* const frags[] = {
    "<p>a</p><p>b", "<li>x</li>",         "<table><tr><td>1<td>2</table>",
    "text",         "<b><i>deep</b></i>", "<div><div><div>n</div></div></div>tail",
    "<br><br>",     "<ul><li><p>q</ul>",  "",
    "<img><hr>"};

/**
 * Return a plain object as DataTransfer (control_hooks.transfer_new).
 * @param p (Page*)
 * @param it (const DataItem*)
 * @param n (int)
 * @param writable (bool)
 * @return (JSValue)
 */
static JSValue x_new(Page* p, const DataItem* it, int n, bool writable) {
    UNUSED(it);
    UNUSED(n);
    UNUSED(writable);
    return js_object(web_context(page_web(p)));
}

/**
 * Do a random rarer thing: find, focus, leave, drag, press Enter or Space, or paint.
 * @return (void)
 */
static void random_call(void) {
    switch (rnd(8)) {
    case 0:
        page_find(P, S("t"), rnd(2), false, NULL);
        break;
    case 1:
        page_find_clear(P);
        break;
    case 2:
        page_focus(P, rnd(3));
        break;
    case 3:
        page_mouse_leave(P);
        break;
    case 4: {
        MouseInfo m = M;
        page_drag(P, &m, (int)rnd(3), NULL, 0, S("dropped"));
        break;
    }
    case 5:
        enter();
        break;
    case 6:
        space();
        break;
    default: {
        Rect r;
        page_caret_rect(P, &r);
        Surface* sf = surface_new(200, 150);
        page_update_rendering(P);
        page_paint(P, sf);
        surface_free(sf);
    }
    }
}

/**
 * Send one random pointer, key, command, text, wheel or time step to the page.
 * @param s (u32) seed of the round
 * @return (void)
 */
static void random_input(u32 s) {
    switch (rnd(18)) {
    case 0:
    case 1:
    case 2:
        at((f32)rnd(820) - 10, (f32)rnd(s % 3 ? 420 : 620));
        break;
    case 3:
    case 4: {
        int n = 1 + (int)rnd(3);
        press(0, n);
        if (rnd(3))
            lift(0, n);
        break;
    }
    case 5:
        lift((int)rnd(3), 1);
        break;
    case 6:
        press(1 + (int)rnd(2), 1);
        break;
    case 7:
        K.shift = !rnd(4);
        K.meta  = !rnd(8);
        M.shift = !rnd(5);
        M.meta  = !rnd(6);
        break;
    case 8:
    case 9:
    case 10:
        cmd(cmds[rnd(ARRAY_LEN(cmds))]);
        break;
    case 11:
        type("ab");
        break;
    case 12:
        page_insert_text(P, str_c(texts[rnd(ARRAY_LEN(texts))]), rnd(2));
        break;
    case 13:
        page_exec_command(P, str_c(execs[rnd(ARRAY_LEN(execs))]),
                          str_c(frags[rnd(ARRAY_LEN(frags))]));
        break;
    case 14:
        wheel((f32)rnd(40) - 20, (f32)rnd(200) - 100);
        break;
    case 15:
        tab(rnd(2));
        break;
    case 16:
        random_call();
        break;
    default:
        if (rnd(2)) {
            js_gc(browser_runtime(B));
            js("setTimeout(() => 0)");
        }
        page_step(P, rnd(3) ? 1 : 20);
        break;
    }
}

/**
 * Send random input to a page whose listeners change it; SEED and SECONDS choose the run.
 * @return (int)
 */
int main(void) {
    const char *e = getenv("SEED"), *t = getenv("SECONDS");
    f64 end    = now_ms() + (t && atof(t) > 0 ? atof(t) : 6) * 1000;
    u32 first  = e ? (u32)atoi(e) : 1;
    int rounds = 0, steps = 0;
    setup();
    for (u32 s = first; now_ms() < end; s++, rounds++) {
        seed = s;
        if (getenv("VERBOSE"))
            fprintf(stderr, "seed %u\n", s);
        if (s % 2 && !control_hooks.transfer_new)
            control_hooks.transfer_new = x_new;
        load(page);
        char b[64];
        snprintf(b, sizeof b, "seed = %u; rate = %u; 0", s, 4 + s % 20 * 3);
        js(b);
        if (s % 5 == 0)
            page_set_zoom(P, 1.5f);
        for (int i = 0; i < 250 && now_ms() < end + 2000; i++, steps++)
            random_input(s);
        page_run(P, 50);
    }
    CHECK(rounds > 0 && steps > 100);
    teardown();
    printf("%d rounds, %d steps\n", rounds, steps);
    TEST_DONE();
}
