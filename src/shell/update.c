#include "release.h"
#include "os.h"
#include "window_priv.h"
#include <limits.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>

#define HOUR_MS 36e5
#define FIRST_MS 2e4
#define PROOF_MS 1e4

typedef struct Fetching {
    NetRequest* req;
    Buf body;
    size_t max;
    int status;
    bool on, too_long;
} Fetching;

typedef struct Preparing {
    Buf package;
    Notice notice;
    const char* why;
    Net* net;
    atomic_int over;
} Preparing;

static struct {
    UpdateState state;
    const char* why;
    Notice notice;
    NoticeMemory memory;
    Fetching get;
    Preparing* prep;
    pthread_t thread;
    f64 checked;
    f64 next;
    f64 proof;
    bool open;
    bool show;
    bool tell;
    bool remind;
    bool wanted;
    bool restart;
    char at[1200];
    char version[32];
    char* args[4];
} g_up;

/**
 * Tell whether this build can be updated at all.
 * @return (bool)
 */
bool update_possible(void) {
    return release_info.bundle[0] && release_info.update_url[0] && release_info.has_key &&
           app.prof.dir;
}

/**
 * Write the path of the file that remembers notices.
 * @param out (char*) PATH_MAX bytes
 * @param name (const char*)
 * @return (void)
 */
static void path_of(char* out, const char* name) {
    snprintf(out, PATH_MAX, "%s/%s", app.prof.dir, name);
}

/**
 * Save which notices were believed, which version is bad, and when the server was last asked.
 * @return (void)
 */
static void memory_save(void) {
    char to[PATH_MAX], part[PATH_MAX];
    Buf b = {0};
    if (!app.prof.dir)
        return;
    path_of(to, "update");
    path_of(part, "update.tmp");
    buf_printf(&b, "%llu %s %.0f\n", (unsigned long long)g_up.memory.serial,
               g_up.memory.bad[0] ? g_up.memory.bad : "-", g_up.checked);
    if (!file_write(part, buf_str(&b)) || !os_rename(part, to))
        os_remove(part);
    buf_free(&b);
}

/**
 * Read it again; a damaged file counts as none.
 * @return (void)
 */
static void memory_load(void) {
    char path[PATH_MAX], bad[32] = "";
    unsigned long long serial = 0;
    f64 checked               = 0;
    Buf b                     = {0};
    path_of(path, "update");
    if (file_read(path, &b) && b.n < 200) {
        buf_putc(&b, 0);
        if (sscanf(b.p, "%llu %31s %lf", &serial, bad, &checked) == 3) {
            g_up.memory.serial = serial;
            g_up.checked       = MIN(checked, wall_ms());
            if (version_ok(str_c(bad)))
                memcpy(g_up.memory.bad, bad, sizeof bad);
        }
    }
    buf_free(&b);
}

/**
 * Show the settings again where they are open.
 * @return (void)
 */
static void show_state(void) {
    for (size_t i = 0; i < app.wins.n; i++)
        for (size_t k = 0; k < app.wins.p[i]->tabs.n; k++) {
            Tab* t = app.wins.p[i]->tabs.p[k];
            if (t->page && str_starts(str_c(t->url), S("about:settings")))
                PG(page_reload(t->page, false));
        }
    g_up.show = false;
}

/**
 * Go to another state and have it shown soon: a page may be on the stack.
 * @param s (UpdateState)
 * @param why (const char*) for UPDATE_FAILED, a static text
 * @return (void)
 */
static void enter(UpdateState s, const char* why) {
    g_up.state = s;
    g_up.why   = why;
    g_up.show  = true;
    plat_wake();
}

/**
 * Fetch: keep the status, and refuse an answer that came over an open connection.
 * @param ud (void*)
 * @param r (const NetResponse*)
 * @return (void)
 */
static void on_headers(void* ud, const NetResponse* r) {
    bool safe = str_starts(r->raw_url.href, S("https://")) ||
                str_starts(r->raw_url.href, S("http://127.0.0.1:"));
    ((Fetching*)ud)->status = safe ? r->raw_status : 0;
}

/**
 * Fetch: collect, up to the size that was announced.
 * @param ud (void*)
 * @param s (Str)
 * @return (void)
 */
static void on_data(void* ud, Str s) {
    Fetching* f = ud;
    f->too_long |= f->body.n + s.n > f->max;
    if (f->status == 200 && !f->too_long)
        buf_puts(&f->body, s);
    plat_wake();
}

/**
 * Fetch: note the end; update_pump goes on, outside of all network code.
 * @param ud (void*)
 * @param err (const char*)
 * @return (void)
 */
static void on_done(void* ud, const char* err) {
    Fetching* f = ud;
    f->req      = NULL;
    f->on       = false;
    if (err)
        f->status = -1;
    plat_wake();
}

/**
 * Begin to fetch something. The cache stays out of it, because it would send marks that the server
 * gave out before.
 * @param url (Str)
 * @param max (size_t) bytes
 * @return (void)
 */
static void fetch(Str url, size_t max) {
    Fetching* f = &g_up.get;
    buf_free(&f->body);
    *f              = (Fetching){.max = max, .on = true};
    NetFetch q      = {.method          = S("GET"),
                       .url             = url,
                       .mode            = MODE_NO_CORS,
                       .cred            = CRED_OMIT,
                       .cache           = CACHE_NO_STORE,
                       .referrer_policy = S("no-referrer"),
                       .dest            = S("empty"),
                       .priority        = -1};
    NetCallbacks cb = {.ud = f, .headers = on_headers, .data = on_data, .done = on_done};
    NetRequest* r   = net_fetch(browser_net(app.b), &q, &cb);
    if (f->on)
        f->req = r;
    if (!r)
        f->on = false;
}

/**
 * Stop fetching.
 * @return (void)
 */
static void fetch_end(void) {
    if (g_up.get.req)
        net_cancel(g_up.get.req);
    buf_free(&g_up.get.body);
    g_up.get = (Fetching){0};
}

/**
 * Ask the server whether there is something newer.
 * @return (void)
 */
void update_check(void) {
    if (!update_possible() || !g_up.open || g_up.state == UPDATE_ASKING ||
        g_up.state == UPDATE_LOADING || g_up.state == UPDATE_PREPARING)
        return;
    fetch(str_c(release_info.update_url), NOTICE_MAX);
    enter(UPDATE_ASKING, NULL);
}

/**
 * Thread: check, unpack and check again.
 * @param ud (void*) Preparing
 * @return (void*)
 */
static void* prepare(void* ud) {
    Preparing* p = ud;
    stage_prepare(buf_str(&p->package), &p->notice, &p->why);
    buf_free(&p->package);
    atomic_store(&p->over, 1);
    net_nudge(p->net);
    return NULL;
}

/**
 * Say why an answer cannot be used, or NULL when it can.
 * @param f (const Fetching*)
 * @return (const char*)
 */
static const char* answer_fault(const Fetching* f) {
    return f->too_long        ? "The server sent more than it announced."
           : f->status < 0    ? "The server could not be reached."
           : f->status != 200 ? "The server has no notice about updates."
                              : NULL;
}

/**
 * Fetch the package of a notice from beside it.
 * @param n (const Notice*)
 * @return (void)
 */
static void package_fetch(const Notice* n) {
    Buf url         = {0};
    Str at          = str_c(release_info.update_url);
    ptrdiff_t query = str_find_ch(at, '?');
    size_t end      = query < 0 ? at.n : (size_t)query;
    while (end && at.p[end - 1] != '/')
        end--;
    buf_puts(&url, str_sub(at, 0, end));
    buf_puts(&url, str_c(n->file));
    g_up.notice = *n;
    fetch(buf_str(&url), (size_t)n->size);
    buf_free(&url);
    enter(UPDATE_LOADING, NULL);
}

/**
 * Read the notice that has arrived and go on by what it says. A version that is ready stays so when
 * the server is silent, and is dropped when a good notice no longer offers it.
 * @return (void)
 */
static void notice_arrived(void) {
    Notice n;
    Stage s         = stage_read();
    const char* why = answer_fault(&g_up.get);
    if (!why && notice_read(buf_str(&g_up.get.body), release_info.key, &n, &why) &&
        strcmp(n.id, APP_ID))
        why = "The notice is about another application.";
    NoticeVerdict v = why ? NOTICE_REFUSE
                          : notice_judge(&n, &g_up.memory, str_c(release_info.version),
                                         (i64)(wall_ms() / 1e3), &why);
    if (v != NOTICE_REFUSE)
        g_up.memory.serial = MAX(g_up.memory.serial, n.serial);
    if (g_up.get.status > 0) {
        g_up.checked = wall_ms();
        memory_save();
    }
    fetch_end();
    if (s.phase == STAGE_READY && (v == NOTICE_REFUSE || !strcmp(n.version, s.version))) {
        memcpy(g_up.version, s.version, sizeof s.version);
        enter(UPDATE_READY, NULL);
    } else if (v == NOTICE_REFUSE)
        enter(UPDATE_FAILED, why);
    else if (v == NOTICE_TAKE)
        package_fetch(&n);
    else {
        stage_drop();
        enter(UPDATE_CURRENT, NULL);
    }
}

/**
 * Hand the package that has arrived to a thread that unpacks it.
 * @return (void)
 */
static void package_arrived(void) {
    const char* why = answer_fault(&g_up.get);
    if (!why && (i64)g_up.get.body.n != g_up.notice.size)
        why = "The new version did not arrive in full.";
    if (why) {
        fetch_end();
        enter(UPDATE_FAILED, why);
        return;
    }
    Preparing* p = xcalloc(1, sizeof *p);
    p->package   = g_up.get.body;
    p->notice    = g_up.notice;
    p->net       = browser_net(app.b);
    g_up.get     = (Fetching){0};
    g_up.prep    = p;
    if (pthread_create(&g_up.thread, NULL, prepare, p)) {
        buf_free(&p->package);
        free(p);
        g_up.prep = NULL;
        enter(UPDATE_FAILED, "The new version could not be unpacked.");
        return;
    }
    enter(UPDATE_PREPARING, NULL);
}

/**
 * Say that another version is ready, with a button to restart.
 * @return (void)
 */
static void offer_restart(void) {
    char text[200];
    bool back = version_order(str_c(g_up.version), str_c(release_info.version)) < 0;
    snprintf(text, sizeof text,
             back ? tr("Going back to version %s fixes a problem") : tr("Version %s is ready"),
             g_up.version);
    if (app_front())
        win_toast(app_front(), text, UNDO_RESTART);
}

/**
 * Take over what the thread has done.
 * @return (void)
 */
static void prepared(void) {
    Preparing* p    = g_up.prep;
    const char* why = p->why;
    pthread_join(g_up.thread, NULL);
    g_up.prep = NULL;
    memcpy(g_up.version, p->notice.version, sizeof g_up.version);
    free(p);
    enter(why ? UPDATE_FAILED : UPDATE_READY, why);
    if (!why)
        offer_restart();
}

/**
 * This version runs well: the one before it is deleted.
 * @return (void)
 */
static void proven(void) {
    char kept[PATH_MAX];
    g_up.proof = 0;
    path_of(kept, "session.kept");
    os_remove(kept);
    stage_drop();
}

/**
 * Say what the last run or the one before it left to say, once there is a window for it.
 * @param now (f64)
 * @return (void)
 */
static void say_once(f64 now) {
    if (!app_front())
        return;
    if (g_up.tell) {
        g_up.tell = false;
        win_toast(app_front(), "The new version did not start. This is the one from before", 0);
    }
    if (g_up.remind && app_front()->toast.until <= now) {
        g_up.remind = false;
        if (g_up.state == UPDATE_READY)
            offer_restart();
    }
}

/**
 * Ask before a restart that ends private windows, the only ones that do not come back after it.
 * @return (bool)
 */
static bool private_may_go(void) {
    const App* p = app_private();
    return !p || !p->wins.n ||
           plat_dialog(
               p->front, 1, "Restart and close the private windows?",
               S("Private windows do not come back after the restart. All other windows do."),
               S(""), NULL, NULL);
}

/**
 * Do what is due. The server is asked by itself once a day, and only if the user agreed.
 * @param now (f64)
 * @return (f64) when to call again
 */
f64 update_pump(f64 now) {
    if (!g_up.open || app.prof.incognito)
        return INFINITY;
    if (g_up.wanted) {
        g_up.wanted  = false;
        g_up.restart = private_may_go();
        jars_set_resume(g_up.restart);
        if (g_up.restart)
            plat_quit();
        g_up.restart = false;
        g_up.at[0]   = 0;
        jars_set_resume(false);
    }
    if (g_up.proof && now >= g_up.proof) {
        char text[200];
        proven();
        snprintf(text, sizeof text, tr("%s is now version %s"), APP_NAME, release_info.version);
        if (app_front())
            win_toast(app_front(), text, 0);
    }
    if (g_up.state == UPDATE_ASKING && (!g_up.get.on || g_up.get.too_long))
        notice_arrived();
    if (g_up.state == UPDATE_LOADING && (!g_up.get.on || g_up.get.too_long))
        package_arrived();
    if (g_up.prep && atomic_load(&g_up.prep->over))
        prepared();
    if (g_up.show)
        show_state();
    say_once(now);
    f64 next = g_up.proof ? g_up.proof : now + 1e9;
    if (!update_possible() || app.prof.set.updates != UPDATES_DAILY)
        return next;
    if (now >= g_up.next) {
        g_up.next = now + HOUR_MS;
        if (wall_ms() - g_up.checked > 24 * HOUR_MS)
            update_check();
    }
    return MIN(next, g_up.next);
}

/**
 * Tell how far an update is.
 * @param note (const char**) the version that is ready, or what went wrong; else NULL
 * @return (UpdateState)
 */
UpdateState update_state(const char** note) {
    *note = g_up.state == UPDATE_READY ? g_up.version : g_up.why;
    return g_up.state;
}

/**
 * Tell whether another version waits for a restart.
 * @return (bool)
 */
bool update_ready(void) { return g_up.state == UPDATE_READY; }

/**
 * Begin with updates: the profile is there, tabs are not yet.
 * @return (void)
 */
void update_open(void) {
    char session[PATH_MAX], kept[PATH_MAX];
    g_up.open  = true;
    g_up.next  = now_ms() + FIRST_MS;
    g_up.state = UPDATE_IDLE;
    if (!release_info.bundle[0] || !app.prof.dir)
        return;
    memory_load();
    Stage s = stage_settle();
    path_of(session, "session");
    path_of(kept, "session.kept");
    if (s.phase != STAGE_FAILED && s.phase != STAGE_TRIAL)
        os_remove(kept);
    if (s.phase == STAGE_FAILED) {
        memcpy(g_up.memory.bad, s.version, sizeof s.version);
        memory_save();
        os_rename(kept, session);
        stage_drop();
        crash_forgive();
        g_up.why   = "The new version did not start. This is the one from before.";
        g_up.state = UPDATE_FAILED;
        g_up.tell  = true;
    } else if (s.phase == STAGE_TRIAL)
        g_up.proof = now_ms() + PROOF_MS;
    else if (s.phase == STAGE_READY) {
        memcpy(g_up.version, s.version, sizeof s.version);
        g_up.state  = UPDATE_READY;
        g_up.remind = true;
    }
}

/**
 * Stop what is going on, before the network ends. A run on trial that ends by the user's will has
 * proved itself.
 * @return (void)
 */
void update_close(void) {
    if (!g_up.open)
        return;
    fetch_end();
    if (g_up.prep) {
        pthread_join(g_up.thread, NULL);
        free(g_up.prep);
    }
    if (g_up.proof)
        proven();
    if (g_up.restart) {
        char session[PATH_MAX], kept[PATH_MAX];
        Buf b = {0};
        path_of(session, "session");
        path_of(kept, "session.kept");
        if (!file_read(session, &b) || !file_write(kept, buf_str(&b)))
            os_remove(kept);
        buf_free(&b);
    }
    g_up.prep = NULL;
    g_up.open = false;
}

/**
 * Remember how this run was started, to start the new version the same way.
 * @param profile (const char*) as given, or NULL
 * @return (void)
 */
void update_args(const char* profile) {
    Buf b = {0};
    int n = 0;
    if (profile) {
        buf_printf(&b, "--profile=%s", profile);
        g_up.args[n++] = str_dupz(buf_str(&b));
    }
    if (drive_file) {
        b.n = 0;
        buf_printf(&b, "--drive=%s.next", drive_file);
        g_up.args[n++] = str_dupz(buf_str(&b));
    }
    g_up.args[n++] = (char*)"--restore-tabs";
    g_up.args[n]   = NULL;
    buf_free(&b);
}

/**
 * Quit soon, to come back as the version that is ready. Pages with unsaved work are asked as
 * always.
 * @return (void)
 */
void update_restart(void) {
    g_up.wanted = update_ready() && app.b;
    plat_wake();
}

/**
 * Start the new version, once this one has let go of the profile; or this one again if that fails.
 * @return (void)
 */
void update_hand_over(void) {
    const char* why;
    if (g_up.restart && g_up.at[0] && install_start(g_up.at, release_info.bundle, g_up.args))
        return;
    if (g_up.restart && !stage_begin(g_up.args, &why))
        LOGE("shell", "%s", why);
}

/**
 * Quit soon, to come back as the application at another place.
 * @param bundle (const char*)
 * @return (void)
 */
void update_restart_at(const char* bundle) {
    snprintf(g_up.at, sizeof g_up.at, "%s", bundle);
    g_up.wanted = true;
    plat_wake();
}
