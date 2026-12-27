#include "net.h"
#include "shell.h"
#include <pthread.h>
#include <stdatomic.h>

typedef struct Case {
    char *path, *sent, *name;
    JudgeDone* done;
    App* owner;
    Net* net;
    u32 id;
    FileVerdict verdict;
} Case;

static struct {
    VEC(Case*) cases;
    pthread_t thread;
    bool running;
    atomic_bool ready;
    u32 ids;
} g_judge;

/**
 * Thread: judge a file and wake the browser.
 * @param ud (void*) Case
 * @return (void*) NULL
 */
static void* work(void* ud) {
    Case* c    = ud;
    c->verdict = file_judge(c->path, str_c(c->sent), str_c(c->name));
    atomic_store(&g_judge.ready, true);
    if (c->net)
        net_nudge(c->net);
    return NULL;
}

/**
 * Begin with the first file unless one is being read; here and now when there is no thread for it.
 * @return (void)
 */
static void start(void) {
    if (g_judge.running || !g_judge.cases.n)
        return;
    atomic_store(&g_judge.ready, false);
    g_judge.running = !pthread_create(&g_judge.thread, NULL, work, g_judge.cases.p[0]);
    if (!g_judge.running)
        work(g_judge.cases.p[0]);
}

/**
 * Pass the verdict of the first file on, waiting for it if need be.
 * @return (void)
 */
static void end_first(void) {
    KEEP_APP;
    Case* c = g_judge.cases.p[0];
    if (g_judge.running)
        pthread_join(g_judge.thread, NULL);
    g_judge.running = false;
    atomic_store(&g_judge.ready, false);
    vec_remove(&g_judge.cases, 0);
    app_enter(c->owner);
    c->done(c->id, c->path, c->verdict);
    free(c->path);
    free(c->sent);
    free(c->name);
    free(c);
}

/**
 * Have a file judged; judge_pump calls done.
 * @param path (const char*)
 * @param sent (Str) as for file_judge
 * @param name (Str)
 * @param done (JudgeDone*)
 * @return (u32) a number for it, never 0
 */
u32 judge_ask(const char* path, Str sent, Str name, JudgeDone* done) {
    Case* c  = xcalloc(1, sizeof *c);
    c->path  = str_dupz(str_c(path));
    c->sent  = str_dupz(sent);
    c->name  = str_dupz(name);
    c->done  = done;
    c->owner = app_now;
    c->net   = app.b ? browser_net(app.b) : NULL;
    c->id    = ++g_judge.ids ? g_judge.ids : ++g_judge.ids;
    vec_push(&g_judge.cases, c);
    start();
    return c->id;
}

/**
 * Pass on the verdicts that are there, up to the first that another App waits for.
 * @return (void)
 */
void judge_pump(void) {
    while (g_judge.cases.n && g_judge.cases.p[0]->owner == app_now && atomic_load(&g_judge.ready)) {
        end_first();
        start();
    }
}

/**
 * Wait for all files that are still to be judged, before a browser goes away.
 * @return (void)
 */
void judge_finish(void) {
    while (g_judge.cases.n) {
        end_first();
        start();
    }
    vec_free(&g_judge.cases);
}
