#include "engine.h"

static void h_spell(void* ud, u32 ticket, Str text);
#define HOST_SPELL h_spell
#include "input_page.h"
#include <unistd.h>

static Buf asked;
static int questions;
static bool late;
static u32 open_ticket;
static SpellSpan found[200];
static size_t nfound;

/**
 * PageHost.spell: remember the question and answer it unless it is to be late.
 * @param ud (void*)
 * @param ticket (u32)
 * @param text (Str)
 * @return (void)
 */
static void h_spell(void* ud, u32 ticket, Str text) {
    UNUSED(ud);
    questions++;
    asked.n = 0;
    buf_puts(&asked, text);
    nfound = 0;
    for (u32 i = 0; i < text.n && nfound < ARRAY_LEN(found); i++) {
        const u32 a = i;
        while (i < text.n && !ch_ws(text.p[i]))
            i++;
        if (memmem(text.p + a, i - a, "xx", 2))
            found[nfound++] = (SpellSpan){a, i};
    }
    open_ticket = ticket;
    if (!late)
        page_spelled(P, ticket, found, nfound);
}

/**
 * Let the page run until its pause in typing is over.
 * @return (void)
 */
static void pause_typing(void) {
    for (const f64 end = now_ms() + 450; now_ms() < end; usleep(5000))
        page_step(P, 20);
}

/**
 * Count the red pixels of the painted page.
 * @return (int)
 */
static int red(void) {
    Surface* s = surface_new(800, 600);
    int n      = 0;
    page_update_rendering(P);
    page_paint(P, s);
    for (int y = 0; y < 600; y++)
        for (int x = 0; x < 800; x++) {
            const u8* c = (const u8*)(s->px + (size_t)y * (size_t)s->stride + x);
            const int a = c[0], b = c[2];
            n += abs(a - b) > 60 && c[1] < 200;
        }
    surface_free(s);
    return n;
}

/**
 * Right-click a point of the view and return the misspelled word the menu is about.
 * @param x (f32)
 * @param y (f32)
 * @return (bool) there is one
 */
static bool menu_at(f32 x, f32 y) {
    at(x, y);
    H.menu = (ContextInfo){0};
    press(2, 1);
    lift(2, 1);
    return H.menu.misspelled.n > 0;
}

/**
 * Check marks, the word in work, corrections and undo in a text area.
 * @return (void)
 */
static void t_area(void) {
    load("<textarea id=t style='width:400px;height:100px;outline:0;margin:0'>good baxxd\n\nold "
         "line</textarea>");
    questions = 0;
    pause_typing();
    CHECK(!questions && !red());
    click("t");
    pause_typing();
    CHECK(questions == 1);
    CHECK_STR(buf_str(&asked), S("good baxxd\nold line\n"));
    CHECK(red() > 10);
    cmd("moveToEndOfDocument");
    type(" woxxrd");
    pause_typing();
    CHECK(questions == 2);
    CHECK_STR(buf_str(&asked), S("old line woxxrd\n"));
    const int one = red();
    type(" ");
    pause_typing();
    CHECK(red() > one);
    JS("t.value.length", "28");
    cmd("moveToBeginningOfDocument");
    type("a ");
    CHECK(red() > one);
    pause_typing();

    Rect r = rect("t");
    CHECK(!menu_at(r.x + 30, r.y + 10));
    CHECK(menu_at(r.x + 75, r.y + 10));
    js("on(t, 'beforeinput input', e => log(e.type, e.inputType))");
    page_spell_fix(P, S("bad"));
    VAL("t", "a good bad\n\nold line woxxrd ");
    LOGGED("beforeinput insertReplacementText input insertReplacementText");
    cmd("undo");
    VAL("t", "a good baxxd\n\nold line woxxrd ");
}

/**
 * Check who is not checked: attributes, kinds of fields, codes, text nobody can change.
 * @return (void)
 */
static void t_which(void) {
    static const struct {
        const char* html;
        bool checked;
    } cases[] = {{"<textarea id=t>baxxd</textarea>", true},
                 {"<textarea id=t spellcheck=false>baxxd</textarea>", false},
                 {"<div spellcheck=false><textarea id=t>baxxd</textarea></div>", false},
                 {"<div spellcheck=false><textarea id=t spellcheck>baxxd</textarea></div>", true},
                 {"<textarea id=t readonly>baxxd</textarea>", false},
                 {"<input id=t value=baxxd>", false},
                 {"<input id=t value=baxxd spellcheck=true>", true},
                 {"<input id=t type=password value=baxxd spellcheck=true>", false},
                 {"<input id=t type=email value=baxxd spellcheck=true>", false},
                 {"<div id=t contenteditable>baxxd</div>", true},
                 {"<div id=t contenteditable spellcheck=false>baxxd</div>", false}};

    for (size_t i = 0; i < ARRAY_LEN(cases); i++) {
        questions = 0;
        load(cases[i].html);
        click("t");
        pause_typing();
        if ((questions == 1) != cases[i].checked)
            fprintf(stderr, "in %s\n", cases[i].html);
        CHECK((questions == 1) == cases[i].checked);
    }
    load("<textarea id=t style='width:500px;outline:0'>a@baxxd.de baxxd/x #baxxd v1xx "
         "http://xx</textarea>");
    const int before = red();
    click("t");
    pause_typing();
    CHECK(questions == 1 && red() == before);
}

/**
 * Check marks and corrections in editable markup, and parts that opt out.
 * @return (void)
 */
static void t_rich(void) {
    load("<div id=t contenteditable style='outline:0'>go <b>baxxd</b> on<p id=p>two waxxs</p><p "
         "spellcheck=false>noxx</p></div>");
    const int plain = red();
    questions       = 0;
    click("p");
    pause_typing();
    CHECK(questions == 1);
    const int both = red();
    CHECK(both > plain);
    Rect r = rect("p");
    CHECK(menu_at(r.x + 50, r.y + 10));
    page_spell_fix(P, S("was"));
    JS("p.textContent", "two was");
    pause_typing();
    CHECK(red() < both && red() > plain);
    js("t.querySelector('b').remove(); 1");
    CHECK(red() <= plain);
}

/**
 * Check answers that come late, twice or never, and words that are learned.
 * @return (void)
 */
static void t_late(void) {
    late      = true;
    questions = 0;
    load("<textarea id=t style='outline:0'>baxxd</textarea>");
    const int before = red();
    click("t");
    pause_typing();
    CHECK(questions == 1);
    const u32 first = open_ticket;
    cmd("moveToEndOfDocument");
    type(" and so on");
    pause_typing();
    CHECK(questions == 1);
    CHECK(!page_spelled(P, first + 100, found, nfound));
    CHECK(page_spelled(P, first, (SpellSpan[]){{0, 5}, {4, 4000000000u}, {3, 1}}, 3));
    CHECK(!page_spelled(P, first, found, nfound));
    pause_typing();
    CHECK(questions == 2);
    CHECK_STR(buf_str(&asked), S("baxxd and so on\n"));
    late = false;
    page_spelled(P, open_ticket, found, nfound);
    pause_typing();
    CHECK(red() > before);
    page_spell_again(P);
    pause_typing();
    CHECK(questions == 3);
    late = true;
    page_spell_again(P);
    pause_typing();
    load("<p>gone");
    CHECK(!page_spelled(P, open_ticket, found, nfound));
    late = false;
}

/**
 * Check that a long text costs nothing while typing: only its new line is asked about.
 * @return (void)
 */
static void t_long(void) {
    load("<textarea id=t></textarea>");
    js("t.value = Array.from({length: 3000}, (_, i) => 'line ' + i + ' with some words').join('\\n'"
       "); 1");
    questions = 0;
    click("t");
    for (int i = 0; i < 12; i++)
        pause_typing();
    const int all = questions;
    CHECK(all > 1 && all < 12);
    cmd("moveToEndOfDocument");
    type("more");
    pause_typing();
    CHECK(questions == all + 1);
    CHECK_STR(buf_str(&asked), S("line 2999 with some wordsmore\n"));
}

/**
 * Check that the marks in view are drawn wherever a long text is scrolled to.
 * @return (void)
 */
static void t_scrolled(void) {
    load("<textarea id=t style='width:300px;height:60px;outline:0;margin:0'></textarea>");
    js("t.value = 'baxxd ok\\n'.repeat(150); t.setSelectionRange(0, 0); 1");
    click("t");
    pause_typing();
    const int first = red();
    CHECK(first > 30);
    for (int y = 100; y <= 1700; y += 400) {
        char set[40];
        snprintf(set, sizeof set, "t.scrollTop = %d; 1", y);
        js(set);
        const int here = red();
        CHECK(here > first / 2 && here < first * 2);
    }
}

/**
 * Check that marks outlive whatever a page does to the text below them.
 * @return (void)
 */
static void t_changes(void) {
    static const char* const does[] = {"p.firstChild.splitText(4)",
                                       "p.normalize()",
                                       "p.firstChild.data = 'xx'",
                                       "p.firstChild.deleteData(0, 5)",
                                       "p.append(p.firstChild)",
                                       "t.append(p)",
                                       "p.innerHTML = '<b>waxxs</b> and moxxre'",
                                       "p.style.display = 'none'",
                                       "p.textContent = ''",
                                       "t.contentEditable = 'false'",
                                       "p.remove()",
                                       "t.remove()"};
    load("<div id=t contenteditable>go baxxd on<p id=p>two waxxs here</p></div>");
    click("p");
    pause_typing();
    for (size_t i = 0; i < ARRAY_LEN(does); i++) {
        js(does[i]);
        red();
        const Rect r = doc_by_id(page_document(P), ATOM("p")) ? rect("p") : (Rect){0};
        menu_at(r.x + 50, r.y + 10);
        page_spell_fix(P, S("was"));
        pause_typing();
        red();
    }
    load("<textarea id=t>baxxd woxxrd</textarea><script>t.oninput = () => "
         "t.remove()</script>");
    click("t");
    pause_typing();
    const Rect r = rect("t");
    CHECK(menu_at(r.x + 12, r.y + 10));
    page_spell_fix(P, S("bad"));
    CHECK(!doc_by_id(page_document(P), ATOM("t")));
    pause_typing();
    red();
}

/**
 * Check that a document which is left while it waits for an answer, and shown again by Back, takes
 * no answer meanwhile and is checked again.
 * @return (void)
 */
static void t_rests(void) {
    load("<textarea id=t style='width:300px;height:80px;outline:0'></textarea>"
         "<script>var kept = 1</script>");
    click("t");
    type("two waxxs here ");
    late = true;
    pause_typing();
    const u32 ticket = open_ticket;
    const int plain  = red();
    page_load_html(P, S("<p>next"), S("http://example.test/next"));
    page_run(P, 2000);
    CHECK(!page_spelled(P, ticket, found, nfound));
    late = false;
    CHECK(page_go(P, -1) && page_run(P, 2000));
    JS("String(kept)", "1");
    VAL("t", "two waxxs here ");
    click("t");
    type("and ");
    pause_typing();
    CHECK(red() > plain);
}

/**
 * Run all of it.
 * @return (int)
 */
int main(void) {
    setup();
    t_area();
    t_which();
    t_rich();
    t_late();
    t_long();
    t_scrolled();
    t_changes();
    t_rests();
    teardown();
    buf_free(&asked);
    TEST_DONE();
}
