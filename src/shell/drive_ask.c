#include "shell.h"
#include <stdio.h>

typedef struct Question {
    const char* kind;
    char *text, *value;
    const char* titles[3];
    const MenuItem* items;
    int nitems;
    bool done, muted;
    int answer;
} Question;

static Question* asked;

/**
 * Tell whether questions go to the script instead of the screen.
 * @return (bool)
 */
bool drive_asks(void) { return drive_file && getenv("DRIVE_HIDDEN"); }

/**
 * Tell whether a question has its answer but whoever asked has not gone on: the next line waits.
 * @return (bool)
 */
bool drive_ask_closing(void) { return asked && asked->done; }

/**
 * Wait for the answer of the script. Pages stand still meanwhile, as they do behind a real dialog.
 * @param q (Question*)
 * @return (void)
 */
static void wait_answer(Question* q) {
    KEEP_APP;
    Question* outer = asked;
    asked           = q;
    app.in_page++;
    while (!q->done && strcmp(drive_file, DRIVE_NOBODY)) {
        plat_turn();
        drive_step();
    }
    app_enter(kept_app);
    app.in_page--;
    asked = outer;
    free(q->text);
    plat_wake();
}

/**
 * Ask what plat_dialog asks.
 * @param kind (int) as for plat_dialog
 * @param msg (Str)
 * @param deflt (Str)
 * @param out (Buf*)
 * @param suppress (bool*)
 * @return (int)
 */
int drive_dialog(int kind, Str msg, Str deflt, Buf* out, bool* suppress) {
    static const char* const kinds[] = {"alert",     "confirm", "prompt",  "leave",   "login",
                                        "downloads", "delete",  "outside", "cookies", "plain",
                                        "card",      "move",    "remove"};

    Question q = {.kind   = kinds[kind],
                  .text   = str_dupz(msg),
                  .value  = str_dupz(kind == 4 ? S("") : deflt),
                  .titles = {dialog_title(kind, true), dialog_title(kind, false)}};
    char* more = kind == 4 && deflt.n ? str_dupz(deflt) : NULL;
    if (!kind)
        q.titles[1] = NULL;
    q.titles[2] = more;
    wait_answer(&q);
    free(more);
    if (q.answer == 1 && (kind == 2 || kind == 4) && out)
        buf_puts(out, str_c(q.value));
    if (suppress)
        *suppress = q.muted;
    free(q.value);
    return q.answer;
}

/**
 * Ask for files as the panels of the system do.
 * @param save (bool)
 * @param name (const char*) the name proposed for a file to save
 * @param each (void (*)(void* ud, Str path)) called with every path
 * @param ud (void*)
 * @return (int) how many were chosen
 */
int drive_panel(bool save, const char* name, void (*each)(void* ud, Str path), void* ud) {
    Question q = {.kind   = save ? "save" : "open",
                  .text   = str_dupz(str_c(name)),
                  .value  = str_dupz(S("")),
                  .titles = {save ? "Save" : "Open", "Cancel"}};
    int n      = 0;
    wait_answer(&q);
    for (char* at = q.value; q.answer && *at;) {
        size_t len = strcspn(at, "\n");
        each(ud, str_n(at, len));
        n++;
        at += len + (at[len] == '\n');
    }
    free(q.value);
    return n;
}

/**
 * Offer a menu.
 * @param items (const MenuItem*)
 * @param n (int)
 * @return (int) the id of the chosen item, or 0
 */
int drive_menu(const MenuItem* items, int n) {
    Question q = {.kind = "menu", .items = items, .nitems = n};
    wait_answer(&q);
    return q.answer;
}

/**
 * Print the open question for "state".
 * @return (void)
 */
void drive_ask_state(void) {
    if (asked)
        printf("ask %s \"%s\" value=\"%s\"\n", asked->kind, asked->text ? asked->text : "",
               asked->value ? asked->value : "");
}

/**
 * Choose an item of the open menu, or list all items and close it.
 * @param title (const char*) NULL: list
 * @return (void)
 */
static void answer_menu(const char* title) {
    for (int i = 0; i < asked->nitems; i++) {
        const MenuItem* it = &asked->items[i];
        if (!title)
            printf("  item %s%s%s\n", it->title ? it->title : "--", it->disabled ? " (off)" : "",
                   it->checked ? " (on)" : "");
        else if (it->title && !it->disabled && !strcmp(it->title, title))
            asked->answer = it->id;
    }
    if (title && !asked->answer)
        printf("pick: no %s\n", title);
    asked->done = true;
}

/**
 * Put text in the field of the open dialog, or add a path to those of a file panel.
 * @param text (const char*)
 * @return (void)
 */
static void answer_field(const char* text) {
    Buf b = {0};
    if (*asked->value && (!strcmp(asked->kind, "open") || !strcmp(asked->kind, "login")))
        buf_printf(&b, "%s\n", asked->value);
    buf_printf(&b, "%s", text);
    buf_putc(&b, 0);
    free(asked->value);
    asked->value = b.p;
}

/**
 * Run a line of the script that answers a question.
 * @param verb (const char*) "button", "field", "mute", "pick" or "unmenu"; false for others
 * @param arg (const char*)
 * @return (bool)
 */
bool drive_answer(const char* verb, const char* arg) {
    bool pick = !strcmp(verb, "pick"), menu = pick || !strcmp(verb, "unmenu"),
         button = !strcmp(verb, "button"), field = !strcmp(verb, "field"),
         mute = !strcmp(verb, "mute");
    if (!menu && !button && !field && !mute)
        return false;
    if (!asked || menu != (asked->items != NULL)) {
        printf("%s: nothing asked\n", verb);
        return true;
    }
    if (menu)
        answer_menu(pick ? arg : NULL);
    else if (field)
        answer_field(arg);
    else if (mute)
        asked->muted = true;
    else {
        for (int i = 0; i < 3; i++)
            if (asked->titles[i] && !strcmp(asked->titles[i], arg)) {
                asked->answer = i == 2 ? DIALOG_OTHER : i == 0;
                asked->done   = true;
            }
        if (!asked->done)
            printf("button: no %s\n", arg);
    }
    return true;
}
