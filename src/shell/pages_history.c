#include "pages_priv.h"
#include "shelf.h"
#include <math.h>
#include <stdio.h>
#define ROWS 120

static HistList removed;

typedef struct Pick {
    Str url;
    f64 from, to;
    Words* words;
} Pick;

/**
 * Tell whether a page of the history is one of those meant (profile_forget_where callback).
 * @param h (const HistEnt*)
 * @param ud (void*) Pick
 * @return (bool)
 */
static bool picked(const HistEnt* h, void* ud) {
    Pick* k = ud;
    if (k->url.n)
        return str_eq(str_c(h->url), k->url);
    return h->last >= k->from && h->last < k->to &&
           words_score(k->words, str_c(h->title), str_c(h->url)) > 0;
}

/**
 * Order pages for qsort: the latest visit first, then by address, so that no two are equal.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_visit(const void* a, const void* b) {
    const HistEnt *x = *(HistEnt* const*)a, *y = *(HistEnt* const*)b;
    return x->last != y->last ? (x->last > y->last ? -1 : 1) : strcmp(x->url, y->url);
}

/**
 * Append the row of a page. The whole address is shown only when that is where a word was found.
 * @param p (Profile*)
 * @param l (Library*)
 * @param h (const HistEnt*)
 * @param icons (IconCache*)
 * @return (void)
 */
static void put_page(Profile* p, Library* l, const HistEnt* h, IconCache* icons) {
    Str url = str_c(h->url), title = str_trim(str_c(h->title)), host = short_host(url);
    char at[16], tip[300];
    bool all = !library_searching(l);
    clock_text(h->last, at);
    Element* day = day_block(l->list, h->last, all ? "Remove Day" : "Remove These");
    Element* r   = listed_row(day, "row");
    say(r, T_time, NULL, str_c(at));
    put_icon(p, r, url, icons);
    Element *t = add(r, T_div, "t"), *a = link_to(t, "name", url, S(""));
    if (title.n)
        say_marked(a, &l->words, title);
    else
        put_address(a, &l->words, url);
    if (title.n && host.n) {
        Element* site = put_button(t, "u", "site", "");
        say_marked(site, &l->words, host);
        snprintf(tip, sizeof tip, tr("Show only " STR_FMT), STR_ARG(str_sub(host, 0, 250)));
        el_set(site, A_title, tr_text(str_c(tip)));
    }
    if (title.n && l->words.n) {
        size_t end = host.n ? (size_t)(host.p + host.n - url.p) : 0;
        if (words_score(&l->words, title, str_sub(url, 0, end)) <= 0)
            put_address(add(t, T_span, "where"), &l->words, url);
    }
    put_cross(add(r, T_div, "does"), "del", "Remove from history");
}

/**
 * Append the next rows, those of pages visited before the ones that are there.
 * @param p (Profile*)
 * @param l (Library*)
 * @param rows (int)
 * @return (size_t) how many pages there were to choose from
 */
static size_t put_rows(Profile* p, Library* l, int rows) {
    HistList v   = {0};
    HistEnt mark = {.last = INFINITY, .url = ""}, *after = &mark;
    Str until  = get_data(l->list, "data-until");
    char* seen = until.n ? str_dupz(until) : NULL;
    if (seen) {
        mark.last = num_data(l->list, "data-at");
        mark.url  = seen;
    }
    for (size_t i = 0; i < p->hist.n; i++) {
        HistEnt* h = p->hist.p[i];
        if ((!seen || by_visit(&h, &after) > 0) &&
            words_may(&l->words, &h->pairs, h->title, h->url) &&
            words_score(&l->words, str_c(h->title), str_c(h->url)) > 0)
            vec_push(&v, h);
    }
    if (v.n)
        qsort(v.p, v.n, sizeof *v.p, by_visit);
    IconCache icons = {0};
    size_t n        = MIN(v.n, (size_t)rows);
    for (size_t i = 0; i < n; i++)
        put_page(p, l, v.p[i], &icons);
    icon_cache_free(&icons);
    if (n) {
        set_data(l->list, "data-at", "%a", v.p[n - 1]->last);
        el_set(l->list, ATOM("data-until"), str_c(v.p[n - 1]->url));
    }
    set_data(l->list, "data-more", "%d", v.n > n);
    free(seen);
    size_t all = v.n;
    vec_free(&v);
    return all;
}

/**
 * Say above the list how many pages a search has found, and offer to remove them.
 * @param l (Library*)
 * @param n (size_t)
 * @return (void)
 */
static void put_found(Library* l, size_t n) {
    Buf b = {0};
    while (l->found->n.first)
        node_remove(l->found->n.first);
    set_data(l->found, "data-n", "%zu", n);
    if (!n || !library_searching(l))
        return;
    put_count(&b, n);
    buf_puts(&b, n == 1 ? tr_text(S(" page")) : tr_text(S(" pages")));
    if (l->words.site.n && !l->words.n) {
        buf_puts(&b, tr_text(S(" on ")));
        buf_puts(&b, l->words.site);
    }
    say(l->found, T_span, NULL, buf_str(&b));
    put_button(l->found, "flat", "these", n == 1 ? "Remove It" : "Remove All of Them");
    buf_free(&b);
}

/**
 * Make all rows anew.
 * @param p (Profile*)
 * @param l (Library*)
 * @param rows (int)
 * @return (void)
 */
static void fill(Profile* p, Library* l, int rows) {
    library_empty(l);
    if (!removed.n && !app.shelf.cleared.n && !app.shelf.copies.n && library_undo(l->page))
        library_quiet(l);
    el_remove_attr(l->list, ATOM("data-until"));
    size_t n = put_rows(p, l, rows);
    set_data(l->list, "data-gen", "%u", p->hist_gen);
    put_found(l, n);
    if (!n)
        say(l->list, T_p, "dim after",
            library_searching(l) ? S("Nothing in your history matches.")
                                 : S("Pages you visit will be listed here."));
}

/**
 * Build about:history.
 * @param p (Profile*)
 * @param query (Str)
 * @param o (Doc*)
 * @return (void)
 */
void page_history(Profile* p, Str query, Doc* o) {
    static const char* const ranges[][2] = {{"hour", "The Last Hour"},
                                            {"today", "Today"},
                                            {"week", "The Last 7 Days"},
                                            {"month", "The Last 4 Weeks"},
                                            {"all", "Everything\xE2\x80\xA6"}};
    Library l;
    library_build(o, S("History"), "Search titles and addresses", query, &l);
    Element* b = put_button(l.tools, "flat opens", "menu", "Clear\xE2\x80\xA6");
    el_set(b, ATOM("aria-expanded"), S("false"));
    Element* menu = add(l.tools, T_div, "menu");
    for (size_t i = 0; i < ARRAY_LEN(ranges); i++)
        put_button(menu, NULL, ranges[i][0], ranges[i][1]);
    fill(p, &l, ROWS);
    library_free(&l);
    library_listen(o->page, LIB_HISTORY);
}

/**
 * Take pages that have just left the history out of the archive and the backups too: a stretch of
 * time as a whole, of what is later or when only some pages are meant just these.
 * @param k (const Pick*)
 * @param pages (const HistList*)
 * @param more (bool) it joins what Undo brings back
 * @param copies (size_t*) how many backups are gone
 * @return (size_t) how many closed tabs and folders are gone
 */
static size_t forget_closed(const Pick* k, const HistList* pages, bool more, size_t* copies) {
    bool some = k->url.n || k->words->n || k->words->site.n;
    Traces t  = {.from  = some ? 0 : k->from,
                 .to    = some ? 0 : k->to,
                 .pages = pages,
                 .words = some && !k->url.n && k->to == INFINITY ? k->words : NULL};
    return traces_forget(&t, more, copies);
}

/**
 * Append what was removed: "3 pages, 1 closed tab and 1 backup".
 * @param b (Buf*)
 * @param n (const size_t[3]) of each; none of those with 0 is said
 * @return (void)
 */
static void put_removed(Buf* b, const size_t n[3]) {
    const char* const what[] = {trn(n[0], "page", "pages"), trn(n[1], "closed tab", "closed tabs"),
                                trn(n[2], "backup", "backups")};
    int left                 = (n[0] > 0) + (n[1] > 0) + (n[2] > 0);
    for (int i = 0; i < 3; i++) {
        if (!n[i])
            continue;
        put_count(b, n[i]);
        buf_printf(b, " %s%s", what[i], --left > 1 ? ", " : left == 1 ? tr(" and ") : "");
    }
}

/**
 * Take pages out of the history, the archive and the backups, on disk too.
 * @param k (Pick*)
 * @param more (bool) Undo is to bring back what went before as well
 * @param n (size_t[3]) gets how many pages, closed tabs and backups went
 * @return (bool) false when there were none
 */
static bool take_out(Pick* k, bool more, size_t n[3]) {
    HistList now = {0};
    profile_forget_where(&app.prof, picked, k, &now);
    n[1] = forget_closed(k, &now, more, &n[2]);
    n[0] = now.n;
    if (!n[0] && !n[1] && !n[2])
        return false;
    profile_forget_icons(&app.prof, &now);
    if (!more)
        hist_list_free(&removed);
    for (size_t i = 0; i < now.n; i++)
        vec_push(&removed, now.p[i]);
    vec_free(&now);
    pages_touch(LIB_HISTORY);
    return true;
}

/**
 * Take a page, or all pages of its host, out of the history for the command bar.
 * @param url (Str)
 * @param site (bool)
 * @return (bool) false when there were none
 */
bool history_forget(Str url, bool site) {
    size_t n[3];
    Words words;
    Buf q = {0};
    if (site) {
        buf_puts(&q, S("site:"));
        buf_puts(&q, short_host(url));
    }
    words_parse(&words, buf_str(&q));
    Pick k         = {.url = site ? S("") : url, .to = INFINITY, .words = &words};
    const bool any = (!site || words.site.n) && take_out(&k, false, n);
    words_free(&words);
    buf_free(&q);
    return any;
}

/**
 * Bring back what was removed last.
 * @return (void)
 */
void history_back(void) {
    profile_restore(&app.prof, &removed);
    traces_restore();
    pages_touch(LIB_HISTORY);
}

/**
 * Remove pages, on disk too, and say how many; they can be brought back.
 * @param l (Library*)
 * @param k (Pick*)
 * @param title (Str) of the page when it is a single one
 * @return (bool) false when there were none
 */
static bool forget(Library* l, Pick* k, Str title) {
    size_t n[3];
    if (!take_out(k, library_undo(l->page) != NULL, n)) {
        library_quiet(l);
        return false;
    }
    Buf b    = {0};
    bool one = removed.n == 1 && title.n;
    if (one && (n[1] || n[2]))
        buf_puts(&b, n[1] && n[2] ? S(", ") : tr_text(S(" and ")));
    put_removed(&b, (size_t[3]){one ? 0 : removed.n, n[1], n[2]});
    buf_putc(&b, 0);
    library_say(l, true, "Removed ", one ? title : S(""), b.p);
    buf_free(&b);
    return true;
}

/**
 * Remove the page of a row, and the heading of the day with its last row.
 * @param l (Library*)
 * @param row (Element*)
 * @return (void)
 */
static void forget_row(Library* l, Element* row) {
    Element *name = part_of(row, "name"), *block = as_el(row->n.parent);
    Buf title = {0};
    Pick k    = {.url = el_get(name, A_href)};
    node_text_content(&name->n, &title);
    int focused = library_focused_row(l);
    forget(l, &k, buf_str(&title));
    buf_free(&title);
    node_remove(&row->n);
    if (block && block->n.first == block->n.last)
        node_remove(&block->n);
    set_data(l->list, "data-gen", "%u", app.prof.hist_gen);
    int left = library_rows(l);
    if (!left)
        fill(&app.prof, l, ROWS);
    else
        put_found(l, (size_t)MAX(0, num_data(l->found, "data-n") - 1));
    if (left && left < ROWS / 2 && num_data(l->list, "data-more") > 0)
        put_rows(&app.prof, l, ROWS);
    library_focus_row(l, focused);
}

/**
 * Remove what was visited since a while ago, or ask before everything goes.
 * @param l (Library*)
 * @param range (Str) as in the menu; for any other nothing happens
 * @return (void)
 */
static void clear_range(Library* l, Str range) {
    f64 now = wall_ms(), today, tomorrow;
    day_bounds(now, &today, &tomorrow);
    Words any = {0};
    Pick k    = {.to = INFINITY, .words = &any};
    if (str_eq(range, S("hour")))
        k.from = now - 36e5;
    else if (str_eq(range, S("today")))
        k.from = today;
    else if (str_eq(range, S("week")))
        k.from = now - 7 * 864e5;
    else if (str_eq(range, S("month")))
        k.from = now - 28 * 864e5;
    else {
        if (str_eq(range, S("all")))
            win_command(app_front(), CMD_CLEAR_HISTORY);
        return;
    }
    if (!forget(l, &k, S("")))
        library_say(l, false, "Nothing was visited in that time", S(""), "");
}

/**
 * Make as many rows anew as there are.
 * @param l (Library*)
 * @return (void)
 */
static void refill(Library* l) { fill(&app.prof, l, MAX(ROWS, library_rows(l))); }

/**
 * Show what a search finds, from the top.
 * @param l (Library*)
 * @return (void)
 */
static void search(Library* l) {
    fill(&app.prof, l, ROWS);
    page_scroll_to(l->page, 0, 0, false);
}

/**
 * Do what a button of the page says.
 * @param ev (const LiveEvent*)
 * @param l (Library*)
 * @return (void)
 */
static void act(const LiveEvent* ev, Library* l) {
    Element* row = row_of(ev->button);
    if (str_eq(ev->act, S("del")) && row) {
        forget_row(l, row);
        return;
    }
    if (str_eq(ev->act, S("site")) && row) {
        Buf q = {0};
        buf_puts(&q, S("site:"));
        buf_puts(&q, short_host(el_get(part_of(row, "name"), A_href)));
        library_search(l, buf_str(&q));
        buf_free(&q);
        search(l);
        return;
    }
    Pick k = {.to = INFINITY, .words = &l->words};
    if (str_eq(ev->act, S("undo"))) {
        history_back();
        library_quiet(l);
    } else if (str_eq(ev->act, S("these")))
        forget(l, &k, S(""));
    else if (str_eq(ev->act, S("day"))) {
        Element* block = as_el(ev->button->n.parent->parent);
        day_bounds(num_data(block, "data-from"), &k.from, &k.to);
        forget(l, &k, S(""));
    } else
        clear_range(l, ev->act);
    refill(l);
}

/**
 * Keep the search in the address, so that coming back to the page shows it again.
 * @param l (Library*)
 * @return (void)
 */
static void remember_search(Library* l) {
    Buf u = {0};
    Str q = control_value(l->search);
    buf_puts(&u, S("about:history"));
    if (q.n) {
        buf_puts(&u, S("?q="));
        url_percent_encode(q, "component", &u);
    }
    if (!str_eq(buf_str(&u), page_url(l->page)->href))
        page_push_state(l->page, JS_NULL, buf_str(&u), true);
    buf_free(&u);
}

/**
 * Handle an event in about:history.
 * @param ev (const LiveEvent*)
 * @return (bool) true: the page has dealt with it
 */
bool history_event(const LiveEvent* ev) {
    if (library_event(ev))
        return true;
    Library l;
    bool done = false;
    if (!library_of(ev->page, &l))
        return false;
    if (str_eq(ev->type, S("click"))) {
        done = ev->act.n > 0;
        if (done)
            act(ev, &l);
        else if (row_of(ev->target))
            remember_search(&l);
    } else if (str_eq(ev->type, S("input")) && ev->target == l.search)
        search(&l);
    else if (str_eq(ev->type, S("scroll")) && num_data(l.list, "data-more") > 0) {
        if (library_wants_rows(&l))
            put_rows(&app.prof, &l, ROWS);
    } else if (str_eq(ev->type, S("focus")) && !ev->target)
        history_refresh(ev->page);
    else if (str_eq(ev->type, S("keydown")) && row_of(ev->target) &&
             (str_eq(ev->key, S("Backspace")) || str_eq(ev->key, S("Delete")))) {
        forget_row(&l, row_of(ev->target));
        done = true;
    }
    library_free(&l);
    return done;
}

/**
 * Show the pages that were visited or removed since the rows were made, in the same place.
 * @param p (Page*)
 * @return (void)
 */
void history_refresh(Page* p) {
    Library l;
    if (library_of(p, &l) && num_data(l.list, "data-gen") != app.prof.hist_gen)
        library_refill(&l, refill);
    library_free(&l);
}

/**
 * Forget what Undo would bring back, and empty the page: the history was erased for good.
 * @return (void)
 */
void pages_history_erased(void) {
    hist_list_free(&removed);
    pages_touch(LIB_HISTORY);
}
