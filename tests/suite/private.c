#include "../../src/shell/shell.h"
#include "os.h"
#include "kit/kit.h"

#define WORD "quokka"

/**
 * Open a private window on a page that stores what it can.
 * @return (void)
 */
static void go_private(void) {
    serve("/" WORD, "text/html",
          "<title>" WORD " title</title><script>localStorage.x = document.cookie = '" WORD
          "=1; max-age=9999'</script><a id=a href=/" WORD ".command download>a</a>"
          "<iframe credentialless src=/" WORD "-bare></iframe>");
    serve("/" WORD "-bare", "text/html",
          "<script>localStorage.y = document.cookie = '" WORD "bare=1; max-age=9999'; "
          "const r = indexedDB.open('" WORD "'); r.onupgradeneeded = () => "
          "r.result.createObjectStore('s').put('" WORD "', 1); r.onsuccess = () => "
          "{ parent.document.body.dataset.bare = String(window.credentialless) + "
          "localStorage.y.length }"
          "</script>");
    serve("/" WORD ".command", "application/octet-stream", "#!/bin/sh\necho\n");
    command(CMD_NEW_PRIVATE);
    see("private\n");
    go("~h~/" WORD);
    expect("localStorage.x.length > 5", "true");
    expect("parseInt((document.body.dataset.bare || '').slice(4)) > 5", "true");
}

/**
 * Fail when a file or folder of the profile tells of the private page.
 * @param dir (const char*)
 * @param depth (int)
 * @return (void)
 */
static void search(const char* dir, int depth) {
    OsDir* d = depth < 8 ? os_dir_open(dir) : NULL;
    for (const char* n; d && (n = os_dir_next(d));) {
        const char* path = text("%s/%s", dir, n);
        Buf b            = {0};
        file_read(path, &b);
        const bool told = strstr(n, WORD) || str_find(buf_str(&b), S(WORD)) >= 0;
        buf_free(&b);
        if (told)
            fail("%s has %s", path, WORD);
        search(path, depth + 1);
    }
    os_dir_close(d);
}

/**
 * Fail when anything in the profile tells of the private page.
 * @return (void)
 */
static void no_trace(void) { search(text("~dir~/profile"), 0); }

/**
 * Nothing is left when the last private window closes, nor when the browser quits or is killed.
 * @return (void)
 */
static void forgotten(void) {
    spoil();
    go("~h~/r?body=<title>ordinary</title>x");
    see_file("profile/history", "ordinary");
    go_private();
    command(CMD_CLOSE_WINDOW);
    see("ordinary");
    CHECK(!has(ask("state"), "private\n"));
    go_private();
    browser_quit();
    no_trace();
    browser_start((Start){0});
    go_private();
    rest(700);
    browser_kill();
    no_trace();
    browser_start((Start){0});
    see("tab ");
    CHECK(!has(ask("state"), WORD));
}

/**
 * A download that waits for Keep or Delete is asked about before the last private window goes.
 * @return (void)
 */
static void waiting(void) {
    spoil();
    go_private();
    click("#a");
    see(text(" state=%d ", DL_HELD));
    no_file("home/Downloads/" WORD ".command.download");
    command(CMD_CLOSE_WINDOW);
    answer("delete", "waits for Keep or Delete", "Cancel");
    see("private\n");
    command(CMD_CLOSE_WINDOW);
    answer("delete", "waits for Keep or Delete", "Delete");
    rest(500);
    no_file("home/Downloads/" WORD ".command");
    see("tab ");
    CHECK(!has(ask("state"), "private\n"));
    browser_quit();
    no_trace();
    browser_start((Start){0});
}

/**
 * A kept download stays, and only its file.
 * @return (void)
 */
static void kept(void) {
    spoil();
    go_private();
    click("#a");
    see(text(" state=%d ", DL_HELD));
    press("Keep " WORD);
    see_file("home/Downloads/" WORD ".command", "echo");
    browser_quit();
    no_trace();
    see_file("home/Downloads/" WORD ".command", "echo");
    browser_start((Start){0});
}

static const Case cases[] = {
    RUN("forgotten", forgotten),
    RUN("download that waits", waiting),
    RUN("download that is kept", kept),
};

SUITE_MAIN("private", cases)
