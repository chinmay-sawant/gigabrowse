#include "pages_priv.h"
#include "foldtree.h"
#include "shelf.h"
#include "window_priv.h"
#include "os.h"
#include <math.h>
#include <stdio.h>
#include <time.h>

#define ROWS 120

typedef struct Cursor {
    int space;
    size_t at;
} Cursor;

typedef VEC(int) Ids;

/**
 * Return the space an entry is shown under.
 * @param c (const ClosedTab*)
 * @return (int)
 */
static int space_of(const ClosedTab* c) { return MIN(c->space, space_count() - 1); }

/**
 * Tell whether a search finds an entry; all are found when nothing is searched for.
 * @param l (Library*)
 * @param c (ClosedTab*)
 * @return (bool)
 */
static bool is_found(Library* l, ClosedTab* c) {
    return archive_shows(c) && (!library_searching(l) || closed_score(c, &l->words) > 0);
}

/**
 * Step to the next entry that is to be shown.
 * @param l (Library*)
 * @param k (Cursor*)
 * @return (ClosedTab*) NULL at the end
 */
static ClosedTab* next_entry(Library* l, Cursor* k) {
    const ClosedList* all = archive_all();
    bool spaces           = app.shelf.by_space;
    for (;;) {
        while (k->at > 0) {
            ClosedTab* c = &all->p[--k->at];
            if ((!spaces || space_of(c) == k->space) && is_found(l, c))
                return c;
        }
        if (!spaces || ++k->space >= space_count())
            return NULL;
        k->at = all->n;
    }
}

/**
 * Count the entries that a search finds.
 * @param l (Library*)
 * @return (size_t)
 */
static size_t count_found(Library* l) {
    const ClosedList* all = archive_all();
    size_t n              = 0;
    for (size_t i = 0; i < all->n; i++)
        n += is_found(l, &all->p[i]);
    return n;
}

/**
 * Write when something was closed: the time, or the day where the list does not say it.
 * @param when (f64) wall_ms
 * @param out (char[40])
 * @return (void)
 */
static void when_text(f64 when, char out[40]) {
    f64 from, to;
    clock_text(when, out);
    if (!app.shelf.by_space || (day_bounds(wall_ms(), &from, &to), when >= from))
        return;
    time_t t = (time_t)(when / 1000);
    struct tm tm;
    os_local_time(t, &tm);
    words_time(out, 40, when > from - 300 * DAY_MS ? "%e %b" : "%b %y", &tm);
}

/**
 * Append a row, with its icon under a field to choose it and the start of its text.
 * @param block (Element*)
 * @param c (const ClosedTab*)
 * @param part (int) of a folder, or -1
 * @return (Element*)
 */
static Element* put_row(Element* block, const ClosedTab* c, int part) {
    char at[40];
    Element* r = add(block, T_div, part < 0 ? "row" : "row part");
    set_data(r, "data-id", "%d", c->id);
    set_data(r, "data-part", "%d", part);
    if (part < 0) {
        when_text(c->when, at);
        say(r, T_time, NULL, str_c(at));
    }
    return r;
}

/**
 * Append the icon of a row and, over it, the box that chooses it.
 * @param p (Profile*)
 * @param r (Element*) the row
 * @param url (Str) empty: it is a folder
 * @param icons (IconCache*)
 * @return (void)
 */
static void put_pick(Profile* p, Element* r, Str url, IconCache* icons) {
    Element *box = add(r, T_span, "pick"), *in;
    if (url.n)
        put_icon(p, box, url, icons);
    else
        glyph(add(box, T_span, "sign"), IC_FOLDER, 16);
    in = add(box, T_input, NULL);
    el_set(in, A_type, S("checkbox"));
    el_set(in, ATOM("aria-label"), tr_text(S("Choose")));
}

/**
 * Append where something was: the space, unless there is only one or the list says it, and the
 * folders.
 * @param t (Element*)
 * @param c (const ClosedTab*)
 * @return (void)
 */
static void put_place(Element* t, const ClosedTab* c) {
    Buf b = {0};
    if (space_count() > 1 && !app.shelf.by_space)
        buf_puts(&b, space_name(space_of(c)));
    for (const char* s = c->path ? c->path : ""; *s;) {
        size_t n = strcspn(s, "\n");
        if (b.n)
            buf_puts(&b, S(" \xE2\x80\xBA "));
        buf_puts(&b, (Str){s, n});
        s += n + (s[n] == '\n');
    }
    if (b.n)
        say(t, T_span, "in", buf_str(&b));
    buf_free(&b);
}

/**
 * Append the text of a tab: its title, which brings it back, and its site or address.
 * @param l (Library*)
 * @param t (Element*)
 * @param title (Str)
 * @param url (Str)
 * @return (Element*) the line with the site, for more
 */
static Element* put_tab_text(Library* l, Element* t, Str title, Str url) {
    Str host   = short_host(url);
    Element* a = link_to(t, "name", url, S(""));
    el_set(a, ATOM("data-do"), S("back"));
    if (title.n)
        say_marked(a, &l->words, title);
    else
        put_address(a, &l->words, url);
    Element* line = add(t, T_span, "u");
    if (!title.n)
        return line;
    say_marked(line, &l->words, host);
    size_t end = host.n ? (size_t)(host.p + host.n - url.p) : 0;
    if (l->words.n && words_score(&l->words, title, str_sub(url, 0, end)) <= 0)
        put_address(add(t, T_span, "where"), &l->words, url);
    return line;
}

/**
 * Append the rows of the tabs in a folder after its own; a search shows only what it finds unless
 * it finds the folder.
 * @param l (Library*)
 * @param row (Element*) of the folder
 * @param c (const ClosedTab*)
 * @param icons (IconCache*)
 * @return (void)
 */
static void put_parts(Library* l, Element* row, const ClosedTab* c, IconCache* icons) {
    const SessWin* w = &c->folder->s.p[0];
    bool all         = !library_searching(l) || words_score(&l->words, closed_title(c), S("")) > 0;
    Element* block   = as_el(row->n.parent);
    for (size_t i = 0; i < w->tabs.n; i++) {
        const SessTab* x = &w->tabs.p[i];
        Str title        = str_trim(str_c(x->name ? x->name : x->title));
        if (!all && words_score(&l->words, title, str_c(x->url)) <= 0)
            continue;
        Element* r = put_row(block, c, (int)i);
        put_pick(&app.prof, r, str_c(x->url), icons);
        Element* t          = add(r, T_div, "t");
        Element* line       = put_tab_text(l, t, title, str_c(x->url));
        const SessFolder* f = x->folder > 1 && (size_t)x->folder <= w->folders.n
                                  ? &w->folders.p[x->folder - 1]
                                  : NULL;
        if (f)
            say(line, T_span, "in", str_c(f->name));
    }
}

/**
 * Append the row of an entry.
 * @param l (Library*)
 * @param block (Element*)
 * @param c (const ClosedTab*)
 * @param icons (IconCache*)
 * @return (void)
 */
static void put_entry(Library* l, Element* block, const ClosedTab* c, IconCache* icons) {
    Element* r = put_row(block, c, -1);
    put_pick(&app.prof, r, str_c(c->url), icons);
    Element *t = add(r, T_div, "t"), *does = add(r, T_div, "does");
    if (c->folder) {
        char n[120];
        size_t tabs = closed_tabs(c);
        Element* a  = put_button(t, "name", tabs ? "open" : "back", "");
        say_marked(a, &l->words, closed_title(c));
        snprintf(n, sizeof n, tabs == 1 ? tr("Folder with one tab") : tr("Folder with %zu tabs"),
                 tabs);
        put_place(say(t, T_span, "u", str_c(n)), c);
        put_button(does, "flat quiet", "back", "Bring Back");
        bool open =
            tabs && library_searching(l) && words_score(&l->words, closed_title(c), S("")) <= 0;
        if (tabs)
            el_set(a, ATOM("aria-expanded"), open ? S("true") : S("false"));
        if (open)
            put_parts(l, r, c, icons);
    } else {
        put_place(put_tab_text(l, t, closed_title(c), str_c(c->url)), c);
    }
    put_cross(does, "del", "Remove from archive");
}

/**
 * Return the block for an entry: that of its day, or that of its space.
 * @param l (Library*)
 * @param c (const ClosedTab*)
 * @return (Element*)
 */
static Element* block_for(Library* l, const ClosedTab* c) {
    const char* remove = library_searching(l) ? "Remove These"
                         : app.shelf.by_space ? "Remove All"
                                              : "Remove Day";
    Element* last      = l->list->n.last ? as_el(l->list->n.last) : NULL;
    if (!app.shelf.by_space) {
        Element* b = day_block(l->list, c->when, remove);
        if (b != last) {
            Element *h = part_of(b, "day"), *del = part_of(h, "flat");
            put_button(h, "flat quiet all", "all", "Choose All");
            node_append(&h->n, &del->n);
        }
        return b;
    }
    int in = space_of(c);
    if (last && get_data(last, "data-space").n && (int)num_data(last, "data-space") == in)
        return last;
    Element *b = add(l->list, T_section, NULL), *h = add(b, T_div, "day");
    set_data(b, "data-space", "%d", in);
    say(h, T_h2, NULL, space_name(in));
    put_button(h, "flat quiet all", "all", "Choose All");
    put_button(h, "flat quiet", "day", remove);
    return b;
}

/**
 * Append the next rows.
 * @param l (Library*)
 * @param rows (int)
 * @return (int) how many
 */
static int put_rows(Library* l, int rows) {
    const ClosedList* all = archive_all();
    int last = (int)num_data(l->list, "data-last"), from = archive_index(last), n = 0;
    Cursor k = {.at = all->n};
    if (last && from >= 0)
        k = (Cursor){(int)num_data(l->list, "data-in"), (size_t)from};
    IconCache icons = {0};
    ClosedTab* c    = NULL;
    while (n < rows && (c = next_entry(l, &k))) {
        put_entry(l, block_for(l, c), c, &icons);
        set_data(l->list, "data-last", "%d", c->id);
        set_data(l->list, "data-in", "%d", k.space);
        n++;
    }
    set_data(l->list, "data-more", "%d", c && next_entry(l, &k));
    icon_cache_free(&icons);
    return n;
}

/**
 * Append the switch between the two orders and the menu with what can be cleared.
 * @param l (Library*)
 * @return (void)
 */
static void put_tools(Library* l) {
    static const char* const ranges[][2] = {{"hour", "The Last Hour"},
                                            {"today", "Today"},
                                            {"week", "The Last 7 Days"},
                                            {"old", "Older Than 30 Days"},
                                            {"everything", "Everything"}};
    static const char* const orders[]    = {"By Day", "By Space"};
    while (l->tools->n.first)
        node_remove(l->tools->n.first);
    el_set(l->tools, A_class, S("tools"));
    if (space_count() > 1 || app.shelf.by_space) {
        Element* seg = add(l->tools, T_div, "seg");
        el_set(seg, A_role, S("group"));
        el_set(seg, ATOM("aria-label"), tr_text(S("Order")));
        for (int i = 0; i < 2; i++)
            if (app.shelf.by_space == i)
                el_set(say(seg, T_b, NULL, str_c(orders[i])), ATOM("aria-current"), S("true"));
            else
                put_button(seg, NULL, i ? "spaces" : "days", orders[i]);
    }
    Element* b = put_button(l->tools, "flat opens", "menu", "Clear\xE2\x80\xA6");
    el_set(b, ATOM("aria-expanded"), S("false"));
    Element* menu = add(l->tools, T_div, "menu");
    for (size_t i = 0; i < ARRAY_LEN(ranges); i++)
        put_button(menu, NULL, ranges[i][0], ranges[i][1]);
}

/**
 * Return the box that chooses a row.
 * @param row (Element*)
 * @return (Element*)
 */
static Element* box_in(Element* row) { return as_el(part_of(row, "pick")->n.last); }

/**
 * Step to the next row that is chosen.
 * @param l (Library*)
 * @param from (Element*) a row, or the list
 * @return (Element*) NULL when there is none
 */
static Element* next_chosen(Library* l, Element* from) {
    for (Node* n = &from->n; (n = node_next(n, &l->list->n));)
        if (is_el(n) && el_has_class((Element*)n, ATOM("row")) &&
            control_checked(box_in((Element*)n)))
            return (Element*)n;
    return NULL;
}

/**
 * Say above the list how many rows are chosen or found, with what can be done with them.
 * @param l (Library*)
 * @return (void)
 */
static void put_found(Library* l) {
    Buf b    = {0};
    size_t n = 0;
    while (l->found->n.first)
        node_remove(l->found->n.first);
    for (Element* r = l->list; (r = next_chosen(l, r));)
        n++;
    el_set(l->list, A_class,
           n ? (app.shelf.by_space ? S("choosing wide") : S("choosing"))
             : (app.shelf.by_space ? S("wide") : S("")));
    if (n) {
        put_count(&b, n);
        buf_puts(&b, tr_text(S(" chosen")));
        say(l->found, T_span, NULL, buf_str(&b));
        put_button(l->found, "flat", "back-chosen", "Bring Back");
        put_button(l->found, "flat", "del-chosen", "Remove");
        put_button(l->found, "flat", "none", "Cancel");
    } else if (library_searching(l) && (n = (size_t)num_data(l->list, "data-found"))) {
        put_count(&b, n);
        buf_puts(&b, tr_text(S(" found")));
        say(l->found, T_span, NULL, buf_str(&b));
        put_button(l->found, "flat", "these", n == 1 ? "Remove It" : "Remove All of Them");
    }
    buf_free(&b);
}

/**
 * Say in an empty list, or above one, what the user has to know.
 * @param l (Library*)
 * @param n (int) rows
 * @return (void)
 */
static void put_note(Library* l, int n) {
    Element* p;
    if (app.prof.set.archive == ARCHIVE_NEVER) {
        p = say(l->list, T_p, "dim after",
                n ? S("Tabs you close are not kept: these are forgotten when you quit. ")
                  : S("Tabs you close are not kept. "));
        link_to(p, "more", S("about:settings#archive"), S("Change This"));
    } else if (app.shelf.sealed)
        p = say(l->list, T_p, "bad after",
                S("The file of the archive cannot be read. It is left as it is, and what you close "
                  "now is only known until you quit."));
    else if (app.shelf.unsaved)
        p = say(l->list, T_p, "bad after",
                S("The archive could not be saved. Is the disk full? It is tried again."));
    else if (!n)
        p = say(l->list, T_p, "dim after",
                library_searching(l) ? S("Nothing in the archive matches.")
                                     : S("Tabs and folders you close will be listed here."));
    else
        return;
    if (n)
        node_insert(&l->list->n, &p->n, l->list->n.first);
}

/**
 * Make all rows anew.
 * @param l (Library*)
 * @param rows (int)
 * @return (void)
 */
static void fill(Library* l, int rows) {
    library_empty(l);
    if (!app.shelf.gone.n && library_undo(l->page))
        library_quiet(l);
    put_tools(l);
    set_data(l->list, "data-last", "0");
    int n = put_rows(l, rows);
    set_data(l->list, "data-gen", "%u", app.shelf.gen);
    set_data(l->list, "data-found", "%zu", library_searching(l) ? count_found(l) : 0);
    put_note(l, n);
    put_found(l);
}

/**
 * Build about:archive.
 * @param query (Str)
 * @param o (Doc*)
 * @return (void)
 */
void page_archive(Str query, Doc* o) {
    Library l;
    library_build(o, S("Archive"), "Search the tabs you have closed", query, &l);
    fill(&l, ROWS);
    library_free(&l);
    library_listen(o->page, LIB_ARCHIVE);
}

/**
 * Return the entry a row belongs to.
 * @param row (Element*)
 * @return (ClosedTab*) NULL when it is gone
 */
static ClosedTab* entry_of(Element* row) {
    int i = archive_index((int)num_data(row, "data-id"));
    return i < 0 ? NULL : &app.closed.p[i];
}

/**
 * Show or hide the tabs in a folder.
 * @param l (Library*)
 * @param row (Element*)
 * @return (void)
 */
static void unfold(Library* l, Element* row) {
    ClosedTab* c  = entry_of(row);
    Element* name = part_of(row, "name");
    bool open     = !str_eq(el_get(name, ATOM("aria-expanded")), S("true"));
    if (!c || !c->folder)
        return;
    el_set(name, ATOM("aria-expanded"), open ? S("true") : S("false"));
    for (Node* n; (n = row->n.next) && el_has_class(as_el(n), ATOM("part"));)
        node_remove(n);
    if (!open)
        return;
    IconCache icons = {0};
    Element* block  = as_el(row->n.parent);
    Node *before = block->n.last, *next = row->n.next;
    put_parts(l, row, c, &icons);
    for (Node* n; next && (n = before->next);)
        node_insert(&block->n, n, next);
    icon_cache_free(&icons);
}

/**
 * Collect the ids of the folders that are open or, for tabs and folders, of what is chosen.
 * @param l (Library*)
 * @param chosen (bool)
 * @param out (Ids*) id and part of each
 * @return (void)
 */
static void collect(Library* l, bool chosen, Ids* out) {
    for (Node* n = &l->list->n; (n = node_next(n, &l->list->n));) {
        Element* r = is_el(n) && el_has_class((Element*)n, ATOM("row")) ? (Element*)n : NULL;
        if (r && (chosen ? control_checked(box_in(r))
                         : str_eq(el_get(part_of(r, "name"), ATOM("aria-expanded")), S("true")))) {
            vec_push(out, (int)num_data(r, "data-id"));
            vec_push(out, (int)num_data(r, "data-part"));
        }
    }
}

/**
 * Open the folders again that were, and choose what was chosen.
 * @param l (Library*)
 * @param chosen (bool)
 * @param v (const Ids*) of collect
 * @return (void)
 */
static void restore(Library* l, bool chosen, const Ids* v) {
    size_t i = 0;
    for (Node* n = &l->list->n; v->n && (n = node_next(n, &l->list->n));) {
        if (!is_el(n) || !el_has_class((Element*)n, ATOM("row")))
            continue;
        Element* r = (Element*)n;
        int id = (int)num_data(r, "data-id"), part = (int)num_data(r, "data-part");
        for (size_t k = 0; k < v->n; k += 2, i = (i + 2) % v->n)
            if (v->p[i] == id && v->p[i + 1] == part) {
                if (chosen)
                    control_set_checked(box_in(r), true, true);
                else if (!str_eq(el_get(part_of(r, "name"), ATOM("aria-expanded")), S("true")))
                    unfold(l, r);
                break;
            }
    }
}

/**
 * Make as many rows anew as there are; open folders and what was chosen stay so.
 * @param l (Library*)
 * @return (void)
 */
static void refill(Library* l) {
    Ids open = {0}, chosen = {0};
    collect(l, false, &open);
    collect(l, true, &chosen);
    fill(l, MAX(ROWS, library_rows(l)));
    restore(l, false, &open);
    restore(l, true, &chosen);
    if (chosen.n)
        put_found(l);
    vec_free(&open);
    vec_free(&chosen);
}

/**
 * Bring back what a row stands for.
 * @param row (Element*)
 * @param show (bool) go there
 * @return (void)
 */
static void bring_back(Element* row, bool show) {
    shelf_ask((ShelfTask){.what = TASK_BACK,
                          .v    = {(int)num_data(row, "data-id"), (int)num_data(row, "data-part")},
                          .show = show});
}

typedef struct Pick {
    f64 from, to;
    int space;
    const Ids* ids;
    Library* l;
} Pick;

/**
 * Tell whether an entry is one of those meant (ArchivePick).
 * @param c (ClosedTab*)
 * @param ud (void*) Pick
 * @return (bool)
 */
static bool picked(ClosedTab* c, void* ud) {
    Pick* k = ud;
    if (c->when < k->from || c->when >= k->to || (k->space >= 0 && space_of(c) != k->space))
        return false;
    for (size_t i = 0; k->ids && i <= k->ids->n; i += 2)
        if (i == k->ids->n)
            return false;
        else if (k->ids->p[i] == c->id)
            break;
    return k->l ? is_found(k->l, c) : archive_shows(c) || (!k->ids && k->space < 0);
}

/**
 * Remove entries, on disk too, and say how many; they can be brought back until others are removed.
 * @param l (Library*)
 * @param k (Pick*)
 * @param title (Str) of the entry when it is a single one
 * @return (void)
 */
static void forget(Library* l, Pick* k, Str title) {
    ClosedList now = {0};
    if (!archive_forget(picked, k, &now)) {
        library_say(l, false, "Nothing was closed in that time", S(""), "");
        return;
    }
    if (!library_undo(l->page))
        archive_drop_list(&app.shelf.gone);
    for (size_t i = 0; i < now.n; i++)
        vec_push(&app.shelf.gone, now.p[i]);
    vec_free(&now);
    Buf b    = {0};
    size_t n = app.shelf.gone.n;
    if (n > 1 || !title.n) {
        title = S("");
        put_count(&b, n);
        buf_puts(&b, n == 1 ? tr_text(S(" entry")) : tr_text(S(" entries")));
    }
    buf_putc(&b, 0);
    library_say(l, true, "Removed ", title, b.p);
    buf_free(&b);
}

/**
 * Remove what a row stands for: of a folder also a single tab, which is a new entry then.
 * @param l (Library*)
 * @param row (Element*)
 * @return (void)
 */
static void forget_row(Library* l, Element* row) {
    ClosedTab* c = entry_of(row);
    Ids one      = {0};
    if (!c)
        return;
    int part  = (int)num_data(row, "data-part");
    int id    = part < 0 ? c->id : archive_split(c->id, part);
    Buf title = {0};
    vec_push(&one, id);
    vec_push(&one, -1);
    node_text_content(&part_of(row, "name")->n, &title);
    int focused = library_focused_row(l);
    forget(l, &(Pick){.to = INFINITY, .space = -1, .ids = &one}, buf_str(&title));
    refill(l);
    library_focus_row(l, focused);
    vec_free(&one);
    buf_free(&title);
}

/**
 * Bring back or remove all rows that are chosen. A tab of a folder is left out when the folder is
 * chosen too.
 * @param l (Library*)
 * @param back (bool)
 * @return (void)
 */
static void use_chosen(Library* l, bool back) {
    Ids v = {0}, ids = {0};
    collect(l, true, &v);
    for (size_t i = v.n; i > 0; i -= 2) {
        int id = v.p[i - 2], part = v.p[i - 1];
        bool whole = false;
        for (size_t k = 0; k < v.n && part >= 0; k += 2)
            whole |= v.p[k] == id && v.p[k + 1] < 0;
        if (whole)
            continue;
        if (back)
            shelf_ask((ShelfTask){.what = TASK_BACK, .v = {id, part}});
        else {
            vec_push(&ids, part < 0 ? id : archive_split(id, part));
            vec_push(&ids, -1);
        }
    }
    for (Element* r = l->list; (r = next_chosen(l, r));)
        control_set_checked(box_in(r), false, true);
    if (ids.n)
        forget(l, &(Pick){.to = INFINITY, .space = -1, .ids = &ids}, S(""));
    vec_free(&v);
    vec_free(&ids);
    refill(l);
}

/**
 * Remove what was closed in a time.
 * @param l (Library*)
 * @param range (Str) as in the menu; for any other nothing happens
 * @return (void)
 */
static void clear_range(Library* l, Str range) {
    f64 now = wall_ms(), today, tomorrow;
    Pick k  = {.to = INFINITY, .space = -1};
    day_bounds(now, &today, &tomorrow);
    if (str_eq(range, S("hour")))
        k.from = now - HOUR_MS;
    else if (str_eq(range, S("today")))
        k.from = today;
    else if (str_eq(range, S("week")))
        k.from = now - 7 * DAY_MS;
    else if (str_eq(range, S("old")))
        k.to = now - 30 * DAY_MS;
    else if (!str_eq(range, S("everything")))
        return;
    forget(l, &k, S(""));
}

/**
 * Choose all rows of a day or a space, also those that were not needed yet.
 * @param l (Library*)
 * @param block (Element*)
 * @return (void)
 */
static void choose_block(Library* l, Element* block) {
    while (&block->n == l->list->n.last && num_data(l->list, "data-more") > 0)
        put_rows(l, ROWS);
    for (Node* n = block->n.first; n; n = n->next)
        if (el_has_class(as_el(n), ATOM("row")) && !el_has_class(as_el(n), ATOM("part")))
            control_set_checked(box_in(as_el(n)), true, true);
    put_found(l);
}

/**
 * Remove a day or a space, or of it what the search finds.
 * @param l (Library*)
 * @param block (Element*)
 * @return (void)
 */
static void forget_block(Library* l, Element* block) {
    Pick k = {.to = INFINITY, .space = -1, .l = l};
    if (get_data(block, "data-space").n)
        k.space = (int)num_data(block, "data-space");
    else
        day_bounds(num_data(block, "data-from"), &k.from, &k.to);
    forget(l, &k, S(""));
}

/**
 * Do what a button in a row says.
 * @param ev (const LiveEvent*)
 * @param l (Library*)
 * @param row (Element*)
 * @return (void)
 */
static void act_row(const LiveEvent* ev, Library* l, Element* row) {
    if (str_eq(ev->act, S("open")))
        unfold(l, row);
    else if (str_eq(ev->act, S("back")))
        bring_back(row, !ev->meta && !ev->ctrl);
    else
        forget_row(l, row);
}

/**
 * Do what a button of the page says.
 * @param ev (const LiveEvent*)
 * @param l (Library*)
 * @return (void)
 */
static void act(const LiveEvent* ev, Library* l) {
    Element* row = row_of(ev->button);
    if (row) {
        act_row(ev, l, row);
        return;
    }
    if (str_eq(ev->act, S("all"))) {
        choose_block(l, as_el(ev->button->n.parent->parent));
        return;
    }
    if (str_eq(ev->act, S("back-chosen")) || str_eq(ev->act, S("del-chosen"))) {
        use_chosen(l, str_eq(ev->act, S("back-chosen")));
        return;
    }
    if (str_eq(ev->act, S("none")))
        for (Element* r = l->list; (r = next_chosen(l, r));)
            control_set_checked(box_in(r), false, true);
    else if (str_eq(ev->act, S("undo"))) {
        archive_unforget(&app.shelf.gone);
        library_quiet(l);
    } else if (str_eq(ev->act, S("these")))
        forget(l, &(Pick){.to = INFINITY, .space = -1, .l = l}, S(""));
    else if (str_eq(ev->act, S("day")))
        forget_block(l, as_el(ev->button->n.parent->parent));
    else if (str_eq(ev->act, S("spaces")) || str_eq(ev->act, S("days")))
        app.shelf.by_space = str_eq(ev->act, S("spaces"));
    else
        clear_range(l, ev->act);
    refill(l);
}

/**
 * Handle an event in about:archive.
 * @param ev (const LiveEvent*)
 * @return (bool) true: the page has dealt with it
 */
bool archive_event(const LiveEvent* ev) {
    if (library_event(ev))
        return true;
    Library l;
    bool done    = false;
    Element* row = row_of(ev->target);
    if (!library_of(ev->page, &l))
        return false;
    if (str_eq(ev->type, S("click"))) {
        done = ev->act.n > 0;
        if (done)
            act(ev, &l);
        else if (row && ev->target == box_in(row))
            put_found(&l);
    } else if (str_eq(ev->type, S("input")) && ev->target == l.search) {
        fill(&l, ROWS);
        page_scroll_to(l.page, 0, 0, false);
    } else if (str_eq(ev->type, S("scroll")) && num_data(l.list, "data-more") > 0) {
        if (library_wants_rows(&l))
            put_rows(&l, ROWS);
    } else if (str_eq(ev->type, S("focus")) && !ev->target)
        archive_refresh(ev->page);
    else if (str_eq(ev->type, S("keydown")) && row &&
             (str_eq(ev->key, S("Backspace")) || str_eq(ev->key, S("Delete")))) {
        forget_row(&l, row);
        done = true;
    }
    library_free(&l);
    return done;
}

/**
 * Show what was closed or brought back since the rows were made, in the same place.
 * @param p (Page*)
 * @return (void)
 */
void archive_refresh(Page* p) {
    Library l;
    if (library_of(p, &l) && num_data(l.list, "data-gen") != app.shelf.gen)
        library_refill(&l, refill);
    library_free(&l);
}
