#include "../../src/shell/shell.h"
#include "../scratch.h"
#include "../test.h"
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <libproc.h>
#endif

/**
 * Be the app: run what comes in on stdin until it ends the process.
 * @param profile (const char*)
 * @return (int)
 */
static int be_app(const char* profile) {
    drive_file = "-";
    setenv("DRIVE_HIDDEN", "1", 1);
    return shell_main(profile, NULL, 0, 0);
}

/**
 * Send a text to the app.
 * @param fd (int)
 * @param text (const char*)
 * @return (void)
 */
static void tell(int fd, const char* text) {
    CHECK(write(fd, text, strlen(text)) == (ssize_t)strlen(text));
}

/**
 * Read what the app prints until it has printed a text; false when it ends or 30 s pass before.
 * @param fd (int)
 * @param text (const char*)
 * @return (bool)
 */
static bool hears(int fd, const char* text) {
    static Buf heard;
    f64 end = now_ms() + 30000;
    char in[256];
    while (str_find(buf_str(&heard), str_c(text)) < 0) {
        struct pollfd f = {.fd = fd, .events = POLLIN};
        if (poll(&f, 1, (int)MAX(end - now_ms(), 0)) <= 0)
            return false;
        ssize_t n = read(fd, in, sizeof in);
        if (n <= 0)
            return false;
        buf_put(&heard, in, (size_t)n);
    }
    return true;
}

/**
 * Return how often the app has been scheduled so far; where there is no such number for all its
 * threads, how often its first one was.
 * @param pid (pid_t)
 * @return (long)
 */
static long turns(pid_t pid) {
#ifdef __APPLE__
    struct proc_taskinfo a = {0};
    proc_pidinfo(pid, PROC_PIDTASKINFO, 0, &a, sizeof a);
    return a.pti_csw;
#else
    char path[64];
    long long ran, waited;
    long n = 0;
    snprintf(path, sizeof path, "/proc/%d/schedstat", (int)pid);
    FILE* f = fopen(path, "r");
    CHECK(f && fscanf(f, "%lld %lld %ld", &ran, &waited, &n) == 3);
    if (f)
        fclose(f);
    return n;
#endif
}

/**
 * Count how often the app is scheduled in half a second.
 * @param pid (pid_t)
 * @return (long)
 */
static long switches(pid_t pid) {
    long before = turns(pid);
    os_sleep(500);
    return turns(pid) - before;
}

/**
 * Start this program again as the app.
 * @param self (char*) the path of this program
 * @param profile (char*)
 * @param in (int*) where to write lines
 * @param out (int*) where to read what it prints
 * @return (pid_t)
 */
static pid_t start_app(char* self, char* profile, int* in, int* out) {
    extern char** environ;
    int to[2], from[2];
    pid_t pid = 0;
    posix_spawn_file_actions_t files;
    CHECK(pipe(to) == 0 && pipe(from) == 0);
    for (int i = 0; i < 4; i++)
        fcntl(i < 2 ? to[i] : from[i - 2], F_SETFD, FD_CLOEXEC);
    posix_spawn_file_actions_init(&files);
    posix_spawn_file_actions_adddup2(&files, to[0], 0);
    posix_spawn_file_actions_adddup2(&files, from[1], 1);
    posix_spawn_file_actions_adddup2(&files, 2, 2);
    CHECK(posix_spawn(&pid, self, &files, NULL, (char*[]){self, profile, NULL}, environ) == 0);
    posix_spawn_file_actions_destroy(&files);
    close(to[0]);
    close(from[1]);
    *in  = to[1];
    *out = from[0];
    return pid;
}

/**
 * Steer the app through a pipe.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    if (argc > 1)
        return be_app(argv[1]);
    ScratchPath profile;
    int in, out, status = -1;
    if (!scratch_new(profile, "test_drive"))
        return 1;
    signal(SIGPIPE, SIG_IGN);
    pid_t pid = start_app(argv[0], profile, &in, &out);
    tell(in, "ec");
    os_sleep(50);
    tell(in, "ho one\n\n# no command\necho two\n");
    CHECK(hears(out, "one\ntwo\n"));
    long working = switches(pid);
    tell(in, "rest\n");
    os_sleep(200);
    long resting = switches(pid);
    CHECK(working > 20 && resting < working / 3);
    tell(in, "echo three\n");
    CHECK(hears(out, "three\n"));
    char closing[128];
    snprintf(closing, sizeof closing,
             "cmd %d\nwait 300\ncmd %d\nwait 300\nstate\ncmd %d\nwait 300\nbutton Cancel\n",
             CMD_NEW_WINDOW, CMD_CLEAR_HISTORY, CMD_CLOSE_WINDOW);
    tell(in, closing);
    CHECK(hears(out, "ask confirm"));
    tell(in, "wait 300\necho closed\n");
    CHECK(hears(out, "closed\n"));
    tell(in, "rest\necho four\nwait 100\necho last");
    close(in);
    CHECK(hears(out, "four\nlast\n"));
    CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status));
    close(out);
    CHECK(scratch_free(profile));
    TEST_DONE();
}
