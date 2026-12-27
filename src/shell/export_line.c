#include "export.h"
#include "unicode.h"

enum { AHEAD_MOST = 64 };

typedef enum { AT_SPACE, AT_SIGN, AT_LETTER } Beside;

/**
 * Give an address a number.
 * @param l (MdLine*)
 * @param url (Str) has to live as long as the line
 * @return (u32) from 1
 */
u32 line_url(MdLine* l, Str url) {
    vec_push(&l->urls, url);
    return (u32)l->urls.n;
}

/**
 * Append bytes, to the last part when it is alike.
 * @param l (MdLine*)
 * @param like (Piece) kind, style, link and src count
 * @param s (Str)
 * @return (void)
 */
static void add(MdLine* l, Piece like, Str s) {
    Piece* last = l->v.n ? &vec_last(&l->v) : NULL;
    if (last && last->kind == like.kind && last->style == like.style && last->link == like.link &&
        (like.kind == PIECE_TEXT || like.kind == PIECE_CODE)) {
        last->n += (u32)s.n;
    } else {
        like.at = (u32)l->text.n;
        like.n  = (u32)s.n;
        vec_push(&l->v, like);
    }
    buf_puts(&l->text, s);
}

/**
 * Put in the space that waits, before what comes now. It belongs to what both sides have in common.
 * @param l (MdLine*)
 * @param next (Piece)
 * @param cp (u32) the next letter
 * @return (void)
 */
static void add_space(MdLine* l, Piece next, u32 cp) {
    const Piece* last = l->v.n ? &vec_last(&l->v) : NULL;
    const bool joined = l->broke && uc_east_asian_wide(l->last) && uc_east_asian_wide(cp);
    if (l->space && last && last->kind != PIECE_BREAK && !joined) {
        const Piece gap = {.kind  = last->kind == next.kind && next.kind == PIECE_CODE &&
                                           last->link == next.link
                                        ? PIECE_CODE
                                        : PIECE_TEXT,
                           .style = last->style & next.style,
                           .link  = last->link == next.link ? next.link : 0};
        add(l, gap, S(" "));
    }
    l->space = l->broke = false;
}

/**
 * Tell whether a character shows nothing and only disturbs text that is searched or compared.
 * @param cp (u32)
 * @return (bool)
 */
static bool is_nothing(u32 cp) {
    return cp < 0x20 || (cp >= 0x7F && cp < 0xA0) || cp == 0xAD || cp == 0x200B || cp == 0x2060 ||
           cp == 0xFEFF;
}

/**
 * Append text of the page with its space collapsed.
 * @param l (MdLine*)
 * @param kind (PieceKind) PIECE_TEXT or PIECE_CODE
 * @param s (Str)
 * @param style (u8)
 * @param link (u32)
 * @return (void)
 */
void line_text(MdLine* l, PieceKind kind, Str s, u8 style, u32 link) {
    const Piece like = {.kind = (u8)kind, .style = style, .link = link};
    const char *p = s.p, *end = s.p + s.n;
    while (p < end) {
        const char* from = p;
        u32 cp           = (u8)*p < 0x80 ? (u8)*p++ : utf8_next(&p, end);
        if (ch_ws((char)cp) && cp < 0x80) {
            l->space = true;
            l->broke |= cp == '\n';
            continue;
        }
        if (cp >= 0x80 && uc_white_space(cp)) {
            l->space = true;
            continue;
        }
        if (is_nothing(cp))
            continue;
        add_space(l, like, cp);
        while (cp < 0x80 && p < end && *p > ' ' && *p < 0x7F)
            cp = (u8)*p++;
        l->last = cp;
        add(l, like,
            cp >= 0xD800 && cp < 0xE000 ? S("\xEF\xBF\xBD") : str_n(from, (size_t)(p - from)));
    }
}

/**
 * Append Markdown of ours, such as a footnote.
 * @param l (MdLine*)
 * @param s (Str)
 * @param style (u8)
 * @param link (u32)
 * @return (void)
 */
void line_raw(MdLine* l, Str s, u8 style, u32 link) {
    const Piece like = {.kind = PIECE_RAW, .style = style, .link = link};
    add_space(l, like, 'x');
    add(l, like, s);
    l->last = 'x';
}

/**
 * Append the box of a task, which a space follows.
 * @param l (MdLine*)
 * @param on (bool)
 * @return (void)
 */
void line_box(MdLine* l, bool on) {
    line_raw(l, on ? S("[x]") : S("[ ]"), 0, 0);
    l->space = true;
}

/**
 * Append a picture.
 * @param l (MdLine*)
 * @param alt (Str)
 * @param src (u32) number of its address
 * @param link (u32)
 * @return (void)
 */
void line_pic(MdLine* l, Str alt, u32 src, u32 link) {
    MdLine one = {0};
    line_text(&one, PIECE_TEXT, alt, 0, 0);
    const Piece like = {.kind = PIECE_PIC, .link = link, .src = src};
    add_space(l, like, 'x');
    add(l, like, buf_str(&one.text));
    l->last = 'x';
    line_free(&one);
}

/**
 * Begin a new line, unless there is nothing before.
 * @param l (MdLine*)
 * @return (void)
 */
void line_break(MdLine* l) {
    l->space = l->broke = false;
    l->last             = 0;
    if (l->v.n)
        vec_push(&l->v, ((Piece){.kind = PIECE_BREAK, .at = (u32)l->text.n}));
}

/**
 * Tell whether a line has nothing to read in it.
 * @param l (const MdLine*)
 * @return (bool)
 */
bool line_empty(const MdLine* l) {
    for (size_t i = 0; i < l->v.n; i++)
        if (l->v.p[i].kind != PIECE_BREAK)
            return false;
    return true;
}

/**
 * Forget what a line has; its memory is kept for the next one.
 * @param l (MdLine*)
 * @return (void)
 */
static void clear(MdLine* l) {
    l->v.n = l->text.n = l->urls.n = 0;
    l->space = l->broke = false;
    l->last             = 0;
}

/**
 * Free a line.
 * @param l (MdLine*)
 * @return (void)
 */
void line_free(MdLine* l) {
    vec_free(&l->v);
    vec_free(&l->urls);
    buf_free(&l->text);
}

/**
 * Return the text of a part.
 * @param l (const MdLine*)
 * @param p (const Piece*)
 * @return (Str)
 */
static Str text_of(const MdLine* l, const Piece* p) { return str_n(l->text.p + p->at, p->n); }

/**
 * Tell what kind of character one is, as CommonMark has it for emphasis.
 * @param cp (u32)
 * @return (Beside)
 */
static Beside kind_of(u32 cp) {
    static const u32 *points, *signs;
    static size_t npoints, nsigns;
    if (cp < 0x80)
        return cp <= ' '                                  ? AT_SPACE
               : ch_alpha((char)cp) || ch_digit((char)cp) ? AT_LETTER
                                                          : AT_SIGN;
    if (!points) {
        points = uc_property_ranges(S("P"), &npoints);
        signs  = uc_property_ranges(S("S"), &nsigns);
    }

    const struct {
        const u32* p;
        size_t n;
    } sets[] = {{points, npoints}, {signs, nsigns}};

    for (size_t i = 0; i < ARRAY_LEN(sets); i++) {
        size_t lo = 0, hi = sets[i].n;
        while (lo < hi) {
            const size_t mid = (lo + hi) / 2;
            if (cp > sets[i].p[mid * 2 + 1])
                lo = mid + 1;
            else
                hi = mid;
        }
        if (lo < sets[i].n && cp >= sets[i].p[lo * 2])
            return AT_SIGN;
    }
    return AT_LETTER;
}

/**
 * Return the length of the first or last character of a text.
 * @param s (Str) not empty
 * @param last (bool)
 * @return (size_t)
 */
static size_t edge_len(Str s, bool last) {
    size_t n = 1;
    if (last)
        while (n < s.n && n < 4 && ((u8)s.p[s.n - n] & 0xC0) == 0x80)
            n++;
    else
        while (n < s.n && n < 4 && ((u8)s.p[n] & 0xC0) == 0x80)
            n++;
    return n;
}

/**
 * Tell what a part begins or ends with.
 * @param l (const MdLine*)
 * @param p (const Piece*) NULL: the line begins or ends there
 * @param last (bool)
 * @return (Beside)
 */
static Beside edge(const MdLine* l, const Piece* p, bool last) {
    if (!p || p->kind == PIECE_BREAK)
        return AT_SPACE;
    if (p->kind != PIECE_TEXT || !p->n)
        return AT_SIGN;
    const Str s    = text_of(l, p);
    const size_t n = edge_len(s, last);
    const char* at = last ? s.p + s.n - n : s.p;
    return kind_of(utf8_next(&at, s.p + s.n));
}

/**
 * Tell what stands beside a run of parts, outside of it.
 * @param l (const MdLine*)
 * @param in (const Piece*) the part at the edge of the run
 * @param out (const Piece*) the one beside it, or NULL
 * @param last (bool) out is before the run
 * @return (Beside)
 */
static Beside beside(const MdLine* l, const Piece* in, const Piece* out, bool last) {
    const u8 tags = MD_SUB | MD_SUP;
    if (out && (out->link != in->link || (out->style & ~in->style & tags)))
        return AT_SIGN;
    return edge(l, out, last);
}

typedef VEC(Piece) Pieces;

/**
 * Cut from the edge of a run what cannot stand there: space, and signs with a letter outside.
 * @param l (const MdLine*)
 * @param at (Piece*) the part at the edge; gets shorter
 * @param other (const Piece*) the one beside the run, or NULL
 * @param last (bool) it is the end of the run
 * @param cut (Piece*) gets what was cut, without the emphasis
 * @param bit (u8)
 * @return (bool) false: nothing is left of it, or it cannot be cut
 */
static bool cut_edge(const MdLine* l, Piece* at, const Piece* other, bool last, Piece* cut,
                     u8 bit) {
    Beside out    = beside(l, at, other, !last);
    const u8 tags = (MD_SUB | MD_SUP) & at->style & (u8) ~(other ? other->style : 0);
    *cut          = *at;
    cut->n        = 0;
    cut->style &= (u8)~bit;
    if (tags)
        return out != AT_LETTER;
    for (Beside in; (in = edge(l, at, last)) == AT_SPACE || (in == AT_SIGN && out == AT_LETTER);) {
        const Str s    = text_of(l, at);
        const size_t n = at->kind == PIECE_TEXT ? edge_len(s, last) : s.n;
        if (n >= s.n)
            return false;
        cut->n += (u32)n;
        at->n -= (u32)n;
        at->at += last ? 0 : (u32)n;
        cut->at = last ? at->at + at->n : cut->at;
        out     = in;
    }
    return true;
}

/**
 * Copy a run of parts that has one emphasis, and move its ends to where that works. Where it cannot
 * stand at all it goes.
 * @param l (const MdLine*)
 * @param run (Piece*) changed
 * @param n (size_t)
 * @param before (const Piece*) or NULL
 * @param after (const Piece*) or NULL
 * @param bit (u8)
 * @param to (Pieces*)
 * @return (void)
 */
static void put_run(const MdLine* l, Piece* run, size_t n, const Piece* before, const Piece* after,
                    u8 bit, Pieces* to) {
    Piece cut[2] = {0};
    bool ok      = true;
    for (int last = 0; last < 2 && ok; last++) {
        Piece* at = last ? &run[n - 1] : run;
        if (!(at->outer & bit))
            ok = cut_edge(l, at, last ? after : before, last, &cut[last], bit);
    }
    if (cut[0].n)
        vec_push(to, cut[0]);
    for (size_t i = 0; i < n; i++) {
        run[i].style &= ok ? (u8)0xFF : (u8)~bit;
        run[i].outer &= ok ? (u8)0xFF : (u8)~bit;
        vec_push(to, run[i]);
    }
    if (cut[1].n)
        vec_push(to, cut[1]);
}

/**
 * Return where the link that a part belongs to ends.
 * @param l (const MdLine*)
 * @param i (size_t)
 * @param bit (u8)
 * @param whole (bool*) set: all of it has that emphasis
 * @return (size_t) i + 1 for a part that is in no link
 */
static size_t link_end(const MdLine* l, size_t i, u8 bit, bool* whole) {
    size_t k = i + 1;
    *whole   = l->v.p[i].style & bit;
    for (; l->v.p[i].link && k < l->v.n && l->v.p[k].link == l->v.p[i].link; k++)
        *whole = *whole && l->v.p[k].style & bit;
    return k;
}

/**
 * Put the emphasis of a link that is not in a longer run inside its brackets.
 * @param l (MdLine*)
 * @param i (size_t) its first part
 * @param end (size_t)
 * @param bit (u8)
 * @param to (Pieces*)
 * @return (void)
 */
static void settle_link(MdLine* l, size_t i, size_t end, u8 bit, Pieces* to) {
    while (i < end) {
        size_t k = i;
        while (k < end && l->v.p[k].style & bit)
            k++;
        if (k == i)
            vec_push(to, l->v.p[i++]);
        else
            put_run(l, &l->v.p[i], k - i, i ? &l->v.p[i - 1] : NULL, k < l->v.n ? &l->v.p[k] : NULL,
                    bit, to);
        i = k > i ? k : i;
    }
}

/**
 * Put the emphasis of a run of parts around its text and inside the brackets of each link.
 * @param l (MdLine*)
 * @param i (size_t)
 * @param end (size_t)
 * @param bit (u8)
 * @param to (Pieces*)
 * @return (void)
 */
static void settle_apart(MdLine* l, size_t i, size_t end, u8 bit, Pieces* to) {
    while (i < end) {
        size_t k = i + 1;
        while (k < end && l->v.p[k].link == l->v.p[i].link)
            k++;
        put_run(l, &l->v.p[i], k - i, i ? &l->v.p[i - 1] : NULL, k < l->v.n ? &l->v.p[k] : NULL,
                bit, to);
        i = k;
    }
}

/**
 * Put the emphasis of a run of text and whole links around all of it, but for a link at an end
 * whose bracket would stand beside a sign and a letter.
 * @param l (MdLine*)
 * @param i (size_t)
 * @param end (size_t)
 * @param last (size_t) where its last text or link begins
 * @param bit (u8)
 * @param to (Pieces*)
 * @return (void)
 */
static void settle_around(MdLine* l, size_t i, size_t end, size_t last, u8 bit, Pieces* to) {
    size_t from = i, stop = end;
    if (l->v.p[i].link && edge(l, i ? &l->v.p[i - 1] : NULL, true) == AT_LETTER)
        while (l->v.p[from].link == l->v.p[i].link)
            from++;
    if (l->v.p[last].link && edge(l, end < l->v.n ? &l->v.p[end] : NULL, false) == AT_LETTER)
        stop = last;
    settle_apart(l, i, from, bit, to);
    for (size_t k = from; k < stop; k++)
        l->v.p[k].outer |= l->v.p[k].link ? bit : 0;
    if (stop > from)
        put_run(l, &l->v.p[from], stop - from, from ? &l->v.p[from - 1] : NULL,
                stop < l->v.n ? &l->v.p[stop] : NULL, bit, to);
    settle_apart(l, stop, end, bit, to);
}

/**
 * Put one kind of emphasis only where it works: around text and whole links, or within a link.
 * @param l (MdLine*)
 * @param bit (u8)
 * @return (void)
 */
static void settle(MdLine* l, u8 bit) {
    Pieces to = {0};
    for (size_t i = 0; i < l->v.n;) {
        size_t end = i, last = i, next;
        bool whole, links    = false;
        while (end < l->v.n && (next = link_end(l, end, bit, &whole), whole)) {
            last = end;
            links |= l->v.p[end].link != 0;
            end = next;
        }
        u8 all = 0;
        for (size_t k = i; k < end; k++)
            all |= l->v.p[k].style;
        if (end == i) {
            end = link_end(l, i, bit, &whole);
            settle_link(l, i, end, bit, &to);
        } else if (links && last > i && !(all & (MD_SUB | MD_SUP)))
            settle_around(l, i, end, last, bit, &to);
        else
            settle_apart(l, i, end, bit, &to);
        i = end;
    }
    vec_free(&l->v);
    l->v.p   = to.p;
    l->v.n   = to.n;
    l->v.cap = to.cap;
}

/**
 * Take emphasis away that would begin right where another one ends: their stars would be read as
 * one row of them.
 * @param l (MdLine*)
 * @return (void)
 */
static void part_stars(MdLine* l) {
    const u8 stars = MD_BOLD | MD_ITALIC;
    for (size_t i = 1; i < l->v.n; i++) {
        const u8 a = l->v.p[i - 1].style, b = l->v.p[i].style, begins = b & ~a & stars;
        if (l->v.p[i - 1].kind == PIECE_BREAK || !begins || !(a & ~b & stars))
            continue;
        for (size_t k = i; k < l->v.n && l->v.p[k].style & begins; k++)
            l->v.p[k].style &= (u8)~begins;
    }
}

/**
 * Make one of parts of code beside each other that no sign is between any more.
 * @param l (MdLine*)
 * @return (void)
 */
static void join_code(MdLine* l) {
    size_t n = 0;
    for (size_t i = 0; i < l->v.n; i++) {
        const Piece* p = &l->v.p[i];
        Piece* last    = n ? &l->v.p[n - 1] : NULL;
        if (last && last->kind == PIECE_CODE && p->kind == PIECE_CODE && last->link == p->link &&
            last->style == p->style && last->outer == p->outer && last->at + last->n == p->at)
            last->n += p->n;
        else
            l->v.p[n++] = *p;
    }
    l->v.n = n;
}

/**
 * Take emphasis away that would begin within another one at a place where its star could as well
 * be the end of that.
 * @param l (MdLine*)
 * @return (void)
 */
static void part_nested(MdLine* l) {
    const u8 stars = MD_BOLD | MD_ITALIC;
    for (size_t i = 1; i < l->v.n; i++) {
        const Piece *a = &l->v.p[i - 1], *b = &l->v.p[i];
        const bool within = a->link == b->link;
        const u8 before   = within || !a->link ? a->style : a->outer,
                 after    = within || !b->link ? b->style : b->outer;
        const u8 begins   = after & ~before & stars;
        const bool bare   = within && !((a->style ^ b->style) & (MD_SUB | MD_SUP));
        const Beside prev = bare ? edge(l, a, true) : AT_SIGN,
                     next = b->link && !within ? AT_SIGN : edge(l, b, false);
        if (!begins || !(before & after & stars) || a->kind == PIECE_BREAK || prev == AT_SPACE ||
            (prev == AT_SIGN && next == AT_LETTER))
            continue;
        for (size_t k = i; k < l->v.n && l->v.p[k].style & begins; k++) {
            l->v.p[k].style &= (u8)~begins;
            l->v.p[k].outer &= (u8)~begins;
        }
    }
}

/**
 * Bring the parts into the form in which they are written: no breaks at the ends, and emphasis
 * where it can stand.
 * @param l (MdLine*)
 * @return (void)
 */
static void prepare(MdLine* l) {
    size_t from = 0;
    while (l->v.n && vec_last(&l->v).kind == PIECE_BREAK)
        l->v.n--;
    while (from < l->v.n && l->v.p[from].kind == PIECE_BREAK)
        from++;
    if (from) {
        memmove(l->v.p, l->v.p + from, (l->v.n - from) * sizeof *l->v.p);
        l->v.n -= from;
    }
    u8 any = 0;
    for (size_t i = 0; i < l->v.n; i++) {
        Piece* p = &l->v.p[i];
        if (p->style & MD_STRIKE)
            p->style &= (u8) ~(MD_BOLD | MD_ITALIC);
        if (p->kind == PIECE_BREAK && l->v.p[i + 1].link == l->v.p[i - 1].link)
            p->link = l->v.p[i + 1].link;
        any |= p->style;
    }
    part_stars(l);
    for (u8 bit = MD_BOLD; bit <= MD_STRIKE; bit = (u8)(bit << 1))
        if (any & bit)
            settle(l, bit);
    part_nested(l);
    join_code(l);
}

typedef struct Writer {
    const MdLine* l;
    Buf* out;
    size_t from;
    LineForm form;
    bool dollars, tildes, bars;
    u8 open[8];
    int nopen;
    u32 link;
    int around;
    u8 over;
} Writer;

/**
 * Tell whether a text goes on with a word, whatever its case.
 * @param s (Str)
 * @param at (size_t)
 * @param word (Str)
 * @return (bool)
 */
static bool goes_on(Str s, size_t at, Str word) {
    return str_ieq(str_sub(s, at, at + word.n), word);
}

/**
 * Tell whether a byte belongs to a letter or digit.
 * @param c (char)
 * @return (bool)
 */
static bool wordy(char c) { return ch_alpha(c) || ch_digit(c) || (u8)c >= 0x80; }

/**
 * Tell whether a byte is a letter or digit of ASCII; of others it may be a sign.
 * @param c (char)
 * @return (bool)
 */
static bool plain(char c) { return ch_alpha(c) || ch_digit(c); }

/**
 * Tell whether an ampersand begins what would be read as a character reference.
 * @param s (Str)
 * @param i (size_t) of it
 * @return (bool)
 */
static bool is_reference(Str s, size_t i) {
    size_t k = i + 1;
    while (k < s.n && k < i + 40 && (ch_alpha(s.p[k]) || ch_digit(s.p[k]) || s.p[k] == '#'))
        k++;
    return k > i + 1 && k < s.n && s.p[k] == ';';
}

/**
 * Tell whether a character is the one by which many programs find a bare address, and make a link
 * of it.
 * @param s (Str) all text of the line
 * @param i (size_t)
 * @return (bool)
 */
static bool makes_address(Str s, size_t i) {
    static const char* const kinds[] = {"mailto", "xmpp"};
    const char prev = i ? s.p[i - 1] : ' ', next = i + 1 < s.n ? s.p[i + 1] : ' ';
    if (s.p[i] == '.')
        return i >= 3 && goes_on(s, i - 3, S("www"));
    if (s.p[i] == '@')
        return wordy(next) && (wordy(prev) || strchr("._+-", prev));
    for (size_t k = 0; k < ARRAY_LEN(kinds); k++)
        if (i >= strlen(kinds[k]) && goes_on(s, i - strlen(kinds[k]), str_c(kinds[k])))
            return true;
    return ch_alpha(prev) && goes_on(s, i, S("://"));
}

/**
 * Tell whether a character of text has to be escaped in the middle of a line.
 * @param w (const Writer*)
 * @param p (const Piece*) what it is in
 * @param k (size_t) its place there
 * @return (bool)
 */
static bool means_more(const Writer* w, const Piece* p, size_t k) {
    const Str s = text_of(w->l, p), all = buf_str(&w->l->text);
    const char prev = k ? s.p[k - 1] : ' ', next = k + 1 < s.n ? s.p[k + 1] : 0;
    const bool linked = p->link || p->kind == PIECE_PIC;
    switch (s.p[k]) {
    case '*':
    case '[':
    case '`':
        return true;
    case ']':
        return linked;
    case '\\':
        return !next || (next > ' ' && !wordy(next));
    case '_':
        return !plain(prev) || !plain(next);
    case '<':
        return !next || ch_alpha(next) || strchr("/!?", next);
    case '&':
        return is_reference(all, p->at + k);
    case '~':
        return w->tildes;
    case '$':
        return w->dollars;
    case '|':
        return w->bars;
    case ':':
    case '.':
    case '@':
        return !linked && makes_address(all, p->at + k);
    default:
        return false;
    }
}

/**
 * Tell where the first characters of a line would make it a heading, a list, a quote or a rule.
 * @param s (Str)
 * @return (size_t) the character to escape, or s.n for none
 */
static size_t block_sign(Str s) {
    size_t n = 0;
    if (!s.n)
        return 0;
    if (strchr("#>=", s.p[0]))
        return 0;
    if ((s.p[0] == '-' || s.p[0] == '+') && (s.n == 1 || s.p[1] == ' ' || s.p[1] == s.p[0]))
        return 0;
    while (n < s.n && ch_digit(s.p[n]))
        n++;
    if (n && n < 10 && n < s.n && (s.p[n] == '.' || s.p[n] == ')') &&
        (n + 1 == s.n || s.p[n + 1] == ' '))
        return n;
    return s.n;
}

/**
 * Write the first characters of a text of the page.
 * @param w (Writer*)
 * @param p (const Piece*)
 * @param n (size_t) so many
 * @return (void)
 */
static void put_text(Writer* w, const Piece* p, size_t n) {
    const Str s       = text_of(w->l, p);
    const bool begins = w->form == LINE_PARA && w->out->n == w->from;
    const size_t sign = begins ? block_sign(s) : s.n;
    for (size_t i = 0; i < n; i++) {
        if (i == sign || means_more(w, p, i))
            buf_putc(w->out, '\\');
        buf_putc(w->out, s.p[i]);
    }
}

/**
 * Write code, in more backquotes than there are in it.
 * @param w (Writer*)
 * @param s (Str)
 * @return (void)
 */
static void put_code(Writer* w, Str s) {
    size_t most = 0, run = 0;
    for (size_t i = 0; i < s.n; i++) {
        run  = s.p[i] == '`' ? run + 1 : 0;
        most = MAX(most, run);
    }
    const bool pad = s.p[0] == '`' || s.p[s.n - 1] == '`';
    for (size_t i = 0; i <= most; i++)
        buf_putc(w->out, '`');
    if (pad)
        buf_putc(w->out, ' ');
    for (size_t i = 0; i < s.n; i++) {
        if (s.p[i] == '|' && w->form == LINE_CELL)
            buf_putc(w->out, '\\');
        buf_putc(w->out, s.p[i]);
    }
    if (pad)
        buf_putc(w->out, ' ');
    for (size_t i = 0; i <= most; i++)
        buf_putc(w->out, '`');
}

/**
 * Write an address with marks around it.
 * @param w (Writer*)
 * @param url (u32) its number
 * @return (void)
 */
static void put_url(Writer* w, u32 url) {
    buf_putc(w->out, URL_BEGINS);
    buf_puts(w->out, w->l->urls.p[url - 1]);
    buf_putc(w->out, URL_ENDS);
}

/**
 * Write the signs of one kind of emphasis.
 * @param w (Writer*)
 * @param bit (u8)
 * @param end (bool)
 * @return (void)
 */
static void put_sign(Writer* w, u8 bit, bool end) {
    buf_puts(w->out, bit == MD_BOLD     ? S("**")
                     : bit == MD_ITALIC ? S("*")
                     : bit == MD_STRIKE ? S("~~")
                     : bit == MD_SUB    ? (end ? S("</sub>") : S("<sub>"))
                                        : (end ? S("</sup>") : S("<sup>")));
}

/**
 * Close all emphasis that does not go on, with what was opened after it. That does not begin again:
 * a sign right behind another one would not be read as its beginning.
 * @param w (Writer*)
 * @param style (u8) what goes on
 * @return (void)
 */
static void close_signs(Writer* w, u8 style) {
    int keep = 0;
    while (keep < w->nopen && w->open[keep] & style)
        keep++;
    keep = MAX(keep, w->around);
    while (w->nopen > keep) {
        const u8 bit = w->open[--w->nopen];
        put_sign(w, bit, true);
        w->over |= bit & style & (MD_BOLD | MD_ITALIC | MD_STRIKE);
    }
}

/**
 * Open the emphasis of a part that is not open yet: what lasts longest first.
 * @param w (Writer*)
 * @param at (size_t) of the part
 * @param want (u8) what is to be open
 * @return (void)
 */
static void open_signs(Writer* w, size_t at, u8 want) {
    static const u8 bits[] = {MD_SUP, MD_SUB, MD_STRIKE, MD_BOLD, MD_ITALIC};
    const Pieces* v        = (const Pieces*)&w->l->v;
    want &= (u8)~w->over;
    for (int i = 0; i < w->nopen; i++)
        want &= (u8)~w->open[i];
    while (want) {
        u8 best    = 0;
        size_t far = 0;
        for (size_t i = 0; i < ARRAY_LEN(bits); i++) {
            size_t k = at;
            while (want & bits[i] && k < v->n && k < at + AHEAD_MOST && v->p[k].style & bits[i])
                k++;
            if (want & bits[i] && k > far) {
                far  = k;
                best = bits[i];
            }
        }
        put_sign(w, best, false);
        w->open[w->nopen++] = best;
        want &= (u8)~best;
    }
}

/**
 * Tell whether all there is of a link is its own address.
 * @param w (const Writer*)
 * @param at (size_t) the first part of the link
 * @return (bool)
 */
static bool is_address(const Writer* w, size_t at) {
    const Piece* p = &w->l->v.p[at];
    return p->kind == PIECE_TEXT && !p->style && (at + 1 == w->l->v.n || p[1].link != p->link) &&
           str_eq(text_of(w->l, p), w->l->urls.p[p->link - 1]);
}

/**
 * Begin a link, with the emphasis that goes around it.
 * @param w (Writer*)
 * @param at (size_t) its first part
 * @return (void)
 */
static void begin_link(Writer* w, size_t at) {
    const Piece* p = &w->l->v.p[at];
    close_signs(w, p->outer);
    open_signs(w, at, p->outer);
    buf_putc(w->out, '[');
    w->link   = p->link;
    w->around = w->nopen;
}

/**
 * End the link that is open, if there is one, with the emphasis in it.
 * @param w (Writer*)
 * @return (void)
 */
static void end_link(Writer* w) {
    if (!w->link)
        return;
    while (w->nopen > w->around)
        put_sign(w, w->open[--w->nopen], true);
    buf_puts(w->out, S("]("));
    put_url(w, w->link);
    buf_putc(w->out, ')');
    w->link   = 0;
    w->around = 0;
}

/**
 * Write one part.
 * @param w (Writer*)
 * @param at (size_t)
 * @return (void)
 */
static void put_piece(Writer* w, size_t at) {
    const Piece *p = &w->l->v.p[at], *next = at + 1 < w->l->v.n ? p + 1 : NULL;
    Str s = text_of(w->l, p);
    if (p->kind == PIECE_TEXT) {
        const bool bang =
            s.p[s.n - 1] == '!' && next && (next->link != p->link || next->kind == PIECE_RAW);
        put_text(w, p, s.n - bang);
        if (bang)
            buf_puts(w->out, S("\\!"));
    } else if (p->kind == PIECE_CODE)
        put_code(w, s);
    else if (p->kind == PIECE_RAW)
        buf_puts(w->out, s);
    else if (p->kind == PIECE_PIC) {
        buf_puts(w->out, S("!["));
        put_text(w, p, s.n);
        buf_puts(w->out, S("]("));
        put_url(w, p->src);
        buf_putc(w->out, ')');
    } else if (w->form == LINE_HEAD)
        buf_putc(w->out, ' ');
    else if (w->form == LINE_CELL)
        buf_puts(w->out, S("<br>"));
    else {
        buf_puts(w->out, S("\\\n"));
        w->from = w->out->n;
    }
}

/**
 * Escape the number signs at the end of a heading, which would be taken for its frame.
 * @param out (Buf*)
 * @param from (size_t)
 * @return (void)
 */
static void end_heading(Buf* out, size_t from) {
    size_t n = out->n;
    while (n > from && out->p[n - 1] == '#')
        n--;
    if (n == out->n || (n > from && out->p[n - 1] != ' '))
        return;
    buf_putc(out, '#');
    out->p[out->n - 2] = '\\';
}

/**
 * Tell whether dollar signs in a text could be read as those around a formula: one before a letter
 * and one behind a letter further on, but not before a digit, so that prices are none.
 * @param s (Str)
 * @return (bool)
 */
static bool has_dollars(Str s) {
    bool open = false;
    for (size_t i = 0; i < s.n; i++) {
        if (s.p[i] != '$')
            continue;
        const char prev = i ? s.p[i - 1] : ' ', next = i + 1 < s.n ? s.p[i + 1] : ' ';
        if (next == '$' || (open && prev > ' ' && !ch_digit(next)) || (open && (u8)prev >= 0x80))
            return true;
        open = open || next > ' ' || (u8)next >= 0x80;
    }
    return false;
}

/**
 * Look for what has a meaning only when there are two of it.
 * @param w (Writer*)
 * @return (void)
 */
static void count_signs(Writer* w) {
    size_t tildes = 0;
    bool breaks = false, strikes = false;
    const Str s = buf_str(&w->l->text);
    for (size_t i = 0; i < w->l->v.n; i++) {
        breaks |= w->l->v.p[i].kind == PIECE_BREAK;
        strikes |= (w->l->v.p[i].style & MD_STRIKE) != 0;
    }
    for (size_t i = 0; i < s.n; i++)
        tildes += s.p[i] == '~';
    w->dollars = has_dollars(s);
    w->tildes  = tildes > 1 || strikes;
    w->bars    = breaks || w->form == LINE_CELL;
}

/**
 * Write a line as Markdown and empty it. Lines of a paragraph end with \n.
 * @param l (MdLine*)
 * @param form (LineForm)
 * @param out (Buf*)
 * @return (void)
 */
void line_put(MdLine* l, LineForm form, Buf* out) {
    prepare(l);
    Writer w = {.l = l, .out = out, .from = out->n, .form = form};
    count_signs(&w);
    for (size_t i = 0; i < l->v.n; i++) {
        const Piece* p = &l->v.p[i];
        w.over &= p->style;
        const bool address = p->link && p->link != w.link && is_address(&w, i);
        if (p->link != w.link)
            end_link(&w);
        if (address) {
            close_signs(&w, 0);
            buf_putc(out, '<');
            put_url(&w, p->link);
            buf_putc(out, '>');
            continue;
        }
        if (p->link != w.link)
            begin_link(&w, i);
        close_signs(&w, p->kind == PIECE_BREAK && !p->link ? 0 : p->style | p->outer);
        if (p->kind != PIECE_BREAK)
            open_signs(&w, i, p->style);
        put_piece(&w, i);
    }
    end_link(&w);
    close_signs(&w, 0);
    if (form == LINE_HEAD)
        end_heading(out, w.from);
    clear(l);
}

/**
 * Write the letters of a line alone, with \n for breaks, and empty it.
 * @param l (MdLine*)
 * @param out (Buf*)
 * @return (void)
 */
void line_plain(MdLine* l, Buf* out) {
    while (l->v.n && vec_last(&l->v).kind == PIECE_BREAK)
        l->v.n--;
    for (size_t i = 0; i < l->v.n; i++)
        if (l->v.p[i].kind == PIECE_BREAK)
            buf_putc(out, '\n');
        else
            buf_puts(out, text_of(l, &l->v.p[i]));
    clear(l);
}

/**
 * Append text as a line of Markdown that shows it as it is.
 * @param s (Str)
 * @param form (LineForm)
 * @param out (Buf*)
 * @return (void)
 */
void line_escape(Str s, LineForm form, Buf* out) {
    MdLine l = {0};
    line_text(&l, PIECE_TEXT, s, 0, 0);
    line_put(&l, form, out);
    line_free(&l);
}
