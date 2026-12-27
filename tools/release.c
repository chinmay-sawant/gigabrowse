#include "../src/shell/package.h"
#include "appinfo.h"
#include "diskimage.h"
#include <errno.h>
#include <fcntl.h>
#include <openssl/evp.h>
#include <removefile.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
extern char** environ;

typedef struct Options {
    const char *version, *serial, *from, *days, *sign, *profile;
    bool dry;
} Options;

/**
 * Print what went wrong and end with 1.
 * @param what (const char*)
 * @param path (const char*) or ""
 * @return (void)
 */
static _Noreturn void die(const char* what, const char* path) {
    fprintf(stderr, "release: %s%s%s\n", what, *path ? " " : "", path);
    exit(1);
}

/**
 * Take the options out of the arguments.
 * @param argc (int*)
 * @param argv (char**)
 * @param o (Options*)
 * @return (void)
 */
static void options(int* argc, char** argv, Options* o) {
    const struct {
        const char *name, **to;
    } known[] = {{"--version=", &o->version}, {"--serial=", &o->serial},
                 {"--from=", &o->from},       {"--days=", &o->days},
                 {"--sign=", &o->sign},       {"--profile=", &o->profile}};

    int n = 0;
    for (int i = 0; i < *argc; i++) {
        bool found = !strcmp(argv[i], "--dry-run");
        o->dry |= found;
        for (size_t k = 0; k < ARRAY_LEN(known); k++)
            if (str_starts(str_c(argv[i]), str_c(known[k].name))) {
                *known[k].to = argv[i] + strlen(known[k].name);
                found        = true;
            }
        if (!found && !strncmp(argv[i], "--", 2))
            die("unknown option", argv[i]);
        if (!found)
            argv[n++] = argv[i];
    }
    *argc = n;
}

/**
 * Run a program of the system and wait for it; only prints it with --dry-run.
 * @param o (const Options*)
 * @param args (char* const*) the first is the whole path
 * @return (void)
 */
static void run(const Options* o, char* const* args) {
    pid_t pid;
    int st;
    for (int i = 0; args[i]; i++)
        printf("%s%s", i ? " " : "", args[i]);
    printf("\n");
    fflush(stdout);
    if (o->dry)
        return;
    if (posix_spawn(&pid, args[0], NULL, NULL, args, environ))
        die("cannot run", args[0]);
    if (waitpid(pid, &st, 0) < 0 || st)
        die("failed:", args[0]);
}

/**
 * Make a pair of keys; an existing file is never replaced.
 * @param path (const char*)
 * @return (void)
 */
static void make_keys(const char* path) {
    u8 secret[32], shown[32];
    Buf b = {0};
    if (!update_keys(secret, shown))
        die("no key could be made", "");
    hex_put(&b, secret, 32);
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0 || write(fd, b.p, b.n) != (ssize_t)b.n || fsync(fd) || close(fd))
        die("cannot write", path);
    b.n = 0;
    hex_put(&b, shown, 32);
    printf(STR_FMT "\n", STR_ARG(buf_str(&b)));
    buf_free(&b);
}

/**
 * Read a secret key.
 * @param path (const char*)
 * @param out (u8[32])
 * @return (void)
 */
static void read_key(const char* path, u8 out[32]) {
    Buf b = {0};
    struct stat st;
    if (stat(path, &st) || !file_read(path, &b) || !hex_read(str_trim(buf_str(&b)), out, 32))
        die("no key in", path);
    if (st.st_mode & 077)
        die("others can read the key: chmod 600", path);
    buf_free(&b);
}

/**
 * Return the size that a package has when it is inflated.
 * @param package (Str)
 * @return (i64)
 */
static i64 unpacked_size(Str package) {
    Buf b = {0};
    if (!package_plain(package, PACKAGE_MAX, &b))
        die("the package is damaged", "");
    i64 n = (i64)b.n;
    buf_free(&b);
    return n;
}

/**
 * Write a signed notice about a package.
 * @param o (const Options*)
 * @param key (const char*)
 * @param package (const char*)
 * @param out (const char*)
 * @return (void)
 */
static void make_notice(const Options* o, const char* key, const char* package, const char* out) {
    Notice n = {0};
    Buf data = {0}, text = {0};
    u8 secret[32];
    const char *why, *name = strrchr(package, '/');
    if (!o->version || !o->serial)
        die("a notice needs --version and --serial", "");
    read_key(key, secret);
    if (!file_read(package, &data))
        die("cannot read", package);
    snprintf(n.id, sizeof n.id, APP_ID);
    snprintf(n.platform, sizeof n.platform, "%s", notice_platform());
    snprintf(n.version, sizeof n.version, "%s", o->version);
    snprintf(n.from, sizeof n.from, "%s", o->from ? o->from : "");
    snprintf(n.file, sizeof n.file, "%s", name ? name + 1 : package);
    n.serial   = strtoull(o->serial, NULL, 10);
    n.size     = (i64)data.n;
    n.unpacked = unpacked_size(buf_str(&data));
    n.until    = (i64)time(NULL) + 86400ll * (o->days ? atoi(o->days) : 90);
    EVP_Digest(data.p, data.n, n.sha512, NULL, EVP_sha512(), NULL);
    if (!notice_write(&n, secret, &text, &why))
        die(why, "");
    if (!file_write(out, buf_str(&text)))
        die("cannot write", out);
    buf_free(&data);
    buf_free(&text);
}

/**
 * Check a notice and its package the way the browser does, and print what they say.
 * @param key (const char*) the public one, in hexadecimal
 * @param notice (const char*)
 * @param package (const char*) or NULL
 * @return (void)
 */
static void check(const char* key, const char* notice, const char* package) {
    u8 open_key[32];
    Buf b = {0}, data = {0};
    Notice n;
    const char* why;
    if (!hex_read(str_c(key), open_key, 32))
        die("that is not a public key:", key);
    if (!file_read(notice, &b))
        die("cannot read", notice);
    if (!notice_read(buf_str(&b), open_key, &n, &why))
        die(why, "");
    time_t until = (time_t)n.until;
    printf("%s %s for %s, notice %llu, good until %s", n.id, n.version, n.platform, n.serial,
           ctime(&until));
    if (n.from[0])
        printf("takes back version %s\n", n.from);
    if (package && (!file_read(package, &data) || !package_matches(buf_str(&data), &n)))
        die("The package is not the one that was signed.", "");
    printf("package %s: %lld bytes%s\n", n.file, n.size, package ? ", as signed" : ", not checked");
    buf_free(&b);
    buf_free(&data);
}

/**
 * Sign a list of dangerous sites as it came from its makers.
 * @param o (const Options*)
 * @param key (const char*)
 * @param name (const char*) that of its file in src/shell/danger_lists.c
 * @param list (const char*)
 * @param out (const char*)
 * @return (void)
 */
static void sign_list(const Options* o, const char* key, const char* name, const char* list,
                      const char* out) {
    ListHead h = {.until = (i64)time(NULL) + 86400ll * (o->days ? atoi(o->days) : 30)};
    Buf data = {0}, box = {0};
    u8 secret[32];
    if (!o->serial)
        die("a list needs --serial", "");
    snprintf(h.name, sizeof h.name, "%s", name);
    h.serial = strtoull(o->serial, NULL, 10);
    read_key(key, secret);
    if (!file_read(list, &data))
        die("cannot read", list);
    if (!list_write(&h, buf_str(&data), secret, &box))
        die("cannot sign", list);
    if (!file_write(out, buf_str(&box)))
        die("cannot write", out);
    buf_free(&data);
    buf_free(&box);
}

/**
 * Run a program for disk_make.
 * @param ud (void*) the Options
 * @param args (char* const*)
 * @return (bool) true: run ends the program when it fails
 */
static bool run_for_disk(void* ud, char* const* args) {
    run(ud, args);
    return true;
}

/**
 * Make a disk image and sign it.
 * @param o (Options*)
 * @param app (const char*)
 * @param out (const char*)
 * @return (void)
 */
static void image(Options* o, const char* app, const char* out) {
    if (!disk_make(app, out, o->dry, run_for_disk, o))
        die("cannot make", out);
    if (o->sign)
        run(o, (char*[]){"/usr/bin/codesign", "--sign", (char*)o->sign, "--timestamp", (char*)out,
                         NULL});
}

/**
 * Have Apple look at a disk image, put its answer into the image and check it as a Mac of somebody
 * else would.
 * @param o (const Options*)
 * @param file (const char*)
 * @param app (const char*) the application that was put into it, for the package of the update; or
 * NULL
 * @return (void)
 */
static void notarize(const Options* o, const char* file, const char* app) {
    if (!o->profile)
        die("notarize needs --profile: the name given to notarytool store-credentials", "");
    run(o, (char*[]){"/usr/bin/xcrun", "notarytool", "submit", (char*)file, "--keychain-profile",
                     (char*)o->profile, "--wait", NULL});
    run(o, (char*[]){"/usr/bin/xcrun", "stapler", "staple", (char*)file, NULL});
    run(o, (char*[]){"/usr/bin/xcrun", "stapler", "validate", (char*)file, NULL});
    if (app)
        run(o, (char*[]){"/usr/bin/xcrun", "stapler", "staple", (char*)app, NULL});
    run(o, (char*[]){"/usr/sbin/spctl", "--assess", "--type", "open", "--context",
                     "context:primary-signature", "--verbose", (char*)file, NULL});
}

/**
 * Run one command.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    Options o = {0};
    options(&argc, argv, &o);
    const char* what = argc > 1 ? argv[1] : "";
    if (!strcmp(what, "keys") && argc == 3)
        make_keys(argv[2]);
    else if (!strcmp(what, "pack") && argc == 4) {
        Buf b = {0};
        i64 size;
        const char* why;
        if (!package_make(argv[2], &b, &size, &why))
            die(why, argv[2]);
        if (!file_write(argv[3], buf_str(&b)))
            die("cannot write", argv[3]);
        buf_free(&b);
    } else if (!strcmp(what, "notice") && argc == 5)
        make_notice(&o, argv[2], argv[3], argv[4]);
    else if (!strcmp(what, "list") && argc == 6)
        sign_list(&o, argv[2], argv[3], argv[4], argv[5]);
    else if (!strcmp(what, "check") && (argc == 4 || argc == 5))
        check(argv[2], argv[3], argc == 5 ? argv[4] : NULL);
    else if (!strcmp(what, "image") && argc == 4)
        image(&o, argv[2], argv[3]);
    else if (!strcmp(what, "notarize") && (argc == 3 || argc == 4))
        notarize(&o, argv[2], argc == 4 ? argv[3] : NULL);
    else {
        fprintf(stderr, "usage: release keys FILE | pack APP OUT | notice KEYFILE PACKAGE OUT "
                        "--version=N --serial=N | list KEYFILE NAME LIST OUT --serial=N | check "
                        "KEY NOTICE [PACKAGE] | image APP OUT.dmg "
                        "| notarize FILE.dmg [APP] --profile=NAME\n");
        return 2;
    }
    return 0;
}
