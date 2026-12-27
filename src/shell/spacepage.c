#include "pages_priv.h"
#include "window_priv.h"
#include "os.h"
#include "vault.h"
#include <stdio.h>

#define ACCENT LD(0x0a6cff, 0x3b8bff)
#define EDGE(color) D(box_shadow, PX(0), PX(0), PX(0), PX(1), color)
#define RING(color) D(box_shadow, PX(0), PX(0), PX(0), PX(2), color)
#define NAME_MAX_ 160

static const CRule rules[] = {
    R(SEL(CLASS("space")), D(max_width, PX(560)), D(padding, PX(20), PX(24), PX(22))),
    R(SEL(CLASS("space"), DESC, TAG(form)), D(margin, PX(12), PX(0), PX(0))),
    R(SEL(CLASS("space"), DESC, TAG(h2)), D(margin, PX(18), PX(0), PX(8))),
    R(SEL(CLASS("r")), D(position, KW(absolute)), D(width, PX(1)), D(height, PX(1)),
      D(padding, PX(0)), D(margin, PX(0)), D(border, NUM(0)), D(opacity, NUM(0))),
    R(SEL(CLASS("picks")), D(display, KW(flex)), D(flex_wrap, KW(wrap)), D(gap, PX(6))),
    R(SEL(CLASS("pick")), D(position, KW(relative)), D(display, KW(block))),
    R(SEL(CLASS("face")), D(display, KW(flex)), D(align_items, KW(center)),
      D(justify_content, KW(center)), D(width, PX(36)), D(height, PX(36)), D(border_radius, PX(8)),
      D(font_size, PX(17)), EDGE(LD(0xdcdce1, 0x3f3f45))),
    R(SEL(CLASS("face"), IS_(hover)), D(background_color, LD(0xf4f4f6, 0x2a2a2e))),
    R(SEL(CLASS("face"), CLASS("e")), D(padding_top, PX(3))),
    R(SEL(CLASS("face"), CLASS("none")), D(font_size, PX(12)), D(color, GREY)),
    R(SEL(CLASS("face"), CLASS("wide")), D(width, KW(auto)), D(height, PX(30)),
      D(padding, PX(0), PX(12)), D(font_size, PX(13))),
    R(SEL(CLASS("r"), IS_(checked), ADJ, CLASS("face")), RING(ACCENT)),
    R(SEL(CLASS("spot")), D(display, KW(block)), D(width, PX(26)), D(height, PX(26)),
      D(margin, PX(3)), D(border_radius, PX(13)), D(font_size, PX(11)), D(line_height, PX(26)),
      D(text_align, KW(center)), D(color, GREY)),
    R(SEL(CLASS("spot"), CLASS("none")), EDGE(LD(0xc4c4cb, 0x55555c))),
    R(SEL(CLASS("r"), IS_(checked), ADJ, CLASS("spot")),
      D(outline, PX(2), KW(solid), LD(0x1d1d1f, 0xf1f1f3)), D(outline_offset, PX(2))),
    R(SEL(CLASS("r"), IS_(focus_visible), ADJ, ANY),
      D(outline, PX(3), KW(solid), RGBA(58, 139, 255, .55)), D(outline_offset, PX(2))),
    R(SEL(CLASS("emoji")), D(width, PX(116)), D(height, PX(36)), D(text_align, KW(center))),
    R(SEL(CLASS("way")), D(position, KW(relative)), D(display, KW(block)), D(margin_bottom, PX(8))),
    R(SEL(CLASS("card")), D(display, KW(block)), D(padding, PX(10), PX(14)),
      D(border_radius, PX(9)), EDGE(LD(0xdcdce1, 0x3f3f45))),
    R(SEL(CLASS("card"), IS_(hover)), D(background_color, LD(0xf7f7f9, 0x242427))),
    R(SEL(CLASS("r"), IS_(checked), ADJ, CLASS("card")), RING(ACCENT)),
    R(SEL(CLASS("card"), DESC, TAG(b)), D(display, KW(block)), D(font_weight, NUM(550)),
      D(overflow_wrap, KW(anywhere))),
    R(SEL(CLASS("fine")), D(font_size, PX(13)), D(color, GREY), D(margin, PX(4), PX(0), PX(0))),
    R(SEL(CLASS("space"), DESC, CLASS("buttons")), D(margin, PX(22), PX(0), PX(0))),
    R(SEL(CLASS("space"), DESC, TAG(button)), D(font, KW(inherit)), D(border, NUM(0)),
      D(font_weight, NUM(500)), D(height, PX(34)), D(padding, PX(0), PX(18))),
    R(SEL(TAG(button), IS_(focus_visible)), D(outline, PX(3), KW(solid), RGBA(58, 139, 255, .45)),
      D(outline_offset, PX(2))),
};

static const char* const emojis[] = {
    "\xF0\x9F\x9A\x80", "\xF0\x9F\x8C\x8D",         "\xF0\x9F\x8E\x93", "\xF0\x9F\x90\x99",
    "\xF0\x9F\x8D\x95", "\xE2\x9A\xBD\xEF\xB8\x8F", "\xF0\x9F\x94\xAC"};

static struct {
    bool on;
    int at;
    char *was, *name, icon[SPACE_ICON];
    int color, color2, jar;
    int lock;
} wish;

/**
 * Append a field of a form.
 * @param parent (Element*)
 * @param type (const char*)
 * @param name (const char*)
 * @param value (Str)
 * @return (Element*)
 */
static Element* field(Element* parent, const char* type, const char* name, Str value) {
    Element* e = add(parent, T_input, NULL);
    el_set(e, A_type, str_c(type));
    el_set(e, A_name, str_c(name));
    el_set(e, A_value, value);
    return e;
}

/**
 * Append one of several choices: a radio button that is not seen, and what stands for it.
 * @param parent (Element*)
 * @param cls (const char*) of the label
 * @param name (const char*) of the field
 * @param value (Str)
 * @param on (bool)
 * @param says (const char*) for assistive technology, or NULL when the label has words
 * @param face (const char*) class of what stands for it
 * @return (Element*) that
 */
static Element* way(Element* parent, const char* cls, const char* name, Str value, bool on,
                    const char* says, const char* face) {
    Element* l = add(parent, T_label, cls);
    Element* e = field(l, "radio", name, value);
    el_set(e, A_class, S("r"));
    if (says) {
        el_set(e, ATOM("aria-label"), tr_text(str_c(says)));
        el_set(l, A_title, tr_text(str_c(says)));
    }
    if (on)
        el_set(e, A_checked, S(""));
    return add(l, T_span, face);
}

/**
 * Append a heading and a group of choices under it.
 * @param form (Element*)
 * @param title (const char*)
 * @param cls (const char*) or NULL
 * @return (Element*)
 */
static Element* group(Element* form, const char* title, const char* cls) {
    say(form, T_h2, NULL, str_c(title));
    Element* g = add(form, T_div, cls);
    el_set(g, A_role, S("radiogroup"));
    el_set(g, ATOM("aria-label"), tr_text(str_c(title)));
    return g;
}

/**
 * Offer the icons.
 * @param form (Element*)
 * @param now (const char*) the icon it has
 * @return (void)
 */
static void ask_icon(Element* form, const char* now) {
    Element* g = group(form, "Icon", "picks");
    text(way(g, "pick", "icon", S(""), !*now, "No icon", "face none"), S("None"));
    bool found = !*now;
    for (int i = 0; i < SPACE_DRAWN; i++) {
        const char* name = look_name(i);
        found |= !strcmp(now, name);
        glyph(way(g, "pick", "icon", str_c(name), !strcmp(now, name), name + 1, "face"),
              look_drawn(name), 18);
    }
    for (size_t i = 0; i < ARRAY_LEN(emojis); i++) {
        found |= !strcmp(now, emojis[i]);
        text(way(g, "pick", "icon", str_c(emojis[i]), !strcmp(now, emojis[i]), emojis[i], "face e"),
             str_c(emojis[i]));
    }
    Element* e = field(g, "text", "emoji", found ? S("") : str_c(now));
    el_set(e, A_class, S("emoji"));
    el_set(e, A_placeholder, tr_text(S("Any emoji")));
    el_set(e, ATOM("aria-label"), tr_text(S("Any emoji")));
    el_set(e, A_autocomplete, S("off"));
}

/**
 * Offer the colors for the top or the bottom of the window.
 * @param o (Doc*)
 * @param form (Element*)
 * @param title (const char*)
 * @param name (const char*)
 * @param now (int)
 * @return (void)
 */
static void ask_color(Doc* o, Element* form, const char* title, const char* name, int now) {
    static const char* const names[SPACE_COLORS] = {"None", "Blue",   "Green", "Orange",
                                                    "Pink", "Purple", "Teal",  "Red"};
    Element* g                                   = group(form, title, "picks");
    for (int i = 0; i < SPACE_COLORS; i++) {
        char v[8];
        snprintf(v, sizeof v, "%d", i);
        Element* e = way(g, "pick", name, str_c(v), i == now, names[i], i ? "spot" : "spot none");
        Color c    = space_color(i);
        if (i && page_style(o->page))
            style_inline_table(
                page_style(o->page), e,
                (const CDecl[]){D(background_color, RGBA(c.r * 255, c.g * 255, c.b * 255, 1)),
                                {0}});
    }
}

/**
 * Ask whose sign-ins the space has.
 * @param form (Element*)
 * @param at (int) the space, or -1 for a new one
 * @param now (int) the present answer
 * @return (void)
 */
static void ask_jar(Element* form, int at, int now) {
    Element* g = group(form, "Who is signed in here?", NULL);
    for (int i = 0; i < space_count(); i++) {
        int jar    = space_jar(i);
        bool first = true;
        for (int k = 0; k < i; k++)
            first &= space_jar(k) != jar;
        Buf names = {0};
        jar_names(jar, at, &names);
        if (!app.prof.set.spaces.n) {
            names.n = 0;
            buf_puts(&names, tr_text(S("the tabs you have now")));
        }
        if (first && names.n) {
            char v[16];
            snprintf(v, sizeof v, "%d", jar);
            Element* c = way(g, "way", "jar", str_c(v), jar == now, NULL, "card");
            Element* b = say(c, T_b, NULL, S("The same as in "));
            text(b, buf_str(&names));
            say(c, T_span, "sub",
                S("You are signed in to the same sites, as the same person. Signing out in one "
                  "signs you out in the other."));
        }
        buf_free(&names);
    }
    bool alone = at >= 0 && space_jar(at) == now;
    for (int i = 0; alone && i < space_count(); i++)
        alone = i == at || space_jar(i) != now;
    char v[16];
    snprintf(v, sizeof v, "%d", alone ? now : JAR_NEW);
    Element* c = way(g, "way", "jar", str_c(v), alone || now == JAR_NEW, NULL, "card");
    say(c, T_b, NULL, S("Sign-ins of its own"));
    say(c, T_span, "sub",
        alone
            ? S("Cookies, storage and cached files of sites are kept apart from the other spaces.")
            : S("It starts signed out everywhere. Cookies, storage and cached files of sites are "
                "kept apart, so you can be two people on one site."));
    if (at >= 0)
        say(form, T_p, "fine",
            S("With another answer the open pages of this space load again. You are asked first."));
    else
        say(form, T_p, "fine", S("The menu of the space can change all of this later."));
}

/**
 * Ask whether the space is to be locked, and say what that does and what it does not.
 * @param form (Element*)
 * @param now (int) minutes, 0 for no lock
 * @return (void)
 */
static void ask_lock(Element* form, int now) {
    static const struct {
        int minutes;
        const char* says;
    } waits[] = {{0, "No"}, {1, "1 minute"}, {5, "5 minutes"}, {15, "15 minutes"}, {60, "1 hour"}};

    if (!secret_proves() && !now) {
        say(form, T_p, "fine",
            S("A space cannot be locked on this system: it has no way for programs to ask who is "
              "there."));
        return;
    }
    Element* g = group(form, "Lock when it is not used for", "picks");
    bool found = false;
    for (size_t i = 0; i <= ARRAY_LEN(waits); i++) {
        int m = i < ARRAY_LEN(waits) ? waits[i].minutes : now;
        if (i == ARRAY_LEN(waits) && found)
            break;
        found |= m == now;
        char v[8], s[64];
        snprintf(v, sizeof v, "%d", m);
        snprintf(s, sizeof s, trn((u64)m, "%d minute", "%d minutes"), m);
        text(way(g, "pick", "lock", str_c(v), m == now, NULL, "face wide"),
             str_c(i < ARRAY_LEN(waits) ? waits[i].says : s));
    }
    Buf how = {0};
    buf_printf(
        &how,
        tr("A locked space shows its tabs only after %s. It also locks when the computer sleeps "
           "or its screen is locked, and when the browser starts. Pages you open here are not "
           "added to the history."),
        *os_brand.owner ? tr(os_brand.owner) : tr("a question"));
    say(form, T_p, "fine", buf_str(&how));
    buf_free(&how);
    say(form, T_p, "fine",
        S("If the space has sign-ins of its own, its cookies and site data are encrypted on the "
          "disk "
          "while it is locked, and its pages load again when you unlock it. If it shares them with "
          "a space without a lock they are only hidden. Downloads, bookmarks, favorites and "
          "history from before stay visible."));
}

/**
 * Take a number from a query.
 * @param q (const Query*)
 * @param k (const char*)
 * @param other (int) when there is none
 * @return (int)
 */
static int number(const Query* q, const char* k, int other) {
    Str v = query_get(q, k);
    return v.n ? atoi(v.p) : other;
}

/**
 * Note what the form says.
 * @param q (const Query*)
 * @return (void)
 */
static void take(const Query* q) {
    free(wish.was);
    free(wish.name);
    wish.at     = number(q, "at", -1);
    wish.was    = str_dupz(query_get(q, "was"));
    wish.name   = str_dupz(str_cut(str_trim(query_get(q, "name")), NAME_MAX_));
    wish.color  = CLAMP(number(q, "color", 0), 0, SPACE_COLORS - 1);
    wish.jar    = MAX(number(q, "jar", 0), JAR_NEW);
    wish.color2 = CLAMP(number(q, "blend", 0), 0, SPACE_COLORS - 1);
    wish.lock   = CLAMP(number(q, "lock", -1), -1, LOCK_MAX);
    char emoji[SPACE_ICON];
    look_clean(query_get(q, "emoji"), emoji);
    look_clean(query_get(q, "icon"), wish.icon);
    if (*emoji && !(query_get(q, "icon").p && !strcmp(emoji, space_icon(wish.at))))
        memcpy(wish.icon, emoji, sizeof emoji);
    wish.on = true;
    plat_wake();
}

/**
 * Build the page with the form, or take what it says.
 * @param q (const Query*) at: the space to change
 * @param act (bool) the form was sent
 * @param o (Doc*)
 * @return (void)
 */
void page_space(const Query* q, bool act, Doc* o) {
    int at = number(q, "at", -1), n = (int)app.prof.set.spaces.n;
    if (app.prof.incognito) {
        pages_message(o->page, o->d, S("Not in a private window"),
                      S("Private windows have no spaces."));
        return;
    }
    if (act) {
        take(q);
        pages_message(o->page, o->d, at < 0 ? S("Making the space") : S("Changing the space"),
                      S(""));
        return;
    }
    if (space_shut(at)) {
        pages_message(o->page, o->d, S("This space is locked"), S("Unlock it to change it."));
        return;
    }
    bool old   = at >= 0 && at < n;
    Space* s   = old ? &app.prof.set.spaces.p[at] : NULL;
    o->more    = rules;
    o->nmore   = ARRAY_LEN(rules);
    Element* m = page_head(o, old ? S("Edit Space") : S("New Space"));
    el_set(m, A_class, S("space"));
    say(m, T_h1, NULL, old ? S("Edit Space") : S("New Space"));
    Element* form = add(m, T_form, NULL);
    el_set(form, A_action, S("about:space"));
    act_form(form);
    if (old) {
        char v[8];
        snprintf(v, sizeof v, "%d", at);
        field(form, "hidden", "at", str_c(v));
        field(form, "hidden", "was", str_c(s->name));
    }
    char hint[64];
    snprintf(hint, sizeof hint, tr("Space %d"), space_count() + 1);
    Element* name = field(form, "text", "name", old ? str_c(s->name) : S(""));
    el_set(name, A_placeholder, old ? tr_text(S("Name")) : str_c(hint));
    el_set(name, ATOM("aria-label"), tr_text(S("Name")));
    el_set(name, A_maxlength, S("40"));
    el_set(name, A_autocomplete, S("off"));
    el_set(name, A_autofocus, S(""));
    ask_jar(form, old ? at : -1, old ? s->jar : space_jar(app_front() ? app_front()->space : 0));
    ask_icon(form, old ? s->icon : "");
    ask_color(o, form, "Color", "color", old ? s->color : space_count() % SPACE_COLORS);
    ask_color(o, form, "Blending into", "blend", old ? s->color2 : 0);
    ask_lock(form, old ? s->lock : 0);
    Element* go =
        say(add(form, T_div, "buttons"), T_button, "btn", old ? S("Save") : S("Create Space"));
    el_set(go, A_type, S("submit"));
}

/**
 * Close the tab or preview that a page is in, after the form was sent.
 * @return (Win*) its window, or the one in front
 */
static Win* close_form(void) {
    for (size_t i = 0; i < app.wins.n; i++) {
        Win* w = app.wins.p[i];
        if (w->peek && str_starts(tab_url(w->peek), S("about:space"))) {
            peek_close(w);
            return w;
        }
        for (size_t k = 0; k < w->tabs.n; k++)
            if (str_starts(tab_url(w->tabs.p[k]), S("about:space?t="))) {
                if (w->tabs.n > 1)
                    win_close_tab(w, (int)k);
                else
                    win_navigate(w, S("about:newtab"));
                return w;
            }
    }
    return app_front();
}

/**
 * Make the space that was asked for and show it.
 * @param w (Win*)
 * @return (void)
 */
static void make_space(Win* w) {
    int n = space_count();
    if (n >= SPACE_MAX) {
        win_toast(w, "There is room for nine spaces", 0);
        return;
    }
    if (!app.prof.set.spaces.n)
        vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Home"))});
    char plain[64];
    snprintf(plain, sizeof plain, tr("Space %d"), n + 1);
    Space s = {.name   = str_dupz(*wish.name ? str_c(wish.name) : str_c(plain)),
               .color  = (u8)wish.color,
               .color2 = (u8)wish.color2,
               .jar    = wish.jar,
               .lock   = (u16)MAX(wish.lock, 0),
               .open   = true,
               .used   = wall_ms()};
    if (wish.jar == JAR_NEW || !jar_used(wish.jar))
        s.jar = jar_new();
    memcpy(s.icon, wish.icon, sizeof s.icon);
    vec_push(&app.prof.set.spaces, s);
    spaces_changed();
    space_select(w, n);
}

/**
 * Do what the page was told; while a page is on the stack it has to wait.
 * @return (void)
 */
void spaces_pump(void) {
    if (!wish.on || app.prof.incognito)
        return;
    wish.on = false;
    Win* w  = close_form();
    if (!w)
        return;
    if (wish.at < 0) {
        make_space(w);
        return;
    }
    Space* s = wish.at < (int)app.prof.set.spaces.n ? &app.prof.set.spaces.p[wish.at] : NULL;
    if (!s || strcmp(s->name, wish.was) || space_shut(wish.at)) {
        win_toast(w, "The spaces have changed since: nothing was saved", 0);
        return;
    }
    if (wish.lock >= 0 && wish.lock != s->lock)
        locks_set(w, wish.at, wish.lock);
    if (*wish.name)
        set_z(&s->name, str_c(wish.name));
    s->color  = (u8)wish.color;
    s->color2 = (u8)wish.color2;
    memcpy(s->icon, wish.icon, sizeof s->icon);
    spaces_changed();
    if (wish.jar != s->jar && (wish.jar == JAR_NEW || jar_used(wish.jar)))
        space_choose_jar(w, wish.at, wish.jar);
}

/**
 * Show the form in a preview over the page.
 * @param w (Win*)
 * @param i (int) the space to change, or -1 for a new one
 * @return (void)
 */
static void show_form(Win* w, int i) {
    char url[32] = "about:space";
    if (i >= 0)
        snprintf(url, sizeof url, "about:space?at=%d", i);
    Tab* t = tab_make(w, str_c(url), i < 0 ? S("New Space") : S("Edit Space"));
    tab_follow(t, win_base(w));
    peek_show(w, t);
}

/**
 * Ask what a new space is to be like, and whose sign-ins it has.
 * @param w (Win*)
 * @return (void)
 */
void space_new(Win* w) {
    if (space_count() >= SPACE_MAX)
        win_toast(w, "There is room for nine spaces", 0);
    else
        show_form(w, -1);
}

enum { M_EDIT = 1, M_FOLDER, M_CLEAR, M_REMOVE, M_OWN, M_LOCK, M_SHUT, M_JAR = 100 };

/**
 * Append the item of a set of sign-ins that other spaces have to a menu, once for each.
 * @param i (int) the space whose menu it is
 * @param it (MenuItem*) gets at most SPACE_MAX - 1
 * @param names (Buf*) SPACE_MAX of them, to be freed after the menu
 * @return (int) how many
 */
static int jar_items(int i, MenuItem* it, Buf* names) {
    int n = 0;
    for (int k = 0; k < space_count(); k++) {
        int jar    = space_jar(k);
        bool first = k != i;
        for (int j = 0; j < k; j++)
            first &= j == i || space_jar(j) != jar;
        if (!first)
            continue;
        buf_puts(&names[n], tr_text(S("Same Sign-ins as ")));
        jar_names(jar, i, &names[n]);
        buf_putc(&names[n], 0);
        it[n] = (MenuItem){names[n].p, M_JAR + k, false, jar == space_jar(i)};
        n++;
    }
    return n;
}

/**
 * Shut a space at once, giving it a lock if it has none.
 * @param w (Win*)
 * @param i (int)
 * @return (void)
 */
static void lock_now(Win* w, int i) {
    if (!app.prof.set.spaces.p[i].lock)
        locks_set(w, i, LOCK_USUAL);
    locks_shut(i);
}

/**
 * Open the menu of a space.
 * @param w (Win*)
 * @param i (int)
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
void space_menu(Win* w, int i, f32 x, f32 y) {
    if (i < 0 || i >= (int)app.prof.set.spaces.n)
        return;
    if (space_shut(i)) {
        MenuItem only[] = {{"Unlock\xE2\x80\xA6", M_SHUT, false, false}};
        if (plat_menu(w, x, y, only, 1) == M_SHUT)
            locks_ask(i);
        return;
    }
    MenuItem it[SPACE_MAX + 14];
    int lock             = app.prof.set.spaces.p[i].lock;
    Buf names[SPACE_MAX] = {0};
    int n                = 0;
    it[n++]              = (MenuItem){"Edit Space\xE2\x80\xA6", M_EDIT, false, false};
    it[n++]              = (MenuItem){"New Folder", M_FOLDER, !app.prof.set.sidebar, false};
    it[n++]              = (MenuItem){0};
    int own              = n++;
    int same             = jar_items(i, &it[n], names);
    bool alone           = true;
    for (int k = 0; k < same; k++)
        alone &= !it[n + k].checked;
    it[own] = (MenuItem){"Sign-ins of Its Own", M_OWN, false, alone};
    n += same;
    it[n++] = (MenuItem){0};
    it[n++] = (MenuItem){"Lock When Not Used", M_LOCK, false, lock > 0};
    it[n++] = (MenuItem){"Lock Now", M_SHUT, false, false};
    it[n++] = (MenuItem){0};
    it[n++] = (MenuItem){"Clear Sign-ins and Site Data\xE2\x80\xA6", M_CLEAR, false, false};
    it[n++] = (MenuItem){"Remove Space, Keep Its Tabs", M_REMOVE, space_count() < 2, false};
    int r   = plat_menu(w, x, y, it, n);
    for (int k = 0; k < SPACE_MAX; k++)
        buf_free(&names[k]);
    if (r == M_EDIT)
        show_form(w, i);
    else if (r == M_FOLDER) {
        space_select(w, i);
        folder_new(w, NULL);
    } else if (r == M_OWN && !alone)
        space_choose_jar(w, i, JAR_NEW);
    else if (r == M_LOCK)
        locks_set(w, i, lock ? 0 : LOCK_USUAL);
    else if (r == M_SHUT)
        lock_now(w, i);
    else if (r == M_CLEAR)
        space_clear(w, i);
    else if (r == M_REMOVE)
        space_drop(w, i);
    else if (r >= M_JAR)
        space_choose_jar(w, i, space_jar(r - M_JAR));
}
