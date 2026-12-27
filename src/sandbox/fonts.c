#include "internal.h"
#include "text.h"

static IpcShm g_index;

/**
 * Answer a child that asks for a font file, or with no path for the list. False when it asks for
 * something that is not on it.
 * @param p (SbProcess*)
 * @param q (const SbFontAsk*)
 * @param give_id (u32)
 * @return (bool)
 */
bool sb_fonts_give(SbProcess* p, const SbFontAsk* q, u32 give_id) {
    SbFontGive g = {.memory.h = IPC_NO_HANDLE};
    IpcShm file  = {.peer = IPC_NO_HANDLE};
    if (q->path.n) {
        if (!text_installed(q->path))
            return false;
        char* path = str_dupz(q->path);
        if (ipc_shm_file(&file, path))
            g.memory = ipc_shm_share(&file);
        free(path);
    } else {
        if (!g_index.p) {
            Buf b = {0};
            text_index(&b);
            if (ipc_shm_new(&g_index, b.n, false))
                ipc_shm_write(&g_index, 0, b.p, b.n);
            buf_free(&b);
        }
        if (g_index.p)
            g.memory = ipc_shm_share(&g_index);
    }
    const bool ok = ipc_send(sandbox_channel(p), give_id, 0, &g);
    ipc_shm_free(&file);
    return ok;
}

static struct {
    IpcChannel* c;
    u32 ask_id, give_id;
} g_from;

/**
 * Ask the broker for a file and map it.
 * @param path (Str)
 * @param out (IpcShm*)
 * @return (bool)
 */
static bool fetch(Str path, IpcShm* out) {
    IpcIncoming in;
    return ipc_send(g_from.c, g_from.ask_id, 0, &(SbFontAsk){path}) &&
           ipc_await(g_from.c, g_from.give_id, &in, -1) == IPC_GOT &&
           ipc_shm_open(out, &((const SbFontGive*)in.body)->memory, false);
}

/**
 * FontSource.index of a child.
 * @param ud (void*)
 * @param out (Buf*)
 * @return (bool)
 */
static bool far_index(void* ud, Buf* out) {
    IpcShm m;
    if (!fetch(S(""), &m))
        return false;
    buf_put(out, m.p, m.n);
    ipc_shm_free(&m);
    return true;
}

/**
 * FontSource.file of a child.
 * @param ud (void*)
 * @param path (const char*)
 * @param n (size_t*)
 * @return (const u8*)
 */
static const u8* far_file(void* ud, const char* path, size_t* n) {
    IpcShm m;
    if (!fetch(str_c(path), &m))
        return NULL;
    *n = m.n;
    return m.p;
}

/**
 * Let this child get its fonts from the broker, on the thread that reads the channel.
 * @param c (IpcChannel*)
 * @param ask_id (u32)
 * @param give_id (u32)
 * @return (void)
 */
void sb_fonts_install(IpcChannel* c, u32 ask_id, u32 give_id) {
    static const FontSource far = {NULL, far_index, far_file};
    g_from.c                    = c;
    g_from.ask_id               = ask_id;
    g_from.give_id              = give_id;
    text_set_source(&far);
}
