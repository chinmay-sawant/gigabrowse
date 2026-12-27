#define TEST_HAS_SHEETS
#include "../../src/shell/window_priv.h"
#include <stdio.h>

static struct {
    int asked, answer;
    char head[200], text[600];
    const char* item;
    bool there, checked, off;
} user;

/**
 * Stand in for plat_dialog: note the question.
 * @param w (Win*)
 * @param kind (int)
 * @param head (const char*)
 * @param msg (Str)
 * @param deflt (Str)
 * @param out (Buf*)
 * @param suppress (bool*)
 * @return (int)
 */
static int ask(Win* w, int kind, const char* head, Str msg, Str deflt, Buf* out, bool* suppress) {
    user.asked++;
    snprintf(user.head, sizeof user.head, "%s", head);
    snprintf(user.text, sizeof user.text, STR_FMT, STR_ARG(msg));
    return user.answer;
}

/**
 * Stand in for plat_menu: choose the item that is wanted and note how it looked.
 * @param w (Win*)
 * @param x (f32)
 * @param y (f32)
 * @param it (const MenuItem*)
 * @param n (int)
 * @return (int) 0 when it is not there
 */
static int answer_menu(Win* w, f32 x, f32 y, const MenuItem* it, int n) {
    int id     = 0;
    user.there = user.checked = user.off = false;
    for (int i = 0; i < n; i++)
        if (it[i].title && user.item && !strcmp(it[i].title, user.item)) {
            user.there   = true;
            user.checked = it[i].checked;
            user.off     = it[i].disabled;
            id           = it[i].disabled ? 0 : it[i].id;
        }
    return id;
}

#define plat_dialog ask
#define plat_menu answer_menu
#include "../../src/shell/jars.c"
#undef GONE
#include "../../src/shell/spacepage.c"
#include "../../src/shell/tabs.c"
#undef plat_dialog
#undef plat_menu
#include "../engine/server.h"
#include "../test.h"
#include "../scratch.h"
#include <sys/stat.h>
#include <unistd.h>

#define Q(s) "\xE2\x80\x9C" s "\xE2\x80\x9D"

#define SAY "document.title = [localStorage.theme || '-', document.cookie || '-'].join(' ')"
#define PAGE(script) "<title>...</title><body><script>" script ";" SAY "</script>"

static const Route routes[] = {
    {"/anna", "text/html",
     PAGE("localStorage.theme='dark';document.cookie='who=anna;max-age=9999'"), 0, 0, NULL, 0},
    {"/bob", "text/html", PAGE("localStorage.theme='light';document.cookie='who=bob;max-age=9999'"),
     0, 0, NULL, 0},
    {"/who", "text/html", PAGE(""), 0, 0, NULL, 0},
    {"/out", "text/html", PAGE("document.cookie='who=;max-age=0'"), 0, 0, NULL, 0},
    {"/file", "text/plain", "@cookies", 0, 0, NULL, 0},
    {.path = NULL},
};

/**
 * Let the App run until the page of a tab says something, or for 20 seconds.
 * @param t (Tab*)
 * @param title (const char*) what it is to say
 * @return (bool)
 */
static bool says(Tab* t, const char* title) {
    Str got = {0};
    for (f64 end = now_ms() + 20000; now_ms() < end;) {
        apps_pump(5);
        got = t->page && !t->loading ? page_title(t->page) : S("");
        if (str_eq(got, str_c(title)))
            return true;
        usleep(2000);
    }
    fprintf(stderr, "got " STR_FMT ", want %s\n", STR_ARG(got), title);
    return false;
}

/**
 * Go to a page of the server in the active tab, and wait until it says something.
 * @param w (Win*)
 * @param path (const char*)
 * @param title (const char*)
 * @return (bool)
 */
static bool go(Win* w, const char* path, const char* title) {
    static int n;
    char u[64];
    snprintf(u, sizeof u, "http://localhost:%d%s?%d", srv_port, path, ++n);
    win_navigate(w, str_c(u));
    for (int i = 0; i < 4000 && strcmp(win_tab(w)->url, u); i++) {
        apps_pump(5);
        usleep(2000);
    }
    return says(win_tab(w), title);
}

/**
 * Let the App run for a while.
 * @param ms (int)
 * @return (void)
 */
static void run_for(int ms) {
    for (f64 end = now_ms() + ms; now_ms() < end;) {
        apps_pump(5);
        usleep(1000);
    }
}

/**
 * Send the form of about:space, as its button does.
 * @param w (Win*)
 * @param fields (const char*) the query without the nonce
 * @return (void)
 */
static void send_space(Win* w, const char* fields) {
    run_for(60);
    Element* form = NULL;
    Document* d   = page_document(w->peek->page);
    for (Node* n = &d->n; n && !form; n = node_next(n, &d->n))
        if (el_is(n, T_form))
            form = (Element*)n;
    CHECK(form != NULL);
    Str t = form ? el_get(el_first_child(&form->n), A_value) : S("");
    Buf u = {0};
    buf_printf(&u, "about:space?t=" STR_FMT "&%s", STR_ARG(t), fields);
    win_navigate(w, buf_str(&u));
    buf_free(&u);
    run_for(60);
}

/**
 * Choose an item in the menu of a space.
 * @param w (Win*)
 * @param i (int)
 * @param item (const char*)
 * @param answer (int) to the question that follows
 * @return (void)
 */
static void choose(Win* w, int i, const char* item, int answer) {
    user.item   = item;
    user.answer = answer;
    user.asked  = 0;
    space_menu(w, i, 0, 0);
    run_for(20);
}

/**
 * Tell whether the profile has a folder for a set of sign-ins.
 * @param id (int)
 * @return (bool)
 */
static bool on_disk(int id) {
    Buf b   = {0};
    bool is = !access(folder_of(&b, "", id), F_OK);
    buf_free(&b);
    return is;
}

/**
 * Test making a space with sign-ins of its own, and that nothing crosses.
 * @param w (Win*)
 * @return (void)
 */
static void test_two_people(Win* w) {
    CHECK(go(w, "/anna", "dark who=anna"));
    win_command(w, CMD_SPACE_NEW);
    CHECK(w->peek && str_eq(str_c(w->peek->url), S("about:space")) && space_count() == 1);
    send_space(w, "name=+Work+&icon=:work&emoji=&color=4&blend=5&jar=-1");
    CHECK(!w->peek && space_count() == 2 && w->space == 1);
    const Space* s = app.prof.set.spaces.p;
    CHECK(!strcmp(s[0].name, "Home") && s[0].jar == 0 && !strcmp(s[1].name, "Work"));
    CHECK(s[1].jar == 1 && s[1].color == 4 && s[1].color2 == 5 && !strcmp(s[1].icon, ":work"));
    CHECK(go(w, "/who", "- -"));
    CHECK(tab_browser(win_tab(w)) != app.b && win_tab(w)->jar == 1);
    CHECK(go(w, "/bob", "light who=bob"));
    space_select(w, 0);
    CHECK(go(w, "/who", "dark who=anna"));
    CHECK(go(w, "/out", "dark -"));
    space_select(w, 1);
    CHECK(go(w, "/who", "light who=bob"));
}

/**
 * Test that signing out of a site and letting others follow the user there are for the sign-ins of
 * the page in front, and that the setting for all sites reaches every browser.
 * @param w (Win*) with the second space on show, both on the same site
 * @return (void)
 */
static void test_one_of_two(Win* w) {
    CHECK(follow_barred(win_tab(w)));
    follow_set_site(win_tab(w), false);
    CHECK(!follow_barred(win_tab(w)));
    space_select(w, 0);
    CHECK(follow_barred(win_tab(w)));
    site_sign_out(w, S("localhost"));
    CHECK(go(w, "/who", "- -"));
    CHECK(go(w, "/anna", "dark who=anna") && go(w, "/out", "dark -"));
    app.prof.set.no_follow = false;
    follow_apply();
    CHECK(!follow_barred(win_tab(w)));
    app.prof.set.no_follow = true;
    follow_apply();
    CHECK(follow_barred(win_tab(w)));
    space_select(w, 1);
    follow_set_site(win_tab(w), true);
    CHECK(go(w, "/who", "light who=bob"));
}

/**
 * Check the sign-ins that the form about a space offers, in their order.
 * @param w (Win*)
 * @param i (int) the space
 * @param want (const char*) their numbers, and "!" after the one that is chosen
 * @return (bool)
 */
static bool form_offers(Win* w, int i, const char* want) {
    choose(w, i, "Edit Space\xE2\x80\xA6", 0);
    run_for(100);
    Buf got = {0};
    if (w->peek && w->peek->page)
        page_eval(w->peek->page,
                  S("[...document.querySelectorAll('[name=jar]')].map(e => e.value + (e.checked ? "
                    "'!' : '')).join(' ')"),
                  &got);
    bool ok = str_eq(buf_str(&got), str_c(want));
    if (!ok)
        fprintf(stderr, "form: %.*s, want %s\n", (int)got.n, got.p, want);
    buf_free(&got);
    if (w->peek)
        peek_close(w);
    run_for(50);
    return ok;
}

/**
 * Test what the menu of a space says and does about sign-ins.
 * @param w (Win*) the second of its spaces is alone with its sign-ins, and has one page
 * @return (void)
 */
static void test_menu(Win* w) {
    choose(w, 1, "Sign-ins of Its Own", 0);
    CHECK(user.there && user.checked && !user.asked);
    CHECK(form_offers(w, 0, "1 0!"));
    CHECK(form_offers(w, 1, "0 1!"));
    choose(w, 1, "Same Sign-ins as " Q("Home"), 0);
    CHECK(user.there && !user.checked && user.asked == 1 && space_jar(1) == 1);
    CHECK(strstr(user.text, "open page loads again") && strstr(user.text, "are erased"));
    CHECK(on_disk(1));
    choose(w, 1, "Same Sign-ins as " Q("Home"), 1);
    CHECK(space_jar(1) == 0 && says(win_tab(w), "dark -"));
    CHECK(form_offers(w, 0, "0! -1") && form_offers(w, 1, "0! -1"));
    CHECK(strstr(w->toast.text, "loads again") && strstr(w->toast.text, Q("Work")));
    CHECK(!on_disk(1) && !app.jars.n);
    choose(w, 1, "Sign-ins of Its Own", 1);
    CHECK(space_jar(1) == 2 && says(win_tab(w), "- -"));
    CHECK(!strstr(user.text, "are erased"));
    choose(w, 0, "Same Sign-ins as " Q("Work"), 0);
    CHECK(user.there && strstr(user.text, "are erased"));
}

/**
 * Test that a tab which moves to a space loads again there, and says so.
 * @param w (Win*)
 * @return (void)
 */
static void test_move(Win* w) {
    CHECK(go(w, "/bob", "light who=bob"));
    space_select(w, 0);
    CHECK(go(w, "/anna", "dark who=anna"));
    char u[64];
    snprintf(u, sizeof u, "http://localhost:%d/who", srv_port);
    Tab* t = win_open(w, str_c(u), true, -1);
    CHECK(says(t, "dark who=anna"));
    tab_set_space(t, 1);
    win_select(w, tabs_find(w, t));
    CHECK(t->jar == 0);
    run_for(20);
    CHECK(t->jar == 2 && says(t, "light who=bob") && strstr(w->toast.text, "loads again"));
    win_close_tab(w, tabs_find(w, t));
    run_for(20);
}

/**
 * Test spaces that share sign-ins of their own, clearing them, and removing spaces.
 * @param w (Win*)
 * @return (void)
 */
static void test_share(Win* w) {
    win_command(w, CMD_SPACE_NEW);
    send_space(w, "name=&icon=&emoji=%F0%9F%8D%95x&color=99&blend=-3&jar=2");
    CHECK(space_count() == 3 && w->space == 2 && space_jar(2) == 2);
    const Space* s = &app.prof.set.spaces.p[2];
    CHECK(!strcmp(s->name, "Space 3") && !strcmp(s->icon, "\xF0\x9F\x8D\x95"));
    CHECK(s->color == SPACE_COLORS - 1 && !s->color2);
    CHECK(go(w, "/who", "light who=bob"));
    choose(w, 2, "Remove Space, Keep Its Tabs", 0);
    CHECK(user.there && !user.asked && space_count() == 2 && jar_used(2) && on_disk(2));
    user.answer = 1;
    user.asked  = 0;
    space_select(w, 1);
    win_command(w, CMD_CLEAR_SPACE);
    CHECK(user.asked == 1 && strstr(user.head, Q("Work")));
    run_for(20);
    CHECK(go(w, "/who", "- -"));
    space_select(w, 0);
    CHECK(go(w, "/who", "dark who=anna"));
}

/**
 * Test changing a space on its page, and that the page is wary of what it is told.
 * @param w (Win*)
 * @return (void)
 */
static void test_edit(Win* w) {
    choose(w, 1, "Edit Space\xE2\x80\xA6", 0);
    CHECK(w->peek != NULL);
    send_space(w, "at=1&was=Work&name=Play&icon=:game&emoji=&color=2&blend=0&jar=2");
    const Space* s = &app.prof.set.spaces.p[1];
    CHECK(!w->peek && !strcmp(s->name, "Play") && !strcmp(s->icon, ":game") && s->color == 2);
    CHECK(!user.asked && s->jar == 2);
    win_command(w, CMD_SPACE_NEW);
    send_space(w, "at=1&was=Work&name=Gone&jar=0");
    CHECK(!strcmp(s->name, "Play") && s->jar == 2 && strstr(w->toast.text, "nothing was saved"));
    win_open(w, S("about:space?t=0123456789abcdef0123456789abcdef&name=Evil&jar=0"), true, -1);
    run_for(60);
    CHECK(space_count() == 2);
    win_close_tab(w, w->active);
}

/**
 * Test that a long name is cut between two characters, and what about:locked says when nothing is.
 * @param w (Win*)
 * @return (void)
 */
static void test_words(Win* w) {
    Buf q = {0};
    choose(w, 1, "Edit Space\xE2\x80\xA6", 0);
    buf_puts(&q, S("at=1&was=Play&icon=:game&emoji=&color=2&blend=0&jar=2&name=a"));
    for (int i = 0; i < 100; i++)
        buf_puts(&q, S("%C3%A9"));
    buf_putc(&q, 0);
    send_space(w, q.p);
    buf_free(&q);
    Str name = space_name(1);
    CHECK(name.n == 159 && str_ends(name, S("\xC3\xA9")));
    win_open(w, S("about:locked"), true, -1);
    CHECK(says(win_tab(w), "Nothing is locked here"));
    win_close_tab(w, w->active);
}

/**
 * Make a folder of the profile as an interrupted run leaves it.
 * @param prefix (const char*)
 * @param id (int)
 * @return (void)
 */
static void folder_left(const char* prefix, int id) {
    Buf b = {0};
    CHECK(os_make_dir(folder_of(&b, prefix, id)));
    buf_free(&b);
}

/**
 * Put a download of the second space that was cut off in the list.
 * @param dir (const char*)
 * @return (void)
 */
static void cut_off(const char* dir) {
    char path[96];
    Download* d = xcalloc(1, sizeof *d);
    snprintf(path, sizeof path, "%s/cut.bin.download", dir);
    CHECK(file_write(path, S("abc")));
    d->part  = str_dupz(str_c(path));
    d->path  = str_dupz(str_sub(str_c(path), 0, strlen(path) - strlen(".download")));
    d->url   = str_dupz(S("http://localhost:1/cut.bin"));
    d->tag   = str_dupz(S("\"v1\""));
    d->got   = 3;
    d->total = 9;
    d->when  = wall_ms();
    d->state = DL_STOPPED;
    d->fd    = -1;
    d->jar   = 2;
    vec_push(&app.prof.dls, d);
    profile_save_downloads(&app.prof);
}

/**
 * Test a download with sign-ins that no page has, and that what is erased stays erased when the
 * program ends before it is.
 * @param dir (const char*)
 * @return (void)
 */
static void test_no_page(const char* dir) {
    char url[64], path[96], got[32] = {0};
    snprintf(url, sizeof url, "http://localhost:%d/file", srv_port);
    snprintf(path, sizeof path, "%s/file.txt", dir);
    app_download(77, str_c(url), S(""), path);
    const Download* d = vec_last(&app.prof.dls);
    for (f64 end = now_ms() + 20000; now_ms() < end && d->state == DL_ACTIVE;)
        run_for(5);
    CHECK(d->state == DL_DONE && !has_page(77) && jar_open(77));
    FILE* f = fopen(path, "r");
    CHECK(f && fread(got, 1, sizeof got - 1, f) == 0 && !*got);
    if (f)
        fclose(f);
    CHECK(jar_erase(77) && !jar_open(77));
    cut_off(dir);

    folder_left("", 90);
    folder_left("gone-", 90);
    folder_left("gone-", 2);
    jars_begin();
    CHECK(!on_disk(90) && on_disk(2));

    Buf push  = {0};
    int spare = jar_new();
    folder_left("", spare);
    buf_printf(&push, "%s/signins/%d/pushed", app.prof.dir, spare);
    buf_putc(&push, 0);
    CHECK(file_write(push.p, S("0\n")));
    jars_listen();
    CHECK(!jar_open(spare));
    int was                      = app.prof.set.spaces.p[0].jar;
    app.prof.set.spaces.p[0].jar = spare;
    jars_listen();
    CHECK(jar_open(spare));
    app.prof.set.spaces.p[0].jar = was;
    CHECK(jar_erase(spare) && !jar_open(spare));
    buf_free(&push);

    CHECK(jar_browser(88) != app.b);
    folder_left("", 88);
    app.in_page++;
    CHECK(jar_erase(88) && on_disk(88));
    app.in_page--;
}

/**
 * Test what becomes of what is given as an icon.
 * @return (void)
 */
static void test_icons(void) {
    static const char* const in[][2] = {{" :heart ", ":heart"},
                                        {":nothing", ""},
                                        {"", ""},
                                        {"  ", ""},
                                        {"\x01", ""},
                                        {"Work", "W"},
                                        {"\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x94\xACx",
                                         "\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x94\xAC"}};
    char out[SPACE_ICON];
    for (size_t i = 0; i < ARRAY_LEN(in); i++) {
        look_clean(str_c(in[i][0]), out);
        CHECK(!strcmp(out, in[i][1]));
    }
    for (int i = 0; i < SPACE_DRAWN; i++)
        CHECK(look_drawn(look_name(i)) != IC__N && ui_icon_path(look_drawn(look_name(i))).n);
    Buf many = {0};
    buf_puts(&many, S("e"));
    for (int i = 0; i < 60; i++)
        buf_puts(&many, S("\xCC\x81"));
    look_clean(buf_str(&many), out);
    CHECK(!*out);
    buf_free(&many);
}

/**
 * Test what is still so in another run, and that removing a space takes its sign-ins with it.
 * @param dir (const char*)
 * @return (void)
 */
static void test_restart(const char* dir) {
    Win* w = app.wins.p[0];
    space_select(w, 1);
    CHECK(go(w, "/bob", "light who=bob"));
    Buf got = {0};
    page_eval(win_tab(w)->page, S("document.cookie = 'visit=1'; document.cookie"), &got);
    CHECK_STR(buf_str(&got), S("who=bob; visit=1"));
    buf_free(&got);
    app_save_session();
    app_free();
    CHECK(!app.jars.n);
    bool busy;
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    CHECK(app.wins.n == 1 && space_count() == 2 && space_jar(1) == 2);
    CHECK(!on_disk(88) && app.prof.dls.n == 2 && app.prof.dls.p[0]->jar == 77);
    CHECK(app.prof.dls.p[1]->jar == 2 && app.prof.dls.p[1]->state == DL_STOPPED);
    CHECK(!strcmp(space_icon(1), ":game"));
    w = app.wins.p[0];

    CHECK(w->space == 1 && go(w, "/who", "light who=bob; visit=1"));
    space_select(w, 0);
    CHECK(go(w, "/who", "dark who=anna"));
    choose(w, 1, "Remove Space, Keep Its Tabs", 0);
    CHECK(user.asked == 1 && strstr(user.head, "sign-ins") && space_count() == 2);
    choose(w, 1, "Remove Space, Keep Its Tabs", 1);
    run_for(200);
    CHECK(space_count() == 1 && !on_disk(2) && !app.jars.n);
    for (size_t i = 0; i < w->tabs.n; i++)
        CHECK(w->tabs.p[i]->jar == 0);
    CHECK(go(w, "/who", "dark who=anna"));
}

/**
 * Run every test on one profile.
 * @return (int)
 */
int main(void) {
    char dir[] = "/tmp/spaces_test_XXXXXX";
    CHECK(mkdtemp(dir) != NULL && !setenv("HOME", dir, 1));
    srv_start(routes);
    bool busy;
    CHECK(app_init(dir, false, &busy));
    app_open_initial(NULL, 0);
    CHECK(app.wins.n == 1 && space_count() == 1);
    Win* w = app.wins.p[0];
    test_two_people(w);
    test_one_of_two(w);
    test_menu(w);
    test_move(w);
    test_share(w);
    test_edit(w);
    test_icons();
    test_words(w);
    test_no_page(dir);
    test_restart(dir);
    app_free();
    CHECK(scratch_free(dir));
    TEST_DONE();
}
