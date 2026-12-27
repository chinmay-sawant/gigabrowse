#include "os.h"
#include "pages_priv.h"
#include "palette.h"
#include "window_priv.h"
#include <stdio.h>

static struct {
    int cmd;
    int tab;
    KeyCombo k;
    char* why;
} ear;

static char* news;
static int about;

/**
 * Stop listening.
 * @return (void)
 */
static void stop(void) {
    free(ear.why);
    memset(&ear, 0, sizeof ear);
}

/**
 * Set what the row that listens says.
 * @param b (Buf*) freed
 * @return (void)
 */
static void explain(Buf* b) {
    free(ear.why);
    ear.why = str_dupz(buf_str(b));
    buf_free(b);
    if (app_front())
        access_say(app_front(), "%s", ear.why);
}

/**
 * Append the shortcuts of a command to a row, as a button that asks for another one.
 * @param does (Element*)
 * @param r (const KeyRow*)
 * @return (void)
 */
static void put_keys(Element* does, const KeyRow* r) {
    bool here  = ear.cmd == r->cmd;
    Element* b = put_button(does,
                            here          ? "keys on"
                            : r->k[0].key ? "keys"
                                          : "keys none",
                            here && ear.k.key ? "use" : "set", "");
    Buf label  = {0};
    buf_printf(&label, "%s, ", keys_title(r));
    if (here && !ear.k.key)
        text(b, S("Press keys"));
    else if (here) {
        Buf heard = {0};
        combo_glyphs(ear.k, &heard);
        text(b, buf_str(&heard));
        buf_free(&heard);
        combo_spell(ear.k, &label);
    } else if (!r->k[0].key)
        text(b, S("Add"));
    for (int i = 0; i < 2 && !here; i++) {
        Buf two = {0};
        combo_glyphs(r->k[i], &two);
        if (two.n)
            say(b, T_kbd, NULL, buf_str(&two));
        buf_free(&two);
        buf_puts(&label, i && r->k[i].key ? tr_text(S(" or ")) : S(""));
        combo_spell(r->k[i], &label);
    }
    if (here)
        buf_puts(&label, ear.k.key ? tr_text(S(". Use it here")) : tr_text(S("waiting for keys")));
    else
        buf_puts(&label, r->k[0].key ? tr_text(S(". Change shortcut"))
                                     : tr_text(S("no shortcut. Add one")));
    el_set(b, ATOM("aria-label"), buf_str(&label));
    buf_free(&label);
}

/**
 * Append the row of a command.
 * @param l (Library*)
 * @param block (Element*)
 * @param r (const KeyRow*)
 * @return (void)
 */
static void put_command(Library* l, Element* block, const KeyRow* r) {
    bool here    = ear.cmd == r->cmd;
    Element* row = add(block, T_div, here ? "row here" : "row");
    set_data(row, "data-i", "%d", r->cmd);
    el_set(row, ATOM("data-path"), str_c(r->id));
    Element* t = add(row, T_div, "t");
    say_marked(put_button(t, "name", here && ear.k.key ? "use" : "set", ""), &l->words,
               str_c(keys_title(r)));
    if (here)
        el_set(say(t, T_span, "where", str_c(ear.why ? ear.why : "")), A_role, S("status"));
    Element* does = add(row, T_div, "does");
    if (here && ear.k.key)
        put_button(does, "flat strong", "use", "Use It Here");
    if (here)
        put_button(does, "flat", "cancel", "Cancel");
    else if (r->own)
        put_button(does, "flat quiet", "reset", "Back to Default");
    if (!here && r->k[0].key)
        put_cross(does, "none", "Remove this shortcut");
    put_keys(does, r);
}

/**
 * Append the choice between the sets, and the button that forgets all changes.
 * @param l (Library*)
 * @return (void)
 */
static void put_tools(Library* l) {
    const Settings* s = &app.prof.set;
    while (l->tools->n.first)
        node_remove(l->tools->n.first);
    if (s->key_choices.n)
        put_button(l->tools, "flat", "all", "Reset All");
    Element* seg = add(l->tools, T_div, "seg");
    el_set(seg, A_role, S("group"));
    el_set(seg, ATOM("aria-label"), tr_text(S("Set of shortcuts")));
    for (int i = 0; i < KEYS__N; i++) {
        const char* name = i == KEYS_SIDEBAR ? "Sidebar Keys" : "Standard";
        if (s->keys == i)
            el_set(say(seg, T_b, NULL, str_c(name)), ATOM("aria-label"),
                   tr_text(i == KEYS_SIDEBAR ? S("Sidebar Keys, on") : S("Standard, on")));
        else
            put_button(seg, NULL, i == KEYS_SIDEBAR ? "arc" : "standard", name);
    }
}

/**
 * Tell whether a command is one that was searched for: by its title or a part of its shortcuts, or
 * by a whole shortcut as people type it, such as "cmd shift t".
 * @param l (Library*)
 * @param r (const KeyRow*)
 * @return (bool)
 */
static bool is_sought(Library* l, const KeyRow* r) {
    Buf b = {0}, typed = {0};
    KeyCombo k;
    Str s = str_trim(buf_str(&l->words.text));
    for (size_t i = 0; i < s.n && s.n < 80; i++)
        if (s.p[i] != ' ')
            buf_putc(&typed, s.p[i]);
        else if (typed.n && typed.p[typed.n - 1] != '+')
            buf_putc(&typed, '+');
    bool fits =
        combo_parse(buf_str(&typed), &k) && ((r->k[0].key == k.key && r->k[0].mods == k.mods) ||
                                             (r->k[1].key == k.key && r->k[1].mods == k.mods));
    for (int i = 0; i < 2 && !fits; i++) {
        combo_spell(r->k[i], &b);
        buf_putc(&b, ' ');
        combo_glyphs(r->k[i], &b);
        buf_putc(&b, ' ');
    }
    buf_puts(&b, str_c(r->title));
    fits = fits || words_score(&l->words, str_c(keys_title(r)), buf_str(&b)) > 0;
    buf_free(&b);
    buf_free(&typed);
    return fits;
}

/**
 * Make all rows anew.
 * @param l (Library*)
 * @return (void)
 */
static void fill(Library* l) {
    int n, found = 0;
    const KeyRow* r  = keys_list(&n);
    const char* last = NULL;
    Element* block   = NULL;
    library_empty(l);
    put_tools(l);
    for (int i = 0; i < n; i++) {
        if (r[i].cmd != ear.cmd && !is_sought(l, &r[i]))
            continue;
        if (r[i].group != last) {
            block = add(l->list, T_section, NULL);
            say(add(block, T_div, "day"), T_h2, NULL, str_c(r[i].group));
            last = r[i].group;
        }
        put_command(l, block, &r[i]);
        found++;
    }
    if (!found)
        say(l->list, T_p, "dim after", S("No command matches."));
}

/**
 * Build about:shortcuts.
 * @param query (Str)
 * @param o (Doc*)
 * @return (void)
 */
void page_shortcuts(Str query, Doc* o) {
    Library l;
    stop();
    library_build(o, S("Shortcuts"), "Search commands or keys", query, &l);
    fill(&l);
    library_free(&l);
    library_listen(o->page, LIB_KEYS);
}

/**
 * Bring the page up to date, with a message about what was done.
 * @param p (Page*)
 * @return (void)
 */
void shortcuts_refresh(Page* p) {
    Library l;
    if (library_of(p, &l)) {
        const KeyRow* r = news ? keys_row(about) : NULL;
        library_refill(&l, fill);
        if (news)
            library_say(&l, true, "", str_c(r ? keys_title(r) : ""), news);
        free(news);
        news = NULL;
    }
    library_free(&l);
}

/**
 * Append what a command has now to a message.
 * @param cmd (int)
 * @param again (bool) it had that before
 * @param out (Buf*)
 * @return (void)
 */
void keys_said(int cmd, bool again, Buf* out) {
    const char* keys = command_keys(cmd);
    if (*keys)
        buf_printf(out, again ? tr(" is %s again") : tr(" is %s now"), keys);
    else
        buf_puts(out, tr_text(S(" has no shortcut now")));
}

/**
 * Give a command a shortcut and tell what that means for the one that had it.
 * @param cmd (int)
 * @param k (KeyCombo) key 0 for none
 * @param out (Buf*) goes on after the title of the command
 * @return (void)
 */
void keys_give(int cmd, KeyCombo k, Buf* out) {
    int had = k.key ? keys_owner(k) : 0;
    keys_choose(cmd, k);
    keys_said(cmd, false, out);
    buf_putc(out, '.');
    const KeyRow* other = had && had != cmd ? keys_row(had) : NULL;
    if (other) {
        buf_printf(out, " \xE2\x80\x9C%s\xE2\x80\x9D", keys_title(other));
        keys_said(had, true, out);
        buf_putc(out, '.');
    }
}

/**
 * Give the command of the row that listens a shortcut, and stop listening.
 * @param cmd (int)
 * @param k (KeyCombo) key 0 for none
 * @return (void)
 */
static void choose(int cmd, KeyCombo k) {
    Buf b = {0};
    keys_give(cmd, k, &b);
    free(news);
    news  = str_dupz(buf_str(&b));
    about = cmd;
    buf_free(&b);
    stop();
}

/**
 * Begin to listen for the shortcut of a command.
 * @param p (const Page*) that asked
 * @param cmd (int)
 * @return (void)
 */
static void listen_for(const Page* p, int cmd) {
    Win* w = app_front();
    Tab* t = w ? win_tab(w) : NULL;
    if (!t || t->page != p)
        return;
    stop();
    ear.cmd = cmd;
    ear.tab = t->id;
    Buf b   = {0};
    buf_puts(&b, tr_text(S(
                     "Hold \xE2\x8C\x98 or \xE2\x8C\x83 and press a key. Esc cancels, \xE2\x8C\xAB "
                     "removes the shortcut.")));
    explain(&b);
}

/**
 * Tell whether the next keys are for the page of shortcuts. It stops listening when the user has
 * gone elsewhere.
 * @param w (Win*)
 * @return (bool)
 */
bool keys_listening(Win* w) {
    if (palette_listens(w))
        return true;
    if (!ear.cmd)
        return false;
    const Tab* t = win_tab(w);
    if (t && t->id == ear.tab && w->focus == FOCUS_PAGE && !t->reader &&
        str_starts(str_c(t->url), S("about:shortcuts")))
        return true;
    stop();
    pages_touch(LIB_KEYS);
    return false;
}

/**
 * Say why a combination needs a second thought.
 * @param k (KeyCombo)
 * @param had (int) the command that has it, or 0
 * @param b (Buf*) stays empty when there is nothing to say
 * @return (void)
 */
static void put_doubts(KeyCombo k, int had, Buf* b) {
    Buf keys            = {0};
    const KeyRow* other = had ? keys_row(had) : NULL;
    const char* does    = keys_wanted(k);
    combo_glyphs(k, &keys);
    if (other)
        buf_printf(b, tr(STR_FMT " is \xE2\x80\x9C%s\xE2\x80\x9D now. "), STR_ARG(buf_str(&keys)),
                   keys_title(other));
    if (plat_keys_taken(k))
        buf_printf(b, tr("%s uses " STR_FMT " itself, so it may never arrive here. "),
                   os_brand.hint, STR_ARG(buf_str(&keys)));
    if (does)
        buf_printf(b, tr("In pages and text fields, " STR_FMT " is there to %s. "),
                   STR_ARG(buf_str(&keys)), does);
    if (b->n)
        buf_puts(b, tr_text(S("Press Return to use it here, or other keys.")));
    buf_free(&keys);
}

/**
 * Judge keys that were pressed to be the shortcut of a command.
 * @param cmd (int)
 * @param p (const KeyPress*)
 * @param k (KeyCombo*)
 * @param why (Buf*) gets what is to be said about them
 * @return (KeyVerdict)
 */
KeyVerdict keys_judge(int cmd, const KeyPress* p, KeyCombo* k, Buf* why) {
    *k               = combo_of(p);
    const char* hold = keys_fixed(*k);
    if (!p->mods && k->key == KEY_ESC)
        return HEARD_STOP;
    if (!p->mods && (k->key == KEY_BACK || k->key == KEY_DELETE))
        return HEARD_NONE;
    if (hold) {
        combo_glyphs(*k, why);
        buf_printf(why, tr(" is always \xE2\x80\x9C%s\xE2\x80\x9D. Press other keys."), hold);
        return HEARD_NOT;
    }
    if (!combo_fits(*k)) {
        buf_puts(why,
                 tr_text(S("That would run while you type. Hold \xE2\x8C\x98 or \xE2\x8C\x83 too, "
                           "or press a key from F1 to F20.")));
        return HEARD_NOT;
    }
    int had = keys_command(p);
    put_doubts(*k, had == cmd ? 0 : had, why);
    return why->n ? HEARD_DOUBTS : HEARD_FINE;
}

/**
 * Take the keys that were pressed for the command that is being changed. While there is a question
 * about some, keys that could be none are for the buttons that answer it.
 * @param p (const KeyPress*)
 * @return (bool) false when the page shall have the key
 */
bool keys_hear(const KeyPress* p) {
    KeyCombo k;
    Buf b = {0};
    if (app_front() && palette_listens(app_front()))
        return palette_hear(app_front(), p);
    const KeyVerdict heard = keys_judge(ear.cmd, p, &k, &b);
    if (ear.k.key && heard != HEARD_STOP && !keys_fixed(k) && !combo_fits(k)) {
        buf_free(&b);
        return false;
    }
    pages_touch(LIB_KEYS);
    ear.k = heard == HEARD_DOUBTS ? k : (KeyCombo){0};
    if (heard == HEARD_STOP)
        stop();
    else if (heard == HEARD_NONE)
        choose(ear.cmd, (KeyCombo){0});
    else if (heard == HEARD_FINE)
        choose(ear.cmd, k);
    else {
        explain(&b);
        return true;
    }
    buf_free(&b);
    return true;
}

/**
 * Do what a button of the page says.
 * @param ev (const LiveEvent*)
 * @return (void)
 */
static void act(const LiveEvent* ev) {
    Element* row = row_of(ev->button);
    int cmd      = row ? (int)num_data(row, "data-i") : 0;
    KeyCombo k   = ear.k;
    about        = 0;
    if (cmd && str_eq(ev->act, S("set"))) {
        listen_for(ev->page, cmd);
        return;
    }
    if (cmd && cmd == ear.cmd && k.key && str_eq(ev->act, S("use"))) {
        choose(cmd, k);
        return;
    }
    stop();
    const char* done = NULL;
    if (cmd && str_eq(ev->act, S("none")))
        choose(cmd, (KeyCombo){0});
    else if (cmd && str_eq(ev->act, S("reset"))) {
        keys_reset(cmd);
        Buf b = {0};
        keys_said(cmd, true, &b);
        buf_puts(&b, *command_keys(cmd) ? S(".") : S(""));
        free(news);
        news  = str_dupz(buf_str(&b));
        about = cmd;
        buf_free(&b);
    } else if (str_eq(ev->act, S("all"))) {
        keys_reset_all();
        done = "All commands have their default shortcuts again.";
    } else if (str_eq(ev->act, S("arc"))) {
        keys_use(KEYS_SIDEBAR);
        done = "Shortcuts for the sidebar.";
    } else if (str_eq(ev->act, S("standard"))) {
        keys_use(KEYS_OWN);
        done = "Standard shortcuts.";
    }
    if (done) {
        free(news);
        news = str_dupz(str_c(done));
    }
}

/**
 * Handle an event in about:shortcuts.
 * @param ev (const LiveEvent*)
 * @return (bool) true: the page has dealt with it
 */
bool shortcuts_event(const LiveEvent* ev) {
    if (library_event(ev))
        return true;
    Library l;
    if (!library_of(ev->page, &l))
        return false;
    bool click = str_eq(ev->type, S("click")), done = click && ev->act.n;
    if (done && str_eq(ev->act, S("undo"))) {
        stop();
        keys_undo();
        library_quiet(&l);
        library_refill(&l, fill);
    } else if (done) {
        act(ev);
        shortcuts_refresh(ev->page);
    } else if ((click && ear.cmd) || (str_eq(ev->type, S("input")) && ev->target == l.search)) {
        stop();
        fill(&l);
    }
    library_free(&l);
    return done;
}
