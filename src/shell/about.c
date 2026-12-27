#include "pages_priv.h"
#include "release.h"
#include "remove.h"
#include "os.h"
#include <stdio.h>
#include <string.h>

static const CRule rules[] = {
    R(SEL(CLASS("prose")), D(max_width, PX(640))),
    R(SEL(CLASS("prose"), DESC, TAG(h2)), D(margin_top, PX(28)), D(font_size, PX(16)),
      D(color, KW(inherit))),
    R(SEL(CLASS("prose"), DESC, TAG(p)), D(margin, PX(0), PX(0), PX(10))),
    R(SEL(CLASS("prose"), DESC, TAG(li)), D(margin, PX(0), PX(0), PX(6))),
    R(SEL(CLASS("prose"), DESC, TAG(ul)), D(margin, PX(0), PX(0), PX(14)),
      D(padding, PX(0), PX(0), PX(0), PX(20))),
    R(SEL(CLASS("source-of")), D(padding, PX(14), PX(0)), D(border_top, HAIR)),
    R(SEL(CLASS("source-of"), DESC, TAG(p)), D(margin, PX(2), PX(0), PX(0))),
    R(SEL(CLASS("source-of"), DESC, TAG(a), OR, CLASS("under"), DESC, TAG(a)),
      D(color, LD(0x0a5fd6, 0x7fb3ff))),
    R(SEL(CLASS("source-of"), DESC, TAG(a), IS_(hover), OR, CLASS("under"), DESC, TAG(a),
          IS_(hover)),
      D(text_decoration, KW(underline))),
    R(SEL(CLASS("terms"), DESC, TAG(h2)), D(scroll_margin_top, PX(16))),
    R(SEL(CLASS("terms"), DESC, TAG(p)), D(font_size, PX(12)), D(line_height, NUM(1.5)),
      D(color, GREY), D(margin, PX(0), PX(0), PX(8)), D(overflow_wrap, KW(anywhere))),
    R(SEL(CLASS("report")), D(margin, PX(8), PX(0), PX(12)), D(padding, PX(14), PX(16)),
      D(border_radius, PX(8)), D(background_color, LD(0xf4f4f6, 0x262629)),
      D(white_space, KW(pre_wrap)), D(overflow_wrap, KW(anywhere))),
    R(SEL(CLASS("under")), D(display, KW(flex)), D(gap, PX(18)), D(margin_top, PX(24))),
    R(SEL(CLASS("row")), D(display, KW(flex)), D(flex_wrap, KW(wrap)), D(align_items, KW(center)),
      D(gap, PX(8)), D(font_size, PX(13)), D(margin, PX(0), PX(0), PX(28))),
};

/**
 * Append paragraphs of a text, one for each of its lines.
 * @param parent (Element*)
 * @param s (Str)
 * @return (void)
 */
static void paragraphs(Element* parent, Str s) {
    while (s.n) {
        ptrdiff_t end = str_find_ch(s, '\n');
        size_t n      = end < 0 ? s.n : (size_t)end;
        if (n)
            say(parent, T_p, NULL, str_sub(s, 0, n));
        s = str_sub(s, n + 1, s.n);
    }
}

/**
 * Build about:credits.
 * @param o (Doc*)
 * @return (void)
 */
static void page_credits(Doc* o) {
    char id[16];
    Element* m = page_head(o, S("Credits"));
    say(m, T_h1, NULL, S("Credits"));
    say(m, T_p, "dim",
        S("Parts of " APP_NAME " that were made by others. Thank you. Everything else in it was "
          "written for it."));
    for (int i = 0; i < ncredits; i++) {
        const Credit* c = &credits[i];
        Element* r      = add(m, T_div, "source-of");
        link_to(r, "what", str_c(c->url), str_c(c->what));
        say(r, T_p, NULL, str_c(c->use));
        Element* p = add(r, T_p, "sub");
        text(p, str_c(c->whose));
        text(p, str_ends(str_c(c->whose), S(".")) ? S(" ") : S(". "));
        for (int k = 0; k < ncredit_texts; k++)
            if (!strcmp(credit_texts[k].name, c->licence)) {
                snprintf(id, sizeof id, "#terms-%d", k);
                link_to(p, NULL, str_c(id), str_c(c->licence));
            }
    }
    Element* own = add(m, T_div, "source-of");
    say(own, T_span, "what", S(APP_NAME));
    say(own, T_p, NULL,
        APP_LICENCE[0] ? S(APP_LICENCE)
                       : S("No license has been granted yet: all rights are reserved."));
    Element* t = add(m, T_div, "terms");
    for (int k = 0; k < ncredit_texts; k++) {
        snprintf(id, sizeof id, "terms-%d", k);
        el_set(say(t, T_h2, NULL, str_c(credit_texts[k].name)), A_id, str_c(id));
        paragraphs(t, str_c(credit_texts[k].text));
    }
}

typedef struct Topic {
    const char* title;
    const char* points[13];
} Topic;

/* clang-format off */
static const Topic topics[] = {
    {"What leaves this computer",
     {"Requests to the pages you open, and to other sites that these pages use. A site sees your "
      "network address, as with every browser. Names of sites are looked up through the system, by the "
      "service that is set there. Whoever runs the network sees the names of the sites, too, unless a "
      "site can take its name encrypted.",
      "What you search for goes to the search engine from the settings when you press Return. "
      "Nothing is sent while you type.",
      "Requests to sites name the most used browser and a fixed version of the system, not this browser "
      "and not your computer, ask for English pages, and carry the signal Sec-GPC, which says that you do not want to be tracked. Other sites learn "
      "at most which site you come from, not which page.",
      "An address that begins with http is tried with https first.",
      "The icon of a tab is fetched from the site itself.",
      "The lists EasyList and EasyPrivacy are fetched from easylist.to when you press the button for "
      "that in the settings, and never otherwise.",
      "Lists of dangerous sites are fetched from cdn.jsdelivr.net and phish.co.za, once a day and "
      "once a week if you have agreed to it, or when you press the button. Every address is looked up "
      "in them on this computer, and sent to nobody.",
      "The feeds of live folders that you have made, or lists of GitHub from api.github.com: once a day, "
      "every hour or by hand, as you chose, and only while the browser is open. A request carries no "
      "cookies and no number, only the address, and for a week at most the mark that the site gave its "
      "last answer. Without such a folder nothing is asked.",
      "If you allow a site to know where you are, the system finds that out with its location service, which is Apple's on a Mac. "
      "The site learns it rounded to about a kilometer, unless you allow the exact position.",
      "Extensions that you add can send what they may read, to anybody. What they may read is shown "
      "before you add one."}},
    {"What never happens",
     {"There is no account, no telemetry, no advertising, and no number that stands for you or for "
      "this copy.",
      "This browser tells nobody what you visit, search for, type or download, but the sites themselves "
      "and those that their pages use. The makers of this browser are not told, either."}},
    {"What is refused",
     {"Requests to known advertisers and trackers, unless you allow them for a site or for all.",
      "Cookies of other sites inside a page, and storage of other sites is kept apart for each site "
      "that you visit.",
      "Parameters in addresses that only serve to follow you, and the pings that links can send."}},
    {"What is kept on this computer",
     {"History, the latest 20,000 pages at most, until you delete it; bookmarks; the list of "
      "downloads; settings, also those for single sites, which name these sites.",
      "The open tabs with their titles, their own history and how far they were scrolled, to bring "
      "them back after a restart. What you type into pages is not written down.",
      "Tabs and folders that you close, in the archive, for 90 days unless the settings say otherwise, "
      "and a few copies of the open tabs from the last five weeks. What you remove from the history "
      "goes from both.",
      "The live folders with their addresses, and the newest entries of each feed with their titles.",
      "Passwords that you have the browser save. They are kept %V, stay on this computer unless you have them synced, and are given to a page only when you pick them.",
      "Passkeys that sites have you make here. They are kept %V, too, and work only on this computer. A "
      "site gets a signature made with one when you agree to it, never the key.",
      "Addresses and payment cards that you have the browser save. They, too, are given to a "
      "page only when you pick them. Cards are kept %V, without their security code.",
      "If you begin with it on the page about sync: a copy of your bookmarks, spaces, pinned tabs, favorites and settings, and of "
      "history and passwords if you choose so, encrypted, in the folder that you name there.",
      "What sites store: cookies, databases, files in the cache, and which sites want https only. "
      "Icons and pictures of sites, and filter lists.",
      "All but passwords, passkeys and cards is in the folder of the profile, which only you can read, and which is encrypted "
      "if the disk is. Deleting the folder deletes it.",
      "Of private windows only bookmarks and settings that are changed there, passkeys made there, words that you have the "
      "system learn, and downloaded files. The rest is in memory until the last of them is closed.",
      "Downloads go to your Downloads folder and are marked as files from the internet, for the "
      "system to check when you open them."}},
};
/* clang-format on */

/**
 * Append a heading with a list below it.
 * @param m (Element*)
 * @param t (const Topic*)
 * @return (void)
 */
static void topic(Element* m, const Topic* t) {
    say(m, T_h2, NULL, str_c(t->title));
    Element* l = add(m, T_ul, NULL);
    for (size_t i = 0; i < ARRAY_LEN(t->points) && t->points[i]; i++) {
        const Str text     = tr_text(str_c(t->points[i]));
        const ptrdiff_t at = str_find(text, S("%V"));
        Buf b              = {0};
        buf_puts(&b, at < 0 ? text : str_sub(text, 0, (size_t)at));
        if (at >= 0) {
            buf_puts(&b, str_c(tr(*os_brand.vault ? os_brand.vault : "nowhere on this system")));
            buf_puts(&b, str_sub(text, (size_t)at + 2, text.n));
        }
        say(l, T_li, NULL, buf_str(&b));
        buf_free(&b);
    }
}

/**
 * Append what this build does about updates and crashes, which depends on the build.
 * @param m (Element*)
 * @return (void)
 */
static void privacy_of_build(Element* m) {
    Buf b = {0};
    say(m, T_h2, NULL, S("Updates"));
    if (release_info.update_url[0]) {
        Str host = url_host_of(str_c(release_info.update_url));
        buf_printf(
            &b,
            tr("If you agree to it, " STR_FMT " is asked once a day whether there is a newer "
               "version, and otherwise when you press the button. The request is the same from "
               "everybody: it has no cookie, no number, and does not say which version you have. "
               "A newer version is fetched from there, too, and waits beside this one until you "
               "restart into it. The server sees your network address, as every server does."),
            STR_ARG(host));
        say(m, T_p, NULL, buf_str(&b));
    } else
        say(m, T_p, NULL, S("This build names no server for updates and never looks for any."));
    say(m, T_h2, NULL, S("Crash reports"));
    say(m, T_p, NULL,
        S("When the browser stops unexpectedly it writes down where in the program that was, the "
          "day, its version, and the version of the system. It writes no addresses, titles, typed "
          "text, "
          "names of folders or contents of memory. The latest ten reports stay on this computer."));
    b.n = 0;
    if (release_info.crash_url[0]) {
        Str host = url_host_of(str_c(release_info.crash_url));
        buf_printf(&b,
                   tr("You can read a report in full and send it to " STR_FMT
                      " with a button. Without that it is not sent."),
                   STR_ARG(host));
        say(m, T_p, NULL, buf_str(&b));
    } else
        say(m, T_p, NULL, S("This build names no server for reports: none is ever sent."));
    say(m, T_p, NULL, S("The system may write reports of its own, which its settings are about."));
    buf_free(&b);
}

/**
 * Build about:privacy.
 * @param p (const Profile*)
 * @param o (Doc*)
 * @return (void)
 */
static void page_privacy(const Profile* p, Doc* o) {
    Element* m = page_head(o, S("Privacy"));
    say(m, T_h1, NULL, S("Privacy"));
    say(m, T_p, "dim", S("What " APP_NAME " sends, to whom, and what it keeps. This is a draft."));
    Element* t = add(m, T_div, "prose");
    for (size_t i = 0; i < ARRAY_LEN(topics); i++)
        topic(t, &topics[i]);
    say(t, T_p, "dim", p->dir ? S("The folder of this profile:") : S("This profile is not saved."));
    if (p->dir)
        say(add(t, T_p, NULL), T_code, NULL, str_c(p->dir));
    privacy_of_build(t);
}

/**
 * Append a report in full, with what can be done with it.
 * @param m (Element*)
 * @param r (const CrashReport*)
 * @return (void)
 */
static void put_report(Element* m, const CrashReport* r) {
    Buf b = {0};
    if (!crash_read(r->name, &b))
        return;
    say(m, T_pre, "report", buf_str(&b));
    Element* row = add(m, T_div, "row");
    if (release_info.crash_url[0] && !r->sent)
        text(act_link(row, "btn", "crashes", "send", str_c(r->name), S("")), S("Send This Report"));
    text(act_link(row, "btn alt", "crashes", "drop", str_c(r->name), S("")), S("Delete"));
    if (r->sent)
        say(row, T_span, "dim", S("Sent"));
    buf_free(&b);
}

/**
 * Build about:crashes, first doing what its URL asks for.
 * @param q (const Query*)
 * @param act (bool)
 * @param o (Doc*)
 * @return (void)
 */
static void page_crashes(const Query* q, bool act, Doc* o) {
    Str send = query_get(q, "send"), drop = query_get(q, "drop");
    CrashReports l;
    if (act && send.n)
        crash_send(send.p);
    if (act && drop.n)
        crash_drop(drop.p);
    crash_list(&l);
    Element* m = page_head(o, S("Crash Reports"));
    if (crash_careful()) {
        say(m, T_h1, NULL, S("Your tabs are here, but not loaded"));
        say(m, T_p, NULL,
            S("The browser stopped twice in a row soon after it was opened. One of the pages may "
              "be the reason, so each tab loads only when you go to it. Extensions are switched "
              "off; you can switch them on again in Extensions."));
    } else
        say(m, T_h1, NULL, S("Crash Reports"));
    if (!l.n)
        say(m, T_p, "dim", S("There are none."));
    else
        say(m, T_p, "dim",
            release_info.crash_url[0]
                ? S("Below is all that a report says. It is sent only when you press the button.")
                : S("They stay on this computer: this build has nowhere to send them."));
    if (crash_note()[0])
        say(m, T_p, NULL, str_c(crash_note()));
    for (size_t i = 0; i < l.n; i++)
        put_report(m, &l.p[i]);
    vec_free(&l);
}

/**
 * Append a setting with a second line below its name.
 * @param o (Doc*)
 * @param title (const char*)
 * @param about (Str)
 * @return (Element*) the row, for buttons
 */
static Element* setting_about(Doc* o, const char* title, Str about) {
    Element* r = add(o->main, T_div, "set");
    say(say(r, T_span, "what", str_c(title)), T_span, "sub", about);
    return r;
}

/**
 * Append a button that runs an action of the settings.
 * @param r (Element*)
 * @param key (const char*)
 * @param value (const char*)
 * @param label (const char*)
 * @return (void)
 */
static void button(Element* r, const char* key, const char* value, const char* label) {
    text(act_link(r, "btn alt", "settings", key, str_c(value), S("")), str_c(label));
}

/**
 * Append the settings about updates, for builds that have them.
 * @param p (const Profile*)
 * @param o (Doc*)
 * @return (void)
 */
static void settings_updates(const Profile* p, Doc* o) {
    const char* note;
    UpdateState s = update_state(&note);
    Buf b         = {0};
    Element* seg  = setting(o, "Look for updates");
    choice(seg, "updates", UPDATES_DAILY, p->set.updates == UPDATES_DAILY, "Once a Day");
    choice(seg, "updates", UPDATES_BY_HAND, p->set.updates != UPDATES_DAILY, "Only When Asked");
    if (s == UPDATE_READY)
        buf_printf(&b, tr("Version %s is ready. All tabs come back after the restart."), note);
    else
        buf_printf(&b, tr("This is version %s. %s"), release_info.version,
                   tr(s == UPDATE_ASKING      ? "Looking for a newer one"
                      : s == UPDATE_LOADING   ? "Fetching a newer one"
                      : s == UPDATE_PREPARING ? "Checking the newer one"
                      : s == UPDATE_CURRENT   ? "There is no newer one."
                      : s == UPDATE_FAILED    ? note
                                              : ""));
    Element* r = setting_about(o, "Version", buf_str(&b));
    if (s == UPDATE_READY)
        text(act_link(r, "btn", "settings", "update", S("restart"), S("")), S("Restart to Update"));
    else if (s != UPDATE_ASKING && s != UPDATE_LOADING && s != UPDATE_PREPARING)
        button(r, "update", "check", "Look Now");
    buf_free(&b);
}

/**
 * Append the settings about the application itself.
 * @param p (Profile*)
 * @param o (Doc*)
 * @return (void)
 */
void about_settings(Profile* p, Doc* o) {
    int is = release_is_default();
    if (is == 1)
        setting_about(o, "Default browser", S("Links from other applications open here."));
    else if (!is)
        button(setting_about(o, "Default browser",
                             S("Links from other applications open in another browser.")),
               "default", "1", "Make Default\u2026");
    if (update_possible())
        settings_updates(p, o);
}

/**
 * Append the links to the pages about the application.
 * @param m (Element*)
 * @return (void)
 */
void about_links(Element* m) {
    Element* l = add(m, T_div, "under");
    link_to(l, NULL, S("about:privacy"), S("Privacy"));
    link_to(l, NULL, S("about:credits"), S("Credits"));
    link_to(l, NULL, S("about:crashes"), S("Crash Reports"));
}

/**
 * Do what the URL of the settings or of the welcome asks for.
 * @param p (Profile*)
 * @param q (const Query*)
 * @return (void)
 */
void about_action(Profile* p, const Query* q) {
    Str v;
    if ((v = query_get(q, "updates")).n) {
        p->set.updates = (u8)CLAMP(atoi(v.p), UPDATES_UNASKED, UPDATES_BY_HAND);
        if (p->set.updates == UPDATES_DAILY)
            update_check();
    }
    if (str_eq(v = query_get(q, "update"), S("check")))
        update_check();
    else if (str_eq(v, S("restart")))
        update_restart();
    if (str_eq(query_get(q, "default"), S("1")) && release_is_default() == 0)
        plat_default_browser_ask();
}

/**
 * Give a page the style of the pages in this file.
 * @param o (Doc*)
 * @return (void)
 */
void about_style(Doc* o) {
    o->more  = rules;
    o->nmore = ARRAY_LEN(rules);
}

/**
 * Build one of the pages in this file.
 * @param p (Profile*)
 * @param name (Str)
 * @param q (const Query*)
 * @param act (bool) the URL has our nonce
 * @param o (Doc*)
 * @return (bool) false when the name is not one of theirs
 */
bool about_build(Profile* p, Str name, const Query* q, bool act, Doc* o) {
    bool crash = str_eq(name, S("crashes")), privacy = str_eq(name, S("privacy"));
    if (!crash && !privacy && !str_eq(name, S("credits")))
        return remove_build(name, q, act, o);
    about_style(o);
    if (crash)
        page_crashes(q, act, o);
    else if (privacy)
        page_privacy(p, o);
    else
        page_credits(o);
    return true;
}
