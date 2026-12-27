#include "os.h"
#include "palette.h"
#include "window_priv.h"
#include <stdio.h>

enum { KEYS_CHANGE, KEYS_USE, KEYS_NONE, KEYS_RESET, KEYS_ALL };

/**
 * Tell whether the next keys are for the command in the list.
 * @param w (const Win*)
 * @return (bool)
 */
bool palette_listens(const Win* w) {
    return palette_on(w) && w->focus == FOCUS_ADDR && w->palette->way.n &&
           vec_last(&w->palette->way).step == STEP_KEYS;
}

/**
 * List a thing to do with the shortcut of a command.
 * @param q (Seek*) or NULL while the list listens
 * @param l (SeekList*)
 * @param r (SeekRow) with an English title
 * @return (void)
 */
static void put(Seek* q, SeekList* l, SeekRow r) {
    r.kind  = SEEK_KEYS;
    r.score = q ? MAX(seek_fit(q, tr_text(str_c(r.title)), S("")),
                      seek_fit(q, str_c(r.title), S("keys, hotkey, rebind")))
                : 1;
    r.title = tr(r.title);
    seek_add(l, r);
}

/**
 * List what can be done about the shortcut of a command. Only macOS lets it be changed so far.
 * @param cmd (int)
 * @param q (Seek*)
 * @param l (SeekList*)
 * @return (void)
 */
void keys_actions(int cmd, Seek* q, SeekList* l) {
    const KeyRow* r = keys_row(cmd);
    if (!r || !os_brand.meta_keys)
        return;
    put(q, l,
        (SeekRow){.icon  = IC_KEYBOARD,
                  .id    = KEYS_CHANGE,
                  .value = cmd,
                  .more  = true,
                  .title = r->k[0].key ? "Change Shortcut" : "Add Shortcut",
                  .says  = r->keys});
    if (r->k[0].key)
        put(q, l,
            (SeekRow){.icon = IC_CLOSE, .id = KEYS_NONE, .value = cmd, .title = "Remove Shortcut"});
    if (r->own)
        put(q, l,
            (SeekRow){.icon  = IC_UNDO,
                      .id    = KEYS_RESET,
                      .value = cmd,
                      .title = "Back to Default Shortcut"});
    put(q, l, (SeekRow){.icon = IC_MENU, .id = KEYS_ALL, .value = cmd, .title = "All Shortcuts"});
}

/**
 * List what can be chosen while the list waits for keys.
 * @param w (Win*)
 * @param l (SeekList*)
 * @return (void)
 */
void keys_fill(Win* w, SeekList* l) {
    const Palette* p = w->palette;
    const int cmd    = vec_last(&p->way).on.value;
    const KeyRow* r  = keys_row(cmd);
    Buf b            = {0};
    if (p->heard.key) {
        combo_glyphs(p->heard, &b);
        buf_putc(&b, 0);
        put(NULL, l,
            (SeekRow){.icon  = IC_CHECK,
                      .id    = KEYS_USE,
                      .value = cmd,
                      .title = "Use It Here",
                      .says  = b.p});
        buf_free(&b);
    }
    if (r && r->k[0].key)
        put(NULL, l,
            (SeekRow){.icon  = IC_CLOSE,
                      .id    = KEYS_NONE,
                      .value = cmd,
                      .title = "Remove Shortcut",
                      .says  = r->keys});
    if (r && r->own)
        put(NULL, l,
            (SeekRow){.icon  = IC_UNDO,
                      .id    = KEYS_RESET,
                      .value = cmd,
                      .title = "Back to Default Shortcut"});
    for (size_t i = 0; i < l->rows.n; i++)
        l->rows.p[i].head = "Shortcuts";
}

/**
 * Say something below the rows, and to screen readers.
 * @param w (Win*)
 * @param why (Str) empty for nothing
 * @return (void)
 */
static void explain(Win* w, Str why) {
    free(w->palette->why);
    w->palette->why = why.n ? str_dupz(why) : NULL;
    if (why.n)
        access_say(w, "%s", w->palette->why);
}

/**
 * Take back the last change, for the button of the message.
 * @param w (Win*)
 * @return (void)
 */
static void undo(Win* w) { keys_undo(); }

/**
 * Go back to the list the command was chosen in, and say what has changed.
 * @param w (Win*)
 * @param cmd (int)
 * @param news (Buf*) goes on after the title of the command; freed
 * @return (void)
 */
static void done(Win* w, int cmd, Buf* news) {
    const KeyRow* r = keys_row(cmd);
    Buf b           = {0};
    explain(w, S(""));
    w->palette->heard = (KeyCombo){0};
    while (w->palette->way.n && (vec_last(&w->palette->way).step == STEP_KEYS ||
                                 vec_last(&w->palette->way).step == STEP_ACTIONS))
        palette_go_back(w);
    buf_puts(&b, str_c(r ? keys_title(r) : ""));
    buf_puts(&b, buf_str(news));
    buf_putc(&b, 0);
    win_toast_call(w, b.p, "Undo", undo);
    buf_free(&b);
    buf_free(news);
}

/**
 * Wait for the keys of the command whose row was chosen.
 * @param w (Win*)
 * @param row (int)
 * @return (void)
 */
void palette_listen(Win* w, int row) {
    w->palette->heard = (KeyCombo){0};
    palette_go_in(w, STEP_KEYS, row);
    explain(
        w, tr_text(S("Hold \xE2\x8C\x98 or \xE2\x8C\x83 and press a key. Esc cancels, \xE2\x8C\xAB "
                     "removes the shortcut.")));
}

/**
 * Do what a row about a shortcut says.
 * @param w (Win*)
 * @param r (const SeekRow*) of the list
 * @return (bool) false: the list closes first
 */
bool keys_run(Win* w, const SeekRow* r) {
    const int cmd    = r->value;
    const KeyCombo k = w->palette->heard;
    Buf news         = {0};
    switch (r->id) {
    case KEYS_CHANGE:
        palette_listen(w, (int)(r - w->palette->list.rows.p));
        return true;
    case KEYS_USE:
        keys_give(cmd, k, &news);
        break;
    case KEYS_NONE:
        keys_give(cmd, (KeyCombo){0}, &news);
        break;
    case KEYS_RESET:
        keys_reset(cmd);
        keys_said(cmd, true, &news);
        break;
    default:
        return false;
    }
    done(w, cmd, &news);
    return true;
}

/**
 * Take the keys that were pressed. While there is a question about some, those that could be none
 * are for the list, whose first row answers it.
 * @param w (Win*) that listens
 * @param p (const KeyPress*)
 * @return (bool) false when the list shall have the key
 */
bool palette_hear(Win* w, const KeyPress* p) {
    const int cmd = vec_last(&w->palette->way).on.value;
    KeyCombo k;
    Buf why = {0}, news = {0};
    const bool arrow =
        !p->mods && (p->place == KEY_UP || p->place == KEY_DOWN || p->place == KEY_RETURN);
    if (arrow && w->palette->list.rows.n && (w->palette->heard.key || p->place != KEY_RETURN))
        return false;
    switch (keys_judge(cmd, p, &k, &why)) {
    case HEARD_STOP:
        explain(w, S(""));
        w->palette->heard = (KeyCombo){0};
        palette_go_back(w);
        break;
    case HEARD_NONE:
        keys_give(cmd, (KeyCombo){0}, &news);
        done(w, cmd, &news);
        break;
    case HEARD_FINE:
        keys_give(cmd, k, &news);
        done(w, cmd, &news);
        break;
    case HEARD_DOUBTS:
        w->palette->heard = k;
        explain(w, buf_str(&why));
        palette_fill(w);
        break;
    default:
        w->palette->heard = (KeyCombo){0};
        explain(w, buf_str(&why));
        palette_fill(w);
        break;
    }
    buf_free(&why);
    return true;
}
