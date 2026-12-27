#include "linux_cursor.h"
#include "os.h"
#include <stdio.h>

static const char* const names[][2] = {[CUR_CONTEXT_MENU]  = {"context-menu", "left_ptr"},
                                       [CUR_HELP]          = {"help", "question_arrow"},
                                       [CUR_POINTER]       = {"pointer", "hand2"},
                                       [CUR_PROGRESS]      = {"progress", "left_ptr_watch"},
                                       [CUR_WAIT]          = {"wait", "watch"},
                                       [CUR_CELL]          = {"cell", "plus"},
                                       [CUR_CROSSHAIR]     = {"crosshair", "cross"},
                                       [CUR_TEXT]          = {"text", "xterm"},
                                       [CUR_VERTICAL_TEXT] = {"vertical-text", "xterm"},
                                       [CUR_ALIAS]         = {"alias", "dnd-link"},
                                       [CUR_COPY]          = {"copy", "dnd-copy"},
                                       [CUR_MOVE]          = {"move", "fleur"},
                                       [CUR_NO_DROP]       = {"no-drop", "circle"},
                                       [CUR_NOT_ALLOWED]   = {"not-allowed", "crossed_circle"},
                                       [CUR_GRAB]          = {"grab", "openhand"},
                                       [CUR_GRABBING]      = {"grabbing", "fleur"},
                                       [CUR_E_RESIZE]      = {"e-resize", "right_side"},
                                       [CUR_N_RESIZE]      = {"n-resize", "top_side"},
                                       [CUR_NE_RESIZE]     = {"ne-resize", "top_right_corner"},
                                       [CUR_NW_RESIZE]     = {"nw-resize", "top_left_corner"},
                                       [CUR_S_RESIZE]      = {"s-resize", "bottom_side"},
                                       [CUR_SE_RESIZE]     = {"se-resize", "bottom_right_corner"},
                                       [CUR_SW_RESIZE]     = {"sw-resize", "bottom_left_corner"},
                                       [CUR_W_RESIZE]      = {"w-resize", "left_side"},
                                       [CUR_EW_RESIZE]     = {"ew-resize", "sb_h_double_arrow"},
                                       [CUR_NS_RESIZE]     = {"ns-resize", "sb_v_double_arrow"},
                                       [CUR_NESW_RESIZE]   = {"nesw-resize", "top_right_corner"},
                                       [CUR_NWSE_RESIZE]   = {"nwse-resize", "bottom_right_corner"},
                                       [CUR_COL_RESIZE]    = {"col-resize", "sb_h_double_arrow"},
                                       [CUR_ROW_RESIZE]    = {"row-resize", "sb_v_double_arrow"},
                                       [CUR_ALL_SCROLL]    = {"all-scroll", "fleur"},
                                       [CUR_ZOOM_IN]       = {"zoom-in", "plus"},
                                       [CUR_ZOOM_OUT]      = {"zoom-out", "plus"}};

/**
 * Return the name of a shape in today's themes.
 * @param css (int) a CUR_ value
 * @return (const char*)
 */
const char* cursor_name(int css) {
    const char* n = css >= 0 && (size_t)css < ARRAY_LEN(names) ? names[css][0] : NULL;
    return n ? n : "default";
}

/**
 * Return the name of a shape in X11 and old themes.
 * @param css (int) a CUR_ value
 * @return (const char*)
 */
const char* cursor_old_name(int css) {
    const char* n = css >= 0 && (size_t)css < ARRAY_LEN(names) ? names[css][1] : NULL;
    return n ? n : "left_ptr";
}

/**
 * Return the size of the pointer that the user has set.
 * @return (int) points
 */
int cursor_size(void) {
    const char* v = getenv("XCURSOR_SIZE");
    int n         = v ? atoi(v) : 0;
    return n >= 8 && n <= 256 ? n : 24;
}

/**
 * Read a number out of a cursor file.
 * @param b (const Buf*)
 * @param at (size_t)
 * @return (u32) 0 after the end
 */
static u32 word(const Buf* b, size_t at) {
    u32 v = 0;
    if (at + 4 <= b->n)
        memcpy(&v, b->p + at, 4);
    return v;
}

/**
 * Take the picture of the size that fits best out of a file in the Xcursor format.
 * @param b (const Buf*)
 * @param size (int)
 * @param out (CursorPic*)
 * @return (bool)
 */
static bool parse(const Buf* b, int size, CursorPic* out) {
    if (b->n < 16 || memcmp(b->p, "Xcur", 4))
        return false;
    u32 head = word(b, 4), n = MIN(word(b, 12), 4096u), best = 0;
    int off = 1 << 30;
    for (u32 i = 0; i < n; i++) {
        size_t at = (size_t)head + (size_t)i * 12;
        int far   = abs((int)MIN(word(b, at + 4), 4096u) - size);
        if (word(b, at) == 0xfffd0002u && far < off) {
            off  = far;
            best = word(b, at + 8);
        }
    }
    u32 w = word(b, (size_t)best + 16), h = word(b, (size_t)best + 20);
    size_t px = (size_t)best + 36, bytes = (size_t)w * h * 4;
    if (!best || !w || !h || w > 512 || h > 512 || px + bytes > b->n)
        return false;
    *out = (CursorPic){xmalloc(bytes), (int)w, (int)h, (int)MIN(word(b, (size_t)best + 24), w - 1),
                       (int)MIN(word(b, (size_t)best + 28), h - 1)};
    memcpy(out->px, b->p + px, bytes);
    return true;
}

/**
 * Look for a shape in a theme, then in the one that it is based on.
 * @param theme (const char*)
 * @param name (const char*)
 * @param size (int)
 * @param deep (int) how many themes to go on
 * @param out (CursorPic*)
 * @return (bool)
 */
static bool from_theme(const char* theme, const char* name, int size, int deep, CursorPic* out) {
    const char *home = os_folder(OS_HOME), *data = getenv("XDG_DATA_HOME");
    char base[4][600], path[900], next[128] = "";
    snprintf(base[0], sizeof base[0], "%s%s/icons", data ? data : home,
             data ? "" : "/.local/share");
    snprintf(base[1], sizeof base[1], "%s/.icons", home);
    snprintf(base[2], sizeof base[2], "/usr/share/icons");
    snprintf(base[3], sizeof base[3], "/usr/local/share/icons");
    if (strchr(theme, '/'))
        return false;
    for (size_t i = 0; i < ARRAY_LEN(base); i++) {
        Buf b = {0};
        snprintf(path, sizeof path, "%s/%s/cursors/%s", base[i], theme, name);
        bool ok = file_read(path, &b) && parse(&b, size, out);
        b.n     = 0;
        snprintf(path, sizeof path, "%s/%s/index.theme", base[i], theme);
        if (!ok && !next[0] && file_read(path, &b)) {
            buf_putc(&b, 0);
            const char* at = strstr(b.p, "\nInherits=");
            if (at)
                snprintf(next, sizeof next, "%.*s", (int)strcspn(at + 10, ",;\r\n"), at + 10);
        }
        buf_free(&b);
        if (ok)
            return true;
    }
    return next[0] && deep > 0 && from_theme(next, name, size, deep - 1, out);
}

/**
 * Load a shape from the theme of the user, or from the usual ones.
 * @param css (int) a CUR_ value
 * @param size (int) device pixels
 * @param out (CursorPic*)
 * @return (bool)
 */
bool cursor_load(int css, int size, CursorPic* out) {
    const char* mine         = getenv("XCURSOR_THEME");
    const char* const from[] = {mine && *mine ? mine : "default",
                                "default",
                                "Adwaita",
                                "breeze",
                                "breeze_cursors",
                                "Yaru",
                                "DMZ-White",
                                "hicolor"};
    for (size_t i = 0; i < ARRAY_LEN(from); i++)
        if (from_theme(from[i], cursor_name(css), size, 4, out) ||
            from_theme(from[i], cursor_old_name(css), size, 4, out))
            return true;
    return css != CUR_DEFAULT && cursor_load(CUR_DEFAULT, size, out);
}
