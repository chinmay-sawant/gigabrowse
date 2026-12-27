#include "palette.h"
#include "ext.h"
#include "keydown.h"
#include "kit.h"
#include "os.h"
#include "searches.h"
#include "spaces.h"
#include "vault.h"
#include "window_priv.h"
#include <limits.h>
#include <stdio.h>

enum { NOW_MAX = 4, RECENT_MAX = 4, TABS_FEW = 4, HINTS_MAX = 4 };

typedef enum { ONLY_ALL, ONLY_COMMANDS, ONLY_TABS, ONLY_PAGES } Only;

/**
 * Return the state of a command as a row shows it.
 * @param cmd (int)
 * @param checked (bool) as win_command_enabled has told
 * @return (u8) SEEK_PLAIN for one that is no switch
 */
u8 command_state(int cmd, bool checked) {
    if (cmd >= CMD_THEME_AUTO && cmd <= CMD_THEME_DARK)
        return app.prof.set.theme == cmd - CMD_THEME_AUTO + THEME_AUTO ? SEEK_CHOSEN : SEEK_PLAIN;
    if (command_look(cmd)->how != 's')
        return SEEK_PLAIN;
    return checked ? SEEK_ON : SEEK_OFF;
}

/**
 * Return the name of a command that stays the same in all languages and versions.
 * @param cmd (int)
 * @return (const char*)
 */
static const char* id_of_command(int cmd) {
    const KeyRow* r = keys_row(cmd);
    return r ? r->id : "";
}

/**
 * List a command that can be run now, unless it is there already.
 * @param w (Win*)
 * @param c (const CommandRow*)
 * @param group (int)
 * @param score (f32)
 * @return (bool) false when it is not listed
 */
static bool add_command(Win* w, const CommandRow* c, int group, f32 score) {
    bool checked;
    SeekList* l = &w->palette->list;
    if (c->cmd == CMD_BAR || !win_command_enabled(w, c->cmd, &checked))
        return false;
    for (size_t i = 0; i < l->rows.n; i++)
        if (l->rows.p[i].kind == SEEK_COMMAND && l->rows.p[i].id == c->cmd)
            return false;
    const CommandLook* look = command_look(c->cmd);
    seek_add(l, (SeekRow){.group = (u8)group,
                          .kind  = SEEK_COMMAND,
                          .icon  = look->icon,
                          .state = command_state(c->cmd, checked),
                          .risky = look->how == 'x',
                          .id    = c->cmd,
                          .score = score,
                          .title = tr(c->title)});
    return true;
}

/**
 * Return the row of the table for a command.
 * @param cmd (int)
 * @return (const CommandRow*) or NULL
 */
static const CommandRow* row_of_command(int cmd) {
    const CommandRow* c;
    for (int i = 0; (c = command_row(i)); i++)
        if (c->cmd == cmd)
            return c;
    return NULL;
}

/**
 * List all commands that fit what was typed.
 * @param w (Win*)
 * @param q (Seek*)
 * @return (void)
 */
static void find_commands(Win* w, Seek* q) {
    const CommandRow* c;
    for (int i = 0; (c = command_row(i)); i++) {
        const Str title = str_c(c->title), said = tr_text(title);
        const Str also = str_c(command_look(c->cmd)->also);
        f32 fit        = seek_fit(q, said, also);
        if (said.p != title.p)
            fit = MAX(fit, seek_fit(q, title, S("")) - 1);
        if (fit > 0)
            add_command(w, c, SEEK_COMMANDS, fit + used_boost(q->all, id_of_command(c->cmd)));
    }
}

/**
 * List all commands under the headings of the shortcuts.
 * @param w (Win*)
 * @return (void)
 */
static void list_commands(Win* w) {
    int n;
    const KeyRow* r = keys_list(&n);
    for (int i = 0; i < n; i++) {
        const CommandRow* c = row_of_command(r[i].cmd);
        if (!c || !add_command(w, c, SEEK_COMMANDS, 1))
            continue;
        vec_last(&w->palette->list.rows).head  = r[i].group;
        vec_last(&w->palette->list.rows).risky = false;
    }
}

/**
 * List the commands of extensions that fit.
 * @param w (Win*)
 * @param q (Seek*)
 * @return (void)
 */
static void find_addons(Win* w, Seek* q) {
    Str title, name;
    for (int i = 0; ext_command_at(w, i, &title, &name, NULL); i++) {
        char* z = str_dupz(title);
        char* n = str_dupz(name);
        seek_add(&w->palette->list, (SeekRow){.group = SEEK_COMMANDS,
                                              .kind  = SEEK_ADDON,
                                              .icon  = IC_CODE,
                                              .id    = i,
                                              .score = seek_fit(q, title, name),
                                              .title = z,
                                              .note  = n});
        free(z);
        free(n);
    }
}

/**
 * List the tabs that fit, or the ones used last.
 * @param w (Win*)
 * @param q (Seek*)
 * @param most (int)
 * @return (void)
 */
static void find_tabs(Win* w, Seek* q, int most) {
    const f64 now = wall_ms();
    SeekList few  = {0};
    for (size_t i = 0; i < w->tabs.n; i++) {
        const Tab* t = w->tabs.p[i];
        const Str u  = str_c(t->url);
        const f32 fit =
            MAX(seek_page_fit(q, tab_label(t), u), seek_page_fit(q, str_c(t->title), u));
        if (!(fit > 0) || !bar_lists_tab(w, t))
            continue;
        const UrlDisplay d = omni_display(u);
        char* title        = str_dupz(tab_label(t));
        char* host         = str_dupz(d.host.n ? d.host : u);
        seek_add(&few, (SeekRow){.group = SEEK_TABS,
                                 .kind  = SEEK_TAB,
                                 .icon  = IC_TAB,
                                 .id    = t->id,
                                 .score = fit + 6 / (1 + (f32)((now - t->seen) / 6e4)),
                                 .title = title,
                                 .note  = host,
                                 .url   = t->url});
        free(title);
        free(host);
    }
    seek_sort(&few, most);
    for (size_t i = 0; i < few.rows.n; i++)
        vec_push(&w->palette->list.rows, few.rows.p[i]);
    vec_free(&few.rows);
}

/**
 * Tell whether a page is there as a tab already.
 * @param l (const SeekList*)
 * @param url (const char*)
 * @return (bool)
 */
static bool is_tab(const SeekList* l, const char* url) {
    for (size_t i = 0; i < l->rows.n; i++)
        if (l->rows.p[i].kind == SEEK_TAB && !strcmp(l->rows.p[i].url, url))
            return true;
    return false;
}

/**
 * List one of the suggestions of the address field.
 * @param w (Win*)
 * @param q (Seek*)
 * @param s (const Suggest*)
 * @param i (int) its place there
 * @param only (Only)
 * @return (void)
 */
static void add_suggestion(Win* w, Seek* q, const Suggest* s, int i, Only only) {
    SeekList* l  = &w->palette->list;
    Buf note     = {0};
    Str title    = {0};
    const f32 at = (f32)i / 100;
    SeekRow r    = {.kind = SEEK_PAGE, .group = SEEK_PAGES, .icon = IC_CLOCK, .url = s->url};
    suggestion_text(s, &title, &note);
    if (s->kind == SUG_SEARCH || s->kind == SUG_SITE) {
        r.kind  = *s->url ? SEEK_SEARCH : SEEK_FILL;
        r.group = *s->url && s->kind == SUG_SITE ? SEEK_CERTAIN : SEEK_WEB;
        r.icon  = IC_SEARCH;
        r.score = (r.group == SEEK_CERTAIN ? SEEK_BEST : 1) - at;
        r.id    = s->tab;
    } else if (s->kind == SUG_URL) {
        r.group = i ? SEEK_WEB : SEEK_CERTAIN;
        r.icon  = IC_GLOBE;
        r.score = i ? .5f : SEEK_BEST;
    } else {
        r.icon  = s->kind == SUG_BOOKMARK ? IC_STAR_FULL : IC_CLOCK;
        r.score = seek_page_fit(q, str_c(s->title), str_c(s->url)) - at;
    }
    if (only == ONLY_ALL ? !is_tab(l, s->url) : r.group == SEEK_PAGES) {
        char* z = str_dupz(title);
        buf_putc(&note, 0);
        r.title = z;
        r.note  = note.p;
        seek_add(l, r);
        free(z);
    }
    buf_free(&note);
}

/**
 * List pages of the history and bookmarks, an address that was typed, and the searches.
 * @param w (Win*)
 * @param q (Seek*)
 * @param typed (Str)
 * @param only (Only)
 * @return (void)
 */
static void find_pages(Win* w, Seek* q, Str typed, Only only) {
    Omnibox o = {0};
    Buf end   = {0};
    omni_update(&o, &app.prof, typed, false, &end);
    for (int i = 0; i < o.n; i++)
        add_suggestion(w, q, &o.s[i], i, only);
    omni_clear(&o);
    buf_free(&end);
}

/**
 * List spaces and folders that fit.
 * @param w (Win*)
 * @param q (Seek*)
 * @return (void)
 */
static void find_places(Win* w, Seek* q) {
    SeekList* l = &w->palette->list;
    for (int i = 0; i < space_count() && space_count() > 1 && !w->quick; i++) {
        char* name = str_dupz(space_name(i));
        seek_add(l, (SeekRow){.group = SEEK_PLACES,
                              .kind  = SEEK_SPACE,
                              .icon  = IC_LAYERS,
                              .state = i == w->space ? SEEK_CHOSEN : SEEK_PLAIN,
                              .id    = i,
                              .score = seek_fit(q, str_c(name), S("space, workspace")),
                              .title = name,
                              .note  = tr("Space")});
        free(name);
    }
    for (size_t i = 0; i < w->folders.list.n; i++) {
        const Folder* f = w->folders.list.p[i];
        if (!space_shut(f->space))
            seek_add(l, (SeekRow){.group = SEEK_PLACES,
                                  .kind  = SEEK_FOLDER,
                                  .icon  = IC_FOLDER,
                                  .id    = f->id,
                                  .score = seek_fit(q, str_c(f->name), S("")),
                                  .title = f->name,
                                  .note  = tr("Folder")});
    }
}

/**
 * List what fits the page in front, the more special first.
 * @param w (Win*)
 * @return (void)
 */
static void list_now(Win* w) {
    const Palette* p = w->palette;
    const Tab* t     = win_tab(w);
    const bool pdf   = t->page && page_pdf(tab_web_page(t), NULL);
    const bool web   = is_web_url(str_c(t->url));

    const struct {
        int cmd;
        bool fits;
    } rows[] = {
        {CMD_UPDATE, true},
        {CMD_STOP_RECORDING, true},
        {CMD_QUICK_KEEP, true},
        {CMD_RELOAD, t->failed},
        {CMD_FILL_PASSWORD, p->password},
        {CMD_FIND_SELECTION, p->chosen},
        {CMD_TEXT_MARKDOWN, p->chosen},
        {CMD_PIP, t->playing == 2},
        {CMD_PEEK_OPEN, true},
        {CMD_PANE_SWAP, split_count(win_base(w)) > 1},
        {CMD_PANES_APART, split_count(win_base(w)) > 1},
        {CMD_READER, t->article || t->reader},
        {CMD_SAVE_PAGE, pdf},
        {CMD_PRINT, pdf},
        {CMD_FIND, web && t->page},
        {CMD_COPY_URL, web},
        {CMD_BOOKMARK, web},
        {CMD_STYLE_SITE, web && !pdf},
    };

    int n = 0;
    for (size_t i = 0; i < ARRAY_LEN(rows) && n < NOW_MAX; i++) {
        const CommandRow* c = rows[i].fits ? row_of_command(rows[i].cmd) : NULL;
        n += c && add_command(w, c, SEEK_NOW, 1);
    }
}

/**
 * List the commands used last.
 * @param w (Win*)
 * @return (void)
 */
static void list_recent(Win* w) {
    const char* id;
    int n           = 0, rows;
    const KeyRow* r = keys_list(&rows);
    for (int i = 0; n < RECENT_MAX && (id = used_recent(i)); i++)
        for (int k = 0; k < rows; k++) {
            const CommandRow* c = strcmp(r[k].id, id) ? NULL : row_of_command(r[k].cmd);
            n += c && add_command(w, c, SEEK_RECENT, 1);
        }
}

/**
 * List a few commands that are worth knowing and were not listed yet.
 * @param w (Win*)
 * @return (void)
 */
static void list_hints(Win* w) {
    static const int cmds[] = {CMD_SPLIT,      CMD_NEW_PRIVATE, CMD_PICTURE, CMD_SHORTCUTS,
                               CMD_THEME_DARK, CMD_SETTINGS,    CMD_TIDY};
    int n                   = 0;
    for (size_t i = 0; i < ARRAY_LEN(cmds) && n < HINTS_MAX; i++) {
        const CommandRow* c = row_of_command(cmds[i]);
        n += c && add_command(w, c, SEEK_HINTS, 1);
    }
}

/**
 * Tell what the first letter of what was typed limits the list to, and take it off.
 * @param typed (Str*)
 * @return (Only)
 */
static Only take_only(Str* typed) {
    Str s             = str_trim(*typed);
    const char* signs = ">@/";
    const char* at    = s.n ? strchr(signs, s.p[0]) : NULL;
    if (!at || !*at)
        return ONLY_ALL;
    if (*at == '/' && s.n > 1 && os_is_path(s) && str_find_ch(str_sub(s, 1, s.n), '/') >= 0)
        return ONLY_ALL;
    *typed = str_sub(s, 1, s.n);
    return (Only)(at - signs + ONLY_COMMANDS);
}

/**
 * List what fits what is in the field.
 * @param w (Win*)
 * @return (void)
 */
void palette_fill(Win* w) {
    Palette* p      = w->palette;
    Str typed       = buf_str(&w->cmd.text);
    const Only only = p->way.n ? ONLY_ALL : take_only(&typed);
    int most        = SEEK_GROUP_MAX;
    Seek q;
    seek_begin(&q, typed);
    seek_clear(&p->list);
    if (p->way.n) {
        most = INT_MAX;
        step_fill(w, &vec_last(&p->way), str_trim(typed), &q, &p->list);
    } else if (only == ONLY_ALL && !q.all.n) {
        list_now(w);
        list_recent(w);
        find_tabs(w, &q, TABS_FEW);
        list_hints(w);
    } else if (only == ONLY_COMMANDS) {
        most = INT_MAX;
        if (q.all.n)
            find_commands(w, &q);
        else
            list_commands(w);
        steps_find(w, &q, &p->list);
        find_addons(w, &q);
    } else if (only == ONLY_TABS) {
        most = INT_MAX;
        find_tabs(w, &q, INT_MAX);
    } else {
        if (only == ONLY_ALL) {
            find_commands(w, &q);
            steps_find(w, &q, &p->list);
            find_addons(w, &q);
            find_tabs(w, &q, SEEK_GROUP_MAX);
            find_places(w, &q);
            settings_find(&q, false, &p->list);
            if (!w->cover)
                seek_sources(&q, &p->list);
        } else
            most = INT_MAX;
        find_pages(w, &q, typed, only);
    }
    seek_sort(&p->list, most);
    seek_end(&q);
    p->sel    = 0;
    p->moved  = false;
    p->scroll = 0;
    win_dirty(w, DIRTY_UI);
}

/**
 * List what fits what was typed, after a change of the field.
 * @param w (Win*)
 * @return (void)
 */
void palette_edited(Win* w) {
    palette_fill(w);
    if (app.voiceover && w->palette->list.rows.n) {
        Buf b = {0};
        palette_name(w, 0, &b);
        app.say_softly = true;
        access_say(w, STR_FMT, STR_ARG(buf_str(&b)));
        app.say_softly = false;
        buf_free(&b);
    }
}

/**
 * Free a step.
 * @param way (PaletteWay*)
 * @return (void)
 */
static void way_free(PaletteWay* way) {
    seek_row_free(&way->on);
    free(way->label);
    free(way->typed);
}

/**
 * Forget the steps that were taken.
 * @param p (Palette*)
 * @return (void)
 */
static void ways_drop(Palette* p) {
    for (size_t i = 0; i < p->way.n; i++)
        way_free(&p->way.p[i]);
    p->way.n = 0;
}

/**
 * Open Command-K over the page.
 * @param w (Win*) with a tab
 * @param typed (Str) what the field begins with; may be that of the field
 * @return (void)
 */
void palette_open(Win* w, Str typed) {
    Tab* t = win_tab(w);
    if (!w->palette)
        w->palette = xcalloc(1, sizeof *w->palette);
    Palette* p  = w->palette;
    p->password = w->login != NULL;
    p->chosen   = t->page && page_text_chosen(tab_web_page(t));
    if (t->page && !app.in_page && w->focus == FOCUS_PAGE && !p->password) {
        LoginSpot s;
        PG(p->password = page_login_at(t->page, &s));
    }
    char* text = str_dupz(typed);
    ways_drop(p);
    win_close_popups(w);
    w->bar = BAR_COMMANDS;
    field_set(&w->cmd, str_c(text), false);
    free(text);
    win_focus(w, FOCUS_ADDR);
    if (palette_on(w) && win_tab(w))
        palette_fill(w);
}

/**
 * Forget what was listed.
 * @param w (Win*)
 * @return (void)
 */
void palette_drop(Win* w) {
    if (!w->palette)
        return;
    seek_free(&w->palette->list);
    ways_drop(w->palette);
    free(w->palette->why);
    w->palette->why   = NULL;
    w->palette->heard = (KeyCombo){0};
    vec_free(&w->palette->way);
}

/**
 * Go into the list that a row opens, or into what can be done with a row.
 * @param w (Win*)
 * @param step (int)
 * @param row (int)
 * @return (void)
 */
void palette_go_in(Win* w, int step, int row) {
    Palette* p     = w->palette;
    PaletteWay way = {.step  = step,
                      .on    = seek_copy(&p->list.rows.p[row]),
                      .label = str_dupz(str_c(p->list.rows.p[row].title)),
                      .typed = str_dupz(buf_str(&w->cmd.text)),
                      .sel   = row};
    if (step == STEP_MOVE && p->way.n && vec_last(&p->way).step == STEP_ACTIONS) {
        seek_row_free(&way.on);
        way.on = seek_copy(&vec_last(&p->way).on);
    }
    step_enter(step);
    vec_push(&p->way, way);
    field_set(&w->cmd, S(""), false);
    palette_fill(w);
    plat_ime_reset(w);
    access_say(w, "%s, %d", way.label, (int)p->list.rows.n);
}

/**
 * Go one step back, to what was typed and chosen there.
 * @param w (Win*)
 * @return (bool) false at the beginning
 */
bool palette_go_back(Win* w) {
    Palette* p = w->palette;
    if (!p->way.n)
        return false;
    PaletteWay way = vec_pop(&p->way);
    field_set(&w->cmd, str_c(way.typed), false);
    way_free(&way);
    palette_fill(w);
    p->sel   = CLAMP(way.sel, 0, MAX(0, (int)p->list.rows.n - 1));
    p->moved = true;
    palette_reveal(w);
    return true;
}

/**
 * Say which keys a command has, once it was chosen here a few times; never over another message.
 * @param w (Win*)
 * @param cmd (int)
 * @return (void)
 */
static void teach(Win* w, int cmd) {
    const char* keys = command_keys(cmd);
    if (!*keys || w->closing || app.quitting || (w->toast.text && now_ms() < w->toast.until) ||
        !used_hint(id_of_command(cmd)))
        return;
    Buf b = {0};
    buf_printf(&b, tr("Next time: %s"), keys);
    buf_putc(&b, 0);
    win_toast(w, b.p, 0);
    buf_free(&b);
}

/**
 * Open an address as Command-T does, or behind the page in front.
 * @param w (Win*)
 * @param url (Str)
 * @param aside (bool)
 * @return (void)
 */
static void open_page(Win* w, Str url, bool aside) {
    if (aside && !w->cover)
        win_open(w, url, false, -1);
    else
        bar_go(w, url, BAR_NEW_TAB, false);
}

/**
 * Do what a row says, once the list is closed.
 * @param w (Win*)
 * @param r (const SeekRow*) a copy
 * @param typed (Str)
 * @param aside (bool)
 * @return (void)
 */
static void run(Win* w, const SeekRow* r, Str typed, bool aside) {
    switch (r->kind) {
    case SEEK_COMMAND:
        used_note(typed, id_of_command(r->id));
        win_command(w, r->id);
        teach(w, r->id);
        break;
    case SEEK_ADDON:
        ext_command_run(w, r->id);
        break;
    case SEEK_TAB: {
        Tab* t = tab_with_id(r->id);
        if (t && t->win == w)
            win_select(w, tabs_find(w, t));
        break;
    }
    case SEEK_SPACE:
        if (r->id < space_count() && r->id != w->space)
            space_glide(w, r->id);
        break;
    case SEEK_KEYS:
        win_command(w, CMD_SHORTCUTS);
        break;
    case SEEK_STEP:
    case SEEK_SETTING:
    case SEEK_VALUE:
        break;
    case SEEK_FOLDER:
        folder_picked(w, r->id, S(""), false);
        break;
    default:
        open_page(w, str_c(r->url), aside);
        break;
    }
}

/**
 * Say the chosen row and its place.
 * @param w (Win*)
 * @return (void)
 */
static void say_row(Win* w) {
    const Palette* p = w->palette;
    Buf b            = {0};
    palette_name(w, p->sel, &b);
    access_say(w, STR_FMT ", %d of %d", STR_ARG(buf_str(&b)), p->sel + 1, (int)p->list.rows.n);
    buf_free(&b);
}

/**
 * Do what a row says that leaves the list open: go into it, change a setting, complete the field.
 * @param w (Win*)
 * @param row (int)
 * @return (bool) false for all others
 */
static bool run_inside(Win* w, int row) {
    Palette* p       = w->palette;
    const SeekRow* r = &p->list.rows.p[row];
    char id[40];
    if (r->kind == SEEK_FILL) {
        Buf b = {0};
        buf_printf(&b, "%s ", searches_at(r->id) ? searches_at(r->id)->key : "");
        field_set(&w->cmd, buf_str(&b), false);
        buf_free(&b);
        palette_edited(w);
    } else if (r->kind == SEEK_STEP) {
        used_note(buf_str(&w->cmd.text), step_id(r->id));
        palette_go_in(w, r->id, row);
    } else if (r->kind == SEEK_SETTING && r->more)
        palette_go_in(w, STEP_VALUES, row);
    else if (r->kind == SEEK_SETTING) {
        const f32 scroll = p->scroll;
        used_note(buf_str(&w->cmd.text), setting_id(r->id, id));
        setting_set(r->id, setting_other(r->id));
        if (!palette_on(w))
            return true;
        palette_fill(w);
        p->sel    = MIN(row, (int)p->list.rows.n - 1);
        p->scroll = scroll;
        p->moved  = true;
        say_row(w);
    } else if (r->kind == SEEK_VALUE) {
        setting_set(r->id, r->value);
        if (palette_on(w))
            palette_go_back(w);
    } else
        return r->kind == SEEK_KEYS && keys_run(w, r);
    return true;
}

/**
 * Do what a row says.
 * @param w (Win*)
 * @param row (int)
 * @param aside (bool) a page opens behind the one in front
 * @return (void)
 */
void palette_run(Win* w, int row, bool aside) {
    Palette* p = w->palette;
    if (row < 0 || (size_t)row >= p->list.rows.n || run_inside(w, row))
        return;
    const PaletteWay* way = p->way.n ? &vec_last(&p->way) : NULL;
    SeekRow r             = seek_copy(&p->list.rows.p[row]);
    SeekRow on            = seek_copy(way ? &way->on : &r);
    char* typed           = str_dupz(buf_str(&w->cmd.text));
    if (way && way->step == STEP_ACTIONS) {
        free(typed);
        typed = str_dupz(str_c(way->typed));
    }
    win_focus(w, FOCUS_PAGE);
    if (win_tab(w)) {
        if (r.kind != SEEK_ACT)
            run(w, &r, str_c(typed), aside);
        else if (!step_run(w, &r, &on))
            run(w, &on, str_c(typed), aside);
    }
    free(typed);
    seek_row_free(&r);
    seek_row_free(&on);
}

/**
 * Choose a row with the arrows, from the last to the first and back.
 * @param w (Win*)
 * @param to (int)
 * @return (void)
 */
static void choose(Win* w, int to) {
    Palette* p  = w->palette;
    const int n = (int)p->list.rows.n;
    if (!n)
        return;
    p->sel   = (to + n) % n;
    p->moved = true;
    palette_reveal(w);
    win_dirty(w, DIRTY(L_POPUP));
    say_row(w);
}

/**
 * Run an editing command that means something in the list.
 * @param w (Win*)
 * @param cmd (Str)
 * @return (bool) false: it is for the field
 */
bool palette_edit(Win* w, Str cmd) {
    Palette* p         = w->palette;
    const SeekRow* row = p->list.rows.n ? &p->list.rows.p[p->sel] : NULL;
    if (str_eq(cmd, S("deleteBackward")) && !w->cmd.text.n)
        palette_go_back(w);
    else if (str_eq(cmd, S("insertTab")) && row && row->more)
        run_inside(w, p->sel);
    else if (str_eq(cmd, S("insertNewline")))
        palette_run(w, p->sel, false);
    else if (str_eq(cmd, S("insertNewlineIgnoringFieldEditor")) ||
             str_eq(cmd, S("insertLineBreak")))
        palette_run(w, p->sel, true);
    else if (str_eq(cmd, S("moveDown")) || str_eq(cmd, S("insertTab")))
        choose(w, p->sel + 1);
    else if (str_eq(cmd, S("moveUp")) || str_eq(cmd, S("insertBacktab")))
        choose(w, p->sel - 1);
    else if (str_eq(cmd, S("pageDown")) || str_eq(cmd, S("scrollPageDown")))
        choose(w, MIN(p->sel + 7, (int)p->list.rows.n - 1));
    else if (str_eq(cmd, S("pageUp")) || str_eq(cmd, S("scrollPageUp")))
        choose(w, MAX(p->sel - 7, 0));
    else if (str_eq(cmd, S("cancelOperation")) || str_eq(cmd, S("cancel"))) {
        if (!palette_go_back(w))
            win_focus(w, FOCUS_PAGE);
    } else
        return false;
    return true;
}

/**
 * Close the tab of the chosen row and stay in the list.
 * @param w (Win*)
 * @return (void)
 */
static void close_row(Win* w) {
    Palette* p   = w->palette;
    const int at = p->sel;
    Tab* t       = tab_with_id(p->list.rows.p[at].id);
    if (!t || t->win != w || !user_close(w, tabs_find(w, t)) || !palette_on(w))
        return;
    palette_fill(w);
    p->sel = CLAMP(at, 0, MAX(0, (int)p->list.rows.n - 1));
    palette_reveal(w);
}

/**
 * Act on the keys that mean something else while the list is not there: the main modifier with
 * Return, Delete, or a digit for a row.
 * @param w (Win*)
 * @param k (const KeyInfo*)
 * @return (bool) false when it is none of them
 */
bool palette_key(Win* w, const KeyInfo* k) {
    const bool held = os_brand.meta_keys ? k->meta && !k->ctrl : k->ctrl && !k->meta;
    if (!palette_on(w) || w->focus != FOCUS_ADDR || !held || k->alt || k->shift)
        return false;
    const Palette* p = w->palette;
    const int n      = (int)p->list.rows.n;
    if (str_eq(k->key, S("Enter")))
        palette_run(w, p->sel, true);
    else if (str_eq(k->key, S("Backspace")) && p->sel < n &&
             p->list.rows.p[p->sel].kind == SEEK_TAB)
        close_row(w);
    else if (k->key.n == 1 && k->key.p[0] >= '1' && k->key.p[0] <= '9')
        palette_run(w, k->key.p[0] - '1', false);
    else
        return false;
    return true;
}

/**
 * Open the list. When it is there already: show what else can be done with the row that was sought
 * or chosen, go back from that, or close the list while nothing was done in it. From the field of
 * Command-T, what was typed comes along.
 * @param w (Win*)
 * @param cmd (int)
 * @return (bool) false when it is another command
 */
bool palette_command(Win* w, int cmd) {
    if (cmd != CMD_BAR || !win_tab(w))
        return false;
    if (w->focus != FOCUS_ADDR || !palette_on(w)) {
        const bool typed = w->focus == FOCUS_ADDR && w->bar == BAR_NEW_TAB;
        palette_open(w, typed ? buf_str(&w->cmd.text) : S(""));
        return true;
    }
    Palette* p         = w->palette;
    const SeekRow* row = p->list.rows.n ? &p->list.rows.p[p->sel] : NULL;
    if (p->way.n && vec_last(&p->way).step == STEP_ACTIONS)
        palette_go_back(w);
    else if ((!w->cmd.text.n && !p->moved) || !row || row->kind == SEEK_ACT ||
             row->kind == SEEK_VALUE || row->kind == SEEK_KEYS)
        win_focus(w, FOCUS_PAGE);
    else if (row->kind == SEEK_STEP)
        run_inside(w, p->sel);
    else
        palette_go_in(w, row->kind == SEEK_SETTING ? STEP_VALUES : STEP_ACTIONS, p->sel);
    return true;
}
