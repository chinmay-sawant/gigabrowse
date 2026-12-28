#include "../../src/shell/pages_priv.h"
#include "../../src/shell/searches.h"
#include "../../src/shell/window_priv.h"
#include "../engine/server.h"
#include "../test.h"
#include "../scratch.h"
#include <unistd.h>

#define XML                                                                                        \
    "<?xml version=\"1.0\"?><OpenSearchDescription "                                               \
    "xmlns=\"http://a9.com/-/spec/opensearch/1.1/\"><ShortName>Cats &amp; Dogs</ShortName>"

static const Route routes[] = {
    {"/linked", "text/html",
     "<title>Linked</title><link rel=search type=application/opensearchdescription+xml "
     "href=/find.xml title=Cats>",
     0, 200, NULL, 0},
    {"/find.xml", "application/opensearchdescription+xml",
     XML
     "<Url type=\"text/html\" template=\"https://cats.example/?q={searchTerms}&amp;n={count?}\"/>"
     "</OpenSearchDescription>",
     0, 200, NULL, 0},
    {"/slow", "text/html",
     "<title>Slow</title><link rel=search type=application/opensearchdescription+xml "
     "href=/late.xml>",
     0, 200, NULL, 0},
    {"/late.xml", "application/opensearchdescription+xml", XML "</OpenSearchDescription>", 3000,
     200, NULL, 0},
    {"/big", "text/html",
     "<title>Big</title><link rel=search type=application/opensearchdescription+xml "
     "href=/big.xml>",
     0, 200, NULL, 0},
    {"/big.xml", "application/opensearchdescription+xml", "@binary", 0, 200, NULL, 0},
    {"/bare", "text/html", "<title>Bare</title><p>nothing", 0, 200, NULL, 0},
    {0}};

static Page* page;

/**
 * Check the result of a script in the page as text.
 * @param js (const char*)
 * @param want (const char*)
 * @return (void)
 */
static void eval(const char* js, const char* want) {
    Buf b = {0};
    page_eval(page, str_c(js), &b);
    CHECK_STR(buf_str(&b), str_c(want));
    buf_free(&b);
}

/**
 * Check what an input stands for.
 * @param in (const char*)
 * @param k (OmniKind)
 * @param url (const char*)
 * @return (void)
 */
static void typed(const char* in, OmniKind k, const char* url) {
    Buf u = {0};
    CHECK(omni_classify(str_c(in), 0, &u) == k);
    CHECK_STR(buf_str(&u), str_c(url));
    buf_free(&u);
}

/**
 * Check that a search cannot be added, and why.
 * @param key (const char*)
 * @param url (const char*)
 * @param why (const char*) a part of the message
 * @return (void)
 */
static void refused(const char* key, const char* url, const char* why) {
    const char* say = NULL;
    const int n     = searches_count();
    CHECK(!searches_put(-1, str_c(key), S("x"), str_c(url), &say) && searches_count() == n);
    CHECK(say && str_find(str_c(say), str_c(why)) >= 0);
}

/**
 * Check keys, words and addresses.
 * @return (void)
 */
static void keys(void) {
    const char* why = NULL;
    CHECK(searches_find(S("YT")) == 0 && searches_find(S("nope")) < 0);
    typed("yt cats & dogs", OMNI_SEARCH,
          "https://www.youtube.com/results?search_query=cats%20%26%20dogs");
    typed("yt", OMNI_SEARCH, "https://duckduckgo.com/?q=yt");
    typed("ytx cats", OMNI_SEARCH, "https://duckduckgo.com/?q=ytx%20cats");
    CHECK(searches_begun(S("y")) < 0 && searches_begun(S("yt")) == 0);
    CHECK(searches_begun(S("wikip")) == 1 && searches_begun(S("openst")) == 3);
    refused("", "https://a.example/?q=%s", "short word");
    refused("a b", "https://a.example/?q=%s", "spaces");
    refused("a.b", "https://a.example/?q=%s", "dots");
    refused("YT", "https://a.example/?q=%s", "Another");
    refused("ab", "https://a.example/?q=", "%s");
    refused("ab", "javascript:%s", "https://");
    refused("ab", "https://%s.example/", "%s");
    CHECK(searches_put(-1, S("ab"), S("A site"), S("https://a.example/s/%s"), &why));
    typed("AB x y", OMNI_SEARCH, "https://a.example/s/x%20y");
}

/**
 * Check the list after a restart, and the engine that is one of them.
 * @param dir (const char*)
 * @return (void)
 */
static void saved(const char* dir) {
    bool busy;
    app.prof.set.engine = nsearch_engines + searches_find(S("ab"));
    SiteSearch s        = searches_take(searches_find(S("osm")));
    searches_drop(&s);
    profile_save_settings(&app.prof);
    profile_close(&app.prof);
    CHECK(profile_open(&app.prof, dir, &busy));
    CHECK(searches_count() == 4 && searches_find(S("osm")) < 0);
    CHECK(app.prof.set.engine == nsearch_engines + searches_find(S("ab")));
    CHECK_STR(str_c(engine_name(app.prof.set.engine)), S("A site"));
    s = searches_take(searches_find(S("ab")));
    CHECK(app.prof.set.engine == 0);
    searches_restore(3, &s);
    CHECK(searches_find(S("ab")) == 3);
}

/**
 * Check what is read from descriptions, good and bad.
 * @return (void)
 */
static void descriptions(void) {
    static const struct {
        const char *xml, *name, *url;
    } all[] = {{XML "<Url type=\"application/json\" template=\"https://no.example/{searchTerms}\"/>"
                    "<Url type='text/html' method='get' template='/find?q={searchTerms}&amp;l=a'>"
                    "</Url></OpenSearchDescription>",
                "Cats & Dogs", "https://site.example/find?q=%s&l=a"},
               {XML "<Url type=\"text/html\" method=\"post\" template=\"https://a.example/\"/>",
                NULL, NULL},
               {XML "<Url type=\"text/html\" template=\"javascript:{searchTerms}\"/>", NULL, NULL},
               {"<html><body>404", NULL, NULL},
               {"", NULL, NULL}};

    Url from;
    CHECK(url_parse(S("https://site.example/x/y"), NULL, &from));
    for (size_t i = 0; i < ARRAY_LEN(all); i++) {
        Buf name = {0}, url = {0};
        const bool ok = searches_read(str_c(all[i].xml), &from, &name, &url);
        CHECK(ok == (all[i].url != NULL));
        if (ok && all[i].url) {
            CHECK_STR(buf_str(&name), str_c(all[i].name));
            CHECK_STR(buf_str(&url), str_c(all[i].url));
        }
        buf_free(&name);
        buf_free(&url);
    }
    for (size_t cut = 0; cut < sizeof XML; cut += 3) {
        Buf name = {0}, url = {0};
        searches_read(str_n(all[0].xml, cut), &from, &name, &url);
        buf_free(&name);
        buf_free(&url);
    }
    url_free(&from);
}

/**
 * Check that a template of brackets that never close takes no time, and that a name may be empty.
 * @return (void)
 */
static void hostile(void) {
    Url from;
    Buf xml = {0}, name = {0}, url = {0};
    CHECK(url_parse(S("https://site.example/"), NULL, &from));
    buf_puts(&xml, S("<?xml version=\"1.0\"?><a><ShortName/><Url type=\"text/html\" template=\""));
    for (int i = 0; i < 250000; i++)
        buf_putc(&xml, '{');
    buf_puts(&xml, S("\"/></a>"));
    const f64 t0 = cpu_ms();
    CHECK(!searches_read(buf_str(&xml), &from, &name, &url) && !name.n);
    CHECK(cpu_ms() - t0 < 1000);
    buf_free(&xml);
    buf_free(&name);
    buf_free(&url);
    url_free(&from);
}

/**
 * Let the browser work for a while, or until a search with a key is there.
 * @param key (Str)
 * @return (bool) it is
 */
static bool wait_for(Str key) {
    for (f64 end = now_ms() + 15000; now_ms() < end && searches_find(key) < 0; usleep(1000))
        app_pump(1);
    return searches_find(key) >= 0;
}

/**
 * Show a page of the server in the active tab.
 * @param path (const char*)
 * @return (void)
 */
static void visit(const char* path) {
    char url[100];
    snprintf(url, sizeof url, "http://127.0.0.1:%d%s", srv_port, path);
    win_navigate(app_front(), str_c(url));
    page_run(win_tab(app_front())->page, 5000);
}

/**
 * Check how the search of a site is left, and that an engine can be named like a site.
 * @param w (Win*) searching one, with words typed
 * @return (void)
 */
static void left_by(Win* w) {
    win_edit(w, "cancelOperation");
    CHECK(!w->searching && w->focus == FOCUS_ADDR);
    CHECK_STR(buf_str(&addr_field(w)->text), S("otters"));
    field_set(addr_field(w), S(""), false);
    win_insert_text(w, S("Goog"));
    win_edit(w, "insertTab");
    CHECK(w->searching == 2);
    win_insert_text(w, S("a"));
    win_edit(w, "deleteBackward");
    CHECK(w->searching == 2 && !addr_field(w)->text.n);
    win_edit(w, "insertNewline");
    CHECK(w->searching == 2 && w->focus == FOCUS_ADDR);
    win_edit(w, "deleteBackward");
    CHECK(!w->searching);
    win_insert_text(w, S("Goog"));
    win_edit(w, "insertTab");
    win_focus(w, FOCUS_PAGE);
    CHECK(!w->searching && str_find(buf_str(&addr_field(w)->text), S("127.0.0.1")) >= 0);
}

/**
 * Check that a description is fetched when it is asked for and not before, and that Tab after a key
 * goes on to the words.
 * @return (void)
 */
static void of_a_page(void) {
    Win* w = app_front();
    bool on;
    visit("/bare");
    CHECK(!win_command_enabled(w, CMD_SEARCH_ADD, &on));
    visit("/linked");
    CHECK(win_command_enabled(w, CMD_SEARCH_ADD, &on));
    const int before = srv_hits;
    for (f64 end = now_ms() + 300; now_ms() < end; usleep(1000))
        app_pump(1);
    CHECK(srv_hits == before);
    win_command(w, CMD_SEARCH_ADD);
    CHECK(wait_for(S("127")));
    const SiteSearch* s = searches_at(searches_find(S("127")));
    CHECK(srv_hits == before + 1);
    if (s) {
        CHECK_STR(str_c(s->name), S("Cats & Dogs"));
        CHECK_STR(str_c(s->url), S("https://cats.example/?q=%s&n="));
    }
    win_command(w, CMD_LOCATION);
    win_insert_text(w, S("wiki"));
    CHECK(w->omni.n > 1 && w->omni.s[1].kind == SUG_SITE);
    win_edit(w, "insertTab");
    CHECK(w->searching == nsearch_engines + searches_find(S("wiki")) + 1);
    CHECK(!addr_field(w)->text.n && !w->omni.n);
    win_insert_text(w, S("otters"));
    CHECK_STR(buf_str(&addr_field(w)->text), S("otters"));
    CHECK(w->omni.n == 1 && w->omni.s[0].kind == SUG_SITE);
    CHECK(str_find(str_c(w->omni.s[0].url), S("wikipedia.org")) >= 0);
    left_by(w);
}

/**
 * Check descriptions that come late or are too long: neither stands in the way of the next, and a
 * private window that closes takes its own along.
 * @return (void)
 */
static void unfinished(void) {
    Win* w      = app_front();
    const int n = searches_count();
    visit("/big");
    free(w->toast.text);
    w->toast.text = NULL;
    win_command(w, CMD_SEARCH_ADD);
    for (f64 end = now_ms() + 15000; now_ms() < end && !w->toast.text; usleep(1000))
        app_pump(1);
    CHECK(w->toast.text && str_find(str_c(w->toast.text), S("did not say")) >= 0);
    CHECK(private_window(S("about:blank")) != NULL);
    app_enter(app_private());
    CHECK(app.prof.incognito);
    visit("/slow");
    win_command(app_front(), CMD_SEARCH_ADD);
    for (int i = 0; i < 50; i++, usleep(1000))
        app_pump(1);
    private_end();
    app_enter(app_home());
    visit("/linked");
    win_command(app_front(), CMD_SEARCH_ADD);
    for (f64 end = now_ms() + 3500; now_ms() < end; usleep(1000))
        app_pump(1);
    CHECK(searches_count() == n);
}

/**
 * Click the first element of the page that a selector finds.
 * @param sel (const char*)
 * @return (void)
 */
static void click(const char* sel) {
    Buf b = {0};
    buf_printf(&b, "void document.querySelector('%s').click()%c", sel, 0);
    eval(b.p, "undefined");
    buf_free(&b);
    page_run(page, 1000);
}

/**
 * Check the page that lists them.
 * @return (void)
 */
static void listed(void) {
    static const char names[] =
        "[...document.querySelectorAll('.row .name')].map(e=>e.textContent).join('|')";
    win_navigate(app_front(), S("about:searches"));
    page = win_tab(app_front())->page;
    page_run(page, 3000);
    eval(names, "YouTube|Wikipedia|GitHub|A site|Cats & Dogs");
    click(".row:nth-child(4) [data-do=del]");
    eval(names, "YouTube|Wikipedia|GitHub|Cats & Dogs");
    CHECK(searches_find(S("ab")) < 0);
    click("#toast button");
    eval(names, "YouTube|Wikipedia|GitHub|A site|Cats & Dogs");
    CHECK(searches_find(S("ab")) == 3);
}

/**
 * Check that Undo leaves the engine alone when another search has the key by now.
 * @return (void)
 */
static void undone_too_late(void) {
    const char* why     = NULL;
    const int i         = searches_find(S("ab"));
    app.prof.set.engine = nsearch_engines + i;
    click(".row:nth-child(4) [data-do=del]");
    CHECK(i == 3 && app.prof.set.engine == 0);
    CHECK(searches_put(-1, S("ab"), S("New"), S("https://n.example/%s"), &why));
    click("#toast button");
    CHECK(app.prof.set.engine == 0);
    CHECK_STR(str_c(searches_at(searches_find(S("ab")))->name), S("New"));
}

/**
 * Test the searches with a profile and a server of their own.
 * @return (int)
 */
int main(void) {
    alarm(240);
    char dir[] = "/tmp/cbseaXXXXXX";
    bool busy;
    if (!mkdtemp(dir))
        return 1;
    setenv("HOME", dir, 1);
    Buf long_one = {0};
    for (int i = 0; i < 400000; i++)
        buf_putc(&long_one, ' ');
    srv_binary = buf_str(&long_one);
    srv_start(routes);
    CHECK(app_init(dir, false, &busy));
    keys();
    saved(dir);
    descriptions();
    hostile();
    app_open_initial((const Str[]){S("about:blank")}, 1);
    of_a_page();
    unfinished();
    listed();
    undone_too_late();
    app_free();
    buf_free(&long_one);
    CHECK(scratch_free(dir));
    TEST_DONE();
}
