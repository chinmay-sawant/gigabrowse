#include "../../src/shell/access.h"
#include "../../src/shell/danger.h"
#include "../../src/shell/shell.h"
#include "../engine/server.h"
#include "../scratch.h"
#include "../test.h"
#include <errno.h>
#ifdef __APPLE__
#include <sys/xattr.h>
#endif
#ifndef _WIN32
#include <signal.h>
#include <sys/resource.h>
#include <unistd.h>
#endif

#define HELLO "<!doctype html><title>hello</title>"

#define TEN "aaaaaaaaaa"
#define LONG TEN TEN TEN TEN TEN TEN TEN TEN TEN TEN TEN TEN TEN TEN TEN TEN TEN "aa"

static const Route routes[] = {
    {"/tool", "application/octet-stream", "#!/bin/sh\necho", 0, 200,
     "Content-Disposition: attachment; filename=\"photo.jpg\"\r\n", 0},
    {"/long", "application/octet-stream", "echo", 0, 200,
     "Content-Disposition: attachment; filename=\"invoice.pdf                .command\"\r\n", 0},
    {"/mark", "application/octet-stream", "echo", 0, 200,
     "Content-Disposition: attachment; filename*=utf-8''run.command%E2%80%8E\r\n", 0},
    {"/turned", "application/octet-stream", "words", 0, 200,
     "Content-Disposition: attachment; filename*=utf-8''"
     "a%D8%9Cb%E2%80%A8c%E2%80%A9d%E2%80%AEe%E2%81%A7f.txt\r\n",
     0},
    {"/filled", "application/octet-stream", "words", 0, 200,
     "Content-Disposition: attachment; filename*=utf-8''"
     "a%E3%85%A4%E3%85%A4%E2%81%A0%E1%85%A0%EF%BB%BF%E2%80%AFb.txt\r\n",
     0},
    {"/control", "application/octet-stream", "echo", 0, 200,
     "Content-Disposition: attachment; filename*=utf-8''run.comm%01and\r\n", 0},
    {"/cut", "application/octet-stream", "echo", 0, 200,
     "Content-Disposition: attachment; filename=\"" LONG ".command" LONG "\"\r\n", 0},
    {"/away", "text/plain", "", 0, 302, "Location: /tool\r\n", 0},
    {"/text", "text/plain", "words", 0, 200, NULL, 0},
    {"/notes.txt", "text/plain", "words", 0, 200,
     "Content-Disposition: attachment; filename=\"notes.txt\"\r\n", 0},
    {"/plan.txt", "text/plain", "words", 0, 200,
     "Content-Disposition: attachment; filename=\"Plan.txt\"\r\n", 0},
    {"/export", "Application/PDF; x=y", "%PDF-", 0, 200, "Content-Disposition: attachment\r\n", 0},
    {0}};

/**
 * Let the browser work until its last download has ended.
 * @return (Download*)
 */
static Download* last(void) {
    f64 end     = now_ms() + 20000;
    Download* d = vec_last(&app.prof.dls);
    while (now_ms() < end && d->state == DL_ACTIVE) {
        app_pump(1);
        os_sleep(1);
    }
    return d;
}

/**
 * Download a file of the server.
 * @param path (const char*)
 * @param origin (Str) who asks
 * @return (Download*) when it has ended
 */
static Download* get(const char* path, Str origin) {
    Buf b = {0};
    buf_printf(&b, "http://127.0.0.1:%d%s", srv_port, path);
    app_download_from(0, buf_str(&b), S(""), NULL, origin, S(""));
    buf_free(&b);
    return last();
}

/**
 * Check what macOS reads on a file; other systems keep that in other ways, or not at all.
 * @param path (const char*)
 * @param name (const char*)
 * @param must (const char*) that it must hold
 * @return (void)
 */
static void marked(const char* path, const char* name, const char* must) {
#ifdef __APPLE__
    char v[600];
    ssize_t n = getxattr(path, name, v, sizeof v, 0, XATTR_NOFOLLOW);
    CHECK(n > 0 && str_find(str_n(v, (size_t)MAX(n, 0)), str_c(must)) >= 0);
#endif
}

/**
 * Check that a server which repeats the name in the address does not get the name of a second file.
 * @return (void)
 */
static void same_name(void) {
    CHECK(str_ends(str_c(get("/notes.txt", S(""))->path), S("/notes.txt")));
    CHECK(str_ends(str_c(get("/notes.txt", S(""))->path), S("/notes (2).txt")));
    CHECK(str_ends(str_c(get("/notes.txt", S(""))->path), S("/notes (3).txt")));
    CHECK(str_ends(str_c(get("/plan.txt", S(""))->path), S("/Plan.txt")));
    while (app.prof.dls.n)
        download_free(vec_pop(&app.prof.dls));
}

/**
 * Check what waits, in the panel and in words, and that the buttons do what they say.
 * @param home (const char*)
 * @return (void)
 */
static void waiting(const char* home) {
    Win* w = app_front();
    char p[900];
    w->dl_open  = false;
    Download* d = get("/away", S(""));
    snprintf(p, sizeof p, "%s/Downloads/photo.jpg", home);
    CHECK(d->state == DL_HELD && w->dl_open && dl_waiting() == 1);
    CHECK_STR(str_c(d->path), str_c(p));
    CHECK(!os_exists(d->path) && os_exists(d->part));
    CHECK(d->verdict.kind == FK_SCRIPT && d->verdict.trick == TRICK_CONTENT);
    marked(d->part, "com.apple.quarantine", ";" APP_NAME ";");
    marked(d->part, "com.apple.metadata:kMDItemWhereFroms", "/tool");
    CHECK(app.said && str_find(str_c(app.said), S("Script from 127.0.0.1")) >= 0);

    chrome_layout(w);
    const HitId row = {H_DL_ROW, 0}, keep = {H_DL_KEEP, 0}, del = {H_DL_DELETE, 0};
    Rect k = dl_rect(w, keep), x = dl_rect(w, del), all = dl_rect(w, row), dlp = w->g.dlp;
    CHECK(!rect_empty(k) && !rect_empty(x) && rect_empty(dl_rect(w, (HitId){H_DL_ACTION, 0})));
    CHECK(all.y + all.h <= dlp.y + dlp.h && k.y + k.h <= all.y + all.h && x.x + x.w <= k.x);
    CHECK(chrome_hit(w, k.x + 3, k.y + 3).kind == H_DL_KEEP);
    CHECK(chrome_hit(w, x.x + 3, x.y + 3).kind == H_DL_DELETE);
    CHECK(chrome_hit(w, all.x + all.w - 9, all.y + 20).kind == H_DL_ROW);
    Buf b = {0};
    ax_name(w, row, &b);
    CHECK_STR(buf_str(&b), S("photo.jpg. Script from 127.0.0.1. It is not what its name says. "
                             "Keep or delete it?"));
    b.n = 0;
    ax_name(w, keep, &b);
    CHECK_STR(buf_str(&b), S("Keep photo.jpg"));
    buf_free(&b);

    win_press(w, row);
    CHECK(d->state == DL_HELD);
    pressed_at = w->dl_came + 100;
    win_press(w, keep);
    CHECK(d->state == DL_HELD);
    pressed_at = 0;
    file_write(p, S("another"));
    win_press(w, keep);
    CHECK(d->state == DL_DONE && !dl_waiting() && os_exists(d->path));
    CHECK(str_ends(str_c(d->path), S("/photo (2).jpg")) && !os_exists(d->part));
    marked(d->path, "com.apple.quarantine", ";" APP_NAME ";");

    d = get("/long", S(""));
    CHECK(d->state == DL_HELD && d->verdict.trick == TRICK_NAME);
    CHECK(str_ends(str_c(d->path), S("/invoice.pdf .command")));
    char* part = str_dupz(str_c(d->part));
    win_press(w, (HitId){H_DL_DELETE, 1});
    CHECK(app.prof.dls.n == 1 && !os_exists(part));
    free(part);
}

/**
 * Check that nothing in a name turns the direction of what follows, or is a gap that cannot be told
 * from the end of it.
 * @return (void)
 */
static void unseen_characters(void) {
    CHECK(str_ends(str_c(get("/turned", S(""))->path), S("/abcdef.txt")));
    CHECK(str_ends(str_c(get("/filled", S(""))->path), S("/a b.txt")));
    while (app.prof.dls.n)
        download_free(vec_pop(&app.prof.dls));
}

/**
 * Check that a file is judged by the name it gets, too: what is taken out of the name that was sent
 * can make the end of it one that runs.
 * @return (void)
 */
static void name_it_gets(void) {
    static const char* const paths[] = {"/mark", "/control", "/cut"};
    for (size_t i = 0; i < ARRAY_LEN(paths); i++) {
        Download* d = get(paths[i], S(""));
        CHECK(str_ends(str_c(d->path), S(".command")));
        CHECK(d->state == DL_HELD && d->verdict.kind == FK_SCRIPT);
        app_download_delete(d);
    }
}

/**
 * Check that the keyboard stays in the panel when a file was kept or deleted.
 * @return (void)
 */
static void by_keyboard(void) {
    Win* w      = app_front();
    Download* d = get("/tool", S(""));
    get("/tool", S(""));
    int i      = (int)app.prof.dls.n - 1;
    w->dl_open = true;
    chrome_layout(w);
    access_enter(w, (HitId){H_DL_ROW, i});
    access_edit(w, S("insertTab"));
    CHECK(access_at(w).kind == H_DL_DELETE);
    access_type(w, S(" "));
    CHECK(access_at(w).kind == H_DL_ROW && access_at(w).i == i - 1 && dl_waiting() == 1);
    access_edit(w, S("insertTab"));
    access_edit(w, S("insertTab"));
    CHECK(access_at(w).kind == H_DL_KEEP);
    access_type(w, S(" "));
    CHECK(access_at(w).kind == H_DL_ROW && access_at(w).i == i - 1 && d->state == DL_DONE);
    get("/tool", S(""));
    while (app.prof.dls.n > 1) {
        download_free(app.prof.dls.p[0]);
        vec_remove(&app.prof.dls, 0);
    }
    chrome_layout(w);
    access_enter(w, (HitId){H_DL_DELETE, 0});
    access_type(w, S(" "));
    CHECK(!app.prof.dls.n && access_at(w).kind == H_TAB);
}

/**
 * Refuse everything. Runs on the network thread.
 * @param url (Str)
 * @param top (bool)
 * @param why (Buf*)
 * @return (bool)
 */
static bool refuse(Str url, bool top, Buf* why) {
    buf_puts(why, S("malware files.example/x"));
    return true;
}

/**
 * Check the words for a file from a listed address.
 * @return (void)
 */
static void listed(void) {
    net_set_guard(browser_net(app.b), refuse);
    Download* d = get("/text", S(""));
    net_set_guard(browser_net(app.b), danger_guard);
    CHECK(d->state == DL_FAILED);
    CHECK_STR(str_c(d->err), S("files.example/x is known to spread malware"));
}

/**
 * Check that pages with a secure connection get no file without one, not after a redirect either.
 * @return (void)
 */
static void secure_only(void) {
    app_download_from(0, S("http://files.example:8080/x"), S(""), NULL, S("https://shop.example"),
                      S(""));
    Download* d = last();
    CHECK(d->state == DL_FAILED && !os_exists(d->part));
    CHECK(d->err && str_find(str_c(d->err), S("no HTTPS")) >= 0);
    app_download_again(d);
    CHECK(last()->state == DL_FAILED);
    CHECK(get("/text", S("http://shop.example"))->state == DL_DONE);
    CHECK(str_ends(str_c(last()->path), S(".txt")));
    CHECK(str_ends(str_c(get("/export", S(""))->path), S("/export.pdf")));
    app_download_from(0, S("data:text/plain,hello"), S("a.txt"), NULL, S("https://shop.example"),
                      S(""));
    d = last();
    CHECK(d->state == DL_DONE);
    CHECK_STR(str_c(d->host), S("shop.example"));
}

/**
 * Check that a link of a secure page that was opened in a new tab counts as asked for by the page,
 * and an address that was typed there does not.
 * @return (void)
 */
static void new_tab(void) {
    Win* w = app_front();
    char url[100];
    snprintf(url, sizeof url, "http://127.0.0.1:%d/tool", srv_port);
    for (int typed = 0; typed < 2; typed++) {
        size_t n = app.prof.dls.n;
        Tab* t   = win_open(w, str_c(url), true, -1);
        t->typed = typed;
        t->asker = str_dupz(S("https://shop.example"));
        for (f64 end = now_ms() + 20000; app.prof.dls.n == n && now_ms() < end; os_sleep(1))
            app_pump(1);
        CHECK(app.prof.dls.n == n + 1);
        Download* d = last();
        CHECK_STR(str_c(d->origin), typed ? S("") : S("https://shop.example"));
        app_download_delete(d);
        win_close_tab(w, w->active);
    }
}

/**
 * Check that a disk without room ends a download at once, where one can be had.
 * @return (void)
 */
static void no_room(void) {
#ifndef _WIN32
    struct rlimit was, tight;
    signal(SIGXFSZ, SIG_IGN);
    getrlimit(RLIMIT_FSIZE, &was);
    tight          = was;
    tight.rlim_cur = 3;
    setrlimit(RLIMIT_FSIZE, &tight);
    Download* d = get("/text", S(""));
    setrlimit(RLIMIT_FSIZE, &was);
    CHECK(d->state == DL_FAILED && !d->req && d->err && !os_exists(d->part));
    CHECK_STR(str_c(d->err), str_c(strerror(EFBIG)));
#endif
}

/**
 * Check that an error of the server ends a download.
 * @return (void)
 */
static void no_file(void) {
    const Download* d = get("/none", S(""));
    CHECK(d->state == DL_FAILED && !d->req && !os_exists(d->part));
    CHECK_STR(str_c(d->err), S("server error 404"));
}

/**
 * Check that a host cannot be read as another in the words for a file: neither by letters of other
 * alphabets nor by a length that pushes its end out of sight.
 * @return (void)
 */
static void hosts(void) {
    static const char* const is[][2] = {
        {"files.example", "Script from files.example"},
        {"xn--80ak6aa92e.com", "Script from xn--80ak6aa92e.com"},
        {"www.paypal.com.account.security.check.evil.example", "Script from evil.example"},
        {"", "Script"}};
    Download d = {.url = (char[]){""}, .verdict = {.kind = FK_SCRIPT}};
    Buf b      = {0};
    for (size_t i = 0; i < ARRAY_LEN(is); i++) {
        char host[80];
        snprintf(host, sizeof host, "%s", is[i][0]);
        d.host = host;
        b.n    = 0;
        held_words(&d, &b);
        CHECK_STR(buf_str(&b), str_c(is[i][1]));
    }
    buf_free(&b);
}

/**
 * Check that a file which cannot get its name yet goes on waiting, and is not lost.
 * @param home (const char*)
 * @return (void)
 */
static void locked(const char* home) {
    Download* d = get("/tool", S(""));
#ifndef _WIN32
    char p[900];
    snprintf(p, sizeof p, "%s/Downloads", home);
    if (geteuid()) {
        chmod(p, 0500);
        app_download_keep(d);
        chmod(p, 0700);
        CHECK(d->state == DL_HELD && os_exists(d->part));
        CHECK(app.wins.p[0]->toast.text && strstr(app.wins.p[0]->toast.text, "photo"));
    }
#endif
    app_download_keep(d);
    CHECK(d->state == DL_DONE && os_exists(d->path));
    d = get("/tool", S(""));
    os_remove(d->part);
    app_download_keep(d);
    CHECK(d->state == DL_FAILED && d->err);
}

/**
 * Check that a file saved twice under a name that the user chose is one download at the end.
 * @param home (const char*)
 * @return (void)
 */
static void chosen(const char* home) {
    char p[900], url[100];
    snprintf(p, sizeof p, "%s/mine.command", home);
    snprintf(url, sizeof url, "http://127.0.0.1:%d/tool", srv_port);
    app_download(0, str_c(url), S(""), p);
    Download* a = last();
    app_download(0, str_c(url), S(""), p);
    Download* b = last();
    CHECK(a->state == DL_CANCELED && b->state == DL_HELD && os_exists(b->part));
    app_download(0, str_c(url), S(""), p);
    app_download(0, str_c(url), S(""), p);
    Download* c = last();
    CHECK(app.prof.dls.p[app.prof.dls.n - 2]->state == DL_CANCELED);
    CHECK(b->state == DL_CANCELED && c->state == DL_HELD && os_exists(c->part));
    app_download_keep(c);
    CHECK(c->state == DL_DONE && os_exists(p));
}

/**
 * Check that a full list never drops what waits, and that clearing it does not either.
 * @return (void)
 */
static void full_list(void) {
    Download* held = get("/tool", S(""));
    for (int i = 0; i < 205; i++) {
        Download* d = xcalloc(1, sizeof *d);
        d->url      = str_dupz(S("https://files.example/x"));
        d->path     = str_dupz(S("/nowhere/x"));
        d->state    = DL_CANCELED;
        d->fd       = -1;
        vec_push(&app.prof.dls, d);
    }
    get("/text", S(""));
    CHECK(app.prof.dls.n == 200 && dl_waiting() == 1 && held->state == DL_HELD);
    app.wins.p[0]->h = 300;
    f32 h;
    int rows = dl_rows(app.wins.p[0], &h);
    CHECK(rows >= 1 && rows < DLP_ROWS && h < 300);
}

/**
 * Check addresses as they are noted on files.
 * @return (void)
 */
static void addresses(void) {
    static const char* const is[][2] = {
        {"https://me:secret@a.example:8443/d/x.zip?token=1#k", "https://a.example:8443/d/x.zip"},
        {"data:text/plain,hello", ""},
        {"blob:https://a.example/1-2", ""},
        {"file:///Users/me/x", ""},
        {"nonsense", ""}};
    Buf b = {0};
    for (size_t i = 0; i < ARRAY_LEN(is); i++) {
        b.n = 0;
        quarantine_address(str_c(is[i][0]), &b);
        CHECK_STR(buf_str(&b), str_c(is[i][1]));
    }
    buf_free(&b);
}

/**
 * Run the tests.
 * @return (int)
 */
int main(void) {
    ScratchPath dir;
    char home[700], prof[700], p[800];
    bool busy;
    if (!scratch_new(dir, "cbdl"))
        return 1;
    snprintf(home, sizeof home, "%s/home", dir);
    snprintf(prof, sizeof prof, "%s/profile", dir);
    snprintf(p, sizeof p, "%s/Downloads", home);
    os_make_dir(home);
    os_make_dir(p);
    setenv("HOME", home, 1);
    srv_start(routes);
    CHECK(app_init(prof, false, &busy));
    app_open_initial((const Str[]){S("about:blank")}, 1);
    addresses();
    same_name();
    unseen_characters();
    waiting(home);
    name_it_gets();
    by_keyboard();
    listed();
    no_room();
    no_file();
    new_tab();
    hosts();
    locked(home);
    chosen(home);
    full_list();
    secure_only();
    app_free();
    CHECK(app_init(prof, false, &busy));
    Download* d = NULL;
    for (size_t i = 0; i < app.prof.dls.n; i++)
        if (app.prof.dls.p[i]->state == DL_HELD)
            d = app.prof.dls.p[i];
    CHECK(d && dl_waiting() == 1 && d->verdict.trick == TRICK_CONTENT);
    if (d) {
        CHECK_STR(str_c(d->host), S("127.0.0.1"));
        os_remove(d->part);
    }
    app_free();
    CHECK(app_init(prof, false, &busy));
    CHECK(!dl_waiting());
    app_open_initial((const Str[]){S("about:blank")}, 1);
    d = NULL;
    for (size_t i = 0; i < app.prof.dls.n; i++)
        if (str_starts(str_c(app.prof.dls.p[i]->url), S("http://files.example:8080/")))
            d = app.prof.dls.p[i];
    CHECK(d != NULL);
    if (d) {
        app_download_again(d);
        d = last();
        CHECK(d->state == DL_FAILED && d->err && str_find(str_c(d->err), S("no HTTPS")) >= 0);
    }
    app_free();
    CHECK(scratch_free(dir));
    TEST_DONE();
}
