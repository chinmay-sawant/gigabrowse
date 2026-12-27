#include "import.h"
#include "release.h"
#include "os.h"
#include "pages_priv.h"
#include "shelf.h"
#include "window_priv.h"
#include <stdio.h>

#define STEPS 5
#define ACCENT LD(0x0a6cff, 0x3b8bff)
#define RING(color) D(box_shadow, PX(0), PX(0), PX(0), PX(2), color)
#define EDGE(color) D(box_shadow, PX(0), PX(0), PX(0), PX(1), color)

static const CRule rules[] = {
    R(SEL(CLASS("welcome")), D(display, KW(flex)), D(flex_direction, KW(column)),
      D(max_width, PX(608)), D(padding, FN(max, PX(28), COMMA, DIM(7, vh)), PX(24), PX(0))),
    R(SEL(CLASS("come")), D(animation_name, IDENT("come")), D(animation_duration, DIM(240, ms)),
      D(animation_timing_function, KW(ease_out))),
    M(CM_REDUCED_MOTION, SEL(CLASS("come")), D(animation_name, KW(none))),
    R(SEL(CLASS("mark")), D(display, KW(block)), D(width, PX(56)), D(height, PX(56)),
      D(margin, PX(0), PX(0), PX(14), PX(-4))),
    R(SEL(CLASS("lead")), D(color, GREY), D(margin_bottom, PX(22))),
    R(SEL(CLASS("body")), D(min_height, PX(268))),
    R(SEL(CLASS("cards")), D(display, KW(flex)), D(gap, PX(20))),
    R(SEL(CLASS("card")), D(flex, NUM(1)), D(min_width, PX(0)), D(text_align, KW(center)),
      D(border_radius, PX(12)), D(font_size, PX(13)), D(outline, KW(none))),
    R(SEL(CLASS("pic")), D(display, KW(flex)), D(height, PX(100)), D(margin_bottom, PX(8)),
      D(border_radius, PX(10)), D(overflow, KW(hidden)), EDGE(LD(0xdcdce1, 0x3f3f45))),
    R(SEL(CLASS("card"), IS_(hover), DESC, CLASS("pic")), EDGE(LD(0xb4b4bc, 0x67676f))),
    R(SEL(CLASS("card"), CLASS("on"), DESC, CLASS("pic")), RING(ACCENT)),
    R(SEL(CLASS("card"), IS_(focus_visible), DESC, CLASS("pic")),
      D(outline, PX(3), KW(solid), RGBA(58, 139, 255, .45)), D(outline_offset, PX(3))),
    R(SEL(CLASS("half")), D(display, KW(flex)), D(flex, NUM(1)), D(min_width, PX(0))),
    R(SEL(CLASS("rail")), D(display, KW(flex)), D(flex_direction, KW(column)), D(gap, PX(6)),
      D(flex, KW(none)), D(width, PX(52)), D(padding, PX(14), PX(8), PX(8)),
      D(background_color, LD(0xe6e7ea, 0x303136))),
    R(SEL(CLASS("sheet")), D(flex, NUM(1)), D(min_width, PX(0)), D(padding, PX(18), PX(16)),
      D(background_color, LD(0xffffff, 0x1c1c1e))),
    R(SEL(CLASS("bar")), D(height, PX(7)), D(border_radius, PX(3.5)), D(margin_bottom, PX(8)),
      D(background_color, LD(0xe3e3e8, 0x38383d))),
    R(SEL(CLASS("sheet"), DESC, CLASS("bar"), IS_(first_child)), D(width, PCT(52)),
      D(height, PX(11)), D(border_radius, PX(5)), D(margin_bottom, PX(13)),
      D(background_color, LD(0xc9c9d0, 0x55555c))),
    R(SEL(CLASS("sheet"), DESC, CLASS("bar"), IS_(last_child)), D(width, PCT(68))),
    R(SEL(CLASS("rail"), DESC, CLASS("bar")), D(height, PX(10)), D(margin, PX(0)),
      D(background_color, LD(0xd3d4d9, 0x424349))),
    R(SEL(CLASS("rail"), DESC, CLASS("bar"), CLASS("lit")),
      D(background_color, LD(0xffffff, 0x6a6b72))),
    R(SEL(CLASS("half"), DESC, CLASS("rail")), D(width, PX(34)), D(padding, PX(18), PX(6), PX(8))),
    R(SEL(CLASS("half"), DESC, CLASS("sheet")), D(padding, PX(18), PX(10))),
    R(SEL(CLASS("tops")), D(flex_direction, KW(column))),
    R(SEL(CLASS("tops"), DESC, CLASS("rail")), D(flex_direction, KW(row)), D(width, KW(auto)),
      D(padding, PX(8), PX(10))),
    R(SEL(CLASS("tops"), DESC, CLASS("rail"), DESC, CLASS("bar")), D(width, PX(44))),
    R(SEL(CLASS("lite"), DESC, CLASS("rail")), D(background_color, RGB(0xe6e7ea))),
    R(SEL(CLASS("lite"), DESC, CLASS("sheet")), D(background_color, RGB(0xffffff))),
    R(SEL(CLASS("lite"), DESC, CLASS("bar")), DI(background_color, RGB(0xd7d8dd))),
    R(SEL(CLASS("dusk"), DESC, CLASS("rail")), D(background_color, RGB(0x303136))),
    R(SEL(CLASS("dusk"), DESC, CLASS("sheet")), D(background_color, RGB(0x1c1c1e))),
    R(SEL(CLASS("dusk"), DESC, CLASS("bar")), DI(background_color, RGB(0x47484e))),
    R(SEL(CLASS("welcome"), DESC, CLASS("second")), D(margin_top, PX(18))),
    R(SEL(CLASS("label")), D(display, KW(inline_flex)), D(align_items, KW(center)), D(gap, PX(5))),
    R(SEL(CLASS("on"), DESC, CLASS("label")), D(font_weight, NUM(600))),
    R(SEL(CLASS("label"), DESC, CLASS("glyph")), D(color, ACCENT), D(stroke_width, NUM(2))),
    R(SEL(CLASS("welcome"), DESC, TAG(h2)), D(margin, PX(0), PX(0), PX(8))),
    R(SEL(CLASS("options")), D(display, KW(grid)), D(gap, PX(8)), D(margin_bottom, PX(26)),
      D(grid_template_columns, FN(repeat, NUM(3), COMMA, FN(minmax, PX(0), COMMA, FR(1))))),
    R(SEL(CLASS("cards"), ADJ, TAG(h2)), D(margin_top, PX(22))),
    R(SEL(CLASS("option")), D(display, KW(flex)), D(align_items, KW(center)),
      D(justify_content, KW(center)), D(gap, PX(6)), D(height, PX(36)), D(border_radius, PX(8)),
      D(font_size, PX(13)), EDGE(LD(0xdcdce1, 0x3f3f45))),
    R(SEL(CLASS("option"), IS_(hover)), D(background_color, LD(0xf7f7f9, 0x242427))),
    R(SEL(CLASS("option"), IS_(active)), D(background_color, LD(0xeeeef1, 0x2d2d31))),
    R(SEL(CLASS("option"), CLASS("on")), RING(ACCENT)),
    R(SEL(CLASS("sets")), D(margin_bottom, PX(14)),
      D(grid_template_columns, FN(repeat, NUM(2), COMMA, FN(minmax, PX(0), COMMA, FR(1))))),
    R(SEL(CLASS("fine")), D(font_size, PX(13)), D(color, GREY), D(margin, PX(-14), PX(0), PX(0))),
    R(SEL(CLASS("key")), D(display, KW(flex)), D(align_items, KW(center)), D(gap, PX(18)),
      D(height, PX(40)), D(border_bottom, HAIR)),
    R(SEL(CLASS("caps")), D(display, KW(flex)), D(gap, PX(4)), D(width, PX(86))),
    R(SEL(TAG(kbd)), D(min_width, PX(26)), D(height, PX(26)), D(line_height, PX(26)),
      D(text_align, KW(center)), D(font, PX(13), KW(system_ui), COMMA, KW(sans_serif)),
      D(line_height, PX(26)), D(border_radius, PX(6)), D(background_color, LD(0xf0f0f3, 0x323237)),
      D(box_shadow, PX(0), PX(1), PX(0), LD(0xd2d2d8, 0x111113))),
    R(SEL(CLASS("foot")), D(display, KW(flex)), D(align_items, KW(center)),
      D(justify_content, KW(space_between)), D(height, PX(64)), D(margin, PX(10), PX(-4), PX(0)),
      D(padding, PX(0), PX(4)), D(position, KW(sticky)), D(bottom, PX(0)),
      D(background_color, LD(0xffffff, 0x1c1c1e))),
    R(SEL(CLASS("skip")), D(color, GREY)),
    R(SEL(CLASS("skip"), DESC, TAG(a)), D(padding, PX(5), PX(10)), D(margin_left, PX(-10)),
      D(border_radius, PX(7))),
    R(SEL(CLASS("skip"), DESC, TAG(a), IS_(hover)), D(background_color, LD(0xf4f4f6, 0x27272a)),
      D(color, LD(0x1d1d1f, 0xf1f1f3))),
    R(SEL(CLASS("next"), DESC, CLASS("btn"), IS_(focus_visible), OR, CLASS("option"),
          IS_(focus_visible)),
      D(outline, PX(3), KW(solid), RGBA(58, 139, 255, .4)), D(outline_offset, PX(2))),
    R(SEL(CLASS("key"), DESC, CLASS("btn")), D(margin_left, KW(auto)), D(padding, PX(2), PX(12)),
      D(font_size, PX(13))),
    R(SEL(CLASS("option"), OR, CLASS("btn")), D(transition_duration, DIM(110, ms))),
};

static const CKeyframe come[] = {
    {0, (const CDecl[]){D(opacity, NUM(0)), D(translate, PX(0), PX(8)), {0}}},
    {1, (const CDecl[]){D(opacity, NUM(1)), D(translate, KW(none)), {0}}}};

/**
 * Append a link that chooses an answer and stays on this step.
 * @param parent (Element*)
 * @param cls (const char*)
 * @param step (int)
 * @param key (const char*) of the setting
 * @param v (int)
 * @param on (bool) it is the present answer
 * @return (Element*)
 */
static Element* answer(Element* parent, const char* cls, int step, const char* key, int v,
                       bool on) {
    char value[16], keep[16], full[24];
    snprintf(value, sizeof value, "%d", v);
    snprintf(keep, sizeof keep, "step=%d", step);
    snprintf(full, sizeof full, "%s%s", cls, on ? " on" : "");
    Element* a = act_link(parent, full, "welcome", key, str_c(value), str_c(keep));
    el_set(a, A_role, S("radio"));
    el_set(a, ATOM("aria-checked"), on ? S("true") : S("false"));
    return a;
}

/**
 * Append the words of an answer, with a check mark when it is chosen.
 * @param a (Element*)
 * @param s (const char*)
 * @param on (bool)
 * @return (void)
 */
static void label(Element* a, const char* s, bool on) {
    Element* l = add(a, T_span, "label");
    if (on)
        glyph(l, IC_CHECK, 13);
    text(l, str_c(s));
}

/**
 * Append a number of bars to a part of a picture.
 * @param parent (Element*)
 * @param n (int)
 * @param lit (int) the one that stands for the active tab, or -1
 * @return (void)
 */
static void bars(Element* parent, int n, int lit) {
    for (int i = 0; i < n; i++)
        add(parent, T_div, i == lit ? "bar lit" : "bar");
}

/**
 * Append a picture of a window: tabs and a page.
 * @param parent (Element*)
 * @param cls (const char*) classes that arrange and color it
 * @param rail (bool) with the tabs
 * @return (void)
 */
static void picture(Element* parent, const char* cls, bool rail) {
    Element* pic = add(parent, T_div, cls);
    if (rail)
        bars(add(pic, T_div, "rail"), 4, 1);
    bars(add(pic, T_div, "sheet"), str_ends(str_c(cls), S("tops")) ? 3 : 5, -1);
}

/**
 * Append the three ways to look: as the system, light, or dark.
 * @param p (Profile*)
 * @param m (Element*)
 * @return (void)
 */
static void ask_theme(Profile* p, Element* m) {
    static const char* const names[] = {"Match System", "Light", "Dark"};
    Element* cards                   = add(m, T_div, "cards");
    for (int i = 0; i < 3; i++) {
        bool on    = p->set.theme == i;
        Element* a = answer(cards, "card", 1, "theme", i, on);
        if (i)
            picture(a, i == THEME_LIGHT ? "pic lite" : "pic dusk", true);
        else {
            Element* pic = add(a, T_div, "pic");
            picture(pic, "half lite", true);
            picture(pic, "half dusk", false);
        }
        label(a, names[i], on);
    }
}

/**
 * Step 1: how the window looks, and where its tabs are; there is no choice of that under fingers.
 * @param p (Profile*)
 * @param m (Element*)
 * @return (void)
 */
static void ask_look(Profile* p, Element* m) {
    ask_theme(p, m);
    if (app.touch)
        return;
    bool side = p->set.sidebar;
    say(m, T_h2, NULL, S("Tabs"));
    Element* cards = add(m, T_div, "cards");
    Element* a     = answer(cards, "card", 1, "side", 1, side);
    picture(a, "pic", true);
    label(a, "In a Sidebar", side);
    a = answer(cards, "card", 1, "side", 0, !side);
    picture(a, "pic tops", true);
    label(a, "Along the Top", !side);
}

/**
 * Step 2: the browsers on this computer, to bring bookmarks and tabs along from.
 * @param p (Profile*) unused
 * @param m (Element*)
 * @return (void)
 */
static void ask_import(Profile* p, Element* m) {
    UNUSED(p);
    for (int i = 0; import_source(i); i++) {
        if (!import_installed(i))
            continue;
        char n[12];
        Buf name    = {0};
        Element* r  = add(m, T_div, "set");
        Element* to = say(r, T_span, "what", str_c(import_source(i)));
        say(to, T_span, "sub", import_has_spaces(i) ? S("Spaces and pinned tabs") : S("Bookmarks"));
        snprintf(n, sizeof n, "%d", i);
        Element* a = act_link(r, "btn alt", "import", "from", str_c(n), S("welcome=1"));
        text(a, S("Import"));
        buf_printf(&name, tr("Import from %s"), import_source(i));
        el_set(a, ATOM("aria-label"), buf_str(&name));
        buf_free(&name);
    }
    Element* r = add(m, T_div, "set");
    say(say(r, T_span, "what", S("History, sign-ins or a file")), T_span, "sub",
        S("From any browser, now or later"));
    link_to(r, "btn alt", S("about:import"), S("Choose"));
}

/**
 * Step 3: the search engine, whether ads and trackers are blocked, and lists of dangerous sites.
 * @param p (Profile*)
 * @param m (Element*)
 * @return (void)
 */
static void ask_web(Profile* p, Element* m) {
    say(m, T_h2, NULL, S("Search with"));
    Element* row = add(m, T_div, "options");
    for (int i = 0; i < nsearch_engines; i++)
        label(answer(row, "option", 3, "search", i, p->set.engine == i), search_engines[i].name,
              p->set.engine == i);
    say(m, T_h2, NULL, S("Ads and trackers"));
    row = add(m, T_div, "options");
    label(answer(row, "option", 3, "block", 1, p->set.block), "Block", p->set.block);
    label(answer(row, "option", 3, "block", 0, !p->set.block), "Allow", !p->set.block);
    if (p->set.block) {
        say(m, T_h2, NULL, S("Lists for blocking"));
        row = add(m, T_div, "options");
        label(answer(row, "option", 3, "listson", 1, p->set.lists_fresh), "Fetch and Update",
              p->set.lists_fresh);
        label(answer(row, "option", 3, "listsoff", 1, !p->set.lists_fresh),
              "Don\xE2\x80\x99t Fetch", !p->set.lists_fresh);
        say(m, T_p, "fine",
            S("A short list is built in. EasyList and uBlock\xE2\x80\x99s block far more. They "
              "come from easylist.to and ublockorigin.github.io every few days."));
    }
    say(m, T_h2, p->set.block ? "second" : NULL, S("Lists of phishing and malware sites"));
    row = add(m, T_div, "options");
    label(answer(row, "option", 3, "dangerlists", 1, p->set.danger_fresh), "Fetch Daily",
          p->set.danger_fresh);
    label(answer(row, "option", 3, "dangerlists", 0, !p->set.danger_fresh),
          "Don\xE2\x80\x99t Fetch", !p->set.danger_fresh);
    say(m, T_p, "fine",
        S("With them the browser can warn you. Addresses are checked on this computer and told to "
          "nobody; whoever serves the lists sees your IP address, as with any download."));
}

/**
 * Tell whether there is something to ask about the application itself: not so in a copy that can
 * neither be the default browser nor look for updates.
 * @return (bool)
 */
static bool app_asks(void) { return release_is_default() >= 0 || update_possible(); }

/**
 * Step 4: links of other applications, and updates. Nothing is chosen beforehand but "no".
 * @param p (Profile*)
 * @param m (Element*)
 * @return (void)
 */
static void ask_app(Profile* p, Element* m) {
    bool is = release_is_default() == 1, daily = p->set.updates == UPDATES_DAILY;
    say(m, T_h2, NULL, S("Links from other applications"));
    Element* row = add(m, T_div, "options");
    if (!is)
        label(answer(row, "option", 4, "default", 0, true), "Leave Them", true);
    label(answer(row, "option", 4, "default", 1, is), is ? "Open Here" : "Open Here\u2026", is);
    char fine[320];
    snprintf(fine, sizeof fine,
             is ? tr(APP_NAME " is the default browser.")
                : tr("%s asks you to confirm it. This is in the settings, too, and " APP_NAME
                     " does not ask again."),
             os_brand.hint);
    say(m, T_p, "fine", str_c(fine));
    if (!update_possible())
        return;
    say(m, T_h2, "second", S("Look for updates"));
    row = add(m, T_div, "options");
    label(answer(row, "option", 4, "updates", UPDATES_DAILY, daily), "Once a Day", daily);
    label(answer(row, "option", 4, "updates", UPDATES_BY_HAND, !daily), "Only When Asked", !daily);
    say(m, T_p, "fine", S("The question to the server says nothing about you or this computer."));
}

static int tried;

/**
 * Step 5: the set of shortcuts, with buttons that do what the first ones do.
 * @param p (Profile*)
 * @param m (Element*)
 * @return (void)
 */
static void show_keys(Profile* p, Element* m) {
    const struct {
        int cmd;
        const char* does;
        bool here;
    } keys[] = {{CMD_BAR, "Go to a tab or a page you know, or run a command", true},
                {p->set.sidebar ? CMD_SIDEBAR : CMD_REOPEN,
                 p->set.sidebar ? "Hide or show the sidebar" : "Bring back the last closed tab",
                 p->set.sidebar},
                {CMD_NEW_TAB, "Search, enter an address, or go to an open tab", false},
                {CMD_LOCATION, "Edit the address of this page", false},
                {CMD_PIN, "Pin a tab, or unpin it", false},
                {CMD_SPLIT, "Up to four pages in one view", false}};

    Element* row = add(m, T_div, "options sets");
    for (int i = 0; i < KEYS__N; i++)
        label(answer(row, "option", STEPS, "keys", i, p->set.keys == i),
              i == KEYS_SIDEBAR ? "Sidebar Keys" : "Standard", p->set.keys == i);
    for (size_t i = 0; i < ARRAY_LEN(keys); i++) {
        Element *r = add(m, T_div, "key"), *caps = add(r, T_span, "caps");
        const char *s = command_keys(keys[i].cmd), *end = s + strlen(s);
        while (s < end) {
            const char* from = s;
            utf8_next(&s, end);
            say(caps, T_kbd, NULL, str_n(from, (size_t)(s - from)));
        }
        say(r, T_span, NULL, str_c(keys[i].does));
        if (!keys[i].here)
            continue;
        char n[12];
        snprintf(n, sizeof n, "%d", keys[i].cmd);
        Element* a = act_link(r, "btn alt", "welcome", "try", str_c(n), S("step=5"));
        text(a, S("Try It"));
    }
}

/**
 * Do what a button of the welcome is for, once its page is off the stack.
 * @return (void)
 */
void welcome_pump(void) {
    Win* w = tried ? app_front() : NULL;
    if (!w || !win_tab(w) || win_tab(w)->loading)
        return;
    const int cmd = tried;
    tried         = 0;
    win_command(w, cmd);
}

/**
 * Tell whether a step has a question that means something here: under fingers there are neither
 * keys nor a choice of where the tabs are.
 * @param step (int)
 * @return (bool)
 */
static bool is_asked(int step) { return step == 4 ? app_asks() : !app.touch || step != STEPS; }

/**
 * Return the first step with such a question from one on.
 * @param step (int)
 * @param by (int) 1, or -1 to go back
 * @return (int) beyond the steps when there is none
 */
static int step_from(int step, int by) {
    while (step >= 1 && step <= STEPS && !is_asked(step))
        step += by;
    return step;
}

/**
 * Append the links that skip the rest and go on. They stay in sight in a low window.
 * @param m (Element*)
 * @param step (int)
 * @return (void)
 */
static void foot(Element* m, int step) {
    char url[40];
    const int next  = step_from(step + 1, 1);
    const bool last = next > STEPS;
    Element *f = add(m, T_div, "foot"), *skip = add(f, T_div, "skip");
    if (!last)
        link_to(skip, NULL, S("about:newtab"), S("Skip"));
    snprintf(url, sizeof url, "about:welcome?step=%d", next);
    Element* go = link_to(add(f, T_div, "next"), "btn", last ? S("about:newtab") : str_c(url),
                          last ? S("Start Browsing") : S("Continue"));
    el_set(go, A_autofocus, S(""));
}

/**
 * Append the icon of the application.
 * @param m (Element*)
 * @return (void)
 */
static void app_mark(Element* m) {
    enum { SIZE = 112 };

    Surface* s = surface_new(SIZE, SIZE);
    if (!s)
        return;
    Buf url   = {0};
    Canvas* c = canvas_new(s);
    ui_app_icon(c, SIZE);
    canvas_free(c);
    surface_url(s, &url);
    surface_free(s);
    image(m, "mark", buf_str(&url));
    buf_free(&url);
}

/**
 * Build the step of the welcome that q names.
 * @param p (Profile*)
 * @param q (const Query*)
 * @param act (bool) the URL has our nonce
 * @param o (Doc*)
 * @return (void)
 */
void page_welcome(Profile* p, const Query* q, bool act, Doc* o) {
    static const struct {
        const char *title, *lead;
        void (*body)(Profile* p, Element* m);
    } steps[STEPS] = {
        {"Welcome to " APP_NAME,
         "Choose how it looks. The window follows, and Settings has this, too.", ask_look},
        {"Bring your things along",
         "The other browser stays as it is, and nothing leaves this device.", ask_import},
        {"Search and blocking", "What you type goes to the search engine when you press Return.",
         ask_web},
        {"Links and updates", "Both stay as they are unless you say otherwise.", ask_app},
        {"Two keys to know first", "Try them here: press the keys or the buttons.", show_keys}};

    Str s = query_get(q, "try");
    if (act && s.n)
        tried = atoi(s.p) == CMD_BAR ? CMD_BAR : CMD_SIDEBAR;
    s                = query_get(q, "step");
    const bool asked = s.n;
    int step         = s.n ? CLAMP(atoi(s.p), 1, STEPS) : 1;
    step             = step_from(step, 1) <= STEPS ? step_from(step, 1) : step_from(STEPS, -1);
    o->more          = rules;
    o->nmore         = ARRAY_LEN(rules);
    o->frames        = come;
    o->nframes       = ARRAY_LEN(come);
    Element* m       = page_head(o, S("Welcome"));
    el_set(m, A_class, act || !asked ? S("welcome") : S("welcome come"));
    if (step == 1)
        app_mark(m);
    say(m, T_h1, NULL, str_c(steps[step - 1].title));
    say(m, T_p, "lead", str_c(steps[step - 1].lead));
    steps[step - 1].body(p, add(m, T_div, "body"));
    foot(m, step);
}
