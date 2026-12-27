#ifndef TRAIN_RUN_H
#define TRAIN_RUN_H
#include "base.h"
#include <fcntl.h>
#include <pthread.h>
#include <removefile.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>

#define BENCH_MAX 4

typedef struct Running {
    const char* program;
    pid_t pid;
    int orders;
} Running;

static pid_t g_alive[BENCH_MAX * 2];
static pthread_mutex_t g_alive_mu = PTHREAD_MUTEX_INITIALIZER;
static char g_work[1024];

/**
 * Take the browsers and their files down with us; also the handler for the end by panic().
 * @param sig (int)
 * @return (void)
 */
static void bench_die(int sig) {
    for (size_t i = 0; i < ARRAY_LEN(g_alive); i++)
        if (g_alive[i])
            killpg(g_alive[i], SIGKILL);
    if (*g_work)
        removefile(g_work, NULL, REMOVEFILE_RECURSIVE);
    _exit(1);
}

/**
 * Thread that waits for a signal to stop.
 * @param stops (void*) the sigset_t
 * @return (void*)
 */
static void* bench_await_stop(void* stops) {
    int sig;
    sigwait(stops, &sig);
    pthread_mutex_lock(&g_alive_mu);
    bench_die(sig);
    return NULL;
}

/**
 * Make sure that nothing is left over however we end; to be called before there are threads.
 * @return (void)
 */
static void bench_watch_stop(void) {
    static sigset_t stops;
    pthread_t t;
    sigemptyset(&stops);
    sigaddset(&stops, SIGINT);
    sigaddset(&stops, SIGTERM);
    sigaddset(&stops, SIGHUP);
    sigaddset(&stops, SIGALRM);
    pthread_sigmask(SIG_BLOCK, &stops, NULL);
    signal(SIGABRT, bench_die);
    if (pthread_create(&t, NULL, bench_await_stop, &stops) == 0)
        pthread_detach(t);
}

/**
 * Put a process group on the list of those to kill, or take it off by replacing it with 0.
 * @param from (pid_t)
 * @param to (pid_t)
 * @return (void)
 */
static void bench_remember(pid_t from, pid_t to) {
    for (size_t i = 0; i < ARRAY_LEN(g_alive); i++)
        if (g_alive[i] == from) {
            g_alive[i] = to;
            return;
        }
}

/**
 * Start a program in a process group of its own, its output in the file log.
 * @param argv (char* const*)
 * @param log (const char*)
 * @param orders (int*) where to keep the writing end of its stdin
 * @return (pid_t)
 */
static pid_t bench_spawn(char* const* argv, const char* log, int* orders) {
    extern char** environ;
    int in[2];
    pid_t pid;
    posix_spawnattr_t attr;
    posix_spawn_file_actions_t files;
    sigset_t pipes, none;
    sigemptyset(&none);
    sigemptyset(&pipes);
    sigaddset(&pipes, SIGPIPE);
    if (pipe(in) != 0)
        panic("no pipe");
    posix_spawnattr_init(&attr);
    posix_spawnattr_setsigdefault(&attr, &pipes);
    posix_spawnattr_setsigmask(&attr, &none);
    posix_spawnattr_setpgroup(&attr, 0);
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSIGDEF |
                                        POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_CLOEXEC_DEFAULT);
    posix_spawn_file_actions_init(&files);
    posix_spawn_file_actions_adddup2(&files, in[0], 0);
    posix_spawn_file_actions_addopen(&files, 1, log, O_WRONLY | O_CREAT | O_APPEND, 0600);
    posix_spawn_file_actions_adddup2(&files, 1, 2);
    pthread_mutex_lock(&g_alive_mu);
    int err = posix_spawn(&pid, argv[0], &files, &attr, argv, environ);
    if (!err)
        bench_remember(0, pid);
    pthread_mutex_unlock(&g_alive_mu);
    if (err)
        panic("cannot start %s: %s", argv[0], strerror(err));
    posix_spawnattr_destroy(&attr);
    posix_spawn_file_actions_destroy(&files);
    close(in[0]);
    *orders = in[1];
    return pid;
}

/**
 * Start the browser with a page.
 * @param program (const char*)
 * @param profile (const char*)
 * @param url (const char*)
 * @return (Running)
 */
static Running bench_start(const char* program, const char* profile, const char* url) {
    Running r = {.program = program};
    char option[1100], log[1100];
    snprintf(option, sizeof option, "--profile=%s", profile);
    snprintf(log, sizeof log, "%s.log", profile);
    const char* argv[] = {program, option, "--drive=-", url, NULL};
    r.pid              = bench_spawn((char* const*)argv, log, &r.orders);
    return r;
}

/**
 * Give the browser a line of its script.
 * @param r (const Running*)
 * @param fmt (const char*)
 * @return (void)
 */
static void PRINTF_LIKE(2, 3) bench_order(const Running* r, const char* fmt, ...) {
    char line[512];
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(line, sizeof line, fmt, args);
    va_end(args);
    if (write(r->orders, line, (size_t)n) != n)
        fprintf(stderr, "train: %s does not listen\n", r->program);
}

/**
 * Ask the browser to quit, wait until it has and make sure that nothing of it is left.
 * @param r (Running*)
 * @return (void)
 */
static void bench_stop(Running* r) {
    close(r->orders);
    int status, waited = 0;
    while (waitpid(r->pid, &status, WNOHANG) == 0) {
        if (++waited == 500)
            kill(r->pid, SIGKILL);
        usleep(10000);
    }
    killpg(r->pid, SIGKILL);
    bench_remember(r->pid, 0);
    if (waited >= 500)
        fprintf(stderr, "train: %s had to be killed\n", r->program);
}
#endif
