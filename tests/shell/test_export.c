#include "../../src/shell/export_ui.h"
#include "../scratch.h"
#include "../test.h"
#include "export_pages.h"
#include "md_check.h"
#include <math.h>

static const char* g_page = "";

/**
 * Return the tab in front.
 * @return (Tab*)
 */
static Tab* front(void) { return win_tab(app.wins.p[0]); }

/**
 * Let what is due happen.
 * @param rounds (int)
 * @return (void)
 */
static void rest(int rounds) {
    for (int i = 0; i < rounds; i++) {
        app_pump(4);
        win_frame(app.wins.p[0], now_ms());
        os_sleep(1);
    }
}

/**
 * Show markup in the front tab as if it had come from the web.
 * @param html (Str)
 * @param url (const char*)
 * @return (Page*)
 */
static Page* show(Str html, const char* url) {
    Tab* t = front();
    if (t->reader)
        reader_close(t);
    set_z(&t->url, str_c(url));
    page_load_html(t->page, html, str_c(url));
    page_run(t->page, 3000);
    page_update_rendering(t->page);
    return t->page;
}

/**
 * Check that a text is part of another one.
 * @param all (Str)
 * @param part (const char*)
 * @param want (bool) or that it is none
 * @param line (int)
 * @return (void)
 */
static void has_at(Str all, const char* part, bool want, int line) {
    const bool ok = (str_find(all, str_c(part)) >= 0) == want;
    CHECK(ok);
    if (!ok)
        fprintf(stderr, "line %d, page \"%s\": \"%s\" is%s in\n" STR_FMT "\n", line, g_page, part,
                want ? " not" : "", STR_ARG(all));
}

#define HAS(all, part) has_at(all, part, true, __LINE__)
#define HAS_NOT(all, part) has_at(all, part, false, __LINE__)

/**
 * Write a page as it is saved, or copied.
 * @param what (ExportWhat)
 * @param out (Buf*)
 * @return (bool) it is the article alone
 */
static bool take(ExportWhat what, Buf* out) {
    Export e;
    size_t at = 0;
    out->n    = 0;
    export_make(front()->page, what, &e);
    while (!export_finish(e.text, &at, str_c(front()->url), 0, out)) {
    }
    const bool article = e.article;
    export_free(&e);
    return article;
}

/**
 * Append the letters of a text without space.
 * @param s (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void letters(Str s, Buf* out) {
    for (size_t i = 0; i < s.n; i++)
        if (!ch_ws(s.p[i]) && !(i + 1 < s.n && !memcmp(s.p + i, "\xC2\xA0", 2)))
            buf_putc(out, s.p[i]);
        else
            i += s.p[i] == '\xC2';
}

/**
 * Read Markdown into a document and check that it brings no HTML.
 * @param md (Str)
 * @return (Document*)
 */
static Document* read_again(Str md) {
    Buf html          = {0};
    const MdSeen seen = md_read(md, &html);
    CHECK(!seen.html && !seen.indented && !seen.bare);
    if (seen.html || seen.indented || seen.bare)
        fprintf(stderr, "page \"%s\": html %d, indented %d, bare %d in\n" STR_FMT "\n", g_page,
                seen.html, seen.indented, seen.bare, STR_ARG(md));
    Document* d = doc_new(true);
    html_parse(d, buf_str(&html), false);
    buf_free(&html);
    return d;
}

/**
 * Compare the letters of two texts and say where they part.
 * @param got (Str)
 * @param want (Str)
 * @param md (Str) shown when they differ
 * @return (void)
 */
static void same_letters(Str got, Str want, Str md) {
    Buf a = {0}, b = {0};
    letters(got, &a);
    letters(want, &b);
    const bool same = str_eq(buf_str(&a), buf_str(&b));
    CHECK(same);
    if (!same) {
        size_t i = 0;
        while (i < a.n && i < b.n && a.p[i] == b.p[i])
            i++;
        const size_t from = i > 30 ? i - 30 : 0;
        fprintf(stderr, "page \"%s\": got  %.80s\nwant %.80s\n" STR_FMT "\n", g_page,
                a.n > from ? arena_str(&(Arena){0}, str_sub(buf_str(&a), from, a.n)).p : "",
                b.n > from ? arena_str(&(Arena){0}, str_sub(buf_str(&b), from, b.n)).p : "",
                STR_ARG(md));
    }
    buf_free(&a);
    buf_free(&b);
}

/**
 * Run a script in the page and return what it gives.
 * @param js (const char*)
 * @param out (Buf*)
 * @return (Str)
 */
static Str eval(const char* js, Buf* out) {
    out->n = 0;
    page_eval(front()->page, str_c(js), out);
    return buf_str(out);
}

/**
 * Check that all of a page is kept: its text, its links, and the cells of its tables.
 * @param md (Str) of the whole page
 * @return (void)
 */
static void kept(Str md) {
    Buf want = {0}, got = {0};
    Document* d = read_again(md);
    node_text_content(&doc_body(d)->n, &got);
    eval("for (const e of document.querySelectorAll(\"a[href^='#'], button, select, "
         "details:not([open]) > :not(summary), .sr, .off, .reference\")) e.remove();"
         "[...document.querySelectorAll('img[class*=mwe]')].forEach(e => e.replaceWith('$' + "
         "e.alt.slice(15, -1) + '$')); document.body.innerText",
         &want);
    same_letters(buf_str(&got), buf_str(&want), md);
    Buf links = {0};
    eval("[...document.querySelectorAll('a[href]')].filter(a => /^http/.test(a.href) && "
         "a.innerText.trim()).map(a => a.innerText.replace(/\\s+/g, '')).join('|')",
         &want);
    for (Node* n = &d->n; n; n = node_next(n, NULL)) {
        if (!el_is(n, T_a))
            continue;
        const Str url = el_get((Element*)n, A_href);
        CHECK(str_starts(url, S("http")) && str_find(url, S("utm_")) < 0);
        if (links.n)
            buf_putc(&links, '|');
        got.n = 0;
        node_text_content(n, &got);
        letters(buf_str(&got), &links);
    }
    if (strcmp(g_page, "shop"))
        CHECK_STR(buf_str(&links), buf_str(&want));
    else
        CHECK_STR(buf_str(&links), S("Wick|Lasts40hours"));
    doc_free(d);
    buf_free(&want);
    buf_free(&got);
    buf_free(&links);
}

/**
 * Go through the ten pages, write what comes of them beside the test, and check that all is kept.
 * @param dir (const char*) or NULL
 * @return (void)
 */
static void pages(const char* dir) {
    Buf md = {0};
    for (size_t i = 0; i < ARRAY_LEN(export_pages); i++) {
        const ExportPage* p = &export_pages[i];
        g_page              = p->name;
        Page* page          = show(str_c(p->html), p->url);
        md.n                = 0;
        CHECK(export_dump(page, &md) == p->article);
        if (dir) {
            char path[900];
            snprintf(path, sizeof path, "%s/%s.md", dir, p->name);
            file_write(path, buf_str(&md));
        }
        doc_free(read_again(buf_str(&md)));
        bool much;
        size_t at = 0;
        Buf raw   = {0};
        CHECK(export_whole(page_document(page), &raw, &much) && !much);
        md.n = 0;
        while (!export_finish(buf_str(&raw), &at, str_c(p->url), 1, &md)) {
        }
        if (strcmp(p->name, "encyclopedia"))
            kept(buf_str(&md));
        buf_free(&raw);
    }
    g_page = "";
    buf_free(&md);
}

/**
 * Show one of the ten pages and write it as it is saved.
 * @param name (const char*)
 * @param out (Buf*)
 * @return (void)
 */
static void one(const char* name, Buf* out) {
    out->n = 0;
    g_page = name;
    for (size_t i = 0; i < ARRAY_LEN(export_pages); i++)
        if (!strcmp(export_pages[i].name, name))
            export_dump(show(str_c(export_pages[i].html), export_pages[i].url), out);
}

/**
 * Check what a person looks for in the Markdown of the pages.
 * @return (void)
 */
static void expected(void) {
    Buf b = {0};
    one("article", &b);
    HAS(buf_str(&b), "# The book of the lighthouse\n\nAda Quill");
    HAS(buf_str(&b), "\n<https://news.example/2026/lighthouse>\\\nSaved on 20");
    HAS(buf_str(&b), "It is *the* story of **one** building.");
    HAS(buf_str(&b), "The tower at dusk. Photo: B. Lens");
    HAS(buf_str(&b), "[The crates](https://archive.example/crates?id=11)");
    HAS(buf_str(&b), "\n\n## A hundred years\n\n");
    HAS(buf_str(&b), "\n\n> One does not write");
    HAS(buf_str(&b), "\n>\n> \xE2\x80\x94 the fourth keeper\n");
    HAS(buf_str(&b), "- Nine keepers\n- 104 years\n  - 1899 to 1950, on paper\n  - 1951");
    HAS_NOT(buf_str(&b), "Sport");
    HAS_NOT(buf_str(&b), "buy boats");
    HAS_NOT(buf_str(&b), "Imprint");
    one("docs", &b);
    HAS(buf_str(&b), "# Queues\n");
    HAS(buf_str(&b), "`queue.take()` and ``a `quoted` name``.");
    HAS(buf_str(&b), "```python\nfrom queue import Queue\n\ndef run(q):\n    while True:\n");
    HAS(buf_str(&b), "# <blocks>\n        job[0](*job[1:])\n```\n");
    HAS(buf_str(&b), "````c\nint main(void) {\n    puts(\"```\");\n}\n````\n");
    HAS(buf_str(&b), "| Name | Default | Since |\n| --- | --- | ---: |\n");
    HAS(buf_str(&b), "| `size` | `0 \\| none` | 1.0 |\n| `*args` | \xE2\x80\x94 | 2.1 |\n");
    HAS(buf_str(&b), "1. Make a queue.\n\n   ```\n   q = Queue()\n   ```\n\n2. Start workers:\n");
    HAS(buf_str(&b), "\n   1. one for a processor\n   2. one more\n\n5) Go on at five\n");
    HAS(buf_str(&b), "`Ctrl`+`C` ends it.\\\nUse --force with care.");
    HAS_NOT(buf_str(&b), "Cop");
    one("encyclopedia", &b);
    HAS(buf_str(&b), "that sends out light.[^1]");
    HAS(buf_str(&b), "[tower](https://wiki.example/wiki/Tower)");
    HAS(buf_str(&b), "behind a wall.[^2]");
    HAS(buf_str(&b), "is $d=3.57{\\sqrt {h}}$, about");
    HAS(buf_str(&b), "\n\n[^1]: *Crompton, S. (1999). [The Lighthouse Book]");
    HAS(buf_str(&b), "\n\n[^2]: Port archive, crate 4.");
    HAS_NOT(buf_str(&b), "edit");
    HAS_NOT(buf_str(&b), "Hidden");
    one("forum", &b);
    HAS(buf_str(&b), "- [x] new oil\n- [ ] new wick\n");
    HAS(buf_str(&b), "Any ideas? \\* please \\* :)");
    HAS(buf_str(&b), "> Since the update my lamp says E_NO_OIL\n>\n> > older words\n");
    HAS(buf_str(&b),
        "\n\n1\\. That is known.\n\n\\# fix\\\n\\- see [#7](https://forum.example/t/7#p3)");
    HAS(buf_str(&b), "+1 from me \\<script>alert(1)\\</script>\n");
    HAS(buf_str(&b), "~~Wait for 2.1~~ Fixed");
    one("recipe", &b);
    HAS(buf_str(&b), "H<sub>2</sub>O");
    HAS(buf_str(&b), "1. Mix all of it.\n\n   Do **not** knead.\n\n2. Wait. ![A pot "
                     "\\[hot\\]](https://cook.example/pot.jpg)");
    HAS(buf_str(&b), "**Can I freeze it?**\n");
    HAS_NOT(buf_str(&b), "for a month");
    HAS(buf_str(&b), "Up to a third.");
    one("shop", &b);
    HAS(buf_str(&b), "~~$49.90~~ $39.90");
    HAS_NOT(buf_str(&b), "seen");
    HAS_NOT(buf_str(&b), "javascript");
    HAS_NOT(buf_str(&b), "data:");
    HAS(buf_str(&b), "| **Weight** | 1.2 kg |");
    HAS(buf_str(&b), "### [Wick](https://shop.example/wick");
    one("results", &b);
    HAS(buf_str(&b),
        "| Team | Goals |  | Diff |\n| --- | --- | --- | --- |\n|  | **For** | **Against** |");
    HAS(buf_str(&b), "| South<br>(champion) | 30 | 30 | 0 |\n| East \\| West | 11 |  | -19 |");
    one("chinese", &b);
    HAS(buf_str(&b),
        "\xE4\xBA\xBA\xE2\x80\x9C**\xE6\xAF\x8F\xE5\xA4\xA9**\xE2\x80\x9D\xE8\xAE\xB0");
    HAS(buf_str(&b), "\xE5\xA4\xA9\xE6\xB0\x94\xEF\xBC\x8C\xE4\xBB\x8E\xE4\xB8\x8D*");
    one("table layout", &b);
    HAS(buf_str(&b), "# Welcome\n\nText in a table.\n\nMore text.\n\n| x | y |\n");
    g_page = "";
    buf_free(&b);
}

static const char* const traps[] = {"[a](javascript:alert(1))",
                                    "![x](https://track.example/p.gif)",
                                    "<img src=x onerror=1>",
                                    "<b>",
                                    "</p>",
                                    "<!-- c -->",
                                    "<https://evil.example>",
                                    "https://evil.example/a",
                                    "www.evil.example",
                                    "a@evil.example",
                                    "mailto:a@evil.example",
                                    "&lt;b&gt;",
                                    "&#60;",
                                    "[ref]: https://evil.example",
                                    "[ref]",
                                    "[^1]",
                                    "[^1]: note",
                                    "# head",
                                    "## head ##",
                                    "- item",
                                    "+ item",
                                    "* item",
                                    "1. one",
                                    "12) one",
                                    "> quote",
                                    "---",
                                    "***",
                                    "===",
                                    "```",
                                    "~~~",
                                    "`code`",
                                    "**bold**",
                                    "_it_",
                                    "__b__",
                                    "~~gone~~",
                                    "~a~",
                                    "| a | b |",
                                    "|---|",
                                    "$x$ and $y$",
                                    "$$z$$",
                                    "back\\slash \\* \\",
                                    "a\\",
                                    "snake_case_name",
                                    "2*3*4",
                                    "!",
                                    "!!",
                                    "a<b",
                                    "x < y > z",
                                    "<",
                                    "[",
                                    "]",
                                    "](",
                                    ")",
                                    "[x] done",
                                    "[ ] open",
                                    "HTTPS://EVIL.example",
                                    "ftp://evil.example",
                                    "    four",
                                    "\\[a\\](b)",
                                    ":",
                                    "#",
                                    "-",
                                    "\xE2\x80\xAE"
                                    "evil",
                                    "a\xE2\x80\x8B"
                                    "b"};

/**
 * Check that text which looks like Markdown or HTML stays text, wherever it stands.
 * @return (void)
 */
static void stays_text(void) {
    static const char* const around[] = {"<p>%s</p>",
                                         "<p>x%sx</p>",
                                         "<h2>%s</h2>",
                                         "<ul><li>%s</ul>",
                                         "<table><tr><th>h<th>%s<tr><td>%s<td>1</table>",
                                         "<p><b>%s</b></p>",
                                         "<p>word<i>%s</i>word</p>",
                                         "<p><a href='https://ok.example/'>%s</a></p>",
                                         "<p><code>%s</code></p>",
                                         "<pre>%s</pre>",
                                         "<blockquote>%s</blockquote>",
                                         "<p>a<br>%s<br>b</p>",
                                         "<p>!<a href='https://ok.example/'>%s</a>!</p>"};
    for (size_t i = 0; i < ARRAY_LEN(traps); i++)
        for (size_t k = 0; k < ARRAY_LEN(around); k++) {
            Buf text = {0}, html = {0}, md = {0}, got = {0}, want = {0}, raw = {0};
            for (const char* p = traps[i]; *p; p++)
                md_char(*p, &text);
            buf_putc(&text, 0);
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wformat-nonliteral"
            buf_printf(&html, around[k], text.p, text.p);
#pragma clang diagnostic pop
            Document* d = md_document();
            html_parse(d, buf_str(&html), false);
            bool much;
            size_t at = 0;
            export_whole(d, &raw, &much);
            export_finish(buf_str(&raw), &at, d->url, INFINITY, &md);
            Document* back = read_again(buf_str(&md));
            node_text_content(&doc_body(back)->n, &got);
            node_text_content(&doc_body(d)->n, &want);
            Buf bare = {0};
            for (size_t c = 0; c < want.n; c++)
                if (c + 2 < want.n && !memcmp(want.p + c, "\xE2\x80\x8B", 3))
                    c += 2;
                else
                    buf_putc(&bare, want.p[c]);
            same_letters(buf_str(&got), buf_str(&bare), buf_str(&md));
            for (Node* n = &back->n; n; n = node_next(n, NULL)) {
                CHECK(!el_is(n, T_img));
                CHECK(!el_is(n, T_a) ||
                      str_eq(el_get((Element*)n, A_href), S("https://ok.example/")));
            }
            doc_free(back);
            doc_free(d);
            buf_free(&bare);
            buf_free(&text);
            buf_free(&html);
            buf_free(&md);
            buf_free(&got);
            buf_free(&want);
            buf_free(&raw);
        }
}

/**
 * Check what the browser does with Markdown that a renderer made up.
 * @return (void)
 */
static void not_believed(void) {
    Buf b     = {0};
    size_t at = 0;
    export_finish(S("[a](\1javascript:alert(1)\2) [b](\1https://x.example/a b)\"<>\2) \x1b[31m\7 "
                    "[c](\1data:text/html,x\2) [d](\1file:///etc/passwd\2) \1https://open.example"),
                  &at, S("https://a.example/"), INFINITY, &b);
    HAS_NOT(buf_str(&b), "javascript");
    HAS_NOT(buf_str(&b), "data:");
    HAS_NOT(buf_str(&b), "file:");
    HAS_NOT(buf_str(&b), "\x1b");
    HAS(buf_str(&b), "[b](https://x.example/a%20b%29%22%3C%3E)");
    for (size_t i = 0; i < b.n; i++)
        CHECK((u8)b.p[i] >= ' ');
    buf_free(&b);
}

/**
 * Select a part of the page by script and check what is copied of it.
 * @param js (const char*) with r, a Range
 * @param want (const char*)
 * @return (void)
 */
static void selection(const char* js, const char* want) {
    Buf code = {0}, b = {0};
    buf_printf(&code,
               "{const $ = s => document.querySelector(s), r = document.createRange(); %s;"
               "getSelection().removeAllRanges(); getSelection().addRange(r)}",
               js);
    buf_putc(&code, 0);
    eval(code.p, &b);
    take(EXPORT_SELECTION, &b);
    CHECK_STR(buf_str(&b), str_c(want));
    buf_free(&code);
    buf_free(&b);
}

/**
 * Check selections that begin and end in the middle of things.
 * @return (void)
 */
static void selections(void) {
    show(S("<h2 id=h>Head line</h2><p id=p>One <b id=b>two three</b> <a id=a href=/x>four five</a> "
           "six</p><ul id=u><li id=l1>first</li><li id=l2>second item</li><li id=l3>third</li></ul>"
           "<pre id=c>int a;\nint b;\nint c;</pre><table id=t><tr><th>A<th>B<tr id=r1><td>1<td>2"
           "<tr id=r2><td>3<td>4<tr id=r3><td>5<td>6</table><p id=z style='user-select:none'>not "
           "me</p><p id=e>\xF0\x9F\x98\x80 end</p>"),
         "https://a.example/");
    selection("r.setStart($('#b').firstChild, 4); r.setEnd($('#a').firstChild, 4)",
              "**three** [four](https://a.example/x)\n");
    selection("r.setStart($('#h').firstChild, 5); r.setEnd($('#p').firstChild, 3)",
              "## line\n\nOne\n");
    selection("r.setStart($('#l2').firstChild, 7); r.setEnd($('#l3').firstChild, 5)",
              "- item\n- third\n");
    selection("r.setStart($('#l2').firstChild, 0); r.setEnd($('#l2').firstChild, 6)", "second\n");
    selection("r.setStart($('#c').firstChild, 7); r.setEnd($('#c').firstChild, 20)",
              "```\nint b;\nint c;\n```\n");
    selection("r.setStart($('#c').firstChild, 4); r.setEnd($('#c').firstChild, 5)", "`a`\n");
    selection("r.setStart($('#r2'), 0); r.setEnd($('#r3'), 2)",
              "|  |  |\n| --- | --- |\n| 3 | 4 |\n| 5 | 6 |\n");
    selection("r.selectNodeContents($('#r2').firstChild)", "3\n");
    selection("r.setStart($('#z').firstChild, 0); r.setEnd($('#e').firstChild, 2)",
              "\xF0\x9F\x98\x80\n");
    selection("r.selectNode($('#u'))", "- first\n- second item\n- third\n");
    selection("r.setStart($('#e').firstChild, 1); r.collapse(true)", "");
}

/**
 * Read the first table of a page.
 * @param html (const char*)
 * @param g (Grid*)
 * @return (void)
 */
static void table_of(const char* html, Grid* g) {
    grid_free(g);
    Page* p    = show(str_c(html), "https://a.example/");
    Element* t = doc_element(page_document(p));
    for (Node* n = &t->n; n; n = node_next(n, NULL))
        if (is_el(n) && grid_is_table((Element*)n)) {
            grid_read(g, (Element*)n);
            grid_texts(g, page_document(p));
            return;
        }
}

/**
 * Check a table in one of its forms.
 * @param g (const Grid*)
 * @param form (char) 'c' CSV, 'j' JSON, 't' tabs, 'h' HTML
 * @param want (const char*)
 * @param line (int)
 * @return (void)
 */
static void form_at(const Grid* g, char form, const char* want, int line) {
    Buf b = {0};
    if (form == 'c')
        CHECK(grid_put_csv(g, &b));
    else if (form == 'j')
        CHECK(grid_put_json(g, &b));
    else if (form == 't')
        grid_put_tabs(g, &b);
    else
        grid_put_html(g, &b);
    const Str s = form == 'c' ? str_sub(buf_str(&b), 3, b.n) : buf_str(&b);
    if (!str_eq(s, str_c(want)))
        fprintf(stderr, "line %d:\n", line);
    CHECK_STR(s, str_c(want));
    buf_free(&b);
}

#define FORM(g, form, want) form_at(g, form, want, __LINE__)

/**
 * Check tables: spans, headings, formulas, tables in tables, and those that scripts draw.
 * @return (void)
 */
static void tables(void) {
    Grid g = {0};
    table_of(export_pages[6].html, &g);
    FORM(&g, 'c',
         "Team,Goals,Goals,Diff\r\nTeam,For,Against,Diff\r\nNorth,41,12,+29\r\n"
         "\"South\n(champion)\",30,30,0\r\nEast | West,11,30,-19\r\nSum,82,72,\"'=B2-C2\"\r\n");
    FORM(&g, 't',
         "Team\tGoals\t\tDiff\n\tFor\tAgainst\t\nNorth\t41\t12\t+29\nSouth (champion)\t30\t30\t0\n"
         "East | West\t11\t\t-19\nSum\t82\t72\t'=B2-C2\n");
    FORM(&g, 'j',
         "[\n  {\"Team\": \"North\", \"Goals / For\": \"41\", \"Goals / Against\": \"12\", "
         "\"Diff\": \"+29\"},\n  {\"Team\": \"South\\u000a(champion)\", \"Goals / For\": \"30\", "
         "\"Goals / Against\": \"30\", \"Diff\": \"0\"},\n  {\"Team\": \"East | West\", \"Goals / "
         "For\": \"11\", \"Goals / Against\": \"30\", \"Diff\": \"-19\"},\n  {\"Team\": \"Sum\", "
         "\"Goals / For\": \"82\", \"Goals / Against\": \"72\", \"Diff\": \"=B2-C2\"}\n]\n");
    table_of("<table><tr><td>-1,234.50<td>-3.2e-5 %<td>+49 30 1234<td>-\xE2\x82\xAC 5<td>-<tr><td>"
             "-cmd|' /C calc'!A0<td>@SUM(1)<td>=1+1<td>-2+3<td>\xEF\xBC\x9D"
             "1<tr><td>a \"b\", c<td> x <td>'q<td>007<td>--</table>",
             &g);
    FORM(&g, 'c',
         "\"-1,234.50\",-3.2e-5 %,+49 30 1234,-\xE2\x82\xAC 5,-\r\n\"'-cmd|' /C calc'!A0\","
         "\"'@SUM(1)\",\"'=1+1\",\"'-2+3\",\"'\xEF\xBC\x9D"
         "1\"\r\n\"a \"\"b\"\", c\",x,'q,007,\"'--\"\r\n");
    FORM(&g, 'j',
         "[\n  [\"-1,234.50\", \"-3.2e-5 %\", \"+49 30 1234\", \"-\xE2\x82\xAC 5\", \"-\"],\n  "
         "[\"-cmd|' /C calc'!A0\", \"@SUM(1)\", \"=1+1\", \"-2+3\", \"\xEF\xBC\x9D"
         "1\"],\n  [\"a \\\"b\\\", c\", \"x\", \"'q\", \"007\", \"--\"]\n]\n");
    table_of(
        "<table><tr><th>a<th>a<th><tr><td>1<sup><a href='#n'>[1]</a></sup><td><table><tr><td>in"
        "<td>ner</table><td><script>1</script><b>x</b>&lt;i&gt;<tr hidden><td>no<tr><td "
        "style='display:none'>no<td rowspan=0>2<td>3<tr><td>4</table><p id=n>note",
        &g);
    CHECK(g.rows == 4 && g.cols == 3 && g.heads == 1);
    FORM(&g, 'j',
         "[\n  {\"a\": \"1\", \"a (2)\": \"in\\u000aner\", \"column_3\": \"x<i>\"},\n  {\"a\": "
         "\"2\", \"a (2)\": \"3\", \"column_3\": \"\"},\n  {\"a\": \"2\", \"a (2)\": \"4\", "
         "\"column_3\": \"\"}\n]\n");
    table_of("<table dir=rtl><tr><th colspan=2>x &amp; y<tr><td>1<td>2</table>", &g);
    FORM(&g, 'h',
         "<meta charset=\"utf-8\"><table dir=\"rtl\"><tr><th colspan=\"2\">x &amp; y</th></tr><tr>"
         "<td>1</td><td>2</td></tr></table>");
    table_of("<div role=grid aria-rowcount=5000><div role=rowgroup><div role=row><span "
             "role=columnheader>Id</span><span role=columnheader>Name</span></div></div><div><div "
             "style='height:900px'><div role=row><span role=gridcell>1</span><span "
             "role=gridcell>x</span></div></div></div></div>",
             &g);
    CHECK(g.total == 5000 && g.rows == 2);
    FORM(&g, 'c', "Id,Name\r\n1,x\r\n");
    table_of("<table></table>", &g);
    CHECK(!g.v.n);
    grid_free(&g);
}

/**
 * Check that a table that is too large is cut, says so, and takes no time.
 * @return (void)
 */
static void large(void) {
    Buf html = {0};
    Grid g   = {0};
    buf_puts(&html, S("<table><tr><th>n<th>v"));
    for (int i = 0; i < 50000; i++)
        buf_printf(&html, "<tr><td>%d<td>value %d", i, i);
    buf_puts(&html, S("</table>"));
    Document* d = doc_new(true);
    html_parse(d, buf_str(&html), false);
    Element* t = el_first_child(&doc_body(d)->n);
    f64 at     = cpu_ms();
    grid_read(&g, t);
    grid_texts(&g, d);
    Buf csv = {0};
    CHECK(grid_put_csv(&g, &csv) && g.rows == 50001 && !g.much);
    printf("50,000 rows: %.0f ms\n", cpu_ms() - at);
    grid_free(&g);
    doc_free(d);
    d = doc_new(true);
    html_parse(
        d,
        S("<table><tr><td colspan=1000 rowspan=65534>a<td colspan=1000>b<td colspan=1000>c<td "
          "colspan=1000>d<td colspan=1000>e<tr><td>f</table>"),
        false);
    grid_read(&g, el_first_child(&doc_body(d)->n));
    CHECK(g.cols == EXPORT_COLS_MOST && g.rows == 2 && g.v.p[0].rows == 2);
    grid_free(&g);
    doc_free(d);
    html.n = 0;
    buf_puts(&html, S("<table><tr><td colspan=1000><td colspan=1000>"));
    for (int i = 0; i < 3000; i++)
        buf_puts(&html, S("<tr><td>x"));
    d = doc_new(true);
    html_parse(d, buf_str(&html), false);
    grid_read(&g, el_first_child(&doc_body(d)->n));
    CHECK(g.much && (u64)g.rows * g.cols <= EXPORT_CELLS_MOST);
    grid_free(&g);
    doc_free(d);
    buf_free(&html);
    buf_free(&csv);
}

/**
 * Check that a page of 10 MB is read in a time that is told, and handed on in small steps.
 * @return (void)
 */
static void long_page(void) {
    Buf html = {0}, md = {0};
    while (html.n < 10 << 20)
        buf_printf(&html,
                   "<h2>Part %zu</h2><p>Some <b>bold</b> text with <a href='/p/%zu?utm_source=x'>a "
                   "link</a> and *signs*.</p><ul><li>one<li>two</ul>",
                   html.n, html.n);
    Document* d = md_document();
    html_parse(d, buf_str(&html), false);
    bool much;
    Buf raw = {0};
    f64 at = cpu_ms(), most = 0;
    CHECK(export_whole(d, &raw, &much));
    printf("10 MB of HTML: %.0f ms to read, %zu KB of Markdown", cpu_ms() - at, raw.n >> 10);
    size_t done = 0;
    int steps   = 0;
    for (bool all = false; !all; steps++) {
        const f64 t = cpu_ms();
        all         = export_finish(buf_str(&raw), &done, d->url, 5, &md);
        most        = MAX(most, cpu_ms() - t);
    }
    printf(", %d steps in the window, the longest %.1f ms\n", steps, most);
    CHECK(most < 60 && str_find(buf_str(&md), S("utm_")) < 0);
    doc_free(d);
    buf_free(&html);
    buf_free(&md);
    buf_free(&raw);
}

/**
 * Check what a window says.
 * @param want (const char*)
 * @param line (int)
 * @return (void)
 */
static void said_at(const char* want, int line) {
    const char* got = app.wins.p[0]->toast.text;
    if (!got || strcmp(got, want))
        fprintf(stderr, "line %d:\n", line);
    CHECK_STR(str_c(got ? got : ""), str_c(want));
}

#define SAID(want) said_at(want, __LINE__)

/**
 * Check that the stand-in for the clipboard begins with a text.
 * @param want (const char*)
 * @return (void)
 */
static void clip(const char* want) {
    Buf b = {0};
    plat_clip_read(&b);
    CHECK_STR(str_sub(buf_str(&b), 0, strlen(want)), str_c(want));
    buf_free(&b);
}

/**
 * Give the commands as the user does.
 * @return (void)
 */
static void commands(void) {
    Win* w = app.wins.p[0];
    bool ck;
    show(str_c(export_pages[0].html), export_pages[0].url);
    win_command(w, CMD_PAGE_MARKDOWN);
    rest(3);
    clip("# The book of the lighthouse\n\nThe keeper climbed");
    SAID("Article copied as Markdown, without the rest of the page");
    show(str_c(export_pages[3].html), export_pages[3].url);
    win_command(w, CMD_PAGE_MARKDOWN);
    rest(3);
    clip("# [Lamp does not turn](https://forum.example/t/42)\n");
    SAID("Whole page copied as Markdown");
    plat_clip_write(S("mine"));
    win_command(w, CMD_TEXT_MARKDOWN);
    rest(3);
    clip("mine");
    SAID("No text is selected");
    win_command(w, CMD_PAGE_MARKDOWN);
    show(S("<p>other"), "https://b.example/");
    export_run(w, EXPORT_COPY_TABLE);
    rest(3);
    clip("mine");
    SAID("There is nothing in this table");
    win_command(w, CMD_SAVE_MARKDOWN);
    rest(3);
    win_navigate(w, S("about:settings"));
    rest(20);
    CHECK(!win_command_enabled(w, CMD_PAGE_MARKDOWN, &ck));
    CHECK(!win_command_enabled(w, CMD_SAVE_MARKDOWN, &ck));
}

/**
 * Run all checks.
 * @param argc (int)
 * @param argv (char**) a folder for the Markdown of the ten pages, to look at
 * @return (int)
 */
int main(int argc, char** argv) {
    ScratchPath dir;
    if (!scratch_new(dir, "cbexport"))
        return 1;
    bool busy;
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    win_resize(app.wins.p[0], 1200, 800, 1);
    rest(3);
    pages(argc > 1 ? argv[1] : NULL);
    expected();
    stays_text();
    not_believed();
    selections();
    tables();
    large();
    long_page();
    commands();
    CHECK(scratch_free(dir));
    TEST_DONE();
}
