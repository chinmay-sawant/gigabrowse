#include "sync_job.h"
#include "os.h"
#include <openssl/crypto.h>
#include <stdio.h>

#define FILES_MAX 512
#define SIZE_MAX_ (100u << 20)

/**
 * Tell whether a name can be one of sync_file_name.
 * @param name (const char*)
 * @return (bool)
 */
static bool name_fits(const char* name) {
    int n = 0;
    while (ch_digit(name[n]) || (name[n] >= 'a' && name[n] <= 'f'))
        n++;
    return n == SYNC_NAME && !name[n];
}

/**
 * Write the path of a file of the folder.
 * @param b (Buf*) emptied; ends with a NUL
 * @param folder (const char*)
 * @param name (const char*)
 * @return (const char*)
 */
static const char* path_to(Buf* b, const char* folder, const char* name) {
    b->n = 0;
    buf_printf(b, "%s/%s", folder, name);
    buf_putc(b, 0);
    return b->p;
}

/**
 * Tell whether a folder has files of a group in it.
 * @param folder (const char*)
 * @return (bool)
 */
bool sync_has_group(const char* folder) {
    OsDir* d = os_dir_open(folder);
    bool any = false;
    for (const char* name; !any && (name = os_dir_next(d));)
        any = name_fits(name);
    os_dir_close(d);
    return any;
}

/**
 * Write a file that waits, and delete one.
 * @param j (SyncJob*)
 * @return (void)
 */
static void write_all(SyncJob* j) {
    Buf path = {0};
    char name[SYNC_NAME + 1];
    SyncId me;
    if (!sync_id_of(&j->keys, &me))
        return;
    for (size_t i = 0; i < j->out.n; i++) {
        SyncOut* o = &j->out.p[i];
        Buf box    = {0};
        sync_file_name(&j->keys, &me, o->part, name);
        o->done = sync_file_seal(&j->keys, o->part, o->count, str_c(j->device), buf_str(&o->body),
                                 &box) &&
                  file_replace(path_to(&path, j->folder, name), buf_str(&box), true);
        j->cannot |= !o->done;
        buf_free(&box);
    }
    for (size_t i = 0; i < j->away.n; i++)
        os_remove(path_to(&path, j->folder, j->away.p[i]));
    buf_free(&path);
}

/**
 * Read a file unless it is as it was when it was read last.
 * @param j (SyncJob*)
 * @param name (const char*)
 * @return (void)
 */
static void read_one(SyncJob* j, const char* name) {
    Buf path = {0}, data = {0};
    OsStat st;
    path_to(&path, j->folder, name);
    SyncSeen* seen = map_get(&j->seen, str_c(name));
    const bool ok  = os_stat(path.p, &st) && st.file && st.size <= SIZE_MAX_;
    if (ok && seen)
        seen->round = j->round;
    if (!ok || (seen && !seen->later && seen->mtime == st.mtime && seen->size == st.size &&
                seen->id == st.id)) {
        buf_free(&path);
        return;
    }
    SyncFile f = {0};
    if (file_read(path.p, &data)) {
        if (!seen) {
            seen = xcalloc(1, sizeof *seen);
            map_set(&j->seen, str_c(name), seen);
        }
        const bool opens = sync_file_open(&j->keys, name, buf_str(&data), &f);
        *seen            = (SyncSeen){.mtime = st.mtime,
                                      .size  = st.size,
                                      .id    = st.id,
                                      .round = j->round,
                                      .opens = opens,
                                      .part  = f.part,
                                      .from  = f.from};

        const bool wanted = opens && (f.part == 'l' || strchr(j->want, f.part));
        seen->later       = opens && !wanted && strchr(j->later, f.part) != NULL;
        if (!wanted) {
            f.body = S("");
            if (f.plain.n && f.name.p) {
                Buf only = {0};
                buf_puts(&only, f.name);
                f.name = str_n(only.p, only.n);
                secret_free(&f.plain);
                f.plain = only;
            }
        }
        if (opens) {
            vec_push(&j->in, f);
            f = (SyncFile){0};
        }
    }
    sync_file_free(&f);
    buf_free(&data);
    buf_free(&path);
}

/**
 * Write what waits, then read what is new.
 * @param ud (void*) SyncJob*
 * @return (void*) NULL
 */
void* sync_work(void* ud) {
    SyncJob* j       = ud;
    VEC(char*) names = {0};
    OsStat st;
    j->round++;
    j->there = os_stat(j->folder, &st) && st.dir;
    if (j->there) {
        write_all(j);
        OsDir* d = os_dir_open(j->folder);
        for (const char* name; names.n < FILES_MAX && (name = os_dir_next(d));)
            if (name_fits(name))
                vec_push(&names, str_dupz(str_c(name)));
        os_dir_close(d);
        for (size_t i = 0; i < names.n; i++) {
            read_one(j, names.p[i]);
            free(names.p[i]);
        }
    }
    vec_free(&names);
    atomic_store(&j->ready, true);
    Net* net = atomic_load(&j->net);
    if (net)
        net_nudge(net);
    return NULL;
}

/**
 * Forget what was read, so that all is read again.
 * @param j (SyncJob*)
 * @return (void)
 */
void sync_unsee(SyncJob* j) {
    for (size_t i = 0; i < j->seen.cap; i++)
        if (j->seen.ents[i].used)
            free(j->seen.ents[i].val);
    map_free(&j->seen);
    j->seen = (Map){0};
}

/**
 * Free what a round has left, but not what it remembers.
 * @param j (SyncJob*)
 * @return (void)
 */
void sync_job_clear(SyncJob* j) {
    for (size_t i = 0; i < j->in.n; i++)
        sync_file_free(&j->in.p[i]);
    for (size_t i = 0; i < j->out.n; i++)
        secret_free(&j->out.p[i].body);
    for (size_t i = 0; i < j->away.n; i++)
        free(j->away.p[i]);
    vec_free(&j->in);
    vec_free(&j->out);
    vec_free(&j->away);
    OPENSSL_cleanse(&j->keys, sizeof j->keys);
    free(j->folder);
    free(j->device);
    j->folder = j->device = NULL;
    j->cannot             = false;
}
