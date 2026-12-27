#include "../../tools/diskimage.h"
#include "../../src/shell/release.h"
#include "../../src/shell/remove.h"
#undef app
#include "../test.h"
#include <copyfile.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#pragma clang diagnostic ignored "-Wdeprecated-declarations"

static char g_dir[300];

/**
 * Return the path of something in the test's folder; valid for the next three calls.
 * @param rel (const char*)
 * @return (const char*)
 */
static const char* at(const char* rel) {
    static char b[4][700];
    static int k;
    k = (k + 1) & 3;
    snprintf(b[k], sizeof b[k], "%s/%s", g_dir, rel);
    return b[k];
}

/**
 * Run a program of the system.
 * @param ud (void*) unused
 * @param args (char* const*)
 * @return (bool)
 */
static bool run(void* ud, char* const* args) {
    pid_t pid;
    int st;
    UNUSED(ud);
    return !posix_spawn(&pid, args[0], NULL, NULL, args, environ) && waitpid(pid, &st, 0) == pid &&
           !st;
}

/**
 * Make a small signed application.
 * @param path (const char*)
 * @param version (const char*)
 * @param id (const char*)
 * @return (void)
 */
static void make_app(const char* path, const char* version, const char* id) {
    char part[900];
    static const char* const folders[] = {"", "/Contents", "/Contents/MacOS"};
    removefile(path, NULL, REMOVEFILE_RECURSIVE);
    for (size_t i = 0; i < ARRAY_LEN(folders); i++) {
        snprintf(part, sizeof part, "%s%s", path, folders[i]);
        CHECK(!mkdir(part, 0755));
    }
    snprintf(part, sizeof part, "%s/Contents/MacOS/" APP_PROGRAM, path);
    CHECK(!copyfile("/usr/bin/true", part, NULL, COPYFILE_DATA) && !chmod(part, 0755));
    Buf b = {0};
    buf_printf(&b,
               "{\"CFBundleExecutable\"=\"" APP_PROGRAM "\";\"CFBundleIdentifier\"=\"%s\";"
               "\"CFBundlePackageType\"=\"APPL\";\"CFBundleShortVersionString\"=\"%s\";}",
               id, version);
    CFDataRef d            = CFDataCreate(NULL, (const UInt8*)b.p, (CFIndex)b.n);
    CFPropertyListRef list = CFPropertyListCreateWithData(NULL, d, 0, NULL, NULL);
    b.n                    = 0;
    CHECK(list != NULL);
    if (list)
        put_plist(list, &b);
    CFRelease(d);
    snprintf(part, sizeof part, "%s/Contents/Info.plist", path);
    CHECK(file_write(part, buf_str(&b)));
    buf_free(&b);
    CHECK(run(NULL, (char*[]){"/usr/bin/codesign", "--force", "--sign", "-", (char*)path, NULL}));
}

/**
 * Tell which version of an application is somewhere.
 * @param path (const char*)
 * @param version (const char*)
 * @return (bool) it is whole and this one
 */
static bool holds(const char* path, const char* version) { return release_good(path, version); }

/**
 * Read a big-endian 32-bit number.
 * @param p (const char*)
 * @return (u32)
 */
static u32 get32(const char* p) {
    const u8* b = (const u8*)p;
    return (u32)b[0] << 24 | (u32)b[1] << 16 | (u32)b[2] << 8 | b[3];
}

/**
 * Find a record in the file of the Finder, by way of its tree.
 * @param s (Str) the file
 * @param name (const char*)
 * @param what (const char*) four letters
 * @return (Str) its blob
 */
static Str record(Str s, const char* name, const char* what) {
    CHECK(s.n > 8192 && get32(s.p) == 1 && !memcmp(s.p + 4, "Bud1", 4));
    const char* heap  = s.p + 4;
    const char* table = heap + get32(heap + 4);
    const char* toc   = table + 8 + 1024;
    CHECK(get32(toc) == 1 && !memcmp(toc + 4, "\4DSDB", 5));
    const char* tree = heap + (get32(table + 8 + 4 * get32(toc + 9)) & ~31u);
    const char* leaf = heap + (get32(table + 8 + 4 * get32(tree)) & ~31u);
    const u32 n      = get32(leaf + 4);
    CHECK(get32(leaf) == 0 && n == get32(tree + 8));
    const char* p = leaf + 8;
    for (u32 i = 0; i < n; i++) {
        const u32 len = get32(p);
        bool same     = len == strlen(name);
        for (u32 k = 0; same && k < len; k++)
            same = p[4 + 2 * k + 1] == name[k];
        p += 4 + 2 * (size_t)len;
        const bool blob = !memcmp(p + 4, "blob", 4);
        const u32 size  = blob ? get32(p + 8) : 4;
        if (same && !memcmp(p, what, 4))
            return str_n(p + (blob ? 12 : 8), size);
        p += (blob ? 12 : 8) + (size_t)size;
    }
    return S("");
}

/**
 * Have the system find the picture by the alias that the Finder has of it.
 * @param look (Str) the property list of the icons
 * @return (void)
 */
static void follow_alias(Str look) {
    CFDataRef d       = CFDataCreate(NULL, (const UInt8*)look.p, (CFIndex)look.n);
    CFDictionaryRef l = CFPropertyListCreateWithData(NULL, d, 0, NULL, NULL);
    CFDataRef alias   = l ? CFDictionaryGetValue(l, CFSTR("backgroundImageAlias")) : NULL;
    CFDataRef mark    = alias ? CFURLCreateBookmarkDataFromAliasRecord(NULL, alias) : NULL;
    Boolean stale;
    CFURLRef u =
        mark ? CFURLCreateByResolvingBookmarkData(NULL, mark,
                                                  kCFBookmarkResolutionWithoutUIMask |
                                                      kCFBookmarkResolutionWithoutMountingMask,
                                                  NULL, NULL, &stale, NULL)
             : NULL;
    char path[1200] = "";
    if (u)
        CFURLGetFileSystemRepresentation(u, true, (UInt8*)path, sizeof path);
    if (!str_ends(str_c(path), S("/" DISK_FOLDER "/" DISK_FILE)))
        fprintf(stderr, "the alias leads to \"%s\"\n", path);
    CHECK(str_ends(str_c(path), S("/" DISK_FOLDER "/" DISK_FILE)) && !access(path, R_OK));
    CHECK(!alias || memmem(CFDataGetBytePtr(alias), (size_t)CFDataGetLength(alias), g_dir,
                           strlen(g_dir)) == NULL);
    if (u)
        CFRelease(u);
    if (mark)
        CFRelease(mark);
    if (l)
        CFRelease(l);
    CFRelease(d);
}

/**
 * Look at the picture behind the icons: two of them, for screens of either kind, both 640 points
 * wide.
 * @param path (const char*)
 * @return (void)
 */
static void look_at_ground(const char* path) {
    CFURLRef u         = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8*)path,
                                                                 (CFIndex)strlen(path), false);
    CGImageSourceRef s = CGImageSourceCreateWithURL(u, NULL);
    CHECK(s && CGImageSourceGetCount(s) == 2);
    for (size_t i = 0; s && i < CGImageSourceGetCount(s); i++) {
        CFDictionaryRef d = CGImageSourceCopyPropertiesAtIndex(s, i, NULL);
        f64 wide = 0, dpi = 0;
        CFNumberGetValue(CFDictionaryGetValue(d, kCGImagePropertyPixelWidth), kCFNumberDoubleType,
                         &wide);
        CFNumberGetValue(CFDictionaryGetValue(d, kCGImagePropertyDPIWidth), kCFNumberDoubleType,
                         &dpi);
        CHECK(fabs(wide / dpi * 72 - DISK_W) < .01);
        CFRelease(d);
    }
    if (s)
        CFRelease(s);
    CFRelease(u);
}

/**
 * Make an image and read all that is on it.
 * @return (void)
 */
static void image(void) {
    char link[200] = "", path[900];
    u8 info[32]    = {0};
    Buf b          = {0};
    make_app(at("made/" APP_NAME ".app"), release_info.version, APP_ID);
    CHECK(disk_make(at("made/" APP_NAME ".app"), at("app.dmg"), false, run, NULL));
    mkdir(at("disk"), 0755);
    if (!run(NULL, (char*[]){"/usr/bin/hdiutil", "attach", "-quiet", "-nobrowse", "-noautoopen",
                             "-readonly", "-mountpoint", (char*)at("disk"), (char*)at("app.dmg"),
                             NULL})) {
        CHECK(!"the image can be opened");
        return;
    }
    CHECK(holds(at("disk/" APP_NAME ".app"), release_info.version));
    CHECK(readlink(at("disk/Applications"), link, sizeof link - 1) == 13 &&
          !strcmp(link, "/Applications"));
    CHECK(getxattr(at("disk"), XATTR_FINDERINFO_NAME, info, sizeof info, 0, 0) == 32 &&
          info[8] & 4);
    CHECK(file_read(at("disk/.VolumeIcon.icns"), &b) && !memcmp(b.p, "icns", 4) &&
          get32(b.p + 4) == b.n);
    look_at_ground(at("disk/" DISK_FOLDER "/" DISK_FILE));
    b.n = 0;
    CHECK(file_read(at("disk/.DS_Store"), &b));
    Str places = buf_str(&b), one = record(places, APP_NAME ".app", "Iloc"),
        two = record(places, "Applications", "Iloc");
    CHECK(one.n == 16 && get32(one.p) == DISK_APP_X && get32(one.p + 4) == DISK_ICON_Y);
    CHECK(two.n == 16 && get32(two.p) == DISK_LINK_X && get32(two.p + 4) == DISK_ICON_Y);
    CHECK(str_find(record(places, ".", "bwsp"), S("{640, 428}}")) > 0);
    follow_alias(record(places, ".", "icvp"));
    snprintf(path, sizeof path, "%s", at("disk/" APP_NAME ".app"));
    CHECK(install_place(path, at("home")) == PLACE_IMAGE);

    char to[1200];
    const char* why;
    const char* const folders[] = {at("from-image"), NULL};
    CHECK(install_copy(path, folders, to, &why) && holds(to, release_info.version));
    CHECK(run(NULL, (char*[]){"/usr/bin/hdiutil", "detach", "-quiet", (char*)at("disk"), NULL}));
    buf_free(&b);
}

/**
 * Count what is in a folder, hidden or not.
 * @param rel (const char*)
 * @return (int)
 */
static int count(const char* rel) {
    int n    = 0;
    OsDir* d = os_dir_open(at(rel));
    while (d && os_dir_next(d))
        n++;
    os_dir_close(d);
    return n;
}

/**
 * Move an application from Downloads, over nothing, an older one, a newer one, something else, and
 * where nothing may be written; what is there is whole at any time.
 * @return (void)
 */
static void moving(void) {
    static const char mark[] = "0083;00000000;Browser;";
    char to[1200], from[700], place[800];
    const char* why;
    snprintf(from, sizeof from, "%s", at("home/Downloads/" APP_NAME ".app"));
    make_app(from, release_info.version, APP_ID);
    CHECK(!setxattr(from, "com.apple.quarantine", mark, sizeof mark - 1, 0, 0));
    CHECK(install_place(from, at("home")) == PLACE_DOWNLOADS);
    CHECK(install_place(at("home/Applications/" APP_NAME ".app"), at("home")) == PLACE_FINE);
    CHECK(install_place(at("home/Downloads-old/" APP_NAME ".app"), at("home")) == PLACE_FINE);

    const char* const shut[] = {at("shut"), NULL};
    mkdir(at("shut"), 0500);
    CHECK(!install_copy(from, shut, to, &why) && *why && count("shut") == 0);

    char apps[700], closed[700];
    snprintf(apps, sizeof apps, "%s", at("apps"));
    snprintf(closed, sizeof closed, "%s", at("shut"));
    const char* const folders[] = {closed, apps, NULL};
    snprintf(place, sizeof place, "%s/" APP_NAME ".app", apps);
    CHECK(install_copy(from, folders, to, &why) && !strcmp(to, place));
    CHECK(holds(place, release_info.version) && holds(from, release_info.version));
    CHECK(getxattr(place, "com.apple.quarantine", NULL, 0, 0, 0) < 0 && count("apps") == 1);

    make_app(place, "0.0.1", APP_ID);
    CHECK(install_copy(from, folders, to, &why) && holds(place, release_info.version));
    CHECK(count("apps") == 1);
    make_app(place, "99.1", APP_ID);
    CHECK(install_copy(from, folders, to, &why) && !strcmp(to, place) && holds(place, "99.1"));
    make_app(place, "1", "org.example.other");
    CHECK(!install_copy(from, folders, to, &why) && *why && count("apps") == 1);
    CHECK(!access(place, F_OK));

    make_app(place, "0.0.1", APP_ID);
    char spoilt[900];
    snprintf(spoilt, sizeof spoilt, "%s/Contents/MacOS/" APP_PROGRAM, from);
    CHECK(file_write(spoilt, S("not what was signed")));
    CHECK(!install_copy(from, folders, to, &why) && *why && holds(place, "0.0.1"));
    CHECK(count("apps") == 1);
}

/**
 * Make a file with its folders.
 * @param rel (const char*)
 * @return (void)
 */
static void put_file(const char* rel) {
    char dir[700];
    snprintf(dir, sizeof dir, "%s", at(rel));
    *strrchr(dir, '/') = 0;
    CHECK(os_make_dirs(dir) && file_write(at(rel), S("x")));
}

/**
 * Tell whether something is there.
 * @param rel (const char*)
 * @return (bool)
 */
static bool there(const char* rel) { return !access(at(rel), F_OK); }

/**
 * Remove the application alone, then with what was kept in it: what belongs to others stays where
 * it is, and all that goes is in the Trash of the test's own home.
 * @return (void)
 */
static void removing(void) {
    static const char* const ours[] = {
        "gone/Library/Application Support/" APP_FOLDER "/history",
        "gone/Library/Caches/" APP_FOLDER "/page",
        "gone/Library/Preferences/" APP_ID ".plist",
        "gone/Library/Saved Application State/" APP_ID ".savedState/window",
    };
    static const char* const others[] = {
        "gone/Library/Application Support/Other/file", "gone/Library/Caches/Other/file",
        "gone/Library/Caches/" APP_FOLDER " Old/file", "gone/Library/Preferences/other.plist",
        "gone/Downloads/film.mp4"};
    char bundle[700], home[700];
    RemoveList l = {0};
    for (size_t i = 0; i < ARRAY_LEN(ours); i++)
        put_file(ours[i]);
    for (size_t i = 0; i < ARRAY_LEN(others); i++)
        put_file(others[i]);
    snprintf(home, sizeof home, "%s", at("gone"));
    snprintf(bundle, sizeof bundle, "%s", at("gone/Applications/" APP_NAME ".app"));
    CHECK(!mkdir(at("gone/Applications"), 0755));
    make_app(bundle, release_info.version, APP_ID);

    CHECK(remove_can() == REMOVE_NOT_HERE);
    snprintf(release_info.bundle, sizeof release_info.bundle, "%s", bundle);
    setenv("HOME", home, 1);
    CHECK(remove_can() == REMOVE_YES);
    chmod(at("gone/Applications"), 0500);
    CHECK(remove_can() == REMOVE_BY_HAND);
    chmod(at("gone/Applications"), 0755);

    remove_list(bundle, home, false, &l);
    CHECK(l.n == 1 && !strcmp(l.p[0], bundle));
    remove_list_free(&l);
    remove_list(bundle, home, true, &l);
    CHECK(l.n == 5 && !strcmp(l.p[4], bundle));
    drive_file = "a script";
    CHECK(!remove_to_trash(at("apps/" APP_NAME ".app")) && there("apps/" APP_NAME ".app"));
    CHECK(!remove_to_trash(at("gone/../apps/" APP_NAME ".app")));
    for (size_t i = 0; i < l.n; i++)
        CHECK(remove_to_trash(l.p[i]));
    remove_list_free(&l);
    remove_list(bundle, home, true, &l);
    CHECK(l.n == 0);
    for (size_t i = 0; i < ARRAY_LEN(ours); i++)
        CHECK(!there(ours[i]));
    for (size_t i = 0; i < ARRAY_LEN(others); i++)
        CHECK(there(others[i]));
    CHECK(there("gone/.Trash/" APP_FOLDER " 0/history") && there("gone/.Trash/" APP_FOLDER " 1"));
    CHECK(holds(at("gone/.Trash/" APP_NAME ".app 0"), release_info.version));
    remove_finish();
    unsetenv("HOME");
    CHECK(!remove_to_trash("/nowhere"));
    drive_file             = NULL;
    release_info.bundle[0] = 0;
}

/**
 * Test it.
 * @return (int)
 */
int main(void) {
    alarm(300);
    snprintf(g_dir, sizeof g_dir, "/tmp/test_install.XXXXXX");
    CHECK(mkdtemp(g_dir) != NULL);
    char real[300];
    CHECK(realpath(g_dir, real) != NULL);
    snprintf(g_dir, sizeof g_dir, "%s", real);
    snprintf(release_info.version, sizeof release_info.version, APP_VERSION);
    static const char* const make[] = {"made", "home", "home/Downloads", "apps"};
    for (size_t i = 0; i < ARRAY_LEN(make); i++)
        CHECK(!mkdir(at(make[i]), 0755));
    image();
    moving();
    removing();
    chmod(at("shut"), 0700);
    removefile(g_dir, NULL, REMOVEFILE_RECURSIVE);
    TEST_DONE();
}
