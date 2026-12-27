#include "ext_far.h"
#include "window_priv.h"
#include <stdio.h>

typedef struct Put {
    const Ext* e;
    u32 page, doc;
    u64 what;
    Sheet* s;
} Put;

static VEC(Put) puts_;

typedef struct Place {
    u32 doc;
    u64 url;
} Place;

static VEC(Place) places;

/**
 * Tell whether an extension may put scripts into a page.
 * @param e (Ext*)
 * @param t (const Tab*)
 * @param d (const ExtDoc*)
 * @return (bool)
 */
static bool may_touch(Ext* e, const Tab* t, const ExtDoc* d) {
    Url u;
    if (!doc_open_to(e, d) || !url_parse(d->counts, NULL, &u))
        return false;
    bool may = ext_may(e, &u);
    for (size_t i = 0; i < e->visits.n && !may; i++)
        may = e->visits.p[i].tab == t->id &&
              str_eq(str_c(e->visits.p[i].host), page_url(page_top(d->p))->host) &&
              str_eq(str_c(e->visits.p[i].host), u.host);
    url_free(&u);
    return may;
}

/**
 * Collect the documents of a page and of all frames in it.
 * @param p (Page*)
 * @param out (ExtDocs*)
 * @return (void)
 */
static void near_docs(Page* p, ExtDocs* out) {
    vec_push(out, doc_near(p));
    for (int i = 0; i < page_nframes(p) && out->n < 500; i++)
        if (page_frame(p, i))
            near_docs(page_frame(p, i), out);
}

/**
 * Collect the documents of a tab.
 * @param top (Page*)
 * @param out (ExtDocs*)
 * @return (void)
 */
void ext_docs(Page* top, ExtDocs* out) {
    if (page_is_far(top))
        far_docs(top, out);
    else
        near_docs(top, out);
}

/**
 * Tell whether a list of numbers or texts has a value.
 * @param list (const Json*) NULL has nothing
 * @param v (u32)
 * @return (bool)
 */
static bool list_has(const Json* list, u32 v) {
    char text[16];
    snprintf(text, sizeof text, "%u", v);
    for (const Json* x = list && list->type == JSON_ARRAY ? list->child : NULL; x; x = x->next)
        if (x->type == JSON_STRING ? str_eq(x->text, str_c(text)) : x->number == (f64)v)
            return true;
    return false;
}

/**
 * Collect the documents that a call names and that the extension may touch.
 * @param c (const ExtCall*) fails when there is none
 * @param t (const Tab*)
 * @param o (const Json*) with allFrames, frameIds, documentIds, or frameId of earlier times
 * @param out (ExtDocs*)
 * @return (bool)
 */
static bool targets(const ExtCall* c, const Tab* t, const Json* o, ExtDocs* out) {
    Page* top         = tab_web_page(t);
    const Json* ids   = json_get(o, "frameIds");
    const Json* docs  = json_get(o, "documentIds");
    const Json* frame = json_get(o, "frameId");
    ExtDocs all       = {0};
    if (top)
        ext_docs(top, &all);
    for (size_t i = 0; i < all.n; i++) {
        const ExtDoc* d = &all.p[i];
        bool hit        = ids     ? list_has(ids, (u32)d->frame)
                          : docs  ? list_has(docs, d->id)
                          : frame ? frame->number == d->frame
                                  : !d->frame || json_true(o, "allFrames");
        if (hit && (d->far || page_web(d->p)) && may_touch(c->e, t, d))
            vec_push(out, *d);
    }
    vec_free(&all);
    if (!out->n)
        call_fail(c, "Cannot access contents of the page. Extension manifest must request "
                     "permission to access the respective host.");
    return out->n > 0;
}

/**
 * Return the text of the files of a call, one after the other.
 * @param e (Ext*)
 * @param files (const Json*)
 * @param out (Buf*)
 * @return (bool) false when one is missing
 */
static bool file_texts(Ext* e, const Json* files, Buf* out) {
    ExtNames names = {0};
    bool ok        = true;
    names_read(files, &names);
    for (size_t i = 0; i < names.n && ok; i++) {
        ok = pack_has(e->pack, rooted(names.p[i]));
        buf_puts(out, ext_file(e, names.p[i]));
        buf_putc(out, '\n');
    }
    vec_free(&names);
    return ok;
}

/**
 * Run a script in documents and reply with what it returns.
 * @param c (const ExtCall*)
 * @param to (const ExtDocs*)
 * @param main_world (bool)
 * @param code (Str)
 * @param function (bool)
 * @param args (const Json*)
 * @param shape (GroupShape)
 * @return (void)
 */
static void run_in(const ExtCall* c, const ExtDocs* to, bool main_world, Str code, bool function,
                   const Json* args, GroupShape shape) {
    char url[96];
    ExtGroup* g = group_new(c, shape);
    snprintf(url, sizeof url, "chrome-extension://%s/injected", c->e->id);
    for (size_t i = 0; i < to->n; i++) {
        const ExtDoc* d = &to->p[i];
        const u64 n     = group_ask(g, 0, d->frame, d->id);
        if (d->far) {
            far_run(c->e, d, main_world, n, code, str_c(url), function, args ? args->raw : S(""));
            continue;
        }
        Page* p    = d->p;
        ExtPeer* x = main_world ? NULL : script_peer(c->e, p, true);
        Web* w     = main_world ? page_web(p) : web_world(page_web(p), c->e, c->e->m->version < 3);
        PG(ctx_run(w, x ? x->ctx : NULL, n, code, str_c(url), function, args ? args->raw : S("")));
    }
    group_close(g);
}

/**
 * Find the tab of a call of chrome.scripting.
 * @param c (const ExtCall*) fails when there is none
 * @param target (const Json*)
 * @return (Tab*) or NULL
 */
static Tab* target_tab(const ExtCall* c, const Json* target) {
    const f64 id = json_num(target, "tabId", 0);
    Tab* t       = id > 0 && id < 2e9 ? tab_by_id((int)id, NULL) : NULL;
    if (!t)
        call_fail(c, "No tab with id: %.0f.", id);
    return t;
}

/**
 * scripting.executeScript({target, func, args, files, world}).
 * @param c (ExtCall*)
 * @return (void)
 */
static void execute(ExtCall* c) {
    const Json *o = call_arg(c, 0), *target = json_get(o, "target");
    const Json* files = json_get(o, "files");
    const Tab* t      = target_tab(c, target);
    ExtDocs to        = {0};
    Buf code          = {0};
    if (!t || !targets(c, t, target, &to))
        return;
    if (files ? !file_texts(c->e, files, &code) : !json_text(o, "func").n)
        call_fail(c, files ? "Could not load a file of the script."
                           : "Exactly one of 'func' and 'files' must be specified.");
    else {
        if (!files)
            buf_puts(&code, json_text(o, "func"));
        run_in(c, &to, str_eq(json_text(o, "world"), S("MAIN")), buf_str(&code), !files,
               json_get(o, "args"), GROUP_RESULTS);
    }
    buf_free(&code);
    vec_free(&to);
}

/**
 * Put a sheet into documents, or take it out again.
 * @param c (const ExtCall*)
 * @param to (const ExtDocs*)
 * @param css (Str)
 * @param user (bool)
 * @param on (bool)
 * @return (void)
 */
static void sheet_put(const ExtCall* c, const ExtDocs* to, Str css, bool user, bool on) {
    const u64 what = str_hash(css) + user;
    Sheet* s       = on ? sheet_parse(css, S(""), user ? ORIGIN_USER : ORIGIN_AUTHOR) : NULL;
    for (size_t i = 0; i < to->n; i++) {
        Page* p = to->p[i].p;
        if (to->p[i].far) {
            far_sheet(c->e, &to->p[i], what, css, user, on);
            continue;
        }
        if (s) {
            page_inject_sheet(p, s, user);
            sheet_ref(s);
            vec_push(&puts_, (Put){c->e, page_serial(p), page_document_id(p), what, s});
        }
        for (size_t k = puts_.n; !on && k-- > 0;)
            if (puts_.p[k].e == c->e && puts_.p[k].what == what &&
                puts_.p[k].page == page_serial(p) && puts_.p[k].doc == page_document_id(p)) {
                page_eject_sheet(p, puts_.p[k].s);
                sheet_unref(puts_.p[k].s);
                vec_remove(&puts_, k);
                break;
            }
    }
    if (s)
        sheet_unref(s);
    plat_wake();
}

/**
 * scripting.insertCSS({target, css, files, origin}) and removeCSS with the same.
 * @param c (ExtCall*)
 * @return (void)
 */
static void css_call(ExtCall* c) {
    const Json *o = call_arg(c, 0), *target = json_get(o, "target");
    const Tab* t = target_tab(c, target);
    ExtDocs to   = {0};
    Buf css      = {0};
    if (!t || !targets(c, t, target, &to))
        return;
    if (json_get(o, "files") && !file_texts(c->e, json_get(o, "files"), &css))
        call_fail(c, "Could not load a file of the sheet.");
    else {
        buf_puts(&css, json_text(o, "css"));
        sheet_put(c, &to, buf_str(&css), str_ieq(json_text(o, "origin"), S("user")),
                  str_eq(c->name, S("scripting.insertCSS")));
        call_done(c, S(""));
    }
    buf_free(&css);
    vec_free(&to);
}

/**
 * A document is gone: forget the sheets in it.
 * @param doc (u32)
 * @return (void)
 */
void script_doc_gone(u32 doc) {
    for (size_t i = puts_.n; i-- > 0;)
        if (puts_.p[i].doc == doc) {
            sheet_unref(puts_.p[i].s);
            vec_remove(&puts_, i);
        }
    for (size_t i = places.n; i-- > 0;)
        if (places.p[i].doc == doc)
            vec_remove(&places, i);
    if (!puts_.n)
        vec_free(&puts_);
    if (!places.n)
        vec_free(&places);
}

/**
 * Take the sheets of an extension out of all pages.
 * @param e (const Ext*)
 * @return (void)
 */
void script_ext_gone(const Ext* e) {
    for (size_t i = puts_.n; i-- > 0;)
        if (puts_.p[i].e == e) {
            Page* p = browser_page(app.b, puts_.p[i].page);
            if (p && page_document_id(p) == puts_.p[i].doc)
                page_eject_sheet(p, puts_.p[i].s);
            sheet_unref(puts_.p[i].s);
            vec_remove(&puts_, i);
        }
}

/**
 * tabs.executeScript(tab?, {code, file, allFrames, frameId}), insertCSS and removeCSS.
 * @param c (ExtCall*)
 * @return (void)
 */
static void old_call(ExtCall* c) {
    const Json* first = c->args ? c->args->child : NULL;
    const bool named  = first && first->type != JSON_OBJECT;
    const Json* o     = named ? first->next : first;
    Tab* t     = named && first->type == JSON_NUMBER && first->number > 0 && first->number < 2e9
                     ? tab_by_id((int)first->number, NULL)
                 : app.wins.n ? win_tab(app_front())
                              : NULL;
    ExtDocs to = {0};
    Buf text   = {0};
    if (c->e->m->version > 2)
        call_fail(c, "Not in this version of extensions.");
    else if (!ext_knows(t))
        call_fail(c, "No such tab.");
    else if (json_text(o, "file").n && !file_texts(c->e, json_get(o, "file"), &text))
        call_fail(c, "Could not load the file.");
    else if (targets(c, t, o, &to)) {
        buf_puts(&text, json_text(o, "code"));
        if (str_eq(c->name, S("tabs.executeScript")))
            run_in(c, &to, false, buf_str(&text), false, NULL, GROUP_VALUES);
        else {
            sheet_put(c, &to, buf_str(&text), str_eq(json_text(o, "cssOrigin"), S("user")),
                      str_eq(c->name, S("tabs.insertCSS")));
            call_done(c, S(""));
        }
    }
    buf_free(&text);
    vec_free(&to);
}

/**
 * Find a script that the extension registered.
 * @param e (const Ext*)
 * @param id (Str)
 * @return (size_t) SIZE_MAX when there is none
 */
static size_t added_find(const Ext* e, Str id) {
    for (size_t i = 0; i < e->added.n; i++)
        if (str_eq(e->added.p[i]->s.id, id))
            return i;
    return SIZE_MAX;
}

/**
 * Free a registered script.
 * @param e (Ext*)
 * @param i (size_t)
 * @return (void)
 */
static void added_drop(Ext* e, size_t i) {
    script_free(&e->added.p[i]->s);
    arena_free(&e->added.p[i]->a);
    free(e->added.p[i]);
    vec_remove(&e->added, i);
}

/**
 * scripting.registerContentScripts(list) and updateContentScripts(list).
 * @param c (ExtCall*)
 * @return (void)
 */
static void register_scripts(ExtCall* c) {
    const bool update = str_eq(c->name, S("scripting.updateContentScripts"));
    const Json* list  = call_arg(c, 0);
    list              = list && list->type == JSON_ARRAY ? list->child : NULL;
    for (const Json* x = list; x; x = x->next) {
        Str id = json_text(x, "id");
        if (!id.n || id.p[0] == '_' || (added_find(c->e, id) != SIZE_MAX) != update) {
            call_fail(c,
                      update ? "Script with ID '" STR_FMT "' does not exist or is not fully "
                               "registered"
                             : "Duplicate or wrong script ID '" STR_FMT "'",
                      STR_ARG(id));
            return;
        }
    }
    for (const Json* x = list; x && c->e->added.n < 2000; x = x->next) {
        ExtAdded* a      = xcalloc(1, sizeof *a);
        const size_t was = added_find(c->e, json_text(x, "id"));
        Buf b            = {0};
        buf_puts(&b, S("{"));
        for (const Json* m = x->type == JSON_OBJECT ? x->child : NULL; m; m = m->next) {
            buf_puts(&b, b.n > 1 ? S(",") : S(""));
            json_quote(&b, m->key);
            buf_putc(&b, ':');
            buf_puts(&b, m->raw);
        }
        const Json* old = was < SIZE_MAX ? json_parse(&a->a, c->e->added.p[was]->json) : NULL;
        for (const Json* m = old ? old->child : NULL; m; m = m->next) {
            char key[64];
            snprintf(key, sizeof key, STR_FMT, STR_ARG(m->key));
            if (!json_get(x, key)) {
                buf_putc(&b, ',');
                json_quote(&b, m->key);
                buf_putc(&b, ':');
                buf_puts(&b, m->raw);
            }
        }
        buf_puts(&b, S("}"));
        a->json       = arena_str(&a->a, buf_str(&b));
        const Json* j = json_parse(&a->a, a->json);
        a->lasting = !json_get(j, "persistAcrossSessions") || json_true(j, "persistAcrossSessions");
        script_read(&a->a, j, &a->s);
        buf_free(&b);
        if (was < SIZE_MAX) {
            ExtAdded* gone     = c->e->added.p[was];
            c->e->added.p[was] = a;
            vec_push(&c->e->added, gone);
            added_drop(c->e, c->e->added.n - 1);
        } else
            vec_push(&c->e->added, a);
    }
    ext_save(c->e);
    call_done(c, S(""));
}

/**
 * scripting.unregisterContentScripts({ids}?).
 * @param c (ExtCall*)
 * @return (void)
 */
static void unregister_scripts(ExtCall* c) {
    ExtNames ids     = {0};
    const Json* list = json_get(call_arg(c, 0), "ids");
    names_read(list, &ids);
    for (size_t i = 0; i < ids.n; i++)
        if (added_find(c->e, ids.p[i]) == SIZE_MAX) {
            call_fail(c, "Nonexistent script ID '" STR_FMT "'", STR_ARG(ids.p[i]));
            vec_free(&ids);
            return;
        }
    for (size_t i = c->e->added.n; i-- > 0;) {
        bool hit = !list;
        for (size_t k = 0; k < ids.n && !hit; k++)
            hit = str_eq(ids.p[k], c->e->added.p[i]->s.id);
        if (hit)
            added_drop(c->e, i);
    }
    vec_free(&ids);
    ext_save(c->e);
    call_done(c, S(""));
}

/**
 * scripting.getRegisteredContentScripts({ids}?).
 * @param c (ExtCall*)
 * @return (void)
 */
static void registered_scripts(ExtCall* c) {
    ExtNames ids     = {0};
    Buf b            = {0};
    const Json* list = json_get(call_arg(c, 0), "ids");
    names_read(list, &ids);
    buf_putc(&b, '[');
    for (size_t i = 0; i < c->e->added.n; i++) {
        bool hit = !list;
        for (size_t k = 0; k < ids.n && !hit; k++)
            hit = str_eq(ids.p[k], c->e->added.p[i]->s.id);
        if (hit) {
            buf_puts(&b, b.n > 1 ? S(",") : S(""));
            buf_puts(&b, c->e->added.p[i]->json);
        }
    }
    buf_putc(&b, ']');
    call_done(c, buf_str(&b));
    vec_free(&ids);
    buf_free(&b);
}

/**
 * Tell whether an address fits a filter of an event of webNavigation.
 * @param f (const Json*) {url: [...]}, or NULL
 * @param u (const Url*)
 * @return (bool)
 */
static bool nav_fits(const Json* f, const Url* u) {
    static const char* const words[] = {"hostEquals", "hostSuffix", "hostContains", "hostPrefix",
                                        "pathEquals", "pathPrefix", "pathSuffix",   "pathContains",
                                        "urlEquals",  "urlPrefix",  "urlSuffix",    "urlContains"};
    const Json* list                 = json_get(f, "url");
    if (!list || list->type != JSON_ARRAY || !list->child)
        return true;
    for (const Json* x = list->child; x; x = x->next) {
        bool fits = true;
        for (size_t i = 0; i < ARRAY_LEN(words) && fits; i++) {
            const Json* want = json_get(x, words[i]);
            if (!want)
                continue;
            Str s = i < 4 ? u->host : i < 8 ? u->path : u->href, w = want->text;
            fits = strstr(words[i], "Equals")   ? str_eq(s, w)
                   : strstr(words[i], "Suffix") ? str_ends(s, w)
                   : strstr(words[i], "Prefix") ? str_starts(s, w)
                                                : str_find(s, w) >= 0;
        }
        const Json* schemes = json_get(x, "schemes");
        bool scheme         = !schemes;
        for (const Json* k = schemes ? schemes->child : NULL; k && !scheme; k = k->next)
            scheme = str_eq(k->text, u->scheme);
        if (fits && scheme)
            return true;
    }
    return false;
}

/**
 * Fire an event of webNavigation at the listeners whose filter it fits.
 * @param event (const char*)
 * @param d (const ExtDoc*)
 * @param t (const Tab*)
 * @param url (Str)
 * @return (void)
 */
static void nav_fire(const char* event, const ExtDoc* d, const Tab* t, Str url) {
    Url u;
    Buf b            = {0};
    Str name         = str_c(event);
    const int parent = d->parent;
    if (!url_parse(url, NULL, &u))
        return;
    buf_printf(&b,
               "[{\"tabId\":%d,\"frameId\":%d,\"parentFrameId\":%d,\"processId\":1,"
               "\"timeStamp\":%.1f",
               t->id, d->frame, parent, wall_ms());
    json_field(&b, "url", url);
    if (!str_eq(name, S("webNavigation.onBeforeNavigate")))
        buf_printf(&b, ",\"documentId\":\"%u\",\"documentLifecycle\":\"active\"", d->id);
    buf_printf(&b, ",\"frameType\":\"%s\",\"transitionType\":\"%s\",\"transitionQualifiers\":[]}]",
               parent < 0 ? "outermost_frame" : "sub_frame",
               parent >= 0 ? "auto_subframe"
               : t->typed  ? "typed"
                           : "link");
    for (size_t i = 0; i < exts.n; i++) {
        Ext* e = exts.p[i];
        if (!e->on || !ext_has(e, EP_WEB_NAV) || !ext_allowed(e, str_c(t->url)))
            continue;
        if (e->m->worker.n && !e->back.ready) {
            ext_fire(e, name, buf_str(&b));
            continue;
        }
        for (size_t k = 0; k < peers.n; k++)
            for (size_t n = 0; peers.p[k]->e == e && n < peers.p[k]->listeners.n; n++) {
                const ExtListener* l = peers.p[k]->listeners.p[n];
                Arena a              = {0};
                const Json* rest     = str_eq(l->event, name) ? json_parse(&a, l->rest) : NULL;
                if (rest && nav_fits(rest->child, &u)) {
                    ExtWire* m = wire_new(WIRE_EVENT, 0, 0, name, buf_str(&b));
                    m->only    = l->n;
                    peer_send(peers.p[k], m);
                }
                arena_free(&a);
            }
    }
    url_free(&u);
    buf_free(&b);
}

/**
 * Tell extensions what happens to a document.
 * @param d (const ExtDoc*)
 * @param phase (DocPhase) not DOC_LEFT
 * @param url (Str)
 * @return (void)
 */
void nav_phase(const ExtDoc* d, DocPhase phase, Str url) {
    const Tab* t = tab_of_page(d->p);
    bool any     = false;
    for (size_t i = 0; i < exts.n && !any; i++)
        any = exts.p[i]->on && ext_has(exts.p[i], EP_WEB_NAV);
    if (!any || !t || !t->win || t->win->peek == t)
        return;
    ptrdiff_t hash = str_find_ch(url, '#');
    const u64 now  = str_hash(hash < 0 ? url : str_sub(url, 0, (size_t)hash));
    size_t i       = 0;
    while (i < places.n && places.p[i].doc != d->id)
        i++;
    const bool same = i < places.n && places.p[i].url == now;
    if (phase != DOC_GOING && i == places.n)
        vec_push(&places, (Place){d->id, now});
    else if (phase != DOC_GOING)
        places.p[i].url = now;
    static const char* const events[] = {
        [DOC_GOING]    = "webNavigation.onBeforeNavigate",
        [DOC_STARTED]  = "webNavigation.onCommitted",
        [DOC_CONTENT]  = "webNavigation.onDOMContentLoaded",
        [DOC_COMPLETE] = "webNavigation.onCompleted",
    };
    if (phase == DOC_MOVED)
        nav_fire(same ? "webNavigation.onReferenceFragmentUpdated"
                      : "webNavigation.onHistoryStateUpdated",
                 d, t, url);
    else
        nav_fire(phase == DOC_COMPLETE && d->failed ? "webNavigation.onErrorOccurred"
                                                    : events[phase],
                 d, t, url);
}

/**
 * webNavigation.getFrame({tabId, frameId}) and getAllFrames({tabId}).
 * @param c (ExtCall*)
 * @return (void)
 */
static void nav_frames(ExtCall* c) {
    const Json* o  = call_arg(c, 0);
    const bool all = str_eq(c->name, S("webNavigation.getAllFrames"));
    const f64 id = json_num(o, "tabId", 0), frame = json_num(o, "frameId", 0);
    const Tab* t = id > 0 && id < 2e9 ? tab_by_id((int)id, NULL) : NULL;
    ExtDocs list = {0};
    Buf b        = {0};
    if (t && tab_web_page(t) && ext_allowed(c->e, str_c(t->url)))
        ext_docs(tab_web_page(t), &list);
    for (size_t i = 0; i < list.n; i++) {
        const ExtDoc* d = &list.p[i];
        if (!all && d->frame != (int)frame)
            continue;
        buf_puts(&b, b.n ? S(",") : S(""));
        buf_printf(&b,
                   "{\"frameId\":%d,\"parentFrameId\":%d,\"processId\":1,\"errorOccurred\":%s,"
                   "\"documentId\":\"%u\",\"documentLifecycle\":\"active\",\"frameType\":\"%s\"",
                   d->frame, d->parent, d->failed ? "true" : "false", d->id,
                   d->parent >= 0 ? "sub_frame" : "outermost_frame");
        json_field(&b, "url", d->url);
        buf_putc(&b, '}');
    }
    Buf out = {0};
    buf_puts(&out, all ? S("[") : S(""));
    buf_puts(&out, buf_str(&b));
    buf_puts(&out, all ? S("]") : S(""));
    call_done(c, out.n ? buf_str(&out) : S("null"));
    buf_free(&out);
    buf_free(&b);
    vec_free(&list);
}

const ExtApiRow api_script[] = {
    {"scripting.executeScript", EPB(SCRIPTING), false, execute},
    {"scripting.insertCSS", EPB(SCRIPTING), false, css_call},
    {"scripting.removeCSS", EPB(SCRIPTING), false, css_call},
    {"scripting.registerContentScripts", EPB(SCRIPTING), false, register_scripts},
    {"scripting.updateContentScripts", EPB(SCRIPTING), false, register_scripts},
    {"scripting.unregisterContentScripts", EPB(SCRIPTING), false, unregister_scripts},
    {"scripting.getRegisteredContentScripts", EPB(SCRIPTING), false, registered_scripts},
    {"tabs.executeScript", 0, false, old_call},
    {"tabs.insertCSS", 0, false, old_call},
    {"tabs.removeCSS", 0, false, old_call},
    {"webNavigation.getFrame", EPB(WEB_NAV), false, nav_frames},
    {"webNavigation.getAllFrames", EPB(WEB_NAV), false, nav_frames},
    {NULL, 0, false, NULL},
};
