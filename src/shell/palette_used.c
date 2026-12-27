#include "palette.h"
#include <stdio.h>

#define FILE_NAME "commands"

enum { LETTERS_MAX = 24, KEPT_MAX = 300, HINT_AFTER = 3 };

typedef struct Used {
    char* id;
    char* letters;
    int n;
    f64 last;
    bool hinted;
} Used;

static VEC(Used) g_used;
static char* g_of;

/**
 * Forget what was read.
 * @return (void)
 */
static void drop(void) {
    for (size_t i = 0; i < g_used.n; i++) {
        free(g_used.p[i].id);
        free(g_used.p[i].letters);
    }
    g_used.n = 0;
}

/**
 * Read the file of the profile of the ordinary windows, once.
 * @return (void)
 */
static void load(void) {
    const Profile* p = &app_home()->prof;
    const char* dir  = p->dir ? p->dir : "";
    if (g_of && !strcmp(g_of, dir))
        return;
    drop();
    free(g_of);
    g_of      = str_dupz(str_c(dir));
    Buf b     = {0};
    size_t at = 0;
    Str f[5];
    if (*dir && profile_read(p, FILE_NAME, &b))
        for (int n; (n = next_rec(&b, &at, f, 5)) > 0;)
            if (n == 5 && f[0].n && f[1].n <= LETTERS_MAX && g_used.n < KEPT_MAX)
                vec_push(&g_used, ((Used){.id      = str_dupz(f[0]),
                                          .letters = str_dupz(f[1]),
                                          .n       = (int)CLAMP(to_num(f[2]), 0, 1e6),
                                          .last    = to_wall_ms(f[3]),
                                          .hinted  = str_eq(f[4], S("1"))}));
    buf_free(&b);
}

/**
 * Write the file.
 * @return (void)
 */
static void save(void) {
    const Profile* p = &app_home()->prof;
    Buf b            = {0};
    for (size_t i = 0; i < g_used.n; i++) {
        const Used* u = &g_used.p[i];
        char n[16], last[32];
        snprintf(n, sizeof n, "%d", u->n);
        snprintf(last, sizeof last, "%.0f", u->last);
        put_rec(&b, 5,
                (Str[]){str_c(u->id), str_c(u->letters), str_c(n), str_c(last),
                        u->hinted ? S("1") : S("0")});
    }
    if (p->dir)
        profile_write(p, FILE_NAME, buf_str(&b));
    buf_free(&b);
}

/**
 * Find an entry.
 * @param id (const char*)
 * @param letters (Str)
 * @return (Used*) or NULL
 */
static Used* find(const char* id, Str letters) {
    for (size_t i = 0; i < g_used.n; i++)
        if (!strcmp(g_used.p[i].id, id) && str_ieq(str_c(g_used.p[i].letters), letters))
            return &g_used.p[i];
    return NULL;
}

/**
 * Count a choice, in the place of the oldest one when there are many.
 * @param id (const char*)
 * @param letters (Str)
 * @return (void)
 */
static void count(const char* id, Str letters) {
    Used* u    = find(id, letters);
    f64 latest = 0;
    if (!u && g_used.n >= KEPT_MAX) {
        size_t old = 0;
        for (size_t i = 1; i < g_used.n; i++)
            old = g_used.p[i].last < g_used.p[old].last ? i : old;
        free(g_used.p[old].id);
        free(g_used.p[old].letters);
        vec_remove(&g_used, old);
    }
    if (!u) {
        vec_push(&g_used, ((Used){.id = str_dupz(str_c(id)), .letters = str_dupz(letters)}));
        u = &vec_last(&g_used);
    }
    u->n++;
    for (size_t i = 0; i < g_used.n; i++)
        latest = MAX(latest, g_used.p[i].last + 1);
    u->last = MAX(latest, wall_ms());
}

/**
 * Remember that a command or a setting was chosen, and for which letters.
 * @param typed (Str)
 * @param id (const char*)
 * @return (void)
 */
void used_note(Str typed, const char* id) {
    if (app.prof.incognito || !*id)
        return;
    load();
    typed = str_trim(typed);
    count(id, S(""));
    if (typed.n && typed.n <= LETTERS_MAX)
        count(id, typed);
    save();
}

/**
 * Tell how much better something fits because it was chosen for these letters before, or for more
 * or fewer of them.
 * @param typed (Str)
 * @param id (const char*)
 * @return (f32)
 */
f32 used_boost(Str typed, const char* id) {
    f32 best = 0;
    load();
    typed = str_trim(typed);
    for (size_t i = 0; i < g_used.n && typed.n; i++) {
        const Used* u = &g_used.p[i];
        const Str had = str_c(u->letters);
        if (!had.n || strcmp(u->id, id))
            continue;
        const size_t both = MIN(had.n, typed.n);
        if (str_ieq(had, typed))
            best = MAX(best, 24 + (f32)MIN(u->n, 6));
        else if (both > 1 && str_ieq(str_sub(had, 0, both), str_sub(typed, 0, both)))
            best = MAX(best, 8);
    }
    return best;
}

/**
 * Return the commands that were chosen last.
 * @param i (int) 0 for the last one
 * @return (const char*) NULL after the first one ever; borrowed until the next used_note
 */
const char* used_recent(int i) {
    f64 before     = INFINITY;
    const Used* at = NULL;
    load();
    for (int k = 0; k <= i; k++) {
        at = NULL;
        for (size_t j = 0; j < g_used.n; j++) {
            const Used* u = &g_used.p[j];
            if (!*u->letters && u->last < before && (!at || u->last > at->last))
                at = u;
        }
        if (!at)
            return NULL;
        before = at->last;
    }
    return at->id;
}

/**
 * Tell whether it is time to say which keys a command has: it was chosen often, and that was not
 * said yet.
 * @param id (const char*)
 * @return (bool) true only once
 */
bool used_hint(const char* id) {
    load();
    Used* u = find(id, S(""));
    if (!u || u->hinted || u->n < HINT_AFTER || app.prof.incognito)
        return false;
    u->hinted = true;
    save();
    return true;
}

/**
 * Forget all of it, on the disk too.
 * @return (void)
 */
void used_clear(void) {
    load();
    drop();
    save();
}
