#include "cosmetic.h"
#include "dev.h"
#include "power.h"
#include "release.h"
#include "same.h"
#include "window_priv.h"
#include "os.h"
#include "web.h"
#include <errno.h>
#include <math.h>
#include <openssl/crypto.h>
#include <pthread.h>
#include <stdio.h>

#define GONE "gone-"
#define LOCKED ".locked"
#define SEAL_AGAIN 5000.

/**
 * Append the path of the folder of a jar, or of the one that holds them all.
 * @param b (Buf*) gets a NUL that is not counted
 * @param prefix (const char*) "" or GONE
 * @param id (int) 0: the folder that holds them
 * @return (const char*) the text of b
 */
static const char* folder_of(Buf* b, const char* prefix, int id) {
    buf_printf(b, "%s/signins", app.prof.dir);
    if (id)
        buf_printf(b, "/%s%d", prefix, id);
    buf_putc(b, 0);
    b->n--;
    return b->p;
}

/**
 * Delete the folders of a list with all that is in them, a thread's work as there may be much.
 * @param ud (void*) char*[] that ends with NULL; freed here
 * @return (void*)
 */
static void* delete_all(void* ud) {
    char** paths = ud;
    for (int i = 0; paths[i]; i++) {
        if (!file_remove_all(paths[i]))
            LOGW("shell", "could not delete %s", paths[i]);
        free(paths[i]);
    }
    free(paths);
    return NULL;
}

/**
 * Read the number of a jar from the name of its folder.
 * @param name (const char*)
 * @param gone (bool*) it is about to be deleted
 * @return (int) 0 for other names
 */
static int number_of(const char* name, bool* gone) {
    *gone = str_starts(str_c(name), S(GONE));
    name += *gone ? sizeof GONE - 1 : 0;
    int n = 0;
    for (; *name >= '0' && *name <= '9' && n < 100000000; name++)
        n = n * 10 + (*name - '0');
    return *name ? 0 : n;
}

typedef VEC(int) Ints;

/**
 * List the numbers of the folders.
 * @param gone (bool) those that are to be deleted, or the others
 * @param out (Ints*)
 * @return (void)
 */
static void list_folders(bool gone, Ints* out) {
    Buf b    = {0};
    OsDir* d = app.prof.dir ? os_dir_open(folder_of(&b, "", 0)) : NULL;
    for (const char* name; (name = os_dir_next(d));) {
        bool is;
        int n = number_of(name, &is);
        if (n && is == gone)
            vec_push(out, n);
    }
    os_dir_close(d);
    buf_free(&b);
}

/**
 * Delete the folders that jar_erase has put aside, on another thread. What is left when the program
 * ends goes at the next start.
 * @return (void)
 */
static void delete_gone(void) {
    Ints ids = {0};
    list_folders(true, &ids);
    if (ids.n) {
        char** paths = xcalloc(ids.n + 1, sizeof *paths);
        for (size_t i = 0; i < ids.n; i++) {
            Buf b    = {0};
            paths[i] = str_dupz(str_c(folder_of(&b, GONE, ids.p[i])));
            buf_free(&b);
        }
        pthread_t t;
        if (pthread_create(&t, NULL, delete_all, paths))
            delete_all(paths);
        else
            pthread_detach(t);
    }
    vec_free(&ids);
}

/**
 * Append the path of the file that a jar is in while it is locked.
 * @param b (Buf*) gets a NUL that is not counted
 * @param id (int)
 * @return (const char*) the text of b
 */
static const char* sealed_of(Buf* b, int id) {
    buf_printf(b, "%s/signins/%d" LOCKED, app.prof.dir, id);
    buf_putc(b, 0);
    b->n--;
    return b->p;
}

/**
 * List the numbers of the jars that are encrypted.
 * @param out (Ints*)
 * @return (void)
 */
static void list_sealed(Ints* out) {
    Buf b    = {0};
    OsDir* d = app.prof.dir ? os_dir_open(folder_of(&b, "", 0)) : NULL;
    for (const char* name; (name = os_dir_next(d));) {
        bool gone;
        if (!str_ends(str_c(name), S(LOCKED)))
            continue;
        char* number = str_dupz(str_n(name, strlen(name) - (sizeof LOCKED - 1)));
        const int id = number_of(number, &gone);
        if (id && !gone)
            vec_push(out, id);
        free(number);
    }
    os_dir_close(d);
    buf_free(&b);
}

/**
 * Make the folder of a jar out of its encrypted file, if it is in one.
 * @param id (int)
 * @return (bool) false when it cannot be opened: the file stays as it is
 */
static bool unlock_files(int id) {
    Buf file = {0}, folder = {0};
    u8 key[LOCK_KEY];
    bool ok = true;
    if (os_exists(sealed_of(&file, id))) {
        ok = os_exists(folder_of(&folder, "", id)) ||
             (session_key(app.prof.dir, false, key) && folder_unseal(file.p, folder.p, key));
        if (ok)
            os_remove(file.p);
        else
            LOGE("shell", "could not open %s", file.p);
        OPENSSL_cleanse(key, sizeof key);
    }
    buf_free(&file);
    buf_free(&folder);
    return ok;
}

/**
 * Encrypt the folder of a jar whose browser is closed, and delete it.
 * @param id (int)
 * @return (void)
 */
static void lock_files(int id) {
    Buf file = {0}, folder = {0}, gone = {0};
    u8 key[LOCK_KEY];
    file_remove_all(folder_of(&gone, GONE, id));
    if (session_key(app.prof.dir, true, key) &&
        folder_seal(folder_of(&folder, "", id), sealed_of(&file, id), key) &&
        os_rename(folder.p, gone.p))
        file_remove_all(gone.p);
    else
        LOGE("shell", "could not encrypt %s", folder.p);
    OPENSSL_cleanse(key, sizeof key);
    buf_free(&file);
    buf_free(&folder);
    buf_free(&gone);
}

/**
 * Tell whether a jar is to be encrypted: all its spaces have a lock, and no favorite opens with its
 * sign-ins in other spaces too.
 * @param id (int)
 * @param shut (bool) and they are shut
 * @return (bool)
 */
static bool to_lock(int id, bool shut) {
    for (size_t i = 0; i < app.prof.set.favs.n; i++)
        if (app.prof.set.favs.p[i].jar == id)
            return false;
    return locks_hold(id, shut);
}

/**
 * Encrypt all jars that are to be, whose browsers are closed.
 * @param shut (bool) see to_lock
 * @return (void)
 */
static void lock_closed(bool shut) {
    Ints ids = {0};
    list_folders(false, &ids);
    for (size_t i = 0; i < ids.n; i++)
        if (to_lock(ids.p[i], shut) && !jar_open(ids.p[i]))
            lock_files(ids.p[i]);
    vec_free(&ids);
}

/**
 * Return the entry of a jar whose browser is open, or NULL.
 * @param id (int)
 * @return (Jar*)
 */
static Jar* find(int id) {
    for (size_t i = 0; i < app.jars.n; i++)
        if (app.jars.p[i].id == id)
            return &app.jars.p[i];
    return NULL;
}

/**
 * Return the browser of a jar if there is one already.
 * @param id (int)
 * @return (Browser*) or NULL
 */
Browser* jar_open(int id) {
    const Jar* j = id ? find(id) : NULL;
    return id ? j ? j->b : NULL : app.b;
}

/**
 * Tell whether the tabs of this run come back in the next one, and with them the sessions that
 * sites had with them; or those of the last run in this one.
 * @return (bool)
 */
static bool jars_resume(void) {
    return !app.prof.incognito && (app.prof.set.restore || release_restoring);
}

/**
 * Tell all browsers of the App at work whether sessions of sites outlive the run.
 * @param anyway (bool) they do, whatever is set: this run ends to start again
 * @return (void)
 */
void jars_set_resume(bool anyway) {
    for (size_t i = 0; i <= app.jars.n; i++) {
        Browser* b = i ? app.jars.p[i - 1].b : app.b;
        if (b && browser_net(b))
            net_set_resume(browser_net(b), anyway || jars_resume());
    }
}

/**
 * Go on with the session that a site had with a tab which is back. When its browser is not there
 * yet, that happens once it is made.
 * @param t (const Tab*)
 * @param id (int) only for a tab with these sign-ins
 * @return (void)
 */
void jars_tab_back(const Tab* t, int id) {
    Browser* b = t->jar == id ? jar_open(id) : NULL;
    if (b && browser_net(b))
        net_resume_site(browser_net(b), tab_url(t));
}

/**
 * Return the browser of a jar, which is made when it is asked for first.
 * @param id (int)
 * @return (Browser*) that of jar 0 when there can be no other
 */
Browser* jar_browser(int id) {
    if (id <= 0 || app.prof.incognito)
        return app.b;
    if (jar_open(id))
        return jar_open(id);
    Buf dir       = {0};
    const bool on = app.prof.dir && unlock_files(id);
    Browser* b    = app_browser(on ? folder_of(&dir, "", id) : NULL, true);
    buf_free(&dir);
    if (!b)
        return app.b;
    proxy_hold(b, id);
    vec_push(&app.jars, (Jar){.id = id, .b = b});
    jars_set_resume(false);
    for (size_t i = 0; i < app.wins.n; i++)
        for (size_t k = 0; k < app.wins.p[i]->tabs.n; k++)
            jars_tab_back(app.wins.p[i]->tabs.p[k], id);
    if (locks_hold(id, true))
        app.seal_at = now_ms() + SEAL_AGAIN;
    plat_net_watch(&vec_last(&app.jars).watch, b);
    return b;
}

/**
 * Return the browser that the page of a tab belongs to.
 * @param t (const Tab*)
 * @return (Browser*)
 */
Browser* tab_browser(const Tab* t) { return jar_browser(t->jar); }

/**
 * Return the number of the sign-ins of a space.
 * @param i (int)
 * @return (int)
 */
int space_jar(int i) {
    return i >= 0 && i < (int)app.prof.set.spaces.n ? app.prof.set.spaces.p[i].jar : 0;
}

/**
 * Tell whether a space uses a jar. A favorite that does keeps none alive.
 * @param id (int)
 * @return (bool)
 */
bool jar_used(int id) {
    for (int i = 0; i < space_count(); i++)
        if (space_jar(i) == id)
            return true;
    return false;
}

/**
 * List the jars that spaces have.
 * @param out (int[SPACE_MAX]) each once, in the order of the spaces
 * @return (int) how many
 */
int jars_list(int out[SPACE_MAX]) {
    int n = 0;
    for (int i = 0; i < space_count() && i < SPACE_MAX; i++) {
        bool had = false;
        for (int k = 0; k < n; k++)
            had |= out[k] == space_jar(i);
        if (!had)
            out[n++] = space_jar(i);
    }
    return n;
}

/**
 * Return a number for a new jar, larger than any there ever was: closed tabs may remember those.
 * @return (int)
 */
int jar_new(void) {
    Ints ids = {0};
    int top  = app.prof.set.jar_top;
    list_folders(true, &ids);
    list_folders(false, &ids);
    list_sealed(&ids);
    for (size_t i = 0; i < ids.n; i++)
        top = MAX(top, ids.p[i]);
    for (int i = 0; i < space_count(); i++)
        top = MAX(top, space_jar(i));
    for (size_t i = 0; i < app.jars.n; i++)
        top = MAX(top, app.jars.p[i].id);
    vec_free(&ids);
    app.prof.set.jar_top = top + 1;
    return top + 1;
}

/**
 * Write the names of the spaces that use a jar, as in: “Home”, “Work”.
 * @param id (int)
 * @param but (int) a space to leave out, or -1
 * @param out (Buf*)
 * @return (void)
 */
void jar_names(int id, int but, Buf* out) {
    size_t start = out->n;
    for (int i = 0; i < space_count(); i++)
        if (i != but && space_jar(i) == id)
            buf_printf(out, "%s\xE2\x80\x9C" STR_FMT "\xE2\x80\x9D", out->n > start ? ", " : "",
                       STR_ARG(space_name(i)));
}

/**
 * Delete all that sites have kept in an open browser.
 * @param b (Browser*)
 * @return (void)
 */
static void wipe(Browser* b) {
    browser_drop_resting(b);
    browser_erased(b, S(""));
    if (browser_net(b))
        net_clear_data(browser_net(b), true, true);
    web_clear_site_data(browser_runtime(b), browser_net(b));
}

/**
 * Tell whether a jar is needed by something that is in no list of tabs: a page that is about to go,
 * one that floats, a download.
 * @param id (int)
 * @return (bool)
 */
static bool in_use_beside(int id) {
    for (size_t i = 0; i < app.dead.n; i++)
        if (app.dead.p[i]->jar == id && (app.dead.p[i]->page || app.dead.p[i]->memo))
            return true;
    for (size_t i = 0; i < app.wins.n; i++)
        if (app.wins.p[i]->peek && app.wins.p[i]->peek->jar == id)
            return true;
    for (size_t i = 0; i < app.prof.dls.n; i++)
        if (app.prof.dls.p[i]->jar == id && app.prof.dls.p[i]->state == DL_ACTIVE)
            return true;
    return false;
}

/**
 * Tell whether a tab has a page or a sleeping one of a jar.
 * @param id (int)
 * @return (bool)
 */
static bool in_use(int id) {
    for (size_t i = 0; i < app.wins.n; i++) {
        const Win* w = app.wins.p[i];
        for (size_t k = 0; k < w->tabs.n; k++)
            if (w->tabs.p[k]->jar == id && (w->tabs.p[k]->page || w->tabs.p[k]->memo))
                return true;
    }
    return in_use_beside(id);
}

/**
 * Put the folder of a jar aside, to be deleted now or by the next run.
 * @param id (int)
 * @return (bool) false when it is still where it was
 */
static bool put_aside(int id) {
    Buf from = {0}, to = {0};
    os_remove_dir(folder_of(&to, GONE, id));
    bool ok = os_rename(folder_of(&from, "", id), to.p) || errno == ENOENT;
    if (!ok)
        LOGW("shell", "could not delete %s", from.p);
    buf_free(&from);
    buf_free(&to);
    return ok;
}

/**
 * Note on the disk that a jar is to go, for the case that this run ends before it can.
 * @param id (int)
 * @return (void)
 */
static void mark_gone(int id) {
    Buf b = {0};
    if (!os_make_dir(folder_of(&b, GONE, id)))
        LOGW("shell", "could not make %s", b.p);
    buf_free(&b);
}

/**
 * Close the browser of a jar.
 * @param j (Jar*)
 * @return (void)
 */
static void jar_close(Jar* j) {
    plat_net_watch(&j->watch, NULL);
    cosmetic_forget(j->b);
    permit_service_over(j->b);
    dev_browser_gone(j->b);
    browser_free(j->b);
    vec_remove(&app.jars, (size_t)(j - app.jars.p));
}

/**
 * Erase what sites kept in a jar. When nothing uses it any more its folder is deleted too, and its
 * number never given out again.
 * @param id (int)
 * @return (bool) false when its files could not be deleted
 */
bool jar_erase(int id) {
    if (jar_open(id))
        wipe(jar_open(id));
    if (id <= 0 || !app.prof.dir)
        return true;
    Buf file = {0};
    os_remove(sealed_of(&file, id));
    buf_free(&file);
    if (jar_used(id)) {
        if (!jar_open(id))
            wipe(jar_browser(id));
        return true;
    }
    Jar* j = find(id);
    if (j && (app.in_page || in_use(id))) {
        if (!j->gone)
            mark_gone(id);
        j->gone     = true;
        app.fit_due = true;
        return true;
    }
    if (j)
        jar_close(j);
    permit_forget_jar(&app.prof, id);
    proxy_choose(&app.prof.set, id, S(""));
    bool ok = put_aside(id);
    delete_gone();
    return ok;
}

/**
 * Erase what sites kept in all jars, also in those that no space has any more.
 * @return (void)
 */
void jars_clear(void) {
    Ints ids = {0};
    list_folders(false, &ids);
    list_sealed(&ids);
    for (size_t i = 0; i < app.jars.n; i++)
        vec_push(&ids, app.jars.p[i].id);
    if (app.b)
        wipe(app.b);
    for (size_t i = 0; i < ids.n; i++)
        jar_erase(ids.p[i]);
    vec_free(&ids);
}

/**
 * At the start, delete what a run before was asked to but did not get to.
 * @return (void)
 */
void jars_begin(void) {
    Ints ids = {0};
    lock_closed(true);
    list_folders(true, &ids);
    for (size_t i = 0; i < ids.n; i++)
        if (!jar_used(ids.p[i]))
            put_aside(ids.p[i]);
    vec_free(&ids);
    delete_gone();
}

/**
 * At the start, open the browsers of spaces whose sites have subscribed to push messages: those
 * come also while no tab is open there. The file is that of src/web/sw_push.c.
 * @return (void)
 */
void jars_listen(void) {
    int ids[SPACE_MAX], n = app.prof.dir ? jars_list(ids) : 0;
    for (int i = 0; i < n; i++) {
        Buf b = {0};
        if (ids[i] > 0) {
            folder_of(&b, "", ids[i]);
            buf_puts(&b, S("/pushed"));
            buf_putc(&b, 0);
            if (os_exists(b.p))
                jar_browser(ids[i]);
        }
        buf_free(&b);
    }
}

/**
 * Tell the browsers of an App what the user has set for the whole computer.
 * @param a (const App*)
 * @return (void)
 */
void jars_comfort(const App* a) {
    for (size_t i = 0; i <= a->jars.n; i++) {
        Browser* b = i ? a->jars.p[i - 1].b : a->b;
        if (!b)
            continue;
        browser_set_comfort(b, a->reduce_motion, a->more_contrast);
        browser_spare(b, power_saving());
        browser_videos_beneath(b, a->videos_beneath);
        browser_parts(b, a->part_host);
    }
}

/**
 * Close the browsers of all jars but the first; no tab may be left.
 * @return (void)
 */
void jars_end(void) {
    while (app.jars.n) {
        Jar j = vec_last(&app.jars);
        jar_close(&vec_last(&app.jars));
        if (j.gone)
            put_aside(j.id);
    }
    vec_free(&app.jars);
    lock_closed(false);
}

/**
 * Tell whether a tab does something, or holds what was typed, that would end with its page.
 * @param t (Tab*)
 * @return (bool)
 */
static bool busy(Tab* t) {
    bool typed = t->memo && page_state_typed(t->memo);
    if (t->page)
        PG(typed = page_typed(tab_web_page(t)));
    return typed || (t->page && !tab_may_sleep(t));
}

/**
 * Put the pages of a jar away and close its browser; the tabs keep their history, and load when
 * they are seen again.
 * @param j (Jar*)
 * @return (bool) false when a page is at work: nothing has happened
 */
static bool put_away(Jar* j) {
    const int id     = j->id;
    VEC(Tab*) tabs   = {0};
    VEC(SessTab) was = {0};
    bool idle        = !in_use_beside(id);
    for (size_t i = 0; i < app.wins.n; i++)
        for (size_t k = 0; k < app.wins.p[i]->tabs.n; k++) {
            Tab* t = app.wins.p[i]->tabs.p[k];
            if (t->jar != id || !(t->page || t->memo))
                continue;
            idle = idle && !busy(t);
            vec_push(&tabs, t);
        }
    for (size_t i = 0; idle && i < tabs.n; i++) {
        Tab* t    = tabs.p[i];
        SessTab s = {.at = -1, .url = str_dupz(tab_url(t))};
        sleep_trail(t, &s);
        tab_clear(t);
        set_z(&t->url, str_c(s.url));
        vec_push(&was, s);
    }
    if (idle)
        jar_close(j);
    for (size_t i = 0; i < was.n; i++) {
        sleep_restore(tabs.p[i], &was.p[i]);
        sleep_trail_free(&was.p[i]);
        free(was.p[i].url);
    }
    vec_free(&was);
    vec_free(&tabs);
    return idle;
}

/**
 * Encrypt what sites kept in spaces that were shut. As long as a page there plays, downloads or
 * holds what was typed it waits, at the latest until the browser ends.
 * @param now (f64) now_ms
 * @return (f64) when to call again
 */
f64 jars_seal(f64 now) {
    if (!(app.seal_at > 0) || !app.prof.dir)
        return INFINITY;
    if (now < app.seal_at || app.in_page)
        return MAX(app.seal_at, now + 50);
    app.seal_at = 0;
    for (size_t i = app.jars.n; i-- > 0;)
        if (to_lock(app.jars.p[i].id, true) && !app.jars.p[i].gone && !put_away(&app.jars.p[i]))
            app.seal_at = now + SEAL_AGAIN;
    lock_closed(true);
    return app.seal_at > 0 ? app.seal_at : INFINITY;
}

/**
 * Tell whether a page that is stepped belongs to a jar.
 * @param id (int)
 * @return (bool)
 */
static bool has_page(int id) {
    for (size_t i = 0; i < app.wins.n; i++) {
        const Win* w = app.wins.p[i];
        if ((w->peek && w->peek->page && w->peek->jar == id) ||
            (w->cover && w->cover->page && w->cover->jar == id))
            return true;
        for (size_t k = 0; k < w->tabs.n; k++)
            if (w->tabs.p[k]->page && w->tabs.p[k]->jar == id)
                return true;
    }
    return false;
}

/**
 * Let the network of the browsers go on that have no page to do it: downloads outlive theirs.
 * @return (void)
 */
void jars_pump(void) {
    for (size_t i = 0; i <= app.jars.n; i++) {
        int id     = i < app.jars.n ? app.jars.p[i].id : 0;
        Browser* b = jar_open(id);
        if (b && browser_net(b) && !has_page(id))
            PG(net_poll(browser_net(b)));
    }
}

/**
 * Add up what scripts use in all browsers of the App.
 * @return (size_t) bytes
 */
size_t jars_heap(void) {
    JSRuntime* rt = app.b ? browser_runtime(app.b) : NULL;
    size_t n      = rt ? js_heap_used(rt) : 0;
    for (size_t i = 0; i < app.jars.n; i++) {
        rt = browser_runtime(app.jars.p[i].b);
        n += rt ? js_heap_used(rt) : 0;
    }
    return n;
}

/**
 * Collect the garbage of the scripts in all browsers of the App.
 * @return (void)
 */
void jars_trim(void) {
    for (size_t i = 0; i <= app.jars.n; i++) {
        Browser* b    = i < app.jars.n ? app.jars.p[i].b : app.b;
        JSRuntime* rt = b ? browser_runtime(b) : NULL;
        if (rt)
            js_gc(rt);
    }
}

/**
 * Give a tab other sign-ins: it keeps its address and history, and loads again when it is seen.
 * @param t (Tab*)
 * @param jar (int)
 * @return (void)
 */
void tab_set_jar(Tab* t, int jar) {
    SessTab s = {.at = -1};
    char* url = str_dupz(tab_url(t));
    sleep_trail(t, &s);
    tab_clear(t);
    if (t->thumb)
        surface_free(t->thumb);
    t->thumb = NULL;
    t->jar   = jar;
    same_unsee(t);
    same_touch();
    set_z(&t->url, str_c(url));
    sleep_restore(t, &s);
    for (size_t i = 0; i < s.trail.n; i++)
        free((char*)s.trail.p[i].url.p);
    vec_free(&s.trail);
    free(url);
    if (win_layer(t) != L__N)
        tab_ensure(t);
    win_dirty(t->win, DIRTY_UI | DIRTY_PAGES);
}

/**
 * See to it that a tab has the sign-ins of its space, unless it is to have others. A page with
 * unsaved work may keep those it has.
 * @param t (Tab*)
 * @return (bool) it loads again
 */
static bool tab_fit_jar(Tab* t) {
    int want = space_jar(t->space);
    if (t->fav || t->away)
        return false;
    t->jar_own &= t->jar != want;
    if (t->jar == want || (t->jar_own && jar_used(t->jar)))
        return false;
    bool had = (t->page || t->memo) && is_web_url(tab_url(t));
    if (jar_used(t->jar) && !tab_may_leave(t)) {
        if (t->win)
            win_toast(t->win, "The page stays as it is, with the sign-ins it had", 0);
        t->jar_own = true;
        same_touch();
        return false;
    }
    if (!t->win || t->jar == want)
        return false;
    tab_set_jar(t, want);
    return had;
}

/**
 * Load the tabs again whose space has other sign-ins than they have, and say so.
 * @return (void)
 */
void jars_fit(void) {
    if (app.in_page || !app.fit_due)
        return;
    app.fit_due = false;
    favs_fit();
    for (size_t i = 0; i < app.wins.n; i++) {
        Win* w = app.wins.p[i];
        int n = 0, space = 0;
        if (w->peek && !w->peek->jar_own && w->peek->jar != space_jar(w->space))
            peek_close(w);
        for (size_t k = 0; k < w->tabs.n; k++) {
            Tab* t = w->tabs.p[k];
            if (tab_fit_jar(t)) {
                space = t->space;
                n++;
            }
        }
        if (!n)
            continue;
        if (w->toast.undo == UNDO_PICK)
            continue;
        char m[160];
        Str name = str_cut(space_name(space), 60);
        if (n == 1)
            snprintf(
                m, sizeof m,
                tr("The tab loads again, with the sign-ins of \xE2\x80\x9C" STR_FMT "\xE2\x80\x9D"),
                STR_ARG(name));
        else
            snprintf(
                m, sizeof m,
                tr("%d tabs load again, with the sign-ins of \xE2\x80\x9C" STR_FMT "\xE2\x80\x9D"),
                n, STR_ARG(name));
        win_toast(w, m, 0);
    }
    for (size_t i = app.jars.n; i-- > 0;)
        if (app.jars.p[i].gone)
            jar_erase(app.jars.p[i].id);
}

/**
 * Count the pages of a space that are open or asleep, in all windows.
 * @param i (int)
 * @return (int)
 */
static int pages_in(int i) {
    int n = 0;
    for (size_t k = 0; k < app.wins.n; k++)
        for (size_t j = 0; j < app.wins.p[k]->tabs.n; j++) {
            const Tab* t = app.wins.p[k]->tabs.p[j];
            n += t->space == i && (t->page || t->memo) && is_web_url(tab_url(t));
        }
    return n;
}

/**
 * Append what happens to the open pages of a space when its sign-ins change.
 * @param i (int)
 * @param b (Buf*)
 * @return (void)
 */
static void say_pages(int i, Buf* b) {
    int n = pages_in(i);
    if (n)
        buf_printf(
            b, n == 1 ? tr(" Its open page loads again.") : tr(" Its %d open pages load again."),
            n);
}

/**
 * Give a space other sign-ins, after the user has agreed to what that means.
 * @param w (Win*) where to ask
 * @param i (int)
 * @param jar (int) that of other spaces, or JAR_NEW for sign-ins of its own
 * @return (void)
 */
void space_choose_jar(Win* w, int i, int jar) {
    if (i < 0 || i >= (int)app.prof.set.spaces.n || jar == space_jar(i))
        return;
    int was    = space_jar(i);
    Buf others = {0}, left = {0}, head = {0}, text = {0};
    jar_names(jar, i, &others);
    jar_names(was, i, &left);
    Str name = str_cut(space_name(i), 40);
    if (jar == JAR_NEW) {
        buf_printf(&head, tr("Sign-ins of its own for \xE2\x80\x9C" STR_FMT "\xE2\x80\x9D?"),
                   STR_ARG(name));
        buf_puts(&text,
                 tr_text(S("It starts signed out everywhere, and what you sign in to here stays "
                           "here. The other spaces stay as they are.")));
    } else {
        buf_printf(&head, tr("Share the sign-ins of " STR_FMT "?"), STR_ARG(buf_str(&others)));
        buf_puts(&text,
                 tr_text(S("Whoever is signed in there is signed in here too, and the other way "
                           "round.")));
    }
    say_pages(i, &text);
    if (!left.n)
        buf_puts(&text,
                 tr_text(S(" The sign-ins and site data that only this space had are erased.")));
    buf_putc(&head, 0);
    bool ok = plat_dialog(w, 1, head.p, buf_str(&text), S(""), NULL, NULL);
    if (ok && i < (int)app.prof.set.spaces.n) {
        app.prof.set.spaces.p[i].jar = jar == JAR_NEW ? jar_new() : jar;
        app.fit_due                  = true;
        spaces_changed();
        jars_fit();
        if (!jar_used(was))
            jar_erase(was);
    }
    buf_free(&others);
    buf_free(&left);
    buf_free(&head);
    buf_free(&text);
}

/**
 * Erase what space_clear has asked about; never while a page is on the stack.
 * @return (void)
 */
void space_wipe(void) {
    const int jar = app.jar_due - 1;
    if (jar < 0)
        return;
    app.jar_due = 0;
    pages_let_go(jar, S(""));
    jar_erase(jar);
    pages_show_again();
    if (app_front())
        win_toast(app_front(), "Sign-ins and site data cleared", 0);
}

/**
 * Ask, then erase cookies, site data and cached files of a space, and of those that share its
 * sign-ins.
 * @param w (Win*) where to ask
 * @param i (int)
 * @return (void)
 */
void space_clear(Win* w, int i) {
    int jar  = space_jar(i);
    Buf with = {0}, head = {0}, text = {0};
    jar_names(jar, i, &with);
    buf_printf(&head, tr("Clear sign-ins and site data of \xE2\x80\x9C" STR_FMT "\xE2\x80\x9D?"),
               STR_ARG(str_cut(space_name(i), 40)));
    buf_putc(&head, 0);
    buf_puts(
        &text,
        tr_text(S("You are signed out of every site here, and cookies, site data and cached "
                  "files are erased. Pages load again, but not where you have typed something. "
                  "History stays, it is one for all spaces.")));
    if (with.n)
        buf_printf(&text, tr(" " STR_FMT " shares these sign-ins, so it is cleared too."),
                   STR_ARG(buf_str(&with)));
    if (plat_dialog(w, 1, head.p, buf_str(&text), S(""), NULL, NULL)) {
        app.jar_due = jar + 1;
        plat_wake();
    }
    buf_free(&with);
    buf_free(&head);
    buf_free(&text);
}

/**
 * List what tells that the network of a browser has something, for loops that wait themselves:
 * those of every App and of all its sign-ins.
 * @param out (int*) of net_fd
 * @param max (int)
 * @return (int) how many
 */
int apps_bells(int* out, int max) {
    int n = 0;
    EACH_APP(a) {
        for (size_t i = 0; i <= a->jars.n && n < max; i++) {
            Browser* b   = i < a->jars.n ? a->jars.p[i].b : a->b;
            const int fd = b && browser_net(b) ? net_fd(browser_net(b)) : -1;
            if (fd >= 0)
                out[n++] = fd;
        }
    }
    return n;
}
