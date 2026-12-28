#include "authn.h"
#include "dev.h"
#include "os.h"
#include "release.h"
#include "sync.h"
#include "vault.h"
#include <stdio.h>
static const Str* start_urls;
static int nstart_urls;
bool start_window, start_private;
static int forced_theme;

/**
 * Write what the program was given to open as an address: files of the current folder are known by
 * their name alone.
 * @param text (Str)
 * @param out (Buf*)
 * @return (void)
 */
void file_address(Str text, Buf* out) {
    Buf real   = {0};
    char* path = str_dupz(text);
    if (str_find(text, S("://")) < 0 && os_readable(path) && os_full_path(path, &real)) {
        buf_puts(out, real.p[0] == '/' ? S("file://") : S("file:///"));
        url_percent_encode(str_c(real.p), "path", out);
    } else
        buf_puts(out, text);
    buf_free(&real);
    free(path);
}

/**
 * Open what the program was given in a new tab.
 * @param w (Win*)
 * @param text (Str) an address, a file or words to search for
 * @return (void)
 */
void open_address(Win* w, Str text) {
    Buf given = {0}, url = {0};
    file_address(text, &given);
    if (omni_classify(buf_str(&given), app.prof.set.engine, &url) != OMNI_EMPTY)
        win_open(w, buf_str(&url), true, -1);
    buf_free(&given);
    buf_free(&url);
}

/**
 * Open what the program was given in private windows, or an empty one: it goes nowhere else.
 * @param urls (const Str*)
 * @param n (int)
 * @return (void)
 */
void open_private(const Str* urls, int n) {
    if (!n)
        private_window(S(""));
    for (int i = 0; i < n; i++) {
        Buf given = {0}, url = {0};
        file_address(urls[i], &given);
        omni_classify(buf_str(&given), app.prof.set.engine, &url);
        private_window(buf_str(&url));
        buf_free(&given);
        buf_free(&url);
    }
}

/**
 * Hand what is to be opened to the browser that has the profile open already.
 * @param dir (const char*)
 * @param urls (const Str*)
 * @param n (int)
 * @return (bool)
 */
static bool hand_over(const char* dir, const Str* urls, int n) {
    Str* full = xcalloc((size_t)n + 1, sizeof *full);
    Buf* text = xcalloc((size_t)n + 1, sizeof *text);
    for (int i = 0; i < n; i++) {
        file_address(urls[i], &text[i]);
        full[i] = buf_str(&text[i]);
    }
    bool ok = plat_hand_over(dir, full, n);
    for (int i = 0; i < n; i++)
        buf_free(&text[i]);
    free(text);
    free(full);
    return ok;
}

/**
 * Open the first windows and start the script, once the window system is ready.
 * @return (void)
 */
void app_begin(void) {
    plat_apply_theme(forced_theme ? forced_theme : app.prof.set.theme);
    app_open_initial(start_urls, start_private ? 0 : nstart_urls);
    dev_start();
    if (app.prof.fresh && !nstart_urls && (!drive_file || getenv("DRIVE_WELCOME")))
        win_navigate(app_front(), S("about:welcome"));
    EACH_APP(a) {
        for (size_t i = 0; i < a->wins.n; i++) {
            chrome_layout(a->wins.p[i]);
            chrome_settle(a->wins.p[i]);
        }
    }
    if (start_private)
        open_private(start_urls, nstart_urls);
    links_start();
    if (drive_file)
        drive_start(drive_file);
}

/**
 * Note when the first frame was painted, and the first one of a loaded page.
 * @param w (Win*)
 * @return (void)
 */
void app_painted(Win* w) {
    if (!frame_log.first)
        frame_log.first = now_ms();
    const Tab* t = win_tab(w);
    if (!frame_log.loaded && t && t->page && !t->loading)
        frame_log.loaded = now_ms();
}

/**
 * Return what a button of a dialog says.
 * @param kind (int) of plat_dialog
 * @param first (bool) the one that says yes
 * @return (const char*)
 */
const char* dialog_title(int kind, bool first) {
    static const char* const titles[][2] = {
        {"OK", "Cancel"},        {"OK", "Cancel"},        {"OK", "Cancel"},
        {"Leave", "Stay"},       {"Log In", "Cancel"},    {"Cancel Downloads", "Keep Downloading"},
        {"Delete", "Cancel"},    {"Open", "Cancel"},      {"Allow", "Don\xE2\x80\x99t Allow"},
        {"Send", "Cancel"},      {"Give Card", "Cancel"}, {"Move to Applications", "Not Now"},
        {"Give Code", "Cancel"}, {"Remove", "Cancel"}};
    return titles[kind][!first];
}

/**
 * Ask about unsaved work and downloads, then save the session.
 * @return (bool) true when the program has to end now
 */
bool app_ask_quit(void) {
    if (!app_may_quit())
        return false;
    app_enter(app_ahead());
    if (!downloads_may_end(app.wins.n ? app_front() : NULL, true))
        return false;
    app_enter(app_home());
    sync_flush();
    app_save_session();
    saving_again();
    EACH_APP(a) a->quitting = true;
    return true;
}

/**
 * Run the browser with a profile and URLs to open; return the exit status.
 * @param dir (const char*) NULL for the profile of the user
 * @param urls (const Str*)
 * @param n (int)
 * @param dark (int)
 * @return (int)
 */
int shell_main(const char* dir, const Str* urls, int n, int dark) {
    char* def = dir ? NULL : profile_find_dir();
    bool busy;
    update_args(dir);
    if (!dir)
        dir = def;
    if (!app_init(dir, dark == 1, &busy)) {
        if (busy && !drive_file && hand_over(dir, urls, n)) {
            free(def);
            return 0;
        }
        fprintf(stderr,
                busy ? "browser: another copy is already using the profile in %s\n"
                     : "browser: cannot use the profile directory %s\n",
                dir);
        if (!drive_file)
            plat_refuse_start(busy, dir);
        free(def);
        return 1;
    }
    if (!drive_file)
        secrets_go_live();
    authn_keys_only = !secret_proves();
    if (dark >= 0)
        forced_theme = dark ? THEME_DARK : THEME_LIGHT;
    start_urls  = urls;
    nstart_urls = n;
    free(def);
    ahead_connect(urls, n);
    return plat_run();
}
