#include "pages_priv.h"
#include "passkeys.h"
#include "os.h"
#include <stdio.h>
#include <time.h>
#define ROWS 200

/**
 * Return the passkey that a row is about, or NULL.
 * @param row (Element*)
 * @return (const Passkey*)
 */
static const Passkey* passkey_of(Element* row) {
    Buf id             = {0};
    const Passkey* got = NULL;
    if (base64url_get(get_data(row, "data-id"), &id))
        for (size_t i = 0; i < passkeys_count() && !got; i++)
            got = str_eq(passkey_at(i)->id, buf_str(&id)) ? passkey_at(i) : NULL;
    buf_free(&id);
    return got;
}

/**
 * Append a day, after a word.
 * @param b (Buf*)
 * @param what (const char*)
 * @param when (f64) wall_ms, 0: nothing is appended
 * @return (void)
 */
static void put_day(Buf* b, const char* what, f64 when) {
    const time_t t = (time_t)(when / 1000);
    struct tm tm;
    char day[40];
    if (t && os_local_time(t, &tm) && words_time(day, sizeof day, "%e %B %Y", &tm))
        buf_printf(b, "%s%s %s", b->n ? ", " : "", tr(what), day + (*day == ' '));
}

/**
 * Append the row of a passkey.
 * @param l (Library*)
 * @param k (const Passkey*)
 * @param icons (IconCache*)
 * @return (void)
 */
static void put_passkey(Library* l, const Passkey* k, IconCache* icons) {
    Element* r = listed_row(l->list, "row");
    Buf b = {0}, id = {0};
    buf_puts(&b, S("https://"));
    buf_puts(&b, str_c(k->rp));
    base64url_put(k->id, &id);
    el_set(r, ATOM("data-id"), buf_str(&id));
    put_icon(&app.prof, r, buf_str(&b), icons);
    Element* t = add(r, T_div, "t");
    say_marked(link_to(t, "name", buf_str(&b), S("")), &l->words, str_c(k->rp));
    const char* name = *k->name ? k->name : *k->shown ? k->shown : "No name";
    say_marked(add(t, T_span, "u"), &l->words, str_c(name));
    b.n = 0;
    put_day(&b, "Made", k->made);
    put_day(&b, "last used", k->used);
    if (k->refused)
        say(t, T_span, "where fault", S("The site does not accept it any more"));
    else
        say(t, T_span, "where", buf_str(&b));
    put_cross(add(r, T_div, "does"), "del", "Remove passkey");
    buf_free(&b);
    buf_free(&id);
}

/**
 * Say what there is when there are no rows.
 * @param l (Library*)
 * @return (void)
 */
static void put_nothing(Library* l) {
    const SecretState s = passkeys_state();
    if (s != SECRET_OK && secret_proves()) {
        say(l->list, T_p, "dim after",
            s == SECRET_DENIED ? S("The system did not let this browser read its passkeys.")
                               : S("The passkeys could not be read. Nothing was changed."));
        put_button(l->list, "btn alt", "again", "Try Again");
    } else if (!passkeys_count())
        say(l->list, T_p, "dim after",
            secret_proves()
                ? S("When a site offers a passkey, " APP_NAME " can keep it on this device. It "
                    "takes the place of a password, and it opens only for you.")
                : S(APP_NAME " cannot keep passkeys on this system, which has no way for programs "
                             "to ask who is there. Security keys on USB work."));
    else
        say(l->list, T_p, "dim after", S("No passkey matches."));
}

/**
 * Append the next rows, up to a number of them.
 * @param l (Library*)
 * @param rows (int)
 * @return (void)
 */
static void put_rows(Library* l, int rows) {
    IconCache icons = {0};
    size_t i        = (size_t)num_data(l->list, "data-next");
    for (; i < passkeys_count() && rows > 0; i++) {
        const Passkey* k = passkey_at(i);
        if (words_score(&l->words, str_c(k->name), str_c(k->rp)) > 0) {
            put_passkey(l, k, &icons);
            rows--;
        }
    }
    icon_cache_free(&icons);
    set_data(l->list, "data-next", "%zu", i);
    if (!l->list->n.first)
        put_nothing(l);
}

/**
 * Make all rows anew.
 * @param l (Library*)
 * @param rows (int)
 * @return (void)
 */
static void fill(Library* l, int rows) {
    library_empty(l);
    set_data(l->list, "data-next", "%d", 0);
    put_rows(l, rows);
}

/**
 * Make as many rows anew as there are.
 * @param l (Library*)
 * @return (void)
 */
static void refill(Library* l) { fill(l, MAX(ROWS, library_rows(l))); }

/**
 * Build about:passkeys.
 * @param query (Str)
 * @param o (Doc*)
 * @return (void)
 */
void page_passkeys(Str query, Doc* o) {
    Library l;
    library_build(o, S("Passkeys"), "Search passkeys", query, &l);
    link_to(l.tools, "flat", S("about:passwords"), S("Passwords"));
    fill(&l, ROWS);
    library_free(&l);
    library_listen(o->page, LIB_PASSKEYS);
}

/**
 * Remove a passkey, which Undo can bring back.
 * @param l (Library*)
 * @param row (Element*)
 * @return (void)
 */
static void remove_one(Library* l, Element* row) {
    const Passkey* k = passkey_of(row);
    if (!k)
        return;
    Buf site = {0}, id = {0};
    buf_puts(&site, str_c(k->rp));
    buf_puts(&id, k->id);
    const int focused = library_focused_row(l);
    if (!passkey_remove(buf_str(&id)))
        library_say(l, false, "This could not be removed: the system refused it", S(""), "");
    else {
        refill(l);
        library_say(l, true, "Removed the passkey for ", buf_str(&site),
                    ". The site may still list it");
        library_focus_row(l, focused);
    }
    buf_free(&site);
    buf_free(&id);
}

/**
 * Do what a button of the page says.
 * @param l (Library*)
 * @param act (Str)
 * @param row (Element*) or NULL
 * @return (void)
 */
static void act_on(Library* l, Str act, Element* row) {
    if (str_eq(act, S("del")) && row)
        remove_one(l, row);
    else if (str_eq(act, S("again"))) {
        passkeys_retry();
        refill(l);
    } else if (str_eq(act, S("undo"))) {
        const bool ok = passkey_undo();
        refill(l);
        if (ok)
            library_quiet(l);
        else
            library_say(l, false, "This was undone already, or the system refused it", S(""), "");
    }
}

/**
 * Handle an event in about:passkeys.
 * @param ev (const LiveEvent*)
 * @return (bool) true: the page has dealt with it
 */
bool passkeys_event(const LiveEvent* ev) {
    if (library_event(ev))
        return true;
    Library l;
    bool done    = false;
    Element* row = ev->target ? row_of(ev->target) : NULL;
    if (!library_of(ev->page, &l))
        return false;
    if (str_eq(ev->type, S("click")) && ev->act.n) {
        act_on(&l, ev->act, row_of(ev->button));
        done = true;
    } else if (str_eq(ev->type, S("input")) && ev->target == l.search) {
        fill(&l, ROWS);
        page_scroll_to(l.page, 0, 0, false);
    } else if (str_eq(ev->type, S("scroll"))) {
        if (num_data(l.list, "data-next") < (f64)passkeys_count() && library_wants_rows(&l))
            put_rows(&l, ROWS);
    } else if (str_eq(ev->type, S("keydown")) && row &&
               (str_eq(ev->key, S("Backspace")) || str_eq(ev->key, S("Delete")))) {
        remove_one(&l, row);
        done = true;
    }
    library_free(&l);
    return done;
}

/**
 * Show what was changed elsewhere.
 * @param p (Page*)
 * @return (void)
 */
void passkeys_refresh(Page* p) {
    Library l;
    if (library_of(p, &l))
        library_refill(&l, refill);
    library_free(&l);
}
