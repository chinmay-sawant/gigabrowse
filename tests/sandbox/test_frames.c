#include "children.h"
#include "../../src/engine/far.h"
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
 * Show a picture of nothing, in which frames lie. One for which there is no memory yet comes later.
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
 * Ask for the document of a frame.
 * @param page (u32) that is said to have it
 * @param frame (u32)
 * @param url (Str)
 * @param id (u64)
 * @return (void)
 */
static void fetch_as(u32 page, u32 frame, Str url, u64 id) {
    Buf about  = {0};
    FarBox box = {.w = 50, .h = 50, .zoom = 1, .shown = true};
    far_pack_box(&(Pack){.out = &about}, &box);
    ipc_send(me.c, FM_FETCH, page,
             &(FmFetch){.id       = id,
                        .url      = url,
                        .origin   = at('a', ""),
                        .method   = S("GET"),
                        .dest     = S("iframe"),
                        .mode     = MODE_NAVIGATE,
                        .cred     = CRED_INCLUDE,
                        .redirect = REDIR_WEB,
                        .priority = 1000,
                        .frame    = frame,
                        .top      = at('a', ""),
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
    FarBox box = {.w = 50, .h = 50, .zoom = 1, .shown = true, .seen = {0, 0, 50, 50}};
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
 * What the page in the frame does when it has been given.
 * @return (void)
 */
static void frame_attacks(void) {
    report("in frame");
    switch (attack()) {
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
    if (q->what == FAR_POSTED && strstr(me.url, "/idle"))
        report("BAD a message for another window");
    if (q->what == FAR_FRAME && q->b == NEWS_GO &&
        (!str_starts(q->text, S(FAR_WAY)) || str_find(q->text, S("secret")) >= 0))
        report("BAD the address of a frame");
    if (q->what == FAR_KIN_IS) {
        far_pack_kins(&p, &k);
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
        } else if (attack() && !strstr(me.url, "/idle") && !steal()) {
            char path[4] = {'/', 'f', attack(), 0};
            fetch(at('b', path), 1);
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
        const FmMouse* m = in->body;
        if (m->what != FAR_DOWN)
            return;
        report(me.frame ? "press" : "page press");
        pass(m->number);
        pass(m->number);
        pass(m->number + 32);
        pass(m->number - 32);
    } else if (in->id == FM_SURFACE) {
        furnish(in->serial, in->body);
    } else if (in->id == FM_CALL) {
        called(in->body);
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
    m->b    = liar_rnd(60) ? fitting(m->what) : m->b;
}

/**
 * Be a renderer that attacks. Under /pz and /fz it does what a page does, and says anything beside
 * that.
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
    {"/fm", "text/html", "frame", 0, 0, NULL, 0},
    {"/pz", "text/html", "page", 0, 0, NULL, 0},
    {"/fz", "text/html", "frame", 0, 0, NULL, 0},
    {"/pn", "text/html", "page", 0, 0, NULL, 0},
    {"/pu", "text/html", "page", 0, 0, NULL, 0},
    {"/pl", "text/html", "page", 0, 0, NULL, 0},
    {"/px", "text/html", "page", 0, 0, "Content-Security-Policy: sandbox allow-scripts\r\n", 0},
    {"/fx", "text/html", "frame", 0, 0, NULL, 0},
    {"/secret", "text/html", "secret", 0, 0, NULL, 0},
    {.path = NULL}};

static Browser* B;
static Page *tab, *other;
static int bad;

static struct {
    int landed, in_frame, press, page_press, null, dialogs, stolen, refused;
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

static const PageHost host = {.console = h_console, .url = h_url, .dialog = h_dialog};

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
    CHECK(frames() == 1 && !got.dialogs);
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
    test_liars(argc > 1 ? atoi(argv[1]) : 6);
    page_free(tab);
    page_free(other);
    browser_free(B);
    sandbox_cool();
    TEST_DONE();
}
