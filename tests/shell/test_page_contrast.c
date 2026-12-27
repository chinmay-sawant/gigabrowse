#include "../../src/shell/live.h"
#include "../../src/shell/pages_priv.h"
#include "../../src/shell/vault.h"
#include "../test.h"
#include "../scratch.h"
#include <unistd.h>

#define TEXT_AA 4.5f
#define LARGE_AA 3.f

static Page* page;
static int ntexts, nhints, nlow;

/**
 * Build one of our own pages (PageHost.build_page), also those that stand for another page.
 * @param ud (void*)
 * @param p (Page*)
 * @param d (Document*)
 * @param url (Str)
 * @param err (Str)
 * @return (bool)
 */
static bool build(void* ud, Page* p, Document* d, Str url, Str err) {
    if (str_eq(url, S("about:blocked")))
        danger_page(p, d, S("https://bad.test/login"), S("phishing"));
    else if (str_eq(url, S("about:lost")))
        pages_error(p, d, S("https://gone.test/"), S("certificate has expired"));
    else
        return pages_build(&app.prof, p, d, url);
    return true;
}

/**
 * Return the color behind an element: the backgrounds of all boxes around it, one over the other.
 * @param e (const Element*)
 * @param ground (Color) of the page
 * @return (Color)
 */
static Color behind(const Element* e, Color ground) {
    const Node* up = e->n.parent;
    if (up && is_el(up))
        ground = behind((const Element*)up, ground);
    const ComputedStyle* cs = e->style;
    return cs ? color_over(ground, cs->bg_color) : ground;
}

/**
 * Tell whether an element, or one around it, is not seen or switched off: that need not be read.
 * @param e (const Element*)
 * @return (bool)
 */
static bool unseen(const Element* e) {
    for (const Node* n = &e->n; n && is_el(n); n = n->parent) {
        const ComputedStyle* cs = ((const Element*)n)->style;
        if (!cs || cs->display == DISP_NONE || cs->opacity < .05f || cs->visibility ||
            el_has((const Element*)n, A_disabled) || el_has((const Element*)n, A_hidden))
            return true;
    }
    return false;
}

/**
 * Return the style of the hint that an empty field shows, or NULL.
 * @param b (const Box*) of the field, or a box in it
 * @return (const ComputedStyle*)
 */
static const ComputedStyle* hint_style(const Box* b) {
    if (!b || b->pseudo == PSEUDO_PLACEHOLDER + 1)
        return b ? b->cs : NULL;
    const ComputedStyle* cs = NULL;
    for (b = b->first; b && !cs; b = b->next)
        cs = hint_style(b);
    return cs;
}

/**
 * Judge the color of the text of one element. Large text, and the grip of a row, need less.
 * @param where (const char*)
 * @param e (const Element*)
 * @param cs (const ComputedStyle*) of the text: that of e or of the hint in it
 * @param text (Str)
 * @param dark (bool)
 * @return (void)
 */
static void judge(const char* where, const Element* e, const ComputedStyle* cs, Str text,
                  bool dark) {
    if (unseen(e))
        return;
    Color c = cs->color;
    for (const Node* n = &e->n; n && is_el(n); n = n->parent)
        c.a *= ((const ComputedStyle*)((const Element*)n)->style)->opacity;
    const Color ground = behind(e, dark ? (Color){0, 0, 0, 1} : (Color){1, 1, 1, 1});
    const bool large   = el_has_class(e, ATOM("grip")) || cs->font_size >= 24 ||
                       (cs->font_size >= 18.66f && cs->font_weight >= 700);
    const f32 is = color_contrast(c, ground);
    ntexts++;
    if (is >= (large ? LARGE_AA : TEXT_AA))
        return;
    nlow++;
    const Str t = str_sub(text, 0, 40);
    fprintf(stderr, "  %s, %s: %.2f for \"" STR_FMT "\"\n", where, dark ? "dark" : "light", (f64)is,
            STR_ARG(t));
}

/**
 * Judge every text and every field of a page.
 * @param url (const char*)
 * @param dark (bool)
 * @return (void)
 */
static void read_page(const char* url, bool dark) {
    page_set_dark(page, dark);
    page_navigate(page, str_c(url));
    page_run(page, 3000);
    for (int i = 0; i < 15 && strstr(url, "step="); i++) {
        os_sleep(20);
        page_run(page, 20);
        page_update_rendering(page);
    }
    page_update_rendering(page);
    Document* d      = page_document(page);
    const int before = ntexts;
    for (Node* n = &d->n; n; n = node_next(n, &d->n)) {
        const Node* up = n->parent;
        const Str text = is_text(n) ? str_trim(buf_str(&as_text(n)->data)) : S("");
        if (text.n && up && is_el(up))
            judge(url, (const Element*)up, ((const Element*)up)->style, text, dark);
        else if (el_is(n, T_input) || el_is(n, T_textarea)) {
            const Element* e         = (const Element*)n;
            const ComputedStyle* cue = hint_style(box_of(n));
            judge(url, e, e->style, S("a field"), dark);
            nhints += cue != NULL;
            if (cue)
                judge(url, e, cue, S("the hint of a field"), dark);
        }
    }
    if (ntexts - before < 2) {
        nlow++;
        fprintf(stderr, "  %s: only %d texts\n", url, ntexts - before);
    }
}

/**
 * Put something into every list, so that the pages have rows.
 * @param dir (const char*)
 * @return (void)
 */
static void fill(const char* dir) {
    for (int i = 0; i < 12; i++) {
        char url[60], title[40];
        snprintf(url, sizeof url, "https://site%d.test/page", i);
        snprintf(title, sizeof title, "Site number %d", i);
        profile_visit(&app.prof, str_c(url), str_c(title), i % 2);
        profile_mark_add(&app.prof, str_c(url), str_c(title), -1);
    }
    vault_open(dir);
    CHECK(vault_put(S("https://alpha.test"), S("ann"), S("rQ7!kPz03mWx")));
    CHECK(vault_put(S("https://beta.test"), S("ann"), S("rQ7!kPz03mWx")));
    CHECK(vault_put(S("https://gamma.test"), S("bob"), S("sunshine")));
}

/**
 * Read all pages, light and dark.
 * @return (int)
 */
int main(void) {
    static const char* const pages[] = {"about:newtab",         "about:settings",
                                        "about:history",        "about:history?q=nothing+at+all",
                                        "about:bookmarks",      "about:downloads",
                                        "about:passwords",      "about:import",
                                        "about:version",        "about:welcome",
                                        "about:welcome?step=1", "about:welcome?step=2",
                                        "about:blocked",        "about:lost",
                                        "about:shortcuts",      "about:links",
                                        "about:searches",       "about:privacy",
                                        "about:credits",        "about:crashes",
                                        "about:live",           "about:live?find=javascript:x"};
    char dir[]                       = "/tmp/browser-test-XXXXXX";
    bool busy;
    CHECK(mkdtemp(dir) != NULL);
    app = (App){0};
    CHECK(profile_open(&app.prof, dir, &busy));
    app.b = browser_new(&(BrowserConfig){0});
    page  = page_new(app.b, &(PageHost){.build_page = build}, 900, 700, 1);
    fill(dir);
    live_open();
    for (size_t i = 0; i < ARRAY_LEN(pages); i++)
        for (int dark = 0; dark < 2; dark++)
            read_page(pages[i], dark);
    printf("%d texts, %d hints of fields, %d cannot be read\n", ntexts, nhints, nlow);
    CHECK(!nlow && ntexts > 300 && nhints > 8);
    live_close();
    page_free(page);
    browser_free(app.b);
    app.b = NULL;
    vault_close();
    profile_close(&app.prof);
    secret_free(&secret_stand_in.data);
    CHECK(scratch_free(dir));
    TEST_DONE();
}
