#include "shell.h"
#include <stdlib.h>
#include <string.h>
#define MAX_REGIONS 200
#define MAX_NEWS 1000

typedef struct Region {
    const Node* node;
    char* lines;
} Region;

struct WebAxLive {
    VEC(Region) was;
    const Document* doc;
};

/**
 * Return a watch that has seen nothing.
 * @return (WebAxLive*) to be freed with webax_live_free
 */
WebAxLive* webax_live_new(void) { return xcalloc(1, sizeof(WebAxLive)); }

/**
 * Forget all regions.
 * @param v (WebAxLive*)
 * @return (void)
 */
static void forget(WebAxLive* v) {
    for (size_t i = 0; i < v->was.n; i++)
        free(v->was.p[i].lines);
    vec_free(&v->was);
}

/**
 * Free a watch.
 * @param v (WebAxLive*) may be NULL
 * @return (void)
 */
void webax_live_free(WebAxLive* v) {
    if (v)
        forget(v);
    free(v);
}

/**
 * Write down what is in an item, a line for each part of it.
 * @param l (const WebAx*)
 * @param i (int)
 * @param out (Buf*)
 * @return (void)
 */
static void lines_of(const WebAx* l, int i, Buf* out) {
    for (int k = i + 1; k < l->p[i].end && out->n < 20000; k++) {
        const WebAxItem* it = &l->p[k];
        bool parts          = it->end > k + 1;
        const char* say     = it->role == WAX_TEXT ? it->value : parts ? "" : it->label;
        if (!*say)
            continue;
        buf_puts(out, str_c(say));
        buf_putc(out, '\n');
    }
}

/**
 * Tell whether a line is among others.
 * @param lines (const char*) each ended by \n
 * @param line (Str) without its end
 * @return (bool)
 */
static bool has_line(const char* lines, Str line) {
    for (Str all = str_c(lines); all.n;) {
        size_t end = 0;
        while (end < all.n && all.p[end] != '\n')
            end++;
        if (str_eq(str_sub(all, 0, end), line))
            return true;
        all = str_sub(all, MIN(end + 1, all.n), all.n);
    }
    return false;
}

/**
 * Append the lines that were not there before.
 * @param was (const char*)
 * @param now (Str)
 * @param all (bool) take the others too
 * @param out (Buf*)
 * @return (void)
 */
static void news_in(const char* was, Str now, bool all, Buf* out) {
    while (now.n && out->n < MAX_NEWS) {
        size_t end = 0;
        while (end < now.n && now.p[end] != '\n')
            end++;
        Str line = str_sub(now, 0, end);
        if (line.n && (all || !has_line(was, line))) {
            if (out->n)
                buf_puts(out, S(", "));
            buf_puts(out, str_cut(line, MAX_NEWS));
        }
        now = str_sub(now, MIN(end + 1, now.n), now.n);
    }
}

/**
 * Return what a region said at the last look.
 * @param v (const WebAxLive*)
 * @param node (const Node*)
 * @return (const char*) or NULL when it was not there
 */
static const char* was_said(const WebAxLive* v, const Node* node) {
    for (size_t i = 0; i < v->was.n; i++)
        if (v->was.p[i].node == node)
            return v->was.p[i].lines;
    return NULL;
}

/**
 * Compare the live regions of a page with those of the last look.
 * @param v (WebAxLive*)
 * @param l (const WebAx*)
 * @param doc (const Document*) another one than last time only is looked at
 * @param out (Buf*) empty; gets what is to be spoken
 * @return (bool) whether it is urgent
 */
bool webax_live_news(WebAxLive* v, const WebAx* l, const Document* doc, Buf* out) {
    bool fresh = v->doc != doc, urgent = false;
    WebAxLive now = {.doc = doc};
    for (int i = 0; (size_t)i < l->n && now.was.n < MAX_REGIONS; i++) {
        const WebAxItem* it = &l->p[i];
        if (!(it->is & (WAS_POLITE | WAS_ASSERTIVE)))
            continue;
        const char* was = was_said(v, it->node);
        Buf lines       = {0};
        lines_of(l, i, &lines);
        if (it->is & WAS_BUSY) {
            lines.n = 0;
            buf_puts(&lines, str_c(was ? was : ""));
        } else if (!fresh && lines.n && (was || it->aria == ARIA_alert) &&
                   !str_eq(str_c(was ? was : ""), buf_str(&lines))) {
            size_t before = out->n;
            news_in(was ? was : "", buf_str(&lines), it->is & WAS_ATOMIC, out);
            urgent |= out->n > before && it->is & WAS_ASSERTIVE;
        }
        vec_push(&now.was, ((Region){it->node, str_dupz(buf_str(&lines))}));
        buf_free(&lines);
        i = it->end - 1;
    }
    forget(v);
    *v = now;
    return urgent;
}
