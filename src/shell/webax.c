#include "shell.h"
#include "webax_far.h"
#include <math.h>
#include <stdlib.h>
#define CS(e) ((const ComputedStyle*)(e)->style)
#define MAX_ITEMS 60000
#define MAX_LABEL 4000
#define MAX_FIELD 200000
#define MAX_OWNED 500
#define MAX_COLS 1000
#define MAX_TIME 4000

typedef struct Table {
    int item, row, col, cols;
    u16 below[MAX_COLS];
} Table;

typedef struct Owned {
    Element *kid, *owner;
} Owned;

typedef struct Walk {
    WebAx* out;
    Page* page;
    const Element* focus;
    VEC(Owned) owned;
    const Element* taken;
    f32 dx, dy;
    int up;
    Table* table;
    Buf run;
    VEC(WebAxRun) marks;
    u32 run16;
    bool line, gap;
    Rect box, made;
    Rect instead;
    const Node* first;
    Atom lang, page_lang;
    int depth, mute;
    f64 until;
} Walk;

/**
 * Rect callback: extend the rectangle ud by r.
 * @param ud (void*)
 * @param r (Rect)
 * @return (void)
 */
static void grow(void* ud, Rect r) {
    Rect* o = ud;
    if (r.w > 0 && r.h > 0)
        *o = o->w > 0 ? rect_union(*o, r) : r;
}

/**
 * Keep a text for as long as the list lasts.
 * @param w (Walk*)
 * @param s (Str)
 * @return (const char*)
 */
static const char* keep(Walk* w, Str s) {
    return s.n ? arena_str(&w->out->strings, str_cut(s, MAX_LABEL)).p : "";
}

/**
 * Keep the text of a field, which is not cut where a name would be.
 * @param w (Walk*)
 * @param s (Str)
 * @return (const char*)
 */
static const char* keep_field(Walk* w, Str s) {
    return s.n ? arena_str(&w->out->strings, str_cut(s, MAX_FIELD)).p : "";
}

/**
 * Keep the text of an attribute.
 * @param w (Walk*)
 * @param e (const Element*)
 * @param name (Atom)
 * @return (const char*) or NULL when there is none
 */
static const char* keep_attr(Walk* w, const Element* e, Atom name) {
    Str s = e->attrs.n ? str_trim(el_get(e, name)) : (Str){0};
    return s.n ? keep(w, s) : NULL;
}

/**
 * Append a text to that of the page.
 * @param l (WebAx*)
 * @param s (Str)
 * @return (u32) its length in UTF-16
 */
static u32 put_text(WebAx* l, Str s) {
    size_t n = utf8_to_utf16_len(s);
    vec_reserve(&l->text, l->text.n + n);
    utf8_to_utf16(s, l->text.p + l->text.n);
    l->text.n += n;
    return (u32)n;
}

/**
 * Add an item to the one that is open, moved to the top page.
 * @param w (Walk*)
 * @param it (WebAxItem) label and value may be NULL
 * @param words (Str) what it adds to the text of the page
 * @return (int) its index, or -1 when nothing of it can be seen
 */
static int put(Walk* w, WebAxItem it, Str words) {
    WebAx* l = w->out;
    if (rect_empty(it.r) && it.role != WAX_GROUP)
        it.r = w->instead;
    if ((rect_empty(it.r) && it.role != WAX_GROUP) || l->full)
        return -1;
    l->full = l->n + 1 >= MAX_ITEMS;
    it.r.x += w->dx;
    it.r.y += w->dy;
    it.label = it.label ? it.label : "";
    it.value = it.value ? it.value : "";
    it.up    = w->up;
    it.end   = (int)l->n + 1;
    if (words.n && l->text.n && (w->line || w->gap))
        vec_push(&l->text, w->line ? '\n' : ' ');
    if (words.n)
        w->line = w->gap = false;
    it.at = (u32)l->text.n;
    it.n  = words.n ? put_text(l, words) : 0;
    if (w->lang != w->page_lang && w->lang)
        it.lang = keep(w, atom_str(w->lang));
    vec_push(l, it);
    return (int)l->n - 1;
}

/**
 * Add the text collected so far as an item.
 * @param w (Walk*)
 * @return (void)
 */
static void flush(Walk* w) {
    Str s      = buf_str(&w->run);
    bool space = false;
    for (; s.n && s.p[s.n - 1] == ' '; s.n--)
        space = true;
    if (s.n) {
        const char* text = keep(w, s);
        w->box           = rect_empty(w->box) ? w->made : w->box;
        int i = put(w, (WebAxItem){.role = WAX_TEXT, .node = w->first, .r = w->box, .value = text},
                    str_c(text));
        for (size_t k = 0; i >= 0 && k < w->marks.n; k++) {
            WebAxRun m = w->marks.p[k];
            m.at += w->out->p[i].at;
            vec_push(&w->out->runs, m);
        }
    }
    w->gap |= space;
    w->run.n   = 0;
    w->run16   = 0;
    w->marks.n = 0;
    w->box = w->made = (Rect){0};
    w->first         = NULL;
}

/**
 * Add the text collected so far as an item, and begin a new line.
 * @param w (Walk*)
 * @return (void)
 */
static void cut(Walk* w) {
    flush(w);
    w->line = true;
}

/**
 * Tell whether white space in a text is kept as it is.
 * @param cs (const ComputedStyle*)
 * @return (bool)
 */
static bool keeps_space(const ComputedStyle* cs) {
    return cs && (cs->white_space == WS_PRE || cs->white_space == WS_PRE_WRAP ||
                  cs->white_space == WS_BREAK_SPACES);
}

/**
 * Append a text node to the run, noting where each stretch of it comes from.
 * @param w (Walk*)
 * @param t (const Text*)
 * @param raw (bool) keep white space
 * @param at (size_t*) the byte to begin at; set to the end or, when it is long, to where one item
 * is full
 * @param off (u32) the same in UTF-16 units
 * @return (u32) where it stopped in those
 */
static u32 run_text(Walk* w, const Text* t, bool raw, size_t* at, u32 off) {
    const char *p = t->data.p + *at, *end = t->data.p + t->data.n;
    bool open = false;
    while (p < end && w->run.n < MAX_LABEL - 4) {
        const char* from = p;
        u32 cp = utf8_next(&p, end), units = cp > 0xFFFF ? 2 : 1;
        bool space = cp < 0x80 && ch_ws((char)cp) && !(raw && cp == '\n');
        if (space && !raw && (!w->run.n || w->run.p[w->run.n - 1] == ' ')) {
            open = false;
            w->gap |= !w->run.n;
            off += units;
            continue;
        }
        if (!open)
            vec_push(&w->marks, ((WebAxRun){w->run16, 0, off, t}));
        open = true;
        if (space)
            buf_putc(&w->run, ' ');
        else
            buf_puts(&w->run, str_n(from, (size_t)(p - from)));
        vec_last(&w->marks).n += units;
        w->run16 += units;
        off += units;
        if (w->run.n > MAX_LABEL / 2 && ch_ws(*from))
            break;
    }
    *at = (size_t)(p - t->data.p);
    return off;
}

/**
 * Tell whether the markers of a list tell nothing that the list does not.
 * @param type (Str) list-style-type
 * @return (bool)
 */
static bool plain_bullet(Str type) {
    return str_eq(type, S("disc")) || str_eq(type, S("circle")) || str_eq(type, S("square"));
}

/**
 * Return the name of an item without the bullet that a list puts before it.
 * @param e (const Element*)
 * @param name (Str)
 * @return (Str)
 */
static Str unbulleted(const Element* e, Str name) {
    static const char* const marks[] = {"\xE2\x80\xA2 ", "\xE2\x97\xA6 ", "\xE2\x96\xAA "};
    if (CS(e)->display != DISP_LIST_ITEM || !plain_bullet(atom_str(CS(e)->list_type)))
        return name;
    for (size_t i = 0; i < ARRAY_LEN(marks); i++)
        if (str_starts(name, str_c(marks[i])))
            return str_n(name.p + 4, name.n - 4);
    return name;
}

/**
 * Append text that is in no node, such as the number of a list item.
 * @param w (Walk*)
 * @param e (const Element*)
 * @param which (int) PSEUDO_ of css.h
 * @return (void)
 */
static void run_generated(Walk* w, const Element* e, int which) {
    if (w->mute || (which == PSEUDO_MARKER && plain_bullet(atom_str(CS(e)->list_type))))
        return;
    Buf b = {0};
    aria_generated(e, which, &b);
    if (b.n) {
        Str was  = buf_str(&w->run);
        size_t n = was.n;
        aria_squeeze(buf_str(&b), &w->run, MAX_LABEL);
        w->run16 += (u32)utf8_to_utf16_len(str_sub(buf_str(&w->run), n, w->run.n));
        if (!w->first)
            w->first = &e->n;
        node_client_rects(page_layout(w->page), (Node*)&e->n, grow, &w->made);
    }
    buf_free(&b);
}

/**
 * Add visible text to the run of text that becomes one item.
 * @param w (Walk*)
 * @param n (Node*)
 * @return (void)
 */
static void walk_text(Walk* w, Node* n) {
    const Element* p        = as_el(flat_parent(n));
    const ComputedStyle* cs = p ? CS(p) : NULL;
    if (w->mute || (cs && cs->visibility != VIS_VISIBLE))
        return;
    if (cs && cs->lang != w->lang) {
        flush(w);
        w->lang = cs->lang;
    }
    Text* t = as_text(n);
    u32 off = 0;
    for (size_t at = 0, from = 0; at < t->data.n && !w->out->full; from = at) {
        size_t before = w->marks.n;
        off           = run_text(w, t, keeps_space(cs), &at, off);
        if (w->marks.n == before)
            continue;
        if (!w->first)
            w->first = n;
        text_byte_rects(page_layout(w->page), t, from, at, grow, &w->box);
        if (at < t->data.n || w->run.n > 1200)
            flush(w);
    }
}

/**
 * Read a number from an attribute.
 * @param e (const Element*)
 * @param name (Atom)
 * @param or_else (f64)
 * @return (f64)
 */
static f64 number(const Element* e, Atom name, f64 or_else) {
    Str s = e->attrs.n ? str_trim(el_get(e, name)) : (Str){0};
    char b[40], *end;
    if (!s.n || s.n >= sizeof b)
        return or_else;
    memcpy(b, s.p, s.n);
    b[s.n] = 0;
    f64 v  = strtod(b, &end);
    return end > b && isfinite(v) ? v : or_else;
}

/**
 * Read a whole number of a sensible size from an attribute.
 * @param e (const Element*)
 * @param name (Atom)
 * @param or_else (int)
 * @return (int)
 */
static int whole(const Element* e, Atom name, int or_else) {
    return (int)CLAMP(number(e, name, or_else), -1, 1e6);
}

/**
 * Tell whether an element opens or closes something, and what state it is in.
 * @param e (const Element*)
 * @param r (AriaRole)
 * @return (u32) WAS_EXPANDED, WAS_COLLAPSED, WAS_MENU
 */
static u32 opens(const Element* e, AriaRole r) {
    u32 is = 0;
    if (r == ARIA_html_summary)
        is = el_has(as_el(e->n.parent), A_open) ? WAS_EXPANDED : WAS_COLLAPSED;
    else if (aria_is(e, ATOM("aria-expanded"), "true"))
        is = WAS_EXPANDED;
    else if (aria_is(e, ATOM("aria-expanded"), "false"))
        is = WAS_COLLAPSED;
    Str pop = el_get(e, ATOM("aria-haspopup"));
    if ((pop.n && !str_ieq(pop, S("false"))) ||
        (control_type(e) == CTL_SELECT && !select_is_list(e)))
        is |= WAS_MENU;
    return is;
}

/**
 * Tell how a live region tells of changes.
 * @param e (const Element*)
 * @param r (AriaRole)
 * @return (u32) WAS_POLITE, WAS_ASSERTIVE, WAS_ATOMIC; 0 when it is none
 */
static u32 lively(const Element* e, AriaRole r) {
    Str live   = e->attrs.n ? el_get(e, ATOM("aria-live")) : (Str){0};
    u32 is     = str_ieq(live, S("assertive"))       ? WAS_ASSERTIVE
                 : str_ieq(live, S("polite"))        ? WAS_POLITE
                 : live.n                            ? 0
                 : r == ARIA_alert                   ? WAS_ASSERTIVE
                 : r == ARIA_status || r == ARIA_log ? WAS_POLITE
                                                     : 0;
    Str whole_ = e->attrs.n ? el_get(e, ATOM("aria-atomic")) : (Str){0};
    if (is && (str_ieq(whole_, S("true")) || (!whole_.n && (r == ARIA_alert || r == ARIA_status))))
        is |= WAS_ATOMIC;
    return is;
}

/**
 * Tell whether what the user has put into a control, or sent with its form, does not hold.
 * @param e (const Element*)
 * @return (bool)
 */
static bool user_invalid(const Element* e) {
    const Control* c = control_type(e) != CTL_NONE ? e->data : NULL;
    return c && c->touched && control_hooks.query && control_hooks.query(e, SEL_Q_INVALID) == 1;
}

/**
 * Collect the states of an element.
 * @param e (Element*)
 * @param r (AriaRole)
 * @return (u32) WAS_ bits
 */
static u32 states(Element* e, AriaRole r) {
    static const struct {
        const char* name;
        u32 is;
    } plain[] = {{"aria-required", WAS_REQUIRED}, {"aria-readonly", WAS_READONLY},
                 {"aria-busy", WAS_BUSY},         {"aria-modal", WAS_MODAL},
                 {"aria-selected", WAS_SELECTED}, {"aria-multiselectable", WAS_MANY}};

    u32 is = lively(e, r);
    if (aria_focusable(e))
        is |= WAS_FOCUSABLE;
    if (e->state & EL_VISITED)
        is |= WAS_VISITED;
    if (user_invalid(e))
        is |= WAS_INVALID;
    if (e->state & EL_MODAL)
        is |= WAS_MODAL;
    if (control_type(e) == CTL_PASSWORD)
        is |= WAS_SECRET;
    if (!e->attrs.n)
        return is | opens(e, r);
    for (size_t i = 0; i < ARRAY_LEN(plain); i++)
        if (aria_is(e, atom(str_c(plain[i].name)), "true"))
            is |= plain[i].is;
    if (control_type(e) != CTL_NONE) {
        is |= el_has(e, A_required) ? WAS_REQUIRED : 0;
        is |= el_has(e, A_readonly) ? WAS_READONLY : 0;
    }
    Str wrong = str_trim(el_get(e, ATOM("aria-invalid")));
    if (wrong.n && !str_ieq(wrong, S("false")))
        is |= WAS_INVALID;
    if (aria_is(e, ATOM("aria-orientation"), "vertical"))
        is |= WAS_VERTICAL;
    if (aria_author_name(e))
        is |= WAS_NAMED;
    return is | opens(e, r);
}

/**
 * Note what an element has besides its name: descriptions, errors, place in a set.
 * @param w (Walk*)
 * @param e (Element*)
 * @param it (WebAxItem*)
 * @return (void)
 */
static void details(Walk* w, Element* e, WebAxItem* it) {
    if (!e->attrs.n)
        return;
    Buf b = {0};
    aria_description(e, &b);
    if (b.n)
        it->help = keep(w, buf_str(&b));
    Element* wrong;
    if ((it->is & WAS_INVALID) && aria_refs(e, ATOM("aria-errormessage"), &wrong, 1)) {
        b.n = 0;
        for (Node* n = wrong->n.first; n; n = node_next(n, &wrong->n))
            if (is_text(n) && is_el(n->parent) && aria_seen(as_el(n->parent)))
                aria_squeeze(buf_str(&as_text(n)->data), &b, MAX_LABEL);
        if (b.n)
            it->error = keep(w, buf_str(&b));
    }
    if (!it->error && user_invalid(e) && control_hooks.complaint) {
        b.n = 0;
        control_hooks.complaint(e, &b);
        if (b.n)
            it->error = keep(w, buf_str(&b));
    }
    buf_free(&b);
    it->hint    = keep_attr(w, e, A_placeholder);
    it->hint    = it->hint ? it->hint : keep_attr(w, e, ATOM("aria-placeholder"));
    it->says    = keep_attr(w, e, ATOM("aria-roledescription"));
    it->keys    = keep_attr(w, e, ATOM("aria-keyshortcuts"));
    it->current = keep_attr(w, e, ATOM("aria-current"));
    if (it->current && str_ieq(str_c(it->current), S("false")))
        it->current = NULL;
    it->pos   = MAX(0, whole(e, ATOM("aria-posinset"), 0));
    it->count = MAX(0, whole(e, ATOM("aria-setsize"), 0));
    if (aria_is(e, ATOM("aria-sort"), "ascending"))
        it->sort = 1;
    else if (aria_is(e, ATOM("aria-sort"), "descending"))
        it->sort = -1;
}

/**
 * Return the level of a heading or a tree item: aria-level or that of its tag, else 2.
 * @param e (const Element*)
 * @return (int)
 */
static int level_of(const Element* e) {
    int l = whole(e, ATOM("aria-level"), 0);
    return l > 0                                                  ? MIN(l, 99)
           : e->ns == NS_HTML && e->tag >= T_h1 && e->tag <= T_h6 ? (int)(e->tag - T_h1) + 1
                                                                  : 2;
}

/**
 * Tell whether an element is the root of a part that can be edited, which is no control.
 * @param e (const Element*)
 * @return (bool)
 */
bool webax_editable(const Element* e) {
    return e->attrs.n && control_type(e) == CTL_NONE && el_has(e, A_contenteditable) &&
           !aria_is(e, A_contenteditable, "false");
}

/**
 * Return the kind of item that an element with a role is.
 * @param e (Element*)
 * @param r (AriaRole)
 * @return (int) WAX_; WAX_NONE when only what is in it counts
 */
static int kind_of(Element* e, AriaRole r) {
    static const u8 kinds[ARIA__N] = {[ARIA_heading]          = WAX_HEADING,
                                      [ARIA_doc_subtitle]     = WAX_HEADING,
                                      [ARIA_link]             = WAX_LINK,
                                      [ARIA_doc_backlink]     = WAX_LINK,
                                      [ARIA_doc_biblioref]    = WAX_LINK,
                                      [ARIA_doc_glossref]     = WAX_LINK,
                                      [ARIA_doc_noteref]      = WAX_LINK,
                                      [ARIA_image]            = WAX_IMAGE,
                                      [ARIA_doc_cover]        = WAX_IMAGE,
                                      [ARIA_graphics_symbol]  = WAX_IMAGE,
                                      [ARIA_button]           = WAX_BUTTON,
                                      [ARIA_html_summary]     = WAX_BUTTON,
                                      [ARIA_menuitem]         = WAX_BUTTON,
                                      [ARIA_option]           = WAX_BUTTON,
                                      [ARIA_checkbox]         = WAX_CHECK,
                                      [ARIA_switch]           = WAX_CHECK,
                                      [ARIA_menuitemcheckbox] = WAX_CHECK,
                                      [ARIA_radio]            = WAX_RADIO,
                                      [ARIA_menuitemradio]    = WAX_RADIO,
                                      [ARIA_tab]              = WAX_RADIO,
                                      [ARIA_combobox]         = WAX_POPUP,
                                      [ARIA_slider]           = WAX_SLIDER,
                                      [ARIA_spinbutton]       = WAX_SLIDER,
                                      [ARIA_scrollbar]        = WAX_SLIDER,
                                      [ARIA_textbox]          = WAX_FIELD,
                                      [ARIA_searchbox]        = WAX_FIELD,
                                      [ARIA_meter]            = WAX_METER,
                                      [ARIA_progressbar]      = WAX_METER,
                                      [ARIA_separator]        = WAX_LINE,
                                      [ARIA_doc_pagebreak]    = WAX_LINE};

    ControlType t = control_type(e);
    if (control_is_text(t))
        return t == CTL_TEXTAREA ? WAX_AREA : WAX_FIELD;
    if (t == CTL_HIDDEN || (t == CTL_OPTION && r == ARIA_option))
        return WAX_NONE;
    if (t == CTL_SELECT)
        return WAX_POPUP;
    if (webax_editable(e))
        return WAX_AREA;
    if (r == ARIA_textbox && aria_is(e, ATOM("aria-multiline"), "true"))
        return WAX_AREA;
    if (kinds[r])
        return kinds[r];
    if (r == ARIA_graphics_document)
        return aria_author_name(e) || el_first_child(&e->n) ? WAX_NONE : WAX_IMAGE;
    if (r == ARIA_group && !aria_author_name(e) && !el_is(&e->n, T_fieldset) &&
        !el_is(&e->n, T_details) && !el_is(&e->n, T_optgroup))
        return WAX_NONE;
    static const u8 through[] = {
        ARIA_generic,     ARIA_none,          ARIA_paragraph,    ARIA_emphasis,  ARIA_strong,
        ARIA_subscript,   ARIA_superscript,   ARIA_time,         ARIA_code,      ARIA_mark,
        ARIA_deletion,    ARIA_insertion,     ARIA_suggestion,   ARIA_html_cite, ARIA_rowgroup,
        ARIA_html_canvas, ARIA_sectionheader, ARIA_sectionfooter};
    for (size_t i = 0; i < ARRAY_LEN(through); i++)
        if (through[i] == r)
            return WAX_NONE;
    return WAX_GROUP;
}

static void walk(Walk* w, Node* n, int depth);

/**
 * Append the words below an element as they are, for the value of an editable one.
 * @param e (Element*)
 * @param b (Buf*)
 * @return (void)
 */
static void words(Element* e, Buf* b) {
    int left = 5000;
    for (Node* n = e->n.first; n && left-- && b->n < MAX_LABEL; n = node_next(n, &e->n)) {
        const Element* p = as_el(n->parent);
        if (is_text(n) && p && aria_seen(p))
            aria_squeeze(buf_str(&as_text(n)->data), b, MAX_LABEL);
        else if (is_el(n) && as_el(n)->style && CS(as_el(n))->display != DISP_INLINE)
            aria_squeeze(S(" "), b, MAX_LABEL);
    }
    while (b->n && b->p[b->n - 1] == ' ')
        b->n--;
}

/**
 * Append what a field, slider or list has as its value; a password gives dots, one for each unit
 * of UTF-16 that the caret goes over.
 * @param e (Element*)
 * @param t (ControlType)
 * @param role (int)
 * @param value (Buf*)
 * @return (void)
 */
static void leaf_value(Element* e, ControlType t, int role, Buf* value) {
    if (t == CTL_PASSWORD) {
        for (size_t i = 0, k = utf8_to_utf16_len(control_value(e)); i < k && i < 1000; i++)
            buf_puts(value, S("\xE2\x80\xA2"));
    } else if (role == WAX_SLIDER || role == WAX_METER) {
        Str said = el_get(e, ATOM("aria-valuetext"));
        if (!said.n)
            said = el_get(e, ATOM("aria-valuenow"));
        if (!said.n)
            said = t != CTL_NONE ? control_value(e) : el_get(e, A_value);
        buf_puts(value, said);
    } else if (role == WAX_FIELD || role == WAX_AREA) {
        if (t != CTL_NONE)
            buf_puts(value, str_cut(control_value(e), MAX_FIELD));
        else
            words(e, value);
    } else if (role == WAX_POPUP && t == CTL_SELECT) {
        for (Element* o = select_next(e, NULL); o; o = select_next(e, o))
            if (option_selected(o)) {
                if (value->n)
                    buf_puts(value, S(", "));
                option_text(o, value);
            }
    } else if (role == WAX_POPUP)
        words(e, value);
}

/**
 * Tell whether a check box, radio button or something with such a role is on.
 * @param e (Element*)
 * @param t (ControlType)
 * @return (bool)
 */
static bool leaf_on(Element* e, ControlType t) {
    if (t == CTL_CHECKBOX || t == CTL_RADIO)
        return control_checked(e);
    return aria_is(e, ATOM("aria-checked"), "true") || aria_is(e, ATOM("aria-selected"), "true") ||
           aria_is(e, ATOM("aria-pressed"), "true");
}

/**
 * Note the range that a slider or a meter goes through.
 * @param e (Element*)
 * @param t (ControlType)
 * @param it (WebAxItem*)
 * @return (void)
 */
static void range_of(Element* e, ControlType t, WebAxItem* it) {
    bool native = t == CTL_RANGE || t == CTL_NUMBER;
    f64 least   = number(e, ATOM("aria-valuemin"), number(e, A_min, 0)),
        most    = number(e, ATOM("aria-valuemax"),
                         number(e, A_max, t == CTL_RANGE || it->role == WAX_SLIDER ? 100 : 1));
    if (native && t == CTL_NUMBER && !el_has(e, A_max))
        most = least;
    char b[40];
    Str v   = native ? control_value(e) : (Str){0};
    f64 now = number(e, ATOM("aria-valuenow"), number(e, A_value, least));
    if (v.n && v.n < sizeof b) {
        memcpy(b, v.p, v.n);
        b[v.n] = 0;
        now    = strtod(b, NULL);
    }
    it->min = (f32)least;
    it->max = (f32)MAX(least, most);
    it->now = (f32)now;
}

/**
 * Begin the item of an element: its states and its place, no name yet.
 * @param w (Walk*)
 * @param e (Element*)
 * @param role (int)
 * @param r (AriaRole)
 * @return (WebAxItem)
 */
static WebAxItem item_for(Walk* w, Element* e, int role, AriaRole r) {
    WebAxItem it = {.role     = (u8)role,
                    .aria     = (u8)r,
                    .node     = &e->n,
                    .is       = states(e, r),
                    .focused  = w->focus == e,
                    .disabled = sel_is_disabled(e) || aria_is(e, ATOM("aria-disabled"), "true")};
    if (role == WAX_HEADING || r == ARIA_treeitem)
        it.level = (u8)level_of(e);
    node_client_rects(page_layout(w->page), &e->n, grow, &it.r);
    details(w, e, &it);
    return it;
}

/**
 * Return the name of a control without one: what it shows by itself.
 * @param t (ControlType)
 * @return (Str) empty when it shows nothing
 */
static Str own_words(ControlType t) {
    return tr_text(t == CTL_FILE ? S("Choose File") : t == CTL_COLOR ? S("Color") : S(""));
}

/**
 * Tell whether an element is a check box or a radio button.
 * @param e (const Element*) may be NULL
 * @return (bool)
 */
static bool is_tick(const Element* e) {
    return e && (control_type(e) == CTL_CHECKBOX || control_type(e) == CTL_RADIO);
}

/**
 * Return the label that a check box or radio button lies in, without anything else to press.
 * @param e (Element*)
 * @return (Element*) or NULL
 */
static Element* label_around(Element* e) {
    Node* n = e->n.parent;
    while (n && !el_is(n, T_label))
        n = n->parent;
    if (!n || el_has(as_el(n), A_for))
        return NULL;
    for (Node* k = node_next(n, n); k; k = node_next(k, n))
        if (is_el(k) && as_el(k) != e && aria_focusable(as_el(k)))
            return NULL;
    return as_el(n);
}

/**
 * Tell whether a label says nothing but the name of a check box or a radio button that can be
 * seen, which would be read twice.
 * @param l (Element*)
 * @return (bool)
 */
static bool only_names(Element* l) {
    Element* to = NULL;
    if (el_has(l, A_for)) {
        Atom id = atom_find(el_get(l, A_for));
        to      = id && !l->n.in_shadow ? doc_by_id(l->n.doc, id) : NULL;
    }
    for (Node* n = node_next(&l->n, &l->n); n; n = node_next(n, &l->n)) {
        Element* e = as_el(n);
        if (!to && is_tick(e))
            to = e;
        else if (e && e != to && (aria_focusable(e) || control_type(e) != CTL_NONE))
            return false;
    }
    if (!is_tick(to) || !aria_seen(to) || aria_author_name(to) || aria_hidden(to))
        return false;
    Box* b = box_of(&to->n);
    return b && !rect_empty(box_page_rect(b, true));
}

/**
 * Add an element that is one item, with name, value and state.
 * @param w (Walk*)
 * @param e (Element*)
 * @param role (int)
 * @param r (AriaRole)
 * @return (void)
 */
static void leaf(Walk* w, Element* e, int role, AriaRole r) {
    WebAxItem it  = item_for(w, e, role, r);
    ControlType t = control_type(e);
    Buf label = {0}, value = {0};
    aria_name(e, &label);
    if (!label.n)
        buf_puts(&label, own_words(t));
    if (role == WAX_BUTTON && el_has(e, ATOM("aria-pressed"))) {
        it.role = WAX_CHECK;
        it.is |= WAS_TOGGLE;
    }
    if (r == ARIA_switch)
        it.is |= WAS_SWITCH;
    Element* around = is_tick(e) ? label_around(e) : NULL;
    if (around && !rect_empty(it.r))
        node_client_rects(page_layout(w->page), &around->n, grow, &it.r);
    if (it.role == WAX_CHECK || it.role == WAX_RADIO) {
        it.on = leaf_on(e, t);
        if ((e->state & EL_INDETERMINATE) || aria_is(e, ATOM("aria-checked"), "mixed") ||
            aria_is(e, ATOM("aria-pressed"), "mixed"))
            it.is |= WAS_MIXED;
    } else
        leaf_value(e, t, role, &value);
    if (role == WAX_SLIDER || role == WAX_METER)
        range_of(e, t, &it);
    it.label  = keep(w, unbulleted(e, buf_str(&label)));
    bool text = role == WAX_FIELD || role == WAX_AREA;
    it.value  = text ? keep_field(w, buf_str(&value)) : keep(w, buf_str(&value));
    if (role != WAX_IMAGE || label.n)
        put(w, it, text ? str_c(it.value) : str_c(it.label));
    buf_free(&label);
    buf_free(&value);
}

/**
 * Take back an item that turned out to have nothing in it, or finish it.
 * @param w (Walk*)
 * @param i (int)
 * @param stay (bool) keep it though it is empty
 * @return (void)
 */
static void close_item(Walk* w, int i, bool stay) {
    WebAx* l      = w->out;
    WebAxItem* it = &l->p[i];
    if ((int)l->n == i + 1 && !stay) {
        l->n = (size_t)i;
        return;
    }
    it->end  = (int)l->n;
    Rect all = {0};
    for (int k = i + 1; k < it->end; k = l->p[k].end) {
        grow(&all, l->p[k].r);
        it->n = l->p[k].at + l->p[k].n;
    }
    if (it->end > i + 1) {
        for (int k = i + 1; k < it->end; k++)
            if (l->p[k].n) {
                it->at = l->p[k].at;
                break;
            }
        it->n = it->n > it->at ? it->n - it->at : 0;
    }
    if (rect_empty(it->r))
        it->r = all;
    if (rect_empty(it->r))
        it->r = (Rect){w->dx, w->dy, 1, 1};
}

/**
 * Tell whether a table arranges a page and is no table of data.
 * @param e (Element*)
 * @param rows (int*) set to how many it has
 * @param cols (int*)
 * @return (bool)
 */
static bool for_layout(Element* e, int* rows, int* cols) {
    static const char* const signs[] = {"summary", "rules", "aria-colcount", "aria-rowcount"};
    bool data = el_has(e, A_role) || aria_author_name(e), nested = false, frames = false;
    for (size_t i = 0; i < ARRAY_LEN(signs); i++)
        data |= el_has(e, atom(str_c(signs[i])));
    *rows = *cols = 0;
    int left = 20000, in_row = 0;
    for (Node* n = e->n.first; n && left--; n = node_next(n, &e->n)) {
        if (el_is(n, T_tr)) {
            ++*rows;
            in_row = 0;
        } else if (el_is(n, T_td) || el_is(n, T_th)) {
            *cols = MAX(*cols, ++in_row);
            data |= el_is(n, T_th) || el_has(as_el(n), ATOM("scope")) ||
                    el_has(as_el(n), ATOM("headers"));
            frames |= as_el(n)->style && CS(as_el(n))->border_w[2] > 0;
        } else if (el_is(n, T_caption) || el_is(n, T_thead) || el_is(n, T_tfoot))
            data = true;
        else if (el_is(n, T_table))
            nested = true;
    }
    return !data && (nested || *rows < 2 || *cols < 2 || (!frames && *rows < 20));
}

/**
 * Read what is in an element, with the text that is made before and after it.
 * @param w (Walk*)
 * @param e (Element*)
 * @param depth (int)
 * @return (void)
 */
static void inside(Walk* w, Element* e, int depth) {
    run_generated(w, e, PSEUDO_MARKER);
    run_generated(w, e, PSEUDO_BEFORE);
    for (Node* c = flat_first(&e->n); c; c = flat_next(c))
        walk(w, c, depth + 1);
    for (size_t i = 0; i < w->owned.n; i++)
        if (w->owned.p[i].owner == e) {
            const Element* was = w->taken;
            flush(w);
            w->taken = w->owned.p[i].kid;
            walk(w, &w->owned.p[i].kid->n, depth + 1);
            w->taken = was;
        }
    run_generated(w, e, PSEUDO_AFTER);
}

/**
 * Set where a row or a cell is in its table.
 * @param w (Walk*)
 * @param e (Element*)
 * @param it (WebAxItem*)
 * @return (void)
 */
static void place_in_table(Walk* w, Element* e, WebAxItem* it) {
    Table* t = w->table;
    if (it->aria == ARIA_row) {
        t->row++;
        t->col  = 0;
        it->row = MAX(0, whole(e, ATOM("aria-rowindex"), t->row + 1) - 1);
        for (int i = 0; i < t->cols; i++)
            t->below[i] -= t->below[i] > 0 && t->row > 0;
        return;
    }
    while (t->col < MAX_COLS - 1 && t->below[t->col])
        t->col++;
    bool html = e->ns == NS_HTML && (e->tag == T_td || e->tag == T_th);
    it->rows  = CLAMP(whole(e, html ? A_rowspan : ATOM("aria-rowspan"), 1), 1, 60000);
    it->cols  = CLAMP(whole(e, html ? A_colspan : ATOM("aria-colspan"), 1), 1, MAX_COLS);
    it->row   = MAX(0, whole(e, ATOM("aria-rowindex"), MAX(t->row, 0) + 1) - 1);
    it->col   = MAX(0, whole(e, ATOM("aria-colindex"), t->col + 1) - 1);
    for (int i = 0; i < it->cols && t->col < MAX_COLS; i++)
        t->below[t->col++] = (u16)it->rows;
    t->cols = MAX(t->cols, t->col);
}

/**
 * Tell whether a role is that of a cell.
 * @param r (int) AriaRole
 * @return (bool)
 */
static bool is_cell(int r) {
    return r == ARIA_cell || r == ARIA_gridcell || r == ARIA_columnheader || r == ARIA_rowheader;
}

/**
 * Number the items of a list, a menu or the like, and tell it how many it has.
 * @param l (WebAx*)
 * @param i (int)
 * @return (void)
 */
static void number_set(WebAx* l, int i) {
    static const u8 sets[][5] = {
        {ARIA_list, ARIA_listitem},
        {ARIA_listbox, ARIA_option},
        {ARIA_radiogroup, ARIA_radio},
        {ARIA_tablist, ARIA_tab},
        {ARIA_menu, ARIA_menuitem, ARIA_menuitemcheckbox, ARIA_menuitemradio},
        {ARIA_menubar, ARIA_menuitem, ARIA_menuitemcheckbox, ARIA_menuitemradio},
        {ARIA_tree, ARIA_treeitem},
        {ARIA_group, ARIA_treeitem},
        {ARIA_feed, ARIA_article}};
    const u8* set = NULL;
    for (size_t s = 0; s < ARRAY_LEN(sets) && !set; s++)
        if (sets[s][0] == l->p[i].aria)
            set = sets[s];
    int n = 0;
    for (int pass = 0; set && pass < 2; pass++) {
        int at = 0;
        for (int k = i + 1; k < l->p[i].end; k++) {
            if (!memchr(set + 1, l->p[k].aria, 4) || !l->p[k].aria)
                continue;
            at++;
            if (pass && !l->p[k].pos)
                l->p[k].pos = at;
            if (pass && !l->p[k].count)
                l->p[k].count = n;
            k = l->p[k].end - 1;
        }
        n = at;
    }
    if (set)
        l->p[i].count = n;
}

/**
 * Name the item of an element that has parts, where its name is not what they say anyway.
 * @param w (Walk*)
 * @param e (Element*)
 * @param it (WebAxItem*)
 * @return (void)
 */
static void name_group(Walk* w, Element* e, WebAxItem* it) {
    AriaRole r = (AriaRole)it->aria;
    if ((r == ARIA_row || r == ARIA_cell || r == ARIA_gridcell) && !(it->is & WAS_NAMED))
        return;
    Buf b = {0};
    aria_name(e, &b);
    if (!b.n && it->role == WAX_LINK) {
        Str to = el_get(e, A_href);
        aria_squeeze(str_cut(to, 200), &b, MAX_LABEL);
    }
    it->label = keep(w, unbulleted(e, buf_str(&b)));
    buf_free(&b);
    if (it->role != WAX_LINK)
        return;
    Url u;
    Str to = el_get(e, el_has(e, A_href) ? A_href : A_xlink_href);
    if (url_parse(to, page_url(w->page), &u)) {
        it->url = keep(w, u.href);
        url_free(&u);
    }
}

/**
 * Add an element that has parts, and its parts.
 * @param w (Walk*)
 * @param e (Element*)
 * @param role (int)
 * @param r (AriaRole)
 * @param depth (int)
 * @return (void)
 */
static void group(Walk* w, Element* e, int role, AriaRole r, int depth) {
    WebAxItem it = item_for(w, e, role, r);
    bool table   = r == ARIA_table || r == ARIA_grid || r == ARIA_treegrid;
    Table* was   = w->table;
    int rows = 0, cols = 0;
    if (table && el_is(&e->n, T_table) && for_layout(e, &rows, &cols)) {
        w->table = NULL;
        inside(w, e, depth);
        w->table = was;
        return;
    }
    if (w->table && !table && (r == ARIA_row || is_cell(r)))
        place_in_table(w, e, &it);
    name_group(w, e, &it);
    int i = put(w, it, (Str){0});
    if (i < 0)
        return;
    int up = w->up;
    w->up  = i;
    if (table)
        *(w->table = xcalloc(1, sizeof(Table))) = (Table){.item = i, .row = -1};
    inside(w, e, depth);
    flush(w);
    w->up            = up;
    WebAxItem* at    = &w->out->p[i];
    const bool names = role == WAX_LINK || role == WAX_HEADING;
    if (table) {
        at->row = MAX(whole(e, ATOM("aria-rowcount"), 0), w->table->row + 1);
        at->col = MAX(whole(e, ATOM("aria-colcount"), 0), w->table->cols);
        free(w->table);
        w->table = was;
    }
    bool stay = (names && *at->label && !rect_empty(at->r)) || is_cell(r) ||
                (at->is & (WAS_POLITE | WAS_ASSERTIVE | WAS_FOCUSABLE)) ||
                (*at->label && !rect_empty(at->r));
    close_item(w, i, stay);
    if ((int)w->out->n <= i)
        return;
    number_set(w->out, i);
    if (role == WAX_AREA) {
        Buf b = {0};
        at    = &w->out->p[i];
        webax_string(w->out, at->at, at->at + at->n, &b);
        at->value = keep_field(w, buf_str(&b));
        buf_free(&b);
    }
}

/**
 * Add a <select> that shows as a list, with its options, those scrolled out of sight too.
 * @param w (Walk*)
 * @param e (Element*)
 * @param r (AriaRole)
 * @return (void)
 */
static void list_box(Walk* w, Element* e, AriaRole r) {
    WebAxItem it = item_for(w, e, WAX_GROUP, r);
    if (el_has(e, A_multiple))
        it.is |= WAS_MANY;
    Buf b = {0};
    aria_name(e, &b);
    it.label = keep(w, buf_str(&b));
    int i = put(w, it, (Str){0}), up = w->up;
    if (i < 0) {
        buf_free(&b);
        return;
    }
    w->up = i;
    for (Element* o = select_next(e, NULL); o; o = select_next(e, o)) {
        WebAxItem x = item_for(w, o, WAX_BUTTON, ARIA_option);
        b.n         = 0;
        option_label(o, &b);
        x.disabled |= option_disabled(o);
        x.is |= option_selected(o) ? WAS_SELECTED : 0;
        x.label = keep(w, str_trim(buf_str(&b)));
        w->line = true;
        put(w, x, str_c(x.label));
    }
    w->up = up;
    buf_free(&b);
    close_item(w, i, true);
    number_set(w->out, i);
}

/**
 * Return the element whose place in the tree aria-owns gives to another one, or its owner.
 * @param w (const Walk*)
 * @param e (const Element*)
 * @return (Element*) NULL when it is where it is
 */
static Element* owner_of(const Walk* w, const Element* e) {
    for (size_t i = 0; i < w->owned.n; i++)
        if (w->owned.p[i].kid == e)
            return w->owned.p[i].owner;
    return NULL;
}

/**
 * Tell whether an element would come to lie in itself if another one owned it.
 * @param w (const Walk*)
 * @param kid (const Element*)
 * @param owner (Element*)
 * @return (bool)
 */
static bool circular(const Walk* w, const Element* kid, Element* owner) {
    Node* at = &owner->n;
    for (int left = 2000; at && left; left--) {
        Element *e = as_el(at), *to = e ? owner_of(w, e) : NULL;
        if (e == kid)
            return true;
        at = to ? &to->n : flat_parent(at);
    }
    return at != NULL;
}

/**
 * Find what aria-owns puts elsewhere in a document: the first owner of each element counts.
 * @param w (Walk*)
 * @param d (Document*)
 * @return (void)
 */
static void find_owned(Walk* w, Document* d) {
    Atom owns = ATOM("aria-owns");
    int left  = 2 * MAX_OWNED;
    for (Node* n = d->n.first; n && left > 0; n = node_next(n, &d->n)) {
        Element* e = as_el(n);
        Element* kids[64];
        if (!e || !e->attrs.n || !el_has(e, owns))
            continue;
        for (int i = 0, k = aria_refs(e, owns, kids, ARRAY_LEN(kids)); i < k && left-- > 0; i++)
            if (w->owned.n < MAX_OWNED && !owner_of(w, kids[i]) && !circular(w, kids[i], e))
                vec_push(&w->owned, ((Owned){kids[i], e}));
    }
}

/**
 * Return the part of a widget that has the focus while the widget keeps the keyboard.
 * @param p (Page*)
 * @return (Element*) or NULL
 */
Element* webax_active(Page* p) {
    Element *e = page_focused(p), *a;
    return e && aria_refs(e, ATOM("aria-activedescendant"), &a, 1) && aria_seen(a) ? a : NULL;
}

/**
 * Mark what has the focus when the active part of it turned out to be no item.
 * @param w (const Walk*)
 * @param from (size_t) the first item of the page
 * @return (void)
 */
static void find_focus(const Walk* w, size_t from) {
    const Element* e = page_focused(w->page);
    WebAxItem* host  = NULL;
    for (size_t i = from; e && i < w->out->n; i++) {
        if (w->out->p[i].focused)
            return;
        if (w->out->p[i].node == &e->n)
            host = &w->out->p[i];
    }
    if (host)
        host->focused = true;
}

/**
 * Add the items of a page, its document's origin at dx, dy.
 * @param up (Walk*)
 * @param p (Page*)
 * @param dx (f32)
 * @param dy (f32)
 * @return (void)
 */
static void collect(Walk* up, Page* p, f32 dx, f32 dy) {
    Document* d = page_document(p);
    if (!d || !page_layout(p))
        return;
    Element* modal = aria_modal(p);
    Element* b     = modal ? modal : doc_body(d) ? doc_body(d) : doc_element(d);
    Walk w         = {.out   = up->out,
                      .page  = p,
                      .dx    = dx,
                      .dy    = dy,
                      .up    = up->up,
                      .line  = true,
                      .depth = up->depth + 1,
                      .until = up->until};
    if (b && b->style)
        w.lang = CS(b)->lang;
    w.page_lang = up->depth < 0 ? 0 : up->page_lang;
    w.focus     = webax_active(p);
    if (!w.focus || control_is_text(control_type(page_focused(p))))
        w.focus = page_focused(p);
    size_t from = up->out->n;
    find_owned(&w, d);
    if (b)
        walk(&w, &b->n, 0);
    flush(&w);
    find_focus(&w, from);
    vec_free(&w.owned);
    buf_free(&w.run);
    vec_free(&w.marks);
}

/**
 * Add an iframe and the items of the page in it. What is scrolled out of it is there too.
 * @param w (Walk*)
 * @param e (Element*)
 * @return (void)
 */
static void walk_frame(Walk* w, Element* e) {
    Page* f = page_of_frame(e);
    Box* b  = box_of(&e->n);
    if (!f || !b || w->depth > 4)
        return;
    Rect r = box_page_rect(b, true), in = box_content_rect(b);
    if (in.w < 2 || in.h < 2)
        return;
    WebAxItem it = item_for(w, e, WAX_GROUP, ARIA_html_iframe);
    if (page_is_away(f)) {
        it.frame = page_serial(f);
        it.r     = (Rect){w->dx + r.x + in.x, w->dy + r.y + in.y, in.w, in.h};
    }
    Buf name = {0};
    aria_name(e, &name);
    it.label = keep(w, buf_str(&name));
    buf_free(&name);
    int i = put(w, it, (Str){0}), up = w->up;
    if (i < 0)
        return;
    f32 sx, sy;
    page_scroll_pos(f, &sx, &sy);
    w->up = i;
    collect(w, f, w->dx + r.x + in.x - sx, w->dy + r.y + in.y - sy);
    w->up = up;
    close_item(w, i, page_is_away(f));
}

/**
 * Return the role of an element for this list, which knows a few more than the standards.
 * @param e (Element*)
 * @return (AriaRole)
 */
static AriaRole role_here(Element* e) {
    AriaRole r = aria_role(e);
    return r == ARIA_generic && el_is(&e->n, T_dl) ? ARIA_list : r;
}

/**
 * Return the kind of item that an element is where it stands.
 * @param w (const Walk*)
 * @param e (Element*)
 * @param r (AriaRole)
 * @return (int) WAX_; WAX_NONE when only what is in it counts
 */
static int kind_here(const Walk* w, Element* e, AriaRole r) {
    int role = kind_of(e, r);
    if ((r == ARIA_row || is_cell(r)) && !w->table && !el_has(e, A_role))
        role = WAX_NONE;
    return role == WAX_NONE && lively(e, r) ? WAX_GROUP : role;
}

/**
 * Add an element that has parts, one that cannot be seen only with what can be seen in it.
 * @param w (Walk*)
 * @param e (Element*)
 * @param role (int)
 * @param r (AriaRole)
 * @param depth (int)
 * @return (void)
 */
static void walk_parts(Walk* w, Element* e, int role, AriaRole r, int depth) {
    void (*end)(Walk*) = role == WAX_LINK && CS(e)->display == DISP_INLINE ? flush : cut;
    bool seen          = CS(e)->visibility == VIS_VISIBLE;
    end(w);
    if (r == ARIA_html_iframe && seen)
        walk_frame(w, e);
    else if (r != ARIA_html_iframe && seen)
        group(w, e, role, r, depth);
    else
        inside(w, e, depth);
    end(w);
}

/**
 * Add an element and the items below it.
 * @param w (Walk*)
 * @param e (Element*)
 * @param depth (int)
 * @return (void)
 */
static void walk_element(Walk* w, Element* e, int depth) {
    AriaRole r = role_here(e);
    int role   = kind_here(w, e, r);
    bool seen  = CS(e)->visibility == VIS_VISIBLE;
    bool parts = role == WAX_GROUP || role == WAX_LINK || role == WAX_HEADING || webax_editable(e);
    bool list  = control_type(e) == CTL_SELECT && select_is_list(e);
    if (role == WAX_NONE) {
        bool block = CS(e)->display != DISP_INLINE && CS(e)->display != DISP_CONTENTS;
        bool mute  = el_is(&e->n, T_label) && only_names(e);
        if (block || el_is(&e->n, T_br))
            cut(w);
        w->mute += mute;
        inside(w, e, depth);
        w->mute -= mute;
        if (block)
            cut(w);
    } else if (parts)
        walk_parts(w, e, role, r, depth);
    else {
        cut(w);
        if (seen && list)
            list_box(w, e, r);
        else if (seen)
            leaf(w, e, role, r);
        cut(w);
    }
}

/**
 * Add the items in and below a node in reading order.
 * @param w (Walk*)
 * @param n (Node*)
 * @param depth (int)
 * @return (void)
 */
static void walk(Walk* w, Node* n, int depth) {
    w->out->full |= now_ms() > w->until;
    if (depth > 400 || w->out->full)
        return;
    if (is_text(n)) {
        walk_text(w, n);
        return;
    }
    Element* e = as_el(n);
    if (e && w->owned.n && e != w->taken && owner_of(w, e))
        return;
    if (!e || !e->style || CS(e)->display == DISP_NONE || aria_hidden(e) || el_is(n, T_script) ||
        el_is(n, T_style) || el_is(n, T_noscript) || (e->ns == NS_SVG && e->tag == T_title))
        return;
    Atom lang    = w->lang;
    Rect instead = w->instead;
    if (CS(e)->lang != lang) {
        flush(w);
        w->lang = CS(e)->lang;
    }
    if (CS(e)->content_visibility == 1 && rect_empty(instead))
        node_client_rects(page_layout(w->page), n, grow, &w->instead);
    walk_element(w, e, depth);
    if (w->lang != lang)
        flush(w);
    w->lang    = lang;
    w->instead = instead;
}

/**
 * Mix the state of a page and its frames into a number.
 * @param p (Page*)
 * @param mix (u64)
 * @param depth (int)
 * @return (u64)
 */
static u64 stamp_of(Page* p, u64 mix, int depth) {
    const Document* d = page_document(p);
    const Element* f  = page_focused(p);
    mix = (mix ^ (u64)(uintptr_t)d ^ (d ? d->version << 8 : 0)) * 0x9E3779B97F4A7C15ull;
    mix = (mix ^ (u64)(uintptr_t)f ^ mix >> 29) * 0xBF58476D1CE4E5B9ull;
    if (f && f->ns == NS_HTML) {
        ControlType t = control_type(f);
        u64 state     = is_tick(f)                              ? control_checked((Element*)f)
                        : t == CTL_SELECT && !select_is_list(f) ? (u64)select_index((Element*)f)
                                                                : 0;
        mix           = (mix ^ state) * 0x9E3779B97F4A7C15ull;
    }
    for (int i = 0, k = page_nframes(p); i < k && depth < 6; i++)
        mix = stamp_of(page_frame(p, i), mix, depth + 1);
    return mix;
}

/**
 * Return a number that changes with every change in the document of a page or of a frame in it, and
 * when the focus moves. What is typed into a field does not change it.
 * @param p (Page*)
 * @return (u64)
 */
u64 webax_stamp(Page* p) {
    if (!page_is_far(p))
        return stamp_of(p, 1, 0);
    WebAxWatch w;
    webax_watch(p, &w, false);
    return w.stamp;
}

/**
 * Write down what a page and its frames say, after updating their rendering.
 * @param p (Page*)
 * @param out (WebAx*) empty
 * @return (void)
 */
void webax_collect(Page* p, WebAx* out) {
    if (page_is_far(p)) {
        webax_far_collect(p, out);
        return;
    }
    page_update_rendering(p);
    Walk top = {.out = out, .up = -1, .depth = -1, .until = now_ms() + MAX_TIME};
    collect(&top, p, 0, 0);
    for (size_t i = 0; i < out->n; i++) {
        WebAxItem* it = &out->p[i];
        Element* e    = it->role == WAX_FIELD || it->role == WAX_AREA || it->role == WAX_POPUP
                            ? as_el((Node*)it->node)
                            : NULL;
        if (e && (it->is & WAS_SECRET || control_is_secret(e, str_c(it->label))))
            it->is |= WAS_KEPT;
    }
    out->stamp = webax_stamp(p);
}

/**
 * Free a list made by webax_collect.
 * @param l (WebAx*)
 * @return (void)
 */
void webax_free(WebAx* l) {
    vec_free(&l->text);
    vec_free(&l->runs);
    arena_free(&l->strings);
    vec_free(l);
    *l = (WebAx){0};
}

/**
 * Find the page that shows a document, among a page and its frames.
 * @param p (Page*)
 * @param d (const Document*)
 * @return (Page*) or NULL
 */
Page* webax_page_of(Page* p, const Document* d) {
    if (page_document(p) == d)
        return p;
    for (int i = 0, n = page_nframes(p); i < n; i++) {
        Page* q = webax_page_of(page_frame(p, i), d);
        if (q)
            return q;
    }
    return NULL;
}

/**
 * Return the element of an item, or the one around its text; NULL when it is gone.
 * @param p (Page*)
 * @param node (const Node*)
 * @return (Element*)
 */
Element* webax_find(Page* p, const Node* node) {
    Document* d = page_document(p);
    if (d)
        for (Node* n = &d->n; n; n = node_walk(n, &d->n, false))
            if (n == node)
                return is_el(n) ? as_el(n) : as_el(n->parent);
    for (int i = 0, k = page_nframes(p); i < k; i++) {
        Element* e = webax_find(page_frame(p, i), node);
        if (e)
            return e;
    }
    return NULL;
}
