#ifndef WPTRUN_INPUT_H
#define WPTRUN_INPUT_H
#include "wptrun_tabs.h"

typedef struct Special {
    u16 cp, vk;
    const char *key, *code, *cmd, *shift_cmd;
} Special;

static const Special specials[] = {
    {0xE003, 8, "Backspace", "Backspace", "deleteBackward", NULL},
    {0xE004, 9, "Tab", "Tab", "insertTab", "insertBacktab"},
    {0xE005, 12, "Clear", "NumLock", NULL, NULL},
    {0xE006, 13, "Enter", "Enter", "insertNewline", "insertLineBreak"},
    {0xE007, 13, "Enter", "NumpadEnter", "insertNewline", "insertLineBreak"},
    {0xE008, 16, "Shift", "ShiftLeft", NULL, NULL},
    {0xE009, 17, "Control", "ControlLeft", NULL, NULL},
    {0xE00A, 18, "Alt", "AltLeft", NULL, NULL},
    {0xE00B, 19, "Pause", "Pause", NULL, NULL},
    {0xE00C, 27, "Escape", "Escape", "cancelOperation", NULL},
    {0xE00D, 32, " ", "Space", NULL, NULL},
    {0xE00E, 33, "PageUp", "PageUp", "scrollPageUp", "pageUpAndModifySelection"},
    {0xE00F, 34, "PageDown", "PageDown", "scrollPageDown", "pageDownAndModifySelection"},
    {0xE010, 35, "End", "End", "scrollToEndOfDocument", "moveToEndOfDocumentAndModifySelection"},
    {0xE011, 36, "Home", "Home", "scrollToBeginningOfDocument",
     "moveToBeginningOfDocumentAndModifySelection"},
    {0xE012, 37, "ArrowLeft", "ArrowLeft", "moveLeft", "moveLeftAndModifySelection"},
    {0xE013, 38, "ArrowUp", "ArrowUp", "moveUp", "moveUpAndModifySelection"},
    {0xE014, 39, "ArrowRight", "ArrowRight", "moveRight", "moveRightAndModifySelection"},
    {0xE015, 40, "ArrowDown", "ArrowDown", "moveDown", "moveDownAndModifySelection"},
    {0xE016, 45, "Insert", "Insert", NULL, NULL},
    {0xE017, 46, "Delete", "Delete", "deleteForward", NULL},
    {0xE03D, 91, "Meta", "MetaLeft", NULL, NULL},
    {0xE031, 112, "F1", "F1", NULL, NULL},
    {0xE032, 113, "F2", "F2", NULL, NULL},
    {0xE033, 114, "F3", "F3", NULL, NULL},
    {0xE034, 115, "F4", "F4", NULL, NULL},
    {0xE035, 116, "F5", "F5", NULL, NULL},
    {0xE036, 117, "F6", "F6", NULL, NULL},
    {0xE037, 118, "F7", "F7", NULL, NULL},
    {0xE038, 119, "F8", "F8", NULL, NULL},
    {0xE039, 120, "F9", "F9", NULL, NULL},
    {0xE03A, 121, "F10", "F10", NULL, NULL},
    {0xE03B, 122, "F11", "F11", NULL, NULL},
    {0xE03C, 123, "F12", "F12", NULL, NULL},
    {0xE050, 16, "Shift", "ShiftRight", NULL, NULL},
    {0xE051, 17, "Control", "ControlRight", NULL, NULL},
    {0xE052, 18, "Alt", "AltRight", NULL, NULL},
    {0xE053, 91, "Meta", "MetaRight", NULL, NULL}};

/**
 * Return true for a character that needs Shift on a US keyboard.
 * @param c (u32)
 * @return (bool)
 */
static bool shifted(u32 c) {
    return (c >= 'A' && c <= 'Z') ||
           (c > 32 && c < 127 && strchr("~!@#$%^&*()_+{}|:\"<>?", (int)c));
}

/**
 * Fill in key, code and key code of a printable character, as a US keyboard has them.
 * @param cp (u32)
 * @param key (char*)
 * @param code (char*)
 * @param code_size (size_t)
 * @return (KeyInfo)
 */
static KeyInfo printable_key(u32 cp, char* key, char* code, size_t code_size) {
    static const char upper[] = "~!@#$%^&*()_+{}|:\"<>?", lower[] = "`1234567890-=[]\\;',./";

    static const struct {
        char c;
        u8 vk;
        const char* code;
    } punct[] = {{'`', 192, "Backquote"},   {'-', 189, "Minus"},        {'=', 187, "Equal"},
                 {'[', 219, "BracketLeft"}, {']', 221, "BracketRight"}, {'\\', 220, "Backslash"},
                 {';', 186, "Semicolon"},   {'\'', 222, "Quote"},       {',', 188, "Comma"},
                 {'.', 190, "Period"},      {'/', 191, "Slash"},        {' ', 32, "Space"}};

    KeyInfo k     = {0};
    const char* u = cp > 32 && cp < 127 ? strchr(upper, (int)cp) : NULL;
    int base      = u ? lower[u - upper] : (int)cp;
    if (cp < 128 && ch_alpha((int)cp)) {
        k.keycode = (int)(cp & ~32u);
        snprintf(code, code_size, "Key%c", (char)k.keycode);
    } else if (ch_digit(base)) {
        k.keycode = base;
        snprintf(code, code_size, "Digit%c", base);
    }
    for (size_t i = 0; i < ARRAY_LEN(punct); i++)
        if (punct[i].c == base) {
            k.keycode = punct[i].vk;
            snprintf(code, code_size, "%s", punct[i].code);
        }
    k.key  = str_n(key, (size_t)utf8_put(key, cp));
    k.code = str_c(code);
    return k;
}

/**
 * Return the state of a modifier key, NULL for any other key code.
 * @param vk (int)
 * @return (bool*)
 */
static bool* modifier_state(int vk) {
    switch (vk) {
    case 16:
        return &ch.shift;
    case 17:
        return &ch.ctrl;
    case 18:
        return &ch.alt;
    case 91:
        return &ch.meta;
    default:
        return NULL;
    }
}

/**
 * Run the editing command that Command or Control with a character stands for.
 * @param cp (u32)
 * @return (void)
 */
static void shortcut(u32 cp) {
    static const struct {
        char c;
        const char *cmd, *shift_cmd;
    } commands[] = {{'a', "selectAll", NULL},           {'c', "copy", NULL},   {'x', "cut", NULL},
                    {'v', "paste", "pasteAsPlainText"}, {'z', "undo", "redo"}, {'y', "redo", NULL}};

    u32 letter = cp < 128 ? (u32)ch_lower((int)cp) : cp;
    for (size_t i = 0; i < ARRAY_LEN(commands); i++)
        if ((u32)commands[i].c == letter)
            page_edit_command(ch.input, ch.shift && commands[i].shift_cmd ? commands[i].shift_cmd
                                                                          : commands[i].cmd);
}

/**
 * Return the table entry of a WebDriver key value or a control character, NULL for printable ones.
 * @param cp (u32)
 * @return (const Special*)
 */
static const Special* special_of(u32 cp) {
    if (cp == '\n' || cp == '\r')
        cp = 0xE006;
    if (cp == '\t')
        cp = 0xE004;
    if (cp == '\b')
        cp = 0xE003;
    for (size_t i = 0; i < ARRAY_LEN(specials); i++)
        if (specials[i].cp == cp)
            return &specials[i];
    return NULL;
}

/**
 * Press or release one key and do what it does in an editable field.
 * @param cp (u32)
 * @param down (bool)
 * @return (void)
 */
static void key_press(u32 cp, bool down) {
    KeyInfo k        = {0};
    const Special* s = special_of(cp);
    char key[5] = {0}, code[24] = {0};
    if (s) {
        k         = (KeyInfo){.key = str_c(s->key), .code = str_c(s->code), .keycode = s->vk};
        bool* mod = modifier_state(s->vk);
        if (mod)
            *mod = down;
    } else
        k = printable_key(cp, key, code, sizeof code);
    k.shift = ch.shift;
    k.ctrl  = ch.ctrl;
    k.alt   = ch.alt;
    k.meta  = ch.meta;
    page_key(ch.input, &k, down);
    if (!down)
        return;
    if (s && s->vk != 32) {
        const char* command = ch.shift && s->shift_cmd ? s->shift_cmd : s->cmd;
        if (command)
            page_edit_command(ch.input, command);
    } else if (ch.ctrl || ch.meta)
        shortcut(cp);
    else
        page_insert_text(ch.input, s ? S(" ") : k.key, false);
}

/**
 * Release every modifier that is held down.
 * @return (void)
 */
static void release_modifiers(void) {
    static const u32 keys[] = {0xE008, 0xE009, 0xE00A, 0xE03D};
    for (size_t i = 0; i < ARRAY_LEN(keys); i++)
        if (*modifier_state(special_of(keys[i])->vk))
            key_press(keys[i], false);
}

/**
 * Type a string as WebDriver's Element Send Keys does: a modifier stays down until it comes again,
 * until the null key (U+E000) or until the end.
 * @param text (Str)
 * @return (void)
 */
static void type_keys(Str text) {
    for (const char *p = text.p, *end = text.p + text.n; p < end;) {
        u32 cp = utf8_next(&p, end);
        if (cp == 0xE000) {
            release_modifiers();
            continue;
        }
        if (cp == 0xE008 || cp == 0xE009 || cp == 0xE00A || cp == 0xE03D) {
            key_press(cp, !*modifier_state(special_of(cp)->vk));
            continue;
        }
        bool with_shift = shifted(cp) && !ch.shift;
        if (with_shift)
            key_press(0xE008, true);
        key_press(cp, true);
        key_press(cp, false);
        if (with_shift)
            key_press(0xE008, false);
    }
    release_modifiers();
}

/**
 * Return a mouse event at the present position with the present modifiers.
 * @param button (int)
 * @return (MouseInfo)
 */
static MouseInfo mouse(int button) {
    return (MouseInfo){.x        = ch.x,
                       .y        = ch.y,
                       .page_x   = ch.x,
                       .page_y   = ch.y,
                       .screen_x = ch.x,
                       .screen_y = ch.y,
                       .button   = button,
                       .buttons  = ch.buttons,
                       .detail   = ch.clicks,
                       .shift    = ch.shift,
                       .ctrl     = ch.ctrl,
                       .alt      = ch.alt,
                       .meta     = ch.meta};
}

/**
 * Move the mouse to a point of the viewport.
 * @param x (f32)
 * @param y (f32)
 * @return (void)
 */
static void mouse_to(f32 x, f32 y) {
    MouseInfo m;
    f32 dx = x - ch.x, dy = y - ch.y;
    ch.x = x;
    ch.y = y;
    m    = mouse(0);
    m.dx = dx;
    m.dy = dy;
    page_mouse_move(ch.input, &m);
}

/**
 * Press or release a button; quick presses at one place count as double clicks.
 * @param button (int)
 * @param down (bool)
 * @return (void)
 */
static void mouse_button(int button, bool down) {
    static const int bit[] = {1, 4, 2, 8, 16};
    int b                  = bit[CLAMP(button, 0, 4)];
    f64 now                = now_ms();
    if (down) {
        ch.clicks =
            now - ch.down_t < 500 && fabsf(ch.x - ch.down_x) < 4 && fabsf(ch.y - ch.down_y) < 4
                ? ch.clicks + 1
                : 1;
        ch.down_t = now;
        ch.down_x = ch.x;
        ch.down_y = ch.y;
        ch.buttons |= b;
    } else
        ch.buttons &= ~b;
    MouseInfo m = mouse(button);
    page_mouse_button(ch.input, &m, down);
}

/**
 * Return the file input that has the focus, and in *in the page it is in. NULL: none has it.
 * @param p (Page*)
 * @param depth (int)
 * @param in (Page**)
 * @return (Element*)
 */
static Element* focused_file(Page* p, int depth, Page** in) {
    Element* e = page_focused(p);
    if (e && control_type(e) == CTL_FILE) {
        *in = p;
        return e;
    }
    if (depth < 20)
        for (int i = 0; i < page_nframes(p); i++)
            if ((e = focused_file(page_frame(p, i), depth + 1, in)))
                return e;
    return NULL;
}

/**
 * Choose files in the file input that has the focus. paths: one per line. false: none has it.
 * @param paths (Str)
 * @return (bool)
 */
static bool choose_files(Str paths) {
    Page* in   = NULL;
    Element* e = focused_file(ch.input, 0, &in);
    Str v[16];
    int n = 0;
    while (paths.n && n < (int)ARRAY_LEN(v)) {
        ptrdiff_t k = str_find_ch(paths, '\n');
        v[n++]      = str_sub(paths, 0, k < 0 ? paths.n : (size_t)k);
        paths       = k < 0 ? S("") : str_sub(paths, (size_t)k + 1, paths.n);
    }
    if (e)
        page_set_files(in, e, v, n);
    return e != NULL;
}
#endif
