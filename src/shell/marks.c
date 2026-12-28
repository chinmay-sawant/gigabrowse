#include "keeps.h"
#include "marks.h"
#include "os.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>

/**
 * Return the index after a bookmark and all that is in it.
 * @param p (const Profile*)
 * @param i (int)
 * @return (int)
 */
int marks_end(const Profile* p, int i) {
    int end = i + 1;
    if (mark_is_folder(&p->marks.p[i]))
        while (end < (int)p->marks.n && p->marks.p[end].level > p->marks.p[i].level)
            end++;
    return end;
}

/**
 * Return the index of the folder that a bookmark is in, or -1.
 * @param p (const Profile*)
 * @param i (int)
 * @return (int)
 */
int marks_up(const Profile* p, int i) {
    int up = i - 1;
    while (up >= 0 && p->marks.p[up].level >= p->marks.p[i].level)
        up--;
    return up;
}

/**
 * Return the index of the n-th bookmark or folder that is in no folder, or -1.
 * @param p (const Profile*)
 * @param n (int)
 * @return (int)
 */
int marks_top(const Profile* p, int n) {
    for (int i = 0; i < (int)p->marks.n; i++)
        if (!p->marks.p[i].level && !n--)
            return i;
    return -1;
}

/**
 * Count the bookmarks in a folder and in those in it, without what may not be named now.
 * @param p (const Profile*)
 * @param i (int)
 * @param folders (int*) gets the number of folders in it; may be NULL
 * @return (int)
 */
int marks_inside(const Profile* p, int i, int* folders) {
    const int end = marks_end(p, i);
    int n = 0, dirs = 0;
    for (int k = i + 1; k < end; k++) {
        bool dir = mark_is_folder(&p->marks.p[k]);
        dirs += dir;
        n += !dir && !keep_hides(str_c(p->marks.p[k].url));
    }
    if (folders)
        *folders = dirs;
    return n;
}

/**
 * Make every level one that can be: at most one deeper than the folder right before.
 * @param p (Profile*)
 * @return (void)
 */
void marks_repair(Profile* p) {
    int most = 0;
    for (size_t i = 0; i < p->marks.n; i++) {
        Bookmark* m = &p->marks.p[i];
        m->level    = (u8)MIN(m->level, MIN(most, MARK_LEVELS));
        most        = m->level + mark_is_folder(m);
    }
}

/**
 * Make an empty folder.
 * @param p (Profile*)
 * @param name (Str)
 * @param at (int) before what is there now
 * @param level (int)
 * @return (int) its index
 */
int marks_folder_new(Profile* p, Str name, int at, int level) {
    at         = CLAMP(at, 0, (int)p->marks.n);
    Bookmark m = {str_dupz(S("")), str_dupz(name.n ? name : S("New Folder")), (u8)level, false, 0};
    vec_insert(&p->marks, (size_t)at, m);
    marks_repair(p);
    profile_save_marks(p);
    return at;
}

/**
 * Return how many levels of folders and bookmarks there are below a bookmark.
 * @param p (const Profile*)
 * @param i (int)
 * @return (int)
 */
static int height(const Profile* p, int i) {
    const int end = marks_end(p, i);
    int most      = 0;
    for (int k = i + 1; k < end; k++)
        most = MAX(most, p->marks.p[k].level - p->marks.p[i].level);
    return most;
}

/**
 * Move a bookmark, or a folder with all that is in it.
 * @param p (Profile*)
 * @param i (int)
 * @param to (int) before what is there now; the number of all for the end
 * @param level (int)
 * @param now (int*) gets its new index; may be NULL
 * @return (bool) false when it cannot go there or is there already
 */
bool marks_move(Profile* p, int i, int to, int level, int* now) {
    const int n = (int)p->marks.n;
    if (i < 0 || i >= n || to < 0 || to > n || level < 0)
        return false;
    const int end = marks_end(p, i), len = end - i, by = level - p->marks.p[i].level;
    if ((to > i && to < end) || level + height(p, i) > MARK_LEVELS)
        return false;
    const bool still = to == i || to == end;

    const int before  = to == end ? i - 1 : to - 1;
    const Bookmark* b = before >= 0 ? &p->marks.p[before] : NULL;
    if (level > (b ? b->level + mark_is_folder(b) : 0) || (still && !by))
        return false;
    const int next = still ? end : to;
    if (next < n && p->marks.p[next].level > level)
        return false;
    Bookmark* held = xmalloc((size_t)len * sizeof *held);
    memcpy(held, &p->marks.p[i], (size_t)len * sizeof *held);
    for (int k = 0; k < len; k++)
        held[k].level = (u8)(held[k].level + by);
    int at = to > i ? to - len : to;
    if (still)
        at = i;
    else if (to > i)
        memmove(&p->marks.p[i], &p->marks.p[end], (size_t)(to - end) * sizeof *held);
    else
        memmove(&p->marks.p[to + len], &p->marks.p[to], (size_t)(i - to) * sizeof *held);
    memcpy(&p->marks.p[at], held, (size_t)len * sizeof *held);
    free(held);
    marks_repair(p);
    profile_save_marks(p);
    if (now)
        *now = at;
    return true;
}

/**
 * Move a bookmark or folder into a folder, as its last.
 * @param p (Profile*)
 * @param i (int)
 * @param folder (int) or -1 for none
 * @param now (int*) as for marks_move
 * @return (bool)
 */
bool marks_put(Profile* p, int i, int folder, int* now) {
    if (folder < 0)
        return marks_move(p, i, (int)p->marks.n, 0, now);
    if (folder >= (int)p->marks.n || !mark_is_folder(&p->marks.p[folder]))
        return false;
    return marks_move(p, i, marks_end(p, folder), p->marks.p[folder].level + 1, now);
}

/**
 * Move a bookmark or folder one place among those in the same folder.
 * @param p (Profile*)
 * @param i (int)
 * @param by (int) -1 up, 1 down
 * @param now (int*)
 * @return (bool)
 */
bool marks_step(Profile* p, int i, int by, int* now) {
    if (i < 0 || i >= (int)p->marks.n)
        return false;
    const int level = p->marks.p[i].level, end = marks_end(p, i), up = marks_up(p, i);
    if (by > 0 && end < (int)p->marks.n && p->marks.p[end].level == level)
        return marks_move(p, i, marks_end(p, end), level, now);
    if (by > 0)
        return up >= 0 && marks_move(p, i, marks_end(p, up), level - 1, now);
    if (i && i - 1 == up)
        return marks_move(p, i, up, level - 1, now);
    int prev = i - 1;
    while (prev >= 0 && p->marks.p[prev].level > level)
        prev--;
    return prev >= 0 && marks_move(p, i, prev, level, now);
}

/**
 * Move a bookmark or folder into the folder right above it, or out of the one it is in.
 * @param p (Profile*)
 * @param i (int)
 * @param by (int) 1 in, -1 out
 * @param now (int*)
 * @return (bool)
 */
bool marks_shift(Profile* p, int i, int by, int* now) {
    if (i < 0 || i >= (int)p->marks.n)
        return false;
    const int level = p->marks.p[i].level, up = marks_up(p, i);
    if (by < 0)
        return up >= 0 && marks_move(p, i, marks_end(p, up), level - 1, now);
    int prev = i - 1;
    while (prev >= 0 && p->marks.p[prev].level > level)
        prev--;
    return prev >= 0 && p->marks.p[prev].level == level && marks_put(p, i, prev, now);
}

/**
 * Take a bookmark, or a folder with all that is in it, out of the list.
 * @param p (Profile*)
 * @param i (int)
 * @param out (MarkList*)
 * @return (void)
 */
void marks_take(Profile* p, int i, MarkList* out) {
    if (i < 0 || i >= (int)p->marks.n)
        return;
    const int end = marks_end(p, i);
    for (int k = i; k < end; k++)
        vec_push(out, p->marks.p[k]);
    memmove(&p->marks.p[i], &p->marks.p[end], (p->marks.n - (size_t)end) * sizeof(Bookmark));
    p->marks.n -= (size_t)(end - i);
    profile_save_marks(p);
}

/**
 * Put back what marks_take took, where it was if that place is still one for it.
 * @param p (Profile*)
 * @param l (MarkList*) empty then
 * @param at (int)
 * @return (void)
 */
void marks_restore(Profile* p, MarkList* l, int at) {
    if (!l->n)
        return;
    at = CLAMP(at, 0, (int)p->marks.n);
    while (at < (int)p->marks.n && p->marks.p[at].level > l->p[0].level)
        at++;
    const Bookmark* before = at ? &p->marks.p[at - 1] : NULL;
    const int most         = before ? before->level + mark_is_folder(before) : 0,
              over         = l->p[0].level - most;
    const size_t end       = p->marks.n;
    for (size_t k = 0; k < l->n; k++) {
        l->p[k].level = (u8)(l->p[k].level - MAX(over, 0));
        vec_push(&p->marks, l->p[k]);
    }
    memmove(&p->marks.p[(size_t)at + l->n], &p->marks.p[at], (end - (size_t)at) * sizeof(Bookmark));
    memcpy(&p->marks.p[at], l->p, l->n * sizeof(Bookmark));
    vec_free(l);
    marks_repair(p);
    profile_save_marks(p);
}

/**
 * Free a list that marks_take has filled.
 * @param l (MarkList*)
 * @return (void)
 */
void marks_free(MarkList* l) {
    for (size_t i = 0; i < l->n; i++) {
        free(l->p[i].url);
        free(l->p[i].title);
    }
    vec_free(l);
}

typedef struct Twig {
    Bookmark mark;
    size_t first, last, next;
} Twig;

typedef struct Tree {
    VEC(Twig) v;
    Map dirs;
} Tree;

/**
 * Make the key of a folder in Tree.dirs.
 * @param up (size_t) the twig it is in
 * @param name (Str)
 * @param out (Buf*)
 * @return (Str)
 */
static Str dir_key(size_t up, Str name, Buf* out) {
    out->n = 0;
    buf_put(out, &up, sizeof up);
    buf_puts(out, name);
    return buf_str(out);
}

/**
 * Append a twig to those in another.
 * @param t (Tree*)
 * @param up (size_t)
 * @param m (Bookmark) taken over
 * @return (size_t) its index
 */
static size_t grow_twig(Tree* t, size_t up, Bookmark m) {
    size_t i = t->v.n;
    m.level  = up ? (u8)(t->v.p[up].mark.level + 1) : 0;
    vec_push(&t->v, (Twig){.mark = m});
    if (t->v.p[up].last)
        t->v.p[t->v.p[up].last].next = i;
    else
        t->v.p[up].first = i;
    t->v.p[up].last = i;
    if (mark_is_folder(&m)) {
        Buf key = {0};
        Str k   = dir_key(up, str_c(m.title), &key);
        if (!map_get(&t->dirs, k))
            map_set(&t->dirs, k, (void*)(uintptr_t)i);
        buf_free(&key);
    }
    return i;
}

/**
 * Find a folder by its name among those in another, or make it.
 * @param t (Tree*)
 * @param up (size_t)
 * @param name (Str)
 * @return (size_t)
 */
static size_t folder_in(Tree* t, size_t up, Str name) {
    Buf key        = {0};
    const size_t i = (size_t)(uintptr_t)map_get(&t->dirs, dir_key(up, name, &key));
    buf_free(&key);
    return i ? i
             : grow_twig(
                   t, up,
                   (Bookmark){str_dupz(S("")), str_dupz(name.n ? name : S("Folder")), 0, false, 0});
}

/**
 * Take the bookmarks into a tree.
 * @param p (Profile*) without bookmarks then
 * @param t (Tree*)
 * @return (void)
 */
static void to_tree(Profile* p, Tree* t) {
    size_t path[MARK_LEVELS + 2] = {0};
    vec_push(&t->v, (Twig){0});
    marks_repair(p);
    for (size_t i = 0; i < p->marks.n; i++) {
        const int level = p->marks.p[i].level;
        path[level + 1] = grow_twig(t, path[level], p->marks.p[i]);
    }
    p->marks.n = 0;
}

/**
 * Write a tree back as the list, and free it.
 * @param p (Profile*)
 * @param t (Tree*)
 * @return (void)
 */
static void from_tree(Profile* p, Tree* t) {
    size_t back[MARK_LEVELS + 2] = {0}, depth = 0, i = t->v.p[0].first;
    while (i) {
        const Twig* x = &t->v.p[i];
        vec_push(&p->marks, x->mark);
        if (x->first) {
            back[depth++] = x->next;
            i             = x->first;
            continue;
        }
        i = x->next;
        while (!i && depth)
            i = back[--depth];
    }
    vec_free(&t->v);
    map_free(&t->dirs);
}

/**
 * Add what an import has brought, in its folders.
 * @param p (Profile*)
 * @param dirs (const MarkDir*)
 * @param ndirs (size_t)
 * @param add (const MarkNew*)
 * @param n (size_t)
 * @return (void)
 */
void marks_merge(Profile* p, const MarkDir* dirs, size_t ndirs, const MarkNew* add, size_t n) {
    if (!n)
        return;
    Tree t        = {0};
    size_t* ours  = xcalloc(ndirs + 1, sizeof *ours);
    size_t* chain = xcalloc(ndirs + 1, sizeof *chain);
    to_tree(p, &t);
    for (size_t k = 0; k < n; k++) {
        size_t len = 0, up = 0;
        for (size_t d = add[k].dir; d && d <= ndirs; d = dirs[d - 1].up) {
            if (ours[d]) {
                up = ours[d];
                break;
            }
            chain[len++] = d;
        }
        while (len) {
            size_t d = chain[--len];
            if (!up || t.v.p[up].mark.level + 1 < MARK_LEVELS)
                up = folder_in(&t, up, str_c(dirs[d - 1].name));
            ours[d] = up;
        }
        const char* title = *add[k].title ? add[k].title : add[k].url;
        grow_twig(&t, up,
                  (Bookmark){str_dupz(str_c(add[k].url)), str_dupz(str_c(title)), 0, false, 0});
    }
    free(chain);
    free(ours);
    from_tree(p, &t);
    profile_save_marks(p);
}

/**
 * Append a text for a page or an attribute.
 * @param s (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void put_escaped(Str s, Buf* out) {
    for (size_t i = 0; i < s.n; i++)
        switch (s.p[i]) {
        case '&':
            buf_puts(out, S("&amp;"));
            break;
        case '<':
            buf_puts(out, S("&lt;"));
            break;
        case '>':
            buf_puts(out, S("&gt;"));
            break;
        case '"':
            buf_puts(out, S("&quot;"));
            break;
        default:
            buf_putc(out, s.p[i]);
        }
}

/**
 * Start a line of the file.
 * @param out (Buf*)
 * @param level (int)
 * @return (void)
 */
static void indent(Buf* out, int level) {
    for (int i = 0; i <= level; i++)
        buf_puts(out, S("    "));
}

/**
 * Write all bookmarks as a Netscape bookmark file.
 * @param p (const Profile*)
 * @param out (Buf*)
 * @return (void)
 */
void marks_html(const Profile* p, Buf* out) {
    int level = 0;
    buf_puts(out, S("<!DOCTYPE NETSCAPE-Bookmark-file-1>\n"
                    "<META HTTP-EQUIV=\"Content-Type\" CONTENT=\"text/html; charset=UTF-8\">\n"
                    "<TITLE>Bookmarks</TITLE>\n<H1>Bookmarks</H1>\n<DL><p>\n"));
    for (size_t i = 0; i < p->marks.n; i++) {
        const Bookmark* m = &p->marks.p[i];
        for (; level > m->level; level--) {
            indent(out, level - 1);
            buf_puts(out, S("</DL><p>\n"));
        }
        indent(out, level);
        buf_puts(out, mark_is_folder(m) ? S("<DT><H3>") : S("<DT><A HREF=\""));
        if (!mark_is_folder(m)) {
            put_escaped(str_c(m->url), out);
            buf_puts(out, S("\">"));
        }
        put_escaped(str_c(m->title), out);
        buf_puts(out, mark_is_folder(m) ? S("</H3>\n") : S("</A>\n"));
        if (mark_is_folder(m)) {
            indent(out, level++);
            buf_puts(out, S("<DL><p>\n"));
        }
    }
    for (; level > 0; level--) {
        indent(out, level - 1);
        buf_puts(out, S("</DL><p>\n"));
    }
    buf_puts(out, S("</DL><p>\n"));
}

/**
 * Ask for a file and write the bookmarks to it.
 * @param w (Win*)
 * @return (void)
 */
void marks_save_as(Win* w) {
    Buf path = {0};
    if (!plat_save_panel(w, "Bookmarks.html", &path)) {
        buf_free(&path);
        return;
    }
    buf_putc(&path, 0);
    Buf html = {0}, note = {0};
    int n = 0;
    marks_html(&app.prof, &html);
    const int bad = file_save(path.p, buf_str(&html)) ? 0 : errno;
    for (size_t i = 0; i < app.prof.marks.n; i++)
        n += !mark_is_folder(&app.prof.marks.p[i]);
    if (bad)
        buf_printf(&note, "The bookmarks could not be written: %s", strerror(bad));
    else
        buf_printf(&note, trn((u64)n, "%d bookmark exported", "%d bookmarks exported"), n);
    buf_putc(&note, 0);
    win_toast(w, note.p, 0);
    buf_free(&note);
    buf_free(&html);
    buf_free(&path);
}

/**
 * List bookmarks for a menu in which folders are submenus.
 * @param p (const Profile*)
 * @param at (int)
 * @param end (int)
 * @param out (MarkMenu*)
 * @return (void)
 */
void marks_menu(const Profile* p, int at, int end, MarkMenu* out) {
    const int base = at < (int)p->marks.n ? p->marks.p[at].level : 0;
    for (int i = at; i < end && i < (int)p->marks.n; i++) {
        const Bookmark* m = &p->marks.p[i];
        if (keep_hides(str_c(m->url)))
            continue;
        const bool empty = mark_is_folder(m) && marks_end(p, i) == i + 1;
        vec_push(&out->items, (MenuItem){m->title, i + 1, empty, false});
        vec_push(&out->levels, (u8)(m->level - base));
    }
}

/**
 * Free the rows of a menu.
 * @param m (MarkMenu*)
 * @return (void)
 */
void marks_menu_free(MarkMenu* m) {
    vec_free(&m->items);
    vec_free(&m->levels);
}
