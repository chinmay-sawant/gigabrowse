#include "os.h"
#include "pages_priv.h"
#include "release.h"
#include "remove.h"

/**
 * Free a list.
 * @param l (RemoveList*)
 * @return (void)
 */
void remove_list_free(RemoveList* l) {
    for (size_t i = 0; i < l->n; i++)
        free(l->p[i]);
    vec_free(l);
}

/**
 * Append the way to the page, where the browser can remove itself.
 * @param o (Doc*)
 * @return (void)
 */
void remove_setting(Doc* o) {
    if (remove_can() == REMOVE_NOT_HERE)
        return;
    Element* r = add(o->main, T_div, "set");
    say(say(r, T_span, "what", S("Remove this browser")), T_span, "sub",
        S("You choose whether your data stays."));
    link_to(r, "btn alt", S("about:remove"), S("Remove\xE2\x80\xA6"));
}

/**
 * Append a choice with its button.
 * @param o (Doc*)
 * @param title (const char*)
 * @param about (Str)
 * @param value (const char*)
 * @return (void)
 */
static void put_choice(Doc* o, const char* title, Str about, const char* value) {
    Element* r = add(o->main, T_div, "set");
    say(say(r, T_span, "what", str_c(title)), T_span, "sub", about);
    Element* a = act_link(r, "btn alt", "remove", "do", str_c(value), S(""));
    text(a, S("Remove\xE2\x80\xA6"));
    Buf name = {0};
    buf_printf(&name, "%s, %s", tr("Remove this browser"), tr(title));
    el_set(a, ATOM("aria-label"), buf_str(&name));
    buf_free(&name);
}

/**
 * Append the places of what goes when nothing is to stay.
 * @param o (Doc*)
 * @param data (bool)
 * @return (void)
 */
static void put_places(Doc* o, bool data) {
    RemoveList l = {0};
    remove_list(release_info.bundle, os_folder(OS_HOME), data, &l);
    say(o->main, T_h2, NULL, S("What moves to the Trash"));
    for (size_t i = l.n; i-- > 0;) {
        Element* p = add(o->main, T_p, "sub");
        node_append(&add(p, T_code, NULL)->n, text_new(o->d, str_c(l.p[i])));
        if (l.n > 1 && i + 1 == l.n)
            say(o->main, T_p, "sub", S("And only with your data:"));
    }
    remove_list_free(&l);
}

/**
 * Build about:remove, first doing what was pressed.
 * @param name (Str)
 * @param q (const Query*)
 * @param act (bool) the URL is from a page of ours
 * @param o (Doc*)
 * @return (bool) false when it is another page
 */
bool remove_build(Str name, const Query* q, bool act, Doc* o) {
    const RemoveCan can = remove_can();
    if (!str_eq(name, S("remove")) || can == REMOVE_NOT_HERE)
        return false;
    const Str what = act ? query_get(q, "do") : S("");
    if (str_eq(what, S("keep")) || str_eq(what, S("all")))
        remove_ask(str_eq(what, S("all")));
    const char* dir  = app_home()->prof.dir;
    const bool usual = dir && !strcmp(dir, os_folder(OS_DATA));
    Element* m       = page_head(o, S("Remove this browser"));
    say(m, T_h1, NULL, S("Remove this browser"));
    if (can == REMOVE_BY_HAND) {
        say(m, T_p, NULL,
            S("You do not have the right to move the application. Somebody who manages this Mac "
              "can drag it from the Applications folder to the Trash."));
        return true;
    }
    say(m, T_p, "dim",
        S("It closes and moves to the Trash, from where you can put it back. You are asked once "
          "more before anything happens."));
    put_choice(o, "Keep my data",
               S("Bookmarks, history, passwords and settings stay on this Mac and are there again "
                 "when you install the browser anew."),
               "keep");
    if (usual)
        put_choice(o, "Delete my data too",
                   S("Bookmarks, history, cookies and settings move to the Trash as well. Saved "
                     "passwords, cards and passkeys are deleted for good. Files that you have "
                     "downloaded stay."),
                   "all");
    else
        say(m, T_p, "sub",
            S("Your data lies in a folder that was chosen when the browser was started. It stays "
              "there."));
    put_places(o, usual);
    return true;
}
