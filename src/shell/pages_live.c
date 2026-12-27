#include "live.h"
#include "pages_priv.h"
#include "window_priv.h"
#include "os.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define PAGE "live"

static const CRule look[] = {
    R(SEL(CLASS("ask")), D(display, KW(flex)), D(flex_wrap, KW(wrap)), D(gap, PX(8)),
      D(margin, PX(14), PX(0), PX(6)), D(font_size, PX(13))),
    R(SEL(CLASS("ask"), CHILD, TAG(input)), D(flex, NUM(1), NUM(1), PX(240)), D(width, KW(auto)),
      D(min_width, PX(0)), D(height, PX(32))),
    R(SEL(TAG(button)), D(font, KW(inherit)), D(border, PX(0), KW(none)), D(height, PX(32))),
    R(SEL(CLASS("bad")), D(color, LD(0xb3261e, 0xff8a80)), D(font_size, PX(13))),
    R(SEL(CLASS("live")), D(padding, PX(16), PX(0)), D(border_top, HAIR)),
    R(SEL(CLASS("does")), D(display, KW(flex)), D(flex_wrap, KW(wrap)), D(align_items, KW(center)),
      D(gap, PX(10), PX(14)), D(margin_top, PX(10)), D(font_size, PX(13))),
    R(SEL(CLASS("does"), CHILD, CLASS("btn")), D(padding, PX(3), PX(14))),
    R(SEL(CLASS("said")), D(margin, PX(12), PX(0), PX(0)), D(font_weight, NUM(500)))};

typedef struct Said {
    const char* bad;
    Buf good;
} Said;

/**
 * Find the ordinary window that has a page in one of its tabs.
 * @param p (const Page*)
 * @return (Win*) or NULL
 */
static Win* ordinary(const Page* p) {
    for (size_t i = 0; i < app.wins.n; i++)
        for (size_t k = 0; !app.wins.p[i]->quick && k < app.wins.p[i]->tabs.n; k++)
            if (app.wins.p[i]->tabs.p[k]->page == p)
                return app.wins.p[i];
    return NULL;
}

/**
 * Make a folder that follows an address, unless there is one.
 * @param w (Win*) that shows the page, or NULL
 * @param url (Str)
 * @param name (Str)
 * @param out (Said*)
 * @return (void)
 */
static void follow(Win* w, Str url, Str name, Said* out) {
    LiveFolder* l = live_by_url(url);
    w             = w ? w : win_main();
    if (l) {
        buf_printf(&out->good, tr("The folder %s follows this already."),
                   live_place(l->id, NULL)->name);
        return;
    }
    if (!w || !(l = live_follow(w, url, name))) {
        out->bad = "There is no room for another live folder.";
        return;
    }
    buf_printf(&out->good, tr("The folder %s is in the sidebar."), live_place(l->id, NULL)->name);
    feed_free(&app.live->found);
    set_z(&app.live->found_on, S(""));
}

/**
 * Follow what was typed, or let the user choose when it can mean several things.
 * @param w (Win*) or NULL
 * @param typed (Str)
 * @param out (Said*)
 * @return (void)
 */
static void take_typed(Win* w, Str typed, Said* out) {
    Feed* f = &app.live->found;
    feed_free(f);
    set_z(&app.live->found_on, S(""));
    out->bad = live_find(typed, f);
    if (!out->bad && f->links.n == 1) {
        FeedLink one = f->links.p[0];
        *f           = (Feed){0};
        follow(w, str_c(one.url), str_c(one.title), out);
        free(one.url);
        free(one.title);
    }
}

/**
 * Follow one of the feeds that the page has offered.
 * @param w (Win*) or NULL
 * @param url (Str)
 * @param out (Said*)
 * @return (void)
 */
static void take_found(Win* w, Str url, Said* out) {
    const Feed* f = &app.live->found;
    Buf name = {0}, clean = {0};
    for (size_t i = 0; i < f->links.n; i++)
        if (str_eq(str_c(f->links.p[i].url), url))
            buf_puts(&name, str_c(f->links.p[i].title));
    if (text_address(url, S(""), true, &clean))
        follow(w, buf_str(&clean), buf_str(&name), out);
    buf_free(&name);
    buf_free(&clean);
}

/**
 * Do what was chosen for one of the folders.
 * @param l (LiveFolder*)
 * @param q (const Query*)
 * @param out (Said*)
 * @return (void)
 */
static void change(LiveFolder* l, const Query* q, Said* out) {
    Win* w    = NULL;
    Folder* f = live_place(l->id, &w);
    Str v;
    if ((v = query_get(q, "every")).n) {
        l->every = (u8)CLAMP(atoi(v.p), 0, LIVE_EVERY__N - 1);
        l->due   = l->read + (l->every == LIVE_HOUR ? 36e5 : 24 * 36e5);
    } else if ((v = query_get(q, "show")).n) {
        int was  = l->show;
        l->show  = CLAMP(atoi(v.p), 1, LIVE_SHOWN);
        l->fresh = true;
        if (live_github(l) && l->show > was)
            live_ask(l);
    } else if (query_get(q, "refresh").n)
        live_refresh(w, l);
    else if (query_get(q, "go").n)
        app.live->go = l->id;
    else if (query_get(q, "stop").n) {
        buf_printf(&out->good, tr("%s is an ordinary folder now. Nothing in it was closed."),
                   f ? f->name : tr("It"));
        live_stop(l);
    }
    live_touch();
    plat_wake();
}

/**
 * Append a moment: a time of today, or a day and a time.
 * @param b (Buf*)
 * @param when (f64)
 * @return (void)
 */
static void put_moment(Buf* b, f64 when) {
    f64 from, to;
    char at[16], day[32];
    day_bounds(wall_ms(), &from, &to);
    clock_text(when, at);
    if (when < from || when >= to) {
        time_t t = (time_t)(when / 1000);
        struct tm tm;
        os_local_time(t, &tm);
        words_time(day, sizeof day, "%e %B", &tm);
        buf_puts(b, str_trim(str_c(day)));
        buf_puts(b, tr_text(S(" at ")));
    } else
        buf_puts(b, tr_text(S("today at ")));
    buf_puts(b, str_c(at));
}

/**
 * Say whom a folder asks and when.
 * @param l (const LiveFolder*)
 * @param b (Buf*)
 * @return (void)
 */
static void put_facts(const LiveFolder* l, Buf* b) {
    static const char* const when[] = {"only when you say so", "every hour", "once a day"};
    buf_printf(b, tr("Asks " STR_FMT), STR_ARG(url_host_of(str_c(l->url))));
    if (*l->host)
        buf_printf(b, tr(", which passes on to %s,"), l->host);
    buf_printf(b, " %s", tr(when[l->every]));
    if (l->every != LIVE_HAND)
        buf_puts(b, tr_text(S(" while the browser is open")));
    buf_puts(b, S("."));
    if (l->read > 0) {
        buf_puts(b, tr_text(S(" Last answer ")));
        put_moment(b, l->read);
        buf_puts(b, S("."));
    }
    f64 next = MAX(l->due, l->hold);
    if (app.live->now.id == l->id || l->wanted)
        buf_puts(b, tr_text(S(" It is being asked now.")));
    else if (l->every != LIVE_HAND && l->trouble != LIVE_ENDED && next > wall_ms()) {
        buf_puts(b, tr_text(S(" Next request about ")));
        put_moment(b, next);
        buf_puts(b, S("."));
    }
}

/**
 * Say why the last request brought nothing.
 * @param l (const LiveFolder*)
 * @param b (Buf*) stays empty when it did
 * @return (void)
 */
static void put_trouble(const LiveFolder* l, Buf* b) {
    switch (l->trouble) {
    case LIVE_NO_ANSWER:
        buf_puts(b, tr_text(S("The site did not answer the last time.")));
        break;
    case LIVE_REFUSED:
        if (live_github(l) && (l->status == 422 || l->status == 404))
            buf_puts(
                b, tr_text(S(
                       "GitHub shows no such project or search to those who are not signed in.")));
        else
            buf_printf(b, tr("The site refused the last request (%d)."), l->status);
        break;
    case LIVE_NO_FEED:
        buf_puts(b, tr_text(S("What is at this address is not a feed, and names none.")));
        break;
    case LIVE_TOO_LARGE:
        buf_puts(b, tr_text(S("The feed is larger than 2 MB and could not be read.")));
        break;
    case LIVE_ENDED:
        buf_puts(b,
                 tr_text(S("The site says that this feed has ended. It is not asked any more.")));
        break;
    case LIVE_INSIDE:
        buf_puts(b, tr_text(S(
                        "The address leads into the local network, where a site has no business to "
                        "send you.")));
        break;
    case LIVE_LIMIT:
        buf_puts(b, tr_text(S("The site asks to be left alone until ")));
        put_moment(b, l->hold);
        buf_puts(b, S("."));
        break;
    default:
        break;
    }
}

/**
 * Append a choice of a folder: bold when it is on, else a link that makes it.
 * @param seg (Element*)
 * @param key (const char*)
 * @param v (int)
 * @param on (bool)
 * @param label (const char*)
 * @param id (Str) "id=" and that of the folder
 * @return (void)
 */
static void put_choice(Element* seg, const char* key, int v, bool on, const char* label, Str id) {
    char n[12];
    snprintf(n, sizeof n, "%d", v);
    if (on)
        say(seg, T_b, NULL, str_c(label));
    else
        text(act_link(seg, "act", PAGE, key, str_c(n), id), str_c(label));
    one_of(seg, on);
}

/**
 * Append a live folder with its choices.
 * @param o (Doc*)
 * @param l (const LiveFolder*)
 * @param f (const Folder*)
 * @return (void)
 */
static void put_folder(Doc* o, const LiveFolder* l, const Folder* f) {
    static const char* const every[] = {"By Hand", "Every Hour", "Every Day"};
    static const int numbers[]       = {5, 10, 20, 50};
    char id[24], n[64];
    Buf b = {0};
    snprintf(id, sizeof id, "id=%d", l->id);
    Element* card = add(o->main, T_div, "live");
    say(card, T_span, "what", str_c(f->name));
    if (space_count() > 1) {
        Str space = space_name(f->space);
        say(card, T_span, "dim", S(" in "));
        say(card, T_span, "dim", space);
    }
    put_facts(l, &b);
    say(card, T_span, "sub", buf_str(&b));
    b.n = 0;
    put_trouble(l, &b);
    if (b.n)
        say(card, T_div, "bad", buf_str(&b));
    Element *does = add(card, T_div, "does"), *seg = setting_choices(does, "Look for new pages");
    for (int i = 0; i < LIVE_EVERY__N; i++)
        put_choice(seg, "every", i, l->every == i, every[i], str_c(id));
    seg = setting_choices(does, "How many pages");
    for (size_t i = 0; i < ARRAY_LEN(numbers); i++) {
        snprintf(n, sizeof n, i ? "%d" : tr("Newest %d"), numbers[i]);
        put_choice(seg, "show", numbers[i], l->show == numbers[i], n, str_c(id));
    }
    does = add(card, T_div, "does");
    text(act_link(does, "act", PAGE, "refresh", S("1"), str_c(id)), S("Refresh Now"));
    text(act_link(does, "act", PAGE, "go", S("1"), str_c(id)), S("Show"));
    text(act_link(does, "act", PAGE, "stop", S("1"), str_c(id)), S("Stop Following"));
    buf_free(&b);
}

/**
 * Append what can be followed on the page that the user came from, or of what was typed.
 * @param o (Doc*)
 * @return (void)
 */
static void put_found(Doc* o) {
    const Feed* f = &app.live->found;
    Str from      = str_c(app.live->found_on ? app.live->found_on : "");
    Buf b         = {0};
    if (!from.n && !f->links.n)
        return;
    say(o->main, T_h2, NULL,
        from.n ? S("On the page you came from") : S("What do you want to follow?"));
    if (!f->links.n) {
        buf_printf(&b,
                   tr(STR_FMT " names no feed on this page. If you know the address of one, type "
                              "it below."),
                   STR_ARG(short_host(from)));
        say(o->main, T_p, "dim", buf_str(&b));
    }
    for (size_t i = 0; i < f->links.n; i++) {
        Str url = str_c(f->links.p[i].url), title = str_c(f->links.p[i].title);
        Element *row = add(o->main, T_div, "set"),
                *at  = say(row, T_span, "what", title.n ? title : url_host_of(url));
        b.n          = 0;
        buf_printf(&b, tr("Asks " STR_FMT " now, and then once a day unless you choose otherwise."),
                   STR_ARG(url_host_of(url)));
        say(at, T_span, "sub", buf_str(&b));
        if (live_by_url(url))
            say(row, T_span, "dim", S("In the sidebar"));
        else
            text(act_link(row, "btn", PAGE, "follow", url, S("")), S("Follow"));
    }
    buf_free(&b);
}

/**
 * Append the field for an address.
 * @param o (Doc*)
 * @param typed (Str) what was refused, or empty
 * @param s (const Said*)
 * @return (void)
 */
static void put_form(Doc* o, Str typed, const Said* s) {
    say(o->main, T_h2, NULL, S("Follow an address"));
    Element *f = add(o->main, T_form, "ask"), *t = add(f, T_input, NULL),
            *in = add(f, T_input, NULL);
    el_set(f, A_action, S("about:" PAGE));
    el_set(t, A_type, S("hidden"));
    el_set(t, A_name, S("t"));
    el_set(t, A_value, page_nonce());
    el_set(in, A_type, S("text"));
    el_set(in, A_name, S("find"));
    el_set(in, ATOM("aria-label"),
           tr_text(S("Address of a feed or a site, or a project on GitHub")));
    el_set(in, A_placeholder, tr_text(S("example.org/feed.xml, or owner/project on GitHub")));
    el_set(in, A_autocomplete, S("off"));
    el_set(in, ATOM("spellcheck"), S("false"));
    if (s->bad)
        el_set(in, A_value, typed);
    el_set(say(f, T_button, "btn", S("Follow")), A_type, S("submit"));
    if (s->bad)
        el_set(say(o->main, T_p, "bad", str_c(s->bad)), A_role, S("alert"));
    if (s->good.n)
        el_set(say(o->main, T_p, "said", buf_str(&s->good)), A_role, S("status"));
}

/**
 * Append what a site learns, and when nothing is asked.
 * @param o (Doc*)
 * @return (void)
 */
static void put_promise(Doc* o) {
    say(o->main, T_h2, NULL, S("What a site learns"));
    say(o->main, T_p, "dim",
        S("A request is the address of the feed and nothing about you: no cookies, no page that "
          "you "
          "come from, no number that stands for you. The site sees your network address, as with "
          "every page. If it gives its answer a mark, the browser returns that for a week at most, "
          "so that the site can say that nothing is new. Clearing the history forgets it."));
    say(o->main, T_p, "dim",
        S("Nothing is asked while the browser is closed or the tabs are along the top, nor by "
          "itself while the computer saves power, is online through a phone or saves data. A site "
          "that "
          "does not answer is asked less and less often. The entries themselves, their pictures "
          "included, are fetched when you open them, and not before."));
    say(o->main, T_p, "dim",
        S("An entry that you have opened stays until you dismiss it. The others leave when they "
          "are not among the newest any more."));
}

/**
 * Build about:live, first doing what its address asks for.
 * @param q (const Query*)
 * @param act (bool) it is from a page of ours
 * @param o (Doc*)
 * @return (void)
 */
void page_live(const Query* q, bool act, Doc* o) {
    Said s    = {0};
    Str typed = query_get(q, "find"), url = query_get(q, "follow"), id = query_get(q, "id");
    LiveFolder* l = act && app.live && id.n ? live_by_id(atoi(id.p)) : NULL;
    Win* w        = ordinary(o->page);
    act           = act && app.live && app.prof.set.sidebar;
    if (act && typed.p)
        take_typed(w, typed, &s);
    else if (act && url.n)
        take_found(w, url, &s);
    else if (act && l)
        change(l, q, &s);
    o->more  = look;
    o->nmore = ARRAY_LEN(look);
    page_head(o, S("Live Folders"));
    say(o->main, T_h1, NULL, S("Live Folders"));
    say(o->main, T_p, "dim",
        S("A live folder in the sidebar fills itself with what is new on a site: the entries of "
          "its "
          "feed, or the issues and pull requests of a project on GitHub. They are tabs that load "
          "when you open them."));
    if (!app.live) {
        put_promise(o);
        return;
    }
    if (!app.prof.set.sidebar) {
        say(o->main, T_p, NULL, S("Your tabs are along the top, where there are no folders."));
        link_to(o->main, "btn", S("about:settings"), S("Open Settings"));
        return;
    }
    put_found(o);
    put_form(o, typed, &s);
    bool any = false;
    for (size_t i = app.live->v.n; i-- > 0;) {
        const Folder* f = live_place(app.live->v.p[i]->id, NULL);
        if (!f || space_shut(f->space))
            continue;
        if (!any)
            say(o->main, T_h2, NULL, S("Your live folders"));
        any = true;
        put_folder(o, app.live->v.p[i], f);
    }
    put_promise(o);
    buf_free(&s.good);
    app.live->told = o->page;
}
