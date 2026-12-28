#include "print.h"
#include "pages_priv.h"
#include "window_priv.h"
#include <math.h>
#include <stdio.h>

#define SIDE_W 268
#define LOW_W 500
#define SHEET_GAP 24.f
#define PX_IN 96.f
#define PX_MM (96.f / 25.4f)
#define MARGIN_MAX 0.4f

static const Paper papers[] = {{"A4", 210, 297, false},      {"US Letter", 8.5f, 11, true},
                               {"US Legal", 8.5f, 14, true}, {"Tabloid", 11, 17, true},
                               {"A3", 297, 420, false},      {"A5", 148, 210, false},
                               {"A6", 105, 148, false},      {"B5", 176, 250, false}};

#define EDGE PX(1), KW(solid), LD(0xdedee3, 0x38383c)
#define FIELD_W 142
static const CRule style[] = {
    R(SEL(IS_(root)), D(color_scheme, KW(light), KW(dark))),
    R(SEL(ANY), D(box_sizing, KW(border_box))),
    R(SEL(TAG(body)), D(margin, PX(0)), D(background_color, LD(0xe8e8ec, 0x141416)),
      D(color, LD(0x1d1d1f, 0xf1f1f3)),
      D(font, PX(13), SLASH, NUM(1.4), KW(system_ui), COMMA, KW(sans_serif))),
    R(SEL(TAG(main)), D(margin_right, PX(SIDE_W)), D(padding, PX(SHEET_GAP), PX(0), PX(8)),
      D(min_height, DIM(100, vh)), D(text_align, KW(center))),
    R(SEL(CLASS("sheet")), D(margin, PX(0), KW(auto), PX(16)), D(width, KW(fit_content))),
    R(SEL(TAG(canvas)), D(display, KW(block)), D(background_color, RGB(0xffffff)),
      D(box_shadow, PX(0), PX(1), PX(3), RGBA(0, 0, 0, .22), COMMA, PX(0), PX(6), PX(20),
        RGBA(0, 0, 0, .1))),
    R(SEL(CLASS("no")), D(color, GREY), D(font_size, PX(11)), D(padding_top, PX(6)),
      D(font_variant_numeric, KW(tabular_nums))),
    R(SEL(CLASS("out"), DESC, TAG(canvas)), D(opacity, NUM(.3))),
    R(SEL(CLASS("wait")), D(color, GREY), D(padding_top, DIM(32, vh))),
    R(SEL(TAG(form)), D(position, KW(fixed)), D(top, PX(0)), D(right, PX(0)), D(bottom, PX(0)),
      D(width, PX(SIDE_W)), D(display, KW(flex)), D(flex_direction, KW(column)),
      D(background_color, LD(0xfafafb, 0x1f1f22)), D(border_left, EDGE)),
    R(SEL(TAG(header)), D(display, KW(flex)), D(align_items, KW(baseline)),
      D(justify_content, KW(space_between)), D(padding, PX(16), PX(18), PX(8))),
    R(SEL(TAG(h1)), D(margin, PX(0)), D(font_size, PX(17)), D(font_weight, NUM(650))),
    R(SEL(CLASS("count")), D(color, GREY), D(font_variant_numeric, KW(tabular_nums))),
    R(SEL(CLASS("fields")), D(flex, NUM(1)), D(min_height, PX(0)), D(overflow_y, KW(auto)),
      D(padding, PX(0), PX(18), PX(12))),
    R(SEL(CLASS("row")), D(display, KW(flex)), D(align_items, KW(center)),
      D(justify_content, KW(space_between)), D(gap, PX(10)), D(min_height, PX(36))),
    R(SEL(CLASS("rule")), D(border_top, EDGE), D(margin_top, PX(8)), D(padding_top, PX(8))),
    R(SEL(TAG(select), OR, CLASS("text")), D(font, KW(inherit)), D(color, KW(inherit)),
      D(width, PX(FIELD_W)), D(height, PX(26)), D(flex, KW(none))),
    R(SEL(TAG(select), OR, CLASS("text")), D(padding, PX(0), PX(8)), D(border_radius, PX(6)),
      D(border, PX(1), KW(solid), LD(0xcfcfd6, 0x4a4a50)),
      D(background_color, LD(0xffffff, 0x2a2a2d))),
    R(SEL(CLASS("bad"), DESC, CLASS("text")), D(border_color, LD(0xd13b30, 0xff8a80))),
    R(SEL(CLASS("unit")), D(display, KW(flex)), D(align_items, KW(center)), D(gap, PX(6)),
      D(width, PX(FIELD_W)), D(color, GREY)),
    R(SEL(CLASS("unit"), DESC, CLASS("text")), D(width, PX(72)), D(color, LD(0x1d1d1f, 0xf1f1f3))),
    R(SEL(CLASS("tick")), D(display, KW(flex)), D(align_items, KW(center)), D(gap, PX(8)),
      D(min_height, PX(30))),
    R(SEL(CLASS("tick"), DESC, TAG(input)), D(margin, PX(0)), D(flex, KW(none))),
    R(SEL(CLASS("own")), D(display, KW(grid)), D(gap, PX(6), PX(12)),
      D(grid_template_columns, DIM(1, fr), DIM(1, fr)), D(padding, PX(2), PX(0), PX(6))),
    R(SEL(CLASS("own"), DESC, TAG(label)), D(display, KW(flex)), D(align_items, KW(center)),
      D(justify_content, KW(space_between)), D(color, GREY)),
    R(SEL(CLASS("own"), DESC, CLASS("text")), D(width, PX(58)), D(color, LD(0x1d1d1f, 0xf1f1f3))),
    R(SEL(CLASS("own"), DESC, TAG(p)), D(margin, PX(0)), D(font_size, PX(11))),
    R(SEL(ATTR(hidden)), DI(display, KW(none))),
    R(SEL(CLASS("trouble")), D(margin, PX(0)), D(padding, PX(4), PX(18), PX(10)),
      D(color, LD(0xc4281c, 0xff8a80))),
    R(SEL(TAG(footer)), D(display, KW(flex)), D(justify_content, KW(flex_end)), D(gap, PX(8)),
      D(padding, PX(12), PX(18), PX(14)), D(border_top, EDGE)),
    R(SEL(TAG(button)), D(font, KW(inherit)), D(font_weight, NUM(500)), D(border, PX(0)),
      D(border_radius, PX(7)), D(padding, PX(5), PX(16)), D(color, KW(inherit)),
      D(background_color, LD(0xe9e9ed, 0x3a3a3e))),
    R(SEL(TAG(button), IS_(hover)), D(background_color, LD(0xdedee3, 0x46464b))),
    R(SEL(CLASS("go")), D(background_color, RGB(0x0a6cff)), D(color, RGB(0xffffff))),
    R(SEL(CLASS("go"), IS_(hover)), D(background_color, RGB(0x005ee6))),
    R(SEL(CLASS("go"), IS_(disabled)), D(opacity, NUM(.45))),
    M(CM_MAX_W(LOW_W), SEL(TAG(main)), D(margin_right, PX(0)), D(padding_bottom, DIM(52, vh))),
    M(CM_MAX_W(LOW_W), SEL(TAG(form)), D(left, PX(0)), D(top, DIM(50, vh)), D(width, KW(auto)),
      D(border_left, PX(0)), D(border_top, EDGE)),
};

/**
 * Return the paper that is chosen, or the usual one of the country.
 * @return (const Paper*)
 */
const Paper* print_paper(void) {
    const int i = app.prof.set.print.paper;
    return &papers[i > 0 && i <= (int)ARRAY_LEN(papers) ? i - 1 : print_ops()->letter() ? 1 : 0];
}

/**
 * Return the number of CSS pixels in the unit that margins are typed in.
 * @return (f32)
 */
static f32 unit(void) { return print_ops()->letter() ? PX_IN : PX_MM; }

/**
 * Read a page number.
 * @param s (Str)
 * @param i (size_t*) moves past it and the spaces around it
 * @param out (int*)
 * @return (bool) false when there is none
 */
static bool page_number(Str s, size_t* i, int* out) {
    size_t at = *i;
    int v     = 0;
    while (at < s.n && s.p[at] == ' ')
        at++;
    const size_t from = at;
    for (; at < s.n && ch_digit(s.p[at]); at++)
        v = MIN(v * 10 + s.p[at] - '0', 1000000);
    const bool any = at > from;
    while (at < s.n && s.p[at] == ' ')
        at++;
    *i   = at;
    *out = v;
    return any;
}

/**
 * Read a list of pages such as "1-3, 5, 8-"; an empty one means all.
 * @param s (Str)
 * @param n (int) how many pages there are
 * @param out (bool*) n of them
 * @return (bool) false when it is no such list, or has none of these pages
 */
bool print_range(Str s, int n, bool* out) {
    int hits = 0;
    s        = str_trim(s);
    for (int k = 0; k < n; k++)
        out[k] = !s.n;
    if (!s.n)
        return true;
    for (size_t i = 0; i < s.n; i++) {
        int a, b;
        const bool from = page_number(s, &i, &a);
        const bool to   = i < s.n && s.p[i] == '-';
        i += to;
        const bool end = to && page_number(s, &i, &b);
        if ((!from && !end) || (from && !a) || (i < s.n && s.p[i] != ',' && s.p[i] != ';'))
            return false;
        a = from ? a : 1;
        b = end ? b : to ? n : a;
        for (int k = MAX(a, 1); k <= MIN(b, n); k++) {
            hits += !out[k - 1];
            out[k - 1] = true;
        }
    }
    return hits > 0;
}

/**
 * Write a number as briefly as it can be said with two decimals.
 * @param v (f32)
 * @param out (char*) 24 bytes
 * @return (Str)
 */
static Str brief(f32 v, char* out) {
    snprintf(out, 24, "%.2f", (f64)v);
    size_t n = strlen(out);
    while (n && out[n - 1] == '0')
        out[--n] = 0;
    if (n && out[n - 1] == '.')
        out[--n] = 0;
    return str_n(out, n);
}

/**
 * Append a row with a label and return the label, which gets the control.
 * @param in (Element*)
 * @param name (const char*)
 * @return (Element*)
 */
static Element* row(Element* in, const char* name) {
    Element* l = add(in, T_label, "row");
    say(l, T_span, NULL, str_c(name));
    return l;
}

/**
 * Append a menu with n choices.
 * @param in (Element*)
 * @param names (const char* const*)
 * @param n (int)
 * @param chosen (int)
 * @return (Element*)
 */
static Element* choices(Element* in, const char* const* names, int n, int chosen) {
    Element* s = add(in, T_select, NULL);
    for (int i = 0; i < n; i++) {
        Element* o = say(s, T_option, NULL, str_c(names[i]));
        if (i == chosen)
            el_set(o, A_selected, S(""));
    }
    return s;
}

/**
 * Append a field for text.
 * @param in (Element*)
 * @param value (Str)
 * @return (Element*)
 */
static Element* field(Element* in, Str value) {
    Element* f = add(in, T_input, "text");
    el_set(f, A_type, S("text"));
    el_set(f, ATOM("autocomplete"), S("off"));
    if (value.n)
        el_set(f, A_value, value);
    return f;
}

/**
 * Append a box to tick with what it means.
 * @param in (Element*)
 * @param name (const char*)
 * @param on (bool)
 * @return (Element*)
 */
static Element* tick(Element* in, const char* name, bool on) {
    Element* l = add(in, T_label, "tick");
    Element* b = add(l, T_input, NULL);
    el_set(b, A_type, S("checkbox"));
    if (on)
        el_set(b, A_checked, S(""));
    say(l, T_span, NULL, str_c(name));
    return b;
}

/**
 * Append a button.
 * @param in (Element*)
 * @param cls (const char*)
 * @param type (Str)
 * @param name (const char*)
 * @return (Element*)
 */
static Element* push(Element* in, const char* cls, Str type, const char* name) {
    Element* b = say(in, T_button, cls, str_c(name));
    el_set(b, A_type, type);
    return b;
}

/**
 * Append the choices about the paper and what goes on it.
 * @param q (Printing*)
 * @param in (Element*)
 * @return (void)
 */
static void build_look(Printing* q, Element* in) {
    static const char* const turns[]   = {"Portrait", "Landscape"};
    static const char* const margins[] = {"Default", "None", "Small", "Custom"};
    static const char* const sides[]   = {"Top", "Right", "Bottom", "Left"};
    const PrintWish* wish              = &app.prof.set.print;
    const char* names[ARRAY_LEN(papers)];
    char t[24];
    for (size_t i = 0; i < ARRAY_LEN(papers); i++)
        names[i] = papers[i].name;

    q->field[PF_PAPER] =
        choices(row(in, "Paper"), names, ARRAY_LEN(papers), (int)(print_paper() - papers));
    in = add(in, T_div, NULL);
    if (page_pdf(q->of, NULL))
        el_set(in, A_hidden, S(""));
    q->field[PF_TURN]  = choices(row(in, "Orientation"), turns, 2, q->set.landscape);
    Element* scale     = add(row(in, "Scale"), T_span, "unit");
    q->field[PF_SCALE] = field(scale, S("100"));
    text(scale, S("%"));
    q->field[PF_MARGINS] = choices(row(in, "Margins"), margins, 4, wish->margins);
    q->own               = add(in, T_div, "own");
    for (int i = 0; i < 4; i++) {
        Element* l           = say(q->own, T_label, NULL, str_c(sides[i]));
        q->field[PF_TOP + i] = field(l, brief(wish->margin[i] * PX_MM / unit(), t));
    }
    say(q->own, T_p, "unit", unit() == PX_IN ? S("In inches") : S("In millimeters"));
    Element* ticks       = add(in, T_div, "rule");
    q->field[PF_FIT]     = tick(ticks, "Shrink what is too wide", true);
    q->field[PF_HEADERS] = tick(ticks, "Headers and footers", wish->headers);
    q->field[PF_GROUNDS] = tick(ticks, "Backgrounds", wish->grounds);
}

static void read_fields(Printing* q);

/**
 * Listener of the preview: what a control says is read, what a button wants is carried out later.
 * @param c (JSCall*) data: Printing
 * @return (JSValue)
 */
static JSValue on_event(JSCall* c) {
    Printing* q  = c->data;
    JSContext* x = c->cx;
    JSValue e    = js_argn(c, 0);
    Arena a      = {0};
    Str type     = js_to_str(x, js_get(x, e, S("type")), &a);
    Node* n      = web_unwrap_node(js_get(x, e, S("target")));
    if (str_eq(type, S("submit"))) {
        js_call(x, js_get(x, e, S("preventDefault")), e, 0, NULL);
        if (!q->modal || pressed_after(q->came, 500))
            print_wish(q, PRINT_GO);
    } else if (str_eq(type, S("click"))) {
        Element* b = n && is_el(n) ? as_el(n) : NULL;
        if (b && b->tag == T_button && b != q->go)
            print_wish(q, PRINT_CANCEL);
    } else if (str_eq(type, S("keydown"))) {
        if (str_eq(js_to_str(x, js_get(x, e, S("key")), &a), S("Escape")))
            print_wish(q, PRINT_CANCEL);
    } else
        read_fields(q);
    if (js_has_exception(x))
        js_take_exception(x);
    arena_free(&a);
    return JS_UNDEFINED;
}

/**
 * Add the listeners (page_call callback).
 * @param p (Page*)
 * @param cx (JSContext*)
 * @param ud (void*) Printing
 * @return (void)
 */
static void listen(Page* p, JSContext* cx, void* ud) {
    static const char* const types[] = {"click", "input", "change", "submit", "keydown"};
    UNUSED(p);
    JSValue window = js_global(cx), on = js_get(cx, window, S("addEventListener"));
    JSValue fn = js_function(cx, S("on"), on_event, 1, 0, ud);
    for (size_t i = 0; i < ARRAY_LEN(types); i++)
        js_call(cx, on, window, 2, (JSValue[]){js_string(cx, str_c(types[i])), fn});
}

/**
 * Fill the page of the preview.
 * @param q (Printing*)
 * @param pg (Page*)
 * @param d (Document*)
 * @return (bool)
 */
bool print_build(Printing* q, Page* pg, Document* d) {
    static const char* const file[] = {"Save as PDF"};
    Element* root                   = el_new(d, NS_HTML, T_html);
    el_set(root, A_lang, S("en"));
    node_append(&d->n, doctype_new(d, S("html"), S(""), S("")));
    node_append(&d->n, &root->n);
    say(add(root, T_head, NULL), T_title, NULL, S("Print"));
    Sheet* look = sheet_from_table(style, ARRAY_LEN(style), ORIGIN_AUTHOR);
    page_set_adopted_sheets(pg, &d->n, &look, 1);
    sheet_unref(look);
    Element* body = add(root, T_body, NULL);
    q->desk       = add(body, T_main, NULL);
    el_set(q->desk, ATOM("aria-label"), tr_text(S("Pages")));
    say(q->desk, T_div, "wait", S("Preparing the pages\xE2\x80\xA6"));

    Element *form = add(body, T_form, NULL), *head = add(form, T_header, NULL);
    say(head, T_h1, NULL, S("Print"));
    q->count = add(head, T_span, "count");
    el_set(q->count, ATOM("aria-live"), S("polite"));
    Element* in         = add(form, T_div, "fields");
    q->fields           = in;
    q->field[PF_PLACE]  = choices(row(in, "Printer"), file, 1, 0);
    q->field[PF_PAGES]  = field(row(in, "Pages"), S(""));
    q->only_paper       = add(in, T_div, NULL);
    q->field[PF_COPIES] = field(row(q->only_paper, "Copies"), S("1"));
    q->field[PF_SIDES]  = tick(q->only_paper, "Print on both sides", app.prof.set.print.two_sided);
    el_set(q->field[PF_PAGES], ATOM("placeholder"), S("All, or 1-3, 5"));
    build_look(q, add(in, T_div, "rule"));
    q->trouble = add(form, T_p, "trouble");
    el_set(q->trouble, ATOM("role"), S("alert"));
    Element* foot = add(form, T_footer, NULL);
    push(foot, NULL, S("button"), "Cancel");
    q->go = push(foot, "go", S("submit"), "Save\xE2\x80\xA6");
    el_set(q->go, ATOM("autofocus"), S(""));
    page_call(pg, listen, q);
    read_fields(q);
    return true;
}

/**
 * Put the printers into the menu, and choose the usual one for someone who printed on paper last.
 * @param q (Printing*)
 * @return (void)
 */
void print_offer(Printing* q) {
    Element* menu = q->field[PF_PLACE];
    q->seen       = true;
    for (int i = 0; i < q->printers.n; i++)
        say(menu, T_option, NULL, str_c(q->printers.p[i].name));
    if (app.prof.set.print.on_paper && q->printers.n) {
        int usual = 0;
        for (int i = 0; i < q->printers.n; i++)
            usual = q->printers.p[i].chosen ? i : usual;
        select_set_index(menu, usual + 1);
    }
    read_fields(q);
    page_mark_dirty(q->page);
}

/**
 * Show or hide an element.
 * @param e (Element*)
 * @param on (bool)
 * @return (void)
 */
static void show(Element* e, bool on) {
    if (on == !el_has(e, A_hidden))
        return;
    if (on)
        el_remove_attr(e, A_hidden);
    else
        el_set(e, A_hidden, S(""));
}

/**
 * Read a number the user has typed; a comma may stand for the point.
 * @param e (Element*)
 * @param other (f32) when it is none
 * @return (f32)
 */
static f32 number(Element* e, f32 other) {
    char z[24];
    Str s = str_trim(control_value(e));
    if (!s.n || s.n >= sizeof z)
        return other;
    memcpy(z, s.p, s.n);
    z[s.n] = 0;
    for (char* c = z; *c; c++)
        *c = *c == ',' ? '.' : *c;
    char* end   = NULL;
    const f64 v = strtod(z, &end);
    return end != z && isfinite(v) && v >= 0 ? (f32)v : other;
}

/**
 * Work out the paper and the margins that are wished for.
 * @param q (Printing*)
 * @return (void)
 */
static void read_paper(Printing* q) {
    const PrintWish* wish = &app.prof.set.print;
    const Paper* p        = print_paper();
    const f32 k           = p->inches ? PX_IN : PX_MM;
    q->set.w              = p->w * k;
    q->set.h              = p->h * k;
    q->set.margins        = wish->margins;
    for (int i = 0; i < 4; i++)
        q->set.margin[i] = MIN(wish->margin[i] * PX_MM, q->set.w * MARGIN_MAX);
}

/**
 * Take over what all controls say.
 * @param q (Printing*)
 * @return (void)
 */
static void read_fields(Printing* q) {
    PrintWish *keep = &app.prof.set.print, was = *keep;
    const PrintSetup before = q->set;
    const Paper* paper      = print_paper();
    const int to            = select_index(q->field[PF_PAPER]);
    if (to >= 0 && to != paper - papers)
        keep->paper = (u8)(to + 1);
    keep->margins   = (u8)CLAMP(select_index(q->field[PF_MARGINS]), 0, 3);
    keep->headers   = control_checked(q->field[PF_HEADERS]);
    keep->grounds   = control_checked(q->field[PF_GROUNDS]);
    keep->two_sided = control_checked(q->field[PF_SIDES]);
    char t[24];
    for (int i = 0; i < 4; i++)
        if (!str_eq(control_value(q->field[PF_TOP + i]),
                    brief(keep->margin[i] * PX_MM / unit(), t)))
            keep->margin[i] = MIN(number(q->field[PF_TOP + i], 0) * unit() / PX_MM, 500);
    q->place = CLAMP(select_index(q->field[PF_PLACE]), 0, q->printers.n);
    if (q->seen && q->printers.n)
        keep->on_paper = q->place > 0;
    if (memcmp(keep, &was, sizeof was))
        profile_save_settings(&app.prof);
    read_paper(q);
    q->set.landscape   = select_index(q->field[PF_TURN]) == 1;
    q->set.fit         = control_checked(q->field[PF_FIT]);
    q->set.scale       = CLAMP(number(q->field[PF_SCALE], 100), 10, 400) / 100;
    q->set.headers     = keep->headers;
    q->set.backgrounds = keep->grounds;
    q->copies          = CLAMP((int)number(q->field[PF_COPIES], 1), 1, 999);
    q->range.n         = 0;
    buf_puts(&q->range, control_value(q->field[PF_PAGES]));
    show(q->own, keep->margins == PRINT_MARGINS_OWN);
    show(q->only_paper, q->place > 0);
    if (!q->stale && memcmp(&before, &q->set, sizeof before)) {
        q->stale = true;
        q->relay = now_ms() + 120;
    }
    if (!q->stale)
        print_marks(q);
    plat_wake();
}

/**
 * Say how many pages there are and which of them are printed.
 * @param q (Printing*)
 * @return (void)
 */
void print_marks(Printing* q) {
    const int n = (int)q->sheets.n;
    char t[160];
    vec_reserve(&q->wanted, (size_t)n + 1);
    q->wanted.n = (size_t)n;
    q->bad      = !print_range(buf_str(&q->range), n, q->wanted.p);
    q->nwanted  = 0;
    for (int i = 0; i < n; i++) {
        q->nwanted += q->wanted.p[i];
        const bool out = el_has_class(q->sheets.p[i].box, ATOM("out"));
        if (out == q->wanted.p[i])
            el_set(q->sheets.p[i].box, A_class, out ? S("sheet") : S("sheet out"));
    }
    if (q->writing)
        snprintf(t, sizeof t, tr("%d of %d pages"), q->nwanted - q->left, q->nwanted);
    else if (q->nwanted == n || q->bad)
        snprintf(t, sizeof t, trn((u64)n, "%d page", "%d pages"), n);
    else
        snprintf(t, sizeof t, tr("%d of %d pages"), q->nwanted, n);
    node_set_text_content(&q->count->n, q->ready ? str_c(t) : S(""));
    node_set_text_content(&q->go->n, q->place ? S("Print") : S("Save\xE2\x80\xA6"));
    el_set(as_el(q->field[PF_PAGES]->n.parent), A_class, q->bad ? S("row bad") : S("row"));
    node_set_text_content(&q->trouble->n, q->bad ? S("Type pages such as 1-3, 5 or 8-") : S(""));
    const bool can = n && !q->bad && !q->writing;
    if (can == el_has(q->go, A_disabled)) {
        if (can)
            el_remove_attr(q->go, A_disabled);
        else
            el_set(q->go, A_disabled, S(""));
    }
    page_mark_dirty(q->page);
}

/**
 * Forget the pictures of all sheets.
 * @param q (Printing*)
 * @return (void)
 */
void print_clear(Printing* q) {
    for (size_t i = 0; i < q->sheets.n; i++) {
        SheetView* s = &q->sheets.p[i];
        if (!s->pic)
            continue;
        if (q->page)
            page_set_canvas(q->page, s->el, NULL);
        surface_free(s->pic);
        s->pic = NULL;
    }
}

/**
 * Give the sheets the size at which the widest one fits beside the choices.
 * @param q (Printing*)
 * @param w (f32) the width of the preview
 * @return (void)
 */
static void fit_sheets(Printing* q, f32 w) {
    f32 most = 1;
    for (size_t i = 0; i < q->sheets.n; i++)
        most = MAX(most, q->sheets.p[i].w);
    const f32 room = MAX(80, w - (w <= LOW_W ? 0 : SIDE_W) - 2 * SHEET_GAP);
    const f32 k    = MIN(1, room / most);
    print_clear(q);
    q->fitted = w;
    for (size_t i = 0; i < q->sheets.n; i++) {
        char t[24];
        SheetView* s = &q->sheets.p[i];
        el_set(s->el, A_width, brief(MAX(1, roundf(s->w * k)), t));
        el_set(s->el, A_height, brief(MAX(1, roundf(s->h * k)), t));
    }
}

/**
 * Show the sheets the page has been laid out on.
 * @param q (Printing*)
 * @return (void)
 */
void print_sheets_made(Printing* q) {
    Document* d = q->desk->n.doc;
    f32 w, x, y;
    char t[96];
    page_scroll_pos(q->page, &x, &y);
    print_clear(q);
    while (q->desk->n.first)
        node_remove(q->desk->n.first);
    const size_t n = q->sheets.n;
    for (size_t i = 0; i < n; i++) {
        SheetView* s = &q->sheets.p[i];
        s->box       = add(q->desk, T_div, "sheet");
        s->el        = add(s->box, T_canvas, NULL);
        snprintf(t, sizeof t, tr("Page %zu of %zu"), i + 1, n);
        el_set(s->el, ATOM("role"), S("img"));
        el_set(s->el, ATOM("aria-label"), tr_text(str_c(t)));
        snprintf(t, sizeof t, "%zu", i + 1);
        Element* no = say(s->box, T_div, "no", str_c(t));
        el_set(no, ATOM("aria-hidden"), S("true"));
    }
    if (!n)
        node_append(&q->desk->n, text_new(d, S("There is nothing to print.")));
    page_viewport(q->page, &w, NULL, NULL);
    fit_sheets(q, w);
    print_marks(q);
    page_update_rendering(q->page);
    page_scroll_to(q->page, x, y, false);
}

/**
 * node_client_rects callback: keep the first rectangle.
 * @param ud (void*) Rect
 * @param r (Rect)
 * @return (void)
 */
static void first_rect(void* ud, Rect r) {
    Rect* at = ud;
    if (rect_empty(*at))
        *at = r;
}

/**
 * Paint the sheets in view and the ones next to them, one at a time, and drop those far away.
 * @param q (Printing*)
 * @return (void)
 */
void print_draw(Printing* q) {
    f32 w, h, dpr, x, y;
    page_viewport(q->page, &w, &h, &dpr);
    if (w != q->fitted)
        fit_sheets(q, w);
    page_update_rendering(q->page);
    page_scroll_pos(q->page, &x, &y);
    bool drawn = false;
    for (int away = 0; away < 2 && !drawn; away++)
        for (size_t i = 0; i < q->sheets.n; i++) {
            SheetView* s = &q->sheets.p[i];
            Rect r       = {0};
            node_client_rects(page_layout(q->page), &s->el->n, first_rect, &r);
            const f32 off = MAX(r.y - (y + h), y - (r.y + r.h));
            if (s->pic && off > 3 * h) {
                page_set_canvas(q->page, s->el, NULL);
                surface_free(s->pic);
                s->pic = NULL;
            }
            if (s->pic || drawn || rect_empty(r) || off > (f32)away * h)
                continue;
            s->pic = surface_new((int)roundf(r.w * dpr), (int)roundf(r.h * dpr));
            if (!s->pic)
                continue;
            page_print_paint(q->of, (int)i, s->pic);
            page_set_canvas(q->page, s->el, s->pic);
            page_canvas_changed(q->page, s->el);
            drawn = true;
        }
    if (drawn)
        plat_wake();
}
