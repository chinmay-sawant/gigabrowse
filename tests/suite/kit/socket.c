#include "server.h"
#include <openssl/evp.h>

/**
 * Send a frame, not masked, as servers do.
 * @param l (Line*)
 * @param op (int)
 * @param s (Str)
 * @return (bool)
 */
static bool put_frame(Line* l, int op, Str s) {
    Buf b = {0};
    buf_putc(&b, (char)(0x80 | op));
    if (s.n < 126)
        buf_putc(&b, (char)s.n);
    else if (s.n < 65536) {
        buf_putc(&b, 126);
        buf_putc(&b, (char)(s.n >> 8));
        buf_putc(&b, (char)s.n);
    } else {
        buf_putc(&b, 127);
        for (int i = 56; i >= 0; i -= 8)
            buf_putc(&b, (char)((u64)s.n >> i));
    }
    buf_puts(&b, s);
    bool ok = line_write(l, buf_str(&b));
    buf_free(&b);
    return ok;
}

/**
 * Read a frame and undo its mask.
 * @param l (Line*)
 * @param fin (bool*)
 * @param out (Buf*) gets the payload
 * @return (int) the opcode, or -1 at the end
 */
static int take_message(Line* l, bool* fin, Buf* out) {
    u8 h[2], more[8], mask[4];
    if (!line_exact(l, h, 2))
        return -1;
    u64 n     = h[1] & 127;
    int extra = n == 126 ? 2 : n == 127 ? 8 : 0;
    if (extra && !line_exact(l, more, (size_t)extra))
        return -1;
    if (extra)
        n = 0;
    for (int i = 0; i < extra; i++)
        n = n << 8 | more[i];
    if (n > 64u << 20 || !(h[1] & 128) || !line_exact(l, mask, 4))
        return -1;
    buf_reserve(out, n + 1);
    if (!line_exact(l, out->p, n))
        return -1;
    for (size_t i = 0; i < n; i++)
        out->p[i] ^= (char)mask[i & 3];
    out->n = n;
    *fin   = h[0] & 128;
    return h[0] & 15;
}

/**
 * Accept the handshake, choosing the first protocol offered.
 * @param l (Line*)
 * @param x (const Exchange*)
 * @return (bool)
 */
static bool shake_hands(Line* l, const Exchange* x) {
    u8 digest[EVP_MAX_MD_SIZE], in_text[64];
    unsigned n = 0;
    Buf b      = {0};
    Str wanted = headers_get(&x->in, S("sec-websocket-protocol"));
    buf_printf(&b, STR_FMT "258EAFA5-E914-47DA-95CA-C5AB0DC85B11",
               STR_ARG(headers_get(&x->in, S("sec-websocket-key"))));
    EVP_Digest(b.p, b.n, digest, &n, EVP_sha1(), NULL);
    EVP_EncodeBlock(in_text, digest, (int)n);
    b.n = 0;
    buf_printf(&b,
               "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
               "Sec-WebSocket-Accept: %s\r\n",
               in_text);
    ptrdiff_t comma = str_find_ch(wanted, ',');
    if (wanted.n)
        buf_printf(&b, "Sec-WebSocket-Protocol: " STR_FMT "\r\n",
                   STR_ARG(str_sub(wanted, 0, comma < 0 ? wanted.n : (size_t)comma)));
    buf_puts(&b, S("\r\n"));
    bool ok = line_write(l, buf_str(&b));
    buf_free(&b);
    return ok;
}

/**
 * Serve a WebSocket as its path says until it ends.
 * @param l (Line*)
 * @param x (const Exchange*)
 * @return (void)
 */
void serve_web_socket(Line* l, const Exchange* x) {
    if (!strcmp(x->path, "/ws/refuse")) {
        line_write(l, S("HTTP/1.1 403 No\r\nContent-Length: 0\r\n\r\n"));
        return;
    }
    if (!shake_hands(l, x))
        return;
    Buf in = {0};
    if (!strcmp(x->path, "/ws/close"))
        put_frame(l, 8,
                  S("\x0f\xa0"
                    "enough"));
    else if (!strcmp(x->path, "/ws/drop"))
        return;
    else if (!strcmp(x->path, "/ws/big")) {
        for (int i = 0; i < 1 << 20; i++)
            buf_putc(&in, (char)('a' + i % 26));
        put_frame(l, 1, buf_str(&in));
    } else if (!strcmp(x->path, "/ws/binary"))
        put_frame(l, 2, S("\0\1\2\377"));
    else if (!strcmp(x->path, "/ws/bad"))
        put_frame(l, 1, S("\377\376"));
    bool fin;
    for (int op; (op = take_message(l, &fin, &in)) >= 0;) {
        if (op == 9)
            put_frame(l, 10, buf_str(&in));
        else if (op == 1 || op == 2)
            put_frame(l, op, buf_str(&in));
        if (op == 8) {
            put_frame(l, 8, buf_str(&in));
            break;
        }
    }
    buf_free(&in);
}
