#include "server.h"
#include "engine.h"
#include "media.h"
#include "web.h"
#include "../scratch.h"
#include "../test.h"

static const char gain_js[] =
    "class G extends AudioWorkletProcessor {"
    " static get parameterDescriptors() { return [{name: 'k', defaultValue: 2}] }"
    " constructor(o) { super(); this.add = o.processorOptions.add;"
    "  this.port.onmessage = e => this.port.postMessage(e.data + sampleRate) }"
    " process([i], [o], {k}) { for (let c = 0; c < o.length; c++) for (let n = 0; n < 128; n++)"
    "  o[c][n] = (i[c] ? i[c][n] : 0) * k[k.length > 1 ? n : 0] + this.add; return true } }"
    "class Bad extends AudioWorkletProcessor { process() { throw new Error('no') } }"
    "class Stuck extends AudioWorkletProcessor { process() { for (;;); } }"
    "registerProcessor('gain', G); registerProcessor('bad', Bad); registerProcessor('stuck', "
    "Stuck)";

static const Route routes[] = {{"/", "text/html", "<!doctype html><body>", 0, 0, NULL, 0},
                               {"/gain.js", "text/javascript", gain_js, 0, 0, NULL, 0},
                               {"/strict", "text/html", "<!doctype html><body>", 0, 0,
                                "Content-Security-Policy: script-src 'self'\r\n", 0},
                               {"/tone.wav", "audio/wav", "@binary", 0, 0, NULL, 0},
                               {0}};
static Browser* B;
static int news;

/**
 * PageHost.media: count.
 * @param ud (void*)
 * @return (void)
 */
static void media(void* ud) {
    UNUSED(ud);
    news++;
}

/**
 * Let the page work for some time.
 * @param p (Page*)
 * @param ms (f64)
 * @return (void)
 */
static void spend(Page* p, f64 ms) {
    for (const f64 end = now_ms() + ms; now_ms() < end;)
        page_step(p, 10);
}

/**
 * Run a script and wait for its promise.
 * @param p (Page*)
 * @param js (const char*)
 * @return (Str) as text, valid until the next call; "timeout" when it takes 10 seconds
 */
static Str wait_for(Page* p, const char* js) {
    static Buf out;
    Buf all = {0};
    buf_printf(&all,
               "window.r = 0; (async () => { try { r = '=' + await (%s)() } catch (e) { r = '=' + "
               "e.name } })(); ''",
               js);
    Buf none = {0};
    page_eval(p, buf_str(&all), &none);
    buf_free(&all);
    buf_free(&none);
    for (const f64 end = now_ms() + 10000; now_ms() < end;) {
        page_step(p, 10);
        out.n = 0;
        page_eval(p, S("String(window.r)"), &out);
        if (out.n && out.p[0] == '=')
            return str_sub(buf_str(&out), 1, out.n);
    }
    return S("timeout");
}

/**
 * Open a page of the server.
 * @param host (const char*)
 * @param path (const char*)
 * @return (Page*)
 */
static Page* open_page(const char* host, const char* path) {
    static const PageHost h = {.media = media};
    Page* p                 = page_new(B, &h, 400, 300, 1);
    Buf u                   = {0};
    buf_printf(&u, "http://%s:%d%s", host, srv_port, path);
    page_navigate(p, buf_str(&u));
    spend(p, 300);
    buf_free(&u);
    return p;
}

/**
 * Click into a page.
 * @param p (Page*)
 * @return (void)
 */
static void click(Page* p) {
    MouseInfo m = {.x = 50, .y = 50, .detail = 1};
    page_mouse_button(p, &m, true);
    page_mouse_button(p, &m, false);
}

/**
 * Check rendering without speakers, decoding, and what is an error.
 * @param p (Page*)
 * @return (void)
 */
static void t_offline(Page* p) {
    CHECK_STR(wait_for(p,
                       "async () => { const c = new OfflineAudioContext(1, 256, 8000);"
                       "const s = new ConstantSourceNode(c), g = c.createGain(); g.gain.value = 3;"
                       "s.connect(g).connect(c.destination); s.start(0, 0); s.stop(128 / 8000);"
                       "let told = 0; s.onended = () => told++;"
                       "const b = await c.startRendering(), d = b.getChannelData(0);"
                       "return [d[0], d[127], d[128], b.length, told, c.state] }"),
              S("3,3,0,256,1,closed"));
    CHECK_STR(wait_for(p, "async () => { const c = new OfflineAudioContext(1, 8, 48000);"
                          "const f = await (await fetch('/tone.wav')).arrayBuffer();"
                          "const b = await c.decodeAudioData(f); return [b.numberOfChannels, "
                          "b.sampleRate, b.length, b.getChannelData(0)[4000].toFixed(2), "
                          "f.byteLength] }"),
              S("1,48000,48000,-0.50,0"));
    CHECK_STR(wait_for(p, "() => new OfflineAudioContext(1, 8, 48000).decodeAudioData(new "
                          "ArrayBuffer(100))"),
              S("EncodingError"));
    CHECK_STR(wait_for(p, "async () => new OfflineAudioContext(33, 8, 48000)"),
              S("NotSupportedError"));
    CHECK_STR(wait_for(p, "async () => new OfflineAudioContext(1, 4e9, 48000)"),
              S("NotSupportedError"));
}

/**
 * Check pages that take away what is being worked on: samples in the middle of a block, the window
 * of a context while a node is made, the Map that parameters are kept in.
 * @param p (Page*)
 * @return (void)
 */
static void t_hostile(Page* p) {
    CHECK_STR(wait_for(p, "async () => { const c = new OfflineAudioContext(1, 16384 * 4, 48000);"
                          "const s = c.createScriptProcessor(16384, 1, 1); let n = 0;"
                          "s.onaudioprocess = e => { const b = e.outputBuffer.getChannelData(0);"
                          "b.fill(1); structuredClone(0, {transfer: [b.buffer]}); n++ };"
                          "s.connect(c.destination); const b = await c.startRendering();"
                          "return [n, b.getChannelData(0).every(x => x === 0)] }"),
              S("4,true"));
    const u64 before = os_mem_used();
    CHECK_STR(wait_for(p, "async () => { for (let i = 0; i < 600; i++) { new AudioBuffer({length: "
                          "1e6, sampleRate: 48000}).getChannelData(0).fill(1);"
                          "if (i % 20 == 0) await new Promise(r => setTimeout(r)) } }"),
              S("undefined"));
    CHECK(os_mem_used() < before + ((u64)1 << 30));
    CHECK_STR(
        wait_for(p, "async () => { const f = document.createElement('iframe');"
                    "document.body.append(f); const F = f.contentWindow;"
                    "const c = new F.OfflineAudioContext(1, 256, 8000);"
                    "await c.audioWorklet.addModule('/gain.js'); let e = 'made';"
                    "try { new F.AudioWorkletNode(c, 'gain', {processorOptions: {get add() {"
                    "f.remove(); return 1 }}}) } catch (x) { e = x.name }"
                    "await new Promise(r => setTimeout(r, 200));"
                    "try { c.createGain().connect(c.destination) } catch (x) { e += ' ' + x.name }"
                    "return e }"),
        S("made TypeError"));
    CHECK_STR(wait_for(p, "async () => { const c = new OfflineAudioContext(1, 256, 8000), M = Map;"
                          "await c.audioWorklet.addModule('/gain.js'); const got = [];"
                          "for (const f of [function() { throw 1 }, function() { return [] }]) {"
                          "Map = f; try { const n = new AudioWorkletNode(c, 'gain', "
                          "{processorOptions: {}}); got.push(typeof n.parameters);"
                          "try { n.parameters.get('k') } catch {} } finally { Map = M } }"
                          "return got }"),
              S("object,object"));
}

/**
 * Check that nobody hears a page that the user has not touched, and what a page learns of the
 * computer: nothing.
 * @param p (Page*)
 * @return (void)
 */
static void t_asked(Page* p) {
    page_eval(p, S("window.c = new AudioContext(); c.resume(); ''"), &(Buf){0});
    spend(p, 200);
    CHECK_STR(wait_for(p, "async () => [c.state, c.currentTime]"), S("suspended,0"));
    click(p);
    CHECK_STR(wait_for(p, "async () => { await c.resume(); return [c.state, c.sampleRate, "
                          "c.destination.maxChannelCount, c.baseLatency.toFixed(4)] }"),
              S("running,48000,2,0.0107"));
}

/**
 * Check scripts on their own thread.
 * @param p (Page*)
 * @return (void)
 */
static void t_worklet(Page* p) {
    CHECK_STR(wait_for(p,
                       "async () => { const c = new OfflineAudioContext(1, 256, 8000);"
                       "await c.audioWorklet.addModule('/gain.js');"
                       "const s = new ConstantSourceNode(c), n = new AudioWorkletNode(c, 'gain', "
                       "{processorOptions: {add: 1}}); n.parameters.get('k').value = 5;"
                       "s.connect(n).connect(c.destination); s.start();"
                       "const said = new Promise(r => n.port.onmessage = e => r(e.data));"
                       "n.port.postMessage(1);"
                       "const b = await c.startRendering();"
                       "return [b.getChannelData(0)[200], await said] }"),
              S("6,8001"));
    CHECK_STR(wait_for(p, "async () => { const c = new OfflineAudioContext(1, 256, 8000);"
                          "await c.audioWorklet.addModule('/gain.js');"
                          "const n = new AudioWorkletNode(c, 'bad'); n.connect(c.destination);"
                          "const e = new Promise(r => n.onprocessorerror = r); c.startRendering();"
                          "return (await e).message }"),
              S("Error: no"));
    CHECK_STR(wait_for(p, "() => new OfflineAudioContext(1, 256, 8000).audioWorklet.addModule("
                          "'/none.js')"),
              S("AbortError"));
}

/**
 * Check the sound of an element, and that the sound of another site stays secret.
 * @param p (Page*)
 * @return (void)
 */
static void t_element(Page* p) {
    char js[1200];
    const char* const from[] = {"", "http://b.localhost:%d"};
    const char* const want[] = {"heard", "silent"};
    for (int i = 0; i < 2; i++) {
        char base[64];
        snprintf(base, sizeof base, from[i], srv_port);
        snprintf(js, sizeof js,
                 "async () => { const a = new Audio('%s/tone.wav'); a.loop = true;"
                 "const s = c.createMediaElementSource(a), n = c.createAnalyser();"
                 "s.connect(n); await a.play(); const v = new Float32Array(2048); let most = 0;"
                 "for (let i = 0; i < 60; i++) { await new Promise(r => setTimeout(r, 20));"
                 "n.getFloatTimeDomainData(v); most = Math.max(most, ...v) }"
                 "a.pause(); return most > .4 ? 'heard' : most ? 'faint' : 'silent' }",
                 base);
        CHECK_STR(wait_for(p, js), str_c(want[i]));
    }
}

/**
 * Check what the browser is told, and that the user can pause what a page makes.
 * @param p (Page*)
 * @return (void)
 */
static void t_user(Page* p) {
    AvInfo in;
    CHECK(!page_media_info(p, &in, NULL) || !in.live);
    news = 0;
    page_eval(p,
              S("navigator.mediaSession.metadata = new MediaMetadata({title: 'Hum', artist: 'Me'});"
                "window.o = c.createOscillator(); o.connect(c.destination); o.start(); ''"),
              &(Buf){0});
    spend(p, 400);
    CHECK(news > 0 && page_media_live(p));
    CHECK(page_media_info(p, &in, NULL) && in.live && in.audible && !in.paused);
    CHECK_STR(in.title, S("Hum"));
    page_media_do(p, AV_TOGGLE, 0);
    spend(p, 200);
    CHECK(page_media_info(p, &in, NULL) && in.paused && !page_media_live(p));
    CHECK_STR(wait_for(p, "async () => c.state"), S("suspended"));
    page_media_do(p, AV_PLAY, 0);
    spend(p, 300);
    CHECK(page_media_info(p, &in, NULL) && !in.paused);
    CHECK_STR(wait_for(p, "async () => c.state"), S("running"));
}

/**
 * Check that a page does not rest for Back while its output runs: an echo needs no source, and
 * would be heard behind the next page.
 * @return (void)
 */
static void t_rest(void) {
    Page* p = open_page("a.localhost", "/");
    click(p);
    CHECK(web_can_rest(page_web(p)));
    CHECK_STR(wait_for(p, "async () => { window.c = new AudioContext(); await c.resume();"
                          "return c.state }"),
              S("running"));
    CHECK(!web_can_rest(page_web(p)));
    CHECK_STR(wait_for(p, "() => c.suspend()"), S("undefined"));
    CHECK(web_can_rest(page_web(p)));
    page_free(p);
}

/**
 * Check that pages can go while they play, render, decode, or are stuck in a processor.
 * @return (void)
 */
static void t_leaving(void) {
    static const char* const doing[] = {
        "const c = new AudioContext(); for (let i = 0; i < 40; i++) { const o = "
        "c.createOscillator();"
        " o.connect(c.createDelay()).connect(c.destination); o.start() }",
        "const c = new OfflineAudioContext(2, 48000 * 600, 48000); const o = c.createOscillator();"
        " o.connect(c.destination); o.start(); c.startRendering(); c.suspend(300)",
        "fetch('/tone.wav').then(r => r.arrayBuffer()).then(b => new "
        "AudioContext().decodeAudioData(b))",
        "const c = new AudioContext(); c.audioWorklet.addModule('/gain.js').then(() => new "
        "AudioWorkletNode(c, 'stuck').connect(c.destination))",
        "const c = new OfflineAudioContext(1, 9999, 48000), s = c.createScriptProcessor(256);"
        " s.onaudioprocess = () => { for (const e = Date.now() + 5; Date.now() < e;); };"
        " s.connect(c.destination); c.startRendering()",
    };
    for (size_t i = 0; i < 2 * ARRAY_LEN(doing); i++) {
        Page* p = open_page("a.localhost", "/");
        Buf out = {0};
        click(p);
        page_eval(p, str_c(doing[i / 2]), &out);
        spend(p, i % 2 ? 150 : 10);
        page_free(p);
        buf_free(&out);
    }
}

/**
 * Write a second of a square wave at half volume, as a WAV file.
 * @param b (Buf*)
 * @return (void)
 */
static void make_tone(Buf* b) {
    enum { RATE = 8000 };

    const u32 n = RATE * 2;
    u8 h[44]    = "RIFF....WAVEfmt \x10\0\0\0\1\0\1\0";
    memcpy(h + 24, &(u32){RATE}, 4);
    memcpy(h + 28, &n, 4);
    memcpy(h + 32, "\2\0\x10\0data", 8);
    memcpy(h + 40, &n, 4);
    memcpy(h + 4, &(u32){n + 36}, 4);
    buf_put(b, h, sizeof h);
    for (int i = 0; i < RATE; i++)
        buf_put(b, &(i16){i / 400 % 2 ? -16384 : 16384}, 2);
}

/**
 * Run all tests.
 * @return (int)
 */
int main(void) {
    static const MediaPlatform none;
    Buf tone = {0};
    alarm(180);
    media_set_platform(&none);
    media_set_silent(true);
    make_tone(&tone);
    srv_binary = buf_str(&tone);
    srv_start(routes);
    B       = browser_new(&(BrowserConfig){.insecure_test_mode = true});
    Page* p = open_page("a.localhost", "/");
    t_offline(p);
    t_hostile(p);
    t_asked(p);
    t_worklet(p);
    t_element(p);
    t_user(p);
    page_free(p);
    p = open_page("a.localhost", "/strict");
    CHECK_STR(wait_for(p,
                       "async () => { const w = new OfflineAudioContext(1, 8, 48000).audioWorklet;"
                       "await w.addModule('/gain.js'); return w.addModule(URL.createObjectURL("
                       "new Blob(['']))) }"),
              S("AbortError"));
    page_free(p);
    t_rest();
    t_leaving();
    browser_free(B);
    setenv("JS_GC_STRESS", "700", 1);
    B = browser_new(&(BrowserConfig){.insecure_test_mode = true});
    p = open_page("a.localhost", "/");
    t_worklet(p);
    page_free(p);
    browser_free(B);
    buf_free(&tone);
    TEST_DONE();
}
