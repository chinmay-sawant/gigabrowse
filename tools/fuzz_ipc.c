#include "fuzz.h"
#if __has_include("ipc.h") && !defined(_WIN32)
#include "../src/sandbox/internal.h"
#include "net.h"

typedef struct Head {
    u32 length, id, serial, has_handle;
    u64 name;
} Head;

/**
 * Look at a message as its receiver does: it has to read the same when it is sent on.
 * @param got (const IpcIncoming*)
 * @return (void)
 */
static void look_at(const IpcIncoming* got) {
    _Alignas(16) u8 body[IPC_BODY_MAX];
    Buf b = {0}, again = {0};
    bool handles = false;
    for (int i = 0; i < got->type->nfields; i++)
        handles |= got->type->fields[i].type == IPC_SHARED;
    if (!handles) {
        ipc_encode(got->type, got->body, &b);
        if (!ipc_decode(got->type, buf_str(&b), IPC_NO_HANDLE, body))
            panic("%s cannot be sent on", got->type->name);
        ipc_encode(got->type, body, &again);
        if (!str_eq(buf_str(&b), buf_str(&again)))
            panic("%s reads differently", got->type->name);
    }
    buf_free(&b);
    buf_free(&again);
}

/**
 * Ask the broker as a renderer of one site; what it allows has to be what that site may do.
 * @param got (const IpcIncoming*)
 * @return (void)
 */
static void ask_broker(const IpcIncoming* got) {
    const SbIdentity who = {.site       = S("https://a.test"),
                            .top_site   = S("https://b.test"),
                            .user_acted = got->serial & 1};
    const SbVerdict v    = broker_check(&who, got);
    if (v != SB_ALLOW)
        return;
    Buf site = {0};
    Str of   = got->id == RM_COOKIES_GET   ? ((const RmUrl*)got->body)->url
               : got->id == RM_COOKIES_SET ? ((const RmCookie*)got->body)->url
               : got->id == RM_STORE_GET || got->id == RM_STORE_SET
                   ? ((const RmStore*)got->body)->origin
                   : S("https://x.a.test/");
    if (!sandbox_site(of, &site) || !str_eq(buf_str(&site), who.site))
        panic("the broker lets a renderer of a.test at " STR_FMT, STR_ARG(of));
    buf_free(&site);
}

/**
 * Turn an input into frames with sound heads: a byte for the message, two for the length.
 * @param in (Str)
 * @param out (Buf*)
 * @return (void)
 */
static void frames_of(Str in, Buf* out) {
    while (in.n > 3) {
        Head h   = {.id = fuzz_byte(&in)};
        size_t n = fuzz_byte(&in);
        n        = MIN(n | (size_t)fuzz_byte(&in) << 8, in.n);
        h.length = (u32)n;
        h.serial = h.id >> 5;
        h.id &= 31;
        buf_put(out, &h, sizeof h);
        buf_puts(out, str_sub(in, 0, n));
        in = str_sub(in, n, in.n);
    }
}

/**
 * Send bytes through a channel and read them on its other side.
 * @param in (Str) a byte for side, protocol and whether the heads are part of it, then the bytes
 * @return (void)
 */
static void run_ipc(Str in) {
    const IpcProtocol* const all[] = {&renderer_protocol, &renderer_protocol, &decoder_protocol,
                                      &sandbox_control_protocol};
    const u8 how                   = fuzz_byte(&in);
    const IpcProtocol* proto       = all[how >> 1 & 3];
    IpcHandle ends[2];
    Buf b = {0};
    if (!ipc_pair(ends))
        panic("no channel");
    if (how & 8)
        buf_puts(&b, in);
    else
        frames_of(in, &b);
    IpcChannel* c = ipc_open(ends[0], how & 1 ? IPC_CHILD : IPC_BROKER, proto);
    size_t at     = 0;
    IpcResult r   = IPC_NOTHING;
    while (at < b.n && (r == IPC_NOTHING || r == IPC_GOT)) {
        ssize_t n = write((int)ends[1], b.p + at, MIN(b.n - at, 1 + (size_t)(how >> 4) * 97));
        if (n <= 0)
            break;
        at += (size_t)n;
        IpcIncoming got;
        while ((r = ipc_recv(c, &got, 0)) == IPC_GOT) {
            look_at(&got);
            if (proto == &renderer_protocol && !(how & 1))
                ask_broker(&got);
        }
    }
    if (r == IPC_BROKEN && !*ipc_why(c))
        panic("a broken channel without a reason");
    close((int)ends[1]);
    ipc_free(c);
    buf_free(&b);
}

/**
 * Ask whether a response may enter a renderer of another site.
 * @param in (Str) a line for the type, one with an address, then the first bytes
 * @return (void)
 */
static void run_broker(Str in) {
    const SbIdentity who = {.site = S("https://a.test"), .top_site = S("https://a.test")};
    Str type = fuzz_line(&in), at = fuzz_line(&in);
    NetResponse r = {.type = RESP_OPAQUE};
    if (url_parse(at, NULL, &r.raw_url)) {
        headers_add(&r.raw_headers, S("content-type"), type);
        headers_add(&r.raw_headers, S("x-content-type-options"), S("nosniff"));
        Buf site    = {0};
        bool own    = sandbox_site(at, &site) && str_eq(buf_str(&site), who.site);
        bool enters = broker_response_allowed(&who, &r, in);
        if (own && !enters)
            panic("a response of the site itself is kept away: " STR_FMT, STR_ARG(at));
        buf_free(&site);
        headers_free(&r.raw_headers);
        url_free(&r.raw_url);
    }
}

static const Str broker_seeds[] = {
    S("image/png\nhttps://b.test/x.png\n\x89PNG"),
    S("text/html; charset=utf-8\nhttps://c.a.test/\n<!doctype html>"),
    S("application/json\nhttp://b.test:81/\n)]}'\n{\"a\":1}")};

/**
 * Make one frame of each message, from the renderer and to it.
 * @param give (void (*)(Str seed))
 * @return (void)
 */
static void ipc_seeds(void (*give)(Str seed)) {
    const Str at             = S("https://x.a.test/y");
    const RmFetch fetch      = {.url     = at,
                                .origin  = S("https://a.test"),
                                .method  = S("POST"),
                                .headers = S("accept: x\nx-y: z\n"),
                                .dest    = S("image"),
                                .mode    = MODE_CORS,
                                .body    = S("body")};
    const RmUrl url          = {at};
    const RmCookie cookie    = {at, S("a=b; path=/")};
    const RmStore store      = {S("https://a.test"), S("key"), S("value")};
    const RmDownload load    = {at, S("a.txt")};
    const RmPostMessage post = {7, S("https://a.test"), S("*"), S("data")};
    const RmText text        = {S("text")};
    const RmFrame frame      = {1, 100, 80, 10, 10, 50, 40};
    const RmAnswer answer    = {
           .ok = true, .status = 200, .data = S("x"), .large = {IPC_NO_HANDLE, 0}};
    const void* const all[] = {
        [RM_FETCH] = &fetch,     [RM_COOKIES_GET] = &url,   [RM_COOKIES_SET] = &cookie,
        [RM_STORE_GET] = &store, [RM_STORE_SET] = &store,   [RM_NAVIGATE] = &url,
        [RM_DOWNLOAD] = &load,   [RM_POST_MESSAGE] = &post, [RM_CLIPBOARD_WRITE] = &text,
        [RM_FRAME] = &frame,     [RM_TITLE] = &text,        [RM_ANSWER] = &answer};
    for (u32 id = 0; id < RM_COUNT; id++) {
        Buf b = {0}, body = {0};
        ipc_encode(&renderer_protocol.messages[id], all[id], &body);
        buf_putc(&b, (char)(0xF0 | (id == RM_ANSWER)));
        buf_putc(&b, (char)(id | 32));
        buf_putc(&b, (char)(body.n & 255));
        buf_putc(&b, (char)(body.n >> 8));
        buf_puts(&b, buf_str(&body));
        give(buf_str(&b));
        buf_free(&b);
        buf_free(&body);
    }
}

const FuzzTarget fuzz_targets[] = {
    {"ipc", run_ipc, NULL, 0, ipc_seeds},
    {"broker", run_broker, broker_seeds, ARRAY_LEN(broker_seeds), NULL},
    {0}};
#else
const FuzzTarget fuzz_targets[] = {{0}};
#endif
