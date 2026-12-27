#include "keep_far.h"

enum { VIDEO_WIDE = 420, CODE_LEAST = 1500 };

/**
 * Write or read a question.
 * @param p (Pack*)
 * @param a (KeepAsk*)
 * @return (void)
 */
void keep_ask_pack(Pack* p, KeepAsk* a) {
    PACK_NUM(p, a->ticket, UINT32_MAX);
    PACK_NUM(p, a->what, KEEP_ASKS - 1);
    PACK_NUM(p, a->show, KEEP_HIGHS_MOST);
    const u32 n = pack_u32(p, (u32)a->highs.n, KEEP_HIGHS_MOST);
    for (u32 i = 0; i < n && !p->bad; i++) {
        if (!p->out)
            vec_push(&a->highs, (PageMark){0});
        PageMark* m = &a->highs.p[i];
        pack_text(p, &m->text);
        pack_text(p, &m->before);
        pack_text(p, &m->after);
    }
}

/**
 * Write or read an answer.
 * @param p (Pack*)
 * @param s (KeepSaid*)
 * @return (void)
 */
void keep_said_pack(Pack* p, KeepSaid* s) {
    PACK_NUM(p, s->ticket, UINT32_MAX);
    PACK_NUM(p, s->what, KEEP_ASKS - 1);
    PACK_FLAG(p, s->ok);
    PACK_NUM(p, s->kind, KEEP_KINDS - 1);
    PACK_FLAG(p, s->typed);
    PACK_NUM(p, s->found, KEEP_HIGHS_MOST);
    PACK_NUM(p, s->status, 999);
    pack_text(p, &s->high);
    pack_text(p, &s->before);
    pack_text(p, &s->after);
    if (s->what == KEEP_ASK_COPY)
        export_pack(p, &s->text);
}

/**
 * Tell whether the person has written something in a page, that a picture of it would show.
 * @param d (Document*)
 * @return (bool)
 */
static bool has_typed(Document* d) {
    for (Node* n = &d->n; n; n = node_next(n, NULL)) {
        Element* e = as_el(n);
        if (!e || !n->box)
            continue;
        const Str edit = el_get(e, A_contenteditable), type = el_get(e, A_type);
        if (edit.p && !str_ieq(edit, S("false")))
            return true;
        const bool button = str_ieq(type, S("submit")) || str_ieq(type, S("button")) ||
                            str_ieq(type, S("reset")) || str_ieq(type, S("checkbox")) ||
                            str_ieq(type, S("radio")) || str_ieq(type, S("range"));
        if ((el_is(n, T_textarea) || (el_is(n, T_input) && !button)) && control_value(e).n)
            return true;
    }
    return false;
}

/**
 * Tell what kind of page a document is.
 * @param d (Document*)
 * @param article (bool)
 * @return (KeepKind)
 */
static KeepKind kind_of(Document* d, bool article) {
    size_t code = 0, all = 0, in_code = 0;
    for (Node *n = &d->n, *end = NULL; n; n = node_next(n, NULL)) {
        if (n == end)
            in_code = 0;
        if (el_is(n, T_video) && box_of(n) && box_of(n)->w >= VIDEO_WIDE)
            return KEEP_VIDEO;
        if (el_is(n, T_pre) && !in_code) {
            in_code = 1;
            end     = node_next_skip(n, NULL);
        }
        if (is_text(n) && n->box) {
            all += ((Text*)n)->data.n;
            code += in_code ? ((Text*)n)->data.n : 0;
        }
    }
    return code > CODE_LEAST && code > all / 2 ? KEEP_CODE : article ? KEEP_ARTICLE : KEEP_PAGE;
}

/**
 * Do what is asked of a page.
 * @param p (Page*) the tab, not far
 * @param a (const KeepAsk*)
 * @param out (KeepSaid*) keep_said_free
 * @return (void)
 */
void keep_far_make(Page* p, const KeepAsk* a, KeepSaid* out) {
    const int status = page_answered(p);
    *out             = (KeepSaid){.ticket = a->ticket, .what = a->what};
    out->status      = status > 0 && status <= 999 ? (u32)status : 0;
    if (a->what == KEEP_ASK_HIGHS) {
        out->found = (u32)page_marks_set(p, a->highs.p, a->highs.n, (int)a->show - 1);
        out->ok    = true;
    } else if (a->what == KEEP_ASK_TEXT) {
        Buf* b      = out->hold;
        out->ok     = page_mark_selection(p, &b[0], &b[1], &b[2]) && b[0].n <= KEEP_HIGH_MOST;
        out->high   = buf_str(&b[0]);
        out->before = buf_str(&b[1]);
        out->after  = buf_str(&b[2]);
    } else {
        export_without_fields(true);
        export_make(p, EXPORT_PAGE, &out->text);
        export_without_fields(false);
        Document* d = page_document(p);
        out->ok     = out->text.state == EXPORT_DONE && status < 400;
        out->typed  = !d || has_typed(d);
        out->kind   = d ? kind_of(d, out->text.article) : KEEP_PAGE;
    }
}

/**
 * Free an answer.
 * @param s (KeepSaid*)
 * @return (void)
 */
void keep_said_free(KeepSaid* s) {
    export_free(&s->text);
    for (int i = 0; i < 3; i++)
        buf_free(&s->hold[i]);
    *s = (KeepSaid){0};
}

/**
 * In a renderer: do what the browser asks and tell it.
 * @param p (Page*)
 * @param ask (Str)
 * @return (void)
 */
void keep_far_asked(Page* p, Str ask) {
    Arena mem = {0};
    Pack in   = {.in = ask, .mem = &mem};
    KeepAsk a = {0};
    keep_ask_pack(&in, &a);
    if (!in.bad) {
        KeepSaid s;
        Buf b = {0};
        keep_far_make(p, &a, &s);
        keep_said_pack(&(Pack){.out = &b}, &s);
        page_host_ask(p, HOST_KEEP, buf_str(&b), NULL);
        buf_free(&b);
        keep_said_free(&s);
    }
    vec_free(&a.highs);
    arena_free(&mem);
}
