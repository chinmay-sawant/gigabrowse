#include "../../src/engine/picker.h"
#include "input_page.h"

static Buf said;

/**
 * PageHost.say: keep the text.
 * @param ud (void*)
 * @param text (Str)
 * @return (void)
 */
static void h_say(void* ud, Str text) {
    UNUSED(ud);
    said.n = 0;
    buf_puts(&said, text);
}

/**
 * Load a form that must not be sent as it is, with a button to send it.
 * @param fields (const char*)
 * @return (void)
 */
static void form(const char* fields) {
    char html[1500];
    snprintf(html, sizeof html,
             "<form id=form>%s<button id=go>Go</button></form><input id=after><script>on(form, "
             "'submit', e => { e.preventDefault(); log('sent'); })</script>",
             fields);
    load(html);
    P->h.say = h_say;
    said.n   = 0;
}

/**
 * Tell whether the note is at the element with an id.
 * @param id (const char*)
 * @return (bool)
 */
static bool noted(const char* id) { return popup_owner(P) == el(id); }

/**
 * The note says what is wrong, at the first field that is, and goes when it is put right.
 * @return (void)
 */
static void t_says(void) {
    form("<input id=a required><input id=b type=checkbox required>");
    click("go");
    CHECK(noted("a"));
    CHECK_STR(buf_str(&said), S("Please fill out this field."));
    CHECK(!popup_modal(P));
    type("x");
    CHECK(!popup_owner(P));
    click("go");
    CHECK(noted("b"));
    CHECK_STR(buf_str(&said), S("Please check this box if you want to proceed."));
    click("b");
    CHECK(!popup_owner(P));
    LOGGED("");
    click("go");
    CHECK(!popup_owner(P));
    LOGGED("sent");
}

/**
 * Keys, clicks and the wheel go on to the page; Escape only takes the note away.
 * @return (void)
 */
static void t_takes_nothing(void) {
    form("<input id=a type=email value=anna required><p style='height:3000px'>");
    click("a");
    enter();
    CHECK(noted("a"));
    CHECK_STR(buf_str(&said), S("Please enter an email address."));
    cmd("deleteBackward");
    CHECK(!popup_owner(P));
    js("log(a.value)");
    LOGGED("ann");
    enter();
    CHECK(noted("a"));
    cmd("cancelOperation");
    CHECK(!popup_owner(P));
    enter();
    CHECK(noted("a"));
    over("a");
    wheel(0, 40);
    settle();
    CHECK(!popup_owner(P));
    js("log(scrollY > 0)");
    LOGGED("true");
}

/**
 * The text of a page is trimmed, broken into lines and cut; a page can also keep the note away.
 * @return (void)
 */
static void t_custom(void) {
    form("<input id=a>");
    js("a.setCustomValidity('  Not\\nyet. ' + '\\u5bff'.repeat(4000)); a.reportValidity()");
    settle();
    CHECK(noted("a"));
    CHECK(str_starts(buf_str(&said), S("Not\nyet. ")));
    js("a.setCustomValidity('.' + '\\u200b'.repeat(200000) + '.'); a.reportValidity()");
    settle();
    CHECK(noted("a") && said.n < 1100);
    js("a.remove()");
    settle();
    CHECK(!popup_owner(P));
    form("<input id=a pattern='[0-9]+' value=q title='Digits only'>");
    click("go");
    CHECK_STR(buf_str(&said), S("Please match the requested format.\nDigits only"));
    form("<input id=a required>");
    js("a.oninvalid = e => e.preventDefault()");
    click("go");
    CHECK(!popup_owner(P));
    form("<input id=a required>");
    js("a.onfocus = () => { let x = a; x.remove(); }");
    click("go");
    settle();
    CHECK(!popup_owner(P));
    form("<iframe id=f srcdoc='<form><input id=b required></form>'></iframe>");
    settle();
    js("w = f.contentWindow; w.document.getElementById('b').onfocus = () => f.remove()");
    js("w.document.forms[0].reportValidity()");
    settle();
    js("log(document.querySelector('iframe') === null)");
    LOGGED("true");
    CHECK(!popup_owner(P));
    form("<input id=a required style='display:none'>");
    click("go");
    CHECK(!popup_owner(P));
}

/**
 * Run all of it.
 * @return (int)
 */
int main(void) {
    setup();
    t_says();
    t_takes_nothing();
    t_custom();
    buf_free(&said);
    teardown();
    TEST_DONE();
}
