#include "internal.h"
#include "pdfread.h"
#include "text.h"
#include "../gfx/internal.h"
#include <math.h>
#include <openssl/evp.h>

enum {
    MSG_OPEN,
    MSG_ASK,
    MSG_WANT_ROOM,
    MSG_ROOM,
    MSG_TOLD,
    MSG_DRAW,
    MSG_STOP,
    MSG_DRAWN,
    MSG_FONT_ASK,
    MSG_FONT_GIVE,
    INLINE_MAX   = 512 << 10,
    PAGES_MAX    = 1 << 23,
    TEXT_MAX     = 1 << 20,
    JOBS_MAX     = 8,
    SLICE_MS     = 8,
    SHOW_MS      = 150,
    ANSWER_MS    = 60000,
    LOOK_MS      = 100,
    LINKS_MAX    = 20000,
    CONTENTS_MAX = 100000
};

#define FILE_MAX (4ull << 30)
#define ANSWER_MAX (1ull << 30)

typedef enum {
    ASK_UNLOCK,
    ASK_TITLE,
    ASK_TEXT,
    ASK_LINKS,
    ASK_CONTENTS,
    ASK_FIELDS,
    ASK_SET,
    ASK_SAVE,
    ASK_COUNT
} AskWhat;

typedef struct Memory {
    IpcShared memory;
} Memory;

typedef struct Ask {
    u32 what, n;
    u32 most;
    Str text;
} Ask;

typedef struct WantRoom {
    u64 n;
} WantRoom;

typedef struct Told {
    bool ok, in_room;
    u64 n;
    Str data;
} Told;

typedef struct Draw {
    u32 serial, page, w, h, paper;
    u32 a, b, c, d, e, f;
    IpcShared pixels;
} Draw;

typedef struct Serial {
    u32 serial;
} Serial;

#define BITS(T, m) IPC_NUM(T, m, UINT32_MAX)

static const IpcMessage messages[] = {
    [MSG_OPEN] = IPC_MESSAGE(Memory, IPC_BROKER, IPC_MEMORY(Memory, memory, FILE_MAX)),
    [MSG_ASK] =
        IPC_MESSAGE(Ask, IPC_BROKER, IPC_NUM(Ask, what, ASK_COUNT - 1), IPC_NUM(Ask, n, UINT32_MAX),
                    IPC_NUM(Ask, most, UINT32_MAX), IPC_BLOB(Ask, text, INLINE_MAX)),
    [MSG_WANT_ROOM] = IPC_MESSAGE(WantRoom, IPC_CHILD, IPC_NUM(WantRoom, n, ANSWER_MAX)),
    [MSG_ROOM]      = IPC_MESSAGE(Memory, IPC_BROKER, IPC_MEMORY(Memory, memory, ANSWER_MAX)),
    [MSG_TOLD]      = IPC_MESSAGE(Told, IPC_CHILD, IPC_NUM(Told, ok, 1), IPC_NUM(Told, in_room, 1),
                                  IPC_NUM(Told, n, ANSWER_MAX), IPC_BLOB(Told, data, INLINE_MAX)),
    [MSG_DRAW]  = IPC_MESSAGE(Draw, IPC_BROKER, BITS(Draw, serial), IPC_NUM(Draw, page, PAGES_MAX),
                              IPC_NUM(Draw, w, 32767), IPC_NUM(Draw, h, 32767), BITS(Draw, paper),
                              BITS(Draw, a), BITS(Draw, b), BITS(Draw, c), BITS(Draw, d),
                              BITS(Draw, e), BITS(Draw, f), IPC_MEMORY(Draw, pixels, 1ull << 30)),
    [MSG_STOP]  = IPC_MESSAGE(Serial, IPC_BROKER, BITS(Serial, serial)),
    [MSG_DRAWN] = IPC_MESSAGE(Serial, IPC_CHILD, BITS(Serial, serial)),
    [MSG_FONT_ASK]  = SB_FONT_ASK,
    [MSG_FONT_GIVE] = SB_FONT_GIVE,
};

const IpcProtocol pdffile_protocol = {"pdf", messages, ARRAY_LEN(messages)};

/**
 * Append a number.
 * @param b (Buf*)
 * @param v (u32)
 * @return (void)
 */
static void put_num(Buf* b, u32 v) { buf_put(b, &v, sizeof v); }

/**
 * Append a length or a place.
 * @param b (Buf*)
 * @param v (f32)
 * @return (void)
 */
static void put_real(Buf* b, f32 v) { buf_put(b, &v, sizeof v); }

/**
 * Append a rectangle.
 * @param b (Buf*)
 * @param r (Rect)
 * @return (void)
 */
static void put_rect(Buf* b, Rect r) { buf_put(b, &r, sizeof r); }

/**
 * Append a string, cut to what the broker takes.
 * @param b (Buf*)
 * @param s (Str)
 * @return (void)
 */
static void put_text(Buf* b, Str s) {
    s = str_sub(s, 0, TEXT_MAX);
    put_num(b, (u32)s.n);
    buf_puts(b, s);
}

typedef struct Reader {
    Str left;
    bool bad;
    Arena* mem;
} Reader;

/**
 * Copy the next n bytes; zeros, and bad, when there are fewer.
 * @param r (Reader*)
 * @param to (void*)
 * @param n (size_t)
 * @return (void)
 */
static void take(Reader* r, void* to, size_t n) {
    memset(to, 0, n);
    if (n > r->left.n) {
        r->bad  = true;
        r->left = S("");
        return;
    }
    memcpy(to, r->left.p, n);
    r->left = str_sub(r->left, n, r->left.n);
}

/**
 * Read a number that is at most `most`.
 * @param r (Reader*)
 * @param most (u32)
 * @return (u32)
 */
static u32 get_num(Reader* r, u32 most) {
    u32 v;
    take(r, &v, sizeof v);
    r->bad |= v > most;
    return r->bad ? 0 : v;
}

/**
 * Read a finite number; NAN stays what it is where that has a meaning.
 * @param r (Reader*)
 * @param may_be_nan (bool)
 * @return (f32)
 */
static f32 get_real(Reader* r, bool may_be_nan) {
    f32 v;
    take(r, &v, sizeof v);
    r->bad |= !(isfinite(v) || (may_be_nan && isnan(v)));
    return v;
}

/**
 * Read a rectangle.
 * @param r (Reader*)
 * @return (Rect)
 */
static Rect get_rect(Reader* r) {
    Rect a;
    a.x = get_real(r, false);
    a.y = get_real(r, false);
    a.w = get_real(r, false);
    a.h = get_real(r, false);
    return a;
}

/**
 * Read a string into the memory of the reader, with sound UTF-8 in place of what is none.
 * @param r (Reader*)
 * @return (Str)
 */
static Str get_text(Reader* r) {
    const u32 n = get_num(r, TEXT_MAX);
    if (r->bad || n > r->left.n) {
        r->bad = true;
        return S("");
    }
    const Str raw = str_sub(r->left, 0, n);
    r->left       = str_sub(r->left, n, r->left.n);
    Buf clean     = {0};
    for (const char *p = raw.p, *end = raw.p + raw.n; p < end;)
        buf_put_cp(&clean, utf8_next(&p, end));
    const Str out = arena_str(r->mem, buf_str(&clean));
    buf_free(&clean);
    return out;
}

typedef struct Job {
    PdfRender* r;
    Surface* s;
    IpcShm pixels;
    u32 serial;
    f64 shown;
} Job;

typedef struct Work {
    IpcChannel* c;
    PdfFile* d;
    Job jobs[JOBS_MAX];
    int njobs;
} Work;

/**
 * Send an answer, in memory of the broker when it is long.
 * @param c (IpcChannel*)
 * @param ok (bool)
 * @param data (Str)
 * @return (bool)
 */
static bool tell(IpcChannel* c, bool ok, Str data) {
    IpcIncoming in;
    IpcShm room;
    if (data.n <= INLINE_MAX)
        return ipc_send(c, MSG_TOLD, 0, &(Told){.ok = ok, .n = data.n, .data = data});
    if (data.n > ANSWER_MAX)
        return ipc_send(c, MSG_TOLD, 0, &(Told){0});
    if (!ipc_send(c, MSG_WANT_ROOM, 0, &(WantRoom){data.n}) ||
        ipc_await(c, MSG_ROOM, &in, -1) != IPC_GOT ||
        !ipc_shm_open(&room, &((const Memory*)in.body)->memory, true))
        return false;
    ipc_shm_write(&room, 0, data.p, data.n);
    ipc_shm_free(&room);
    return ipc_send(c, MSG_TOLD, 0, &(Told){.ok = ok, .in_room = true, .n = data.n});
}

/**
 * Write down how many pages there are and how large they are.
 * @param d (PdfFile*)
 * @param status (PdfStatus)
 * @param b (Buf*)
 * @return (void)
 */
static void put_pages(PdfFile* d, PdfStatus status, Buf* b) {
    const int n = d ? pdf_page_count(d) : 0;
    put_num(b, status);
    put_num(b, (u32)n);
    for (int i = 0; i < n; i++) {
        f32 w, h;
        pdf_page_size(d, i, &w, &h);
        put_real(b, w);
        put_real(b, h);
    }
}

/**
 * Write down where a link goes.
 * @param b (Buf*)
 * @param to (const PdfDest*)
 * @return (void)
 */
static void put_dest(Buf* b, const PdfDest* to) {
    put_num(b, (u32)(to->page + 1));
    put_real(b, to->x);
    put_real(b, to->y);
    put_text(b, to->uri);
}

/**
 * Write down the text of a page.
 * @param d (PdfFile*)
 * @param page (int)
 * @param b (Buf*)
 * @return (void)
 */
static void put_page_text(PdfFile* d, int page, Buf* b) {
    PdfText* t = pdf_text(d, page);
    put_num(b, (u32)t->text.n);
    buf_puts(b, buf_str(&t->text));
    put_num(b, (u32)t->n);
    for (int i = 0; i < t->n; i++) {
        put_num(b, t->c[i].off);
        put_rect(b, t->c[i].r);
    }
    pdf_text_free(t);
}

/**
 * Write down the links of a page.
 * @param d (PdfFile*)
 * @param page (int)
 * @param most (int)
 * @param b (Buf*)
 * @return (void)
 */
static void put_links(PdfFile* d, int page, int most, Buf* b) {
    PdfLink* l  = xcalloc((size_t)most + 1, sizeof *l);
    const int n = pdf_links(d, page, l, most);
    put_num(b, (u32)n);
    for (int i = 0; i < n; i++) {
        put_rect(b, l[i].r);
        put_dest(b, &l[i].to);
    }
    free(l);
}

/**
 * Write down the outline.
 * @param d (PdfFile*)
 * @param b (Buf*)
 * @return (void)
 */
static void put_contents(PdfFile* d, Buf* b) {
    const PdfOutline* o;
    const int n = MIN(pdf_contents(d, &o), CONTENTS_MAX);
    put_num(b, (u32)n);
    for (int i = 0; i < n; i++) {
        put_text(b, o[i].title);
        put_num(b, (u32)MAX(o[i].level, 0));
        put_dest(b, &o[i].to);
    }
}

/**
 * Write down the fields of a page.
 * @param d (PdfFile*)
 * @param page (int)
 * @param most (int)
 * @param b (Buf*)
 * @return (void)
 */
static void put_fields(PdfFile* d, int page, int most, Buf* b) {
    PdfField* f = xcalloc((size_t)most + 1, sizeof *f);
    const int n = pdf_fields(d, page, f, most);
    put_num(b, (u32)n);
    for (int i = 0; i < n; i++) {
        const u32 flags = f[i].multiline | f[i].password << 1 | f[i].read_only << 2 |
                          f[i].editable << 3 | f[i].list << 4;
        put_num(b, f[i].kind);
        put_rect(b, f[i].r);
        put_num(b, f[i].id);
        put_num(b, f[i].widget);
        put_text(b, f[i].value);
        put_text(b, f[i].on);
        put_num(b, (u32)f[i].noptions);
        for (int k = 0; k < f[i].noptions; k++)
            put_text(b, f[i].options[k]);
        put_num(b, (u32)MAX(f[i].max_len, 0));
        put_real(b, f[i].size);
        put_num(b, (u32)f[i].align);
        put_num(b, flags);
    }
    free(f);
}

/**
 * Answer a question about the file.
 * @param w (Work*)
 * @param q (const Ask*)
 * @return (bool)
 */
static bool do_ask(Work* w, const Ask* q) {
    PdfFile* d     = w->d;
    const int page = (int)MIN(q->n, (u32)PAGES_MAX), most = (int)MIN(q->most, (u32)LINKS_MAX);
    Buf b   = {0};
    bool ok = d != NULL;
    if (ok && q->what == ASK_UNLOCK) {
        ok = pdf_unlock(d, q->text);
        put_pages(d, PDF_OK, &b);
    } else if (ok && q->what == ASK_TITLE) {
        put_text(&b, pdf_title(d));
    } else if (ok && q->what == ASK_TEXT) {
        put_page_text(d, page, &b);
    } else if (ok && q->what == ASK_LINKS) {
        put_links(d, page, most, &b);
    } else if (ok && q->what == ASK_CONTENTS) {
        put_contents(d, &b);
    } else if (ok && q->what == ASK_FIELDS) {
        put_fields(d, page, most, &b);
    } else if (ok && q->what == ASK_SET) {
        pdf_set_field(d, q->n, q->text);
    } else if (ok && q->what == ASK_SAVE) {
        ok = pdf_save(d, &b);
    }
    ok = tell(w->c, ok, buf_str(&b));
    buf_free(&b);
    return ok;
}

/**
 * Give up a drawing, or be done with it.
 * @param w (Work*)
 * @param i (int)
 * @return (void)
 */
static void drop_job(Work* w, int i) {
    pdf_render_free(w->jobs[i].r);
    surface_free(w->jobs[i].s);
    ipc_shm_free(&w->jobs[i].pixels);
    w->njobs--;
    memmove(w->jobs + i, w->jobs + i + 1, (size_t)(w->njobs - i) * sizeof *w->jobs);
}

/**
 * Let the broker see what is drawn so far.
 * @param j (Job*)
 * @return (void)
 */
static void show(Job* j) {
    const size_t row = (size_t)j->s->w * 4;
    for (int y = 0; y < j->s->h; y++)
        ipc_shm_write(&j->pixels, (u64)y * row, j->s->px + (size_t)y * (size_t)j->s->stride, row);
    j->shown = now_ms();
}

/**
 * Return the number that has these bits.
 * @param v (u32)
 * @return (f32)
 */
static f32 real(u32 v) {
    f32 f;
    memcpy(&f, &v, sizeof f);
    return f;
}

/**
 * Begin to draw a page.
 * @param w (Work*)
 * @param q (const Draw*)
 * @return (bool)
 */
static bool begin(Work* w, const Draw* q) {
    Job j = {.serial = q->serial, .shown = now_ms()};
    if (!w->d || w->njobs == JOBS_MAX || !ipc_shm_open(&j.pixels, &q->pixels, true))
        return false;
    j.s = surface_new((int)q->w, (int)q->h);
    if (!j.s || j.pixels.n < (u64)q->w * q->h * 4)
        return false;
    for (size_t i = 0; i < (size_t)j.s->h * (size_t)j.s->stride; i++)
        j.s->px[i] = q->paper;
    const Mat m         = {real(q->a), real(q->b), real(q->c), real(q->d), real(q->e), real(q->f)};
    j.r                 = pdf_render_new(w->d, (int)q->page, m, j.s);
    w->jobs[w->njobs++] = j;
    return true;
}

/**
 * Go on with the oldest drawing.
 * @param w (Work*)
 * @return (bool)
 */
static bool go_on(Work* w) {
    Job* j          = &w->jobs[0];
    const bool done = pdf_render_step(j->r, SLICE_MS);
    if (done || now_ms() - j->shown > SHOW_MS)
        show(j);
    if (!done)
        return true;
    const u32 serial = j->serial;
    drop_job(w, 0);
    return ipc_send(w->c, MSG_DRAWN, 0, &(Serial){serial});
}

/**
 * Open the file, which stays in the memory it came in.
 * @param w (Work*)
 * @param m (const Memory*)
 * @return (bool)
 */
static bool open_file(Work* w, const Memory* m) {
    IpcShm file;
    PdfStatus status = PDF_DAMAGED;
    Buf b            = {0};
    if (w->d || !ipc_shm_open(&file, &m->memory, false))
        return false;
    Buf bytes = {0};
    buf_put(&bytes, file.p, file.n);
    ipc_shm_free(&file);
    w->d = pdf_open(&bytes, &status);
    put_pages(w->d, status, &b);
    const bool ok = tell(w->c, true, buf_str(&b));
    buf_free(&b);
    return ok;
}

/**
 * Read a file for the broker until it goes away.
 * @param c (IpcChannel*)
 * @return (void)
 */
void pdffile_run(IpcChannel* c) {
    Work w = {.c = c};
    IpcIncoming in;
    text_init();
    sb_fonts_install(c, MSG_FONT_ASK, MSG_FONT_GIVE);
    for (bool ok = true; ok;) {
        const IpcResult r = ipc_recv(c, &in, w.njobs ? 0 : -1);
        if (r == IPC_NOTHING) {
            ok = go_on(&w);
        } else if (r != IPC_GOT) {
            ok = false;
        } else if (in.id == MSG_OPEN) {
            ok = open_file(&w, in.body);
        } else if (in.id == MSG_ASK) {
            Ask q      = *(const Ask*)in.body;
            char* text = str_dupz(q.text);
            q.text     = str_n(text, q.text.n);
            ok         = do_ask(&w, &q);
            free(text);
        } else if (in.id == MSG_DRAW) {
            ok = begin(&w, in.body);
        } else {
            for (int i = w.njobs; i-- > 0;)
                if (in.id == MSG_STOP && w.jobs[i].serial == ((const Serial*)in.body)->serial)
                    drop_job(&w, i);
        }
    }
}

/**
 * Ask what cannot be asked inside: how many threads are worth it, and OpenSSL what this processor
 * can do.
 * @return (void)
 */
void pdffile_before(void) {
    u8 digest[EVP_MAX_MD_SIZE];
    par_width();
    EVP_Digest("", 0, digest, NULL, EVP_sha256(), NULL);
}

typedef struct AwayDraw AwayDraw;

typedef struct Away {
    SbProcess* process;
    IpcShm file;
    IpcShm room;
    f32* sizes;
    int pages;
    bool locked, changed, title_known, contents_known;
    Str title;
    VEC(PdfOutline) contents;
    Arena mem;
    VEC(AwayDraw*) draws;
    u32 serial;
    f64 looked;
} Away;

struct AwayDraw {
    Away* a;
    Surface* target;
    IpcShm pixels;
    u32 serial;
    f64 since, shown;
    bool ready;
};

/**
 * End the child for good. What was read so far stays, and nothing more comes.
 * @param a (Away*)
 * @return (void)
 */
static void give_up(Away* a) {
    if (a->process)
        LOGW("sandbox", "a PDF reader fell over a file: %s", ipc_why(sandbox_channel(a->process)));
    sandbox_end(a->process);
    a->process = NULL;
}

/**
 * Take care of what a child may say at any time; false when it may not say this.
 * @param a (Away*)
 * @param in (const IpcIncoming*)
 * @return (bool)
 */
static bool aside(Away* a, const IpcIncoming* in) {
    if (in->id == MSG_FONT_ASK)
        return sb_fonts_give(a->process, in->body, MSG_FONT_GIVE);
    if (in->id != MSG_DRAWN)
        return false;
    for (size_t i = 0; i < a->draws.n; i++)
        a->draws.p[i]->ready |= a->draws.p[i]->serial == ((const Serial*)in->body)->serial;
    return true;
}

/**
 * Tell whether the child has taken more memory than any file should need.
 * @param a (Away*)
 * @return (bool)
 */
static bool too_large(Away* a) {
    if (now_ms() - a->looked < LOOK_MS)
        return false;
    a->looked = now_ms();
    return sandbox_footprint(a->process) > sandbox_limits[SB_PDF].memory;
}

/**
 * Wait for the answer to a question; its data stays until the next one, in *out.
 * @param a (Away*)
 * @param out (Buf*)
 * @return (bool) false when there is none or it says no
 */
static bool answer(Away* a, Buf* out) {
    const f64 end = now_ms() + ANSWER_MS;
    IpcIncoming in;
    for (;;) {
        const IpcResult r = ipc_recv(sandbox_channel(a->process), &in, LOOK_MS);
        if ((r != IPC_GOT && r != IPC_NOTHING) || now_ms() > end || too_large(a))
            break;
        if (r == IPC_NOTHING)
            continue;
        if (in.id == MSG_WANT_ROOM) {
            const u64 n = ((const WantRoom*)in.body)->n;
            ipc_shm_free(&a->room);
            if (!n || !ipc_shm_new(&a->room, n, true) ||
                !ipc_send(sandbox_channel(a->process), MSG_ROOM, 0,
                          &(Memory){ipc_shm_share(&a->room)}))
                break;
            continue;
        }
        if (in.id != MSG_TOLD) {
            if (!aside(a, &in))
                break;
            continue;
        }
        const Told* t = in.body;
        if (t->in_room ? !a->room.p || t->n > a->room.n : t->n != t->data.n)
            break;
        buf_put(out, t->in_room ? (const char*)a->room.p : t->data.p, t->n);
        ipc_shm_free(&a->room);
        return t->ok;
    }
    give_up(a);
    return false;
}

/**
 * Ask the child something.
 * @param a (Away*)
 * @param q (Ask)
 * @param out (Buf*)
 * @return (bool)
 */
static bool ask(Away* a, Ask q, Buf* out) {
    if (!a->process || q.text.n > INLINE_MAX)
        return false;
    if (ipc_send(sandbox_channel(a->process), MSG_ASK, 0, &q))
        return answer(a, out);
    give_up(a);
    return false;
}

/**
 * Take over the number of pages and their sizes.
 * @param a (Away*)
 * @param s (Str)
 * @return (PdfStatus)
 */
static PdfStatus read_pages(Away* a, Str s) {
    Reader r         = {.left = s, .mem = &a->mem};
    const u32 status = get_num(&r, PDF_LOCKED);
    const u32 n      = get_num(&r, PAGES_MAX);
    if (r.bad || r.left.n != (size_t)n * 8 || (status == PDF_OK && !n))
        return PDF_DAMAGED;
    free(a->sizes);
    a->sizes = xcalloc(n + 1, 2 * sizeof *a->sizes);
    a->pages = (int)n;
    for (u32 i = 0; i < 2 * n; i++) {
        const f32 v = get_real(&r, false);
        a->sizes[i] = CLAMP(v, 1, 14400);
    }
    a->locked = status == PDF_LOCKED;
    return r.bad ? PDF_DAMAGED : (PdfStatus)status;
}

/**
 * PdfElsewhere.close.
 * @param my (void*)
 * @return (void)
 */
static void away_close(void* my) {
    Away* a = my;
    sandbox_end(a->process);
    ipc_shm_free(&a->file);
    ipc_shm_free(&a->room);
    free(a->sizes);
    vec_free(&a->contents);
    vec_free(&a->draws);
    arena_free(&a->mem);
    free(a);
}

/**
 * PdfElsewhere.open.
 * @param data (Buf*)
 * @param status (PdfStatus*)
 * @return (void*)
 */
static void* away_open(Buf* data, PdfStatus* status) {
    Away* a      = xcalloc(1, sizeof *a);
    a->room.peer = IPC_NO_HANDLE;
    a->process   = sandbox_take(SB_PDF);
    *status      = PDF_DAMAGED;
    Buf b        = {0};
    if (a->process && data->n && ipc_shm_new(&a->file, data->n, false)) {
        ipc_shm_write(&a->file, 0, data->p, data->n);
        ipc_set_protocol(sandbox_channel(a->process), &pdffile_protocol);
        if (ipc_send(sandbox_channel(a->process), MSG_OPEN, 0,
                     &(Memory){ipc_shm_share(&a->file)}) &&
            answer(a, &b))
            *status = read_pages(a, buf_str(&b));
    }
    buf_free(&b);
    buf_free(data);
    if (*status != PDF_DAMAGED)
        return a;
    away_close(a);
    return NULL;
}

/**
 * PdfElsewhere.unlock.
 * @param my (void*)
 * @param password (Str)
 * @return (bool)
 */
static bool away_unlock(void* my, Str password) {
    Away* a = my;
    Buf b   = {0};
    if (!a->locked)
        return true;
    const bool ok = ask(a, (Ask){.what = ASK_UNLOCK, .text = password}, &b);
    if (ok)
        read_pages(a, buf_str(&b));
    buf_free(&b);
    return ok;
}

/**
 * PdfElsewhere.bytes.
 * @param my (const void*)
 * @return (Str)
 */
static Str away_bytes(const void* my) {
    const Away* a = my;
    return str_n((const char*)a->file.p, a->file.n);
}

/**
 * PdfElsewhere.title.
 * @param my (void*)
 * @return (Str)
 */
static Str away_title(void* my) {
    Away* a = my;
    Buf b   = {0};
    if (!a->title_known && !a->locked && ask(a, (Ask){.what = ASK_TITLE}, &b)) {
        Reader r       = {.left = buf_str(&b), .mem = &a->mem};
        const Str s    = get_text(&r);
        a->title       = r.bad ? S("") : s;
        a->title_known = true;
    }
    buf_free(&b);
    return a->title;
}

/**
 * PdfElsewhere.pages.
 * @param my (const void*)
 * @return (int)
 */
static int away_pages(const void* my) { return ((const Away*)my)->pages; }

/**
 * PdfElsewhere.size.
 * @param my (const void*)
 * @param page (int)
 * @param w (f32*)
 * @param h (f32*)
 * @return (void)
 */
static void away_size(const void* my, int page, f32* w, f32* h) {
    const Away* a = my;
    *w            = a->sizes[2 * page];
    *h            = a->sizes[2 * page + 1];
}

/**
 * Return the bits of a number.
 * @param f (f32)
 * @return (u32)
 */
static u32 bits(f32 f) {
    u32 v;
    memcpy(&v, &f, sizeof v);
    return v;
}

/**
 * PdfElsewhere.draw. All of the target has the colour of its first pixel.
 * @param my (void*)
 * @param page (int)
 * @param m (Mat)
 * @param target (Surface*)
 * @return (void*)
 */
static void* away_draw(void* my, int page, Mat m, Surface* target) {
    Away* a     = my;
    AwayDraw* r = xcalloc(1, sizeof *r);
    r->a        = a;
    r->target   = target;
    r->serial   = ++a->serial;
    r->since = r->shown = now_ms();
    if (a->process && page >= 0 && page < a->pages &&
        ipc_shm_new(&r->pixels, (size_t)target->w * (size_t)target->h * 4, true) &&
        !ipc_send(sandbox_channel(a->process), MSG_DRAW, 0,
                  &(Draw){.serial = r->serial,
                          .page   = (u32)page,
                          .w      = (u32)target->w,
                          .h      = (u32)target->h,
                          .paper  = target->px[0],
                          .a      = bits(m.a),
                          .b      = bits(m.b),
                          .c      = bits(m.c),
                          .d      = bits(m.d),
                          .e      = bits(m.e),
                          .f      = bits(m.f),
                          .pixels = ipc_shm_share(&r->pixels)}))
        give_up(a);
    vec_push(&a->draws, r);
    return r;
}

/**
 * Copy what the child has drawn so far.
 * @param r (AwayDraw*)
 * @return (void)
 */
static void copy_pixels(AwayDraw* r) {
    const Surface* s = r->target;
    const size_t row = (size_t)s->w * 4;
    for (int y = 0; y < s->h; y++)
        ipc_shm_read(&r->pixels, (u64)y * row, s->px + (size_t)y * (size_t)s->stride, row);
    r->shown = now_ms();
}

/**
 * PdfElsewhere.draw_step: waits no longer than a moment, as somebody else does the work.
 * @param my (void*)
 * @param max_ms (f64)
 * @return (bool)
 */
static bool away_draw_step(void* my, f64 max_ms) {
    AwayDraw* r = my;
    Away* a     = r->a;
    if (!a->process || !r->pixels.p)
        return true;
    IpcIncoming in;
    const f64 end = now_ms() + MIN(max_ms, 4);
    while (!r->ready) {
        const int left     = (int)ceil(end - now_ms());
        const IpcResult it = ipc_recv(sandbox_channel(a->process), &in, MAX(left, 0));
        if (it == IPC_NOTHING && now_ms() - r->since < 2 * ANSWER_MS && !too_large(a))
            break;
        if (it != IPC_GOT || !aside(a, &in)) {
            give_up(a);
            return true;
        }
    }
    if (r->ready || now_ms() - r->shown > SHOW_MS)
        copy_pixels(r);
    return r->ready;
}

/**
 * PdfElsewhere.draw_free.
 * @param my (void*)
 * @return (void)
 */
static void away_draw_free(void* my) {
    AwayDraw* r = my;
    if (r->a->process && r->pixels.p &&
        !ipc_send(sandbox_channel(r->a->process), MSG_STOP, 0, &(Serial){r->serial}))
        give_up(r->a);
    for (size_t i = r->a->draws.n; i-- > 0;)
        if (r->a->draws.p[i] == r)
            vec_remove(&r->a->draws, i);
    ipc_shm_free(&r->pixels);
    free(r);
}

/**
 * PdfElsewhere.text.
 * @param my (void*)
 * @param page (int)
 * @param out (PdfText*)
 * @return (void)
 */
static void away_text(void* my, int page, PdfText* out) {
    Away* a = my;
    Buf b   = {0};
    if (page >= 0 && !a->locked && ask(a, (Ask){.what = ASK_TEXT, .n = (u32)page}, &b)) {
        Reader r         = {.left = buf_str(&b), .mem = &a->mem};
        const u32 length = get_num(&r, UINT32_MAX);
        if (!r.bad && length <= r.left.n) {
            buf_puts(&out->text, str_sub(r.left, 0, length));
            r.left      = str_sub(r.left, length, r.left.n);
            const u32 n = get_num(&r, INT32_MAX);
            r.bad |= r.left.n != (size_t)n * (sizeof(u32) + sizeof(Rect));
            out->c   = r.bad ? NULL : xcalloc((size_t)n + 1, sizeof *out->c);
            u32 last = 0;
            for (u32 i = 0; i < n && !r.bad; i++) {
                const u32 off = get_num(&r, length);
                last          = MAX(off, last);
                out->c[i]     = (PdfChar){last, get_rect(&r)};
                out->n += !r.bad;
            }
        }
    }
    buf_free(&b);
}

/**
 * Read where a link goes.
 * @param a (const Away*)
 * @param r (Reader*)
 * @return (PdfDest)
 */
static PdfDest get_dest(const Away* a, Reader* r) {
    PdfDest d;
    d.page = (int)get_num(r, (u32)a->pages) - 1;
    d.x    = get_real(r, true);
    d.y    = get_real(r, true);
    d.uri  = get_text(r);
    return d;
}

/**
 * PdfElsewhere.links.
 * @param my (void*)
 * @param page (int)
 * @param out (PdfLink*)
 * @param max (int)
 * @return (int)
 */
static int away_links(void* my, int page, PdfLink* out, int max) {
    Away* a = my;
    Buf b   = {0};
    int n   = 0;
    if (page >= 0 && !a->locked &&
        ask(a, (Ask){.what = ASK_LINKS, .n = (u32)page, .most = (u32)MAX(max, 0)}, &b)) {
        Reader r      = {.left = buf_str(&b), .mem = &a->mem};
        const u32 all = get_num(&r, (u32)MAX(max, 0));
        for (u32 i = 0; i < all && !r.bad; i++) {
            out[n].r  = get_rect(&r);
            out[n].to = get_dest(a, &r);
            n += !r.bad;
        }
    }
    buf_free(&b);
    return n;
}

/**
 * PdfElsewhere.contents.
 * @param my (void*)
 * @param out (const PdfOutline**)
 * @return (int)
 */
static int away_contents(void* my, const PdfOutline** out) {
    Away* a = my;
    Buf b   = {0};
    if (!a->contents_known && !a->locked && ask(a, (Ask){.what = ASK_CONTENTS}, &b)) {
        Reader r          = {.left = buf_str(&b), .mem = &a->mem};
        const u32 n       = get_num(&r, CONTENTS_MAX);
        a->contents_known = true;
        for (u32 i = 0; i < n && !r.bad; i++) {
            PdfOutline o = {.title = get_text(&r), .level = (int)get_num(&r, 1000)};
            o.to         = get_dest(a, &r);
            if (!r.bad)
                vec_push(&a->contents, o);
        }
    }
    buf_free(&b);
    *out = a->contents.p;
    return (int)a->contents.n;
}

/**
 * Read one field.
 * @param r (Reader*)
 * @return (PdfField)
 */
static PdfField get_field(Reader* r) {
    PdfField f  = {.kind = (PdfFieldKind)get_num(r, PDF_FIELD_CHOICE)};
    f.r         = get_rect(r);
    f.id        = get_num(r, UINT32_MAX);
    f.widget    = get_num(r, UINT32_MAX);
    f.value     = get_text(r);
    f.on        = get_text(r);
    const u32 n = get_num(r, INT32_MAX);
    r->bad |= n > r->left.n / sizeof(u32);
    Str* options = r->bad || !n ? NULL : arena_alloc(r->mem, n * sizeof *options);
    for (u32 i = 0; i < n && options; i++)
        options[i] = get_text(r);
    f.options       = options;
    f.noptions      = options ? (int)n : 0;
    f.max_len       = (int)get_num(r, INT32_MAX);
    f.size          = get_real(r, false);
    f.align         = (int)get_num(r, 2);
    const u32 flags = get_num(r, 31);
    f.multiline     = flags & 1;
    f.password      = flags >> 1 & 1;
    f.read_only     = flags >> 2 & 1;
    f.editable      = flags >> 3 & 1;
    f.list          = flags >> 4 & 1;
    return f;
}

/**
 * PdfElsewhere.fields.
 * @param my (void*)
 * @param page (int)
 * @param out (PdfField*)
 * @param max (int)
 * @return (int)
 */
static int away_fields(void* my, int page, PdfField* out, int max) {
    Away* a = my;
    Buf b   = {0};
    int n   = 0;
    if (page >= 0 && !a->locked &&
        ask(a, (Ask){.what = ASK_FIELDS, .n = (u32)page, .most = (u32)MAX(max, 0)}, &b)) {
        Reader r      = {.left = buf_str(&b), .mem = &a->mem};
        const u32 all = get_num(&r, (u32)MAX(max, 0));
        for (u32 i = 0; i < all && !r.bad; i++) {
            out[n] = get_field(&r);
            n += !r.bad;
        }
    }
    buf_free(&b);
    return n;
}

/**
 * PdfElsewhere.set_field.
 * @param my (void*)
 * @param id (u32)
 * @param value (Str)
 * @return (void)
 */
static void away_set_field(void* my, u32 id, Str value) {
    Away* a = my;
    Buf b   = {0};
    if (ask(a, (Ask){.what = ASK_SET, .n = id, .text = value}, &b))
        a->changed = true;
    buf_free(&b);
}

/**
 * PdfElsewhere.changed.
 * @param my (const void*)
 * @return (bool)
 */
static bool away_changed(const void* my) { return ((const Away*)my)->changed; }

/**
 * PdfElsewhere.save: the file as it came when the child cannot do better.
 * @param my (void*)
 * @param out (Buf*)
 * @return (bool)
 */
static bool away_save(void* my, Buf* out) {
    Away* a         = my;
    Buf b           = {0};
    const bool ok   = ask(a, (Ask){.what = ASK_SAVE}, &b);
    const Str plain = away_bytes(a);

    const bool sane = ok && str_starts(buf_str(&b), plain);
    buf_puts(out, sane ? buf_str(&b) : plain);
    buf_free(&b);
    return sane;
}

/**
 * Read PDF files in children from now on; false when there is no program for them.
 * @return (bool)
 */
bool pdffile_install(void) {
    static const PdfElsewhere children = {
        away_open,     away_unlock, away_close,     away_bytes,     away_title, away_pages,
        away_size,     away_draw,   away_draw_step, away_draw_free, away_text,  away_links,
        away_contents, away_fields, away_set_field, away_changed,   away_save};
    if (!sandbox_can_start(SB_PDF))
        return false;
    pdf_set_elsewhere(&children);
    return true;
}

/**
 * Read files that are opened from now on in this process again.
 * @return (void)
 */
void pdffile_uninstall(void) { pdf_set_elsewhere(NULL); }
