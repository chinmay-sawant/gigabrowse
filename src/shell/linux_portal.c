#include "linux_app.h"
#include "linux_bus.h"
#include <poll.h>
#include <stdio.h>

static struct {
    DBusConnection* c;
    int fd, dark;
    u32 asked[2];
    bool has_accent;
    Color accent;
    char path[256];
    bool answered, failed;
    VEC(char*) files;
} bus = {.fd = -1, .dark = -1};

static const char* const portal_name = "org.freedesktop.portal.Desktop";
static const char* const portal_path = "/org/freedesktop/portal/desktop";
static const char* const settings    = "org.freedesktop.portal.Settings";
static const char* const looks       = "org.freedesktop.appearance";

/**
 * Append an entry with a simple value to a table of options.
 * @param it (DBusIter*) an array of {sv}
 * @param key (const char*)
 * @param type (int) T_BOOL or T_STRING
 * @param value (const void*) a pointer to it
 * @return (void)
 */
static void put_option(DBusIter* it, const char* key, int type, const void* value) {
    DBusIter pair, v;
    const char form[2] = {(char)type, 0};
    g_dbus.message_iter_open_container(it, T_PAIR, NULL, &pair);
    bus_put_text(&pair, key);
    g_dbus.message_iter_open_container(&pair, T_VARIANT, form, &v);
    g_dbus.message_iter_append_basic(&v, type, value);
    g_dbus.message_iter_close_container(&pair, &v);
    g_dbus.message_iter_close_container(it, &pair);
}

/**
 * Send a message and free it.
 * @param m (DBusMessage*)
 * @return (u32) its serial
 */
static u32 post(DBusMessage* m) {
    u32 serial = 0;
    g_dbus.connection_send(bus.c, m, &serial);
    g_dbus.connection_flush(bus.c);
    g_dbus.message_unref(m);
    return serial;
}

/**
 * Send a message, free it and wait for the answer.
 * @param m (DBusMessage*)
 * @param ms (int)
 * @return (DBusMessage*) to be freed; NULL when it failed
 */
static DBusMessage* call(DBusMessage* m, int ms) {
    DBusError e;
    g_dbus.error_init(&e);
    DBusMessage* r = g_dbus.connection_send_with_reply_and_block(bus.c, m, ms, &e);
    if (!r)
        LOGI("portal", "%s: %s", e.name ? e.name : "?", e.message ? e.message : "");
    g_dbus.error_free(&e);
    g_dbus.message_unref(m);
    return r;
}

/**
 * Take a setting of the desktop.
 * @param accent (bool) the accent color, else whether it is dark
 * @param it (DBusIter*) its value
 * @return (void)
 */
static void look(bool accent, DBusIter* it) {
    int type = bus_unwrap(it);
    if (!accent && type == T_U32) {
        u32 v = 0;
        g_dbus.message_iter_get_basic(it, &v);
        bus.dark = v == 1;
    } else if (accent && type == T_STRUCT) {
        f64 rgb[3] = {-1, -1, -1};
        DBusIter in;
        g_dbus.message_iter_recurse(it, &in);
        for (int i = 0; i < 3 && g_dbus.message_iter_get_arg_type(&in) == T_DOUBLE; i++) {
            g_dbus.message_iter_get_basic(&in, &rgb[i]);
            g_dbus.message_iter_next(&in);
        }
        bus.has_accent =
            rgb[0] >= 0 && rgb[1] >= 0 && rgb[2] >= 0 && rgb[0] <= 1 && rgb[1] <= 1 && rgb[2] <= 1;
        bus.accent = (Color){(f32)rgb[0], (f32)rgb[1], (f32)rgb[2], 1};
    }
}

/**
 * Take the answer of the panel for files.
 * @param it (DBusIter*) a number, 0 for a choice, then a table
 * @return (void)
 */
static void chosen(DBusIter* it) {
    u32 failed = 1;
    if (g_dbus.message_iter_get_arg_type(it) == T_U32)
        g_dbus.message_iter_get_basic(it, &failed);
    bus.answered = true;
    if (failed || !g_dbus.message_iter_next(it) || g_dbus.message_iter_get_arg_type(it) != T_ARRAY)
        return;
    DBusIter pairs, pair, list;
    g_dbus.message_iter_recurse(it, &pairs);
    for (; g_dbus.message_iter_get_arg_type(&pairs) == T_PAIR; g_dbus.message_iter_next(&pairs)) {
        g_dbus.message_iter_recurse(&pairs, &pair);
        if (strcmp(bus_get_text(&pair), "uris") != 0 || bus_unwrap(&pair) != T_ARRAY)
            continue;
        g_dbus.message_iter_recurse(&pair, &list);
        while (g_dbus.message_iter_get_arg_type(&list) == T_STRING && bus.files.n < 1000)
            vec_push(&bus.files, str_dupz(str_c(bus_get_text(&list))));
    }
}

/**
 * Handle a message that has come.
 * @param m (DBusMessage*)
 * @return (bool) whether the look of the desktop may have changed
 */
static bool handle(DBusMessage* m) {
    DBusIter it;
    int type   = g_dbus.message_get_type(m);
    u32 answer = type == T_REPLY || type == T_ERROR ? g_dbus.message_get_reply_serial(m) : 0;
    if (!g_dbus.message_iter_init(m, &it))
        return false;
    for (int i = 0; i < 2; i++)
        if (answer && answer == bus.asked[i]) {
            bus.asked[i] = 0;
            if (type == T_REPLY)
                look(i == 1, &it);
            return true;
        }
    if (g_dbus.message_is_signal(m, "org.freedesktop.portal.Request", "Response")) {
        const char* path = g_dbus.message_get_path(m);
        if (path && bus.path[0] && !strcmp(path, bus.path))
            chosen(&it);
    } else if (g_dbus.message_is_signal(m, settings, "SettingChanged") &&
               !strcmp(bus_get_text(&it), looks)) {
        const char* key = bus_get_text(&it);
        if (!strcmp(key, "color-scheme") || !strcmp(key, "accent-color")) {
            look(key[0] == 'a', &it);
            return true;
        }
    }
    return false;
}

/**
 * Handle all that has come over the bus.
 * @return (bool) whether the look of the desktop may have changed
 */
static bool take_all(void) {
    DBusMessage* m;
    bool changed = false;
    if (!g_dbus.connection_read_write(bus.c, 0)) {
        portal_stop();
        bus.answered = true;
        return false;
    }
    while (bus.c && (m = g_dbus.connection_pop_message(bus.c))) {
        changed |= handle(m);
        ax_news(m);
        secret_news(m);
        g_dbus.message_unref(m);
    }
    return changed;
}

/**
 * Handle what has come over the bus.
 * @return (void)
 */
void portal_pump(void) {
    if (bus.c && take_all())
        plat_apply_theme(app.prof.set.theme);
}

/**
 * Ask for a setting; the answer comes later.
 * @param key (const char*)
 * @return (u32) the serial of the question
 */
static u32 ask_look(const char* key) {
    DBusIter it;
    DBusMessage* m = g_dbus.message_new_method_call(portal_name, portal_path, settings, "Read");
    g_dbus.message_iter_init_append(m, &it);
    bus_put_text(&it, looks);
    bus_put_text(&it, key);
    return post(m);
}

/**
 * Connect to the bus of the session and ask how the desktop looks. The start of the program waits a
 * moment for the answer, so that the first picture is right, but not for a portal that has to be
 * started first.
 * @return (void)
 */
void portal_start(void) {
    DBusError e;
    if (!getenv("DBUS_SESSION_BUS_ADDRESS") || !bus_load())
        return;
    g_dbus.error_init(&e);
    bus.c = g_dbus.bus_get_private(0, &e);
    g_dbus.error_free(&e);
    if (!bus.c)
        return;
    g_dbus.connection_set_exit_on_disconnect(bus.c, 0);
    if (!g_dbus.connection_get_unix_fd(bus.c, &bus.fd))
        bus.fd = -1;
    g_dbus.bus_add_match(bus.c,
                         "type='signal',interface='org.freedesktop.portal.Settings',"
                         "member='SettingChanged',arg0='org.freedesktop.appearance'",
                         NULL);
    g_dbus.bus_add_match(bus.c,
                         "type='signal',interface='org.freedesktop.portal.Request',"
                         "member='Response'",
                         NULL);
    ax_start(bus.c);
    bus.asked[0] = ask_look("color-scheme");
    bus.asked[1] = ask_look("accent-color");
    for (f64 end = now_ms() + 50; bus.c && bus.asked[0] && now_ms() < end;) {
        g_dbus.connection_read_write(bus.c, 10);
        take_all();
    }
}

/**
 * Leave the bus.
 * @return (void)
 */
void portal_stop(void) {
    ax_stop();
    ax_start(NULL);
    if (bus.c) {
        g_dbus.connection_close(bus.c);
        g_dbus.connection_unref(bus.c);
    }
    bus.c  = NULL;
    bus.fd = -1;
}

/**
 * Return the descriptor to wait on.
 * @return (int) -1 without a bus
 */
int portal_fd(void) { return bus.fd; }

/**
 * Return the connection to the bus of the session.
 * @return (void*) a DBusConnection, or NULL
 */
void* portal_bus(void) { return bus.c; }

/**
 * Send a message of another file and free it.
 * @param message (void*) a DBusMessage
 * @return (u32) its serial
 */
u32 portal_send(void* message) { return post(message); }

/**
 * Wait shortly for the bus while pages stand still. The display server gets its answers, or the
 * desktop would take the browser for hung.
 * @param ms (int)
 * @return (bool) false when the display is gone or the program is to end
 */
bool portal_wait(int ms) {
    struct pollfd f[2] = {{bus.fd, POLLIN, 0}, {g_screen ? g_screen->fd() : -1, POLLIN, 0}};
    poll(f, 2, ms);
    portal_pump();
    return !app_ending() && (!g_screen || g_screen->pump());
}

/**
 * Tell whether the desktop is dark.
 * @return (int) 1 dark, 0 light, -1 unknown
 */
int portal_dark(void) { return bus.dark; }

/**
 * Tell the accent color of the desktop.
 * @param out (Color*)
 * @return (bool) false when it has none
 */
bool portal_accent(Color* out) {
    if (bus.has_accent)
        *out = bus.accent;
    return bus.has_accent;
}

/**
 * Append the types that a page asks for as the filter of the panel.
 * @param options (DBusIter*)
 * @param accept (Str) as in the attribute of that name
 * @return (void)
 */
static void put_filter(DBusIter* options, Str accept) {
    DBusIter pair, v, list, one, rules, rule;
    g_dbus.message_iter_open_container(options, T_PAIR, NULL, &pair);
    bus_put_text(&pair, "filters");
    g_dbus.message_iter_open_container(&pair, T_VARIANT, "a(sa(us))", &v);
    g_dbus.message_iter_open_container(&v, T_ARRAY, "(sa(us))", &list);
    for (int all = 0; all < 2; all++) {
        Str left = all ? S("*") : accept;
        g_dbus.message_iter_open_container(&list, T_STRUCT, NULL, &one);
        bus_put_text(&one, all ? "All files" : "Files for this page");
        g_dbus.message_iter_open_container(&one, T_ARRAY, "(us)", &rules);
        while (left.n) {
            ptrdiff_t comma = str_find_ch(left, ',');
            Str type        = str_trim(comma < 0 ? left : str_sub(left, 0, (size_t)comma));
            left            = comma < 0 ? S("") : str_sub(left, (size_t)comma + 1, left.n);
            u32 mime        = str_find_ch(type, '/') >= 0;
            char* text      = NULL;
            Buf b           = {0};
            buf_puts(&b, type.n && type.p[0] == '.' ? S("*") : S(""));
            buf_puts(&b, type);
            text = str_dupz(buf_str(&b));
            buf_free(&b);
            if (type.n && strlen(text) >= type.n && bus_clean(text)) {
                g_dbus.message_iter_open_container(&rules, T_STRUCT, NULL, &rule);
                g_dbus.message_iter_append_basic(&rule, T_U32, &mime);
                bus_put_text(&rule, text);
                g_dbus.message_iter_close_container(&rules, &rule);
            }
            free(text);
        }
        g_dbus.message_iter_close_container(&one, &rules);
        g_dbus.message_iter_close_container(&list, &one);
    }
    g_dbus.message_iter_close_container(&v, &list);
    g_dbus.message_iter_close_container(&pair, &v);
    g_dbus.message_iter_close_container(options, &pair);
}

/**
 * Tell whether the panel for files has been answered.
 * @return (bool)
 */
static bool panel_done(void) {
    portal_pump();
    return bus.answered;
}

/**
 * Let the user choose files in the panel of the desktop, with pages standing still.
 * @param p (PWin*)
 * @param f (const AskFile*)
 * @param name (const char*) of a new file, as it is offered
 * @param accept (Str) what a page asks for
 * @param each (void (*)(void*, Str)) gets every path
 * @param ud (void*)
 * @return (int) how many; -1: there is no portal
 */
int portal_choose(PWin* p, const AskFile* f, const char* name, Str accept, void (*each)(void*, Str),
                  void* ud) {
    DBusIter it, options;
    if (!bus.c)
        return -1;
    DBusMessage* m = g_dbus.message_new_method_call(portal_name, portal_path,
                                                    "org.freedesktop.portal.FileChooser",
                                                    f->save ? "SaveFile" : "OpenFile");
    u32 yes        = 1;
    g_dbus.message_iter_init_append(m, &it);
    bus_put_text(&it, g_screen->parent(p));
    bus_put_text(&it, f->save ? "Save as" : f->dirs ? "Open a folder" : "Open a file");
    g_dbus.message_iter_open_container(&it, T_ARRAY, "{sv}", &options);
    if (f->multiple)
        put_option(&options, "multiple", T_BOOL, &yes);
    if (f->dirs)
        put_option(&options, "directory", T_BOOL, &yes);
    if (f->save && bus_clean(name))
        put_option(&options, "current_name", T_STRING, &name);
    if (str_trim(accept).n && accept.n < 4096)
        put_filter(&options, accept);
    g_dbus.message_iter_close_container(&it, &options);
    bus.answered   = false;
    bus.path[0]    = 0;
    DBusMessage* r = call(m, 5000);
    if (!r)
        return -1;
    if (g_dbus.message_iter_init(r, &it))
        snprintf(bus.path, sizeof bus.path, "%s", bus_get_text(&it));
    g_dbus.message_unref(r);
    if (!bus.path[0])
        return -1;
    ask_wait(p->w, panel_done);
    if (!bus.answered && bus.c)
        post(g_dbus.message_new_method_call(portal_name, bus.path, "org.freedesktop.portal.Request",
                                            "Close"));
    bus.path[0] = 0;
    int n       = 0;
    for (size_t i = 0; i < bus.files.n; i++) {
        Str url = str_c(bus.files.p[i]);
        Buf b   = {0};
        if (str_starts(url, S("file:///")))
            url_percent_decode(str_sub(url, 7, url.n), &b);
        if (b.n && !memchr(b.p, 0, b.n)) {
            each(ud, buf_str(&b));
            n++;
        }
        buf_free(&b);
        free(bus.files.p[i]);
    }
    bus.files.n = 0;
    return n;
}

/**
 * Show a file in the file manager.
 * @param path (const char*)
 * @return (bool) false when there is none that can
 */
bool portal_show_file(const char* path) {
    DBusIter it, list;
    Buf url = {0};
    if (!bus.c)
        return false;
    DBusMessage* m = g_dbus.message_new_method_call("org.freedesktop.FileManager1",
                                                    "/org/freedesktop/FileManager1",
                                                    "org.freedesktop.FileManager1", "ShowItems");
    buf_puts(&url, S("file://"));
    url_percent_encode(str_c(path), "path", &url);
    buf_putc(&url, 0);
    g_dbus.message_iter_init_append(m, &it);
    g_dbus.message_iter_open_container(&it, T_ARRAY, "s", &list);
    bus_put_text(&list, url.p);
    g_dbus.message_iter_close_container(&it, &list);
    bus_put_text(&it, "");
    DBusMessage* r = call(m, 3000);
    buf_free(&url);
    if (r)
        g_dbus.message_unref(r);
    return r != NULL;
}
