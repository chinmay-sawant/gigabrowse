#include "ext_far.h"
#include "os.h"
#include <math.h>
#include <openssl/evp.h>
#include <stdio.h>

enum { EXTS_MAX = 200, SAVE_MS = 500, FILES_KEPT = 16 << 20 };

Exts exts;

static const char* const area_files[] = {"local.json", "sync.json", NULL};

/**
 * Find an extension.
 * @param id (Str)
 * @return (Ext*) or NULL
 */
Ext* ext_find(Str id) {
    for (size_t i = 0; i < exts.n; i++)
        if (str_eq(str_c(exts.p[i]->id), id))
            return exts.p[i];
    return NULL;
}

/**
 * Tell whether an extension has a permission now.
 * @param e (const Ext*)
 * @param p (ExtPerm)
 * @return (bool)
 */
bool ext_has(const Ext* e, ExtPerm p) { return atomic_load(&e->sh->perms) & EPB_OF(p); }

/**
 * Tell whether the user lets an extension work in tabs that show a site.
 * @param e (const Ext*)
 * @param top_url (Str) of the tab
 * @return (bool)
 */
bool ext_allowed(const Ext* e, Str top_url) {
    Url u;
    bool listed = false;
    if (!e->on || !url_parse(top_url, NULL, &u))
        return e->on && !e->only;
    for (size_t i = 0; i < e->sites.n && !listed; i++) {
        Str site = str_c(e->sites.p[i]);
        listed   = str_eq(u.host, site) || (u.host.n > site.n && str_ends(u.host, site) &&
                                          u.host.p[u.host.n - site.n - 1] == '.');
    }
    url_free(&u);
    return listed == e->only;
}

/**
 * Tell whether an extension has access to an address by its permissions.
 * @param e (const Ext*)
 * @param u (const Url*)
 * @return (bool)
 */
bool ext_may(const Ext* e, const Url* u) { return patterns_fit(&e->hosts, u); }

/**
 * Put together what hosts and permissions an extension has: those it was installed with and those
 * that the user granted later.
 * @param e (Ext*)
 * @return (void)
 */
void ext_hosts_changed(Ext* e) {
    e->hosts.n = 0;
    for (size_t i = 0; i < e->m->hosts.n; i++)
        vec_push(&e->hosts, e->m->hosts.p[i]);
    for (size_t i = 0; i < e->extras.n; i++) {
        ExtPattern p;
        if (pattern_parse(str_c(e->extras.p[i]), &p))
            vec_push(&e->hosts, p);
    }
    atomic_store(&e->sh->perms, e->m->perms | (e->granted & e->m->optional));
    far_ext_perms(e);
}

/**
 * Free a text that was read from a package, for map values.
 * @param b (Buf*)
 * @return (void)
 */
static void kept_free(Buf* b) {
    buf_free(b);
    free(b);
}

/**
 * Forget the files of an extension that were kept.
 * @param e (Ext*)
 * @return (void)
 */
static void files_forget(Ext* e) {
    for (size_t i = 0; i < e->files.cap; i++)
        if (e->files.ents[i].used)
            kept_free(e->files.ents[i].val);
    for (size_t i = 0; i < e->sheets.cap; i++)
        if (e->sheets.ents[i].used)
            sheet_unref(e->sheets.ents[i].val);
    map_free(&e->files);
    map_free(&e->sheets);
}

/**
 * Return the text of a file that goes into pages, without the mark some begin with.
 * @param e (Ext*)
 * @param path (Str)
 * @return (Str) empty when there is none
 */
Str ext_file(Ext* e, Str path) {
    path   = rooted(path);
    Buf* b = map_get(&e->files, path);
    if (!b) {
        size_t all = 0;
        for (size_t i = 0; i < e->files.cap; i++)
            all += e->files.ents[i].used ? ((Buf*)e->files.ents[i].val)->n : 0;
        if (all > FILES_KEPT)
            files_forget(e);
        b = xcalloc(1, sizeof *b);
        if (!pack_read(e->pack, path, b)) {
            kept_free(b);
            return S("");
        }
        map_set(&e->files, path, b);
    }
    Str s = buf_str(b);
    return str_starts(s, S("\xEF\xBB\xBF")) ? str_sub(s, 3, s.n) : s;
}

/**
 * Return the name of a file of an extension in the profile.
 * @param id (const char*)
 * @param file (const char*)
 * @param out (char*) room for 160
 * @return (const char*)
 */
static const char* name_of(const char* id, const char* file, char* out) {
    snprintf(out, 160, "extensions/%s/%s", id, file);
    return out;
}

/**
 * Append a list of texts as JSON.
 * @param b (Buf*)
 * @param key (const char*)
 * @param list (char* const*)
 * @param n (size_t)
 * @return (void)
 */
static void put_list(Buf* b, const char* key, char* const* list, size_t n) {
    buf_printf(b, ",\"%s\":[", key);
    for (size_t i = 0; i < n; i++) {
        buf_puts(b, i ? S(",") : S(""));
        json_quote(b, str_c(list[i]));
    }
    buf_putc(b, ']');
}

/**
 * Append the state of the rule files.
 * @param e (const Ext*)
 * @param b (Buf*)
 * @return (void)
 */
static void put_rules(const Ext* e, Buf* b) {
    buf_puts(b, S(",\"rules\":{"));
    for (size_t i = 0; i < e->rules.n; i++) {
        const ExtRuleFile* f = &e->rules.p[i];
        buf_puts(b, i ? S(",") : S(""));
        json_quote(b, e->m->rulesets.p[i].id);
        buf_printf(b, ":{\"on\":%s,\"off\":[", f->on ? "true" : "false");
        for (size_t k = 0; k < f->off.n; k++)
            buf_printf(b, "%s%u", k ? "," : "", f->off.p[k]);
        buf_puts(b, S("]}"));
    }
    buf_putc(b, '}');
    if (e->dynamic.json) {
        buf_puts(b, S(",\"dynamic\":"));
        buf_puts(b, str_c(e->dynamic.json));
    }
}

/**
 * Append what the user has said about programs that an extension wants to talk with.
 * @param e (const Ext*)
 * @param b (Buf*)
 * @return (void)
 */
static void put_apps(const Ext* e, Buf* b) {
    buf_puts(b, S(",\"apps\":["));
    for (size_t i = 0; i < e->apps.n; i++) {
        const ExtApp* a = &e->apps.p[i];
        if (a->passing)
            continue;
        buf_puts(b, b->p[b->n - 1] == '[' ? S("{") : S(",{"));
        json_field(b, "name", str_c(a->name));
        json_field(b, "program", str_c(a->program));
        buf_printf(b, ",\"yes\":%s}", a->yes ? "true" : "false");
    }
    buf_putc(b, ']');
}

/**
 * Write the state of an extension to the profile.
 * @param e (const Ext*)
 * @return (void)
 */
static void state_write(const Ext* e) {
    Buf b = {0};
    char name[160];
    buf_printf(&b, "{\"on\":%s,\"proven\":%s,\"only\":%s,\"when\":%.0f,\"granted\":\"%llx\"",
               e->on ? "true" : "false", e->proven ? "true" : "false", e->only ? "true" : "false",
               e->when, (unsigned long long)e->granted);
    if (e->path) {
        buf_puts(&b, S(",\"path\":"));
        json_quote(&b, str_c(e->path));
    }
    if (e->last) {
        buf_puts(&b, S(",\"last\":"));
        json_quote(&b, str_c(e->last));
    }
    put_list(&b, "sites", e->sites.p, e->sites.n);
    put_list(&b, "extras", e->extras.p, e->extras.n);
    buf_puts(&b, S(",\"wants\":["));
    bool first = true;
    for (size_t i = 0; i < e->wants.cap; i++)
        if (e->wants.ents[i].used) {
            buf_puts(&b, first ? S("") : S(","));
            json_quote(&b, e->wants.ents[i].key);
            first = false;
        }
    buf_putc(&b, ']');
    put_apps(e, &b);
    put_rules(e, &b);
    buf_puts(&b, S(",\"scripts\":["));
    first = true;
    for (size_t i = 0; i < e->added.n; i++)
        if (e->added.p[i]->lasting) {
            buf_puts(&b, first ? S("") : S(","));
            buf_puts(&b, e->added.p[i]->json);
            first = false;
        }
    buf_printf(&b, "],\"open\":[%s,%s],\"counts\":%s}", e->area[0].open ? "true" : "false",
               e->area[1].open ? "true" : "false", e->counts ? "true" : "false");
    profile_write(&app.prof, name_of(e->id, "state.json", name), buf_str(&b));
    buf_free(&b);
}

/**
 * Write a storage area to the profile.
 * @param e (const Ext*)
 * @param k (ExtAreaKind)
 * @return (void)
 */
static void area_write(const Ext* e, ExtAreaKind k) {
    const Map* m = &e->area[k].vals;
    Buf b        = {0};
    char name[160];
    buf_reserve(&b, e->area[k].bytes + 1024);
    buf_putc(&b, '{');
    for (size_t i = 0; i < m->cap; i++) {
        if (!m->ents[i].used)
            continue;
        buf_puts(&b, b.n > 1 ? S(",") : S(""));
        json_quote(&b, m->ents[i].key);
        buf_putc(&b, ':');
        buf_puts(&b, str_c(m->ents[i].val));
    }
    buf_putc(&b, '}');
    profile_write(&app.prof, name_of(e->id, area_files[k], name), buf_str(&b));
    buf_free(&b);
}

/**
 * Write what has changed of an extension.
 * @param e (Ext*)
 * @return (void)
 */
static void save_now(Ext* e) {
    e->save_due = 0;
    if (e->changed)
        state_write(e);
    e->changed = false;
    for (int k = 0; k < AREA_SESSION; k++)
        if (e->area[k].changed) {
            area_write(e, k);
            e->area[k].changed = false;
        }
}

/**
 * Plan to write the state of an extension.
 * @param e (Ext*)
 * @return (void)
 */
void ext_save(Ext* e) {
    e->changed = true;
    if (!e->save_due)
        e->save_due = now_ms() + SAVE_MS;
}

/**
 * Write what is due.
 * @param now (f64)
 * @return (f64) when to call again
 */
f64 ext_save_pump(f64 now) {
    f64 next = INFINITY;
    for (size_t i = 0; i < exts.n; i++) {
        Ext* e = exts.p[i];
        for (int k = 0; k < AREA_SESSION && !e->save_due; k++)
            if (e->area[k].changed)
                e->save_due = now + SAVE_MS;
        if (e->save_due && now >= e->save_due)
            save_now(e);
        if (e->save_due)
            next = MIN(next, e->save_due);
    }
    return next;
}

/**
 * Put a value into a storage area.
 * @param a (ExtArea*)
 * @param key (Str)
 * @param json (Str) empty to remove it
 * @return (void)
 */
void area_put(ExtArea* a, Str key, Str json) {
    char* old = map_get(&a->vals, key);
    if (old)
        a->bytes -= key.n + strlen(old);
    if (json.n) {
        a->bytes += key.n + json.n;
        map_set(&a->vals, key, str_dupz(json));
    } else if (old)
        map_del(&a->vals, key);
    free(old);
    a->changed = true;
}

/**
 * Keep a damaged file under another name, so that the next change does not write over it.
 * @param name (const char*) in the profile
 * @return (void)
 */
static void set_aside(const char* name) {
    char from[4400], to[4420];
    snprintf(from, sizeof from, "%s/%s", app.prof.dir, name);
    snprintf(to, sizeof to, "%s.damaged", from);
    LOGW("ext", "%s is damaged and was set aside", name);
    os_rename(from, to);
}

/**
 * Return a storage area, read from the profile at the first use.
 * @param e (Ext*)
 * @param k (ExtAreaKind)
 * @return (ExtArea*)
 */
ExtArea* ext_area(Ext* e, ExtAreaKind k) {
    ExtArea* a = &e->area[k];
    if (a->loaded)
        return a;
    a->loaded = true;
    Buf b     = {0};
    Arena ar  = {0};
    char name[160];
    if (k != AREA_SESSION && profile_read(&app.prof, name_of(e->id, area_files[k], name), &b)) {
        const Json* j = json_parse(&ar, buf_str(&b));
        if (!j)
            set_aside(name);
        for (const Json* x = j && j->type == JSON_OBJECT ? j->child : NULL; x; x = x->next)
            area_put(a, x->key, x->raw);
        a->changed = false;
    }
    arena_free(&ar);
    buf_free(&b);
    return a;
}

/**
 * Return the compiled rules of a rule file, from the profile when they were compiled before.
 * @param e (Ext*)
 * @param i (size_t) index of the rule set
 * @return (Rules*) NULL when it is no list of rules
 */
static Rules* rule_file(Ext* e, size_t i) {
    const ExtRuleset* set = &e->m->rulesets.p[i];
    Buf b = {0}, why = {0};
    char file[64], name[160];
    snprintf(file, sizeof file, "rules-%zu-%016llx", i,
             (unsigned long long)(str_hash(e->m->text) ^ str_hash(set->path)));
    name_of(e->id, file, name);
    Rules* r = !e->path && profile_read(&app.prof, name, &b) ? rules_load(&b) : NULL;
    if (r)
        return r;
    if (pack_read(e->pack, set->path, &b))
        r = rules_compile(buf_str(&b), false, &why);
    if (r && !e->path)
        profile_write(&app.prof, name, rules_bytes(r));
    if (!r || why.n)
        LOGW("ext", "rules " STR_FMT ": " STR_FMT, STR_ARG(set->id),
             STR_ARG(str_cut(buf_str(&why), 300)));
    buf_free(&b);
    buf_free(&why);
    return r;
}

/**
 * Read the rule files that are on, and let go of the others.
 * @param e (Ext*)
 * @return (void)
 */
void ext_rules_ready(Ext* e) {
    const bool may = e->on && (ext_has(e, EP_DNR) || ext_has(e, EP_DNR_HOSTS));
    for (size_t i = 0; i < e->rules.n; i++) {
        ExtRuleFile* f = &e->rules.p[i];
        if (!may || !f->on) {
            rules_free(f->r);
            f->r = NULL;
        } else if (!f->r)
            f->r = rule_file(e, i);
        if (f->r)
            rules_disable(f->r, f->off.p, f->off.n);
    }
}

/**
 * Replace the rules that an extension made itself.
 * @param e (Ext*)
 * @param o (ExtOwnRules*) of e
 * @param json (Str) the whole list
 * @param why (Buf*) gets what is wrong
 * @return (const char*) NULL when they are right, else nothing has changed
 */
const char* ext_own_rules(Ext* e, ExtOwnRules* o, Str json, Buf* why) {
    Rules* r = rules_compile(json, true, why);
    if (!r) {
        buf_putc(why, 0);
        return why->p;
    }
    rules_free(o->r);
    free(o->json);
    *o = (ExtOwnRules){NULL, NULL};
    if (rules_count(r)) {
        o->r    = r;
        o->json = str_dupz(json);
    } else
        rules_free(r);
    if (o == &e->dynamic)
        ext_save(e);
    return NULL;
}

/**
 * Free what an extension made while it ran: its button, menus, alarms and scripts of the session.
 * @param e (Ext*)
 * @return (void)
 */
static void forget_run(Ext* e) {
    for (size_t i = 0; i < e->faces.n; i++) {
        free(e->faces.p[i].badge);
        free(e->faces.p[i].title);
        free(e->faces.p[i].popup);
        surface_free(e->faces.p[i].icon);
    }
    for (size_t i = 0; i < e->menus.n; i++) {
        ExtMenu* m = e->menus.p[i];
        free(m->id);
        free(m->parent);
        free(m->title);
        free(m->patterns);
        vec_free(&m->pages);
        vec_free(&m->targets);
        free(m);
    }
    for (size_t i = 0; i < e->alarms.n; i++)
        free(e->alarms.p[i].name);
    for (size_t i = 0; i < e->visits.n; i++)
        free(e->visits.p[i].host);
    e->faces.n = e->menus.n = e->alarms.n = e->visits.n = 0;
}

/**
 * Free the values of a storage area.
 * @param a (ExtArea*)
 * @return (void)
 */
static void area_free(ExtArea* a) {
    for (size_t i = 0; i < a->vals.cap; i++)
        if (a->vals.ents[i].used)
            free(a->vals.ents[i].val);
    map_free(&a->vals);
    *a = (ExtArea){.open = a->open};
}

/**
 * Free the parts of an extension that come from its package.
 * @param e (Ext*)
 * @return (void)
 */
static void unload(Ext* e) {
    files_forget(e);
    for (size_t i = 0; i < e->rules.n; i++) {
        rules_free(e->rules.p[i].r);
        vec_free(&e->rules.p[i].off);
    }
    vec_free(&e->rules);
    pack_free(e->pack);
    surface_free(e->icon);
    e->icon        = NULL;
    e->icon_sought = false;
    if (e->sh)
        atomic_store(&e->sh->gone, true);
    shared_unref(e->sh);
    e->pack = NULL;
    e->sh   = NULL;
    e->m    = NULL;
}

/**
 * Free an extension that is in no list and has no page.
 * @param e (Ext*)
 * @return (void)
 */
void ext_drop(Ext* e) {
    forget_run(e);
    unload(e);
    for (int k = 0; k < AREA__N; k++)
        area_free(&e->area[k]);
    for (size_t i = 0; i < e->added.n; i++) {
        script_free(&e->added.p[i]->s);
        arena_free(&e->added.p[i]->a);
        free(e->added.p[i]);
    }
    for (size_t i = 0; i < e->sites.n; i++)
        free(e->sites.p[i]);
    for (size_t i = 0; i < e->extras.n; i++)
        free(e->extras.p[i]);
    rules_free(e->dynamic.r);
    rules_free(e->session.r);
    free(e->dynamic.json);
    free(e->session.json);
    map_free(&e->wants);
    vec_free(&e->added);
    vec_free(&e->sites);
    vec_free(&e->extras);
    vec_free(&e->hosts);
    vec_free(&e->faces);
    vec_free(&e->menus);
    vec_free(&e->alarms);
    vec_free(&e->visits);
    apps_free(e);
    free(e->path);
    free(e->last);
    free(e->note);
    free(e);
}

/**
 * Give an extension the package it consists of.
 * @param e (Ext*)
 * @param pack (ExtPack*) taken
 * @param sh (ExtShared*) taken
 * @return (void)
 */
static void adopt(Ext* e, ExtPack* pack, ExtShared* sh) {
    e->pack = pack;
    e->sh   = sh;
    e->m    = &sh->m;
    for (size_t i = 0; i < e->m->rulesets.n; i++)
        vec_push(&e->rules, (ExtRuleFile){.on = e->m->rulesets.p[i].on});
    ext_hosts_changed(e);
}

/**
 * Read the manifest of a package into what threads share.
 * @param pack (const ExtPack*)
 * @param id (const char*)
 * @param why (const char**)
 * @return (ExtShared*) or NULL
 */
static ExtShared* shared_new(const ExtPack* pack, const char* id, const char** why) {
    ExtShared* sh = xcalloc(1, sizeof *sh);
    sh->refs      = 1;
    snprintf(sh->id, sizeof sh->id, "%s", id);
    if (manifest_read(pack, id, &sh->m, why))
        return sh;
    free(sh);
    return NULL;
}

/**
 * Take over a list of texts.
 * @param j (const Json*) the state
 * @param key (const char*)
 * @param each (void (*)(Ext* e, Str s))
 * @param e (Ext*)
 * @return (void)
 */
static void state_list(const Json* j, const char* key, void (*each)(Ext* e, Str s), Ext* e) {
    const Json* l = json_get(j, key);
    for (const Json* x = l && l->type == JSON_ARRAY ? l->child : NULL; x; x = x->next)
        if (x->type == JSON_STRING)
            each(e, x->text);
}

/**
 * Add a site to the list of the user.
 * @param e (Ext*)
 * @param s (Str)
 * @return (void)
 */
static void add_site(Ext* e, Str s) { vec_push(&e->sites, str_dupz(s)); }

/**
 * Add a host that was granted later.
 * @param e (Ext*)
 * @param s (Str)
 * @return (void)
 */
static void add_extra(Ext* e, Str s) { vec_push(&e->extras, str_dupz(s)); }

/**
 * Add an event that starts the worker.
 * @param e (Ext*)
 * @param s (Str)
 * @return (void)
 */
static void add_want(Ext* e, Str s) { map_set(&e->wants, s, e); }

/**
 * Read what the user has said about programs.
 * @param e (Ext*)
 * @param j (const Json*)
 * @return (void)
 */
static void state_apps(Ext* e, const Json* j) {
    const Json* l = json_get(j, "apps");
    for (const Json* x = l && l->type == JSON_ARRAY ? l->child : NULL; x; x = x->next)
        vec_push(&e->apps, (ExtApp){.name    = str_dupz(json_text(x, "name")),
                                    .program = str_dupz(json_text(x, "program")),
                                    .yes     = json_true(x, "yes")});
}

/**
 * Read what the state says about rules and scripts.
 * @param e (Ext*) with its package
 * @param j (const Json*)
 * @return (void)
 */
static void state_parts(Ext* e, const Json* j) {
    const Json* sets = json_get(j, "rules");
    for (const Json* x = sets && sets->type == JSON_OBJECT ? sets->child : NULL; x; x = x->next)
        for (size_t i = 0; i < e->rules.n; i++) {
            const Json* off = json_get(x, "off");
            if (!str_eq(x->key, e->m->rulesets.p[i].id))
                continue;
            e->rules.p[i].on = json_true(x, "on");
            for (off = off && off->type == JSON_ARRAY ? off->child : NULL; off; off = off->next)
                vec_push(&e->rules.p[i].off,
                         off->number > 0 && off->number < 4294967295.0 ? (u32)off->number : 0);
        }
    const Json* own = json_get(j, "dynamic");
    Buf why         = {0};
    if (own)
        ext_own_rules(e, &e->dynamic, own->raw, &why);
    buf_free(&why);
    const Json* l = json_get(j, "scripts");
    for (const Json* x = l && l->type == JSON_ARRAY ? l->child : NULL; x; x = x->next) {
        ExtAdded* a = xcalloc(1, sizeof *a);
        a->lasting  = true;
        a->json     = arena_str(&a->a, x->raw);
        script_read(&a->a, json_parse(&a->a, a->json), &a->s);
        vec_push(&e->added, a);
    }
    l = json_get(j, "open");
    if (l && l->type == JSON_ARRAY && l->child && l->child->next) {
        e->area[AREA_LOCAL].open = l->child->number != 0;
        e->area[AREA_SYNC].open  = l->child->next->number != 0;
    }
}

/**
 * Load an extension from its folder in the profile.
 * @param id (const char*)
 * @return (Ext*) NULL when it cannot be used
 */
static Ext* load(const char* id) {
    char name[160], file[4400];
    Buf b   = {0};
    Arena a = {0};
    if (!profile_read(&app.prof, name_of(id, "state.json", name), &b)) {
        buf_free(&b);
        return NULL;
    }
    const Json* j   = json_parse(&a, buf_str(&b));
    Str path        = json_text(j, "path");
    const char* why = NULL;
    if (path.n)
        snprintf(file, sizeof file, STR_FMT, STR_ARG(path));
    else
        snprintf(file, sizeof file, "%s/%s", app.prof.dir, name_of(id, "package.zip", name));
    ExtPack* pack = pack_open(file, &why);
    ExtShared* sh = pack ? shared_new(pack, id, &why) : NULL;
    Ext* e        = NULL;
    if (sh) {
        e         = xcalloc(1, sizeof *e);
        e->on     = json_true(j, "on");
        e->proven = json_true(j, "proven");
        e->only   = json_true(j, "only");
        e->counts = json_true(j, "counts");
        e->when   = json_num(j, "when", 0);
        e->path   = path.n ? str_dupz(path) : NULL;
        e->last   = json_text(j, "last").n ? str_dupz(json_text(j, "last")) : NULL;
        char hex[32];
        snprintf(hex, sizeof hex, STR_FMT, STR_ARG(json_text(j, "granted")));
        e->granted = strtoull(hex, NULL, 16);
        snprintf(e->id, sizeof e->id, "%s", id);
        e->area[AREA_LOCAL].open = e->area[AREA_SYNC].open = true;
        state_list(j, "sites", add_site, e);
        state_list(j, "extras", add_extra, e);
        state_list(j, "wants", add_want, e);
        state_apps(e, j);
        adopt(e, pack, sh);
        state_parts(e, j);
        e->save_due = 0;
        e->changed  = false;
    } else {
        LOGW("ext", "%s: %s", id, why ? why : "damaged");
        pack_free(pack);
    }
    arena_free(&a);
    buf_free(&b);
    return e;
}

/**
 * Tell whether a name can be the identifier of an extension.
 * @param s (const char*)
 * @return (bool)
 */
static bool is_id(const char* s) {
    size_t n = 0;
    while (s[n] >= 'a' && s[n] <= 'p')
        n++;
    return n == 32 && !s[n];
}

/**
 * Compare two extensions by when they were installed, for qsort.
 * @param a (const void*)
 * @param b (const void*)
 * @return (int)
 */
static int by_time(const void* a, const void* b) {
    const Ext *x = *(Ext* const*)a, *y = *(Ext* const*)b;
    return x->when < y->when ? -1 : x->when > y->when;
}

/**
 * Load the extensions of the profile.
 * @return (void)
 */
void ext_load_all(void) {
    char path[4400];
    if (!app.prof.dir)
        return;
    snprintf(path, sizeof path, "%s/extensions", app.prof.dir);
    OsDir* d = os_dir_open(path);
    for (const char* name; exts.n < EXTS_MAX && (name = os_dir_next(d));) {
        Ext* e = is_id(name) ? load(name) : NULL;
        if (e)
            vec_push(&exts, e);
    }
    os_dir_close(d);
    if (exts.n)
        qsort(exts.p, exts.n, sizeof *exts.p, by_time);
}

/**
 * Write what is left to write and free all extensions; their pages are gone.
 * @return (void)
 */
void ext_free_all(void) {
    for (size_t i = 0; i < exts.n; i++) {
        save_now(exts.p[i]);
        ext_drop(exts.p[i]);
    }
    vec_free(&exts);
}

/**
 * Return the name of a package in the language it was made in, the same for every user.
 * @param p (const ExtPack*)
 * @param j (const Json*) its manifest
 * @param a (Arena*)
 * @return (Str)
 */
static Str first_name(const ExtPack* p, const Json* j, Arena* a) {
    Str name = json_text(j, "name"), lang = json_text(j, "default_locale");
    Buf b = {0};
    if (str_starts(name, S("__MSG_")) && str_ends(name, S("__")) && name.n > 8 &&
        pack_read(p, arena_printf(a, "_locales/" STR_FMT "/messages.json", STR_ARG(lang)), &b)) {
        const Json* all = json_parse(a, buf_str(&b));
        Str key         = str_sub(name, 6, name.n - 2);
        for (const Json* x = all ? all->child : NULL; x; x = x->next)
            if (str_ieq(x->key, key))
                name = arena_str(a, json_text(x, "message"));
    }
    buf_free(&b);
    return name;
}

/**
 * Work out the identifier of a package: from the key that signed it, from the key that its manifest
 * names, or from its folder or name.
 * @param d (ExtDraft*)
 * @return (void)
 */
static void identify(ExtDraft* d) {
    Buf b   = {0};
    Arena a = {0};
    Str key = pack_key(d->pack);
    if (key.n) {
        ext_id_of(key, d->id);
        d->proven = true;
        return;
    }
    if (pack_read(d->pack, S("manifest.json"), &b)) {
        const Json* j = json_parse(&a, buf_str(&b));
        Str text      = json_text(j, "key");
        u8* bytes     = xcalloc(text.n + 4, 1);
        const int n   = text.n && text.n % 4 == 0 && text.n < 4096
                            ? EVP_DecodeBlock(bytes, (const u8*)text.p, (int)text.n)
                            : 0;
        size_t pad    = 0;
        while (pad < 2 && pad < text.n && text.p[text.n - 1 - pad] == '=')
            pad++;
        if (n > 64)
            ext_id_of(str_n((char*)bytes, (size_t)n - pad), d->id);
        else {
            Str folder = pack_folder(d->pack), name = first_name(d->pack, j, &a);
            Str s = arena_printf(&a, "%s:" STR_FMT, folder.n ? "folder" : "name",
                                 STR_ARG(folder.n ? folder : name));
            ext_id_of(s, d->id);
        }
        free(bytes);
    }
    arena_free(&a);
    buf_free(&b);
}

/**
 * Read a package that the user wants to install, without installing it.
 * @param path (const char*) a .crx or .zip file or a folder
 * @param why (const char**)
 * @return (ExtDraft*) or NULL
 */
ExtDraft* draft_open(const char* path, const char** why) {
    ExtPack* pack = pack_open(path, why);
    if (!pack)
        return NULL;
    ExtDraft* d = xcalloc(1, sizeof *d);
    d->pack     = pack;
    identify(d);
    d->sh = shared_new(pack, d->id, why);
    if (d->sh)
        return d;
    draft_free(d);
    return NULL;
}

/**
 * Forget a package that is not installed.
 * @param d (ExtDraft*) may be NULL
 * @return (void)
 */
void draft_free(ExtDraft* d) {
    if (!d)
        return;
    pack_free(d->pack);
    shared_unref(d->sh);
    free(d);
}

/**
 * Make the folder of an extension and put the archive there.
 * @param d (const ExtDraft*)
 * @return (ExtPack*) what to read it from now on, or NULL
 */
static ExtPack* keep_package(const ExtDraft* d) {
    char path[4400];
    const char* why;
    snprintf(path, sizeof path, "%s/extensions", app.prof.dir);
    os_make_dir(path);
    snprintf(path, sizeof path, "%s/extensions/%s", app.prof.dir, d->id);
    os_make_dir(path);
    snprintf(path, sizeof path, "%s/extensions/%s/package.zip", app.prof.dir, d->id);
    if (pack_folder(d->pack).n)
        return pack_open(d->pack ? pack_folder(d->pack).p : "", &why);
    return pack_save(d->pack, path) ? pack_open(path, &why) : NULL;
}

/**
 * Delete files in the folder of an extension.
 * @param id (const char*)
 * @param start (Str) what their names begin with
 * @return (void)
 */
static void files_delete(const char* id, Str start) {
    char path[4400], file[4800];
    snprintf(path, sizeof path, "%s/extensions/%s", app.prof.dir, id);
    OsDir* d = os_dir_open(path);
    for (const char* name; (name = os_dir_next(d));) {
        snprintf(file, sizeof file, "%s/%s", path, name);
        if (str_starts(str_c(name), start))
            os_remove(file);
    }
    os_dir_close(d);
}

/**
 * Go on with the package on the disk after a newer one could not be put in its place.
 * @param e (Ext*) unloaded
 * @return (void)
 */
static void restore(Ext* e) {
    char file[4400], name[160];
    const char* why;
    snprintf(file, sizeof file, "%s/%s", app.prof.dir, name_of(e->id, "package.zip", name));
    ExtPack* pack = pack_open(e->path ? e->path : file, &why);
    ExtShared* sh = pack ? shared_new(pack, e->id, &why) : NULL;
    if (sh) {
        adopt(e, pack, sh);
        ext_start(e);
        return;
    }
    pack_free(pack);
    for (size_t i = 0; i < exts.n; i++)
        if (exts.p[i] == e)
            vec_remove(&exts, i);
    ext_drop(e);
    ext_changed();
}

/**
 * Install a package after the user agreed, or put it in the place of an older one of the same
 * extension, which keeps its data.
 * @param d (ExtDraft*) freed
 * @param why (const char**)
 * @return (Ext*) or NULL
 */
Ext* draft_install(ExtDraft* d, const char** why) {
    Ext* e = ext_find(str_c(d->id));
    *why   = NULL;
    if (e && e->proven && !d->proven)
        *why =
            "An extension with a checked signature has the same identity. Remove it first if you "
            "want this one.";
    else if (!e && exts.n >= EXTS_MAX)
        *why = "There are too many extensions.";
    ExtPack* pack = *why ? NULL : keep_package(d);
    if (!*why && !pack && e) {
        ext_stop(e);
        unload(e);
        pack = keep_package(d);
        if (!pack)
            restore(e);
    }
    if (!*why && !pack)
        *why = "It could not be written to the disk.";
    if (*why) {
        draft_free(d);
        return NULL;
    }
    const bool is_new = !e;
    if (is_new) {
        e       = xcalloc(1, sizeof *e);
        e->when = wall_ms();
        memcpy(e->id, d->id, sizeof e->id);
        e->area[AREA_LOCAL].open = e->area[AREA_SYNC].open = true;
        vec_push(&exts, e);
    } else {
        ext_stop(e);
        forget_run(e);
        unload(e);
        map_free(&e->wants);
        files_delete(e->id, S("rules-"));
        if (!d->proven)
            apps_free(e);
    }
    free(e->path);
    e->path   = pack_folder(pack).n ? str_dupz(pack_folder(pack)) : NULL;
    e->proven = d->proven;
    e->on     = true;
    adopt(e, pack, shared_ref(d->sh));
    draft_free(d);
    e->changed = true;
    save_now(e);
    ext_start(e);
    ext_changed();
    return e;
}

/**
 * Read an extension again from its folder.
 * @param e (Ext*)
 * @param why (const char**)
 * @return (bool) false: the old one goes on
 */
bool ext_reload(Ext* e, const char** why) {
    *why          = NULL;
    ExtPack* pack = e->path ? pack_open(e->path, why) : NULL;
    ExtShared* sh = pack ? shared_new(pack, e->id, why) : NULL;
    if (e->path && !sh) {
        pack_free(pack);
        return false;
    }
    ext_stop(e);
    forget_run(e);
    if (e->path) {
        unload(e);
        adopt(e, pack, sh);
    }
    if (e->on)
        ext_start(e);
    ext_changed();
    return true;
}

/**
 * Remove an extension with all it kept.
 * @param e (Ext*)
 * @return (void)
 */
void ext_remove(Ext* e) {
    char path[4400], origin[64];
    ext_stop(e);
    for (size_t i = 0; i < exts.n; i++)
        if (exts.p[i] == e) {
            vec_remove(&exts, i);
            break;
        }
    unload(e);
    files_delete(e->id, S(""));
    snprintf(path, sizeof path, "%s/extensions/%s", app.prof.dir, e->id);
    os_remove_dir(path);
    snprintf(origin, sizeof origin, "chrome-extension://%s", e->id);
    web_site_data(browser_runtime(app.b), browser_net(app.b), str_c(origin), true);
    ext_drop(e);
    ext_changed();
}

/**
 * Switch an extension on or off.
 * @param e (Ext*)
 * @param on (bool)
 * @return (void)
 */
void ext_switch(Ext* e, bool on) {
    if (e->on == on)
        return;
    if (!on)
        ext_stop(e);
    e->on = on;
    if (!on)
        forget_run(e);
    ext_save(e);
    if (on)
        ext_start(e);
    else
        ext_rules_ready(e);
    ext_changed();
}
