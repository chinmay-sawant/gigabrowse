#include "keyrun.h"
#include "vault.h"
#include <openssl/crypto.h>
#include <pthread.h>

SoftKey* soft_plugged[SOFT_MAX];

struct KeyRun {
    pthread_mutex_t lock;
    pthread_cond_t told;
    atomic_bool stop;
    int refs, working;
    AuthnAsk ask;
    Buf client;
    u8 hash[32];
    RunView now;
    const void* speaker;
    Buf pin;
    int pick;
    bool answered;
    AuthnAnswer got;
    Arena names;
};

typedef struct KeyThread {
    KeyRun* r;
    CtapPort port;
} KeyThread;

/**
 * Give back a share of a run, and free it with the last.
 * @param r (KeyRun*)
 * @return (void)
 */
static void unref(KeyRun* r) {
    pthread_mutex_lock(&r->lock);
    const bool last = !--r->refs;
    pthread_mutex_unlock(&r->lock);
    if (!last)
        return;
    authn_ask_free(&r->ask);
    authn_answer_free(&r->got);
    arena_free(&r->names);
    secret_free(&r->pin);
    buf_free(&r->client);
    pthread_cond_destroy(&r->told);
    pthread_mutex_destroy(&r->lock);
    free(r);
}

/**
 * CtapUser.touch: a key blinks.
 * @param ud (void*)
 * @return (void)
 */
static void on_touch(void* ud) {
    KeyRun* r = ((KeyThread*)ud)->r;
    pthread_mutex_lock(&r->lock);
    if (r->now.state <= RUN_WORKS || r->now.state == RUN_FAILED)
        r->now.state = RUN_TOUCH;
    pthread_mutex_unlock(&r->lock);
}

/**
 * CtapUser.several.
 * @param ud (void*)
 * @return (bool)
 */
static bool on_several(void* ud) {
    KeyRun* r = ((KeyThread*)ud)->r;
    pthread_mutex_lock(&r->lock);
    const bool more = r->working > 1;
    pthread_mutex_unlock(&r->lock);
    return more;
}

/**
 * Ask the main thread something and wait for its answer. Keys take turns.
 * @param t (KeyThread*)
 * @param ask (const RunView*)
 * @return (bool) false: it is over; else the lock is held
 */
static bool question(KeyThread* t, const RunView* ask) {
    KeyRun* r = t->r;
    pthread_mutex_lock(&r->lock);
    while (r->speaker && r->speaker != t && !atomic_load(&r->stop))
        pthread_cond_wait(&r->told, &r->lock);
    r->speaker  = t;
    r->answered = false;
    r->now      = *ask;
    while (!r->answered && !atomic_load(&r->stop))
        pthread_cond_wait(&r->told, &r->lock);
    r->now.who = NULL;
    r->now.n   = 0;
    if (atomic_load(&r->stop)) {
        pthread_mutex_unlock(&r->lock);
        return false;
    }
    r->now.state = RUN_WORKS;
    return true;
}

/**
 * CtapUser.pin.
 * @param ud (void*)
 * @param left (int)
 * @param wrong (bool)
 * @param out (Buf*)
 * @return (bool)
 */
static bool on_pin(void* ud, int left, bool wrong, Buf* out) {
    KeyThread* t = ud;
    if (!question(t, &(RunView){.state = RUN_PIN, .left = left, .wrong = wrong}))
        return false;
    buf_puts(out, buf_str(&t->r->pin));
    secret_free(&t->r->pin);
    pthread_mutex_unlock(&t->r->lock);
    return true;
}

/**
 * CtapUser.pick.
 * @param ud (void*)
 * @param who (const AuthnAccount*)
 * @param n (int)
 * @return (int)
 */
static int on_pick(void* ud, const AuthnAccount* who, int n) {
    KeyThread* t = ud;
    KeyRun* r    = t->r;
    pthread_mutex_lock(&r->lock);
    AuthnAccount* own = arena_array(&r->names, AuthnAccount, (size_t)n);
    for (int i = 0; i < n; i++)
        own[i] = (AuthnAccount){.name  = arena_str(&r->names, who[i].name),
                                .shown = arena_str(&r->names, who[i].shown)};
    pthread_mutex_unlock(&r->lock);
    if (!question(t, &(RunView){.state = RUN_PICK, .who = own, .n = n}))
        return -1;
    const int pick = r->pick;
    pthread_mutex_unlock(&r->lock);
    return pick;
}

/**
 * Thread: have one key do what is asked for.
 * @param ud (void*)
 * @return (void*)
 */
static void* talk(void* ud) {
    KeyThread* t        = ud;
    KeyRun* r           = t->r;
    const CtapUser user = {t, &r->stop, on_touch, on_several, on_pin, on_pick};
    AuthnAnswer got     = {.resident = -1};
    const CtapEnd end   = ctap_run(&t->port, &r->ask, r->hash, &user, &got);
    pthread_mutex_lock(&r->lock);
    r->working--;
    if (r->speaker == t)
        r->speaker = NULL;
    if (end == CTAP_DONE && !atomic_load(&r->stop)) {
        got.client = arena_str(&got.mem, buf_str(&r->client));
        r->got     = got;
        got        = (AuthnAnswer){0};
        r->now     = (RunView){.state = RUN_DONE};
        atomic_store(&r->stop, true);
    } else if (!atomic_load(&r->stop)) {
        if (end == CTAP_KNOWN)
            atomic_store(&r->stop, true);
        if (end != CTAP_KNOWN && r->working)
            r->now.state = r->now.state == RUN_FAILED ? RUN_WORKS : r->now.state;
        else if (end == CTAP_GONE)
            r->now = (RunView){.state = RUN_WAITS};
        else
            r->now = (RunView){.state = RUN_FAILED, .end = end};
    }
    pthread_cond_broadcast(&r->told);
    pthread_mutex_unlock(&r->lock);
    authn_answer_free(&got);
    if (t->port.close)
        t->port.close(t->port.ud);
    free(t);
    unref(r);
    return NULL;
}

/**
 * Start to talk to a key.
 * @param ud (void*) the run
 * @param port (CtapPort)
 * @return (void)
 */
static void found(void* ud, CtapPort port) {
    KeyRun* r    = ud;
    KeyThread* t = xcalloc(1, sizeof *t);
    pthread_t id;
    *t = (KeyThread){r, port};
    pthread_mutex_lock(&r->lock);
    r->refs++;
    r->working++;
    if (r->now.state == RUN_WAITS || r->now.state == RUN_FAILED)
        r->now = (RunView){.state = RUN_WORKS};
    pthread_mutex_unlock(&r->lock);
    if (!pthread_create(&id, NULL, talk, t)) {
        pthread_detach(id);
        return;
    }
    pthread_mutex_lock(&r->lock);
    r->working--;
    pthread_mutex_unlock(&r->lock);
    if (port.close)
        port.close(port.ud);
    free(t);
    unref(r);
}

/**
 * Thread: look for keys.
 * @param ud (void*)
 * @return (void*)
 */
static void* watch(void* ud) {
    KeyRun* r = ud;
    hid_watch(&r->stop, found, r);
    unref(r);
    return NULL;
}

/**
 * Begin to ask security keys.
 * @param a (const AuthnAsk*) copied
 * @return (KeyRun*) give it back with keyrun_stop
 */
KeyRun* keyrun_start(const AuthnAsk* a) {
    KeyRun* r = xcalloc(1, sizeof *r);
    pthread_t id;
    pthread_mutex_init(&r->lock, NULL);
    pthread_cond_init(&r->told, NULL);
    r->refs = 1;
    r->ask  = authn_ask_copy(a);
    authn_client_data(&r->ask, &r->client);
    sha256(buf_str(&r->client), r->hash);
    if (secrets_live()) {
        r->refs++;
        if (pthread_create(&id, NULL, watch, r))
            unref(r);
        else
            pthread_detach(id);
        return r;
    }
    for (int i = 0; i < SOFT_MAX; i++) {
        const SoftKey* k = soft_plugged[i];
        const bool here  = k && k->via == VIA_INTERNAL;
        if (k && !k->gone && (a->attach == ATTACH_ANY || (a->attach == ATTACH_HERE) == here))
            found(r, soft_port(soft_plugged[i]));
    }
    return r;
}

/**
 * Tell how it stands.
 * @param r (KeyRun*)
 * @return (RunView)
 */
RunView keyrun_look(KeyRun* r) {
    pthread_mutex_lock(&r->lock);
    const RunView v = r->now;
    pthread_mutex_unlock(&r->lock);
    return v;
}

/**
 * Give the PIN that was asked for.
 * @param r (KeyRun*)
 * @param pin (Str)
 * @return (void)
 */
void keyrun_pin(KeyRun* r, Str pin) {
    pthread_mutex_lock(&r->lock);
    secret_free(&r->pin);
    buf_puts(&r->pin, pin);
    r->answered  = true;
    r->now.state = RUN_WORKS;
    pthread_cond_broadcast(&r->told);
    pthread_mutex_unlock(&r->lock);
}

/**
 * Tell which account it is to be.
 * @param r (KeyRun*)
 * @param i (int)
 * @return (void)
 */
void keyrun_pick(KeyRun* r, int i) {
    pthread_mutex_lock(&r->lock);
    r->pick      = i;
    r->answered  = true;
    r->now.state = RUN_WORKS;
    pthread_cond_broadcast(&r->told);
    pthread_mutex_unlock(&r->lock);
}

/**
 * Take the answer.
 * @param r (KeyRun*)
 * @param out (AuthnAnswer*) to be freed
 * @return (void)
 */
void keyrun_take(KeyRun* r, AuthnAnswer* out) {
    pthread_mutex_lock(&r->lock);
    *out   = r->got;
    r->got = (AuthnAnswer){0};
    pthread_mutex_unlock(&r->lock);
}

/**
 * End a run; NULL is allowed.
 * @param r (KeyRun*)
 * @return (void)
 */
void keyrun_stop(KeyRun* r) {
    if (!r)
        return;
    pthread_mutex_lock(&r->lock);
    atomic_store(&r->stop, true);
    pthread_cond_broadcast(&r->told);
    pthread_mutex_unlock(&r->lock);
    unref(r);
}
