#include "internal.h"

struct Script {
    View* v;
    Element* el;
    bool module, external, ready, failed, muted;
    Str text, url;
    const char* enc;
    Req* q;
    int line;
};

/**
 * Tell whether a MIME type is one of JavaScript.
 * @param t (Str)
 * @return (bool)
 */
static bool js_type(Str t) {
    static const char* const names[] = {"application/ecmascript",
                                        "application/javascript",
                                        "application/x-ecmascript",
                                        "application/x-javascript",
                                        "text/ecmascript",
                                        "text/javascript",
                                        "text/javascript1.0",
                                        "text/javascript1.1",
                                        "text/javascript1.2",
                                        "text/javascript1.3",
                                        "text/javascript1.4",
                                        "text/javascript1.5",
                                        "text/jscript",
                                        "text/livescript",
                                        "text/x-ecmascript",
                                        "text/x-javascript"};
    for (size_t i = 0; i < ARRAY_LEN(names); i++)
        if (str_ieq(t, str_c(names[i])))
            return true;
    return false;
}

/**
 * Free a script, cancelling its request and unpinning its element.
 * @param s (Script*)
 * @return (void)
 */
static void script_free(Script* s) {
    if (s->q)
        req_cancel(s->q);
    s->el->n.pins--;
    drop_own(&s->text);
    drop_own(&s->url);
    free(s);
}

/**
 * Drop every script that is waiting to run.
 * @param v (View*)
 * @return (void)
 */
void scripts_free(View* v) {
    if (v->blocking)
        script_free(v->blocking);
    v->blocking = NULL;
    for (size_t i = 0; i < v->defer.n; i++)
        script_free(v->defer.p[i]);
    for (size_t i = 0; i < v->inorder.n; i++)
        script_free(v->inorder.p[i]);
    for (size_t i = 0; i < v->async.n; i++)
        script_free(v->async.p[i]);
    v->defer.n = v->inorder.n = v->async.n = 0;
}

/**
 * Runs and frees s.
 * @param s (Script*)
 * @param writes (bool)
 * @return (void)
 */
static void run(Script* s, bool writes) {
    View* v = s->v;
    engine_task(v->b);
    sheets_flush(v);
    Web* w = view_web(v);
    if (s->el->n.doc != v->doc || s->el->n.emigrated) {
        script_free(s);
        return;
    }
    if (w && s->failed)
        web_dispatch_simple(w, &s->el->n, S("error"), (EventInit){0});
    else if (w && (s->el->n.in_document || s->external)) {
        v->in_script++;
        if (!writes)
            v->no_write++;
        Str url = s->url.p ? s->url : v->url.href;
        prof_enter(PROF_SCRIPT);
        if (s->external && !s->module)
            web_mute_errors(w, url, s->muted);
        if (s->module)
            web_run_module(w, s->text, url, s->el);
        else if (s->external || !v->b->hooks.script ||
                 !v->b->hooks.script(v->b->hooks.ud, v->p, s->text))
            web_run_script(w, s->text, url, s->line, s->el);
        prof_leave();
        if (!writes)
            v->no_write--;
        v->in_script--;
        const PageHost* host = &page_top(v->p)->h;
        if (s->external && !s->module && live(v) && host->script_ran)
            host->script_ran(host->ud, v->p, url);
        if (s->external && !s->module && live(v))
            web_dispatch_simple(w, &s->el->n, S("load"), (EventInit){0});
    }
    script_free(s);
}

/**
 * Take in the response of an external script: check its type and decode its text.
 * @param q (Req*)
 * @param err (const char*)
 * @return (void)
 */
static void fetched(Req* q, const char* err) {
    Script* s = q->ud;
    s->q      = NULL;
    s->ready  = true;
    s->failed = !req_ok(q, err);
    if (!s->failed) {
        Str t          = q->type;
        ptrdiff_t semi = str_find_ch(t, ';');
        t              = str_trim(semi < 0 ? t : str_sub(t, 0, (size_t)semi));
        if ((q->nosniff || s->module) && !js_type(t) && !(str_starts(q->url, S("file:"))))
            s->failed = true;
        static const char* const never[] = {"text/csv", "image/", "audio/", "video/"};
        for (size_t i = 0; i < ARRAY_LEN(never); i++)
            if (str_starts(t, str_c(never[i])))
                s->failed = true;
    }
    if (s->failed) {
        LOGI("engine", "script %.*s: %s", STR_ARG(s->url), err ? err : "bad status or type");
        return;
    }
    Buf b           = {0};
    const char* enc = s->module ? NULL : enc_of_type(q->type);
    if (s->module) {
        EncDecoder* d = enc_decoder_new("UTF-8", false, false);
        enc_decode(d, buf_str(&q->body), true, &b);
        enc_decoder_free(d);
    } else
        decode_text(buf_str(&q->body), enc ? enc : s->enc, &b);
    s->text = own(buf_str(&b));
    if (!s->text.p)
        s->text = own(S(""));
    buf_free(&b);
    s->muted = q->opaque;
    if (s->module)
        set_own(&s->url, q->url);
    s->v->trusted_module |= el_has(s->el, A_nonce);
}

/**
 * Append the data of the text nodes that are direct children of e.
 * @param e (Element*)
 * @param out (Buf*)
 * @return (void)
 */
static void child_text(Element* e, Buf* out) {
    for (Node* n = e->n.first; n; n = n->next)
        if (is_text(n))
            buf_puts(out, buf_str(&as_text(n)->data));
}

/**
 * Task: fire error at a script without a usable src, if it is still in the document.
 * @param v (View*)
 * @param t (Task*)
 * @return (void)
 */
static void fire_error(View* v, Task* t) {
    if (t->el->n.doc == v->doc && !t->el->n.emigrated)
        view_fire(v, t->el, "error");
}

/**
 * The parser is done with a script that has nothing to run yet: script may still give it a text, a
 * src or a type, and it starts then.
 * @param v (View*)
 * @param e (Element*)
 * @return (void)
 */
static void never_started(View* v, Element* e) {
    e->n.parser_inserted = 0;
    if (v->web)
        web_script_unstarted(v->web, e);
}

typedef enum { SCRIPT_CLASSIC, SCRIPT_MODULE, SCRIPT_IMPORT_MAP } ScriptKind;

/**
 * Find the kind of a script from its type or language; false when it is no script we run.
 * @param e (Element*)
 * @param kind (ScriptKind*)
 * @return (bool)
 */
static bool script_kind(Element* e, ScriptKind* kind) {
    Attr* type = el_attr(e, A_type);
    Attr* lang = e->ns == NS_SVG ? NULL : el_attr(e, ATOM("language"));
    *kind      = SCRIPT_CLASSIC;
    if (type && type->value.n) {
        if (js_type(str_trim(type->value)))
            return true;
        *kind = str_ieq(type->value, S("module")) ? SCRIPT_MODULE : SCRIPT_IMPORT_MAP;
        return *kind == SCRIPT_MODULE || str_ieq(type->value, S("importmap"));
    }
    if (type || !lang || !lang->value.n)
        return true;
    Buf t = {0};
    buf_puts(&t, S("text/"));
    buf_puts(&t, lang->value);
    bool ok = js_type(buf_str(&t));
    buf_free(&t);
    return ok;
}

/**
 * Tell whether nomodule, or event and for with other values than those of onload, bar a script.
 * @param e (Element*)
 * @return (bool)
 */
static bool classic_barred(Element* e) {
    if (e->ns != NS_SVG && el_has(e, A_nomodule))
        return true;
    Attr *event = el_attr(e, ATOM("event")), *target = el_attr(e, A_for);
    if (!event || !target)
        return false;
    Str on = str_trim(event->value);
    return !str_ieq(str_trim(target->value), S("window")) ||
           (!str_ieq(on, S("onload")) && !str_ieq(on, S("onload()")));
}

/**
 * Start loading the source of a script; false when src is no URL.
 * @param s (Script*)
 * @param src (Str)
 * @param async (bool)
 * @param parser (bool)
 * @return (bool)
 */
static bool load_source(Script* s, Str src, bool async, bool parser) {
    View* v    = s->v;
    Element* e = s->el;
    Arena a    = {0};
    Str u      = src.n ? view_url_of(v, &a, src) : (Str){0};
    if (u.p) {
        s->url    = own(u);
        ReqOpts o = {.url       = u,
                     .dest      = S("script"),
                     .integrity = el_get(e, A_integrity),
                     .policy    = el_get(e, A_referrerpolicy),
                     .blocks    = true,
                     .priority  = async ? 3 : 6,
                     .el        = e,
                     .parser    = parser};
        cors_attr(v, e, s->module, &o);
        s->q = req_start(v, &o, fetched, s);
    }
    arena_free(&a);
    return u.p != NULL;
}

/**
 * Make the text inside the element the source of a script and find the line it starts on.
 * @param s (Script*)
 * @param text (Str)
 * @param parser (bool)
 * @return (void)
 */
static void take_text(Script* s, Str text, bool parser) {
    View* v = s->v;
    if (parser && v->hp) {
        int at = html_parser_line(v->hp);
        for (size_t i = 0; i < text.n; i++)
            at -= text.p[i] == '\n';
        s->line = MAX(at, 1);
    }
    s->text  = own(text);
    s->ready = true;
    v->trusted_module |= el_has(s->el, A_nonce);
}

/**
 * Put a script in the list that decides when it runs, or run it now.
 * @param s (Script*)
 * @param async (bool)
 * @param parser (bool)
 * @return (bool) true: the parser has to stop until the script ran
 */
static bool schedule(Script* s, bool async, bool parser) {
    View* v    = s->v;
    bool waits = s->external || s->module;
    if (async && waits)
        vec_push(&v->async, s);
    else if (parser && ((s->external && el_has(s->el, A_defer)) || s->module))
        vec_push(&v->defer, s);
    else if (!parser && waits)
        vec_push(&v->inorder, s);
    else if (parser && (s->external || v->css_block > 0)) {
        v->blocking = s;
        return true;
    } else
        run(s, true);
    return false;
}

/**
 * Make the Script of an element, get its source and schedule it.
 * @param v (View*)
 * @param e (Element*)
 * @param src (Str) p is NULL when the source is text
 * @param text (Str)
 * @param module (bool)
 * @param async (bool)
 * @param parser (bool)
 * @return (bool) true: the parser has to stop until the script ran
 */
static bool start_script(View* v, Element* e, Str src, Str text, bool module, bool async,
                         bool parser) {
    Script* s   = xcalloc(1, sizeof *s);
    s->v        = v;
    s->el       = e;
    s->module   = module;
    s->external = src.p != NULL;
    s->line     = 1;
    e->n.pins++;
    const char* cs = enc_for_label(el_get(e, A_charset));
    s->enc         = cs ? cs : v->enc;
    if (!s->external)
        take_text(s, text, parser);
    else if (!load_source(s, src, async, parser)) {
        view_post(v, fire_error, e, (Str){0}, 0);
        script_free(s);
        return false;
    }
    return schedule(s, async, parser);
}

/**
 * Hold the text of a script that no parser put here against the page's policy, which may change it
 * or do anything else to the page.
 * @param v (View*)
 * @param e (Element*)
 * @param known (bool) the text is the parser's or not what runs
 * @param text (Buf*)
 * @return (bool) false: it does not run now
 */
static bool text_trusted(View* v, Element* e, bool known, Buf* text) {
    return known || !view_web(v) ||
           (web_trusted_script(view_web(v), e, text) && live(v) && !e->n.already_started &&
            e->n.in_document && e->n.doc == v->doc);
}

/**
 * Prepare the script of an element: check that it may run, then load, queue or run it.
 * @param v (View*)
 * @param e (Element*)
 * @param parser (bool)
 * @param force_async (bool)
 * @return (bool) true: the parser has to stop until the script ran
 */
static bool prepare(View* v, Element* e, bool parser, bool force_async) {
    bool svg = e->ns == NS_SVG;
    if (e->n.already_started || !e->n.in_document || !v->scripting || (e->ns != NS_HTML && !svg))
        return false;
    Str src  = el_get(e, svg ? (el_has(e, A_href) ? A_href : A_xlink_href) : A_src);
    Buf text = {0};
    ScriptKind kind;
    child_text(e, &text);
    if ((!src.p && !text.n) || !script_kind(e, &kind)) {
        buf_free(&text);
        if (parser)
            never_started(v, e);
        return false;
    }
    if (!text_trusted(v, e, parser || src.p, &text)) {
        buf_free(&text);
        return false;
    }
    e->n.already_started = 1;
    if (parser)
        e->n.parser_inserted = 1;
    bool stop  = false;
    bool async = el_has(e, A_async) || (!parser && force_async);
    bool may   = (kind != SCRIPT_CLASSIC || !classic_barred(e)) &&
               (src.p || page_csp_inline(v->p, CSP_INLINE_SCRIPT, e, buf_str(&text)));
    if (may && kind != SCRIPT_IMPORT_MAP)
        stop = start_script(v, e, src, buf_str(&text), kind == SCRIPT_MODULE, async, parser);
    else if (may && !src.p && view_web(v))
        web_set_import_map(view_web(v), buf_str(&text));
    buf_free(&text);
    return stop;
}

/**
 * Prepare a script the parser finished; true: the parser waits until it ran.
 * @param v (View*)
 * @param e (Element*)
 * @return (bool)
 */
bool script_from_parser(View* v, Element* e) {
    sheets_flush(v);
    if (v->web && !v->in_script) {
        web_microtasks(v->web);
        view_blank_loads(v);
    }
    return live(v) && prepare(v, e, true, false);
}

/**
 * Prepare a script that was inserted or changed by script.
 * @param p (Page*)
 * @param e (Element*)
 * @param force_async (bool)
 * @return (void)
 */
void page_prepare_script(Page* p, Element* e, bool force_async) {
    View* v = p->v;
    if (!live(v) || e->n.doc != v->doc)
        return;
    engine_enter(p->b);
    prepare(v, e, false, force_async);
    engine_leave(p->b);
}

/**
 * Tell whether deferred scripts or modules still hold back DOMContentLoaded.
 * @param v (View*)
 * @return (bool)
 */
bool scripts_deferred_left(View* v) { return v->defer.n || v->nmodule > 0; }

/**
 * Run the first script of a list if it is ready; false when it is not.
 * @param list (Script**)
 * @param n (size_t*)
 * @return (bool)
 */
static bool run_first(Script** list, size_t* n) {
    if (!*n || !list[0]->ready)
        return false;
    Script* s = list[0];
    memmove(list, list + 1, --*n * sizeof *list);
    run(s, false);
    return true;
}

/**
 * At most one script of each kind, then the event loop gets its turn.
 * @param v (View*)
 * @return (bool)
 */
bool scripts_run(View* v) {
    bool did = false;
    if (v->blocking && v->blocking->ready && v->css_block <= 0) {
        Script* s   = v->blocking;
        v->blocking = NULL;
        run(s, true);
        if (live(v) && v->hp) {
            v->in_parser++;
            html_parser_resume(v->hp);
            v->in_parser--;
        }
        did = true;
    }
    for (size_t i = 0; i < v->async.n && live(v); i++)
        if (v->async.p[i]->ready) {
            Script* s = v->async.p[i];
            vec_remove(&v->async, i);
            run(s, false);
            did = true;
            break;
        }
    if (live(v))
        did |= run_first(v->inorder.p, &v->inorder.n);
    if (live(v) && v->stage == ST_DEFER && v->css_block <= 0 && v->nmodule <= 0)
        did |= run_first(v->defer.p, &v->defer.n);
    return did;
}

/**
 * Tell whether scripts_run would do something now.
 * @param v (View*)
 * @return (bool)
 */
bool scripts_due(View* v) {
    if (v->blocking && v->blocking->ready && v->css_block <= 0)
        return true;
    for (size_t i = 0; i < v->async.n; i++)
        if (v->async.p[i]->ready)
            return true;
    if (v->inorder.n && v->inorder.p[0]->ready)
        return true;
    return v->stage == ST_DEFER && v->css_block <= 0 && v->nmodule <= 0 &&
           (!v->defer.n || v->defer.p[0]->ready);
}
