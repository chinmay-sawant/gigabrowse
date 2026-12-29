#include "far.h"
#include "os.h"

enum { FILES_MAX = 100 << 20 };

/**
 * Append files as a renderer gets them: a line of numbers, then name, type and bytes.
 * @param paths (const Str*)
 * @param n (int)
 * @param whole (bool) false: they seem empty
 * @param out (Buf*)
 * @return (void)
 */
void far_files_put(const Str* paths, int n, bool whole, Buf* out) {
    for (int i = 0; i < n; i++) {
        OsStat st;
        Buf bytes = {0};
        char* z   = str_dupz(paths[i]);
        if (os_stat(z, &st) && st.file && st.size + out->n < FILES_MAX &&
            (!whole || file_read(z, &bytes))) {
            const char* slash = strrchr(z, '/');
            const Str name    = str_c(slash ? slash + 1 : z);
            const Str type    = str_c(control_type_by_name(name));
            buf_printf(out, "%zu %zu %zu %.3f\n", name.n, type.n, bytes.n, st.mtime * 1000);
            buf_puts(out, name);
            buf_puts(out, type);
            buf_puts(out, buf_str(&bytes));
        } else {
            LOGW("engine", "a chosen file cannot be read or is too large for a page");
        }
        buf_free(&bytes);
        free(z);
    }
}

/**
 * Take the first bytes off a text.
 * @param s (Str*)
 * @param n (size_t)
 * @return (Str)
 */
static Str take(Str* s, size_t n) {
    const Str first = str_sub(*s, 0, n);
    *s              = str_sub(*s, first.n, s->n);
    return first;
}

typedef VEC(ControlFile) Files;

/**
 * Read files as far_files_put has them.
 * @param bytes (Str)
 * @param all (Files*)
 * @return (void)
 */
static void files_read(Str bytes, Files* all) {
    for (ptrdiff_t end; (end = str_find_ch(bytes, '\n')) > 0;) {
        size_t name, type, n;
        ControlFile f   = {0};
        char line[100]  = {0};
        const Str first = take(&bytes, (size_t)end + 1);
        memcpy(line, first.p, MIN(first.n, sizeof line - 1));
        if (sscanf(line, "%zu %zu %zu %lf", &name, &type, &n, &f.mtime) != 4)
            break;
        f.name  = take(&bytes, name);
        f.type  = take(&bytes, type);
        f.bytes = take(&bytes, n);
        f.size  = f.bytes.n;
        vec_push(all, f);
    }
}

/**
 * Make files as far_files_put has them the chosen ones of an input.
 * @param bytes (Str)
 * @param p (Page*)
 * @param input (Element*)
 * @return (void)
 */
void far_files_get(Str bytes, Page* p, Element* input) {
    Files all = {0};
    files_read(bytes, &all);
    if (all.n)
        page_give_files(p, input, all.p, (int)all.n);
    vec_free(&all);
}

/**
 * Tell one page of what is dragged over it.
 * @param f (Far*)
 * @param m (const MouseInfo*) in points of that page
 * @param phase (int) as in page_drag; only at the end the page gets what is in the files
 * @param paths (const Str*)
 * @param n (int)
 * @param text (Str)
 * @param frame (u32*) gets the frame of another process that it is over, or 0
 * @param at (MouseInfo*) gets the place in that frame
 * @return (bool) the page takes it
 */
static bool drag_one(Far* f, const MouseInfo* m, int phase, const Str* paths, int n, Str text,
                     u32* frame, MouseInfo* at) {
    Buf files = {0}, all = {0}, back = {0};
    FmResult r = {0};
    if (phase != 1)
        far_files_put(paths, n, phase == 2, &files);
    buf_printf(&all, "%zu\n", files.n);
    buf_puts(&all, buf_str(&files));
    buf_puts(&all, text);
    const FmCall q  = {.what = FAR_DRAG,
                       .a    = (u32)phase,
                       .b    = far_bits(m->x),
                       .c    = far_bits(m->y),
                       .text = buf_str(&all)};
    const bool done = far_call(f->p, q, &r, &back, 0);
    FarPass x       = {0};
    Pack in         = {.in = buf_str(&back)};
    *frame          = 0;
    if (done && r.b) {
        far_pack_pass(&in, &x);
        *frame = in.bad ? 0 : r.b;
        *at    = *m;
        at->x  = x.x;
        at->y  = x.y;
    }
    buf_free(&files);
    buf_free(&all);
    buf_free(&back);
    return done && r.a;
}

/**
 * Pass on what is dragged over a page from outside to that page, or to the frame of another process
 * that it is over. The pages around such a frame do not get what is in the files.
 * @param p (Page*)
 * @param m (const MouseInfo*)
 * @param phase (int) as in page_drag
 * @param paths (const Str*)
 * @param n (int)
 * @param text (Str)
 * @return (bool) it is taken
 */
bool far_drag(Page* p, const MouseInfo* m, int phase, const Str* paths, int n, Str text) {
    enum { DEEP = 12 };

    if (phase == 1) {
        far_drag_over(p->far, NULL);
        u32 frame;
        MouseInfo at;
        return drag_one(p->far, m, phase, paths, n, text, &frame, &at);
    }
    MouseInfo here = *m;
    u32 on         = p->far->number;
    bool took      = false;
    engine_enter(p->b);
    for (int i = 0; i < DEEP && !p->dead && p->far; i++) {
        Far* f            = far_numbered(p, on);
        const bool framed = far_has_frames(p);
        u32 frame;
        MouseInfo at;
        if (!f || f->leaving)
            break;
        if (phase == 2)
            f->acted = now_ms();
        took = drag_one(f, &here, framed && phase == 2 ? 0 : phase, paths, n, text, &frame, &at);
        f    = p->far ? far_numbered(p, on) : NULL;
        if (!f || f->leaving)
            break;
        const Far* in = frame ? far_under(f, frame, &here) : NULL;
        if (in) {
            on   = in->number;
            here = at;
            continue;
        }
        if (framed && phase == 2)
            took = drag_one(f, &here, phase, paths, n, text, &frame, &at);
        break;
    }
    if (p->far)
        far_drag_over(p->far, far_numbered(p, on));
    engine_leave(p->b);
    return took;
}

/**
 * Do what far_drag passes on.
 * @param p (Page*)
 * @param q (const FmCall*)
 * @param bytes (Str)
 * @param frame (u32*) gets the frame elsewhere that it is over
 * @param at (Buf*) FarPass then
 * @return (bool)
 */
bool far_dragged(Page* p, const FmCall* q, Str bytes, u32* frame, Buf* at) {
    Files all            = {0};
    const ptrdiff_t line = str_find_ch(bytes, '\n');
    const size_t n       = line > 0 ? (size_t)strtoull(bytes.p, NULL, 10) : 0;
    take(&bytes, (size_t)MAX(line, 0) + 1);
    files_read(take(&bytes, n), &all);
    const MouseInfo m = {.x = far_real(q->b), .y = far_real(q->c)};
    const bool away   = q->a != 1 && away_drag(p, &m, frame, at);
    const bool ok     = page_drag_files(p, &m, away ? 1 : (int)q->a, all.p, (int)all.n, bytes);
    vec_free(&all);
    return ok && !away;
}

/**
 * Read files into bytes for page_files_unpack.
 * @param paths (const Str*)
 * @param n (int)
 * @param out (Buf*)
 * @return (void)
 */
void page_files_pack(const Str* paths, int n, Buf* out) { far_files_put(paths, n, true, out); }

/**
 * Give files that came as bytes to a file input, in place of those it had.
 * @param p (Page*)
 * @param input (Element*)
 * @param bytes (Str)
 * @return (void)
 */
void page_files_unpack(Page* p, Element* input, Str bytes) {
    Files all = {0};
    files_read(bytes, &all);
    page_give_files(p, input, all.p, (int)all.n);
    vec_free(&all);
}
