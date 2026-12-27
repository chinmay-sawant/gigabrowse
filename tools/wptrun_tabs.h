#ifndef WPTRUN_TABS_H
#define WPTRUN_TABS_H
#include "engine.h"
#include "wptmanifest.h"
#include "wptrun_keys.h"
#include "wptrun_media.h"
#include "wptrun_os.h"
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <unistd.h>

enum { VIEW_W = 800, VIEW_H = 600, MAX_FRAMES = 48 };

typedef struct Cfg {
    int port[WPT_NPORTS];
    f64 mult;
    const char* images;
    bool verbose, shots_all;
} Cfg;

static Cfg cfg;
static int out_fd = -1;

/**
 * Write bytes to the parent; ends the process when that is impossible.
 * @param p (const void*)
 * @param n (size_t)
 * @return (void)
 */
static void out_raw(const void* p, size_t n) {
    const char* c = p;
    while (n) {
        ssize_t r = write(out_fd, c, n);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            _exit(4);
        }
        c += r;
        n -= (size_t)r;
    }
}

/**
 * Send the parent one record.
 * @param type (char)
 * @param p (const void*)
 * @param n (size_t)
 * @return (void)
 */
static void out_rec(char type, const void* p, size_t n) {
    char h[5] = {type};
    u32 len   = (u32)n;
    memcpy(h + 1, &len, 4);
    out_raw(h, 5);
    out_raw(p, n);
}

static void out_status(const char* status, const char* fmt, ...) PRINTF_LIKE(2, 3);

/**
 * Send the final status and its message ('F' record: status, 0x1f, message).
 * @param status (const char*)
 * @param fmt (const char*)
 * @return (void)
 */
static void out_status(const char* status, const char* fmt, ...) {
    char b[2048];
    int k = snprintf(b, sizeof b, "%s\x1f", status);
    va_list ap;
    va_start(ap, fmt);
    int m = vsnprintf(b + k, sizeof b - (size_t)k, fmt, ap);
    va_end(ap);
    out_rec('F', b, MIN((size_t)k + (size_t)MAX(m, 0), sizeof b - 1));
}

/**
 * Handle a fatal signal, or SIGUSR1 for a hang: send the stack to the parent and exit.
 * @param sig (int)
 * @param si (siginfo_t*)
 * @param uc (void*)
 * @return (void)
 */
static void on_crash(int sig, siginfo_t* si, void* uc) {
    u64 v[2 + MAX_FRAMES] = {(u64)sig, (u64)(uintptr_t)si->si_addr};
    size_t n              = 2 + crash_stack(uc, v + 2, MAX_FRAMES);
    out_rec(sig == SIGUSR1 ? 'K' : 'C', v, n * 8);
    _exit(sig == SIGUSR1 ? 3 : 5);
}

/**
 * Install on_crash on a stack of its own. The sanitizer keeps its handlers.
 * @return (void)
 */
static void crash_setup(void) {
    crash_stack_setup();
    static char alt[65536];
    sigaltstack(&(stack_t){.ss_sp = alt, .ss_size = sizeof alt}, NULL);
    struct sigaction a = {.sa_sigaction = on_crash,
                          .sa_flags     = SA_SIGINFO | SA_ONSTACK | SA_RESETHAND};
    sigaction(SIGUSR1, &a, NULL);
#if !__has_feature(address_sanitizer)
    static const int s[] = {SIGSEGV, SIGBUS, SIGILL, SIGABRT, SIGFPE, SIGTRAP, SIGSYS};
    for (size_t i = 0; i < ARRAY_LEN(s); i++)
        sigaction(s[i], &a, NULL);
#endif
}

typedef struct Tab {
    Page* p;
    bool closing;
} Tab;

typedef struct Command Command;

typedef struct Child {
    Browser* b;
    VEC(Tab*) tabs;
    VEC(Command*) commands;
    Buf clip;

    struct {
        bool set;
        PermState state;
    } permission[PERM__N];

    Page* main;
    Page* input;
    JSContext* harness_realm;
    JSValue* harness_timeout;
    bool harness, done;
    f32 x, y;
    int buttons, clicks;
    f64 down_t;
    f32 down_x, down_y;
    bool shift, ctrl, alt, meta;
    char err[400];
} Child;

static Child ch;
static Page* tab_new(Str url);
static void on_script_ran(void* ud, Page* p, Str url);

/**
 * Note the first error of the page under test; print everything with --verbose.
 * @param ud (void*)
 * @param level (int)
 * @param text (Str)
 * @param file (Str)
 * @param line (int)
 * @return (void)
 */
static void on_console(void* ud, int level, Str text, Str file, int line) {
    Tab* t = ud;
    if (cfg.verbose)
        fprintf(stderr, "  console: " STR_FMT " (" STR_FMT ":%d)\n", STR_ARG(text), STR_ARG(file),
                line);
    if (level != LOG_ERROR || ch.err[0] || t->p != ch.main)
        return;
    snprintf(ch.err, sizeof ch.err, STR_FMT " (" STR_FMT ":%d)", STR_ARG(str_sub(text, 0, 250)),
             STR_ARG(file.n > 100 ? str_sub(file, file.n - 100, file.n) : file), line);
}

/**
 * Open a tab for a page of the test, up to 40.
 * @param ud (void*)
 * @param url (Str)
 * @param target (Str)
 * @param fg (bool)
 * @return (Page*)
 */
static Page* on_open(void* ud, Str url, Str target, bool fg) {
    return ch.tabs.n < 40 ? tab_new(url) : NULL;
}

/**
 * Mark a tab for closing; the page under test stays.
 * @param ud (void*)
 * @return (void)
 */
static void on_close(void* ud) {
    Tab* t = ud;
    if (t->p != ch.main)
        t->closing = true;
}

/**
 * Dismiss every dialog.
 * @param ud (void*)
 * @param kind (int)
 * @param msg (Str)
 * @param d (Str)
 * @param out (Buf*)
 * @return (int)
 */
static int on_dialog(void* ud, int kind, Str msg, Str d, Buf* out) { return kind == DIALOG_RESEND; }

/**
 * Keep the clipboard of the test to itself.
 * @param ud (void*)
 * @param write (bool)
 * @param text (Buf*)
 * @return (bool)
 */
static bool on_clipboard(void* ud, bool write, Buf* text) {
    if (write) {
        ch.clip.n = 0;
        buf_puts(&ch.clip, buf_str(text));
    } else
        buf_puts(text, buf_str(&ch.clip));
    return true;
}

/**
 * Note why the page under test did not load. The error page stays empty.
 * @param ud (void*)
 * @param url (Str)
 * @param err (Str)
 * @param html (Buf*)
 * @return (void)
 */
static void on_error_page(void* ud, Str url, Str err, Buf* html) {
    Tab* t = ud;
    if (t->p == ch.main && !ch.err[0])
        snprintf(ch.err, sizeof ch.err, "load failed: " STR_FMT " (" STR_FMT ")",
                 STR_ARG(str_sub(err, 0, 150)), STR_ARG(str_sub(url, 0, 200)));
}

/**
 * PageHost.permission: calls and what they need are allowed until test_driver says otherwise.
 * @param ud (void*)
 * @param origin (Str)
 * @param what (Permission)
 * @return (PermState)
 */
static PermState on_permission(void* ud, Str origin, Permission what) {
    if (ch.permission[what].set)
        return ch.permission[what].state;
    return what == PERM_CAMERA || what == PERM_MICROPHONE || what == PERM_DIRECT ||
                   what == PERM_SCREEN || (what >= PERM_POPUPS && what <= PERM_DOWNLOADS)
               ? PERM_ALLOW
               : PERM_BLOCK;
}

/**
 * Open a tab and start loading url in it unless that is empty. NULL: refused.
 * @param url (Str)
 * @return (Page*)
 */
static Page* tab_new(Str url) {
    Tab* t = xcalloc(1, sizeof *t);
    t->p   = page_new(ch.b,
                      &(PageHost){.ud           = t,
                                  .open         = on_open,
                                  .close        = on_close,
                                  .console      = on_console,
                                  .dialog       = on_dialog,
                                  .clipboard    = on_clipboard,
                                  .error_page   = on_error_page,
                                  .script_ran   = on_script_ran,
                                  .permission   = on_permission,
                                  .devices      = media_devices,
                                  .record       = media_record,
                                  .authn        = keys_asked,
                                  .authn_cancel = keys_called_off,
                                  .authn_signal = keys_signal},
                      VIEW_W, VIEW_H, 1);
    if (!t->p) {
        free(t);
        return NULL;
    }
    vec_push(&ch.tabs, t);
    if (url.n)
        page_navigate(t->p, url);
    return t->p;
}

/**
 * Return true if p is the page of a tab that is not being closed.
 * @param p (const Page*)
 * @return (bool)
 */
static bool tab_live(const Page* p) {
    for (size_t i = 0; i < ch.tabs.n; i++)
        if (ch.tabs.p[i]->p == p && !ch.tabs.p[i]->closing)
            return true;
    return false;
}
#endif
