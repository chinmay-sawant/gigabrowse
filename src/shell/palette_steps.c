#include "foldtree.h"
#include "kit.h"
#include "openers.h"
#include "os.h"
#include "palette.h"
#include "shelf.h"
#include "spaces.h"
#include "window_priv.h"
#include <stdio.h>

enum { OPENERS_MAX = 16 };

typedef enum {
    ACT_RUN,
    ACT_ASIDE,
    ACT_PRIVATE,
    ACT_QUICK,
    ACT_BESIDE,
    ACT_COPY,
    ACT_COPY_BOTH,
    ACT_FORGET,
    ACT_CLOSE,
    ACT_PIN,
    ACT_SPACE,
    ACT_FOLDER,
    ACT_WINDOW,
    ACT_APP,
    ACT_ZOOM,
    ACT_FORGET_SITE,
    ACT_PERMITS,
    ACT_BRING
} PaletteAct;

static Opener g_openers[OPENERS_MAX];
static int g_nopeners;

/* clang-format off */
static const struct {
    u8 step, icon;
    const char *title, *id, *also;
} steps[] = {
    {STEP_MOVE, IC_FOLDER, "Move Tab to", "step:move", "put tab, send tab, file tab"},
    {STEP_OPEN, IC_OUT, "Open With", "step:open", "open in, other browser, chrome, safari, firefox, external"},
    {STEP_THEME, IC_HALF, "Appearance", "step:theme", "theme, mode, color scheme"},
    {STEP_ZOOM, IC_ZOOM_IN, "Zoom", "step:zoom", "page size, scale, percent, magnify"},
    {STEP_CLEAR, IC_TRASH, "Clear Data of This Site", "step:clear", "delete cookies, forget site, reset site, clear site data"},
    {STEP_SPACE, IC_LAYERS, "Space", "step:space", "switch space, workspace, go to space"},
    {STEP_COPY, IC_LINK, "Copy Address As", "step:copy", "copy link as, copy url as"},
    {STEP_SETTINGS, IC_SLIDERS, "Change a Setting", "step:settings", "settings, preferences, options, configure, toggle"},
};

/* clang-format on */

/**
 * Tell whether a step makes sense for what is in front.
 * @param w (Win*)
 * @param step (int)
 * @return (bool)
 */
static bool step_fits(Win* w, int step) {
    const Tab* t   = win_tab(w);
    const bool web = is_web_url(str_c(t->url));
    if (w->cover)
        return step == STEP_THEME || step == STEP_SPACE;
    switch (step) {
    case STEP_MOVE:
        return !w->quick && !w->peek && !win_base(w)->fav;
    case STEP_OPEN:
    case STEP_COPY:
        return web;
    case STEP_ZOOM:
        return t->page != NULL;
    case STEP_CLEAR:
        return str_starts(str_c(t->url), S("http")) && site_of(str_c(t->url)).n;
    case STEP_SPACE:
        return !w->quick;
    default:
        return true;
    }
}

/**
 * List the steps that fit what was typed.
 * @param w (Win*)
 * @param q (Seek*)
 * @param l (SeekList*)
 * @return (void)
 */
void steps_find(Win* w, Seek* q, SeekList* l) {
    for (size_t i = 0; i < ARRAY_LEN(steps); i++) {
        const Str title = str_c(steps[i].title), said = tr_text(title);
        f32 fit = MAX(seek_fit(q, said, str_c(steps[i].also)), seek_fit(q, title, S("")) - 1);
        if (fit > 0 && step_fits(w, steps[i].step))
            seek_add(l, (SeekRow){.group = SEEK_COMMANDS,
                                  .kind  = SEEK_STEP,
                                  .icon  = steps[i].icon,
                                  .more  = true,
                                  .id    = steps[i].step,
                                  .score = fit + used_boost(q->all, steps[i].id),
                                  .title = tr(steps[i].title)});
    }
}

/**
 * Return the name of a step for palette_used.c.
 * @param step (int)
 * @return (const char*)
 */
const char* step_id(int step) {
    for (size_t i = 0; i < ARRAY_LEN(steps); i++)
        if (steps[i].step == step)
            return steps[i].id;
    return "";
}

/**
 * List something that can be done.
 * @param q (Seek*)
 * @param l (SeekList*)
 * @param r (SeekRow) id: a PaletteAct; its title in English, or a name
 * @param own (bool) the title is a name of the user's or of the system
 * @return (void)
 */
static void put(Seek* q, SeekList* l, SeekRow r, bool own) {
    r.kind  = SEEK_ACT;
    r.score = seek_fit(q, own ? str_c(r.title) : tr_text(str_c(r.title)), S(""));
    if (!own) {
        r.score = MAX(r.score, seek_fit(q, str_c(r.title), S("")) - 1);
        r.title = tr(r.title);
    }
    seek_add(l, r);
}

/**
 * List a command inside a step, under a shorter name.
 * @param w (Win*)
 * @param q (Seek*)
 * @param l (SeekList*)
 * @param cmd (int)
 * @param title (const char*)
 * @return (void)
 */
static void put_command(Win* w, Seek* q, SeekList* l, int cmd, const char* title) {
    bool checked;
    const Str said = tr_text(str_c(title));
    if (!win_command_enabled(w, cmd, &checked))
        return;
    seek_add(l, (SeekRow){.group = SEEK_COMMANDS,
                          .kind  = SEEK_COMMAND,
                          .icon  = command_look(cmd)->icon,
                          .state = command_state(cmd, checked),
                          .id    = cmd,
                          .score = MAX(seek_fit(q, said, str_c(command_look(cmd)->also)),
                                       seek_fit(q, str_c(title), S("")) - 1),
                          .title = tr(title)});
}

/**
 * Return the tab that a list is about: that of the chosen row, or the one in front.
 * @param w (Win*)
 * @param on (const SeekRow*)
 * @return (Tab*) NULL when it is gone
 */
static Tab* about(Win* w, const SeekRow* on) {
    Tab* t = on->kind == SEEK_TAB ? tab_with_id(on->id) : win_base(w);
    return t && t->win == w ? t : NULL;
}

/**
 * List the spaces and folders that a tab can go to, and a new folder with the typed name.
 * @param w (Win*)
 * @param q (Seek*)
 * @param typed (Str)
 * @param on (const SeekRow*)
 * @param l (SeekList*)
 * @return (void)
 */
static void fill_move(Win* w, Seek* q, Str typed, const SeekRow* on, SeekList* l) {
    const Tab* t = about(w, on);
    bool exact   = false;
    if (!t || t->fav)
        return;
    for (int i = 0; i < space_count(); i++) {
        char* name = str_dupz(space_name(i));
        if (i != t->space && !space_shut(i))
            put(q, l,
                (SeekRow){.group = SEEK_PLACES,
                          .icon  = IC_LAYERS,
                          .id    = ACT_SPACE,
                          .value = i,
                          .title = name,
                          .head  = "Spaces"},
                true);
        free(name);
    }
    for (size_t i = 0; i < w->folders.list.n; i++) {
        const Folder* f = w->folders.list.p[i];
        char* where     = str_dupz(space_name(f->space));
        exact |= str_ieq(str_c(f->name), typed);
        if (f != t->folder && !space_shut(f->space))
            put(q, l,
                (SeekRow){.group = SEEK_PLACES,
                          .icon  = IC_FOLDER,
                          .id    = ACT_FOLDER,
                          .value = f->id,
                          .title = f->name,
                          .note  = f->space != w->space ? where : "",
                          .head  = "Folders"},
                true);
        free(where);
    }
    if (typed.n && !exact) {
        Buf name = {0}, url = {0};
        buf_puts(&name, tr_text(S("New Folder \xE2\x80\x9C")));
        buf_puts(&name, folder_fit_name(typed));
        buf_puts(&name, S("\xE2\x80\x9D"));
        buf_putc(&name, 0);
        buf_printf(&url, "folder:%d ", FOLDER_TO_NEW);
        buf_puts(&url, folder_fit_name(typed));
        buf_putc(&url, 0);
        seek_add(l, (SeekRow){.group = SEEK_WEB,
                              .kind  = SEEK_ACT,
                              .icon  = IC_PLUS,
                              .id    = ACT_FOLDER,
                              .value = FOLDER_TO_NEW,
                              .score = 1,
                              .title = name.p,
                              .url   = url.p,
                              .head  = "Folders"});
        buf_free(&name);
        buf_free(&url);
    }
    if (t->folder)
        put(q, l,
            (SeekRow){.group = SEEK_HINTS,
                      .icon  = IC_ARROW_UPLEFT,
                      .id    = ACT_FOLDER,
                      .value = FOLDER_TO_TOP,
                      .title = "Take Out of All Folders",
                      .head  = "More"},
            false);
    if (t == win_base(w) && (int)w->tabs.n > split_count(t))
        put(q, l,
            (SeekRow){.group = SEEK_HINTS,
                      .icon  = IC_WINDOWS,
                      .id    = ACT_WINDOW,
                      .title = "New Window",
                      .head  = "More"},
            false);
}

/**
 * List the ways to open an address elsewhere.
 * @param w (Win*)
 * @param q (Seek*)
 * @param l (SeekList*)
 * @return (void)
 */
static void fill_open(Win* w, Seek* q, SeekList* l) {
    if (!app.prof.incognito)
        put(q, l,
            (SeekRow){.group = SEEK_NOW,
                      .icon  = IC_MASK,
                      .id    = ACT_PRIVATE,
                      .title = "Private Window",
                      .head  = "Here"},
            false);
    if (!w->quick && !app.prof.incognito)
        put(q, l,
            (SeekRow){.group = SEEK_NOW,
                      .icon  = IC_BOLT,
                      .id    = ACT_QUICK,
                      .title = "Quick Window",
                      .head  = "Here"},
            false);
    for (int i = 0; i < g_nopeners; i++)
        put(q, l,
            (SeekRow){.group = SEEK_COMMANDS,
                      .icon  = IC_OUT,
                      .id    = ACT_APP,
                      .value = i,
                      .title = g_openers[i].name,
                      .head  = "Other Applications"},
            true);
}

/**
 * List sizes of the page.
 * @param w (Win*)
 * @param q (Seek*)
 * @param l (SeekList*)
 * @return (void)
 */
static void fill_zoom(Win* w, Seek* q, SeekList* l) {
    static const int sizes[] = {50, 67, 75, 80, 90, 100, 110, 125, 150, 175, 200, 250, 300};
    const Tab* t             = win_tab(w);
    const int now            = t->page ? (int)lroundf(page_zoom(t->page) * 100) : 100;
    put_command(w, q, l, CMD_ZOOM_IN, "Zoom In");
    put_command(w, q, l, CMD_ZOOM_OUT, "Zoom Out");
    for (size_t i = 0; i < ARRAY_LEN(sizes); i++) {
        char name[16];
        snprintf(name, sizeof name, "%d%%", sizes[i]);
        put(q, l,
            (SeekRow){.group = SEEK_PLACES,
                      .icon  = IC_SEARCH,
                      .state = sizes[i] == now ? SEEK_CHOSEN : SEEK_PLAIN,
                      .id    = ACT_ZOOM,
                      .value = sizes[i],
                      .title = name,
                      .head  = "Size of the Page"},
            true);
    }
}

/**
 * List what can be cleared of the site in front.
 * @param w (Win*)
 * @param q (Seek*)
 * @param l (SeekList*)
 * @return (void)
 */
static void fill_clear(Win* w, Seek* q, SeekList* l) {
    put_command(w, q, l, CMD_SIGN_OUT, "Cookies and Site Data");
    if (!app.prof.incognito)
        put(q, l,
            (SeekRow){.group = SEEK_COMMANDS,
                      .icon  = IC_CLOCK,
                      .id    = ACT_FORGET_SITE,
                      .title = "Its Pages in the History"},
            false);
    put(q, l,
        (SeekRow){.group = SEEK_COMMANDS,
                  .icon  = IC_BELL,
                  .id    = ACT_PERMITS,
                  .title = "What It Is Allowed to Do"},
        false);
}

/**
 * List the spaces to go to and what can be done with this one.
 * @param w (Win*)
 * @param q (Seek*)
 * @param l (SeekList*)
 * @return (void)
 */
static void fill_space(Win* w, Seek* q, SeekList* l) {
    for (int i = 0; i < space_count(); i++) {
        char* name = str_dupz(space_name(i));
        seek_add(l, (SeekRow){.group = SEEK_NOW,
                              .kind  = SEEK_SPACE,
                              .icon  = IC_LAYERS,
                              .state = i == w->space ? SEEK_CHOSEN : SEEK_PLAIN,
                              .id    = i,
                              .score = seek_fit(q, str_c(name), S("")),
                              .title = name,
                              .head  = "Spaces"});
        free(name);
    }
    put_command(w, q, l, CMD_SPACE_NEW, "New Space");
    put_command(w, q, l, CMD_LOCK_SPACE, "Lock or Unlock This Space");
    put_command(w, q, l, CMD_CLEAR_SPACE, "Clear Sign-ins and Site Data of This Space");
}

/**
 * List the forms in which an address can be copied.
 * @param w (Win*)
 * @param q (Seek*)
 * @param l (SeekList*)
 * @return (void)
 */
static void fill_copy(Win* w, Seek* q, SeekList* l) {
    put_command(w, q, l, CMD_COPY_URL, "Address");
    put_command(w, q, l, CMD_COPY_CLEAN, "Address Without Tracking Parts");
    put_command(w, q, l, CMD_COPY_MARKDOWN, "Markdown Link");
    put(q, l,
        (SeekRow){.group = SEEK_COMMANDS,
                  .icon  = IC_TEXT,
                  .id    = ACT_COPY_BOTH,
                  .title = "Title and Address"},
        false);
}

/**
 * List what can be done with a tab.
 * @param w (Win*)
 * @param t (const Tab*)
 * @param q (Seek*)
 * @param l (SeekList*)
 * @return (void)
 */
static void fill_tab(Win* w, const Tab* t, Seek* q, SeekList* l) {
    put(q, l, (SeekRow){.icon = IC_TAB, .id = ACT_RUN, .title = "Switch to Tab"}, false);
    put(q, l, (SeekRow){.icon = IC_CLOSE, .id = ACT_CLOSE, .title = "Close Tab"}, false);
    if (!t->fav)
        put(q, l,
            (SeekRow){.icon  = IC_PIN,
                      .id    = ACT_PIN,
                      .state = t->pinned ? SEEK_ON : SEEK_OFF,
                      .title = "Pinned"},
            false);
    if (panes_fit(w, CMD_SPLIT) && !t->split && !w->quick)
        put(q, l, (SeekRow){.icon = IC_SPLIT, .id = ACT_BESIDE, .title = "Open Beside"}, false);
    if (!t->fav && !w->quick) {
        put(q, l, (SeekRow){.icon = IC_FOLDER, .more = true, .title = "Move Tab to"}, false);
        SeekRow* last = l->rows.n ? &vec_last(&l->rows) : NULL;
        if (last && last->more) {
            last->kind = SEEK_STEP;
            last->id   = STEP_MOVE;
        }
    }
    put(q, l, (SeekRow){.icon = IC_LINK, .id = ACT_COPY, .title = "Copy Address"}, false);
}

/**
 * List what can be done with a page that is not open, or with a search.
 * @param w (Win*)
 * @param on (const SeekRow*)
 * @param q (Seek*)
 * @param l (SeekList*)
 * @return (void)
 */
static void fill_page(Win* w, const SeekRow* on, Seek* q, SeekList* l) {
    put(q, l, (SeekRow){.icon = IC_GLOBE, .id = ACT_RUN, .title = "Open"}, false);
    put(q, l, (SeekRow){.icon = IC_TAB, .id = ACT_ASIDE, .title = "Open Behind"}, false);
    if (panes_fit(w, CMD_SPLIT) && !w->quick && !w->cover)
        put(q, l, (SeekRow){.icon = IC_SPLIT, .id = ACT_BESIDE, .title = "Open Beside"}, false);
    if (!app.prof.incognito)
        put(q, l, (SeekRow){.icon = IC_MASK, .id = ACT_PRIVATE, .title = "Open in Private Window"},
            false);
    put(q, l, (SeekRow){.icon = IC_LINK, .id = ACT_COPY, .title = "Copy Address"}, false);
    if (on->kind == SEEK_PAGE && map_has(&app.prof.hist_ix, str_c(on->url)))
        put(q, l, (SeekRow){.icon = IC_TRASH, .id = ACT_FORGET, .title = "Remove From History"},
            false);
}

/**
 * List what can be done with the chosen row, the first being what Return does with it.
 * @param w (Win*)
 * @param on (const SeekRow*)
 * @param q (Seek*)
 * @param l (SeekList*)
 * @return (void)
 */
static void fill_actions(Win* w, const SeekRow* on, Seek* q, SeekList* l) {
    const Tab* t = win_base(w);
    if (on->kind == SEEK_TAB) {
        if (about(w, on))
            fill_tab(w, about(w, on), q, l);
    } else if (on->kind == SEEK_PAGE || on->kind == SEEK_SEARCH)
        fill_page(w, on, q, l);
    else if (on->kind == SEEK_SPACE || on->kind == SEEK_FOLDER) {
        put(q, l, (SeekRow){.icon = on->icon, .id = ACT_RUN, .title = "Go There"}, false);
        if (!t->fav && !w->cover && !(on->kind == SEEK_SPACE && on->id == t->space))
            put(q, l, (SeekRow){.icon = IC_TAB, .id = ACT_BRING, .title = "Move This Tab There"},
                false);
    } else {
        put(q, l, (SeekRow){.icon = on->icon, .id = ACT_RUN, .title = "Run"}, false);
        if (on->kind == SEEK_COMMAND)
            keys_actions(on->id, q, l);
    }
    for (size_t i = 0; i < l->rows.n; i++)
        l->rows.p[i].head = "Actions";
}

/**
 * List what a step has.
 * @param w (Win*)
 * @param way (const PaletteWay*)
 * @param typed (Str)
 * @param q (Seek*)
 * @param l (SeekList*)
 * @return (void)
 */
void step_fill(Win* w, const PaletteWay* way, Str typed, Seek* q, SeekList* l) {
    switch (way->step) {
    case STEP_MOVE:
        fill_move(w, q, typed, &way->on, l);
        break;
    case STEP_OPEN:
        fill_open(w, q, l);
        break;
    case STEP_THEME:
        put_command(w, q, l, CMD_THEME_AUTO, "Match System");
        put_command(w, q, l, CMD_THEME_LIGHT, "Light");
        put_command(w, q, l, CMD_THEME_DARK, "Dark");
        break;
    case STEP_ZOOM:
        fill_zoom(w, q, l);
        break;
    case STEP_CLEAR:
        fill_clear(w, q, l);
        break;
    case STEP_SPACE:
        fill_space(w, q, l);
        break;
    case STEP_COPY:
        fill_copy(w, q, l);
        break;
    case STEP_SETTINGS:
        settings_find(q, true, l);
        break;
    case STEP_VALUES:
        settings_values(way->on.id, q, l);
        break;
    case STEP_KEYS:
        keys_fill(w, l);
        break;
    default:
        fill_actions(w, &way->on, q, l);
        break;
    }
}

/**
 * Get ready for what a step lists, once as it is opened.
 * @param step (int)
 * @return (void)
 */
void step_enter(int step) {
    if (step == STEP_OPEN)
        g_nopeners = plat_openers(g_openers, OPENERS_MAX);
}

/**
 * Bring back the pages that were removed last.
 * @param w (Win*)
 * @return (void)
 */
static void bring_back(Win* w) { history_back(); }

/**
 * Take a page or a site out of the history, with Undo.
 * @param w (Win*)
 * @param url (Str)
 * @param site (bool) all pages of its host
 * @return (void)
 */
static void forget(Win* w, Str url, bool site) {
    if (history_forget(url, site))
        win_toast_call(w, "Removed from the history", "Undo", bring_back);
    else
        win_toast(w, "The history has no page of this site", 0);
}

/**
 * Copy the title and the address of a tab.
 * @param w (Win*)
 * @param t (const Tab*)
 * @return (void)
 */
static void copy_both(Win* w, const Tab* t) {
    Buf b = {0};
    buf_puts(&b, tab_called(t));
    buf_putc(&b, '\n');
    address_tidy(str_c(t->url), &b);
    plat_clip_write(buf_str(&b));
    win_toast(w, "Title and address copied", 0);
    buf_free(&b);
}

/**
 * Move a tab to a space or a folder.
 * @param w (Win*)
 * @param t (Tab*)
 * @param r (const SeekRow*) SEEK_SPACE or SEEK_FOLDER, or an act for one of them
 * @return (void)
 */
static void move_tab(Win* w, Tab* t, const SeekRow* r) {
    const bool act   = r->kind == SEEK_ACT;
    const int to     = act ? r->value : r->id;
    const bool space = act ? r->id == ACT_SPACE : r->kind == SEEK_SPACE;
    if (!space) {
        w->folders.asked = (HitId){H_TAB, t->id};
        folder_picked(w, to, str_c(r->url), true);
        return;
    }
    if (to >= space_count() || space_shut(to))
        return;
    char* name = str_dupz(space_name(to));
    Buf b      = {0};
    tab_to_space(w, tabs_find(w, t), to);
    buf_printf(&b, tr("Moved to %s"), name);
    buf_putc(&b, 0);
    win_toast(w, b.p, 0);
    buf_free(&b);
    free(name);
}

/**
 * Do something with a tab.
 * @param w (Win*)
 * @param t (Tab*) of that window
 * @param r (const SeekRow*) what was chosen
 * @return (bool) false when it is about something else
 */
static bool run_tab(Win* w, Tab* t, const SeekRow* r) {
    switch (r->id) {
    case ACT_CLOSE:
        user_close(w, tabs_find(w, t));
        return true;
    case ACT_PIN:
        tab_pin(t, !t->pinned);
        return true;
    case ACT_SPACE:
    case ACT_FOLDER:
        move_tab(w, t, r);
        return true;
    case ACT_COPY_BOTH:
        copy_both(w, t);
        return true;
    default:
        return false;
    }
}

/**
 * Open an address, or do something else with it.
 * @param w (Win*)
 * @param id (int) a PaletteAct
 * @param value (int)
 * @param url (Str)
 * @param t (Tab*) that shows it, or NULL
 * @return (void)
 */
static void run_address(Win* w, int id, int value, Str url, Tab* t) {
    switch (id) {
    case ACT_ASIDE:
        win_open(w, url, false, -1);
        break;
    case ACT_PRIVATE: {
        KEEP_APP;
        private_window(url);
        break;
    }
    case ACT_QUICK:
        quick_open(url);
        break;
    case ACT_BESIDE:
        panes_join(w, t ? t : win_open(w, url, false, w->active + 1));
        break;
    case ACT_COPY:
        address_copy(url);
        win_toast(w, "Address copied", 0);
        break;
    case ACT_APP:
        if (value < g_nopeners) {
            char* z = str_dupz(url);
            plat_open_in(&g_openers[value], z);
            free(z);
        }
        break;
    case ACT_FORGET:
    case ACT_FORGET_SITE:
        forget(w, url, id == ACT_FORGET_SITE);
        break;
    default:
        break;
    }
}

/**
 * Do what a row of a step says, once the list is closed.
 * @param w (Win*)
 * @param r (const SeekRow*) of kind SEEK_ACT
 * @param on (const SeekRow*) the row that it is about; of kind SEEK_STEP: the page in front
 * @return (bool) false: do what `on` itself says
 */
bool step_run(Win* w, const SeekRow* r, const SeekRow* on) {
    const bool open = on->kind == SEEK_TAB || on->kind == SEEK_PAGE || on->kind == SEEK_SEARCH;
    Tab* t          = about(w, on);
    if (r->id == ACT_RUN)
        return false;
    if (!t || app.in_page)
        return true;
    if (r->id == ACT_ZOOM)
        win_zoom_by(w, (f32)r->value / 100 / (win_tab(w)->page ? page_zoom(win_tab(w)->page) : 1));
    else if (r->id == ACT_WINDOW)
        win_command(w, CMD_MOVE_TAB_WINDOW);
    else if (r->id == ACT_PERMITS)
        site_open_permits(w);
    else if (r->id == ACT_BRING)
        move_tab(w, t, on);
    else if (!run_tab(w, t, r)) {
        char* url = str_dupz(open ? str_c(on->url) : str_c(win_tab(w)->url));
        run_address(w, r->id, r->value, str_c(url), on->kind == SEEK_TAB ? t : NULL);
        free(url);
    }
    return true;
}
