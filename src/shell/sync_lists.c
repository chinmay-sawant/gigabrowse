#include "sync.h"
#include <math.h>
#include <stdio.h>

#define HISTORY_FULL 20000
#define GONE_KNOWN (180 * 864e5)

enum { H_URL, H_TITLE, H_LAST, H_VISITS, H_TYPED, H_N };

/**
 * Write the key of a page: a number made of its address, so that a deleted one leaves none.
 * @param out (char[32])
 * @param url (Str)
 * @return (void)
 */
static void visit_key(char out[32], Str url) { sync_node_key(out, 'h', sync_hash(url, S(""), 0)); }

/**
 * Return when the page visited longest ago was visited, if the history is full: what is older has
 * gone by itself and was not deleted.
 * @return (f64) wall_ms; 0: it is not full
 */
static f64 oldest_kept(void) {
    const Profile* p = &app.prof;
    f64 least        = INFINITY;
    for (size_t i = 0; i < p->hist.n; i++)
        least = MIN(least, p->hist.p[i]->last);
    return p->hist.n >= HISTORY_FULL ? least : 0;
}

/**
 * Note the history as it is now.
 * @param l (SyncLog*)
 * @return (void)
 */
void sync_history_note(SyncLog* l) {
    const Profile* p = &app.prof;
    Map here         = {0};
    Buf val = {0}, hold = {0};
    const f64 least = oldest_kept(), old = wall_ms() - GONE_KNOWN;
    for (size_t i = 0; i < p->hist.n; i++) {
        const HistEnt* h = p->hist.p[i];
        char key[32], n[3][32];
        visit_key(key, str_c(h->url));
        snprintf(n[0], 32, "%.0f", h->last);
        snprintf(n[1], 32, "%u", h->visits);
        snprintf(n[2], 32, "%u", h->typed);
        val.n = 0;
        sync_value(&val, H_N,
                   (Str[]){str_c(h->url), str_c(h->title), str_c(n[0]), str_c(n[1]), str_c(n[2])});
        map_set(&here, str_c(key), (void*)h);
        SyncRec* r = sync_find(l, key);
        if (r && r->dead && !r->away && h->last <= r->stamp && r->by != l->me)
            continue;
        r = sync_put(l, key, buf_str(&val));
        if (r && !r->away && r->by == l->me)
            r->stamp = h->last;
    }
    for (size_t i = l->recs.n; i-- > 0;) {
        SyncRec* r = l->recs.p[i];
        Str f[H_N];
        if (r->key[0] == 'h' && r->dead && !r->away && r->stamp < old) {
            sync_forget(l, i);
            continue;
        }
        if (r->key[0] != 'h' || r->dead || r->away || map_has(&here, str_c(r->key)))
            continue;
        sync_fields(r, &hold, f, H_N);
        if (to_num(f[H_LAST]) < least)
            sync_forget(l, i);
        else
            sync_kill(l, r);
    }
    map_free(&here);
    buf_free(&val);
    buf_free(&hold);
}

/**
 * Choose the pages that were deleted elsewhere.
 * @param h (const HistEnt*)
 * @param ud (void*) Map* of their keys
 * @return (bool)
 */
static bool is_gone(const HistEnt* h, void* ud) {
    char key[32];
    visit_key(key, str_c(h->url));
    return map_has(ud, str_c(key));
}

/**
 * Make the history what the records say.
 * @param l (SyncLog*)
 * @return (void)
 */
void sync_history_show(SyncLog* l) {
    VEC(HistEnt) news = {0};
    Map gone          = {0};
    const f64 least   = oldest_kept();
    for (size_t i = l->recs.n; i-- > 0;) {
        SyncRec* r = l->recs.p[i];
        Str f[H_N];
        Buf hold = {0};
        if (r->key[0] != 'h' || !r->away)
            continue;
        r->away = false;
        if (r->dead) {
            map_set(&gone, str_c(r->key), l);
            continue;
        }
        sync_fields(r, &hold, f, H_N);
        if (to_num(f[H_LAST]) < least) {
            buf_free(&hold);
            sync_forget(l, i);
            continue;
        }
        vec_push(&news, (HistEnt){.url    = str_dupz(f[H_URL]),
                                  .title  = str_dupz(f[H_TITLE]),
                                  .last   = to_wall_ms(f[H_LAST]),
                                  .visits = (u32)CLAMP(to_num(f[H_VISITS]), 1, 1e9),
                                  .typed  = (u32)CLAMP(to_num(f[H_TYPED]), 0, 1e9)});
        buf_free(&hold);
    }
    if (gone.n) {
        HistList out = {0};
        profile_forget_where(&app.prof, is_gone, &gone, &out);
        hist_list_free(&out);
    }
    if (news.n)
        profile_merge_history(&app.prof, news.p, news.n);
    if (news.n || gone.n)
        pages_touch(LIB_HISTORY);
    for (size_t i = 0; i < news.n; i++) {
        free(news.p[i].url);
        free(news.p[i].title);
    }
    vec_free(&news);
    map_free(&gone);
}

enum { L_ORIGIN, L_USER, L_PASS, L_NOTE, L_OLD, L_MADE, L_USED, L_CHANGED, L_CODE, L_N };

typedef struct LoginNote {
    SyncLog* l;
    Map here;
} LoginNote;

/**
 * Note one account.
 * @param ud (void*) LoginNote*
 * @param r (const LoginRow*)
 * @return (void)
 */
static void note_login(void* ud, const LoginRow* r) {
    LoginNote* n = ud;
    char key[32], t[3][32];
    Buf val = {0}, hold = {0};
    Str old[L_N];
    sync_node_key(key, 'p', sync_hash(r->url, r->user, 0));
    map_set(&n->here, str_c(key), n);
    SyncRec* rec = sync_find(n->l, key);
    snprintf(t[0], 32, "%.0f", r->made);
    snprintf(t[1], 32, "%.0f", r->used);
    snprintf(t[2], 32, "%.0f", r->changed);
    const Str now[L_N] = {r->url,      r->user,     r->pass,     r->note, r->old,
                          str_c(t[0]), str_c(t[1]), str_c(t[2]), r->code};
    bool same          = rec && !rec->dead;
    if (same) {
        sync_fields(rec, &hold, old, L_N);
        for (int i = 0; i < L_N; i++)
            same &= i == L_USED || str_eq(old[i], now[i]);
    }
    if (same)
        rec->here = true;
    else {
        buf_reserve(
            &val, 2 * (r->url.n + r->user.n + r->pass.n + r->note.n + r->old.n + r->code.n) + 128);
        sync_value(&val, L_N, now);
        sync_put(n->l, key, buf_str(&val));
    }
    secret_free(&val);
    secret_free(&hold);
}

/**
 * Note the accounts as they are now.
 * @param l (SyncLog*)
 * @return (void)
 */
void sync_logins_note(SyncLog* l) {
    LoginNote n = {.l = l};
    l->waking &= !vault_count();
    if (vault_each(note_login, &n))
        for (size_t i = 0; i < l->recs.n; i++)
            if (l->recs.p[i]->key[0] == 'p' && !map_has(&n.here, str_c(l->recs.p[i]->key)))
                sync_kill(l, l->recs.p[i]);
    map_free(&n.here);
}

/**
 * List the accounts that were deleted elsewhere.
 * @param ud (void*) LoginNote*: its map gets Login.id by key
 * @param r (const LoginRow*)
 * @return (void)
 */
static void find_dead(void* ud, const LoginRow* r) {
    LoginNote* n = ud;
    char key[32];
    sync_node_key(key, 'p', sync_hash(r->url, r->user, 0));
    const SyncRec* rec = sync_find(n->l, key);
    if (!rec || !rec->away || !rec->dead)
        return;
    LoginRow* gone = xcalloc(1, sizeof *gone);
    gone->url      = str_c(str_dupz(r->url));
    gone->user     = str_c(str_dupz(r->user));
    map_set(&n->here, str_c(key), gone);
}

/**
 * Make the accounts what the records say.
 * @param l (SyncLog*)
 * @return (void)
 */
void sync_logins_show(SyncLog* l) {
    VEC(LoginRow) rows = {0};
    VEC(Buf) holds     = {0};
    LoginNote dead     = {.l = l};
    if (!vault_each(find_dead, &dead))
        return;
    for (size_t i = 0; i < l->recs.n; i++) {
        SyncRec* r = l->recs.p[i];
        Str f[L_N];
        if (r->key[0] != 'p' || !r->away)
            continue;
        if (r->dead) {
            const LoginRow* gone = map_get(&dead.here, str_c(r->key));
            if (gone)
                vec_push(&rows, *gone);
            continue;
        }
        vec_push(&holds, (Buf){0});
        const int n = sync_fields(r, &vec_last(&holds), f, L_N);
        vec_push(&rows, (LoginRow){.url     = f[L_ORIGIN],
                                   .user    = f[L_USER],
                                   .pass    = f[L_PASS],
                                   .note    = f[L_NOTE],
                                   .old     = f[L_OLD],
                                   .code    = n > L_CODE ? f[L_CODE] : (Str){0},
                                   .made    = to_wall_ms(f[L_MADE]),
                                   .used    = to_wall_ms(f[L_USED]),
                                   .changed = to_wall_ms(f[L_CHANGED])});
    }
    if (!rows.n || vault_merge(rows.p, rows.n)) {
        for (size_t i = 0; i < l->recs.n; i++)
            l->recs.p[i]->away &= l->recs.p[i]->key[0] != 'p';
        if (rows.n)
            pages_touch(LIB_PASSWORDS);
    }
    for (size_t i = 0; i < holds.n; i++)
        secret_free(&holds.p[i]);
    for (size_t i = 0; i < dead.here.cap; i++)
        if (dead.here.ents[i].used) {
            LoginRow* gone = dead.here.ents[i].val;
            free((char*)gone->url.p);
            free((char*)gone->user.p);
            free(gone);
        }
    map_free(&dead.here);
    vec_free(&holds);
    vec_free(&rows);
}
