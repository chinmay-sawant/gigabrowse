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
 * Pass on what is dragged over a page from outside: how long the files are, those, and the text.
 * @param p (Page*)
 * @param m (const MouseInfo*)
 * @param phase (int) as in page_drag; only at the end the page gets what is in the files
 * @param paths (const Str*)
 * @param n (int)
 * @param text (Str)
 * @return (bool) the page takes it
 */
bool far_drag(Page* p, const MouseInfo* m, int phase, const Str* paths, int n, Str text) {
    Buf files = {0}, all = {0};
    FmResult r = {0};
    if (phase == 2)
        p->far->acted = now_ms();
    if (phase != 1)
        far_files_put(paths, n, phase == 2, &files);
    buf_printf(&all, "%zu\n", files.n);
    buf_puts(&all, buf_str(&files));
    buf_puts(&all, text);
    const FmCall q = {.what = FAR_DRAG,
                      .a    = (u32)phase,
                      .b    = far_bits(m->x),
                      .c    = far_bits(m->y),
                      .text = buf_str(&all)};
    const bool ok  = far_call(p, q, &r, NULL, 0) && r.a;
    buf_free(&files);
    buf_free(&all);
    return ok;
}

/**
 * Do what far_drag passes on.
 * @param p (Page*)
 * @param q (const FmCall*)
 * @param bytes (Str)
 * @return (bool)
 */
bool far_dragged(Page* p, const FmCall* q, Str bytes) {
    Files all            = {0};
    const ptrdiff_t line = str_find_ch(bytes, '\n');
    const size_t n       = line > 0 ? (size_t)strtoull(bytes.p, NULL, 10) : 0;
    take(&bytes, (size_t)MAX(line, 0) + 1);
    files_read(take(&bytes, n), &all);
    const MouseInfo m = {.x = far_real(q->b), .y = far_real(q->c)};
    const bool ok     = page_drag_files(p, &m, (int)q->a, all.p, (int)all.n, bytes);
    vec_free(&all);
    return ok;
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
