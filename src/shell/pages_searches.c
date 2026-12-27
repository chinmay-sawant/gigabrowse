#include "pages_priv.h"
#include "searches.h"
#include "window_priv.h"

static struct {
    SiteSearch search;
    int at;
    bool engine;
} removed;

/**
 * Append a row for search i.
 * @param l (Library*)
 * @param i (int)
 * @return (void)
 */
static void put_search(Library* l, int i) {
    const SiteSearch* s = searches_at(i);
    const bool engine   = app.prof.set.engine == nsearch_engines + i;
    Element* r          = listed_row(l->list, "row");
    el_set(r, ATOM("data-path"), str_c(s->key));
    say_marked(add(r, T_span, "key"), &l->words, str_c(s->key));
    Element* t = add(r, T_div, "t");
    say_marked(put_button(t, "name", "edit", ""), &l->words, str_c(s->name));
    put_address(add(t, T_span, "u"), &l->words, str_c(s->url));
    if (engine)
        say(t, T_span, "where", S("Used for all searches from the address field"));
    Element* does = add(r, T_div, "does");
    put_button(does, "flat quiet", engine ? "other" : "engine",
               engine ? "Use Another" : "Use for All");
    put_button(does, "flat quiet", "edit", "Edit");
    put_cross(does, "del", "Remove search");
}

/**
 * Make all rows anew.
 * @param l (Library*)
 * @return (void)
 */
static void fill(Library* l) {
    int rows = 0;
    library_empty(l);
    for (int i = 0; i < searches_count(); i++) {
        const SiteSearch* s = searches_at(i);
        Buf b               = {0};
        buf_printf(&b, "%s %s", s->key, s->name);
        if (!library_searching(l) || words_score(&l->words, buf_str(&b), str_c(s->url)) > 0) {
            put_search(l, i);
            rows++;
        }
        buf_free(&b);
    }
    if (!rows)
        say(l->list, T_p, "dim after",
            library_searching(l) ? S("No search matches.") : S("There are no site searches."));
    else if (!library_searching(l))
        say(l->list, T_p, "dim after sub",
            S("In the address field, type the short word shown before a site, a space and what you "
              "look for. Tab after the short word does the same. A site is asked how it is "
              "searched only when you choose \xE2\x80\x9C"
              "Add Search of This Site\xE2\x80\x9D."));
}

/**
 * Build about:searches.
 * @param query (Str)
 * @param o (Doc*)
 * @return (void)
 */
void page_searches(Str query, Doc* o) {
    Library l;
    library_build(o, S("Site Searches"), "Find a site search", query, &l);
    put_button(l.tools, "flat", "new", "Add Search");
    link_to(l.tools, "flat", S("about:settings"), S("Settings"));
    fill(&l);
    library_free(&l);
    library_listen(o->page, LIB_SEARCHES);
}

/**
 * Show about:searches (button of a message).
 * @param w (Win*)
 * @return (void)
 */
void searches_show(Win* w) { win_open(w, S("about:searches"), true, w->active + 1); }

/**
 * Return the number of the search a row stands for, or -1.
 * @param row (const Element*)
 * @return (int)
 */
static int index_of(const Element* row) { return searches_find(get_data(row, "data-path")); }

/**
 * Return the row of the search with a key, or NULL.
 * @param l (Library*)
 * @param key (Str)
 * @return (Element*)
 */
static Element* row_with(Library* l, Str key) {
    for (Element* r = el_first_child(&l->list->n); r; r = el_next_sibling(r))
        if (row_of(r) == r && str_ieq(get_data(r, "data-path"), key))
            return r;
    return NULL;
}

/**
 * Append a field for editing with its label before it.
 * @param form (Element*)
 * @param id (const char*)
 * @param label (const char*)
 * @param hint (const char*)
 * @param value (Str)
 * @return (Element*)
 */
static Element* put_field(Element* form, const char* id, const char* label, const char* hint,
                          Str value) {
    Element* line = add(form, T_label, "line");
    say(line, T_span, "k", str_c(label));
    Element* in = add(line, T_input, id);
    el_set(in, A_type, S("text"));
    el_set(in, A_placeholder, tr_text(str_c(hint)));
    el_set(in, A_autocomplete, S("off"));
    el_set(in, ATOM("spellcheck"), S("false"));
    el_set(in, A_value, value);
    return in;
}

/**
 * Put the fields of a search into a row, in the place of what it shows.
 * @param l (Library*)
 * @param row (Element*)
 * @param s (const SiteSearch*) NULL for a new one
 * @return (void)
 */
static void put_form(Library* l, Element* row, const SiteSearch* s) {
    while (row->n.first)
        node_remove(row->n.first);
    Element* f    = add(row, T_form, "edit");
    Element* name = put_field(f, "title", "Name", "YouTube", str_c(s ? s->name : ""));
    put_field(f, "short", "Short word", "yt", str_c(s ? s->key : ""));
    put_field(f, "address", "Address", "https://example.com/search?q=%s", str_c(s ? s->url : ""));
    say(f, T_span, "sub dim", S("%s in the address stands for the words that are searched for."));
    Element* bar = add(f, T_div, "bar");
    el_set(put_button(bar, "btn", "save", s ? "Save" : "Add"), A_type, S("submit"));
    put_button(bar, "btn alt", "cancel", "Cancel");
    el_set(add(bar, T_span, "bad"), A_role, S("alert"));
    page_set_focus(l->page, name, false);
    control_set_range(name, 0, UINT32_MAX, 0);
}

/**
 * Begin a new search at the top of the list.
 * @param l (Library*)
 * @return (void)
 */
static void add_new(Library* l) {
    if (library_searching(l))
        library_search(l, S(""));
    fill(l);
    Element* r = el_new(l->list->n.doc, NS_HTML, T_div);
    el_set(r, A_class, S("row"));
    node_insert(&l->list->n, &r->n, l->list->n.first);
    put_form(l, r, NULL);
    page_scroll_to(l->page, 0, 0, false);
}

/**
 * Take over what was entered in a row, or say what is wrong with it.
 * @param l (Library*)
 * @param row (Element*)
 * @return (void)
 */
static void save(Library* l, Element* row) {
    Str key = control_value(part_of(row, "short"));
    const char* why;
    if (!searches_put(index_of(row), key, control_value(part_of(row, "title")),
                      control_value(part_of(row, "address")), &why)) {
        node_set_text_content(&part_of(row, "bad")->n, str_c(why));
        return;
    }
    char* k = str_dupz(str_trim(key));
    pages_touch(LIB_SEARCHES);
    fill(l);
    row = row_with(l, str_c(k));
    free(k);
    page_set_focus(l->page, row ? part_of(row, "name") : l->search, false);
}

/**
 * Remove a search, which Undo can bring back.
 * @param l (Library*)
 * @param row (Element*)
 * @return (void)
 */
static void remove_search(Library* l, Element* row) {
    int i = index_of(row), focused = library_focused_row(l);
    if (i < 0)
        return;
    searches_drop(&removed.search);
    removed.engine = app.prof.set.engine == nsearch_engines + i;
    removed.at     = i;
    removed.search = searches_take(i);
    pages_touch(LIB_SEARCHES);
    fill(l);
    library_say(l, true, "Removed ", str_c(removed.search.name), "");
    library_focus_row(l, focused);
}

/**
 * Bring back the search that was removed last.
 * @param l (Library*)
 * @return (void)
 */
static void undo(Library* l) {
    const int i = searches_restore(removed.at, &removed.search);
    if (removed.engine && i >= 0)
        app.prof.set.engine = nsearch_engines + i;
    removed.engine = false;
    profile_save_settings(&app.prof);
    pages_touch(LIB_SEARCHES);
    library_quiet(l);
    fill(l);
}

/**
 * Do what a button of the page says.
 * @param l (Library*)
 * @param act (Str)
 * @param row (Element*) around the button, or NULL
 * @return (void)
 */
static void act_on(Library* l, Str act, Element* row) {
    const int i = row ? index_of(row) : -1;
    if (str_eq(act, S("new")))
        add_new(l);
    else if (str_eq(act, S("undo")))
        undo(l);
    else if (str_eq(act, S("cancel"))) {
        fill(l);
        page_set_focus(l->page, l->search, false);
    } else if (!row)
        return;
    else if (str_eq(act, S("save")))
        save(l, row);
    else if (str_eq(act, S("del")))
        remove_search(l, row);
    else if (str_eq(act, S("edit")) && i >= 0) {
        fill(l);
        row = row_with(l, str_c(searches_at(i)->key));
        if (row)
            put_form(l, row, searches_at(i));
    } else if (i >= 0) {
        app.prof.set.engine = str_eq(act, S("engine")) ? nsearch_engines + i : 0;
        profile_save_settings(&app.prof);
        pages_touch(LIB_SEARCHES);
        library_refill(l, fill);
    }
}

/**
 * Handle an event in about:searches.
 * @param ev (const LiveEvent*)
 * @return (bool) true: the page has dealt with it
 */
bool searches_event(const LiveEvent* ev) {
    if (library_event(ev))
        return true;
    Library l;
    bool done = false;
    if (!library_of(ev->page, &l))
        return false;
    Element* row = ev->target ? row_of(ev->target) : NULL;
    if (str_eq(ev->type, S("click")) && ev->act.n) {
        act_on(&l, ev->act, row_of(ev->button));
        done = true;
    } else if (str_eq(ev->type, S("input")) && ev->target == l.search)
        fill(&l);
    else if (str_eq(ev->type, S("keydown")) && row) {
        const bool form = part_of(row, "edit") != NULL;
        done            = true;
        if (form && str_eq(ev->key, S("Escape")))
            act_on(&l, S("cancel"), NULL);
        else if (!form && (str_eq(ev->key, S("Backspace")) || str_eq(ev->key, S("Delete"))))
            remove_search(&l, row);
        else
            done = false;
    }
    library_free(&l);
    return done;
}

/**
 * Show searches that were changed elsewhere, unless one is being edited here.
 * @param p (Page*)
 * @return (void)
 */
void searches_refresh(Page* p) {
    Library l;
    if (library_of(p, &l) && !part_of(l.list, "edit"))
        library_refill(&l, fill);
    library_free(&l);
}
