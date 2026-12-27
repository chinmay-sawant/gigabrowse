#include "marks.h"
#include "sync.h"
#include "window_priv.h"
#include <stdio.h>

/**
 * Note the bookmarks as they are now. Those that have no id yet get one.
 * @param l (SyncLog*)
 * @return (void)
 */
void sync_marks_note(SyncLog* l) {
    Profile* p      = &app.prof;
    SyncNodes nodes = {0};
    bool news       = false;
    for (size_t i = 0; i < p->marks.n; i++) {
        const Bookmark* m = &p->marks.p[i];
        const bool folder = mark_is_folder(m);
        vec_push(&nodes, (SyncNode){.id     = m->id,
                                    .up     = marks_up(p, (int)i),
                                    .folder = folder,
                                    .what   = str_c(folder ? m->title : m->url),
                                    .f      = {folder ? S("") : str_c(m->title)}});
    }
    sync_tree_note(l, 'b', &nodes);
    for (size_t i = 0; i < nodes.n; i++) {
        news |= p->marks.p[i].id != nodes.p[i].id;
        p->marks.p[i].id = nodes.p[i].id;
    }
    if (news)
        profile_save_marks(p);
    vec_free(&nodes);
}

/**
 * Tell whether anything of a kind was changed by others and is not shown yet; if not, nothing has
 * to be done. A deleted thing that was never here needs no more than to be known.
 * @param l (const SyncLog*)
 * @param kind (char)
 * @return (bool)
 */
bool sync_waits(const SyncLog* l, char kind) {
    for (size_t i = 0; i < l->recs.n; i++)
        if (l->recs.p[i]->away && l->recs.p[i]->key[0] == kind)
            return true;
    return false;
}

/**
 * Note that everything of a kind is shown now.
 * @param l (SyncLog*)
 * @param kind (char)
 * @return (void)
 */
void sync_shown(SyncLog* l, char kind) {
    for (size_t i = 0; i < l->recs.n; i++)
        if (l->recs.p[i]->key[0] == kind)
            l->recs.p[i]->away = false;
}

/**
 * Make the bookmarks what the records say.
 * @param l (SyncLog*)
 * @return (void)
 */
void sync_marks_show(SyncLog* l) {
    Profile* p = &app.prof;
    SyncTree t = {0};
    Map shut   = {0};
    if (!sync_waits(l, 'b'))
        return;
    sync_tree_list(l, 'b', &t);
    for (size_t i = 0; i < p->marks.n; i++) {
        char key[32];
        sync_node_key(key, 'b', p->marks.p[i].id);
        if (p->marks.p[i].shut)
            map_set(&shut, str_c(key), p);
    }
    MarkList now = {0};
    for (size_t i = 0; i < t.all.n; i++) {
        const SyncLeaf* x = &t.all.p[i];
        const int level   = x->in < 0 ? 0 : now.p[x->in].level + 1;
        const Str url = x->folder ? S("") : x->what, title = x->folder ? x->what : x->f[0];
        vec_push(&now, (Bookmark){.url   = str_dupz(url),
                                  .title = str_dupz(title.n ? title
                                                    : url.n ? url
                                                            : S("Folder")),
                                  .level = (u8)MIN(level, MARK_LEVELS),
                                  .shut  = map_has(&shut, str_c(x->rec->key)),
                                  .id    = x->id});
    }
    for (size_t i = 0; i < p->marks.n; i++) {
        free(p->marks.p[i].url);
        free(p->marks.p[i].title);
    }
    p->marks.n = 0;
    for (size_t i = 0; i < now.n; i++)
        vec_push(&p->marks, now.p[i]);
    marks_repair(p);
    profile_save_marks(p);
    marks_changed();
    pages_touch(LIB_BOOKMARKS);
    sync_shown(l, 'b');
    vec_free(&now);
    sync_tree_free(&t);
    map_free(&shut);
}

/**
 * Note the favorites as they are now. Whose sign-ins one has is a matter of a device.
 * @param l (SyncLog*)
 * @return (void)
 */
void sync_favs_note(SyncLog* l) {
    SyncNodes nodes = {0};
    for (size_t i = 0; i < app.prof.set.favs.n; i++) {
        const Fav* f = &app.prof.set.favs.p[i];
        vec_push(&nodes, (SyncNode){.up = -1, .what = str_c(f->url), .f = {str_c(f->title)}});
    }
    sync_tree_note(l, 'f', &nodes);
    vec_free(&nodes);
}

/**
 * Make the favorites what the records say, as far as there is room.
 * @param l (SyncLog*)
 * @return (void)
 */
void sync_favs_show(SyncLog* l) {
    Settings* s = &app.prof.set;
    SyncTree t  = {0};
    if (!sync_waits(l, 'f'))
        return;
    sync_tree_list(l, 'f', &t);
    size_t done = 0;
    for (size_t i = 0; i < t.all.n; i++) {
        const SyncLeaf* x = &t.all.p[i];
        size_t at         = done;
        while (at < s->favs.n && !str_eq(str_c(s->favs.p[at].url), x->what))
            at++;
        if (at == s->favs.n) {
            Settings made = {0};
            if (done >= FAV_MAX || !fav_push(&made, x->what, x->f[0], -1))
                continue;
            vec_push(&s->favs, made.favs.p[0]);
            vec_free(&made.favs);
        }
        const Fav f = s->favs.p[at];
        vec_remove(&s->favs, at);
        vec_insert(&s->favs, done, f);
        set_z(&s->favs.p[done++].title, x->f[0]);
        x->rec->away = false;
    }
    while (s->favs.n > done)
        fav_cut(s, (int)s->favs.n - 1);
    for (size_t i = 0; i < l->recs.n; i++)
        l->recs.p[i]->away &= l->recs.p[i]->key[0] != 'f' || !l->recs.p[i]->dead;
    sync_tree_free(&t);
    profile_save_settings(&app.prof);
    favs_fit();
    session_touch();
}
