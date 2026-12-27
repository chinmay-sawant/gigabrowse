#include "ext.h"
#include "native.h"
#include "window_priv.h"
#include <math.h>
#include <stdio.h>

enum { ALL_MOST = 48, EXT_MOST = 12, HOLD_MOST = 100, HOLD_ROOM = 1 << 20, TURN = 64 };

#define ANSWER_MS 3e5

#define NOT_FOUND "Specified native messaging host not found."
#define BARRED "Access to the specified native messaging host is forbidden."
#define NO_START "Failed to start native messaging host."
#define SILENT "Native host has not answered."
#define TOO_MUCH "Native host does not read what is sent to it."

typedef struct Talk {
    char id[33];
    u32 ctx;
    u64 port;
    u32 call;
    NativeApp prog;
    u32 asks;
    VEC(char*) held;
    size_t room;
    NativeRun* run;
    f64 due;
} Talk;

static VEC(Talk*) talks;

static struct {
    u32 last;
    int tab;
} asked;

/**
 * Free a talk that is in no list, and stop its program.
 * @param t (Talk*)
 * @return (void)
 */
static void talk_free(Talk* t) {
    if (t->run)
        native_stop(t->run);
    for (size_t i = 0; i < t->held.n; i++) {
        memset(t->held.p[i], 0, strlen(t->held.p[i]));
        free(t->held.p[i]);
    }
    vec_free(&t->held);
    native_app_free(&t->prog);
    free(t);
}

/**
 * End a talk and tell the extension why.
 * @param t (Talk*)
 * @param why (const char*) NULL: it ended as it should
 * @return (void)
 */
static void talk_end(Talk* t, const char* why) {
    for (size_t i = 0; i < talks.n; i++)
        if (talks.p[i] == t)
            vec_remove(&talks, i);
    ExtPeer* p = peer_find(t->ctx);
    if (p && t->port)
        peer_send(p, wire_new(WIRE_HANGUP, 0, t->port, S(""), str_c(why ? why : "")));
    else if (p && why)
        reply_fail(t->ctx, t->call, str_c(why));
    talk_free(t);
}

/**
 * Have a message sent to the program of a talk, or kept until it may start.
 * @param t (Talk*)
 * @param json (Str)
 * @return (bool) false: there is no more room
 */
static bool talk_say(Talk* t, Str json) {
    if (t->run)
        return native_say(t->run, json);
    if (t->held.n >= HOLD_MOST || t->room + json.n > HOLD_ROOM)
        return false;
    t->room += json.n;
    vec_push(&t->held, str_dupz(json));
    return true;
}

/**
 * Start the program of a talk that the user has agreed to, and send what waited.
 * @param t (Talk*) gone when that failed
 * @return (void)
 */
static void talk_begin(Talk* t) {
    char origin[64];
    snprintf(origin, sizeof origin, "chrome-extension://%s/", t->id);
    t->asks = 0;
    t->run  = native_start(t->prog.program, origin, ext_nudge);
    if (!t->run) {
        talk_end(t, NO_START);
        return;
    }
    t->due = t->port ? 0 : now_ms() + ANSWER_MS;
    for (size_t i = 0; i < t->held.n; i++) {
        native_say(t->run, str_c(t->held.p[i]));
        memset(t->held.p[i], 0, strlen(t->held.p[i]));
        free(t->held.p[i]);
    }
    t->held.n = 0;
}

/**
 * Free what the user has said to an extension about programs.
 * @param e (Ext*)
 * @return (void)
 */
void apps_free(Ext* e) {
    for (size_t i = 0; i < e->apps.n; i++) {
        free(e->apps.p[i].name);
        free(e->apps.p[i].program);
    }
    vec_free(&e->apps);
}

/**
 * Find the answer that the user has given about a program with a name.
 * @param e (Ext*)
 * @param name (Str)
 * @return (ExtApp*) or NULL
 */
static ExtApp* said_of(Ext* e, Str name) {
    for (size_t i = 0; i < e->apps.n; i++)
        if (str_eq(str_c(e->apps.p[i].name), name))
            return &e->apps.p[i];
    return NULL;
}

/**
 * Note an answer.
 * @param e (Ext*)
 * @param prog (const NativeApp*)
 * @param yes (bool)
 * @param passing (bool)
 * @return (void)
 */
static void note(Ext* e, const NativeApp* prog, bool yes, bool passing) {
    ExtApp* a = said_of(e, str_c(prog->name));
    if (!a) {
        vec_push(&e->apps, (ExtApp){.name = str_dupz(str_c(prog->name))});
        a = &vec_last(&e->apps);
    }
    free(a->program);
    a->program = str_dupz(str_c(prog->program));
    a->yes     = yes;
    a->passing = passing;
    ext_save(e);
}

/**
 * Return the talk that the user is asked about first.
 * @return (Talk*) or NULL
 */
static Talk* first_ask(void) {
    for (size_t i = 0; i < talks.n; i++)
        if (talks.p[i]->asks)
            return talks.p[i];
    return NULL;
}

/**
 * Return the extension that wants to talk with a program, while the user is asked about it.
 * @param prog (const NativeApp**)
 * @param number (u32*) of the question
 * @return (Ext*) or NULL
 */
Ext* native_asking(const NativeApp** prog, u32* number) {
    const Talk* t = first_ask();
    *prog         = t ? &t->prog : NULL;
    *number       = t ? t->asks : 0;
    return t ? ext_find(str_c(t->id)) : NULL;
}

/**
 * Take the answer to the question on show, for all that wait for the same.
 * @param yes (bool)
 * @param passing (bool)
 * @return (void)
 */
static void take_answer(bool yes, bool passing) {
    const Talk* first = first_ask();
    Ext* e            = first ? ext_find(str_c(first->id)) : NULL;
    if (!e)
        return;
    NativeApp prog = {str_dupz(str_c(first->prog.name)), NULL,
                      str_dupz(str_c(first->prog.program))};
    note(e, &prog, yes, passing);
    for (size_t i = talks.n; i-- > 0;) {
        Talk* t = i < talks.n ? talks.p[i] : NULL;
        if (!t || !t->asks || strcmp(t->id, e->id) || strcmp(t->prog.name, prog.name))
            continue;
        if (yes && !strcmp(t->prog.program, prog.program))
            talk_begin(t);
        else
            talk_end(t, BARRED);
    }
    native_app_free(&prog);
}

/**
 * Give an extension the answer of the user about the question on show.
 * @param yes (bool)
 * @return (void)
 */
void native_answer(bool yes) {
    take_answer(yes, false);
    asked.tab = first_ask() ? asked.tab : 0;
}

/**
 * Take it as a no for now when the page with the question is closed.
 * @param tab (int)
 * @return (void)
 */
void native_ask_gone(int tab) {
    if (!asked.tab || asked.tab != tab)
        return;
    asked.tab = 0;
    while (first_ask())
        take_answer(false, true);
}

/**
 * Change the answer of the user.
 * @param e (Ext*)
 * @param name (Str)
 * @param yes (bool)
 * @return (void)
 */
void native_allow(Ext* e, Str name, bool yes) {
    ExtApp* a = said_of(e, name);
    if (!a)
        return;
    a->yes     = yes;
    a->passing = false;
    ext_save(e);
    for (size_t i = talks.n; !yes && i-- > 0;)
        if (i < talks.n && !strcmp(talks.p[i]->id, e->id) &&
            str_eq(str_c(talks.p[i]->prog.name), str_c(a->name)))
            talk_end(talks.p[i], BARRED);
}

/**
 * Show the question about a program, unless one is on show.
 * @return (void)
 */
static void show_question(void) {
    if (asked.tab)
        return;
    const Tab* t = win_open(app_front(), S("about:extensions?app=1"), true, -1);
    asked.tab    = t ? t->id : 0;
}

/**
 * Count the talks of an extension.
 * @param id (const char*)
 * @return (int)
 */
static int count_of(const char* id) {
    int n = 0;
    for (size_t i = 0; i < talks.n; i++)
        n += !strcmp(talks.p[i]->id, id);
    return n;
}

/**
 * Begin a talk: at once when the user has agreed before, else he is asked.
 * @param c (const ExtCall*)
 * @param port (u64) 0: one question
 * @param say (const Json*) its text, or NULL
 * @return (const char*) why not, or NULL
 */
static const char* talk_new(const ExtCall* c, u64 port, const Json* say) {
    const Json* name = call_arg(c, 0);
    NativeApp prog   = {0};
    if (!name || name->type != JSON_STRING || !native_name_ok(name->text))
        return "Invalid native messaging host name specified.";
    if (talks.n >= ALL_MOST || count_of(c->e->id) >= EXT_MOST)
        return "There are too many connections to native messaging hosts.";
    if (say && say->raw.n > NATIVE_OUT)
        return "The message is too long.";
    const NativeFind f = native_find(name->text, str_c(c->e->id), &prog);
    if (f == NATIVE_UNSOUND)
        LOGW("ext", "a program for extensions, or its manifest, can be changed by other users");
    if (f != NATIVE_FOUND)
        return f == NATIVE_MISSING ? NOT_FOUND : BARRED;
    const ExtApp* a = said_of(c->e, name->text);
    const bool ask = !a || strcmp(a->program, prog.program) != 0, agreed = !ask && a->yes;
    if (ask ? !app_front() : !agreed) {
        native_app_free(&prog);
        return BARRED;
    }
    Talk* t = xcalloc(1, sizeof *t);
    *t      = (Talk){.ctx  = c->from->id,
                     .port = port,
                     .call = c->n,
                     .prog = prog,
                     .asks = ask ? ++asked.last : 0};
    memcpy(t->id, c->e->id, sizeof t->id);
    vec_push(&talks, t);
    if (say && !talk_say(t, say->raw)) {
        vec_pop(&talks);
        talk_free(t);
        return "The message is too long.";
    }
    if (agreed)
        talk_begin(t);
    else
        show_question();
    return NULL;
}

/**
 * runtime.connectNative(name): the number of the call is that of the port.
 * @param c (ExtCall*)
 * @param port (u64)
 * @return (void)
 */
void native_connect(ExtCall* c, u64 port) {
    const char* why = c->from->role == ROLE_SCRIPT || !ext_has(c->e, EP_NATIVE)
                          ? BARRED
                          : talk_new(c, port, NULL);
    if (why)
        peer_send(c->from, wire_new(WIRE_HANGUP, 0, port, S(""), str_c(why)));
}

/**
 * runtime.sendNativeMessage(name, message).
 * @param c (ExtCall*)
 * @return (void)
 */
static void send_native(ExtCall* c) {
    const Json* say = call_arg(c, 1);
    const char* why = say ? talk_new(c, 0, say) : "The message is missing.";
    if (why)
        call_fail(c, "%s", why);
}

/**
 * Take what a context has for a port, if it is one to a program.
 * @param p (const ExtPeer*)
 * @param m (const ExtWire*)
 * @return (bool)
 */
bool native_wire(const ExtPeer* p, const ExtWire* m) {
    for (size_t i = 0; i < talks.n; i++) {
        Talk* t = talks.p[i];
        if (!t->port || t->port != m->n || t->ctx != p->id)
            continue;
        if (m->kind == WIRE_HANGUP) {
            vec_remove(&talks, i);
            talk_free(t);
        } else if (!talk_say(t, m->body))
            talk_end(t, TOO_MUCH);
        return true;
    }
    return false;
}

/**
 * Tell whether a context has a port to a program: a worker with one goes on.
 * @param ctx (u32)
 * @return (bool)
 */
bool native_talks(u32 ctx) {
    for (size_t i = 0; i < talks.n; i++)
        if (talks.p[i]->ctx == ctx)
            return true;
    return false;
}

/**
 * A context ends, and what it had to say to programs with it.
 * @param ctx (u32)
 * @return (void)
 */
void native_peer_gone(u32 ctx) {
    for (size_t i = talks.n; i-- > 0;)
        if (talks.p[i]->ctx == ctx) {
            Talk* t = talks.p[i];
            vec_remove(&talks, i);
            talk_free(t);
        }
    if (!talks.n)
        vec_free(&talks);
}

/**
 * Hand on what a program has said, and see whether it has ended.
 * @param t (Talk*) may be gone after it
 * @return (bool) true when there may be more
 */
static bool talk_run(Talk* t) {
    const char* why = NULL;
    Buf b           = {0};
    ExtPeer* p      = peer_find(t->ctx);
    int i           = 0;
    for (; p && i < TURN && native_hear(t->run, &b); i++) {
        if (!t->port) {
            reply_done(t->ctx, t->call, buf_str(&b));
            t->call = 0;
            break;
        }
        peer_send(p, wire_new(WIRE_SAY, 0, t->port, S(""), buf_str(&b)));
        b.n = 0;
    }
    if (b.p)
        memset(b.p, 0, b.cap);
    buf_free(&b);
    if (!t->port && !t->call)
        talk_end(t, NULL);
    else if (native_over(t->run, &why))
        talk_end(t, why ? why : "Native host has exited.");
    else if (t->due && now_ms() > t->due)
        talk_end(t, SILENT);
    return i == TURN;
}

/**
 * Do what there is to do about programs.
 * @return (f64) when to call again
 */
f64 native_pump(void) {
    f64 next = INFINITY;
    for (size_t i = talks.n; i-- > 0;)
        if (i < talks.n && talks.p[i]->run && talk_run(talks.p[i]))
            next = 0;
    for (size_t i = 0; i < talks.n; i++)
        next = MIN(next, talks.p[i]->due ? talks.p[i]->due + 1 : INFINITY);
    return next;
}

/**
 * End all of them, when the browser does.
 * @return (void)
 */
void native_end(void) {
    while (talks.n)
        talk_free(vec_pop(&talks));
    vec_free(&talks);
    asked.tab = 0;
    native_quit();
}

const ExtApiRow api_native[] = {
    {"runtime.sendNativeMessage", EPB(NATIVE), false, send_native},
    {NULL, 0, false, NULL},
};
