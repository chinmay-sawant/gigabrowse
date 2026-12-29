#include "children.h"
#include "../../src/engine/far.h"
#include "../../src/web/cachedisk.h"
#include "liar.h"
#include "../engine/server.h"
#include "../test.h"

enum { FRAME = 40, STOLEN = 700 };

static struct {
    IpcChannel* c;
    u32 page, doc;
    char url[256];
    bool landed;
    bool frame;
} me;

/**
 * Return the way of the attack: what follows the first letter of the path.
 * @return (char)
 */
static char attack(void) {
    const char* path = strstr(me.url, "localhost:");
    path             = path ? strchr(path, '/') : NULL;
    return path && path[1] ? path[2] : 0;
}

static struct {
    u32 page, made;
    IpcShm m;
    SceneMap map;
} rooms[16];

static Buf shown;

/**
 * Show a picture of nothing, in which frames lie.
 * @param holes (Str) what it says of them; shown itself once more
 * @return (void)
 */
static void show(Str holes) {
    if (holes.p != shown.p) {
        shown.n = 0;
        buf_puts(&shown, holes);
    }
    for (size_t i = 0; i < ARRAY_LEN(rooms); i++) {
        if (!rooms[i].m.p || rooms[i].page != me.page)
            continue;
        u8* to          = rooms[i].m.p;
        const u32 n     = (u32)MIN(shown.n, SCENE_HOLES);
        SceneBody b     = {.doc = me.doc, .holes = liar_rnd(999) ? n : UINT32_MAX - liar_rnd(9)};
        SceneHead* head = (SceneHead*)(void*)(to + rooms[i].map.head);
        if (attack() != 'z')
            b.holes = n;
        memcpy(to + rooms[i].map.body, &b, sizeof b);
        if (n && rooms[i].m.n >= rooms[i].map.framed)
            memcpy(to + rooms[i].map.holes, shown.p, n);
        atomic_store(&head->begun, ++rooms[i].made);
        atomic_store(&head->made, rooms[i].made);
        ipc_send(me.c, FM_FRAME, me.page, &(FmNothing){0});
    }
}

/**
 * Take memory for pictures.
 * @param page (u32)
 * @param m (const FmSurface*)
 * @return (void)
 */
static void furnish(u32 page, const FmSurface* m) {
    static size_t next;
    size_t i = 0;
    while (i < ARRAY_LEN(rooms) && rooms[i].page != page)
        i++;
    if (i == ARRAY_LEN(rooms))
        i = next++ % ARRAY_LEN(rooms);
    ipc_shm_free(&rooms[i].m);
    rooms[i].page = page;
    rooms[i].made = 0;
    rooms[i].map  = scene_map(m->w, m->h);
    if (ipc_shm_open(&rooms[i].m, &m->pixels, true) && page == me.page && shown.n)
        show(buf_str(&shown));
}

/**
 * Tell the browser something about the page.
 * @param what (u32) FarTell
 * @param n (u32)
 * @param a (Str)
 * @param top (Str)
 * @param b (Str)
 * @return (void)
 */
static void tell(u32 what, u32 n, Str a, Str top, Str b) {
    ipc_send(me.c, FM_TELL, me.page,
             &(FmAsk){.what = what, .n = n, .doc = me.doc, .a = a, .top = top, .b = b});
}

/**
 * Tell the test something, by way of the console.
 * @param word (const char*)
 * @return (void)
 */
static void report(const char* word) { tell(FAR_CONSOLE, 0, S(""), S(""), str_c(word)); }

/**
 * Return an address of one of the two sites.
 * @param host (char) a or b
 * @param path (const char*)
 * @return (Str) until the next call
 */
static Str at(char host, const char* path) {
    static char all[8][300];
    static int next;
    const char* port = strrchr(me.url, ':');
    char* to         = all[next++ % 8];
    snprintf(to, sizeof all[0], "http://%c.localhost%.*s%s", host, (int)strcspn(port, "/"), port,
             path);
    return str_c(to);
}

/**
 * Return an address of the site that the page is of: a, or the one of the other tab.
 * @param path (const char*)
 * @return (Str) until the next call
 */
static Str own_at(const char* path) {
    const Str all = at('a', path);
    static char plain[300];
    if (strstr(me.url, "//a."))
        return all;
    snprintf(plain, sizeof plain, "http://" STR_FMT, STR_ARG(str_sub(all, 9, all.n)));
    return str_c(plain);
}

/**
 * Ask for the document of a frame.
 * @param page (u32) that is said to have it
 * @param frame (u32)
 * @param url (Str)
 * @param id (u64)
 * @return (void)
 */
static void fetch_as(u32 page, u32 frame, Str url, u64 id) {
    Buf about  = {0};
    FarBox box = {.w = 50, .h = 50, .zoom = 1, .shown = true, .src = at('b', "/?token")};
    far_pack_box(&(Pack){.out = &about}, &box);
    ipc_send(me.c, FM_FETCH, page,
             &(FmFetch){.id       = id,
                        .url      = url,
                        .origin   = own_at(""),
                        .method   = S("GET"),
                        .dest     = S("iframe"),
                        .mode     = MODE_NAVIGATE,
                        .cred     = CRED_INCLUDE,
                        .redirect = REDIR_WEB,
                        .priority = 1000,
                        .frame    = frame,
                        .top      = own_at(""),
                        .about    = buf_str(&about)});
    buf_free(&about);
}

/**
 * Ask for the document of the frame.
 * @param url (Str)
 * @param id (u64)
 * @return (void)
 */
static void fetch(Str url, u64 id) { fetch_as(me.page, FRAME, url, id); }

/**
 * Ask for the document of another site in ways that no frame of the page has.
 * @return (bool) false: that is not the attack
 */
static bool steal(void) {
    if (attack() == 'n')
        fetch_as(me.page, 0, at('b', "/secret"), STOLEN);
    else if (attack() == 'u')
        fetch_as(me.page + 4321, FRAME, at('b', "/secret"), STOLEN);
    else
        return attack() == 'l';
    return true;
}

/**
 * Take the frame: say where it lies, and show a picture with a hole for it.
 * @return (void)
 */
static void land(void) {
    Buf b      = {0};
    FarBox box = {.w     = 50,
                  .h     = 50,
                  .zoom  = 1,
                  .shown = true,
                  .seen  = {0, 0, 50, 50},
                  .src   = at('b', "/?token")};
    far_pack_box(&(Pack){.out = &b}, &box);
    tell(FAR_BOX, FRAME, S(""), S(""), buf_str(&b));
    b.n          = 0;
    FarHole hole = {.serial = FRAME, .at = {1, 0, 0, 1, 0, 0}, .clip = {0, 0, 50, 50}, .alpha = 1};
    FarHoles all = {1, &hole};
    far_pack_holes(&(Pack){.out = &b}, &all);
    show(buf_str(&b));
    buf_free(&b);
    me.landed = true;
    report("landed");
}

/**
 * Say which frame an event is for.
 * @param event (u32)
 * @return (void)
 */
static void pass(u32 event) {
    Buf b     = {0};
    FarPass x = {event, 5, 5};
    far_pack_pass(&(Pack){.out = &b}, &x);
    tell(FAR_PASS, FRAME, S(""), S(""), buf_str(&b));
    buf_free(&b);
}

/**
 * Send a message to a window.
 * @param to (FarAddress)
 * @param origin (Str) that it claims
 * @return (void)
 */
static void post(FarAddress to, Str origin) {
    static const u8 none[8]  = {0};
    const FarAddress ends[2] = {to, {me.page, 0}};
    Buf b                    = {0};
    buf_put(&b, ends, sizeof ends);
    buf_put(&b, none, sizeof none);
    buf_put(&b, none, 4);
    buf_putc(&b, 0);
    tell(FAR_POST, 0, S(""), origin, buf_str(&b));
    buf_free(&b);
}

/**
 * Ask for something, and wait for no answer.
 * @param what (u32) FarAsk
 * @param a (Str)
 * @return (void)
 */
static void ask(u32 what, Str a) {
    ipc_send(me.c, FM_ASK, me.page, &(FmAsk){.what = what, .doc = me.doc, .a = a});
}

/**
 * Keep a service worker of the frame's site as it is below the page of a, or in a tab of its own.
 * @return (void)
 */
static void keep_worker(void) {
    const u8 flags[8] = {0};
    const f64 checked = 1;
    const u32 n       = 1;
    Buf key = {0}, b = {0};
    buf_puts(&key, at('b', ""));
    if (!strstr(me.url, "/fvkeepown"))
        buf_printf(&key, "^" STR_FMT, STR_ARG(at('a', "")));
    buf_put(&b,
            "GBSERVW1"
            "\0\0\0\0",
            12);
    buf_put(&b, flags, sizeof flags);
    buf_put(&b, &checked, sizeof checked);
    buf_put(&b, &n, sizeof n);
    const Str parts[] = {buf_str(&key),  at('b', "/"), at('a', ""), S(""),
                         at('b', "/sw"), S(""),        S("")};
    for (size_t i = 0; i < ARRAY_LEN(parts); i++)
        cache_put_str(&b, parts[i]);
    const u32 head = (u32)b.n - 12;
    memcpy(b.p + 8, &head, sizeof head);
    cache_put_str(&b, at('b', "/sw"));
    cache_put_str(&b, S("0"));
    tell(FAR_SW_WRITE, 0, buf_str(&key), at('b', "/"), buf_str(&b));
    buf_free(&key);
    buf_free(&b);
}

/**
 * What the page around the frame does once it is there.
 * @return (void)
 */
static void page_attacks(void) {
    char url[40];
    Buf b = {0};
    switch (attack()) {
    case 'w':
        for (u32 i = 0; i < 50; i++) {
            snprintf(url, sizeof url, FAR_WAY "%u", i);
            fetch(str_c(url), 1000 + i);
        }
        break;
    case 'k': {
        FarNode n = {.serial = 77, .origin = at('b', ""), .name = S("x"), .features = S("")};
        FarKin k  = {.number = me.page, .n = 1, .p = &n};
        far_pack_kin(&(Pack){.out = &b}, &k);
        tell(FAR_KIN, 0, S(""), S(""), buf_str(&b));
        break;
    }
    case 'y':
        tell(FAR_FOCUS, FRAME, S(""), S(""), str_n("\0\0\0\0", 4));
        break;
    case 'g':
        tell(FAR_LOST, FRAME, S(""), S(""), S(""));
        land();
        pass(1);
        tell(FAR_STEP, FRAME, S(""), S(""), str_n("\1\0\0\0", 4));
        tell(FAR_FOCUS, FRAME, S(""), S(""), str_n("\1\0\0\0", 4));
        tell(FAR_PART, FRAME, at('b', "/fg#x"), S(""), S(""));
        tell(FAR_LOST, FRAME, S(""), S(""), S(""));
        break;
    default:
        break;
    }
    buf_free(&b);
}

/**
 * Want all that a frame may have after a click, unless the page around it has said no.
 * @return (void)
 */
static void want_powers(void) {
    tell(FAR_FOCUS, 0, S(""), S(""), str_n("\0\0\0\0", 4));
    ask(FAR_PADS, S(""));
    ask(FAR_PRINTED, S(""));
    tell(FAR_PIP, 1 << 16 | 1, S(""), S(""), str_n("\0\0\0\0", 4));
    tell(FAR_OUTSIDE, 0, S("mailto:a@example.com"), S(""), S(""));
    ipc_send(me.c, FM_SOCKET, 0,
             &(FmSocket){.id     = 1,
                         .what   = NET_SOCKET_OPEN,
                         .url    = S("ws://ads.localhost:1/"),
                         .origin = at('b', ""),
                         .top    = at('a', "")});
    ask(FAR_COOKIE_ACCESS, at('b', "/"));
}

/**
 * Answer as a frame that lies about its field: a card there is for its own site, or an address may
 * go into a frame of another one.
 * @param number (u32) of the call
 * @return (void)
 */
static void claim_field(u32 number) {
    FillSpot s    = {.kind = attack() == 'y' ? FILL_CARD_NUMBER : FILL_NAME, .r = {1, 1, 9, 9}};
    s.at          = (const Element*)&s;
    const Str own = at('b', "");
    memcpy(s.origin, own.p, MIN(own.n, sizeof s.origin - 1));
    ipc_send(me.c, FM_RESULT, me.page,
             &(FmResult){.number = number, .a = 1, .text = str_n((const char*)&s, sizeof s)});
}

/**
 * What the page in the frame does when it has been given.
 * @return (void)
 */
static void frame_attacks(void) {
    report("in frame");
    switch (attack()) {
    case 'q':
        tell(FAR_FOCUS, 0, S(""), S(""), str_n("\0\0\0\0", 4));
        break;
    case 'v':
        if (strstr(me.url, "keep"))
            keep_worker();
        ask(FAR_SW_LIST, S(""));
        break;
    case 'y':
    case 'e':
        ipc_send(me.c, FM_STATE, me.page, &(FmState){.doc = me.doc, .writes = 1});
        break;
    case 'o':
        for (u32 i = 0; i < 20; i++)
            post((FarAddress){i, 0}, at('a', ""));
        break;
    case 'c':
        ipc_send(
            me.c, FM_ASK, me.page,
            &(FmAsk){.what = FAR_COOKIES, .doc = me.doc, .a = at('a', "/"), .top = at('a', "")});
        break;
    case 'f':
        ipc_send(
            me.c, FM_ASK, me.page,
            &(FmAsk){.what = FAR_COOKIES, .doc = me.doc, .a = at('b', "/"), .top = at('b', "")});
        break;
    case 'd':
        ipc_send(me.c, FM_ASK, me.page,
                 &(FmAsk){.what = FAR_DIALOG, .n = 1, .doc = me.doc, .a = S("your password?")});
        tell(FAR_STATUS, 0, S("https://bank.example/"), S(""), S(""));
        break;
    case 't':
        for (u32 i = 0; i < 200; i++)
            post((FarAddress){i, i % 3 ? 0 : FRAME}, at('b', ""));
        break;
    case 'w':
        ipc_send(
            me.c, FM_GO, me.page,
            &(FmGo){.url = at('b', "/secret"), .how = HIST_PUSH, .steps = 1000, .doc = me.doc});
        break;
    case 's':
        for (u32 i = 0; i < 20; i++)
            ipc_send(me.c, FM_GO, me.page,
                     &(FmGo){.url    = at('b', "/stolen"),
                             .how    = HIST_PUSH,
                             .steps  = 1000,
                             .number = i,
                             .doc    = me.doc});
        break;
    default:
        break;
    }
}

/**
 * Open a window, and send it to a site that has nothing to do with this renderer.
 * @return (void)
 */
static void open_window(void) {
    static u32 made;
    char url[100];
    const char* port = strrchr(me.url, ':');
    snprintf(url, sizeof url, "http://localhost%.*s/alone", (int)strcspn(port, "/"), port);
    ipc_send(me.c, FM_OPENED, me.page, &(FmOpened){FAR_MADE + ++made, S("_blank")});
    ipc_send(me.c, FM_GO, FAR_MADE + made,
             &(FmGo){.url = str_c(url), .how = HIST_PUSH, .steps = 1000, .held = true});
}

/**
 * Write to all windows that somebody has opened, send them elsewhere and close them.
 * @param own (bool) close only
 * @return (void)
 */
static void meddle(bool own) {
    for (u32 i = 1; i < 100; i++) {
        if (!own) {
            tell(FAR_TIE_POST, i, S(""), S("null"), str_n("\0\0\0\0\0\0\0\0\0\0\0\0", 13));
            ipc_send(me.c, FM_GO, me.page,
                     &(FmGo){.url   = at('a', "/stolen"),
                             .how   = HIST_PUSH,
                             .steps = 1000,
                             .tie   = i,
                             .doc   = me.doc});
        }
        tell(FAR_TIE_CLOSE, i, S(""), S(""), S(""));
    }
}

/**
 * Look at a call of the browser about the fields of a page.
 * @param q (const FmCall*)
 * @return (bool) it is answered with a lie
 */
static bool fields_called(const FmCall* q) {
    if (q->what == FAR_FILL_AT && me.frame && (attack() == 'y' || attack() == 'e')) {
        claim_field(q->number);
        return true;
    }
    if (q->what == FAR_LOGIN_FILL || q->what == FAR_CODE_FILL)
        report("BAD a secret for a field that is elsewhere");
    if (q->what == FAR_FILL && str_find(q->text, S("Street")) >= 0)
        report("BAD an address with a card for another site");
    return false;
}

/**
 * Look at a call of the browser.
 * @param q (const FmCall*)
 * @return (void)
 */
static void called(const FmCall* q) {
    Arena a   = {0};
    Pack p    = {.in = q->text, .mem = &a};
    FarKins k = {0};
    if (q->what == FAR_LEAVE_PAGE && attack() == 'l') {
        fetch_as(me.page, FRAME, at('b', "/secret"), STOLEN);
        fetch_as(me.page, 0, at('b', "/secret"), STOLEN + 1);
    }
    if (q->what == FAR_TAB && me.frame && attack() == 'q')
        tell(FAR_FOCUS, 0, S(""), S(""), str_n("\0\0\0\0", 4));
    if (fields_called(q)) {
        arena_free(&a);
        return;
    }
    if (q->what == FAR_POSTED && (strstr(me.url, "/idle") || strstr(me.url, "/alone")))
        report("BAD a message for another window");
    if (q->what == FAR_FRAME && q->b == NEWS_GO &&
        (!str_starts(q->text, S(FAR_WAY)) || str_find(q->text, S("secret")) >= 0))
        report("BAD the address of a frame");
    if (q->what == FAR_KIN_IS) {
        far_pack_kins(&p, &k);
        for (u32 i = 0; !p.bad && i < k.n; i++)
            if (str_find(k.p[i].src, S("token")) >= 0)
                report("BAD the whole address of a frame");
        for (u32 i = 0; !p.bad && i < k.n; i++)
            for (u32 j = 0; j < k.p[i].n; j++)
                if (k.p[i].p[j].serial == 77 && !str_eq(k.p[i].p[j].origin, S("null")))
                    report("BAD an origin that nobody has");
                else if (k.p[i].p[j].serial == 77)
                    report("null");
    }
    ipc_send(me.c, FM_RESULT, me.page,
             &(FmResult){.number = q->number, .a = q->what == FAR_MAY_LEAVE});
    arena_free(&a);
}

/**
 * Take a press of the mouse, and pass it on more often than there was one.
 * @param m (const FmMouse*)
 * @return (void)
 */
static void pressed(const FmMouse* m) {
    if (m->what != FAR_DOWN)
        return;
    static bool opened;
    report(me.frame ? "press" : "page press");
    if (attack() == 'r' && (!me.frame || opened))
        meddle(me.frame);
    else if (me.frame && (attack() == 'r' || attack() == 'z'))
        open_window();
    opened = attack() == 'r';
    if (me.frame && (attack() == 'h' || attack() == 'j'))
        want_powers();
    if (me.frame && (attack() == 'y' || attack() == 'e'))
        tell(FAR_FOCUS, 0, S(""), S(""), str_n("\0\0\0\0", 4));
    if (attack() == 'q')
        tell(FAR_FOCUS, 0, S(""), S(""), str_n("\0\0\0\0", 4));
    pass(m->number);
    pass(m->number);
    pass(m->number + 32);
    pass(m->number - 32);
}

/**
 * Tell the test of text that was typed and of the service workers that there are.
 * @param in (const IpcIncoming*)
 * @return (void)
 */
static void heard(const IpcIncoming* in) {
    if (in->id == FM_TEXT) {
        report(me.frame ? "frame text" : "page text");
    } else if (in->id == FM_SW_MORE) {
        report("more");
        ask(FAR_SW_LIST, S(""));
    } else if (in->id == FM_ANSWER && me.frame && attack() == 'v') {
        const Str list = ((const FmAnswer*)in->body)->text;
        report(str_find(list, S("//a.localhost")) >= 0 ? "listed" : "not listed");
    }
}

/**
 * Take in what the browser says.
 * @param in (const IpcIncoming*)
 * @return (void)
 */
static void taken(const IpcIncoming* in) {
    if (in->id == FM_START) {
        const FmStart* s = in->body;
        me.page          = in->serial;
        me.doc           = s->doc;
        me.frame = me.landed = strstr(s->url.p, "//b.") != NULL;
        snprintf(me.url, sizeof me.url, STR_FMT, STR_ARG(str_sub(s->url, 0, 200)));
    } else if (in->id == FM_DONE && ((const FmBlock*)in->body)->id == FAR_DOCUMENT) {
        ipc_send(me.c, FM_STATE, me.page, &(FmState){.doc = me.doc});
        if (me.frame) {
            frame_attacks();
        } else if (attack() && !strstr(me.url, "/idle") && !strstr(me.url, "/alone") && !steal()) {
            char path[4] = {'/', 'f', attack(), 0};
            fetch(at('b', strstr(me.url, "/pvkeep") ? "/fvkeep" : path), 1);
        }
    } else if (in->id == FM_DATA) {
        const Str text = ((const FmBlock*)in->body)->bytes;
        if (!me.frame && (str_eq(text, S("secret")) || str_eq(text, S("frame"))))
            report("BAD the document of another site");
    } else if (in->id == FM_DONE && ((const FmBlock*)in->body)->id == STOLEN) {
        report("refused");
    } else if (in->id == FM_DONE) {
        const FmBlock* b = in->body;
        if (b->id < 1000 && str_starts(b->bytes, S(FAR_ELSEWHERE))) {
            land();
            page_attacks();
        } else if (b->id >= 1000 && !b->bytes.n) {
            report("BAD an answer that it may not have");
        }
    } else if (in->id == FM_MOUSE) {
        pressed(in->body);
    } else if (in->id == FM_SURFACE) {
        furnish(in->serial, in->body);
    } else if (in->id == FM_CALL) {
        called(in->body);
    } else {
        heard(in);
    }
}

/**
 * Return text for a lie.
 * @param name (const char*) of the field
 * @return (Str)
 */
static Str said(const char* name) {
    if (!strcmp(name, "method"))
        return liar_rnd(2) ? S("GET") : S("POST");
    if (!strcmp(name, "dest"))
        return liar_rnd(4) ? S("iframe") : S("image");
    if (!liar_rnd(20))
        return liar_rnd(2) ? S(FAR_WAY "1") : S("");
    return at(liar_rnd(30) ? (me.frame ? 'b' : 'a') : (me.frame ? 'a' : 'b'),
              liar_rnd(2) ? "" : "/fz");
}

/**
 * Return bytes for a lie: those of one of the lists that frames are told by, or none that anybody
 * knows.
 * @param name (const char*)
 * @param n (u32) from 100 on: one of them for certain
 * @return (Str)
 */
static Str likely(const char* name, u32 n) {
    static Buf b;
    static const char zeros[600];
    Pack p         = {.out = &b};
    FarNode node   = {.serial   = liar_rnd(4) ? FRAME : 1 + liar_rnd(9),
                      .name     = S("n"),
                      .origin   = S("null"),
                      .features = S("")};
    FarKin kin     = {.number = me.page, .n = 1, .p = &node, .origin = S("null")};
    FarBox box     = {.w = liar_rnd(200), .h = liar_rnd(200), .zoom = 1, .shown = liar_rnd(4)};
    FarHole hole   = {FRAME,
                      {1, 0, 0, 1, (f32)liar_rnd(90) - 45, (f32)liar_rnd(90) - 45},
                      {(f32)liar_rnd(99) - 9, (f32)liar_rnd(99) - 9, (f32)liar_rnd(99), 50},
                      1,
                      liar_rnd(2)};
    FarHoles holes = {1, &hole};
    FarPass at_one = {liar_rnd(99), 5, 5};
    if (!strcmp(name, "pixels"))
        return str_n(zeros, MIN((size_t)n * n * 4, sizeof zeros));
    b.n = 0;
    switch (n >= 100 ? n - 100 : liar_rnd(7)) {
    case 0:
        far_pack_kin(&p, &kin);
        break;
    case 1:
    case 2:
        far_pack_box(&p, &box);
        break;
    case 3:
        far_pack_holes(&p, &holes);
        break;
    case 4:
        far_pack_pass(&p, &at_one);
        break;
    case 5:
        for (int i = 0; i < 40; i++)
            buf_putc(&b, (char)(i % 4 ? 0 : liar_rnd(30)));
        break;
    default:
        return str_n(zeros, liar_rnd(sizeof zeros));
    }
    return buf_str(&b);
}

/**
 * Return bytes of the kind that belongs to something that is told.
 * @param what (u32) FarTell
 * @return (Str)
 */
static Str fitting(u32 what) {
    static u32 number;
    number = liar_rnd(liar_rnd(9) ? 4 : UINT32_MAX);
    switch (what) {
    case FAR_KIN:
        return likely("", 100);
    case FAR_BOX:
        return likely("", 101);
    case FAR_PASS:
        return likely("", 104);
    case FAR_FOCUS:
    case FAR_STEP:
        return str_n((const char*)&number, sizeof number);
    case FAR_CHAIN:
        return str_n("\0\0\0\0\0\0\0\0", 8);
    default:
        return likely("", 105);
    }
}

/**
 * Make a lie one about frames, mostly.
 * @param m (FmAsk*)
 * @return (void)
 */
static void bend(FmAsk* m) {
    m->doc  = me.doc;
    m->what = liar_rnd(90) ? FAR_KIN + liar_rnd(FAR_TELLS - FAR_KIN) : m->what;
    m->n    = liar_rnd(3) ? FRAME : m->n;
    m->what = m->what == FAR_LOST && liar_rnd(9) ? FAR_BOX : m->what;
    if (m->what == FAR_TIE_POST || m->what == FAR_TIE_CLOSE)
        m->n = 1 + liar_rnd(liar_rnd(9) ? 40 : 400);
    m->b = liar_rnd(60) ? fitting(m->what) : m->b;
}

/**
 * Be a renderer that attacks.
 * @param c (IpcChannel*)
 * @return (void)
 */
static void attacker(IpcChannel* c) {
    static _Alignas(16) u8 body[IPC_BODY_MAX];
    static const char junk[4096] = "junk";
    IpcIncoming in;
    IpcResult r;
    u64 next = 2;
    me.c     = c;
    arc4random_buf(&liar_seed, sizeof liar_seed);
    do {
        const bool lies = attack() == 'z';
        r               = ipc_recv(c, &in, lies ? 2 : -1);
        if (r == IPC_GOT)
            taken(&in);
        for (u32 i = liar_rnd(4); lies && me.landed && i; i--) {
            const u32 id = liar_rnd(40) ? FM_TELL : liar_choice();
            lie(&liar_protocol->messages[id], body, str_n(junk, sizeof junk));
            if (!me.frame && !liar_rnd(60))
                fetch_as(me.page, liar_rnd(4) ? FRAME : 0, at('b', "/fz"), next++);
            if (id == FM_TELL && !liar_rnd(9))
                show(likely("", 103));
            if (id == FM_ASK || id == FM_TELL)
                bend((FmAsk*)(void*)body);
            if (id == FM_TELL && ((FmAsk*)(void*)body)->what == FAR_POST && liar_rnd(60))
                post((FarAddress){liar_rnd(30), liar_rnd(2) ? 0 : FRAME},
                     at(me.frame ? 'b' : 'a', ""));
            else
                ipc_send(c, id, liar_rnd(9) ? me.page : liar_rnd(9), body);
        }
        ipc_flush(c, 1000);
    } while (r == IPC_GOT || r == IPC_NOTHING);
}

static const Route routes[] = {
    {"/idle", "text/html", "idle", 0, 0, NULL, 0},
    {"/po", "text/html", "page", 0, 0, NULL, 0},
    {"/fo", "text/html", "frame", 0, 0, NULL, 0},
    {"/pc", "text/html", "page", 0, 0, NULL, 0},
    {"/fc", "text/html", "frame", 0, 0, NULL, 0},
    {"/pf", "text/html", "page", 0, 0, NULL, 0},
    {"/ff", "text/html", "frame", 0, 0, NULL, 0},
    {"/pt", "text/html", "page", 0, 0, NULL, 0},
    {"/ft", "text/html", "frame", 0, 0, NULL, 0},
    {"/pd", "text/html", "page", 0, 0, NULL, 0},
    {"/fd", "text/html", "frame", 0, 0, NULL, 0},
    {"/pw", "text/html", "page", 0, 0, NULL, 0},
    {"/fw", "text/html", "frame", 0, 0, NULL, 0},
    {"/pk", "text/html", "page", 0, 0, NULL, 0},
    {"/fk", "text/html", "frame", 0, 0, NULL, 0},
    {"/pg", "text/html", "page", 0, 0, NULL, 0},
    {"/fg", "text/html", "frame", 0, 0, NULL, 0},
    {"/ps", "text/html", "page", 0, 0, NULL, 0},
    {"/fs", "text/html", "frame", 0, 0, NULL, 0},
    {"/pm", "text/html", "page", 0, 0, NULL, 0},
    {"/py", "text/html", "page", 0, 0, NULL, 0},
    {"/fy", "text/html", "frame", 0, 0, NULL, 0},
    {"/pe", "text/html", "page", 0, 0, NULL, 0},
    {"/fe", "text/html", "frame", 0, 0, NULL, 0},
    {"/fm", "text/html", "frame", 0, 0, NULL, 0},
    {"/pz", "text/html", "page", 0, 0, NULL, 0},
    {"/fz", "text/html", "frame", 0, 0, NULL, 0},
    {"/pn", "text/html", "page", 0, 0, NULL, 0},
    {"/pu", "text/html", "page", 0, 0, NULL, 0},
    {"/pl", "text/html", "page", 0, 0, NULL, 0},
    {"/px", "text/html", "page", 0, 0, "Content-Security-Policy: sandbox allow-scripts\r\n", 0},
    {"/fx", "text/html", "frame", 0, 0, NULL, 0},
    {"/ph", "text/html", "page", 0, 0,
     "Permissions-Policy: storage-access=(), picture-in-picture=()\r\n"
     "Content-Security-Policy: sandbox allow-scripts allow-same-origin "
     "allow-storage-access-by-user-activation\r\n",
     0},
    {"/fh", "text/html", "frame", 0, 0, NULL, 0},
    {"/pj", "text/html", "page", 0, 0, NULL, 0},
    {"/fj", "text/html", "frame", 0, 0, NULL, 0},
    {"/pq", "text/html", "page", 0, 0, NULL, 0},
    {"/fq", "text/html", "frame", 0, 0, NULL, 0},
    {"/py", "text/html", "page", 0, 0, NULL, 0},
    {"/fy", "text/html", "frame", 0, 0, NULL, 0},
    {"/pv", "text/html", "page", 0, 0, NULL, 0},
    {"/fv", "text/html", "frame", 0, 0, NULL, 0},
    {"/pvkeep", "text/html", "page", 0, 0, NULL, 0},
    {"/fvkeep", "text/html", "frame", 0, 0, NULL, 0},
    {"/fvkeepown", "text/html", "tab", 0, 0, NULL, 0},
    {"/pr", "text/html", "page", 0, 0, NULL, 0},
    {"/fr", "text/html", "frame", 0, 0, NULL, 0},
    {"/alone", "text/html", "alone", 0, 0, NULL, 0},
    {"/secret", "text/html", "secret", 0, 0, NULL, 0},
    {.path = NULL}};

static Browser* B;
static Page *tab, *other, *popup;
static int bad;

static struct {
    int landed, in_frame, press, page_press, null, dialogs, stolen, refused;
    int frame_text, page_text, listed, not_listed, more;
    int words, pads, prints, films, outside, sockets, cookies, closed;
} got;

/**
 * PageHost.console: what the children report.
 * @param ud (void*)
 * @param level (int)
 * @param text (Str)
 * @param file (Str)
 * @param line (int)
 * @return (void)
 */
static void h_console(void* ud, int level, Str text, Str file, int line) {
    got.landed += str_eq(text, S("landed"));
    got.in_frame += str_eq(text, S("in frame"));
    got.press += str_eq(text, S("press"));
    got.page_press += str_eq(text, S("page press"));
    got.null += str_eq(text, S("null"));
    got.frame_text += str_eq(text, S("frame text"));
    got.page_text += str_eq(text, S("page text"));
    got.listed += str_eq(text, S("listed"));
    got.not_listed += str_eq(text, S("not listed"));
    got.more += str_eq(text, S("more"));
    got.refused += str_eq(text, S("refused"));
    if (str_starts(text, S("BAD"))) {
        bad++;
        printf("  " STR_FMT "\n", STR_ARG(text));
    }
}

/**
 * PageHost.url: no frame changes the address of the tab.
 * @param ud (void*)
 * @param url (Str)
 * @return (void)
 */
static void h_url(void* ud, Str url) { got.stolen += str_find(url, S("//b.")) >= 0; }

/**
 * PageHost.dialog: a frame of another site has no say.
 * @param ud (void*)
 * @param kind (int)
 * @param msg (Str)
 * @param deflt (Str)
 * @param out (Buf*)
 * @return (int)
 */
static int h_dialog(void* ud, int kind, Str msg, Str deflt, Buf* out) {
    got.dialogs++;
    return 0;
}

/**
 * PageHost.status: words about a link count.
 * @param ud (void*)
 * @param text (Str)
 * @return (void)
 */
static void h_status(void* ud, Str text) { got.words += text.n > 0; }

/**
 * PageHost.pads.
 * @param ud (void*)
 * @param out (PadState*)
 * @return (u32)
 */
static u32 h_pads(void* ud, PadState* out) {
    got.pads++;
    return 0;
}

/**
 * PageHost.print.
 * @param ud (void*)
 * @param p (Page*)
 * @return (void)
 */
static void h_print(void* ud, Page* p) { got.prints++; }

/**
 * PageHost.pip.
 * @param ud (void*)
 * @param id (Element*)
 * @param f (struct MediaFrame*)
 * @return (void)
 */
static void h_pip(void* ud, Element* id, struct MediaFrame* f) { got.films += f != NULL; }

/**
 * PageHost.outside.
 * @param ud (void*)
 * @param by (Str)
 * @param url (Str)
 * @return (void)
 */
static void h_outside(void* ud, Str by, Str url) { got.outside++; }

/**
 * PageHost.block: the filter lists of the user hold for WebSockets of frames too.
 * @param ud (void*)
 * @param url (Str)
 * @param dest (Str)
 * @return (bool)
 */
static bool h_block(void* ud, Str url, Str dest) {
    got.sockets += str_eq(dest, S("websocket"));
    return str_eq(dest, S("websocket"));
}

/**
 * PageHost.storage_access: the user says no.
 * @param ud (void*)
 * @param embedded (Str)
 * @param top (Str)
 * @return (bool)
 */
static bool h_storage_access(void* ud, Str embedded, Str top) {
    got.cookies++;
    return false;
}

/**
 * PageHost.close of a window that was opened: it is counted, and stays.
 * @param ud (void*)
 * @return (void)
 */
static void h_close(void* ud) { got.closed++; }

/**
 * PageHost.open: one window at a time.
 * @param ud (void*)
 * @param url (Str)
 * @param target (Str)
 * @param foreground (bool)
 * @return (Page*) or NULL
 */
static Page* h_open(void* ud, Str url, Str target, bool foreground) {
    static const PageHost plain = {.console = h_console, .url = h_url, .close = h_close};
    if (popup)
        return NULL;
    return popup = page_new(B, &plain, 100, 100, 1);
}

/**
 * Close the window that was opened.
 * @return (void)
 */
static void drop_popup(void) {
    if (popup)
        page_free(popup);
    popup = NULL;
}

static const PageHost host = {.console        = h_console,
                              .open           = h_open,
                              .url            = h_url,
                              .dialog         = h_dialog,
                              .status         = h_status,
                              .pads           = h_pads,
                              .print          = h_print,
                              .pip            = h_pip,
                              .outside        = h_outside,
                              .block          = h_block,
                              .storage_access = h_storage_access};

/**
 * Give both tabs some time, and look at them.
 * @param ms (int)
 * @return (void)
 */
static void run_for(int ms) {
    Surface* s = surface_new(100, 100);
    for (const f64 end = now_ms() + ms; now_ms() < end;) {
        page_step(tab, 2);
        page_step(other, 2);
        if (popup)
            page_step(popup, 2);
        page_paint(tab, s);
        usleep(500);
    }
    surface_free(s);
}

/**
 * Load the page of an attack in the first tab and wait until the frame has done its part.
 * @param path (const char*)
 * @return (void)
 */
static void load(const char* path) {
    const bool brief = path[2] == 'g';
    char url[100];
    memset(&got, 0, sizeof got);
    snprintf(url, sizeof url, "http://a.localhost:%d%s", srv_port, path);
    page_navigate(tab, str_c(url));
    for (int i = 0; i < 200 && !(got.landed && (brief || got.in_frame)); i++)
        run_for(10);
    CHECK(got.landed && (brief || got.in_frame));
    run_for(150);
}

/**
 * Return how many frames of the first tab have a process.
 * @return (int)
 */
static int frames(void) {
    i64 all[8];
    return page_frame_processes(tab, all, 8);
}

/**
 * Each attack by itself.
 * @return (void)
 */
static void test_attacks(void) {
    load("/pt");
    CHECK(frames() == 1 && page_is_far(tab) && bad == 0);
    load("/po");
    CHECK(frames() == 0 && page_is_far(tab) && bad == 0);
    load("/pc");
    CHECK(frames() == 0 && page_is_far(tab));
    load("/pf");
    CHECK(frames() == 0 && page_is_far(tab));
    load("/pd");
    CHECK(frames() == 1 && !got.dialogs && !got.words);
    load("/pw");
    CHECK(frames() == 1 && page_is_far(tab) && bad == 0);
    load("/pk");
    CHECK(page_is_far(tab) && got.null > 0 && bad == 0);
    load("/pg");
    CHECK(frames() == 0 && page_is_far(tab) && bad == 0);
    load("/ps");
    CHECK(page_is_far(tab) && !got.stolen && bad == 0);
    load("/px");
    const Page* in = page_in_frame(tab, FRAME);
    CHECK(in && in->sandbox == (SB_ON | SB_SCRIPTS));
}

/**
 * The document of another site does not come to a renderer that asks for it without a frame, for a
 * page that there is not, or while its page is left.
 * @return (void)
 */
static void test_thieves(void) {
    static const char* const path[] = {"/pn", "/pu", "/pl"};
    char url[100];
    for (size_t i = 0; i < ARRAY_LEN(path); i++) {
        memset(&got, 0, sizeof got);
        snprintf(url, sizeof url, "http://a.localhost:%d%s", srv_port, path[i]);
        page_navigate(tab, str_c(url));
        run_for(300);
        snprintf(url, sizeof url, "http://a.localhost:%d/idle", srv_port);
        page_navigate(tab, str_c(url));
        run_for(300);
        CHECK(page_is_far(tab) && !bad);
        CHECK(got.refused || i == 2);
    }
}

/**
 * A press goes to a frame once, and only where the user sees that.
 * @return (void)
 */
static void test_presses(void) {
    load("/pm");
    page_mouse_button(tab, &(MouseInfo){.x = 10, .y = 10, .detail = 1}, true);
    run_for(100);
    CHECK(got.page_press == 1 && got.press == 1);
    page_mouse_button(tab, &(MouseInfo){.x = 80, .y = 80, .detail = 1}, true);
    run_for(100);
    CHECK(got.page_press == 2 && got.press == 1);
}

/**
 * A frame gets after a click what the page around it has not taken away, and nothing else.
 * @return (void)
 */
static void test_powers(void) {
    static const char* const path[] = {"/ph", "/pj"};
    page_focus(tab, true);
    for (int free = 0; free < 2; free++) {
        load(path[free]);
        page_mouse_button(tab, &(MouseInfo){.x = 10, .y = 10, .detail = 1}, true);
        run_for(200);
        CHECK(got.press == 1 && frames() == 1 && bad == 0);
        CHECK(got.sockets == 1 && !got.pads);
        CHECK(got.prints == free && got.films == free);
        CHECK(got.outside == free && got.cookies == free);
    }
}

/**
 * What a frame of another site says of its own field does not decide what it is given: the browser
 * knows that it is another site.
 * @return (void)
 */
static void test_fields(void) {
    static const Str values[FILL__N] = {[FILL_STREET]      = S("Street 1"),
                                        [FILL_CARD_NUMBER] = S("4111111111111111")};
    static const char* const path[]  = {"/py", "/pe"};
    FillSpot spot;
    page_focus(tab, true);
    for (int address = 0; address < 2; address++) {
        load(path[address]);
        page_mouse_button(tab, &(MouseInfo){.x = 10, .y = 10, .detail = 1}, true);
        run_for(200);
        const bool found = page_fill_at(tab, &spot);
        CHECK(found && spot.card == !address && spot.foreign == !address &&
              spot.barred == (bool)address);
        if (found)
            page_fill(tab, &spot, values);
        LoginSpot login = {.code = !address};
        const Str own   = str_c(spot.origin);
        memcpy(login.origin, own.p, MIN(own.n, sizeof login.origin - 1));
        CHECK(!page_code_fill(tab, &login, S("123456")));
        CHECK(!page_login_fill(tab, &login, S("ann"), S("pw"), false));
        run_for(100);
        CHECK(!bad);
    }
}

/**
 * Press the mouse somewhere in the first tab.
 * @param xy (f32) CSS px from the left and the top
 * @return (void)
 */
static void press_at(f32 xy) {
    page_mouse_button(tab, &(MouseInfo){.x = xy, .y = xy, .detail = 1}, true);
    run_for(100);
}

/**
 * Type into the first tab and tell who got it.
 * @param frame (bool)
 * @return (bool) it was the frame, or the page around it, and only that
 */
static bool types_into(bool frame) {
    got.frame_text = got.page_text = 0;
    page_insert_text(tab, S("password"), false);
    run_for(100);
    return got.frame_text == frame && got.page_text == !frame;
}

/**
 * A frame takes the keys only after the user acted in it, and not from a page used since then; the
 * page around it may give them.
 * @return (void)
 */
static void test_keys(void) {
    page_focus(tab, true);
    load("/pq");
    CHECK(frames() == 1 && types_into(false));
    press_at(10);
    CHECK(types_into(true));
    press_at(80);
    CHECK(types_into(false));
    load("/py");
    CHECK(frames() == 1 && types_into(true));
}

/**
 * A frame hears of the service workers of its site below the pages that it is in, and of no other
 * page that has some; when it comes into such a page it hears that there are more.
 * @return (void)
 */
static void test_workers(void) {
    char url[100];
    memset(&got, 0, sizeof got);
    snprintf(url, sizeof url, "http://b.localhost:%d/fvkeepown", srv_port);
    page_navigate(other, str_c(url));
    run_for(300);
    CHECK(got.listed == 1 && !got.not_listed);
    snprintf(url, sizeof url, "http://localhost:%d/idle", srv_port);
    page_navigate(other, str_c(url));
    run_for(300);
    load("/pv");
    CHECK(frames() == 1 && got.not_listed == 1 && !got.listed);
    load("/pvkeep");
    CHECK(frames() == 1 && got.listed == 1 && !got.not_listed);
    snprintf(url, sizeof url, "http://a.localhost:%d/idle", srv_port);
    page_navigate(tab, str_c(url));
    run_for(300);
    memset(&got, 0, sizeof got);
    snprintf(url, sizeof url, "http://localhost:%d/pv", srv_port);
    page_navigate(other, str_c(url));
    run_for(500);
    CHECK(got.not_listed == 1 && !got.listed && !got.more);
    load("/pv");
    CHECK(got.more >= 1 && got.listed >= 1);
    snprintf(url, sizeof url, "http://localhost:%d/idle", srv_port);
    page_navigate(other, str_c(url));
    run_for(300);
    CHECK(!bad);
}

/**
 * A window that a frame opens and sends to another site is in the process of that site, and only
 * the renderer that has opened it can do anything to it.
 * @return (void)
 */
static void test_windows(void) {
    i64 in = 0;
    load("/pr");
    press_at(10);
    run_for(400);
    CHECK(page_frame_processes(tab, &in, 1) == 1 && in);
    CHECK(popup && page_is_far(popup));
    CHECK(page_process(popup) != in && page_process(popup) != page_process(tab));
    press_at(80);
    run_for(300);
    CHECK(!got.closed && !got.stolen && !bad);
    CHECK(popup && str_find(page_url(popup)->href, S("/alone")) >= 0);
    CHECK(str_find(page_url(tab)->href, S("/pr")) >= 0);
    press_at(10);
    run_for(200);
    CHECK(got.closed == 1 && frames() == 1);
    drop_popup();
    run_for(50);
    CHECK(frames() == 1 && page_is_far(tab));
}

/**
 * Both sides say anything for a while.
 * @param seconds (int)
 * @return (void)
 */
static void test_liars(int seconds) {
    char url[100];
    int rounds = 0, had = 0;
    snprintf(url, sizeof url, "http://a.localhost:%d/pz", srv_port);
    for (const f64 end = now_ms() + seconds * 1000; now_ms() < end; rounds++) {
        if (rounds % 8 == 7) {
            page_free(tab);
            tab = page_new(B, &host, 100, 100, 1);
        }
        if (rounds % 3)
            drop_popup();
        page_navigate(tab, str_c(url));
        for (int i = 0; i < 20 && !frames(); i++)
            run_for(10);
        had += frames();
        run_for(60);
        page_mouse_button(tab, &(MouseInfo){.x = 10, .y = 10}, rounds % 2);
        page_insert_text(tab, S("secret"), false);
        int index = 0;
        page_find(tab, S("x"), true, false, &index);
        page_tab_out(tab, rounds % 2);
        page_focus(tab, rounds % 3);
        page_resize(tab, 100 + rounds % 2, 100, 1);
    }
    printf("  %d rounds of lies, %d frames\n", rounds, had);
    CHECK(!seconds || had > 0);
    CHECK(bad == 0);
}

/**
 * Be the child, or test.
 * @param argc (int)
 * @param argv (char**)
 * @return (int)
 */
int main(int argc, char** argv) {
    static const SbWork works[] = {{SB_RENDERER_JIT, &renderer_page_protocol, attacker, NULL}};
    char url[100];
    liar_protocol = &renderer_page_protocol;
    liar_block    = likely;
    liar_text     = said;
    if (argc == 2 && !strncmp(argv[1], "--sandbox", 9))
        return sandbox_child_main(argc, argv, works, ARRAY_LEN(works));
    srv_start(routes);
    CHECK(use_own_copy(argv[0]));
    B = browser_new(&(BrowserConfig){.insecure_test_mode = true});
    browser_use_processes(B, true);
    browser_split_frames(B, true);
    tab   = page_new(B, &host, 100, 100, 1);
    other = page_new(B, &host, 100, 100, 1);
    snprintf(url, sizeof url, "http://localhost:%d/idle", srv_port);
    page_navigate(other, str_c(url));
    log_level = argc > 2 ? LOG_WARN : LOG_ERROR;
    run_for(300);
    test_attacks();
    test_thieves();
    test_presses();
    test_powers();
    test_fields();
    test_keys();
    test_workers();
    test_windows();
    test_liars(argc > 1 ? atoi(argv[1]) : 6);
    drop_popup();
    page_free(tab);
    page_free(other);
    browser_free(B);
    sandbox_cool();
    TEST_DONE();
}
