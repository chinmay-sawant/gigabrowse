#include "picker.h"

typedef enum { POP_SELECT, POP_DATALIST, POP_PICKER, POP_NOTE } PopKind;

typedef enum { ROW_OPTION, ROW_GROUP, ROW_LINE } RowKind;

typedef struct Row {
    u8 kind;
    bool off, inner;
    Element* opt;
    Str label, note;
    f32 y, h;
} Row;

struct Popup {
    View* v;
    Element* owner;
    PopKind kind;
    VEC(Row) rows;
    int at;
    f32 scroll, total;
    Rect r;
    f64 t0;
    bool dark, moved;
    ComputedStyle* cs;
    Picker* pick;
    Str was;
};

enum {
    PAD        = 5,
    NOTE_X     = 12,
    NOTE_Y     = 8,
    NOTE_LINE  = 18,
    NOTE_WIDE  = 280,
    NOTE_LINES = 5,
    NOTE_MAX   = 1000
};

/**
 * Free the rows of a popup.
 * @param k (Popup*)
 * @return (void)
 */
static void rows_free(Popup* k) {
    for (size_t i = 0; i < k->rows.n; i++) {
        free((char*)k->rows.p[i].label.p);
        free((char*)k->rows.p[i].note.p);
    }
    vec_free(&k->rows);
}

/**
 * Free the popup of a tab, if one is open, without repainting.
 * @param top (Page*)
 * @return (void)
 */
void popup_free(Page* top) {
    Pointer* q = top->ptr;
    if (!q || !q->popup)
        return;
    rows_free(q->popup);
    picker_free(q->popup->pick);
    free((char*)q->popup->was.p);
    if (q->popup->cs)
        style_unref(q->popup->cs);
    free(q->popup);
    q->popup = NULL;
}

/**
 * Return the open popup of a tab, or NULL.
 * @param top (Page*)
 * @return (Popup*)
 */
static Popup* open_one(Page* top) { return top->ptr ? top->ptr->popup : NULL; }

/**
 * Return the control whose popup is open, or NULL.
 * @param top (Page*)
 * @return (Element*)
 */
Element* popup_owner(Page* top) {
    Popup* k = open_one(top);
    return k ? k->owner : NULL;
}

/**
 * Tell whether a popup is open that keeps mouse and keyboard to itself.
 * @param top (Page*)
 * @return (bool)
 */
bool popup_modal(Page* top) {
    Popup* k = open_one(top);
    return k && (k->kind == POP_SELECT || k->kind == POP_PICKER);
}

/**
 * Close the popup of a tab without choosing, and repaint.
 * @param top (Page*)
 * @return (void)
 */
static void shut(Page* top) {
    if (open_one(top)) {
        popup_free(top);
        if (!top->dead)
            page_mark_dirty(top);
    }
}

/**
 * Close the popup if it belongs to a document that goes away.
 * @param top (Page*)
 * @param v (View*)
 * @return (void)
 */
void popup_view_gone(Page* top, View* v) {
    Popup* k = open_one(top);
    if (k && k->v == v)
        shut(top);
}

/**
 * Close the popup if its control or an option is n, or for NULL left the document.
 * @param top (Page*)
 * @param n (Node*)
 * @return (void)
 */
void popup_node_gone(Page* top, Node* n) {
    Popup* k = open_one(top);
    if (!k)
        return;
    bool gone = n ? &k->owner->n == n : k->owner->n.doc == k->v->doc && !k->owner->n.in_document;
    for (size_t i = 0; i < k->rows.n && !gone; i++)
        gone =
            k->rows.p[i].opt && (n ? &k->rows.p[i].opt->n == n : !k->rows.p[i].opt->n.in_document);
    if (gone)
        shut(top);
}

/**
 * Return the <datalist> of an input, or NULL.
 * @param e (Element*)
 * @return (Element*)
 */
Element* input_datalist(Element* e) {
    static Atom list;
    if (!list)
        list = ATOM("list");
    ControlType t = control_type(e);
    if (!el_is(&e->n, T_input) || !e->n.in_document || t == CTL_PASSWORD ||
        (!control_is_text(t) && t != CTL_COLOR && t != CTL_RANGE))
        return NULL;
    Str id     = el_get(e, list);
    Atom a     = id.n ? atom_find(id) : 0;
    Element* d = a ? doc_by_id(e->n.doc, a) : NULL;
    return d && el_is(&d->n, T_datalist) ? d : NULL;
}

/**
 * Append s case folded.
 * @param s (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void fold(Str s, Buf* out) {
    for (const char *p = s.p, *e = p + s.n; p < e;)
        buf_put_cp(out, uc_simple_fold(utf8_next(&p, e)));
}

/**
 * Tell whether s contains `what`, or starts with it, ignoring case.
 * @param s (Str)
 * @param what (Str)
 * @param start (bool)
 * @return (bool)
 */
static bool has_folded(Str s, Str what, bool start) {
    Buf a = {0}, b = {0};
    fold(s, &a);
    fold(what, &b);
    ptrdiff_t at = b.n ? str_find(buf_str(&a), buf_str(&b)) : 0;
    buf_free(&a);
    buf_free(&b);
    return start ? at == 0 : at >= 0;
}

/**
 * Fill a popup with the options and groups of its select.
 * @param k (Popup*)
 * @return (void)
 */
static void rows_of_select(Popup* k) {
    Element* s = k->owner;
    Buf b      = {0};
    for (Node* n = s->n.first; n;) {
        Element* e = as_el(n);
        bool skip  = true;
        if (e && el_is(n, T_optgroup)) {
            Str l = el_get(e, A_label);
            vec_push(&k->rows,
                     (Row){.kind = ROW_GROUP, .off = true, .label = own(l.n ? l : S(" "))});
            skip = false;
        } else if (e && el_is(n, T_hr))
            vec_push(&k->rows, (Row){.kind = ROW_LINE, .off = true});
        else if (e && el_is(n, T_option)) {
            const ComputedStyle* cs = e->style;
            if (!(cs && cs->display == DISP_NONE) && !el_has(e, A_hidden)) {
                b.n = 0;
                option_label(e, &b);
                bool in = false;
                for (Node* u = n->parent; u && u != &s->n; u = u->parent)
                    in |= el_is(u, T_optgroup);
                vec_push(&k->rows, (Row){.kind  = ROW_OPTION,
                                         .opt   = e,
                                         .off   = option_disabled(e),
                                         .inner = in,
                                         .label = own(b.n ? buf_str(&b) : S(" "))});
                if (option_selected(e))
                    k->at = (int)k->rows.n - 1;
            }
        } else
            skip = e && (el_is(n, T_select) || el_is(n, T_datalist));
        n = skip ? node_next_skip(n, &s->n) : node_next(n, &s->n);
    }
    buf_free(&b);
}

/**
 * Fill a popup with the suggestions of a datalist, filtered by the typed text if asked.
 * @param k (Popup*)
 * @param filter (bool)
 * @return (void)
 */
static void rows_of_list(Popup* k, bool filter) {
    Element* d = input_datalist(k->owner);
    Buf l = {0}, val = {0};
    Str typed = control_shown(k->owner);
    for (Node* n = d ? &d->n : NULL; n && k->rows.n < 500; n = node_next(n, &d->n)) {
        if (!el_is(n, T_option) || option_disabled((Element*)n))
            continue;
        Element* o = (Element*)n;
        l.n = val.n = 0;
        buf_puts(&val, control_value(o));
        option_label(o, &l);
        if (!val.n || (filter && typed.n && !has_folded(buf_str(&val), typed, false) &&
                       !has_folded(buf_str(&l), typed, false)))
            continue;
        vec_push(&k->rows,
                 (Row){.kind  = ROW_OPTION,
                       .opt   = o,
                       .label = own(buf_str(&val)),
                       .note  = l.n && !str_eq(buf_str(&l), buf_str(&val)) ? own(buf_str(&l))
                                                                           : (Str){0}});
    }
    buf_free(&l);
    buf_free(&val);
}

/**
 * Lay out the rows and place the popup below its control, or above for lack of room.
 * @param top (Page*)
 * @param k (Popup*)
 * @return (void)
 */
static void put_in_place(Page* top, Popup* k) {
    f32 w, h, wide = 0, row = MAX(roundf(k->cs->font_size * 1.5f), 18);
    page_view_size(top, &w, &h);
    Box* b = box_of(&k->owner->n);
    Rect o = b ? box_page_rect(b, true) : (Rect){0};
    rect_to_top(k->v, &o);
    if (k->pick)
        picker_size(k->pick, &k->r.w, &k->r.h);
    if (k->pick || k->kind == POP_NOTE) {
        const bool over = o.y + o.h + 4 + k->r.h > h - 4 && o.y - 4 - k->r.h >= 4;
        k->r.y          = over ? o.y - 4 - k->r.h : o.y + o.h + 4;
        k->r.y          = CLAMP(k->r.y, 4, MAX(4, h - k->r.h - 4));
        k->r.x          = k->cs->direction == 1 ? o.x + o.w - k->r.w : o.x;
        k->r.x          = CLAMP(k->r.x, 4, MAX(4, w - k->r.w - 4));
        return;
    }
    k->total = 0;
    {
        for (size_t i = 0; i < k->rows.n; i++) {
            Row* r = &k->rows.p[i];
            r->y   = k->total;
            r->h   = r->kind == ROW_LINE ? 9 : row;
            k->total += r->h;
            if (i < 1000)
                wide =
                    MAX(wide, label_width(k->v, k->cs, r->label, r->kind == ROW_GROUP) +
                                  (r->note.n ? label_width(k->v, k->cs, r->note, false) + 24 : 0) +
                                  (r->inner ? 12 : 0));
        }
        wide += 2 * PAD + (k->kind == POP_SELECT ? 30 : 12);
    }
    f32 below = h - o.y - o.h - 4, above = o.y - 4, want = k->total + 2 * PAD,
        room = MAX(below, above);
    bool up  = want > below && above > below;
    f32 hh   = MIN(want, MAX(MIN(room, 30 * row), row + 2 * PAD));
    k->r = (Rect){o.x, up ? o.y - hh - 1 : o.y + o.h + 1, CLAMP(MAX(wide, o.w), 30, MAX(30, w - 8)),
                  hh};
    k->r.x    = CLAMP(k->r.x, 4, MAX(4, w - k->r.w - 4));
    k->scroll = CLAMP(k->scroll, 0, MAX(0, want - hh));
}

/**
 * Scroll the popup so that row i can be seen.
 * @param k (Popup*)
 * @param i (int)
 * @return (void)
 */
static void show(Popup* k, int i) {
    if (i < 0 || (size_t)i >= k->rows.n)
        return;
    const Row* r = &k->rows.p[i];
    f32 view     = k->r.h - 2 * PAD;
    if (r->y < k->scroll)
        k->scroll = r->y;
    else if (r->y + r->h > k->scroll + view)
        k->scroll = r->y + r->h - view;
}

/**
 * Describe the option of a list that the keyboard is at: "Berlin, 2 of 5".
 * @param k (const Popup*)
 * @param out (Buf*)
 * @return (void)
 */
static void say_row(const Popup* k, Buf* out) {
    int at = 0, n = 0;
    Str group = {0};
    for (int i = 0; (size_t)i < k->rows.n; i++) {
        const Row* r = &k->rows.p[i];
        n += r->kind == ROW_OPTION;
        at += r->kind == ROW_OPTION && i <= k->at;
        if (r->kind == ROW_GROUP && i < k->at)
            group = r->label;
    }
    if (k->at < 0 || (size_t)k->at >= k->rows.n) {
        buf_printf(out, n == 1 ? "%d suggestion" : "%d suggestions", n);
        return;
    }
    const Row* r = &k->rows.p[k->at];
    buf_printf(out, STR_FMT, STR_ARG(r->label));
    if (r->note.n)
        buf_printf(out, ", " STR_FMT, STR_ARG(r->note));
    if (r->inner && group.n)
        buf_printf(out, ", " STR_FMT, STR_ARG(group));
    buf_printf(out, ", %d of %d", at, n);
}

/**
 * Have a screen reader say where the keyboard is in a picker or a list.
 * @param top (Page*)
 * @return (void)
 */
static void announce(Page* top) {
    const Popup* k = open_one(top);
    if (!k || !top->h.say || k->kind == POP_NOTE)
        return;
    Buf b = {0};
    if (k->pick)
        picker_say(k->pick, &b);
    else
        say_row(k, &b);
    top->h.say(top->h.ud, buf_str(&b));
    buf_free(&b);
}

/**
 * Open the popup of a select, color input or datalist; no change when e has none.
 * @param v (View*)
 * @param e (Element*)
 * @param filter (bool)
 * @return (void)
 */
void popup_open(View* v, Element* e, bool filter) {
    Page* top = root_of(v->p);
    if (!in_view(v, e) || !box_of(&e->n))
        return;
    ControlType t = control_type(e);
    bool list     = t != CTL_SELECT && input_datalist(e);
    if (sel_is_disabled(e) || (t != CTL_SELECT && !control_mutable(e)) ||
        (t == CTL_SELECT && select_is_list(e)) || (t != CTL_SELECT && !picker_fits(t) && !list))
        return;
    popup_free(top);
    Popup* k = xcalloc(1, sizeof *k);
    k->v     = v;
    k->owner = e;
    k->at    = -1;
    k->t0    = now_ms();
    k->kind  = t == CTL_SELECT ? POP_SELECT : picker_fits(t) ? POP_PICKER : POP_DATALIST;
    k->cs    = box_of(&e->n)->cs;
    style_ref(k->cs);
    k->dark = k->cs->dark || view_darkens(v);
    if (k->kind == POP_SELECT)
        rows_of_select(k);
    else if (k->kind == POP_PICKER) {
        k->pick = picker_new(e, k->dark);
        k->was  = own(control_shown(e));
    } else if (list)
        rows_of_list(k, filter);
    pointer_of(top)->popup = k;
    if (k->kind == POP_DATALIST && !k->rows.n) {
        shut(top);
        return;
    }
    pointer_of(top)->typed.n = 0;
    put_in_place(top, k);
    show(k, k->at);
    page_mark_dirty(top);
    announce(top);
}

/**
 * Draw a line of a note in the font of the system; an empty rect only measures.
 * @param v (View*)
 * @param c (Canvas*)
 * @param s (Str)
 * @param r (Rect)
 * @param col (Color)
 * @param align (int) as for draw_text
 * @return (f32) its width
 */
static f32 note_text(View* v, Canvas* c, Str s, Rect r, Color col, int align) {
    const Atom families[] = {ATOM("system-ui"), ATOM("sans-serif")};
    const FontDesc d      = {
             .families = families, .nfamilies = 2, .size = 13, .weight = 400, .stretch = 100};
    return draw_text(v, c, &d, s, r, col, align);
}

/**
 * Take the first line off a text: up to a line break, or what fits, if possible whole words.
 * @param v (View*)
 * @param s (Str*) the rest is left in it
 * @param room (f32) the most width that a line may have
 * @param wide (f32*) made as wide as the line if that is wider
 * @return (Str)
 */
static Str note_line(View* v, Str* s, f32 room, f32* wide) {
    size_t end = 0, word = 0;
    f32 w = 0, word_w = 0;
    while (end < s->n && s->p[end] != '\n') {
        const char* next = s->p + end;
        utf8_next(&next, s->p + s->n);
        const size_t to = (size_t)(next - s->p);
        if (s->p[end] == ' ') {
            word   = end;
            word_w = w;
        }
        const f32 x = note_text(v, NULL, str_sub(*s, 0, to), (Rect){0}, (Color){0}, 0);
        if (x > room && end) {
            end = word ? word : end;
            w   = word ? word_w : w;
            break;
        }
        end = to;
        w   = x;
    }
    Str line = str_sub(*s, 0, end);
    while (end < s->n && (s->p[end] == ' ' || s->p[end] == '\n'))
        end++;
    *s    = str_sub(*s, end, s->n);
    *wide = MAX(*wide, MIN(w, room));
    return line;
}

/**
 * Say at a control what is wrong with it. The text may come from the page.
 * @param p (Page*)
 * @param control (Element*)
 * @param text (Str)
 * @return (void)
 */
void page_tell_invalid(Page* p, Element* control, Str text) {
    text = str_trim(str_cut(str_trim(text), NOTE_MAX));
    if (!p || p->dead || !text.n || !in_view(p->v, control) || !box_of(&control->n))
        return;
    f32 w, h;
    Page* top = root_of(p);
    popup_free(top);
    page_view_size(top, &w, &h);
    const f32 room = CLAMP(w - 2 * NOTE_X - 8, 60, NOTE_WIDE);
    Popup* k       = xcalloc(1, sizeof *k);
    k->v           = p->v;
    k->owner       = control;
    k->kind        = POP_NOTE;
    k->at          = -1;
    k->cs          = box_of(&control->n)->cs;
    style_ref(k->cs);
    k->dark  = k->cs->dark || view_darkens(p->v);
    Str rest = text;
    while (rest.n && k->rows.n < NOTE_LINES)
        vec_push(&k->rows, (Row){.off = true, .label = own(note_line(p->v, &rest, room, &k->r.w))});
    if (rest.n) {
        Row* last = &k->rows.p[k->rows.n - 1];
        Buf b     = {0};
        buf_puts(&b, last->label);
        buf_puts(&b, S("\u2026"));
        free((char*)last->label.p);
        last->label = own(buf_str(&b));
        buf_free(&b);
        k->r.w = MAX(k->r.w, room);
    }
    k->r.w                 = ceilf(k->r.w) + 2 * NOTE_X;
    k->r.h                 = (f32)(k->rows.n * NOTE_LINE + 2 * NOTE_Y);
    pointer_of(top)->popup = k;
    put_in_place(top, k);
    page_mark_dirty(top);
    if (top->h.say)
        top->h.say(top->h.ud, text);
}

/**
 * Tell whether a note is on show that says what is wrong with a field.
 * @param top (const Page*)
 * @return (bool)
 */
bool page_tells(const Page* top) {
    return top->ptr && top->ptr->popup && top->ptr->popup->kind == POP_NOTE;
}

/**
 * Take the note away: something was filled in for the user.
 * @param top (Page*)
 * @return (void)
 */
void popup_answered(Page* top) {
    if (page_tells(top))
        shut(top);
}

/**
 * Follow the control after a layout, or close the popup when it is gone.
 * @param top (Page*)
 * @return (void)
 */
void popup_update(Page* top) {
    Popup* k = open_one(top);
    if (!k)
        return;
    if (!in_view(k->v, k->owner) || !box_of(&k->owner->n) || !focusable(k->v, k->owner, false)) {
        shut(top);
        return;
    }
    k->dark = box_of(&k->owner->n)->cs->dark || view_darkens(k->v);
    put_in_place(top, k);
}

/**
 * Do what came of an event in a picker.
 * @param top (Page*)
 * @param r (int) a PickResult
 * @return (bool) false when the event is not used up
 */
static bool picked(Page* top, int r) {
    Popup* k       = open_one(top);
    View* v        = k->v;
    Element* owner = keep(k->owner);
    Str value      = {0};
    if (r == PICK_LIVE || r == PICK_DONE || (r == PICK_LEAVE && k->pick->moved))
        value = own(picker_value(k->pick));
    if (r != PICK_NOTHING)
        page_mark_dirty(top);
    if (r >= PICK_DONE)
        shut(top);
    if (r == PICK_LIVE)
        field_try(v, owner, value);
    else if (value.p)
        field_pick(v, owner, value);
    else if (r >= PICK_DONE)
        field_commit(v, owner);
    if (value.p && in_view(v, owner) && control_is_text(control_type(owner)))
        control_set_range(owner, 0, (u32)control_shown(owner).n, 0);
    free((char*)value.p);
    drop(owner);
    return r < PICK_SHUT;
}

/**
 * Close a picker and put back what the field had when it opened.
 * @param top (Page*)
 * @return (void)
 */
static void give_up(Page* top) {
    Popup* k       = open_one(top);
    View* v        = k->v;
    Element* owner = keep(k->owner);
    Str was        = own(k->was);
    shut(top);
    if (in_view(v, owner) && !str_eq(control_shown(owner), was))
        field_pick(v, owner, was);
    free((char*)was.p);
    drop(owner);
}

/**
 * Select an option for the user and fire input and change, if it is another one.
 * @param v (View*)
 * @param sel (Element*)
 * @param o (Element*)
 * @return (void)
 */
static void take_option(View* v, Element* sel, Element* o) {
    if (!in_view(v, sel) || option_select(o) != sel)
        return;
    int i = 0;
    for (Element* x = select_next(sel, NULL); x && x != o; x = select_next(sel, x))
        i++;
    if (select_index(sel) == i)
        return;
    keep(sel);
    select_set_index(sel, i);
    Control* c = control_of(sel);
    c->by_user = c->touched = true;
    fire(v, &sel->n, "input", true, false);
    if (in_view(v, sel))
        fire(v, &sel->n, "change", true, false);
    drop(sel);
}

/**
 * Close the popup and take row or color i as the value.
 * @param top (Page*)
 * @param i (int)
 * @return (void)
 */
static void choose(Page* top, int i) {
    Popup* k = open_one(top);
    if (!k)
        return;
    View* v        = k->v;
    Element* owner = keep(k->owner);
    if (i >= 0 && (size_t)i < k->rows.n && !k->rows.p[i].off) {
        Element* o   = keep(k->rows.p[i].opt);
        PopKind kind = k->kind;
        Str text     = own(k->rows.p[i].label);
        shut(top);
        if (kind == POP_SELECT)
            take_option(v, owner, o);
        else
            field_pick(v, owner, text);
        free((char*)text.p);
        drop(o);
    } else
        shut(top);
    drop(owner);
}

/**
 * Close the popup; commit takes the current row first.
 * @param top (Page*)
 * @param commit (bool)
 * @return (void)
 */
void popup_close(Page* top, bool commit) {
    Popup* k = open_one(top);
    if (!k)
        return;
    if (k->pick)
        picked(top, PICK_SHUT);
    else if (commit)
        choose(top, k->at);
    else
        shut(top);
}

/**
 * Tell whether tab point x, y is on the popup.
 * @param k (const Popup*)
 * @param x (f32)
 * @param y (f32)
 * @return (bool)
 */
static bool inside(const Popup* k, f32 x, f32 y) {
    return x >= k->r.x && y >= k->r.y && x < k->r.x + k->r.w && y < k->r.y + k->r.h;
}

/**
 * Return the row at x, y that can be chosen, or -1.
 * @param k (const Popup*)
 * @param x (f32)
 * @param y (f32)
 * @return (int)
 */
static int row_at(const Popup* k, f32 x, f32 y) {
    if (!inside(k, x, y))
        return -1;
    x -= k->r.x + PAD;
    y -= k->r.y + PAD;
    y += k->scroll;
    for (size_t i = 0; i < k->rows.n; i++)
        if (y >= k->rows.p[i].y && y < k->rows.p[i].y + k->rows.p[i].h)
            return k->rows.p[i].off ? -1 : (int)i;
    return -1;
}

/**
 * Handle the mouse: phase 0 move, 1 down, 2 up; true when the popup used it up.
 * @param top (Page*)
 * @param m (const MouseInfo*)
 * @param phase (int)
 * @return (bool)
 */
bool popup_mouse(Page* top, const MouseInfo* m, int phase) {
    Popup* k = open_one(top);
    if (!k)
        return false;
    f32 x = m->x / top->zoom, y = m->y / top->zoom;
    bool in = inside(k, x, y), modal = popup_modal(top);
    if (k->kind == POP_NOTE) {
        if (phase == 1)
            shut(top);
        return in && phase == 1;
    }
    if (k->pick && (in || phase != 1)) {
        const bool held = k->pick->held.what;
        picked(top, picker_mouse(k->pick, x - k->r.x, y - k->r.y, phase));
        return in || held || phase == 0;
    }
    int i = row_at(k, x, y);
    if (phase == 0) {
        if (in && i >= 0 && i != k->at) {
            k->at = i;
            page_mark_dirty(top);
        }
        if (in)
            k->moved = true;
        return in || modal;
    }
    if (phase == 1) {
        if (in)
            return true;
        popup_close(top, false);
        return modal;
    }
    if (!in)
        return false;
    if (i >= 0 && (k->moved || now_ms() - k->t0 > 300))
        choose(top, i);
    return true;
}

/**
 * Scroll the popup under the mouse; true keeps the wheel from the page.
 * @param top (Page*)
 * @param dy (f32)
 * @return (bool)
 */
bool popup_wheel(Page* top, f32 dy) {
    Popup* k = open_one(top);
    if (!k)
        return false;
    if (!inside(k, top->ptr->x, top->ptr->y)) {
        if (!popup_modal(top))
            shut(top);
        return k == open_one(top);
    }
    if (k->kind == POP_NOTE) {
        shut(top);
        return false;
    }
    if (k->pick) {
        if (picker_wheel(k->pick, top->ptr->x - k->r.x, top->ptr->y - k->r.y, dy))
            page_mark_dirty(top);
        return true;
    }
    k->scroll = CLAMP(k->scroll + dy, 0, MAX(0, k->total + 2 * PAD - k->r.h));
    page_mark_dirty(top);
    return true;
}

/**
 * Return the n-th enabled row from `from` in the direction of step, or the last one found.
 * @param k (const Popup*)
 * @param from (int)
 * @param step (int)
 * @param n (int)
 * @return (int)
 */
static int next_row(const Popup* k, int from, int step, int n) {
    int last = k->at;
    for (int i = from + step; i >= 0 && (size_t)i < k->rows.n && n > 0; i += step)
        if (!k->rows.p[i].off) {
            last = i;
            n--;
        }
    return last;
}

/**
 * Find the row that a command leads to in a list popup; the ends are only for a modal one.
 * @param k (Popup*)
 * @param cmd (Str)
 * @param modal (bool)
 * @return (int) -2 for other commands
 */
static int row_target(Popup* k, Str cmd, bool modal) {
    enum { PAGE = 10 };

    int n = (int)k->rows.n, below = k->at < 0 ? n : k->at;
    if (str_eq(cmd, S("moveDown")))
        return next_row(k, k->at, 1, 1);
    if (str_eq(cmd, S("moveUp")))
        return next_row(k, below, -1, 1);
    if (str_eq(cmd, S("pageDown")) || str_eq(cmd, S("scrollPageDown")))
        return next_row(k, k->at, 1, PAGE);
    if (str_eq(cmd, S("pageUp")) || str_eq(cmd, S("scrollPageUp")))
        return next_row(k, below, -1, PAGE);
    if (!modal)
        return -2;
    if (str_ends(cmd, S("ToBeginningOfDocument")) || str_ends(cmd, S("ToBeginningOfLine")))
        return next_row(k, -1, 1, 1);
    if (str_ends(cmd, S("ToEndOfDocument")) || str_ends(cmd, S("ToEndOfLine")))
        return next_row(k, n, -1, 1);
    return -2;
}

/**
 * Handle an editing command; true when the popup used it up.
 * @param top (Page*)
 * @param cmd (Str)
 * @return (bool)
 */
bool popup_command(Page* top, Str cmd) {
    Popup* k = open_one(top);
    if (!k)
        return false;
    bool modal = popup_modal(top), cancel = str_eq(cmd, S("cancelOperation"));
    if (cancel || k->kind == POP_NOTE) {
        if (k->pick)
            give_up(top);
        else
            shut(top);
        return cancel;
    }
    if (k->pick) {
        const bool used = picked(top, picker_command(k->pick, cmd));
        announce(top);
        return used;
    }
    if (str_starts(cmd, S("insertNewline")) || str_eq(cmd, S("insertTab")) ||
        str_eq(cmd, S("insertBacktab"))) {
        bool some = k->at >= 0, enter = !str_ends(cmd, S("ab"));
        if (some && (enter || modal))
            choose(top, k->at);
        else
            shut(top);
        return enter && (some || modal);
    }
    int to = row_target(k, cmd, modal);
    if (to == -2)
        return modal;
    k->at = to;
    show(k, to);
    page_mark_dirty(top);
    announce(top);
    return true;
}

/**
 * What has been typed within a second counts together; the same letter again goes on to the next
 * option.
 * @param top (Page*)
 * @param text (Str)
 * @param same (bool*)
 * @return (Str)
 */
static Str typed(Page* top, Str text, bool* same) {
    Pointer* q = pointer_of(top);
    f64 now    = now_ms();
    if (now - q->typed_t > 1000)
        q->typed.n = 0;
    q->typed_t = now;
    *same      = q->typed.n && text.n;
    for (size_t i = 0; i < q->typed.n && *same; i++)
        *same = q->typed.p[i] == text.p[i % text.n];
    if (*same)
        return text;
    if (q->typed.n < 200)
        buf_puts(&q->typed, text);
    return buf_str(&q->typed);
}

/**
 * Find an option by typing, or take it with space; false when no menu is open.
 * @param top (Page*)
 * @param text (Str)
 * @return (bool)
 */
bool popup_type(Page* top, Str text) {
    Popup* k = open_one(top);
    if (k && k->kind == POP_NOTE)
        shut(top);
    if (!popup_modal(top))
        return false;
    if (k->pick)
        return picked(top, picker_type(k->pick, text));
    if (str_eq(text, S(" ")) && now_ms() - top->ptr->typed_t > 1000) {
        popup_close(top, true);
        return true;
    }
    bool same;
    Str t = typed(top, text, &same);
    int n = (int)k->rows.n;
    for (int i = 0, from = MAX(k->at, 0) + (same || t.n == text.n); i < n; i++) {
        int j = (from + i) % n;
        if (k->rows.p[j].off || !has_folded(k->rows.p[j].label, t, true))
            continue;
        k->at = j;
        show(k, j);
        page_mark_dirty(top);
        announce(top);
        break;
    }
    return true;
}

/**
 * Draw the open popup of a tab over the page.
 * @param top (Page*)
 * @param c (Canvas*)
 * @return (void)
 */
void popup_paint(Page* top, Canvas* c) {
    Popup* k = open_one(top);
    if (!k)
        return;
    Rect r = k->r;
    if (k->pick) {
        picker_paint(k->pick, k->v, c, r);
        return;
    }
    Color bg   = k->dark ? (Color){0.184f, 0.188f, 0.204f, 1} : (Color){1, 1, 1, 1},
          ink  = k->dark ? (Color){0.93f, 0.93f, 0.93f, 1} : (Color){0.1f, 0.1f, 0.1f, 1},
          edge = k->dark ? (Color){0.36f, 0.36f, 0.37f, 1} : (Color){0.78f, 0.78f, 0.78f, 1};
    Color weak = ink, hot = picker_habits.accent;
    weak.a     = 0.45f;
    f32 rad[8] = {6, 6, 6, 6, 6, 6, 6, 6};
    canvas_draw_shadow(c, (Rect){r.x, r.y + 3, r.w, r.h}, rad, 6, (Color){0, 0, 0, 0.28f}, NULL,
                       false);
    Path p = {0};
    path_rrect(&p, r, rad);
    Paint q = paint_color(bg);
    canvas_fill_path(c, &p, false, &q);
    q.color = edge;
    canvas_stroke_path(c, &p, &(Stroke){.width = 1, .miter = 4}, &q);
    path_free(&p);
    if (k->kind == POP_NOTE) {
        for (size_t i = 0; i < k->rows.n; i++)
            note_text(k->v, c, k->rows.p[i].label,
                      (Rect){r.x + NOTE_X, r.y + NOTE_Y + (f32)(i * NOTE_LINE), r.w - 2 * NOTE_X,
                             NOTE_LINE},
                      ink, k->cs->direction == 1 ? 2 : 0);
        return;
    }
    canvas_save(c);
    canvas_clip_rect(c, (Rect){r.x + 1, r.y + PAD, r.w - 2, r.h - 2 * PAD});
    for (size_t i = 0; i < k->rows.n; i++) {
        const Row* w = &k->rows.p[i];
        f32 y        = r.y + PAD + w->y - k->scroll;
        if (y + w->h < r.y || y > r.y + r.h)
            continue;
        if (w->kind == ROW_LINE) {
            q.color = edge;
            canvas_fill_rect(c, (Rect){r.x + 10, y + w->h / 2, r.w - 20, 1}, &q);
            continue;
        }
        bool on = (int)i == k->at;
        if (on) {
            Path h = {0};
            path_rrect(&h, (Rect){r.x + PAD, y, r.w - 2 * PAD, w->h},
                       (f32[8]){4, 4, 4, 4, 4, 4, 4, 4});
            q.color = hot;
            canvas_fill_path(c, &h, false, &q);
            path_free(&h);
        }
        Color col = on ? picker_habits.on_accent : w->off && w->kind != ROW_GROUP ? weak : ink;
        f32 x     = r.x + PAD + (k->kind == POP_SELECT ? 20 : 6) + (w->inner ? 12 : 0);
        if (k->kind == POP_SELECT && w->opt && option_selected(w->opt)) {
            Path t = {0};
            f32 cx = r.x + PAD + 10, cy = y + w->h / 2;
            path_move(&t, cx - 4, cy);
            path_line(&t, cx - 1, cy + 3);
            path_line(&t, cx + 4, cy - 4);
            q.color = col;
            canvas_stroke_path(c, &t, &(Stroke){.width = 1.6f, .miter = 4}, &q);
            path_free(&t);
        }
        draw_label(k->v, c, k->cs, w->label, (Rect){x, y, r.x + r.w - PAD - x, w->h}, col, 0,
                   w->kind == ROW_GROUP);
        if (w->note.n)
            draw_label(k->v, c, k->cs, w->note, (Rect){x, y, r.x + r.w - PAD - 6 - x, w->h},
                       on ? col : weak, 2, false);
    }
    f32 view = r.h - 2 * PAD;
    if (k->total > view + 0.5f) {
        q.color = weak;
        f32 h   = MAX(20, view * view / k->total);
        canvas_fill_rect(
            c, (Rect){r.x + r.w - 6, r.y + PAD + (view - h) * k->scroll / (k->total - view), 3, h},
            &q);
    }
    canvas_restore(c);
}

/**
 * Hash which options of a select are selected, to notice changes.
 * @param s (Element*)
 * @return (u64)
 */
static u64 selection_of(Element* s) {
    u64 h = 1469598103934665603ull;
    for (Element* o = select_next(s, NULL); o; o = select_next(s, o))
        h = (h ^ (u64)option_selected(o)) * 1099511628211ull;
    return h;
}

/**
 * Return the index of an option in its select, or -1.
 * @param s (Element*)
 * @param o (Element*)
 * @return (int)
 */
static int option_number(Element* s, Element* o) {
    int i = 0;
    for (Element* x = select_next(s, NULL); x; x = select_next(s, x), i++)
        if (x == o)
            return i;
    return -1;
}

/**
 * Return the enabled option of a list box nearest to client height y, or NULL.
 * @param v (View*)
 * @param s (Element*)
 * @param x (f32)
 * @param y (f32)
 * @return (Element*)
 */
static Element* option_near(View* v, Element* s, f32 x, f32 y) {
    Element* best = NULL;
    f32 d         = INFINITY;
    UNUSED(x);
    y += v->sy;
    for (Element* o = select_next(s, NULL); o; o = select_next(s, o)) {
        Box* b = box_of(&o->n);
        if (!b || option_disabled(o))
            continue;
        Rect r = box_page_rect(b, true);
        f32 k  = y < r.y ? r.y - y : y >= r.y + r.h ? y - r.y - r.h : -1;
        if (k < d) {
            d    = k;
            best = o;
        }
        if (k < 0)
            break;
    }
    return best;
}

/**
 * Select the enabled options from..to; `others` leaves the rest as they are.
 * @param s (Element*)
 * @param from (int)
 * @param to (int)
 * @param others (bool)
 * @return (void)
 */
static void select_run(Element* s, int from, int to, bool others) {
    int i = 0, a = MIN(from, to), b = MAX(from, to);
    for (Element* o = select_next(s, NULL); o; o = select_next(s, o), i++) {
        bool in = i >= a && i <= b && !option_disabled(o);
        if (in != option_selected(o) && (in || !others))
            option_set_selected(o, in);
    }
}

/**
 * Handle the mouse on a list box; false when it has no option to hit.
 * @param v (View*)
 * @param s (Element*)
 * @param x (f32)
 * @param y (f32)
 * @param down (bool)
 * @param shift (bool)
 * @param meta (bool)
 * @return (bool)
 */
bool list_mouse(View* v, Element* s, f32 x, f32 y, bool down, bool shift, bool meta) {
    Element* o = option_near(v, s, x, y);
    Control* c = control_of(s);
    if (down)
        pointer_of(v->p)->list_sig = selection_of(s);
    if (!o)
        return false;
    if (down) {
        Rect r = box_page_rect(box_of(&o->n), true);
        if (y + v->sy < r.y || y + v->sy >= r.y + r.h)
            return true;
    }
    int i     = option_number(s, o);
    bool many = el_has(s, A_multiple);
    if (!many) {
        if (!option_selected(o))
            option_set_selected(o, true);
        c->active = i;
    } else if (down && meta) {
        option_set_selected(o, !option_selected(o));
        c->active = i;
    } else if (shift)
        select_run(s, c->active, i, false);
    else {
        select_run(s, i, i, false);
        c->active = i;
    }
    if (!down)
        page_scroll_into_view(v->p, o, S("nearest"), S("nearest"), false);
    return true;
}

/**
 * Fire input and change for a selection made by the user.
 * @param v (View*)
 * @param s (Element*)
 * @return (void)
 */
static void list_events(View* v, Element* s) {
    Control* c = control_of(s);
    c->by_user = c->touched = true;
    keep(s);
    fire(v, &s->n, "input", true, false);
    if (in_view(v, s))
        fire(v, &s->n, "change", true, false);
    drop(s);
}

/**
 * End a mouse selection in a list box, firing events if it changed anything.
 * @param v (View*)
 * @param s (Element*)
 * @return (void)
 */
void list_done(View* v, Element* s) {
    if (selection_of(s) != pointer_of(v->p)->list_sig)
        list_events(v, s);
}

typedef struct {
    VEC(Element*) options;
    VEC(int) at;
    int first, last;
    int count;
} ListRows;

/**
 * Get how many rows a command moves in a list box; 0 for other commands.
 * @param cmd (Str)
 * @return (int)
 */
static int list_step(Str cmd) {
    static const struct {
        const char* cmd;
        int step;
    } steps[] = {{"moveDown", 1},
                 {"moveRight", 1},
                 {"moveUp", -1},
                 {"moveLeft", -1},
                 {"scrollPageDown", 5},
                 {"pageDown", 5},
                 {"scrollPageUp", -5},
                 {"pageUp", -5},
                 {"scrollToEndOfDocument", 1 << 20},
                 {"moveToEndOfDocument", 1 << 20},
                 {"moveToEndOfLine", 1 << 20},
                 {"scrollToBeginningOfDocument", -(1 << 20)},
                 {"moveToBeginningOfDocument", -(1 << 20)},
                 {"moveToBeginningOfLine", -(1 << 20)}};

    for (size_t i = 0; i < ARRAY_LEN(steps); i++)
        if (str_eq(cmd, str_c(steps[i].cmd)))
            return steps[i].step;
    return 0;
}

/**
 * Collect the options of a list box; the caller frees both lists.
 * @param s (Element*)
 * @return (ListRows)
 */
static ListRows list_rows(Element* s) {
    ListRows r = {.first = -1, .last = -1};
    for (Element* o = select_next(s, NULL); o; o = select_next(s, o), r.count++) {
        if (option_selected(o)) {
            if (r.first < 0)
                r.first = r.count;
            r.last = r.count;
        }
        if (!option_disabled(o)) {
            vec_push(&r.options, o);
            vec_push(&r.at, r.count);
        }
    }
    return r;
}

/**
 * Find the option some rows after or before one, stopping at the ends.
 * @param r (const ListRows*)
 * @param from (int) index among all options
 * @param step (int) not 0
 * @return (int) index in r, or -1 when no option can be chosen
 */
static int list_target(const ListRows* r, int from, int step) {
    int n = (int)r->at.n;
    if (step > 0) {
        for (int j = 0; j < n; j++)
            if (r->at.p[j] > from)
                return MIN(j + step - 1, n - 1);
        return n - 1;
    }
    for (int j = n; j-- > 0;)
        if (r->at.p[j] < from)
            return MAX(j + step + 1, 0);
    return n ? 0 : -1;
}

/**
 * Move the end of the selection that is on the far side of the anchor, or select one option.
 * @param v (View*)
 * @param s (Element*)
 * @param step (int) not 0
 * @param extend (bool)
 * @return (void)
 */
static void list_move(View* v, Element* s, int step, bool extend) {
    Control* c = control_of(s);
    ListRows r = list_rows(s);
    int from   = c->active == r.first ? r.last : r.first;
    if (r.first < 0)
        from = step > 0 ? -1 : r.count;
    int k = list_target(&r, from, step);
    if (k >= 0) {
        if (!extend || r.first < 0)
            c->active = r.at.p[k];
        select_run(s, c->active, r.at.p[k], false);
        page_scroll_into_view(v->p, r.options.p[k], S("nearest"), S("nearest"), false);
    }
    vec_free(&r.options);
    vec_free(&r.at);
}

/**
 * Move or extend the selection of a list box; false when cmd is none of its commands.
 * @param v (View*)
 * @param s (Element*)
 * @param cmd (Str)
 * @return (bool)
 */
bool list_command(View* v, Element* s, Str cmd) {
    bool extend = str_ends(cmd, S("AndModifySelection")), many = el_has(s, A_multiple);
    if (extend)
        cmd = str_sub(cmd, 0, cmd.n - 18);
    u64 was = selection_of(s);
    if (sel_is_disabled(s))
        return false;
    if (many && str_eq(cmd, S("selectAll")))
        select_run(s, 0, INT32_MAX, false);
    else {
        int step = list_step(cmd);
        if (!step)
            return false;
        list_move(v, s, step, extend && many);
    }
    if (selection_of(s) != was)
        list_events(v, s);
    return true;
}

/**
 * Select the option that starts with what is typed on a closed select or list box.
 * @param v (View*)
 * @param s (Element*)
 * @param text (Str)
 * @return (bool)
 */
bool select_typed(View* v, Element* s, Str text) {
    if (sel_is_disabled(s))
        return false;
    bool same,
        start = pointer_of(v->p)->typed.n == 0 || now_ms() - pointer_of(v->p)->typed_t > 1000;
    Str t     = typed(root_of(v->p), text, &same);
    int n = 0, at = select_index(s);
    Els o = {0};
    for (Element* x = select_next(s, NULL); x; x = select_next(s, x), n++)
        vec_push(&o, x);
    Element* hit = NULL;
    Buf l        = {0};
    for (int i = 0, from = MAX(at, 0) + (same || start ? 1 : 0); i < n && !hit; i++) {
        Element* x = o.p[(from + i) % n];
        l.n        = 0;
        option_label(x, &l);
        if (!option_disabled(x) && has_folded(buf_str(&l), t, true))
            hit = x;
    }
    buf_free(&l);
    vec_free(&o);
    if (!hit)
        return false;
    if (select_is_list(s)) {
        u64 was = selection_of(s);
        int i   = option_number(s, hit);
        select_run(s, i, i, false);
        control_of(s)->active = i;
        page_scroll_into_view(v->p, hit, S("nearest"), S("nearest"), false);
        if (selection_of(s) != was)
            list_events(v, s);
    } else
        take_option(v, s, hit);
    return true;
}
