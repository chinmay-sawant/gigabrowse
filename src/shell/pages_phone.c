#include "phones.h"
#include "pages_priv.h"
#include "window_priv.h"
#include <stdio.h>

#define SHOWN 300

static struct {
    const Page* page;
    bool naming, forgetting;
    char removing[PHONE_ID_MOST + 1];
    const char* bad;
} g_ui;

/**
 * Forget what the page was in the middle of.
 * @param page (const Page*)
 * @return (void)
 */
static void begin_with(const Page* page) {
    memset(&g_ui, 0, sizeof g_ui);
    g_ui.page = page;
}

/**
 * Choose what is said on a computer or on a phone, where the other device is a computer.
 * @param computer (const char*)
 * @param phone (const char*)
 * @return (Str)
 */
static Str said(const char* computer, const char* phone) {
    return str_c(os_brand.mobile ? phone : computer);
}

/**
 * Append a field for the name of this computer, and a button.
 * @param m (Element*)
 * @param name (const char*)
 * @param act (const char*)
 * @param label (const char*) of the button
 * @return (Element*) the line, for more buttons
 */
static Element* put_field(Element* m, const char* name, const char* act, const char* label) {
    Element* line = add(add(m, T_div, "set"), T_div, "line");
    Element* in   = add(line, T_input, "called");
    el_set(in, A_type, S("text"));
    el_set(in, ATOM("aria-label"),
           tr_text(said("Name of this computer for phones", "Name of this phone for computers")));
    el_set(in, A_value, str_c(name));
    el_set(in, ATOM("maxlength"), S("32"));
    put_button(line, "btn", act, label);
    return line;
}

/**
 * Append what is said while it is off.
 * @param m (Element*)
 * @return (void)
 */
static void put_off(Element* m) {
    say(m, T_h2, NULL, S("What you need"));
    say(m, T_p, NULL,
        os_brand.mobile
            ? S("Install the free KDE Connect app on the computer. Both devices must be in your "
                "own network. "
                "Android does not say which network it is in, so you are asked about it each time.")
            : S("Install the free KDE Connect app on the phone, from the app store for Android or "
                "iPhone. Both devices must be in your own network."));
    say(m, T_p, NULL,
        S("GigaBrowse on the other device works too, and makes comparing the characters much "
          "safer."));
    say(m, T_h2, NULL, S("What happens when it is on"));
    say(m, T_p, NULL,
        said(
            "In networks that you call your own, and in no others, this computer says its name and "
            "listens for phones that you have connected. Before a phone is connected, you compare "
            "characters on both screens.",
            "In networks that you call your own, and in no others, this phone says its name and "
            "listens for computers that you have connected. Before a computer is connected, you "
            "compare characters on both screens."));
    if (os_brand.meta_keys)
        say(m, T_p, NULL,
            S("macOS will ask whether this browser may find devices in your local network. That is "
              "for "
              "this."));
    say(m, T_h2, NULL, said("The name that phones see", "The name that computers see"));
    put_field(m, tr(os_brand.mobile ? "My Phone" : "My Computer"), "on", "Turn On");
}

/**
 * Append the network that this computer is in.
 * @param m (Element*)
 * @param s (const PhoneState*)
 * @return (void)
 */
static void put_net(Element* m, const PhoneState* s) {
    Buf title = {0}, b = {0};
    if (!*s->net) {
        page_row(
            m, S("No local network"),
            said(
                "This computer is not in one now, or is in one that cannot be told apart from "
                "others. "
                "Nothing is sent or received.",
                "This phone is not in one now, or is in one that cannot be told apart from others. "
                "Nothing is sent or received."));
        return;
    }
    buf_printf(&title, tr("The network of the router %s"), s->router);
    if (!s->own)
        buf_puts(&b, tr_text(S("Is this your own network, such as at home? Until you say so, "
                               "nothing is sent or received in it.")));
    else if (s->port)
        buf_printf(&b,
                   os_brand.mobile
                       ? tr("One of yours. This phone listens at %d.%d.%d.%d, port %d.")
                       : tr("One of yours. This computer listens at %d.%d.%d.%d, port %d."),
                   s->me.ip[0], s->me.ip[1], s->me.ip[2], s->me.ip[3], s->port);
    else
        buf_puts(&b, tr_text(S("One of yours.")));
    put_button(page_row(m, buf_str(&title), buf_str(&b)), s->own ? "btn alt" : "btn",
               s->own ? "notmine" : "mine", s->own ? "Not Mine" : "This Is My Network");
    buf_free(&title);
    buf_free(&b);
}

/**
 * Append the phones that are paired.
 * @param m (Element*)
 * @return (void)
 */
static void put_phones(Element* m) {
    if (phones_at(0))
        say(m, T_h2, NULL, said("Your phones", "Your computers"));
    const Phone* p;
    for (size_t i = 0; (p = phones_at(i)); i++) {
        const bool asks = !strcmp(g_ui.removing, p->id);
        Buf name        = {0};
        phones_put_name(p->name, &name);
        Element* line =
            page_row(m, buf_str(&name),
                     asks ? S("It cannot send anything here any more until you connect it again.")
                     : p->conn ? S("Here now")
                               : said("Not here now. Open KDE Connect on it, in the same network.",
                                      "Not here now."));
        if (asks)
            put_button(line, "btn alt", "drop", "Cancel");
        set_data(
            put_button(line, asks ? "btn grave" : "btn alt", asks ? "remove" : "ask", "Remove"),
            "data-id", "%s", p->id);
        buf_free(&name);
    }
}

/**
 * Append what comparing the characters does not protect from.
 * @param m (Element*)
 * @return (void)
 */
static void put_warning(Element* m) {
    say(m, T_p, "sub",
        S("Connect only in a network where you trust everybody, never in a public one. The eight "
          "characters are what KDE Connect has, and they are too few: somebody in the network with "
          "a fast computer can be between the two devices and make both show the same."));
}

/**
 * Append how good the characters are, and a warning when the device is not this browser.
 * @param m (Element*)
 * @param a (const PhoneGuest*)
 * @return (void)
 */
static void put_strength(Element* m, const PhoneGuest* a) {
    if (a->ours) {
        say(m, T_p, "sub",
            S("The other device speaks as GigaBrowse. Somebody between the two would have to guess "
              "these characters, with a chance of one in a billion for each try."));
        return;
    }
    el_set(say(m, T_p, "bad",
               S("This device does not say that it is GigaBrowse, so this is the weaker way of KDE "
                 "Connect. If GigaBrowse runs on it, do not connect: somebody may be between the "
                 "two devices, or it is an old version.")),
           A_role, S("alert"));
    put_warning(m);
}

/**
 * Append that the other device has yet to answer.
 * @param m (Element*)
 * @param a (const PhoneGuest*)
 * @return (void)
 */
static void put_waiting(Element* m, const PhoneGuest* a) {
    Buf name = {0};
    phones_put_name(a->name, &name);
    say(m, T_h2, NULL, buf_str(&name));
    el_set(say(m, T_p, NULL,
               S("Waiting for the other device. This page must be open there and looking.")),
           A_role, S("status"));
    set_data(put_button(add(m, T_div, "line"), "btn alt", "differ", "Cancel"), "data-id", "%u",
             a->conn);
    buf_free(&name);
}

/**
 * Append the question whether both devices show the same.
 * @param m (Element*)
 * @param a (const PhoneGuest*)
 * @return (void)
 */
static void put_compare(Element* m, const PhoneGuest* a) {
    Buf b = {0};
    buf_puts(&b, tr_text(a->ours ? S("Does the other device show the same?")
                                 : said("Does the phone show the same?",
                                        "Does the computer show the same?")));
    buf_putc(&b, ' ');
    phones_put_name(a->name, &b);
    say(m, T_h2, NULL, buf_str(&b));
    Element* key = say(m, T_p, "same", str_c(a->key));
    el_set(key, A_role, S("status"));
    if (a->yes)
        say(m, T_p, NULL,
            a->ours ? S("Now accept it on the other device, if the same characters are there.")
                    : said("Now accept it on the phone, if the same characters are there.",
                           "Now accept it on the computer, if the same characters are there."));
    else
        say(m, T_p, NULL,
            a->ours
                ? S("Compare all six characters. If one differs, somebody else is between the "
                    "two devices.")
                : S("Compare all eight characters. If one differs, somebody else is between the "
                    "two devices."));
    put_strength(m, a);
    Element* line = add(m, T_div, "line");
    if (!a->yes)
        set_data(put_button(line, "btn", "same", "Yes, the Same"), "data-id", "%u", a->conn);
    set_data(put_button(line, "btn alt", "differ", a->yes ? "Cancel" : "No"), "data-id", "%u",
             a->conn);
    buf_free(&b);
}

/**
 * Append the way to connect another phone.
 * @param m (Element*)
 * @param s (const PhoneState*)
 * @return (void)
 */
static void put_seek(Element* m, const PhoneState* s) {
    const PhoneGuest* a;
    for (int i = 0; (a = phones_guest(i)); i++)
        if (a->ask && (a->began || *a->key)) {
            (*a->key ? put_compare : put_waiting)(m, a);
            return;
        }
    if (!s->port)
        return;
    say(m, T_h2, NULL, said("Connect a phone", "Connect a Computer"));
    if (s->seeking <= 0) {
        put_button(page_row(m,
                            said("Look for a phone in this network",
                                 "Look for a computer in this network"),
                            said("For three minutes other devices can find this computer.",
                                 "For three minutes other devices can find this phone.")),
                   "btn", "seek", os_brand.mobile ? "Look for a Computer" : "Look for a Phone");
        put_warning(m);
        return;
    }
    put_button(
        page_row(m, S("Looking\xE2\x80\xA6"),
                 said("Open KDE Connect on the phone and keep it open. Then choose Connect here.",
                      "Open KDE Connect on the computer. Then choose Connect here.")),
        "btn alt", "stop", "Stop");
    say(m, T_p, "sub",
        S("With GigaBrowse on the other device, open this page there too and look. Then choose "
          "Connect on one of the two."));
    for (int i = 0; (a = phones_guest(i)); i++) {
        Buf name = {0};
        phones_put_name(a->name, &name);
        set_data(put_button(page_row(m, buf_str(&name),
                                     a->ours ? S("GigaBrowse, not connected yet")
                                             : S("Not connected yet. Only the weaker way of KDE "
                                                 "Connect")),
                            "btn", "pair", "Connect"),
                 "data-id", "%u", a->conn);
        buf_free(&name);
    }
}

/**
 * Append what phones have sent in the last minutes.
 * @param m (Element*)
 * @return (void)
 */
static void put_items(Element* m) {
    const PhoneItem* t = phones_item(0);
    if (!t)
        return;
    say(m, T_h2, NULL, S("Sent in the last minutes"));
    for (int i = 0; (t = phones_item(i)); i++) {
        Buf from        = {0};
        const bool code = t->kind == GIFT_NOTE && *t->code;
        const Str what  = str_c(code ? t->code : *t->text ? t->text : t->link);
        if (*t->from) {
            phones_put_name(t->from, &from);
            buf_puts(&from, S(", "));
        }
        phones_put_name(t->phone, &from);
        Element* line = page_row(m, str_cut(what, SHOWN), buf_str(&from));
        set_data(put_button(line, "btn", "take", !code && *t->link ? "Open" : "Copy"), "data-id",
                 "%d", t->id);
        set_data(put_button(line, "btn alt", "forget", "Forget"), "data-id", "%d", t->id);
        buf_free(&from);
    }
}

/**
 * Append the name, and the end of it.
 * @param m (Element*)
 * @param s (const PhoneState*)
 * @return (void)
 */
static void put_end(Element* m, const PhoneState* s) {
    say(m, T_h2, NULL, said("This computer", "This phone"));
    if (g_ui.naming)
        put_button(put_field(m, s->name, "named", "Save"), "btn alt", "drop", "Cancel");
    else {
        Buf name = {0};
        phones_put_name(s->name, &name);
        put_button(
            page_row(m, buf_str(&name), said("What phones call it", "What computers call it")),
            "btn alt", "name", "Rename");
        buf_free(&name);
    }
    put_button(page_row(m, S("Turn it off"),
                        said("Nothing is sent or received. Your phones and networks are "
                             "kept for the next time.",
                             "Nothing is sent or received. Your computers are kept for "
                             "the next time.")),
               "btn alt", "off", "Turn Off");
    Element* line = page_row(m, S("Forget everything"),
                             said("Turns it off, and removes the phones, the networks and the key "
                                  "of this computer.",
                                  "Turns it off, and removes the computers and the key of this "
                                  "phone."));
    if (g_ui.forgetting)
        put_button(line, "btn alt", "drop", "Cancel");
    put_button(line, g_ui.forgetting ? "btn grave" : "btn alt", g_ui.forgetting ? "end" : "leave",
               g_ui.forgetting ? "Forget Everything" : "Forget\xE2\x80\xA6");
    say(m, T_p, "sub",
        said("Accepted from a phone: pages, texts, the clipboard when you send it, and out of "
             "notifications only a one-time code or a link, for two minutes and never written "
             "down. Not accepted: files, commands, remote control, contacts and SMS. An iPhone "
             "sends "
             "only while its app is open, and no notifications.",
             "Accepted from a computer: pages, texts, the clipboard when you send it, and out of "
             "notifications only a one-time code or a link, for two minutes and never written "
             "down. Not accepted: files, commands, remote control, contacts and SMS."));
}

/**
 * Fill the page.
 * @param m (Element*) its main, empty
 * @return (void)
 */
static void fill(Element* m) {
    PhoneState s;
    phones_state(&s);
    say(m, T_h1, NULL, str_c(phones_title(CMD_PHONE, "Connect a Phone", os_brand.mobile)));
    say(m, T_p, "dim",
        os_brand.mobile
            ? S("Pages to your computer and from it, straight through your own network. There is "
                "no account and no server.")
            : S("Pages, texts and one-time codes from your phone, and pages to it, straight "
                "through your own network. There is no account and no server."));
    const char* bad = g_ui.bad ? g_ui.bad : s.bad;
    if (bad)
        el_set(say(m, T_p, "bad", str_c(bad)), A_role, S("alert"));
    if (!s.on) {
        put_off(m);
        return;
    }
    put_net(m, &s);
    put_items(m);
    put_phones(m);
    put_seek(m, &s);
    put_end(m, &s);
}

/**
 * Build about:phone.
 * @param o (Doc*)
 * @return (void)
 */
void page_phone(Doc* o) {
    begin_with(o->page);
    page_form_look(o);
    fill(page_head(o, str_c(phones_title(CMD_PHONE, "Connect a Phone", os_brand.mobile))));
    library_listen(o->page, LIB_PHONE);
}

/**
 * Do what a button says about this computer.
 * @param p (Page*)
 * @param act (Str)
 * @param typed (Str) the name in the field
 * @return (bool) false: it is about something else
 */
static bool act_here(Page* p, Str act, Str typed) {
    if (str_eq(act, S("on")))
        g_ui.bad = phones_switch(true, typed);
    else if (str_eq(act, S("off")))
        phones_switch(false, S(""));
    else if (str_eq(act, S("end")))
        phones_forget();
    else if (str_eq(act, S("mine")) || str_eq(act, S("notmine")))
        phones_own_net(act.p[0] == 'm');
    else if (str_eq(act, S("seek")) || str_eq(act, S("stop")))
        phones_seek(act.p[1] == 'e');
    else if (str_eq(act, S("named")))
        phones_rename(typed);
    else if (str_eq(act, S("name")))
        g_ui.naming = true;
    else if (str_eq(act, S("leave")))
        g_ui.forgetting = true;
    else
        return false;
    return true;
}

/**
 * Do what a button says about a phone, or what one has sent.
 * @param p (Page*)
 * @param act (Str)
 * @param id (const char*) of what it is about
 * @return (void)
 */
static void act_there(Page* p, Str act, const char* id) {
    const u32 conn = (u32)strtoul(id, NULL, 10);
    const Tab* t   = tab_of_page(p);
    if (str_eq(act, S("pair")))
        phones_ask(conn);
    else if (str_eq(act, S("same")) || str_eq(act, S("differ")))
        phones_answer(conn, act.p[0] == 's');
    else if (str_eq(act, S("ask")))
        snprintf(g_ui.removing, sizeof g_ui.removing, "%s", id);
    else if (str_eq(act, S("remove")))
        phones_drop(id);
    else if (str_eq(act, S("forget")))
        phones_item_done((int)conn);
    else if (str_eq(act, S("take")) && t && t->win)
        phones_take(t->win, (int)conn);
}

/**
 * Handle an event in about:phone.
 * @param ev (const LiveEvent*)
 * @return (bool) true: the page has dealt with it
 */
bool phone_event(const LiveEvent* ev) {
    Element *m = page_main(ev->page), *in = m ? part_of(m, "called") : NULL;
    Str act = ev->act;
    if (!m)
        return false;
    if (str_eq(ev->type, S("keydown")) && in && ev->target == in) {
        if (str_eq(ev->key, S("Escape")) && g_ui.naming)
            act = S("drop");
        else if (str_eq(ev->key, S("Enter")))
            act = g_ui.naming ? S("named") : S("on");
        else
            return false;
    } else if (!str_eq(ev->type, S("click")) || !act.n)
        return false;
    char* what  = str_dupz(act);
    char* typed = str_dupz(in ? control_value(in) : S(""));
    char* id    = str_dupz(ev->button ? get_data(ev->button, "data-id") : S(""));
    begin_with(ev->page);
    if (!act_here(ev->page, str_c(what), str_c(typed)))
        act_there(ev->page, str_c(what), id);
    page_form_again(ev->page, fill, g_ui.naming);
    free(what);
    free(typed);
    free(id);
    return true;
}

/**
 * Show how it stands now, unless a name is being typed.
 * @param p (Page*)
 * @return (void)
 */
void phone_refresh(Page* p) {
    Element* m = page_main(p);
    if (m && !part_of(m, "called"))
        page_form_again(p, fill, g_ui.naming);
}
