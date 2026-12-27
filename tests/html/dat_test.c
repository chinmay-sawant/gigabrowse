#include "../test.h"
#include "dom.h"
#include <dirent.h>
#define DIR_DAT "third_party/wpt/html/syntax/parsing/resources"

typedef struct Case {
    Str data, expect, frag;
    bool has_frag, on, off;
} Case;

static int ran, failed, verbose;

/**
 * Sections: "#name\n" lines. A case ends before the next "#data" that follows a blank line.
 * @param s (Str*)
 * @return (Str)
 */
static Str next_line(Str* s) {
    ptrdiff_t i = str_find_ch(*s, '\n');
    size_t n    = i < 0 ? s->n : (size_t)i + 1;
    Str l       = str_n(s->p, n);
    *s          = str_sub(*s, n, s->n);
    return l;
}

/**
 * Return s without one trailing newline.
 * @param s (Str)
 * @return (Str)
 */
static Str chomp(Str s) { return s.n && s.p[s.n - 1] == '\n' ? str_sub(s, 0, s.n - 1) : s; }

static HtmlParser* running;

/**
 * Write the string literals of a document.write() call to the running parser.
 * @param s (Str)
 * @return (void)
 */
static void play_write(Str s) {
    Buf b  = {0};
    char q = 0;
    for (size_t i = 0; i < s.n; i++) {
        char c = s.p[i];
        if (q) {
            if (c == q)
                q = 0;
            else
                buf_putc(&b, c);
        } else if (c == '"' || c == '\'')
            q = c;
    }
    html_parser_write(running, buf_str(&b));
    buf_free(&b);
}

/**
 * Act out the few script statements the test files use; never pauses the parser.
 * @param ud (void*)
 * @param script (Element*)
 * @return (bool)
 */
static bool play(void* ud, Element* script) {
    Document* d = script->n.doc;
    (void)ud;
    Buf b = {0};
    node_text_content(&script->n, &b);
    Str s = buf_str(&b);
    if (str_starts(s, S("document.write(")))
        play_write(s);
    else if (str_starts(s, S("document.getElementById(\"A\").id")))
        el_set(doc_by_id(d, atom(S("A"))), A_id, S("B"));
    else if (str_starts(s, S("document.getElementsByTagName(\"font\")[2]"))) {
        int i = 0;
        for (Node* n = &d->n; n; n = node_next(n, NULL))
            if (el_is(n, T_font) && i++ == 2) {
                el_set((Element*)n, A_size, S("5"));
                break;
            }
    } else if (str_starts(s, S("var t=document.querySelector('table')"))) {
        Node* t = &d->n;
        while (t && !el_is(t, T_table))
            t = node_next(t, NULL);
        node_remove(&doc_element(d)->n);
        node_remove(t);
        node_append(&d->n, t);
    }
    buf_free(&b);
    return false;
}

enum { HOW_WHOLE, HOW_BYTES, HOW_WRITE, HOW_RANDOM, HOW_N };

/**
 * Give a page to the parser in the way that how names, and finish it.
 * @param p (HtmlParser*)
 * @param s (Str)
 * @param how (int)
 * @return (void)
 */
static void feed(HtmlParser* p, Str s, int how) {
    if (how == HOW_WHOLE)
        html_parser_feed(p, s);
    else
        for (size_t i = 0; i < s.n;) {
            size_t n = how == HOW_RANDOM ? 1 + (size_t)rand() % 7 : 1;
            Str part = str_sub(s, i, i + n);
            if (how == HOW_WRITE)
                html_parser_write(p, part);
            else
                html_parser_feed(p, part);
            i += n;
        }
    html_parser_finish(p);
}

/**
 * Run one case in one feeding mode and compare the dumped tree; fragments only run whole.
 * @param file (const char*)
 * @param c (const Case*)
 * @param scripting (bool)
 * @param how (int)
 * @return (void)
 */
static void run(const char* file, const Case* c, bool scripting, int how) {
    Document* d = doc_new(true);
    Buf got     = {0};
    ran++;
    if (c->has_frag) {
        if (how != HOW_WHOLE) {
            doc_free(d);
            ran--;
            return;
        }
        Namespace ns = str_starts(c->frag, S("svg "))    ? NS_SVG
                       : str_starts(c->frag, S("math ")) ? NS_MATHML
                                                         : NS_HTML;
        Str tag      = ns == NS_HTML
                           ? c->frag
                           : str_sub(c->frag, (size_t)str_find_ch(c->frag, ' ') + 1, c->frag.n);
        Node* f      = html_parse_fragment(d, el_new(d, ns, atom(tag)), c->data, scripting, false);
        dom_dump(f, &got);
    } else {
        HtmlParserHooks h = {.script = play};
        HtmlParser* p = running = html_parser_new(d, scripting ? &h : NULL, scripting);
        feed(p, c->data, how);
        if (!html_parser_done(p)) {
            failed++;
            printf("not done\n");
        }
        html_parser_free(p);
        dom_dump(&d->n, &got);
    }
    if (!str_eq(chomp(buf_str(&got)), c->expect)) {
        failed++;
        static const char* const names[] = {"whole", "bytes", "write", "random"};
        if (verbose)
            printf("---- %s scripting=%d %s frag=[" STR_FMT "]\n" STR_FMT "\n== want\n" STR_FMT
                   "\n== got\n" STR_FMT "\n",
                   file, scripting, names[how], STR_ARG(c->frag), STR_ARG(c->data),
                   STR_ARG(c->expect), STR_ARG(buf_str(&got)));
    }
    buf_free(&got);
    doc_free(d);
}

/**
 * Run all cases of a .dat file with scripting on and off, in every feeding mode.
 * @param path (const char*)
 * @param name (const char*)
 * @return (void)
 */
static void run_file(const char* path, const char* name) {
    Buf b = {0};
    CHECK(file_read(path, &b));
    Str s    = buf_str(&b);
    int ran0 = ran, failed0 = failed;
    while (s.n) {
        Case c   = {.on = true, .off = true};
        Str line = next_line(&s);
        if (!str_eq(chomp(line), S("#data")))
            continue;

        enum { DATA, ERRORS, FRAG, DOC, OTHER } sec = DATA;

        const char* start = s.p;
        while (s.n) {
            const char *at = s.p, *end = s.p + s.n;
            Str rest = s;
            line     = chomp(next_line(&s));
            if (sec == DATA) {
                if (str_eq(line, S("#errors"))) {
                    c.data = chomp(str_n(start, (size_t)(at - start)));
                    sec    = ERRORS;
                }
                continue;
            }
            if (sec == FRAG) {
                c.frag     = line;
                c.has_frag = true;
                sec        = OTHER;
                continue;
            }
            if (sec == DOC) {
                if (str_eq(line, S("#data")) || str_eq(line, S("#description"))) {
                    s = rest;
                    break;
                }
                c.expect = str_n(start, s.n ? (size_t)(s.p - start) : (size_t)(end - start));
                continue;
            }
            if (str_eq(line, S("#document-fragment")))
                sec = FRAG;
            else if (str_eq(line, S("#script-on")))
                c.off = false;
            else if (str_eq(line, S("#script-off")))
                c.on = false;
            else if (str_eq(line, S("#document"))) {
                sec   = DOC;
                start = s.p;
            }
        }
        while (c.expect.n && c.expect.p[c.expect.n - 1] == '\n')
            c.expect.n--;
        for (int how = 0; how < HOW_N; how++) {
            if (c.off)
                run(name, &c, false, how);
            if (c.on)
                run(name, &c, true, how);
        }
    }
    if (failed != failed0)
        printf("%s: %d of %d failed\n", name, failed - failed0, ran - ran0);
    buf_free(&b);
}

/**
 * Run the html5lib tree construction tests, or only the file given as argument.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    verbose = getenv("DAT_VERBOSE") != NULL;
    if (argc > 1) {
        run_file(argv[1], argv[1]);
        printf("%d run, %d failed\n", ran, failed);
        return failed != 0;
    }
    DIR* d = opendir(DIR_DAT);
    CHECK(d);
    if (!d)
        TEST_DONE();
    int files = 0;
    for (struct dirent* e; (e = readdir(d));) {
        if (!str_ends(str_c(e->d_name), S(".dat")))
            continue;
        char path[1200];
        snprintf(path, sizeof path, DIR_DAT "/%s", e->d_name);
        run_file(path, e->d_name);
        files++;
    }
    closedir(d);
    printf("tree construction: %d files, %d runs, %d failed\n", files, ran, failed);
    CHECK(files > 50 && ran > 3000);
    CHECK(failed == 0);
    TEST_DONE();
}
