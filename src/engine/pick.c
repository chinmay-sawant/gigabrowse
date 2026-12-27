#include "cssc.h"
#include "far.h"

enum { CHOICES_MOST = 64, MAX_SELECTOR = 1000 };

/**
 * Tell whether a class says what state an element is in, which will change.
 * @param s (Str)
 * @return (bool)
 */
static bool passing(Str s) {
    static const char* const words[] = {
        "active",   "open",     "opened",    "closed",     "visible", "hidden", "show",    "shown",
        "selected", "current",  "loaded",    "loading",    "focus",   "hover",  "sticky",  "stuck",
        "fixed",    "expanded", "collapsed", "lazyloaded", "in",      "fade",   "animated"};
    if (str_starts(s, S("is-")) || str_starts(s, S("has-")) || str_starts(s, S("js-")))
        return true;
    for (size_t i = 0; i < ARRAY_LEN(words); i++)
        if (str_ieq(s, str_c(words[i])))
            return true;
    return false;
}

/**
 * Tell whether a tool makes up names that begin like this one.
 * @param s (Str)
 * @return (bool)
 */
static bool by_tool(Str s) {
    static const char* const tools[] = {"css-",     "sc-",   "jsx-", "svelte-",
                                        "emotion-", "ember", ":r"};
    for (size_t i = 0; i < ARRAY_LEN(tools); i++)
        if (str_starts(s, str_c(tools[i])))
            return true;
    return str_starts(s, S("mw")) && s.n > 2 && s.n < 7 && s.p[2] != '-';
}

/**
 * Tell whether an id or a class was given by a person, as far as one can tell, and not made up by a
 * tool that will make up another tomorrow: those have many digits, or parts like "x7Kq2".
 * @param s (Str)
 * @return (bool)
 */
static bool lasting(Str s) {
    int digits = 0;
    if (s.n < 2 || s.n > 50 || passing(s) || by_tool(s))
        return false;
    for (size_t i = 0, from = 0; i <= s.n; i++) {
        const bool end = i == s.n || s.p[i] == '-' || s.p[i] == '_';
        if (i < s.n && (u8)s.p[i] >= 0x80)
            return false;
        digits += !end && ch_digit(s.p[i]);
        if (!end)
            continue;
        int turns = 0, figures = 0, letters = 0, kind = 0;
        for (size_t k = from; k < i; k++) {
            const int is = ch_digit(s.p[k]) ? 1 : ch_lower(s.p[k]) != s.p[k] ? 2 : 3;
            figures += is == 1;
            letters += is != 1;
            turns += kind && kind != is && !(kind == 2 && is == 3);
            kind = is;
        }
        if (i - from >= 5 && letters && (turns >= 3 || (figures && turns >= 2)))
            return false;
        from = i + 1;
    }
    return digits <= 3;
}

typedef struct Count {
    int n;
    const Element* last;
} Count;

/**
 * Callback for selector_query_all: count.
 * @param ud (void*) Count
 * @param e (Element*)
 * @return (void)
 */
static void count_one(void* ud, Element* e) {
    Count* c = ud;
    c->n++;
    c->last = e;
}

/**
 * Tell whether a selector matches an element and no other one of the document.
 * @param text (Str)
 * @param e (const Element*)
 * @return (bool)
 */
static bool only(Str text, const Element* e) {
    Selector* s = selector_parse(text, false, false);
    Count c     = {0};
    if (!s)
        return false;
    selector_query_all(s, &e->n.doc->n, count_one, &c);
    selector_free(s);
    return c.n == 1 && c.last == e;
}

/**
 * Append the tag of an element and up to three of its classes.
 * @param e (const Element*)
 * @param out (Buf*)
 * @return (bool) true when that says what the element is for, as "p" and "div" do not
 */
static bool put_names(const Element* e, Buf* out) {
    const Str tag = atom_str(e->tag);
    int n         = 0;
    css_escape_ident(tag, out);
    for (int i = 0; i < e->nclasses && n < 3; i++) {
        Str c = atom_str(e->classes[i]);
        if (!lasting(c))
            continue;
        buf_putc(out, '.');
        css_escape_ident(c, out);
        n++;
    }
    return n || str_find_ch(tag, '-') >= 0;
}

/**
 * Tell whether no brother of an element fits a selector.
 * @param text (Str)
 * @param e (const Element*)
 * @return (bool)
 */
static bool alone(Str text, const Element* e) {
    Selector* s = selector_parse(text, false, false);
    bool twin   = !s;
    for (Node* n = e->n.parent ? e->n.parent->first : NULL; n && !twin; n = n->next)
        twin = is_el(n) && n != &e->n && selector_matches(s, (Element*)n, NULL);
    if (s)
        selector_free(s);
    return !twin;
}

/**
 * Append an attribute that tells an element from others.
 * @param e (const Element*)
 * @param out (Buf*) where its compound selector begins
 * @param from (size_t)
 * @param fits (bool (*)(Str, const Element*)) tells whether a selector is good enough
 * @return (bool) false when there is none
 */
static bool put_attr(const Element* e, Buf* out, size_t from, bool (*fits)(Str, const Element*)) {
    static const char* const names[] = {"href", "data-testid", "aria-label", "name", "title"};
    const size_t at                  = out->n;
    for (size_t i = 0; i < ARRAY_LEN(names); i++) {
        const Str v = el_get(e, atom(str_c(names[i])));
        bool plain  = v.n > 0 && v.n <= 80;
        for (size_t k = 0; k < v.n && plain; k++)
            plain = (u8)v.p[k] >= ' ' && v.p[k] != '"' && v.p[k] != '\\' && v.p[k] != 127 &&
                    (!i || !ch_digit(v.p[k]));
        if (!plain)
            continue;
        buf_printf(out, "[%s=\"" STR_FMT "\"]", names[i], STR_ARG(v));
        if (fits(str_n(out->p + from, out->n - from), e))
            return true;
        out->n = at;
    }
    return false;
}

/**
 * Append a compound selector for an element among the children of its parent: its names, with an
 * attribute or its number when a brother has the same.
 * @param e (const Element*)
 * @param out (Buf*)
 * @return (bool) true when it says what the element is for
 */
static bool put_step(const Element* e, Buf* out) {
    const size_t from = out->n;
    const bool named  = put_names(e, out);
    if (alone(str_n(out->p + from, out->n - from), e))
        return named;
    if (put_attr(e, out, from, alone))
        return true;
    int at = 1;
    for (const Node* n = e->n.prev; n; n = n->prev)
        at += is_el(n) && ((const Element*)n)->tag == e->tag && ((const Element*)n)->ns == e->ns;
    buf_printf(out, ":nth-of-type(%d)", at);
    return named;
}

/**
 * Append the id of an element as a selector if it is one that lasts and no other element has it.
 * @param e (Element*)
 * @param out (Buf*)
 * @return (bool)
 */
static bool put_id(Element* e, Buf* out) {
    const size_t from = out->n;
    if (!e->id || !lasting(atom_str(e->id)))
        return false;
    buf_putc(out, '#');
    css_escape_ident(atom_str(e->id), out);
    if (only(str_n(out->p + from, out->n - from), e))
        return true;
    out->n = from;
    return false;
}

/**
 * Write a selector that matches one element only, and is likely to do so on the next visit: its
 * id, else its tag and classes, else an attribute, else those with as many of its ancestors as it
 * takes. One of bare tags goes down from the body: "p" may be alone here, and is everything on the
 * next page.
 * @param e (Element*) in the tree of its document
 * @param out (Buf*)
 * @return (bool) false when there is none of a sensible length
 */
bool page_selector(Element* e, Buf* out) {
    const Element* body = doc_body(e->n.doc);
    out->n              = 0;
    if (put_id(e, out) || (put_names(e, out) && only(buf_str(out), e)) || put_attr(e, out, 0, only))
        return true;
    out->n     = 0;
    bool named = put_step(e, out), ok = named && only(buf_str(out), e);
    Buf step = {0};
    for (Element* up = as_el(e->n.parent); !ok && up && out->n <= MAX_SELECTOR;
         up          = as_el(up->n.parent)) {
        step.n = 0;
        if (up == body)
            buf_puts(&step, S("body"));
        else if (put_id(up, &step) || put_step(up, &step))
            named = true;
        buf_puts(&step, S(" > "));
        buf_puts(&step, buf_str(out));
        out->n = 0;
        buf_puts(out, buf_str(&step));
        ok = (named || up == body) && only(buf_str(out), e);
    }
    buf_free(&step);
    return ok && out->n <= MAX_SELECTOR;
}

typedef struct Choice {
    Element* e;
    Rect r;
} Choice;

/**
 * Callback for node_client_rects: collect the rect around all of them.
 * @param ud (void*) Rect
 * @param r (Rect)
 * @return (void)
 */
static void around(void* ud, Rect r) {
    Rect* all = ud;
    if (!rect_empty(r))
        *all = rect_empty(*all) ? r : rect_union(*all, r);
}

/**
 * Tell whether two rects take the same place.
 * @param a (Rect)
 * @param b (Rect)
 * @return (bool)
 */
static bool same_place(Rect a, Rect b) {
    return fabsf(a.x - b.x) < 1.5f && fabsf(a.y - b.y) < 1.5f && fabsf(a.w - b.w) < 1.5f &&
           fabsf(a.h - b.h) < 1.5f;
}

/**
 * Collect the elements that can be hidden at a place, from the inside out. Of those that take the
 * same place only the outermost counts, since hiding it leaves nothing behind.
 * @param p (Page*)
 * @param x (f32) CSS pixels of the document
 * @param y (f32)
 * @param c (Choice*) CHOICES_MOST
 * @param under (u64*) PagePick.under
 * @return (int) how many
 */
static int choices(Page* p, f32 x, f32 y, Choice* c, u64* under) {
    Layout* l   = page_layout(p);
    Document* d = page_document(p);
    if (!l || !d || !layout_root(l))
        return 0;
    Node* n = hit_test(l, x, y).node;
    for (Node* root; n && (root = node_root(n)) != &d->n;)
        n = root && node_host(root) ? &node_host(root)->n : NULL;
    *under    = (u64)(uintptr_t)n;
    int count = 0;
    Rect r    = {0};
    for (Element* e = as_el(n); e && count < CHOICES_MOST; e = as_el(e->n.parent)) {
        if (e == doc_body(d) || e == doc_element(d))
            break;
        node_client_rects(l, &e->n, around, &r);
        if (rect_empty(r))
            continue;
        if (count && same_place(c[count - 1].r, r))
            count--;
        c[count++] = (Choice){e, r};
    }
    return count;
}

/**
 * Write what an element is called, short: "div.banner".
 * @param e (const Element*)
 * @param out (char*)
 * @param n (size_t)
 * @return (void)
 */
static void describe(const Element* e, char* out, size_t n) {
    const Str name = e->id ? atom_str(e->id) : e->nclasses ? atom_str(e->classes[0]) : S("");
    snprintf(out, n, STR_FMT "%s" STR_FMT, STR_ARG(str_sub(atom_str(e->tag), 0, 24)),
             e->id    ? "#"
             : name.n ? "."
                      : "",
             STR_ARG(str_sub(name, 0, 28)));
}

/**
 * page_pick of a page that is far.
 * @param p (Page*)
 * @param x (f32)
 * @param y (f32)
 * @param up (int)
 * @param out (PagePick*)
 * @param selector (Buf*) or NULL
 * @return (bool)
 */
static bool pick_far(Page* p, f32 x, f32 y, int up, PagePick* out, Buf* selector) {
    Buf b = {0};
    FmResult r;
    const FmCall q = {.what = FAR_PICK, .a = far_bits(x), .b = far_bits(y), .c = (u32)up};
    const bool ok  = far_call(p, q, &r, &b, 0) && b.n >= sizeof *out;
    if (ok) {
        memcpy(out, b.p, sizeof *out);
        out->name[sizeof out->name - 1] = 0;
        const Str name = str_c(out->name), rest = str_sub(buf_str(&b), sizeof *out, b.n);
        if (!utf8_valid(name))
            out->name[0] = 0;
        if (selector && rest.n <= MAX_SELECTOR && utf8_valid(rest))
            buf_puts(selector, rest);
    }
    buf_free(&b);
    return ok && r.a && isfinite(out->at.x + out->at.y + out->at.w + out->at.h);
}

/**
 * Find the element at a place that the user may want to hide.
 * @param p (Page*)
 * @param x (f32) points of the view
 * @param y (f32)
 * @param up (int) steps outwards
 * @param out (PagePick*)
 * @param selector (Buf*) or NULL
 * @return (bool) false: there is none
 */
bool page_pick(Page* p, f32 x, f32 y, int up, PagePick* out, Buf* selector) {
    Choice c[CHOICES_MOST];
    const f32 z = p ? p->zoom : 0;
    f32 sx = 0, sy = 0;
    *out = (PagePick){0};
    if (!p || p->dead || !(z > 0))
        return false;
    if (p->far)
        return pick_far(p, x, y, up, out, selector);
    page_update_rendering(p);
    if (p->dead)
        return false;
    page_scroll_pos(p, &sx, &sy);
    out->n = choices(p, x / z + sx, y / z + sy, c, &out->under);
    if (!out->n)
        return false;
    const Choice* k = &c[CLAMP(up, 0, out->n - 1)];
    out->at         = (Rect){(k->r.x - sx) * z, (k->r.y - sy) * z, k->r.w * z, k->r.h * z};
    describe(k->e, out->name, sizeof out->name);
    if (selector && !page_selector(k->e, selector))
        selector->n = 0;
    return true;
}
