#include "release.h"
#include <errno.h>
#include <fcntl.h>
#include <removefile.h>
#include <signal.h>
#include <stdio.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define STARTS_MAX 2
#define PROOF_S 120

/**
 * Write the path of something in the hidden folder.
 * @param out (char[1200]) 1200 bytes
 * @param leaf (const char*) empty for the folder itself
 * @return (void)
 */
static void path_of(char out[1200], const char* leaf) {
    const char* name = strrchr(release_info.bundle, '/');
    snprintf(out, 1200, "%.*s/.%s.update%s%s", (int)(name ? name - release_info.bundle : 0),
             release_info.bundle, name ? name + 1 : "", *leaf ? "/" : "", leaf);
}

/**
 * Write what has become of the update.
 * @param s (const Stage*)
 * @return (bool)
 */
static bool stage_write(const Stage* s) {
    static const char* const names[] = {"none", "ready", "trial", "failed"};
    char part[1200], to[1200];
    Buf b = {0};
    path_of(part, "state.part");
    path_of(to, "state");
    buf_printf(&b, "%s %s %d %s\n", names[s->phase], s->version, s->starts, s->by);
    bool ok = file_write(part, buf_str(&b)) && !rename(part, to);
    buf_free(&b);
    return ok;
}

/**
 * Read what has become of an update; nothing when there is none or the file is damaged.
 * @return (Stage)
 */
Stage stage_read(void) {
    Stage s = {0};
    char path[1200], phase[16];
    Buf b = {0};
    if (!release_info.bundle[0])
        return s;
    path_of(path, "state");
    if (file_read(path, &b) && b.n < 100) {
        buf_putc(&b, 0);
        if (sscanf(b.p, "%15s %31s %d %31s", phase, s.version, &s.starts, s.by) == 4 &&
            version_ok(str_c(s.version)))
            s.phase = !strcmp(phase, "ready")    ? STAGE_READY
                      : !strcmp(phase, "trial")  ? STAGE_TRIAL
                      : !strcmp(phase, "failed") ? STAGE_FAILED
                                                 : STAGE_NONE;
    }
    buf_free(&b);
    return s.phase ? s : (Stage){0};
}

/**
 * Delete the hidden folder with all that is in it.
 * @return (void)
 */
void stage_drop(void) {
    char dir[1200];
    if (!release_info.bundle[0])
        return;
    path_of(dir, "");
    removefile(dir, NULL, REMOVEFILE_RECURSIVE);
}

/**
 * Decide at the start of a run what still counts. A version that waits was newer than the one that
 * prepared it, not than one that the user has installed by hand since. What a stop in the middle
 * left is deleted. When the power went during the change back, that is as good as done.
 * @return (Stage)
 */
Stage stage_settle(void) {
    Stage s   = stage_read();
    bool ours = !strcmp(s.version, release_info.version);
    if (s.phase == STAGE_TRIAL && !ours && s.starts > 0)
        s.phase = STAGE_FAILED;
    if (s.phase == STAGE_FAILED || (s.phase == STAGE_TRIAL && ours) ||
        (s.phase == STAGE_READY && !ours && !strcmp(s.by, release_info.version)))
        return s;
    stage_drop();
    return (Stage){0};
}

/**
 * Unpack the new version beside the application and check it there. The package must be the one of
 * the notice.
 * @param package (Str)
 * @param n (const Notice*)
 * @param why (const char**)
 * @return (bool)
 */
bool stage_prepare(Str package, const Notice* n, const char** why) {
    char dir[1200], other[1200];
    Stage s = {.phase = STAGE_READY};
    path_of(dir, "");
    path_of(other, "other");
    *why = "The package is not the one that was signed.";
    if (!package_matches(package, n))
        return false;
    stage_drop();
    *why =
        "The folder of the application cannot be changed. Move it to Applications and try again.";
    if (mkdir(dir, 0755))
        return false;
    if (!package_open(package, other, n->unpacked, why)) {
        stage_drop();
        return false;
    }
    *why = "The signature of the new version is not valid.";
    memcpy(s.version, n->version, sizeof s.version);
    memcpy(s.by, release_info.version, sizeof s.by);
    if (!release_good(other, n->version) || !stage_write(&s)) {
        stage_drop();
        return false;
    }
    *why = NULL;
    return true;
}

/**
 * Start the application, or the version in the hidden folder, with what this run was started with.
 * @param program (const char*)
 * @param more (const char*) an argument to begin with, or NULL
 * @param args (char* const*) ends with NULL
 * @return (pid_t)
 */
static pid_t start(const char* program, const char* more, char* const* args) {
    VEC(char*) v = {0};
    vec_push(&v, (char*)program);
    if (more) {
        vec_push(&v, (char*)more);
        vec_push(&v, (char*)"--");
    }
    for (; *args; args++)
        vec_push(&v, *args);
    vec_push(&v, NULL);
    pid_t pid = release_spawn(program, v.p);
    vec_free(&v);
    return pid;
}

/**
 * Change places again and note that the new version is no good.
 * @param s (Stage)
 * @return (bool)
 */
static bool go_back(Stage s) {
    char other[1200];
    path_of(other, "other");
    s.phase = STAGE_FAILED;
    if (!release_swap(release_info.bundle, other))
        return false;
    stage_write(&s);
    removefile(other, NULL, REMOVEFILE_RECURSIVE);
    return true;
}

/**
 * Put the new version in place.
 * @param other (const char*) where it is
 * @param why (const char**)
 * @return (bool) false: nothing has changed
 */
static bool go_ahead(const char* other, const char** why) {
    Stage s = stage_read();
    *why    = "The new version is no longer there.";
    if (s.phase != STAGE_READY || !release_good(other, s.version))
        return false;
    s.phase  = STAGE_TRIAL;
    s.starts = 0;
    *why     = "The new version could not take the place of the old one.";
    if (!stage_write(&s))
        return false;
    if (!release_swap(release_info.bundle, other)) {
        s.phase = STAGE_READY;
        stage_write(&s);
        return false;
    }
    return true;
}

/**
 * Put the new version in place and have the old one start and watch it. If that is not possible,
 * the version at the usual place is started, whichever it is.
 * @param args (char* const*) for the new version; ends with NULL
 * @param why (const char**)
 * @return (bool) false: the old version goes on
 */
bool stage_begin(char* const* args, const char** why) {
    char other[1200], program[1300], watch[1300];
    path_of(other, "other");
    bool ok = go_ahead(other, why);
    snprintf(program, sizeof program, "%s/Contents/MacOS/" APP_PROGRAM, other);
    snprintf(watch, sizeof watch, "--watch-update=%s", release_info.bundle);
    if (ok && start(program, watch, args) >= 0)
        return true;
    snprintf(program, sizeof program, "%s/Contents/MacOS/" APP_PROGRAM, release_info.bundle);
    start(program, NULL, args);
    return ok;
}

/**
 * Count this start when this version is on trial, and change back when it had its chances.
 * @param args (char* const*) those of the program, without its name
 * @return (void) it does not return when the old version takes over
 */
void stage_boot(char* const* args) {
    char program[1300];
    Stage s = stage_read();
    if (s.phase != STAGE_TRIAL || strcmp(s.version, release_info.version))
        return;
    if (s.starts >= STARTS_MAX && go_back(s)) {
        snprintf(program, sizeof program, "%s/Contents/MacOS/" APP_PROGRAM, release_info.bundle);
        if (start(program, NULL, args) >= 0)
            _exit(0);
    }
    s.starts++;
    stage_write(&s);
}

/**
 * Wait until the new version has proved itself or its process has ended.
 * @param pid (pid_t)
 * @return (bool) it has proved itself
 */
static bool proved(pid_t pid) {
    f64 end = now_ms() + PROOF_S * 1e3;
    int st;
    for (;;) {
        bool ended = waitpid(pid, &st, WNOHANG) != 0;
        if (stage_read().phase != STAGE_TRIAL)
            return true;
        if (ended)
            return false;
        if (now_ms() > end) {
            kill(pid, SIGKILL);
            waitpid(pid, &st, 0);
            return false;
        }
        usleep(250000);
    }
}

/**
 * Start the new version, at most twice, and bring the old one back when it does not hold. This is
 * the old version, running from the hidden folder.
 * @param path (const char*) the .app
 * @param args (char* const*)
 * @param n (int)
 * @return (int) the exit code
 */
int stage_watch(const char* path, char* const* args, int n) {
    char program[1300];
    VEC(char*) v = {0};
    snprintf(release_info.bundle, sizeof release_info.bundle, "%s", path);
    snprintf(program, sizeof program, "%s/Contents/MacOS/" APP_PROGRAM, path);
    for (int i = 0; i < n; i++)
        vec_push(&v, args[i]);
    vec_push(&v, NULL);
    for (int tries = 0; tries < STARTS_MAX; tries++) {
        Stage s = stage_read();
        if (s.phase != STAGE_TRIAL || s.starts >= STARTS_MAX)
            break;
        pid_t pid = start(program, NULL, v.p);
        if (pid > 0 && proved(pid))
            break;
        Stage now = stage_read();
        if (now.phase == STAGE_TRIAL && now.starts == s.starts) {
            now.starts++;
            stage_write(&now);
        }
    }
    Stage s = stage_read();
    if (s.phase == STAGE_TRIAL && go_back(s))
        start(program, NULL, v.p);
    vec_free(&v);
    return 0;
}
