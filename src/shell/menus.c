#include "shell.h"
#include <stdio.h>

/**
 * Show a menu with submenus one after another: an item with more in it opens the next menu in the
 * place of this one.
 * @param w (Win*)
 * @param x (f32)
 * @param y (f32)
 * @param items (const MenuItem*)
 * @param levels (const u8*) of each item, 0 for those in the menu itself; NULL: all are
 * @param n (int)
 * @return (int) the id chosen, 0 for none
 */
int menu_steps(Win* w, f32 x, f32 y, const MenuItem* items, const u8* levels, int n) {
    if (!levels || drive_asks())
        return plat_menu(w, x, y, items, n);
    MenuItem* row = xcalloc((size_t)n + 1, sizeof *row);
    Buf* names    = xcalloc((size_t)n + 1, sizeof *names);
    int from = 0, to = n, chosen = -1;
    while (chosen < 0) {
        const int level = from < n ? levels[from] : 0;
        int* place      = xcalloc((size_t)n + 1, sizeof *place);
        int rows        = 0;
        for (int i = from; i < to; i++) {
            if (levels[i] != level)
                continue;
            row[rows] = items[i];
            if (items[i].title && i + 1 < to && levels[i + 1] > level) {
                names[i].n = 0;
                buf_printf(&names[i], "%s \xE2\x80\xBA", items[i].title);
                buf_putc(&names[i], 0);
                row[rows].title = names[i].p;
            }
            row[rows].id  = items[i].title ? rows + 1 : 0;
            place[rows++] = i;
        }
        const int at = plat_menu(w, x, y, row, rows), i = at > 0 && at <= rows ? place[at - 1] : -1;
        free(place);
        if (i >= 0 && i + 1 < to && levels[i + 1] > level) {
            for (from = i + 1, to = from; to < n && levels[to] > level;)
                to++;
        } else
            chosen = i < 0 ? 0 : items[i].id;
    }
    for (int i = 0; i < n; i++)
        buf_free(&names[i]);
    free(names);
    free(row);
    return chosen;
}

/**
 * Offer what can be done with an address on every system: copy it, or send it by mail.
 * @param w (Win*)
 * @param at (Rect) what it comes from, window points
 * @param url (Str)
 * @param title (Str)
 * @return (void)
 */
void share_steps(Win* w, Rect at, Str url, Str title) {
    enum { COPY = 1, MAIL };

    static const MenuItem items[] = {{.title = "Copy Link", .id = COPY},
                                     {.title = "Send Link by Mail\xE2\x80\xA6", .id = MAIL}};
    if (drive_asks()) {
        printf("share: %.*s \"%.*s\"\n", STR_ARG(url), STR_ARG(title));
        return;
    }
    char* link   = str_dupz(url);
    char* name   = str_dupz(title);
    const int id = plat_menu(w, at.x, at.y + at.h + 2, items, ARRAY_LEN(items));
    if (id == COPY)
        plat_clip_write(str_c(link));
    else if (id == MAIL) {
        Buf to = {0};
        buf_puts(&to, S("mailto:?subject="));
        url_percent_encode(str_c(name), "component", &to);
        buf_puts(&to, S("&body="));
        url_percent_encode(str_c(link), "component", &to);
        buf_putc(&to, 0);
        plat_open_url(to.p);
        buf_free(&to);
    }
    free(link);
    free(name);
}
