#include "linux_app.h"
#include "os.h"
#include <poll.h>
#include <stdio.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define MESSAGE_MAX 65536

static int door = -1;
static struct sockaddr_un place;

/**
 * Work out where the browser with a profile listens.
 * @param dir (const char*) of the profile
 * @param out (struct sockaddr_un*)
 * @return (bool) false when there is no place for it
 */
static bool find_place(const char* dir, struct sockaddr_un* out) {
    const char* run = getenv("XDG_RUNTIME_DIR");
    Buf full        = {0};
    u64 h           = 1469598103934665603u;
    if (!os_full_path(dir, &full))
        buf_puts(&full, str_c(dir));
    for (size_t i = 0; i < full.n && full.p[i]; i++)
        h = (h ^ (u8)full.p[i]) * 1099511628211u;
    *out  = (struct sockaddr_un){.sun_family = AF_UNIX};
    int n = run && *run == '/' ? snprintf(out->sun_path, sizeof out->sun_path,
                                          "%s/gigabrowse-%016llx", run, (unsigned long long)h)
                               : snprintf(out->sun_path, sizeof out->sun_path, "%s/open", dir);
    buf_free(&full);
    return n > 0 && (size_t)n < sizeof out->sun_path;
}

/**
 * Open a socket for the place; reads and writes give up after a second.
 * @return (int) -1 on failure
 */
static int make_socket(void) {
    int fd           = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    struct timeval t = {.tv_sec = 1};
    if (fd >= 0) {
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof t);
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &t, sizeof t);
    }
    return fd;
}

/**
 * Listen for later starts with this profile, whose lock we hold.
 * @param dir (const char*)
 * @return (void)
 */
void open_start(const char* dir) {
    if (!dir || !find_place(dir, &place) || (door = make_socket()) < 0)
        return;
    unlink(place.sun_path);
    mode_t before = umask(0177);
    bool ok       = bind(door, (struct sockaddr*)&place, sizeof place) == 0;
    umask(before);
    if (ok && listen(door, 4) == 0)
        return;
    close(door);
    door = -1;
}

/**
 * Stop listening.
 * @return (void)
 */
void open_stop(void) {
    if (door < 0)
        return;
    unlink(place.sun_path);
    close(door);
    door = -1;
}

/**
 * Return the descriptor to wait on.
 * @return (int) -1: none
 */
int open_fd(void) { return door; }

/**
 * Take what one later start has to say: a token of the desktop that lets us come to the front, what
 * is to be opened (an OpenHow), then addresses, each on its line.
 * @return (void)
 */
void open_pump(void) {
    struct ucred who;
    struct timeval t = {.tv_usec = 300000};
    socklen_t size   = sizeof who;
    Buf b            = {0};
    int fd           = accept4(door, NULL, NULL, SOCK_CLOEXEC);
    if (fd < 0)
        return;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof t);
    bool ok   = getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &who, &size) == 0 && who.uid == getuid();
    ssize_t n = ok ? 1 : 0;
    while (n > 0 && b.n < MESSAGE_MAX) {
        char part[4096];
        n = read(fd, part, sizeof part);
        if (n > 0)
            buf_put(&b, part, (size_t)n);
    }
    if (ok && n == 0 && b.n && write(fd, "k", 1) == 1) {
        Str left = buf_str(&b);
        int how  = OPEN_LINK;
        for (int i = 0; left.n; i++) {
            ptrdiff_t end = str_find_ch(left, '\n');
            Str line      = end < 0 ? left : str_sub(left, 0, (size_t)end);
            left          = end < 0 ? S("") : str_sub(left, (size_t)end + 1, left.n);
            char* text    = str_dupz(line);
            if (i == 0 && line.n && line.n < 256)
                setenv("XDG_ACTIVATION_TOKEN", text, 1);
            if (i == 1)
                how = CLAMP(atoi(text), OPEN_LINK, OPEN_PRIVATE);
            if (i < 2)
                free(text);
            else
                in_push((InEvent){.kind = IN_OPEN, .code = how, .text = text});
            how = i > 1 && how == OPEN_WINDOW ? OPEN_LINK : how;
        }
    }
    close(fd);
    buf_free(&b);
}

/**
 * Hand addresses to the browser that has the profile open already.
 * @param dir (const char*) of the profile
 * @param urls (const Str*)
 * @param n (int) 0 for a new window
 * @return (bool) false when it does not answer
 */
bool plat_hand_over(const char* dir, const Str* urls, int n) {
    struct sockaddr_un to;
    const char* token = getenv("XDG_ACTIVATION_TOKEN");
    Buf b             = {0};
    char answer       = 0;
    int fd            = -1;
    if (!find_place(dir, &to))
        return false;
    for (int i = 0; i < 10; i++) {
        fd = make_socket();
        if (fd < 0 || connect(fd, (struct sockaddr*)&to, sizeof to) == 0)
            break;
        close(fd);
        fd = -1;
        nanosleep(&(struct timespec){.tv_nsec = 100000000}, NULL);
    }
    if (fd < 0)
        return false;
    buf_puts(&b, str_c(token ? token : ""));
    buf_printf(&b, "\n%d\n", start_private ? OPEN_PRIVATE : start_window ? OPEN_WINDOW : OPEN_LINK);
    for (int i = 0; i < n; i++) {
        buf_puts(&b, urls[i]);
        buf_putc(&b, '\n');
    }
    if (!n)
        buf_putc(&b, '\n');
    struct pollfd wait = {fd, POLLIN, 0};
    bool ok            = b.n < MESSAGE_MAX && send(fd, b.p, b.n, MSG_NOSIGNAL) == (ssize_t)b.n &&
              shutdown(fd, SHUT_WR) == 0 && poll(&wait, 1, 5000) == 1 &&
              read(fd, &answer, 1) == 1 && answer == 'k';
    close(fd);
    buf_free(&b);
    return ok;
}
