#include "dev.h"

enum { DEPTH_MOST = 64, PARTS_MAX = 64 };

typedef struct Scan {
    Str s;
    size_t at;
    VEC(Rule*) rules;
    size_t next;
    DevSheet* out;
} Scan;

typedef enum { ITEM_END, ITEM_PLAIN, ITEM_BLOCK } Item;

/**
 * Append the style rules in a rule, itself first.
 * @param c (Scan*)
 * @param r (Rule*)
 * @param depth (int)
 * @return (void)
 */
static void gather(Scan* c, Rule* r, int depth) {
    if (rule_type(r) == RULE_STYLE)
        vec_push(&c->rules, r);
    for (int i = 0; i < rule_nchildren(r) && depth < DEPTH_MOST; i++)
        gather(c, rule_child(r, i), depth + 1);
}

/**
 * Go over a comment, a string or an escape, if there is one.
 * @param c (Scan*)
 * @return (bool)
 */
static bool pass_over(Scan* c) {
    const Str s   = c->s;
    const char ch = s.p[c->at];
    if (ch == '\\') {
        c->at = MIN(c->at + 2, s.n);
        return true;
    }
    if (ch == '/' && c->at + 1 < s.n && s.p[c->at + 1] == '*') {
        const ptrdiff_t end = str_find(str_sub(s, c->at + 2, s.n), S("*/"));
        c->at               = end < 0 ? s.n : c->at + 2 + (size_t)end + 2;
        return true;
    }
    if (ch != '"' && ch != '\'')
        return false;
    for (c->at++; c->at < s.n && s.p[c->at] != ch && s.p[c->at] != '\n'; c->at++)
        c->at += s.p[c->at] == '\\' && c->at + 1 < s.n;
    c->at = MIN(c->at + 1, s.n);
    return true;
}

/**
 * Go over what is in brackets, up to the one that closes them.
 * @param c (Scan*) at the opening one
 * @return (void)
 */
static void pass_brackets(Scan* c) {
    int depth = 0;
    while (c->at < c->s.n) {
        if (pass_over(c))
            continue;
        const char ch = c->s.p[c->at++];
        if (ch == '(' || ch == '[' || ch == '{')
            depth++;
        else if ((ch == ')' || ch == ']' || ch == '}') && --depth <= 0)
            return;
    }
}

/**
 * Go to the next declaration, statement or rule.
 * @param c (Scan*)
 * @param depth (int) 0: in no block
 * @return (bool) false: at a closing brace, or the end
 */
static bool to_item(Scan* c, int depth) {
    while (c->at < c->s.n) {
        const char ch = c->s.p[c->at];
        if (ch == '/' && pass_over(c))
            continue;
        if (ch == '}' && !depth) {
            c->at++;
            continue;
        }
        if (ch != ' ' && ch != '\n' && ch != '\t' && ch != '\r' && ch != '\f' && ch != ';')
            return ch != '}';
        c->at++;
    }
    return false;
}

/**
 * Go over a declaration or a statement, or to the brace of a rule.
 * @param c (Scan*)
 * @return (Item)
 */
static Item pass_item(Scan* c) {
    const bool own = str_starts(str_sub(c->s, c->at, c->s.n), S("--"));
    bool colon     = false;
    while (c->at < c->s.n) {
        if (pass_over(c))
            continue;
        const char ch = c->s.p[c->at];
        colon |= ch == ':';
        if (ch == '(' || ch == '[' || (ch == '{' && own && colon)) {
            pass_brackets(c);
            continue;
        }
        if (ch == '{')
            return ITEM_BLOCK;
        if (ch == '}')
            return ITEM_PLAIN;
        c->at++;
        if (ch == ';')
            return ITEM_PLAIN;
    }
    return ITEM_PLAIN;
}

/**
 * Note where a block of declarations is.
 * @param c (Scan*)
 * @param d (Decls*)
 * @param sel (Str) the selector in the text, or empty
 * @param from (size_t)
 * @param to (size_t)
 * @return (void)
 */
static void add_block(Scan* c, Decls* d, Str sel, size_t from, size_t to) {
    const u32 at = sel.n ? (u32)(sel.p - c->s.p) : (u32)from;
    vec_push(&c->out->blocks, ((DevBlock){.d      = d,
                                          .ver    = decls_version(d),
                                          .sel    = at,
                                          .sel_to = at + (u32)sel.n,
                                          .from   = (u32)from,
                                          .to     = (u32)to}));
}

typedef struct Later {
    u32 from[PARTS_MAX], to[PARTS_MAX];
    int n;
} Later;

/**
 * Note where the declarations are that come after nested rules, if they are as many as the sheet
 * has.
 * @param c (Scan*)
 * @param r (Rule*)
 * @param l (const Later*)
 * @return (void)
 */
static void add_later(Scan* c, Rule* r, const Later* l) {
    int n = 0;
    for (int i = 0; i < rule_nchildren(r); i++)
        n += rule_type(rule_child(r, i)) == RULE_NESTED_DECLS;
    for (int i = 0, k = 0; n == l->n && i < rule_nchildren(r); i++)
        if (rule_type(rule_child(r, i)) == RULE_NESTED_DECLS) {
            add_block(c, rule_decls(rule_child(r, i)), S(""), l->from[k], l->to[k]);
            k++;
        }
}

/**
 * Go over the contents of a block, or of the sheet.
 * @param c (Scan*)
 * @param in_ (Rule*) the style rule that it is of, or NULL
 * @param sel (Str) its selector
 * @param depth (int)
 * @return (void)
 */
static void scan(Scan* c, Rule* in_, Str sel, int depth) {
    const size_t from = c->at, own = c->out->blocks.n;
    size_t first = 0, last = from;
    bool nested = false, plain = false;
    Later later = {0};
    if (in_)
        add_block(c, rule_decls(in_), sel, from, from);
    for (size_t before = c->at; to_item(c, depth); before = c->at) {
        const size_t start = c->at;
        const Item what    = pass_item(c);
        if (what == ITEM_PLAIN) {
            plain |= nested;
            continue;
        }
        if (!nested)
            first = start;
        else if (plain && later.n < PARTS_MAX) {
            later.from[later.n] = (u32)last;
            later.to[later.n++] = (u32)start;
        }
        nested        = true;
        plain         = false;
        Rule* r       = c->next < c->rules.n ? c->rules.p[c->next] : NULL;
        Str s         = r ? rule_source(r) : S("");
        const bool is = s.n && s.p >= c->s.p + before && s.p < c->s.p + c->at;
        if (is && s.p < c->s.p + start)
            s = str_sub(s, MIN((size_t)(c->s.p + start - s.p), s.n), s.n);
        c->next += is;
        c->at++;
        if (depth < DEPTH_MOST)
            scan(c, is ? r : NULL, s, depth + 1);
        else {
            c->at--;
            pass_brackets(c);
            last = c->at;
            continue;
        }
        c->at += c->at < c->s.n;
        last = c->at;
    }
    if (!in_)
        return;
    if (plain && later.n < PARTS_MAX) {
        later.from[later.n] = (u32)last;
        later.to[later.n++] = (u32)c->at;
    }
    c->out->blocks.p[own].to = (u32)(nested ? first : c->at);
    add_later(c, in_, &later);
}

/**
 * Find the blocks of declarations of a sheet in the text it was parsed from.
 * @param s (DevSheet*) gets blocks and text
 * @return (bool) false: its rules are not those of the text any more
 */
bool dev_source_read(DevSheet* s) {
    Scan c = {.s = sheet_source(s->s), .out = s};
    for (int i = 0; i < sheet_nrules(s->s); i++)
        gather(&c, sheet_rule(s->s, i), 0);
    s->blocks.n = 0;
    s->text.n   = 0;
    if (c.s.n && c.rules.n)
        scan(&c, NULL, S(""), 0);
    const bool all = c.rules.n && c.next == c.rules.n;
    if (all)
        buf_puts(&s->text, c.s);
    else
        s->blocks.n = 0;
    vec_free(&c.rules);
    return all;
}

/**
 * Tell whether a sheet has the rules still that its blocks are of.
 * @param s (const DevSheet*)
 * @return (bool)
 */
bool dev_source_same(const DevSheet* s) {
    Scan c     = {0};
    size_t k   = 0;
    bool fits_ = true;
    for (int i = 0; i < sheet_nrules(s->s); i++)
        gather(&c, sheet_rule(s->s, i), 0);
    for (size_t i = 0; i < s->blocks.n; i++) {
        const Rule* r = decls_rule(s->blocks.p[i].d);
        if (r && rule_type((Rule*)r) == RULE_STYLE)
            fits_ &= k < c.rules.n && c.rules.p[k++] == r;
    }
    fits_ &= k == c.rules.n;
    vec_free(&c.rules);
    return fits_;
}

/**
 * Put other text in the place of a part of a sheet. The blocks behind it move.
 * @param s (DevSheet*)
 * @param from (u32)
 * @param to (u32)
 * @param text (Str)
 * @return (void)
 */
void dev_source_splice(DevSheet* s, u32 from, u32 to, Str text) {
    Buf b        = {0};
    const i64 by = (i64)text.n - (i64)(to - from);
    buf_puts(&b, str_sub(buf_str(&s->text), 0, from));
    buf_puts(&b, text);
    buf_puts(&b, str_sub(buf_str(&s->text), to, s->text.n));
    buf_free(&s->text);
    s->text = b;
    for (size_t i = 0; i < s->blocks.n; i++) {
        DevBlock* k     = &s->blocks.p[i];
        u32* const at[] = {&k->sel, &k->sel_to, &k->from, &k->to};
        const bool own  = k->from == from && k->to == to;
        for (size_t j = 0; j < ARRAY_LEN(at); j++)
            if (*at[j] >= to && !(own && j == 2) && !(k->sel == from && k->sel_to == to && j == 0))
                *at[j] = (u32)((i64)*at[j] + by);
    }
}
