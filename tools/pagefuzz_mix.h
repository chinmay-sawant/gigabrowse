#ifndef PAGEFUZZ_MIX_H
#define PAGEFUZZ_MIX_H
#include "authn.h"
#include "livemedia.h"
#include "../tests/media/make.h"
#include "../tests/media/standin.h"
#include "../tests/pdfread/make_pdf.h"
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sys/socket.h>

static const char mix_prelude[] =
    "<script>{let depth = 0, total = 0, streams = [], vids = [], bufs = [], wins = [];"
    "const gen = s => () => (s = Math.imul(s ^ s >>> 15, 0x2c1b3c6d) + 0x9e3779b9 | 0, (s ^ s >>> "
    "13) >>> 0);"
    "const hosts = ['', '', 'http://localhost:' + location.port, 'http://127.0.0.1:' + "
    "location.port, 'http://b.localhost:' + location.port];"
    "const act = r => { const k = r(); return () => (k & 1 ? op : mx)(k >>> 1) };"
    "const quiet = p => { p && p.then && p.then(act(gen(total + 9)), act(gen(total + 8))); return "
    "p };"
    "const vid = r => { const l = document.querySelectorAll('video'); if (l.length && r() % 4) "
    "return l[r() % l.length]; const v = "
    "document.createElement(r() % 8 ? 'video' : 'audio'); v.muted = r() % 4 > 0; v.controls = r() "
    "% 2 == 0; v.loop = r() % 2 == 0; v.width = 200; "
    "v.style.cssText = ['', 'border-radius:9px', 'transform:rotate(9deg)', 'position:fixed;top:0', "
    "'opacity:.5', 'object-fit:cover;height:40px'][r() % 6]; "
    "(r() % 3 ? document.body : e(r())).append(v); vids.push(v); return v };"
    "const mse = (v, r) => { const m = new MediaSource, k = r(), hold = r() % 3; v.src = "
    "URL.createObjectURL(m); m.onsourceopen = async () => { "
    "const s = m.addSourceBuffer('video/mp4; codecs=\"avc1.42E01E\"'); bufs.push([m, s]); const d "
    "= await (await fetch('/frag.mp4')).arrayBuffer(); "
    "const n = d.byteLength / (1 + k % 3) | 0; s.onupdateend = act(gen(k)); "
    "s.appendBuffer(d.slice(0, n)); if (hold == 1) mx(k >>> 3); if (hold == 2) "
    "s.abort(); s.addEventListener('updateend', () => { if (n < d.byteLength) "
    "s.appendBuffer(d.slice(n)); else m.endOfStream() }, {once: true}) } };"
    "const fr = (r, path) => { const f = document.createElement(['iframe', 'iframe', 'iframe', "
    "'embed', 'object'][r() % 5]); if (r() % 4 == 0) f.sandbox = "
    "'allow-scripts' + (r() % 2 ? ' allow-same-origin' : ''); f.allow = 'camera *; geolocation *; "
    "publickey-credentials-get *; picture-in-picture *; "
    "fullscreen *; autoplay *'; f[f.localName == 'object' ? 'data' : 'src'] = hosts[r() % 5] + "
    "(path || ['/f0', '/f1', '/f2', '/f3', '/doc.pdf', '/v.mp4', "
    "'/slow', '/none', '/hop'][r() % 9]); f.onload = act(r); if (r() % 2) f.style.cssText = "
    "'width:90%;height:150px;border-radius:5px'; (r() % 3 ? "
    "document.body : e(r())).append(f); if (f.contentWindow) wins.push(f.contentWindow); return f "
    "};"
    "const hot = (r, n) => { const s = r() % 8; const f = (a, b) => { let t = 0; for (let i = 0; i "
    "< 40; i++) { if (s == 0) t += a[i % a.length] + b; else if "
    "(s == 1) t = t + (i == n ? 'x' : i * 1.5); else if (s == 2) { const o = {x: i, y: a}; t += "
    "o.x; if (i == n) o.__proto__ = {z: b} } else if (s == 3) { try "
    "{ if (i == n) mx(r() % 1000); if (i % 7 == 6) throw i } catch (x) { t += x } } else if (s == "
    "4) t += a.map(q => q + i).reduce((p, q) => p + q, 0); else if "
    "(s == 5) { const el = document.body && document.body.children[i % 3]; if (el) { el.className "
    "= 'abc'[i % 3]; t += el.offsetTop } if (i == n) op(r() % "
    "1000) } else if (s == 6) { a.push(i); if (i == n) a.length = 1; t += a[i] | 0 } else t += "
    "[...a].length + `${i}${b}`.length } return t }; for (let i = 0; i "
    "< 30; i++) f(i % 9 == 8 ? ['a', {}, , 1.5] : [1, 2, 3], i % 11 == 10 ? {valueOf: act(r)} : i) "
    "};"
    "const cred = (r, create) => { const c = new AbortController, b = new Uint8Array(16); const o "
    "= create ? {publicKey: {rp: {name: 'x'}, user: {id: b, name: "
    "'n', displayName: 'd'}, challenge: b, pubKeyCredParams: [{type: 'public-key', alg: -7}]}} : "
    "{publicKey: {challenge: b, allowCredentials: r() % 2 ? "
    "[{type: 'public-key', id: b}] : []}, mediation: r() % 3 ? 'optional' : 'conditional'}; "
    "o.signal = c.signal; quiet(navigator.credentials[create ? 'create' "
    ": 'get'](o)); if (r() % 3 == 0) c.abort(); else if (r() % 2) setTimeout(() => c.abort(), r() "
    "% 60) };"
    "window.mf = k => { const r = gen(k + 5), f = document.createElement('form'); f.innerHTML = "
    "'<input "
    "autocomplete=username><input type=password><input autocomplete=street-address><input "
    "autocomplete=postal-code><select autocomplete=country><option>DE</select><input "
    "autocomplete=cc-number><input type=file><input type=date><p draggable=true>drag me</p><a "
    "href=/f0>one</a><button>go'; (document.body || document.documentElement).prepend(f); for "
    "(const t of ['input', 'change', 'dragstart', 'dragover', 'drop', 'dragend', 'dragleave', "
    "'focusin', 'focusout', 'invalid', 'beforeinput']) f.addEventListener(t, e => { r() % 3 && "
    "e.type[0] == 'd' && t != 'dragstart' && e.preventDefault(); [() => e.target.remove(), () => "
    "f.remove(), () => mx(r()), () => { document.body.textContent = '' }, () => 0, () => 0][r() % "
    "6]() }) };"
    "window.mx = k => { if (depth > 3 || ++total > 1500) return; depth++; const r = gen(k * 7717 + "
    "3); try { switch (r() % 46) {"
    "case 0: case 1: { const v = vid(r); v.src = hosts[r() % 5] + '/v.mp4'; quiet(v.play()); break "
    "}"
    "case 2: case 3: mse(vid(r), r); break;"
    "case 4: { const b = bufs[r() % bufs.length]; if (!b) break; const [m, s] = b; switch (r() % "
    "7) { case 0: m.removeSourceBuffer(s); break; case 1: "
    "s.remove(0, r() % 3); break; case 2: s.abort(); break; case 3: m.endOfStream(['decode', "
    "'network'][r() % 2]); break; case 4: s.timestampOffset = r() % 5; "
    "break; case 5: m.duration = r() % 3; break; default: s.changeType('video/mp4; "
    "codecs=\"avc1.42E01E\"') } break }"
    "case 5: { const v = vid(r); switch (r() % 9) { case 0: v.load(); break; case 1: v.pause(); "
    "break; case 2: v.currentTime = r() % 5 / 2; break; case 3: "
    "v.removeAttribute('src'); v.load(); break; case 4: v.remove(); break; case 5: v.playbackRate "
    "= 1 + r() % 9; break; case 6: v.srcObject = streams[r() % "
    "(streams.length || 1)] || null; break; case 7: v.muted = !v.muted; break; default: "
    "quiet(v.play()) } break }"
    "case 6: { const v = vid(r); quiet(v.requestPictureInPicture()); if (r() % 3 == 0) "
    "quiet(document.exitPictureInPicture()); break }"
    "case 7: { const t = document.createElement('track'); t.kind = 'captions'; t.default = true; "
    "t.src = '/t.vtt'; t.onload = act(r); const v = vid(r); "
    "v.append(t); v.textTracks[0].oncuechange = act(r); if (r() % 4 == 0) t.remove(); break }"
    "case 8: { const v = vid(r); v.requestVideoFrameCallback && "
    "v.requestVideoFrameCallback(act(r)); const c = document.createElement('canvas'); "
    "c.getContext('2d').drawImage(v, 0, 0); quiet(createImageBitmap(v)); if (c.captureStream) "
    "streams.push(c.captureStream()); break }"
    "case 9: case 10: quiet(navigator.mediaDevices.getUserMedia({video: true, audio: r() % 3 == "
    "0})).then(s => { streams.push(s); const v = vid(r); v.srcObject "
    "= s; quiet(v.play()); if (r() % 3 == 0) s.getTracks().forEach(t => { t.onended = act(r); r() "
    "% 2 ? t.stop() : streams.push(new MediaStream([t.clone()])) "
    "}) }, () => 0); break;"
    "case 11: { const s = streams[r() % streams.length]; if (s) { const t = s.getTracks()[0]; if "
    "(t) { r() % 2 ? t.stop() : s.removeTrack(t); r() % 2 && "
    "s.addTrack(t) } } break }"
    "case 12: { const f = act(r); if (r() % 2) navigator.geolocation.getCurrentPosition(f, f, "
    "{timeout: r() % 50}); else { const w = "
    "navigator.geolocation.watchPosition(f, f); if (r() % 2) navigator.geolocation.clearWatch(w) } "
    "break }"
    "case 13: quiet(Notification.requestPermission()); { const n = new Notification('t', {body: "
    "'b', tag: r() % 2 ? 'x' : ''}); n.onclick = n.onshow = n.onclose "
    "= act(r); if (r() % 3 == 0) n.close() } break;"
    "case 14: case 15: cred(r, r() % 2); break;"
    "case 16: quiet(navigator.permissions.query({name: ['camera', 'geolocation', "
    "'notifications'][r() % 3]}).then(s => { s.onchange = act(r) })); break;"
    "case 17: addEventListener(['beforeprint', 'afterprint'][r() % 2], act(r), {once: true}); if "
    "(r() % 3 == 0) window.print(); break;"
    "case 18: matchMedia('print').addEventListener('change', act(r)); break;"
    "case 19: case 20: case 21: fr(r); break; case 22: fr(r, '/doc.pdf'); break;"
    "case 23: case 24: { const l = document.querySelectorAll('iframe,embed,object'); if (l.length) "
    "l[r() % l.length].remove(); break }"
    "case 25: { const w = wins[r() % wins.length] || parent; w.postMessage(r(), '*'); if (r() % 3 "
    "== 0) { const c = new MessageChannel; c.port1.onmessage = "
    "act(r); w.postMessage(1, '*', [c.port2]); c.port2.postMessage && c.port1.postMessage(2) } if "
    "(r() % 4 == 0) w.location = hosts[r() % 5] + '/f' + r() % 4; "
    "break }"
    "case 26: case 27: case 28: hot(r, r() % 40); break;"
    "case 29: { const f = e(r()).requestFullscreen; f && quiet(vid(r).requestFullscreen()); r() % "
    "3 || quiet(document.exitFullscreen()); break }"
    "case 30: r() % 2 ? history.pushState({a: [r()]}, '', '#' + r() % 9) : "
    "history.replaceState(null, '', '?' + r() % 9); break;"
    "case 31: { const w = open(['/f1', '/doc.pdf', 'about:blank', ''][r() % 4], ['', 'n', "
    "'_blank'][r() % 3]); if (w) { wins.push(w); r() % 3 || w.close(); try "
    "{ w.document.body.append(vid(r)) } catch (x) {} } break }"
    "case 32: { const s = document.styleSheets[r() % (document.styleSheets.length || 1)]; if (s) "
    "s.disabled = !s.disabled; break }"
    "case 33: { const d = document.createElement('div'); d.innerHTML = '<p class=a>a<span "
    "class=b>b</span></p>'.repeat(5 + r() % 9); (e(r()) || "
    "document.body).prepend(d); d.offsetHeight; d.children[2].className = 'c'; d.children[r() % "
    "5].remove(); d.offsetHeight; break }"
    "case 34: { const w = new Worker(URL.createObjectURL(new Blob(['onmessage = e => { "
    "postMessage(e.data); fetch(\"' + location.origin + '/t.vtt\").then(r => "
    "r.text()).then(postMessage) "
    "}']))); w.onmessage = act(r); w.postMessage([1]); r() % 2 && setTimeout(() => w.terminate(), "
    "r() % 30); break }"
    "case 35: { const c = new AbortController; fetch(hosts[r() % 5] + ['/slow', '/v.mp4', "
    "'/none'][r() % 3], {signal: c.signal}).then(async q => { const d = "
    "q.body.getReader(); await d.read(); act(r)(); d.cancel() }).catch(act(r)); r() % 2 && "
    "c.abort(); break }"
    "case 36: { const q = indexedDB.open('d' + r() % 2, 1 + r() % 2); q.onupgradeneeded = () => { "
    "try { q.result.createObjectStore('s') } catch (x) {} }; "
    "q.onsuccess = () => { act(r)(); const s = q.result.transaction('s', "
    "'readwrite').objectStore('s'); s.put({a: 1}, 1).onsuccess = act(r); r() % 2 && "
    "q.result.close() }; break }"
    "case 37: { const f = document.querySelector('iframe'), v = vid(r); if (f && "
    "f.contentDocument) f.contentDocument.body.append(r() % 2 ? v : e(r())); break }"
    "case 38: { const v = vid(r), a = e(r()); a.moveBefore ? a.moveBefore(v, null) : a.append(v); "
    "break }"
    "case 39: { const w = wins[r() % wins.length]; if (w) { try { w.document.open(); "
    "w.document.write('<video src=/v.mp4 autoplay muted><p>x'); r() % 2 && "
    "w.document.close() } catch (x) { w.length } } break }"
    "case 40: { const c = caches; quiet(c.open('c').then(k => k.add('/t.vtt'))); break }"
    "case 41: { const x = new XMLHttpRequest; x.onreadystatechange = act(r); x.open('GET', "
    "'/slow', r() % 30 > 0); x.send(); r() % 2 && x.abort(); break }"
    "case 42: navigator.mediaSession && navigator.mediaSession.setActionHandler('pause', act(r)); "
    "quiet(navigator.mediaDevices.enumerateDevices()); break;"
    "case 44: case 45: mf(r()); break;"
    "default: r() % 9 ? op(r()) : (location.href = ['/f0', '/doc.pdf', '/f2#a', '#a'][r() % 4]) } "
    "} catch (x) {} depth-- };"
    "addEventListener('message', ev => mx(ev.data | 0)); }</script>";

/**
 * Return the script that defines mx.
 * @return (Str)
 */
static Str mix_text(void) { return str_c(mix_prelude); }

typedef struct MixFile {
    const char *path, *type;
    Str body;
} MixFile;

static struct {
    MixFile files[12];
    int nfiles, port, listener;
    Browser* b;
    Page* tab[4];
    bool closing[4];
    u32 ticket, what, notice, spell;
    VEC(AuthnAsk) asks;
    bool camera, print;
    LiveSource* live[2];
    int pips, prints, questions, keys, cameras, fills, drops, chosen;
    Element* small;
    void* small_of;
} mix;

/**
 * Answer one request with a file, slowly for /slow, elsewhere for /hop.
 * @param arg (void*) the socket
 * @return (void*)
 */
static void* mix_answer(void* arg) {
    const int fd = (int)(intptr_t)arg;
    char in[4096], head[256];
    size_t n = 0;
    while (n < sizeof in - 1) {
        const ssize_t k = read(fd, in + n, sizeof in - 1 - n);
        if (k <= 0)
            break;
        n += (size_t)k;
        in[n] = 0;
        if (strstr(in, "\r\n\r\n"))
            break;
    }
    in[n]      = 0;
    char* path = strchr(in, ' ');
    if (path) {
        path++;
        path[strcspn(path, " ?")] = 0;
        const MixFile* f          = NULL;
        for (int i = 0; i < mix.nfiles; i++)
            if (!strcmp(path, mix.files[i].path))
                f = &mix.files[i];
        if (!strcmp(path, "/slow"))
            usleep(80000);
        int h =
            !strcmp(path, "/hop")
                ? snprintf(
                      head, sizeof head,
                      "HTTP/1.1 302 X\r\nLocation: http://127.0.0.1:%d/f1\r\nContent-Length: 0\r\n"
                      "Connection: close\r\n\r\n",
                      mix.port)
                : snprintf(head, sizeof head,
                           "HTTP/1.1 %d X\r\nContent-Type: %s\r\nContent-Length: "
                           "%zu\r\nAccess-Control-Allow-Origin: *\r\n"
                           "Connection: close\r\n\r\n",
                           f ? 200 : 404, f ? f->type : "text/plain", f ? f->body.n : 0);
        (void)!write(fd, head, (size_t)h);
        if (f && f->body.n)
            (void)!write(fd, f->body.p, f->body.n);
    }
    shutdown(fd, SHUT_WR);
    close(fd);
    return NULL;
}

/**
 * Accept connections as long as the process lives.
 * @param arg (void*)
 * @return (void*)
 */
static void* mix_accept(void* arg) {
    UNUSED(arg);
    for (;;) {
        const int c = accept(mix.listener, NULL, NULL);
        pthread_t t;
        if (c >= 0 && !pthread_create(&t, NULL, mix_answer, (void*)(intptr_t)c))
            pthread_detach(t);
    }
}

/**
 * Write a PDF file of two pages with a link and a field.
 * @param out (Buf*)
 * @return (void)
 */
static void mix_pdf(Buf* out) {
    Maker m = {0};
    put_obj(&m, 1, "<</Type/Catalog/Pages 2 0 R/AcroForm<</Fields[7 0 R]>>>>");
    put_obj(&m, 2, "<</Type/Pages/Count 2/Kids[10 0 R 11 0 R]>>");
    put_obj(&m, 5, "<</Type/Font/Subtype/Type1/BaseFont/Helvetica>>");
    put_obj(&m, 6, "<</Type/Annot/Subtype/Link/Rect[50 700 250 750]/Dest[11 0 R/XYZ 0 800 0]>>");
    put_obj(&m, 7,
            "<</Type/Annot/Subtype/Widget/FT/Tx/T(name)/V(old)/Rect[50 600 300 630]/DA(/F1 12 Tf 0 "
            "g)>>");
    put_stream(&m, 4, "", S("BT /F1 40 Tf 50 400 Td (Needle text) Tj ET"));
    for (int i = 10; i < 12; i++)
        put_obj(&m, i,
                "<</Type/Page/Parent 2 0 R/MediaBox[0 0 600 800]/Contents 4 0 "
                "R/Resources<</Font<</F1 5 0 R>>>>/Annots[6 0 R 7 0 R]>>");
    put_end(&m, "");
    *out = m.b;
}

/**
 * Offer a file.
 * @param path (const char*)
 * @param type (const char*)
 * @param b (const Buf*) kept
 * @return (void)
 */
static void mix_file(const char* path, const char* type, const Buf* b) {
    mix.files[mix.nfiles++] = (MixFile){path, type, buf_str(b)};
}

/**
 * Start the server with the page, four documents for frames and the media files.
 * @param html (Str)
 * @param seed (u32)
 * @return (void)
 */
static void mix_serve(Str html, u32 seed) {
    static const char* const paths[] = {"/f0", "/f1", "/f2", "/f3"};
    Buf b                            = {0};
    mix_file("/page", "text/html", &(Buf){.p = (char*)html.p, .n = html.n});
    for (int i = 0; i < 4; i++) {
        b = (Buf){0};
        buf_puts(&b, S("<!doctype html><style>.a{color:red}.b{float:left}</style>"));
        buf_puts(&b, str_c(prelude));
        buf_puts(&b, str_c(mix_prelude));
        buf_printf(
            &b,
            "<body><p id=a class=a>one<p class=b>two<input><video src=/v.mp4 muted autoplay "
            "controls "
            "width=100></video><script>ce();for(let i=0;i<5;i++)mx(%u+i);setTimeout(()=>{for(let "
            "i=0;i<4;i++)mx(%u+i)},%u)</script>",
            seed * 64 + i * 8, seed * 64 + i * 8 + 4096, rnd(60));
        mix_file(paths[i], "text/html", &b);
    }
    b = (Buf){0};
    make_file(&b, MAKE_MP4, 50);
    mix_file("/v.mp4", "video/mp4", &b);
    b = (Buf){0};
    make_file(&b, MAKE_FRAG, 50);
    mix_file("/frag.mp4", "video/mp4", &b);
    b = (Buf){0};
    buf_puts(&b,
             S("WEBVTT\n\n00:00.000 --> 00:00.100\nFirst\n\n00:00.100 --> 00:09.000\nSecond\n"));
    mix_file("/t.vtt", "text/vtt", &b);
    b = (Buf){0};
    mix_pdf(&b);
    mix_file("/doc.pdf", "application/pdf", &b);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t n          = sizeof a;
    mix.listener         = socket(AF_INET, SOCK_STREAM, 0);
    if (bind(mix.listener, (struct sockaddr*)&a, sizeof a) || listen(mix.listener, 64) ||
        getsockname(mix.listener, (struct sockaddr*)&a, &n))
        panic("pagefuzz: no server");
    mix.port = ntohs(a.sin_port);
    pthread_t t;
    pthread_create(&t, NULL, mix_accept, NULL);
}

/**
 * PageHost.permission.
 * @param ud (void*)
 * @param origin (Str)
 * @param what (Permission)
 * @return (PermState)
 */
static PermState mix_permission(void* ud, Str origin, Permission what) {
    return one_in(3) ? PERM_ASK : one_in(8) ? PERM_BLOCK : PERM_ALLOW;
}

/**
 * PageHost.ask.
 * @param ud (void*)
 * @param a (const PageAsk*)
 * @return (bool)
 */
static bool mix_ask(void* ud, const PageAsk* a) {
    mix.questions++;
    mix.ticket = a->ticket;
    mix.what   = a->what;
    return !one_in(8);
}

/**
 * PageHost.notify.
 * @param ud (void*)
 * @param n (const WebNotice*)
 * @return (bool)
 */
static bool mix_notify(void* ud, const WebNotice* n) {
    mix.notice = n->id;
    return !one_in(6);
}

/**
 * PageHost.devices.
 * @param ud (void*)
 * @param out (CaptureDevice*)
 * @param max (int)
 * @return (int)
 */
static int mix_devices(void* ud, CaptureDevice* out, int max) {
    if (max < 2)
        return 0;
    out[0] = (CaptureDevice){.id = "1", .label = "Camera", .camera = true};
    out[1] = (CaptureDevice){.id = "2", .label = "Microphone"};
    return 2;
}

/**
 * PageHost.capture.
 * @param ud (void*)
 * @param what (u32)
 * @return (void)
 */
static void mix_capture(void* ud, u32 what) {
    mix.camera = what;
    mix.cameras += what != 0;
}

/**
 * PageHost.record: what do_media sends, which is pictures and sound for whoever wants either.
 * @param ud (void*)
 * @param wish (const CaptureWish*)
 * @return (LiveSource*)
 */
static LiveSource* mix_record(void* ud, const CaptureWish* wish) {
    if (one_in(6))
        return NULL;
    LiveSource** s = &mix.live[wish->what == PERM_MICROPHONE];
    live_unref(*s);
    *s = live_new(wish->what == PERM_MICROPHONE ? MEDIA_AUDIO : MEDIA_VIDEO, NULL, NULL);
    return live_ref(*s);
}

/**
 * PageHost.attended.
 * @param ud (void*)
 * @return (bool)
 */
static bool mix_attended(void* ud) { return true; }

/**
 * PageHost.authn.
 * @param ud (void*)
 * @param a (AuthnAsk*)
 * @return (bool)
 */
static bool mix_authn(void* ud, AuthnAsk* a) {
    if (one_in(6))
        return false;
    vec_push(&mix.asks, authn_ask_copy(a));
    mix.keys++;
    return true;
}

/**
 * PageHost.dialog.
 * @param ud (void*)
 * @param kind (int)
 * @param msg (Str)
 * @param deflt (Str)
 * @param out (Buf*)
 * @return (int)
 */
static int mix_dialog(void* ud, int kind, Str msg, Str deflt, Buf* out) { return !one_in(3); }

/**
 * PageHost.spell.
 * @param ud (void*)
 * @param ticket (u32)
 * @param text (Str)
 * @return (void)
 */
static void mix_spell(void* ud, u32 ticket, Str text) { mix.spell = ticket; }

/**
 * PageHost.clipboard.
 * @param ud (void*)
 * @param write (bool)
 * @param t (Buf*)
 * @return (bool)
 */
static bool mix_clipboard(void* ud, bool write, Buf* t) {
    if (!write)
        buf_puts(t, S("copied"));
    return true;
}

/**
 * PageHost.block: only the server of this process is asked for anything.
 * @param ud (void*)
 * @param url (Str)
 * @param dest (Str)
 * @return (bool)
 */
static bool mix_block(void* ud, Str url, Str dest) {
    return str_starts(url, S("http")) && str_find(url, S("localhost:")) < 0 &&
           str_find(url, S("127.0.0.1:")) < 0;
}

/**
 * PageHost.close: the tab goes later.
 * @param ud (void*)
 * @return (void)
 */
static void mix_close(void* ud) { mix.closing[(intptr_t)ud] = true; }

/**
 * PageHost.print: it is printed later, or at once.
 * @param ud (void*)
 * @param p (Page*)
 * @return (void)
 */
static void mix_print(void* ud, Page* p) {
    const PrintSetup set = {.w = 559, .h = 794, .scale = 1, .fit = true};
    if (one_in(2)) {
        mix.print = true;
        return;
    }
    Buf pdf = {0};
    if (page_print_begin(p, &set)) {
        page_print_layout(p, &set);
        page_print_pdf(p, NULL, &pdf);
        page_print_end(p);
    }
    buf_free(&pdf);
}

/**
 * PageHost.pip: the small window keeps the element until it hears that it is over.
 * @param ud (void*)
 * @param e (Element*)
 * @param f (MediaFrame*)
 * @return (void)
 */
static void mix_pip(void* ud, Element* e, MediaFrame* f) {
    if (f) {
        mix.small    = e;
        mix.small_of = ud;
    } else if (mix.small == e)
        mix.small = NULL;
    mix.pips += f != NULL;
}

static Page* mix_open(void* ud, Str url, Str target, bool fg);

/**
 * The page of tab i has gone: the small window closes with it.
 * @param i (int)
 * @return (void)
 */
static void mix_gone(int i) {
    mix.tab[i] = NULL;
    if (mix.small_of == (void*)(intptr_t)i)
        mix.small = NULL;
}

/**
 * PageHost.choose_file: the user takes one file, the source of this program.
 * @param ud (void*)
 * @param in (Element*)
 * @return (void)
 */
static void mix_choose(void* ud, Element* in) {
    Page* p = mix.tab[(intptr_t)ud];
    mix.chosen++;
    if (p)
        page_set_files(p, in, &(Str){__FILE__, sizeof __FILE__ - 1}, 1);
}

/**
 * Open tab i.
 * @param i (int)
 * @return (Page*)
 */
static Page* mix_tab(int i) {
    const PageHost h  = {.ud          = (void*)(intptr_t)i,
                         .open        = mix_open,
                         .console     = h_console,
                         .permission  = mix_permission,
                         .ask         = mix_ask,
                         .notify      = mix_notify,
                         .devices     = mix_devices,
                         .capture     = mix_capture,
                         .record      = mix_record,
                         .attended    = mix_attended,
                         .authn       = mix_authn,
                         .dialog      = mix_dialog,
                         .spell       = mix_spell,
                         .clipboard   = mix_clipboard,
                         .block       = mix_block,
                         .close       = mix_close,
                         .pip         = mix_pip,
                         .choose_file = mix_choose,
                         .print       = mix_print};
    mix.closing[i]    = false;
    return mix.tab[i] = page_new(mix.b, &h, 800, 600, 1);
}

/**
 * PageHost.open: a tab while there is room.
 * @param ud (void*)
 * @param url (Str)
 * @param target (Str)
 * @param fg (bool)
 * @return (Page*)
 */
static Page* mix_open(void* ud, Str url, Str target, bool fg) {
    for (int i = 1; i < 4; i++)
        if (!mix.tab[i])
            return mix_tab(i);
    return NULL;
}

/**
 * Print a page: layout again with other paper, pictures of sheets, a file, with work of the page in
 * between.
 * @param p (Page*)
 * @return (void)
 */
static void do_print(Page* p) {
    PrintSetup set = {.w = 559, .h = 794, .scale = 1, .fit = one_in(2), .headers = true};
    if (!page_print_begin(p, &set))
        return;
    mix.prints++;
    const u32 serial = page_serial(p);
    for (u32 n = 1 + rnd(3); n--;) {
        page_step(p, 5);
        if (browser_page(mix.b, serial) != p)
            return;
        set.scale   = PICK(((const f32[]){.3f, 1, 2}));
        const int k = page_print_layout(p, &set);
        Surface* s  = surface_new(140, 200);
        for (int i = -1; i <= MIN(k, 3); i++) {
            f32 w, h;
            if (page_print_sheet(p, i, &w, &h))
                page_print_paint(p, i, s);
        }
        surface_free(s);
    }
    Buf out = {0};
    if (one_in(3))
        page_print_pdf(p, NULL, &out);
    buf_free(&out);
    if (!one_in(6))
        page_print_end(p);
}

/**
 * Answer what pages have asked the user for.
 * @param p (Page*)
 * @return (void)
 */
static void do_answer(Page* p) {
    page_answer(p, mix.ticket, one_in(3) ? 0 : mix.what);
    page_located(p, &(GeoFix){.lat = 1, .lon = 2, .accuracy = 9, .error = one_in(4)});
    page_noticed(p, mix.notice, (NoticeEvent)rnd(4));
    if (one_in(4))
        page_permissions_changed(p);
    page_spelled(p, mix.spell, &(SpellSpan){0, 1 + rnd(9)}, 1);
    if (mix.asks.n) {
        AuthnAsk a    = mix.asks.p[--mix.asks.n];
        AuthnAnswer r = {.result = one_in(3) ? AUTHN_DENIED : AUTHN_OK,
                         .id     = S("0123456789abcdef"),
                         .client = S("{}"),
                         .auth   = S("auth"),
                         .sig    = S("sig")};
        authn_answer_for(&a, &r);
        page_authn_answer(a.token, &r);
        authn_answer_free(&r);
        authn_ask_free(&a);
    }
}

/**
 * Do something with what plays in a page.
 * @param p (Page*)
 * @return (void)
 */
static void do_media(Page* p) {
    Page* in;
    Element* e = page_media(p, &in);
    AvInfo a;
    if (e && web_av_info(e, &a) && a.may_pip && one_in(2))
        web_av_do(e, AV_PIP, 1);
    else if (e && web_av_info(e, &a))
        web_av_do(e, (AvDo)rnd(AV_CAPTIONS + 1), (f64)rnd(3) - 1);
    Surface* s = surface_new(64, 48);
    for (int i = 0; i < 64 * 48; i++)
        s->px[i] = 0xff000000u | (u32)i;
    MediaFrame* f = live_frame_new(s, now_ms() / 1000);
    if (mix.live[0])
        live_picture(mix.live[0], f);
    media_frame_unref(f);
    if (mix.live[1])
        live_sound(mix.live[1], (f32[960]){.1f}, 480, 1 + (int)rnd(2));
    if (mix.live[0] && one_in(12))
        live_over(mix.live[rnd(2) && mix.live[1]]);
    if (one_in(8))
        page_stop_capture(p, ~0u);
    int n;
    const PageVideo* v = page_videos(p, &n);
    for (int i = 0; i < n; i++)
        if (v[i].f)
            s = v[i].f->s;
    page_video_news(p);
    if (mix.small && web_av_info(mix.small, &a) && one_in(3))
        web_av_do(mix.small, one_in(2) ? AV_TOGGLE : AV_PIP, 0);
    page_media_has(page_top(p), mix.small);
}

/**
 * Return a page of p's tab, p itself or some frame in it.
 * @param p (Page*)
 * @return (Page*)
 */
static Page* some_frame(Page* p) {
    while (page_nframes(p) && !one_in(3))
        p = page_frame(p, (int)rnd((u32)page_nframes(p)));
    return p;
}

/**
 * Run script in a page or one of its isolated worlds.
 * @param p (Page*)
 * @return (void)
 */
static void do_script(Page* p) {
    static const char keys[2];
    Buf js  = {0};
    Page* q = some_frame(p);
    if (one_in(2) && page_web(q)) {
        Web* w = web_world(page_web(q), &keys[rnd(2)], one_in(2));
        if (w) {
            const Str code = str_c(prelude);
            buf_printf(&js, "if (!window.op) { %.*s }", (int)code.n - 17, code.p + 8);
            buf_printf(&js, "for (let i = 0; i < 9; i++) op(%u + i)", rnd(100000));
            web_run_script(w, buf_str(&js), S("world"), 1, NULL);
        }
    } else {
        Buf out = {0};
        buf_printf(&js, "for (let i = 0; i < 6; i++) mx(%u + i)", rnd(100000));
        page_eval(q, buf_str(&js), &out);
        buf_free(&out);
    }
    buf_free(&js);
}

/**
 * Click, type and scroll at a random place.
 * @param p (Page*)
 * @return (void)
 */
static void do_input(Page* p) {
    MouseInfo m = {.x      = (f32)rnd(800),
                   .y      = (f32)rnd(rnd(2) ? 600 : 200),
                   .detail = 1 + (int)rnd(2),
                   .button = one_in(8) ? 2 : 0};
    page_mouse_move(p, &m);
    page_mouse_button(p, &m, true);
    if (one_in(3)) {
        m.x += 40;
        page_step(p, 5);
        page_mouse_move(p, &m);
    }
    page_mouse_button(p, &m, false);
    static const KeyInfo keys[] = {{.key = S("Tab"), .code = S("Tab"), .keycode = 9},
                                   {.key = S(" "), .code = S("Space"), .keycode = 32},
                                   {.key = S("Enter"), .code = S("Enter"), .keycode = 13},
                                   {.key = S("Escape"), .code = S("Escape"), .keycode = 27},
                                   {.key = S("ArrowDown"), .code = S("ArrowDown"), .keycode = 40}};
    const KeyInfo* k            = &keys[rnd(5)];
    page_key(p, k, true);
    page_key(p, k, false);
    page_insert_text(p, S("ab"), one_in(4));
    m.wheel_y = one_in(2) ? 200 : -200;
    page_wheel(p, &m);
}

/**
 * Fill in what a form asks for, some work of the page after it was looked at.
 * @param p (Page*)
 * @return (void)
 */
static void do_fill(Page* p) {
    LoginSpot at;
    FillSpot spot;
    page_login_seek(p);
    const bool login = page_login_at(p, &at), fill = page_fill_at(p, &spot);
    if (one_in(2))
        page_step(p, 5);
    if (login)
        mix.fills += FILLED_NOTHING != page_login_fill(p, &at, S("one"), S("two"), one_in(2));
    if (fill) {
        Str values[FILL__N];
        for (int i = 0; i < FILL__N; i++)
            values[i] = i == FILL_COUNTRY ? S("DE") : S("12");
        mix.fills += page_fill(p, &spot, values);
    }
    const LoginSent sent = {.doc = at.doc, .user = S("one"), .pass = S("two")};
    if (login)
        page_login_result(p, &sent);
}

/**
 * Drag something over the page, from outside or from the page itself, and let go of it or not.
 * @param p (Page*)
 * @return (void)
 */
static void do_drag(Page* p) {
    const Str file     = {__FILE__, sizeof __FILE__ - 1};
    const bool outside = one_in(2), text = one_in(2);
    MouseInfo m = {.x = (f32)rnd(800), .y = (f32)rnd(rnd(2) ? 600 : 200), .detail = 1};
    if (!outside)
        page_mouse_button(p, &m, true);
    for (u32 n = 1 + rnd(5); n--;) {
        m.x = (f32)rnd(800);
        m.y = (f32)rnd(rnd(2) ? 600 : 200);
        if (outside)
            page_drag(p, &m, 0, &file, !text, text ? S("some text") : S(""));
        else
            page_mouse_move(p, &m);
        if (one_in(2))
            page_step(p, 5);
    }
    if (outside)
        mix.drops +=
            page_drag(p, &m, one_in(4) ? 1 : 2, &file, !text, text ? S("some text") : S(""));
    else if (one_in(4))
        page_drag_stop(p);
    else
        page_mouse_button(p, &m, false);
}

/**
 * Do what hands do beside clicking and typing.
 * @param p (Page*)
 * @return (void)
 */
static void do_hands(Page* p) {
    static const char* const cmds[] = {"undo",           "redo",
                                       "selectAll",      "cut",
                                       "paste",          "deleteWordBackward",
                                       "insertNewline",  "moveDownAndModifySelection",
                                       "scrollPageDown", "cancelOperation"};
    if (!one_in(4)) {
        Buf js = {0}, out = {0};
        buf_printf(&js, "mf(%u); if (%u) document.querySelector('input[type=file]').click()",
                   rnd(100000), rnd(2));
        page_eval(p, buf_str(&js), &out);
        buf_free(&js);
        buf_free(&out);
        page_step(p, 5);
    }
    switch (rnd(8)) {
    case 0:
    case 1:
        do_drag(p);
        break;
    case 2:
    case 3:
        do_fill(p);
        break;
    case 4:
        page_tab_in(p, one_in(2));
        page_step(p, 5);
        page_tab_out(p, one_in(2));
        break;
    case 5:
        page_mouse_leave(p);
        page_spell_fix(p, S("word"));
        page_spell_again(p);
        break;
    case 6:
        browser_set_comfort(mix.b, one_in(2), one_in(2));
        page_user_style_changed(p);
        break;
    case 7:
        for (u32 n = 1 + rnd(5); n--;)
            page_edit_command(p, PICK(cmds));
    }
}

/**
 * Let a tab go, sleep, wake or move on.
 * @param i (int) the tab
 * @return (void)
 */
static void do_leave(int i) {
    Page* p = mix.tab[i];
    Buf u   = {0};
    switch (rnd(8)) {
    case 0:
        page_free(p);
        mix_gone(i);
        if (!i) {
            mix_tab(0);
            buf_printf(&u, "http://localhost:%d/f0", mix.port);
            page_navigate(mix.tab[0], buf_str(&u));
        }
        break;
    case 1:
    case 2:
        if (page_may_sleep(p)) {
            PageState* s = page_sleep(p);
            mix_gone(i);
            page_wake(mix_tab(i), s);
        }
        break;
    case 3:
        page_go(p, one_in(3) ? 1 : -1);
        break;
    case 4:
        page_reload(p, true);
        break;
    case 5:
        page_stop(p);
        break;
    default:
        buf_printf(
            &u, "http://%s:%d%s", one_in(2) ? "localhost" : "127.0.0.1", mix.port,
            PICK(((const char* const[]){"/f0", "/f1", "/doc.pdf", "/page", "/v.mp4", "/hop"})));
        page_navigate(p, buf_str(&u));
    }
    buf_free(&u);
}

/**
 * Change how a page looks, or look for a word in it.
 * @param p (Page*)
 * @return (void)
 */
static void do_look(Page* p) {
    int at;
    switch (rnd(6)) {
    case 0:
        page_set_zoom(p, PICK(((const f32[]){.5f, 1, 2})));
        break;
    case 1:
        page_set_dark(p, one_in(2));
        break;
    case 2:
        page_set_look(p, (PageLook){.text = one_in(2) ? 1.5f : 1, .darken = one_in(2)});
        break;
    case 3:
        page_find(p, one_in(2) ? S("e") : S("one"), true, false, &at);
        break;
    case 4:
        page_find_clear(p);
        break;
    case 5:
        page_resize(p, 200 + (int)rnd(700), 100 + (int)rnd(700), one_in(4) ? 2 : 1);
    }
}

/**
 * Close the tabs that have asked for it, except the first.
 * @return (void)
 */
static void close_asked(void) {
    for (int i = 0; i < 4; i++)
        if (mix.closing[i] && mix.tab[i] && i) {
            page_free(mix.tab[i]);
            mix_gone(i);
            mix.closing[i] = false;
        }
}

/**
 * Do one thing to a tab.
 * @param i (int) the tab
 * @param s (Surface*) to paint on
 * @return (void)
 */
static void do_one(int i, Surface* s) {
    Page* p = mix.tab[i];
    switch (rnd(16)) {
    case 0:
    case 1:
    case 2:
        do_input(p);
        break;
    case 3:
        do_answer(p);
        break;
    case 4:
        do_media(some_frame(p));
        break;
    case 5:
    case 6:
        do_script(p);
        break;
    case 7:
        do_look(p);
        break;
    case 8:
        if (one_in(3))
            do_print(p);
        break;
    case 9:
        page_show(p, one_in(3));
        break;
    case 10:
        if (one_in(3))
            do_leave(i);
        break;
    case 11:
        js_gc(browser_runtime(mix.b));
        break;
    case 12:
        page_paint_part(p, (Rect){(f32)rnd(300), (f32)rnd(2000), 300, 200}, .5f, s);
        break;
    case 13:
        page_run(p, 100);
        break;
    default:
        do_hands(p);
    }
}

/**
 * Load the page from the server of this process and do everything at once to it.
 * @param html (Str)
 * @param seed (u32)
 * @return (void)
 */
static void visit_mix(Str html, u32 seed) {
    static const char* const stress[] = {"0", "0", "0", "3000", "400", "60"};
    rs                                = seed * 77777ull + 5;
    rnd(1);
    setenv("JS_GC_STRESS", PICK(stress), 0);
    setenv("JS_JIT", one_in(3) ? "1" : "2", 0);
    if (!strcmp(getenv("JS_JIT"), "2"))
        unsetenv("JS_JIT");
    signal(SIGPIPE, SIG_IGN);
    fake_native = one_in(2) ? &fake_native : NULL;
    media_set_platform(&fake);
    media_set_silent(true);
    mix_serve(html, seed);
    mix.b = browser_new(&(BrowserConfig){.insecure_test_mode = true, .get_only = true});
    browser_videos_beneath(mix.b, one_in(2));
    browser_parts(mix.b, &part_host);
    Buf u = {0};
    buf_printf(&u, "http://localhost:%d/page", mix.port);
    page_navigate(mix_tab(0), buf_str(&u));
    buf_free(&u);
    Surface* s      = surface_new(800, 600);
    CanvasSum sum   = {0};
    const f64 until = now_ms() + 9000;
    for (int k = 0; k < 60 && now_ms() < until; k++) {
        close_asked();
        int i = one_in(3) ? (int)rnd(4) : 0;
        if (!mix.tab[i])
            i = 0;
        Page* p = mix.tab[i];
        if (one_in(5))
            page_run(p, 40);
        page_step(p, 5);
        if (one_in(3)) {
            sum.nx = one_in(3) ? 0 : sum.nx;
            page_paint_over(p, s, &sum);
        } else if (one_in(4))
            page_paint(p, s);
        else if (one_in(6))
            show_moving(p);
        if (mix.print) {
            mix.print = false;
            do_print(p);
        }
        do_one(i, s);
    }
    if (verbose)
        fprintf(stderr,
                "mix: %d pictures decoded, %d in the small window, %d printed, %d questions, %d "
                "passkeys, "
                "%d cameras, %d fields filled, %d drops taken, %d files chosen\n",
                decoded, mix.pips, mix.prints, mix.questions, mix.keys, mix.cameras, mix.fills,
                mix.drops, mix.chosen);
    js_gc(browser_runtime(mix.b));
    for (int i = 0; i < 4; i++)
        if (mix.tab[i])
            page_free(mix.tab[i]);
    canvas_sum_free(&sum);
    surface_free(s);
    browser_free(mix.b);
}
#endif
