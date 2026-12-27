#define FAKE_ENGINE_NO_MAIN
#include "fake_engine.c"
#include "../../src/shell/agents.h"
#include "../../src/shell/kit.h"
#include "../../src/shell/spaces.h"
#include "../../src/shell/window_priv.h"
#include "../scratch.h"
#include "../test.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>

#define FUZZ_MS 5000

typedef struct Client {
    int s;
    Buf in;
} Client;

/**
 * Let the browser run and lay its window out.
 * @param w (Win*)
 * @return (void)
 */
static void settle(Win* w) {
    os_sleep(5);
    app_pump(1);
    chrome_layout(w);
}

/**
 * Read where the door is and what it wants to hear.
 * @param dir (const char*)
 * @param token (char[80]) with the end of the line
 * @return (int) the port, 0 when there is no door
 */
static int door_of(const char* dir, char token[80]) {
    char path[700];
    Buf b    = {0};
    int port = 0, end = 0;
    snprintf(path, sizeof path, "%s/" DOOR_FILE, dir);
    if (file_read(path, &b)) {
        buf_putc(&b, 0);
        CHECK(sscanf(b.p, "%d %n", &port, &end) == 1 && end > 0);
        snprintf(token, 80, "%s", b.p + end);
    }
    buf_free(&b);
    return port;
}

/**
 * Connect to the door and say something first.
 * @param port (int)
 * @param first (const char*)
 * @return (Client)
 */
static Client knock_at(int port, const char* first) {
    int error;
    Client c = {.s = os_connect(&(OsAddr){.ip = {127, 0, 0, 1}, .port = (u16)port}, &error)};
    if (c.s >= 0 && os_sock_wait(c.s, true, 2000))
        os_send(c.s, first, strlen(first));
    return c;
}

/**
 * Tell whether the browser hangs up on a client within some time.
 * @param c (Client*)
 * @param ms (f64)
 * @return (bool)
 */
static bool hung_up_in(Client* c, f64 ms) {
    char in[4096];
    const f64 end = now_ms() + ms;
    while (now_ms() < end) {
        app_pump(1);
        if (!os_sock_wait(c->s, false, 20))
            continue;
        ptrdiff_t k = os_recv(c->s, in, sizeof in);
        if (k == 0 || (k < 0 && os_net_error() != EAGAIN))
            return true;
    }
    return false;
}

/**
 * Tell whether the browser has hung up on a client, which it has to do soon.
 * @param c (Client*)
 * @return (bool)
 */
static bool hung_up(Client* c) { return hung_up_in(c, 3000); }

/**
 * Send a line and wait for a line.
 * @param c (Client*)
 * @param line (const char*)
 * @param out (Buf*) gets it, with a 0 behind it
 * @return (bool)
 */
static bool talk(Client* c, const char* line, Buf* out) {
    char in[4096];
    const f64 end = now_ms() + 3000;
    out->n        = 0;
    os_send(c->s, line, strlen(line));
    os_send(c->s, "\n", 1);
    while (now_ms() < end) {
        app_pump(1);
        ptrdiff_t k = os_sock_wait(c->s, false, 20) ? os_recv(c->s, in, sizeof in) : 0;
        if (k > 0)
            buf_put(&c->in, in, (size_t)k);
        ptrdiff_t at = str_find_ch(buf_str(&c->in), '\n');
        if (at < 0)
            continue;
        buf_put(out, c->in.p, (size_t)at);
        buf_putc(out, 0);
        c->in.n = 0;
        return true;
    }
    buf_putc(out, 0);
    return false;
}

/**
 * Let go of a client.
 * @param c (Client*)
 * @return (void)
 */
static void leave(Client* c) {
    os_sock_close(c->s);
    buf_free(&c->in);
}

/**
 * Check who gets in: nobody while it is off, only who knows the token, and not too many.
 * @param dir (const char*)
 * @return (void)
 */
static void door(const char* dir) {
    char token[80] = "", again[80] = "", path[700];
    Buf b = {0};
    CHECK(!app.prof.set.agents && !door_is_open() && !door_of(dir, token));
    agents_switch(true);
    const int port = door_of(dir, token);
    CHECK(port && strlen(token) == 65);
#ifndef _WIN32
    struct stat st;
    snprintf(path, sizeof path, "%s/" DOOR_FILE, dir);
    CHECK(!stat(path, &st) && (st.st_mode & 077) == 0);
#endif
    char wrong[80];
    snprintf(wrong, sizeof wrong, "%s", token);
    wrong[63] ^= 1;
    Client bad  = knock_at(port, wrong),
           http = knock_at(
               port, "GET / HTTP/1.1\r\nHost: a.example\r\nOrigin: https://www.a.example\r\n\r\n");
    Client web =
        knock_at(port, "POST /abcd0123456789012345678901234567890123456789012345678901 HTTP");
    CHECK(hung_up(&bad) && hung_up(&http) && hung_up(&web) && !agents_count());
    leave(&bad);
    leave(&http);
    leave(&web);
    Client c[DOOR_MOST];
    for (int i = 0; i < DOOR_MOST; i++) {
        c[i] = knock_at(port, token);
        CHECK(talk(&c[i], "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ping\"}", &b));
        CHECK(!strcmp(b.p, "{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{}}"));
    }
    Client more = knock_at(port, token);
    CHECK(hung_up(&more) && agents_count() == DOOR_MOST);
    CHECK(talk(&c[0], "{\"id\":\"x\",\"method\":\"tools/list\"}", &b));
    CHECK(strstr(b.p, "Begin with initialize"));
    agents_stop();
    CHECK(hung_up(&c[0]) && hung_up(&c[1]) && !agents_count());
    agents_switch(false);
    CHECK(!door_of(dir, again) && !door_is_open());
    agents_switch(true);
    CHECK(door_of(dir, again) && strcmp(token, again) != 0);
    leave(&more);
    for (int i = 0; i < DOOR_MOST; i++)
        leave(&c[i]);
    buf_free(&b);
}

/**
 * Check that programs that are sent away while they take nothing make room for others.
 * @param dir (const char*)
 * @return (void)
 */
static void stalled(const char* dir) {
    char token[80];
    const int port = door_of(dir, token);
    Client c[DOOR_MOST], next = {.s = -1};
    Buf much = {0}, b = {0};
    bool in = false;
    for (int i = 0; i < 8 << 20; i++)
        buf_putc(&much, 'x');
    for (int i = 0; i < DOOR_MOST; i++) {
        c[i] = knock_at(port, token);
        CHECK(talk(&c[i], "{\"id\":1,\"method\":\"ping\"}", &b));
        door_say(agent_at(agents_count() - 1)->id, buf_str(&much));
    }
    os_sleep(100);
    agents_stop();
    for (const f64 end = now_ms() + 20e3; !in && now_ms() < end; os_sleep(500)) {
        if (next.s >= 0)
            leave(&next);
        next = knock_at(port, token);
        in   = next.s >= 0 && !hung_up_in(&next, 300);
    }
    CHECK(in);
    leave(&next);
    for (int i = 0; i < DOOR_MOST; i++)
        leave(&c[i]);
    for (const f64 end = now_ms() + 3000; agents_count() && now_ms() < end; os_sleep(5))
        app_pump(1);
    CHECK(!agents_count());
    agents_unmute();
    buf_free(&much);
    buf_free(&b);
}

/**
 * Press a part of the card, some time after it came up.
 * @param w (Win*)
 * @param item (int) AgentItem
 * @return (void)
 */
static void press(Win* w, int item) {
    chrome_layout(w);
    agent_ask.since -= 1000;
    agents_press(w, item);
    chrome_layout(w);
}

/**
 * Check that a right is about one space, waits while that is locked, and does not come back with
 * another space.
 * @param w (Win*)
 * @param a (Agent*)
 * @return (void)
 */
static void rights(Win* w, Agent* a) {
    const char* why = NULL;
    Settings* s     = &app.prof.set;
    CHECK(!agents_any() && rect_empty(w->g.agent[AG_SIGN]) && agent_space_last(a) < 0);
    CHECK(agent_want(a, 0, MAY_READ, &why) == ASK_WAIT);
    settle(w);
    CHECK(!rect_empty(w->g.agent[AG_CARD]));
    agents_press(w, AG_ALLOW);
    CHECK(agent_ask.on && !agents_any());
    press(w, AG_ACT);
    CHECK(agent_ask.chosen == (MAY_READ | MAY_ACT));
    press(w, AG_READ);
    CHECK(!agent_ask.chosen);
    press(w, AG_READ);
    press(w, AG_ALLOW);
    CHECK(!agent_ask.on && agent_may(a, 0) == MAY_READ && agent_space_last(a) == 0);
    settle(w);
    CHECK(rect_empty(w->g.agent[AG_CARD]) && !rect_empty(w->g.agent[AG_STOP]));
    CHECK(agent_may(a, 1) == 0);
    CHECK(agent_want(a, 1, MAY_READ, &why) == ASK_WAIT);
    settle(w);
    CHECK(rect_empty(w->g.agent[AG_CARD]));
    agent_ask.on        = false;
    s->spaces.p[0].lock = 5;
    s->spaces.p[0].open = false;
    CHECK(space_shut(0) && !agent_may(a, 0) && agent_space_last(a) < 0);
    CHECK(agent_want(a, 0, MAY_READ, &why) == ASK_NO && strstr(why, "locked") && !agent_ask.on);
    s->spaces.p[0].lock = 0;
    CHECK(agent_may(a, 0) == MAY_READ);
    const u32 key         = s->spaces.p[0].agents;
    s->spaces.p[0].agents = 0;
    settle(w);
    CHECK(!agent_may(a, 0) && !a->grants.n && agent_space_key(0) != key && !agents_any());
}

/**
 * Check that a right to open tabs in the space on show reads nothing there, that nobody is asked
 * again when a tab goes while something is done in it, and that a new question takes the place of
 * one that was given up.
 * @param w (Win*)
 * @param a (Agent*)
 * @param c (Client*) of the agent
 * @return (void)
 */
static void crossed(Win* w, Agent* a, Client* c) {
    const char* why = NULL;
    Buf b           = {0};
    vec_push(&a->grants, (AgentGrant){.space = agent_space_key(0), .refused = MAY_ALL});
    chrome_layout(w);
    CHECK(!agents_any() && rect_empty(w->g.agent[AG_SIGN]));
    a->grants.p[0].may = MAY_OPEN;
    vec_push(&a->grants, (AgentGrant){.space = agent_space_key(1), .may = MAY_ALL});
    Tab* t = win_open(w, S("https://bank.example/"), true, -1);
    settle(w);
    CHECK(agent_tab(a, t->id) == t && agent_space_last(a) == 1);
    CHECK(talk(c, "{\"id\":8,\"method\":\"tools/call\",\"params\":{\"name\":\"read_page\"}}", &b));
    CHECK(strstr(b.p, "\"isError\":true") && !strstr(b.p, "bank.example"));

    a->grants.p[0].may = MAY_READ | MAY_ACT;
    a->grants.p[1].may = MAY_READ;
    size_t n;
    AgentCall gone = {.id    = str_dupz(S("9")),
                      .tool  = &agent_tools(&n)[2],
                      .stage = CALL_DONE_IT,
                      .since = 1,
                      .tab   = 1 << 30};
    CHECK(gone.tool->may == MAY_ACT);
    buf_puts(&gone.args, S("{\"tab\":1073741824,\"ref\":1}"));
    vec_push(&a->calls, gone);
    CHECK(talk(c, "{\"id\":10,\"method\":\"ping\"}", &b));
    settle(w);
    CHECK(!a->calls.n && !agent_ask.on);

    vec_free(&a->grants);
    CHECK(agent_want(a, 1, MAY_READ, &why) == ASK_WAIT && agent_space_of(agent_ask.space) == 1);
    CHECK(agent_want(a, 0, MAY_READ, &why) == ASK_WAIT && agent_space_of(agent_ask.space) == 0);
    settle(w);
    CHECK(!rect_empty(w->g.agent[AG_CARD]));
    agents_press(w, AG_ALLOW);
    CHECK(agent_ask.on);
    CHECK(agent_want(a, 0, MAY_ACT, &why) == ASK_WAIT && agent_ask.want == MAY_ACT);
    agent_ask.on = false;
    settle(w);
    os_sleep(50);
    app_pump(1);
    for (char in[4096]; os_sock_wait(c->s, false, 50);)
        if (os_recv(c->s, in, sizeof in) <= 0)
            break;
    c->in.n = 0;
    buf_free(&b);
}

/**
 * Check that no agent hears of tabs in private windows, of pages of ours and of files.
 * @param w (Win*)
 * @param a (Agent*)
 * @return (void)
 */
static void unseen(Win* w, Agent* a) {
    vec_push(&a->grants, (AgentGrant){.space = agent_space_key(0), .may = MAY_ALL});
    Tab* t = win_open(w, S("https://a.example/"), true, -1);
    settle(w);
    CHECK(agent_tab(a, t->id) == t && !agent_on_tab(t));
    vec_push(&a->opened, t->id);
    CHECK(agent_on_tab(t));
    static const char* const no[] = {"about:passwords", "about:agents", "file:///etc/passwd",
                                     "data:text/html,x", "view-source:https://a.example/"};
    char* url                     = t->url;
    for (size_t i = 0; i < ARRAY_LEN(no); i++) {
        t->url = (char*)(uintptr_t)no[i];
        CHECK(!agent_tab(a, t->id) && !agent_on_tab(t));
    }
    t->url   = url;
    t->space = 1;
    CHECK(!agent_tab(a, t->id));
    t->space = 0;
    private_window(S("https://b.example/"));
    KEEP_APP;
    app_enter(app_private());
    const Tab* p = win_tab(app_front());
    CHECK(p && strstr(p->url, "b.example") && !agent_tab(a, p->id));
    chrome_layout(app_front());
    CHECK(rect_empty(app_front()->g.agent[AG_CARD]));
    CHECK(rect_empty(app_front()->g.agent[AG_SIGN]));
    win_command(app_front(), CMD_CLOSE_WINDOW);
    app_enter(app_home());
    app_pump(1);
}

/**
 * Check that closing a tab of an agent leaves the pages of the user that are in one view with it,
 * and that every window has the sign, but only one the card.
 * @param w (Win*)
 * @param a (Agent*)
 * @param c (Client*) of the agent
 * @return (void)
 */
static void beside(Win* w, Agent* a, Client* c) {
    char ask[200];
    Buf b           = {0};
    const char* why = NULL;
    Tab* mine       = win_open(w, S("https://mine.example/"), true, -1);
    Tab* its        = win_open(w, S("https://its.example/"), false, -1);
    const int id = mine->id, gone = its->id;
    vec_push(&a->opened, gone);
    CHECK(split_add(w, mine, its, EDGE_RIGHT, false) && its->split);
    snprintf(ask, sizeof ask,
             "{\"id\":11,\"method\":\"tools/call\",\"params\":{\"name\":\"close_tab\","
             "\"arguments\":{\"tab\":%d}}}",
             gone);
    CHECK(talk(c, ask, &b) && strstr(b.p, "\"isError\":false"));
    CHECK(agent_tab(a, id) == mine && !agent_tab(a, gone));

    win_command(w, CMD_NEW_WINDOW);
    app_pump(1);
    CHECK(app.wins.n == 2);
    CHECK(agent_want(a, 1, MAY_READ, &why) == ASK_WAIT);
    win_open(win_main(), S("https://two.example/"), true, -1);
    for (size_t i = 0; i < app.wins.n; i++) {
        app.wins.p[i]->space = 1;
        chrome_layout(app.wins.p[i]);
        CHECK(!rect_empty(app.wins.p[i]->g.agent[AG_STOP]));
        CHECK(rect_empty(app.wins.p[i]->g.agent[AG_CARD]) == (app.wins.p[i] != win_main()));
        app.wins.p[i]->space = 0;
    }
    agent_ask.on = false;
    win_command(win_main() == w ? app.wins.p[1] : win_main(), CMD_CLOSE_WINDOW);
    app_pump(1);
    buf_free(&b);
}

/**
 * Check that no counts, that nobody nags, and that Stop is Stop.
 * @param w (Win*)
 * @param id (u32)
 * @return (void)
 */
static void refusals(Win* w, u32 id) {
    Agent* a        = agent_by(id);
    const char* why = NULL;
    size_t n;
    vec_free(&a->grants);
    static const u8 wants[] = {MAY_READ, MAY_ACT, MAY_OPEN};
    for (size_t i = 0; i < ARRAY_LEN(wants); i++) {
        CHECK(agent_want(a, 0, wants[i], &why) == ASK_WAIT);
        settle(w);
        press(w, AG_REFUSE);
        CHECK(agent_want(a, 0, wants[i], &why) == ASK_NO && strstr(why, "refused"));
    }
    CHECK(agents_muted());
    CHECK(agent_want(a, 1, MAY_READ, &why) == ASK_NO && !agent_ask.on);
    agents_unmute();
    CHECK(agent_want(a, 1, MAY_READ, &why) == ASK_WAIT);
    press(w, AG_STOP);
    CHECK(!agent_ask.on && !agent_by(id) && agents_muted());
    CHECK(agents_log(&n) && n > 0);
    agents_forget();
    CHECK((agents_log(&n), !n));
}

/**
 * Return a pseudo-random number below n.
 * @param n (u32)
 * @return (u32)
 */
static u32 dice(u32 n) {
    static u64 x = 88172645463325252ull;
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    return (u32)(x >> 16) % n;
}

/**
 * Give an agent's messages, damaged at random, to the browser: nothing may break, and none of them
 * gives it a right.
 * @param w (Win*)
 * @param a (Agent*)
 * @param c (Client*) of the agent
 * @return (void)
 */
static void rubbish(Win* w, Agent* a, Client* c) {
    static const char* const good[] = {
        "{\"id\":1,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2025-06-18\","
        "\"clientInfo\":{\"name\":\"\\u202e\\ud800Robot\",\"title\":\"T\\n\"}}}",
        "{\"id\":\"b\",\"method\":\"tools/call\",\"params\":{\"name\":\"list_tabs\"}}",
        "{\"id\":3,\"method\":\"tools/call\",\"params\":{\"name\":\"read_page\",\"arguments\":{"
        "\"tab\":1,\"from\":-1e999,\"links\":true}}}",
        "{\"id\":4,\"method\":\"tools/call\",\"params\":{\"name\":\"click\",\"arguments\":{\"tab\":"
        "2,\"ref\":4294967297}}}",
        "{\"id\":5,\"method\":\"tools/call\",\"params\":{\"name\":\"open_tab\",\"arguments\":{"
        "\"url\":\"https://a.example/\",\"ask\":true}}}",
        "{\"id\":6,\"method\":\"tools/call\",\"params\":{\"name\":\"type_text\",\"arguments\":{"
        "\"tab\":1,\"ref\":1,\"text\":\"\\u0000\\udfff\",\"enter\":1}}}",
        "{\"method\":\"notifications/cancelled\",\"params\":{\"requestId\":5}}",
        "{\"id\":7,\"method\":\"tools/list\"}",
        "[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[["};
    Buf b         = {0};
    const f64 end = now_ms() + FUZZ_MS;
    int n         = 0;
    for (; now_ms() < end; n++) {
        b.n = 0;
        buf_puts(&b, str_c(good[dice(ARRAY_LEN(good))]));
        for (u32 k = dice(4); k > 0; k--) {
            const u32 at = dice((u32)b.n);
            if (dice(3))
                b.p[at] = (char)(dice(4) ? "\"{}[]:,\\u0-e9"[dice(13)] : (int)dice(256));
            else
                b.n = MAX(at, 1);
        }
        agent_heard(a, buf_str(&b));
        if (n % 16 == 0)
            app_pump(0);
        for (char in[4096]; os_sock_wait(c->s, false, 0);)
            if (os_recv(c->s, in, sizeof in) <= 0)
                break;
        CHECK(!a->gone && !a->grants.n && a->calls.n <= 16);
    }
    CHECK(n > 1000);
    agent_calls_free(a);
    agent_ask.on = false;
    b.n          = 0;
    while (b.n < 200000)
        buf_puts(&b, S("[{\"a\":"));
    agent_heard(a, buf_str(&b));
    buf_free(&b);
    const u32 id = a->id;
    settle(w);
    for (int i = 0; i < 50000 && agent_by(id); i++) {
        agent_heard(agent_by(id), str_c(good[7]));
        if (i % 100 == 0)
            app_pump(0);
    }
    CHECK(!agent_by(id));
}

/**
 * Connect an agent.
 * @param dir (const char*)
 * @param c (Client*)
 * @return (Agent*)
 */
static Agent* guest(const char* dir, Client* c) {
    char token[80];
    Buf b = {0};
    *c    = knock_at(door_of(dir, token), token);
    CHECK(talk(c,
               "{\"id\":1,\"method\":\"initialize\",\"params\":{\"clientInfo\":{\"name\":"
               "\"Ro\\nbot\\u202e \"}}}",
               &b));
    CHECK(strstr(b.p, "\"protocolVersion\":\"2025-11-25\""));
    buf_free(&b);
    Agent* a = agent_at(agents_count() - 1);
    CHECK(!strcmp(a->name, "Ro bot"));
    return a;
}

/**
 * Run all.
 * @return (int)
 */
int main(void) {
    ScratchPath dir;
    bool busy;
    if (!scratch_new(dir, "agents"))
        return 1;
    alarm(120);
    CHECK(app_init(dir, false, &busy));
    app_open_initial(&S("https://start.example/"), 1);
    Win* w = app.wins.p[0];
    win_resize(w, 1200, 800, 2);
    door(dir);
    stalled(dir);
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("One"))});
    vec_push(&app.prof.set.spaces, (Space){.name = str_dupz(S("Two"))});
    settle(w);
    Client c, d;
    Agent* a = guest(dir, &c);
    rights(w, a);
    crossed(w, a, &c);
    unseen(w, a);
    beside(w, a, &c);
    refusals(w, a->id);
    CHECK(hung_up(&c));
    agents_unmute();
    a = guest(dir, &d);
    rubbish(w, a, &d);
    leave(&c);
    leave(&d);
    app_free();
    char token[80];
    CHECK(!door_of(dir, token));
    CHECK(app_init(dir, false, &busy) && app.prof.set.agents && door_is_open());
    app_free();
    CHECK(scratch_free(dir));
    TEST_DONE();
}
