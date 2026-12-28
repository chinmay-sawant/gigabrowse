#include "input.h"

typedef enum { KIND_OTHER, KIND_TYPE, KIND_BACK, KIND_FORWARD } EditKind;

typedef struct Undo {
    size_t at;
    Buf out, in;
    u32 sel_a, sel_b;
    u8 kind;
} Undo;

typedef struct Edit {
    VEC(Undo) list;
    size_t pos, bytes;
    bool open;
    bool composing;
    u32 comp_a, comp_n;
    Buf comp_old;
    u32 comp_sa, comp_sb;
    f32 goal;
    bool has_goal;
} Edit;

/**
 * Convert a byte offset in s to UTF-16 units.
 * @param s (Str)
 * @param byte (size_t)
 * @return (u32)
 */
u32 off16(Str s, size_t byte) { return (u32)utf8_to_utf16_len(str_sub(s, 0, byte)); }

/**
 * Return the start of the UTF-8 character that ends at byte i; 0 at the start.
 * @param s (Str)
 * @param i (size_t)
 * @return (size_t)
 */
static size_t char_before(Str s, size_t i) {
    if (i)
        i--;
    while (i && ((u8)s.p[i] & 0xC0) == 0x80)
        i--;
    return i;
}

/**
 * Return a place at or before i where a word may start, at most about 4096 bytes back.
 * @param s (Str)
 * @param i (size_t)
 * @return (size_t)
 */
static size_t word_base(Str s, size_t i) {
    size_t from = i > 4096 ? i - 4096 : 0;
    while (i > from && !ch_ws((u8)s.p[i - 1]))
        i--;
    while (i && i < s.n && ((u8)s.p[i] & 0xC0) == 0x80)
        i--;
    return i;
}

/**
 * Tell whether bytes [a, b) hold a letter or digit, so that they count as a word.
 * @param s (Str)
 * @param a (size_t)
 * @param b (size_t)
 * @return (bool)
 */
static bool wordy(Str s, size_t a, size_t b) {
    for (const char *p = s.p + a, *e = s.p + b; p < e;) {
        u32 cp = utf8_next(&p, e);
        if (uc_id_continue(cp) && cp != '_')
            return true;
    }
    return false;
}

/**
 * Return the byte offset one word on: the end of a word forward, its start backward.
 * @param s (Str)
 * @param from (size_t)
 * @param forward (bool)
 * @return (size_t)
 */
size_t text_word(Str s, size_t from, bool forward) {
    if (forward) {
        for (size_t a = word_base(s, from), b; a < s.n; a = b) {
            b = uc_next_word(s, a);
            if (b <= a)
                b = a + 1;
            if (b > from && wordy(s, a, b))
                return b;
        }
        return s.n;
    }
    while (from > 0) {
        size_t c = from;
        while (c > 0 && ch_ws((u8)s.p[c - 1]))
            c--;
        if (!c)
            return 0;
        size_t base = word_base(s, c), best = SIZE_MAX;
        for (size_t a = base, b; a < c; a = b) {
            b = uc_next_word(s, a);
            if (b <= a)
                b = a + 1;
            if (wordy(s, a, b))
                best = a;
        }
        if (best != SIZE_MAX)
            return best;
        from = base < from ? base : from - 1;
    }
    return 0;
}

/**
 * Store the bytes of the word, run of white space or line end that a click at `at` selects.
 * @param s (Str)
 * @param at (size_t)
 * @param a (size_t*)
 * @param b (size_t*)
 * @return (void)
 */
void text_word_at(Str s, size_t at, size_t* a, size_t* b) {
    *a = *b = MIN(at, s.n);
    if (at >= s.n)
        return;
    if (s.p[at] == '\n') {
        if (!at || s.p[at - 1] == '\n')
            return;
        at = char_before(s, at);
    }
    if (ch_ws((u8)s.p[at])) {
        for (*a = at; *a > 0 && ch_ws((u8)s.p[*a - 1]) && s.p[*a - 1] != '\n'; --*a) {
        }
        for (*b = at; *b < s.n && ch_ws((u8)s.p[*b]) && s.p[*b] != '\n'; ++*b) {
        }
        return;
    }
    for (size_t x = word_base(s, at), y; x < s.n; x = y) {
        y = uc_next_word(s, x);
        if (y <= x)
            y = x + 1;
        if (at < y) {
            *a = x;
            *b = y;
            return;
        }
    }
}

/**
 * Free the texts of one undo step.
 * @param u (Undo*)
 * @return (void)
 */
static void undo_free(Undo* u) {
    buf_free(&u->out);
    buf_free(&u->in);
}

/**
 * Drop the undo history.
 * @param d (Edit*)
 * @return (void)
 */
static void edit_clear(Edit* d) {
    for (size_t i = 0; i < d->list.n; i++)
        undo_free(&d->list.p[i]);
    vec_free(&d->list);
    d->pos = d->bytes = 0;
    d->open           = false;
}

/**
 * Free the editing state of a control; its edit_free callback.
 * @param p (void*)
 * @return (void)
 */
static void edit_free(void* p) {
    Edit* d = p;
    edit_clear(d);
    buf_free(&d->comp_old);
    free(d);
}

/**
 * Return the editing state of a control, created on first use.
 * @param e (Element*)
 * @return (Edit*)
 */
static Edit* edit_of(Element* e) {
    Control* c = control_of(e);
    if (!c->edit) {
        c->edit      = xcalloc(1, sizeof(Edit));
        c->edit_free = edit_free;
    }
    return c->edit;
}

/**
 * Copy the shown text of a control into out, which may then outlive a change.
 * @param e (Element*)
 * @param out (Buf*)
 * @return (void)
 */
static void text_of(Element* e, Buf* out) {
    out->n = 0;
    buf_puts(out, control_shown(e));
}

/**
 * Store the selection of a control as bytes of s; back, if given, tells a focus at the start.
 * @param e (Element*)
 * @param s (Str)
 * @param a (size_t*)
 * @param b (size_t*)
 * @param back (bool*)
 * @return (void)
 */
static void sel_of(Element* e, Str s, size_t* a, size_t* b, bool* back) {
    u32 x, y;
    int d;
    control_range(e, &x, &y, &d);
    *a = utf16_to_bytes(s, x);
    *b = utf16_to_bytes(s, y);
    if (back)
        *back = d == 2;
}

/**
 * Select from anchor to focus, bytes of s, and fire select and selectionchange if it changed.
 * @param v (View*)
 * @param e (Element*)
 * @param s (Str)
 * @param anchor (size_t)
 * @param focus (size_t)
 * @return (void)
 */
static void select_bytes(View* v, Element* e, Str s, size_t anchor, size_t focus) {
    u32 a = off16(s, anchor), f = off16(s, focus);
    pointer_of(v->p)->blink0 = now_ms();
    if (!control_set_range(e, MIN(a, f), MAX(a, f), a == f ? 0 : f < a ? 2 : 1))
        return;
    keep(e);
    if (a != f)
        fire(v, &e->n, "select", true, false);
    if (in_view(v, e))
        fire(v, &e->n, "selectionchange", true, false);
    drop(e);
}

/**
 * Return the selected text of a control, borrowed from its shown text.
 * @param e (Element*)
 * @return (Str)
 */
Str field_selected(Element* e) {
    size_t a, b;
    Str s = control_shown(e);
    sel_of(e, s, &a, &b, NULL);
    return str_sub(control_shown(e), a, b);
}

/**
 * Scroll the control and what is around it so that the caret can be seen.
 * @param v (View*)
 * @param e (Element*)
 * @return (void)
 */
void field_reveal(View* v, Element* e) {
    if (!in_view(v, e))
        return;
    view_update(v);
    u32 a, b;
    int d;
    control_range(e, &a, &b, &d);
    Rect r = layout_caret_rect(v->l, &e->n, d == 2 ? a : b);
    Box* x = box_of(&e->n);
    if (!(r.h > 0) || !x)
        return;
    if (r.w + x->pl + x->pr < x->w - x->bl - x->br) {
        r.x -= x->pl;
        r.w += x->pl + x->pr;
    }
    if (r.h + x->pt + x->pb < x->h - x->bt - x->bb) {
        r.y -= x->pt;
        r.h += x->pt + x->pb;
    }
    reveal_rect(v, e, r);
}

/**
 * Remember the value that change compares with; call before the first edit.
 * @param e (Element*)
 * @return (void)
 */
static void commit_note(Element* e) {
    Control* c = control_of(e);
    if (c->has_committed)
        return;
    c->has_committed = true;
    set_own(&c->committed, control_value(e));
}

/**
 * Take over a date that was typed in the user's own way, and fire change if the value differs from
 * the one noted when editing began.
 * @param v (View*)
 * @param e (Element*)
 * @return (void)
 */
void field_commit(View* v, Element* e) {
    Control* c = in_view(v, e) ? control_of(e) : NULL;
    if (!c || !c->has_committed)
        return;
    Buf read = {0};
    keep(e);
    if (picker_fits(control_type(e)) && control_shown(e).n && !control_value(e).n &&
        picker_read(control_type(e), control_shown(e), &read))
        field_try(v, e, buf_str(&read));
    buf_free(&read);
    drop(e);
    if (!in_view(v, e) || str_eq(control_value(e), c->committed))
        return;
    set_own(&c->committed, control_value(e));
    c->touched = true;
    fire(v, &e->n, "change", true, false);
}

/**
 * Record an edit for undo, joined to the last step when typing or deleting goes on.
 * @param d (Edit*)
 * @param at (size_t)
 * @param out (Str)
 * @param in (Str)
 * @param sa (u32)
 * @param sb (u32)
 * @param k (EditKind)
 * @return (void)
 */
static void remember(Edit* d, size_t at, Str out, Str in, u32 sa, u32 sb, EditKind k) {
    while (d->list.n > d->pos) {
        undo_free(&vec_last(&d->list));
        d->list.n--;
    }
    Undo* l = d->list.n ? &vec_last(&d->list) : NULL;
    d->bytes += out.n + in.n;
    if (d->open && l && l->kind == k) {
        if (k == KIND_TYPE && !out.n && at == l->at + l->in.n) {
            buf_puts(&l->in, in);
            return;
        }
        if (k == KIND_FORWARD && at == l->at && !in.n) {
            buf_puts(&l->out, out);
            return;
        }
        if (k == KIND_BACK && at + out.n == l->at && !in.n) {
            Buf b = {0};
            buf_puts(&b, out);
            buf_puts(&b, buf_str(&l->out));
            buf_free(&l->out);
            l->out = b;
            l->at  = at;
            return;
        }
    }
    if (d->list.n >= 1000 || d->bytes > (16u << 20))
        edit_clear(d);
    Undo u = {.at = at, .sel_a = sa, .sel_b = sb, .kind = (u8)k};
    buf_puts(&u.out, out);
    buf_puts(&u.in, in);
    vec_push(&d->list, u);
    d->pos  = d->list.n;
    d->open = k != KIND_OTHER;
}

/**
 * Replace bytes [a, b) of the shown text and put the caret behind them, without events.
 * @param e (Element*)
 * @param a (size_t)
 * @param b (size_t)
 * @param with (Str)
 * @return (void)
 */
static void splice(Element* e, size_t a, size_t b, Str with) {
    Buf s = {0}, r = {0};
    text_of(e, &s);
    Str t = buf_str(&s);
    b     = MIN(b, t.n);
    a     = MIN(a, b);
    buf_puts(&r, str_sub(t, 0, a));
    buf_puts(&r, with);
    buf_puts(&r, str_sub(t, b, t.n));
    u32 at = off16(buf_str(&r), a + with.n);
    control_edited(e, buf_str(&r));
    control_set_range(e, at, at, 0);
    buf_free(&s);
    buf_free(&r);
}

/**
 * Undo or redo one step with its input events, if there is one.
 * @param v (View*)
 * @param e (Element*)
 * @param redo (bool)
 * @return (void)
 */
static void undo_redo(View* v, Element* e, bool redo) {
    Edit* d = edit_of(e);
    if (redo ? d->pos >= d->list.n : !d->pos)
        return;
    const char* type = redo ? "historyRedo" : "historyUndo";
    if (!fire_input(v, e, "beforeinput", (Str){0}, type) || !in_view(v, e) || !control_mutable(e))
        return;
    d = edit_of(e);
    if (redo ? d->pos >= d->list.n : !d->pos)
        return;
    Undo* u = &d->list.p[redo ? d->pos++ : --d->pos];
    d->open = false;
    splice(e, u->at, u->at + (redo ? u->out.n : u->in.n),
           redo ? buf_str(&u->in) : buf_str(&u->out));
    if (!redo)
        control_set_range(e, u->sel_a, u->sel_b, 0);
    fire_input(v, e, "input", (Str){0}, type);
    field_reveal(v, e);
}

/**
 * Tell whether a character may be typed into a number field.
 * @param c (char)
 * @return (bool)
 */
static bool number_char(char c) {
    return ch_digit((u8)c) || c == '-' || c == '+' || c == '.' || c == 'e' || c == 'E';
}

/**
 * Tell how long a text a field takes from the user, by its maxlength.
 * @param e (Element*)
 * @return (i64) UTF-16 units, or -1: as long as it likes
 */
i64 field_most(Element* e) {
    const ControlType t = control_type(e);
    const Str m         = el_get(e, A_maxlength);
    i64 most            = 0;
    size_t i            = 0;
    if (!control_has_range(t) && t != CTL_EMAIL)
        return -1;
    for (; i < m.n && ch_digit((u8)m.p[i]); i++)
        if (most < INT32_MAX)
            most = most * 10 + (m.p[i] - '0');
    return i ? most : -1;
}

/**
 * Append what of `in` the control takes in place of bytes [a, b), up to its maxlength.
 * @param e (Element*)
 * @param s (Str)
 * @param a (size_t)
 * @param b (size_t)
 * @param in (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void clean(Element* e, Str s, size_t a, size_t b, Str in, Buf* out) {
    ControlType t = control_type(e);
    for (size_t i = 0; i < in.n; i++) {
        char c = in.p[i];
        if (c == '\r') {
            if (i + 1 < in.n && in.p[i + 1] == '\n')
                continue;
            c = '\n';
        }
        if (c == '\0')
            continue;
        if (t != CTL_TEXTAREA && c == '\n') {
            if (t == CTL_TEXT || t == CTL_SEARCH || t == CTL_TEL) {
                if (out->n && i + 1 < in.n)
                    buf_putc(out, ' ');
            }
            continue;
        }
        if (t == CTL_NUMBER && !number_char(c))
            continue;
        buf_putc(out, c);
    }
    const i64 most = field_most(e);
    if (most < 0)
        return;
    u64 have   = utf8_to_utf16_len(s) - utf8_to_utf16_len(str_sub(s, a, b)),
        room   = (u64)most > have ? (u64)most - have : 0;
    size_t cut = 0;
    while (cut < out->n) {
        size_t n = uc_next_grapheme(buf_str(out), cut);
        if (utf8_to_utf16_len(str_sub(buf_str(out), 0, n)) > room)
            break;
        cut = n;
    }
    out->n = cut;
}

/**
 * Replace bytes [a, b) for the user, with events and undo; false when it was refused.
 * @param v (View*)
 * @param e (Element*)
 * @param a (size_t)
 * @param b (size_t)
 * @param in (Str)
 * @param type (const char*)
 * @param data (bool)
 * @param kind (EditKind)
 * @return (bool)
 */
static bool edit(View* v, Element* e, size_t a, size_t b, Str in, const char* type, bool data,
                 EditKind kind) {
    if (!in_view(v, e) || !control_mutable(e))
        return false;
    Buf s = {0}, add = {0}, was = {0};
    bool ok = false;
    keep(e);
    text_of(e, &s);
    clean(e, buf_str(&s), a, b, in, &add);
    if (!fire_input(v, e, "beforeinput", data ? in : (Str){0}, type) || !in_view(v, e) ||
        !control_mutable(e) || (!add.n && a == b))
        goto out;
    buf_puts(&was, buf_str(&s));
    text_of(e, &s);
    if (!str_eq(buf_str(&s), buf_str(&was))) {
        size_t x, y;
        sel_of(e, buf_str(&s), &x, &y, NULL);
        a = x;
        b = y;
    }
    commit_note(e);
    u32 sa, sb;
    control_range(e, &sa, &sb, NULL);
    Edit* d = edit_of(e);
    remember(d, a, str_sub(buf_str(&s), a, b), buf_str(&add), sa, sb, kind);
    d->has_goal = false;
    splice(e, a, b, buf_str(&add));
    pointer_of(v->p)->blink0 = now_ms();
    fire_input(v, e, "input", data ? buf_str(&add) : (Str){0}, type);
    if (in_view(v, e))
        fire(v, &e->n, "selectionchange", true, false);
    field_reveal(v, e);
    ok = true;
out:
    buf_free(&s);
    buf_free(&add);
    buf_free(&was);
    drop(e);
    return ok;
}

/**
 * Insert text over the selection as the user; type is the inputType to report.
 * @param v (View*)
 * @param e (Element*)
 * @param text (Str)
 * @param type (const char*)
 * @return (void)
 */
void edit_field_insert(View* v, Element* e, Str text, const char* type) {
    size_t a, b;
    sel_of(e, control_shown(e), &a, &b, NULL);
    bool typed = !strcmp(type, "insertText"), del = !strncmp(type, "delete", 6);
    if (edit(v, e, a, b, text, type, !del, typed ? KIND_TYPE : KIND_OTHER) && typed &&
        in_view(v, e) && v->focus == e && input_datalist(e))
        popup_open(v, e, true);
}

/**
 * Paste a part of a text over the selection, so that Undo gives the whole text and then what was
 * there before.
 * @param v (View*)
 * @param e (Element*)
 * @param part (Str)
 * @param whole (Str)
 * @return (void)
 */
void edit_field_paste_part(View* v, Element* e, Str part, Str whole) {
    size_t a, b;
    keep(e);
    sel_of(e, control_shown(e), &a, &b, NULL);
    const bool done = edit(v, e, a, b, part, "insertFromPaste", true, KIND_OTHER);
    Edit* d         = edit_of(e);
    if (done && d->pos && d->pos == d->list.n) {
        Undo *last = &vec_last(&d->list), first = {.at = last->at, .sel_a = last->sel_a};
        Buf s = {0}, all = {0};
        const Str old = buf_str(&last->out);
        text_of(e, &s);
        clean(e, buf_str(&s), last->at, last->at + last->in.n, whole, &all);
        buf_puts(&first.in, buf_str(&all));
        buf_puts(&first.out, old);
        first.sel_b = last->sel_b;
        last->out.n = 0;
        last->sel_a = last->sel_b =
            off16(buf_str(&s), last->at) + (u32)utf8_to_utf16_len(buf_str(&all));
        buf_puts(&last->out, buf_str(&all));
        d->bytes += 2 * all.n;
        vec_insert(&d->list, d->list.n - 1, first);
        d->pos = d->list.n;
        buf_free(&s);
        buf_free(&all);
    }
    drop(e);
}

/**
 * Set the value the user is trying in a popup, with an input event; change comes when he is done.
 * @param v (View*)
 * @param e (Element*)
 * @param value (Str)
 * @return (void)
 */
void field_try(View* v, Element* e, Str value) {
    if (!in_view(v, e) || !control_mutable(e))
        return;
    popup_answered(root_of(v->p));
    keep(e);
    commit_note(e);
    if (control_is_text(control_type(e)) && str_eq(control_shown(e), value))
        ;
    else if (control_is_text(control_type(e)))
        edit(v, e, 0, control_shown(e).n, value, "insertReplacementText", true, KIND_OTHER);
    else if (!str_eq(control_value(e), value)) {
        control_set_value(e, value);
        fire(v, &e->n, "input", true, false);
    }
    drop(e);
}

/**
 * Set the value the user picked from a popup, with input and change events.
 * @param v (View*)
 * @param e (Element*)
 * @param value (Str)
 * @return (void)
 */
void field_pick(View* v, Element* e, Str value) {
    keep(e);
    field_try(v, e, value);
    field_commit(v, e);
    drop(e);
}

/**
 * Forget undo and composition after script has set the value of a control.
 * @param p (Page*)
 * @param e (Element*)
 * @return (void)
 */
void page_control_text_changed(Page* p, Element* e) {
    if (!p || p->dead || !control_is_text(control_type(e)))
        return;
    Control* c = control_of(e);
    if (c->edit) {
        edit_clear(c->edit);
        ((Edit*)c->edit)->composing = false;
    }
    if (c->has_committed)
        set_own(&c->committed, control_value(e));
    if (in_view(p->v, e) && p->v->focus == e) {
        spell_edited(p->v, e, false);
        pointer_of(p)->blink0 = now_ms();
        page_mark_dirty(p);
    }
}

/**
 * Store the marked text of an input method in UTF-16 units; false when there is none.
 * @param e (Element*)
 * @param a (u32*)
 * @param b (u32*)
 * @return (bool)
 */
bool field_composition(Element* e, u32* a, u32* b) {
    Control* c = control_is_text(control_type(e)) ? control_of(e) : NULL;
    Edit* d    = c ? c->edit : NULL;
    if (!d || !d->composing)
        return false;
    *a = d->comp_a;
    *b = d->comp_a + d->comp_n;
    return true;
}

/**
 * Replace the marked text of an input method; commit, or an empty text, ends it.
 * @param v (View*)
 * @param e (Element*)
 * @param text (Str)
 * @param commit (bool)
 * @return (void)
 */
void field_compose(View* v, Element* e, Str text, bool commit) {
    if (!in_view(v, e) || !control_mutable(e))
        return;
    Edit* d = edit_of(e);
    Buf s = {0}, add = {0};
    keep(e);
    if (!d->composing) {
        size_t a, b;
        if (!text.n)
            goto out;
        fire_input(v, e, "compositionstart", field_selected(e), NULL);
        if (!in_view(v, e) || !control_mutable(e))
            goto out;
        commit_note(e);
        d = edit_of(e);
        text_of(e, &s);
        sel_of(e, buf_str(&s), &a, &b, NULL);
        d->composing  = true;
        d->open       = false;
        d->comp_old.n = 0;
        buf_puts(&d->comp_old, str_sub(buf_str(&s), a, b));
        control_range(e, &d->comp_sa, &d->comp_sb, NULL);
        d->comp_a = d->comp_sa;
        d->comp_n = d->comp_sb - d->comp_sa;
    }
    fire_input(v, e, "beforeinput", text.n ? text : S(""), "insertCompositionText");
    if (in_view(v, e))
        fire_input(v, e, "compositionupdate", text.n ? text : S(""), NULL);
    if (!in_view(v, e) || !control_mutable(e))
        goto out;
    d = edit_of(e);
    if (!d->composing)
        goto out;
    text_of(e, &s);
    size_t a = utf16_to_bytes(buf_str(&s), d->comp_a),
           b = utf16_to_bytes(buf_str(&s), d->comp_a + d->comp_n);
    if (commit)
        clean(e, buf_str(&s), a, b, text, &add);
    else
        buf_puts(&add, text);
    splice(e, a, b, buf_str(&add));
    d->comp_n = (u32)utf8_to_utf16_len(buf_str(&add));
    bool over = commit || !text.n;
    if (over) {
        d->composing = false;
        if (add.n || d->comp_old.n)
            remember(d, a, buf_str(&d->comp_old), buf_str(&add), d->comp_sa, d->comp_sb,
                     KIND_OTHER);
    }
    pointer_of(v->p)->blink0 = now_ms();
    fire_input(v, e, "input", text.n ? text : S(""), "insertCompositionText");
    if (over && in_view(v, e))
        fire_input(v, e, "compositionend", add.n ? buf_str(&add) : S(""), NULL);
    field_reveal(v, e);
out:
    buf_free(&s);
    buf_free(&add);
    drop(e);
}

/**
 * End a composition, leaving the marked text as it is.
 * @param v (View*)
 * @param e (Element*)
 * @return (void)
 */
void field_compose_end(View* v, Element* e) {
    u32 a, b;
    if (!field_composition(e, &a, &b))
        return;
    Buf t = {0};
    Str s = control_shown(e);
    buf_puts(&t, str_sub(s, utf16_to_bytes(s, a), utf16_to_bytes(s, b)));
    field_compose(v, e, buf_str(&t), true);
    buf_free(&t);
}

/**
 * Prepare a control that got the focus; one reached by key has its text selected.
 * @param v (View*)
 * @param e (Element*)
 * @param how (FocusHow)
 * @return (void)
 */
void field_focused(View* v, Element* e, FocusHow how) {
    ControlType t = control_type(e);
    v->signs_in |= v->kind != DOC_PDF && login_field(e);
    v->fills |= v->kind != DOC_PDF && fill_field(e);
    v->secret |= t == CTL_PASSWORD || (control_of(e) && control_of(e)->secret);
    if (t == CTL_NONE || (!control_is_text(t) && t != CTL_RANGE))
        return;
    commit_note(e);
    if (!control_is_text(t))
        return;
    Edit* d     = edit_of(e);
    d->open     = false;
    d->has_goal = false;
    if (how == FOCUS_KEY && t != CTL_TEXTAREA) {
        u32 n = (u32)utf8_to_utf16_len(control_shown(e));
        control_set_range(e, 0, n, 1);
    }
    pointer_of(v->p)->blink0 = now_ms();
}

/**
 * End composition and fire change when a control loses the focus.
 * @param v (View*)
 * @param e (Element*)
 * @return (void)
 */
void field_blurred(View* v, Element* e) {
    ControlType t = control_type(e);
    if (t == CTL_NONE)
        return;
    if (control_is_text(t))
        field_compose_end(v, e);
    if (!in_view(v, e))
        return;
    if (control_is_text(t) || t == CTL_RANGE) {
        Control* c = control_of(e);
        if (c->by_user)
            c->touched = true;
        field_commit(v, e);
    }
    if (in_view(v, e) && control_is_text(t)) {
        control_of(e)->has_committed = false;
        if (t != CTL_TEXTAREA && box_of(&e->n) && box_of(&e->n)->scroll_x)
            page_scroll_element(v->p, e, 0, 0, false);
    }
    if (live(v) && v->pdf)
        pdf_view_left(v, e);
}

/**
 * Return the byte of s nearest to client point x, y.
 * @param v (View*)
 * @param e (Element*)
 * @param s (Str)
 * @param x (f32)
 * @param y (f32)
 * @return (size_t)
 */
static size_t byte_at(View* v, Element* e, Str s, f32 x, f32 y) {
    u32 off = 0;
    if (!s.n || !layout_control_caret_from_point(v->l, e, x + v->sx, y + v->sy, &off))
        return 0;
    return MIN(utf16_to_bytes(s, off), s.n);
}

/**
 * Store what a number of clicks at byte `at` selects: a caret, a word or a paragraph.
 * @param e (Element*)
 * @param s (Str)
 * @param at (size_t)
 * @param clicks (int)
 * @param a (size_t*)
 * @param b (size_t*)
 * @return (void)
 */
static void unit_of(Element* e, Str s, size_t at, int clicks, size_t* a, size_t* b) {
    *a = *b = at;
    if (clicks <= 1)
        return;
    if (control_type(e) == CTL_PASSWORD) {
        *a = 0;
        *b = s.n;
        return;
    }
    if (clicks == 2) {
        text_word_at(s, at == s.n ? char_before(s, at) : at, a, b);
        return;
    }
    while (*a > 0 && s.p[*a - 1] != '\n')
        --*a;
    while (*b < s.n && s.p[*b] != '\n')
        ++*b;
    if (*b < s.n)
        ++*b;
}

/**
 * Set or, with shift, extend the selection for a press of the mouse.
 * @param v (View*)
 * @param e (Element*)
 * @param x (f32)
 * @param y (f32)
 * @param clicks (int)
 * @param shift (bool)
 * @return (void)
 */
void field_mouse(View* v, Element* e, f32 x, f32 y, int clicks, bool shift) {
    Pointer* q = pointer_of(v->p);
    Buf s      = {0};
    size_t a, b, sa, sb;
    bool back;
    text_of(e, &s);
    Str t   = buf_str(&s);
    Edit* d = edit_of(e);
    d->open = d->has_goal = false;
    size_t at             = byte_at(v, e, t, x, y);
    unit_of(e, t, at, clicks, &a, &b);
    if (shift) {
        sel_of(e, t, &sa, &sb, &back);
        size_t from = back ? sb : sa;
        q->field_a = q->field_b = off16(t, from);
        select_bytes(v, e, t, from, at);
    } else {
        q->field_a = off16(t, a);
        q->field_b = off16(t, b);
        select_bytes(v, e, t, a, b);
    }
    buf_free(&s);
}

/**
 * Extend the selection to client point x, y by the unit the press selected.
 * @param v (View*)
 * @param e (Element*)
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
void field_drag(View* v, Element* e, f32 x, f32 y) {
    Pointer* q = pointer_of(v->p);
    Buf s      = {0};
    size_t a, b;
    text_of(e, &s);
    Str t = buf_str(&s);
    unit_of(e, t, byte_at(v, e, t, x, y), q->clicks, &a, &b);
    size_t fa = utf16_to_bytes(t, q->field_a), fb = utf16_to_bytes(t, q->field_b);
    if (a < fa)
        select_bytes(v, e, t, fb, a);
    else
        select_bytes(v, e, t, fa, MAX(b, fb));
    field_reveal(v, e);
    buf_free(&s);
}

/**
 * Tell whether text may hold right-to-left letters, judging by its lead bytes.
 * @param s (Str)
 * @return (bool)
 */
static bool has_rtl(Str s) {
    for (size_t i = 0; i < s.n; i++) {
        u8 c = (u8)s.p[i];
        if ((c >= 0xD6 && c <= 0xDF) || (c == 0xE0 && i + 1 < s.n && (u8)s.p[i + 1] <= 0xA3) ||
            c == 0xEF || (c == 0xF0 && i + 1 < s.n && (u8)s.p[i + 1] == 0x90))
            return true;
    }
    return false;
}

/**
 * Tell whether the direction of a control is right to left.
 * @param e (const Element*)
 * @return (bool)
 */
static bool rtl_of(const Element* e) {
    return e->style && ((const ComputedStyle*)e->style)->direction == 1;
}

/**
 * Tell whether two carets are on the same line.
 * @param a (Rect)
 * @param b (Rect)
 * @return (bool)
 */
static bool same_row(Rect a, Rect b) { return fabsf(a.y - b.y) < MAX(a.h, b.h) / 2; }

/**
 * Return the rectangle of the caret at a byte of s.
 * @param v (View*)
 * @param e (Element*)
 * @param s (Str)
 * @param at (size_t)
 * @return (Rect)
 */
static Rect caret(View* v, Element* e, Str s, size_t at) {
    return layout_caret_rect(v->l, &e->n, off16(s, at));
}

/**
 * Return the byte one character to the left or right as seen on the screen.
 * @param v (View*)
 * @param e (Element*)
 * @param s (Str)
 * @param at (size_t)
 * @param right (bool)
 * @return (size_t)
 */
static size_t visual_step(View* v, Element* e, Str s, size_t at, bool right) {
    bool rtl = rtl_of(e), fwd = right != rtl;
    if (!has_rtl(s) && !rtl)
        return right ? (at < s.n ? uc_next_grapheme(s, at) : at) : uc_prev_grapheme(s, at);
    Rect c             = caret(v, e, s, at);
    const size_t reach = s.n > 8192 ? 60 : 600, best_of = s.n > 8192 ? 80 : 1500;
    size_t from = word_base(s, at > reach ? at - reach : 0), best = SIZE_MAX;
    f32 d = INFINITY;
    for (size_t i = from, n = 0; n < best_of; n++) {
        Rect r = caret(v, e, s, i);
        f32 k  = right ? r.x - c.x : c.x - r.x;
        if (same_row(r, c) && k > 0.01f &&
            (k < d - 0.01f || (k < d + 0.01f && best != SIZE_MAX &&
                               (i > at ? i - at : at - i) < (best > at ? best - at : at - best)))) {
            d    = k;
            best = i;
        }
        if (i >= s.n)
            break;
        i = uc_next_grapheme(s, i);
    }
    if (best != SIZE_MAX)
        return best;
    if (control_type(e) != CTL_TEXTAREA)
        return at;
    size_t i = at;
    for (int n = 0; n < 1500; n++) {
        size_t k = fwd ? (i < s.n ? uc_next_grapheme(s, i) : i) : uc_prev_grapheme(s, i);
        if (k == i)
            return at;
        i = k;
        if (!same_row(caret(v, e, s, i), c))
            return i;
    }
    return at;
}

/**
 * Return the start or end of the visual line around a byte.
 * @param v (View*)
 * @param e (Element*)
 * @param s (Str)
 * @param at (size_t)
 * @param end (bool)
 * @return (size_t)
 */
static size_t line_end(View* v, Element* e, Str s, size_t at, bool end) {
    if (control_type(e) != CTL_TEXTAREA)
        return end ? s.n : 0;
    Rect c = caret(v, e, s, at);
    for (int n = 0; n < 20000; n++) {
        if (end ? at >= s.n || s.p[at] == '\n' : !at || s.p[at - 1] == '\n')
            break;
        size_t k = end ? uc_next_grapheme(s, at) : uc_prev_grapheme(s, at);
        if (!same_row(caret(v, e, s, k), c))
            break;
        at = k;
    }
    return at;
}

/**
 * Return the start or end of the paragraph around a byte.
 * @param s (Str)
 * @param at (size_t)
 * @param end (bool)
 * @return (size_t)
 */
static size_t para_end(Str s, size_t at, bool end) {
    if (end)
        while (at < s.n && s.p[at] != '\n')
            at++;
    else
        while (at && s.p[at - 1] != '\n')
            at--;
    return at;
}

/**
 * Return the byte `by` px beyond the line above or below, keeping the wanted column.
 * @param v (View*)
 * @param e (Element*)
 * @param s (Str)
 * @param at (size_t)
 * @param down (bool)
 * @param by (f32)
 * @return (size_t)
 */
static size_t line_step(View* v, Element* e, Str s, size_t at, bool down, f32 by) {
    Edit* d = edit_of(e);
    Rect c  = caret(v, e, s, at);
    if (!d->has_goal) {
        d->goal     = c.x;
        d->has_goal = true;
    }
    f32 y = down ? c.y + c.h + by : c.y - by;
    u32 off;
    if (!layout_control_caret_from_point(v->l, e, d->goal, y, &off))
        return at;
    size_t to = MIN(utf16_to_bytes(s, off), s.n);
    Rect r    = caret(v, e, s, to);
    if (same_row(r, c))
        return down ? s.n : 0;
    if (!down && r.y > y + 1 && to)
        to = uc_prev_grapheme(s, to);
    return to;
}

typedef enum { TO_CHAR, TO_WORD, TO_LINE, TO_PARA, TO_ALL } To;

/**
 * Return the byte a movement by a unit leads to.
 * @param v (View*)
 * @param e (Element*)
 * @param s (Str)
 * @param at (size_t)
 * @param to (To)
 * @param fwd (bool)
 * @return (size_t)
 */
static size_t target(View* v, Element* e, Str s, size_t at, To to, bool fwd) {
    switch (to) {
    case TO_CHAR:
        return fwd ? (at < s.n ? uc_next_grapheme(s, at) : at) : uc_prev_grapheme(s, at);
    case TO_WORD:
        return control_type(e) == CTL_PASSWORD ? (fwd ? s.n : 0) : text_word(s, at, fwd);
    case TO_LINE:
        return line_end(v, e, s, at, fwd);
    case TO_PARA:
        return para_end(s, at, fwd);
    default:
        return fwd ? s.n : 0;
    }
}

/**
 * Run a caret movement command; false when cmd is none.
 * @param v (View*)
 * @param e (Element*)
 * @param cmd (Str)
 * @return (bool)
 */
static bool move(View* v, Element* e, Str cmd) {
    static const struct {
        const char* cmd;
        u8 to;
        i8 dir;
        bool visual;
    } k[] = {{"moveForward", TO_CHAR, 1, 0},
             {"moveBackward", TO_CHAR, -1, 0},
             {"moveRight", TO_CHAR, 1, 1},
             {"moveLeft", TO_CHAR, -1, 1},
             {"moveWordForward", TO_WORD, 1, 0},
             {"moveWordBackward", TO_WORD, -1, 0},
             {"moveWordRight", TO_WORD, 1, 1},
             {"moveWordLeft", TO_WORD, -1, 1},
             {"moveToBeginningOfLine", TO_LINE, -1, 0},
             {"moveToEndOfLine", TO_LINE, 1, 0},
             {"moveToLeftEndOfLine", TO_LINE, -1, 1},
             {"moveToRightEndOfLine", TO_LINE, 1, 1},
             {"moveToBeginningOfParagraph", TO_PARA, -1, 0},
             {"moveToEndOfParagraph", TO_PARA, 1, 0},
             {"moveToBeginningOfDocument", TO_ALL, -1, 0},
             {"moveToEndOfDocument", TO_ALL, 1, 0}};

    bool ext = str_ends(cmd, S("AndModifySelection")), area = control_type(e) == CTL_TEXTAREA;
    if (ext)
        cmd = str_sub(cmd, 0, cmd.n - 18);
    Buf buf = {0};
    text_of(e, &buf);
    Str s = buf_str(&buf);
    size_t a, b;
    bool back, done = false;
    sel_of(e, s, &a, &b, &back);
    size_t focus = back ? a : b, anchor = back ? b : a, to = focus;
    Edit* d = edit_of(e);
    for (size_t i = 0; i < ARRAY_LEN(k) && !done; i++)
        if (str_eq(cmd, str_c(k[i].cmd))) {
            done        = true;
            bool fwd    = k[i].dir > 0;
            d->has_goal = false;
            if (k[i].to == TO_CHAR && a != b && !ext)
                to = fwd != (k[i].visual && rtl_of(e)) ? b : a;
            else if (k[i].to == TO_CHAR && k[i].visual)
                to = visual_step(v, e, s, focus, fwd);
            else
                to = target(v, e, s, focus, (To)k[i].to, fwd != (k[i].visual && rtl_of(e)));
        }
    bool up   = str_eq(cmd, S("moveUp")) || str_eq(cmd, S("pageUp")),
         down = str_eq(cmd, S("moveDown")) || str_eq(cmd, S("pageDown"));
    if (!done && (up || down)) {
        done = true;
        if (!area)
            to = down ? s.n : 0;
        else {
            Rect c = caret(v, e, s, focus);
            f32 by = c.h / 2;
            if (str_starts(cmd, S("page")) && box_of(&e->n))
                by = MAX(by, box_padding_rect(box_of(&e->n)).h - c.h * 1.5f);
            to = line_step(v, e, s, !ext && a != b ? (down ? b : a) : focus, down, by);
        }
    }
    if (done) {
        d->open = false;
        select_bytes(v, e, s, ext ? anchor : to, to);
        field_reveal(v, e);
    }
    buf_free(&buf);
    return done;
}

/**
 * Run a delete command on the selection, or on what the unit reaches; false when cmd is none.
 * @param v (View*)
 * @param e (Element*)
 * @param cmd (Str)
 * @return (bool)
 */
static bool delete(View* v, Element* e, Str cmd) {
    static const struct {
        const char* cmd;
        u8 to;
        i8 dir;
        const char* type;
    } k[] = {{"deleteBackward", TO_CHAR, -1, "deleteContentBackward"},
             {"deleteForward", TO_CHAR, 1, "deleteContentForward"},
             {"deleteBackwardByDecomposingPreviousCharacter", TO_CHAR, -1, "deleteContentBackward"},
             {"deleteWordBackward", TO_WORD, -1, "deleteWordBackward"},
             {"deleteWordForward", TO_WORD, 1, "deleteWordForward"},
             {"deleteToBeginningOfLine", TO_LINE, -1, "deleteSoftLineBackward"},
             {"deleteToEndOfLine", TO_LINE, 1, "deleteSoftLineForward"},
             {"deleteToBeginningOfParagraph", TO_PARA, -1, "deleteHardLineBackward"},
             {"deleteToEndOfParagraph", TO_PARA, 1, "deleteHardLineForward"}};

    for (size_t i = 0; i < ARRAY_LEN(k); i++)
        if (str_eq(cmd, str_c(k[i].cmd))) {
            size_t a, b;
            Str s = control_shown(e);
            sel_of(e, s, &a, &b, NULL);
            bool some = a != b, fwd = k[i].dir > 0;
            if (!some) {
                size_t t = target(v, e, control_shown(e), a, (To)k[i].to, fwd);
                if (t == a && k[i].to >= TO_LINE)
                    t = target(v, e, control_shown(e), a, TO_CHAR, fwd);
                if (fwd)
                    b = t;
                else
                    a = t;
            }
            edit(v, e, a, b, (Str){0},
                 some ? fwd ? "deleteContentForward" : "deleteContentBackward" : k[i].type, false,
                 some || k[i].to != TO_CHAR ? KIND_OTHER
                 : fwd                      ? KIND_FORWARD
                                            : KIND_BACK);
            return true;
        }
    return false;
}

/**
 * Break the line in a text area, or submit the form of a one-line field.
 * @param v (View*)
 * @param e (Element*)
 * @return (void)
 */
static void insert_line(View* v, Element* e) {
    if (control_type(e) == CTL_TEXTAREA) {
        if (control_mutable(e)) {
            size_t a, b;
            sel_of(e, control_shown(e), &a, &b, NULL);
            edit(v, e, a, b, S("\n"), "insertLineBreak", false, KIND_OTHER);
        }
        return;
    }
    keep(e);
    if (fire_input(v, e, "beforeinput", (Str){0}, "insertLineBreak") && in_view(v, e)) {
        field_commit(v, e);
        if (in_view(v, e))
            submit_implicitly(v, e);
    }
    drop(e);
}

/**
 * Swap the characters on both sides of the caret, or the last two at the end of the text.
 * @param v (View*)
 * @param e (Element*)
 * @return (void)
 */
static void transpose(View* v, Element* e) {
    size_t a, b;
    Buf text = {0}, swapped = {0};
    text_of(e, &text);
    Str s = buf_str(&text);
    sel_of(e, s, &a, &b, NULL);
    if (a == b && a > 0 && s.n > 1) {
        size_t mid  = a == s.n ? uc_prev_grapheme(s, a) : a;
        size_t from = uc_prev_grapheme(s, mid), to = uc_next_grapheme(s, mid);
        if (from < mid) {
            buf_puts(&swapped, str_sub(s, mid, to));
            buf_puts(&swapped, str_sub(s, from, mid));
            edit(v, e, from, to, buf_str(&swapped), "insertTranspose", true, KIND_OTHER);
        }
    }
    buf_free(&text);
    buf_free(&swapped);
}

/**
 * Do what the up and down arrows do beside moving the caret: step a number, open a list or picker.
 * @param v (View*)
 * @param e (Element*)
 * @param up (bool)
 * @return (bool) false when they move the caret
 */
static bool arrow_action(View* v, Element* e, bool up) {
    if (control_type(e) == CTL_NUMBER) {
        if (control_mutable(e))
            range_step(v, e, up ? 1 : -1, 0);
        return true;
    }
    if (!input_datalist(e) && !picker_fits(control_type(e)))
        return false;
    popup_open(v, e, true);
    return true;
}

/**
 * Run an editing command in a text control; false when it does not know it.
 * @param v (View*)
 * @param e (Element*)
 * @param cmd (Str)
 * @return (bool)
 */
bool edit_field_command(View* v, Element* e, Str cmd) {
    bool up = str_eq(cmd, S("moveUp")), redo = str_eq(cmd, S("redo"));
    view_update(v);
    if ((up || str_eq(cmd, S("moveDown"))) && arrow_action(v, e, up))
        return true;
    if (str_eq(cmd, S("insertNewline")) || str_eq(cmd, S("insertLineBreak")) ||
        str_eq(cmd, S("insertNewlineIgnoringFieldEditor")) ||
        str_eq(cmd, S("insertParagraphSeparator"))) {
        insert_line(v, e);
        return true;
    }
    if (str_starts(cmd, S("insert")))
        return false;
    if (redo || str_eq(cmd, S("undo"))) {
        if (control_mutable(e)) {
            keep(e);
            undo_redo(v, e, redo);
            drop(e);
        }
        return true;
    }
    if (str_eq(cmd, S("selectAll"))) {
        Buf s = {0};
        text_of(e, &s);
        edit_of(e)->open = false;
        select_bytes(v, e, buf_str(&s), 0, s.n);
        buf_free(&s);
        return true;
    }
    if (str_eq(cmd, S("transpose"))) {
        transpose(v, e);
        return true;
    }
    return delete(v, e, cmd) || move(v, e, cmd);
}

/**
 * Return the number in a control; without a valid one the minimum of a range, else 0.
 * @param e (Element*)
 * @param l (const NumLimits*)
 * @return (f64)
 */
static f64 number_now(Element* e, const NumLimits* l) {
    f64 n;
    return valid_number(control_value(e), &n) ? n : control_type(e) == CTL_RANGE ? l->min : 0;
}

/**
 * Set a number for the user and fire input; false when the value is the same.
 * @param v (View*)
 * @param e (Element*)
 * @param n (f64)
 * @return (bool)
 */
static bool number_set(View* v, Element* e, f64 n) {
    Buf b = {0};
    number_put(n, &b);
    bool same = str_eq(control_value(e), buf_str(&b));
    if (!same) {
        commit_note(e);
        control_edited(e, buf_str(&b));
        if (control_is_text(control_type(e))) {
            u32 k = (u32)b.n;
            control_set_range(e, k, k, 0);
            Control* c = control_of(e);
            if (c->edit)
                edit_clear(c->edit);
        }
        keep(e);
        fire(v, &e->n, "input", true, false);
        drop(e);
    }
    buf_free(&b);
    return !same;
}

/**
 * Step a number or range by its step (kind 0), a tenth (1) or to an end (2); true if changed.
 * @param v (View*)
 * @param e (Element*)
 * @param steps (int)
 * @param kind (int)
 * @return (bool)
 */
bool range_step(View* v, Element* e, int steps, int kind) {
    ControlType t = control_type(e);
    if (!in_view(v, e) || (t != CTL_NUMBER && t != CTL_RANGE))
        return false;
    NumLimits l = control_limits(e);
    f64 now     = number_now(e, &l),
        step    = l.step > 0       ? l.step
                  : t == CTL_RANGE ? (l.max - l.min) / 100
                                   : 1,
        to;
    if (kind == 2)
        to = steps > 0 ? l.max : l.min;
    else {
        if (kind == 1)
            steps *= (int)CLAMP(round((l.max - l.min) / 10 / step), 1, 1e6);
        f64 k   = (now - l.base) / step;
        bool on = fabs(k - round(k)) < 1e-7 || l.step <= 0;
        to      = on ? now + steps * step
                     : l.base + (steps > 0 ? ceil(k) + steps - 1 : floor(k) + steps + 1) * step;
    }
    if ((steps > 0 && l.has_max && to > l.max && now >= l.max) ||
        (steps < 0 && l.has_min && to < l.min && now <= l.min))
        return false;
    bool ch = number_set(v, e, number_snap(&l, to));
    if (ch && t == CTL_NUMBER)
        field_commit(v, e);
    return ch;
}

/**
 * Drag the thumb of a range to client point x, y; begin tells the press.
 * @param v (View*)
 * @param e (Element*)
 * @param x (f32)
 * @param y (f32)
 * @param begin (bool)
 * @return (void)
 */
void range_drag(View* v, Element* e, f32 x, f32 y, bool begin) {
    const Box *b = box_of(&e->n), *track = b ? b->first : NULL, *knob = track ? track->first : NULL;
    if (!track || !control_mutable(e))
        return;
    Pointer* q      = pointer_of(v->p);
    const bool vert = b->cs->writing_mode != 0;
    const Rect in = box_content_rect((Box*)track), o = box_page_rect((Box*)track, true);
    const f32 thumb = !knob  ? 0
                      : vert ? knob->h
                             : knob->w,
              at    = vert ? y + v->sy - o.y - in.y : x + v->sx - o.x - in.x,
              room  = (vert ? in.h : in.w) - thumb;
    NumLimits l     = control_limits(e);
    if (!(room > 0) || !(l.max > l.min))
        return;
    const bool rev = (b->cs->direction == 1) != (b->cs->writing_mode == 4);
    if (begin) {
        f64 k       = (number_now(e, &l) - l.min) / (l.max - l.min);
        f32 pos     = (f32)(rev ? 1 - k : k) * room;
        q->drag_off = at >= pos && at < pos + thumb ? at - pos : thumb / 2;
        commit_note(e);
        if (at >= pos && at < pos + thumb)
            return;
    }
    f64 k = CLAMP((at - q->drag_off) / room, 0, 1);
    number_set(v, e, number_snap(&l, l.min + (rev ? 1 - k : k) * (l.max - l.min)));
}
