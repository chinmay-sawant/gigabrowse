#include "internal.h"

/* clang-format off */
static const IoName names[] = {
    {"vertex_index", WGSL_VERTEX, false, TY_U32, 0, "uint", "vertex_id"},
    {"instance_index", WGSL_VERTEX, false, TY_U32, 0, "uint", "instance_id"},
    {"position", WGSL_VERTEX, true, TY_F32, 4, "float4", "position"},
    {"clip_distances", WGSL_VERTEX, true, TY_F32, 8, "float", "clip_distance"},
    {"position", WGSL_FRAGMENT, false, TY_F32, 4, "float4", "position"},
    {"front_facing", WGSL_FRAGMENT, false, TY_BOOL, 0, "bool", "front_facing"},
    {"sample_index", WGSL_FRAGMENT, false, TY_U32, 0, "uint", "sample_id"},
    {"sample_mask", WGSL_FRAGMENT, false, TY_U32, 0, "uint", "sample_mask"},
    {"frag_depth", WGSL_FRAGMENT, true, TY_F32, 0, "float", "depth(any)"},
    {"sample_mask", WGSL_FRAGMENT, true, TY_U32, 0, "uint", "sample_mask"},
    {"local_invocation_id", WGSL_COMPUTE, false, TY_U32, 3, "uint3", "thread_position_in_threadgroup"},
    {"local_invocation_index", WGSL_COMPUTE, false, TY_U32, 0, "uint", "thread_index_in_threadgroup"},
    {"global_invocation_id", WGSL_COMPUTE, false, TY_U32, 3, "uint3", "thread_position_in_grid"},
    {"workgroup_id", WGSL_COMPUTE, false, TY_U32, 3, "uint3", "threadgroup_position_in_grid"},
    {"num_workgroups", WGSL_COMPUTE, false, TY_U32, 3, "uint3", "threadgroups_per_grid"}};
/* clang-format on */

/**
 * Add a declaration to a list that has every one once; false: it is there.
 * @param list (Decls*)
 * @param d (Decl*)
 * @return (bool)
 */
static bool add(Decls* list, Decl* d) {
    for (size_t i = 0; i < list->n; i++)
        if (list->p[i] == d)
            return false;
    vec_push(list, d);
    return true;
}

/**
 * Collect the functions that an entry point needs, those that others call first, and the
 * variables and overrides.
 * @param fn (Decl*)
 * @param fns (Decls*)
 * @param vars (Decls*)
 * @return (void)
 */
void rf_closure(Decl* fn, Decls* fns, Decls* vars) {
    for (size_t i = 0; i < fns->n; i++)
        if (fns->p[i] == fn)
            return;
    for (size_t i = 0; i < fn->calls.n; i++)
        rf_closure(fn->calls.p[i], fns, vars);
    for (size_t i = 0; i < fn->uses.n; i++)
        add(vars, fn->uses.p[i]);
    vec_push(fns, fn);
}

/**
 * Collect the overrides that an expression needs, and those that these need.
 * @param e (const Expr*)
 * @param to (Decls*)
 * @return (void)
 */
static void late_names(const Expr* e, Decls* to) {
    if (!e || e->v)
        return;
    if (e->kind == EX_NAME && e->d && e->d->kind == D_OVERRIDE && add(to, e->d))
        late_names(e->d->init, to);
    late_names(e->a, to);
    late_names(e->b, to);
    for (u32 i = 0; i < e->nargs; i++)
        late_names(e->args[i], to);
}

/**
 * Collect the overrides in the lengths of an array.
 * @param t (const Type*)
 * @param to (Decls*)
 * @return (void)
 */
static void late_lengths(const Type* t, Decls* to) {
    for (; t && t->kind == TY_ARRAY; t = t->of)
        late_names(t->late, to);
}

/**
 * Find what a built in input or output is, and check its type.
 * @param m (WgslModule*)
 * @param stage (u8)
 * @param io (const Io*)
 * @param tok (u32)
 * @return (const IoName*)
 */
static const IoName* find_builtin(WgslModule* m, u8 stage, const Io* io, u32 tok) {
    const Str name   = io->a->builtin;
    const Type* t    = io->t;
    const IoName* is = NULL;
    for (size_t i = 0; i < ARRAY_LEN(names); i++)
        if (names[i].stage == stage && names[i].out == (io->param < 0) &&
            str_eq(name, str_c(names[i].name)))
            is = &names[i];
    if (!is)
        wgsl_fail(m, tok, "'" STR_FMT "' is not there in this stage", STR_ARG(str_cut(name, 40)));
    const bool clips = !strcmp(is->name, "clip_distances");
    const u8 n       = t->kind == TY_VEC ? t->n : clips && t->kind == TY_ARRAY ? 8 : 0;
    if (ty_scalar(t)->kind != is->kind || n != is->n ||
        (clips && (t->count > 8 || !m->clip_distances)))
        wgsl_fail(m, tok, "'" STR_FMT "' has another type", STR_ARG(str_cut(name, 40)));
    return is;
}

/**
 * Add one input or output, and check that it may be one.
 * @param m (WgslModule*)
 * @param entry (const Decl*)
 * @param io (Io)
 * @param tok (u32)
 * @param out (Ios*)
 * @return (void)
 */
static void add_io(WgslModule* m, const Decl* entry, Io io, u32 tok, Ios* out) {
    const bool gives = io.param < 0;
    const Attrs* a   = io.a;
    const u8 stage   = (u8)entry->attrs->stage;
    if (a->builtin.n) {
        io.builtin = find_builtin(m, stage, &io, tok);
    } else if (!a->location) {
        wgsl_fail(m, tok, "this needs a location, or to be built in");
    } else if (stage == WGSL_COMPUTE) {
        wgsl_fail(m, tok, "a compute shader has no locations");
    } else {
        io.location = (u32)a->location->v[0].i;
        if (stage == (gives ? WGSL_VERTEX : WGSL_FRAGMENT) && ty_is_int(ty_scalar(io.t)) &&
            !SAME(a->interpolation, "flat"))
            wgsl_fail(m, tok, "whole numbers between stages need @interpolate(flat)");
    }
    for (size_t i = 0; i < out->n; i++) {
        const Io* o = &out->p[i];
        if ((o->param < 0) != gives || o->builtin != io.builtin)
            continue;
        const bool twin =
            a->blend_src && o->a->blend_src && a->blend_src->v[0].i != o->a->blend_src->v[0].i;
        if (io.builtin || (o->location == io.location && !twin))
            wgsl_fail(m, tok, "this input or output is there twice");
    }
    vec_push(out, io);
}

/**
 * List what an entry point gets and gives.
 * @param m (WgslModule*)
 * @param entry (const Decl*)
 * @param out (Ios*)
 * @return (void)
 */
void rf_ios(WgslModule* m, const Decl* entry, Ios* out) {
    for (i32 i = -1; i < (i32)entry->nparams; i++) {
        const Type* t  = i < 0 ? entry->gives : entry->params[i]->t;
        const Attrs* a = i < 0 ? entry->gives_attrs : entry->params[i]->attrs;
        const u32 tok  = i < 0 ? entry->tok : entry->params[i]->tok;
        if (!t)
            continue;
        if (t->kind != TY_STRUCT) {
            add_io(m, entry, (Io){.t = t, .a = a, .param = i, .member = -1}, tok, out);
            continue;
        }
        for (u32 k = 0; k < t->s->n; k++)
            add_io(m, entry,
                   (Io){.t      = t->s->m[k].t,
                        .a      = t->s->m[k].attrs ? t->s->m[k].attrs : a,
                        .param  = i,
                        .member = (i32)k},
                   t->s->m[k].tok, out);
    }
}

/**
 * Describe a location for the pipeline.
 * @param m (WgslModule*)
 * @param io (const Io*)
 * @return (WgslVary)
 */
static WgslVary vary_of(WgslModule* m, const Io* io) {
    static const u8 scalars[]         = {[TY_BOOL] = WGSL_BOOL,
                                         [TY_I32]  = WGSL_I32,
                                         [TY_U32]  = WGSL_U32,
                                         [TY_F32]  = WGSL_F32,
                                         [TY_F16]  = WGSL_F16};
    static const char* const kinds[]  = {"perspective", "linear", "flat"};
    static const char* const places[] = {"center", "centroid", "sample", "first", "either"};
    WgslVary v                        = {.location = io->location,
                                         .base     = scalars[ty_scalar(io->t)->kind],
                                         .n        = io->t->kind == TY_VEC ? io->t->n : 1};
    const Str k = io->a->interpolation, s = io->a->sampling;
    while (k.n && v.interpolation < 3 && !str_eq(k, str_c(kinds[v.interpolation])))
        v.interpolation++;
    while (s.n && v.sampling < 5 && !str_eq(s, str_c(places[v.sampling])))
        v.sampling++;
    if (v.interpolation == 3 || v.sampling == 5 ||
        (s.n && (v.sampling >= WGSL_FIRST) != (v.interpolation == WGSL_FLAT)))
        wgsl_fail(m, io->a->tok, "there is no such interpolation");
    if (v.interpolation == WGSL_FLAT && !s.n)
        v.sampling = WGSL_FIRST;
    v.blend_src = io->a->blend_src ? (u8)io->a->blend_src->v[0].i : 0;
    return v;
}

/**
 * Note a builtin input or output that a pipeline cares about.
 * @param e (WgslEntry*)
 * @param io (const Io*)
 * @return (void)
 */
static void note_builtin(WgslEntry* e, const Io* io) {
    const Str s    = str_c(io->builtin->name);
    const bool out = io->builtin->out;
    e->writes_depth |= SAME(s, "frag_depth");
    e->writes_mask |= out && SAME(s, "sample_mask");
    e->reads_mask |= !out && SAME(s, "sample_mask");
    e->reads_sample |= SAME(s, "sample_index");
    e->reads_facing |= SAME(s, "front_facing");
    e->reads_vertex |= SAME(s, "vertex_index") || SAME(s, "instance_index");
    if (SAME(s, "clip_distances"))
        e->clip_distances = io->t->count;
}

/**
 * Describe a variable that is bound from outside.
 * @param d (const Decl*)
 * @return (WgslBinding)
 */
static WgslBinding binding_of(const Decl* d) {
    static const u8 gives[] = {[TY_I32] = WGSL_I32, [TY_U32] = WGSL_U32, [TY_F32] = WGSL_F32};
    const Type* t           = d->t;
    WgslBinding b = {.group = d->group, .binding = d->binding, .dim = t->dim, .access = t->access};
    switch ((TypeKind)t->kind) {
    case TY_SAMPLER:
        b.kind    = WGSL_BIND_SAMPLER;
        b.compare = t->compare;
        break;
    case TY_TEXTURE:
        b.kind         = WGSL_BIND_TEXTURE;
        b.gives        = gives[t->of->kind];
        b.depth        = t->depth;
        b.multisampled = t->multisampled;
        break;
    case TY_STORAGE_TEXTURE:
        b.kind  = WGSL_BIND_STORAGE_TEXTURE;
        b.gives = gives[t->of->kind];
        b.texel = str_c(wgsl_texels[t->texel].name);
        break;
    case TY_EXTERNAL:
        b.kind = WGSL_BIND_EXTERNAL;
        break;
    default:
        b.kind     = d->space == SP_UNIFORM         ? WGSL_BIND_UNIFORM
                     : d->access == WGSL_READ_WRITE ? WGSL_BIND_STORAGE
                                                    : WGSL_BIND_STORAGE_READ;
        b.min_size = t->size;
        break;
    }
    return b;
}

/**
 * Note which of its bindings an entry point uses together.
 * @param e (WgslEntry*)
 * @param fns (const Decls*)
 * @param bound (const Decls*) in the order of the bindings
 * @return (void)
 */
static void note_pairs(WgslEntry* e, const Decls* fns, const Decls* bound) {
    for (size_t f = 0; f < fns->n; f++)
        for (size_t i = 0; i < fns->p[f]->pairs_seen.n; i++) {
            WgslPair p = fns->p[f]->pairs_seen.p[i], at = {0};
            for (u32 k = 0; k < bound->n; k++) {
                at.texture = bound->p[k]->id == p.texture ? k : at.texture;
                at.sampler = bound->p[k]->id == p.sampler ? k : at.sampler;
            }
            vec_push(&e->pairs, at);
            e->bindings.p[at.texture].filtered = true;
        }
}

/**
 * Describe what an entry point gets and gives; returns whether it gives a position.
 * @param m (WgslModule*)
 * @param e (WgslEntry*)
 * @return (bool)
 */
static bool describe_io(WgslModule* m, WgslEntry* e) {
    bool position = false;
    for (size_t i = 0; i < m->ios.n; i++) {
        const Io* io = &m->ios.p[i];
        if (io->builtin) {
            position |= io->builtin->out && !strcmp(io->builtin->name, "position");
            note_builtin(e, io);
        } else if (io->param < 0) {
            e->dual_source |= io->a->blend_src != NULL;
            vec_push(&e->out, vary_of(m, io));
        } else {
            vec_push(&e->in, vary_of(m, io));
        }
    }
    return position;
}

/**
 * Check the size of a workgroup as far as it is known.
 * @param m (WgslModule*)
 * @param d (const Decl*)
 * @return (void)
 */
static void check_workgroup(WgslModule* m, const Decl* d) {
    if ((d->attrs->stage == WGSL_COMPUTE) != (d->attrs->workgroup[0] != NULL))
        wgsl_fail(m, d->tok, "@workgroup_size is for compute shaders, and they need it");
    for (int i = 0; i < 3 && d->attrs->workgroup[i]; i++) {
        Expr* w = d->attrs->workgroup[i];
        if (!ty_is_int(ex_value(m, w)) || (!w->v && !w->late))
            wgsl_fail(m, w->tok, "a workgroup size is a whole number that is known");
        ex_settle(m, w);
        if (w->v && w->v[0].i < 1)
            wgsl_fail(m, w->tok, "a workgroup size is at least 1");
        late_names(w, &m->vars);
    }
}

/**
 * Describe a variable or override that an entry point uses. Returns what is wrong, or NULL.
 * @param m (WgslModule*)
 * @param e (WgslEntry*)
 * @param v (Decl*)
 * @return (const char*)
 */
static const char* describe_var(WgslModule* m, WgslEntry* e, Decl* v) {
    late_names(v->init, &m->vars);
    late_lengths(v->t, &m->vars);
    if (v->kind == D_OVERRIDE)
        vec_push(&e->overrides, (u32)v->number);
    if (v->space == SP_WORKGROUP && e->stage != WGSL_COMPUTE)
        return "memory of a workgroup is only there in compute shaders";
    if (v->space == SP_STORAGE && v->access == WGSL_READ_WRITE && e->stage == WGSL_VERTEX)
        return "a vertex shader cannot write to storage";
    if (v->kind != D_VAR ||
        (v->space != SP_UNIFORM && v->space != SP_STORAGE && v->space != SP_HANDLE))
        return NULL;
    for (size_t k = 0; k < m->bound.n; k++)
        if (m->bound.p[k]->group == v->group && m->bound.p[k]->binding == v->binding)
            return "two variables have the same binding";
    vec_push(&m->bound, v);
    vec_push(&e->bindings, binding_of(v));
    return NULL;
}

/**
 * Describe an entry point.
 * @param m (WgslModule*)
 * @param d (Decl*)
 * @return (void)
 */
static void describe(WgslModule* m, Decl* d) {
    const u8 stage = (u8)d->attrs->stage;
    m->fns.n = m->vars.n = m->bound.n = m->ios.n = 0;
    vec_push(&m->entries, (WgslEntry){.name = d->name, .stage = stage});
    WgslEntry* e = &vec_last(&m->entries);
    if (!(d->only >> stage & 1))
        wgsl_fail(m, d->tok, "this uses something that is not there in its stage");
    if (stage == WGSL_COMPUTE && d->gives)
        wgsl_fail(m, d->tok, "a compute shader gives nothing");
    rf_ios(m, d, &m->ios);
    if (!describe_io(m, e) && stage == WGSL_VERTEX)
        wgsl_fail(m, d->tok, "a vertex shader has to give a position");
    rf_closure(d, &m->fns, &m->vars);
    check_workgroup(m, d);
    for (size_t i = 0; i < m->vars.n; i++) {
        const char* wrong = describe_var(m, e, m->vars.p[i]);
        if (wrong)
            wgsl_fail(m, d->tok, "%s", wrong);
    }
    note_pairs(e, &m->fns, &m->bound);
}

/**
 * Describe the overrides and all entry points.
 * @param m (WgslModule*)
 * @return (void)
 */
void wgsl_reflect(WgslModule* m) {
    static const u8 scalars[] = {[TY_BOOL] = WGSL_BOOL,
                                 [TY_I32]  = WGSL_I32,
                                 [TY_U32]  = WGSL_U32,
                                 [TY_F32]  = WGSL_F32,
                                 [TY_F16]  = WGSL_F16};
    for (size_t i = 0; i < m->override_decls.n; i++) {
        const Decl* d = m->override_decls.p[i];
        vec_push(&m->overrides, (WgslOverride){.name      = d->name,
                                               .id        = d->given_id,
                                               .type      = scalars[d->t->kind],
                                               .has_value = d->init != NULL});
    }
    for (size_t i = 0; i < m->decls.n; i++) {
        Decl* d = m->decls.p[i];
        if (d->kind != D_FN || d->attrs->stage < 0)
            continue;
        vec_push(&m->entry_decls, d);
        describe(m, d);
    }
}

/**
 * Return the entry points of a module.
 * @param m (const WgslModule*)
 * @param n (size_t*)
 * @return (const WgslEntry*)
 */
const WgslEntry* wgsl_entries(const WgslModule* m, size_t* n) {
    *n = m->failed ? 0 : m->entries.n;
    return m->entries.p;
}

/**
 * Return the overrides of a module.
 * @param m (const WgslModule*)
 * @param n (size_t*)
 * @return (const WgslOverride*)
 */
const WgslOverride* wgsl_overrides(const WgslModule* m, size_t* n) {
    *n = m->failed ? 0 : m->overrides.n;
    return m->overrides.p;
}

/**
 * Read and check a shader.
 * @param source (Str)
 * @param caps (const WgslCaps*)
 * @return (WgslModule*)
 */
WgslModule* wgsl_parse(Str source, const WgslCaps* caps) {
    WgslModule* m = xcalloc(1, sizeof *m);
    m->src        = arena_str(&m->mem, source);
    m->caps       = *caps;
    if (setjmp(m->out))
        return m;
    wgsl_lex(m);
    wgsl_parse_all(m);
    wgsl_check_all(m);
    wgsl_reflect(m);
    return m;
}

/**
 * Return what is wrong with a module, or NULL.
 * @param m (const WgslModule*)
 * @return (const WgslMessage*)
 */
const WgslMessage* wgsl_error(const WgslModule* m) { return m->failed ? &m->error : NULL; }

/**
 * Free the lists of a declaration.
 * @param d (Decl*)
 * @return (void)
 */
static void decl_free(Decl* d) {
    vec_free(&d->uses);
    vec_free(&d->calls);
    vec_free(&d->pairs_seen);
}

/**
 * Free a module; NULL is fine.
 * @param m (WgslModule*)
 * @return (void)
 */
void wgsl_free(WgslModule* m) {
    if (!m)
        return;
    for (size_t i = 0; i < m->decls.n; i++)
        decl_free(m->decls.p[i]);
    for (size_t i = 0; i < m->entries.n; i++) {
        WgslEntry* e = &m->entries.p[i];
        vec_free(&e->bindings);
        vec_free(&e->in);
        vec_free(&e->out);
        vec_free(&e->pairs);
        vec_free(&e->overrides);
    }
    vec_free(&m->toks);
    vec_free(&m->decls);
    map_free(&m->names);
    vec_free(&m->types);
    vec_free(&m->scope);
    vec_free(&m->overrides);
    vec_free(&m->override_decls);
    vec_free(&m->entries);
    vec_free(&m->entry_decls);
    vec_free(&m->fns);
    vec_free(&m->vars);
    vec_free(&m->bound);
    vec_free(&m->ios);
    arena_free(&m->mem);
    free(m);
}
