#include "agents.h"
#include "appinfo.h"
#include "pages_priv.h"
#include "sandbox.h"
#include "spaces.h"
#include "window_priv.h"
#include "words.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PAGE "agents"

static const CRule look[] = {
    R(SEL(CLASS("code")), D(margin, PX(8), PX(0), PX(16)), D(padding, PX(10), PX(12)),
      D(border_radius, PX(8)), D(background_color, LD(0xf2f2f5, 0x2a2a2d)),
      D(white_space, KW(pre_wrap)), D(overflow_wrap, KW(anywhere))),
    R(SEL(CLASS("log")), D(display, KW(flex)), D(gap, PX(14)), D(padding, PX(5), PX(0)),
      D(font_size, PX(13)), D(overflow_wrap, KW(anywhere))),
    R(SEL(CLASS("log"), CHILD, CLASS("k")), D(font_variant_numeric, KW(tabular_nums))),
    R(SEL(CLASS("bad")), D(color, LD(0xb3261e, 0xff8a80)))};

/**
 * Do what the address of the page asks for.
 * @param q (const Query*)
 * @return (void)
 */
static void act_on(const Query* q) {
    Str v;
    if ((v = query_get(q, "on")).n)
        agents_switch(str_eq(v, S("1")));
    else if (query_get(q, "stop").n)
        agents_stop();
    else if (query_get(q, "again").n)
        agents_unmute();
    else if (query_get(q, "clear").n)
        agents_forget();
    else if ((v = query_get(q, "drop")).n)
        agent_drop((u32)strtoul(v.p, NULL, 10));
}

/**
 * Append a side of the switch: bold when it is that way, else a link.
 * @param seg (Element*)
 * @param on (bool) what it stands for
 * @param now (bool) how it is
 * @return (void)
 */
static void put_side(Element* seg, bool on, bool now) {
    const Str label = on ? S("On") : S("Off");
    if (on == now)
        say(seg, T_b, NULL, label);
    else
        text(act_link(seg, NULL, PAGE, "on", on ? S("1") : S("0"), S("")), label);
}

/**
 * Append how to start this program as the go-between, one argument at a time.
 * @param p (const Profile*)
 * @param out (Buf*)
 * @param json (bool) as the members of a JSON object, else as a command
 * @return (void)
 */
static void put_command(const Profile* p, Buf* out, bool json) {
    char self[PATH_MAX] = APP_PROGRAM;
    char* usual         = profile_default_dir();
    Buf dir             = {0};
    sb_sys_self(self, sizeof self);
    if (p->dir && usual && strcmp(p->dir, usual))
        buf_printf(&dir, "--profile=%s", p->dir);
    if (json) {
        buf_puts(out, S("{\"mcpServers\": {\"" APP_PROGRAM "\": {\"command\": "));
        json_quote(out, str_c(self));
        buf_puts(out, S(", \"args\": [\"--mcp\""));
        if (dir.n) {
            buf_puts(out, S(", "));
            json_quote(out, buf_str(&dir));
        }
        buf_puts(out, S("]}}}"));
    } else {
        buf_printf(out, "claude mcp add " APP_PROGRAM " -- \"%s\" --mcp", self);
        if (dir.n)
            buf_printf(out, " \"" STR_FMT "\"", STR_ARG(buf_str(&dir)));
    }
    buf_free(&dir);
    free(usual);
}

/**
 * Append how an agent gets to know of this browser.
 * @param p (const Profile*)
 * @param o (Doc*)
 * @return (void)
 */
static void put_connect(const Profile* p, Doc* o) {
    Buf b = {0};
    say(o->main, T_h2, NULL, S("Connect an agent"));
    say(o->main, T_p, "dim",
        S("Any program that speaks the Model Context Protocol (MCP) can connect. Claude Code, for "
          "one, learns of this browser with this command in a terminal:"));
    put_command(p, &b, false);
    el_set(say(o->main, T_pre, "code", buf_str(&b)), A_dir, S("ltr"));
    b.n = 0;
    say(o->main, T_p, "dim", S("Others want this in their settings:"));
    put_command(p, &b, true);
    el_set(say(o->main, T_pre, "code", buf_str(&b)), A_dir, S("ltr"));
    buf_free(&b);
}

/**
 * Append what an agent may do in the spaces.
 * @param a (const Agent*)
 * @param out (Buf*)
 * @return (void)
 */
static void put_rights(const Agent* a, Buf* out) {
    for (size_t i = 0; i < a->grants.n; i++) {
        const AgentGrant* w = &a->grants.p[i];
        const int space     = agent_space_of(w->space);
        if (!w->may || space < 0)
            continue;
        buf_puts(out, out->n ? S("; ") : tr_text(S("Allowed: ")));
        buf_puts(out, str_c(agent_rights(w->may)));
        if (space_count() > 1)
            buf_printf(
                out, " (" STR_FMT ")",
                STR_ARG(space_shut(space) ? tr_text(S("a locked space")) : space_name(space)));
    }
    if (!out->n)
        buf_puts(out, tr_text(S("May do nothing so far")));
}

/**
 * Append the agents that are there.
 * @param o (Doc*)
 * @return (void)
 */
static void put_agents(Doc* o) {
    Buf b = {0};
    say(o->main, T_h2, NULL, S("Connected now"));
    if (agents_muted()) {
        Element* r = add(o->main, T_div, "set");
        say(r, T_span, "what", S("Agents are stopped and cannot ask for some minutes"));
        text(act_link(r, "btn alt", PAGE, "again", S("1"), S("")), S("Let Them Ask"));
    }
    if (!agents_count())
        say(o->main, T_p, "dim", S("No agent is connected."));
    for (size_t i = 0; i < agents_count(); i++) {
        const Agent* a = agent_at(i);
        char id[16];
        Element* r = add(o->main, T_div, "set");
        b.n        = 0;
        put_rights(a, &b);
        say(say(r, T_span, "what", str_c(a->name)), T_span, "sub", buf_str(&b));
        snprintf(id, sizeof id, "%u", a->id);
        text(act_link(r, "btn alt", PAGE, "drop", str_c(id), S("")), S("Disconnect"));
    }
    if (agents_count() > 1)
        text(act_link(add(o->main, T_div, "buttons"), "btn", PAGE, "stop", S("1"), S("")),
             S("Stop All"));
    buf_free(&b);
}

/**
 * Append what agents did, the newest first.
 * @param o (Doc*)
 * @return (void)
 */
static void put_log(Doc* o) {
    size_t n;
    const AgentNote* v = agents_log(&n);
    Buf b              = {0};
    say(o->main, T_h2, NULL, S("What they did"));
    say(o->main, T_p, "dim",
        S("Kept until the browser quits or the history is cleared, and in no file."));
    for (size_t i = n; i-- > 0;) {
        const int space = agent_space_of(v[i].space);
        char at[16];
        Element* r = add(o->main, T_div, "log");
        clock_text(v[i].when, at);
        say(r, T_span, "k", str_c(at));
        b.n = 0;
        buf_printf(&b, "%s %s", v[i].who,
                   space >= 0 && space_shut(space) ? tr("did something in a locked space")
                                                   : v[i].what);
        say(r, T_span, v[i].refused ? "bad" : NULL, buf_str(&b));
    }
    if (n)
        text(act_link(add(o->main, T_div, "buttons"), "btn alt", PAGE, "clear", S("1"), S("")),
             S("Clear"));
    buf_free(&b);
}

/**
 * Build about:agents, first doing what its address asks for.
 * @param p (Profile*)
 * @param q (const Query*)
 * @param act (bool) it is from a page of ours
 * @param o (Doc*)
 * @return (void)
 */
void page_agents(Profile* p, const Query* q, bool act, Doc* o) {
    if (act)
        act_on(q);
    o->more  = look;
    o->nmore = ARRAY_LEN(look);
    page_head(o, S("AI Agents"));
    say(o->main, T_h1, NULL, S("AI Agents"));
    Element* s = setting(o, "Agents on this computer may ask to use your pages");
    put_side(s, true, p->set.agents);
    put_side(s, false, p->set.agents);
    say(o->main, T_p, "dim",
        S("An agent begins with no rights. When it wants to read a page, click in it or open a "
          "tab, a card asks you, for each space. A sign at the bottom of the window shows "
          "that it can, says what it does, and has a button that stops it. Its rights end when "
          "it leaves and when the browser quits."));
    say(o->main, T_p, "dim",
        S("It never learns of private windows, of spaces that you did not allow, of these pages, "
          "of passwords and codes in fields for them, or of payment cards. What it reads goes "
          "wherever the agent sends it, often to a company that runs a model. This browser itself "
          "talks to no model. A page can try to talk an agent into something: allow clicking "
          "only where you would let somebody else use your sign-ins."));
    if (!p->set.agents)
        return;
    if (!door_is_open())
        say(o->main, T_p, "bad",
            S("Agents cannot connect: the browser runs without a profile on disk, or the computer "
              "gave it no port."));
    put_agents(o);
    put_connect(p, o);
    put_log(o);
}

/**
 * Append the line about agents to the settings.
 * @param p (Profile*)
 * @param o (Doc*)
 * @return (void)
 */
void agents_settings(Profile* p, Doc* o) {
    Element* s = setting(o, "AI agents on this computer");
    say(s, T_b, NULL, p->set.agents ? S("May Ask") : S("Off"));
    link_to(s, NULL, S("about:" PAGE), S("AI Agents"));
}

/**
 * Bring the open pages about:agents up to date.
 * @return (void)
 */
void agents_refresh(void) {
    KEEP_APP;
    app_enter(app_home());
    for (size_t i = 0; i < app.wins.n; i++)
        for (size_t k = 0; k < app.wins.p[i]->tabs.n; k++) {
            Tab* t = app.wins.p[i]->tabs.p[k];
            if (t->page && !t->loading && str_starts(str_c(t->url), S("about:" PAGE)))
                PG(page_reload(t->page, false));
        }
}
