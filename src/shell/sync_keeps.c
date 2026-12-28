#include "keeps.h"
#include "sync.h"
#include "window_priv.h"
#include <stdio.h>

enum { K_URL, K_WHEN, K_READ, K_KIND, K_NOTE, K_HIGHS, PER_HIGH = KEEP_HIGH_FIELDS };

enum { FIELDS = K_HIGHS + PER_HIGH * KEEP_HIGHS_MOST };

/**
 * Write what is known about a page as the value of a record.
 * @param x (const Keep*)
 * @param out (Buf*)
 * @return (void)
 */
static void value_of(const Keep* x, Buf* out) {
    char num[3][32], (*when)[32] = xcalloc(x->highs.n + 1, sizeof *when);
    Str* f = xcalloc(FIELDS, sizeof *f);
    int n  = K_HIGHS;
    snprintf(num[0], 32, "%.0f", x->when);
    snprintf(num[1], 32, "%.0f", x->read);
    snprintf(num[2], 32, "%d", (int)x->kind);
    f[K_URL]  = str_c(x->url);
    f[K_WHEN] = str_c(num[0]);
    f[K_READ] = str_c(num[1]);
    f[K_KIND] = str_c(num[2]);
    f[K_NOTE] = str_c(x->note);
    n += keep_highs_put(x, f + n, when);
    out->n = 0;
    sync_value(out, n, f);
    free(f);
    free(when);
}

/**
 * Add the highlights of one version to those of another, and join their notes.
 * @param a (Str*) FIELDS
 * @param n (int) how many of them there are
 * @param b (const Str*)
 * @param nb (int)
 * @param mem (Arena*) for the notes
 * @return (int) how many fields a has then
 */
static int join_highs(Str* a, int n, const Str* b, int nb, Arena* mem) {
    for (int i = K_HIGHS; i + PER_HIGH <= nb; i += PER_HIGH) {
        int at = K_HIGHS;
        while (at < n &&
               !(str_eq(a[at], b[i]) && str_eq(a[at + 1], b[i + 1]) && str_eq(a[at + 2], b[i + 2])))
            at += PER_HIGH;
        if (at < n) {
            Buf note = {0};
            sync_join_notes(a[at + 3], b[i + 3], &note);
            a[at + 3] = arena_str(mem, buf_str(&note));
            buf_free(&note);
        } else if (n + PER_HIGH <= FIELDS) {
            memcpy(&a[n], &b[i], PER_HIGH * sizeof *a);
            n += PER_HIGH;
        }
    }
    return n;
}

/**
 * Make one version of two about a page, with the notes and highlights of both.
 * @param win (SyncRec*) gets it
 * @param lose (const SyncRec*)
 * @return (void)
 */
void sync_keeps_meet(SyncRec* win, const SyncRec* lose) {
    Buf ha = {0}, hb = {0}, note = {0}, out = {0};
    Arena mem = {0};
    Str *a = xcalloc(FIELDS, sizeof *a), *b = xcalloc(FIELDS, sizeof *b);
    int n        = sync_fields(win, &ha, a, FIELDS);
    const int nb = sync_fields(lose, &hb, b, FIELDS);
    if (n >= K_HIGHS && nb >= K_HIGHS) {
        n = join_highs(a, n - (n - K_HIGHS) % PER_HIGH, b, nb, &mem);
        sync_join_notes(a[K_NOTE], b[K_NOTE], &note);
        a[K_NOTE] = buf_str(&note);
        a[K_WHEN] = to_num(a[K_WHEN]) > 0 ? a[K_WHEN] : b[K_WHEN];
        a[K_READ] = to_num(b[K_READ]) > to_num(a[K_READ]) ? b[K_READ] : a[K_READ];
        sync_value(&out, n, a);
        while (out.n > SYNC_VALUE_MAX && n > K_HIGHS) {
            n -= PER_HIGH;
            out.n = 0;
            sync_value(&out, n, a);
        }
        buf_free(&win->val);
        win->val = out;
    }
    free(a);
    free(b);
    arena_free(&mem);
    buf_free(&ha);
    buf_free(&hb);
    buf_free(&note);
}

/**
 * Leave only the address in the record of a page that is kept no longer.
 * @param r (SyncRec*)
 * @return (void)
 */
static void forget_text(SyncRec* r) {
    Str f[K_HIGHS];
    Buf hold = {0}, val = {0};
    sync_fields(r, &hold, f, K_HIGHS);
    sync_value(&val, K_HIGHS, (Str[]){f[K_URL], S("0"), S("0"), S("0"), S("")});
    r->val.n = 0;
    buf_puts(&r->val, buf_str(&val));
    buf_free(&val);
    buf_free(&hold);
}

/**
 * Take over a record that others have changed.
 * @param k (Keeps*)
 * @param f (const Str*)
 * @param n (int)
 * @return (void)
 */
static void take(Keeps* k, const Str* f, int n) {
    Keep* x = keeps_get(k, f[K_URL]);
    if (x->space)
        return;
    x->when = to_wall_ms(f[K_WHEN]);
    x->read = MAX(x->read, to_wall_ms(f[K_READ]));
    x->kind = (KeepKind)CLAMP(to_num(f[K_KIND]), 0, KEEP_KINDS - 1);
    x->gone = 0;
    set_z(&x->note, str_cut(f[K_NOTE], KEEP_NOTE_MOST));
    keep_highs_take(x, f + K_HIGHS, n - K_HIGHS);
}

/**
 * Complete what a damaged list says about a page with what its record says.
 * @param k (Keeps*)
 * @param x (Keep*)
 * @param r (const SyncRec*) or NULL
 * @return (void)
 */
static void clear_doubt(Keeps* k, Keep* x, const SyncRec* r) {
    x->doubt = false;
    if (!r || r->dead || r->away)
        return;
    SyncRec all = {0}, mine = {0};
    Buf hold = {0};
    Str* f   = xcalloc(FIELDS, sizeof *f);
    buf_puts(&all.val, buf_str(&r->val));
    value_of(x, &mine.val);
    sync_keeps_meet(&all, &mine);
    const int n = sync_fields(&all, &hold, f, FIELDS);
    if (n >= K_HIGHS && str_eq(f[K_URL], str_c(x->url)))
        take(k, f, n);
    free(f);
    buf_free(&hold);
    buf_free(&all.val);
    buf_free(&mine.val);
}

/**
 * Note what is known about pages; what a damaged list lacks comes back from the records.
 * @param l (SyncLog*)
 * @return (void)
 */
void sync_keeps_note(SyncLog* l) {
    Keeps* k = keeps_all();
    Map here = {0}, marked = {0};
    Buf val   = {0};
    bool news = false;
    for (size_t i = 0; i < app.prof.marks.n; i++)
        map_set(&marked, str_c(app.prof.marks.p[i].url), l);
    for (size_t i = 0; i < k->all.n; i++) {
        Keep* x = k->all.p[i];
        char key[32];
        if (x->space || !map_has(&marked, str_c(x->url)))
            continue;
        sync_node_key(key, 'n', sync_hash(str_c(x->url), S(""), 0));
        if (x->doubt) {
            clear_doubt(k, x, sync_find(l, key));
            news = true;
        }
        if (x->when <= 0 && !*x->note && !x->highs.n)
            continue;
        map_set(&here, str_c(key), l);
        value_of(x, &val);
        sync_put(l, key, buf_str(&val));
    }
    for (size_t i = l->recs.n; i-- > 0;) {
        SyncRec* r = l->recs.p[i];
        if (r->key[0] != 'n' || r->dead || r->away || map_has(&here, str_c(r->key)))
            continue;
        if (k->lost && r->here) {
            r->here = false;
            r->away = true;
            continue;
        }
        sync_kill(l, r);
        if (r->dead)
            forget_text(r);
    }
    k->lost = false;
    if (news) {
        k->gen++;
        keeps_write(k);
    }
    map_free(&here);
    map_free(&marked);
    buf_free(&val);
}

/**
 * Bring what is known about pages up to date with the records.
 * @param l (SyncLog*)
 * @return (void)
 */
void sync_keeps_show(SyncLog* l) {
    Buf hold = {0};
    if (!sync_waits(l, 'n'))
        return;
    Keeps* k = keeps_all();
    Str* f   = xcalloc(FIELDS, sizeof *f);
    for (size_t i = 0; i < l->recs.n; i++) {
        const SyncRec* r = l->recs.p[i];
        if (r->key[0] != 'n' || !r->away)
            continue;
        const int n = sync_fields(r, &hold, f, FIELDS);
        if (n < K_HIGHS || !f[K_URL].n)
            continue;
        if (!r->dead)
            take(k, f, n);
        else if (profile_mark_find(&app.prof, f[K_URL]) < 0)
            keeps_drop(k, f[K_URL]);
    }
    sync_shown(l, 'n');
    k->gen++;
    keeps_write(k);
    pages_touch(LIB_BOOKMARKS);
    free(f);
    buf_free(&hold);
}
