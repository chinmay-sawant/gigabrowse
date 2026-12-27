#include "css.h"
#include "engine.h"
#include "heads.h"
#include "net.h"

enum { ORIGINAL_MAX = 256 << 20, FRAMES_DEEP = 16 };

/**
 * Append a line "KIND ADDRESS"; nothing when there is no address.
 * @param kind (Str)
 * @param e (Element*)
 * @param name (Atom) of the attribute
 * @param out (Buf*)
 * @return (void)
 */
static void put_line(Str kind, Element* e, Atom name, Buf* out) {
    const Str raw = str_trim(el_get(e, name));
    Arena a       = {0};
    const Str url = raw.n ? url_resolve(&a, e->n.doc->base_url, raw) : (Str){0};
    if (url.n && !str_starts(url, S("data:")) && !str_starts(url, S("javascript:"))) {
        buf_puts(out, kind);
        buf_putc(out, ' ');
        buf_puts(out, url);
        buf_putc(out, '\n');
    }
    arena_free(&a);
}

/**
 * Append what an element links to.
 * @param e (Element*)
 * @param out (Buf*)
 * @return (void)
 */
static void put_link(Element* e, Buf* out) {
    if (el_is(&e->n, T_a) || el_is(&e->n, T_area))
        put_line(S("link"), e, A_href, out);
    else if (el_is(&e->n, T_form))
        put_line(S("form"), e, A_action, out);
    else if (el_is(&e->n, T_iframe) || el_is(&e->n, T_frame))
        put_line(S("frame"), e, A_src, out);
}

/**
 * Append which file an element has the page load.
 * @param p (Page*) that shows it
 * @param e (Element*)
 * @param out (Buf*)
 * @return (void)
 */
static void put_asset(Page* p, Element* e, Buf* out) {
    static const struct {
        Atom tag;
        const char* kind;
    } all[] = {{T_script, "script"}, {T_video, "media"}, {T_audio, "media"},  {T_source, "media"},
               {T_track, "track"},   {T_embed, "embed"}, {T_iframe, "frame"}, {T_frame, "frame"}};

    if (el_is(&e->n, T_img)) {
        const Str src = page_image_src(p, e);
        if (src.n && !str_starts(src, S("data:"))) {
            buf_puts(out, S("image "));
            buf_puts(out, src);
            buf_putc(out, '\n');
        }
        return;
    }
    if (el_is(&e->n, T_link)) {
        const Str rel = el_get(e, A_rel);
        put_line(str_find(rel, S("stylesheet")) >= 0 ? S("style")
                 : str_find(rel, S("icon")) >= 0     ? S("icon")
                                                     : S("other"),
                 e, A_href, out);
        return;
    }
    for (size_t i = 0; i < ARRAY_LEN(all); i++)
        if (el_is(&e->n, all[i].tag))
            put_line(str_c(all[i].kind), e, A_src, out);
}

/**
 * Append the links of a page, or the files that it and its frames are made of, one in each line
 * behind its kind.
 * @param p (Page*)
 * @param assets (bool)
 * @param deep (int) how many frames it is in
 * @param out (Buf*)
 * @return (void)
 */
static void put_all(Page* p, bool assets, int deep, Buf* out) {
    Document* d = page_document(p);
    for (Node* n = d ? &d->n : NULL; n; n = node_next(n, &d->n)) {
        if (n->type != NODE_ELEMENT || ((Element*)n)->ns != NS_HTML)
            continue;
        if (assets)
            put_asset(p, (Element*)n, out);
        else
            put_link((Element*)n, out);
    }
    for (int i = 0; deep < FRAMES_DEEP && i < page_nframes(p); i++)
        put_all(page_frame(p, i), assets, deep + 1, out);
}

/**
 * List the links of a page, or its files.
 * @param p (Page*)
 * @param assets (bool)
 * @param out (Buf*)
 * @return (void)
 */
void heads_list(Page* p, bool assets, Buf* out) { put_all(p, assets, 0, out); }

/**
 * Net: keep the answer that the document of the tab comes from.
 * @param ud (void*) HeadsOriginal
 * @param q (NetTap*)
 * @return (void)
 */
static void on_tap(void* ud, NetTap* q) {
    HeadsOriginal* o = ud;
    if (q->stage == TAP_SEND && q->mode == MODE_NAVIGATE &&
        (!q->dest.n || str_eq(q->dest, S("document")))) {
        o->id       = q->id;
        o->body.n   = 0;
        q->ask_body = true;
    } else if (q->stage == TAP_DATA && q->id == o->id && o->body.n + q->chunk.n <= ORIGINAL_MAX)
        buf_puts(&o->body, q->chunk);
}

/**
 * Have the answer for the document kept as it comes, but for its compression.
 * @param n (Net*)
 * @param o (HeadsOriginal*) lives as long as n
 * @return (void)
 */
void heads_keep(Net* n, HeadsOriginal* o) { net_set_tap(n, on_tap, o); }
