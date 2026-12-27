#include "base.h"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <sys/socket.h>
#include <unistd.h>

enum { MAX_BODY = 1 << 20 };

static const char page[] =
    "<!doctype html><meta charset=utf-8><title>call</title><style>:root{color-scheme:light dark}"
    "body{font:15px system-ui;margin:24px}video{width:46%;aspect-ratio:16/9;background:#888;border-"
    "radius:10px;margin-right:2%}pre{white-space:pre-wrap}</style><button id=go>Call</button>"
    "<p><video id=mine autoplay muted playsinline></video><video id=other autoplay playsinline>"
    "</video><pre id=out></pre><script>"
    "const q = new URLSearchParams(location.search), me = q.has('b') ? 'b' : 'a', to = me == 'a' ? "
    "'b' : 'a'; const say = t => { out.textContent = t; fetch('/log?' + me, {method: 'POST', body: "
    "t}) }; const put = m => fetch('/put?' + to, {method: 'POST', body: JSON.stringify(m)});"
    "let pc, got = 0, sent = 0; async function main() { while (await (await fetch('/hi?' + "
    "me)).text() != 'yes') await new Promise(r => setTimeout(r, 200)); pc = new "
    "RTCPeerConnection(); let making = false; pc.onicecandidate = e => put({c: e.candidate}); "
    "pc.ontrack = e => other.srcObject = "
    "e.streams[0] || new MediaStream([e.track]); const ch = pc.createDataChannel('chat', "
    "{negotiated: true, id: 0}); ch.onmessage = e => got += e.data.length || e.data.byteLength; "
    "pc.onnegotiationneeded = async () => { try { making = true; await pc.setLocalDescription(); "
    "put({d: pc.localDescription}) } finally { making = false } }; if (!q.has('quiet') && "
    "!q.has('data')) { const m = navigator.mediaDevices, s = await (q.has('share') ? "
    "m.getDisplayMedia({video: true, preferCurrentTab: q.has('self')}) : m.getUserMedia({audio: "
    "true, video: {width: 1280, height: 720}})); mine.srcObject = s; for (const t of "
    "s.getTracks()) "
    "pc.addTrack(t, s) } if (q.has('phone')) { const t = pc.getTransceivers().find(t => "
    "t.sender.track.kind == 'audio'); "
    "t.setCodecPreferences(RTCRtpSender.getCapabilities('audio').codecs.filter(c => "
    "c.mimeType.includes(q.get('phone')) || c.mimeType.includes('telephone'))); setInterval(() => "
    "{ if (t.sender.dtmf.canInsertDTMF) t.sender.dtmf.insertDTMF('1#') }, 1500) } setInterval(() "
    "=> { if (ch.readyState == 'open' && ch.bufferedAmount < "
    "1e6) { ch.send(new Uint8Array(50000)); sent += 50000 } }, 100); setInterval(async () => { "
    "const s = [...(await pc.getStats()).values()], f = (t, k) => s.find(x => x.type == t && "
    "x.kind "
    "== k) || {}; const vi = f('inbound-rtp', 'video'), ai = f('inbound-rtp', 'audio'), vo = "
    "f('outbound-rtp', 'video'), p = s.find(x => x.type == 'candidate-pair' && x.nominated) || {}; "
    "say([pc.connectionState, 'video in ' + vi.framesDecoded + ' of ' + vi.frameWidth + 'x' + "
    "vi.frameHeight + ' lost ' + vi.packetsLost, 'out ' + vo.framesEncoded + ' of ' + "
    "vo.frameWidth + 'x' + vo.frameHeight + ' rate ' + Math.round((p.availableOutgoingBitrate || "
    "0) / 1000), 'audio in ' + ai.packetsReceived + ' lost ' + ai.packetsLost + ' level ' + "
    "(pc.getReceivers().filter(r => r.track.kind == 'audio').flatMap(r => "
    "r.getSynchronizationSources())[0] || {}).audioLevel, 'data ' + got + ' of ' + sent, 'shows ' "
    "+ "
    "other.videoWidth + 'x' + other.videoHeight + ' ' + (other.paused ? 'paused' : "
    "'playing'), ...s.filter(x => x.type == 'codec').map(x => x.mimeType)].join(', ')) }, 1000); "
    "for (;;) { let l = []; try { l = await (await "
    "fetch('/take?' "
    "+ me)).json() } catch (e) {} for (const m of l) try { if (m.d) { if (m.d.type == 'offer' && "
    "(making || pc.signalingState != 'stable') && me == 'a') continue; await "
    "pc.setRemoteDescription(m.d); if (m.d.type == 'offer') { await pc.setLocalDescription(); "
    "put({d: pc.localDescription}) } } else if (m.c) await pc.addIceCandidate(m.c) } catch (e) { "
    "say('error ' + e.name + ' ' + e.message) } await new Promise(r => setTimeout(r, 50)) } } "
    "go.onclick = () => { go.remove(); main().catch(e => say('error ' + e.name + ' ' + e.message)) "
    "}; if (q.has('now')) go.click()</script>";

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static Buf box[2];
static f64 here[2];

/**
 * Tell a side whether the other one is there as well. A side that comes anew ends the call before.
 * @param b (bool) it is b that asks
 * @return (Str)
 */
static Str greet(bool b) {
    const f64 now = now_ms(), was = here[b];
    here[b] = now;
    if (now - was > 2000)
        box[0].n = box[1].n = 0;
    return now - here[!b] < 2000 ? S("yes") : S("no");
}

/**
 * Answer a request.
 * @param fd (int)
 * @param type (const char*)
 * @param body (Str)
 * @return (void)
 */
static void answer(int fd, const char* type, Str body) {
    Buf b = {0};
    buf_printf(&b,
               "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: %zu\r\nCache-Control: "
               "no-store\r\nConnection: close\r\n\r\n",
               type, body.n);
    buf_puts(&b, body);
    for (size_t at = 0; at < b.n;) {
        const ssize_t n = write(fd, b.p + at, b.n - at);
        if (n <= 0)
            break;
        at += (size_t)n;
    }
    buf_free(&b);
}

/**
 * Read a whole request.
 * @param fd (int)
 * @param b (Buf*)
 * @return (size_t) where its body starts; 0 when it is damaged
 */
static size_t read_request(int fd, Buf* b) {
    char part[16384];
    size_t body = 0, want = 0;
    while (!body || b->n < body + want) {
        const ssize_t n = read(fd, part, sizeof part);
        if (n <= 0 || b->n > MAX_BODY)
            return 0;
        buf_put(b, part, (size_t)n);
        const ptrdiff_t end = str_find(buf_str(b), S("\r\n\r\n"));
        if (body || end < 0)
            continue;
        body = (size_t)end + 4;
        for (size_t i = 0; i + 16 < body; i++)
            if (str_ieq(str_n(b->p + i, 16), S("\ncontent-length:")))
                want = strtoul(b->p + i + 16, NULL, 10);
    }
    return body;
}

/**
 * Serve one connection.
 * @param arg (void*) the socket
 * @return (void*)
 */
static void* serve(void* arg) {
    const int fd      = (int)(intptr_t)arg;
    Buf b             = {0};
    const size_t from = read_request(fd, &b);
    const Str all = buf_str(&b), body = from ? str_sub(all, from, all.n) : S("");
    const ptrdiff_t ask = str_find_ch(all, '?');
    Buf* const mine     = &box[ask > 0 && all.p[ask + 1] == 'b'];
    pthread_mutex_lock(&lock);
    if (str_starts(all, S("POST /put"))) {
        buf_puts(mine, mine->n ? S(",") : S(""));
        buf_puts(mine, body);
        answer(fd, "text/plain", S(""));
    } else if (str_starts(all, S("GET /take"))) {
        Buf list = {0};
        buf_printf(&list, "[" STR_FMT "]", STR_ARG(buf_str(mine)));
        mine->n = 0;
        answer(fd, "application/json", buf_str(&list));
        buf_free(&list);
    } else if (str_starts(all, S("GET /hi"))) {
        answer(fd, "text/plain", greet(mine == &box[1]));
    } else if (str_starts(all, S("POST /log"))) {
        printf("%c: " STR_FMT "\n", all.p[ask + 1], STR_ARG(body));
        fflush(stdout);
        answer(fd, "text/plain", S(""));
    } else if (from)
        answer(fd, "text/html", str_c(page));
    pthread_mutex_unlock(&lock);
    close(fd);
    buf_free(&b);
    return NULL;
}

/**
 * Serve until it is stopped.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    struct sockaddr_in at = {.sin_family = AF_INET,
                             .sin_port   = htons((u16)(argc > 1 ? atoi(argv[1]) : 0)),
                             .sin_addr   = {htonl(INADDR_LOOPBACK)}};
    socklen_t n           = sizeof at;
    const int fd = socket(AF_INET, SOCK_STREAM, 0), on = 1;
    signal(SIGPIPE, SIG_IGN);
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    if (bind(fd, (struct sockaddr*)&at, sizeof at) || listen(fd, 64) ||
        getsockname(fd, (struct sockaddr*)&at, &n)) {
        perror("callserve");
        return 1;
    }
    printf("http://127.0.0.1:%d/?a and /?b\n", ntohs(at.sin_port));
    fflush(stdout);
    for (;;) {
        const int c = accept(fd, NULL, NULL);
        pthread_t t;
        if (c >= 0 && !pthread_create(&t, NULL, serve, (void*)(intptr_t)c))
            pthread_detach(t);
        else if (c >= 0)
            close(c);
    }
}
