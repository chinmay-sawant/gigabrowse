#include "far.h"
#include "far_media.h"
#include "os.h"
#include <pthread.h>

enum { ASK_MS = 20000, PART = 512 << 10, WHOLE_MOST = 512 << 20, KEY_MOST = 8192, ZONE_MOST = 63 };

typedef enum { CQ_SCAN, CQ_BODY, CQ_MAY, CQ_WRITE, CQ_DROP, CQ_ZONE, CQ_COUNT } CacheAsk;

enum { CM_ASK, CM_ANSWER, CM_PART, CM_COUNT };

typedef struct CmAsk {
    u32 what;
    u64 id;
    Str key;
    Str bytes;
} CmAsk;

typedef struct CmAnswer {
    bool ok;
    Str bytes;
} CmAnswer;

static const IpcMessage messages[] = {
    [CM_ASK]    = IPC_MESSAGE(CmAsk, IPC_CHILD, IPC_NUM(CmAsk, what, CQ_COUNT - 1),
                              IPC_NUM(CmAsk, id, UINT64_MAX), IPC_BLOB(CmAsk, key, KEY_MOST),
                              IPC_BLOB(CmAsk, bytes, PART)),
    [CM_ANSWER] = IPC_MESSAGE(CmAnswer, IPC_BROKER, IPC_NUM(CmAnswer, ok, 1),
                              IPC_BLOB(CmAnswer, bytes, PART)),
    [CM_PART]   = IPC_MESSAGE(CmAnswer, IPC_BROKER | IPC_CHILD, IPC_NUM(CmAnswer, ok, 0),
                              IPC_BLOB(CmAnswer, bytes, PART))};

static const IpcProtocol protocol = {"caches", messages, CM_COUNT};

/**
 * Send all but the last piece of something long.
 * @param c (IpcChannel*)
 * @param s (Str)
 * @return (Str) the rest
 */
static Str send_parts(IpcChannel* c, Str s) {
    for (; s.n > PART; s = str_sub(s, PART, s.n)) {
        if (ipc_unsent(c) > IPC_QUEUE_MAX / 2)
            ipc_flush(c, ASK_MS);
        if (!ipc_send(c, CM_PART, 0, &(CmAnswer){.bytes = str_sub(s, 0, PART)}))
            return S("");
    }
    return s;
}

typedef struct Keeper {
    IpcChannel* c;
    Buf dir, site;
} Keeper;

/**
 * Tell whether a key is one that a renderer has caches under. The thread knows of one site only:
 * that which the process was started for.
 * @param k (const Keeper*)
 * @param key (Str)
 * @return (bool)
 */
static bool has_key(const Keeper* k, Str key) {
    const ptrdiff_t top = str_find_ch(key, '^');
    Buf site            = {0};
    const bool ok       = str_find(key, S("^^")) < 0 && str_find_ch(key, '\n') < 0 &&
                    sandbox_site(top < 0 ? key : str_sub(key, (size_t)top + 1, key.n), &site) &&
                    str_eq(buf_str(&site), buf_str(&k->site));
    buf_free(&site);
    return ok;
}

/**
 * Read the file of a time zone of the system.
 * @param name (Str) such as Europe/Rome
 * @param out (Buf*)
 * @return (bool) false: that is no name of one
 */
static bool zone(Str name, Buf* out) {
    char text[ZONE_MOST + 1];
    if (!name.n || name.n > ZONE_MOST || name.p[0] == '/')
        return false;
    for (size_t i = 0; i < name.n; i++)
        if (!ch_alpha((u8)name.p[i]) && !ch_digit((u8)name.p[i]) && !strchr("_+-/", name.p[i]))
            return false;
    snprintf(text, sizeof text, STR_FMT, STR_ARG(name));
    return os_zone_file(text, out);
}

/**
 * Do what a renderer asks for.
 * @param k (const Keeper*)
 * @param q (const CmAsk*)
 * @param bytes (Str)
 * @param out (Buf*)
 * @return (bool)
 */
static bool answer(const Keeper* k, const CmAsk* q, Str bytes, Buf* out) {
    if (q->what == CQ_ZONE)
        return zone(q->key, out);
    const Str dir  = buf_str(&k->dir);
    const bool may = has_key(k, q->key) && dir.n;
    if (q->what == CQ_SCAN)
        return may && web_cache_heads(dir, q->key, out);
    if (q->what == CQ_BODY)
        return may && web_cache_file(dir, q->key, q->id, out);
    if (q->what == CQ_MAY)
        return may && web_cache_may(dir, q->key);
    if (q->what == CQ_DROP)
        return may && web_cache_put(dir, q->key, q->id, S(""));
    return may && web_cache_may(dir, q->key) && web_cache_put(dir, q->key, q->id, bytes);
}

/**
 * Thread: serve a renderer until it is gone.
 * @param ud (void*) Keeper
 * @return (void*)
 */
static void* serve(void* ud) {
    Keeper* k = ud;
    Buf parts = {0};
    IpcIncoming in;
    while (parts.n < WHOLE_MOST && ipc_recv(k->c, &in, -1) == IPC_GOT) {
        if (in.id == CM_PART) {
            buf_puts(&parts, ((const CmAnswer*)in.body)->bytes);
            continue;
        }
        const CmAsk* q = in.body;
        Buf out        = {0};
        buf_puts(&parts, q->bytes);
        const bool ok   = answer(k, q, buf_str(&parts), &out);
        const Str rest  = send_parts(k->c, buf_str(&out));
        const bool sent = ipc_send(k->c, CM_ANSWER, 0, &(CmAnswer){ok, rest});
        ipc_flush(k->c, ASK_MS);
        buf_free(&out);
        parts.n = 0;
        if (!sent)
            break;
    }
    ipc_free(k->c);
    buf_free(&parts);
    buf_free(&k->dir);
    buf_free(&k->site);
    free(k);
    return NULL;
}

/**
 * Give a new renderer the way to the files of its caches, if any are kept, and of time zones.
 * @param pr (FarProcess*)
 * @return (void)
 */
void far_caches_give(FarProcess* pr) {
    IpcHandle ends[2];
    pthread_t th;
    const Str dir = net_profile_dir(pr->b->net);
    if (!ipc_pair(ends))
        return;
    Keeper* k = xcalloc(1, sizeof *k);
    k->c      = ipc_open(ends[0], IPC_BROKER, &protocol);
    buf_puts(&k->dir, dir);
    buf_puts(&k->site, buf_str(&pr->site));
    if (!pthread_create(&th, NULL, serve, k)) {
        pthread_detach(th);
        far_send_process(pr, FM_CACHES, 0, &(FmMedia){dir.n > 0, {.h = ends[1], .size = 1}});
    } else {
        ipc_free(k->c);
        buf_free(&k->dir);
        buf_free(&k->site);
        free(k);
    }
    os_sock_close((int)ends[1]);
}

static struct {
    pthread_mutex_t lock;
    IpcChannel* c;
} g = {.lock = PTHREAD_MUTEX_INITIALIZER};

/**
 * Ask the browser, from any thread.
 * @param what (CacheAsk)
 * @param key (Str)
 * @param id (u64)
 * @param bytes (Str)
 * @param out (Buf*) or NULL
 * @return (bool)
 */
static bool ask(CacheAsk what, Str key, u64 id, Str bytes, Buf* out) {
    bool ok = false, over = false;
    pthread_mutex_lock(&g.lock);
    if (g.c && key.n <= KEY_MOST && bytes.n < WHOLE_MOST) {
        const Str rest = send_parts(g.c, bytes);
        over = !ipc_send(g.c, CM_ASK, 0, &(CmAsk){what, id, key, rest}) || !ipc_flush(g.c, ASK_MS);
        for (bool more = !over; more;) {
            IpcIncoming in;
            over = ipc_recv(g.c, &in, ASK_MS) != IPC_GOT;
            if (over)
                break;
            const CmAnswer* a = in.body;
            if (out)
                buf_puts(out, a->bytes);
            more = in.id == CM_PART;
            ok   = a->ok;
        }
    }
    if (over) {
        ipc_free(g.c);
        g.c = NULL;
    }
    pthread_mutex_unlock(&g.lock);
    return ok && !over;
}

/**
 * WebCacheFiles.scan.
 * @param key (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void scan(Str key, Buf* out) { ask(CQ_SCAN, key, 0, S(""), out); }

/**
 * WebCacheFiles.read.
 * @param key (Str)
 * @param id (u64)
 * @param out (Buf*)
 * @return (bool)
 */
static bool body(Str key, u64 id, Buf* out) { return ask(CQ_BODY, key, id, S(""), out); }

/**
 * WebCacheFiles.may.
 * @param key (Str)
 * @return (bool)
 */
static bool may(Str key) { return ask(CQ_MAY, key, 0, S(""), NULL); }

/**
 * WebCacheFiles.write.
 * @param key (Str)
 * @param id (u64)
 * @param bytes (Str) empty: it goes
 * @return (bool)
 */
static bool put(Str key, u64 id, Str bytes) {
    return ask(bytes.n ? CQ_WRITE : CQ_DROP, key, id, bytes, NULL);
}

/**
 * Ask the browser for the file of a time zone; for js_zones_elsewhere.
 * @param name (const char*)
 * @param out (Buf*)
 * @return (bool)
 */
bool far_zone_file(const char* name, Buf* out) { return ask(CQ_ZONE, str_c(name), 0, S(""), out); }

/**
 * Keep the files of caches with the browser from now on, and get those of time zones there.
 * @param h (IpcHandle) taken
 * @param caches (bool) false: this window leaves no files
 * @return (void)
 */
void far_caches_join(IpcHandle h, bool caches) {
    static const WebCacheFiles there = {scan, body, may, put};
    if (g.c)
        return;
    g.c = ipc_open(h, IPC_CHILD, &protocol);
    if (caches)
        web_cache_elsewhere(&there);
}
