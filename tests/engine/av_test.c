#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <sys/socket.h>
#include <unistd.h>
#include "engine.h"
#include "../media/make.h"
#include "../media/standin.h"
#include "../test.h"

#define LEAD (3 << 20)
#define FILMS 6

typedef enum { GOOD, LIES, WHOLE, SICK, HOP, CUT } Film;

static const char* const names[FILMS] = {"good", "lies", "whole", "sick", "hop", "cut"};
static Buf film;
static int port, listener;
static _Atomic int asked[FILMS];
static u64 from[FILMS][64];
static Browser* B;
static Page* watched;
static bool plays;

/**
 * Send a head and a body.
 * @param fd (int)
 * @param status (int)
 * @param more (const char*) further header lines
 * @param body (Str)
 * @param length (size_t) said to come; more than there is: the connection breaks
 * @return (void)
 */
static void answer(int fd, int status, const char* more, Str body, size_t length) {
    char head[512];
    const int n = snprintf(head, sizeof head,
                           "HTTP/1.1 %d X\r\nContent-Length: %zu\r\nConnection: close\r\n"
                           "Cache-Control: no-store\r\n%s\r\n",
                           status, length, more);
    (void)!write(fd, head, (size_t)n);
    while (body.n) {
        const ssize_t k = write(fd, body.p, body.n);
        if (k <= 0)
            return;
        body = str_n(body.p + k, body.n - (size_t)k);
    }
}

/**
 * Answer a request for one of the films, each in its own bad way.
 * @param fd (int)
 * @param f (Film)
 * @param at (u64) first byte asked for
 * @return (void)
 */
static void send_film(int fd, Film f, u64 at) {
    const int nth = asked[f]++;
    char more[256];
    if (nth < 64)
        from[f][nth] = at;
    if (at >= film.n) {
        answer(fd, 416, "", S(""), 0);
        return;
    }
    if (f == HOP && nth == 0) {
        snprintf(more, sizeof more, "Location: http://b.localhost:%d/cut\r\n", port);
        answer(fd, 302, more, S(""), 0);
        return;
    }
    if (f == WHOLE) {
        answer(fd, 200, "Accept-Ranges: bytes\r\n", buf_str(&film), film.n);
        return;
    }
    if (f == SICK && nth == 1) {
        static char junk[5000];
        memset(junk, 'E', sizeof junk);
        answer(fd, 503, "", str_n(junk, sizeof junk), sizeof junk);
        return;
    }
    const Str rest = str_n(film.p + at, film.n - at);
    snprintf(more, sizeof more, "Content-Range: bytes %llu-%zu/%zu\r\n",
             (unsigned long long)(f == LIES ? at + 70000 : at), film.n - 1, film.n);
    const bool half = f == CUT || (f == SICK && nth == 0);
    answer(fd, 206, more, half ? str_n(rest.p, 1000) : rest, rest.n);
}

/**
 * Serve one connection.
 * @param arg (void*) its descriptor
 * @return (void*)
 */
static void* serve(void* arg) {
    const int fd = (int)(intptr_t)arg;
    char in[8192];
    size_t n = 0;
    ssize_t k;
    in[0] = 0;
    while (!strstr(in, "\r\n\r\n") && n < sizeof in - 1 &&
           (k = read(fd, in + n, sizeof in - 1 - n)) > 0)
        in[n += (size_t)k] = 0;
    const char* range = strstr(in, "bytes=");
    const u64 at      = range ? strtoull(range + 6, NULL, 10) : 0;
    bool known        = false;
    for (int i = 0; i < FILMS && !known; i++) {
        char path[32];
        snprintf(path, sizeof path, "GET /%s", names[i]);
        known = str_starts(str_c(in), str_c(path));
        if (known)
            send_film(fd, (Film)i, at);
    }
    if (!known && strstr(in, "GET /page"))
        answer(fd, 200, "Content-Type: text/html\r\n", S("<body>"), 6);
    else if (!known && strstr(in, "GET /list")) {
        const Str list = S("#EXTM3U\n#EXT-X-TARGETDURATION:4\n#EXTINF:4,\nftp://nowhere/x.ts\n"
                           "#EXT-X-ENDLIST\n");
        answer(fd, 200, "", list, list.n);
    } else if (!known)
        answer(fd, 404, "", S(""), 0);
    shutdown(fd, SHUT_WR);
    while (read(fd, in, sizeof in) > 0) {
    }
    close(fd);
    return NULL;
}

/**
 * Take connections for as long as the test runs.
 * @param arg (void*)
 * @return (void*)
 */
static void* serve_all(void* arg) {
    UNUSED(arg);
    for (int fd; (fd = accept(listener, NULL, NULL)) >= 0;) {
        pthread_t t;
        if (pthread_create(&t, NULL, serve, (void*)(intptr_t)fd))
            close(fd);
        else
            pthread_detach(t);
    }
    return NULL;
}

/**
 * Make the film and serve it on a free port.
 * @return (void)
 */
static void start_server(void) {
    Buf t = {0};
    buf_puts(&t, S("isom\0\0\2\0isomavc1"));
    mk_box(&film, "ftyp", &t);
    buf_reserve(&t, LEAD);
    memset(t.p, 0, LEAD);
    t.n = LEAD;
    mk_box(&film, "free", &t);
    const size_t head = film.n;
    mk_moov(&film, 500, 0);
    const u32 data = (u32)film.n + 8;
    film.n         = head;
    mk_moov(&film, 500, data);
    mk_fill(&t, 0, 500 * 40);
    mk_box(&film, "mdat", &t);
    buf_free(&t);
    signal(SIGPIPE, SIG_IGN);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t n          = sizeof a;
    listener             = socket(AF_INET, SOCK_STREAM, 0);
    if (bind(listener, (struct sockaddr*)&a, sizeof a) || listen(listener, 64) ||
        getsockname(listener, (struct sockaddr*)&a, &n))
        panic("test server");
    port = ntohs(a.sin_port);
    pthread_t t2;
    pthread_create(&t2, NULL, serve_all, NULL);
    pthread_detach(t2);
}

/**
 * Evaluate a script; valid until the next call.
 * @param p (Page*)
 * @param js (const char*)
 * @return (Str)
 */
static Str ev(Page* p, const char* js) {
    static Buf b;
    b.n = 0;
    page_eval(p, str_c(js), &b);
    return buf_str(&b);
}

/**
 * Run the page until a script says "true".
 * @param p (Page*)
 * @param js (const char*)
 * @param ms (f64) at most
 * @return (bool)
 */
static bool until(Page* p, const char* js, f64 ms) {
    const f64 end = now_ms() + ms;
    while (now_ms() < end) {
        if (str_eq(ev(p, js), S("true")))
            return true;
        page_run(p, 20);
        usleep(2000);
    }
    printf("  waited in vain for %s\n", js);
    return false;
}

/**
 * PageHost.media: ask what plays, as the sidebar does.
 * @param ud (void*)
 * @return (void)
 */
static void on_media(void* ud) {
    UNUSED(ud);
    plays = watched && page_media(watched, NULL);
}

/**
 * Open a page with a video.
 * @param src (const char*)
 * @return (Page*)
 */
static Page* watch(const char* src) {
    Page* p = page_new(B, &(PageHost){.media = on_media}, 400, 300, 1);
    watched = p;
    plays   = false;
    char s[400];
    snprintf(s, sizeof s, "http://a.localhost:%d/page", port);
    page_navigate(p, str_c(s));
    page_run(p, 3000);
    snprintf(s, sizeof s,
             "v = document.createElement('video'); v.muted = v.controls = true; seen = '';"
             "for (const n of ['loadeddata', 'error', 'seeked', 'playing'])"
             " v.addEventListener(n, () => seen += n + ' ');"
             "v.src = '%s'; document.body.append(v); 1",
             src);
    ev(p, s);
    return p;
}

/**
 * Servers that send something else than was asked for.
 * @return (void)
 */
static void t_wrong_parts(void) {
    Page* p = watch("/good");
    CHECK(until(p, "/loadeddata/.test(seen)", 5000));
    watched = NULL;
    page_free(p);
    p = watch("/lies");
    CHECK(until(p, "v.error !== null", 8000));
    CHECK(asked[LIES] <= 6);
    watched = NULL;
    page_free(p);
    p = watch("/whole");
    CHECK(until(p, "/loadeddata/.test(seen)", 5000));
    printf("  %d requests to a server without parts\n", asked[WHOLE]);
    CHECK(asked[WHOLE] <= 3);
    watched = NULL;
    page_free(p);
}

/**
 * The text of an error is not taken for the film: the same part is asked for again.
 * @return (void)
 */
static void t_error_inside(void) {
    Page* p = watch("/sick");
    CHECK(until(p, "/loadeddata/.test(seen)", 8000));
    CHECK(asked[SICK] >= 3 && from[SICK][1] > 0);
    bool again = false;
    for (int i = 2; i < asked[SICK] && i < 64; i++)
        again |= from[SICK][i] == from[SICK][1];
    CHECK(again);
    CHECK_STR(ev(p, "String(v.error)"), S("null"));
    watched = NULL;
    page_free(p);
}

/**
 * A film of another site cannot be read back from a canvas, and one whose parts come from two sites
 * is none: with a header of its own a page would learn how large a file of the other one is.
 * @return (void)
 */
static void t_foreign_part(void) {
    static const char* const read =
        "(() => { const c = document.createElement('canvas').getContext('2d');"
        " try { c.drawImage(v, 0, 0); c.getImageData(0, 0, 1, 1); return 'readable' }"
        " catch (e) { return e.name } })()";
    Page* p = watch("/hop");
    CHECK(until(p, "v.error !== null", 12000));
    CHECK(asked[CUT] == 1 && asked[HOP] >= 2);
    CHECK_STR(ev(p, "seen + v.duration + v.buffered.length"), S("error NaN0"));
    watched = NULL;
    page_free(p);
    char far[64];
    snprintf(far, sizeof far, "http://b.localhost:%d/good", port);
    p = watch(far);
    CHECK(until(p, "/loadeddata/.test(seen)", 5000));
    CHECK_STR(ev(p, read), S("SecurityError"));
    watched = NULL;
    page_free(p);
    p = watch("/good");
    CHECK(until(p, "/loadeddata/.test(seen)", 5000));
    CHECK_STR(ev(p, read), S("readable"));
    watched = NULL;
    page_free(p);
}

/**
 * A playlist whose segments cannot even be asked for ends in an error.
 * @return (void)
 */
static void t_dead_playlist(void) {
    Page* p = watch("/list");
    CHECK(until(p, "v.error !== null", 12000));
    watched = NULL;
    page_free(p);
}

/**
 * Keep the last line of the captions.
 * @param ud (void*) Buf
 * @param line (Str)
 * @return (void)
 */
static void take_line(void* ud, Str line) {
    ((Buf*)ud)->n = 0;
    buf_puts(ud, line);
}

/**
 * A tag that never ends does not swallow the text before it.
 * @return (void)
 */
static void t_captions(void) {
    Page* p     = watch("/good");
    MouseInfo m = {.x = 390, .y = 290, .detail = 1};
    Buf b       = {0};
    page_mouse_button(p, &m, true);
    page_mouse_button(p, &m, false);
    ev(p, "t = v.addTextTrack('captions'); t.mode = 'showing';"
          "t.addCue(new VTTCue(0, 60, 'first\\nlast <b')); v.play(); 1");
    CHECK(until(p, "/playing/.test(seen) && t.activeCues && t.activeCues.length == 1", 5000));
    ev(p, "v.requestPictureInPicture(); 1");
    Element* e = page_media(p, NULL);
    CHECK(e != NULL);
    if (e)
        web_av_captions(e, take_line, &b);
    CHECK_STR(buf_str(&b), S("last"));
    CHECK(plays);
    page_navigate(p, S("about:blank"));
    page_run(p, 1000);
    CHECK(!plays && !page_media(p, NULL));
    buf_free(&b);
    watched = NULL;
    page_free(p);
}

/**
 * A video that moves between documents, whose first one is gone.
 * @return (void)
 */
static void t_moved(void) {
    Page* p = watch("/good");
    CHECK(until(p, "/loadeddata/.test(seen)", 5000));
    ev(p, "f = document.createElement('iframe'); document.body.append(f);"
          "u = f.contentDocument.createElement('video'); u.muted = true; u.src = '/good';"
          "f.contentDocument.body.append(u, v); u.play(); 1");
    page_run(p, 300);
    Surface* s = surface_new(400, 300);
    ev(p, "document.body.prepend(u, v); 1");
    page_run(p, 300);
    page_paint(p, s);
    ev(p, "f.remove(); 1");
    page_run(p, 300);
    page_paint(p, s);
    ev(p, "for (const x of [u, v]) { x.pause(); x.play().catch(() => 0); x.currentTime = 3;"
          "x.src = '/good'; x.load(); x.append(document.createElement('source')); x.buffered;"
          "x.requestPictureInPicture().catch(() => 0); x.muted = !x.muted } 1");
    page_run(p, 500);
    page_paint(p, s);
    surface_free(s);
    CHECK_STR(ev(p, "document.querySelectorAll('video').length + ''"), S("2"));
    watched = NULL;
    page_free(p);
}

static bool sick;

/**
 * MediaPlatform.video_decode of a decoder that may give up.
 * @param dec (void*)
 * @param p (const MediaPacket*)
 * @param show (bool)
 * @return (bool)
 */
static bool sick_decode(void* dec, const MediaPacket* p, bool show) {
    return !__atomic_load_n(&sick, __ATOMIC_SEQ_CST) && fake_decode(dec, p, show);
}

/**
 * A film whose decoder gives up half-way goes on from there when the user clicks on it.
 * @return (void)
 */
static void t_again(void) {
    MediaPlatform ill = fake;
    ill.video_decode  = sick_decode;
    media_set_platform(&ill);
    Page* p     = watch("/good");
    MouseInfo m = {.x = 100, .y = 60, .detail = 1};
    Surface* s  = surface_new(400, 300);
    CHECK(until(p, "/loadeddata/.test(seen)", 5000));
    ev(p, "v.currentTime = 1; 1");
    CHECK(until(p, "/seeked/.test(seen)", 5000));
    __atomic_store_n(&sick, true, __ATOMIC_SEQ_CST);
    ev(p, "v.currentTime = 2; v.play().catch(() => 0); 1");
    CHECK(until(p, "v.error !== null", 5000));
    CHECK(until(p, "v.currentTime >= 1", 100));
    ev(p, "was = v.currentTime; v.play().catch(e => seen += e.name); 1");
    page_run(p, 100);
    CHECK(until(p, "/NotSupportedError/.test(seen) && v.error !== null", 1000));
    page_paint(p, s);
    __atomic_store_n(&sick, false, __ATOMIC_SEQ_CST);
    ev(p, "seen = ''; 1");
    page_mouse_button(p, &m, true);
    page_mouse_button(p, &m, false);
    CHECK(until(p, "/playing/.test(seen) && v.error === null && v.currentTime >= was", 5000));
    surface_free(s);
    watched = NULL;
    page_free(p);
    media_set_platform(&fake);
}

/**
 * Run all tests.
 * @return (int)
 */
int main(void) {
    alarm(120);
    media_set_platform(&fake);
    media_set_silent(true);
    start_server();
    B = browser_new(&(BrowserConfig){.insecure_test_mode = true});
    t_wrong_parts();
    t_error_inside();
    t_foreign_part();
    t_dead_playlist();
    t_captions();
    t_moved();
    t_again();
    browser_free(B);
    TEST_DONE();
}
