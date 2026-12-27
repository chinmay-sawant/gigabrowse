#ifndef FAKE_EXT_H
#define FAKE_EXT_H
#include "../../src/shell/kit.h"
#include "../../src/shell/pages_priv.h"
#ifndef TEST_HAS_SHEETS
#undef SEL
#undef M
#endif

/**
 * Load no extensions.
 * @return (void)
 */
void ext_init(void) {}

/**
 * Do as a browser without extensions does.
 * @return (bool)
 */
bool ext_decides(void) { return false; }

/**
 * Free no extensions.
 * @return (void)
 */
void ext_free(void) {}

/**
 * Have nothing to do.
 * @param now (f64)
 * @param budget (f64)
 * @return (f64)
 */
f64 ext_pump(f64 now, f64 budget) {
    UNUSED(now);
    UNUSED(budget);
    return INFINITY;
}

/**
 * Close no page of a button.
 * @param w (Win*)
 * @return (bool)
 */
bool ext_popup_close(Win* w) {
    UNUSED(w);
    return false;
}

/**
 * Press no button.
 * @param w (Win*)
 * @param i (int)
 * @return (void)
 */
void ext_button_press(Win* w, int i) {
    UNUSED(w);
    UNUSED(i);
}

/**
 * Show no menu.
 * @param w (Win*)
 * @param i (int)
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
void ext_button_menu(Win* w, int i, f32 x, f32 y) {
    UNUSED(w);
    UNUSED(i);
    UNUSED(x);
    UNUSED(y);
}

/**
 * Name no button.
 * @param w (Win*)
 * @param i (int)
 * @param b (Buf*)
 * @return (void)
 */
void ext_button_name(Win* w, int i, Buf* b) {
    UNUSED(w);
    UNUSED(i);
    UNUSED(b);
}

/**
 * Tell that there is no command of an extension.
 * @param w (Win*)
 * @param i (int)
 * @param title (Str*)
 * @param by (Str*)
 * @param keys (Str*)
 * @return (bool)
 */
bool ext_command_at(Win* w, int i, Str* title, Str* by, Str* keys) {
    UNUSED(w);
    UNUSED(i);
    UNUSED(title);
    UNUSED(by);
    UNUSED(keys);
    return false;
}

/**
 * Run nothing.
 * @param w (Win*)
 * @param i (int)
 * @return (void)
 */
void ext_command_run(Win* w, int i) {
    UNUSED(w);
    UNUSED(i);
}

/**
 * Take no key.
 * @param w (Win*)
 * @param k (const KeyInfo*)
 * @return (bool)
 */
bool ext_key(Win* w, const KeyInfo* k) {
    UNUSED(w);
    UNUSED(k);
    return false;
}

/**
 * See no package in an address.
 * @param url (Str)
 * @param out (Buf*)
 * @return (bool)
 */
bool ext_package_url(Str url, Buf* out) {
    UNUSED(url);
    UNUSED(out);
    return false;
}

/**
 * Open no package.
 * @param w (Win*)
 * @param path (const char*)
 * @return (bool)
 */
bool ext_open_package(Win* w, const char* path) {
    UNUSED(w);
    UNUSED(path);
    return false;
}

/**
 * Add nothing to a menu.
 * @param w (Win*)
 * @param only (struct Ext*)
 * @param out (MenuItem*)
 * @param cap (int)
 * @return (int)
 */
int ext_menu_items(Win* w, struct Ext* only, MenuItem* out, int cap) {
    UNUSED(w);
    UNUSED(only);
    UNUSED(out);
    UNUSED(cap);
    return 0;
}

/**
 * Know no item of a menu.
 * @param w (Win*)
 * @param item (int)
 * @return (bool)
 */
bool ext_menu_run(Win* w, int item) {
    UNUSED(w);
    UNUSED(item);
    return false;
}

/**
 * Return the tab that the bar is about.
 * @param w (Win*)
 * @return (Tab*)
 */
Tab* bar_tab(Win* w) { return win_tab(w); }

/**
 * Take no room in the toolbar.
 * @param w (Win*)
 * @param g (Geom*)
 * @param right (f32)
 * @param y (f32)
 * @return (f32)
 */
f32 ext_bar_layout(Win* w, Geom* g, f32 right, f32 y) {
    UNUSED(w);
    UNUSED(g);
    UNUSED(y);
    return right;
}

/**
 * Take no room in the sidebar.
 * @param w (Win*)
 * @param g (Geom*)
 * @param r (Rect)
 * @return (f32)
 */
f32 ext_side_layout(Win* w, Geom* g, Rect r) {
    UNUSED(w);
    UNUSED(g);
    UNUSED(r);
    return 0;
}

/**
 * Find no button.
 * @param g (const Geom*)
 * @param x (f32)
 * @param y (f32)
 * @return (HitId)
 */
HitId ext_hit(const Geom* g, f32 x, f32 y) {
    UNUSED(g);
    UNUSED(x);
    UNUSED(y);
    return (HitId){H_NONE, 0};
}

/**
 * Draw no buttons.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @return (void)
 */
void ext_paint(Win* w, Canvas* c, const Theme* t) {
    UNUSED(w);
    UNUSED(c);
    UNUSED(t);
}

/**
 * Lay out no page of a button.
 * @param w (Win*)
 * @param g (Geom*)
 * @return (void)
 */
void ext_popup_layout(Win* w, Geom* g) {
    UNUSED(w);
    UNUSED(g);
}

/**
 * Draw no page of a button.
 * @param w (Win*)
 * @param c (Canvas*)
 * @param t (const Theme*)
 * @return (void)
 */
void ext_popup_paint(Win* w, Canvas* c, const Theme* t) {
    UNUSED(w);
    UNUSED(c);
    UNUSED(t);
}

/**
 * Leave the page about extensions empty.
 * @param p (Profile*)
 * @param q (const Query*)
 * @param act (bool)
 * @param o (Doc*)
 * @return (void)
 */
void page_extensions(Profile* p, const Query* q, bool act, Doc* o) {
    UNUSED(p);
    UNUSED(q);
    UNUSED(act);
    UNUSED(o);
}
#endif
