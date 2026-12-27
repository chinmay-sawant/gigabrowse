#ifndef SITE_RUN_H
#define SITE_RUN_H
#include "base.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct Run {
    int code;
    f64 secs;
    long mb;
    f64 cpu_ms;
} Run;

/**
 * Run argv with its output in the two files and end its whole process group after `secs`. code:
 * exit status, 128 + signal, or 124 for too slow.
 * @param argv (char* const[])
 * @param out (const char*)
 * @param err (const char*)
 * @param secs (int)
 * @return (Run)
 */
static Run site_run(char* const argv[], const char* out, const char* err, int secs) {
    f64 t0    = now_ms();
    pid_t pid = fork();
    if (pid < 0)
        return (Run){.code = 126};
    if (!pid) {
        setpgid(0, 0);
        int o = open(out, O_WRONLY | O_CREAT | O_TRUNC, 0644),
            e = open(err, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (o < 0 || e < 0)
            _exit(126);
        dup2(o, 1);
        dup2(e, 2);
        execv(argv[0], argv);
        _exit(127);
    }
    setpgid(pid, pid);
    int st = 0, sent = 0;
    struct rusage u = {0};
    for (pid_t r; (r = wait4(pid, &st, WNOHANG, &u)) != pid;) {
        if (r < 0 && errno != EINTR)
            return (Run){.code = 126};
        f64 t = (now_ms() - t0) / 1000;
        if (t > secs && !sent) {
            kill(-pid, SIGTERM);
            sent = 1;
        }
        if (t > secs + 3 && sent == 1) {
            kill(-pid, SIGKILL);
            sent = 2;
        }
        usleep(20000);
    }
    kill(-pid, SIGKILL);
    const f64 cpu = (f64)(u.ru_utime.tv_sec + u.ru_stime.tv_sec) * 1000 +
                    (f64)(u.ru_utime.tv_usec + u.ru_stime.tv_usec) / 1000;
    return (Run){sent              ? 124
                 : WIFSIGNALED(st) ? 128 + WTERMSIG(st)
                                   : WEXITSTATUS(st),
                 (now_ms() - t0) / 1000, u.ru_maxrss >> 20, cpu};
}
#endif
