#include "edits.h"
#include "cut.h"
#include "needle.h"
#include "shell.h"

enum { WHOLE_MAX = 16 << 20 };

typedef struct Edit {
    Cut* cut;
    Needle what;
    Buf with, whole;
    bool passes;
} Edit;

typedef VEC(Edit) Edits;

/**
 * Take the value of a replace rule apart.
 * @param v (Str)
 * @param pattern (Str*)
 * @param with (Str*)
 * @param flags (Str*)
 * @return (bool)
 */
bool replace_split(Str v, Str* pattern, Str* with, Str* flags) {
    size_t cuts[3];
    int n = 0;
    for (size_t i = 0; i < v.n && n < 3; i++)
        if (v.p[i] == '\\')
            i++;
        else if (v.p[i] == '/')
            cuts[n++] = i;
    if (n < 3 || cuts[0] || cuts[1] < 2)
        return false;
    *pattern = str_sub(v, 1, cuts[1]);
    *with    = str_sub(v, cuts[1] + 1, cuts[2]);
    *flags   = str_sub(v, cuts[2] + 1, v.n);
    return true;
}

/**
 * Make the edit for a replace rule.
 * @param v (Str)
 * @param e (Edit*) empty
 * @return (bool)
 */
static bool replacement(Str v, Edit* e) {
    Str pattern, with, flags;
    if (!replace_split(v, &pattern, &with, &flags))
        return false;
    Buf b = {0};
    buf_printf(&b, "/" STR_FMT "/" STR_FMT, STR_ARG(pattern), STR_ARG(flags));
    needle_set(&e->what, buf_str(&b), false);
    buf_free(&b);
    for (size_t i = 0; i < with.n; i++) {
        const bool escaped = with.p[i] == '\\' && i + 1 < with.n;
        const char ch      = with.p[i += escaped];
        buf_putc(&e->with, escaped && ch == 'n' ? '\n' : escaped && ch == 't' ? '\t' : ch);
    }
    return true;
}

/**
 * Rule callback: add an edit.
 * @param ud (void*) Edits
 * @param cut (bool)
 * @param value (Str)
 * @return (void)
 */
static void edit_add(void* ud, bool cut, Str value) {
    Edit e = {0};
    if (cut ? (e.cut = cut_new(value)) != NULL : replacement(value, &e))
        vec_push((Edits*)ud, e);
}

/**
 * Pass a piece of an answer through one edit.
 * @param e (Edit*)
 * @param in (Str)
 * @param end (bool)
 * @param out (Buf*) empty
 * @return (void)
 */
static void edit_put(Edit* e, Str in, bool end, Buf* out) {
    if (e->cut) {
        cut_put(e->cut, in, end, out);
        return;
    }
    if (!e->passes)
        buf_puts(&e->whole, in);
    if (e->passes || e->whole.n > WHOLE_MAX) {
        buf_puts(out, e->passes ? in : buf_str(&e->whole));
        e->passes = true;
        buf_free(&e->whole);
        return;
    }
    if (!end)
        return;
    const Str whole = buf_str(&e->whole);
    if (!utf8_valid(whole) || !needle_replace(&e->what, whole, buf_str(&e->with), out)) {
        out->n = 0;
        buf_puts(out, whole);
    }
    buf_free(&e->whole);
}

/**
 * NetSieve: pass a piece of an answer through all edits.
 * @param ud (void*) Edits
 * @param in (Str)
 * @param end (bool)
 * @param out (Buf*)
 * @return (void)
 */
static void edits_put(void* ud, Str in, bool end, Buf* out) {
    const Edits* all = ud;
    Buf last         = {0};
    for (size_t i = 0; i < all->n; i++) {
        Buf next = {0};
        edit_put(&all->p[i], in, end, &next);
        buf_free(&last);
        last = next;
        in   = buf_str(&last);
    }
    buf_puts(out, in);
    buf_free(&last);
}

/**
 * NetSieve: free the edits.
 * @param ud (void*) Edits
 * @return (void)
 */
static void edits_free(void* ud) {
    Edits* all = ud;
    for (size_t i = 0; i < all->n; i++) {
        cut_free(all->p[i].cut);
        needle_free(&all->p[i].what);
        buf_free(&all->p[i].with);
        buf_free(&all->p[i].whole);
    }
    vec_free(all);
    free(all);
}

/**
 * Return what changes the body of an answer, as the lists want.
 * @param page (Str) address of the top page
 * @param url (Str)
 * @param dest (Str)
 * @return (NetSieve) put NULL: nothing does
 */
NetSieve edits_for(Str page, Str url, Str dest) {
    Edits all = {0};
    lists_edits(page, url, dest, edit_add, &all);
    if (!all.n)
        return (NetSieve){0};
    Edits* kept = xmalloc(sizeof *kept);
    *kept       = all;
    return (NetSieve){.ud = kept, .put = edits_put, .free = edits_free};
}
