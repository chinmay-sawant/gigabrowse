#include "kit.h"
#include <stdarg.h>
#include <stdlib.h>

enum { WAIT_MS = 15000 };

static struct {
    Net* net;
    WsConn* ws;
    bool open, closed;
    int last;
    Buf heard;
    Buf answer;
} g_tool;

/**
 * WebSocket callback: the connection stands.
 * @param ud (void*)
 * @param protocol (Str)
 * @param extensions (Str)
 * @return (void)
 */
static void on_open(void* ud, Str protocol, Str extensions) { g_tool.open = true; }

/**
 * WebSocket callback: keep a message.
 * @param ud (void*)
 * @param data (Str)
 * @param binary (bool)
 * @return (void)
 */
static void on_message(void* ud, Str data, bool binary) {
    if (g_tool.heard.n)
        g_tool.heard.n--;
    buf_puts(&g_tool.heard, data);
    buf_puts(&g_tool.heard, str_n("\n\0", 2));
}

/**
 * WebSocket callback: the connection is gone.
 * @param ud (void*)
 * @param code (int)
 * @param reason (Str)
 * @param clean (bool)
 * @return (void)
 */
static void on_close(void* ud, int code, Str reason, bool clean) { g_tool.closed = true; }

/**
 * WebSocket callback for an error, which on_close follows.
 * @param ud (void*)
 * @return (void)
 */
static void on_error(void* ud) {}

/**
 * Let the network run for a moment.
 * @return (void)
 */
static void turn(void) {
    net_poll(g_tool.net);
    host_sleep(2);
}

/**
 * Connect to the browser at the address that it has written into its log.
 * @return (void)
 */
void tool_connect(void) {
    static const WsCallbacks calls = {NULL, on_open, on_message, on_close, on_error};
    const f64 end                  = now_ms() + WAIT_MS;
    const char *log = text("~dir~/log"), *mark = "DevTools listening on ";
    Buf b    = {0};
    char* at = NULL;
    tool_leave();
    while (!at) {
        b.n = 0;
        file_read(log, &b);
        buf_putc(&b, 0);
        for (char* p = b.p; (p = strstr(p, mark)) && strchr(p, '\n');)
            at = p += strlen(mark);
        if (now_ms() > end)
            fail("the browser gives no address for tools");
        host_sleep(5);
    }
    *strchr(at, '\n') = 0;
    g_tool.net        = net_new(&(NetConfig){0});
    g_tool.ws         = ws_connect(g_tool.net, str_c(at), NULL, 0, S(""), &calls);
    buf_free(&b);
    while (!g_tool.open && !g_tool.closed && now_ms() < end)
        turn();
    if (!g_tool.open)
        fail("the browser does not let a tool in");
}

/**
 * Close the connection, if there is one.
 * @return (void)
 */
void tool_leave(void) {
    if (g_tool.ws)
        ws_free(g_tool.ws);
    if (g_tool.net)
        net_free(g_tool.net);
    buf_free(&g_tool.heard);
    buf_free(&g_tool.answer);
    memset(&g_tool, 0, sizeof g_tool);
}

/**
 * Forget what was heard so far.
 * @return (void)
 */
void tool_forget(void) { g_tool.heard.n = 0; }

/**
 * Find a line with a text in it among what was heard, and keep it as the answer.
 * @param part (const char*)
 * @return (const char*) the line, or NULL
 */
static const char* find(const char* part) {
    if (!g_tool.heard.n)
        return NULL;
    const char* at = strstr(g_tool.heard.p, part);
    if (!at)
        return NULL;
    const char *from = at, *to = strchr(at, '\n');
    while (from > g_tool.heard.p && from[-1] != '\n')
        from--;
    g_tool.answer.n = 0;
    buf_put(&g_tool.answer, from, (size_t)(to - from));
    buf_putc(&g_tool.answer, 0);
    return g_tool.answer.p;
}

/**
 * Tell whether something was heard.
 * @param part (const char*)
 * @return (bool)
 */
bool tool_has_heard(const char* part) {
    turn();
    return find(part) != NULL;
}

/**
 * Wait until a message with a text in it has come.
 * @param part (const char*)
 * @return (const char*) all of it; valid until the next call
 */
const char* tool_heard(const char* part) {
    for (const f64 end = now_ms() + WAIT_MS; now_ms() < end && !g_tool.closed; turn())
        if (find(part))
            return g_tool.answer.p;
    fail("%s: the browser never said %s", g_tool.closed ? "cut off" : "in vain", part);
}

/**
 * Send a message.
 * @param session (const char*)
 * @param method (const char*)
 * @param params (const char*)
 * @param ap (va_list)
 * @return (int) its number
 */
static int send_it(const char* session, const char* method, const char* params, va_list ap) {
    Buf b = {0};
    va_list again;
    va_copy(again, ap);
    const int n = vsnprintf(NULL, 0, params, ap);
    char* p     = xcalloc((size_t)n + 1, 1);
    vsnprintf(p, (size_t)n + 1, params, again);
    va_end(again);
    for (char* q = p; *q; q++)
        *q = *q == '\'' ? '"' : *q;
    buf_printf(&b, "{\"id\":%d,\"method\":\"%s\",\"params\":%s", ++g_tool.last, method,
               text("%s", p));
    if (*session)
        buf_printf(&b, ",\"sessionId\":\"%s\"", session);
    buf_putc(&b, '}');
    ws_send(g_tool.ws, buf_str(&b), false);
    buf_free(&b);
    free(p);
    return g_tool.last;
}

/**
 * Send a message without waiting for the answer.
 * @param session (const char*) "": to the browser
 * @param method (const char*)
 * @param params (const char*) JSON with ' for "
 * @return (int) its number
 */
int tool_send(const char* session, const char* method, const char* params, ...) {
    va_list ap;
    va_start(ap, params);
    const int n = send_it(session, method, params, ap);
    va_end(ap);
    return n;
}

/**
 * Wait for an answer.
 * @param number (int)
 * @return (const char*) all of it
 */
const char* tool_answer(int number) { return tool_heard(text("{\"id\":%d,", number)); }

/**
 * Send a message and wait for its answer.
 * @param session (const char*) "": to the browser
 * @param method (const char*)
 * @param params (const char*) JSON with ' for "
 * @return (const char*) all of it
 */
const char* tool_ask(const char* session, const char* method, const char* params, ...) {
    va_list ap;
    va_start(ap, params);
    const int n = send_it(session, method, params, ap);
    va_end(ap);
    return tool_answer(n);
}

/**
 * Return a copy of the first text of a name in a message.
 * @param message (const char*)
 * @param key (const char*)
 * @return (const char*) lives until the case ends
 */
const char* tool_text(const char* message, const char* key) {
    const char* mark = text("\"%s\":\"", key);
    const char* at   = strstr(message, mark);
    if (!at)
        fail("no %s in %.300s", key, message);
    at += strlen(mark);
    return text("%.*s", (int)strcspn(at, "\""), at);
}
