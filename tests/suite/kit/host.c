#include "kit.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

/**
 * Become the program argv in a child process made by fork; does not return.
 * @param argv (char* const*)
 * @param env (const char* const*) NAME=VALUE, ended by NULL
 * @param file_max (i64)
 * @return (void)
 */
static void become(char* const* argv, const char* const* env, i64 file_max) {
    signal(SIGPIPE, SIG_DFL);
    if (file_max) {
        signal(SIGXFSZ, SIG_IGN);
        setrlimit(RLIMIT_FSIZE, &(struct rlimit){(rlim_t)file_max, (rlim_t)file_max});
    }
    for (int fd = 3; fd < 256; fd++)
        close(fd);
    for (; env && *env; env++)
        putenv((char*)(uintptr_t)*env);
    execv(argv[0], argv);
    _exit(127);
}

/**
 * Start a program with pipes to its input and output.
 * @param c (Child*)
 * @param argv (char* const*)
 * @param env (const char* const*) more variables, ended by NULL
 * @param err_file (const char*) where stderr goes, appended; NULL: to ours
 * @param file_max (i64) no file it writes may get larger; 0: no limit
 * @return (bool)
 */
bool host_spawn(Child* c, char* const* argv, const char* const* env, const char* err_file,
                i64 file_max) {
    int in[2], out[2];
    if (pipe(in))
        return false;
    if (pipe(out)) {
        close(in[0]);
        close(in[1]);
        return false;
    }
    fflush(stdout);
    signal(SIGPIPE, SIG_IGN);
    pid_t pid = fork();
    if (!pid) {
        int err = err_file ? open(err_file, O_WRONLY | O_CREAT | O_APPEND, 0600) : 2;
        dup2(in[0], 0);
        dup2(out[1], 1);
        dup2(err, 2);
        become(argv, env, file_max);
    }
    close(in[0]);
    close(out[1]);
    *c = (Child){.id = pid, .in = in[1], .out = out[0]};
    fcntl(c->in, F_SETFD, FD_CLOEXEC);
    fcntl(c->out, F_SETFD, FD_CLOEXEC);
    return pid > 0;
}

/**
 * Write to the input of a child; false when it is gone.
 * @param c (Child*)
 * @param s (Str)
 * @return (bool)
 */
bool host_write(Child* c, Str s) {
    while (s.n) {
        ssize_t n = write(c->in, s.p, s.n);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return false;
        s = str_sub(s, (size_t)n, s.n);
    }
    return true;
}

/**
 * Read what a child has printed, waiting up to ms for it.
 * @param c (Child*)
 * @param to (char*)
 * @param n (size_t)
 * @param ms (int)
 * @return (ptrdiff_t) 0 when nothing came, -1 at the end
 */
ptrdiff_t host_read(Child* c, char* to, size_t n, int ms) {
    struct pollfd p = {c->out, POLLIN, 0};
    if (poll(&p, 1, ms) <= 0)
        return 0;
    ssize_t got = read(c->out, to, n);
    return got > 0 ? got : got < 0 && errno == EINTR ? 0 : -1;
}

/**
 * Wait for the end of a child, or bring it about.
 * @param c (Child*)
 * @param at_once (bool) kill it first
 * @param ms (int) how long to wait before it is killed
 * @param how (char*) gets "exit N" or "signal N"
 * @param n (size_t)
 * @return (bool) false when it did not end in time
 */
bool host_end(Child* c, bool at_once, int ms, char* how, size_t n) {
    int st       = 0;
    bool in_time = true;
    pid_t pid    = (pid_t)c->id;
    if (at_once)
        kill(pid, SIGKILL);
    for (f64 end = now_ms() + ms; waitpid(pid, &st, WNOHANG) == 0; host_sleep(3))
        if (in_time && now_ms() > end) {
            in_time = false;
            kill(pid, SIGKILL);
        }
    close(c->in);
    close(c->out);
    if (WIFSIGNALED(st))
        snprintf(how, n, "signal %d", WTERMSIG(st));
    else
        snprintf(how, n, "exit %d", WEXITSTATUS(st));
    *c = (Child){0};
    return in_time;
}

/**
 * Make a folder and those above it.
 * @param path (const char*)
 * @return (bool)
 */
bool host_make_dir(const char* path) {
    char* z = str_dupz(str_c(path));
    for (char* s = z + 1; *s; s++)
        if (*s == '/') {
            *s = 0;
            mkdir(z, 0700);
            *s = '/';
        }
    bool ok = mkdir(z, 0700) == 0 || errno == EEXIST;
    free(z);
    return ok;
}

/**
 * Delete a file, or a folder with all that is in it. Links are not followed.
 * @param path (const char*)
 * @return (void)
 */
void host_remove(const char* path) {
    struct stat st;
    if (lstat(path, &st))
        return;
    if (!S_ISDIR(st.st_mode)) {
        unlink(path);
        return;
    }
    chmod(path, 0700);
    DIR* d = opendir(path);
    for (struct dirent* e; d && (e = readdir(d));) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
            continue;
        Buf b = {0};
        buf_printf(&b, "%s/%s", path, e->d_name);
        buf_putc(&b, 0);
        host_remove(b.p);
        buf_free(&b);
    }
    if (d)
        closedir(d);
    rmdir(path);
}

/**
 * Sleep.
 * @param ms (int)
 * @return (void)
 */
void host_sleep(int ms) { usleep((useconds_t)ms * 1000); }
