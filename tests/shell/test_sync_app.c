#define FAKE_ENGINE_NO_MAIN
#include "fake_engine.c"
#include "../../src/shell/keep_copy.h"
#include "../../src/shell/keep_find.h"
#include "../../src/shell/kit.h"
#include "../../src/shell/same.h"
#include "../../src/shell/sync.h"
#include "../../src/shell/window_priv.h"
#include "../scratch.h"
#include "../test.h"

#define SECRET "hidden-things"

typedef struct Device {
    ScratchPath dir;
    SecretStandIn secrets;
} Device;

static Device desk, lap, third;
static Device* on;
static ScratchPath shared;

/**
 * Let the browser run until the folder was looked at twice.
 * @return (void)
 */
static void run(void) {
    SyncStatus s;
    for (int round = 0; round < 2; round++) {
        sync_status(&s);
        const f64 was = s.last, end = now_ms() + 3000;
        sync_now();
        do {
            app_pump(1);
            os_sleep(2);
            sync_status(&s);
        } while (now_ms() < end && s.state < SYNC_NO_FOLDER && (s.busy || s.last <= was));
        for (int i = 0; i < 20; i++) {
            app_pump(1);
            os_sleep(2);
        }
    }
}

/**
 * Close the browser of the device that is on, and start that of another.
 * @param d (Device*) or NULL for none
 * @return (void)
 */
static void open_on(Device* d) {
    if (on) {
        CHECK(app_ask_quit());
        app_free();
        on->secrets = secret_stand_in;
    }
    on = d;
    if (!d)
        return;
    bool busy;
    secret_stand_in       = d->secrets;
    secret_stand_in.owner = true;
    CHECK(app_init(d->dir, false, &busy));
    app_open_initial(NULL, 0);
    win_resize(app.wins.p[0], 1200, 800, 2);
    CHECK(vault_unlock("test"));
}

/**
 * Do so, and let it exchange what there is.
 * @param d (Device*) or NULL for none
 * @return (void)
 */
static void turn_to(Device* d) {
    open_on(d);
    if (d)
        run();
}

/**
 * Open a site in a pinned tab.
 * @param host (const char*)
 * @return (Tab*)
 */
static Tab* pinned(const char* host) {
    char u[80];
    snprintf(u, sizeof u, "https://%s.example/", host);
    Tab* t = win_open(app.wins.p[0], str_c(u), true, -1);
    app_pump(1);
    tab_pin(t, true);
    return t;
}

/**
 * Return the pinned tab of a site, or NULL.
 * @param host (const char*)
 * @return (Tab*)
 */
static Tab* find_pinned(const char* host) {
    Tab* found = NULL;
    for (size_t i = 0; i < app.wins.p[0]->tabs.n; i++) {
        Tab* t = app.wins.p[0]->tabs.p[i];
        if (t->pinned && str_find(str_c(t->home ? t->home : t->url), str_c(host)) >= 0) {
            CHECK(!found);
            found = t;
        }
    }
    return found;
}

/**
 * Tell whether there is a bookmark with a title, and only one.
 * @param title (const char*)
 * @return (bool)
 */
static bool marked(const char* title) {
    int n = 0;
    for (size_t i = 0; i < app.prof.marks.n; i++)
        n += !strcmp(app.prof.marks.p[i].title, title);
    return n == 1;
}

/**
 * Add a bookmark.
 * @param host (const char*)
 * @return (void)
 */
static void mark(const char* host) {
    char u[80];
    snprintf(u, sizeof u, "https://%s.example/", host);
    profile_mark_add(&app.prof, str_c(u), str_c(host), -1);
}

/**
 * Look at the files of a folder and those in it.
 * @param dir (const char*)
 * @param what (const char*) text that none may have, and no name
 * @return (int) how many there are
 */
static int files_without(const char* dir, const char* what) {
    int n    = 0;
    OsDir* d = os_dir_open(dir);
    for (const char* name; (name = os_dir_next(d)); n++) {
        char path[1300];
        Buf b = {0};
        snprintf(path, sizeof path, "%s/%s", dir, name);
        OsStat st;
        CHECK(os_stat(path, &st));
        if (st.dir) {
            files_without(path, what);
            continue;
        }
        CHECK(file_read(path, &b) && str_find(buf_str(&b), str_c(what)) < 0);
        CHECK(!strstr(name, what));
        buf_free(&b);
    }
    os_dir_close(d);
    return n;
}

/**
 * Return the state of sync.
 * @return (SyncStatus)
 */
static SyncStatus state(void) {
    SyncStatus s;
    sync_status(&s);
    return s;
}

/**
 * Begin on one device with something of each kind.
 * @param root (u8*) gets the key
 * @return (void)
 */
static void begins(u8* root) {
    Buf words = {0};
    turn_to(&desk);
    Win* w = app.wins.p[0];
    CHECK(state().state == SYNC_OFF && !sync_words_now(&words));
    CHECK(files_without(shared, SECRET) == 0);
    mark(SECRET "-mark");
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Home"))});
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Work")), .color = 3});
    spaces_changed();
    pinned("alpha");
    space_select(w, 1);
    pinned("beta");
    Tab* t = pinned("gamma");
    folder_new(w, t);
    win_insert_text(w, S("Projects"));
    win_edit(w, "insertNewline");
    app.prof.set.theme = 2;
    profile_save_settings(&app.prof);
    CHECK(sync_begin(shared, NULL) == SYNC_JOINED);
    run();
    CHECK(state().state == SYNC_FINE && state().n == 1);
    CHECK(files_without(shared, SECRET) == 1);
    CHECK(sync_words_now(&words) && sync_words_read(buf_str(&words), root) == 0);
    buf_free(&words);
}

/**
 * Join with a device that has things of its own.
 * @param root (const u8*)
 * @return (void)
 */
static void joins(const u8* root) {
    u8 wrong[SYNC_ROOT] = {1};
    turn_to(&lap);
    mark("own");
    pinned("delta");
    CHECK(sync_begin(shared, wrong) == SYNC_WRONG_WORDS && state().state == SYNC_OFF);
    CHECK(sync_begin(shared, root) == SYNC_JOINED);
    run();
    CHECK(state().state == SYNC_FINE && state().n == 2);
    CHECK(marked("own") && marked(SECRET "-mark") && app.prof.set.theme == 2);
    CHECK(space_count() == 2 && !strcmp(app.prof.set.spaces.p[1].name, "Work"));
    CHECK(app.prof.set.spaces.p[1].color == 3);
    Tab *a = find_pinned("alpha"), *b = find_pinned("beta"), *c = find_pinned("gamma");
    CHECK(a && b && c && find_pinned("delta"));
    CHECK(a && a->space == 0 && b && b->space == 1 && c && c->space == 1);
    CHECK(c && c->folder && !strcmp(c->folder->name, "Projects") && b && !b->folder);
    CHECK(files_without(shared, SECRET) == 2);
}

/**
 * Change things on both devices, each while the other is off.
 * @return (void)
 */
static void both_change(void) {
    int at = profile_mark_find(&app.prof, S("https://own.example/"));
    CHECK(at >= 0);
    set_z(&app.prof.marks.p[at].title, S("renamed"));
    profile_save_marks(&app.prof);
    Tab* t = find_pinned("beta");
    if (t)
        win_close_tab(t->win, tabs_find(t->win, t));
    turn_to(&desk);
    CHECK(marked("renamed") && !marked("own") && !find_pinned("beta"));
    CHECK(find_pinned("alpha") && find_pinned("gamma") && find_pinned("delta"));
    app.prof.set.theme = 1;
    profile_save_settings(&app.prof);
    turn_to(&lap);
    CHECK(app.prof.set.theme == 1 && marked("renamed") && !find_pinned("beta"));
    const size_t n = app.prof.marks.n;
    turn_to(&desk);
    turn_to(&lap);
    CHECK(app.prof.marks.n == n && space_count() == 2);
}

/**
 * Notes and highlights go along; what was kept in a space with a lock does not.
 * @return (void)
 */
static void notes(void) {
    static const char* const url = "https://noted.example/";
    mark("noted");
    mark("locked");
    Keep* x = keeps_get(keeps_all(), str_c(url));
    x->when = 1700000000000;
    set_z(&x->note, S("a word about it"));
    CHECK(keep_high_add(x, &(KeepHigh){"marked", "before", "after", "why", 5}));
    CHECK(keeps_put(keeps_all(), x));
    Keep* shut  = keeps_get(keeps_all(), S("https://locked.example/"));
    shut->space = 77;
    set_z(&shut->note, S("not for others"));
    keeps_put(keeps_all(), shut);
    turn_to(&desk);
    x = keeps_find(keeps_all(), str_c(url));
    CHECK(x && !strcmp(x->note, "a word about it") && x->highs.n == 1 && x->when == 1700000000000);
    CHECK(x && x->highs.n && !strcmp(x->highs.p[0].note, "why"));
    CHECK(marked("locked") && !keeps_find(keeps_all(), S("https://locked.example/")));
    if (x) {
        set_z(&x->note, S("another word"));
        keeps_put(keeps_all(), x);
    }
    turn_to(&lap);
    x = keeps_find(keeps_all(), str_c(url));
    CHECK(x && !strcmp(x->note, "another word") && x->highs.n == 1);
    CHECK(!strcmp(keeps_find(keeps_all(), S("https://locked.example/"))->note, "not for others"));
    profile_mark_del(&app.prof, profile_mark_find(&app.prof, str_c(url)));
    turn_to(&desk);
    turn_to(&lap);
    turn_to(&desk);
    CHECK(!marked("noted"));
    CHECK(!keeps_find(keeps_all(), str_c(url)));
    turn_to(&lap);
}

/**
 * Exchange passwords and history, which are off until they are chosen.
 * @return (void)
 */
static void chosen(void) {
    const char* const site = "https://bank.example";
    turn_to(&desk);
    CHECK(vault_put(str_c(site), S("me"), S(SECRET "-pass")));
    HistEnt visit = {.url    = "https://visited.example/",
                     .title  = "Visited",
                     .last   = floor(wall_ms()),
                     .visits = 2};
    profile_merge_history(&app.prof, &visit, 1);
    turn_to(&lap);
    CHECK(!state().history && !state().passwords && vault_count() == 0);
    sync_choose('h', true);
    sync_choose('p', true);
    turn_to(&desk);
    const size_t before = app.prof.hist.n;
    sync_choose('h', true);
    sync_choose('p', true);
    run();
    CHECK(app.prof.hist.n >= before);
    CHECK(files_without(shared, SECRET) == 5);
    turn_to(&lap);
    CHECK(vault_count() == 1 && vault_at(0) && !strcmp(vault_at(0)->user, "me"));
    LoginSecret s;
    CHECK(vault_count() && vault_secret(vault_at(0)->id, &s));
    CHECK_STR(s.pass, S(SECRET "-pass"));
    login_secret_free(&s);
    bool seen = false;
    for (size_t i = 0; i < app.prof.hist.n; i++)
        seen |= !strcmp(app.prof.hist.p[i]->url, visit.url);
    CHECK(seen);
    CHECK(vault_remove(vault_at(0)->id));
    turn_to(&desk);
    CHECK(vault_count() == 0);
    files_without(desk.dir, SECRET "-pass");
    sync_choose('p', false);
    run();
    CHECK(files_without(shared, SECRET) == 5);
}

/**
 * Lose files of the profile: the other device must not lose anything, and they come back.
 * @return (void)
 */
static void losses(void) {
    char path[700];
    turn_to(&desk);
    Keep* x = keeps_get(keeps_all(), S("https://hold.example/"));
    mark("hold");
    set_z(&x->note, S("not to be lost"));
    CHECK(keeps_put(keeps_all(), x));
    run();
    turn_to(NULL);
    snprintf(path, sizeof path, "%s/keeps/list", desk.dir);
    CHECK(os_remove(path));
    snprintf(path, sizeof path, "%s/session", desk.dir);
    CHECK(os_remove(path));
    snprintf(path, sizeof path, "%s/bookmarks", desk.dir);
    CHECK(os_remove(path));
    turn_to(&desk);
    CHECK(find_pinned("alpha") && find_pinned("gamma") && marked("renamed"));
    x = keeps_find(keeps_all(), S("https://hold.example/"));
    CHECK(x && !strcmp(x->note, "not to be lost"));
    turn_to(&lap);
    CHECK(find_pinned("alpha") && find_pinned("gamma") && marked("renamed"));
    x = keeps_find(keeps_all(), S("https://hold.example/"));
    CHECK(x && !strcmp(x->note, "not to be lost"));
}

/**
 * Test that a damaged list does not win against what the devices know.
 * @return (void)
 */
static void damaged_list(void) {
    static const char* const urls[] = {"https://copied.example/", "https://twice.example/"};
    char path[700];
    Buf b = {0};
    turn_to(&desk);
    mark("copied");
    mark("twice");
    Keep* x = keeps_get(keeps_all(), str_c(urls[0]));
    x->when = 1700000000000;
    set_z(&x->note, S("second thoughts"));
    CHECK(keep_high_add(x, &(KeepHigh){"marked", "before", "after", "why", 5}));
    CHECK(keep_copy_write(keeps_all(), x, &(KeepCopy){.title = S("Copied"), .text = S("text")}));
    x       = keeps_get(keeps_all(), str_c(urls[1]));
    x->when = 1700000000000;
    set_z(&x->note, S("at first"));
    CHECK(keeps_put(keeps_all(), x));
    set_z(&x->note, S("second thoughts"));
    CHECK(keeps_put(keeps_all(), x));
    turn_to(&lap);
    x = keeps_find(keeps_all(), str_c(urls[0]));
    CHECK(x && x->highs.n == 1);
    turn_to(NULL);
    snprintf(path, sizeof path, "%s/keeps/list", desk.dir);
    CHECK(file_read(path, &b) && str_find(buf_str(&b), S("at first")) >= 0);
    for (ptrdiff_t at; (at = str_find(buf_str(&b), S("second thoughts"))) >= 0;)
        b.p[at] = 'x';
    CHECK(file_write(path, buf_str(&b)));
    buf_free(&b);
    Device* const both[] = {&desk, &lap};
    for (size_t d = 0; d < ARRAY_LEN(both); d++) {
        turn_to(both[d]);
        for (size_t i = 0; i < ARRAY_LEN(urls); i++) {
            x = keeps_find(keeps_all(), str_c(urls[i]));
            CHECK(x && str_find(str_c(x->note), S("second thoughts")) >= 0);
            CHECK(x && x->when == 1700000000000 && x->highs.n == !i);
        }
    }
}

/**
 * Have two windows show the same tabs: each is told once, and what comes is in both.
 * @return (void)
 */
static void two_windows(void) {
    app.prof.set.same_tabs = true;
    profile_save_settings(&app.prof);
    same_touch();
    app_pump(1);
    Win* two = win_new(NULL, true);
    win_resize(two, 1000, 700, 2);
    run();
    CHECK(two->same_in && app.wins.n == 2);
    pinned("epsilon");
    run();
    turn_to(&desk);
    CHECK(app.prof.set.same_tabs);
    CHECK(find_pinned("epsilon"));
    CHECK(find_pinned("alpha"));
    Tab* t = find_pinned("epsilon");
    win_close_tab(t->win, tabs_find(t->win, t));
    pinned("zeta");
    turn_to(&lap);
    CHECK(!find_pinned("epsilon"));
    CHECK(find_pinned("zeta"));
    CHECK(find_pinned("gamma"));
    CHECK(app.wins.n == 2 && app.wins.p[1]->same_in);
    CHECK(app.wins.p[0]->tabs.n == app.wins.p[1]->tabs.n);
    app.prof.set.same_tabs = false;
    profile_save_settings(&app.prof);
}

/**
 * Take the folder away for a while.
 * @return (void)
 */
static void unplugged(void) {
    char away[700];
    snprintf(away, sizeof away, "%s-away", shared);
    CHECK(!rename(shared, away));
    mark("meanwhile");
    run();
    CHECK(state().state == SYNC_NO_FOLDER);
    turn_to(NULL);
    CHECK(!rename(away, shared));
    turn_to(&lap);
    CHECK(state().state == SYNC_FINE);
    turn_to(&desk);
    CHECK(marked("meanwhile"));
    const int n = files_without(shared, SECRET);
    OsDir* d    = os_dir_open(shared);
    for (const char* name; (name = os_dir_next(d));) {
        snprintf(away, sizeof away, "%s/%s", shared, name);
        CHECK(os_remove(away));
    }
    os_dir_close(d);
    run();
    run();
    CHECK(n > 2 && files_without(shared, SECRET) == 2);
    turn_to(&lap);
    CHECK(files_without(shared, SECRET) == n);
}

/**
 * Have changes of others arrive while nothing can be shown: they are taken later.
 * @return (void)
 */
static void bad_moment(void) {
    turn_to(&desk);
    mark("unseen");
    open_on(&lap);
    sync_pump(now_ms());
    sync_now();
    sync_pump(now_ms());
    app.in_page++;
    for (int i = 0; i < 40; i++) {
        os_sleep(5);
        sync_pump(now_ms());
    }
    app.in_page--;
    CHECK(!marked("unseen"));
    run();
    CHECK(marked("unseen"));
}

/**
 * Forget deletions of pages that everybody had the time to hear of, and no others.
 * @return (void)
 */
static void old_deletions(void) {
    SyncLog l = {.me = 1};
    sync_history_note(&l);
    const size_t n = l.recs.n;
    for (int i = 0; i < 2; i++) {
        SyncRec* r = sync_put(&l, i ? "h:0000000000000001" : "h:0000000000000002", S("x"));
        sync_kill(&l, r);
        r->stamp -= i ? 200 * 864e5 : 100 * 864e5;
    }
    sync_history_note(&l);
    CHECK(l.recs.n == n + 1 && sync_find(&l, "h:0000000000000002"));
    CHECK(!sync_find(&l, "h:0000000000000001"));
    sync_free(&l);
}

/**
 * Remove a device: it stops, the others go on under a key that it does not have.
 * @param root (const u8*)
 * @return (void)
 */
static void removed(const u8* root) {
    turn_to(&third);
    CHECK(sync_begin(shared, root) == SYNC_JOINED);
    run();
    CHECK(marked("meanwhile") && state().n == 3);
    char* mine = str_dupz(str_c(state().name));
    sync_rename(S("Third one"));
    turn_to(&desk);
    u64 id = 0;
    for (size_t i = 0; i < state().n; i++)
        if (!strcmp(state().devices[i].name, "Third one"))
            id = sync_id_short(&state().devices[i].id);
    CHECK(id && sync_remove(id));
    run();
    CHECK(state().state == SYNC_FINE && state().n == 2);
    mark("later");
    turn_to(&third);
    CHECK(state().state == SYNC_REMOVED && !marked("later") && marked("meanwhile"));
    sync_end();
    CHECK(sync_begin(shared, root) == SYNC_WRONG_WORDS);
    turn_to(&lap);
    CHECK(state().state == SYNC_FINE && marked("later") && state().n == 2);
    mark("answer");
    turn_to(&desk);
    CHECK(marked("answer"));
    free(mine);
}

/**
 * Leave, and look what stays.
 * @return (void)
 */
static void ends(void) {
    const int n = files_without(shared, SECRET);
    char path[700];
    sync_end();
    CHECK(state().state == SYNC_OFF && files_without(shared, SECRET) < n);
    CHECK(marked("answer") && find_pinned("alpha") && !secret_stand_in.sync.n);
    snprintf(path, sizeof path, "%s/sync-m", desk.dir);
    CHECK(!os_exists(path));
    run();
    turn_to(&lap);
    CHECK(marked("answer") && find_pinned("alpha") && state().n == 1);
}

/**
 * Run all.
 * @return (int)
 */
int main(void) {
    u8 root[SYNC_ROOT];
    alarm(120);
    sync_every_ms = 50;
    sync_wait_ms = sync_history_ms = 0;
    CHECK(scratch_new(desk.dir, "cbsya") && scratch_new(lap.dir, "cbsyb") &&
          scratch_new(third.dir, "cbsyc") && scratch_new(shared, "cbsyf"));
    begins(root);
    joins(root);
    both_change();
    notes();
    chosen();
    losses();
    damaged_list();
    two_windows();
    unplugged();
    bad_moment();
    old_deletions();
    removed(root);
    ends();
    turn_to(NULL);
    CHECK(scratch_free(desk.dir) && scratch_free(lap.dir) && scratch_free(third.dir));
    scratch_free(shared);
    TEST_DONE();
}
