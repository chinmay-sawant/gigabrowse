#include "keep_side.h"
#include "marks.h"
#include "window_priv.h"
#include <stdio.h>

static const struct {
    const char *name, *query;
} filters[] = {{"All", ""},
               {"To Read", "is:unread"},
               {"Articles", "kind:article"},
               {"Videos", "kind:video"},
               {"Files", "kind:file"},
               {"Code", "kind:code"},
               {"With Highlights", "has:highlight"},
               {"With a Note", "has:note"}};

enum { FILTERS = ARRAY_LEN(filters) };

/**
 * Append a search to the column.
 * @param into (Element*)
 * @param name (Str)
 * @param query (Str)
 * @param now (Str) the one on show
 * @param n (int) pages in it, or -1
 * @return (Element*) its button
 */
static Element* put_search(Element* into, Str name, Str query, Str now, int n) {
    const bool on = str_eq(str_trim(now), query);
    Element* b    = put_button(into, on ? "current" : "one", "view", "");
    el_set(b, ATOM("data-q"), query);
    if (on)
        el_set(b, ATOM("aria-current"), S("true"));
    say(b, T_span, "label", name);
    if (n > 0) {
        Buf count = {0};
        words_count(&count, (u64)n);
        say(b, T_span, "count", buf_str(&count));
        buf_free(&count);
    }
    return b;
}

/**
 * Count the pages for each filter.
 * @param n (int*) FILTERS
 * @return (void)
 */
static void count_all(int* n) {
    const Keeps* k = keeps_all();
    KeepQuery q[FILTERS];
    for (int i = 0; i < FILTERS; i++)
        keep_query_parse(&q[i], str_c(filters[i].query));
    for (size_t i = 0; i < app.prof.marks.n; i++) {
        const Bookmark* m = &app.prof.marks.p[i];
        if (mark_is_folder(m))
            continue;
        const Keep* x = keeps_find(k, str_c(m->url));
        if (keep_shut(x))
            continue;
        n[0]++;
        for (int f = 1; f < FILTERS && x; f++)
            n[f] += keep_meets(&q[f], (int)i, x);
    }
    for (int i = 0; i < FILTERS; i++)
        keep_query_free(&q[i]);
}

/**
 * Begin the column.
 * @param l (Library*)
 * @return (void)
 */
void side_make(Library* l) {
    Element* main = as_el(l->list->n.parent);
    Element* side = add(main, T_nav, "aside");
    el_set(main, A_id, S("marks"));
    el_set(side, A_id, S("aside"));
    el_set(side, ATOM("aria-label"), tr_text(S("Collections")));
    node_insert(&main->n, &side->n, &l->found->n);
}

/**
 * Tell whether a search is that of a collection in the column.
 * @param now (Str)
 * @return (bool)
 */
static bool is_collection(Str now) {
    bool is = false;
    for (size_t i = 0; !is && i < app.prof.marks.n; i++) {
        const Bookmark* m = &app.prof.marks.p[i];
        Buf q             = {0};
        if (!mark_is_folder(m) || m->level)
            continue;
        keep_query_in(&q, str_c(m->title));
        is = str_eq(str_trim(now), buf_str(&q));
        buf_free(&q);
    }
    return is;
}

/**
 * Append the smart collections, and the way to make one of the search on show.
 * @param side (Element*)
 * @param now (Str)
 * @return (void)
 */
static void put_views(Element* side, Str now) {
    const Keeps* k = keeps_all();
    bool known     = !str_trim(now).n || is_collection(now);
    for (int i = 0; i < FILTERS; i++)
        known |= str_eq(str_trim(now), str_c(filters[i].query));
    for (size_t i = 0; i < k->views.n; i++)
        known |= str_eq(str_trim(now), str_c(k->views.p[i].query));
    if (k->views.n || !known)
        say(side, T_h2, NULL, S("Smart Collections"));
    for (size_t i = 0; i < k->views.n; i++) {
        const KeepView* v = &k->views.p[i];
        Element* pair     = add(side, T_div, "pair");
        put_search(pair, str_c(v->name), str_c(v->query), now, -1);
        Element* cross = put_cross(pair, "unview", "Delete This Smart Collection");
        el_set(cross, ATOM("data-q"), str_c(v->query));
    }
    if (!known)
        put_button(side, "keepit", "keepview", "Save This Search\xE2\x80\xA6");
}

/**
 * Fill the column.
 * @param l (Library*)
 * @return (void)
 */
void side_fill(Library* l) {
    Element* side  = doc_by_id(l->list->n.doc, ATOM("aside"));
    int n[FILTERS] = {0};
    const Str now  = control_value(l->search);
    if (!side)
        return;
    while (side->n.first)
        node_remove(side->n.first);
    count_all(n);
    for (int i = 0; i < FILTERS; i++)
        if (!i || n[i])
            put_search(side, tr_text(str_c(filters[i].name)), str_c(filters[i].query), now, n[i]);
    put_views(side, now);
    bool any = false;
    for (int i = 0; i < (int)app.prof.marks.n; i++) {
        const Bookmark* m = &app.prof.marks.p[i];
        Buf q             = {0};
        if (!mark_is_folder(m) || m->level)
            continue;
        if (!any)
            say(side, T_h2, NULL, S("Collections"));
        any = true;
        keep_query_in(&q, str_c(m->title));
        put_search(side, str_c(m->title), buf_str(&q), now, marks_inside(&app.prof, i, NULL));
        buf_free(&q);
    }
}

/**
 * Do what a button of the column says.
 * @param l (Library*)
 * @param act (Str)
 * @param button (Element*) or NULL
 * @return (bool) false when it is none of them; the list is the caller's to fill
 */
bool side_act(Library* l, Str act, Element* button) {
    const Str q = button ? get_data(button, "data-q") : S("");
    Keeps* k    = keeps_all();
    if (str_eq(act, S("view"))) {
        char* query = str_dupz(q);
        library_search(l, str_c(query));
        free(query);
        return true;
    }
    if (str_eq(act, S("unview"))) {
        for (size_t i = 0; i < k->views.n; i++)
            if (str_eq(str_c(k->views.p[i].query), q)) {
                keeps_view_drop(k, k->views.p[i].id);
                break;
            }
        return true;
    }
    if (!str_eq(act, S("keepview")))
        return false;
    Buf name    = {0};
    char* typed = str_dupz(str_trim(control_value(l->search)));
    if (app_front() && plat_dialog(app_front(), 2, "New Smart Collection",
                                   S("It fills itself with what this search finds."), str_c(typed),
                                   &name, NULL) == 1)
        keeps_view_put(k, 0, str_trim(buf_str(&name)), str_c(typed));
    free(typed);
    buf_free(&name);
    return true;
}
