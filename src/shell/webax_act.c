#include "shell.h"
#include "webax_far.h"

/**
 * Mix a text into a number.
 * @param mix (u64)
 * @param v (Str)
 * @return (u64)
 */
u64 webax_mixed(u64 mix, Str v) {
    for (size_t i = 0; i < v.n; i++)
        mix = (mix ^ (u8)v.p[i]) * 1099511628211ull;
    return mix;
}

/**
 * Mix what a field or an editable part shows and where the caret of a field is into a number.
 * @param e (Element*)
 * @param caret (u64*) set to the caret alone
 * @return (u64) of the text alone
 */
static u64 look_of(Element* e, u64* caret) {
    u64 mix  = 1469598103934665603ull;
    int left = 20000;
    if (control_type(e) != CTL_NONE)
        mix = webax_mixed(mix, control_value(e));
    for (Node* n = webax_editable(e) ? e->n.first : NULL; n && left--; n = node_next(n, &e->n))
        if (is_text(n))
            mix = webax_mixed(mix, buf_str(&as_text(n)->data));
    u32 a = 0, b = 0;
    int dir;
    if (control_has_range(control_type(e)))
        control_range(e, &a, &b, &dir);
    *caret = (u64)a << 32 | b;
    return mix;
}

/**
 * Look at what has the focus in a page, and where the selection is.
 * @param p (Page*)
 * @param out (WebAxWatch*)
 * @param now (bool) wait for a page in a renderer; else what it has said last
 * @return (void)
 */
void webax_watch(Page* p, WebAxWatch* out, bool now) {
    *out = (WebAxWatch){0};
    if (page_is_far(p)) {
        webax_far_watch(p, out, now);
        return;
    }
    Page* f = p;
    for (int i = 0; i < page_nframes(f); i++)
        if (page_focused(page_frame(f, i)))
            f = page_frame(f, i), i = -1;
    DomPoint a = {0}, b = {0};
    Element *e = page_focused(f), *active = webax_active(f);
    page_selection(f, &a, &b);
    const bool edits = e && webax_editable(e);
    *out             = (WebAxWatch){.focus      = e ? &e->n : NULL,
                                    .active     = active ? &active->n : NULL,
                                    .anchor     = a.node,
                                    .caret      = b.node,
                                    .anchor_off = a.off,
                                    .caret_off  = b.off,
                                    .types      = e && control_is_text(control_type(e)),
                                    .edits      = edits,
                                    .incomplete = page_incomplete(p)};
    if (e && (control_type(e) != CTL_NONE || edits))
        out->field = look_of(e, &out->range);
    out->stamp = webax_stamp(p);
}

/**
 * Bring an item into sight.
 * @param p (Page*)
 * @param node (const Node*) only compared
 * @return (Element*) it, in this process, or NULL
 */
Element* webax_reveal(Page* p, const Node* node) {
    if (page_is_far(p)) {
        webax_far_reveal(p, node);
        return NULL;
    }
    Element* e = webax_find(p, node);
    Page* f    = e ? webax_page_of(p, e->n.doc) : NULL;
    if (f)
        page_scroll_into_view(f, e, S("nearest"), S("nearest"), false);
    return f ? e : NULL;
}

/**
 * Return where an item is now.
 * @param p (Page*)
 * @param node (const Node*)
 * @return (Rect) empty: nowhere
 */
static Rect place_of(Page* p, const Node* node) {
    WebAx l = {0};
    Rect r  = {0};
    webax_collect(p, &l);
    for (size_t i = 0; i < l.n; i++)
        if (l.p[i].node == node)
            r = l.p[i].r;
    webax_free(&l);
    return r;
}

/**
 * Bring an item into sight and find where a click gets to it.
 * @param p (Page*)
 * @param node (const Node*) only compared
 * @param out (WebAxAim*)
 * @return (bool) false: it is gone
 */
bool webax_aim(Page* p, const Node* node, WebAxAim* out) {
    if (page_is_far(p))
        return webax_far_aim(p, node, out);
    *out = (WebAxAim){0};
    if (!webax_reveal(p, node))
        return false;
    page_update_rendering(p);
    const Rect r = place_of(p, node);
    Element* e   = webax_find(p, node);
    if (!e)
        return false;
    f32 sx, sy, w, h;
    const f32 z = page_zoom(p);
    page_scroll_pos(p, &sx, &sy);
    page_viewport(p, &w, &h, NULL);
    const f32 x = r.x + MIN(r.w, 40) / 2 - sx, y = r.y + MIN(r.h, 30) / 2 - sy;
    out->file  = control_type(e) == CTL_FILE;
    out->seen  = !rect_empty(r) && x >= 0 && y >= 0 && x < w && y < h;
    out->reach = out->seen && page_press_reaches(p, x, y, e);
    out->x     = x * z;
    out->y     = y * z;
    return true;
}

/**
 * Scroll to an item and give it the focus, or find where a click reaches it; when none does, it is
 * clicked by itself.
 * @param p (Page*)
 * @param node (const Node*) only compared
 * @param focus_only (bool)
 * @param x (f32*) in view points, for WEBAX_CLICK
 * @param y (f32*)
 * @return (WebAxPress)
 */
WebAxPress webax_press(Page* p, const Node* node, bool focus_only, f32* x, f32* y) {
    if (page_is_far(p))
        return webax_far_press(p, node, focus_only, x, y);
    Element* e = webax_reveal(p, node);
    if (!e)
        return WEBAX_GONE;
    if (focus_only)
        page_set_focus(webax_page_of(p, e->n.doc), e, true);
    page_update_rendering(p);
    if (focus_only)
        return WEBAX_DONE;
    const Rect r = place_of(p, node);
    e            = rect_empty(r) ? NULL : webax_find(p, node);
    if (!e)
        return WEBAX_GONE;
    const f32 z = page_zoom(p);
    f32 sx, sy;
    page_scroll_pos(p, &sx, &sy);
    const f32 px = r.x + MIN(r.w, 40) / 2 - sx, py = r.y + MIN(r.h, 30) / 2 - sy;
    if (!page_press_reaches(p, px, py, e)) {
        page_click(webax_page_of(p, e->n.doc), e);
        return WEBAX_DONE;
    }
    *x = px * z;
    *y = py * z;
    return WEBAX_CLICK;
}

enum { TYPE_KEY, TYPE_TEXT, TYPE_KEY_UP, TYPE_RETURN, TYPE_LINE, TYPE_RETURN_UP, TYPE_STEPS };

/**
 * Tell whether an item is a field that has the focus, and no secret one by now.
 * @param p (Page*)
 * @param node (const Node*)
 * @return (bool)
 */
static bool has_focus(Page* p, const Node* node) {
    Page* at   = page_with_focus(p);
    Element* f = at ? page_focused(at) : NULL;
    return f && &f->n == node && !control_is_secret(f, S(""));
}

/**
 * Do one step of typing into a field, in the place of what is there.
 * @param p (Page*)
 * @param node (const Node*)
 * @param step (int)
 * @param text (Str)
 * @return (bool) false: the page has moved the focus, or the field is a secret one
 */
static bool type_step(Page* p, const Node* node, int step, Str text) {
    static const KeyInfo k  = {.key = {"Unidentified", 12}},
                         cr = {.key = {"Enter", 5}, .code = {"Enter", 5}, .keycode = 13};
    if (step == TYPE_KEY) {
        Element* e = webax_find(p, node);
        Page* f    = e ? webax_page_of(p, e->n.doc) : NULL;
        if (!f || control_is_secret(e, S("")))
            return false;
        page_set_focus(f, e, true);
    }
    if (step <= TYPE_TEXT && !has_focus(p, node))
        return false;
    if (step == TYPE_KEY || step == TYPE_KEY_UP)
        page_key(p, &k, step == TYPE_KEY);
    else if (step == TYPE_RETURN || step == TYPE_RETURN_UP)
        page_key(p, &cr, step == TYPE_RETURN);
    else if (step == TYPE_LINE)
        page_edit_command(p, "insertNewline");
    else {
        page_edit_command(p, "selectAll");
        if (text.n)
            page_insert_text(p, text, false);
        else
            page_edit_command(p, "deleteBackward");
    }
    return true;
}

/**
 * Do a part of what webax_use does, in the process that has the document.
 * @param p (Page*)
 * @param node (const Node*)
 * @param what (WebAxUse)
 * @param step (int) of typing
 * @param text (Str)
 * @return (bool)
 */
bool webax_use_here(Page* p, const Node* node, WebAxUse what, int step, Str text) {
    if (what == WEBAX_USE_TYPE)
        return step >= 0 && step < TYPE_STEPS && type_step(p, node, step, text);
    Element* e           = webax_find(p, node);
    Page* f              = e ? webax_page_of(p, e->n.doc) : NULL;
    const ControlType is = e ? control_type(e) : CTL_NONE;
    if (!f)
        return false;
    if (what == WEBAX_USE_CHOOSE)
        return is != CTL_NONE && !control_is_text(is) && !control_is_secret(e, S("")) &&
               control_choose(f, e, text);
    page_click(f, e);
    return true;
}

/**
 * Do something with an item.
 * @param p (Page*)
 * @param node (const Node*) only compared
 * @param what (WebAxUse)
 * @param text (Str)
 * @param enter (bool)
 * @param go_on (bool (*)(void* ud)) or NULL
 * @param ud (void*)
 * @return (bool) false: that was not possible
 */
bool webax_use(Page* p, const Node* node, WebAxUse what, Str text, bool enter,
               bool (*go_on)(void* ud), void* ud) {
    const bool far  = page_is_far(p);
    Browser* b      = page_browser(p);
    const u32 page  = page_serial(p);
    const int steps = what != WEBAX_USE_TYPE ? 1 : enter ? TYPE_STEPS : TYPE_RETURN;
    for (int i = 0; i < steps; i++) {
        if (i && ((go_on && !go_on(ud)) || browser_page(b, page) != p))
            return i > TYPE_TEXT;
        const bool ok =
            far ? webax_far_use(p, node, what, i, text) : webax_use_here(p, node, what, i, text);
        if (!ok)
            return i > TYPE_TEXT;
    }
    return true;
}
