#include "import.h"
#include "window_priv.h"
#include <math.h>

#define URL_MAX 32768
#define TITLE_MAX 500
#define DEPTH_MAX 200
#define MS_1601 11644473600000.0
#define MS_2001 978307200000.0

/**
 * Return a title in valid UTF-8, on one line and not too long; the caller frees it.
 * @param s (Str)
 * @return (char*)
 */
static char* clean_title(Str s) {
    Buf b         = {0};
    s             = str_trim(s);
    const char *p = s.p, *end = s.p + s.n;
    while (p < end && b.n < TITLE_MAX) {
        u32 c = utf8_next(&p, end);
        buf_put_cp(&b, c < 0x20 || c == 0x7F ? ' ' : c >= 0xD800 && c < 0xE000 ? CP_BAD : c);
    }
    buf_putc(&b, 0);
    return b.p;
}

/**
 * Return an address as the browser writes it; NULL when it is not a web address or a file.
 * @param s (Str)
 * @return (char*)
 */
static char* clean_url(Str s) {
    Url u;
    s = str_trim(s);
    if (!s.n || s.n > URL_MAX || !url_parse(s, NULL, &u))
        return NULL;
    char* z = is_web_url(u.href) ? str_dupz(u.href) : NULL;
    url_free(&u);
    return z;
}

/**
 * Make an item of an address and a title; false, and one more in im->other, when it is none.
 * @param im (Import*)
 * @param url (Str)
 * @param title (Str)
 * @param out (ImportItem*)
 * @return (bool)
 */
static bool item(Import* im, Str url, Str title, ImportItem* out) {
    char* z = clean_url(url);
    if (!z) {
        im->other++;
        return false;
    }
    *out = (ImportItem){.url = z, .title = clean_title(title)};
    return true;
}

/**
 * Add a bookmark if its address is one.
 * @param im (Import*)
 * @param url (Str)
 * @param title (Str)
 * @return (void)
 */
static void add_mark(Import* im, Str url, Str title) {
    ImportItem it;
    if (!item(im, url, title, &it))
        return;
    it.folder = im->dir;
    vec_push(&im->marks, it);
}

/**
 * Have the bookmarks that come next go to a folder in the one they go to now.
 * @param im (Import*)
 * @param name (Str) empty: there is no such folder
 * @return (size_t) the folder until now, for im->dir when this one is at its end
 */
static size_t enter_dir(Import* im, Str name) {
    const size_t was = im->dir;
    if (str_trim(name).n) {
        vec_push(&im->dirs, (MarkDir){clean_title(name), was});
        im->dir = im->dirs.n;
    }
    return was;
}

/**
 * Order history entries for qsort, latest visit first.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_recent(const void* a, const void* b) {
    f64 x = ((const HistEnt*)a)->last, y = ((const HistEnt*)b)->last;
    return x > y ? -1 : x < y;
}

/**
 * Put the latest visit first and drop what is beyond the number of pages that are kept.
 * @param im (Import*)
 * @return (void)
 */
void import_sort_history(Import* im) {
    qsort(im->hist.p, im->hist.n, sizeof *im->hist.p, by_recent);
    while (im->hist.n > IMPORT_PAGES) {
        HistEnt* h = &vec_pop(&im->hist);
        free(h->url);
        free(h->title);
        im->older = true;
    }
}

/**
 * Add a page to the history unless it has no address or no time of a visit.
 * @param im (Import*)
 * @param url (Str)
 * @param title (Str)
 * @param last (f64) wall_ms
 * @param visits (i64)
 * @param typed (i64)
 * @return (void)
 */
static void add_page(Import* im, Str url, Str title, f64 last, i64 visits, i64 typed) {
    if (!(last > 0) || !isfinite(last))
        return;
    char* z = clean_url(url);
    if (!z)
        return;
    vec_push(&im->hist, (HistEnt){.url    = z,
                                  .title  = clean_title(title),
                                  .last   = MIN(last, wall_ms()),
                                  .visits = (u32)CLAMP(visits, 1, 1000000),
                                  .typed  = (u32)CLAMP(typed, 0, 1000000)});
    if (im->hist.n >= 2 * IMPORT_PAGES)
        import_sort_history(im);
}

/**
 * Free the items of a list.
 * @param v (ImportItem*)
 * @param n (size_t)
 * @return (void)
 */
static void items_free(ImportItem* v, size_t n) {
    for (size_t i = 0; i < n; i++) {
        free(v[i].url);
        free(v[i].title);
    }
}

/**
 * Free what was read.
 * @param im (Import*)
 * @return (void)
 */
void import_free(Import* im) {
    items_free(im->marks.p, im->marks.n);
    items_free(im->tabs.p, im->tabs.n);
    for (size_t i = 0; i < im->spaces.n; i++)
        free(im->spaces.p[i].name);
    for (size_t i = 0; i < im->dirs.n; i++)
        free(im->dirs.p[i].name);
    vec_free(&im->dirs);
    for (size_t i = 0; i < im->folders.n; i++)
        free(im->folders.p[i].name);
    for (size_t i = 0; i < im->hist.n; i++) {
        free(im->hist.p[i].url);
        free(im->hist.p[i].title);
    }
    vec_free(&im->marks);
    vec_free(&im->tabs);
    vec_free(&im->spaces);
    vec_free(&im->folders);
    vec_free(&im->hist);
}

/**
 * Add the bookmarks of a folder and of those in it.
 * @param im (Import*)
 * @param folder (const Json*) may be NULL; no deeper than json_parse allows
 * @return (void)
 */
static void chromium_folder(Import* im, const Json* folder) {
    const Json* list = json_get(folder, "children");
    for (const Json* c = list ? list->child : NULL; c; c = c->next) {
        if (str_eq(json_text(c, "type"), S("url")))
            add_mark(im, json_text(c, "url"), json_text(c, "name"));
        else {
            const size_t was = enter_dir(im, json_text(c, "name"));
            chromium_folder(im, c);
            im->dir = was;
        }
    }
}

/**
 * Read the file Bookmarks of a profile. What is in its bar is in no folder here.
 * @param im (Import*)
 * @param json (Str)
 * @return (bool)
 */
bool import_chromium_marks(Import* im, Str json) {
    static const char* const roots[][2] = {
        {"bookmark_bar", ""}, {"other", "Other Bookmarks"}, {"synced", "Mobile Bookmarks"}};
    Arena a         = {0};
    const Json* all = json_get(json_parse(&a, json), "roots");
    for (size_t i = 0; i < ARRAY_LEN(roots); i++) {
        const size_t was = enter_dir(im, str_c(roots[i][1]));
        chromium_folder(im, json_get(all, roots[i][0]));
        im->dir = was;
    }
    arena_free(&a);
    return all != NULL;
}

/**
 * Row of the table urls.
 * @param ud (void*) Import*
 * @param v (const SqlValue*) url, title, visit_count, typed_count, last_visit_time, hidden
 * @return (void)
 */
static void on_chromium_url(void* ud, const SqlValue* v) {
    if (!v[5].i)
        add_page(ud, v[0].s, v[1].s, v[4].r / 1000 - MS_1601, v[2].i, v[3].i);
}

/**
 * Read the database History of a profile.
 * @param im (Import*)
 * @param db (Str)
 * @param wal (Str)
 * @return (bool)
 */
bool import_chromium_history(Import* im, Str db, Str wal) {
    static const char* const cols[] = {"url",         "title",           "visit_count",
                                       "typed_count", "last_visit_time", "hidden"};
    Sql* s                          = sql_open(db, wal);
    bool ok = s && sql_scan(s, "urls", cols, ARRAY_LEN(cols), on_chromium_url, im);
    sql_close(s);
    return ok;
}

typedef struct ArcItem {
    const Json* j;
    bool seen;
    size_t next;
} ArcItem;

typedef struct Arc {
    Import* im;
    VEC(ArcItem) items;
    Map ids, kids;
    int space;
    size_t folder;
    bool fav;
} Arc;

static void arc_children(Arc* a, Str id, const Json* j, int depth);

/**
 * Add an item if it is a tab or a folder, and what is in it. Favorites have no folders.
 * @param a (Arc*)
 * @param i (size_t) 1 + its index, or 0 for none
 * @param depth (int)
 * @return (void)
 */
static void arc_item(Arc* a, size_t i, int depth) {
    if (!i || a->items.p[i - 1].seen || depth > DEPTH_MAX)
        return;
    a->items.p[i - 1].seen = true;
    const Json* j          = a->items.p[i - 1].j;
    const Json* tab        = json_get(json_get(j, "data"), "tab");
    Str title              = json_text(j, "title");
    ImportItem it;
    if (tab && item(a->im, json_text(tab, "savedURL"),
                    title.n ? title : json_text(tab, "savedTitle"), &it)) {
        it.space  = a->space;
        it.folder = a->folder;
        it.fav    = a->fav;
        vec_push(&a->im->tabs, it);
    }
    size_t around = a->folder;
    Str id        = json_text(j, "id");
    bool first    = !id.n || (size_t)map_get(&a->ids, id) == i;
    if (first && !a->fav && json_get(json_get(j, "data"), "list")) {
        vec_push(&a->im->folders,
                 (ImportFolder){clean_title(title), a->space, around, a->im->tabs.n});
        a->folder = a->im->folders.n;
    }
    arc_children(a, id, j, depth + 1);
    a->folder = around;
}

/**
 * Add the items that an item lists in their order, then those that only name it as their parent.
 * @param a (Arc*)
 * @param id (Str)
 * @param j (const Json*) the item, or NULL
 * @param depth (int)
 * @return (void)
 */
static void arc_children(Arc* a, Str id, const Json* j, int depth) {
    const Json* list = json_get(j, "childrenIds");
    for (const Json* c = list ? list->child : NULL; c; c = c->next)
        arc_item(a, (size_t)map_get(&a->ids, c->text), depth);
    size_t i = id.n ? (size_t)map_get(&a->kids, id) : 0;
    if (i)
        map_del(&a->kids, id);
    for (; i; i = a->items.p[i - 1].next)
        arc_item(a, i, depth);
}

/**
 * Add what is in a container, which may have no item of its own.
 * @param a (Arc*)
 * @param id (Str)
 * @return (void)
 */
static void arc_container(Arc* a, Str id) {
    arc_item(a, (size_t)map_get(&a->ids, id), 0);
    arc_children(a, id, NULL, 0);
}

/**
 * Index the items by their ids and by the ids of their parents.
 * @param a (Arc*)
 * @param list (const Json*) ids and items by turns, or NULL
 * @return (void)
 */
static void arc_index(Arc* a, const Json* list) {
    for (const Json* c = list ? list->child : NULL; c; c = c->next)
        if (c->type == JSON_OBJECT)
            vec_push(&a->items, (ArcItem){.j = c});
    for (size_t i = a->items.n; i > 0; i--) {
        ArcItem* it = &a->items.p[i - 1];
        Str id = json_text(it->j, "id"), parent = json_text(it->j, "parentID");
        if (id.n)
            map_set(&a->ids, id, (void*)i);
        if (parent.n) {
            it->next = (size_t)map_get(&a->kids, parent);
            map_set(&a->kids, parent, (void*)i);
        }
    }
}

/**
 * Return the index of the color for spaces that is closest to the theme of a space of Arc.
 * @param space (const Json*)
 * @param other (int) what to return when it has no theme
 * @return (u8)
 */
static u8 arc_color(const Json* space, int other) {
    static const char* const path[] = {"customInfo", "windowTheme", "primaryColorPalette",
                                       "midTone"};
    const Json* c                   = space;
    for (size_t i = 0; i < ARRAY_LEN(path); i++)
        c = json_get(c, path[i]);
    const Json *r = json_get(c, "red"), *g = json_get(c, "green"), *b = json_get(c, "blue");
    if (!r || !g || !b)
        return (u8)(other % SPACE_COLORS);
    int best   = 0;
    f64 before = INFINITY;
    for (int i = 0; i < SPACE_COLORS; i++) {
        Color k = space_color(i);
        f64 x = r->number - k.r, y = g->number - k.g, z = b->number - k.b;
        f64 d = x * x + y * y + z * z;
        if (d < before) {
            best   = i;
            before = d;
        }
    }
    return (u8)best;
}

/**
 * Add a space and the tabs that are pinned in it, with their folders.
 * @param a (Arc*)
 * @param space (const Json*)
 * @return (void)
 */
static void arc_space(Arc* a, const Json* space) {
    static const char* const lists[] = {"containerIDs", "newContainerIDs"};
    Buf name                         = {0};
    Str title                        = str_trim(json_text(space, "title"));
    a->space                         = (int)a->im->spaces.n;
    buf_puts(&name, title);
    if (!title.n)
        buf_printf(&name, "Space %d", a->space + 1);
    vec_push(&a->im->spaces,
             (Space){.name = clean_title(buf_str(&name)), .color = arc_color(space, a->space)});
    buf_free(&name);
    for (size_t i = 0; i < ARRAY_LEN(lists); i++) {
        const Json* list = json_get(space, lists[i]);
        for (const Json* c = list ? list->child : NULL; c && c->next; c = c->next)
            if (str_eq(c->text, S("pinned")) || json_get(c, "pinned"))
                arc_container(a, c->next->text);
    }
}

/**
 * Count the tabs that no pinned list has led to: those of Today, which stay in Arc.
 * @param a (const Arc*)
 * @return (size_t)
 */
static size_t arc_unpinned(const Arc* a) {
    size_t n = 0;
    for (size_t i = 0; i < a->items.n; i++)
        n += !a->items.p[i].seen && json_get(json_get(a->items.p[i].j, "data"), "tab");
    return n;
}

/**
 * Read StorableSidebar.json: spaces, their pinned tabs, and the favorites that all of them have.
 * @param im (Import*)
 * @param json (Str)
 * @return (bool)
 */
bool import_arc_sidebar(Import* im, Str json) {
    Arena mem       = {0};
    const Json* all = json_get(json_get(json_parse(&mem, json), "sidebar"), "containers");
    bool found      = false;
    for (const Json* c = all ? all->child : NULL; c; c = c->next) {
        const Json *spaces = json_get(c, "spaces"), *top = json_get(c, "topAppsContainerIDs");
        if (!spaces)
            continue;
        found = true;
        Arc a = {.im = im, .space = (int)im->spaces.n};
        arc_index(&a, json_get(c, "items"));
        a.fav = true;
        for (const Json* id = top ? top->child : NULL; id; id = id->next)
            arc_container(&a, id->text);
        a.fav         = false;
        size_t before = im->spaces.n;
        for (const Json* s = spaces->child; s; s = s->next)
            if (s->type == JSON_OBJECT)
                arc_space(&a, s);
        if (im->spaces.n == before && im->tabs.n)
            vec_push(&im->spaces, (Space){.name = str_dupz(S("Arc")), .color = 0});
        im->unpinned += arc_unpinned(&a);
        vec_free(&a.items);
        map_free(&a.ids);
        map_free(&a.kids);
    }
    arena_free(&mem);
    return found;
}

typedef struct Plist {
    const u8* p;
    size_t n, table;
    u64 count;
    int at_size, ref_size;
} Plist;

typedef enum { PL_NONE, PL_ASCII = 5, PL_UTF16 = 6, PL_ARRAY = 10, PL_DICT = 13 } PlistKind;

typedef struct PlistVal {
    PlistKind kind;
    size_t at, n;
} PlistVal;

/**
 * Read a number of k bytes, the high one first; the caller has checked that they are there.
 * @param p (const u8*)
 * @param k (int)
 * @return (u64)
 */
static u64 plist_num(const u8* p, int k) {
    u64 v = 0;
    while (k-- > 0)
        v = v << 8 | *p++;
    return v;
}

/**
 * Open a property list; false when its trailer makes no sense.
 * @param s (Str)
 * @param l (Plist*)
 * @param root (u64*) the number of its outermost value
 * @return (bool)
 */
static bool plist_open(Str s, Plist* l, u64* root) {
    if (!str_starts(s, S("bplist00")) || s.n < 8 + 32)
        return false;
    const u8* t = (const u8*)s.p + s.n - 32;
    u64 table   = plist_num(t + 24, 8);
    *l          = (Plist){(const u8*)s.p, s.n - 32, (size_t)table, plist_num(t + 8, 8), t[6], t[7]};
    *root       = plist_num(t + 16, 8);
    return l->at_size >= 1 && l->at_size <= 8 && l->ref_size >= 1 && l->ref_size <= 8 &&
           table <= l->n && l->count <= (l->n - table) / (u64)l->at_size;
}

/**
 * Look at a value; its kind is PL_NONE when it is damaged or of no use here.
 * @param l (const Plist*)
 * @param ref (u64) its number
 * @return (PlistVal)
 */
static PlistVal plist_val(const Plist* l, u64 ref) {
    if (ref >= l->count)
        return (PlistVal){0};
    u64 at = plist_num(l->p + l->table + ref * (u64)l->at_size, l->at_size);
    if (at >= l->n)
        return (PlistVal){0};
    PlistVal v = {(PlistKind)(l->p[at] >> 4), (size_t)at + 1, l->p[at] & 15};
    if (v.n == 15) {
        int k = v.at < l->n && l->p[v.at] >> 4 == 1 ? 1 << (l->p[v.at] & 15) : 99;
        if (k > 8 || l->n - v.at - 1 < (size_t)k)
            return (PlistVal){0};
        v.n = (size_t)plist_num(l->p + v.at + 1, k);
        v.at += 1 + (size_t)k;
    }
    size_t each = v.kind == PL_ASCII   ? 1
                  : v.kind == PL_UTF16 ? 2
                  : v.kind == PL_ARRAY ? (size_t)l->ref_size
                  : v.kind == PL_DICT  ? (size_t)l->ref_size * 2
                                       : 0;
    return each && v.n <= (l->n - v.at) / each ? v : (PlistVal){0};
}

/**
 * Append a string of a property list as UTF-8; nothing when v is something else.
 * @param l (const Plist*)
 * @param v (PlistVal)
 * @param out (Buf*)
 * @return (void)
 */
static void plist_text(const Plist* l, PlistVal v, Buf* out) {
    if (v.kind == PL_ASCII)
        buf_put(out, (const char*)l->p + v.at, v.n);
    if (v.kind != PL_UTF16)
        return;
    size_t n = MIN(v.n, URL_MAX);
    u16* u   = xreallocarray(NULL, n + 1, sizeof *u);
    for (size_t i = 0; i < n; i++)
        u[i] = (u16)plist_num(l->p + v.at + i * 2, 2);
    utf16_to_utf8(u, n, out);
    free(u);
}

/**
 * Return item i of an array or a dictionary, whose keys come before all of its values.
 * @param l (const Plist*)
 * @param v (PlistVal)
 * @param i (size_t)
 * @return (PlistVal)
 */
static PlistVal plist_item(const Plist* l, PlistVal v, size_t i) {
    return plist_val(l, plist_num(l->p + v.at + i * (size_t)l->ref_size, l->ref_size));
}

/**
 * Return the value of a key of a dictionary; of no kind when v is none or lacks it.
 * @param l (const Plist*)
 * @param v (PlistVal)
 * @param key (Str)
 * @return (PlistVal)
 */
static PlistVal plist_get(const Plist* l, PlistVal v, Str key) {
    size_t n = v.kind == PL_DICT ? MIN(v.n, 64) : 0;
    for (size_t i = 0; i < n; i++) {
        PlistVal k = plist_item(l, v, i);
        if (k.kind == PL_ASCII && str_eq(str_n((const char*)l->p + k.at, k.n), key))
            return plist_item(l, v, v.n + i);
    }
    return (PlistVal){0};
}

/**
 * Go into a folder of Safari. Those that it has itself get the names that it shows; what is in its
 * bar is in no folder here.
 * @param im (Import*)
 * @param l (const Plist*)
 * @param v (PlistVal)
 * @return (size_t) as enter_dir
 */
static size_t safari_enter(Import* im, const Plist* l, PlistVal v) {
    static const char* const own[][2] = {{"BookmarksBar", ""},
                                         {"BookmarksMenu", "Bookmarks Menu"},
                                         {"com.apple.ReadingList", "Reading List"}};
    Buf name                          = {0};
    plist_text(l, plist_get(l, v, S("Title")), &name);
    Str s = buf_str(&name);
    for (size_t i = 0; i < ARRAY_LEN(own); i++)
        if (str_eq(buf_str(&name), str_c(own[i][0])))
            s = str_c(own[i][1]);
    const size_t was = enter_dir(im, s);
    buf_free(&name);
    return was;
}

/**
 * Add a bookmark, or those of a folder.
 * @param im (Import*)
 * @param l (const Plist*)
 * @param v (PlistVal)
 * @param depth (int)
 * @param left (int*) entries that may still be visited: a file can name one more than once
 * @return (void)
 */
static void safari_entry(Import* im, const Plist* l, PlistVal v, int depth, int* left) {
    if (depth > DEPTH_MAX || --*left < 0)
        return;
    PlistVal list = plist_get(l, v, S("Children")), url = plist_get(l, v, S("URLString"));
    if (url.kind) {
        Buf u = {0}, t = {0};
        plist_text(l, url, &u);
        plist_text(l, plist_get(l, plist_get(l, v, S("URIDictionary")), S("title")), &t);
        add_mark(im, buf_str(&u), buf_str(&t));
        buf_free(&u);
        buf_free(&t);
    }
    const size_t was = depth ? safari_enter(im, l, v) : im->dir;
    for (size_t i = 0; list.kind == PL_ARRAY && i < list.n && *left > 0; i++)
        safari_entry(im, l, plist_item(l, list, i), depth + 1, left);
    im->dir = was;
}

/**
 * Read Bookmarks.plist, with the reading list.
 * @param im (Import*)
 * @param plist (Str)
 * @return (bool)
 */
bool import_safari_marks(Import* im, Str plist) {
    Plist l;
    u64 root;
    if (!plist_open(plist, &l, &root))
        return false;
    int left     = 200000;
    PlistVal all = plist_val(&l, root);
    safari_entry(im, &l, all, 0, &left);
    return plist_get(&l, all, S("Children")).kind != PL_NONE;
}

typedef struct SafariPage {
    i64 id, visits;
    f64 last;
    char *url, *title;
} SafariPage;

typedef VEC(SafariPage) SafariPages;

/**
 * Row of the table history_items.
 * @param ud (void*) SafariPages*
 * @param v (const SqlValue*) id, url, visit_count
 * @return (void)
 */
static void on_safari_page(void* ud, const SqlValue* v) {
    SafariPages* l = ud;
    if (!l->n || v[0].i > vec_last(l).id)
        vec_push(l, (SafariPage){.id = v[0].i, .visits = v[2].i, .url = str_dupz(v[1].s)});
}

/**
 * Row of the table history_visits: give its page the time and title of the latest one.
 * @param ud (void*) SafariPages*
 * @param v (const SqlValue*) history_item, visit_time, title
 * @return (void)
 */
static void on_safari_visit(void* ud, const SqlValue* v) {
    SafariPages* l = ud;
    size_t a = 0, b = l->n;
    while (a < b) {
        size_t mid = (a + b) / 2;
        if (l->p[mid].id < v[0].i)
            a = mid + 1;
        else
            b = mid;
    }
    if (a == l->n || l->p[a].id != v[0].i || !(v[1].r * 1000 + MS_2001 > l->p[a].last))
        return;
    l->p[a].last = v[1].r * 1000 + MS_2001;
    if (v[2].s.n) {
        free(l->p[a].title);
        l->p[a].title = clean_title(v[2].s);
    }
}

/**
 * Read the database History.db.
 * @param im (Import*)
 * @param db (Str)
 * @param wal (Str)
 * @return (bool)
 */
bool import_safari_history(Import* im, Str db, Str wal) {
    static const char* const pages[]  = {"id", "url", "visit_count"};
    static const char* const visits[] = {"history_item", "visit_time", "title"};
    SafariPages l                     = {0};
    Sql* s                            = sql_open(db, wal);
    bool ok = s && sql_scan(s, "history_items", pages, ARRAY_LEN(pages), on_safari_page, &l);
    ok = s && sql_scan(s, "history_visits", visits, ARRAY_LEN(visits), on_safari_visit, &l) && ok;
    sql_close(s);
    for (size_t i = 0; i < l.n; i++) {
        SafariPage* p = &l.p[i];
        add_page(im, str_c(p->url), str_c(p->title), p->last, p->visits, 0);
        free(p->url);
        free(p->title);
    }
    vec_free(&l);
    return ok;
}

typedef struct GeckoMark {
    i64 id, type, place, parent, position;
    char *title, *url;
    const char* shown;
    bool tags, seen;
} GeckoMark;

typedef struct Gecko {
    Import* im;
    bool history;
    VEC(GeckoMark) marks;
} Gecko;

/**
 * Row of the table moz_bookmarks.
 * @param ud (void*) Gecko*
 * @param v (const SqlValue*) id, type, fk, parent, position, title, guid
 * @return (void)
 */
static void on_gecko_mark(void* ud, const SqlValue* v) {
    static const char* const own[][2] = {{"root________", ""},
                                         {"toolbar_____", ""},
                                         {"menu________", "Bookmarks Menu"},
                                         {"unfiled_____", "Other Bookmarks"},
                                         {"mobile______", "Mobile Bookmarks"}};
    Gecko* g                          = ud;
    const char* shown                 = NULL;
    for (size_t i = 0; i < ARRAY_LEN(own) && !shown; i++)
        if (str_eq(v[6].s, str_c(own[i][0])))
            shown = own[i][1];
    vec_push(&g->marks, (GeckoMark){.id       = v[0].i,
                                    .type     = v[1].i,
                                    .place    = v[2].i,
                                    .parent   = v[3].i,
                                    .position = v[4].i,
                                    .title    = v[5].s.n ? str_dupz(v[5].s) : NULL,
                                    .shown    = shown,
                                    .tags     = str_eq(v[6].s, S("tags________"))});
}

/**
 * Order bookmarks for qsort by their place.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_place(const void* a, const void* b) {
    i64 x = ((const GeckoMark*)a)->place, y = ((const GeckoMark*)b)->place;
    return x < y ? -1 : x > y;
}

/**
 * Order bookmarks for qsort by their folder, then as they are in it.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_folder(const void* a, const void* b) {
    const GeckoMark *x = a, *y = b;
    return x->parent != y->parent      ? (x->parent < y->parent ? -1 : 1)
           : x->position < y->position ? -1
                                       : x->position > y->position;
}

/**
 * Return the first bookmark whose place, or folder, is not before a number.
 * @param g (const Gecko*)
 * @param folder (bool)
 * @param key (i64)
 * @return (size_t)
 */
static size_t gecko_first(const Gecko* g, bool folder, i64 key) {
    size_t a = 0, b = g->marks.n;
    while (a < b) {
        size_t mid = (a + b) / 2;
        if ((folder ? g->marks.p[mid].parent : g->marks.p[mid].place) < key)
            a = mid + 1;
        else
            b = mid;
    }
    return a;
}

/**
 * Row of the table moz_places: a page of the history, and the address of bookmarks.
 * @param ud (void*) Gecko*
 * @param v (const SqlValue*) id, url, title, visit_count, hidden, typed, last_visit_date
 * @return (void)
 */
static void on_gecko_place(void* ud, const SqlValue* v) {
    Gecko* g = ud;
    if (g->history && !v[4].i && v[3].i > 0)
        add_page(g->im, v[1].s, v[2].s, v[6].r / 1000, v[3].i, v[5].i);
    for (size_t i = gecko_first(g, false, v[0].i); i < g->marks.n; i++) {
        GeckoMark* m = &g->marks.p[i];
        if (m->place != v[0].i || m->url)
            break;
        m->url = str_dupz(v[1].s);
        if (!m->title)
            m->title = str_dupz(v[2].s);
    }
}

/**
 * Add the bookmarks of a folder and of those in it, other than the one of the tags.
 * @param g (Gecko*) with marks by folder
 * @param id (i64)
 * @param depth (int)
 * @return (void)
 */
static void gecko_folder(Gecko* g, i64 id, int depth) {
    if (depth > DEPTH_MAX)
        return;
    for (size_t i = gecko_first(g, true, id); i < g->marks.n && g->marks.p[i].parent == id; i++) {
        GeckoMark* m = &g->marks.p[i];
        if (m->seen || m->tags)
            continue;
        m->seen = true;
        if (m->type == 2) {
            const size_t was = enter_dir(g->im, str_c(m->shown ? m->shown : m->title));
            gecko_folder(g, m->id, depth + 1);
            g->im->dir = was;
        } else if (m->type == 1 && m->url && !str_starts(str_c(m->url), S("place:")))
            add_mark(g->im, str_c(m->url), str_c(m->title));
    }
}

/**
 * Read places.sqlite: bookmarks, and history if that is wanted.
 * @param im (Import*)
 * @param db (Str)
 * @param wal (Str)
 * @param history (bool)
 * @return (bool)
 */
bool import_gecko(Import* im, Str db, Str wal, bool history) {
    static const char* const marks[]  = {"id", "type", "fk", "parent", "position", "title", "guid"};
    static const char* const places[] = {"id",     "url",   "title",          "visit_count",
                                         "hidden", "typed", "last_visit_date"};
    Gecko g                           = {.im = im, .history = history};
    Sql* s                            = sql_open(db, wal);
    bool ok = s && sql_scan(s, "moz_bookmarks", marks, ARRAY_LEN(marks), on_gecko_mark, &g);
    if (g.marks.n)
        qsort(g.marks.p, g.marks.n, sizeof *g.marks.p, by_place);
    ok = s && sql_scan(s, "moz_places", places, ARRAY_LEN(places), on_gecko_place, &g) && ok;
    sql_close(s);
    if (g.marks.n)
        qsort(g.marks.p, g.marks.n, sizeof *g.marks.p, by_folder);
    gecko_folder(&g, 0, 0);
    for (size_t i = 0; i < g.marks.n; i++) {
        free(g.marks.p[i].title);
        free(g.marks.p[i].url);
    }
    vec_free(&g.marks);
    return ok;
}

/**
 * Return the folder that a node of a bookmark file is in: that of the innermost list around it.
 * @param n (const Node*)
 * @param lists (const Map*) the folder of each list, as in ImportItem, by its address
 * @return (size_t)
 */
static size_t html_dir(const Node* n, const Map* lists) {
    for (n = n->parent; n; n = n->parent)
        if (el_is(n, T_dl))
            return (size_t)map_get(lists, str_n((const char*)&n, sizeof n));
    return 0;
}

/**
 * Take note of a list of a bookmark file. The heading before it names its folder; what is in the
 * bar of the other browser is in none here.
 * @param im (Import*)
 * @param dl (Node*)
 * @param lists (Map*)
 * @return (void)
 */
static void html_list(Import* im, Node* dl, Map* lists) {
    Element* h = el_prev_sibling((Element*)dl);
    while (h && h->tag != T_h3 && h->tag != T_dl && h->tag != T_dt)
        h = el_prev_sibling(h);
    im->dir = html_dir(dl, lists);
    if (h && h->tag == T_h3 && !el_has(h, ATOM("personal_toolbar_folder"))) {
        Buf name = {0};
        node_text_content(&h->n, &name);
        enter_dir(im, buf_str(&name));
        buf_free(&name);
    }
    map_set(lists, str_n((const char*)&dl, sizeof dl), (void*)im->dir);
}

/**
 * Read a Netscape bookmark file: every link in it, in order.
 * @param im (Import*)
 * @param html (Str)
 * @return (bool) false when it has no link
 */
bool import_html(Import* im, Str html) {
    Buf u8s         = {0};
    Document* d     = doc_new(true);
    EncDecoder* dec = enc_decoder_new(enc_sniff_html(html, S("")), false, false);
    if (dec) {
        enc_decode(dec, html, true, &u8s);
        enc_decoder_free(dec);
    }
    html_parse(d, buf_str(&u8s), false);
    bool found = false;
    Map lists  = {0};
    for (Node* n = &d->n; n; n = node_next(n, &d->n)) {
        Element* e = as_el(n);
        if (e && e->tag == T_dl)
            html_list(im, n, &lists);
        if (!e || e->tag != T_a || !el_get(e, A_href).n)
            continue;
        Buf t = {0};
        node_text_content(n, &t);
        found   = true;
        im->dir = html_dir(n, &lists);
        add_mark(im, el_get(e, A_href), buf_str(&t));
        buf_free(&t);
    }
    im->dir = 0;
    map_free(&lists);
    doc_free(d);
    buf_free(&u8s);
    return found;
}
