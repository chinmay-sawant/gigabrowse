#include "../../src/shell/shell.h"
#include "../../src/shell/webax_far.h"
#include "../test.h"
#include <math.h>
#include <string.h>

/**
 * Write a tree down: role:label=value for each item, what is in it in brackets.
 * @param l (const WebAx*)
 * @param from (int)
 * @param to (int)
 * @param out (Buf*)
 * @return (void)
 */
static void write_tree(const WebAx* l, int from, int to, Buf* out) {
    for (int i = from; i < to; i = l->p[i].end) {
        const WebAxItem* it = &l->p[i];
        buf_printf(out, "%s%s", i > from ? "|" : "", webax_role(it) + 2);
        if (it->role == WAX_HEADING)
            buf_printf(out, "%d", it->level);
        buf_puts(out, it->on ? S("*") : S(""));
        buf_puts(out, it->disabled ? S("-") : S(""));
        if (*it->label)
            buf_printf(out, ":%s", it->label);
        if (*it->value)
            buf_printf(out, "=%s", it->value);
        CHECK(!rect_empty(it->r));
        CHECK(it->end > i && it->end <= to && it->at + it->n <= l->text.n);
        if (it->end > i + 1) {
            buf_putc(out, '(');
            write_tree(l, i + 1, it->end, out);
            buf_putc(out, ')');
        }
    }
}

/**
 * Check that a list is the same after its way between two processes, and that what is cut short or
 * changed on the way is refused or harmless.
 * @param p (Page*)
 * @param l (const WebAx*)
 * @return (void)
 */
static void cross(Page* p, const WebAx* l) {
    static u32 turn;
    Buf q = {0}, b = {0};
    WebAxAsk items = {.what = WEBAX_ASK_ITEMS};
    WebAx there    = {0};
    webax_pack_ask(&(Pack){.out = &q}, &items);
    webax_answer(p, buf_str(&q), &b);
    Pack r = {.in = buf_str(&b), .mem = &there.strings};
    webax_pack_items(&r, &there);
    CHECK(!r.bad && !r.in.n);
    if (l->full || there.full) {
        webax_free(&there);
        buf_free(&q);
        buf_free(&b);
        return;
    }
    CHECK(there.n == l->n && there.text.n == l->text.n);
    for (size_t i = 0; i < l->n && i < there.n; i++) {
        const WebAxItem *a = &l->p[i], *z = &there.p[i];
        CHECK(a->node == z->node && a->end == z->end && a->is == z->is && a->at == z->at);
        CHECK_STR(str_c(z->label), str_c(a->label));
        CHECK_STR(str_c(z->value), str_c(a->value));
        CHECK(!webax_field(&there, (int)i));
    }
    webax_free(&there);
    for (int i = 0; i < 40 && b.n < 20000; i++) {
        Buf bad = {0};
        turn    = turn * 1103515245 + 12345;
        buf_puts(&bad, str_sub(buf_str(&b), 0, i % 2 ? turn % (b.n + 1) : b.n));
        for (int k = 0; bad.n && k < i % 5; k++) {
            turn = turn * 1103515245 + 12345;
            bad.p[turn % bad.n] ^= (char)(turn >> 16);
        }
        WebAx x = {0};
        Pack c  = {.in = buf_str(&bad), .mem = &x.strings};
        webax_pack_items(&c, &x);
        for (int k = 0; !c.bad && (size_t)k < x.n; k++)
            CHECK(x.p[k].end > k && (size_t)x.p[k].end <= x.n && x.p[k].at + x.p[k].n <= x.text.n);
        webax_free(&x);
        buf_free(&bad);
    }
    buf_free(&q);
    buf_free(&b);
}

/**
 * Load a page and read it.
 * @param p (Page*)
 * @param html (const char*)
 * @param l (WebAx*)
 * @return (void)
 */
static void read_page(Page* p, const char* html, WebAx* l) {
    page_load_html(p, str_c(html), S("https://t.example/"));
    page_run(p, 3000);
    webax_collect(p, l);
    for (size_t i = 0; i < l->n; i++)
        CHECK(webax_find(p, l->p[i].node));
    cross(p, l);
}

/**
 * Check the tree of a page.
 * @param p (Page*)
 * @param html (const char*)
 * @param want (const char*)
 * @return (void)
 */
static void tree(Page* p, const char* html, const char* want) {
    WebAx l = {0};
    Buf b   = {0};
    read_page(p, html, &l);
    write_tree(&l, 0, (int)l.n, &b);
    CHECK_STR(buf_str(&b), str_c(want));
    buf_free(&b);
    webax_free(&l);
}

/**
 * Find an item by its label.
 * @param l (const WebAx*)
 * @param label (const char*)
 * @return (const WebAxItem*) one without anything when there is none
 */
static const WebAxItem* labelled(const WebAx* l, const char* label) {
    static const WebAxItem none = {.label = "", .value = ""};
    for (size_t i = 0; i < l->n; i++)
        if (!strcmp(l->p[i].label, label))
            return &l->p[i];
    CHECK(!"there");
    return &none;
}

/**
 * Text, headings, links, pictures and controls.
 * @param p (Page*)
 * @return (void)
 */
static void test_plain(Page* p) {
    tree(p,
         "<h2>A  <b>title</b></h2><p>Some <i>slanted</i> words, <a href=x>a link</a> and "
         "more<br>next</p><div hidden>no</div><div aria-hidden=true>no</div><p "
         "style='visibility:hidden'>no<b style='visibility:visible'>but",
         "Heading2:A title(StaticText=A title)|StaticText=Some slanted words,|Link:a "
         "link(StaticText=a link)|StaticText=and more|StaticText=next|StaticText=but");
    tree(p,
         "<img alt='A cat' width=9 height=9><img alt='' width=9 height=9><a href=/><img alt=Home "
         "width=9 height=9></a><a href=/up style='display:block;height:9px'></a><div role=button "
         "aria-label=Go>x</div><div role=heading aria-level=4>H</div>",
         "Image:A cat|Link:Home(Image:Home)|Link:/up|Button:Go|Heading4:H(StaticText=H)");
    tree(
        p,
        "<label for=a>Name</label><input id=a value=Ann><label><input type=checkbox "
        "checked>Yes</label><input type=password value=abc aria-label=Secret><select "
        "aria-label=Pick><option>1<option selected>2</select><input type=submit disabled><textarea "
        "title=T>x</textarea><input type=range aria-label=R value=5>",
        "StaticText=Name|TextField:Name=Ann|CheckBox*:Yes|TextField:Secret="
        "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2|PopUpButton:Pick=2|Button-:Submit|TextArea:T=x|"
        "Slider:R=5");
    tree(p, "<h1><a href=/a>One</a> two</h1><pre>a  b\nc</pre>",
         "Heading1:One two(Link:One(StaticText=One)|StaticText=two)|StaticText=a  b\nc");
}

/**
 * Parts of a page: landmarks, lists, tables, groups and frames.
 * @param p (Page*)
 * @return (void)
 */
static void test_parts(Page* p) {
    tree(p,
         "<header>H</header><nav aria-label=N>n</nav><main><article>a</article><section>s</section>"
         "<section aria-label=S>t</section></main><footer>F</footer>",
         "Group(StaticText=H)|Group:N(StaticText=n)|Group(Group(StaticText=a)|StaticText=s|Group:S("
         "StaticText=t))|Group(StaticText=F)");
    tree(p, "<ul><li>a<li>b</ul><ol start=3><li>c</ol><ul role=none><li>d</ul><ul></ul>",
         "List(Group(StaticText=a)|Group(StaticText=b))|List(Group(StaticText=3. c))|StaticText=d");
    tree(p, "<table><tr><td>a<td>b</table><table><tr><th>H<tr><td>c</table>",
         "StaticText=a|StaticText=b|Table(Row(Cell:H(StaticText=H))|Row(Cell(StaticText=c)))");
    tree(p, "<iframe title=T srcdoc='<h1>In</h1>' width=200 height=90></iframe><p>out",
         "Group:T(Heading1:In(StaticText=In))|StaticText=out");
    tree(p, "<dialog id=d><p>in</dialog><p>out<script>d.showModal()</script>",
         "Group(StaticText=in)");
    WebAx l = {0};
    read_page(p,
              "<table><caption>C<tr><th rowspan=2>A<th colspan=2>B<tr><td>1<td>2<tr><td>3<td>4<td>"
              "<b aria-label=x role=img>5</b></table><ul><li>a<li>b<li>c</ul>",
              &l);
    const WebAxItem *t = labelled(&l, "C"), *b = labelled(&l, "B"), *x = labelled(&l, "x");
    CHECK(t->row == 3 && t->col == 3);
    CHECK(b->row == 0 && b->col == 1 && b->cols == 2 && b->rows == 1);
    const WebAxItem* five = &l.p[x->up];
    CHECK(five->row == 2 && five->col == 2);
    CHECK(l.p[five->up].aria == ARIA_row && l.p[five->up].row == 2);
    int last = -1, i = -1;
    while ((i = webax_search(&l, i, true, NULL, 0, S(""), -1)) >= 0)
        last = l.p[i].aria == ARIA_listitem ? i : last;
    CHECK(last > 0 && l.p[last].pos == 3 && l.p[last].count == 3);
    webax_free(&l);
}

/**
 * States, descriptions and errors of controls, and languages.
 * @param p (Page*)
 * @return (void)
 */
static void test_states(Page* p) {
    WebAx l = {0};
    read_page(
        p,
        "<html lang=en><input aria-label=E required aria-invalid=true aria-errormessage=m "
        "aria-describedby=d placeholder=P><p id=m>Wrong</p><p id=d>Hint</p>"
        "<button aria-label=B aria-expanded=false aria-haspopup=menu aria-pressed=mixed></button>"
        "<div role=slider aria-label=V aria-valuemin=1 aria-valuemax=9 aria-valuenow=4 "
        "aria-valuetext=four tabindex=0>x</div><a href=/z aria-label=L aria-current=page>l</a>"
        "<p>one <span lang=fr>deux</span> three</p><details><summary>More</summary>no</details>"
        "<div role=alert aria-label=A></div>",
        &l);
    const WebAxItem* e = labelled(&l, "E");
    CHECK((e->is & (WAS_REQUIRED | WAS_INVALID | WAS_FOCUSABLE)) ==
          (WAS_REQUIRED | WAS_INVALID | WAS_FOCUSABLE));
    CHECK(e->error && !strcmp(e->error, "Wrong") && !strcmp(e->help, "Hint") &&
          !strcmp(e->hint, "P"));
    const WebAxItem* b = labelled(&l, "B");
    CHECK((b->is & (WAS_COLLAPSED | WAS_MENU | WAS_TOGGLE | WAS_MIXED)) ==
          (WAS_COLLAPSED | WAS_MENU | WAS_TOGGLE | WAS_MIXED));
    const WebAxItem* v = labelled(&l, "V");
    CHECK(v->min == 1 && v->max == 9 && v->now == 4 && !strcmp(v->value, "four"));
    const WebAxItem* a = labelled(&l, "L");
    CHECK(!strcmp(a->url, "https://t.example/z") && !strcmp(a->current, "page"));
    CHECK(labelled(&l, "More")->is & WAS_COLLAPSED);
    CHECK(labelled(&l, "A")->is & WAS_ASSERTIVE);
    int french = 0;
    for (size_t i = 0; i < l.n; i++)
        if (!strcmp(l.p[i].value, "deux"))
            french += l.p[i].lang && !strcmp(l.p[i].lang, "fr");
    CHECK(french == 1);
    webax_free(&l);
}

/**
 * Parts that ARIA puts elsewhere or gives the focus to, lists of options, and labels.
 * @param p (Page*)
 * @return (void)
 */
static void test_widgets(Page* p) {
    tree(p,
         "<ul id=a aria-owns='c b'><li>1</ul><p id=b>own <b>b</b></p><p id=c "
         "aria-owns=a>c</p><p>end",
         "List(Group(StaticText=1)|StaticText=c|StaticText=own b)|StaticText=end");
    tree(p, "<ul role=listbox><li role=option>a<li role=option style='list-style:square'>b</ul>",
         "List(StaticText:a|StaticText:b)");
    tree(p, "<table><caption hidden>no</caption><caption>yes</caption><tr><th>a</table>",
         "Table:yes(Group(StaticText=yes)|Row(Cell:a(StaticText=a)))");
    tree(p,
         "<select size=3 aria-label=S multiple><option>x<optgroup label=g><option selected>y"
         "<option disabled>z</optgroup></select><select size=2></select>",
         "List:S(StaticText:x|StaticText:y|StaticText-:z)|List");
    tree(p,
         "<label for=k>one</label><input id=k type=checkbox><label><input type=radio>two "
         "<a href=/ >l</a></label><label><input type=radio style='display:none'>three</label>"
         "<label><input type=radio aria-label=x>four</label>",
         "CheckBox:one|RadioButton:two l|StaticText=two|Link:l(StaticText=l)|StaticText=three|"
         "RadioButton:x|StaticText=four");
    WebAx l = {0};
    Buf b   = {0};
    read_page(p,
              "<div id=h tabindex=0 role=listbox aria-label=H aria-activedescendant=o2><div "
              "role=option id=o1 aria-label=A>1</div><div role=option id=o2 "
              "aria-label=B>2</div></div><input id=f aria-label=F aria-activedescendant=o1>",
              &l);
    webax_free(&l);
    static const char* const when[] = {
        "h.focus()", "B", "h.setAttribute('aria-activedescendant','o1')", "A", "o1.remove()", "H",
        "f.focus()", "F"};
    for (size_t i = 0; i < ARRAY_LEN(when); i += 2) {
        page_eval(p, str_c(when[i]), &b);
        webax_collect(p, &l);
        const char* has = "";
        int n           = 0;
        for (size_t k = 0; k < l.n; k++)
            if (l.p[k].focused) {
                has = l.p[k].label;
                n++;
            }
        CHECK(n == 1);
        CHECK_STR(str_c(has), str_c(when[i + 1]));
        webax_free(&l);
    }
    buf_free(&b);
}

/**
 * Run a script and read the page again.
 * @param p (Page*)
 * @param js (const char*)
 * @param l (WebAx*)
 * @return (void)
 */
static void again(Page* p, const char* js, WebAx* l) {
    Buf b = {0};
    page_eval(p, str_c(js), &b);
    buf_free(&b);
    webax_free(l);
    webax_collect(p, l);
}

/**
 * Write down where the lines of a field start and end.
 * @param l (const WebAx*)
 * @param p (Page*)
 * @param i (int)
 * @param want (const char*)
 * @return (void)
 */
static void lines(const WebAx* l, Page* p, int i, const char* want) {
    Buf b = {0};
    u32 from, to;
    for (int k = 0; webax_field_line_range(l, p, i, k, &from, &to); k++) {
        buf_printf(&b, "%u-%u ", from, to);
        CHECK(webax_field_line(l, p, i, from) == k);
        CHECK(to == from || webax_field_line(l, p, i, to - 1) == k);
    }
    CHECK_STR(buf_str(&b), str_c(want));
    buf_free(&b);
}

/**
 * The caret and the lines of fields and of parts that can be edited.
 * @param p (Page*)
 * @return (void)
 */
static void test_fields(Page* p) {
    WebAx l = {0};
    u32 a, b;
    read_page(p,
              "<p>before<textarea id=t aria-label=T style='width:90px;height:200px;padding:0;"
              "border:0;font:16px monospace'>one two three\n\nfour\n</textarea>"
              "<div contenteditable id=e aria-label=E>x <a href=/>link</a><p>second</div>"
              "<input id=s type=password aria-label=S value='\xC3\xA9g'>"
              "<div contenteditable aria-label=N></div>",
              &l);
    int t = (int)(labelled(&l, "T") - l.p), e = (int)(labelled(&l, "E") - l.p),
        s = (int)(labelled(&l, "S") - l.p);
    lines(&l, p, t, "0-8 8-14 14-15 15-20 20-20 ");
    lines(&l, p, e, "0-7 7-13 ");
    CHECK_STR(str_c(l.p[e].value), S("x link\nsecond"));
    CHECK(l.p[e].end == e + 5 && l.p[s].n == 2);
    CHECK(labelled(&l, "N")->role == WAX_AREA && !labelled(&l, "N")->n);
    Rect one = webax_field_rect(&l, p, t, 0, 3), three = webax_field_rect(&l, p, t, 8, 13),
         all = webax_field_rect(&l, p, t, 0, 13);
    CHECK(one.w > 20 && one.w < 40 && fabsf(one.x - three.x) < 1 && three.y > one.y + 10);
    CHECK(all.y == one.y && all.h > one.h * 1.5f && all.w == l.p[t].r.w);
    CHECK(!webax_field_range(&l, p, t, &a, &b));
    again(p, "t.focus();t.setSelectionRange(4,7)", &l);
    CHECK(webax_field_range(&l, p, t, &a, &b) && a == 4 && b == 7);
    CHECK(webax_selection(&l, p, &a, &b) && a == l.p[t].at + 4 && b == a + 3);
    CHECK(webax_field_select(&l, p, t, 15, 99) && webax_field_range(&l, p, t, &a, &b) && a == 15 &&
          b == 20);
    CHECK(webax_select(&l, p, l.p[t].at + 1, l.p[t].at + 2) &&
          webax_field_range(&l, p, t, &a, &b) && a == 1 && b == 2);
    again(p, "e.focus();getSelection().collapse(e.querySelector('p').firstChild,3)", &l);
    CHECK(webax_field_range(&l, p, e, &a, &b) && a == 10 && b == 10);
    CHECK(webax_field_select(&l, p, e, 2, 6) && webax_field_range(&l, p, e, &a, &b) && a == 2 &&
          b == 6);
    webax_free(&l);
}

/**
 * List what a search finds, by label.
 * @param l (const WebAx*)
 * @param key (const char*)
 * @param forward (bool)
 * @param want (const char*)
 * @return (void)
 */
static void find(const WebAx* l, const char* key, bool forward, const char* want) {
    Buf b = {0};
    Str k = str_c(key);
    for (int i = -1; (i = webax_search(l, i, forward, &k, 1, S(""), -1)) >= 0;)
        buf_printf(&b, "%s ", l->p[i].label);
    CHECK_STR(buf_str(&b), str_c(want));
    buf_free(&b);
}

/**
 * The rotor.
 * @param p (Page*)
 * @return (void)
 */
static void test_search(Page* p) {
    WebAx l = {0};
    read_page(
        p,
        "<h1>a</h1><nav aria-label=n><a href=/>b</a></nav><h2>c</h2><button>d</button><h2>e</h2>"
        "<table aria-label=f><tr><th>g</table><input aria-label=h>",
        &l);
    find(&l, "AXHeadingSearchKey", true, "a c e ");
    find(&l, "AXHeadingSearchKey", false, "e c a ");
    find(&l, "AXHeadingLevel2SearchKey", true, "c e ");
    find(&l, "AXLandmarkSearchKey", true, "n ");
    find(&l, "AXLinkSearchKey", true, "b ");
    find(&l, "AXControlSearchKey", true, "d h ");
    find(&l, "AXTableSearchKey", true, "f ");
    find(&l, "AXTextFieldSearchKey", true, "h ");
    find(&l, "AXNoSuchSearchKey", true, "");
    Str any = S("AXAnyTypeSearchKey"), same = S("AXHeadingSameLevelSearchKey");
    int c = (int)(labelled(&l, "c") - l.p), e = (int)(labelled(&l, "e") - l.p);
    CHECK(webax_search(&l, c, true, &same, 1, S(""), -1) == e);
    CHECK(webax_search(&l, -1, true, &any, 1, S("D"), -1) == (int)(labelled(&l, "d") - l.p));
    webax_free(&l);
}

/**
 * Walk through the text of a page and write down the steps.
 * @param l (const WebAx*)
 * @param p (Page*)
 * @param unit (WebAxUnit)
 * @param forward (bool)
 * @param want (const char*)
 * @return (void)
 */
static void steps(const WebAx* l, Page* p, WebAxUnit unit, bool forward, const char* want) {
    Buf b  = {0};
    u32 at = forward ? 0 : (u32)l->text.n;
    for (int k = 0; k < 100; k++) {
        u32 next = webax_step(l, p, at, unit, forward);
        if (next == at)
            break;
        webax_string(l, MIN(at, next), MAX(at, next), &b);
        buf_putc(&b, '|');
        at = next;
    }
    for (size_t i = 0; i < b.n; i++)
        b.p[i] = b.p[i] == '\n' ? '/' : b.p[i];
    CHECK_STR(buf_str(&b), str_c(want));
    buf_free(&b);
}

/**
 * Moving through the text, places on the screen, the selection.
 * @param p (Page*)
 * @return (void)
 */
static void test_text(Page* p) {
    WebAx l = {0};
    read_page(p,
              "<body style='width:80px;font:16px monospace'><p id=q>one  two three\n four</p><p>"
              "\xF0\x9F\x8C\xB1 <b>x</b>y</p>",
              &l);
    steps(&l, p, WEBAX_WORD, true, "one| two| three| four|/\xF0\x9F\x8C\xB1| xy|");
    steps(&l, p, WEBAX_WORD, false, "xy|\xF0\x9F\x8C\xB1 |four/|three |two |one |");
    steps(&l, p, WEBAX_LINE, true, "one two |three |four|/\xF0\x9F\x8C\xB1 xy|");
    steps(&l, p, WEBAX_PARAGRAPH, true, "one two three four|/\xF0\x9F\x8C\xB1 xy|");
    steps(&l, p, WEBAX_SENTENCE, true, "one two three four|/\xF0\x9F\x8C\xB1 xy|");
    CHECK(webax_step(&l, p, 19, WEBAX_CHAR, true) == 21);
    CHECK(webax_step(&l, p, 21, WEBAX_CHAR, false) == 19);
    Rect one = webax_bounds(&l, p, 0, 3), three = webax_bounds(&l, p, 8, 13);
    CHECK(one.w > 20 && fabsf(one.x - three.x) < 1 && three.y > one.y + 10);
    u32 a, b;
    CHECK(webax_select(&l, p, 4, 13));
    Buf t = {0};
    page_eval(p, S("String(getSelection())"), &t);
    CHECK_STR(buf_str(&t), S("two three"));
    CHECK(webax_selection(&l, p, &a, &b) && a == 4 && b == 13);
    t.n = 0;
    page_eval(p, S("getSelection().selectAllChildren(q)"), &t);
    CHECK(webax_selection(&l, p, &a, &b) && a == 0 && b >= 18);
    CHECK(webax_offset_at(&l, p, three.x + 1, three.y + 5, &a) && a == 8);
    buf_free(&t);
    webax_free(&l);
    read_page(p, "<p>It costs 3.50 today. Dr. Who? <b>Yes!</b> \"No.\" said<p>Next.", &l);
    steps(&l, p, WEBAX_SENTENCE, true,
          "It costs 3.50 today. |Dr. |Who? |Yes! |\"No.\" said|/Next.|");
    steps(&l, p, WEBAX_SENTENCE, false,
          "Next.|\"No.\" said/|Yes! |Who? |Dr. |It costs 3.50 today. |");
    webax_free(&l);
    read_page(p, "<select size=2><option>one<option>two</select>", &l);
    steps(&l, p, WEBAX_SENTENCE, true, "one|/two|");
    webax_free(&l);
    read_page(p, "", &l);
    CHECK(webax_step(&l, p, 5, WEBAX_WORD, true) == 0 && !webax_select(&l, p, 0, 1));
    webax_free(&l);
}

/**
 * Change a page by script and check what is spoken.
 * @param p (Page*)
 * @param v (WebAxLive*)
 * @param js (const char*)
 * @param urgent (bool)
 * @param want (const char*)
 * @return (void)
 */
static void hear(Page* p, WebAxLive* v, const char* js, bool urgent, const char* want) {
    Buf b   = {0};
    WebAx l = {0};
    page_eval(p, str_c(js), &b);
    b.n = 0;
    webax_collect(p, &l);
    CHECK(webax_live_news(v, &l, page_document(p), &b) == urgent);
    CHECK_STR(buf_str(&b), str_c(want));
    webax_free(&l);
    buf_free(&b);
}

/**
 * Live regions.
 * @param p (Page*)
 * @return (void)
 */
static void test_live(Page* p) {
    WebAx l = {0};
    read_page(p,
              "<ul id=log role=log><li>old</ul><div id=s role=status></div><div id=a "
              "aria-live=assertive>x</div><p id=q>quiet",
              &l);
    webax_free(&l);
    WebAxLive* v = webax_live_new();
    hear(p, v, "1", false, "");
    hear(p, v, "q.textContent='other'", false, "");
    hear(p, v, "log.innerHTML+='<li>new'", false, "new");
    hear(p, v, "s.innerHTML='<b>3</b><p>found'", false, "3, found");
    hear(p, v, "s.firstChild.textContent=4", false, "4, found");
    hear(p, v, "a.textContent='now'", true, "now");
    hear(p, v, "a.setAttribute('aria-busy','true');a.textContent='half'", false, "");
    hear(p, v, "a.textContent='whole';a.removeAttribute('aria-busy')", true, "whole");
    hear(p, v, "q.innerHTML='<div role=alert>Careful</div>'", true, "Careful");
    hear(p, v, "a.textContent=''", false, "");
    page_load_html(p, S("<div role=alert>first"), S("https://t.example/2"));
    page_run(p, 3000);
    hear(p, v, "1", false, "");
    webax_live_free(v);
}

/**
 * Pages that are deep, refer in circles or are cut in odd places.
 * @param p (Page*)
 * @return (void)
 */
static void test_hostile(Page* p) {
    static const char* const bits[] = {"<ul>",
                                       "<li>",
                                       "<table>",
                                       "<tr>",
                                       "<td rowspan=70000 colspan=99999>",
                                       "<th scope=row>",
                                       "<div role=row>",
                                       "<div role=cell aria-colindex=-5 aria-rowindex=9999999999>",
                                       "<div role=grid aria-rowcount=1e99>",
                                       "<label for=i1>",
                                       "<input id=i1 aria-labelledby='i1 i2'>",
                                       "<div id=i2 aria-owns='i3 i2' aria-labelledby=i3>",
                                       "<div id=i3 aria-owns=i2>",
                                       "<a href='http://[' aria-describedby=i1>",
                                       "<h1 aria-level=-3>",
                                       "</div>",
                                       "</table>",
                                       "text \xF0\x9F\x8C\xB1",
                                       "<svg><title>t</title><g role=img>",
                                       "</svg>",
                                       "<select><option>",
                                       "<iframe srcdoc='<p>x'></iframe>",
                                       "<div role=slider aria-valuemin=nan aria-valuemax=1e999>",
                                       "<div aria-live=polite contenteditable>",
                                       "<details open><summary>",
                                       "<div role=treeitem>"};
    u32 seed                        = 7;
    for (int round = 0; round < 60; round++) {
        Buf b = {0};
        for (int k = 0; k < 60; k++) {
            seed = seed * 1103515245 + 12345;
            buf_puts(&b, str_c(bits[(seed >> 16) % ARRAY_LEN(bits)]));
        }
        buf_putc(&b, 0);
        WebAx l = {0};
        Buf t   = {0};
        read_page(p, b.p, &l);
        write_tree(&l, 0, (int)l.n, &t);
        u32 at = 0;
        for (int k = 0; k < 300 && at < l.text.n; k++) {
            u32 next = webax_step(&l, p, at, k % 3 ? WEBAX_WORD : WEBAX_LINE, true);
            CHECK(next > at);
            at = next;
        }
        buf_free(&t);
        buf_free(&b);
        webax_free(&l);
    }
}

/**
 * A text longer than one item is read to its end, and each part is where it stands.
 * @param p (Page*)
 * @return (void)
 */
static void test_long(Page* p) {
    enum { LINES = 3000 };

    Buf b = {0}, said = {0};
    buf_puts(&b, S("<pre>"));
    for (int i = 0; i < LINES; i++)
        buf_printf(&b, "line %d of \xF0\x9F\x8C\xB1\n", i);
    buf_puts(&b, S("</pre><p>"));
    for (int i = 0; i < LINES; i++)
        buf_printf(&b, "word%d \n ", i);
    buf_putc(&b, 0);
    WebAx l = {0};
    read_page(p, b.p, &l);
    webax_string(&l, 0, (u32)l.text.n, &said);
    CHECK(l.n > 4 && !l.full);
    for (size_t i = 1; i < l.n; i++)
        CHECK(l.p[i].r.y >= l.p[i - 1].r.y && l.p[i].r.h < l.p[0].r.h * 3);
    Str all = buf_str(&said);
    CHECK(str_find(all, S("line 2998 of \xF0\x9F\x8C\xB1\nline 2999 of")) >= 0);
    CHECK(str_find(all, S("word0 word1 word2 ")) >= 0);
    for (int i = 0; i < LINES; i += 7) {
        char want[40];
        Str w = str_n(want, (size_t)snprintf(want, sizeof want, "word%d word%d", i, i + 1));
        CHECK(str_find(all, w) >= 0);
    }
    DomPoint at;
    u32 back;
    for (u32 k = 0; k < l.text.n; k += 997)
        CHECK(webax_point(&l, k, false, &at) && webax_offset(&l, at, &back) && back >= k &&
              back <= k + 1);
    webax_free(&l);
    buf_free(&said);
    buf_free(&b);
}

/**
 * Pages that are made to take long, and what must not be said.
 * @param p (Page*)
 * @return (void)
 */
static void test_worst(Page* p) {
    WebAx l = {0};
    read_page(p,
              "<div id=r></div><script>let h='';for(let i=0;i<300;i++)h+=`<div id=d${i} "
              "aria-owns='${Array.from({length:60},(_,k)=>'d'+Math.max(0,i-k)).join(' ')}'>`;"
              "r.innerHTML=h+'<b>x'</script>",
              &l);
    webax_free(&l);
    f64 from = now_ms();
    read_page(p,
              "<div id=r></div><script>let h='';for(let i=0;i<4000;i++)h+=`<input type=checkbox "
              "id=c${i} aria-describedby=r>`;r.innerHTML='<label>'+h+'</label>'</script>",
              &l);
    CHECK(now_ms() - from < 30000);
    webax_free(&l);
    read_page(p,
              "<button>a<input type=password role=combobox value=secret></button><button>b<input "
              "type=password role=slider value=secret></button><input type=password value=secret "
              "aria-label=c>",
              &l);
    for (size_t i = 0; i < l.n; i++)
        CHECK(!strstr(l.p[i].label, "secret") && !strstr(l.p[i].value, "secret"));
    webax_free(&l);
    Buf b = {0};
    buf_puts(&b, S("<p>a"));
    for (int i = 0; i < 20000; i++)
        buf_puts(&b, S("&nbsp;"));
    buf_puts(&b, S("b"));
    buf_putc(&b, 0);
    read_page(p, b.p, &l);
    for (u32 at = 1, next; at < l.text.n; at = next) {
        next = webax_step(&l, p, at, WEBAX_WORD, true);
        CHECK(next > at);
        next = MAX(next, at + 1);
    }
    webax_free(&l);
    buf_free(&b);
}

/**
 * The same page once more is another document, wherever it lies.
 * @param p (Page*)
 * @return (void)
 */
static void test_reload(Page* p) {
    WebAx l = {0};
    u64 was = 0;
    for (int i = 0; i < 8; i++) {
        read_page(p, "<input value=a>", &l);
        CHECK(l.stamp != was);
        was = l.stamp;
        webax_free(&l);
    }
}

/**
 * Test pages for assistive technology.
 * @return (int)
 */
int main(void) {
    Browser* b = browser_new(&(BrowserConfig){0});
    Page* p    = page_new(b, &(PageHost){0}, 800, 600, 1);
    test_plain(p);
    test_parts(p);
    test_states(p);
    test_widgets(p);
    test_fields(p);
    test_search(p);
    test_text(p);
    test_live(p);
    test_hostile(p);
    test_long(p);
    test_worst(p);
    test_reload(p);
    page_free(p);
    browser_free(b);
    TEST_DONE();
}
