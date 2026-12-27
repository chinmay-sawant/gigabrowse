#include "arrange.h"
#include "foldtree.h"
#include "live.h"
#include "pick.h"
#include "same.h"
#include "window_priv.h"
#include <limits.h>
#include <stdlib.h>

/**
 * Return a copy of a text that may be missing.
 * @param s (const char*) or NULL
 * @return (char*) or NULL
 */
static char* copy_of(const char* s) { return s ? str_dupz(str_c(s)) : NULL; }

/**
 * Free what an item holds.
 * @param x (Item*)
 * @return (void)
 */
static void item_free(Item* x) {
    free(x->name);
    for (int k = 0; k < x->n; k++) {
        free(x->page[k].home);
        free(x->page[k].home_title);
    }
}

/**
 * Return a copy of an item with texts of its own.
 * @param x (const Item*)
 * @return (Item)
 */
static Item item_copy(const Item* x) {
    Item c = *x;
    c.name = copy_of(x->name);
    for (int k = 0; k < x->n; k++) {
        c.page[k].home       = copy_of(x->page[k].home);
        c.page[k].home_title = copy_of(x->page[k].home_title);
    }
    return c;
}

/**
 * Free a list.
 * @param l (Order*)
 * @return (void)
 */
void order_free(Order* l) {
    for (size_t i = 0; i < l->items.n; i++)
        item_free(&l->items.p[i]);
    vec_free(&l->items);
}

/**
 * Copy a list.
 * @param from (const Order*)
 * @param to (Order*) empty
 * @return (void)
 */
void order_copy(const Order* from, Order* to) {
    vec_reserve(&to->items, from->items.n);
    for (size_t i = 0; i < from->items.n; i++)
        vec_push(&to->items, item_copy(&from->items.p[i]));
}

/**
 * Drop the pointers to tabs, which may be gone when the list is used again; their ids stay.
 * @param l (Order*)
 * @return (void)
 */
void order_forget(Order* l) {
    for (size_t i = 0; i < l->items.n; i++)
        for (int k = 0; k < l->items.p[i].n; k++)
            l->items.p[i].page[k].t = NULL;
}

/**
 * Write down a row of tabs.
 * @param t (const Tab*) that stands for its view
 * @return (Item)
 */
static Item row_of(const Tab* t) {
    Item x = {.up     = t->folder ? t->folder->id : 0,
              .level  = level_in(t->folder),
              .space  = t->space,
              .pinned = t->pinned,
              .on     = t->picked && pick_live(t->win),
              .n      = split_count(t),
              .lead   = split_pane(t),
              .view   = t->split ? t->split->id : t->view,
              .plan   = t->split ? t->split->plan : split_plan(1)};
    for (int k = 0; k < x.n; k++) {
        Tab* m    = split_tab(t, k);
        x.page[k] = (RowPage){m->id, m, copy_of(m->home), copy_of(m->home_title)};
    }
    return x;
}

/**
 * Take down how the tabs and folders of a window stand, and which of them are chosen.
 * @param w (Win*)
 * @param out (Order*) empty
 * @return (void)
 */
void order_take(Win* w, Order* out) {
    vec_reserve(&out->items, w->tabs.n + w->folders.list.n);
    pick_frame(w);
    for (int s = 0; s < space_count(); s++) {
        Rows r = {0};
        rows_list(w, s, &r);
        for (size_t i = 0; i < r.n; i++) {
            const Folder* f = r.p[i].f;
            if (r.p[i].t)
                vec_push(&out->items, row_of(r.p[i].t));
            else
                vec_push(&out->items, (Item){.folder = f->id,
                                             .up     = f->up ? f->up->id : 0,
                                             .level  = f->level,
                                             .space  = s,
                                             .pinned = true,
                                             .on     = f->chosen,
                                             .shut   = f->shut,
                                             .live   = f->live,
                                             .till   = f->till,
                                             .sync   = f->sync,
                                             .name   = copy_of(f->name)});
        }
        vec_free(&r);
    }
    for (size_t i = 0; i < w->tabs.n; i++)
        if (!w->tabs.p[i]->pinned && split_leads(w->tabs.p[i]))
            vec_push(&out->items, row_of(w->tabs.p[i]));
}

/**
 * Find the head of a folder.
 * @param l (const Order*)
 * @param folder (int) Folder.id
 * @return (int) its index, or -1
 */
int order_index(const Order* l, int folder) {
    for (size_t i = 0; folder && i < l->items.n && l->items.p[i].pinned; i++)
        if (l->items.p[i].folder == folder)
            return (int)i;
    return -1;
}

/**
 * Return the index after an item and all that is in it.
 * @param l (const Order*)
 * @param i (int)
 * @return (int)
 */
int order_end(const Order* l, int i) {
    const Item* x = &l->items.p[i++];
    while (x->folder && (size_t)i < l->items.n && l->items.p[i].pinned &&
           l->items.p[i].space == x->space && l->items.p[i].level > x->level)
        i++;
    return i;
}

/**
 * Return where the next row of a folder goes, or the next pinned one of a space.
 * @param l (const Order*)
 * @param up (int) Folder.id, or 0 for the space
 * @param space (int)
 * @return (int)
 */
int order_last(const Order* l, int up, int space) {
    int at = order_index(l, up);
    if (at >= 0)
        return order_end(l, at);
    for (at = 0; (size_t)at < l->items.n; at++)
        if (!l->items.p[at].pinned || l->items.p[at].space > space)
            break;
    return at;
}

/**
 * Bring the levels up to date; what says that it is in a folder that is not around it is in none.
 * @param l (Order*)
 * @return (bool) false when a folder is too deep
 */
static bool relevel(Order* l) {
    int around[FOLDER_DEPTH + 1], n = 0, space = -1;
    for (size_t i = 0; i < l->items.n; i++) {
        Item* x = &l->items.p[i];
        n       = x->pinned && x->space == space ? n : 0;
        space   = x->space;
        while (n > 0 && around[n - 1] != x->up)
            n--;
        x->up    = n ? x->up : 0;
        x->level = n;
        if (x->folder && n >= FOLDER_DEPTH)
            return false;
        if (x->folder)
            around[n++] = x->folder;
    }
    return true;
}

/**
 * Tell how many items from one on go along when it is moved: a chosen folder with all that is in
 * it, or a chosen row.
 * @param l (const Order*)
 * @param i (int)
 * @param pins (bool) to a place where folders can be
 * @param which (int) MOVE_
 * @return (int) 0 when it stays
 */
static int moving(const Order* l, int i, bool pins, int which) {
    const Item* x = &l->items.p[i];
    if (!x->on || !(which & (x->pinned ? MOVE_PINNED : MOVE_OTHERS)) || (x->folder && !pins))
        return 0;
    return order_end(l, i) - i;
}

/**
 * Give a moved item what its new place is.
 * @param x (Item*)
 * @param to (const Target*)
 * @param root (bool) it is not in a folder that is moved
 * @return (void)
 */
static void settle_item(Item* x, const Target* to, bool root) {
    x->up     = root ? to->up : x->up;
    x->space  = to->space;
    x->pinned = to->pinned;
    for (int k = 0; !to->pinned && k < x->n; k++) {
        free(x->page[k].home);
        free(x->page[k].home_title);
        x->page[k].home = x->page[k].home_title = NULL;
    }
}

/**
 * Put the chosen rows and folders in one place, in the order they have.
 * @param l (Order*)
 * @param to (Target)
 * @param which (int) MOVE_
 * @return (bool) false when nothing is chosen, when the place is in a chosen folder, or folders
 *                would get too deep: the list is of no use then
 */
bool order_move(Order* l, Target to, int which) {
    int before = to.before >= 0 ? to.before
                 : to.pinned    ? order_last(l, to.up, to.space)
                                : (int)l->items.n;
    int home = order_index(l, to.up), at = 0;
    Order rest = {0}, moved = {0};
    bool ok = !to.up || home >= 0;
    vec_reserve(&rest.items, l->items.n);
    for (int i = 0; i < (int)l->items.n;) {
        int n = moving(l, i, to.pinned, which);
        ok    = ok && !(home >= i && home < i + n);
        for (int k = 0; k < n; k++) {
            settle_item(&l->items.p[i + k], &to, !k);
            vec_push(&moved.items, l->items.p[i + k]);
        }
        if (!n) {
            at += i < before;
            vec_push(&rest.items, l->items.p[i]);
        }
        i += MAX(1, n);
    }
    l->items.n = 0;
    for (int i = 0; i <= (int)rest.items.n; i++) {
        for (size_t k = 0; i == at && k < moved.items.n; k++)
            vec_push(&l->items, moved.items.p[k]);
        if (i < (int)rest.items.n)
            vec_push(&l->items, rest.items.p[i]);
    }
    ok = ok && moved.items.n;
    vec_free(&rest.items);
    vec_free(&moved.items);
    return relevel(l) && ok;
}

/**
 * Add an empty folder.
 * @param l (Order*)
 * @param before (int) index
 * @param up (int) Folder.id that it is in, or 0
 * @param space (int)
 * @param name (Str)
 * @return (int) its Folder.id, which no other one has
 */
int order_folder(Order* l, int before, int up, int space, Str name) {
    Item x = {.folder = folder_new_id(),
              .up     = up,
              .space  = space,
              .pinned = true,
              .name   = str_dupz(name)};
    vec_insert(&l->items, (size_t)before, x);
    relevel(l);
    return x.folder;
}

/**
 * Make one view of the chosen rows, where the first of them is that is not pinned, or the first of
 * all when they all are.
 * @param l (Order*)
 * @return (bool) false when they are too many pages, or less than two
 */
bool order_join(Order* l) {
    int at = -1, n = 0, pins = 0, rows = 0;
    for (size_t i = 0; i < l->items.n; i++) {
        const Item* x = &l->items.p[i];
        if (!x->on || x->folder)
            continue;
        at = at < 0 || (l->items.p[at].pinned && !x->pinned) ? (int)i : at;
        n += x->n;
        pins += x->pinned;
        rows++;
    }
    if (rows < 2 || n > PANE_MAX)
        return false;
    Item all = {.space  = l->items.p[at].space,
                .up     = pins == rows ? l->items.p[at].up : 0,
                .pinned = pins == rows,
                .n      = n,
                .plan   = split_plan(n)};
    int left = 0, k = 0;
    for (int i = 0; i < (int)l->items.n; i++) {
        Item x = l->items.p[i];
        if (!x.on || x.folder) {
            l->items.p[left++] = x;
            continue;
        }
        for (int p = 0; p < x.n; p++)
            all.page[k++] = x.page[p];
        if (i == at)
            at = left++;
    }
    l->items.p[at] = all;
    l->items.n     = (size_t)left;
    return true;
}

/**
 * Move the chosen rows of a list to another one, with the heads of the folders they are in. A
 * folder that would have lost all its tabs goes along.
 * @param from (Order*)
 * @param out (Order*) empty
 * @return (void)
 */
void order_part(Order* from, Order* out) {
    int left = 0, n                     = (int)from->items.n;
    int around[FOLDER_DEPTH + 1], depth = 0;
    int told = 0;
    for (int i = 0; i < n; i++) {
        Item x   = from->items.p[i];
        bool all = false, any = false;
        for (int k = i + 1, end = x.folder ? order_end(from, i) : 0; k < end; k++)
            if (!from->items.p[k].folder) {
                all = (all || !any) && from->items.p[k].on;
                any = true;
            }
        depth = MIN(depth, x.level);
        told  = MIN(told, depth);
        if (x.folder ? !(x.on || all) : !x.on) {
            if (x.folder)
                around[depth++] = left;
            from->items.p[left++] = x;
            continue;
        }
        for (; told < depth; told++) {
            Item head = item_copy(&from->items.p[around[told]]);
            head.live = 0;
            head.till = 0;
            vec_push(&out->items, head);
        }
        for (int end = order_end(from, i); i < end; i++)
            vec_push(&out->items, from->items.p[i]);
        i--;
    }
    from->items.n = (size_t)left;
    relevel(from);
    relevel(out);
}

/**
 * Find the folder of a list that stands for one of another: the same one, or one of its name in the
 * same place.
 * @param l (const Order*)
 * @param x (const Item*) with `up` as in l
 * @return (int) its Folder.id, or 0
 */
static int same_folder(const Order* l, const Item* x) {
    int at = order_index(l, x->folder);
    if (at >= 0 && l->items.p[at].space == x->space)
        return x->folder;
    for (size_t i = 0; i < l->items.n && l->items.p[i].pinned; i++) {
        const Item* y = &l->items.p[i];
        if (y->folder && y->up == x->up && y->space == x->space && !strcmp(y->name, x->name) &&
            (!x->live || x->live == y->live))
            return y->folder;
    }
    return 0;
}

/**
 * Add the rows of another list: each at the end of the folder it had there, or of its kind.
 * @param l (Order*)
 * @param part (const Order*)
 * @return (void)
 */
void order_add(Order* l, const Order* part) {
    int as[FOLDER_DEPTH + 1] = {0};
    for (size_t i = 0; i < part->items.n; i++) {
        Item x = part->items.p[i];
        x.up   = x.level > 0 ? as[x.level - 1] : 0;
        x.on   = false;
        int is = x.folder ? same_folder(l, &x) : 0;
        if (!is) {
            if (x.folder && order_index(l, x.folder) >= 0)
                x.folder = folder_new_id();
            is      = x.folder;
            x       = item_copy(&x);
            int at  = x.pinned ? order_last(l, x.up, x.space) : (int)l->items.n;
            int up  = order_index(l, x.up);
            x.level = up >= 0 ? l->items.p[up].level + 1 : 0;
            vec_insert(&l->items, (size_t)at, x);
        }
        if (x.folder)
            as[part->items.p[i].level] = is;
    }
}

/**
 * Order numbers, for qsort and bsearch.
 * @param a (const void*) int*
 * @param b (const void*) int*
 * @return (int)
 */
static int by_number(const void* a, const void* b) {
    int x = *(const int*)a, y = *(const int*)b;
    return (x > y) - (x < y);
}

/**
 * List the ids of all tabs of a list, sorted.
 * @param l (const Order*)
 * @param out (Ids*)
 * @return (void)
 */
static void list_ids(const Order* l, Ids* out) {
    for (size_t i = 0; i < l->items.n; i++)
        for (int k = 0; k < l->items.p[i].n; k++)
            vec_push(out, l->items.p[i].page[k].id);
    if (out->n)
        qsort(out->p, out->n, sizeof *out->p, by_number);
}

/**
 * Tell whether a number is in a sorted list.
 * @param v (const Ids*)
 * @param id (int)
 * @return (bool)
 */
static bool has_id(const Ids* v, int id) {
    return v->n && bsearch(&id, v->p, v->n, sizeof *v->p, by_number);
}

/**
 * Take a page out of a row; the others of its view get its room.
 * @param x (Item*)
 * @param k (int)
 * @return (void)
 */
void order_drop_page(Item* x, int k) {
    free(x->page[k].home);
    free(x->page[k].home_title);
    if (x->n > 1)
        split_remove(&x->plan, k);
    for (int i = k; i < x->n - 1; i++)
        x->page[i] = x->page[i + 1];
    x->n--;
    x->lead = x->lead > k || x->lead >= x->n ? MAX(0, x->lead - 1) : x->lead;
}

/**
 * Take the rows out that have no pages left.
 * @param l (Order*)
 * @param folders (bool) and the folders that have nothing in them
 * @return (void)
 */
void order_strip(Order* l, bool folders) {
    size_t left = 0;
    for (size_t i = 0; i < l->items.n; i++)
        if (l->items.p[i].folder || l->items.p[i].n)
            l->items.p[left++] = l->items.p[i];
    l->items.n = left;
    for (int i = (int)l->items.n; folders && i-- > 0;)
        if (l->items.p[i].folder && order_end(l, i) == i + 1) {
            item_free(&l->items.p[i]);
            vec_remove(&l->items, (size_t)i);
        }
}

/**
 * Take the tabs out of a list that are in another one, and folders that are empty then.
 * @param l (Order*)
 * @param gone (const Order*)
 * @param folders (const Ids*) which ones, by Folder.id; or NULL
 * @return (void)
 */
void order_drop(Order* l, const Order* gone, const Ids* folders) {
    Ids ids = {0};
    list_ids(gone, &ids);
    for (size_t i = 0; i < l->items.n; i++)
        for (int k = l->items.p[i].n; k-- > 0;)
            if (has_id(&ids, l->items.p[i].page[k].id))
                order_drop_page(&l->items.p[i], k);
    vec_free(&ids);
    order_strip(l, false);
    for (int i = (int)l->items.n; folders && i-- > 0;) {
        bool goes = false;
        for (size_t k = 0; l->items.p[i].folder && k < folders->n; k++)
            goes |= folders->p[k] == l->items.p[i].folder;
        if (!goes || order_end(l, i) > i + 1)
            continue;
        item_free(&l->items.p[i]);
        vec_remove(&l->items, (size_t)i);
    }
}

/**
 * List the folders of a list.
 * @param l (const Order*)
 * @param out (Ids*)
 * @return (void)
 */
void order_folders(const Order* l, Ids* out) {
    for (size_t i = 0; i < l->items.n; i++)
        if (l->items.p[i].folder)
            vec_push(out, l->items.p[i].folder);
}

/**
 * Order tabs by id, for qsort and bsearch.
 * @param a (const void*) Tab**
 * @param b (const void*) Tab**
 * @return (int)
 */
static int by_id(const void* a, const void* b) {
    int x = (*(Tab* const*)a)->id, y = (*(Tab* const*)b)->id;
    return (x > y) - (x < y);
}

/**
 * Add what a window has and a list does not know: it came later and stays.
 * @param l (Order*)
 * @param w (Win*)
 * @param but (int) Folder.id of the one that does not
 * @return (void)
 */
static void add_later(Order* l, Win* w, int but) {
    Order now = {0};
    Ids ids   = {0};
    list_ids(l, &ids);
    order_take(w, &now);
    for (size_t i = 0; i < now.items.n; i++) {
        Item* x = &now.items.p[i];
        for (int k = x->n; k-- > 0;)
            if (has_id(&ids, x->page[k].id)) {
                order_drop_page(x, k);
                x->view = 0;
            }
        if (x->folder ? x->folder == but || order_index(l, x->folder) >= 0 : !x->n)
            continue;
        Item c  = item_copy(x);
        int up  = order_index(l, c.up);
        up      = up >= 0 && l->items.p[up].space == c.space ? up : -1;
        c.up    = up >= 0 ? c.up : 0;
        c.level = up >= 0 ? l->items.p[up].level + 1 : 0;
        int at  = c.pinned ? order_last(l, c.up, c.space) : (int)l->items.n;
        vec_insert(&l->items, (size_t)at, c);
    }
    vec_free(&ids);
    order_free(&now);
}

/**
 * Find a tab by its number in a list that is in the order of these.
 * @param all (const Tabs*)
 * @param id (int)
 * @return (size_t) its index, or all->v.n
 */
static size_t index_of(const Tabs* all, int id) {
    Tab key = {.id = id}, *p = &key;
    Tab** t = all->v.n ? bsearch(&p, all->v.p, all->v.n, sizeof p, by_id) : NULL;
    return t ? (size_t)(t - all->v.p) : all->v.n;
}

/**
 * Find the tabs of a list that was kept again, in whatever windows they are now, and add what one
 * window has got since. Tabs that were closed are taken out.
 * @param l (Order*)
 * @param w (Win*)
 * @param but (int) Folder.id of one that is not to stay, or 0
 * @return (bool) false when no tab is left
 */
bool order_find(Order* l, Win* w, int but) {
    Tabs all = {0};
    for (size_t i = 0; i < app.wins.n; i++)
        for (size_t k = 0; k < app.wins.p[i]->tabs.n; k++)
            vec_push(&all.v, app.wins.p[i]->tabs.p[k]);
    if (all.v.n)
        qsort(all.v.p, all.v.n, sizeof *all.v.p, by_id);
    bool any = false, *used = xcalloc(all.v.n + 1, sizeof *used);
    for (size_t i = 0; i < l->items.n; i++) {
        Item* x = &l->items.p[i];
        for (int k = x->n; k-- > 0;) {
            size_t at  = index_of(&all, x->page[k].id);
            Tab* t     = at < all.v.n && !all.v.p[at]->fav ? same_here(w, all.v.p[at]) : NULL;
            bool* once = t ? &used[index_of(&all, t->id)] : NULL;
            if (t && !*once) {
                *once         = true;
                x->page[k].t  = t;
                x->page[k].id = t->id;
            } else
                order_drop_page(x, k);
        }
        any |= x->n > 0;
    }
    free(used);
    vec_free(&all.v);
    order_strip(l, false);
    add_later(l, w, but);
    return any;
}

/**
 * Tell whether a window has no tabs but favorites.
 * @param w (const Win*)
 * @return (bool)
 */
bool order_empty(const Win* w) {
    for (size_t i = 0; i < w->tabs.n; i++)
        if (!w->tabs.p[i]->fav)
            return false;
    return true;
}

/**
 * Return the folder of a window with an id.
 * @param w (const Win*)
 * @param id (int)
 * @param hint (size_t) where it most likely is
 * @return (Folder*) or NULL
 */
static Folder* folder_with(const Win* w, int id, size_t hint) {
    if (hint < w->folders.list.n && w->folders.list.p[hint]->id == id)
        return w->folders.list.p[hint];
    for (size_t i = 0; i < w->folders.list.n; i++)
        if (w->folders.list.p[i]->id == id)
            return w->folders.list.p[i];
    return NULL;
}

/**
 * Give a window the folders of a list and no others; no tab is in one yet.
 * @param w (Win*)
 * @param l (const Order*)
 * @return (void)
 */
static void apply_folders(Win* w, const Order* l) {
    Folder* around[FOLDER_DEPTH + 1] = {0};
    VEC(Folder*) in                  = {0};
    int pins = 0, space = -1;
    for (size_t i = 0; i < w->folders.list.n; i++)
        w->folders.list.p[i]->listed = false;
    for (size_t i = 0; i < l->items.n && l->items.p[i].pinned; i++) {
        const Item* x = &l->items.p[i];
        pins          = x->space == space ? pins : 0;
        space         = x->space;
        if (!x->folder) {
            pins++;
            continue;
        }
        Folder* f = folder_with(w, x->folder, in.n);
        if (!f)
            f = folder_add(w, str_c(x->name), NULL, x->space, pins, x->shut);
        if (strcmp(f->name, x->name))
            set_z(&f->name, str_c(x->name));
        f->id            = x->folder;
        f->up            = x->level ? around[x->level - 1] : NULL;
        f->level         = x->level;
        f->space         = x->space;
        f->at            = pins;
        f->shut          = x->shut;
        f->live          = live_by_id(x->live) ? x->live : 0;
        f->till          = x->till;
        f->sync          = f->sync ? f->sync : x->sync;
        f->listed        = true;
        around[x->level] = f;
        vec_push(&in, f);
    }
    for (size_t i = w->folders.list.n; i-- > 0;)
        if (!w->folders.list.p[i]->listed) {
            if (w->folders.renaming == w->folders.list.p[i] && w->focus == FOCUS_FOLDER)
                w->focus = FOCUS_PAGE;
            folder_free(w, w->folders.list.p[i]);
        }
    for (size_t i = 0; i < in.n; i++)
        w->folders.list.p[i] = in.p[i];
    vec_free(&in);
}

/**
 * Put a row of a list at the end of a window.
 * @param w (Win*)
 * @param x (const Item*)
 * @param in (Folder*) that it is in, or NULL
 * @return (void)
 */
static void apply_row(Win* w, const Item* x, Folder* in) {
    Tab* v[PANE_MAX];
    for (int k = 0; k < x->n; k++) {
        const RowPage* p = &x->page[k];
        Tab* t = v[k] = p->t;
        bool fresh    = x->pinned && !p->home && !t->home;
        if (fresh) {
            t->home = str_dupz(tab_url(t));
            set_z(&t->home_title, t->failed ? S("") : str_c(t->title));
        } else if (p->home || !x->pinned) {
            free(t->home);
            free(t->home_title);
            t->home       = copy_of(p->home);
            t->home_title = copy_of(p->home_title);
        }
        t->win    = w;
        t->pinned = x->pinned;
        t->space  = x->space;
        t->folder = NULL;
        vec_push(&w->tabs, t);
    }
    v[x->lead]->folder = in;
    if (x->n > 1)
        split_make(v, &x->plan, x->lead, x->view);
}

/**
 * Give a window the tabs of a list, in its order and in its views, and its folders. A tab that is
 * not in the list is no longer in the window: the caller has to know what becomes of it, and has to
 * have applied the list of the window that a tab comes from before. The active tab stays the same
 * if it is in the list; the caller selects one if not, and if the space changes.
 * @param w (Win*)
 * @param l (const Order*) with a tab for every page
 * @return (void)
 */
void order_apply(Win* w, const Order* l) {
    Tab* active = win_behind(w);
    size_t favs = 0;
    for (size_t i = 0; i < w->tabs.n; i++) {
        Tab* t = w->tabs.p[i];
        split_unmake(t);
        t->folder = NULL;
        if (t->fav)
            w->tabs.p[favs++] = t;
    }
    w->tabs.n  = favs;
    w->drag.on = false;
    w->press = w->hover = (HitId){0, 0};
    panes_aim_off(w);
    apply_folders(w, l);
    for (size_t i = 0, head = 0; i < l->items.n; i++) {
        const Item* x = &l->items.p[i];
        if (x->folder) {
            head++;
            continue;
        }
        Folder* in = x->up ? folder_with(w, x->up, head ? head - 1 : 0) : NULL;
        apply_row(w, x, in);
    }
    w->active = active ? MAX(0, tabs_find(w, active)) : 0;
    if (w->tabs.n)
        split_lead(win_behind(w));
    w->tidy_t = 0;
    session_touch();
    win_dirty(w, DIRTY_UI | DIRTY_PAGES);
}
