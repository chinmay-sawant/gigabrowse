/* agents.c - which agents are there, what the user has allowed each of them and where, and what
 * they did. All of it is in memory only: a right ends with the connection, with Stop, and with the
 * browser, and the log goes when the browser quits or the history is cleared. */
#include "agents.h"
#include "spaces.h"
#include "window_priv.h"
#include "words.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define LOG_MOST 500
#define MUTE_MS (10 * 60e3) /* after Stop, or when the user has said no too often */
#define NOES_MOST 3
#define ONLY_SPACE 0xffffffffu /* the key while there are no named spaces */
#define REFRESH_MS 1000.0
#define HEAR_MOST                                                                                  \
    64 /* messages taken at once, so that one who talks without end holds up nothing */

AgentAsk agent_ask;

static struct {
    VEC(Agent*) all;
    VEC(Agent*) dead; /* freed when nothing of them is at work */
    VEC(AgentNote) log;
    u32 keys;
    int noes;
    f64 mute, refresh; /* now_ms(), 0: no */
    bool changed;      /* the pages that show all this are out of date */
} g;

/**
 * Have the sign, the card and the pages about agents drawn anew.
 * @return (void)
 */
static void show_change(void) {
    KEEP_APP;
    app_enter(app_home());
    g.changed = true;
    for (size_t i = 0; i < app.wins.n; i++)
        win_dirty(app.wins.p[i], DIRTY_UI);
}

/* ---- spaces ---- */
/**
 * Return the number by which rights name a space. It goes with the space when others come and go,
 * and is not used again.
 * @param i (int)
 * @return (u32)
 */
u32 agent_space_key(int i) {
    Settings* s = &app_home()->prof.set;
    if (!s->spaces.n)
        return ONLY_SPACE;
    if ((size_t)i >= s->spaces.n)
        return 0;
    if (!s->spaces.p[i].agents)
        s->spaces.p[i].agents = ++g.keys;
    return s->spaces.p[i].agents;
}

/**
 * Return the space with a key.
 * @param key (u32)
 * @return (int) -1 when it is gone
 */
int agent_space_of(u32 key) {
    const Settings* s = &app_home()->prof.set;
    if (key == ONLY_SPACE)
        return s->spaces.n ? -1 : 0;
    for (size_t i = 0; key && i < s->spaces.n; i++)
        if (s->spaces.p[i].agents == key)
            return (int)i;
    return -1;
}

/**
 * Return the grant of an agent for a space.
 * @param a (const Agent*)
 * @param space (int)
 * @return (AgentGrant*) or NULL
 */
static AgentGrant* grant_of(const Agent* a, int space) {
    u32 key = space >= 0 ? agent_space_key(space) : 0;
    for (size_t i = 0; key && i < a->grants.n; i++)
        if (a->grants.p[i].space == key)
            return &a->grants.p[i];
    return NULL;
}

/**
 * Return what an agent may do in a space now.
 * @param a (const Agent*)
 * @param space (int)
 * @return (u8) bits of MAY_; 0 while the space is shut
 */
u8 agent_may(const Agent* a, int space) {
    const AgentGrant* w = grant_of(a, space);
    return w && !space_shut(space) ? w->may : 0;
}

/**
 * Return the space that an agent was let into last.
 * @param a (const Agent*)
 * @return (int) -1 when there is none that is open
 */
int agent_space_last(const Agent* a) {
    for (size_t i = a->grants.n; i-- > 0;) {
        int space = agent_space_of(a->grants.p[i].space);
        if (space >= 0 && agent_may(a, space))
            return space;
    }
    return -1;
}

/**
 * Tell whether an agent may do something, and put it to the user if he has not been asked.
 * @param a (Agent*)
 * @param space (int)
 * @param want (u8) bits of MAY_
 * @param why (const char**) set with ASK_NO
 * @return (AskEnd)
 */
AskEnd agent_want(Agent* a, int space, u8 want, const char** why) {
    const AgentGrant* w = grant_of(a, space);
    const u8 may        = agent_may(a, space);
    if ((may & want) == want)
        return ASK_YES;
    *why = space_shut(space)        ? agent_told_locked
           : w && w->refused & want ? agent_told_refused
           : agents_muted()         ? agent_told_stopped
                                    : NULL;
    if (*why)
        return ASK_NO;
    /* one asks for one thing at a time: what it asked before and gave up waiting for is over */
    const bool stale = agent_ask.agent == a->id && (agent_ask.space != agent_space_key(space) ||
                                                    (agent_ask.want & want) != want);
    if (!agent_ask.on || stale) {
        const u8 all = (u8)(may | want | (want & MAY_ACT ? MAY_READ : 0));
        agent_ask    = (AgentAsk){.on     = true,
                                  .agent  = a->id,
                                  .space  = agent_space_key(space),
                                  .want   = want,
                                  .chosen = all};
        show_change();
    }
    return ASK_WAIT;
}

/**
 * Return what rights are called.
 * @param may (u8) bits of MAY_
 * @return (const char*) in the language of the interface
 */
const char* agent_rights(u8 may) {
    return may == MAY_ALL                 ? tr("read pages, click and type, open tabs")
           : may == (MAY_READ | MAY_ACT)  ? tr("read pages, click and type")
           : may == (MAY_READ | MAY_OPEN) ? tr("read pages, open tabs")
           : may == MAY_OPEN              ? tr("open tabs")
                                          : tr("read pages");
}

/**
 * Forget rights in spaces that are gone, so that none comes back with another space.
 * @return (void)
 */
static void prune(void) {
    for (size_t i = 0; i < g.all.n; i++) {
        Agent* a = g.all.p[i];
        for (size_t k = a->grants.n; k-- > 0;)
            if (agent_space_of(a->grants.p[k].space) < 0)
                vec_remove(&a->grants, k);
    }
    if (agent_ask.on && agent_space_of(agent_ask.space) < 0)
        agent_ask.on = false;
}

/* ---- agents ---- */
/**
 * Return how many agents are connected.
 * @return (size_t)
 */
size_t agents_count(void) { return g.all.n; }

/**
 * Return a connected agent.
 * @param i (size_t)
 * @return (Agent*)
 */
Agent* agent_at(size_t i) { return g.all.p[i]; }

/**
 * Find an agent by the number of its connection.
 * @param id (u32)
 * @return (Agent*) or NULL
 */
Agent* agent_by(u32 id) {
    for (size_t i = 0; i < g.all.n; i++)
        if (g.all.p[i]->id == id)
            return g.all.p[i];
    return NULL;
}

/**
 * Free an agent.
 * @param a (Agent*)
 * @return (void)
 */
static void agent_free(Agent* a) {
    agent_calls_free(a);
    for (int i = 0; i < AGENT_VIEWS; i++)
        vec_free(&a->views[i].refs);
    vec_free(&a->grants);
    vec_free(&a->opened);
    free(a->name);
    free(a->what);
    free(a);
}

/**
 * End the connection of an agent and all its rights.
 * @param id (u32)
 * @return (void)
 */
void agent_drop(u32 id) {
    if (agent_ask.agent == id)
        agent_ask.on = false;
    for (size_t i = 0; i < g.all.n; i++)
        if (g.all.p[i]->id == id) { /* one of its calls may be on the stack, below a dialog */
            Agent* a = g.all.p[i];
            a->gone  = true;
            vec_free(&a->grants);
            vec_push(&g.dead, a);
            vec_remove(&g.all, i);
            break;
        }
    door_shut(id);
    show_change();
}

/**
 * Tell whether an agent has a right in some space; one that was only refused has none.
 * @param a (const Agent*)
 * @return (bool)
 */
bool agent_has_right(const Agent* a) {
    for (size_t i = 0; i < a->grants.n; i++)
        if (a->grants.p[i].may)
            return true;
    return false;
}

/**
 * Tell whether an agent has a right anywhere, which windows show with a sign.
 * @return (bool)
 */
bool agents_any(void) {
    for (size_t i = 0; i < g.all.n; i++)
        if (agent_has_right(g.all.p[i]))
            return true;
    return false;
}

/**
 * Tell whether an agent has opened a tab, read it or done something in it, and is still there.
 * @param t (const Tab*)
 * @return (bool)
 */
bool agent_on_tab(const Tab* t) {
    for (size_t i = 0; i < g.all.n; i++) {
        const Agent* a = g.all.p[i];
        if (!agent_can_see(t) || !agent_may(a, t->space))
            continue;
        for (size_t k = 0; k < a->opened.n; k++)
            if (a->opened.p[k] == t->id)
                return true;
        for (int k = 0; k < AGENT_VIEWS; k++)
            if (a->views[k].tab == t->id)
                return true;
    }
    return false;
}

/**
 * Write down what an agent did, or was refused, in the language of the interface.
 * @param a (Agent*)
 * @param space (int)
 * @param refused (bool)
 * @param fmt (const char*)
 * @return (void)
 */
void agent_note(Agent* a, int space, bool refused, const char* fmt, ...) {
    Buf b = {0};
    char say[600];
    va_list v;
    va_start(v, fmt);
    vsnprintf(say, sizeof say, tr(fmt), v);
    va_end(v);
    agent_line(&b, str_c(say), 300);
    if (g.log.n >= LOG_MOST) {
        free(g.log.p[0].who);
        free(g.log.p[0].what);
        vec_remove(&g.log, 0);
    }
    vec_push(&g.log, (AgentNote){.when    = wall_ms(),
                                 .space   = space < 0 ? 0 : agent_space_key(space),
                                 .who     = str_dupz(str_c(a->name)),
                                 .what    = str_dupz(buf_str(&b)),
                                 .refused = refused});
    if (!refused) {
        set_z(&a->what, buf_str(&b));
        a->busy = now_ms();
    }
    buf_free(&b);
    show_change();
}

/**
 * Return the log.
 * @param n (size_t*)
 * @return (const AgentNote*) the oldest first
 */
const AgentNote* agents_log(size_t* n) {
    *n = g.log.n;
    return g.log.p;
}

/**
 * Forget the log.
 * @return (void)
 */
void agents_forget(void) {
    for (size_t i = 0; i < g.log.n; i++) {
        free(g.log.p[i].who);
        free(g.log.p[i].what);
    }
    vec_free(&g.log);
    g.changed = true;
}

/* ---- the user ---- */
/**
 * Tell whether no agent may ask for anything now.
 * @return (bool)
 */
bool agents_muted(void) { return g.mute > now_ms(); }

/**
 * Let agents ask again.
 * @return (void)
 */
void agents_unmute(void) {
    g.mute = 0;
    g.noes = 0;
}

/**
 * Stop all agents: their rights end, and none can ask for new ones for a while.
 * @return (void)
 */
void agents_stop(void) {
    g.mute = now_ms() + MUTE_MS;
    while (g.all.n)
        agent_drop(vec_last(&g.all)->id);
    show_change();
}

/**
 * Take the answer that the user gave on the card.
 * @param yes (bool)
 * @return (void)
 */
void agent_answer(bool yes) {
    AgentAsk* q = &agent_ask;
    Agent* a    = q->on ? agent_by(q->agent) : NULL;
    int space   = agent_space_of(q->space);
    q->on       = false;
    if (!a || space < 0)
        return;
    yes = yes && q->chosen;
    if (!grant_of(a, space))
        vec_push(&a->grants, (AgentGrant){.space = agent_space_key(space)});
    AgentGrant* w = grant_of(a, space);
    if (yes) {
        w->may     = q->chosen;
        w->refused = (u8)((w->refused | q->want) & ~q->chosen);
        g.noes     = 0;
        agent_note(a, space, false, "was allowed: %s", agent_rights(w->may));
    } else {
        w->refused |= q->want;
        agent_note(a, space, true, "was refused what it asked for");
        if (++g.noes >= NOES_MOST)
            g.mute = now_ms() + MUTE_MS;
    }
    show_change();
    plat_wake();
}

/* ---- tabs ---- */
/**
 * Tell whether a tab is of a kind that agents may hear of: a web page with the sign-ins of its
 * space, not one of ours, a file or a warning.
 * @param t (const Tab*)
 * @return (bool)
 */
bool agent_can_see(const Tab* t) {
    Str u = str_c(t->url);
    if (t->failed && t->danger && *t->danger)
        return false;
    return t->space >= 0 && !t->fav && !t->jar_own && !t->print && !t->popup[0] && !t->leaving &&
           (str_starts(u, S("https://")) || str_starts(u, S("http://")));
}

/**
 * Find a tab that an agent may hear of.
 * @param a (const Agent*)
 * @param id (int) Tab.id
 * @return (Tab*) or NULL, for whatever reason
 */
Tab* agent_tab(const Agent* a, int id) {
    const App* home = app_home();
    for (size_t i = 0; i < home->wins.n; i++) {
        const Win* w = home->wins.p[i];
        for (size_t k = 0; !w->closing && k < w->tabs.n; k++) {
            Tab* t = w->tabs.p[k];
            if (t->id == id)
                return agent_can_see(t) && agent_may(a, t->space) ? t : NULL;
        }
    }
    return NULL;
}

/* ---- the whole ---- */
/**
 * Free the agents that have left.
 * @return (void)
 */
static void bury(void) {
    for (size_t i = 0; i < g.dead.n; i++)
        agent_free(g.dead.p[i]);
    vec_free(&g.dead);
}

/**
 * Add an agent that has connected; it has no rights yet.
 * @param id (u32)
 * @return (void)
 */
static void agent_came(u32 id) {
    Agent* a = xcalloc(1, sizeof *a);
    a->id    = id;
    a->name  = str_dupz(tr_text(S("An agent")));
    vec_push(&g.all, a);
    show_change();
}

/**
 * Go on with what agents have asked for.
 * @param now (f64)
 * @return (f64) when to call again
 */
f64 agents_pump(f64 now) {
    DoorNews n = {0};
    f64 next   = INFINITY;
    if (!door_is_open() && !g.changed)
        return INFINITY;
    bury();
    prune();
    for (int i = 0; door_next(&n); i++) {
        Agent* a = agent_by(n.who);
        if (n.what == DOOR_CAME)
            agent_came(n.who);
        else if (n.what == DOOR_GONE && a)
            agent_drop(n.who);
        else if (a)
            agent_heard(a, buf_str(&n.line));
        buf_free(&n.line);
        if (i >= HEAR_MOST) {
            next = now;
            break;
        }
    }
    for (size_t i = 0; i < g.all.n; i++) {
        u32 id = g.all.p[i]->id;
        agent_step(g.all.p[i], now, &next);
        if (i >= g.all.n ||
            g.all.p[i]->id != id) { /* a page has run: the user may have stopped it */
            next = now;
            break;
        }
    }
    next = MIN(next, agents_sign_due(now));
    if (!g.changed)
        return next;
    if (now < g.refresh)
        return MIN(next, g.refresh);
    g.changed = false;
    g.refresh = now + REFRESH_MS;
    agents_refresh();
    return next;
}

/**
 * Open the door for agents if the user has turned that on.
 * @return (void)
 */
void agents_begin(void) {
    if (app.prof.set.agents)
        door_open(&app.prof);
}

/**
 * Turn access for agents on or off.
 * @param on (bool)
 * @return (void)
 */
void agents_switch(bool on) {
    KEEP_APP;
    app_enter(app_home());
    agents_unmute();
    app.prof.set.agents = on;
    profile_save_settings(&app.prof);
    if (on)
        door_open(&app.prof);
    else {
        while (g.all.n)
            agent_drop(vec_last(&g.all)->id);
        door_close(&app.prof);
    }
    show_change();
}

/**
 * Close the door and forget everything, as the browser ends.
 * @return (void)
 */
void agents_end(void) {
    door_close(&app_home()->prof);
    bury();
    while (g.all.n) {
        agent_free(vec_last(&g.all));
        g.all.n--;
    }
    vec_free(&g.all);
    agents_forget();
    g.changed = false;
    g.mute    = 0;
    g.noes    = 0;
    agent_ask = (AgentAsk){0};
}
