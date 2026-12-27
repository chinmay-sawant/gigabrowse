#include "pages_priv.h"
#include "autofill.h"
#include "os.h"
#include <stdio.h>
#include <stdlib.h>

static const struct {
    u8 part;
    const char *cls, *label;
} fields[] = {{SET_GIVEN, "given", "First name"},  {SET_FAMILY, "family", "Last name"},
              {SET_COMPANY, "company", "Company"}, {SET_LINE1, "line1", "Street"},
              {SET_LINE2, "line2", "Flat, floor"}, {SET_ZIP, "zip", "Postcode"},
              {SET_CITY, "city", "City"},          {SET_REGION, "region", "Region"},
              {SET_COUNTRY, "country", "Country"}, {SET_TEL, "tel", "Phone"},
              {SET_EMAIL, "email", "Email"},       {SET_NUMBER, "number", "Number"},
              {SET_HOLDER, "holder", "Name"},      {SET_MONTH, "ends", "Expires"}};

/**
 * Append the row of an address or a card.
 * @param l (Library*)
 * @param s (const FillSet*)
 * @return (bool) false when it is not what is searched for
 */
static bool put_set(Library* l, const FillSet* s) {
    Buf title = {0}, detail = {0};
    fill_title(s, &title);
    fill_detail(s, ~0u, FILL_NONE, &detail);
    const bool wanted = words_score(&l->words, buf_str(&title), buf_str(&detail)) > 0;
    if (wanted) {
        Element* r = listed_row(l->list, "row");
        set_data(r, "data-id", "%u", s->id);
        glyph(r, s->card ? IC_CARD : IC_PERSON, 18);
        Element* t    = add(r, T_div, "t");
        Element* name = put_button(t, "name", "edit", "");
        say_marked(name, &l->words, buf_str(&title));
        say_marked(add(t, T_span, "u"), &l->words, buf_str(&detail));
        Element* does = add(r, T_div, "does");
        put_button(does, "flat quiet", "edit", "Edit");
        put_cross(does, "del", s->card ? "Remove card" : "Remove address");
    }
    buf_free(&title);
    buf_free(&detail);
    return wanted;
}

/**
 * Say what stands where there are no cards.
 * @return (Str)
 */
static Str no_cards(void) {
    const SecretState s = fills_state();
    return s == SECRET_DENIED     ? S("The system did not let this browser read its cards.")
           : s == SECRET_NO_STORE ? S("This system has no place for secrets that this browser can "
                                      "use, so no cards are kept.")
           : s != SECRET_OK       ? S("The cards could not be read.")
           : os_brand.meta_keys   ? S("Cards are kept in the keychain of this Mac, without their "
                                        "security code. Touch ID or your Mac password allows each use.")
                                : S("Cards are kept where the system keeps secrets, without their "
                                    "security code. You are asked before each use.");
}

/**
 * Make all rows anew.
 * @param l (Library*)
 * @return (void)
 */
static void fill(Library* l) {
    library_empty(l);
    set_data(l->list, "data-gen", "%u", fills_gen());
    for (int card = 0; card <= 1; card++) {
        const size_t n = fills_count(card);
        Element* head  = say(l->list, T_h2, NULL, card ? S("Payment cards") : S("Addresses"));
        int shown      = 0;
        for (size_t i = 0; i < n; i++)
            shown += put_set(l, fills_at(card, i));
        if (shown)
            continue;
        if (library_searching(l))
            node_remove(&head->n);
        else
            say(l->list, T_p, "dim after",
                card ? no_cards()
                     : S("When you send a form with an address, " APP_NAME
                         " offers to save it. It stays on this device."));
    }
    if (!l->list->n.first)
        say(l->list, T_p, "dim after", S("Nothing matches."));
}

/**
 * Build about:autofill.
 * @param query (Str)
 * @param o (Doc*)
 * @return (void)
 */
void page_autofill(Str query, Doc* o) {
    Library l;
    fills_retry();
    library_build(o, S("Addresses and Cards"), "Search addresses and cards", query, &l);
    put_button(l.tools, "flat", "add", "Add Address");
    put_button(l.tools, "flat", "addcard", "Add Card");
    link_to(l.tools, "flat", S("about:settings#autofill"), S("Settings"));
    fill(&l);
    library_free(&l);
    library_listen(o->page, LIB_AUTOFILL);
}

/**
 * Return the row of a set, or NULL.
 * @param l (Library*)
 * @param id (u32)
 * @return (Element*)
 */
static Element* row_at(Library* l, u32 id) {
    for (Element* r = el_first_child(&l->list->n); r; r = el_next_sibling(r))
        if (row_of(r) == r && num_data(r, "data-id") == id)
            return r;
    return NULL;
}

/**
 * Put fields in the place of a row's contents.
 * @param l (Library*)
 * @param row (Element*)
 * @param s (const FillSet*) or NULL for a new one
 * @param card (bool)
 * @return (void)
 */
static void put_form(Library* l, Element* row, const FillSet* s, bool card) {
    while (row->n.first)
        node_remove(row->n.first);
    Element *f = add(row, T_form, "edit"), *first = NULL;
    set_data(f, "data-card", "%d", card);
    for (size_t i = 0; i < ARRAY_LEN(fields); i++) {
        const u8 part = fields[i].part;
        Buf v         = {0};
        if ((part >= SET_CARD) != card)
            continue;
        if (s && part == SET_MONTH)
            buf_printf(&v, "%s/%s", s->f[SET_MONTH], s->f[SET_YEAR]);
        else if (s && part == SET_COUNTRY && habits_country_name(str_c(s->f[part]), &v))
            ;
        else if (s && part != SET_NUMBER)
            buf_puts(&v, str_c(s->f[part]));
        Element* in = library_field(f, T_input, fields[i].cls, fields[i].label, buf_str(&v));
        first       = first ? first : in;
        buf_free(&v);
        if (part == SET_NUMBER && s) {
            char hint[200];
            snprintf(hint, sizeof hint, tr("Leave empty to keep the one ending in %s"), s->f[part]);
            el_set(in, A_placeholder, tr_text(str_c(hint)));
        } else if (part == SET_MONTH)
            el_set(in, A_placeholder, tr_text(S("MM/YYYY")));
    }
    Element* bar = add(f, T_div, "bar");
    el_set(put_button(bar, "btn", "save", "Save"), A_type, S("submit"));
    put_button(bar, "btn alt", "cancel", "Cancel");
    el_set(add(bar, T_span, "bad"), A_role, S("alert"));
    page_set_focus(l->page, first, false);
}

/**
 * Open empty fields for another address or card, above the others.
 * @param l (Library*)
 * @param card (bool)
 * @return (void)
 */
static void add_set(Library* l, bool card) {
    fill(l);
    Element* row = el_new(l->list->n.doc, NS_HTML, T_div);
    el_set(row, A_class, S("row"));
    set_data(row, "data-id", "%d", 0);
    node_insert(&l->list->n, &row->n, l->list->n.first);
    put_form(l, row, NULL, card);
    page_scroll_to(l->page, 0, 0, false);
}

/**
 * End editing a row, and give the focus to its name.
 * @param l (Library*)
 * @param id (u32)
 * @return (void)
 */
static void end_edit(Library* l, u32 id) {
    fill(l);
    Element* row = id ? row_at(l, id) : NULL;
    page_set_focus(l->page, row ? part_of(row, "name") : l->search, false);
}

/**
 * Say what is wrong with a field.
 * @param l (Library*)
 * @param row (Element*)
 * @param cls (const char*) of the field
 * @param why (Str)
 * @return (void)
 */
static void complain(Library* l, Element* row, const char* cls, Str why) {
    node_set_text_content(&part_of(row, "bad")->n, why);
    page_set_focus(l->page, part_of(row, cls), false);
}

/**
 * Return what was entered in a field of a row.
 * @param row (Element*)
 * @param cls (const char*)
 * @return (Str)
 */
static Str entered(Element* row, const char* cls) {
    Element* e = part_of(row, cls);
    return e ? str_trim(control_value(e)) : S("");
}

/**
 * Take over what was entered in a row, or say what is wrong. Cards go the way of those that a form
 * has sent, which looks at the number and the date.
 * @param l (Library*)
 * @param row (Element*)
 * @return (void)
 */
static void save_edit(Library* l, Element* row) {
    const u32 id     = (u32)num_data(row, "data-id");
    const bool card  = num_data(part_of(row, "edit"), "data-card") != 0;
    const FillSet* s = id ? fills_find(id) : NULL;
    const Str number = entered(row, "number");
    FillDraft d      = {0};
    Str f[SET__N];
    u32 now = 0;
    for (int i = 0; i < SET__N; i++)
        f[i] = S("");
    for (size_t i = 0; i < ARRAY_LEN(fields); i++)
        f[fields[i].part] = entered(row, fields[i].cls);
    char code[3];
    if (habits_country_code(f[SET_COUNTRY], code))
        f[SET_COUNTRY] = str_c(code);
    if (card) {
        FillSent sent                 = {.card = true};
        sent.values[FILL_CARD_NUMBER] = number.n || !s ? number : S("4111111111111111");
        sent.values[FILL_CARD_NAME]   = f[SET_HOLDER];
        sent.values[FILL_CARD_EXPIRY] = f[SET_MONTH];
        const bool ok                 = fill_draft(&sent, &d);
        for (int i = SET_CARD; i < SET__N && ok; i++)
            f[i] = d.f[i];
        if (!number.n)
            f[SET_NUMBER] = S("");
        sent.values[FILL_CARD_EXPIRY] = S("01/2030");
        FillDraft only                = {0};
        const bool date               = fill_draft(&sent, &only);
        fill_draft_free(&only);
        if (!ok) {
            complain(l, row, date ? "ends" : "number",
                     date ? S("Enter the date as on the card, such as 03/2028.")
                          : S("This is not the number of a card."));
            return;
        }
    } else if (!f[SET_GIVEN].n && !f[SET_FAMILY].n && !f[SET_COMPANY].n) {
        complain(l, row, "given", S("The name is missing."));
        return;
    }
    now = fills_put(s ? id : 0, card, f);
    fill_draft_free(&d);
    if (!now) {
        complain(l, row, card ? "holder" : "given", S("This could not be saved."));
        return;
    }
    pages_touch(LIB_AUTOFILL);
    end_edit(l, now);
}

/**
 * Remove an address or a card, which Undo can bring back.
 * @param l (Library*)
 * @param row (Element*)
 * @return (void)
 */
static void remove_set(Library* l, Element* row) {
    const FillSet* s = fills_find((u32)num_data(row, "data-id"));
    const int at     = library_focused_row(l);
    if (!s)
        return;
    const bool card = s->card;
    if (!fills_remove(s->id)) {
        library_say(l, false, "This could not be removed: the system refused it", S(""), "");
        return;
    }
    pages_touch(LIB_AUTOFILL);
    fill(l);
    library_say(l, true, card ? "Card removed" : "Address removed", S(""), "");
    library_focus_row(l, at);
}

/**
 * Do what a button says.
 * @param l (Library*)
 * @param act (Str)
 * @param row (Element*) or NULL
 * @return (void)
 */
static void act_on(Library* l, Str act, Element* row) {
    const u32 id = row ? (u32)num_data(row, "data-id") : 0;
    if (str_eq(act, S("add")) || str_eq(act, S("addcard")))
        add_set(l, str_eq(act, S("addcard")));
    else if (str_eq(act, S("undo"))) {
        const bool back = fills_undo();
        pages_touch(LIB_AUTOFILL);
        library_quiet(l);
        fill(l);
        if (!back)
            library_say(l, true, "This could not be brought back", S(""), "");
    } else if (row && str_eq(act, S("del")))
        remove_set(l, row);
    else if (row && str_eq(act, S("save")))
        save_edit(l, row);
    else if (row && str_eq(act, S("cancel")))
        end_edit(l, id);
    else if (fills_find(id) && str_eq(act, S("edit"))) {
        fill(l);
        if ((row = row_at(l, id)))
            put_form(l, row, fills_find(id), fills_find(id)->card);
    }
}

/**
 * Handle an event in about:autofill.
 * @param ev (const LiveEvent*)
 * @return (bool) true: the page has dealt with it
 */
bool autofill_event(const LiveEvent* ev) {
    Element* row       = ev->target ? row_of(ev->target) : NULL;
    const bool editing = row && part_of(row, "edit"), key = str_eq(ev->type, S("keydown"));
    Library l;
    bool done = false;
    if (!(editing && key) && library_event(ev))
        return true;
    if (!library_of(ev->page, &l))
        return false;
    if (str_eq(ev->type, S("click")) && ev->act.n) {
        act_on(&l, ev->act, row_of(ev->button));
        done = true;
    } else if (str_eq(ev->type, S("input")) && ev->target == l.search)
        fill(&l);
    else if (key && row && editing && str_eq(ev->key, S("Escape"))) {
        end_edit(&l, (u32)num_data(row, "data-id"));
        done = true;
    } else if (key && row && !editing &&
               (str_eq(ev->key, S("Backspace")) || str_eq(ev->key, S("Delete")))) {
        remove_set(&l, row);
        done = true;
    }
    library_free(&l);
    return done;
}

/**
 * Show what was changed elsewhere, unless something is being edited here.
 * @param p (Page*)
 * @return (void)
 */
void autofill_refresh(Page* p) {
    Library l;
    if (library_of(p, &l) && num_data(l.list, "data-gen") != fills_gen() &&
        !part_of(l.list, "edit"))
        library_refill(&l, fill);
    library_free(&l);
}

/**
 * Append the settings of addresses and cards to about:settings.
 * @param p (const Profile*)
 * @param o (Doc*)
 * @return (void)
 */
void autofill_settings(const Profile* p, Doc* o) {
    static const char part[] = "autofill";
    el_set(say(o->main, T_h2, NULL, S("Addresses and cards")), A_id, str_c(part));
    Element* s = setting(o, "Fill in forms");
    choice_at(s, part, "fillin", 1, p->set.autofill, "When I Choose");
    choice_at(s, part, "fillin", 0, !p->set.autofill, "Never");
    if (p->set.autofill) {
        s = setting(o, "Offer to save what I enter");
        choice_at(s, part, "fillkeep", 1, p->set.autofill_keep, "On");
        choice_at(s, part, "fillkeep", 0, !p->set.autofill_keep, "Off");
    }
    Element* r = add(o->main, T_div, "set");
    say(say(r, T_span, "what", S("Saved addresses and cards")), T_span, "sub",
        os_brand.meta_keys
            ? S("Cards are in the keychain of this Mac, without their security code.")
            : S("Cards are where the system keeps secrets, without their security code."));
    link_to(r, "btn alt", S("about:autofill"), S("Show"));
}

/**
 * Take over the settings that the URL of the settings page changes.
 * @param p (Profile*)
 * @param q (const Query*)
 * @return (void)
 */
void autofill_set(Profile* p, const Query* q) {
    Str v;
    if ((v = query_get(q, "fillin")).n)
        p->set.autofill = atoi(v.p) != 0;
    if ((v = query_get(q, "fillkeep")).n)
        p->set.autofill_keep = atoi(v.p) != 0;
}
