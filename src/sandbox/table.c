#include "internal.h"

typedef struct Renderer {
    SbProcess* process;
    SbIdentity who;
    u64 group;
    bool jit, alone;
} Renderer;

struct SbTable {
    VEC(Renderer*) all;
    u64 nameless;
};

/**
 * Return a new table without processes.
 * @return (SbTable*)
 */
SbTable* sandbox_table_new(void) { return xcalloc(1, sizeof(SbTable)); }

/**
 * End a renderer and forget who it was.
 * @param r (Renderer*)
 * @return (void)
 */
static void renderer_free(Renderer* r) {
    sandbox_end(r->process);
    free((char*)r->who.site.p);
    free((char*)r->who.top_site.p);
    free(r);
}

/**
 * End all renderers of a table and free it.
 * @param t (SbTable*)
 * @return (void)
 */
void sandbox_table_free(SbTable* t) {
    for (size_t i = 0; i < t->all.n; i++)
        renderer_free(t->all.p[i]);
    vec_free(&t->all);
    free(t);
}

/**
 * Tell whether a renderer is the one for a document.
 * @param r (const Renderer*)
 * @param site (Str)
 * @param top_site (Str)
 * @param group (u64)
 * @param jit (bool)
 * @return (bool)
 */
static bool fits(const Renderer* r, Str site, Str top_site, u64 group, bool jit) {
    return !r->alone && r->group == group && r->jit == jit && str_eq(r->who.site, site) &&
           str_eq(r->who.top_site, top_site) && !sandbox_ended(r->process);
}

/**
 * Find or start the renderer for a document.
 * @param t (SbTable*)
 * @param site (Str)
 * @param top_site (Str)
 * @param group (u64)
 * @param jit (bool)
 * @return (SbProcess*)
 */
SbProcess* sandbox_table_get(SbTable* t, Str site, Str top_site, u64 group, bool jit) {
    for (size_t i = 0; site.n && i < t->all.n; i++)
        if (fits(t->all.p[i], site, top_site, group, jit))
            return t->all.p[i]->process;
    SbProcess* p = sandbox_take(jit ? SB_RENDERER_JIT : SB_RENDERER);
    if (!p)
        return NULL;
    ipc_set_protocol(sandbox_channel(p), &renderer_protocol);
    Buf name = {0};
    if (site.n)
        buf_puts(&name, site);
    else
        buf_printf(&name, "nobody:%llu", (unsigned long long)++t->nameless);
    Renderer* r     = xcalloc(1, sizeof *r);
    r->process      = p;
    r->group        = group;
    r->jit          = jit;
    r->alone        = !site.n;
    r->who.site     = (Str){str_dupz(buf_str(&name)), name.n};
    r->who.top_site = (Str){str_dupz(top_site), top_site.n};
    buf_free(&name);
    vec_push(&t->all, r);
    return p;
}

/**
 * Return who a renderer is, NULL for one that is not in the table.
 * @param t (SbTable*)
 * @param p (const SbProcess*)
 * @return (SbIdentity*)
 */
SbIdentity* sandbox_table_identity(SbTable* t, const SbProcess* p) {
    for (size_t i = 0; i < t->all.n; i++)
        if (t->all.p[i]->process == p)
            return &t->all.p[i]->who;
    return NULL;
}

/**
 * End a renderer.
 * @param t (SbTable*)
 * @param p (SbProcess*)
 * @return (void)
 */
void sandbox_table_drop(SbTable* t, SbProcess* p) {
    for (size_t i = 0; i < t->all.n; i++)
        if (t->all.p[i]->process == p) {
            renderer_free(t->all.p[i]);
            vec_remove(&t->all, i);
            return;
        }
}
