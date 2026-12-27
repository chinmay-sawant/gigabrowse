#include "kit.h"
#include "pages_priv.h"

#define TAG_ICON 15.f
#define TAG_GAP 6.f
#define STRIP 24.f

static const TextStyle T_TAG = {12, 600, false};

/**
 * Return the colors of a private window, to be fitted: violet, and dark in both schemes.
 * @param dark (bool)
 * @param active (bool)
 * @param accent (Color)
 * @return (Theme)
 */
Theme private_palette(bool dark, bool active, Color accent) {
    const Color white = {1, 1, 1, 1}, black = {0, 0, 0, 1};
    Theme t     = ui_palette(true, active, accent);
    t.bg        = col_hex(dark ? (active ? 0x33265a : 0x382d5a) : (active ? 0x4f3f80 : 0x5d4d8c));
    t.tab       = color_over(t.bg, col_a(white, .17f));
    t.field     = color_over(t.bg, col_a(black, .42f));
    t.field_hot = color_over(t.bg, col_a(black, .52f));
    t.line      = color_over(t.bg, col_a(black, .4f));
    return t;
}

/**
 * Return the width of the icon and the word.
 * @return (f32)
 */
static f32 tag_width(void) { return TAG_ICON + TAG_GAP + ceilf(ui_text_w(S("Private"), T_TAG)); }

/**
 * Return the height above a page beside no sidebar: in private windows there is room for the word.
 * @param w (const Win*)
 * @return (f32)
 */
f32 private_top(const Win* w) { return app.prof.incognito && !side_docked(w) ? STRIP : PAGE_GAP; }

/**
 * Take the room for the word from a row of the sidebar.
 * @param g (Geom*)
 * @param y (f32) of the row; the next one is below it
 * @return (f32) y of the next row
 */
f32 private_row(Geom* g, f32 y) {
    if (!app.prof.incognito)
        return y;
    g->private_tag = (Rect){g->side.x + 17, y, g->side.w - 34, 24};
    return y + 28;
}

/**
 * Take the room for the word from the right end of the toolbar.
 * @param g (Geom*)
 * @param right (f32) end of the bar
 * @param y (f32)
 * @return (f32) the new end
 */
f32 private_chip(Geom* g, f32 right, f32 y) {
    if (!app.prof.incognito)
        return right;
    f32 wide       = tag_width();
    g->private_tag = (Rect){right - wide - 2, y, wide, 30};
    return right - wide - 14;
}

/**
 * Draw the icon and the word.
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @param r (Rect) they begin at its left
 * @return (void)
 */
static void paint_tag(Canvas* c, const Theme* t, Rect r) {
    ui_icon(c, IC_MASK, r.x + TAG_ICON / 2, r.y + r.h / 2, TAG_ICON, t->text);
    f32 x = TAG_ICON + TAG_GAP;
    ui_text(c, (Rect){r.x + x, r.y, MAX(0, r.w - x) + 2, r.h}, S("Private"), T_TAG, t->text,
            TX_FADE);
}

/**
 * Say on the sidebar or the toolbar that the window is private.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @return (void)
 */
void private_paint(Win* w, Canvas* c, const Theme* t) {
    if (!rect_empty(w->g.private_tag))
        paint_tag(c, t, w->g.private_tag);
}

/**
 * Say so above the page while the sidebar is hidden.
 * @param w (Win*)
 * @param c (Canvas*)
 * @return (void)
 */
void private_paint_top(Win* w, Canvas* c) {
    if (!app.prof.incognito || !app.prof.set.sidebar || side_docked(w) || w->bare.on)
        return;
    Theme t  = chrome_theme(w);
    f32 wide = tag_width();
    paint_tag(c, &t, (Rect){roundf((w->w - wide) / 2), 0, wide, STRIP});
}

/**
 * Append a point: what it is about, and what there is to say.
 * @param list (Element*)
 * @param what (const char*)
 * @param rest (const char*)
 * @return (void)
 */
static void point(Element* list, const char* what, const char* rest) {
    Element* li = add(list, T_li, NULL);
    say(li, T_b, NULL, str_c(what));
    text(li, str_c(rest));
}

/**
 * Append what the start page of a private window says: what is not kept, and what is not hidden.
 * The rules for it are in start.c.
 * @param m (Element*)
 * @return (void)
 */
void private_points(Element* m) {
    m             = add(m, T_div, "private");
    Element* head = add(m, T_h1, NULL);
    glyph(head, IC_MASK, 26);
    text(head, S("Private Window"));
    say(m, T_p, "dim",
        S("Private windows share only settings, bookmarks, saved passwords and passkeys with your "
          "other windows. When the last one closes, everything in them is gone."));
    say(m, T_h2, NULL, S("Not kept"));
    Element* l = add(m, T_ul, NULL);
    point(l, "What you visit: ", "no history, no suggestions from it, no closed tabs to reopen");
    point(l, "What sites store: ", "cookies, sign-ins, permissions and cached files");
    point(l, "What you type: ", "no new password is saved, but saved ones can be filled in");
    point(l, "What you download: ", "the list of files, but not the files themselves");
    say(m, T_h2, NULL, S("Not hidden"));
    l = add(m, T_ul, NULL);
    point(l, "Your IP address: ", "sites see it, and roughly where you are, as in any window");
    point(l, "Your traffic: ",
          "your internet provider, and whoever runs the network you are on, can see which sites "
          "you connect to");
    point(l, "Who you are, ", "once you sign in to a site");
    point(l, "Files you download, bookmarks you add and passkeys you make: ",
          "they stay on this computer");
}
