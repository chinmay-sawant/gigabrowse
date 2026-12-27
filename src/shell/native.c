#include "native.h"
#include "import.h"
#include "os.h"
#include "unicode.h"
#include "vault.h"
#include <stdio.h>

bool native_everywhere;

/**
 * Tell whether a text can be the name of a program: small letters, digits, _ and single dots.
 * @param name (Str)
 * @return (bool)
 */
bool native_name_ok(Str name) {
    bool dot = true;
    for (size_t i = 0; i < name.n; i++) {
        const char c = name.p[i];
        if (c == '.' ? dot : !((c >= 'a' && c <= 'z') || ch_digit(c) || c == '_'))
            return false;
        dot = c == '.';
    }
    return !dot && name.n < NATIVE_NAME;
}

/**
 * Free what a manifest has said.
 * @param a (NativeApp*)
 * @return (void)
 */
void native_app_free(NativeApp* a) {
    free(a->name);
    free(a->about);
    free(a->program);
    *a = (NativeApp){0};
}

/**
 * Tell whether a manifest names an extension among those that may talk with the program. There are
 * no patterns for that.
 * @param list (const Json*)
 * @param id (Str)
 * @return (bool)
 */
static bool is_named(const Json* list, Str id) {
    char origin[64];
    snprintf(origin, sizeof origin, "chrome-extension://" STR_FMT "/", STR_ARG(str_cut(id, 40)));
    for (const Json* x = list && list->type == JSON_ARRAY ? list->child : NULL; x; x = x->next)
        if (x->type == JSON_STRING && str_eq(x->text, str_c(origin)))
            return true;
    return false;
}

/**
 * Read a manifest.
 * @param json (Str)
 * @param name (Str) the one that it has to have
 * @param id (Str) the extension that asks
 * @param out (NativeApp*) filled for NATIVE_FOUND only
 * @return (NativeFind)
 */
NativeFind native_read(Str json, Str name, Str id, NativeApp* out) {
    enum { VALUES = 4096 };

    Arena a          = {0};
    const Json* j    = json.n <= NATIVE_FILE ? json_parse_most(&a, json, VALUES) : NULL;
    const Str path   = json_text(j, "path");
    const bool right = native_name_ok(name) && str_eq(json_text(j, "name"), name) &&
                       str_eq(json_text(j, "type"), S("stdio")) && os_is_path(path) &&
                       str_find_ch(path, 0) < 0 && path.n < 4096;
    NativeFind found = !right                                          ? NATIVE_MISSING
                       : !is_named(json_get(j, "allowed_origins"), id) ? NATIVE_BARRED
                                                                       : NATIVE_FOUND;
    if (found == NATIVE_FOUND)
        *out = (NativeApp){str_dupz(name), str_dupz(str_cut(json_text(j, "description"), 200)),
                           str_dupz(path)};
    arena_free(&a);
    return found;
}

/**
 * Read the manifest at a path, if there is one.
 * @param path (const char*)
 * @param name (Str)
 * @param id (Str)
 * @param out (NativeApp*)
 * @return (NativeFind)
 */
static NativeFind look_at(const char* path, Str name, Str id, NativeApp* out) {
    Buf real = {0}, text = {0}, program = {0};
    OsStat is;
    NativeFind found = NATIVE_MISSING;
    if (!os_exists(path))
        return found;
    if (!native_sound(path, false, &real)) {
        buf_free(&real);
        return NATIVE_UNSOUND;
    }
    const int fd = os_open(real.p, OS_READ | OS_NOFOLLOW);
    if (fd >= 0 && os_stat_fd(fd, &is) && is.file && is.size <= NATIVE_FILE) {
        buf_reserve(&text, NATIVE_FILE + 1);
        const ptrdiff_t n = os_read(fd, text.p, NATIVE_FILE + 1);
        found             = native_read(str_n(text.p, n > 0 ? (size_t)n : 0), name, id, out);
    }
    if (fd >= 0)
        os_close(fd);
    if (found == NATIVE_FOUND && !native_sound(out->program, true, &program)) {
        found = os_exists(out->program) ? NATIVE_UNSOUND : NATIVE_MISSING;
        native_app_free(out);
    } else if (found == NATIVE_FOUND) {
        free(out->program);
        out->program = str_dupz(str_c(program.p));
    }
    buf_free(&program);
    buf_free(&real);
    buf_free(&text);
    return found;
}

/**
 * Find the program that has a name: in our own folders first, then in those of browsers whose
 * extensions we can run, because that is where the makers of such programs put their manifests.
 * Only the file with this name is looked at, and only now that an extension wants it.
 * @param name (Str)
 * @param id (Str) the extension that asks
 * @param out (NativeApp*)
 * @return (NativeFind) the best that was found
 */
NativeFind native_find(Str name, Str id, NativeApp* out) {
    static const char* const others[] = {"Chrome", "Brave", "Edge", "Vivaldi", "Arc"};
    char path[4400];
    NativeFind best = NATIVE_MISSING;
    if (!native_name_ok(name))
        return best;

    enum { SYSTEM = ARRAY_LEN(native_folders.system) };

    for (size_t i = 0; i < 1 + SYSTEM + ARRAY_LEN(others); i++) {
        const char* file = !i           ? native_folders.own
                           : i > SYSTEM ? (secrets_live() || native_everywhere
                                               ? os_app_folder(others[i - 1 - SYSTEM])
                                               : NULL)
                                        : (secrets_live() ? native_folders.system[i - 1] : NULL);
        if (!file)
            continue;
        if (!i)
            snprintf(path, sizeof path, "%s/%s", os_folder(OS_DATA), file);
        else if (i <= SYSTEM)
            snprintf(path, sizeof path, "%s", file);
        else
            snprintf(path, sizeof path, "%s/%s/NativeMessagingHosts", os_folder(OS_HOME), file);
        const size_t n = strlen(path);
        snprintf(path + n, sizeof path - n, "/" STR_FMT ".json", STR_ARG(name));
        const NativeFind f = look_at(path, name, id, out);
        if (f == NATIVE_FOUND)
            return f;
        best = MAX(best, f);
    }
    return best;
}

/**
 * Look at the first message of what a program has written.
 * @param in (Str)
 * @param json (Str*)
 * @param used (size_t*)
 * @return (NativeFrame)
 */
NativeFrame native_frame(Str in, Str* json, size_t* used) {
    u32 n;
    Arena a = {0};
    if (in.n < sizeof n)
        return FRAME_MORE;
    memcpy(&n, in.p, sizeof n);
    if (!n || n > NATIVE_IN)
        return FRAME_WRONG;
    if (in.n - sizeof n < n)
        return FRAME_MORE;
    *json         = str_sub(in, sizeof n, sizeof n + n);
    *used         = sizeof n + n;
    const bool ok = utf8_valid(*json) && json_parse_most(&a, *json, NATIVE_IN / 8);
    arena_free(&a);
    return ok ? FRAME_WHOLE : FRAME_WRONG;
}

/**
 * Append a message for a program.
 * @param out (Buf*)
 * @param json (Str)
 * @return (void)
 */
void native_put(Buf* out, Str json) {
    const u32 n = (u32)json.n;
    buf_put(out, &n, sizeof n);
    buf_puts(out, json);
}
