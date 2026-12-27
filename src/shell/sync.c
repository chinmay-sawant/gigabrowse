#include "sync_job.h"
#include "marks.h"
#include "os.h"
#include "package.h"
#include "window_priv.h"
#include <math.h>
#include <openssl/crypto.h>
#include <openssl/rand.h>
#include <stdio.h>

#define FIRST_WAIT 3000.
#define LOOK_AGAIN 250.
#define QUIT_WAIT 3000.
#define CONFIG "sync"

f64 sync_every_ms = 6e4, sync_wait_ms = 4000, sync_history_ms = 5 * 6e4;

enum { MAIN, HISTORY, PASSWORDS, PARTS };

typedef struct Part {
    bool on;
    bool joined;
    bool send;
    bool awake;
    f64 due;
    u32 gens[3];
} Part;

static struct {
    bool loaded, on;
    SyncState state;
    SyncKeys keys;
    SyncId me;
    char *folder, *name;
    u64 count;
    Part part[PARTS];
    VEC(SyncDevice) devices;
    VEC(SyncId) gone;
    f64 look;
    f64 last;
    bool session;
    bool open;
    bool working;
    pthread_t worker;
    SyncJob* job;
} g_sync;

/**
 * Return the name of the secret of this profile.
 * @param out (char*)
 * @param cap (size_t)
 * @return (const char*) out
 */
static const char* secret_name(char* out, size_t cap) {
    snprintf(out, cap, "sync:%s", app.prof.dir ? app.prof.dir : "in memory");
    return out;
}

/**
 * Store the secrets of this device.
 * @param k (const SyncKeys*) NULL: none any more
 * @return (bool)
 */
static bool secrets_put(const SyncKeys* k) {
    char name[2048];
    Buf t = {0};
    if (k) {
        buf_reserve(&t, 400);

        const struct {
            const u8* p;
            size_t n;
        } all[] = {
            {k->root, SYNC_ROOT}, {k->sign, SYNC_KEY}, {k->agree, SYNC_KEY}, {k->local, SYNC_KEY}};

        for (size_t i = 0; i < ARRAY_LEN(all); i++) {
            hex_put(&t, all[i].p, all[i].n);
            buf_putc(&t, ' ');
        }
        buf_printf(&t, "%u", k->epoch);
    }
    const bool ok = secret_write(secret_name(name, sizeof name), buf_str(&t)) == SECRET_OK;
    secret_free(&t);
    return ok;
}

/**
 * Read the secrets of this device.
 * @param k (SyncKeys*)
 * @return (bool)
 */
static bool secrets_get(SyncKeys* k) {
    char name[2048];
    Buf t            = {0};
    u8* const all[]  = {k->root, k->sign, k->agree, k->local};
    const size_t n[] = {SYNC_ROOT, SYNC_KEY, SYNC_KEY, SYNC_KEY};
    bool ok          = secret_read(secret_name(name, sizeof name), &t) == SECRET_OK;
    Str s            = buf_str(&t);
    for (size_t i = 0; ok && i < ARRAY_LEN(all); i++) {
        ok = s.n > 2 * n[i] && hex_read(str_sub(s, 0, 2 * n[i]), all[i], n[i]);
        s  = str_sub(s, 2 * n[i] + 1, s.n);
    }
    k->epoch = ok ? (u32)to_num(s) : 0;
    secret_free(&t);
    return ok;
}

/**
 * Write a file of this device into the profile, sealed.
 * @param name (const char*)
 * @param text (Str)
 * @return (bool)
 */
static bool local_put(const char* name, Str text) {
    Buf box = {0};
    bool ok = sync_local(&g_sync.keys, true, name, text, &box) &&
              profile_write(&app.prof, name, buf_str(&box));
    buf_free(&box);
    return ok;
}

/**
 * Read such a file.
 * @param name (const char*)
 * @param out (Buf*) empty; free it with secret_free
 * @return (bool)
 */
static bool local_get(const char* name, Buf* out) {
    Buf box = {0};
    bool ok = profile_read(&app.prof, name, &box) &&
              sync_local(&g_sync.keys, false, name, buf_str(&box), out);
    buf_free(&box);
    return ok;
}

/**
 * Save what this device knows about the group.
 * @return (void)
 */
static void config_save(void) {
    Buf t = {0};
    char n[3][32];
    snprintf(n[0], 32, "%llu", (unsigned long long)g_sync.count);
    snprintf(n[1], 32, "%d", (int)g_sync.state);
    put_rec(&t, 5,
            (Str[]){S("sync"), str_c(g_sync.folder), str_c(g_sync.name), str_c(n[0]), str_c(n[1])});
    for (int i = 0; i < PARTS; i++)
        if (g_sync.part[i].on)
            put_rec(&t, 4,
                    (Str[]){S("part"), str_sub(S(SYNC_PARTS), (size_t)i, (size_t)i + 1),
                            g_sync.part[i].joined ? S("1") : S("0"),
                            g_sync.part[i].send ? S("send") : S("")});
    for (size_t i = 0; i < g_sync.devices.n; i++) {
        const SyncDevice* d = &g_sync.devices.p[i];
        Buf id              = {0};
        hex_put(&id, d->id.sign, SYNC_KEY);
        hex_put(&id, d->id.agree, SYNC_KEY);
        snprintf(n[0], 32, "%.0f", d->when);
        put_rec(&t, 5,
                (Str[]){S("device"), buf_str(&id), str_c(d->name), str_c(n[0]),
                        d->late ? S("late") : S("")});
        buf_free(&id);
    }
    for (size_t i = 0; i < g_sync.gone.n; i++) {
        Buf id = {0};
        hex_put(&id, g_sync.gone.p[i].sign, SYNC_KEY);
        hex_put(&id, g_sync.gone.p[i].agree, SYNC_KEY);
        put_rec(&t, 2, (Str[]){S("gone"), buf_str(&id)});
        buf_free(&id);
    }
    local_put(CONFIG, buf_str(&t));
    buf_free(&t);
}

/**
 * Read the two keys of a device.
 * @param s (Str)
 * @param id (SyncId*)
 * @return (bool)
 */
static bool id_read(Str s, SyncId* id) {
    const size_t half = 2 * SYNC_KEY;
    return s.n == 2 * half && hex_read(str_sub(s, 0, half), id->sign, SYNC_KEY) &&
           hex_read(str_sub(s, half, s.n), id->agree, SYNC_KEY);
}

/**
 * Find a device, or make an entry for it.
 * @param id (const SyncId*)
 * @param make (bool)
 * @return (SyncDevice*) or NULL
 */
static SyncDevice* device_of(const SyncId* id, bool make) {
    for (size_t i = 0; i < g_sync.devices.n; i++)
        if (!memcmp(g_sync.devices.p[i].id.sign, id->sign, SYNC_KEY))
            return &g_sync.devices.p[i];
    if (!make || g_sync.devices.n >= SYNC_DEVICES)
        return NULL;
    vec_push(&g_sync.devices,
             (SyncDevice){.id = *id, .me = !memcmp(id->sign, g_sync.me.sign, SYNC_KEY)});
    return &vec_last(&g_sync.devices);
}

/**
 * Take over a line of the file of config_save.
 * @param f (const Str*)
 * @param n (int)
 * @return (void)
 */
static void config_line(const Str* f, int n) {
    SyncId id;
    if (n == 5 && str_eq(f[0], S("sync"))) {
        set_z(&g_sync.folder, f[1]);
        set_z(&g_sync.name, f[2]);
        g_sync.count = (u64)MAX(to_num(f[3]), 0);
        g_sync.state = (SyncState)CLAMP(to_num(f[4]), SYNC_FINE, SYNC_NEW_KEY);
    } else if (n == 4 && str_eq(f[0], S("part"))) {
        const ptrdiff_t i = f[1].n == 1 ? str_find(S(SYNC_PARTS), f[1]) : -1;
        if (i >= 0)
            g_sync.part[i] = (Part){.on = true, .joined = str_eq(f[2], S("1")), .send = f[3].n > 0};
    } else if (n == 5 && str_eq(f[0], S("device")) && id_read(f[1], &id)) {
        SyncDevice* d = device_of(&id, true);
        if (d) {
            set_z(&d->name, f[2]);
            d->when = to_wall_ms(f[3]);
            d->late = f[4].n > 0;
        }
    } else if (n == 2 && str_eq(f[0], S("gone")) && id_read(f[1], &id))
        vec_push(&g_sync.gone, id);
}

/**
 * Forget everything in memory.
 * @return (void)
 */
static void forget(void) {
    for (size_t i = 0; i < g_sync.devices.n; i++)
        free(g_sync.devices.p[i].name);
    vec_free(&g_sync.devices);
    vec_free(&g_sync.gone);
    free(g_sync.folder);
    free(g_sync.name);
    if (g_sync.job) {
        sync_job_clear(g_sync.job);
        sync_unsee(g_sync.job);
        free(g_sync.job);
    }
    OPENSSL_cleanse(&g_sync, sizeof g_sync);
}

/**
 * Read the state of the last run, if sync was set up.
 * @return (void)
 */
static void load(void) {
    char* path = app.prof.dir ? profile_path(&app.prof, CONFIG) : NULL;
    Buf t      = {0};
    Str f[5];
    size_t pos    = 0;
    g_sync.loaded = true;
    if (path && os_exists(path)) {
        g_sync.on    = true;
        g_sync.state = SYNC_NO_KEY;
        if (secrets_get(&g_sync.keys) && sync_id_of(&g_sync.keys, &g_sync.me) &&
            local_get(CONFIG, &t))
            for (int n; (n = next_rec(&t, &pos, f, 5)) > 0;)
                config_line(f, n);
        if (g_sync.state < SYNC_NO_KEY)
            g_sync.state = SYNC_FINE;
        for (int i = 0; i < PARTS; i++)
            g_sync.part[i].due = now_ms() + FIRST_WAIT;
        g_sync.look = now_ms() + FIRST_WAIT;
    }
    secret_free(&t);
    free(path);
}

/**
 * Tell whether files are exchanged now.
 * @return (bool)
 */
static bool active(void) { return g_sync.on && g_sync.state < SYNC_NO_KEY; }

/**
 * Tell whether a part can be read from the profile and written to it now.
 * @param i (int)
 * @return (bool)
 */
static bool can_do(int i) {
    return g_sync.part[i].on && (i != PASSWORDS || !vault_locked()) && sync_pins_ready();
}

/**
 * Return what tells whether the profile has changed.
 * @param i (int)
 * @param out (u32[3])
 * @return (void)
 */
static void gens_of(int i, u32 out[3]) {
    out[0] = i == MAIN ? app.prof.marks_gen : i == HISTORY ? app.prof.hist_gen : vault_gen();
    out[1] = i == MAIN ? app.prof.set_gen : 0;
    out[2] = i == MAIN && g_sync.session;
}

/**
 * Take what is in the profile into the records of a part.
 * @param i (int)
 * @param l (SyncLog*)
 * @return (void)
 */
static void note_all(int i, SyncLog* l) {
    if (i == MAIN) {
        sync_marks_note(l);
        sync_pins_note(l);
        sync_favs_note(l);
        sync_prefs_note(l);
    } else if (i == HISTORY)
        sync_history_note(l);
    else
        sync_logins_note(l);
}

/**
 * Bring the profile up to date with the records of a part.
 * @param i (int)
 * @param l (SyncLog*)
 * @return (void)
 */
static void show_all(int i, SyncLog* l) {
    if (i == MAIN) {
        sync_prefs_show(l);
        sync_marks_show(l);
        sync_pins_show(l);
        sync_favs_show(l);
    } else if (i == HISTORY)
        sync_history_show(l);
    else
        sync_logins_show(l);
}

/**
 * Do a round for a part.
 * @param i (int)
 * @param in (const SyncFile*) what others have; all are looked at, those of the part are used
 * @param n (size_t)
 * @return (void)
 */
static void round_of(int i, const SyncFile* in, size_t n) {
    Part* p           = &g_sync.part[i];
    const char name[] = {'s', 'y', 'n', 'c', '-', SYNC_PARTS[i], 0};
    SyncLog l         = {.me = sync_id_short(&g_sync.me)};
    Buf was = {0}, now = {0};
    if (local_get(name, &was) && !sync_read(&l, buf_str(&was), true))
        LOGW("sync", "the file %s is damaged; it is made again", name);
    l.settling = !p->joined;
    l.waking   = !p->awake;
    note_all(i, &l);
    l.settling = l.waking = false;
    p->awake              = true;
    for (size_t k = 0; k < n; k++)
        if (in[k].part == SYNC_PARTS[i] && in[k].body.n && !sync_read(&l, in[k].body, false))
            LOGW("sync", "a file from " STR_FMT " makes no sense", STR_ARG(in[k].name));
    show_all(i, &l);
    note_all(i, &l);
    p->send |= l.changed;
    p->joined = true;
    p->due    = INFINITY;
    if (i == MAIN) {
        app_save_session();
        g_sync.session = false;
    }
    gens_of(i, p->gens);
    sync_write(&l, true, &now);
    if (!str_eq(buf_str(&was), buf_str(&now)))
        local_put(name, buf_str(&now));
    if (p->send) {
        SyncOut o = {.part = SYNC_PARTS[i], .count = ++g_sync.count};
        sync_write(&l, false, &o.body);
        vec_push(&g_sync.job->out, o);
        config_save();
    }
    secret_free(&was);
    secret_free(&now);
    sync_free(&l);
}

/**
 * Note that a device is no longer one of ours.
 * @param id (const SyncId*)
 * @return (void)
 */
static void device_drop(const SyncId* id) {
    const SyncDevice* d = device_of(id, false);
    if (!d)
        return;
    free(d->name);
    vec_remove(&g_sync.devices, (size_t)(d - g_sync.devices.p));
}

/**
 * Go on under another root. All files are written again under their new names, the old ones go.
 * @param root (const u8*)
 * @return (void)
 */
static void adopt(const u8* root) {
    char name[SYNC_NAME + 1];
    for (int i = 0; i < PARTS; i++) {
        sync_file_name(&g_sync.keys, &g_sync.me, SYNC_PARTS[i], name);
        vec_push(&g_sync.job->away, str_dupz(str_c(name)));
        g_sync.part[i].send = g_sync.part[i].on;
        g_sync.part[i].due  = g_sync.part[i].on ? 0 : INFINITY;
    }
    memcpy(g_sync.keys.root, root, SYNC_ROOT);
    g_sync.keys.epoch++;
    for (size_t i = 0; i < g_sync.devices.n; i++)
        g_sync.devices.p[i].late = !g_sync.devices.p[i].me;
    sync_unsee(g_sync.job);
    if (!secrets_put(&g_sync.keys))
        LOGW("sync", "the new key could not be stored");
    g_sync.look = 0;
}

/**
 * Do what the letters say that came: go on under the root in it, or stop.
 * @param in (const SyncFile*)
 * @param n (size_t)
 * @return (bool) the files that came with them are of no use any more
 */
static bool read_letters(const SyncFile* in, size_t n) {
    u8 root[SYNC_ROOT] = {0}, other[SYNC_ROOT];
    SyncLetter says    = LETTER_BAD;
    for (size_t i = 0; i < n; i++) {
        if (in[i].part != 'l')
            continue;
        const SyncLetter is = sync_letter_read(&g_sync.keys, in[i].body, other);
        if (is == LETTER_BAD)
            continue;
        if (says == LETTER_ROOT && (is != says || memcmp(root, other, SYNC_ROOT)))
            says = LETTER_UNKNOWN;
        else {
            says = is;
            memcpy(root, other, SYNC_ROOT);
        }
        for (size_t k = g_sync.devices.n; k-- > 0;)
            if (sync_letter_removes(in[i].body, &g_sync.devices.p[k].id) &&
                !g_sync.devices.p[k].me) {
                vec_push(&g_sync.gone, g_sync.devices.p[k].id);
                device_drop(&g_sync.devices.p[k].id);
            }
    }
    if (says == LETTER_ROOT)
        adopt(root);
    else if (says != LETTER_BAD) {
        g_sync.state = says == LETTER_REMOVED ? SYNC_REMOVED : SYNC_NEW_KEY;
        memset(g_sync.keys.root, 0, SYNC_ROOT);
        secrets_put(&g_sync.keys);
    }
    return says != LETTER_BAD;
}

/**
 * Start the thread for the folder with what waits to be written.
 * @return (void)
 */
static void look_now(void) {
    SyncJob* j = g_sync.job;
    int want = 0, later = 0;
    memset(j->want, 0, sizeof j->want);
    memset(j->later, 0, sizeof j->later);
    for (int i = 0; i < PARTS; i++) {
        if (can_do(i))
            j->want[want++] = SYNC_PARTS[i];
        else if (g_sync.part[i].on)
            j->later[later++] = SYNC_PARTS[i];
    }
    j->keys   = g_sync.keys;
    j->folder = str_dupz(str_c(g_sync.folder));
    j->device = str_dupz(str_c(g_sync.name));
    j->net    = app.b ? browser_net(app.b) : NULL;
    atomic_store(&j->ready, false);
    g_sync.working = !pthread_create(&g_sync.worker, NULL, sync_work, j);
    if (!g_sync.working)
        sync_job_clear(j);
    g_sync.look = now_ms() + sync_every_ms;
}

/**
 * Bring the list of devices up to date with the files that are there. A device is in it as long as
 * it has a file, and leaves by deleting them. After a change of the key it has time to come back.
 * @return (void)
 */
static void list_devices(void) {
    SyncJob* j = g_sync.job;
    for (size_t i = 0; i < j->in.n; i++) {
        SyncDevice* d = device_of(&j->in.p[i].from, true);
        if (!d)
            continue;
        d->id   = j->in.p[i].from;
        d->late = false;
        if (j->in.p[i].when >= d->when) {
            d->when = j->in.p[i].when;
            set_z(&d->name, j->in.p[i].name);
        }
    }
    for (size_t i = g_sync.devices.n; i-- > 0;) {
        bool there = g_sync.devices.p[i].me || g_sync.devices.p[i].late;
        for (int k = 0; !there && k < PARTS; k++) {
            char name[SYNC_NAME + 1];
            sync_file_name(&g_sync.keys, &g_sync.devices.p[i].id, SYNC_PARTS[k], name);
            const SyncSeen* s = map_get(&j->seen, str_c(name));
            there             = s && s->round == j->round;
        }
        if (!there)
            device_drop(&g_sync.devices.p[i].id);
    }
}

/**
 * See to it that what the folder lacks of this device is written again: it was not there, was full,
 * or somebody has deleted the file.
 * @return (void)
 */
static void send_again(void) {
    const SyncJob* j = g_sync.job;
    for (int i = 0; i < PARTS; i++) {
        Part* p = &g_sync.part[i];
        char name[SYNC_NAME + 1];
        sync_file_name(&g_sync.keys, &g_sync.me, SYNC_PARTS[i], name);
        const SyncSeen* s = map_get(&j->seen, str_c(name));
        p->send |= p->on && p->joined && j->there && !(s && s->round == j->round);
        if (p->on && p->send)
            p->due = MIN(p->due, now_ms() + sync_every_ms);
    }
}

/**
 * Leave out what comes from devices that were removed.
 * @return (void)
 */
static void drop_strangers(void) {
    SyncJob* j  = g_sync.job;
    size_t kept = 0;
    for (size_t i = 0; i < j->in.n; i++) {
        bool gone = false;
        for (size_t k = 0; k < g_sync.gone.n; k++)
            gone |= !memcmp(g_sync.gone.p[k].sign, j->in.p[i].from.sign, SYNC_KEY);
        if (gone)
            sync_file_free(&j->in.p[i]);
        else
            j->in.p[kept++] = j->in.p[i];
    }
    j->in.n = kept;
}

/**
 * Take over what the thread has found.
 * @return (void)
 */
static void look_done(void) {
    SyncJob* j        = g_sync.job;
    const size_t many = g_sync.devices.n;
    pthread_join(g_sync.worker, NULL);
    g_sync.working = false;
    for (size_t i = 0; i < j->out.n; i++)
        if (j->out.p[i].done)
            g_sync.part[str_find_ch(S(SYNC_PARTS), j->out.p[i].part)].send = false;
    g_sync.state = !j->there ? SYNC_NO_FOLDER : j->cannot ? SYNC_NO_WRITE : SYNC_FINE;
    drop_strangers();
    if (j->there) {
        list_devices();
        g_sync.last = floor(wall_ms());
    }
    send_again();
    SyncJob done = *j;
    *j           = (SyncJob){.seen = done.seen, .round = done.round};
    bool missed  = false;
    if (!read_letters(done.in.p, done.in.n))
        for (int i = 0; i < PARTS; i++) {
            bool any = false;
            for (size_t k = 0; k < done.in.n; k++)
                any |= done.in.p[k].part == SYNC_PARTS[i] && done.in.p[k].body.n;
            if (any && can_do(i))
                round_of(i, done.in.p, done.in.n);
            else
                missed |= any && g_sync.part[i].on;
        }
    if (missed)
        sync_unsee(j);
    if (done.in.n || done.out.n || many != g_sync.devices.n)
        config_save();
    done.seen = (Map){0};
    sync_job_clear(&done);
    if (j->out.n || j->away.n)
        g_sync.look = 0;
    sync_page_stale();
}

/**
 * Look whether the profile has changed since the last round, and when to do something about it.
 * @param now (f64)
 * @return (void)
 */
static void watch(f64 now) {
    for (int i = 0; i < PARTS; i++) {
        Part* p = &g_sync.part[i];
        u32 gens[3];
        gens_of(i, gens);
        if (p->on && isinf(p->due) && memcmp(gens, p->gens, sizeof gens))
            p->due = now + (i == HISTORY ? sync_history_ms : sync_wait_ms);
    }
}

/**
 * Do the rounds that are due, and look at the folder when it is time or something waits for it.
 * @param now (f64)
 * @return (f64) when to call again
 */
static f64 step(f64 now) {
    if (g_sync.working) {
        if (!atomic_load(&g_sync.job->ready))
            return now + LOOK_AGAIN;
        look_done();
        if (!active())
            return INFINITY;
    }
    f64 next        = INFINITY;
    const bool open = can_do(PASSWORDS);
    if (open && !g_sync.open)
        g_sync.look = 0;
    g_sync.open = open;
    watch(now);
    for (int i = 0; i < PARTS; i++) {
        Part* p = &g_sync.part[i];
        if (!p->on || !(now >= p->due)) {
            next = p->on ? MIN(next, p->due) : next;
            continue;
        }
        if (can_do(i))
            round_of(i, NULL, 0);
        else if (i != PASSWORDS)
            next = MIN(next, now + 1000);
    }
    if (now >= g_sync.look || g_sync.job->out.n || g_sync.job->away.n)
        look_now();
    return MIN(next, g_sync.working ? now + LOOK_AGAIN : g_sync.look);
}

/**
 * Keep in step with the folder, if the user has set that up.
 * @param now (f64) now_ms
 * @return (f64) when to call again
 */
f64 sync_pump(f64 now) {
    if (app.prof.incognito)
        return INFINITY;
    if (!g_sync.loaded)
        load();
    if (!active())
        return INFINITY;
    if (!g_sync.job)
        g_sync.job = xcalloc(1, sizeof *g_sync.job);
    return step(now);
}

/**
 * Say that the pinned tabs may have changed.
 * @return (void)
 */
void sync_changed(void) { g_sync.session = true; }

/**
 * Have everything exchanged now, because the user says so.
 * @return (void)
 */
void sync_now(void) {
    for (int i = 0; i < PARTS; i++)
        if (g_sync.part[i].on)
            g_sync.part[i].due = 0;
    g_sync.look = 0;
    plat_wake();
}

/**
 * Wait for the thread, but not for ever: a folder on a network may not answer.
 * @param ms (f64)
 * @return (bool) it is done
 */
static bool wait_for(f64 ms) {
    const f64 end = now_ms() + ms;
    while (g_sync.working && !atomic_load(&g_sync.job->ready) && now_ms() < end)
        os_sleep(5);
    return !g_sync.working || atomic_load(&g_sync.job->ready);
}

/**
 * Write down what has changed since the last round, before the browser ends.
 * @return (void)
 */
void sync_flush(void) {
    if (!g_sync.loaded || !active() || !g_sync.job || !sync_pins_ready() || !wait_for(QUIT_WAIT))
        return;
    if (g_sync.working)
        look_done();
    if (!active())
        return;
    g_sync.session = true;
    watch(0);
    for (int i = 0; i < PARTS; i++)
        if (g_sync.part[i].on && !isinf(g_sync.part[i].due) && can_do(i))
            round_of(i, NULL, 0);
    if (!g_sync.job->out.n)
        return;
    look_now();
    if (wait_for(QUIT_WAIT) && g_sync.working)
        look_done();
}

/**
 * Stop, when the browser ends.
 * @return (void)
 */
void sync_close(void) {
    if (wait_for(QUIT_WAIT)) {
        if (g_sync.working)
            pthread_join(g_sync.worker, NULL);
    } else {
        atomic_store(&g_sync.job->net, NULL);
        pthread_detach(g_sync.worker);
        g_sync.job = NULL;
    }
    if (g_sync.on && g_sync.state != SYNC_NO_KEY)
        config_save();
    forget();
}

/**
 * Tell how it goes.
 * @param out (SyncStatus*) borrowed until the next pump
 * @return (void)
 */
void sync_status(SyncStatus* out) {
    if (!g_sync.loaded && !app.prof.incognito)
        load();
    *out = (SyncStatus){.state     = g_sync.on ? g_sync.state : SYNC_OFF,
                        .folder    = g_sync.folder,
                        .name      = g_sync.name,
                        .busy      = g_sync.working || !g_sync.last,
                        .history   = g_sync.part[HISTORY].on,
                        .passwords = g_sync.part[PASSWORDS].on,
                        .waits     = g_sync.part[PASSWORDS].on && vault_locked(),
                        .last      = g_sync.last,
                        .devices   = g_sync.devices.p,
                        .n         = g_sync.devices.n};
}

/**
 * Tell whether a root is that of a group whose files are in a folder, and was not changed since.
 * @param folder (const char*)
 * @param root (const u8*)
 * @return (bool)
 */
static bool root_fits(const char* folder, const u8* root) {
    SyncJob j = {.folder = str_dupz(str_c(folder)), .device = str_dupz(S(""))};
    bool any = false, old = false;
    memcpy(j.keys.root, root, SYNC_ROOT);
    sync_work(&j);
    for (size_t i = 0; i < j.in.n; i++)
        *(j.in.p[i].part == 'l' ? &old : &any) = true;
    sync_job_clear(&j);
    sync_unsee(&j);
    return any && !old;
}

/**
 * Begin with a folder.
 * @param folder (const char*) that is there
 * @param root (const u8*) of the group whose files are in it; NULL: a new group
 * @return (SyncAnswer)
 */
SyncAnswer sync_begin(const char* folder, const u8* root) {
    SyncKeys k = {0};
    Buf name   = {0};
    char* path = str_dupz(str_c(folder));
    if (!os_make_dir(path)) {
        free(path);
        return SYNC_BAD_FOLDER;
    }
    if (root && !root_fits(path, root)) {
        free(path);
        return SYNC_WRONG_WORDS;
    }
    if (g_sync.on)
        sync_end();
    if (g_sync.on) {
        free(path);
        return SYNC_BAD_FOLDER;
    }
    if (root)
        memcpy(k.root, root, SYNC_ROOT);
    if ((!root && RAND_priv_bytes(k.root, SYNC_ROOT) != 1) || !sync_keys_new(&k) ||
        !sync_id_of(&k, &g_sync.me) || !secrets_put(&k)) {
        free(path);
        return SYNC_NO_STORE;
    }
    os_computer(&name);
    g_sync.loaded = g_sync.on = true;
    g_sync.state              = SYNC_FINE;
    g_sync.keys               = k;
    g_sync.folder             = path;
    g_sync.name               = str_dupz(str_cut(buf_str(&name), 60));
    g_sync.job                = xcalloc(1, sizeof *g_sync.job);
    for (int i = 0; i < PARTS; i++)
        g_sync.part[i] = (Part){.on = i == MAIN, .joined = !root, .due = i ? INFINITY : 0};
    device_of(&g_sync.me, true)->name = str_dupz(str_c(g_sync.name));
    config_save();
    buf_free(&name);
    OPENSSL_cleanse(&k, sizeof k);
    plat_wake();
    return SYNC_JOINED;
}

/**
 * Delete files of this device from the folder.
 * @param parts (const char*)
 * @return (void)
 */
static void take_back(const char* parts) {
    char name[SYNC_NAME + 1];
    for (; *parts && g_sync.folder; parts++) {
        Buf b = {0};
        sync_file_name(&g_sync.keys, &g_sync.me, *parts, name);
        buf_printf(&b, "%s/%s", g_sync.folder, name);
        buf_putc(&b, 0);
        os_remove(b.p);
        buf_free(&b);
    }
}

/**
 * Delete a file that this device has kept about a part.
 * @param name (const char*)
 * @return (void)
 */
static void local_drop(const char* name) {
    char* path = profile_path(&app.prof, name);
    if (app.prof.dir)
        os_remove(path);
    free(path);
}

/**
 * Leave the group. What is in the profile stays there; the files of this device go.
 * @return (void)
 */
void sync_end(void) {
    if (!wait_for(QUIT_WAIT))
        return;
    if (g_sync.working)
        pthread_join(g_sync.worker, NULL);
    g_sync.working = false;
    if (g_sync.state < SYNC_NO_KEY)
        take_back(SYNC_PARTS);
    secrets_put(NULL);
    if (app.prof.dir) {
        static const char* const names[] = {CONFIG, "sync-m", "sync-h", "sync-p"};
        for (size_t i = 0; i < ARRAY_LEN(names); i++)
            local_drop(names[i]);
    }
    forget();
    g_sync.loaded = true;
}

/**
 * Choose whether the history or the passwords go along.
 * @param part (char) 'h' or 'p'
 * @param on (bool)
 * @return (void)
 */
void sync_choose(char part, bool on) {
    const ptrdiff_t i = str_find_ch(S(SYNC_PARTS), part);
    if (i <= MAIN || !active() || g_sync.part[i].on == on || !wait_for(QUIT_WAIT))
        return;
    if (g_sync.working)
        look_done();
    g_sync.part[i] = (Part){.on = on, .due = on ? 0 : INFINITY};
    if (!on) {
        const char name[] = {'s', 'y', 'n', 'c', '-', part, 0}, only[] = {part, 0};
        take_back(only);
        if (app.prof.dir)
            local_drop(name);
    }
    if (g_sync.job)
        sync_unsee(g_sync.job);
    config_save();
    sync_now();
}

/**
 * Call this device something else.
 * @param name (Str)
 * @return (void)
 */
void sync_rename(Str name) {
    name = str_cut(str_trim(name), 60);
    if (!name.n || !active())
        return;
    set_z(&g_sync.name, name);
    set_z(&device_of(&g_sync.me, true)->name, name);
    g_sync.part[MAIN].send = true;
    config_save();
    sync_now();
}

/**
 * Remove a device: the others get a new key, which it does not. What it has read it still knows.
 * @param device (u64) sync_id_short
 * @return (bool) false when the folder cannot be written now
 */
bool sync_remove(u64 device) {
    VEC(SyncId) stay = {0};
    SyncId gone      = {0};
    bool found = false, ok = false;
    u8 root[SYNC_ROOT];
    Buf body = {0}, box = {0}, path = {0};
    char name[SYNC_NAME + 1];
    if (!active() || !g_sync.job || !wait_for(QUIT_WAIT))
        return false;
    if (g_sync.working)
        look_done();
    for (size_t i = 0; i < g_sync.devices.n; i++) {
        const SyncDevice* d = &g_sync.devices.p[i];
        if (sync_id_short(&d->id) == device && !d->me) {
            gone  = d->id;
            found = true;
        } else if (!d->me)
            vec_push(&stay, d->id);
    }
    if (found && active() && RAND_priv_bytes(root, SYNC_ROOT) == 1) {
        sync_letter_write(root, stay.p, stay.n, &gone, 1, &body);
        sync_file_name(&g_sync.keys, &g_sync.me, 'l', name);
        buf_printf(&path, "%s/%s", g_sync.folder, name);
        buf_putc(&path, 0);
        ok = body.n &&
             sync_file_seal(&g_sync.keys, 'l', ++g_sync.count, str_c(g_sync.name), buf_str(&body),
                            &box) &&
             file_replace(path.p, buf_str(&box), true);
    }
    if (ok) {
        for (const char* p = SYNC_PARTS; *p; p++) {
            sync_file_name(&g_sync.keys, &gone, *p, name);
            vec_push(&g_sync.job->away, str_dupz(str_c(name)));
        }
        vec_push(&g_sync.gone, gone);
        device_drop(&gone);
        adopt(root);
        config_save();
        sync_now();
    }
    OPENSSL_cleanse(root, sizeof root);
    buf_free(&body);
    buf_free(&box);
    buf_free(&path);
    vec_free(&stay);
    return ok;
}

/**
 * Write the words that let another device in.
 * @param out (Buf*)
 * @return (bool)
 */
bool sync_words_now(Buf* out) {
    if (!active())
        return false;
    sync_words_of(g_sync.keys.root, out);
    return true;
}
