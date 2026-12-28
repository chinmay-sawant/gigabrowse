#include "dev.h"
#include <stdio.h>

/**
 * Read a number of a call that is a place or a distance.
 * @param c (const DevCall*)
 * @param key (const char*)
 * @return (f32)
 */
static f32 num(const DevCall* c, const char* key) {
    return (f32)CLAMP(json_num(c->p, key, 0), -1e6, 1e6);
}

/**
 * Take the mouse to a place, unless it is there: a press moves nothing.
 * @param p (Page*)
 * @param m (const MouseInfo*)
 * @param anyway (bool) the tool says that it moves
 * @return (void)
 */
static void move_to(Page* p, const MouseInfo* m, bool anyway) {
    static struct {
        int page;
        u32 doc;
        f32 x, y;
    } last;

    const int page = page_serial(p);
    const u32 doc  = page_document_id(p);
    if (!anyway && last.page == page && last.doc == doc && last.x == m->x && last.y == m->y)
        return;
    last.page = page;
    last.doc  = doc;
    last.x    = m->x;
    last.y    = m->y;
    PG(page_mouse_move(p, m));
}

/**
 * Tell whether a tool leads the drags of a tab: one that begins waits for what the tool says.
 * @param tab (int)
 * @return (bool)
 */
static bool drags_held(int tab) {
    EACH_SESSION(s)
    if (s->tab == tab && s->drags)
        return true;
    return false;
}

/**
 * Input.dispatchMouseEvent.
 * @param c (DevCall*)
 * @return (void)
 */
static void mouse(DevCall* c) {
    static const char* const names[] = {"left", "middle", "right", "back", "forward"};
    Page* p                          = c->t->page;
    Str type = json_text(c->p, "type"), button = json_text(c->p, "button");
    int mods    = (int)json_num(c->p, "modifiers", 0);
    f32 zoom    = page_zoom(p);
    MouseInfo m = {.x       = num(c, "x") * zoom,
                   .y       = num(c, "y") * zoom,
                   .buttons = (int)json_num(c->p, "buttons", 0),
                   .detail  = (int)json_num(c->p, "clickCount", 0),
                   .alt     = mods & 1,
                   .ctrl    = mods & 2,
                   .meta    = mods & 4,
                   .shift   = mods & 8};
    m.screen_x  = m.x;
    m.screen_y  = m.y;
    for (int i = 0; i < 5; i++)
        if (str_eq(button, str_c(names[i])))
            m.button = i;
    if (str_eq(type, S("mouseMoved"))) {
        m.detail = drags_held(c->t->id) ? MOUSE_DRAG_HELD : 0;
        move_to(p, &m, true);
        if (!page_is_far(p))
            dev_drags_look(c->t);
    } else if (str_eq(type, S("mousePressed")) || str_eq(type, S("mouseReleased"))) {
        bool down = str_eq(type, S("mousePressed"));
        if (down && !json_get(c->p, "buttons"))
            m.buttons = m.button == 0 ? 1 : m.button == 1 ? 4 : 2;
        move_to(p, &m, false);
        PG(page_mouse_button(p, &m, down));
    } else if (str_eq(type, S("mouseWheel"))) {
        m.wheel_x = num(c, "deltaX") * zoom;
        m.wheel_y = num(c, "deltaY") * zoom;
        move_to(p, &m, false);
        PG(page_wheel(p, &m));
    } else
        dev_fail(c, "Unknown type of mouse event");
}

/**
 * Return the editing command that a key means, as AppKit would name it, or NULL.
 * @param key (Str)
 * @param mods (int)
 * @return (const char*)
 */
static const char* command_of(Str key, int mods) {
    static const struct {
        const char *key, *plain, *shift, *meta;
    } keys[] = {{"Enter", "insertNewline", "insertLineBreak", NULL},
                {"Tab", "insertTab", "insertBacktab", NULL},
                {"Escape", "cancelOperation", "cancelOperation", NULL},
                {"Backspace", "deleteBackward", "deleteBackward", "deleteToBeginningOfLine"},
                {"Delete", "deleteForward", "deleteForward", NULL},
                {"ArrowLeft", "moveLeft", "moveLeftAndModifySelection", "moveToBeginningOfLine"},
                {"ArrowRight", "moveRight", "moveRightAndModifySelection", "moveToEndOfLine"},
                {"ArrowUp", "moveUp", "moveUpAndModifySelection", "moveToBeginningOfDocument"},
                {"ArrowDown", "moveDown", "moveDownAndModifySelection", "moveToEndOfDocument"},
                {"Home", "scrollToBeginningOfDocument",
                 "moveToBeginningOfDocumentAndModifySelection", NULL},
                {"End", "scrollToEndOfDocument", "moveToEndOfDocumentAndModifySelection", NULL},
                {"PageUp", "scrollPageUp", "pageUpAndModifySelection", NULL},
                {"PageDown", "scrollPageDown", "pageDownAndModifySelection", NULL}};

    static const struct {
        char key;
        const char* command;
    } letters[] = {{'a', "selectAll"}, {'c', "copy"}, {'v', "paste"}, {'x', "cut"}, {'z', "undo"}};

    for (size_t i = 0; i < ARRAY_LEN(keys); i++)
        if (str_eq(key, str_c(keys[i].key)))
            return mods & 4 && keys[i].meta ? keys[i].meta
                   : mods & 8               ? keys[i].shift
                                            : keys[i].plain;
    for (size_t i = 0; mods & 4 && key.n == 1 && i < ARRAY_LEN(letters); i++)
        if ((key.p[0] | 32) == letters[i].key)
            return letters[i].command;
    return NULL;
}

/**
 * Input.dispatchDragEvent, about the drag that began in the page: the mouse takes it along.
 * @param c (DevCall*)
 * @return (void)
 */
static void drag(DevCall* c) {
    const Str type = json_text(c->p, "type");
    const f32 zoom = page_zoom(c->t->page);
    const int mods = (int)json_num(c->p, "modifiers", 0);
    MouseInfo m    = {.x       = num(c, "x") * zoom,
                      .y       = num(c, "y") * zoom,
                      .buttons = 1,
                      .alt     = mods & 1,
                      .ctrl    = mods & 2,
                      .meta    = mods & 4,
                      .shift   = mods & 8};
    m.screen_x     = m.x;
    m.screen_y     = m.y;
    if (str_eq(type, S("dragCancel"))) {
        const KeyInfo k = {.key = S("Escape"), .code = S("Escape"), .keycode = 27};
        PG(page_key(c->t->page, &k, true); page_edit_command(c->t->page, "cancelOperation"));
        return;
    }
    m.detail = str_eq(type, S("dragEnter")) ? MOUSE_DRAG_ENTERS : 0;
    move_to(c->t->page, &m, true);
    if (str_eq(type, S("drop"))) {
        m.buttons = 0;
        PG(page_mouse_button(c->t->page, &m, false));
    }
}

/**
 * Carry out an editing command.
 * @param c (DevCall*)
 * @param p (Page*)
 * @param command (Str)
 * @return (void)
 */
static void edit(DevCall* c, Page* p, Str command) {
    const bool clip =
        str_eq(command, S("copy")) || str_eq(command, S("cut")) || str_eq(command, S("paste"));
    char name[80];
    if (clip && !c->t->win->owner->context) {
        dev_fail(c, "The clipboard is not for tools outside of browser contexts");
        return;
    }
    snprintf(name, sizeof name, STR_FMT, STR_ARG(str_cut(command, 79)));
    PG(page_edit_command(p, name));
}

/**
 * Carry out the editing commands that a tool sends with a key.
 * @param c (DevCall*)
 * @param p (Page*)
 * @return (bool) false: there are none
 */
static bool run_commands(DevCall* c, Page* p) {
    const Json* l = json_get(c->p, "commands");
    for (const Json* e = l ? l->child : NULL; e; e = e->next)
        edit(c, p, e->text);
    return l && l->child;
}

/**
 * Input.dispatchKeyEvent.
 * @param c (DevCall*)
 * @return (void)
 */
static void key(DevCall* c) {
    Page* p  = c->t->page;
    Str type = json_text(c->p, "type"), text = json_text(c->p, "text");
    int mods  = (int)json_num(c->p, "modifiers", 0);
    KeyInfo k = {.key     = json_text(c->p, "key"),
                 .code    = json_text(c->p, "code"),
                 .keycode = (int)json_num(c->p, "windowsVirtualKeyCode", 0),
                 .alt     = mods & 1,
                 .ctrl    = mods & 2,
                 .meta    = mods & 4,
                 .shift   = mods & 8,
                 .repeat  = json_true(c->p, "autoRepeat")};
    bool down = str_eq(type, S("keyDown")) || str_eq(type, S("rawKeyDown"));
    PG(page_focus(p, true));
    if (str_eq(type, S("keyUp"))) {
        PG(page_key(p, &k, false));
        return;
    }
    if (!down && !str_eq(type, S("char"))) {
        dev_fail(c, "Unknown type of key event");
        return;
    }
    if (down)
        PG(page_key(p, &k, true));
    if (down && run_commands(c, p))
        return;
    const char* command = down ? command_of(k.key, mods) : NULL;
    if (command)
        edit(c, p, str_c(command));
    else if (text.n && (u8)text.p[0] >= 0x20 && !(mods & 6))
        PG(page_insert_text(p, text, false));
}

/**
 * Input.insertText.
 * @param c (DevCall*)
 * @return (void)
 */
static void insert_text(DevCall* c) {
    PG(page_focus(c->t->page, true); page_insert_text(c->t->page, json_text(c->p, "text"), false));
}

const DevMethod dev_input_methods[] = {{"Input.dispatchMouseEvent", mouse},
                                       {"Input.dispatchDragEvent", drag},
                                       {"Input.dispatchKeyEvent", key},
                                       {"Input.insertText", insert_text},
                                       {0}};
