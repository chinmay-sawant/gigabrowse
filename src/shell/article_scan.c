#include "article.h"
#include <math.h>

#define MAX_DEPTH 400
#define RUN_MIN 40u
#define RUN_LONG 110u

#define FORMULA 5u

enum { HINT_NONE, HINT_WEAK, HINT_STRONG };

typedef struct Run {
    u32 text, link;
} Run;

typedef struct Walk {
    ArtScan* s;
    bool in_link, in_code;
} Walk;

/**
 * Tell whether a character is an ASCII letter or digit.
 * @param c (char)
 * @return (bool)
 */
static bool alnum(char c) { return ch_alpha(c) || ch_digit(c); }

/**
 * Tell whether a word of a class or id begins with one of the words. A word ends at anything that
 * is no letter or digit, and before a capital after a small letter.
 * @param s (Str)
 * @param words (const char* const*) lower case, ends with NULL; "=x" has to be all of the word
 * @return (bool)
 */
static bool has_word(Str s, const char* const* words) {
    for (size_t i = 0; i < s.n;) {
        if (!alnum(s.p[i])) {
            i++;
            continue;
        }
        size_t a = i++;
        while (i < s.n && alnum(s.p[i]) &&
               !(s.p[i] >= 'A' && s.p[i] <= 'Z' && s.p[i - 1] >= 'a' && s.p[i - 1] <= 'z'))
            i++;
        for (const char* const* w = words; *w; w++) {
            const bool whole = **w == '=';
            if ((*w)[whole] != ch_lower((u8)s.p[a]))
                continue;
            const Str k = str_c(*w + whole);
            if (k.n <= i - a && (!whole || k.n == i - a) && str_ieq(str_sub(s, a, a + k.n), k))
                return true;
        }
    }
    return false;
}

/**
 * Tell whether the id or a class of an element has a word that begins with one of the words.
 * @param e (Element*)
 * @param words (const char* const*) as for has_word
 * @return (bool)
 */
bool art_words(Element* e, const char* const* words) {
    if (e->id && has_word(atom_str(e->id), words))
        return true;
    for (int i = 0; i < e->nclasses; i++)
        if (has_word(atom_str(e->classes[i]), words))
            return true;
    return false;
}

/**
 * Tell how likely an element is no part of the article, by its tag, role and names.
 * @param e (Element*)
 * @return (u8) HINT_
 */
static u8 hint_of(Element* e) {
    static const char* const strong[] = {
        "comment",     "disqus",       "footer",     "cookie",        "consent",  "gdpr",
        "newsletter",  "subscri",      "taboola",    "navbox",        "catlinks", "outbrain",
        "editsection", "breadcrumb",   "sidebar",    "noprint",       "recirc",   "=sr",
        "visually",    "screenreader", "pagination", "sistersitebox", "respond",  NULL};
    static const char* const weak[] = {
        "nav",        "menu",     "share",    "sharing", "social",      "related",   "recommend",
        "promo",      "sponsor",  "advert",   "=ad",     "=ads",        "banner",    "popup",
        "modal",      "toolbar",  "pager",    "infobox", "ambox",       "metadata",  "=toc",
        "=skip",      "byline",   "dateline", "author",  "timestamp",   "=tags",     "=tag",
        "=meta",      "widget",   "trending", "popular", "signup",      "login",     "follow",
        "rating",     "donat",    "tooltip",  "=copy",   "gutter",      "lineno",    "linenumber",
        "=skiplinks", "readmore", "mostread", "=print",  "breadcrumbs", "clipboard", NULL};
    static const char* const sign[]  = {"=language", "=lang", NULL};
    static const char* const roles[] = {
        "navigation", "banner", "complementary", "contentinfo", "search", "menu",
        "menubar",    "dialog", "toolbar",       "alertdialog", NULL};
    if (e->tag == T_html || e->tag == T_body || e->tag == T_main)
        return HINT_NONE;
    if (e->tag == T_nav || e->tag == T_footer || e->tag == T_aside || art_words(e, strong))
        return HINT_STRONG;
    Str role                = el_get(e, A_role);
    const ComputedStyle* cs = e->style;
    if ((role.n && has_word(role, roles)) || (cs && cs->position == POS_FIXED))
        return HINT_STRONG;
    bool unseen = e->tag != T_img && str_eq(el_get(e, ATOM("aria-hidden")), S("true"));
    if (e->tag == T_pre || e->tag == T_code || (e->tag >= T_h1 && e->tag <= T_h6))
        return unseen ? HINT_WEAK : HINT_NONE;
    if (e->tag == T_span && art_words(e, sign))
        return HINT_WEAK;
    return unseen || e->tag == T_form || e->tag == T_menu || art_words(e, weak) ? HINT_WEAK
                                                                                : HINT_NONE;
}

/**
 * Tell whether an element never has anything to read in it, or is not shown.
 * @param e (const Element*)
 * @return (bool)
 */
static bool unreadable(const Element* e) {
    static const u16 tags[] = {T_script,   T_style,  T_noscript, T_template, T_button, T_input,
                               T_select,   T_object, T_textarea, T_embed,    T_canvas, T_audio,
                               T_dialog,   T_link,   T_meta,     T_title,    T_head,   T_iframe,
                               T_datalist, T_map,    T_progress, T_meter,    T_video,  T_applet};
    if (e->ns != NS_HTML)
        return !art_is_formula(e);
    for (size_t i = 0; i < ARRAY_LEN(tags); i++)
        if (e->tag == tags[i])
            return true;
    const ComputedStyle* cs = e->style;
    const Box* b            = e->n.box;
    if (!cs)
        return el_has(e, A_hidden);
    if (art_is_formula(e))
        return false;
    if (cs->position == POS_ABSOLUTE && b && b->w <= 1 && b->h <= 1 && e->n.first)
        return true;
    return cs->display == DISP_NONE || (cs->visibility == VIS_HIDDEN && e->tag != T_img);
}

/**
 * Tell whether an element is part of a line of text.
 * @param e (const Element*)
 * @return (bool)
 */
bool art_in_line(const Element* e) {
    static const u16 blocks[] = {
        T_html,  T_body,       T_div,     T_p,       T_section, T_article, T_main,       T_header,
        T_h1,    T_h2,         T_h3,      T_h4,      T_h5,      T_h6,      T_hgroup,     T_ul,
        T_ol,    T_li,         T_dl,      T_dt,      T_dd,      T_table,   T_thead,      T_tbody,
        T_tfoot, T_tr,         T_td,      T_th,      T_caption, T_pre,     T_blockquote, T_figure,
        T_hr,    T_figcaption, T_details, T_summary, T_address, T_center,  T_form,       T_fieldset,
        T_aside, T_nav,        T_footer,  T_menu,    T_legend,  T_search,  T_listing,    T_xmp};
    static const u16 open[] = {T_a, T_span, T_font, T_label, T_picture};
    const ComputedStyle* cs = e->style;
    for (size_t i = 0; i < ARRAY_LEN(blocks); i++)
        if (e->tag == blocks[i])
            return e->tag == T_div && cs && cs->display == DISP_INLINE;
    bool neutral = e->tag > A__last;
    for (size_t i = 0; i < ARRAY_LEN(open); i++)
        neutral = neutral || e->tag == open[i];
    if (!neutral || !cs)
        return true;
    bool out = cs->float_ || cs->position == POS_ABSOLUTE;
    u8 shown = out ? cs->orig_display : cs->display;
    return shown == DISP_INLINE || shown == DISP_INLINE_BLOCK || shown == DISP_INLINE_FLEX ||
           shown == DISP_RUBY;
}

/**
 * Find the size a picture is shown with, or the one its attributes give before it has loaded.
 * @param img (Element*)
 * @param w (int*)
 * @param h (int*)
 * @return (bool) false when neither is known
 */
bool art_pic_size(Element* img, int* w, int* h) {
    const Box* b = img->n.box;
    if (b && b->w > 2 && b->h > 2) {
        *w = (int)lroundf(b->w);
        *h = (int)lroundf(b->h);
        return true;
    }
    Str a = el_get(img, A_width), c = el_get(img, A_height);
    *w = a.n ? atoi(a.p) : 0;
    *h = c.n ? atoi(c.p) : 0;
    return *w > 0 && *h > 0;
}

/**
 * Tell whether a picture shows something, and is no icon, letter or counter.
 * @param img (Element*)
 * @return (bool)
 */
static bool is_picture(Element* img) {
    int w, h;
    return !art_pic_size(img, &w, &h) || (w >= 90 && h >= 50 && w < h * 12);
}

/**
 * Count the letters of a text; one of Chinese, Japanese or Korean counts as two.
 * @param s (Str)
 * @return (u32)
 */
static u32 letters(Str s) {
    u32 n = 0;
    for (size_t i = 0; i < s.n; i++) {
        u8 c = (u8)s.p[i];
        n += c > ' ' && (c < 0x80 || c >= 0xC0) ? 1u + (c >= 0xE3 && c < 0xF0) : 0u;
    }
    return n;
}

/**
 * End a run of text and count it for the element it is in when it is prose.
 * @param n (ArtNode*)
 * @param r (Run*)
 * @return (void)
 */
static void end_run(ArtNode* n, Run* r) {
    if (r->text >= RUN_MIN && r->link * 2 < r->text) {
        n->good += r->text;
        n->longs += r->text >= RUN_LONG;
    }
    n->text += r->text;
    n->link += r->link;
    *r = (Run){0};
}

/**
 * Tell whether an element is a link to another page.
 * @param s (const ArtScan*)
 * @param e (const Element*)
 * @return (bool)
 */
static bool leads_away(const ArtScan* s, const Element* e) {
    if (!el_is(&e->n, T_a))
        return false;
    Str h = str_trim(el_get(e, A_href));
    return h.n && h.p[0] != '#' &&
           !(h.n > s->base.n && str_starts(h, s->base) && h.p[s->base.n] == '#');
}

/**
 * Weigh an element and all inside it, and add it to the list.
 * @param w (Walk)
 * @param e (Element*)
 * @param up (int) index of the parent or -1
 * @param line (Run*) the run of text that an element within a line goes on with
 * @param depth (int)
 * @return (void)
 */
static void weigh(Walk w, Element* e, int up, Run* line, int depth) {
    ArtScan* s = w.s;
    int at     = (int)s->v.n;
    vec_push(&s->v, (ArtNode){.e    = e,
                              .up   = up,
                              .end  = (u32)at + 1,
                              .skip = unreadable(e) || (s->hides && s->hides(e))});
    if (s->v.p[at].skip || depth > MAX_DEPTH)
        return;
    if (art_is_formula(e)) {
        s->v.p[at].formula = s->v.p[at].inl = true;
        line->text += FORMULA;
        return;
    }
    bool inl       = up >= 0 && art_in_line(e);
    s->v.p[at].inl = inl;
    if (!w.in_code)
        s->v.p[at].hint = hint_of(e);
    if (el_is(&e->n, T_img))
        s->v.p[at].pics = is_picture(e);
    w.in_code       = w.in_code || e->tag == T_pre || e->tag == T_code;
    s->v.p[at].away = leads_away(s, e);
    w.in_link       = w.in_link || s->v.p[at].away;
    Run own = {0}, *r = inl ? line : &own;
    for (Node* n = flat_first(&e->n); n && s->v.n < ART_ELEMENTS; n = flat_next(n)) {
        if (is_text(n)) {
            u32 k = letters(buf_str(&as_text(n)->data));
            r->text += k;
            r->link += w.in_link ? k : 0;
        } else if (is_el(n)) {
            u32 c       = (u32)s->v.n;
            Element* ce = (Element*)n;
            if (!inl && !art_in_line(ce))
                end_run(&s->v.p[at], r);
            weigh(w, ce, at, r, depth + 1);
            ArtNode *k = &s->v.p[c], *me = &s->v.p[at];
            me->text += k->text;
            me->link += k->link;
            me->good += k->good;
            me->longs += k->longs;
            me->pics += k->pics;
            me->blocks = me->blocks || (!k->skip && (!k->inl || k->blocks));
        }
    }
    if (!inl)
        end_run(&s->v.p[at], &own);
    s->v.p[at].end = (u32)s->v.n;
}

/**
 * Leave out an element, and take what it weighs from all around it.
 * @param s (ArtScan*)
 * @param i (size_t)
 * @return (void)
 */
static void leave_out(ArtScan* s, size_t i) {
    ArtNode n      = s->v.p[i];
    s->v.p[i].skip = true;
    for (int k = n.up; k >= 0; k = s->v.p[k].up) {
        ArtNode* a = &s->v.p[k];
        a->text -= MIN(a->text, n.text);
        a->link -= MIN(a->link, n.link);
        a->good -= n.good;
        a->longs -= n.longs;
        a->pics -= n.pics;
    }
}

/**
 * Leave out what looks like no part of the article, unless most of the text is in it.
 * @param s (ArtScan*)
 * @param level (u8) of the hints to look at
 * @return (void)
 */
static void prune(ArtScan* s, u8 level) {
    for (size_t i = 0; i < s->v.n;) {
        const ArtNode* n = &s->v.p[i];
        u64 all = s->v.p[0].good, good = n->good;
        if (!n->skip && n->hint == level) {
            bool small =
                level == HINT_STRONG ? all - good >= 400 || good * 10 < all : good * 10 < all * 3;
            if (small && !(level == HINT_WEAK && good && n->e->tag == T_p))
                leave_out(s, i);
        }
        i = s->v.p[i].skip ? s->v.p[i].end : i + 1;
    }
}

/**
 * Tell whether the page says that an element is its main text.
 * @param e (Element*)
 * @return (bool)
 */
static bool says_article(Element* e) {
    static const char* const names[] = {"articlebody",    "article-body", "story-body",
                                        "post-body",      "post-content", "entry-content",
                                        "article-content"};
    Str role                         = el_get(e, A_role);
    if (e->tag == T_article || e->tag == T_main || str_eq(role, S("main")) ||
        str_eq(role, S("article")) || str_eq(el_get(e, ATOM("itemprop")), S("articleBody")))
        return true;
    for (int i = 0; i < e->nclasses; i++)
        for (size_t k = 0; k < ARRAY_LEN(names); k++)
            if (str_ieq(atom_str(e->classes[i]), str_c(names[k])))
                return true;
    return false;
}

/**
 * Tell whether an element can hold an article, and is no paragraph, list or line.
 * @param n (const ArtNode*)
 * @return (bool)
 */
static bool holds_blocks(const ArtNode* n) {
    static const u16 parts[] = {T_p,     T_ul, T_ol,    T_li, T_blockquote, T_pre,   T_dl,
                                T_table, T_tr, T_tbody, T_h1, T_h2,         T_figure};
    if (n->inl)
        return false;
    for (size_t i = 0; i < ARRAY_LEN(parts); i++)
        if (n->e->tag == parts[i])
            return false;
    return true;
}

/**
 * Tell whether prose stands under the main heading but before an element beside it: then that
 * element is not all of the article.
 * @param s (const ArtScan*)
 * @param at (u32)
 * @return (bool)
 */
static bool has_opening(const ArtScan* s, u32 at) {
    u32 h1 = 0;
    while (h1 < at && (s->v.p[h1].skip || !el_is(&s->v.p[h1].e->n, T_h1)))
        h1 = s->v.p[h1].skip ? s->v.p[h1].end : h1 + 1;
    for (u32 c = (u32)s->v.p[at].up + 1; c < at; c = s->v.p[c].end)
        if (!s->v.p[c].skip && s->v.p[c].good && s->v.p[c].end > h1)
            return h1 < at;
    return false;
}

/**
 * Go from the whole page to the smallest element that still has almost all of the prose.
 * @param s (ArtScan*)
 * @return (void)
 */
static void pick_root(ArtScan* s) {
    int at  = 0;
    u64 all = s->v.p[0].good;
    if (!all)
        return;
    for (size_t i = 0; i < s->v.n; i = s->v.p[i].skip ? s->v.p[i].end : i + 1)
        if (!s->v.p[i].skip && s->v.p[i].good * (u64)100 >= all * 70 && says_article(s->v.p[i].e))
            at = (int)i;
    for (int next = at; next >= 0;) {
        at   = next;
        next = -1;
        for (u32 c = (u32)at + 1; c < s->v.p[at].end; c = s->v.p[c].end)
            if (!s->v.p[c].skip && s->v.p[c].good * (u64)100 >= s->v.p[at].good * (u64)88 &&
                !has_opening(s, c))
                next = (int)c;
    }
    while (s->v.p[at].up >= 0 && !holds_blocks(&s->v.p[at]))
        at = s->v.p[at].up;
    s->root = at;
}

/**
 * Weigh a document and pick the element that holds the article.
 * @param s (ArtScan*) empty
 * @param d (Document*)
 * @return (void)
 */
void art_scan(ArtScan* s, Document* d) {
    Element* body = doc_body(d);
    ptrdiff_t h   = str_find_ch(d->url, '#');
    s->base       = h < 0 ? d->url : str_sub(d->url, 0, (size_t)h);
    if (!body)
        return;
    Run run = {0};
    weigh((Walk){.s = s}, body, -1, &run, 0);
    prune(s, HINT_STRONG);
    prune(s, HINT_WEAK);
    pick_root(s);
}

/**
 * Free the list of elements.
 * @param s (ArtScan*)
 * @return (void)
 */
void art_scan_free(ArtScan* s) { vec_free(&s->v); }

/**
 * Tell whether there is enough prose for the reader when the user asks for it.
 * @param s (const ArtScan*)
 * @return (bool)
 */
bool art_worth(const ArtScan* s) { return s->v.n && s->v.p[s->root].good >= 200; }

/**
 * Tell whether the root only announces articles: the heads of most of its parts lead to other pages
 * with little text for each, or no article in it has the most of the text.
 * @param s (const ArtScan*)
 * @param front (bool) it is the first page of a site: one such head is enough
 * @return (bool)
 */
static bool is_listing(const ArtScan* s, bool front) {
    const ArtNode* root = &s->v.p[s->root];
    int heads = 0, linked = 0, parts = 0;
    u32 most = 0;
    for (u32 i = (u32)s->root + 1; i < root->end;) {
        const ArtNode* n = &s->v.p[i];
        if (n->skip) {
            i = n->end;
            continue;
        }
        if (n->e->ns == NS_HTML && n->e->tag >= T_h1 && n->e->tag <= T_h4 && n->text) {
            heads++;
            linked += n->link * (u64)10 >= n->text * (u64)8;
        }
        if (n->e->tag == T_article && n->good) {
            parts++;
            most = MAX(most, n->good);
            i    = n->end;
            continue;
        }
        i++;
    }
    bool teasers = heads >= 12 && root->good < (u32)heads * 150;
    bool leads   = linked >= 4 && linked * 10 >= heads * 6 && root->good < (u32)heads * 600;
    return (front && linked) || teasers || leads || (parts >= 3 && most < root->good / 2);
}

/**
 * Tell whether a document is the first page of a site: it has no path, or the first link on it,
 * which is the way home on most sites, leads to the document itself.
 * @param s (const ArtScan*)
 * @return (bool)
 */
static bool is_front(const ArtScan* s) {
    ptrdiff_t slash = str_find(s->base, S("://"));
    Str path        = slash < 0 ? S("") : str_sub(s->base, (size_t)slash + 3, s->base.n);
    slash           = str_find_ch(path, '/');
    bool front      = slash >= 0 && (size_t)slash + 1 == path.n;
    for (size_t i = 0; i < s->v.n && !front; i++) {
        const Element* e = s->v.p[i].e;
        Str h            = el_is(&e->n, T_a) ? str_trim(el_get(e, A_href)) : S("");
        if (!h.n || h.p[0] == '#')
            continue;
        Arena a = {0};
        front   = str_eq(url_resolve(&a, s->base, h), s->base);
        arena_free(&a);
        break;
    }
    return front;
}

/**
 * Tell whether a page looks like an article, so that the reader is worth offering.
 * @param s (const ArtScan*)
 * @return (bool)
 */
bool art_is_article(const ArtScan* s) {
    if (!s->v.n)
        return false;
    const ArtNode* n = &s->v.p[s->root];
    bool front       = is_front(s);
    return n->good >= (front ? 4000u : 900u) && (n->longs >= 3 || n->good >= 4000) &&
           n->link * (u64)2 < n->text && n->good * (u64)100 >= n->text * (u64)45 &&
           !is_listing(s, front);
}
