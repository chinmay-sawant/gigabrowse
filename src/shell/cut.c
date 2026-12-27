#include "cut.h"

enum {
    NAMES_MAX  = 16,
    DEPTH_MAX  = 512,
    GAP_MAX    = 16,
    OBJECTS    = 256,
    NAME_KEPT  = 64 << 10,
    ENTRY_KEPT = 4 << 20,
    GONE_KEPT  = 16 << 20
};

typedef enum { KEY_OTHER, KEY_LIST, KEY_PARENT, KEY_FLAG } KeyIs;

enum { L_ARRAY = 1, L_FILLED = 2 };

struct Cut {
    Arena a;
    Str gone[NAMES_MAX], vars[NAMES_MAX];
    int ngone, nvars;
    Str list, parent, flag;

    enum { CUT_START, CUT_SEEK, CUT_JSON, CUT_PASS } mode;

    bool document;
    int objects;
    Buf out;
    size_t seek;

    int depth;
    u8 levels[DEPTH_MAX];
    bool quoted, escaped;
    bool naming;
    size_t member;
    size_t key, key_end;
    KeyIs is;

    int list_level, parent_level;
    size_t entry;
    bool marked;

    bool skipping;
    int skip_depth;
    Buf skipped;
};

/**
 * Read one part of what is to go.
 * @param c (Cut*)
 * @param s (Str)
 * @return (bool) false when it makes no sense
 */
static bool part_add(Cut* c, Str s) {
    static const Str var = S("var:"), each = S("[].");
    const ptrdiff_t at = str_find(s, each);
    if (at > 0 && !c->list.n) {
        const Str rest      = str_sub(s, (size_t)at + each.n, s.n);
        const ptrdiff_t dot = str_find_ch(rest, '.');
        if (dot <= 0 || (size_t)dot + 1 >= rest.n)
            return false;
        c->list   = arena_str(&c->a, str_sub(s, 0, (size_t)at));
        c->parent = arena_str(&c->a, str_sub(rest, 0, (size_t)dot));
        c->flag   = arena_str(&c->a, str_sub(rest, (size_t)dot + 1, rest.n));
        return true;
    }
    const bool is_var = str_starts(s, var);
    int* n            = is_var ? &c->nvars : &c->ngone;
    s                 = str_sub(s, is_var ? var.n : 0, s.n);
    if (!s.n || at >= 0 || *n == NAMES_MAX)
        return false;
    (is_var ? c->vars : c->gone)[(*n)++] = arena_str(&c->a, s);
    return true;
}

/**
 * Make a cutter.
 * @param what (Str) see cut.h
 * @return (Cut*) NULL when that makes no sense
 */
Cut* cut_new(Str what) {
    Cut* c  = xcalloc(1, sizeof *c);
    bool ok = what.n > 0;
    while (ok && what.p) {
        const ptrdiff_t bar = str_find_ch(what, '|');
        ok                  = part_add(c, bar < 0 ? what : str_sub(what, 0, (size_t)bar));
        what                = bar < 0 ? (Str){0} : str_sub(what, (size_t)bar + 1, what.n);
    }
    if (ok)
        return c;
    cut_free(c);
    return NULL;
}

/**
 * Free a cutter; NULL is allowed.
 * @param c (Cut*)
 * @return (void)
 */
void cut_free(Cut* c) {
    if (!c)
        return;
    buf_free(&c->out);
    buf_free(&c->skipped);
    arena_free(&c->a);
    free(c);
}

/**
 * Give up on this value: what follows passes as it is, and so does the member that was skipped.
 * @param c (Cut*)
 * @return (void)
 */
static void give_up(Cut* c) {
    if (c->skipping)
        buf_puts(&c->out, buf_str(&c->skipped));
    c->skipping   = false;
    c->list_level = 0;
    c->mode       = c->document && c->objects < OBJECTS ? CUT_SEEK : CUT_PASS;
    c->seek       = c->out.n;
}

/**
 * Tell whether the level that is read is an array.
 * @param c (const Cut*)
 * @return (bool)
 */
static bool in_array(const Cut* c) { return c->levels[c->depth] & L_ARRAY; }

/**
 * Go into an object or an array.
 * @param c (Cut*)
 * @param ch (char) its bracket
 * @return (void)
 */
static void level_open(Cut* c, char ch) {
    const KeyIs is = c->is;
    c->is          = KEY_OTHER;
    if (c->depth + 1 == DEPTH_MAX || c->naming) {
        give_up(c);
        buf_putc(&c->out, ch);
        return;
    }
    buf_putc(&c->out, ch);
    c->levels[++c->depth] = ch == '[' ? L_ARRAY : 0;
    c->naming             = ch == '{';
    c->key_end            = 0;
    c->member             = c->out.n;
    if (ch == '[' && is == KEY_LIST && !c->list_level) {
        c->list_level = c->depth;
        c->entry      = c->out.n;
        c->marked     = false;
    } else if (ch == '{' && is == KEY_PARENT && c->list_level)
        c->parent_level = c->depth;
}

/**
 * An entry of the list that is watched is over: it stays or goes.
 * @param c (Cut*)
 * @return (void)
 */
static void entry_end(Cut* c) {
    if (c->marked)
        c->out.n = c->entry;
    else
        c->levels[c->depth] |= L_FILLED;
    c->marked = false;
}

/**
 * Leave an object or an array.
 * @param c (Cut*)
 * @param ch (char) its bracket
 * @return (void)
 */
static void level_close(Cut* c, char ch) {
    if (c->depth && (in_array(c) != (ch == ']') || (c->naming && c->key_end)))
        give_up(c);
    if (!c->depth || c->mode != CUT_JSON) {
        buf_putc(&c->out, ch);
        return;
    }
    if (c->depth == c->list_level) {
        entry_end(c);
        c->list_level = 0;
    }
    if (c->depth == c->parent_level)
        c->parent_level = 0;
    buf_putc(&c->out, ch);
    c->naming = false;
    c->is     = KEY_OTHER;
    if (!--c->depth && c->document) {
        c->mode = c->objects < OBJECTS ? CUT_SEEK : CUT_PASS;
        c->seek = c->out.n;
    }
}

/**
 * A comma: the next member or entry begins. It goes too when nothing in front of it stayed.
 * @param c (Cut*)
 * @return (void)
 */
static void next_one(Cut* c) {
    if (c->naming)
        give_up(c);
    if (!c->depth || c->mode != CUT_JSON) {
        buf_putc(&c->out, ',');
        return;
    }
    if (c->depth == c->list_level) {
        entry_end(c);
        c->entry = c->out.n;
    } else if (in_array(c))
        c->levels[c->depth] |= L_FILLED;
    c->member  = c->out.n;
    c->naming  = !in_array(c);
    c->key_end = 0;
    c->is      = KEY_OTHER;
    if (c->levels[c->depth] & L_FILLED)
        buf_putc(&c->out, ',');
}

/**
 * A colon: the member has its name, and is one that stays or one that goes.
 * @param c (Cut*)
 * @return (void)
 */
static void named(Cut* c) {
    if (c->depth && !c->naming)
        give_up(c);
    if (!c->depth || c->mode != CUT_JSON) {
        buf_putc(&c->out, ':');
        return;
    }
    const Str name = c->key_end ? str_n(c->out.p + c->key, c->key_end - c->key) : S("");
    c->naming      = false;
    c->key_end     = 0;
    for (int i = 0; i < c->ngone; i++)
        if (str_eq(name, c->gone[i])) {
            c->skipped.n = 0;
            buf_put(&c->skipped, c->out.p + c->member, c->out.n - c->member);
            buf_putc(&c->skipped, ':');
            c->out.n      = c->member;
            c->skipping   = true;
            c->skip_depth = 0;
            return;
        }
    c->is = KEY_OTHER;
    if (c->list.n && str_eq(name, c->list))
        c->is = KEY_LIST;
    else if (c->list_level && str_eq(name, c->parent))
        c->is = KEY_PARENT;
    else if (c->parent_level && c->depth == c->parent_level && str_eq(name, c->flag))
        c->is = KEY_FLAG;
    c->levels[c->depth] |= L_FILLED;
    buf_putc(&c->out, ':');
}

/**
 * Tell whether a character may stand outside of strings in a value that is no list and no object,
 * or between values.
 * @param ch (char)
 * @return (bool)
 */
static bool is_bare(char ch) {
    return ch_alpha(ch) || ch_digit(ch) || ch == '-' || ch == '+' || ch == '.' || ch == ' ' ||
           ch == '\n' || ch == '\r' || ch == '\t';
}

/**
 * Read a character that is not in a string.
 * @param c (Cut*)
 * @param ch (char)
 * @return (void)
 */
static void bare_one(Cut* c, char ch) {
    switch (ch) {
    case '{':
    case '[':
        level_open(c, ch);
        return;
    case '}':
    case ']':
        level_close(c, ch);
        return;
    case ',':
        next_one(c);
        return;
    case ':':
        named(c);
        return;
    case '"':
        if (c->naming && c->key_end)
            give_up(c);
        else {
            c->quoted = true;
            c->key    = c->out.n + 1;
        }
        break;
    default:
        if (c->depth && !is_bare(ch))
            give_up(c);
        if (c->is == KEY_FLAG && ch == 't')
            c->marked = c->list_level > 0;
        break;
    }
    buf_putc(&c->out, ch);
    if (ch > ' ')
        c->is = KEY_OTHER;
}

/**
 * Read on in a string.
 * @param c (Cut*)
 * @param in (Str)
 * @param at (size_t)
 * @param to (Buf*) gets what was read, without the quote at the end
 * @return (size_t) where to go on: in.n, at the quote, or at what may not be in a string
 */
static size_t string_on(Cut* c, Str in, size_t at, Buf* to) {
    size_t i = at;
    if (c->escaped && i < in.n) {
        c->escaped = false;
        i++;
    }
    while (i < in.n && in.p[i] != '"' && (u8)in.p[i] >= ' ') {
        if (in.p[i] == '\\' && i + 1 == in.n)
            c->escaped = true;
        i += in.p[i] == '\\' && !c->escaped ? 2 : 1;
    }
    buf_put(to, in.p + at, i - at);
    return i;
}

/**
 * Read on in the value of a member that goes.
 * @param c (Cut*)
 * @param in (Str)
 * @param i (size_t)
 * @return (size_t) where to go on
 */
static size_t skip_on(Cut* c, Str in, size_t i) {
    while (i < in.n) {
        if (c->quoted) {
            i = string_on(c, in, i, &c->skipped);
            if (i == in.n)
                break;
            c->quoted = false;
            if (in.p[i] != '"') {
                give_up(c);
                return i;
            }
            buf_putc(&c->skipped, in.p[i++]);
            continue;
        }
        const char ch = in.p[i];
        if (!c->skip_depth && (ch == ',' || ch == '}' || ch == ']')) {
            c->skipping = false;
            return i;
        }
        if (ch == '"')
            c->quoted = true;
        else if (ch == '{' || ch == '[')
            c->skip_depth++;
        else if (ch == '}' || ch == ']')
            c->skip_depth--;
        else if (ch != ',' && ch != ':' && !is_bare(ch)) {
            give_up(c);
            return i;
        }
        buf_putc(&c->skipped, ch);
        i++;
    }
    if (c->skipped.n > GONE_KEPT)
        give_up(c);
    return i;
}

/**
 * Read JSON.
 * @param c (Cut*)
 * @param in (Str)
 * @return (Str) what is behind it
 */
static Str json_on(Cut* c, Str in) {
    size_t i = 0;
    while (i < in.n && c->mode == CUT_JSON) {
        if (c->skipping)
            i = skip_on(c, in, i);
        else if (c->quoted) {
            i = string_on(c, in, i, &c->out);
            if (i == in.n)
                break;
            c->quoted = false;
            if (in.p[i] != '"') {
                give_up(c);
                break;
            }
            if (c->naming)
                c->key_end = c->out.n;
            buf_putc(&c->out, in.p[i++]);
        } else
            bare_one(c, in.p[i++]);
    }
    return str_sub(in, i, in.n);
}

/**
 * Look for the value behind the name of a variable: name = {, or window["name"] = {.
 * @param t (Str) what follows the name
 * @param at (size_t*) where it begins
 * @return (int) 1 it is there, 0 it is not, -1 more has to come
 */
static int value_behind(Str t, size_t* at) {
    bool set = false;
    for (size_t i = 0; i < GAP_MAX; i++) {
        if (i == t.n)
            return -1;
        if (t.p[i] == '{') {
            *at = i;
            return set;
        }
        if (!t.p[i] || !strchr(" \t\r\n\"']=", t.p[i]) || (set && t.p[i] == '='))
            return 0;
        set |= t.p[i] == '=';
    }
    return 0;
}

/**
 * Return how much of the end of a text could be the beginning of a name.
 * @param t (Str)
 * @param name (Str)
 * @return (size_t)
 */
static size_t begun(Str t, Str name) {
    for (size_t n = MIN(name.n - 1, t.n); n; n--)
        if (str_ends(t, str_sub(name, 0, n)))
            return n;
    return 0;
}

/**
 * Look for a variable whose value is to be looked through.
 * @param c (Cut*)
 * @param in (Str)
 * @return (Str) what begins with its value, or nothing
 */
static Str seek_on(Cut* c, Str in) {
    buf_puts(&c->out, in);
    while (c->objects < OBJECTS) {
        const Str t  = str_sub(buf_str(&c->out), c->seek, c->out.n);
        size_t first = t.n, part = 0, at = 0;
        int which = -1;
        for (int i = 0; i < c->nvars; i++) {
            const ptrdiff_t found = str_find(t, c->vars[i]);
            part                  = MAX(part, begun(t, c->vars[i]));
            if (found >= 0 && (size_t)found < first) {
                first = (size_t)found;
                which = i;
            }
        }
        if (which < 0) {
            c->seek = c->out.n - part;
            return (Str){0};
        }
        const size_t behind = first + c->vars[which].n;
        const int is        = value_behind(str_sub(t, behind, t.n), &at);
        if (is < 0) {
            c->seek += first;
            return (Str){0};
        }
        c->objects++;
        c->seek += behind;
        if (is) {
            const size_t rest = t.n - behind - at;
            c->out.n -= rest;
            c->mode  = CUT_JSON;
            c->depth = c->list_level = c->parent_level = 0;
            c->naming = c->quoted = c->escaped = false;
            c->is                              = KEY_OTHER;
            return str_sub(in, in.n - rest, in.n);
        }
    }
    c->mode = CUT_PASS;
    return (Str){0};
}

/**
 * Find out from its first character whether an answer is a document or JSON, which may have )]}' in
 * front. Anything else passes: in a binary form the lengths would not be right any more.
 * @param c (Cut*)
 * @param in (Str)
 * @return (Str) what is behind the space in front
 */
static Str start_on(Cut* c, Str in) {
    size_t i = 0;
    while (i < in.n && str_find_ch(S(" \t\r\n\xef\xbb\xbf"), in.p[i]) >= 0)
        i++;
    buf_put(&c->out, in.p, i);
    if (i < in.n) {
        c->document = in.p[i] == '<';
        c->mode     = c->document                           ? CUT_SEEK
                      : str_find_ch(S("{[)"), in.p[i]) >= 0 ? CUT_JSON
                                                            : CUT_PASS;
        c->seek     = c->out.n;
    }
    return str_sub(in, i, in.n);
}

/**
 * Stop keeping back what has become too long.
 * @param c (Cut*)
 * @return (void)
 */
static void let_go(Cut* c) {
    if (c->mode != CUT_JSON)
        return;
    if (c->list_level && c->out.n - c->entry > ENTRY_KEPT) {
        c->levels[c->list_level] |= L_FILLED;
        c->list_level = 0;
    }
    if (c->naming && c->out.n - c->member > NAME_KEPT)
        give_up(c);
}

/**
 * Give back what no rule can be about any more.
 * @param c (Cut*)
 * @param end (bool) all of it
 * @param out (Buf*)
 * @return (void)
 */
static void give_back(Cut* c, bool end, Buf* out) {
    size_t n = c->out.n;
    if (c->mode == CUT_SEEK && !end)
        n = c->seek;
    if (c->mode == CUT_JSON && !end) {
        n = c->naming ? c->member : n;
        n = c->list_level ? MIN(n, c->entry) : n;
    }
    if (!n)
        return;
    buf_put(out, c->out.p, n);
    memmove(c->out.p, c->out.p + n, c->out.n - n);
    c->out.n -= n;
    size_t* const places[] = {&c->seek, &c->member, &c->key, &c->key_end, &c->entry};
    for (size_t i = 0; i < ARRAY_LEN(places); i++)
        *places[i] -= MIN(*places[i], n);
}

/**
 * Read a piece of an answer.
 * @param c (Cut*)
 * @param in (Str)
 * @param end (bool) it is the last
 * @param out (Buf*) gets what is certain to stay
 * @return (void)
 */
void cut_put(Cut* c, Str in, bool end, Buf* out) {
    while (in.n)
        switch (c->mode) {
        case CUT_START:
            in = start_on(c, in);
            break;
        case CUT_SEEK:
            in = seek_on(c, in);
            break;
        case CUT_JSON:
            in = json_on(c, in);
            break;
        case CUT_PASS:
            buf_puts(&c->out, in);
            in.n = 0;
            break;
        }
    if (end && c->skipping)
        give_up(c);
    let_go(c);
    give_back(c, end, out);
}
