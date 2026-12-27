#include "selector_impl.h"

enum { MAX_NEST = 32, MAX_COMPOUNDS = 1024, MAX_RULE_DEPTH = 1024 };

typedef enum {
    TK_EOF,
    TK_WS,
    TK_IDENT,
    TK_FUNC,
    TK_HASH_ID,
    TK_HASH,
    TK_STR,
    TK_NUM,
    TK_DIM,
    TK_PCT,
    TK_URL,
    TK_AT,
    TK_BAD,
    TK_CDO,
    TK_CDC,
    TK_DELIM
} Tk;

typedef struct Tok {
    u8 t;
    char c;
    bool is_int, has_sign;
    i32 num;
    Str s;
    size_t start;
} Tok;

typedef enum { MODE_NORMAL, MODE_PART, MODE_SLOTTED, MODE_PSEUDO } Mode;

typedef struct Parser {
    u8 cur_mode;
    Str src;
    size_t pos;
    Tok t;
    Arena* a;
    const SelNamespaces* ns;
    char unclosed;
    bool dangling;
    bool strict, nesting_seen, compound_only, no_has;
    u8 pseudo;
    int depth;
} Parser;

/**
 * Report whether a byte can start an identifier; NUL counts, as it reads as U+FFFD.
 * @param c (int)
 * @return (bool)
 */
static bool ident_start(int c) { return ch_alpha(c) || c == '_' || c >= 0x80 || c == 0; }

/**
 * Report whether a byte can continue an identifier.
 * @param c (int)
 * @return (bool)
 */
static bool ident_char(int c) { return ident_start(c) || ch_digit(c) || c == '-'; }

/**
 * Report whether a character is a CSS newline.
 * @param c (int)
 * @return (bool)
 */
static bool newline(int c) { return c == '\n' || c == '\r' || c == '\f'; }

/**
 * Byte at i, or -1 at the end. NUL is a real (non-ASCII, U+FFFD) character.
 * @param p (const Parser*)
 * @param i (size_t)
 * @return (int)
 */
static int at(const Parser* p, size_t i) { return i < p->src.n ? (u8)p->src.p[i] : -1; }

/**
 * Report whether an escape starts at offset `i`.
 * @param p (const Parser*)
 * @param i (size_t)
 * @return (bool)
 */
static bool valid_escape(const Parser* p, size_t i) {
    return at(p, i) == '\\' && !newline(at(p, i + 1));
}

/**
 * Report whether an identifier starts at offset `i`.
 * @param p (const Parser*)
 * @param i (size_t)
 * @return (bool)
 */
static bool starts_ident(const Parser* p, size_t i) {
    int c = at(p, i);
    if (c == '-') {
        int d = at(p, i + 1);
        return d == '-' || (d >= 0 && ident_start(d)) || valid_escape(p, i + 1);
    }
    return c == '\\' ? valid_escape(p, i) : c >= 0 && ident_start(c);
}

/**
 * Report whether a number starts at offset `i`.
 * @param p (const Parser*)
 * @param i (size_t)
 * @return (bool)
 */
static bool starts_number(const Parser* p, size_t i) {
    int c = at(p, i);
    if (c == '+' || c == '-')
        c = at(p, ++i);
    return ch_digit(c) || (c == '.' && ch_digit(at(p, i + 1)));
}

/**
 * i is just after the backslash. Returns the index after the escape.
 * @param p (const Parser*)
 * @param i (size_t)
 * @param out (Buf*)
 * @return (size_t)
 */
static size_t read_escape(const Parser* p, size_t i, Buf* out) {
    if (i >= p->src.n) {
        buf_put_cp(out, CP_BAD);
        return i;
    }
    int h = ch_hex(at(p, i));
    if (h < 0) {
        if (!at(p, i))
            buf_put_cp(out, CP_BAD);
        else
            buf_putc(out, p->src.p[i]);
        return i + 1;
    }
    u32 cp = 0;
    int n  = 0;
    for (; n < 6 && (h = ch_hex(at(p, i))) >= 0; n++, i++)
        cp = cp * 16 + (u32)h;
    if (at(p, i) == '\r' && at(p, i + 1) == '\n')
        i += 2;
    else if (ch_ws(at(p, i)))
        i++;
    if (!cp || cp > 0x10FFFF || (cp >= 0xD800 && cp < 0xE000))
        cp = CP_BAD;
    buf_put_cp(out, cp);
    return i;
}

/**
 * Consume an identifier and return it with escapes resolved, valid as long as the arena.
 * @param p (Parser*)
 * @return (Str)
 */
static Str read_ident(Parser* p) {
    size_t i = p->pos;
    while (at(p, i) > 0 && ident_char(at(p, i)))
        i++;
    if (at(p, i) != 0 && !valid_escape(p, i)) {
        Str s  = str_n(p->src.p + p->pos, i - p->pos);
        p->pos = i;
        return s;
    }
    Buf b = {0};
    buf_put(&b, p->src.p + p->pos, i - p->pos);
    for (;;) {
        int c = at(p, i);
        if (c == 0) {
            buf_put_cp(&b, CP_BAD);
            i++;
        } else if (c > 0 && ident_char(c)) {
            buf_putc(&b, (char)c);
            i++;
        } else if (valid_escape(p, i)) {
            if (i + 1 >= p->src.n)
                p->dangling = true;
            i = read_escape(p, i + 1, &b);
        } else
            break;
    }
    p->pos = i;
    Str s  = arena_str(p->a, buf_str(&b));
    buf_free(&b);
    return s;
}

/**
 * Consume a string with quote `q`; false when a newline breaks it.
 * @param p (Parser*)
 * @param q (int)
 * @param out (Str*)
 * @return (bool)
 */
static bool read_string(Parser* p, int q, Str* out) {
    size_t i = p->pos + 1;
    Buf b    = {0};
    bool ok  = true;
    for (;;) {
        int c = at(p, i);
        if (c < 0) {
            p->unclosed = (char)q;
            break;
        }
        if (c == q) {
            i++;
            break;
        }
        if (newline(c)) {
            ok = false;
            break;
        }
        if (c == '\\') {
            int d = at(p, i + 1);
            if (d < 0) {
                i++;
                p->dangling = true;
                p->unclosed = (char)q;
                break;
            } else if (newline(d))
                i += d == '\r' && at(p, i + 2) == '\n' ? 3 : 2;
            else
                i = read_escape(p, i + 1, &b);
        } else {
            if (c)
                buf_putc(&b, (char)c);
            else
                buf_put_cp(&b, CP_BAD);
            i++;
        }
    }
    p->pos = i;
    *out   = arena_str(p->a, buf_str(&b));
    buf_free(&b);
    return ok;
}

/**
 * Consume a number; fractions are only noted, as no selector accepts them.
 * @param p (Parser*)
 * @param t (Tok*)
 * @return (void)
 */
static void read_number(Parser* p, Tok* t) {
    size_t i  = p->pos;
    i64 v     = 0;
    bool neg  = false;
    t->is_int = true;
    if (at(p, i) == '+' || at(p, i) == '-') {
        neg         = at(p, i) == '-';
        t->has_sign = true;
        i++;
    }
    for (; ch_digit(at(p, i)); i++)
        if (v < INT32_MAX)
            v = v * 10 + (at(p, i) - '0');
    if (at(p, i) == '.' && ch_digit(at(p, i + 1))) {
        t->is_int = false;
        for (i++; ch_digit(at(p, i)); i++) {
        }
    }
    if (at(p, i) == 'e' || at(p, i) == 'E') {
        size_t j = i + 1 + (at(p, i + 1) == '+' || at(p, i + 1) == '-');
        if (ch_digit(at(p, j))) {
            t->is_int = false;
            for (i = j; ch_digit(at(p, i)); i++) {
            }
        }
    }
    v      = MIN(v, INT32_MAX);
    t->num = (i32)(neg ? -v : v);
    p->pos = i;
}

/**
 * Consume the rest of an unquoted url(); its content never matters in a selector.
 * @param p (Parser*)
 * @param t (Tok*)
 * @return (void)
 */
static void skip_url(Parser* p, Tok* t) {
    t->t = TK_URL;
    for (int c; (c = at(p, p->pos)) >= 0; p->pos++) {
        if (c == ')') {
            p->pos++;
            return;
        }
        if (c == '\\') {
            if (at(p, p->pos + 1) >= 0)
                p->pos++;
            else
                p->dangling = true;
        } else if (c == '"' || c == '\'' || c == '(')
            t->t = TK_BAD;
    }
    p->unclosed = ')';
}

/**
 * Read the next token into p->t, skipping comments.
 * @param p (Parser*)
 * @return (void)
 */
static void next(Parser* p) {
    Tok t = {0};
    while (at(p, p->pos) == '/' && at(p, p->pos + 1) == '*') {
        ptrdiff_t e = str_find(str_n(p->src.p + p->pos + 2, p->src.n - p->pos - 2), S("*/"));
        if (e < 0)
            p->unclosed = '*';
        p->pos = e < 0 ? p->src.n : p->pos + 4 + (size_t)e;
    }
    t.start = p->pos;
    int c   = at(p, p->pos);
    if (c < 0)
        t.t = TK_EOF;
    else if (ch_ws(c)) {
        t.t = TK_WS;
        while (ch_ws(at(p, p->pos)))
            p->pos++;
    } else if (c == '"' || c == '\'')
        t.t = read_string(p, c, &t.s) ? TK_STR : TK_BAD;
    else if (c == '#' && ((at(p, p->pos + 1) >= 0 && ident_char(at(p, p->pos + 1))) ||
                          valid_escape(p, p->pos + 1))) {
        p->pos++;
        t.t = starts_ident(p, p->pos) ? TK_HASH_ID : TK_HASH;
        t.s = read_ident(p);
    } else if (starts_number(p, p->pos)) {
        read_number(p, &t);
        if (starts_ident(p, p->pos)) {
            t.t = TK_DIM;
            t.s = read_ident(p);
        } else if (at(p, p->pos) == '%') {
            t.t = TK_PCT;
            p->pos++;
        } else
            t.t = TK_NUM;
    } else if (c == '-' && at(p, p->pos + 1) == '-' && at(p, p->pos + 2) == '>') {
        t.t = TK_CDC;
        p->pos += 3;
    } else if (c == '<' && str_starts(str_n(p->src.p + p->pos, p->src.n - p->pos), S("<!--"))) {
        t.t = TK_CDO;
        p->pos += 4;
    } else if (starts_ident(p, p->pos)) {
        t.t = TK_IDENT;
        t.s = read_ident(p);
        if (at(p, p->pos) == '(') {
            p->pos++;
            t.t      = TK_FUNC;
            size_t i = p->pos;
            while (ch_ws(at(p, i)))
                i++;
            if (str_ieq(t.s, S("url")) && at(p, i) != '"' && at(p, i) != '\'')
                skip_url(p, &t);
        }
    } else if (c == '@' && starts_ident(p, p->pos + 1)) {
        p->pos++;
        t.t = TK_AT;
        t.s = read_ident(p);
    } else {
        t.t = TK_DELIM;
        t.c = (char)c;
        p->pos++;
    }
    p->t = t;
}

/**
 * Report whether the current token is this delimiter.
 * @param p (const Parser*)
 * @param c (char)
 * @return (bool)
 */
static bool is(const Parser* p, char c) { return p->t.t == TK_DELIM && p->t.c == c; }

/**
 * Skip whitespace tokens.
 * @param p (Parser*)
 * @return (void)
 */
static void skip_ws(Parser* p) {
    while (p->t.t == TK_WS)
        next(p);
}

/**
 * Report whether the current token ends a selector list.
 * @param p (const Parser*)
 * @return (bool)
 */
static bool at_end(const Parser* p) { return p->t.t == TK_EOF || is(p, ')'); }

/**
 * Ends a function: whitespace, then ")" or the end of input.
 * @param p (Parser*)
 * @return (bool)
 */
static bool close_paren(Parser* p) {
    skip_ws(p);
    if (is(p, ')')) {
        next(p);
        return true;
    }
    return p->t.t == TK_EOF;
}

enum { F_FN = 1, F_TREE = 2, F_USER = 4, F_HOST = 8 };

static const struct {
    const char* name;
    u8 pc, flags;
} pseudo_classes[] = {
    {"root", PC_ROOT, F_TREE},
    {"empty", PC_EMPTY, F_TREE},
    {"scope", PC_SCOPE, F_TREE},
    {"first-child", PC_FIRST_CHILD, F_TREE},
    {"last-child", PC_LAST_CHILD, F_TREE},
    {"only-child", PC_ONLY_CHILD, F_TREE},
    {"first-of-type", PC_FIRST_OF_TYPE, F_TREE},
    {"last-of-type", PC_LAST_OF_TYPE, F_TREE},
    {"only-of-type", PC_ONLY_OF_TYPE, F_TREE},
    {"nth-child", PC_NTH_CHILD, F_TREE | F_FN},
    {"nth-last-child", PC_NTH_LAST_CHILD, F_TREE | F_FN},
    {"nth-of-type", PC_NTH_OF_TYPE, F_TREE | F_FN},
    {"nth-last-of-type", PC_NTH_LAST_OF_TYPE, F_TREE | F_FN},
    {"is", PC_IS, F_FN | F_USER},
    {"where", PC_WHERE, F_FN | F_USER},
    {"not", PC_NOT, F_FN | F_USER},
    {"-webkit-any", PC_IS, F_FN | F_USER},
    {"has", PC_HAS, F_FN | F_TREE},
    {"host", PC_HOST, F_HOST | F_TREE},
    {"host", PC_HOST_FN, F_HOST | F_TREE | F_FN},
    {"host-context", PC_HOST_CONTEXT, F_HOST | F_TREE | F_FN},
    {"has-slotted", PC_HAS_SLOTTED, F_TREE},
    {"has-slotted", PC_HAS_SLOTTED_FN, F_TREE | F_FN},
    {"lang", PC_LANG, F_FN},
    {"dir", PC_DIR, F_FN},
    {"heading", PC_HEADING, 0},
    {"heading", PC_HEADING_FN, F_FN},
    {"state", PC_STATE, F_FN},
    {"defined", PC_DEFINED, 0},
    {"link", PC_LINK, 0},
    {"any-link", PC_ANY_LINK, 0},
    {"-webkit-any-link", PC_ANY_LINK, 0},
    {"visited", PC_VISITED, 0},
    {"hover", PC_HOVER, F_USER},
    {"active", PC_ACTIVE, F_USER},
    {"focus", PC_FOCUS, F_USER},
    {"focus-visible", PC_FOCUS_VISIBLE, F_USER},
    {"focus-within", PC_FOCUS_WITHIN, F_USER},
    {"target", PC_TARGET, 0},
    {"fullscreen", PC_FULLSCREEN, 0},
    {"-webkit-full-screen", PC_FULLSCREEN, 0},
    {"modal", PC_MODAL, 0},
    {"popover-open", PC_POPOVER_OPEN, 0},
    {"autofill", PC_AUTOFILL, 0},
    {"-webkit-autofill", PC_AUTOFILL, 0},
    {"open", PC_OPEN, 0},
    {"enabled", PC_ENABLED, 0},
    {"disabled", PC_DISABLED, 0},
    {"read-only", PC_READ_ONLY, 0},
    {"read-write", PC_READ_WRITE, 0},
    {"placeholder-shown", PC_PLACEHOLDER_SHOWN, 0},
    {"default", PC_DEFAULT, 0},
    {"checked", PC_CHECKED, 0},
    {"indeterminate", PC_INDETERMINATE, 0},
    {"valid", PC_VALID, 0},
    {"invalid", PC_INVALID, 0},
    {"in-range", PC_IN_RANGE, 0},
    {"out-of-range", PC_OUT_OF_RANGE, 0},
    {"required", PC_REQUIRED, 0},
    {"optional", PC_OPTIONAL, 0},
    {"user-valid", PC_USER_VALID, 0},
    {"user-invalid", PC_USER_INVALID, 0},
    {"playing", PC_PLAYING, 0},
    {"paused", PC_PAUSED, 0},
    {"seeking", PC_SEEKING, 0},
    {"buffering", PC_BUFFERING, 0},
    {"stalled", PC_STALLED, 0},
    {"muted", PC_MUTED, 0},
    {"volume-locked", PC_VOLUME_LOCKED, 0},
    {"past", PC_NEVER, 0},
    {"future", PC_NEVER, 0},
    {"current", PC_CURRENT, 0},
    {"picture-in-picture", PC_NEVER, 0},
    {"xr-overlay", PC_NEVER, 0},
    {"active-view-transition", PC_TRANSITION, 0},
    {"active-view-transition-type", PC_TRANSITION_TYPE, F_FN},
};

static const char* const scrollbar_states[] = {
    "horizontal",    "vertical",      "decrement", "increment",      "start",          "end",
    "double-button", "single-button", "no-button", "corner-present", "window-inactive"};

typedef enum { PA_NONE, PA_NAME, PA_VT, PA_SELECT, PA_DIR } PeArg;

typedef enum { PS_NONE, PS_USER, PS_SCROLLBAR, PS_CURRENT, PS_ONLY_CHILD, PS_BUTTON } PeStates;

enum { PF_TREE = 1, PF_RENDERED = 2, PF_LEGACY = 4 };

static const struct {
    const char* name;
    u8 id, arg, states, flags;
} pseudo_elements[] = {
    {"before", SPE_BEFORE, 0, PS_USER, PF_TREE | PF_RENDERED | PF_LEGACY},
    {"after", SPE_AFTER, 0, PS_USER, PF_TREE | PF_RENDERED | PF_LEGACY},
    {"marker", SPE_MARKER, 0, PS_USER, PF_TREE | PF_RENDERED},
    {"backdrop", SPE_BACKDROP, 0, PS_USER, PF_TREE | PF_RENDERED},
    {"first-line", SPE_FIRST_LINE, 0, PS_USER, PF_RENDERED | PF_LEGACY},
    {"first-letter", SPE_FIRST_LETTER, 0, PS_USER, PF_RENDERED | PF_LEGACY},
    {"placeholder", SPE_PLACEHOLDER, 0, PS_USER, PF_TREE | PF_RENDERED},
    {"-webkit-input-placeholder", SPE_PLACEHOLDER, 0, PS_USER, PF_TREE | PF_RENDERED},
    {"selection", SPE_SELECTION, 0, PS_NONE, PF_RENDERED},
    {"file-selector-button", SPE_FILE_BUTTON, 0, PS_USER, PF_TREE | PF_RENDERED},
    {"-webkit-file-upload-button", SPE_FILE_BUTTON, 0, PS_USER, PF_TREE | PF_RENDERED},
    {"-webkit-scrollbar", SPE_SCROLLBAR, 0, PS_SCROLLBAR, PF_RENDERED},
    {"-webkit-scrollbar-thumb", SPE_SCROLLBAR_THUMB, 0, PS_SCROLLBAR, PF_RENDERED},
    {"-webkit-scrollbar-track", SPE_SCROLLBAR_TRACK, 0, PS_SCROLLBAR, PF_RENDERED},
    {"-webkit-scrollbar-track-piece", SPE_SCROLLBAR_TRACK_PIECE, 0, PS_SCROLLBAR, 0},
    {"-webkit-scrollbar-button", SPE_SCROLLBAR_BUTTON, 0, PS_SCROLLBAR, 0},
    {"-webkit-scrollbar-corner", SPE_SCROLLBAR_CORNER, 0, PS_SCROLLBAR, 0},
    {"-webkit-slider-runnable-track", SPE_SLIDER_TRACK, 0, PS_USER, PF_RENDERED},
    {"-webkit-slider-thumb", SPE_SLIDER_THUMB, 0, PS_USER, PF_RENDERED},
    {"-webkit-resizer", SPE_RESIZER, 0, PS_SCROLLBAR, 0},
    {"target-text", SPE_TARGET_TEXT, 0, PS_NONE, 0},
    {"spelling-error", SPE_SPELLING_ERROR, 0, PS_NONE, 0},
    {"grammar-error", SPE_GRAMMAR_ERROR, 0, PS_NONE, 0},
    {"search-text", SPE_SEARCH_TEXT, 0, PS_CURRENT, 0},
    {"highlight", SPE_HIGHLIGHT, PA_NAME, PS_NONE, PF_RENDERED},
    {"cue", SPE_CUE, 0, PS_NONE, 0},
    {"details-content", SPE_DETAILS_CONTENT, 0, PS_USER, PF_TREE},
    {"view-transition", SPE_VIEW_TRANSITION, 0, PS_NONE, PF_RENDERED},
    {"view-transition-group", SPE_VT_GROUP, PA_VT, PS_ONLY_CHILD, PF_RENDERED},
    {"view-transition-image-pair", SPE_VT_IMAGE_PAIR, PA_VT, PS_ONLY_CHILD, PF_RENDERED},
    {"view-transition-old", SPE_VT_OLD, PA_VT, PS_ONLY_CHILD, PF_RENDERED},
    {"view-transition-new", SPE_VT_NEW, PA_VT, PS_ONLY_CHILD, PF_RENDERED},
    {"picker", SPE_PICKER, PA_SELECT, PS_USER, PF_TREE},
    {"picker-icon", SPE_PICKER_ICON, 0, PS_USER, PF_TREE},
    {"checkmark", SPE_CHECKMARK, 0, PS_USER, PF_TREE},
    {"column", SPE_COLUMN, 0, PS_NONE, PF_TREE},
    {"scroll-marker", SPE_SCROLL_MARKER, 0, PS_USER, PF_TREE},
    {"scroll-marker-group", SPE_SCROLL_MARKER_GROUP, 0, PS_USER, PF_TREE},
    {"scroll-button", SPE_SCROLL_BUTTON, PA_DIR, PS_BUTTON, PF_TREE},
};

/**
 * Return the name of a pseudo-class without the colon, or an empty string.
 * @param pc (u8)
 * @return (const char*)
 */
const char* sel_state_name(u8 pc) {
    for (size_t i = 0; i < ARRAY_LEN(pseudo_classes); i++)
        if (pseudo_classes[i].pc == pc)
            return pseudo_classes[i].name;
    return "";
}

/**
 * Return the index of a pseudo-element in the table, or -1.
 * @param id (u8)
 * @return (int)
 */
static int pe_index(u8 id) {
    for (size_t i = 0; i < ARRAY_LEN(pseudo_elements); i++)
        if (pseudo_elements[i].id == id)
            return (int)i;
    return -1;
}

/**
 * Return the name of a pseudo-element without colons, or an empty string.
 * @param id (u8)
 * @return (const char*)
 */
const char* sel_pe_name(u8 id) {
    int i = pe_index(id);
    return i < 0 ? "" : pseudo_elements[i].name;
}

/**
 * Report whether pseudo-element `inner` may follow `outer`, as in ::before::marker.
 * @param outer (u8)
 * @param inner (u8)
 * @return (bool)
 */
static bool pe_can_follow(u8 outer, u8 inner) {
    switch (outer) {
    case SPE_BEFORE:
    case SPE_AFTER:
        return inner == SPE_MARKER || inner == SPE_COLUMN;
    case SPE_COLUMN:
        return inner == SPE_SCROLL_MARKER;
    case SPE_DETAILS_CONTENT:
    case SPE_PICKER: {
        int i = pe_index(inner);
        return i >= 0 && pseudo_elements[i].flags & PF_TREE;
    }
    default:
        return false;
    }
}

typedef VEC(SelSimple) SimpleVec;

typedef struct Comp {
    SimpleVec v;
    u8 comb;
    bool implied;
} Comp;

typedef struct ListOpts {
    bool forgiving, relative, no_ns_subject;
    u8 nesting;
} ListOpts;

static bool parse_list(Parser* p, SelList* out, ListOpts o);

/**
 * Copy a string into the selector's arena.
 * @param p (Parser*)
 * @param s (Str)
 * @return (Str)
 */
static Str take(Parser* p, Str s) { return arena_str(p->a, s); }

/**
 * Find the URI of a namespace prefix; false when it is not declared.
 * @param p (const Parser*)
 * @param prefix (Atom)
 * @param uri (Atom*)
 * @return (bool)
 */
static bool lookup_ns(const Parser* p, Atom prefix, Atom* uri) {
    for (int i = p->ns ? p->ns->n - 1 : -1; i >= 0; i--)
        if (p->ns->prefix[i] == prefix) {
            *uri = p->ns->uri[i];
            return true;
        }
    return false;
}

/**
 * Restrict a simple selector to a namespace; URI 0 means no namespace.
 * @param s (SelSimple*)
 * @param uri (Atom)
 * @return (void)
 */
static void set_ns(SelSimple* s, Atom uri) {
    s->nsm = uri ? NSM_URI : NSM_NULL;
    s->uri = uri;
}

/**
 * [ns|]name or [ns|]* . On a mismatch nothing is consumed. Returns 0 absent, 1 ok, -1 error.
 * @param p (Parser*)
 * @param s (SelSimple*)
 * @param attr (bool)
 * @return (int)
 */
static int parse_qname(Parser* p, SelSimple* s, bool attr) {
    Parser save = *p;
    bool star = is(p, '*'), ident = p->t.t == TK_IDENT, bar = is(p, '|');
    if (!star && !ident && !bar)
        return 0;
    Str first = p->t.s;
    if (!bar)
        next(p);
    if (is(p, '|')) {
        Parser at_bar = *p;
        next(p);
        bool star2 = is(p, '*') && !attr;
        if (star2 || p->t.t == TK_IDENT) {
            if (bar)
                s->nsm = NSM_NULL, s->prefix = ATOM("");
            else if (star)
                s->nsm = NSM_ANY, s->any_prefix = attr || (p->ns && p->ns->has_default);
            else {
                Atom uri;
                s->prefix = atom(first);
                if (!lookup_ns(p, s->prefix, &uri))
                    return -1;
                set_ns(s, uri);
                if (!attr && p->ns->has_default && uri == p->ns->default_uri)
                    s->prefix = 0;
            }
            if (star2)
                s->type = SS_ANY;
            else {
                s->type = attr ? SS_ATTR : SS_TAG;
                s->name = atom(p->t.s);
                s->low  = sel_lower(s->name);
            }
            next(p);
            return 1;
        }
        if (bar) {
            *p = save;
            return -1;
        }
        *p = at_bar;
    }
    if (star) {
        if (attr)
            return -1;
        s->type = SS_ANY;
    } else {
        s->type = attr ? SS_ATTR : SS_TAG;
        s->name = atom(first);
        s->low  = sel_lower(s->name);
    }
    if (attr)
        s->nsm = NSM_NULL;
    else if (p->ns && p->ns->has_default)
        set_ns(s, p->ns->default_uri);
    else
        s->nsm = NSM_ANY;
    return 1;
}

/**
 * HTML "selectors: attributes whose values are matched ASCII case-insensitively".
 * @param low (Atom)
 * @return (bool)
 */
bool sel_folds_value(Atom low) {
    static const char* const names[] = {
        "accept",     "accept-charset", "align",     "alink",    "axis",     "bgcolor", "charset",
        "checked",    "clear",          "codetype",  "color",    "compact",  "declare", "defer",
        "dir",        "direction",      "disabled",  "enctype",  "face",     "frame",   "hreflang",
        "http-equiv", "lang",           "language",  "link",     "media",    "method",  "multiple",
        "nohref",     "noresize",       "noshade",   "nowrap",   "readonly", "rel",     "rev",
        "rules",      "scope",          "scrolling", "selected", "shape",    "target",  "text",
        "type",       "valign",         "valuetype", "vlink"};
    Str s = atom_str(low);
    for (size_t i = 0; i < ARRAY_LEN(names); i++)
        if (str_eq(s, str_c(names[i])))
            return true;
    return false;
}

/**
 * Parse an attribute selector after its opening bracket; false when it is invalid.
 * @param p (Parser*)
 * @param s (SelSimple*)
 * @return (bool)
 */
static bool parse_attr(Parser* p, SelSimple* s) {
    skip_ws(p);
    if (parse_qname(p, s, true) != 1)
        return false;
    s->fold = s->nsm == NSM_NULL && sel_folds_value(s->low);
    skip_ws(p);
    if (is(p, ']')) {
        next(p);
        return true;
    }
    if (p->t.t == TK_EOF)
        return true;
    if (is(p, '='))
        s->op = OP_EQ;
    else {
        static const char ops[] = "~|^$*";
        const char* o           = p->t.t == TK_DELIM && p->t.c ? strchr(ops, p->t.c) : NULL;
        if (!o || at(p, p->pos) != '=')
            return false;
        s->op = (u8)(OP_WORD + (o - ops));
        next(p);
    }
    next(p);
    skip_ws(p);
    if (p->t.t != TK_IDENT && p->t.t != TK_STR)
        return false;
    s->val = take(p, p->t.s);
    next(p);
    skip_ws(p);
    if (p->t.t == TK_IDENT) {
        if (str_ieq(p->t.s, S("i")))
            s->flag = 'i';
        else if (str_ieq(p->t.s, S("s")))
            s->flag = 's';
        else
            return false;
        next(p);
        skip_ws(p);
    }
    if (is(p, ']')) {
        next(p);
        return true;
    }
    return p->t.t == TK_EOF;
}

/**
 * Parse a string of digits only, clamped to INT32_MAX; false when it is anything else.
 * @param s (Str)
 * @param out (i32*)
 * @return (bool)
 */
static bool parse_digits(Str s, i32* out) {
    i64 v = 0;
    if (!s.n)
        return false;
    for (size_t i = 0; i < s.n; i++) {
        if (!ch_digit(s.p[i]))
            return false;
        if (v < INT32_MAX)
            v = v * 10 + (s.p[i] - '0');
    }
    *out = (i32)MIN(v, INT32_MAX);
    return true;
}

/**
 * Parse the An+B notation (css-syntax-3); false when it is invalid.
 * @param p (Parser*)
 * @param a (i32*)
 * @param b (i32*)
 * @return (bool)
 */
static bool parse_anb(Parser* p, i32* a, i32* b) {
    Str u;
    i32 v;
    skip_ws(p);
    if (p->t.t == TK_NUM && p->t.is_int) {
        *a = 0;
        *b = p->t.num;
        next(p);
        return true;
    }
    if (is(p, '+')) {
        next(p);
        if (p->t.t != TK_IDENT || p->t.s.p[0] == '-')
            return false;
        u  = p->t.s;
        *a = 1;
    } else if (p->t.t == TK_DIM && p->t.is_int) {
        u  = p->t.s;
        *a = p->t.num;
    } else if (p->t.t == TK_IDENT) {
        u        = p->t.s;
        bool odd = str_ieq(u, S("odd"));
        if (odd || str_ieq(u, S("even"))) {
            *a = 2;
            *b = odd;
            next(p);
            return true;
        }
        *a = 1;
        if (u.n && u.p[0] == '-') {
            *a = -1;
            u  = str_sub(u, 1, u.n);
        }
    } else
        return false;
    if (!u.n || ch_lower(u.p[0]) != 'n')
        return false;
    u = str_sub(u, 1, u.n);
    next(p);
    *b = 0;
    if (str_eq(u, S("-"))) {
        skip_ws(p);
        if (p->t.t != TK_NUM || !p->t.is_int || p->t.has_sign)
            return false;
        *b = -p->t.num;
        next(p);
        return true;
    }
    if (u.n) {
        if (u.p[0] != '-' || !parse_digits(str_sub(u, 1, u.n), &v))
            return false;
        *b = -v;
        return true;
    }
    skip_ws(p);
    if (p->t.t == TK_NUM && p->t.is_int && p->t.has_sign) {
        *b = p->t.num;
        next(p);
    } else if (is(p, '+') || is(p, '-')) {
        bool neg = is(p, '-');
        next(p);
        skip_ws(p);
        if (p->t.t != TK_NUM || !p->t.is_int || p->t.has_sign)
            return false;
        *b = neg ? -p->t.num : p->t.num;
        next(p);
    }
    return true;
}

/**
 * Parse the selector list of a function up to its closing parenthesis.
 * @param p (Parser*)
 * @param out (SelList*)
 * @param o (ListOpts)
 * @return (bool)
 */
static bool nested_list(Parser* p, SelList* out, ListOpts o) {
    if (++p->depth > MAX_NEST)
        return false;
    bool ok = parse_list(p, out, o) && close_paren(p);
    p->depth--;
    return ok;
}

/**
 * Append an argument to a functional pseudo-class.
 * @param p (Parser*)
 * @param s (SelSimple*)
 * @param a (Atom)
 * @param str (bool)
 * @return (void)
 */
static void add_arg(Parser* p, SelSimple* s, Atom a, bool str) {
    if ((s->nargs & (s->nargs - 1)) == 0) {
        int cap  = s->nargs ? s->nargs * 2 : 1;
        Atom* na = arena_array(p->a, Atom, cap);
        bool* ns = arena_array(p->a, bool, cap);
        if (s->nargs) {
            memcpy(na, s->args, sizeof(*na) * (size_t)s->nargs);
            memcpy(ns, s->arg_is_str, sizeof(*ns) * (size_t)s->nargs);
        }
        s->args       = na;
        s->arg_is_str = ns;
    }
    s->args[s->nargs]         = a;
    s->arg_is_str[s->nargs++] = str;
}

/**
 * Parse the An+B argument of an nth pseudo-class, and `of` with its list for the child ones.
 * @param p (Parser*)
 * @param s (SelSimple*)
 * @return (bool)
 */
static bool parse_nth_args(Parser* p, SelSimple* s) {
    if (!parse_anb(p, &s->a, &s->b))
        return false;
    skip_ws(p);
    if (p->t.t != TK_IDENT || !str_ieq(p->t.s, S("of")) ||
        (s->pc != PC_NTH_CHILD && s->pc != PC_NTH_LAST_CHILD))
        return close_paren(p);
    next(p);
    s->has_of = true;
    return nested_list(p, &s->list, (ListOpts){0});
}

/**
 * Parse identifiers with commas between them, for :lang() also strings, into the arguments of s.
 * @param p (Parser*)
 * @param s (SelSimple*)
 * @return (bool)
 */
static bool parse_name_args(Parser* p, SelSimple* s) {
    for (;;) {
        skip_ws(p);
        if (p->t.t != TK_IDENT && !(p->t.t == TK_STR && s->pc == PC_LANG))
            return false;
        add_arg(p, s, atom(p->t.s), p->t.t == TK_STR);
        next(p);
        skip_ws(p);
        if (!is(p, ','))
            return close_paren(p);
        next(p);
    }
}

/**
 * Parse integers with commas between them into the levels of :heading().
 * @param p (Parser*)
 * @param s (SelSimple*)
 * @return (bool)
 */
static bool parse_level_args(Parser* p, SelSimple* s) {
    VEC(i32) v = {0};
    bool ok;
    for (ok = true; ok; next(p)) {
        skip_ws(p);
        if (p->t.t != TK_NUM || !p->t.is_int) {
            ok = false;
            break;
        }
        vec_push(&v, p->t.num);
        next(p);
        skip_ws(p);
        if (!is(p, ','))
            break;
    }
    s->nargs = (int)v.n;
    s->ints  = arena_array(p->a, i32, v.n);
    if (v.n)
        memcpy(s->ints, v.p, v.n * sizeof(i32));
    vec_free(&v);
    return ok && close_paren(p);
}

/**
 * Test that no selector of a list looks at a parent, which a slotted node does not have.
 * @param l (const SelList*)
 * @return (bool)
 */
static bool siblings_only(const SelList* l) {
    for (int i = 0; i < l->n; i++)
        for (int j = 0; j < l->v[i].ncomp; j++)
            if (l->v[i].comp[j].comb == COMB_DESC || l->v[i].comp[j].comb == COMB_CHILD)
                return false;
    return true;
}

/**
 * Parse the argument of a functional pseudo-class; the "name(" token is current.
 * @param p (Parser*)
 * @param s (SelSimple*)
 * @return (bool)
 */
static bool parse_pc_args(Parser* p, SelSimple* s) {
    Parser outer = *p;
    bool ok;
    next(p);
    skip_ws(p);
    switch (s->pc) {
    case PC_IS:
    case PC_WHERE:
        ok = nested_list(p, &s->list, (ListOpts){.forgiving = !p->strict, .no_ns_subject = true});
        break;
    case PC_NOT:
        ok = nested_list(p, &s->list, (ListOpts){.no_ns_subject = true});
        break;
    case PC_HAS:
        if (p->no_has)
            return false;
        p->no_has        = true;
        p->compound_only = false;
        ok               = nested_list(p, &s->list, (ListOpts){.relative = true});
        break;
    case PC_HOST_FN:
    case PC_HOST_CONTEXT:
    case PC_HAS_SLOTTED_FN:
        if (s->pc != PC_HAS_SLOTTED_FN)
            p->compound_only = true;
        ok = nested_list(p, &s->list, (ListOpts){0}) &&
             (s->pc == PC_HAS_SLOTTED_FN ? siblings_only(&s->list) : s->list.n == 1);
        break;
    case PC_NTH_CHILD:
    case PC_NTH_LAST_CHILD:
    case PC_NTH_OF_TYPE:
    case PC_NTH_LAST_OF_TYPE:
        ok = parse_nth_args(p, s);
        break;
    case PC_LANG:
    case PC_NEVER:
    case PC_TRANSITION_TYPE:
        ok = parse_name_args(p, s);
        break;
    case PC_DIR:
    case PC_STATE:
        if (p->t.t != TK_IDENT)
            return false;
        add_arg(p, s, s->pc == PC_DIR ? atom_lower(p->t.s) : atom(p->t.s), false);
        next(p);
        ok = close_paren(p);
        break;
    case PC_HEADING_FN:
        ok = parse_level_args(p, s);
        break;
    default:
        return false;
    }
    p->no_has        = outer.no_has;
    p->compound_only = outer.compound_only;
    return ok;
}

/**
 * Report whether a pseudo-class may be used here, such as after a pseudo-element.
 * @param p (const Parser*)
 * @param mode (u8)
 * @param pc (u8)
 * @param flags (u8)
 * @return (bool)
 */
static bool pc_allowed(const Parser* p, u8 mode, u8 pc, u8 flags) {
    if (mode == MODE_NORMAL)
        return pc != PC_CURRENT || !p->strict;
    if (mode == MODE_PART)
        return !(flags & F_TREE);
    if (pc == PC_IS || pc == PC_WHERE)
        return true;
    if (mode == MODE_SLOTTED)
        return false;
    if (p->pseudo == SPE_WEBKIT_UNKNOWN)
        return flags & F_USER;
    int i = pe_index(p->pseudo);
    switch (i < 0 ? PS_NONE : pseudo_elements[i].states) {
    case PS_USER:
        return flags & F_USER;
    case PS_BUTTON:
    case PS_SCROLLBAR:
        return flags & F_USER || pc == PC_ENABLED || pc == PC_DISABLED;
    case PS_CURRENT:
        return pc == PC_CURRENT || pc == PC_NOT;
    case PS_ONLY_CHILD:
        return pc == PC_ONLY_CHILD;
    default:
        return false;
    }
}

static _Atomic bool asks_transition;

/**
 * Report whether any selector so far asked for an active view transition.
 * @return (bool)
 */
bool sel_asks_transition(void) { return asks_transition; }

/**
 * ":" is consumed; the current token is the name.
 * @param p (Parser*)
 * @param s (SelSimple*)
 * @param mode (u8)
 * @return (bool)
 */
static bool parse_pseudo_class(Parser* p, SelSimple* s, u8 mode) {
    bool fn = p->t.t == TK_FUNC;
    if (!fn && p->t.t != TK_IDENT)
        return false;
    s->type = SS_PSEUDO;
    for (size_t i = 0; i < ARRAY_LEN(pseudo_classes); i++) {
        if (!!(pseudo_classes[i].flags & F_FN) != fn ||
            !str_ieq(p->t.s, str_c(pseudo_classes[i].name)))
            continue;
        s->pc   = pseudo_classes[i].pc;
        s->name = s->low = atom(str_c(pseudo_classes[i].name));
        if (s->pc == PC_TRANSITION || s->pc == PC_TRANSITION_TYPE)
            asks_transition = true;
        if (!pc_allowed(p, mode, s->pc, pseudo_classes[i].flags))
            return false;
        if (!fn) {
            next(p);
            return true;
        }
        u8 saved    = p->cur_mode;
        p->cur_mode = mode;
        bool ok     = parse_pc_args(p, s);
        p->cur_mode = saved;
        return ok;
    }
    int pi = mode == MODE_PSEUDO && !fn ? pe_index(p->pseudo) : -1;
    if (pi >= 0 && pseudo_elements[pi].states == PS_SCROLLBAR)
        for (size_t i = 0; i < ARRAY_LEN(scrollbar_states); i++)
            if (str_ieq(p->t.s, str_c(scrollbar_states[i]))) {
                s->pc   = PC_SCROLLBAR_PART;
                s->name = s->low = atom(str_c(scrollbar_states[i]));
                next(p);
                return true;
            }
    return false;
}

/**
 * Append an identifier, escaped as CSSOM asks.
 * @param out (Buf*)
 * @param s (Str)
 * @return (void)
 */
static void put_ident(Buf* out, Str s) {
    if (s.n == 1 && s.p[0] == '-') {
        buf_puts(out, S("\\-"));
        return;
    }
    for (size_t i = 0; i < s.n; i++) {
        int c = (u8)s.p[i];
        if ((c >= 1 && c <= 0x1f) || c == 0x7f ||
            (ch_digit(c) && (i == 0 || (i == 1 && s.p[0] == '-'))))
            buf_printf(out, "\\%x ", (unsigned)c);
        else if (!c)
            buf_put_cp(out, CP_BAD);
        else {
            if (!ident_char(c))
                buf_putc(out, '\\');
            buf_putc(out, (char)c);
        }
    }
}

/**
 * Append a double-quoted string, escaped as CSSOM asks.
 * @param out (Buf*)
 * @param s (Str)
 * @return (void)
 */
static void put_string(Buf* out, Str s) {
    buf_putc(out, '"');
    for (size_t i = 0; i < s.n; i++) {
        int c = (u8)s.p[i];
        if ((c >= 1 && c <= 0x1f) || c == 0x7f)
            buf_printf(out, "\\%x ", (unsigned)c);
        else if (!c)
            buf_put_cp(out, CP_BAD);
        else {
            if (c == '"' || c == '\\')
                buf_putc(out, '\\');
            buf_putc(out, (char)c);
        }
    }
    buf_putc(out, '"');
}

/**
 * Report whether an identifier is a CSS-wide keyword or `default`.
 * @param s (Str)
 * @return (bool)
 */
static bool css_wide(Str s) {
    static const char* const k[] = {"initial", "inherit",      "unset",
                                    "revert",  "revert-layer", "default"};
    for (size_t i = 0; i < ARRAY_LEN(k); i++)
        if (str_ieq(s, str_c(k[i])))
            return true;
    return false;
}

/**
 * Pseudo-element argument, "name(" being current. Appends the serialization to text.
 * @param p (Parser*)
 * @param kind (u8)
 * @param c (SelComplex*) gets the name and the classes
 * @param text (Buf*)
 * @return (bool)
 */
static bool parse_pe_arg(Parser* p, u8 kind, SelComplex* c, Buf* text) {
    Atom* arg         = &c->pseudo_arg;
    VEC(Atom) classes = {0};
    next(p);
    skip_ws(p);
    if (is(p, '*') && kind != PA_SELECT) {
        *arg = 0;
        buf_putc(text, '*');
        next(p);
    } else if (!(kind == PA_VT && is(p, '.'))) {
        if (p->t.t != TK_IDENT)
            return false;
        if (kind == PA_SELECT || kind == PA_DIR) {
            static const char* const dirs[] = {
                "up",        "down",         "left",       "right", "block-start",
                "block-end", "inline-start", "inline-end", "prev",  "next"};
            bool ok = kind == PA_SELECT && str_ieq(p->t.s, S("select"));
            for (size_t i = 0; kind == PA_DIR && i < ARRAY_LEN(dirs); i++)
                ok |= str_ieq(p->t.s, str_c(dirs[i]));
            if (!ok)
                return false;
            *arg = atom_lower(p->t.s);
        } else {
            if (kind == PA_VT && css_wide(p->t.s))
                return false;
            *arg = atom(p->t.s);
        }
        put_ident(text, atom_str(*arg));
        next(p);
    }
    while (kind == PA_VT && is(p, '.')) {
        next(p);
        if (p->t.t != TK_IDENT) {
            vec_free(&classes);
            return false;
        }
        vec_push(&classes, atom(p->t.s));
        buf_putc(text, '.');
        put_ident(text, p->t.s);
        next(p);
    }
    if (classes.n) {
        c->npseudo_classes = (int)classes.n;
        c->pseudo_classes  = arena_array(p->a, Atom, classes.n);
        memcpy(c->pseudo_classes, classes.p, classes.n * sizeof(Atom));
    }
    vec_free(&classes);
    buf_putc(text, ')');
    return close_paren(p);
}

/**
 * Append a simple selector to a compound being built.
 * @param c (Comp*)
 * @param s (SelSimple)
 * @return (void)
 */
static void comp_push(Comp* c, SelSimple s) { vec_push(&c->v, s); }

/**
 * Move collected simple selectors into an arena compound, freeing the vector.
 * @param p (Parser*)
 * @param v (SimpleVec*)
 * @return (SelCompound*)
 */
static SelCompound* freeze(Parser* p, SimpleVec* v) {
    SelCompound* c = arena_new(p->a, SelCompound);
    c->n           = (int)v->n;
    if (v->n) {
        c->s = arena_array(p->a, SelSimple, v->n);
        memcpy(c->s, v->p, v->n * sizeof(SelSimple));
    }
    vec_free(v);
    bool state = false, other = false;
    for (int i = 0; i < c->n; i++) {
        const SelSimple* s = &c->s[i];
        if (s->type == SS_NEST || s->list.n)
            c->heavy = true;
        if (s->type == SS_PSEUDO && (s->pc == PC_HOVER || s->pc == PC_ACTIVE))
            state = true;
        else if (s->type != SS_ANY)
            other = true;
    }
    c->bare_hover = state && !other;
    return c;
}

typedef VEC(Comp) CompVec;

typedef struct Pending {
    SelComplex* c;
    SimpleVec state;
    Buf text;
    u8 mode;
} Pending;

/**
 * "::" or a legacy ":name"; the name is the current token.
 * @param p (Parser*)
 * @param cv (CompVec*)
 * @param pd (Pending*)
 * @return (bool)
 */
static bool parse_pseudo_element(Parser* p, CompVec* cv, Pending* pd) {
    bool fn = p->t.t == TK_FUNC;
    if (!fn && p->t.t != TK_IDENT)
        return false;
    u8 mode      = pd->mode;
    bool slotted = str_ieq(p->t.s, S("slotted")), part = str_ieq(p->t.s, S("part"));
    if (fn && (slotted || part)) {
        if (mode != MODE_NORMAL)
            return false;
        SelSimple s = {.type = slotted ? SS_SLOTTED : SS_PART};
        next(p);
        skip_ws(p);
        if (slotted) {
            bool co          = p->compound_only;
            p->compound_only = true;
            bool ok          = nested_list(p, &s.list, (ListOpts){0}) && s.list.n == 1;
            p->compound_only = co;
            if (!ok)
                return false;
        } else {
            for (; p->t.t == TK_IDENT; skip_ws(p)) {
                add_arg(p, &s, atom(p->t.s), false);
                next(p);
            }
            if (!s.nargs || !close_paren(p))
                return false;
        }
        if (cv->n >= MAX_COMPOUNDS)
            return false;
        vec_push(cv, (Comp){.comb = slotted ? COMB_SLOTTED : COMB_PART});
        comp_push(&vec_last(cv), s);
        pd->mode = slotted ? MODE_SLOTTED : MODE_PART;
        return true;
    }
    int idx = -1;
    for (size_t i = 0; i < ARRAY_LEN(pseudo_elements); i++)
        if (!!pseudo_elements[i].arg == fn && str_ieq(p->t.s, str_c(pseudo_elements[i].name)))
            idx = (int)i;
    u8 id = idx >= 0 ? pseudo_elements[idx].id : SPE_WEBKIT_UNKNOWN;
    if (idx < 0 &&
        (fn || p->strict || p->t.s.n < 8 || !str_ieq(str_sub(p->t.s, 0, 8), S("-webkit-"))))
        return false;
    if (idx >= 0 && p->strict && !(pseudo_elements[idx].flags & PF_RENDERED))
        return false;
    if (mode == MODE_SLOTTED && (idx < 0 || !(pseudo_elements[idx].flags & PF_TREE)))
        return false;
    if (mode == MODE_PSEUDO &&
        (pd->state.n || pd->c->pseudo_of || !pe_can_follow(pd->c->pseudo, id)))
        return false;
    pd->c->pseudo_of = pd->c->pseudo;
    pd->c->pseudo    = id;
    pd->mode         = MODE_PSEUDO;
    p->pseudo        = id;
    buf_puts(&pd->text, S("::"));
    put_ident(&pd->text, atom_str(atom_lower(p->t.s)));
    if (!fn) {
        next(p);
        return true;
    }
    buf_putc(&pd->text, '(');
    return parse_pe_arg(p, pseudo_elements[idx].arg, pd->c, &pd->text);
}

/**
 * Report whether a pseudo-element may be written with a single colon.
 * @param s (Str)
 * @return (bool)
 */
static bool legacy_pe(Str s) {
    for (size_t i = 0; i < ARRAY_LEN(pseudo_elements); i++)
        if (pseudo_elements[i].flags & PF_LEGACY && str_ieq(s, str_c(pseudo_elements[i].name)))
            return true;
    return false;
}

/**
 * One compound, with any pseudo-elements after it (which add to cv). False on error; *any tells
 * whether anything was there.
 * @param p (Parser*)
 * @param cv (CompVec*)
 * @param pd (Pending*)
 * @param allow_pe (bool)
 * @param any (bool*)
 * @return (bool)
 */
static bool parse_compound(Parser* p, CompVec* cv, Pending* pd, bool allow_pe, bool* any) {
    SelSimple q = {0};
    *any        = false;
    if (pd->mode == MODE_NORMAL) {
        int r = parse_qname(p, &q, false);
        if (r < 0)
            return false;
        if (r) {
            comp_push(&vec_last(cv), q);
            *any = true;
        }
    }
    for (;; *any = true) {
        SelSimple s  = {0};
        SimpleVec* v = pd->c->pseudo ? &pd->state : &vec_last(cv).v;
        if (v->n > 4096)
            return false;
        if (is(p, ':')) {
            next(p);
            bool twice = is(p, ':');
            if (twice)
                next(p);
            if (twice || (p->t.t == TK_IDENT && legacy_pe(p->t.s))) {
                if (!allow_pe || !parse_pseudo_element(p, cv, pd))
                    return false;
                continue;
            }
            if (!parse_pseudo_class(p, &s, pd->mode))
                return false;
        } else {
            char c = p->t.t == TK_DELIM ? p->t.c : 0;
            if (p->t.t != TK_HASH_ID && p->t.t != TK_HASH && c != '.' && c != '[' && c != '&')
                return true;
            if (pd->mode != MODE_NORMAL)
                return false;
            if (p->t.t == TK_HASH_ID) {
                s.type = SS_ID;
                s.name = atom(p->t.s);
                s.low  = sel_lower(s.name);
                next(p);
            } else if (c == '.') {
                next(p);
                if (p->t.t != TK_IDENT)
                    return false;
                s.type = SS_CLASS;
                s.name = atom(p->t.s);
                s.low  = sel_lower(s.name);
                next(p);
            } else if (c == '[') {
                next(p);
                if (!parse_attr(p, &s))
                    return false;
            } else if (c == '&') {
                s.type          = SS_NEST;
                p->nesting_seen = true;
                next(p);
            } else
                return false;
        }
        vec_push(v, s);
    }
}

/**
 * Report whether a compound consists only of :host, :host() and :host-context().
 * @param c (const SelCompound*)
 * @return (bool)
 */
static bool only_host(const SelCompound* c) {
    for (int i = 0; i < c->n; i++)
        if (c->s[i].type != SS_PSEUDO || c->s[i].pc < PC_HOST || c->s[i].pc > PC_HOST_CONTEXT)
            return false;
    return c->n > 0;
}

static bool uses_scope(const SelList* l);

/**
 * Parse one complex selector, adding what nesting implies; false when it is invalid.
 * @param p (Parser*)
 * @param out (SelComplex*)
 * @param o (ListOpts)
 * @return (bool)
 */
static bool parse_complex(Parser* p, SelComplex* out, ListOpts o) {
    CompVec cv = {0};
    Pending pd = {.c = out, .mode = p->cur_mode};
    bool ok = false, any, allow_pe = p->depth == 0, nest_outer = p->nesting_seen, lead = false;
    u8 mode0        = p->cur_mode;
    p->nesting_seen = false;
    vec_push(&cv, (Comp){0});
    if (o.relative || o.nesting != SEL_CTX_TOP) {
        u8 comb = is(p, '>') ? COMB_CHILD : is(p, '+') ? COMB_ADJ : is(p, '~') ? COMB_SIB : 0;
        if (comb) {
            next(p);
            skip_ws(p);
        }
        lead = comb != 0;
        vec_push(&cv, (Comp){.comb = comb ? comb : COMB_DESC});
    }
    for (;;) {
        if (!parse_compound(p, &cv, &pd, allow_pe, &any) || !any)
            goto done;
        bool ws = p->t.t == TK_WS;
        skip_ws(p);
        if (p->t.t == TK_EOF || is(p, ',') || is(p, ')'))
            break;
        u8 comb = is(p, '>') ? COMB_CHILD : is(p, '+') ? COMB_ADJ : is(p, '~') ? COMB_SIB : 0;
        if (comb) {
            next(p);
            skip_ws(p);
        } else if (ws)
            comb = COMB_DESC;
        else
            goto done;
        if (pd.mode != MODE_NORMAL || p->compound_only || cv.n >= MAX_COMPOUNDS)
            goto done;
        vec_push(&cv, (Comp){.comb = comb});
    }
    if (p->depth && mode0 != MODE_NORMAL && cv.n > 1 && !o.relative)
        goto done;
    size_t first = 0;
    if (o.relative)
        comp_push(&cv.p[0], (SelSimple){.type = SS_ANCHOR});
    else if (o.nesting == SEL_CTX_NESTED && (lead || !p->nesting_seen)) {
        comp_push(&cv.p[0], (SelSimple){.type = SS_NEST});
        cv.p[0].implied = true;
    } else if (o.nesting == SEL_CTX_SCOPE && lead) {
        comp_push(&cv.p[0], (SelSimple){.type = SS_PSEUDO, .pc = PC_SCOPE, .implied = true});
        cv.p[0].implied = true;
    } else if (o.nesting != SEL_CTX_TOP)
        first = 1;
    out->ncomp = (int)(cv.n - first);
    out->comp  = arena_array(p->a, SelCompound, out->ncomp);
    for (int i = 0; i < out->ncomp; i++) {
        Comp* c          = &cv.p[cv.n - 1 - (size_t)i];
        SelCompound* dst = &out->comp[i];
        *dst             = *freeze(p, &c->v);
        dst->implied     = c->implied;
        dst->comb        = i == out->ncomp - 1 ? COMB_NONE : c->comb;

        u8 t = dst->n ? dst->s[0].type : SS_ANY;
        if (p->ns && p->ns->has_default && !c->implied && t != SS_ANCHOR && t != SS_SLOTTED &&
            t != SS_PART && !(dst->n && (t == SS_ANY || t == SS_TAG)) &&
            !(i == 0 && o.no_ns_subject) && !only_host(dst) && mode0 == MODE_NORMAL) {
            SelSimple* s = arena_array(p->a, SelSimple, dst->n + 1);
            if (dst->n)
                memcpy(s + 1, dst->s, sizeof(*s) * (size_t)dst->n);
            s[0] = (SelSimple){.type = SS_ANY, .implied = true};
            set_ns(&s[0], p->ns->default_uri);
            dst->s = s;
            dst->n++;
        }
    }
    if (pd.state.n)
        out->pseudo_state = freeze(p, &pd.state);
    out->pseudo_text = take(p, buf_str(&pd.text));
    ok               = true;
done:
    p->nesting_seen |= nest_outer;
    for (size_t i = 0; i < cv.n; i++)
        vec_free(&cv.p[i].v);
    vec_free(&cv);
    vec_free(&pd.state);
    buf_free(&pd.text);
    return ok;
}

/**
 * Trim whitespace, but keep an escaped space at the end.
 * @param s (Str)
 * @return (Str)
 */
static Str trim_item(Str s) {
    Str t          = str_trim(s);
    size_t slashes = 0, end = (size_t)(t.p + t.n - s.p);
    while (slashes < t.n && t.p[t.n - 1 - slashes] == '\\')
        slashes++;
    if (slashes & 1 && end < s.n)
        t.n++;
    return t;
}

/**
 * Skips one bad list item of a forgiving list, to "," ")" or the end. False if it cannot be
 * <any-value>. text gets the source, with whatever the end of input left open closed so that it can
 * be embedded again.
 * @param p (Parser*)
 * @param text (Str*)
 * @return (bool)
 */
static bool skip_item(Parser* p, Str* text) {
    char close[64];
    int n       = 0;
    size_t from = p->t.start;
    for (;; next(p)) {
        *text = trim_item(str_n(p->src.p + from, p->t.start - from));
        if (p->t.t == TK_EOF) {
            if (!n && !p->unclosed && !p->dangling)
                return true;
            Buf b   = {0};
            Str raw = str_n(p->src.p + from, p->src.n - from);
            buf_puts(&b, str_sub(raw, 0, raw.n - p->dangling));
            if (p->dangling && !p->unclosed)
                buf_put_cp(&b, CP_BAD);
            if (p->unclosed == '*')
                buf_puts(&b, raw.n && raw.p[raw.n - 1] == '*' && !str_ends(raw, S("/*")) ? S("/")
                                                                                         : S("*/"));
            else if (p->unclosed)
                buf_putc(&b, p->unclosed);
            while (n)
                buf_putc(&b, close[--n]);
            *text = trim_item(take(p, buf_str(&b)));
            buf_free(&b);
            return true;
        }
        if (p->t.t == TK_BAD)
            return false;
        if (is(p, '&'))
            p->nesting_seen = true;
        char c = p->t.t == TK_FUNC ? '(' : p->t.t == TK_DELIM ? p->t.c : 0;
        if (!n && (c == ',' || c == ')'))
            return true;
        if (c == '(' || c == '[' || c == '{') {
            if (n == ARRAY_LEN(close))
                return false;
            close[n++] = c == '(' ? ')' : c == '[' ? ']' : '}';
        } else if (c == ')' || c == ']' || c == '}') {
            if (!n || close[--n] != c)
                return false;
        }
    }
}

/**
 * Parse a selector list; a forgiving one keeps invalid items as text.
 * @param p (Parser*)
 * @param out (SelList*)
 * @param o (ListOpts)
 * @return (bool)
 */
static bool parse_list(Parser* p, SelList* out, ListOpts o) {
    VEC(SelComplex) v = {0};
    bool ok           = true;
    skip_ws(p);
    if (o.forgiving && at_end(p))
        return true;
    for (;;) {
        skip_ws(p);
        SelComplex c = {0};
        Parser save  = *p;
        ok           = parse_complex(p, &c, o);
        if (!ok) {
            if (!o.forgiving)
                break;
            bool seen = p->nesting_seen;
            *p        = save;
            p->nesting_seen |= seen;
            Str text;
            if (!(ok = skip_item(p, &text)))
                break;
            c = (SelComplex){.pseudo_text = take(p, text)};
        }
        if (v.n >= 1u << 20) {
            ok = false;
            break;
        }
        vec_push(&v, c);
        if (!is(p, ','))
            break;
        next(p);
    }
    if (ok) {
        out->n = (int)v.n;
        out->v = arena_array(p->a, SelComplex, v.n);
        if (v.n)
            memcpy(out->v, v.p, v.n * sizeof(SelComplex));
    }
    vec_free(&v);
    return ok;
}

/**
 * Add two specificities, each part limited to 1023.
 * @param x (u32)
 * @param y (u32)
 * @return (u32)
 */
static u32 spec_add(u32 x, u32 y) {
    u32 a = MIN((x >> 20) + (y >> 20), 1023), b = MIN((x >> 10 & 1023) + (y >> 10 & 1023), 1023),
        c = MIN((x & 1023) + (y & 1023), 1023);
    return SEL_SPEC(a, b, c);
}

static void finish_list(SelList* l, const Selector* parent, Arena* a);

/**
 * Return the specificity of a simple selector; `&` has that of the parent's list.
 * @param s (const SelSimple*)
 * @param parent (const Selector*)
 * @return (u32)
 */
static u32 simple_spec(const SelSimple* s, const Selector* parent) {
    switch (s->type) {
    case SS_TAG:
        return SEL_SPEC(0, 0, 1);
    case SS_ID:
        return SEL_SPEC(1, 0, 0);
    case SS_CLASS:
    case SS_ATTR:
        return SEL_SPEC(0, 1, 0);
    case SS_NEST:
        return parent ? parent->l.max_spec : 0;
    case SS_SLOTTED:
    case SS_PART:
        return spec_add(SEL_SPEC(0, 0, 1), s->list.max_spec);
    case SS_PSEUDO:
        if (s->implied || s->pc == PC_WHERE)
            return 0;
        if (s->pc == PC_IS || s->pc == PC_NOT || s->pc == PC_HAS)
            return s->list.max_spec;
        return spec_add(SEL_SPEC(0, 1, 0), s->list.max_spec);
    default:
        return 0;
    }
}

/**
 * Return the specificity of a pseudo-element; a view transition one with `*` has none.
 * @param id (u8)
 * @param named (bool) it has an argument other than `*`
 * @return (u32)
 */
static u32 pe_spec(u8 id, bool named) {
    return !id || (id >= SPE_VT_GROUP && id <= SPE_VT_NEW && !named) ? 0 : SEL_SPEC(0, 0, 1);
}

/**
 * Rank a kind of key by how few elements it selects; higher is better.
 * @param k (u8)
 * @return (int)
 */
static int key_rank(u8 k) {
    return k == SEL_KEY_ID      ? 4
           : k == SEL_KEY_CLASS ? 3
           : k == SEL_KEY_ATTR  ? 2
           : k == SEL_KEY_TAG   ? 1
                                : 0;
}

/**
 * Return the most selective key every match of a compound must have.
 * @param cp (const SelCompound*)
 * @return (SelKey)
 */
SelKey sel_best_key(const SelCompound* cp) {
    SelKey best = {0};
    for (int i = 0; i < cp->n; i++) {
        const SelSimple* s = &cp->s[i];
        u8 k               = s->type == SS_ID      ? SEL_KEY_ID
                             : s->type == SS_CLASS ? SEL_KEY_CLASS
                             : s->type == SS_ATTR  ? SEL_KEY_ATTR
                             : s->type == SS_TAG   ? SEL_KEY_TAG
                                                   : 0;
        if (key_rank(k) > key_rank(best.kind))
            best = (SelKey){k, s->low};
    }
    return best;
}

/**
 * Find a [name^="value"] of the subject whose value is long, and compared with its case.
 * @param c (const SelComplex*)
 * @param low (Atom*) name of the attribute, lower case
 * @param prefix (Str*)
 * @return (bool)
 */
bool sel_value_prefix(const SelComplex* c, Atom* low, Str* prefix) {
    for (int i = 0; c->ncomp && i < c->comp[0].n; i++) {
        const SelSimple* s = &c->comp[0].s[i];
        if (s->type == SS_ATTR && s->op == OP_PREFIX && s->val.n >= SEL_PREFIX_MIN &&
            (s->flag ? s->flag == 's' : !s->fold)) {
            *low    = s->low;
            *prefix = s->val;
            return true;
        }
    }
    return false;
}

/**
 * Return the class at place i among the simple selectors of the subject, lower case, or 0 when
 * another kind stands there. Every match has all of them.
 * @param c (const SelComplex*)
 * @param i (int)
 * @param more (bool*) whether there is a place i
 * @return (Atom)
 */
Atom sel_subject_class(const SelComplex* c, int i, bool* more) {
    *more = i < c->comp[0].n;
    return *more && c->comp[0].s[i].type == SS_CLASS ? c->comp[0].s[i].low : 0;
}

/**
 * Report whether any subject in a list can match a shadow host.
 * @param l (const SelList*)
 * @return (bool)
 */
static bool list_hostable(const SelList* l) {
    for (int i = 0; i < l->n; i++)
        if (l->v[i].ncomp && !l->v[i].pseudo && sel_compound_hostable(&l->v[i].comp[0]))
            return true;
    return false;
}

/**
 * & is looked up through the keys its parent already has, so this does not recurse through rule
 * nesting.
 * @param parent (const Selector*)
 * @return (bool)
 */
static bool nest_hostable(const Selector* parent) {
    for (int i = 0; parent && i < parent->l.n; i++)
        for (int j = 0; j < parent->l.v[i].nkeys; j++)
            if (parent->l.v[i].keys[j].kind == SEL_KEY_HOST)
                return true;
    return false;
}

/**
 * Report whether a compound can match a shadow host; an unknown parent counts as yes.
 * @param cp (const SelCompound*)
 * @param parent (const Selector*)
 * @param know_parent (bool)
 * @return (bool)
 */
static bool compound_hostable(const SelCompound* cp, const Selector* parent, bool know_parent) {
    bool strong = false;
    for (int i = 0; i < cp->n; i++) {
        const SelSimple* s = &cp->s[i];
        if (s->type == SS_ANY && s->implied && cp->n == 1)
            return false;
        if (s->type == SS_NEST) {
            if (know_parent && !nest_hostable(parent))
                return false;
            strong = true;
            continue;
        }
        if (s->type != SS_PSEUDO)
            return false;
        if (s->pc == PC_HAS)
            continue;
        if (s->pc == PC_HOST || s->pc == PC_HOST_FN || s->pc == PC_HOST_CONTEXT)
            strong = true;
        else if ((s->pc == PC_IS || s->pc == PC_WHERE || s->pc == PC_NOT) &&
                 list_hostable(&s->list))
            strong = true;
        else
            return false;
    }
    return strong;
}

/**
 * Report whether a compound can match a shadow host, whatever its parent rule.
 * @param cp (const SelCompound*)
 * @return (bool)
 */
bool sel_compound_hostable(const SelCompound* cp) { return compound_hostable(cp, NULL, false); }

typedef struct KeySet {
    SelKey k[SEL_MAX_KEYS];
    int n;
} KeySet;

/**
 * Add a key once; with too many keys only the universal one remains.
 * @param ks (KeySet*)
 * @param k (SelKey)
 * @return (void)
 */
static void key_add(KeySet* ks, SelKey k) {
    bool host = false;
    for (int i = 0; i < ks->n; i++) {
        if (ks->k[i].kind == k.kind && ks->k[i].atom == k.atom)
            return;
        host |= ks->k[i].kind == SEL_KEY_HOST;
    }
    if (ks->n == SEL_MAX_KEYS) {
        host |= k.kind == SEL_KEY_HOST;
        ks->n          = 0;
        ks->k[ks->n++] = (SelKey){SEL_KEY_UNIVERSAL, 0};
        if (host)
            ks->k[ks->n++] = (SelKey){SEL_KEY_HOST, 0};
        return;
    }
    ks->k[ks->n++] = k;
}

/**
 * Add the keys of all selectors in a list that match ordinary elements.
 * @param l (const SelList*)
 * @param ks (KeySet*)
 * @return (void)
 */
static void list_keys(const SelList* l, KeySet* ks) {
    for (int i = 0; i < l->n; i++)
        for (int j = 0; j < l->v[i].nkeys && !l->v[i].pseudo; j++)
            if (l->v[i].keys[j].kind < SEL_KEY_SLOTTED)
                key_add(ks, l->v[i].keys[j]);
}

/**
 * Collect the keys a rule is indexed under, so that every subject hits one.
 * @param c (const SelComplex*)
 * @param parent (const Selector*)
 * @param ks (KeySet*)
 * @return (void)
 */
static void complex_keys(const SelComplex* c, const Selector* parent, KeySet* ks) {
    if (!c->ncomp)
        return;
    const SelCompound* cp = &c->comp[0];
    if (cp->comb == COMB_SLOTTED) {
        key_add(ks, (SelKey){SEL_KEY_SLOTTED, 0});
        return;
    }
    if (cp->comb == COMB_PART) {
        key_add(ks, (SelKey){SEL_KEY_PART, 0});
        return;
    }
    bool host = compound_hostable(cp, parent, true);
    if (host)
        key_add(ks, (SelKey){SEL_KEY_HOST, 0});
    if (only_host(cp))
        return;
    SelKey best = sel_best_key(cp);
    if (best.kind == SEL_KEY_UNIVERSAL)
        for (int i = 0; i < cp->n; i++) {
            const SelSimple* s = &cp->s[i];
            KeySet sub         = {0};
            if (s->type == SS_NEST && parent)
                list_keys(&parent->l, &sub);
            else if (s->type == SS_PSEUDO && (s->pc == PC_IS || s->pc == PC_WHERE))
                list_keys(&s->list, &sub);
            else
                continue;
            for (int j = 0; j < sub.n; j++)
                if (sub.k[j].kind != SEL_KEY_HOST || host)
                    key_add(ks, sub.k[j]);
            return;
        }
    key_add(ks, best);
}

/**
 * Hash a key for the ancestor filter; never 0.
 * @param kind (SelKeyKind)
 * @param low (Atom)
 * @return (u32)
 */
u32 sel_hash(SelKeyKind kind, Atom low) {
    u32 h = (low ^ (u32)kind << 28) * 0x9E3779B1u;
    h ^= h >> 15;
    h *= 0x85EBCA6Bu;
    h ^= h >> 13;
    return h ? h : 1;
}

/**
 * Add a hash to the ancestor hashes unless it is there or they are full.
 * @param out (u32*)
 * @param h (u32)
 * @return (void)
 */
static void hash_add(u32* out, u32 h) {
    for (int i = 0; i < SEL_MAX_ANC; i++) {
        if (out[i] == h)
            return;
        if (!out[i]) {
            out[i] = h;
            return;
        }
    }
}

/**
 * Hash the tag, id, class or attribute that a simple selector asks for.
 * @param s (const SelSimple*)
 * @return (u32)
 */
static u32 name_hash(const SelSimple* s) {
    return sel_hash(s->type == SS_TAG     ? SEL_KEY_TAG
                    : s->type == SS_ID    ? SEL_KEY_ID
                    : s->type == SS_CLASS ? SEL_KEY_CLASS
                                          : SEL_KEY_ATTR,
                    s->low);
}

/**
 * Return the bits that the signature of an element must have to match a compound.
 * @param cp (const SelCompound*)
 * @return (u64)
 */
static u64 needed_bits(const SelCompound* cp) {
    u64 need = 0;
    for (int i = 0; i < cp->n; i++) {
        const SelSimple* s = &cp->s[i];
        if (s->type >= SS_TAG && s->type <= SS_ATTR)
            need |= sel_bit(name_hash(s));
        else if (s->type == SS_PSEUDO && s->pc == PC_ROOT)
            need |= SEL_ROOT_BIT;
        else if (s->type == SS_PSEUDO && s->pc >= PC_VISITED && s->pc <= PC_AUTOFILL)
            need |= SEL_STATE_BIT;
    }
    return need;
}

/**
 * Collect hashes of what the ancestors of the subject must have, for the ancestor filter.
 * @param c (const SelComplex*)
 * @param parent (const Selector*)
 * @param subject_is_anc (bool)
 * @param depth (int)
 * @param out (u32*)
 * @return (void)
 */
static void collect_hashes(const SelComplex* c, const Selector* parent, bool subject_is_anc,
                           int depth, u32* out) {
    if (depth > 4)
        return;
    bool anc = subject_is_anc;
    for (int i = 0; i < c->ncomp && !out[SEL_MAX_ANC - 1]; i++) {
        const SelCompound* cp = &c->comp[i];
        for (int j = 0; j < cp->n; j++) {
            const SelSimple* s = &cp->s[j];
            if (anc && s->type >= SS_TAG && s->type <= SS_ATTR &&
                !(s->type == SS_TAG && (s->low == T_html || s->low == T_body)) &&
                s->low != A_class && s->low != A_id && s->low != A_style)
                hash_add(out, name_hash(s));
            const SelList* l = s->type == SS_NEST && parent ? &parent->l
                               : s->type == SS_PSEUDO && (s->pc == PC_IS || s->pc == PC_WHERE)
                                   ? &s->list
                                   : NULL;
            if (l && l->n == 1 && (anc || i == 0))
                collect_hashes(&l->v[0], s->type == SS_NEST ? parent->parent : parent, anc,
                               depth + 1, out);
        }
        if (cp->comb == COMB_SLOTTED || cp->comb == COMB_PART)
            return;
        anc = cp->comb == COMB_DESC || cp->comb == COMB_CHILD;
    }
}

/**
 * Report whether a compound contains :scope, also inside its arguments.
 * @param c (const SelCompound*)
 * @return (bool)
 */
static bool compound_uses_scope(const SelCompound* c) {
    for (int j = 0; j < c->n; j++)
        if ((c->s[j].type == SS_PSEUDO && c->s[j].pc == PC_SCOPE) || uses_scope(&c->s[j].list))
            return true;
    return false;
}

/**
 * Report whether any selector in a list contains :scope.
 * @param l (const SelList*)
 * @return (bool)
 */
static bool uses_scope(const SelList* l) {
    for (int i = 0; i < l->n; i++)
        if (l->v[i].uses_scope)
            return true;
    return false;
}

/**
 * Compute specificity, keys and ancestor hashes of a selector for its parent rule.
 * @param c (SelComplex*)
 * @param parent (const Selector*)
 * @param a (Arena*)
 * @return (void)
 */
static void finish_complex(SelComplex* c, const Selector* parent, Arena* a) {
    const bool named = c->pseudo_arg || c->npseudo_classes;
    u32 spec         = spec_add(pe_spec(c->pseudo, named), pe_spec(c->pseudo_of, true));
    c->uses_scope    = false;
    for (int i = -1; i < c->ncomp; i++) {
        SelCompound* cp = i < 0 ? c->pseudo_state : &c->comp[i];
        for (int j = 0; cp && j < cp->n; j++) {
            if (cp->s[j].list.n)
                finish_list(&cp->s[j].list, parent, a);
            spec = spec_add(spec, simple_spec(&cp->s[j], parent));
            if (cp->s[j].type == SS_NEST)
                for (int k = 0; !parent ? !k : k < parent->l.n; k++)
                    c->uses_scope |= !parent || parent->l.v[k].uses_scope;
        }
        if (cp)
            c->uses_scope |= compound_uses_scope(cp);
    }
    c->spec   = spec;
    c->nest   = parent;
    KeySet ks = {0};
    complex_keys(c, parent, &ks);
    if (ks.n > 1 && (!c->keys || c->keys == &c->key1))
        c->keys = arena_array(a, SelKey, SEL_MAX_KEYS);
    if (ks.n <= 1) {
        c->key1 = ks.k[0];
        if (!c->keys)
            c->keys = &c->key1;
    }
    if (ks.n)
        memcpy(c->keys, ks.k, sizeof(SelKey) * (size_t)ks.n);
    c->nkeys = (u8)ks.n;
    memset(c->anc, 0, sizeof c->anc);
    collect_hashes(c, parent, false, 0, c->anc);
    c->self = c->ncomp ? needed_bits(&c->comp[0]) : 0;
    c->up   = c->ncomp > 1 && c->comp[0].comb == COMB_CHILD ? needed_bits(&c->comp[1]) : 0;
}

/**
 * Finish all selectors of a list and compute its highest specificity.
 * @param l (SelList*)
 * @param parent (const Selector*)
 * @param a (Arena*)
 * @return (void)
 */
static void finish_list(SelList* l, const Selector* parent, Arena* a) {
    l->max_spec = 0;
    for (int i = 0; i < l->n; i++) {
        finish_complex(&l->v[i], parent, a);
        l->max_spec = MAX(l->max_spec, l->v[i].spec);
    }
}

static _Thread_local struct {
    Atom* tab;
    u32 cap;
} g_lower;

/**
 * Return the atom of the lower case name, remembering the answer.
 * @param a (Atom)
 * @return (Atom)
 */
Atom sel_lower(Atom a) {
    if (LIKELY(a < g_lower.cap) && LIKELY(g_lower.tab[a]))
        return g_lower.tab[a];
    if (!a)
        return 0;
    if (a >= g_lower.cap) {
        u32 cap = MAX(g_lower.cap * 2, 1024);
        while (cap <= a)
            cap *= 2;
        g_lower.tab = xreallocarray(g_lower.tab, cap, sizeof(Atom));
        memset(g_lower.tab + g_lower.cap, 0, (cap - g_lower.cap) * sizeof(Atom));
        g_lower.cap = cap;
    }
    Str s   = atom_str(a);
    bool up = false;
    for (size_t i = 0; i < s.n && !up; i++)
        up = s.p[i] >= 'A' && s.p[i] <= 'Z';
    return g_lower.tab[a] = up ? atom_lower(s) : a;
}

/**
 * Parse a selector list; NULL when it is invalid. Free it with selector_free().
 * @param text (Str)
 * @param o (const SelParseOpts*)
 * @return (Selector*)
 */
Selector* sel_parse(Str text, const SelParseOpts* o) {
    static const SelParseOpts none;
    if (!o)
        o = &none;
    if (o->parent && o->parent->depth >= MAX_RULE_DEPTH)
        return NULL;
    Selector* s = xcalloc(1, sizeof *s);
    s->refs     = 1;
    arena_start(&s->a, 480);
    Parser p = {.src = text, .a = &s->a, .ns = o->ns, .strict = o->strict};
    next(&p);
    if (!parse_list(&p, &s->l,
                    (ListOpts){.forgiving = o->forgiving && !o->strict, .nesting = o->ctx}) ||
        p.t.t != TK_EOF) {
        selector_free(s);
        return NULL;
    }
    s->uses_nesting = p.nesting_seen;
    sel_set_parent(s, o->parent);
    return s;
}

/**
 * Bind `&` to another parent rule, taking a reference, and update what depends on it.
 * @param s (Selector*)
 * @param parent (Selector*)
 * @return (void)
 */
void sel_set_parent(Selector* s, Selector* parent) {
    Selector* old = s->parent;
    s->parent     = sel_ref(parent);
    s->depth      = parent ? parent->depth + 1 : 0;
    selector_free(old);
    finish_list(&s->l, parent, &s->a);
}

/**
 * Drop a reference, freeing the selector and its hold on the parent with the last one.
 * @param s (Selector*)
 * @return (void)
 */
void selector_free(Selector* s) {
    while (s && --s->refs == 0) {
        Selector* up = s->parent;
        arena_free(&s->a);
        free(s);
        s = up;
    }
}

/**
 * Parse a selector list; NULL when it is invalid. Free it with selector_free().
 * @param s (Str)
 * @param nested (bool)
 * @param forgiving (bool)
 * @return (Selector*)
 */
Selector* selector_parse(Str s, bool nested, bool forgiving) {
    return sel_parse(
        s, &(SelParseOpts){.ctx = nested ? SEL_CTX_NESTED : SEL_CTX_TOP, .forgiving = forgiving});
}

/**
 * Parse a lone pseudo-element such as "::before"; SPE_NONE when it is anything else.
 * @param text (Str)
 * @param arg (Atom*)
 * @return (SelPseudoElem)
 */
SelPseudoElem sel_parse_pseudo(Str text, Atom* arg) {
    if (arg)
        *arg = 0;
    if (!text.n || text.p[0] != ':')
        return SPE_NONE;
    Selector* s     = sel_parse(text, NULL);
    SelPseudoElem r = SPE_NONE;
    if (s && s->l.n == 1 && s->l.v[0].ncomp == 1 && !s->l.v[0].comp[0].n &&
        !s->l.v[0].pseudo_state && !s->l.v[0].pseudo_of) {
        r = s->l.v[0].pseudo;
        if (arg)
            *arg = s->l.v[0].pseudo_arg;
    }
    selector_free(s);
    return r;
}

/**
 * Append the serialization of a selector list.
 * @param l (const SelList*)
 * @param out (Buf*)
 * @return (void)
 */
static void list_text(const SelList* l, Buf* out) {
    for (int i = 0; i < l->n; i++) {
        if (i)
            buf_puts(out, S(", "));
        sel_complex_text(&l->v[i], out);
    }
}

/**
 * Append the serialization of An+B.
 * @param a (i32)
 * @param b (i32)
 * @param out (Buf*)
 * @return (void)
 */
static void anb_text(i32 a, i32 b, Buf* out) {
    if (!a) {
        buf_printf(out, "%d", b);
        return;
    }
    if (a == 1)
        buf_putc(out, 'n');
    else if (a == -1)
        buf_puts(out, S("-n"));
    else
        buf_printf(out, "%dn", a);
    if (b)
        buf_printf(out, "%+d", b);
}

/**
 * Append the namespace prefix a selector was written with, if any.
 * @param s (const SelSimple*)
 * @param out (Buf*)
 * @return (void)
 */
static void ns_text(const SelSimple* s, Buf* out) {
    if (s->any_prefix)
        buf_puts(out, S("*|"));
    else if (s->prefix) {
        put_ident(out, atom_str(s->prefix));
        buf_putc(out, '|');
    }
}

/**
 * Append the serialization of a simple selector.
 * @param s (const SelSimple*)
 * @param out (Buf*)
 * @return (void)
 */
static void simple_text(const SelSimple* s, Buf* out) {
    static const char* const ops[] = {"", "=", "~=", "|=", "^=", "$=", "*="};
    switch (s->type) {
    case SS_ANY:
        ns_text(s, out);
        buf_putc(out, '*');
        break;
    case SS_TAG:
        ns_text(s, out);
        put_ident(out, atom_str(s->name));
        break;
    case SS_ID:
        buf_putc(out, '#');
        put_ident(out, atom_str(s->name));
        break;
    case SS_CLASS:
        buf_putc(out, '.');
        put_ident(out, atom_str(s->name));
        break;
    case SS_NEST:
        buf_putc(out, '&');
        break;
    case SS_ATTR:
        buf_putc(out, '[');
        if (s->nsm != NSM_NULL)
            ns_text(s, out);
        put_ident(out, atom_str(s->name));
        buf_puts(out, str_c(ops[s->op]));
        if (s->op)
            put_string(out, s->val);
        if (s->flag) {
            buf_putc(out, ' ');
            buf_putc(out, s->flag);
        }
        buf_putc(out, ']');
        break;
    case SS_SLOTTED:
        buf_puts(out, S("::slotted("));
        list_text(&s->list, out);
        buf_putc(out, ')');
        break;
    case SS_PART:
        buf_puts(out, S("::part("));
        for (int i = 0; i < s->nargs; i++) {
            if (i)
                buf_putc(out, ' ');
            put_ident(out, atom_str(s->args[i]));
        }
        buf_putc(out, ')');
        break;
    case SS_PSEUDO:
        buf_putc(out, ':');
        buf_puts(out, atom_str(s->name));
        switch (s->pc) {
        case PC_NTH_CHILD:
        case PC_NTH_LAST_CHILD:
        case PC_NTH_OF_TYPE:
        case PC_NTH_LAST_OF_TYPE:
            buf_putc(out, '(');
            anb_text(s->a, s->b, out);
            if (s->has_of) {
                buf_puts(out, S(" of "));
                list_text(&s->list, out);
            }
            buf_putc(out, ')');
            break;
        case PC_IS:
        case PC_WHERE:
        case PC_NOT:
        case PC_HAS:
        case PC_HOST_FN:
        case PC_HOST_CONTEXT:
        case PC_HAS_SLOTTED_FN:
            buf_putc(out, '(');
            list_text(&s->list, out);
            buf_putc(out, ')');
            break;
        default:
            if (!s->nargs)
                break;
            buf_putc(out, '(');
            for (int i = 0; i < s->nargs; i++) {
                if (i)
                    buf_puts(out, S(", "));
                if (s->ints)
                    buf_printf(out, "%d", s->ints[i]);
                else if (s->arg_is_str[i])
                    put_string(out, atom_str(s->args[i]));
                else
                    put_ident(out, atom_str(s->args[i]));
            }
            buf_putc(out, ')');
        }
        break;
    default:
        break;
    }
}

/**
 * Append the serialization of a compound, leaving out what the parser added.
 * @param c (const SelCompound*)
 * @param has_pseudo (bool)
 * @param out (Buf*)
 * @return (void)
 */
static void compound_text(const SelCompound* c, bool has_pseudo, Buf* out) {
    for (int i = 0; i < c->n; i++) {
        const SelSimple* s = &c->s[i];
        if (s->implied)
            continue;
        if (s->type == SS_ANY && !s->any_prefix && !s->prefix && (c->n > 1 || has_pseudo))
            continue;
        simple_text(s, out);
    }
}

/**
 * Append the serialization of a complex selector.
 * @param c (const SelComplex*)
 * @param out (Buf*)
 * @return (void)
 */
void sel_complex_text(const SelComplex* c, Buf* out) {
    static const char* const combs[] = {"", " ", " > ", " + ", " ~ ", "", ""};
    for (int i = c->ncomp - 1; i >= 0; i--) {
        const SelCompound* cp = &c->comp[i];
        bool anchor =
            cp->n && (cp->s[0].type == SS_ANCHOR || (cp->implied && cp->s[0].type == SS_PSEUDO));
        if (anchor) {
            if (cp[-1].comb != COMB_DESC)
                buf_puts(out, str_c(combs[cp[-1].comb] + 1));
            continue;
        }
        compound_text(cp, (i == 0 && c->pseudo) || (i && cp[-1].comb >= COMB_SLOTTED), out);
        if (i)
            buf_puts(out, str_c(combs[cp[-1].comb]));
    }
    buf_puts(out, c->pseudo_text);
    if (c->pseudo_state)
        compound_text(c->pseudo_state, true, out);
}

/**
 * Append the serialization of a selector list, as selectorText gives it.
 * @param s (const Selector*)
 * @param out (Buf*)
 * @return (void)
 */
void selector_text(const Selector* s, Buf* out) { list_text(&s->l, out); }
