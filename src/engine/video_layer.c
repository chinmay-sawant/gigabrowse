#include "internal.h"
#include "input.h"
#include "media.h"

enum { MAX_LAYERS = 8, WAIT_MS = 1000 };

/**
 * Tell a browser whether its host can show videos beneath the page.
 * @param b (Browser*)
 * @param on (bool)
 * @return (void)
 */
void browser_videos_beneath(Browser* b, bool on) { b->videos_beneath = on; }

/**
 * Forget the videos of a tab.
 * @param p (Page*)
 * @return (void)
 */
void videos_drop(Page* p) {
    for (size_t i = 0; i < p->videos.n; i++)
        media_frame_unref(p->videos.p[i].f);
    vec_free(&p->videos);
}

/**
 * Return the videos that lie beneath what was painted of a tab.
 * @param p (Page*)
 * @param n (int*)
 * @return (const PageVideo*)
 */
const PageVideo* page_videos(Page* p, int* n) {
    p->video_news = false;
    *n            = (int)p->videos.n;
    return p->videos.p;
}

/**
 * Tell whether a video beneath a tab has another picture.
 * @param p (const Page*)
 * @return (bool)
 */
bool page_video_news(const Page* p) { return !p->dead && p->video_news; }

/**
 * A tab is about to be painted over again: find its videos anew.
 * @param p (Page*)
 * @return (void)
 */
void videos_begin(Page* p) {
    videos_drop(p);
    p->video_missed = false;
    p->video_note   = true;
    p->video_cut    = p->b->videos_beneath && now_ms() >= p->video_wait;
}

/**
 * All of a tab was gone through. When something on it needs the pixels of a video, such as a blur
 * of what lies behind, the videos are painted with the page for a while.
 * @param p (Page*)
 * @return (bool) true: go through it again
 */
bool videos_retry(Page* p) {
    const bool again = p->video_cut && p->video_missed;
    p->video_note    = false;
    p->video_missed  = false;
    if (!again)
        return false;
    videos_drop(p);
    p->video_cut  = false;
    p->video_wait = now_ms() + WAIT_MS;
    return true;
}

/**
 * Leave a hole in the page where the picture of a video belongs.
 * @param v (View*)
 * @param e (Element*)
 * @param c (Canvas*)
 * @param d (Rect) where all of the picture would be drawn
 * @return (bool) false: it has to be drawn
 */
bool video_cut(View* v, Element* e, Canvas* c, Rect d) {
    Page* t = root_of(v->p);
    if (e->tag != T_video || !t->video_cut)
        return false;
    const ElX* x            = elx(v, e, false);
    const ComputedStyle* cs = e->style;
    if (!x || !x->film || !x->film->native || (cs && cs->image_rendering))
        return false;
    if (!t->video_note) {
        for (size_t i = 0; i < t->videos.n; i++)
            if (t->videos.p[i].id == e)
                return canvas_cut(c, d, &(Rect){0});
        return false;
    }
    const Rect at = mat_rect(canvas_transform(c), d);
    for (size_t i = 0; i < t->videos.n; i++)
        if (!rect_empty(rect_intersect(t->videos.p[i].at, at)))
            return false;
    PageVideo n = {.id = e};
    if (t->videos.n >= MAX_LAYERS || !canvas_cut(c, d, &n.at))
        return false;
    n.f = media_frame_ref(x->film);
    vec_push(&t->videos, n);
    return true;
}

/**
 * A video has another picture, of the same size.
 * @param p (Page*) the tab
 * @param e (const Element*)
 * @param f (MediaFrame*)
 * @return (bool) false: it is part of what is painted
 */
bool video_next(Page* p, const Element* e, MediaFrame* f) {
    if (p->ptr && p->ptr->sign_due > 0 && now_ms() > p->ptr->sign_due) {
        p->ptr->sign_due = 0;
        return false;
    }
    for (size_t i = 0; f && f->native && i < p->videos.n; i++) {
        PageVideo* n = &p->videos.p[i];
        if (n->id != e)
            continue;
        media_frame_unref(n->f);
        n->f = media_frame_ref(f);
        if (!p->video_news && !p->dead && p->h.video) {
            p->video_news = true;
            p->h.video(p->h.ud);
        }
        return true;
    }
    return false;
}
