#include "ext.h"
#include "css.h"
#include "image.h"
#include "window_priv.h"
#include <stdio.h>
#include <stdlib.h>

enum { EXT_ITEM_0 = 100000, ICON_PX = 48, MENUS_MAX = 1000 };

/**
 * Return how the button of an extension looks in a tab, as far as the extension said so.
 * @param e (Ext*)
 * @param tab (int) 0: everywhere
 * @param make (bool)
 * @return (ExtFace*) or NULL; valid until the next one is made
 */
ExtFace* ext_face(Ext* e, int tab, bool make) {
    for (size_t i = 0; i < e->faces.n; i++)
        if (e->faces.p[i].tab == tab)
            return &e->faces.p[i];
    if (!make)
        return NULL;
    vec_push(&e->faces, (ExtFace){.tab = tab});
    return &e->faces.p[e->faces.n - 1];
}

/**
 * Forget what extensions said about a tab that shows another page now.
 * @param tab (int)
 * @return (void)
 */
void ext_faces_reset(int tab) {
    for (size_t i = 0; i < exts.n; i++) {
        ExtFace* f = ext_face(exts.p[i], tab, false);
        if (!f)
            continue;
        free(f->badge);
        free(f->title);
        free(f->popup);
        surface_free(f->icon);
        *f = (ExtFace){.tab = tab};
        ext_changed();
    }
}

/**
 * Tell whether the button of an extension can be used in a tab.
 * @param e (Ext*)
 * @param tab (int)
 * @return (bool)
 */
bool ext_enabled(Ext* e, int tab) {
    const ExtFace *f = ext_face(e, tab, false), *g = ext_face(e, 0, false);
    return f && f->on ? f->on > 0 : !g || g->on >= 0;
}

/**
 * Return what the button of an extension is called in a tab.
 * @param e (Ext*)
 * @param tab (int)
 * @return (Str)
 */
Str ext_title(Ext* e, int tab) {
    const ExtFace *f = ext_face(e, tab, false), *g = ext_face(e, 0, false);
    return f && f->title ? str_c(f->title) : g && g->title ? str_c(g->title) : e->m->title;
}

/**
 * Return the page that the button of an extension opens in a tab.
 * @param e (Ext*)
 * @param tab (int)
 * @return (Str) or empty
 */
Str ext_popup(Ext* e, int tab) {
    const ExtFace *f = ext_face(e, tab, false), *g = ext_face(e, 0, false);
    return f && f->popup ? str_c(f->popup) : g && g->popup ? str_c(g->popup) : e->m->popup;
}

/**
 * Decode a picture of a package.
 * @param pack (const ExtPack*)
 * @param path (Str)
 * @return (Surface*) or NULL
 */
static Surface* picture(const ExtPack* pack, Str path) {
    Buf b      = {0};
    Surface* s = NULL;
    int w, h;
    if (path.n && pack_read(pack, rooted(path), &b) && image_size(buf_str(&b), &w, &h) &&
        w <= 2048 && h <= 2048) {
        Image* im = image_decode(buf_str(&b));
        if (im && im->nframes) {
            s               = im->frames[0].s;
            im->frames[0].s = NULL;
        }
        if (im)
            image_free(im);
    }
    if (s)
        surface_freeze(s);
    buf_free(&b);
    return s;
}

/**
 * Decode the icon of a package.
 * @param pack (const ExtPack*)
 * @param m (const ExtManifest*)
 * @return (Surface*) or NULL
 */
Surface* ext_picture(const ExtPack* pack, const ExtManifest* m) {
    Surface* s = picture(pack, manifest_icon(m->icons, ICON_PX));
    return s ? s : picture(pack, manifest_icon(m->action_icons, ICON_PX));
}

/**
 * Return the picture on the button of an extension in a tab.
 * @param e (Ext*)
 * @param tab (int)
 * @return (const Surface*) or NULL
 */
const Surface* ext_icon(Ext* e, int tab) {
    const ExtFace *f = ext_face(e, tab, false), *g = ext_face(e, 0, false);
    if (f && f->icon)
        return f->icon;
    if (g && g->icon)
        return g->icon;
    if (!e->icon_sought) {
        e->icon_sought = true;
        e->icon        = picture(e->pack, manifest_icon(e->m->action_icons, ICON_PX));
        if (!e->icon)
            e->icon = ext_picture(e->pack, e->m);
    }
    return e->icon;
}

/**
 * Return the face that a call is about.
 * @param c (const ExtCall*) fails when there is no such tab
 * @param tab (int*)
 * @return (bool)
 */
static bool face_tab(const ExtCall* c, int* tab) {
    const Json* a   = call_arg(c, 0);
    const Json* id  = a && a->type == JSON_OBJECT ? json_get(a, "tabId") : a;
    const bool real = id && id->type == JSON_NUMBER && id->number >= -1 && id->number < 2e9;
    *tab            = real ? (int)id->number : 0;
    if (!*tab || tab_by_id(*tab, NULL))
        return true;
    call_fail(c, "No tab with id: %d.", *tab);
    return false;
}

/**
 * action.setTitle, setBadgeText and setPopup.
 * @param c (ExtCall*)
 * @return (void)
 */
static void set_text(ExtCall* c) {
    int tab;
    const bool title = str_ends(c->name, S("Title")), popup = str_ends(c->name, S("Popup"));
    const Json* v = json_get(call_arg(c, 0), title ? "title" : popup ? "popup" : "text");
    if (!face_tab(c, &tab))
        return;
    ExtFace* f = ext_face(c->e, tab, true);
    char** at  = title ? &f->title : popup ? &f->popup : &f->badge;
    free(*at);
    *at = v && v->type == JSON_STRING ? str_dupz(str_cut(v->text, 2000)) : NULL;
    ext_changed();
    call_done(c, S(""));
}

/**
 * action.getTitle, getBadgeText and getPopup.
 * @param c (ExtCall*)
 * @return (void)
 */
static void get_text(ExtCall* c) {
    int tab;
    Buf b = {0};
    if (!face_tab(c, &tab))
        return;
    const ExtFace *f = ext_face(c->e, tab, false), *g = ext_face(c->e, 0, false);
    json_quote(&b, str_ends(c->name, S("Title"))   ? ext_title(c->e, tab)
                   : str_ends(c->name, S("Popup")) ? ext_popup(c->e, tab)
                   : f && f->badge                 ? str_c(f->badge)
                   : g && g->badge                 ? str_c(g->badge)
                                                   : S(""));
    call_done(c, buf_str(&b));
    buf_free(&b);
}

/**
 * action.setBadgeBackgroundColor and setBadgeTextColor({color, tabId}).
 * @param c (ExtCall*)
 * @return (void)
 */
static void set_color(ExtCall* c) {
    int tab;
    const Json* v = json_get(call_arg(c, 0), "color");
    Color col     = {0, 0, 0, 1};
    if (!face_tab(c, &tab))
        return;
    if (v && v->type == JSON_ARRAY) {
        f32* part[4] = {&col.r, &col.g, &col.b, &col.a};
        int i        = 0;
        for (const Json* x = v->child; x && i < 4; x = x->next)
            *part[i++] = (f32)CLAMP(x->number, 0, 255) / 255;
    } else if (!v || !css_parse_color(v->text, col, &col)) {
        call_fail(c, "The color specification could not be parsed.");
        return;
    }
    ExtFace* f = ext_face(c->e, tab, true);
    if (str_ends(c->name, S("TextColor"))) {
        f->text     = col;
        f->has_text = true;
    } else {
        f->back     = col;
        f->has_back = true;
    }
    ext_changed();
    call_done(c, S(""));
}

/**
 * action.getBadgeBackgroundColor and getBadgeTextColor.
 * @param c (ExtCall*)
 * @return (void)
 */
static void get_color(ExtCall* c) {
    int tab;
    char b[64];
    const bool text = str_ends(c->name, S("TextColor"));
    Color col       = {0, 0, 0, 0};
    if (!face_tab(c, &tab))
        return;
    for (int i = 0; i < 2; i++) {
        const ExtFace* f = ext_face(c->e, i ? tab : 0, false);
        if (f && (text ? f->has_text : f->has_back))
            col = text ? f->text : f->back;
    }
    snprintf(b, sizeof b, "[%d,%d,%d,%d]", (int)(col.r * 255 + .5f), (int)(col.g * 255 + .5f),
             (int)(col.b * 255 + .5f), (int)(col.a * 255 + .5f));
    call_done(c, str_c(b));
}

/**
 * Return the value of a hexadecimal digit.
 * @param c (char)
 * @return (u32)
 */
static u32 hex_of(char c) { return (u32)(c <= '9' ? c - '0' : (c | 32) - 'a' + 10) & 15; }

/**
 * Make a picture of the pixels in a message.
 * @param j (const Json*) {w, h, rgba}, the bytes in hexadecimal
 * @return (Surface*) or NULL
 */
static Surface* pixels(const Json* j) {
    const int w = (int)CLAMP(json_num(j, "w", 0), 0, 256),
              h = (int)CLAMP(json_num(j, "h", 0), 0, 256);
    Str hex     = json_text(j, "rgba");
    Surface* s  = w && h && hex.n == (size_t)w * (size_t)h * 8 ? surface_new(w, h) : NULL;
    for (int i = 0; s && i < w * h; i++) {
        u32 v[4];
        for (int k = 0; k < 4; k++)
            v[k] = hex_of(hex.p[i * 8 + k * 2]) << 4 | hex_of(hex.p[i * 8 + k * 2 + 1]);
        s->px[i / w * s->stride + i % w] =
            v[3] << 24 | v[0] * v[3] / 255 << 16 | v[1] * v[3] / 255 << 8 | v[2] * v[3] / 255;
    }
    if (s)
        surface_freeze(s);
    return s;
}

/**
 * Read a picture whose path a script gives relative to itself: ../icons/on.png
 * @param c (const ExtCall*)
 * @param path (Str)
 * @return (Surface*) or NULL
 */
static Surface* picture_from(const ExtCall* c, Str path) {
    Page* p  = peer_page(c->from);
    Buf from = {0}, name = {0};
    Url base, u;
    Surface* s = NULL;
    buf_printf(&from, "chrome-extension://%s/" STR_FMT, c->e->id, STR_ARG(c->e->m->worker));
    if (url_parse(p ? page_url(p)->href : buf_str(&from), NULL, &base)) {
        if (path.n && url_parse(path, &base, &u)) {
            url_percent_decode(u.path, &name);
            s = picture(c->e->pack, buf_str(&name));
            url_free(&u);
        }
        url_free(&base);
    }
    buf_free(&from);
    buf_free(&name);
    return s;
}

/**
 * action.setIcon({path, imageData, tabId}).
 * @param c (ExtCall*)
 * @return (void)
 */
static void set_icon(ExtCall* c) {
    int tab;
    const Json *o = call_arg(c, 0), *data = json_get(o, "imageData"), *best = NULL;
    if (!face_tab(c, &tab))
        return;
    for (const Json* x = data && data->type == JSON_ARRAY ? data->child : NULL; x; x = x->next)
        if (!best || json_num(x, "w", 0) > json_num(best, "w", 0))
            best = x;
    Surface* s = best ? pixels(best) : picture_from(c, manifest_icon(json_get(o, "path"), ICON_PX));
    if (!s) {
        call_fail(c, "Failed to set icon: the picture could not be read.");
        return;
    }
    ExtFace* f = ext_face(c->e, tab, true);
    surface_free(f->icon);
    f->icon = s;
    ext_changed();
    call_done(c, S(""));
}

/**
 * action.enable(tabId), disable(tabId) and isEnabled(tabId).
 * @param c (ExtCall*)
 * @return (void)
 */
static void set_enabled(ExtCall* c) {
    int tab;
    if (!face_tab(c, &tab))
        return;
    if (str_ends(c->name, S("isEnabled"))) {
        call_done(c, ext_enabled(c->e, tab) ? S("true") : S("false"));
        return;
    }
    ext_face(c->e, tab, true)->on = str_ends(c->name, S("enable")) ? 1 : -1;
    ext_changed();
    call_done(c, S(""));
}

/**
 * action.openPopup().
 * @param c (ExtCall*)
 * @return (void)
 */
static void open_popup(ExtCall* c) {
    Win* w = app.wins.n ? app_front() : NULL;
    if (!w || !ext_knows(win_tab(w)) || !ext_popup(c->e, win_tab(w)->id).n) {
        call_fail(c, "Could not find an active browser window.");
        return;
    }
    if (!(w->peek && !strcmp(w->peek->popup, c->e->id)))
        ext_button_run(w, c->e);
    call_done(c, S(""));
}

/**
 * action.getUserSettings().
 * @param c (ExtCall*)
 * @return (void)
 */
static void user_settings(ExtCall* c) { call_done(c, S("{\"isOnToolbar\":true}")); }

static const char* const context_names[] = {
    "all",   "page",  "frame",    "selection",      "link",        "editable", "image",
    "video", "audio", "launcher", "browser_action", "page_action", "action"};

enum {
    ON_ALL      = 1,
    ON_PAGE     = 2,
    ON_SELECTED = 8,
    ON_LINK     = 16,
    ON_EDITABLE = 32,
    ON_IMAGE    = 64,
    ON_BUTTON   = 1024 | 2048 | 4096
};

/**
 * Find an item.
 * @param e (const Ext*)
 * @param id (Str) in JSON
 * @return (size_t) SIZE_MAX when there is none
 */
static size_t menu_find(const Ext* e, Str id) {
    for (size_t i = 0; i < e->menus.n; i++)
        if (str_eq(str_c(e->menus.p[i]->id), id))
            return i;
    return SIZE_MAX;
}

/**
 * Take over the patterns for where an item shows.
 * @param m (ExtMenu*)
 * @param pages (const Json*) or NULL
 * @param targets (const Json*) or NULL
 * @return (void)
 */
static void menu_patterns(ExtMenu* m, const Json* pages, const Json* targets) {
    ExtNames lists[2] = {0};
    Buf all           = {0};
    names_read(pages, &lists[0]);
    names_read(targets, &lists[1]);
    for (int k = 0; k < 2; k++)
        for (size_t i = 0; i < lists[k].n; i++) {
            buf_puts(&all, lists[k].p[i]);
            buf_putc(&all, '\n');
        }
    free(m->patterns);
    m->patterns  = str_dupz(buf_str(&all));
    m->pages.n   = 0;
    m->targets.n = 0;
    Str rest     = str_c(m->patterns);
    for (int k = 0; k < 2; k++)
        for (size_t i = 0; i < lists[k].n; i++) {
            ExtPattern p;
            Str one = str_sub(rest, 0, lists[k].p[i].n);
            rest    = str_sub(rest, MIN(one.n + 1, rest.n), rest.n);
            if (pattern_parse(one, &p))
                vec_push(k ? &m->targets : &m->pages, p);
        }
    m->has_pages   = lists[0].n > 0;
    m->has_targets = lists[1].n > 0;
    vec_free(&lists[0]);
    vec_free(&lists[1]);
    buf_free(&all);
}

/**
 * Take over the properties of an item that are given.
 * @param m (ExtMenu*)
 * @param o (const Json*)
 * @return (void)
 */
static void menu_take(ExtMenu* m, const Json* o) {
    static const char* const types[] = {"normal", "checkbox", "radio", "separator"};
    const Json* list                 = json_get(o, "contexts");
    if (json_get(o, "title")) {
        free(m->title);
        m->title = str_dupz(str_cut(json_text(o, "title"), 300));
    }
    if (json_get(o, "parentId")) {
        free(m->parent);
        m->parent = str_dupz(json_get(o, "parentId")->raw);
    }
    for (u8 i = 0; i < ARRAY_LEN(types); i++)
        if (str_eq(json_text(o, "type"), str_c(types[i])))
            m->type = i;
    m->checked = json_get(o, "checked") ? json_true(o, "checked") : m->checked;
    m->off     = json_get(o, "enabled") ? !json_true(o, "enabled") : m->off;
    m->hidden  = json_get(o, "visible") ? !json_true(o, "visible") : m->hidden;
    if (list) {
        ExtNames names = {0};
        names_read(list, &names);
        m->contexts = 0;
        for (size_t i = 0; i < names.n; i++)
            for (u32 k = 0; k < ARRAY_LEN(context_names); k++)
                m->contexts |= str_eq(names.p[i], str_c(context_names[k])) ? 1u << k : 0;
        vec_free(&names);
    }
    if (json_get(o, "documentUrlPatterns") || json_get(o, "targetUrlPatterns"))
        menu_patterns(m, json_get(o, "documentUrlPatterns"), json_get(o, "targetUrlPatterns"));
}

/**
 * contextMenus.create(properties).
 * @param c (ExtCall*)
 * @return (void)
 */
static void menu_create(ExtCall* c) {
    const Json *o = call_arg(c, 0), *id = json_get(o, "id"), *parent = json_get(o, "parentId");
    if (!id || (id->type != JSON_STRING && id->type != JSON_NUMBER))
        call_fail(c, "Extensions using event pages or Service Workers must pass an id parameter to "
                     "chrome.contextMenus.create");
    else if (menu_find(c->e, id->raw) != SIZE_MAX)
        call_fail(c, "Cannot create item with duplicate id " STR_FMT,
                  STR_ARG(str_cut(id->raw, 80)));
    else if (parent && menu_find(c->e, parent->raw) == SIZE_MAX)
        call_fail(c, "Cannot find menu item with id " STR_FMT, STR_ARG(str_cut(parent->raw, 80)));
    else if (c->e->menus.n >= MENUS_MAX)
        call_fail(c, "An extension can create a maximum of %d menu items.", MENUS_MAX);
    else {
        ExtMenu* m  = xcalloc(1, sizeof *m);
        m->id       = str_dupz(id->raw);
        m->contexts = ON_PAGE;
        menu_take(m, o);
        vec_push(&c->e->menus, m);
        call_done(c, S(""));
    }
}

/**
 * Remove an item and what is below it.
 * @param e (Ext*)
 * @param i (size_t)
 * @return (void)
 */
static void menu_drop(Ext* e, size_t i) {
    ExtMenu* m = e->menus.p[i];
    vec_remove(&e->menus, i);
    for (size_t k = 0; k < e->menus.n;) {
        if (e->menus.p[k]->parent && !strcmp(e->menus.p[k]->parent, m->id)) {
            menu_drop(e, k);
            k = 0;
        } else
            k++;
    }
    free(m->id);
    free(m->parent);
    free(m->title);
    free(m->patterns);
    vec_free(&m->pages);
    vec_free(&m->targets);
    free(m);
}

/**
 * contextMenus.update(id, properties), remove(id) and removeAll().
 * @param c (ExtCall*)
 * @return (void)
 */
static void menu_change(ExtCall* c) {
    const Json* id = call_arg(c, 0);
    if (str_ends(c->name, S("removeAll"))) {
        while (c->e->menus.n)
            menu_drop(c->e, c->e->menus.n - 1);
        call_done(c, S(""));
        return;
    }
    const size_t i = id ? menu_find(c->e, id->raw) : SIZE_MAX;
    if (i == SIZE_MAX) {
        call_fail(c, "Cannot find menu item with id " STR_FMT,
                  STR_ARG(str_cut(id ? id->raw : S(""), 80)));
        return;
    }
    if (str_ends(c->name, S("update"))) {
        const Json* o = call_arg(c, 1);
        for (Str up = json_get(o, "parentId") ? json_get(o, "parentId")->raw : S(""); up.n;) {
            const size_t k = menu_find(c->e, up);
            if (k == SIZE_MAX || k == i) {
                call_fail(c, "The item cannot be put there.");
                return;
            }
            up = str_c(c->e->menus.p[k]->parent ? c->e->menus.p[k]->parent : "");
        }
        menu_take(c->e->menus.p[i], o);
    } else
        menu_drop(c->e, i);
    call_done(c, S(""));
}

typedef struct Offer {
    char ext[33];
    char *id, *title;
} Offer;

static VEC(Offer) offers;
static bool offers_button;

/**
 * Forget the last menu.
 * @return (void)
 */
static void offers_clear(void) {
    for (size_t i = 0; i < offers.n; i++) {
        free(offers.p[i].id);
        free(offers.p[i].title);
    }
    offers.n = 0;
}

/**
 * Tell whether an item belongs into the menu that is about to open.
 * @param w (Win*)
 * @param m (const ExtMenu*)
 * @param button (bool) the menu of the button
 * @return (bool)
 */
static bool menu_fits(Win* w, const ExtMenu* m, bool button) {
    Str link = str_c(w->ctx[0]), img = str_c(w->ctx[1]), sel = str_trim(str_c(w->ctx[2]));
    Url u;
    if (m->hidden)
        return false;
    if (button)
        return (m->contexts & ON_BUTTON) != 0;
    u32 now = (link.n ? ON_LINK : 0) | (img.n ? ON_IMAGE : 0) | (sel.n ? ON_SELECTED : 0) |
              (w->ctx_editable ? ON_EDITABLE : 0);
    now |= now ? 0 : ON_PAGE;
    if (!(m->contexts & (now | ON_ALL)))
        return false;
    bool fits = true;
    if (m->has_pages && url_parse(str_c(win_tab(w)->url), NULL, &u)) {
        fits = patterns_fit(&m->pages, &u);
        url_free(&u);
    }
    if (fits && m->has_targets && (link.n || img.n) && url_parse(link.n ? link : img, NULL, &u)) {
        fits = patterns_fit(&m->targets, &u);
        url_free(&u);
    }
    return fits;
}

/**
 * Append an item and those below it, a little further in.
 * @param w (Win*)
 * @param e (Ext*)
 * @param parent (const char*) or NULL
 * @param depth (int)
 * @param button (bool)
 * @return (void)
 */
static void offer_items(Win* w, Ext* e, const char* parent, int depth, bool button) {
    for (size_t i = 0; i < e->menus.n && offers.n < 200; i++) {
        const ExtMenu* m = e->menus.p[i];
        const bool here  = parent ? m->parent && !strcmp(m->parent, parent) : !m->parent;
        if (!here || !menu_fits(w, m, button))
            continue;
        Buf title = {0};
        Str text = str_c(m->title ? m->title : ""), sel = str_trim(str_c(w->ctx[2]));
        for (int k = 0; k < depth; k++)
            buf_puts(&title, S("    "));
        for (size_t k = 0; k < text.n; k++) {
            const char next = k + 1 < text.n ? text.p[k + 1] : 0;
            if (text.p[k] == '%' && next == 's') {
                buf_puts(&title, str_cut(sel, 50));
                k++;
            } else if (text.p[k] != '&' || next == '&')
                buf_putc(&title, text.p[k]);
        }
        Offer o = {.id = str_dupz(str_c(m->id)), .title = str_dupz(buf_str(&title))};
        memcpy(o.ext, e->id, sizeof o.ext);
        vec_push(&offers, o);
        buf_free(&title);
        if (depth < 4)
            offer_items(w, e, m->id, depth + 1, button);
    }
}

/**
 * Give the items that extensions have for a menu; none in private windows.
 * @param w (Win*) what was clicked on is in its ctx
 * @param only (Ext*) for the menu of its button; NULL: for that of the page
 * @param out (MenuItem*) the titles live until the next call
 * @param cap (int)
 * @return (int) how many
 */
int ext_menu_items(Win* w, Ext* only, MenuItem* out, int cap) {
    offers_clear();
    offers_button = only != NULL;
    if (app.prof.incognito)
        return 0;
    for (size_t i = 0; i < exts.n && ext_knows(win_tab(w)); i++)
        if (exts.p[i]->on && (!only || only == exts.p[i]) &&
            ext_allowed(exts.p[i], str_c(win_tab(w)->url)))
            offer_items(w, exts.p[i], NULL, 0, only != NULL);
    int n = 0;
    for (size_t i = 0; i < offers.n && n < cap; i++) {
        const Ext* e     = ext_find(str_c(offers.p[i].ext));
        const size_t k   = menu_find(e, str_c(offers.p[i].id));
        const ExtMenu* m = e->menus.p[k];
        bool below       = false;
        for (size_t j = 0; j < e->menus.n; j++)
            below |= e->menus.p[j]->parent && !strcmp(e->menus.p[j]->parent, m->id);
        out[n++] = m->type == 3 ? (MenuItem){0}
                                : (MenuItem){offers.p[i].title, EXT_ITEM_0 + (int)i,
                                             m->off || below, m->type && m->checked};
    }
    return n;
}

/**
 * Do what an item says that ext_menu_items gave.
 * @param w (Win*)
 * @param item (int)
 * @return (bool) false when the item is none of them
 */
bool ext_menu_run(Win* w, int item) {
    const size_t at = (size_t)(item - EXT_ITEM_0);
    Tab* t          = win_tab(w);
    if (item < EXT_ITEM_0 || at >= offers.n)
        return false;
    Ext* e         = ext_find(str_c(offers.p[at].ext));
    const size_t i = e && t ? menu_find(e, str_c(offers.p[at].id)) : SIZE_MAX;
    if (i == SIZE_MAX)
        return true;
    ExtMenu* m     = e->menus.p[i];
    const bool was = m->checked;
    if (m->type == 1)
        m->checked = !was;
    for (size_t k = 0; m->type == 2 && k < e->menus.n; k++) {
        ExtMenu* x = e->menus.p[k];
        if (x->type == 2 && (x->parent ? m->parent && !strcmp(x->parent, m->parent) : !m->parent))
            x->checked = x == m;
    }
    ext_visit(e, t);
    Buf b = {0};
    buf_printf(&b, "[{\"menuItemId\":%s,\"editable\":%s,\"frameId\":0", m->id,
               w->ctx_editable && !offers_button ? "true" : "false");
    if (m->parent)
        buf_printf(&b, ",\"parentMenuItemId\":%s", m->parent);
    if (m->type)
        buf_printf(&b, ",\"wasChecked\":%s,\"checked\":%s", was ? "true" : "false",
                   m->checked ? "true" : "false");
    json_field(&b, "pageUrl", str_c(t->url));
    if (str_c(w->ctx[0]).n && !offers_button)
        json_field(&b, "linkUrl", str_c(w->ctx[0]));
    if (str_c(w->ctx[1]).n && !offers_button) {
        json_field(&b, "srcUrl", str_c(w->ctx[1]));
        json_field(&b, "mediaType", S("image"));
    }
    if (str_trim(str_c(w->ctx[2])).n && !offers_button)
        json_field(&b, "selectionText", str_c(w->ctx[2]));
    buf_puts(&b, S("},"));
    tab_json(e, t, &b);
    buf_putc(&b, ']');
    ext_fire(e, S("contextMenus.onClicked"), buf_str(&b));
    buf_free(&b);
    return true;
}

/**
 * notifications.create(id?, options) and update(id, options): shown as a message in the window.
 * @param c (ExtCall*)
 * @return (void)
 */
static void notify(ExtCall* c) {
    const Json *first = call_arg(c, 0), *o = first;
    static u32 last;
    char made[32];
    if (o && o->type != JSON_OBJECT)
        o = call_arg(c, 1);
    Str title = json_text(o, "title"), message = json_text(o, "message");
    snprintf(made, sizeof made, "%u", ++last);
    if (!title.n && !message.n) {
        call_fail(c,
                  "Some of the required properties are missing: type, iconUrl, title and message.");
        return;
    }
    Buf b = {0};
    buf_printf(&b, STR_FMT ": " STR_FMT "%s" STR_FMT, STR_ARG(str_cut(c->e->m->name, 40)),
               STR_ARG(str_cut(title, 80)), title.n && message.n ? ". " : "",
               STR_ARG(str_cut(message, 160)));
    for (size_t i = 0; i < b.n; i++)
        if ((u8)b.p[i] < 32)
            b.p[i] = ' ';
    buf_putc(&b, 0);
    if (app.wins.n)
        win_toast(app_front(), b.p, 0);
    b.n = 0;
    if (str_ends(c->name, S("update")))
        buf_puts(&b, S("true"));
    else
        json_quote(&b, first && first->type == JSON_STRING && first->text.n ? first->text
                                                                            : str_c(made));
    call_done(c, buf_str(&b));
    buf_free(&b);
}

/**
 * notifications.clear(id), getAll() and getPermissionLevel(): messages go away by themselves.
 * @param c (ExtCall*)
 * @return (void)
 */
static void notify_rest(ExtCall* c) {
    call_done(c, str_ends(c->name, S("getAll"))  ? S("{}")
                 : str_ends(c->name, S("clear")) ? S("false")
                                                 : S("\"granted\""));
}

const ExtApiRow api_face[] = {
    {"action.setTitle", 0, false, set_text},
    {"action.setBadgeText", 0, false, set_text},
    {"action.setPopup", 0, false, set_text},
    {"action.getTitle", 0, false, get_text},
    {"action.getBadgeText", 0, false, get_text},
    {"action.getPopup", 0, false, get_text},
    {"action.setBadgeBackgroundColor", 0, false, set_color},
    {"action.setBadgeTextColor", 0, false, set_color},
    {"action.getBadgeBackgroundColor", 0, false, get_color},
    {"action.getBadgeTextColor", 0, false, get_color},
    {"action.setIcon", 0, false, set_icon},
    {"action.enable", 0, false, set_enabled},
    {"action.disable", 0, false, set_enabled},
    {"action.isEnabled", 0, false, set_enabled},
    {"action.openPopup", 0, false, open_popup},
    {"action.getUserSettings", 0, false, user_settings},
    {"contextMenus.create", EPB(MENUS), false, menu_create},
    {"contextMenus.update", EPB(MENUS), false, menu_change},
    {"contextMenus.remove", EPB(MENUS), false, menu_change},
    {"contextMenus.removeAll", EPB(MENUS), false, menu_change},
    {"notifications.create", EPB(NOTIFY), false, notify},
    {"notifications.update", EPB(NOTIFY), false, notify},
    {"notifications.clear", EPB(NOTIFY), false, notify_rest},
    {"notifications.getAll", EPB(NOTIFY), false, notify_rest},
    {"notifications.getPermissionLevel", EPB(NOTIFY), false, notify_rest},
    {NULL, 0, false, NULL},
};
