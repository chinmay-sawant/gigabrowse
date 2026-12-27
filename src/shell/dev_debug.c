#include "dev.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

enum { FRAMES_MAX = 100, SCOPES_MAX = 32, PLACES_MAX = 200000, SCRIPTS_MAX = 20000 };

typedef struct Break {
    char* id;
    int tab;
    JSRuntime* rt;
    char *url, *condition;
    bool log;
    u32 script;
    int line, col;
    VEC(int) set;
} Break;

typedef struct Stop {
    JSRuntime* rt;
    JSContext* cx;
    int tab, ctx;
    bool on;
    JSDebugStep how;
} Stop;

static VEC(Break) breaks;
static Stop now_at;
static JSRuntime* debugged[16];
static bool wanted_off;

/**
 * Tell in which tab a script stands still.
 * @return (int) 0: none does
 */
int dev_debug_stopped(void) { return now_at.on ? now_at.tab : 0; }

/**
 * Tell whether some session wants scripts of a tab to stop.
 * @param tab (int)
 * @return (bool)
 */
static bool debugs(int tab) { return dev_wants(tab, DEV_DEBUG); }

/**
 * Find the page or frame that has a realm.
 * @param p (Page*)
 * @param cx (const JSContext*)
 * @return (Page*) or NULL
 */
static Page* page_with(Page* p, const JSContext* cx) {
    if (page_web(p) && web_context(page_web(p)) == cx)
        return p;
    for (int i = 0; i < page_nframes(p); i++) {
        Page* f = page_with(page_frame(p, i), cx);
        if (f)
            return f;
    }
    return NULL;
}

/**
 * Find the context of a realm, and the tab it is in.
 * @param cx (const JSContext*)
 * @return (DevCtx*) or NULL when tools may not see it
 */
static DevCtx* ctx_of(const JSContext* cx) {
    for (size_t i = 0; i < dev.ctxs.n; i++) {
        Web* w = dev_ctx_web(&dev.ctxs.p[i], NULL);
        if (w && web_context(w) == cx)
            return &dev.ctxs.p[i];
    }
    DevTabs l   = {0};
    Page* found = NULL;
    dev_side->tabs(&l);
    for (size_t i = 0; i < l.n && !found; i++)
        if (l.p[i]->page && debugs(l.p[i]->id))
            found = page_with(l.p[i]->page, cx);
    vec_free(&l);
    return found ? dev_ctx(found, NULL) : NULL;
}

/**
 * Set a breakpoint in a script; tools hear where it came to be.
 * @param b (Break*)
 * @param script (u32)
 * @param at (JSDebugPlace*)
 * @return (bool)
 */
static bool set_in(Break* b, u32 script, JSDebugPlace* at) {
    int n = js_debug_break(b->rt, script, b->line, b->col, str_c(b->log ? NULL : b->condition), at);
    if (n)
        vec_push(&b->set, n);
    return n > 0;
}

/**
 * Tell whether a breakpoint is about a script: a page may have several at one address.
 * @param b (const Break*)
 * @param s (const JSDebugScript*)
 * @return (bool)
 */
static bool fits(const Break* b, const JSDebugScript* s) {
    return b->url && str_eq(str_c(b->url), s->url) && b->line >= s->line && b->line <= s->end_line;
}

/**
 * Tell tools of a script.
 * @param only (DevSession*) or NULL: all that debug its tab
 * @param c (const DevCtx*) what it belongs to
 * @param s (const JSDebugScript*)
 * @return (void)
 */
static void say_script(DevSession* only, const DevCtx* c, const JSDebugScript* s) {
    char hash[41];
    snprintf(hash, sizeof hash, "%016llx%024x", (unsigned long long)stable_hash(s->source), 0);
    Buf b = {0};
    dev_put(&b,
            "{'scriptId':'%u','url':%s,'startLine':%d,'startColumn':0,'endLine':%d,'endColumn':%d,"
            "'executionContextId':%d,'hash':%z,'isLiveEdit':false,'sourceMapURL':%s,"
            "'hasSourceURL':false,'isModule':%b,'length':%f,'scriptLanguage':'JavaScript'}",
            s->id, s->url, s->line - 1, s->end_line - 1, s->end_col - 1, c->id, hash, s->source_map,
            s->module, (f64)s->source.n);
    if (only)
        dev_emit_to(only, "Debugger.scriptParsed", buf_str(&b));
    else
        dev_emit(c->tab, DEV_DEBUG, "Debugger.scriptParsed", buf_str(&b));
    buf_free(&b);
}

/**
 * Look up a script of a tab. Those of others, which can be in locked spaces, are not for the tool.
 * @param t (const Tab*)
 * @param id (u32)
 * @param s (JSDebugScript*)
 * @return (bool)
 */
static bool script_of(const Tab* t, u32 id, JSDebugScript* s) {
    const DevCtx* x =
        js_debug_script(browser_runtime(dev_side->browser(t)), id, s) ? ctx_of(s->cx) : NULL;
    return x && x->tab == t->id;
}

/**
 * JSDebugHooks: there is a new script.
 * @param ud (void*) JSRuntime
 * @param cx (JSContext*)
 * @param id (u32)
 * @return (void)
 */
static void on_script(void* ud, JSContext* cx, u32 id) {
    JSRuntime* rt = ud;
    JSDebugScript s;
    DevCtx* found = ctx_of(cx);
    if (!found || !debugs(found->tab) || !js_debug_script(rt, id, &s))
        return;
    const DevCtx c = *found;
    Buf b          = {0};
    say_script(NULL, &c, &s);
    for (size_t i = 0; i < breaks.n; i++) {
        Break* k = &breaks.p[i];
        JSDebugPlace at;
        if (k->tab != c.tab || !fits(k, &s) || !set_in(k, id, &at))
            continue;
        b.n = 0;
        dev_put(&b,
                "{'breakpointId':%z,'location':{'scriptId':'%u','lineNumber':%d,"
                "'columnNumber':%d}}",
                k->id, id, at.line - 1, at.col - 1);
        dev_emit(c.tab, DEV_DEBUG, "Debugger.breakpointResolved", buf_str(&b));
    }
    buf_free(&b);
}

/**
 * Append the frames of the script that stands still as CallFrames.
 * @param out (Buf*)
 * @return (void)
 */
static void put_frames(Buf* out) {
    static const char* const kinds[] = {"local", "block",  "catch",  "closure",
                                        "with",  "module", "script", "global"};
    const DevShape how               = {.group = S("backtrace")};
    int n                            = MIN(js_debug_nframes(now_at.rt), FRAMES_MAX);
    buf_putc(out, '[');
    for (int i = 0; i < n; i++) {
        JSDebugFrame f;
        JSDebugScope scopes[SCOPES_MAX];
        JSDebugScript s = {0};
        if (!js_debug_frame(now_at.rt, i, &f))
            break;
        js_debug_script(now_at.rt, f.script, &s);
        dev_put(out,
                "%r{'callFrameId':'%d','functionName':%s,'functionLocation':{'scriptId':'%u',"
                "'lineNumber':%d,'columnNumber':%d},'location':{'scriptId':'%u','lineNumber':%d,"
                "'columnNumber':%d},'url':%s,'scopeChain':[",
                i ? S(",") : S(""), i, f.name, f.script, f.fn_line - 1, f.fn_col - 1, f.script,
                f.line - 1, f.col - 1, s.url.p ? s.url : S(""));
        int k = js_debug_scopes(now_at.rt, i, scopes, SCOPES_MAX);
        for (int j = 0; j < k; j++) {
            dev_put(out, "%r{'type':%z,'object':", j ? S(",") : S(""), kinds[scopes[j].kind]);
            dev_remote(f.cx, now_at.ctx, scopes[j].vars, &how, out);
            buf_putc(out, '}');
        }
        buf_puts(out, S("],\"this\":"));
        dev_remote(f.cx, now_at.ctx, f.self, &how, out);
        buf_putc(out, '}');
    }
    buf_putc(out, ']');
}

/**
 * Tell whether a script goes on standing still.
 * @return (bool)
 */
static bool standing(void) {
    if (now_at.on && !debugs(now_at.tab))
        now_at.on = false;
    return now_at.on;
}

/**
 * Write to the consoles of tools what a breakpoint is to write, if that is all it is for. The
 * console of the page itself hears nothing of it.
 * @param rt (JSRuntime*)
 * @param c (const DevCtx*)
 * @param s (const JSDebugStop*)
 * @return (bool) false: the script is to stop
 */
static bool writes_only(JSRuntime* rt, const DevCtx* c, const JSDebugStop* s) {
    const Break* b = NULL;
    for (size_t i = 0; s->hit && s->why == JSD_BREAKPOINT && i < breaks.n && !b; i++)
        for (size_t k = 0; k < breaks.p[i].set.n; k++)
            if (breaks.p[i].rt == rt && breaks.p[i].set.p[k] == s->hit)
                b = &breaks.p[i];
    JSDebugFrame f;
    if (!b || !b->log || !js_debug_frame(rt, 0, &f))
        return false;
    const DevShape how = {.preview = true, .group = S("console")};
    const int tab = c->tab, ctx = c->id, line = b->line;
    char* const url = str_dupz(str_c(b->url));
    Buf list = {0}, m = {0};
    buf_putc(&list, '[');
    buf_puts(&list, str_c(b->condition));
    buf_putc(&list, ']');
    JSValue v = js_debug_eval(rt, 0, buf_str(&list));
    dev_put(&m, "{'type':'log','args':[");
    if (js_is_exception(v))
        dev_remote(f.cx, ctx, js_take_exception(f.cx), &how, &m);
    else {
        Arena a = {0};
        f64 n   = 0;
        js_to_number(f.cx, js_get(f.cx, v, S("length")), &n);
        for (int i = 0; i < (int)CLAMP(n, 0, 20); i++) {
            buf_puts(&m, i ? S(",") : S(""));
            dev_remote(f.cx, ctx, js_get(f.cx, v, arena_printf(&a, "%d", i)), &how, &m);
        }
        arena_free(&a);
    }
    dev_put(&m,
            "],'executionContextId':%d,'timestamp':%f,'stackTrace':{'callFrames':[{'functionName':"
            "'','scriptId':'%u','url':%z,'lineNumber':%d,'columnNumber':0}]}}",
            ctx, wall_ms(), f.script, url, line - 1);
    dev_emit(tab, DEV_RUNTIME, "Runtime.consoleAPICalled", buf_str(&m));
    free(url);
    buf_free(&list);
    buf_free(&m);
    return true;
}

/**
 * JSDebugHooks: a script stands still. Tools are told, and what they ask is answered until one of
 * them says how to go on.
 * @param ud (void*) JSRuntime
 * @param cx (JSContext*)
 * @param s (const JSDebugStop*)
 * @return (void)
 */
static void on_stop(void* ud, JSContext* cx, const JSDebugStop* s) {
    static const char* const why[] = {"other", "step", "other", "other", "exception"};
    JSRuntime* rt                  = ud;
    DevCtx* c                      = now_at.on ? NULL : ctx_of(cx);
    if (!c || !debugs(c->tab) || writes_only(rt, c, s))
        return;
    now_at       = (Stop){.rt = rt, .cx = cx, .tab = c->tab, .ctx = c->id, .on = true};
    Tab* t       = dev_tab(c->tab);
    Browser* b   = t ? dev_side->browser(t) : NULL;
    Buf m        = {0};
    DevShape how = {.group = S("backtrace")};
    buf_puts(&m, S("{\"callFrames\":"));
    put_frames(&m);
    dev_put(&m, ",'reason':%z,'hitBreakpoints':[", why[s->why]);
    for (size_t i = 0; s->hit && i < breaks.n; i++)
        for (size_t k = 0; k < breaks.p[i].set.n; k++)
            if (breaks.p[i].rt == rt && breaks.p[i].set.p[k] == s->hit)
                dev_put(&m, "%z", breaks.p[i].id);
    buf_putc(&m, ']');
    if (s->why == JSD_THROWN) {
        buf_puts(&m, S(",\"data\":"));
        dev_remote(cx, now_at.ctx, s->thrown, &how, &m);
    }
    buf_putc(&m, '}');
    int tab = now_at.tab;
    dev_emit(tab, DEV_DEBUG, "Debugger.paused", buf_str(&m));
    buf_free(&m);
    if (t && now_at.on && dev_theirs(tab, DEV_DEBUG))
        dev_side->stopped(t);
    dev.depth++;
    dev_side->nest(standing);
    dev.depth--;
    JSDebugStep next = now_at.how;
    now_at           = (Stop){0};
    dev_release(0, "backtrace", 0);
    js_debug_step(rt, next);
    if (b)
        browser_time_anew(b);
    dev_emit(tab, DEV_DEBUG, "Debugger.resumed", S("{}"));
}

/**
 * Let the script that stands still go on.
 * @return (void)
 */
void dev_debug_leave(void) {
    now_at.how = JSD_GO;
    now_at.on  = false;
}

/**
 * Turn debugging of a browser on, if it is not.
 * @param rt (JSRuntime*)
 * @return (bool) false while a script of it is running
 */
static bool turn_on(JSRuntime* rt) {
    int room = -1;
    for (int i = 0; i < (int)ARRAY_LEN(debugged); i++) {
        if (debugged[i] == rt)
            return true;
        if (!debugged[i] && room < 0)
            room = i;
    }
    const JSDebugHooks h = {.ud = rt, .script = on_script, .stopped = on_stop};
    if (room < 0 || !js_debug_on(rt, &h))
        return false;
    debugged[room] = rt;
    return true;
}

/**
 * Tell whether the scripts of a browser can stop, and so whether its runtime is there.
 * @param rt (const JSRuntime*)
 * @return (bool)
 */
static bool is_debugged(const JSRuntime* rt) {
    for (size_t i = 0; i < ARRAY_LEN(debugged); i++)
        if (debugged[i] == rt)
            return true;
    return false;
}

/**
 * A runtime is about to be freed.
 * @param rt (const JSRuntime*)
 * @return (void)
 */
void dev_debug_forget(const JSRuntime* rt) {
    for (size_t i = 0; i < ARRAY_LEN(debugged); i++)
        if (debugged[i] == rt)
            debugged[i] = NULL;
}

/**
 * Take the breakpoints of a tab away.
 * @param tab (int)
 * @param id (Str) empty: all of them
 * @return (void)
 */
static void drop_breaks(int tab, Str id) {
    for (size_t i = breaks.n; i-- > 0;) {
        Break* b = &breaks.p[i];
        if ((tab && b->tab != tab) || (id.n && !str_eq(str_c(b->id), id)))
            continue;
        for (size_t k = 0; k < b->set.n && is_debugged(b->rt); k++)
            js_debug_unbreak(b->rt, b->set.p[k]);
        vec_free(&b->set);
        free(b->id);
        free(b->url);
        free(b->condition);
        vec_remove(&breaks, i);
    }
}

/**
 * A session no longer debugs. Once none does, scripts run at full speed again.
 * @param s (DevSession*)
 * @return (void)
 */
void dev_debug_off(DevSession* s) {
    bool any = false;
    if (!(s->on & DEV_DEBUG))
        return;
    s->on &= ~(u32)DEV_DEBUG;
    if (!debugs(s->tab))
        drop_breaks(s->tab, S(""));
    EACH_SESSION(o)
    any |= (o->on & DEV_DEBUG) != 0;
    if (!any)
        wanted_off = true;
    if (now_at.on && !debugs(now_at.tab))
        dev_debug_leave();
}

/**
 * End what waited for scripts to have run: steps, and debugging itself.
 * @return (void)
 */
void dev_debug_pump(void) {
    bool off = wanted_off;
    if (now_at.on)
        return;
    for (size_t i = 0; i < ARRAY_LEN(debugged); i++) {
        if (!debugged[i])
            continue;
        js_debug_idle(debugged[i]);
        if (wanted_off && js_debug_off(debugged[i]))
            debugged[i] = NULL;
        else
            off = false;
    }
    wanted_off &= !off;
}

/**
 * Tell whether something waits for scripts to have run.
 * @return (bool)
 */
bool dev_debug_busy(void) {
    for (size_t i = 0; i < ARRAY_LEN(debugged); i++)
        if (debugged[i])
            return true;
    return false;
}

/**
 * List the scripts of a browser.
 * @param rt (JSRuntime*)
 * @param n (int*) how many there are
 * @return (u32*) to be freed
 */
static u32* all_scripts(JSRuntime* rt, int* n) {
    u32* ids = xcalloc(SCRIPTS_MAX, sizeof *ids);
    *n       = js_debug_scripts(rt, ids, SCRIPTS_MAX);
    return ids;
}

/**
 * Tell a tool the scripts of its tab, which others have been told already.
 * @param c (DevCall*)
 * @param rt (JSRuntime*)
 * @return (void)
 */
static void say_scripts(DevCall* c, JSRuntime* rt) {
    int n;
    u32* ids = all_scripts(rt, &n);
    for (int i = 0; i < n; i++) {
        JSDebugScript s;
        const DevCtx* x = js_debug_script(rt, ids[i], &s) ? ctx_of(s.cx) : NULL;
        if (x && x->tab == c->t->id) {
            const DevCtx own = *x;
            say_script(c->s, &own, &s);
        }
    }
    free(ids);
}

/**
 * Debugger.enable: scripts can stop from now on, and tools hear of all there are.
 * @param c (DevCall*)
 * @return (void)
 */
static void enable(DevCall* c) {
    JSRuntime* rt    = browser_runtime(dev_side->browser(c->t));
    const bool known = js_debugging(rt), again = (c->s->on & DEV_DEBUG) != 0;
    dev_ctx(c->t->page, NULL);
    c->s->on |= DEV_DEBUG;
    if (!turn_on(rt)) {
        c->s->on &= ~(u32)DEV_DEBUG;
        dev_fail(c, "A script is running: try again");
        return;
    }
    wanted_off = false;
    if (known && !again)
        say_scripts(c, rt);
    dev_put(&c->out, "{'debuggerId':'%d'}", c->s->serial);
}

/**
 * Debugger.disable.
 * @param c (DevCall*)
 * @return (void)
 */
static void disable(DevCall* c) { dev_debug_off(c->s); }

/**
 * Read a number that is written as a string.
 * @param s (Str)
 * @return (u32)
 */
static u32 number(Str s) {
    char z[16];
    snprintf(z, sizeof z, STR_FMT, (int)MIN(s.n, sizeof z - 1), s.p);
    return (u32)strtoul(z, NULL, 10);
}

/**
 * Debugger.getScriptSource.
 * @param c (DevCall*)
 * @return (void)
 */
static void source(DevCall* c) {
    JSDebugScript s;
    if (script_of(c->t, number(json_text(c->p, "scriptId")), &s))
        dev_put(&c->out, "{'scriptSource':%s}", s.source);
    else
        dev_fail(c, "No script for id");
}

/**
 * Name a breakpoint for all scripts at an address.
 * @param p (const Json*) of Debugger.setBreakpointByUrl
 * @return (char*)
 */
static char* break_name(const Json* p) {
    Buf b = {0};
    buf_printf(&b, "1:%.0f:%.0f:" STR_FMT, json_num(p, "lineNumber", 0),
               json_num(p, "columnNumber", 0), STR_ARG(json_text(p, "url")));
    char* name = str_dupz(buf_str(&b));
    buf_free(&b);
    return name;
}

/**
 * Take a breakpoint out of what a session has asked of all documents.
 * @param s (DevSession*)
 * @param id (Str)
 * @return (void)
 */
void dev_break_unstick(DevSession* s, Str id) {
    for (size_t i = s->sticky.n; i-- > 0;) {
        Arena a       = {0};
        const Json* m = json_parse(&a, str_c(s->sticky.p[i]));
        char* name    = str_eq(json_text(m, "method"), S("Debugger.setBreakpointByUrl"))
                            ? break_name(json_get(m, "params"))
                            : NULL;
        if (name && str_eq(str_c(name), id)) {
            free(s->sticky.p[i]);
            vec_remove(&s->sticky, i);
        }
        free(name);
        arena_free(&a);
    }
}

/**
 * Debugger.setBreakpointByUrl.
 * @param c (DevCall*)
 * @return (void)
 */
static void break_by_url(DevCall* c) {
    JSRuntime* rt = browser_runtime(dev_side->browser(c->t));
    Str url       = json_text(c->p, "url");
    if (!url.n || !debugs(c->t->id)) {
        dev_fail(c, url.n ? "Debugger agent is not enabled" : "Only breakpoints by url are known");
        return;
    }
    Break b = {.id        = break_name(c->p),
               .tab       = c->t->id,
               .rt        = rt,
               .url       = str_dupz(url),
               .condition = str_dupz(json_text(c->p, "condition")),
               .log       = json_true(c->p, "log"),
               .line      = (int)json_num(c->p, "lineNumber", 0) + 1,
               .col       = (int)json_num(c->p, "columnNumber", 0) + 1};
    dev_put(&c->out, "{'breakpointId':%z,'locations':[", b.id);
    int n, found = 0;
    u32* ids = all_scripts(rt, &n);
    for (int i = 0; i < n; i++) {
        JSDebugScript s;
        JSDebugPlace at;
        if (script_of(c->t, ids[i], &s) && fits(&b, &s) && set_in(&b, ids[i], &at))
            dev_put(&c->out, "%r{'scriptId':'%u','lineNumber':%d,'columnNumber':%d}",
                    found++ ? S(",") : S(""), ids[i], at.line - 1, at.col - 1);
    }
    free(ids);
    buf_puts(&c->out, S("]}"));
    vec_push(&breaks, b);
}

/**
 * Debugger.searchInContent: the lines of a script that have a text in them.
 * @param c (DevCall*)
 * @return (void)
 */
static void search(DevCall* c) {
    enum { LINES_MAX = 1000, LONG = 1000 };

    JSDebugScript s;
    const Str what   = json_text(c->p, "query");
    const bool exact = json_true(c->p, "caseSensitive");
    int n            = 0;
    if (!script_of(c->t, number(json_text(c->p, "scriptId")), &s)) {
        dev_fail(c, "No script for id");
        return;
    }
    if (json_true(c->p, "isRegex")) {
        dev_fail(c, "Only plain texts can be searched for");
        return;
    }
    buf_puts(&c->out, S("{\"result\":["));
    Str left = s.source;
    for (int line = s.line - 1; what.n && left.n && n < LINES_MAX; line++) {
        const ptrdiff_t nl = str_find_ch(left, '\n');
        const Str one      = nl < 0 ? left : str_sub(left, 0, (size_t)nl);
        left               = nl < 0 ? S("") : str_sub(left, (size_t)nl + 1, left.n);
        ptrdiff_t at       = exact ? str_find(one, what) : -1;
        for (size_t i = 0; !exact && at < 0 && i + what.n <= one.n; i++)
            if (str_ieq(str_sub(one, i, i + what.n), what))
                at = (ptrdiff_t)i;
        if (at < 0)
            continue;
        const size_t from = at > LONG / 2 ? (size_t)at - LONG / 2 : 0;
        dev_put(&c->out, "%r{'lineNumber':%d,'lineContent':%s}", n++ ? S(",") : S(""), line,
                str_cut(str_sub(one, from, one.n), LONG));
    }
    buf_puts(&c->out, S("]}"));
}

/**
 * Debugger.setBreakpoint, in one script.
 * @param c (DevCall*)
 * @return (void)
 */
static void break_at(DevCall* c) {
    const Json* l = json_get(c->p, "location");
    char name[48];
    snprintf(name, sizeof name, "4:%.0f:%.0f:%u", json_num(l, "lineNumber", 0),
             json_num(l, "columnNumber", 0), number(json_text(l, "scriptId")));
    Break b = {.id        = str_dupz(str_c(name)),
               .tab       = c->t->id,
               .rt        = browser_runtime(dev_side->browser(c->t)),
               .script    = number(json_text(l, "scriptId")),
               .condition = str_dupz(json_text(c->p, "condition")),
               .line      = (int)json_num(l, "lineNumber", 0) + 1,
               .col       = (int)json_num(l, "columnNumber", 0) + 1};
    JSDebugPlace at;
    JSDebugScript s;
    if (!script_of(c->t, b.script, &s) || !set_in(&b, b.script, &at)) {
        free(b.condition);
        free(b.id);
        dev_fail(c, "Could not resolve breakpoint");
        return;
    }
    vec_push(&breaks, b);
    dev_put(&c->out,
            "{'breakpointId':%z,'actualLocation':{'scriptId':'%u','lineNumber':%d,"
            "'columnNumber':%d}}",
            b.id, b.script, at.line - 1, at.col - 1);
}

/**
 * Debugger.removeBreakpoint.
 * @param c (DevCall*)
 * @return (void)
 */
static void unbreak(DevCall* c) {
    const Str id = json_text(c->p, "breakpointId");
    if (id.n)
        drop_breaks(c->t->id, id);
}

/**
 * Debugger.getPossibleBreakpoints.
 * @param c (DevCall*)
 * @return (void)
 */
static void places(DevCall* c) {
    const Json *from = json_get(c->p, "start"), *to = json_get(c->p, "end");
    u32 script = number(json_text(from, "scriptId"));
    int a      = (int)json_num(from, "lineNumber", 0) + 1,
        ac     = (int)json_num(from, "columnNumber", 0) + 1;
    int b      = to ? (int)json_num(to, "lineNumber", 0) + 1 : INT32_MAX,
        bc = (int)json_num(to, "columnNumber", 0) + 1, count = 0;
    JSDebugScript s;
    if (!script_of(c->t, script, &s)) {
        dev_fail(c, "No script for id");
        return;
    }
    JSDebugPlace* l = xcalloc(PLACES_MAX, sizeof *l);
    int n = js_debug_places(browser_runtime(dev_side->browser(c->t)), script, l, PLACES_MAX);
    buf_puts(&c->out, S("{\"locations\":["));
    for (int i = 0; i < MIN(n, PLACES_MAX) && count < 1000; i++) {
        bool in = (l[i].line > a || (l[i].line == a && l[i].col >= ac)) &&
                  (l[i].line < b || (l[i].line == b && l[i].col < bc));
        if (in)
            dev_put(&c->out, "%r{'scriptId':'%u','lineNumber':%d,'columnNumber':%d}",
                    count++ ? S(",") : S(""), script, l[i].line - 1, l[i].col - 1);
    }
    buf_puts(&c->out, S("]}"));
    free(l);
}

/**
 * Let the script that stands still go on in some way.
 * @param c (DevCall*) fails when none does
 * @param how (JSDebugStep)
 * @return (void)
 */
static void go(DevCall* c, JSDebugStep how) {
    if (!now_at.on || now_at.tab != c->t->id) {
        dev_fail(c, "Can only perform operation while paused.");
        return;
    }
    now_at.how = how;
    now_at.on  = false;
}

/**
 * Debugger.resume.
 * @param c (DevCall*)
 * @return (void)
 */
static void resume(DevCall* c) { go(c, JSD_GO); }

/**
 * Debugger.stepOver.
 * @param c (DevCall*)
 * @return (void)
 */
static void step_over(DevCall* c) { go(c, JSD_OVER); }

/**
 * Debugger.stepInto.
 * @param c (DevCall*)
 * @return (void)
 */
static void step_into(DevCall* c) { go(c, JSD_INTO); }

/**
 * Debugger.stepOut.
 * @param c (DevCall*)
 * @return (void)
 */
static void step_out(DevCall* c) { go(c, JSD_OUT); }

/**
 * Debugger.pause: stop at the next statement that runs.
 * @param c (DevCall*)
 * @return (void)
 */
static void pause_soon(DevCall* c) {
    if (!now_at.on)
        js_debug_step(browser_runtime(dev_side->browser(c->t)), JSD_INTO);
}

/**
 * Debugger.setPauseOnExceptions.
 * @param c (DevCall*)
 * @return (void)
 */
static void on_throws(DevCall* c) {
    Str s = json_text(c->p, "state");
    js_debug_throws(browser_runtime(dev_side->browser(c->t)), str_eq(s, S("all")) ? JSD_ALL_THROWS
                                                              : str_eq(s, S("none"))
                                                                  ? JSD_NO_THROWS
                                                                  : JSD_UNCAUGHT);
}

/**
 * Debugger.setBreakpointsActive.
 * @param c (DevCall*)
 * @return (void)
 */
static void active(DevCall* c) {
    js_debug_breaks_active(browser_runtime(dev_side->browser(c->t)), json_true(c->p, "active"));
}

/**
 * Debugger.setSkipAllPauses.
 * @param c (DevCall*)
 * @return (void)
 */
static void skip_all(DevCall* c) {
    js_debug_breaks_active(browser_runtime(dev_side->browser(c->t)), !json_true(c->p, "skip"));
}

/**
 * Debugger.evaluateOnCallFrame.
 * @param c (DevCall*)
 * @return (void)
 */
static void evaluate(DevCall* c) {
    JSDebugFrame f;
    int i = (int)number(json_text(c->p, "callFrameId"));
    if (!now_at.on || now_at.tab != c->t->id || !js_debug_frame(now_at.rt, i, &f)) {
        dev_fail(c, "Can only perform operation while paused.");
        return;
    }
    if (json_true(c->p, "throwOnSideEffect")) {
        dev_fail(c, "Possible side-effect in debug-evaluate");
        return;
    }
    DevShape how = {.by_value = json_true(c->p, "returnByValue"),
                    .preview  = json_true(c->p, "generatePreview"),
                    .group    = json_text(c->p, "objectGroup")};
    JSValue v    = js_debug_eval(now_at.rt, i, json_text(c->p, "expression"));
    bool failed  = js_is_exception(v);
    if (failed)
        v = js_take_exception(f.cx);
    buf_puts(&c->out, S("{\"result\":"));
    dev_remote(f.cx, now_at.ctx, v, &how, &c->out);
    if (failed) {
        buf_puts(&c->out, S(",\"exceptionDetails\":"));
        dev_exception(f.cx, now_at.ctx, v, &how, &c->out);
    }
    buf_putc(&c->out, '}');
}

/**
 * Debugger.setVariableValue.
 * @param c (DevCall*)
 * @return (void)
 */
static void set_variable(DevCall* c) {
    JSDebugFrame f;
    int i = (int)number(json_text(c->p, "callFrameId"));
    if (!now_at.on || now_at.tab != c->t->id || !js_debug_frame(now_at.rt, i, &f)) {
        dev_fail(c, "Can only perform operation while paused.");
        return;
    }
    JSValue v = dev_argument(f.cx, c->t->id, json_get(c->p, "newValue"));
    if (js_is_exception(v)) {
        js_take_exception(f.cx);
        dev_fail(c, "Invalid value");
    } else if (!js_debug_set(now_at.rt, i, (int)json_num(c->p, "scopeNumber", 0),
                             json_text(c->p, "variableName"), v))
        dev_fail(c, "Could not find or change this variable");
}

/**
 * Do nothing, for wishes that change little.
 * @param c (DevCall*)
 * @return (void)
 */
static void nothing(DevCall* c) { UNUSED(c); }

const DevMethod dev_debug_methods[] = {{"Debugger.enable", enable},
                                       {"Debugger.disable", disable},
                                       {"Debugger.getScriptSource", source},
                                       {"Debugger.setBreakpointByUrl", break_by_url},
                                       {"Debugger.searchInContent", search},
                                       {"Debugger.setBreakpoint", break_at},
                                       {"Debugger.removeBreakpoint", unbreak},
                                       {"Debugger.getPossibleBreakpoints", places},
                                       {"Debugger.resume", resume},
                                       {"Debugger.stepOver", step_over},
                                       {"Debugger.stepInto", step_into},
                                       {"Debugger.stepOut", step_out},
                                       {"Debugger.pause", pause_soon},
                                       {"Debugger.setPauseOnExceptions", on_throws},
                                       {"Debugger.setBreakpointsActive", active},
                                       {"Debugger.setSkipAllPauses", skip_all},
                                       {"Debugger.evaluateOnCallFrame", evaluate},
                                       {"Debugger.setVariableValue", set_variable},
                                       {"Debugger.setAsyncCallStackDepth", nothing},
                                       {"Debugger.setBlackboxPatterns", nothing},
                                       {0}};
