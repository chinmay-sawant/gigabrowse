#include "shell.h"
#include "unicode.h"
#define FIELD_MAX (32u << 10)
#define UNDO_MAX 100

enum { OP_NONE, OP_TYPE, OP_DELETE, OP_OTHER };

/**
 * Return the text of a field, borrowed.
 * @param f (const TextField*)
 * @return (Str)
 */
static Str ftext(const TextField* f) { return buf_str(&f->text); }

/**
 * Free the texts of n saved states.
 * @param s (FieldState*)
 * @param n (size_t)
 * @return (void)
 */
static void states_free(FieldState* s, size_t n) {
    for (size_t i = 0; i < n; i++)
        free(s[i].text);
}

/**
 * Return a copy of the text and selection of a field; the caller frees its text.
 * @param f (const TextField*)
 * @return (FieldState)
 */
static FieldState snapshot(const TextField* f) {
    return (FieldState){str_dupz(ftext(f)), (u32)f->text.n, f->caret, f->anchor};
}

/**
 * Free all a field owns and leave it empty.
 * @param f (TextField*)
 * @return (void)
 */
void field_free(TextField* f) {
    states_free(f->undo.p, f->undo.n);
    states_free(f->redo.p, f->redo.n);
    vec_free(&f->undo);
    vec_free(&f->redo);
    buf_free(&f->text);
    *f = (TextField){0};
}

/**
 * Set the text, which may point into the field, and forget undo; the caret goes to the end.
 * @param f (TextField*)
 * @param s (Str)
 * @param select_all (bool)
 * @return (void)
 */
void field_set(TextField* f, Str s, bool select_all) {
    char* copy = str_dupz(s);
    size_t n   = MIN(s.n, FIELD_MAX);
    f->text.n  = 0;
    buf_put(&f->text, copy, n);
    free(copy);
    states_free(f->undo.p, f->undo.n);
    states_free(f->redo.p, f->redo.n);
    f->undo.n = f->redo.n = 0;
    f->caret              = (u32)n;
    f->anchor             = select_all ? 0 : f->caret;
    f->mark_a = f->mark_b = 0;
    f->last_op            = OP_NONE;
    f->scroll             = 0;
    f->blink0             = now_ms();
}

/**
 * Save the state before an edit; a run of typing or deleting makes one step.
 * @param f (TextField*)
 * @param op (u8)
 * @return (void)
 */
static void push_undo(TextField* f, u8 op) {
    if (op == f->last_op && (op == OP_TYPE || op == OP_DELETE) && f->undo.n)
        return;
    if (f->undo.n >= UNDO_MAX) {
        free(f->undo.p[0].text);
        vec_remove(&f->undo, 0);
    }
    vec_push(&f->undo, snapshot(f));
    states_free(f->redo.p, f->redo.n);
    f->redo.n  = 0;
    f->last_op = op;
}

/**
 * Put a saved state back and free it.
 * @param f (TextField*)
 * @param s (FieldState)
 * @return (void)
 */
static void restore(TextField* f, FieldState s) {
    f->text.n = 0;
    buf_put(&f->text, s.text, s.n);
    f->caret  = s.caret;
    f->anchor = s.anchor;
    f->mark_a = f->mark_b = 0;
    free(s.text);
}

/**
 * Replace bytes [a, b) and put the caret behind them; nothing happens past FIELD_MAX.
 * @param f (TextField*)
 * @param a (u32)
 * @param b (u32)
 * @param with (Str)
 * @return (void)
 */
static void splice(TextField* f, u32 a, u32 b, Str with) {
    if (f->text.n - (b - a) + with.n > FIELD_MAX)
        return;
    size_t tail = f->text.n - b;
    buf_reserve(&f->text, with.n);
    if (f->text.p)
        memmove(f->text.p + a + with.n, f->text.p + b, tail);
    if (with.n)
        memcpy(f->text.p + a, with.p, with.n);
    f->text.n = a + with.n + tail;
    f->caret = f->anchor = a + (u32)with.n;
    f->blink0            = now_ms();
}

/**
 * Return the selected text, borrowed.
 * @param f (const TextField*)
 * @return (Str)
 */
Str field_selection(const TextField* f) {
    return str_sub(ftext(f), MIN(f->caret, f->anchor), MAX(f->caret, f->anchor));
}

/**
 * Set anchor and caret, clamped to the text.
 * @param f (TextField*)
 * @param anchor (u32)
 * @param caret (u32)
 * @return (void)
 */
void field_select(TextField* f, u32 anchor, u32 caret) {
    f->anchor  = MIN(anchor, (u32)f->text.n);
    f->caret   = MIN(caret, (u32)f->text.n);
    f->blink0  = now_ms();
    f->last_op = OP_NONE;
}

/**
 * Append s without control characters, a tab becoming a space.
 * @param s (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void clean_line(Str s, Buf* out) {
    for (size_t i = 0; i < s.n; i++) {
        u8 c = (u8)s.p[i];
        if (c == '\t')
            buf_putc(out, ' ');
        else if (c >= 32 && c != 127)
            buf_putc(out, (char)c);
    }
}

/**
 * Insert text over the marked text or the selection; line breaks are dropped.
 * @param f (TextField*)
 * @param s (Str)
 * @return (void)
 */
void field_insert(TextField* f, Str s) {
    Buf t = {0};
    clean_line(s, &t);
    if (f->mark_a != f->mark_b) {
        splice(f, f->mark_a, f->mark_b, buf_str(&t));
        f->mark_a = f->mark_b = 0;
        f->last_op            = OP_OTHER;
    } else {
        u32 a = MIN(f->caret, f->anchor), b = MAX(f->caret, f->anchor);
        push_undo(f, t.n <= 8 && a == b ? OP_TYPE : OP_OTHER);
        splice(f, a, b, buf_str(&t));
        if (t.n <= 8)
            f->last_op = OP_TYPE;
    }
    buf_free(&t);
}

/**
 * Return the start of the UTF-8 character that byte i is in.
 * @param f (const TextField*)
 * @param i (u32)
 * @return (u32)
 */
static u32 floor_ch(const TextField* f, u32 i) {
    while (i && i < f->text.n && ((u8)f->text.p[i] & 0xc0) == 0x80)
        i--;
    return i;
}

/**
 * Set the marked text of an input method; sel_a and sel_b are bytes of s.
 * @param f (TextField*)
 * @param s (Str)
 * @param sel_a (u32)
 * @param sel_b (u32)
 * @return (void)
 */
void field_mark(TextField* f, Str s, u32 sel_a, u32 sel_b) {
    Buf t = {0};
    clean_line(s, &t);
    u32 a, b;
    if (f->mark_a != f->mark_b) {
        a = f->mark_a;
        b = f->mark_b;
    } else {
        a = MIN(f->caret, f->anchor);
        b = MAX(f->caret, f->anchor);
        if (t.n)
            push_undo(f, OP_OTHER);
    }
    size_t before = f->text.n;
    splice(f, a, b, buf_str(&t));
    if (f->text.n == before - (b - a) + t.n) {
        f->mark_a = a;
        f->mark_b = a + (u32)t.n;
        f->anchor = floor_ch(f, a + MIN(sel_a, (u32)t.n));
        f->caret  = floor_ch(f, a + MIN(sel_b, (u32)t.n));
    }
    if (!t.n)
        f->mark_a = f->mark_b = 0;
    buf_free(&t);
}

/**
 * Keep the marked text as ordinary text.
 * @param f (TextField*)
 * @return (void)
 */
void field_unmark(TextField* f) { f->mark_a = f->mark_b = 0; }

/**
 * Return the grapheme boundary before byte i.
 * @param f (const TextField*)
 * @param i (u32)
 * @return (u32)
 */
static u32 prev_g(const TextField* f, u32 i) { return i ? (u32)uc_prev_grapheme(ftext(f), i) : 0; }

/**
 * Return the grapheme boundary after byte i.
 * @param f (const TextField*)
 * @param i (u32)
 * @return (u32)
 */
static u32 next_g(const TextField* f, u32 i) {
    return i < f->text.n ? (u32)uc_next_grapheme(ftext(f), i) : i;
}

/**
 * Tell whether byte i belongs to a word: letters, digits, "_" and all of non-ASCII.
 * @param f (const TextField*)
 * @param i (u32)
 * @return (bool)
 */
static bool word_ch(const TextField* f, u32 i) {
    u8 c = (u8)f->text.p[i];
    return c >= 128 || ch_alpha(c) || ch_digit(c) || c == '_';
}

/**
 * Return the start of the word before byte i.
 * @param f (const TextField*)
 * @param i (u32)
 * @return (u32)
 */
static u32 word_left(const TextField* f, u32 i) {
    while (i && !word_ch(f, i - 1))
        i--;
    while (i && word_ch(f, i - 1))
        i--;
    return i;
}

/**
 * Return the end of the word after byte i.
 * @param f (const TextField*)
 * @param i (u32)
 * @return (u32)
 */
static u32 word_right(const TextField* f, u32 i) {
    u32 n = (u32)f->text.n;
    while (i < n && !word_ch(f, i))
        i++;
    while (i < n && word_ch(f, i))
        i++;
    return i;
}

/**
 * Store the bytes of the word at off, or of one other character.
 * @param f (const TextField*)
 * @param off (u32)
 * @param a (u32*)
 * @param b (u32*)
 * @return (void)
 */
void field_word_at(const TextField* f, u32 off, u32* a, u32* b) {
    u32 n = (u32)f->text.n;
    if (!n) {
        *a = *b = 0;
        return;
    }
    if (off >= n)
        off = prev_g(f, n);
    bool w = word_ch(f, off);
    *a     = off;
    *b     = off;
    if (!w) {
        *b = next_g(f, off);
        return;
    }
    while (*a && word_ch(f, *a - 1))
        (*a)--;
    while (*b < n && word_ch(f, *b))
        (*b)++;
}

/**
 * Delete the selection, or bytes [a, b) when there is none.
 * @param f (TextField*)
 * @param a (u32)
 * @param b (u32)
 * @return (void)
 */
static void erase(TextField* f, u32 a, u32 b) {
    if (f->caret != f->anchor) {
        a = MIN(f->caret, f->anchor);
        b = MAX(f->caret, f->anchor);
        push_undo(f, OP_OTHER);
    } else {
        if (a == b)
            return;
        push_undo(f, OP_DELETE);
    }
    splice(f, a, b, S(""));
}

typedef enum { M_LEFT, M_RIGHT, M_WLEFT, M_WRIGHT, M_HOME, M_END } Move;

static const struct {
    const char* cmd;
    u8 move;
} moves[] = {
    {"moveLeft", M_LEFT},
    {"moveBackward", M_LEFT},
    {"moveRight", M_RIGHT},
    {"moveForward", M_RIGHT},
    {"moveWordLeft", M_WLEFT},
    {"moveWordBackward", M_WLEFT},
    {"moveWordRight", M_WRIGHT},
    {"moveWordForward", M_WRIGHT},
    {"moveToBeginningOfLine", M_HOME},
    {"moveToLeftEndOfLine", M_HOME},
    {"moveToBeginningOfParagraph", M_HOME},
    {"moveToBeginningOfDocument", M_HOME},
    {"scrollToBeginningOfDocument", M_HOME},
    {"moveUp", M_HOME},
    {"moveParagraphBackward", M_HOME},
    {"moveToEndOfLine", M_END},
    {"moveToRightEndOfLine", M_END},
    {"moveToEndOfParagraph", M_END},
    {"moveToEndOfDocument", M_END},
    {"scrollToEndOfDocument", M_END},
    {"moveDown", M_END},
    {"moveParagraphForward", M_END},
};

static const struct {
    const char* cmd;
    u8 move;
} deletes[] = {
    {"deleteBackward", M_LEFT},
    {"deleteBackwardByDecomposingPreviousCharacter", M_LEFT},
    {"deleteForward", M_RIGHT},
    {"deleteWordBackward", M_WLEFT},
    {"deleteWordForward", M_WRIGHT},
    {"deleteToBeginningOfLine", M_HOME},
    {"deleteToBeginningOfParagraph", M_HOME},
    {"deleteToEndOfLine", M_END},
    {"deleteToEndOfParagraph", M_END},
};

/**
 * Return the byte a movement of the caret leads to.
 * @param f (const TextField*)
 * @param m (u8)
 * @return (u32)
 */
static u32 target(const TextField* f, u8 m) {
    switch (m) {
    case M_LEFT:
        return prev_g(f, f->caret);
    case M_RIGHT:
        return next_g(f, f->caret);
    case M_WLEFT:
        return word_left(f, f->caret);
    case M_WRIGHT:
        return word_right(f, f->caret);
    case M_HOME:
        return 0;
    default:
        return (u32)f->text.n;
    }
}

/**
 * Run an editing command given by its AppKit name; false when it is not one.
 * @param f (TextField*)
 * @param cmd (const char*)
 * @return (bool)
 */
bool field_command(TextField* f, const char* cmd) {
    Str c       = str_c(cmd);
    bool extend = false;
    field_unmark(f);
    static const char suffix[] = "AndModifySelection";
    if (str_ends(c, str_c(suffix))) {
        extend = true;
        c.n -= sizeof suffix - 1;
    }
    for (size_t i = 0; i < ARRAY_LEN(moves); i++)
        if (str_eq(c, str_c(moves[i].cmd))) {
            u8 m   = moves[i].move;
            u32 to = target(f, m);
            if (!extend && f->caret != f->anchor && m <= M_RIGHT)
                to = m == M_LEFT ? MIN(f->caret, f->anchor) : MAX(f->caret, f->anchor);
            f->caret = to;
            if (!extend)
                f->anchor = to;
            f->blink0  = now_ms();
            f->last_op = OP_NONE;
            return true;
        }
    if (extend)
        return false;
    for (size_t i = 0; i < ARRAY_LEN(deletes); i++)
        if (str_eq(c, str_c(deletes[i].cmd))) {
            u32 t = target(f, deletes[i].move);
            erase(f, MIN(t, f->caret), MAX(t, f->caret));
            return true;
        }
    if (str_eq(c, S("selectAll"))) {
        f->anchor  = 0;
        f->caret   = (u32)f->text.n;
        f->last_op = OP_NONE;
        return true;
    }
    if (str_eq(c, S("undo")) || str_eq(c, S("redo"))) {
        bool u = c.p[0] == 'u';
        if (u ? !f->undo.n : !f->redo.n)
            return true;
        FieldState cur = snapshot(f);
        restore(f, u ? vec_pop(&f->undo) : vec_pop(&f->redo));
        if (u)
            vec_push(&f->redo, cur);
        else
            vec_push(&f->undo, cur);
        f->last_op = OP_NONE;
        f->blink0  = now_ms();
        return true;
    }
    if (str_eq(c, S("transpose"))) {
        u32 at = f->caret == f->text.n ? prev_g(f, f->caret) : f->caret, a = prev_g(f, at),
            e = next_g(f, at);
        if (f->caret != f->anchor || a == at || at == e)
            return true;
        Buf t = {0};
        buf_puts(&t, str_sub(ftext(f), at, e));
        buf_puts(&t, str_sub(ftext(f), a, at));
        push_undo(f, OP_OTHER);
        splice(f, a, e, buf_str(&t));
        buf_free(&t);
        return true;
    }
    return false;
}

/**
 * Convert an offset in UTF-16 units to bytes, at most the length of s.
 * @param s (Str)
 * @param u16_off (size_t)
 * @return (u32)
 */
u32 off8_from16(Str s, size_t u16_off) {
    const char *p = s.p, *e = s.p + s.n;
    size_t u = 0;
    while (p < e && u < u16_off)
        u += utf8_next(&p, e) >= 0x10000 ? 2 : 1;
    return (u32)(p - s.p);
}
