#include "../../src/shell/dev.h"
#include "../test.h"
#include "os.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>

static int port;
static char secret[33];

/**
 * Connect to the socket.
 * @return (int) a socket
 */
static int dial(void) {
    const OsAddr a = {.ip = {127, 0, 0, 1}, .port = (u16)port};
    int error      = 0;
    const int s    = os_connect(&a, &error);
    char none;
    if (s < 0 || !os_sock_wait(s, true, 3000))
        return -1;
    if (os_recv(s, &none, 0) < 0 && os_net_error() != EAGAIN) {
        os_sock_close(s);
        return -1;
    }
    return s;
}

/**
 * Send all of a text.
 * @param s (int)
 * @param t (Str)
 * @return (bool)
 */
static bool say(int s, Str t) {
    for (size_t at = 0; at < t.n;) {
        const ptrdiff_t n = os_send(s, t.p + at, t.n - at);
        if (n > 0)
            at += (size_t)n;
        else if (os_net_error() != EAGAIN || !os_sock_wait(s, true, 3000))
            return false;
    }
    return true;
}

/**
 * Read what comes in while the browser handles messages, until it has a text in it.
 * @param fd (int)
 * @param part (Str) empty: until the other side closes
 * @param out (Buf*)
 * @return (bool) false: it did not come within three seconds
 */
static bool wait_for(int fd, Str part, Buf* out) {
    const f64 end = now_ms() + 3000;
    while (now_ms() < end) {
        char b[4096];
        dev_serve_pump();
        if (part.n && str_find(buf_str(out), part) >= 0)
            return true;
        if (!os_sock_wait(fd, false, 10))
            continue;
        const ptrdiff_t n = os_recv(fd, b, sizeof b);
        if (n <= 0)
            return !part.n;
        buf_put(out, b, (size_t)n);
    }
    return false;
}

/**
 * Send a request and check the status of the answer.
 * @param path (const char*) %s: the secret
 * @param more (const char*) headers
 * @param want (const char*)
 * @return (void)
 */
static void request(const char* path, const char* more, const char* want) {
    Buf b = {0}, got = {0};
    char full[200];
    const int fd = dial();
    snprintf(full, sizeof full, path, secret);
    buf_printf(&b, "GET %s HTTP/1.1\r\n%s\r\n", full, more);
    CHECK(say(fd, buf_str(&b)));
    CHECK(wait_for(fd, S("\r\n\r\n"), &got));
    if (!str_starts(str_sub(buf_str(&got), 9, got.n), str_c(want)))
        fprintf(stderr, "%s\n%s-> %.60s, not %s\n", path, more, got.n ? got.p : "", want);
    CHECK(str_starts(str_sub(buf_str(&got), 9, got.n), str_c(want)));
    os_sock_close(fd);
    buf_free(&b);
    buf_free(&got);
}

/**
 * Append a masked frame.
 * @param b (Buf*)
 * @param first (int) FIN and opcode
 * @param s (Str) less than 126 bytes
 * @return (void)
 */
static void frame(Buf* b, int first, Str s) {
    static const char mask[4] = {1, 2, 3, 4};
    buf_putc(b, (char)first);
    buf_putc(b, (char)(0x80 | s.n));
    buf_puts(b, (Str){mask, 4});
    for (size_t i = 0; i < s.n; i++)
        buf_putc(b, (char)(s.p[i] ^ mask[i & 3]));
}

#define HELLO                                                                                      \
    "GET /devtools/browser/%s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nUpgrade: websocket\r\n"            \
    "Connection: Upgrade\r\nSec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"                       \
    "Sec-WebSocket-Version: 13\r\n\r\n"

/**
 * Open a WebSocket as a tool does.
 * @param got (Buf*) what came in after that
 * @return (int)
 */
static int shake(Buf* got) {
    Buf b        = {0};
    const int fd = dial();
    buf_printf(&b, HELLO, secret, port);
    CHECK(say(fd, buf_str(&b)));
    CHECK(wait_for(fd, S("s3pPLMBiTxaQ9kYGzzhZRbK+xOo="), got));
    buf_free(&b);
    return fd;
}

/**
 * Who may come in and who may not.
 * @return (void)
 */
static void door(void) {
#define WS "Upgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: AAAA\r\n"
    static const char ws[] = "/devtools/browser/%s";
    request("/%s/json/version", "Host: 127.0.0.1\r\n", "200");
    request("/%s/json/list", "Host: localhost:1\r\n", "200");
    request("/json/version", "Host: 127.0.0.1\r\n", "403");
    request("/json/list", "Host: 127.0.0.1\r\n", "403");
    request("/%s/json/version", "Host: evil.example\r\n", "403");
    request("/%s/json/version", "", "403");
    request("/%s/json/version", "Host: 127.0.0.1\r\nOrigin: https://a.example\r\n", "403");
    request(ws, "Host: 127.0.0.1\r\nOrigin: http://127.0.0.1\r\n" WS, "403");
    request(ws, "Host: 127.0.0.1\r\nOrigin: null\r\n" WS, "403");
    request(ws, "Host: 127.0.0.1\r\n", "400");
    request("/devtools/browser/00000000000000000000000000000000", "Host: 127.0.0.1\r\n" WS, "403");
    request("/devtools/browser/", "Host: 127.0.0.1\r\n" WS, "403");
    request("/%s", "Host: 127.0.0.1\r\n", "403");
    request(ws, "Host: 127.0.0.1\r\nOrigin: devtools://devtools\r\n" WS, "101");
}

/**
 * Messages in one frame and in several, a ping, and a close.
 * @return (void)
 */
static void talk(void) {
    Buf got = {0}, b = {0};
    const int fd = shake(&got);
    frame(&b, 0x81, S("{\"id\":1,\"method\":\"Browser.getVersion\"}"));
    frame(&b, 0x01, S("{\"id\":2,\"method\":"));
    frame(&b, 0x89, S("hey"));
    frame(&b, 0x80, S("\"Target.getTargets\"}"));
    for (size_t i = 0; i < b.n; i++)
        CHECK(say(fd, (Str){b.p + i, 1}));
    CHECK(wait_for(fd, S("\"protocolVersion\""), &got));
    CHECK(wait_for(fd, S("\x8a\x03hey"), &got));
    CHECK(wait_for(fd, S("\"targetInfos\""), &got));
    CHECK(dev.clients.n == 1);
    b.n = 0;
    frame(&b, 0x88, S("\x03\xe8"));
    CHECK(say(fd, buf_str(&b)));
    CHECK(wait_for(fd, S(""), &got));
    for (int i = 0; i < 100 && dev.clients.n; i++) {
        os_sleep(10);
        dev_serve_pump();
    }
    CHECK(!dev.clients.n);
    os_sock_close(fd);
    buf_free(&got);
    buf_free(&b);
}

/**
 * Throw random bytes at the socket, before and after the handshake.
 * @return (void)
 */
static void fuzz(void) {
    const f64 end = now_ms() + 5000;
    srand(5);
    while (now_ms() < end) {
        Buf got = {0}, b = {0};
        os_sleep(2);
        const int fd    = dial();
        const bool open = rand() % 2 && fd >= 0;
        if (open) {
            buf_printf(&b, HELLO, secret, port);
            CHECK(say(fd, buf_str(&b)));
            b.n = 0;
        }
        for (int i = rand() % 200; i > 0; i--)
            if (open && rand() % 8 == 0)
                frame(&b, rand() % 256, S("{\"id\":3,\"method\":\"DOM.enable\"}"));
            else
                buf_putc(&b, (char)rand());
        if (!say(fd, buf_str(&b))) {
        }
        dev_serve_pump();
        os_sock_close(fd);
        buf_free(&got);
        buf_free(&b);
    }
    request("/%s/json/version", "Host: 127.0.0.1\r\n", "200");
}

/**
 * Test the socket.
 * @return (int)
 */
int main(void) {
    bool busy;
    CHECK(app_init(NULL, true, &busy));
    app_open_initial(NULL, 0);
    Buf a = {0};
    CHECK(!dev_address(&a));
    CHECK(dev_serve(0) && dev_address(&a));
    buf_putc(&a, 0);
    CHECK(sscanf(a.p, "ws://127.0.0.1:%d/devtools/browser/%32s", &port, secret) == 2);
    CHECK(strlen(secret) == 32);
    door();
    talk();
    fuzz();
    dev_serve_stop();
    CHECK(dial() < 0);
    a.n = 0;
    CHECK(dev_serve(0) && dev_address(&a));
    CHECK(str_find(buf_str(&a), str_c(secret)) < 0);
    app_free();
    buf_free(&a);
    TEST_DONE();
}
